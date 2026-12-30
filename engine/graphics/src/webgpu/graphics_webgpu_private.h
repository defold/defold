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

#ifndef GRAPHICS_DEVICE_WEBGPU
#define GRAPHICS_DEVICE_WEBGPU

#include <cstddef>
#include <vector>

#include <dlib/hashtable.h>
#include <dlib/object_pool.h>
#include <dmsdk/dlib/atomic.h>
#include <dmsdk/dlib/vmath.h>
#include <dlib/opaque_handle_container.h>

#include <dmsdk/graphics/graphics_webgpu.h>

#include "../graphics_private.h"

#ifdef DM_GRAPHICS_WEBGPU_WAGYU
#define DM_GRAPHICS_WEBGPU2
#endif

namespace dmGraphics
{
    const static uint32_t MAX_TEXTURE_COUNT = 32u;
    const static uint32_t INVALID_BIND_GROUP_INDEX = 0xffffffffu;

    struct WebGPUBuffer
    {
        Buffer                     m_Base = {};

#if defined(DM_GRAPHICS_WEBGPU2)
        WebGPUBuffer(WGPUBufferUsage usage) : m_Usage(usage) { }
        const WGPUBufferUsage m_Usage; // uint32_t
#else
        WebGPUBuffer(WGPUBufferUsageFlags usage) : m_Usage(usage) {}
        const WGPUBufferUsageFlags m_Usage; // uint32_t
#endif

        WGPUBuffer                 m_Buffer = NULL;
        size_t                     m_Used = 0;
        size_t                     m_LastRenderPass = 0;
        uint32_t                   m_DeviceGeneration = 0;
    };

    struct WebGPUScratchUniformBuffer
    {
        struct Alloc
        {
            WGPUBuffer m_Buffer = NULL;
            size_t     m_Used = 0;
            size_t     m_Size = 0;
        };
        dmArray<Alloc*> m_Allocs;
        size_t          m_Alloc = 0;
    };

    struct WebGPUUniformBuffer
    {
        UniformBuffer m_BaseUniformBuffer;
        WGPUBuffer    m_Buffer;
        uint8_t*      m_Data; // Written content, uploaded again after a lost device
        uint32_t      m_DeviceGeneration;
    };

    struct WebGPUStorageBuffer
    {
        WebGPUStorageBuffer()
        : m_Buffer(0)
        , m_Data(0)
        , m_VertexBuffer(WGPUBufferUsage_Vertex)
        , m_LastRenderPass(0)
        , m_DeviceGeneration(0)
        , m_RenderPassAccess(0)
        {
        }

        StorageBuffer m_Base;
        WGPUBuffer    m_Buffer;
        uint8_t*      m_Data; // Content uploaded from the CPU, uploaded again after a lost device. Shader writes are not kept.
        WebGPUBuffer  m_VertexBuffer;
        uint64_t      m_LastRenderPass;
        uint32_t      m_DeviceGeneration;
        uint8_t       m_RenderPassAccess;
    };

    struct WebGPUShaderModule
    {
        WGPUShaderModule m_Module = NULL;
        uint64_t         m_Hash;
        char*            m_FlippedEntryPoint = NULL;
    };

    // The context owns pooled entries and their native references. Programs borrow logical
    // indices, which remain valid when pool growth or compaction moves the entries.
    struct WebGPUBindGroup
    {
        WGPUBindGroup m_BindGroup;
        uint32_t      m_LastUsedFrame;
        uint8_t       m_UsesStorageTexture : 1;
    };

    struct WebGPUProgramLayout
    {
        WGPUBindGroupLayout m_BindGroupLayouts[MAX_SET_COUNT];
        WGPUPipelineLayout  m_PipelineLayout;
        uint64_t            m_Hash;
        uint32_t            m_UnfilterableBindings[MAX_SET_COUNT];
    };

    struct WebGPUProgram
    {
        WebGPUProgram()
        {
            memset(this, 0, sizeof(*this));
            for (uint32_t set = 0; set < MAX_SET_COUNT; ++set)
            {
                m_BindGroupIndices[set] = INVALID_BIND_GROUP_INDEX;
            }
        }

        Program                m_BaseProgram;
        WebGPUShaderModule*    m_VertexModule;
        WebGPUShaderModule*    m_FragmentModule;
        WebGPUShaderModule*    m_ComputeModule;

        uint32_t               m_BindGroupIndices[MAX_SET_COUNT];

        // The program owns every cached layout. The index selects the layout
        // matching the currently bound textures without recreating old variants.
        dmArray<WebGPUProgramLayout> m_Layouts;
        uint32_t                     m_LayoutIndex;

        uint64_t               m_Hash;
        uint8_t*               m_UniformData;

        uint32_t               m_DeviceGeneration;
        uint32_t               m_UniformDataSizeAligned;
        uint16_t               m_UniformBufferCount;
        uint16_t               m_StorageBufferCount;
        uint16_t               m_TextureSamplerCount;
        uint16_t               m_TotalResourcesCount;
        uint8_t                m_Destroyed : 1;
    };

