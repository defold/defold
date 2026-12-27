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

#ifndef DM_GRAPHICS_DX12_PRIVATE_H
#define DM_GRAPHICS_DX12_PRIVATE_H

#include <cstddef>
#include <dlib/hashtable.h>
#include <dlib/log.h>
#include <dlib/math.h>
#include <dlib/mutex.h>
#include <dlib/opaque_handle_container.h>
#include <dlib/time.h>
#include <platform/window.h>

#include <dmsdk/vectormath/cpp/vectormath_aos.h>

#if defined(DM_PLATFORM_XBOX)
    #include "graphics_dx12_xbox.h"
#else
    #include <d3d12.h>
    #include <d3dx12.h>
    #include <dxgi1_6.h>
    #include <D3DCompiler.h>

    #define DM_IID_PPV_ARGS IID_PPV_ARGS
#endif

#include "../graphics_private.h"

namespace dmGraphics
{
    const static uint8_t MAX_FRAMES_IN_FLIGHT          = 2;
    const static uint8_t MAX_FRAMEBUFFERS              = 3;
    const static uint32_t UNIFORM_BUFFERS_ALIGNMENT    = 256;
    const static uint8_t FENCE_VALUE_SYNCRONIZE_UPLOAD = 2;

    typedef ID3D12PipelineState*          DX12Pipeline;
    typedef dmHashTable64<DX12Pipeline>   DX12PipelineCache;

    struct DX12Context;

    enum DX12PipelineType
    {
        PIPELINE_TYPE_GRAPHICS,
        PIPELINE_TYPE_COMPUTE,
    };

    enum DX12RootParameterType
    {
        ROOT_TEXTURE_SRV,
        ROOT_SAMPLER,
        ROOT_TEXTURE_UAV,
        ROOT_CBV
    };

    struct DX12RootParameter
    {
        uint8_t m_Type;
        bool    m_SingleDescriptor;
    };

    struct DX12Texture
    {
        Texture                        m_Base;
        ID3D12Resource*                m_Resource;
        D3D12_RESOURCE_DESC            m_ResourceDesc;
        dmArray<D3D12_RESOURCE_STATES> m_ResourceStates;
        uint16_t                       m_TextureSamplerIndex;
    };

    struct DX12TextureSampler
    {
        D3D12_SAMPLER_DESC m_Desc;
        TextureFilter      m_MinFilter;
        TextureFilter      m_MagFilter;
        TextureWrap        m_AddressModeU;
        TextureWrap        m_AddressModeV;
        TextureWrap        m_AddressModeW;
        float              m_MaxAnisotropy;
        uint8_t            m_MaxLod;
    };

    struct DX12DeviceBuffer
    {
        Buffer                m_Base;
        ID3D12Resource*       m_Resource;
        uint8_t*              m_MappedDataPtr;
        D3D12_RESOURCE_STATES m_ResourceState;
        uint32_t              m_DataSize;  // Valid/uploaded bytes
        uint32_t              m_Capacity;  // Allocated resource size in bytes
        uint32_t              m_Destroyed : 1;
    };

    struct DX12UniformBuffer
    {
        UniformBuffer    m_BaseUniformBuffer;
        DX12DeviceBuffer m_DeviceBuffer;
    };

    struct DX12StorageBuffer
    {
        StorageBuffer         m_BaseStorageBuffer;
        DX12DeviceBuffer      m_DeviceBuffer;
    };

    struct DX12VertexBuffer
    {
        DX12DeviceBuffer         m_DeviceBuffer;
        D3D12_VERTEX_BUFFER_VIEW m_View;
    };

    struct DX12IndexBuffer
    {
        DX12DeviceBuffer        m_DeviceBuffer;
        D3D12_INDEX_BUFFER_VIEW m_View;
    };

    struct DX12ShaderModule
    {
        ID3DBlob*            m_ShaderBlob;
        ID3DBlob*            m_RootSignatureBlob;
        ID3D12RootSignature* m_RootSignature;
        void*                m_Data;     // owned by this struct if m_ShaderBlob == 0
        uint32_t             m_DataSize;
        uint64_t             m_Hash;
    };

    struct DX12Viewport
    {
        uint16_t m_X;
        uint16_t m_Y;
        uint16_t m_W;
        uint16_t m_H;
    };

