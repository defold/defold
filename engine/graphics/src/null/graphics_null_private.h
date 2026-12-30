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

#ifndef GRAPHICS_DEVICE_NULL
#define GRAPHICS_DEVICE_NULL

#include <dmsdk/dlib/vmath.h>
#include <dlib/opaque_handle_container.h>

#include "../graphics_private.h"

namespace dmGraphics
{
    const static uint32_t MAX_TEXTURE_COUNT = 32;

    struct TextureSampler
    {
        TextureFilter m_MinFilter;
        TextureFilter m_MagFilter;
        TextureWrap   m_UWrap;
        TextureWrap   m_VWrap;
        TextureWrap   m_WWrap;
        float         m_Anisotropy;
    };

    struct NullTexture
    {
        Texture      m_Base;
        void*            m_Data;
        uint32_t         m_UploadSize;
        uint8_t          m_UploadMip;
        TextureSampler   m_Sampler;
        int32_t*         m_LastBoundUnit; // testing
        uint32_t         m_GpuGeneration; // testing: matches NullContext::m_GpuGeneration while the GPU object is valid
        uint16_t         m_AllocatedMipMapMask; // Mips defined by full uploads, like OpenGL.
    };

    struct VertexStreamBuffer
    {
        const void* m_Source;
        void* m_Buffer;
        uint16_t m_Size;
        uint16_t m_Stride;
    };

    typedef dmArray<VertexStreamBuffer> VertexStreamBufferList;

    struct FrameBuffer
    {
        void*       m_ColorBuffer[MAX_BUFFER_COLOR_ATTACHMENTS];
        void*       m_DepthBuffer;
        void*       m_StencilBuffer;
        void*       m_DepthTextureBuffer;
        void*       m_StencilTextureBuffer;

        uint32_t    m_ColorBufferSize[MAX_BUFFER_COLOR_ATTACHMENTS];
        uint32_t    m_DepthBufferSize;
        uint32_t    m_StencilBufferSize;
        uint32_t    m_DepthTextureBufferSize;
        uint32_t    m_StencilTextureBufferSize;
    };

    struct VertexBuffer
    {
        Buffer   m_Base;
        char*    m_Buffer;
        char*    m_Copy;
        uint32_t m_GpuGeneration; // testing, see NullTexture::m_GpuGeneration
        uint32_t m_DataSetCount; // Testing: full-buffer uploads, excluding creation.
        uint64_t m_DataSetBytes;
        uint32_t m_SubDataSetCount; // Testing: uploads to buffer ranges.
        uint64_t m_SubDataSetBytes;
    };

    struct IndexBuffer
    {
        Buffer   m_Base;
        char*    m_Buffer;
        char*    m_Copy;
        uint32_t m_GpuGeneration; // testing, see NullTexture::m_GpuGeneration
    };

    struct NullRenderTarget
    {
        RenderTarget m_Base;
        FrameBuffer  m_FrameBuffer;
        uint32_t     m_GpuGeneration; // testing, see NullTexture::m_GpuGeneration
        FrameBuffer  m_CubeMapFrameBuffers[CUBEMAP_FACE_COUNT];
        // Retain attachment operations for render target creation tests.
        AttachmentOp m_ColorBufferLoadOps[MAX_BUFFER_COLOR_ATTACHMENTS];
        AttachmentOp m_ColorBufferStoreOps[MAX_BUFFER_COLOR_ATTACHMENTS];
    };

    struct NullShaderModule
    {
        char*                m_Data;
        ShaderDesc::Language m_Language;
    };

    struct NullUniformBuffer
    {
        UniformBuffer m_BaseUniformBuffer;
        uint8_t*      m_Buffer;
        uint32_t      m_BufferSize;
        uint8_t       m_UsedInDraw : 1;
    };

    struct NullStorageBuffer
    {
        StorageBuffer m_Base;
        uint8_t*      m_Buffer;
    };

    struct NullProgram
    {
        Program                    m_BaseProgram;
        NullShaderModule*          m_VP;
        NullShaderModule*          m_FP;
        NullShaderModule*          m_Compute;
        uint8_t*                   m_UniformData;
        uint32_t                   m_UniformDataSize;
        dmArray<NullUniformBuffer> m_UniformBuffers;
        ShaderDesc::Language       m_Language;
        uint32_t                   m_GpuGeneration; // testing, see NullTexture::m_GpuGeneration
    };

    static const uint32_t UNIFORM_BUFFERS_ALIGNMENT = 4;

    struct NullContext
    {
        NullContext(const ContextParams& params);

        GraphicsContext                    m_BaseContext;
        HJobContext                        m_JobContext;

        SetTextureAsyncState               m_SetTextureAsyncState;
        dmArray<HTexture>                  m_AsyncDeleteTextures;
        VertexStreamBufferList             m_VertexStreams[MAX_VERTEX_BUFFERS];

        HVertexDeclaration                 m_VertexDeclarations[MAX_VERTEX_BUFFERS];
        TextureSampler                     m_Samplers[MAX_TEXTURE_COUNT];
        HTexture                           m_Textures[MAX_TEXTURE_COUNT];
        HVertexBuffer                      m_VertexBuffers[MAX_VERTEX_BUFFERS];
        NullUniformBuffer*                 m_UniformBuffers[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT];
        NullStorageBuffer*                 m_StorageBuffers[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT];
        FrameBuffer                        m_MainFrameBuffer;
        FrameBuffer*                       m_CurrentFrameBuffer;
        NullProgram*                       m_Program;
        PipelineState                      m_PipelineState;
        dmArray<uint8_t>                   m_PerDrawUniformData;

        int32_t                            m_ScissorRect[4];
        uint32_t                           m_TextureUnit;
        // testing: incremented by InvalidateGraphicsHandles to simulate WebGL context loss; an asset
        // is considered GPU-valid while its m_GpuGeneration equals this value.
        uint32_t                           m_GpuGeneration;
        // testing: returned once by PollContextEvent, to simulate an adapter detected context event
        ContextEvent                       m_PendingContextEvent;
        // Only use for testing
        uint32_t                           m_BeginFrameCount;
        uint32_t                           m_FlipCount;
        uint32_t                           m_AsyncProcessingSupport : 1;
        uint32_t                           m_UseAsyncTextureLoad    : 1;
        uint32_t                           m_RequestWindowClose     : 1;
        uint32_t                           m_FailVertexBufferCreation : 1;
        uint32_t                           m_FailIndexBufferCreation  : 1;
        uint32_t                           m_Disable32BitIndices      : 1;
    };
}

#endif // __GRAPHICS_DEVICE_NULL__