    struct WebGPUTexture
    {
        WebGPUTexture()
        {
            memset(this, 0, sizeof(*this));
            m_Base.m_Type = TEXTURE_TYPE_2D;
            m_Base.m_Format = TEXTURE_FORMAT_RGBA;
            m_Base.m_MipMapCount = 1;
            m_Base.m_NumTextureIds = 1;
            m_Format = WGPUTextureFormat_Undefined;
            m_UsageFlags = WGPUTextureUsage_None;
            m_Texture = NULL;
            m_TextureView = NULL;
            m_Sampler = NULL;
        }

        Texture                 m_Base;
        WGPUTexture             m_Texture;
        uint64_t                m_MemorySize;
        MemoryType              m_MemoryType;
        WGPUTextureView         m_TextureView;
        // Depth/stencil textures that are sampled use a depth-only view for
        // shader binding and a separate all-aspects view as an attachment.
        WGPUTextureView         m_RenderTargetView;
        WGPUSampler             m_Sampler;
        WGPUTextureFormat       m_Format;
#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUTextureUsage        m_UsageFlags;
#else
        WGPUTextureUsageFlags   m_UsageFlags;
#endif
        uint32_t                m_DeviceGeneration;
        uint16_t                m_TextureSamplerIndex;
        uint8_t                 m_Destroyed : 1;
    };

    struct WebGPURenderTarget
    {
        WebGPURenderTarget()
        {
            memset(this, 0, sizeof(*this));
        }

        RenderTarget m_Base;
        AttachmentOp m_ColorBufferLoadOps[MAX_BUFFER_COLOR_ATTACHMENTS];
        AttachmentOp m_ColorBufferStoreOps[MAX_BUFFER_COLOR_ATTACHMENTS];
        float        m_ColorBufferClearValue[MAX_BUFFER_COLOR_ATTACHMENTS][4];
        BufferType   m_ColorBufferTypes[MAX_BUFFER_COLOR_ATTACHMENTS];
        HTexture     m_TextureColor[MAX_BUFFER_COLOR_ATTACHMENTS];
        HTexture     m_TextureResolve[MAX_BUFFER_COLOR_ATTACHMENTS];
        HTexture     m_TextureDepthStencil;
        WGPUTextureView m_CubeMapColorViews[CUBEMAP_FACE_COUNT][MAX_BUFFER_COLOR_ATTACHMENTS];
        WGPUTextureView m_CubeMapDepthStencilViews[CUBEMAP_FACE_COUNT];
        float        m_Scissor[4];
        uint32_t     m_Width;
        uint32_t     m_Height;
        uint32_t     m_BufferTypeFlags;
        uint32_t     m_TransientBufferTypes;
        uint8_t      m_Multisample;
    };

    struct WebGPUComputePass
    {
        WGPUComputePassEncoder m_Encoder;
        WGPUComputePipeline    m_Pipeline;
    };

    struct WebGPURenderPass
    {
        WGPUBindGroup         m_BindGroups[MAX_SET_COUNT];
        WGPUBuffer            m_VertexBuffers[MAX_VERTEX_BUFFERS];
        uint64_t              m_VertexBufferOffsets[MAX_VERTEX_BUFFERS];
        WebGPURenderTarget*   m_Target;
        WGPURenderPassEncoder m_Encoder;
        WGPURenderPipeline    m_Pipeline;
        WGPUBuffer            m_IndexBuffer;
        uint8_t               m_UsesStorageTexture : 1;
    };

    struct WebGPUTextureSampler
    {
        WGPUSampler   m_Sampler;
        TextureFilter m_MinFilter;
        TextureFilter m_MagFilter;
        TextureWrap   m_AddressModeU;
        TextureWrap   m_AddressModeV;
        TextureWrap   m_AddressModeW;
        float         m_MaxAnisotropy;
        uint8_t       m_MaxLod;
    };

    struct WebGPUContext;

    struct WebGPUAsyncBufferReadback
    {
        WebGPUContext*             m_Context;
        WebGPUAsyncBufferReadback* m_Next;
        WGPUBuffer                 m_Buffer;
        uint32_t                   m_Size;
        int32_atomic_t             m_References;
        int32_atomic_t             m_Status;
        bool                       m_Submitted;
        bool                       m_MapStarted;
    };

    struct WebGPUStencilClearPipelineRequest
    {
        WebGPUContext* m_Context;
        uint64_t       m_PipelineHash;
#if defined(DM_GRAPHICS_WEBGPU2)
        WGPUFuture     m_Future;
#endif
    };