    struct DX12ResourceBinding
    {
        dmhash_t m_NameHash;
        uint32_t m_RootParameterIndex;
        uint8_t  m_Binding;
        uint8_t  m_Set;
        uint8_t  m_SrvDimension;
        uint8_t  m_SrvReturnType;
    };

    struct DX12ShaderProgram
    {
        Program                      m_BaseProgram;
        dmArray<DX12ResourceBinding> m_RootSignatureResources;
        dmArray<DX12RootParameter>   m_RootParameters;
        uint8_t*                     m_UniformData;
        ID3D12RootSignature*         m_RootSignature;
        DX12ShaderModule*            m_VertexModule;
        DX12ShaderModule*            m_FragmentModule;
        DX12ShaderModule*            m_ComputeModule;
        DXGI_FORMAT                  m_PixelShaderOutputFormats[D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT];
        uint32_t                     m_PixelShaderOutputCount;
        uint64_t                     m_Hash;
        uint32_t                     m_UniformDataSizeAligned;
        uint16_t                     m_UniformBufferCount;
        uint16_t                     m_StorageBufferCount;
        uint16_t                     m_TextureSamplerCount;
        uint16_t                     m_TotalResourcesCount;
        uint16_t                     m_TotalUniformCount;
        uint8_t                      m_NumWorkGroupsResourceIndex;
    };

    struct DX12RenderTarget
    {
        RenderTarget          m_Base;
        ID3D12Resource*       m_Resource;
        ID3D12DescriptorHeap* m_ColorAttachmentDescriptorHeap;
        ID3D12DescriptorHeap* m_DepthStencilDescriptorHeap;
        DXGI_FORMAT           m_Format;
        DXGI_FORMAT           m_DsvFormat; // DXGI_FORMAT_UNKNOWN if no depth/stencil attachment
        DXGI_SAMPLE_DESC      m_SampleDesc;
        ID3D12Resource*       m_MultisampleColor[MAX_BUFFER_COLOR_ATTACHMENTS];
        D3D12_RECT            m_Scissor;
    };

    struct DX12SamplerDescriptor
    {
        D3D12_SAMPLER_DESC           m_Desc;
        D3D12_GPU_DESCRIPTOR_HANDLE m_Handle;
    };

    struct DX12TextureDescriptor
    {
        ID3D12Resource*                  m_Resource;
        D3D12_SHADER_RESOURCE_VIEW_DESC  m_Desc;
        D3D12_GPU_DESCRIPTOR_HANDLE      m_Handle;
    };

    // Descriptor pages belong to a frame slot and are reused only after its fence completes.
    struct DX12DescriptorPool
    {
        // Bounded ring caches, like Vulkan's descriptor cache, scoped to this frame/heap.
        static const uint32_t CACHE_SIZE = 8;

        ID3D12DescriptorHeap* m_ResourceHeap;
        ID3D12DescriptorHeap* m_SamplerHeap;
        uint32_t              m_ResourceCapacity;
        uint32_t              m_SamplerCapacity;
        uint32_t              m_ResourceCursor;
        uint32_t              m_SamplerCursor;
        DX12SamplerDescriptor m_Samplers[CACHE_SIZE];
        DX12TextureDescriptor m_Textures[CACHE_SIZE];
        uint32_t              m_SamplerCount;
        uint32_t              m_TextureCount;
        uint32_t              m_NextSampler;
        uint32_t              m_NextTexture;
    };

    struct DX12ScratchBuffer
    {
        static const uint32_t DESCRIPTORS_PER_POOL = 256;

        dmArray<DX12DescriptorPool> m_DescriptorPools;
        uint32_t                    m_CurrentPool;
        uint32_t                    m_BoundPool;

        void  Initialize(DX12Context* context, uint32_t frame_index);
        void  Destroy();
        // Reserve the entire draw before binding tables: changing either heap invalidates them.
        bool  Prepare(DX12Context* context, uint32_t resource_count, uint32_t sampler_count);
        void* AllocateConstantBuffer(DX12Context* context, DX12PipelineType pipeline_type, uint32_t buffer_index, uint32_t non_aligned_byte_size);
        void  AllocateSampler(DX12Context* context, DX12PipelineType pipeline_type, const DX12TextureSampler& sampler, uint32_t sampler_index);
        bool  AllocateImage(DX12Context* context, DX12PipelineType pipeline_type, DX12Texture* texture, uint32_t index);
        void  AllocateTextureView(DX12Context* context, DX12PipelineType pipeline_type, ID3D12Resource* resource, const D3D12_SHADER_RESOURCE_VIEW_DESC& view_desc, uint32_t texture_index);
        void  AllocateTexture2D(DX12Context* context, DX12PipelineType pipeline_type, DX12Texture* texture, uint32_t texture_index);
        void  AllocateStorageBuffer(DX12Context* context, DX12PipelineType pipeline_type, DX12StorageBuffer* buffer, bool read_only, uint32_t buffer_index);
        void  Reset(DX12Context* context);
    };

    // Per-frame persistently-mapped upload ring. Used to stage CPU->GPU buffer/texture copies
    // without hitting CreateCommittedResource on every update. Safe to reset at frame start
    // because we already wait on the previous use of this frame slot (SyncronizeFrame).
    struct DX12UploadRing
    {
        ID3D12Resource* m_Resource;
        uint8_t*        m_MappedDataPtr;
        uint32_t        m_Capacity;
        uint32_t        m_Cursor;

        void Initialize(DX12Context* context, uint32_t initial_size);
        void Destroy();
        void Reset();
        // Returns true and fills out the pointers on success. Returns false if the request
        // doesn't fit in the ring (caller should fall back to a one-shot upload heap).
        bool Allocate(uint32_t size, uint32_t alignment, uint8_t** out_cpu, D3D12_GPU_VIRTUAL_ADDRESS* out_gpu, uint32_t* out_offset, ID3D12Resource** out_resource);
    };

    struct DX12FrameResource
    {
        HTexture                      m_TextureColor;
        HTexture                      m_TextureDepthStencil;
        DX12RenderTarget              m_RenderTarget;
        ID3D12Resource*               m_MsaaRenderTarget;
        ID3D12CommandAllocator*       m_CommandAllocator;
        ID3D12Fence*                  m_Fence;
        DX12ScratchBuffer             m_ScratchBuffer;
        DX12UploadRing                m_UploadRing;
        uint64_t                      m_FenceValue;
        dmArray<ID3D12Resource*>      m_ResourcesToDestroy;
        dmArray<ID3D12RootSignature*> m_RootSignaturesToDestroy;
    };

    struct DX12OneTimeCommandList
    {
        ID3D12CommandAllocator*    m_CommandAllocator;
        ID3D12GraphicsCommandList* m_CommandList;
        ID3D12Fence*               m_Fence;
    };

    struct DX12PendingBufferUpload
    {
        ID3D12Resource*       m_Resource;
        uint32_t              m_Offset;
        uint32_t              m_DataSize;
        uint32_t              m_BufferSize;
        uint32_t              m_DataOffset;
        D3D12_RESOURCE_STATES m_StateBefore;
        D3D12_RESOURCE_STATES m_StateAfter;
    };

    // Native state is valid only for the current command-list recording.
    struct DX12DrawState
    {
        DX12Pipeline                m_Pipeline;
        ID3D12RootSignature*        m_GraphicsRoot;
        ID3D12RootSignature*        m_ComputeRoot;
        D3D12_GPU_DESCRIPTOR_HANDLE m_GraphicsTables[64];
        D3D12_GPU_DESCRIPTOR_HANDLE m_ComputeTables[64];
        D3D12_VERTEX_BUFFER_VIEW    m_VertexViews[MAX_VERTEX_BUFFERS];
        D3D12_INDEX_BUFFER_VIEW     m_IndexView;
        D3D_PRIMITIVE_TOPOLOGY      m_Topology;
        uint32_t                    m_VertexCount;
        uint32_t                    m_StencilReference;
        bool                        m_StencilValid;
    };