    struct WebGPUDeviceRequest
    {
        // NULL once the context is destroyed while the request is in flight
        WebGPUContext* m_Context;
        WGPUAdapter    m_Adapter;
        WGPUDevice     m_Device;
        uint32_t       m_DeviceGeneration;
        uint8_t        m_Float32Filterable : 1;
        uint8_t        m_DeviceLost : 1;
        uint8_t        m_Done : 1;
    };

    struct WebGPUContext
    {
        GraphicsContext                    m_BaseContext;
        dmHashTable64<WGPURenderPipeline>  m_RenderPipelineCache;
        dmHashTable64<WGPUComputePipeline> m_ComputePipelineCache;
        dmHashTable64<uint32_t>            m_BindGroupCache;
        dmObjectPool<WebGPUBindGroup>*     m_BindGroupPool;
        uint32_t                           m_BindGroupCacheFrame;
        dmHashTable64<WGPUSampler>         m_SamplerCache;

        WebGPUTexture*                     m_CurrentTextureUnits[MAX_TEXTURE_COUNT];
        VertexDeclaration                  m_VertexDeclaration[MAX_VERTEX_BUFFERS];
        dmArray<VertexDeclaration::Stream> m_VertexDeclarationStreams[MAX_VERTEX_BUFFERS];
        HVertexDeclaration                 m_EnabledVertexDeclarations[MAX_VERTEX_BUFFERS];
        VertexDeclaration*                 m_CurrentVertexDeclaration[MAX_VERTEX_BUFFERS];
        int32_t                            m_ScissorRect[4];
        int32_t                            m_ViewportRect[4];

        WebGPUBuffer*                      m_CurrentVertexBuffers[MAX_VERTEX_BUFFERS];
        uint32_t                           m_CurrentVertexBufferOffsets[MAX_VERTEX_BUFFERS];
        WebGPUUniformBuffer*               m_CurrentUniformBuffers[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT];
        WebGPUStorageBuffer*               m_CurrentStorageBuffers[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT];

        WebGPUTexture*                     m_DefaultTexture2D;
        WebGPUTexture*                     m_DefaultTexture2DArray;
        WebGPUTexture*                     m_DefaultTextureCubeMap;
        WebGPUTexture*                     m_DefaultTexture2D32UI;
        WebGPUTexture*                     m_DefaultStorageImage2D;
        WebGPURenderTarget*                m_MainRenderTarget;

        WGPUInstance                       m_Instance;
        WGPUAdapter                        m_Adapter;
        WGPUDevice                         m_Device;
#if defined(DM_GRAPHICS_WEBGPU2)
        WGPULimits                         m_AdapterLimits;
        WGPULimits                         m_DeviceLimits;
#else
        WGPUSupportedLimits                m_AdapterLimits;
        WGPUSupportedLimits                m_DeviceLimits;
#endif
        WGPUQueue                          m_Queue;
        WGPUSurface                        m_Surface;
        WGPUTextureFormat                  m_Format;
        WGPUPresentMode                    m_PresentMode;
        WGPUCommandEncoder                 m_CommandEncoder;
        WebGPUAsyncBufferReadback*         m_PendingReadbacks;
        WebGPUStencilClearPipelineRequest* m_StencilClearPipelineRequest;
        WebGPUDeviceRequest*               m_DeviceRequest;
        // Stamped on the native objects; a mismatch means they belong to a lost device
        uint32_t                           m_DeviceGeneration;
        uint32_t                           m_DeviceRequestDelay;
        uint32_t                           m_RenderPasses;
        uint32_t                           m_LastSubmittedRenderPass;
        uint32_t                           m_WindowResizeGeneration;

        // Current state
        PipelineState                      m_CurrentPipelineState;
        WebGPURenderPass                   m_CurrentRenderPass;
        WebGPUComputePass                  m_CurrentComputePass;
        WebGPUScratchUniformBuffer         m_CurrentScratchUniforms;
        WebGPUProgram*                     m_CurrentProgram;
        WebGPURenderTarget*                m_CurrentRenderTarget;


        uint32_t            m_ViewportChanged : 1;
        uint32_t            m_ApplyRenderTargetLoadOps : 1;
        uint32_t            m_HasValidationError : 1;
        uint32_t            m_OpaqueSurface : 1;
        uint32_t            m_InitializeOpaqueSurface : 1;
        uint32_t            m_ImmediatePresentModeSupported : 1;
        uint32_t            m_SurfaceNeedsConfigure : 1;
        uint32_t            m_FrameBegun : 1;
        uint32_t            m_Float32Filterable : 1;
        uint32_t            m_DeviceLost : 1;
        uint32_t            m_DeviceLostReported : 1;

        // StorageBufferBinding             m_CurrentStorageBuffers[MAX_STORAGE_BUFFERS];
    };
#if defined(DM_GRAPHICS_DAWN) && defined(DM_PLATFORM_MACOS)
    WGPUSurface WebGPUCreateSurfaceMacOS(WebGPUContext* context);
#endif
} // namespace dmGraphics

#endif // __GRAPHICS_DEVICE_WEBGPU__