    struct DX12PipelineKey
    {
        PipelineState        m_State;
        dmhash_t             m_ProgramHash;
        ID3D12RootSignature* m_Root;
        uint32_t             m_RenderTargetId;
        DXGI_FORMAT          m_DepthFormat;
        DXGI_SAMPLE_DESC     m_Samples;
        DXGI_FORMAT          m_ColorFormats[MAX_BUFFER_COLOR_ATTACHMENTS];
        dmhash_t             m_VertexHashes[MAX_VERTEX_BUFFERS];
        uint32_t             m_VertexCount;
        float                m_OffsetFactor;
        float                m_OffsetUnits;
        uint32_t             m_Reserved; // The pipeline key is hashed and compared byte for byte.
    };

    struct DX12Context
    {
        GraphicsContext                    m_BaseContext;
        DX12DrawState                      m_DrawState;
        DX12PipelineKey                    m_LastPipelineKey;
        DX12Pipeline                       m_LastPipeline;
        dmArray<DX12PendingBufferUpload>   m_PendingBufferUploads;
        dmArray<uint8_t>                   m_PendingBufferData;
        ID3D12Device*                      m_Device;

#if defined(DM_PLATFORM_XBOX)
        DX12VendorContext                  m_VendorContext;
#else
        IDXGISwapChain3*                   m_SwapChain;
        ID3D12Debug*                       m_DebugInterface;
#endif
        ID3D12CommandQueue*                m_CommandQueue;
        ID3D12DescriptorHeap*              m_RtvDescriptorHeap;
        ID3D12DescriptorHeap*              m_DsvDescriptorHeap;
        ID3D12GraphicsCommandList*         m_CommandList;
        ID3D12CommandSignature*            m_DrawIndexedSignature;
        ID3D12Resource*                    m_PendingReadback;
        ID3D12CommandAllocator*            m_PendingReadbackAllocator;
        HANDLE                             m_FenceEvent;
        DX12FrameResource                  m_FrameResources[MAX_FRAMEBUFFERS];
        CD3DX12_CPU_DESCRIPTOR_HANDLE      m_RtvHandle;
        CD3DX12_CPU_DESCRIPTOR_HANDLE      m_DsvHandle;

        DX12PipelineCache                  m_PipelineCache;
        PipelineState                      m_PipelineState;
        float                              m_PolygonOffsetFactor;
        float                              m_PolygonOffsetUnits;

        dmArray<DX12TextureSampler>        m_TextureSamplers;
        uint32_t                           m_FallbackSamplerIndex;

        HRenderTarget                      m_MainRenderTarget;
        VertexDeclaration                  m_MainVertexDeclaration[MAX_VERTEX_BUFFERS];
        dmArray<VertexDeclaration::Stream> m_MainVertexDeclarationStreams[MAX_VERTEX_BUFFERS];

        HRenderTarget                      m_CurrentRenderTarget;
        DX12ShaderProgram*                 m_CurrentProgram;
        DX12Pipeline*                      m_CurrentPipeline;
        DX12VertexBuffer*                  m_CurrentVertexBuffer[MAX_VERTEX_BUFFERS];
        // Original handles identify bindings; current declarations are shader-filtered copies.
        HVertexDeclaration                 m_EnabledVertexDeclarations[MAX_VERTEX_BUFFERS];
        VertexDeclaration*                 m_CurrentVertexDeclaration[MAX_VERTEX_BUFFERS];
        uint32_t                           m_CurrentVertexBufferOffset[MAX_VERTEX_BUFFERS];
        HTexture                           m_CurrentTextures[DM_MAX_TEXTURE_UNITS];
        DX12UniformBuffer*                 m_CurrentUniformBuffers[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT];
        DX12StorageBuffer*                 m_CurrentStorageBuffers[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT];
        DX12Viewport                       m_CurrentViewport;

        uint32_t                           m_CurrentFrameIndex;
        uint32_t                           m_BackBufferWidth;
        uint32_t                           m_BackBufferHeight;
        uint32_t                           m_RtvDescriptorSize;
        uint32_t                           m_DsvDescriptorSize;
        uint32_t                           m_SwapInterval;
        uint32_t                           m_NumFramesInFlight    : 2;
        uint32_t                           m_FrameBegun           : 1;
        uint32_t                           m_CullFaceChanged      : 1;
        uint32_t                           m_ViewportChanged      : 1;
        uint32_t                           m_UseValidationLayers  : 1;
        uint32_t                           m_AllowTearing         : 1;
        uint32_t                           m_MSAASampleCount      : 8;
    };

    // Call only after a successful queue signal. Event registration can fail while the GPU is still working.
    template <typename TFence>
    bool WaitForDX12Fence(TFence* fence, uint64_t value)
    {
        const HRESULT hr = fence->SetEventOnCompletion(value, NULL);
        if (FAILED(hr))
        {
            dmLogWarning("Cannot register the DX12 fence wait (0x%08x). Checking completion directly.", hr);
        }

        uint64_t completed = fence->GetCompletedValue();
        while (completed < value)
        {
            dmTime::Sleep(1000);
            completed = fence->GetCompletedValue();
        }

        // Device removal ends the wait without making the copy readable.
        return completed != UINT64_MAX;
    }

    bool            CommonInitialize(DX12Context* context);
    void            SetupSupportedTextureFormats(DX12Context* context);
    void            SetupIndirectDraw(DX12Context* context);
    bool            WaitForDX12Idle(DX12Context* context);
    void            ResizeSwapChain(DX12Context* context, uint32_t width, uint32_t height);
    int32_t         CreateTextureSampler(DX12Context* context, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, uint8_t maxLod, float max_anisotropy);
    void            FlushResourcesToDestroy(DX12FrameResource& current_frame_resource);
    void            SyncronizeFrame(DX12Context* context);; // wait for gpu to finish
    void            SetupMainRenderTarget(DX12Context* context, DXGI_SAMPLE_DESC sample_desc);
    HRESULT         CreateShaderModule(DX12Context* context, const char* target, void* data, uint32_t data_size, DX12ShaderModule* shader);

    bool            DX12IsSupported();
    DXGI_FORMAT     DX12GetBackBufferFormat();

    DX12Context*    DX12NativeCreate(const struct ContextParams& params);
    bool            DX12NativeInitialize(DX12Context* context);
    void            DX12DestroyContextResources(DX12Context* context);
    void            FlushPendingBufferUploads(DX12Context* context);
    void            DX12NativeDestroy(DX12Context* context);
    void            DX12NativeBeginFrame(DX12Context* context);
    void            DX12NativeEndFrame(DX12Context* context);

    void            InitializeTextureResourceStates(ID3D12Device* device, DX12Texture* texture, D3D12_RESOURCE_STATES state);
    void            TransitionTexture(ID3D12GraphicsCommandList* commands, DX12Texture* texture, D3D12_RESOURCE_STATES state, uint32_t first = 0, uint32_t count = 0xffffffff);
    D3D12_DEPTH_STENCIL_DESC GetDepthStencilState(const PipelineState& state);

    void            DebugPrintRootSignature(const void* blob_ptr, size_t blob_size);

    #define CHECK_HR_ERROR(result) \
    { \
        if(g_DX12Context->m_BaseContext.m_VerifyGraphicsCalls && FAILED(result)) { \
            char msg[256]; \
            char buffer[1024]; \
            dmLog::HResultToString(result, msg, sizeof(msg)); \
            dmSnPrintf(buffer, sizeof(buffer), "DX Error (%s:%s:%d) hr: 0x%08x code: %d : '%s'\n", __FILE__, __FUNCTION__, __LINE__, result, HRESULT_CODE(result), msg); \
            dmLogError(buffer); \
            OutputDebugStringA(buffer); \
            if (result == 0x887a0005 && g_DX12Context->m_Device) { \
                HRESULT reason = g_DX12Context->m_Device->GetDeviceRemovedReason(); \
                dmLog::HResultToString(reason, msg, sizeof(msg)); \
                dmSnPrintf(buffer, sizeof(buffer), "  Reason: hr: 0x%08x code: %d : '%s'\n", reason, HRESULT_CODE(reason), msg); \
                dmLogError(buffer); \
                OutputDebugStringA(buffer); \
            } \
            __debugbreak(); \
            assert(0); \
        } \
    }

    #define OUTPUT_HRESULT(result) \
    { \
        char msg[256]; \
        dmLog::HResultToString(result, msg, sizeof(msg)); \
        dmLogError("%s:%s:%d: hr: 0x%08x code: %d : %s", __FILE__, __FUNCTION__, __LINE__, result, HRESULT_CODE(result), msg); \
    }

}

#endif // DM_GRAPHICS_DX12_PRIVATE_H
