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
#include <assert.h>
#include <dmsdk/dlib/vmath.h>

#include <dlib/array.h>
#include <dlib/dstrings.h>
#include <dlib/log.h>
#include <dlib/math.h>
#include <dlib/memory.h>
#include <dlib/thread.h>
#include <dlib/hash.h>

#include <platform/window.hpp>

#include "../graphics_private.h"
#include "../graphics_native.h"
#include "../graphics_adapter.h"
#include "graphics_null_private.h"
#include <dmsdk/dlib/atomic.h>

uint64_t g_DrawCount = 0;
uint64_t g_Flipped = 0;

// Used only for tests
bool g_ForceFragmentReloadFail = false;
bool g_ForceVertexReloadFail = false;

namespace dmGraphics
{
    using namespace dmVMath;

    uint16_t TYPE_SIZE[] =
    {
        sizeof(char), // TYPE_BYTE
        sizeof(unsigned char), // TYPE_UNSIGNED_BYTE
        sizeof(short), // TYPE_SHORT
        sizeof(unsigned short), // TYPE_UNSIGNED_SHORT
        sizeof(int), // TYPE_INT
        sizeof(unsigned int), // TYPE_UNSIGNED_INT
        sizeof(float) // TYPE_FLOAT
    };

    static GraphicsAdapterFunctionTable NullRegisterFunctionTable();
    static bool                         NullIsSupported();
    static HContext                     NullGetContext();

    static GraphicsAdapter g_null_adapter(ADAPTER_FAMILY_NULL);
    static NullContext*    g_NullContext = 0x0;

    DM_REGISTER_GRAPHICS_ADAPTER(GraphicsAdapterNull, &g_null_adapter, NullIsSupported, NullRegisterFunctionTable, NullGetContext, ADAPTER_FAMILY_PRIORITY_NULL);

    static bool NullInitialize(HContext context, const ContextParams& params);
    static void PostDeleteTextures(NullContext* context, bool force_delete);

    static void NullFinalize()
    {
        // nop
    }

    NullContext::NullContext(const ContextParams& params)
    {
        memset(this, 0, sizeof(*this));
        m_GpuGeneration = 1; // testing: assets created/uploaded at this generation are GPU-valid
        m_BaseContext.m_DefaultTextureMinFilter = params.m_DefaultTextureMinFilter;
        m_BaseContext.m_DefaultTextureMagFilter = params.m_DefaultTextureMagFilter;
        m_BaseContext.m_Width                   = params.m_Width;
        m_BaseContext.m_Height                  = params.m_Height;
        m_BaseContext.m_Window                  = params.m_Window;
        m_BaseContext.m_DisableDepthStencil     = params.m_DisableDepthStencil;
        m_BaseContext.m_PrintDeviceInfo         = params.m_PrintDeviceInfo;
        m_JobContext              = params.m_JobContext;

        // We need to have some sort of valid default filtering
        if (m_BaseContext.m_DefaultTextureMinFilter == TEXTURE_FILTER_DEFAULT)
            m_BaseContext.m_DefaultTextureMinFilter = TEXTURE_FILTER_LINEAR;
        if (m_BaseContext.m_DefaultTextureMagFilter == TEXTURE_FILTER_DEFAULT)
            m_BaseContext.m_DefaultTextureMagFilter = TEXTURE_FILTER_LINEAR;

        for (int i = 0; i < MAX_TEXTURE_COUNT; ++i)
        {
            m_Samplers[i].m_MinFilter = m_BaseContext.m_DefaultTextureMinFilter;
            m_Samplers[i].m_MagFilter = m_BaseContext.m_DefaultTextureMagFilter;
        }

        assert(dmPlatform::GetWindowStateParam(m_BaseContext.m_Window, WINDOW_STATE_OPENED));

        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_LUMINANCE;
        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_LUMINANCE_ALPHA;
        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB;
        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA;
        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB_16BPP;
        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_16BPP;
        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB_ETC1;
        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA32F;
        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA16F;
        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_R32UI;
        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA32UI;

        // Synthetic limits for the null adapter — these are not queried from any
        // hardware, just generous defaults that roughly mirror Vulkan / D3D12
        // Feature Level 11_0 guarantees so test code can assume a baseline
        // modern profile.
        GraphicsContextLimits& limits = m_BaseContext.m_Limits;
        limits.m_MaxTextureSize2D                = 16384;
        limits.m_MaxTextureSize3D                = 2048;
        limits.m_MaxTextureSizeCube              = 16384;
        limits.m_MaxTextureArrayLayers           = 2048;

        limits.m_MaxFramebufferWidth             = 16384;
        limits.m_MaxFramebufferHeight            = 16384;
        limits.m_MaxColorAttachments             = 8;

        limits.m_MaxSamplersPerStage             = 16;
        limits.m_MaxTexturesPerStage             = 32;
        limits.m_MaxStorageBuffersPerStage       = MAX_BINDINGS_PER_SET_COUNT;
        limits.m_MaxVertexAttributes             = 16;
        limits.m_MaxVertexBuffers                = 16;

        limits.m_MaxComputeWorkgroupSizeX        = 1024;
        limits.m_MaxComputeWorkgroupSizeY        = 1024;
        limits.m_MaxComputeWorkgroupSizeZ        = 64;
        limits.m_MaxComputeWorkgroupInvocations  = 1024;
        limits.m_MaxComputeSharedMemorySize      = 32 * 1024;

        limits.m_MaxUniformBufferRange           = 64 * 1024;
        limits.m_MaxStorageBufferRange           = 128ull * 1024 * 1024;

        m_BaseContext.m_AdapterVersionMajor = 0;
        m_BaseContext.m_AdapterVersionMinor = 0;
    }

    static HContext NullNewContext(const ContextParams& params)
    {
        if (!g_NullContext)
        {
            g_NullContext = new NullContext(params);

            if (NullInitialize((HContext) g_NullContext, params))
            {
                return (HContext) g_NullContext;
            }

            DeleteContext((HContext) g_NullContext);
        }
        return 0x0;
    }

    static bool NullIsSupported()
    {
        return true;
    }

    static HContext NullGetContext()
    {
        return (HContext) g_NullContext;
    }

    static void NullDeleteContext(HContext _context)
    {
        assert(_context);
        if (g_NullContext)
        {
            NullContext* context = (NullContext*) _context;

            if (context->m_BaseContext.m_AssetHandleContainerMutex)
            {
                dmMutex::Delete(context->m_BaseContext.m_AssetHandleContainerMutex);
            }

            ResetSetTextureAsyncState(context->m_SetTextureAsyncState);
            delete (NullContext*) context;
            g_NullContext = 0x0;
        }
    }

    static void AllocateMainFrameBuffer(NullContext* context, uint32_t buffer_size)
    {
        FrameBuffer& main = context->m_MainFrameBuffer;
        main.m_ColorBuffer[0]     = new char[buffer_size];
        main.m_ColorBufferSize[0] = buffer_size;
        if (!context->m_BaseContext.m_DisableDepthStencil)
        {
            main.m_DepthBuffer       = new char[buffer_size];
            main.m_DepthBufferSize   = buffer_size;
            main.m_StencilBuffer     = new char[buffer_size];
            main.m_StencilBufferSize = buffer_size;
        }
    }

    static bool NullInitialize(HContext _context, const ContextParams& params)
    {
        assert(_context);

        NullContext* context = (NullContext*) _context;
        uint32_t buffer_size = 4 * dmPlatform::GetWindowWidth(context->m_BaseContext.m_Window) * dmPlatform::GetWindowHeight(context->m_BaseContext.m_Window);

        AllocateMainFrameBuffer(context, buffer_size);
        context->m_CurrentFrameBuffer                   = &context->m_MainFrameBuffer;
        context->m_Program                              = 0x0;
        context->m_PipelineState                        = GetDefaultPipelineState();
        context->m_AsyncProcessingSupport               = context->m_JobContext && dmThread::PlatformHasThreadSupport();

        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_MULTI_TARGET_RENDERING);
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_TEXTURE_ARRAY);
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_COMPUTE_SHADER);
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_STORAGE_BUFFER);
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_UNIFORM_BUFFER);
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_INSTANCING);
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_3D_TEXTURES);
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_BLEND_EQUATION_MIN_MAX);

        if (context->m_AsyncProcessingSupport)
        {
            context->m_BaseContext.m_AssetHandleContainerMutex = dmMutex::New();
            InitializeSetTextureAsyncState(context->m_SetTextureAsyncState);
        }

        if (context->m_BaseContext.m_PrintDeviceInfo)
        {
            dmLogInfo("Device: null");
        }

        SetSwapInterval((HContext) context, params.m_SwapInterval);

        return true;
    }

    static void NullCloseWindow(HContext _context)
    {
        assert(_context);
        NullContext* context = (NullContext*) _context;

        if (dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED))
        {
            PostDeleteTextures(context, true);
            FrameBuffer& main = context->m_MainFrameBuffer;
            delete [] (char*)main.m_ColorBuffer[0];
            delete [] (char*)main.m_DepthBuffer;
            delete [] (char*)main.m_StencilBuffer;
            context->m_BaseContext.m_Width = 0;
            context->m_BaseContext.m_Height = 0;
            dmPlatform::CloseWindow(context->m_BaseContext.m_Window);
        }
    }

    static void NullRunApplicationLoop(void* user_data, WindowStepMethod step_method, WindowIsRunning is_running)
    {
        while (0 != is_running(user_data))
        {
            step_method(user_data);
        }
    }

    static HWindow NullGetWindow(HContext _context)
    {
        NullContext* context = (NullContext*) _context;
        return context->m_BaseContext.m_Window;
    }

    static uint32_t NullGetDisplayDpi(HContext context)
    {
        assert(context);
        return 0;
    }

    static void NullSetWindowSize(HContext _context, uint32_t width, uint32_t height)
    {
        assert(_context);
        NullContext* context = (NullContext*) _context;
        if (dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED))
        {
            FrameBuffer& main = context->m_MainFrameBuffer;
            delete [] (char*)main.m_ColorBuffer[0];
            delete [] (char*)main.m_DepthBuffer;
            delete [] (char*)main.m_StencilBuffer;
            context->m_BaseContext.m_Width = width;
            context->m_BaseContext.m_Height = height;
            uint32_t buffer_size = 4 * width * height;
            AllocateMainFrameBuffer(context, buffer_size);

            dmPlatform::SetWindowSize(context->m_BaseContext.m_Window, width, height);
        }
    }

    static void NullResizeWindow(HContext _context, uint32_t width, uint32_t height)
    {
        assert(_context);
        NullContext* context = (NullContext*) _context;
        if (dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED))
        {
            dmPlatform::SetWindowSize(context->m_BaseContext.m_Window, width, height);
        }
    }

    static void NullClear(HContext _context, uint32_t flags, uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha, float depth, uint32_t stencil)
    {
        assert(_context);

        NullContext* context = (NullContext*) _context;

        BufferType color_buffer_flags[] = {
            BUFFER_TYPE_COLOR0_BIT,
            BUFFER_TYPE_COLOR1_BIT,
            BUFFER_TYPE_COLOR2_BIT,
            BUFFER_TYPE_COLOR3_BIT,
        };

        for (int i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (flags & color_buffer_flags[i])
            {
                uint32_t color = (red << 24) | (green << 16) | (blue << 8) | alpha;
                uint32_t* buffer = (uint32_t*)context->m_CurrentFrameBuffer->m_ColorBuffer[i];
                uint32_t count = context->m_CurrentFrameBuffer->m_ColorBufferSize[i] / sizeof(uint32_t);
                for (uint32_t i = 0; i < count; ++i)
                    buffer[i] = color;
            }
        }

        if (flags & dmGraphics::BUFFER_TYPE_DEPTH_BIT)
        {
            if (context->m_CurrentFrameBuffer->m_DepthTextureBuffer)
            {
                float* buffer = (float*)context->m_CurrentFrameBuffer->m_DepthTextureBuffer;
                uint32_t count = context->m_CurrentFrameBuffer->m_DepthTextureBufferSize / sizeof(uint32_t);
                for (uint32_t i = 0; i < count; ++i)
                    buffer[i] = depth;
            }
            else
            {
                float* buffer = (float*)context->m_CurrentFrameBuffer->m_DepthBuffer;
                uint32_t count = context->m_CurrentFrameBuffer->m_DepthBufferSize / sizeof(uint32_t);
                for (uint32_t i = 0; i < count; ++i)
                    buffer[i] = depth;
            }
        }

        if (flags & dmGraphics::BUFFER_TYPE_STENCIL_BIT)
        {
            if (context->m_CurrentFrameBuffer->m_StencilTextureBuffer)
            {
                uint32_t* buffer = (uint32_t*)context->m_CurrentFrameBuffer->m_StencilTextureBuffer;
                uint32_t count = context->m_CurrentFrameBuffer->m_StencilTextureBufferSize / sizeof(uint32_t);
                for (uint32_t i = 0; i < count; ++i)
                    buffer[i] = stencil;
            }
            else
            {
                uint32_t* buffer = (uint32_t*)context->m_CurrentFrameBuffer->m_StencilBuffer;
                uint32_t count = context->m_CurrentFrameBuffer->m_StencilBufferSize / sizeof(uint32_t);
                for (uint32_t i = 0; i < count; ++i)
                    buffer[i] = stencil;
            }
        }
    }

    static void NullBeginFrame(HContext context)
    {
        ++((NullContext*)context)->m_BeginFrameCount;
    }

    static void NullFlip(HContext _context)
    {
        NullContext* context = (NullContext*) _context;
        ++context->m_FlipCount;
        PostDeleteTextures(context, false);

        // Mimick glfw
        if (context->m_RequestWindowClose)
        {
            if (dmPlatform::TriggerCloseCallback(context->m_BaseContext.m_Window))
            {
                CloseWindow((HContext) context);
            }
        }

        g_Flipped = 1;
    }

    #define NATIVE_HANDLE_IMPL(return_type, func_name) return_type GetNative##func_name() { return NULL; }

    NATIVE_HANDLE_IMPL(id, iOSUIWindow);
    NATIVE_HANDLE_IMPL(id, iOSUIView);
    NATIVE_HANDLE_IMPL(id, iOSEAGLContext);
    NATIVE_HANDLE_IMPL(id, OSXNSWindow);
    NATIVE_HANDLE_IMPL(id, OSXNSView);
    NATIVE_HANDLE_IMPL(id, OSXNSOpenGLContext);
    NATIVE_HANDLE_IMPL(HWND, WindowsHWND);
    NATIVE_HANDLE_IMPL(HGLRC, WindowsHGLRC);
    NATIVE_HANDLE_IMPL(EGLContext, AndroidEGLContext);
    NATIVE_HANDLE_IMPL(EGLSurface, AndroidEGLSurface);
    NATIVE_HANDLE_IMPL(JavaVM*, AndroidJavaVM);
    NATIVE_HANDLE_IMPL(jobject, AndroidActivity);
    NATIVE_HANDLE_IMPL(android_app*, AndroidApp);
    NATIVE_HANDLE_IMPL(Window, X11Window);
    NATIVE_HANDLE_IMPL(GLXContext, X11GLXContext);

    #undef NATIVE_HANDLE_IMPL

    static HUniformBuffer NullNewUniformBuffer(HContext _context, UniformBufferLayout layout, uint32_t size)
    {
        NullUniformBuffer* ubo                  = new NullUniformBuffer();
        ubo->m_BaseUniformBuffer.m_Layout       = layout;
        ubo->m_BaseUniformBuffer.m_Size         = size;
        ubo->m_BaseUniformBuffer.m_BoundSet     = UNUSED_BINDING_OR_SET;
        ubo->m_BaseUniformBuffer.m_BoundBinding = UNUSED_BINDING_OR_SET;
        ubo->m_Buffer                           = new uint8_t[size];
        ubo->m_BufferSize                       = size;
        return (HUniformBuffer) ubo;
    }

    static void NullSetUniformBuffer(HContext context, HUniformBuffer uniform_buffer, uint32_t offset, uint32_t size, const void* data)
    {
        NullUniformBuffer* ubo = (NullUniformBuffer*) uniform_buffer;
        assert(offset + size <= ubo->m_BaseUniformBuffer.m_Size);
        memcpy(ubo->m_Buffer + offset, data, size);
    }

    static void NullDisableUniformBuffer(HContext _context, HUniformBuffer uniform_buffer)
    {
        NullContext* context = (NullContext*)_context;
        NullUniformBuffer* ubo = (NullUniformBuffer*) uniform_buffer;

        for (uint32_t set = 0; set < MAX_SET_COUNT; ++set)
        {
            for (uint32_t binding = 0; binding < MAX_BINDINGS_PER_SET_COUNT; ++binding)
            {
                if (context->m_UniformBuffers[set][binding] == ubo)
                {
                    context->m_UniformBuffers[set][binding] = 0;
                }
            }
        }

        ubo->m_BaseUniformBuffer.m_BoundSet     = UNUSED_BINDING_OR_SET;
        ubo->m_BaseUniformBuffer.m_BoundBinding = UNUSED_BINDING_OR_SET;
    }

    static void NullEnableUniformBuffer(HContext _context, HUniformBuffer uniform_buffer, uint32_t binding, uint32_t set)
    {
        NullContext* context = (NullContext*)_context;
        NullUniformBuffer* ubo = (NullUniformBuffer*) uniform_buffer;

        ubo->m_BaseUniformBuffer.m_BoundBinding = binding;
        ubo->m_BaseUniformBuffer.m_BoundSet     = set;

        context->m_UniformBuffers[set][binding] = ubo;
    }

    static void NullDeleteUniformBuffer(HContext _context, HUniformBuffer uniform_buffer)
    {
        NullUniformBuffer* ubo = (NullUniformBuffer*) uniform_buffer;

        NullDisableUniformBuffer(_context, uniform_buffer);
        delete[] ubo->m_Buffer;
        delete ubo;
    }

    static HStorageBuffer NullNewStorageBuffer(HContext _context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        NullStorageBuffer* buffer = new NullStorageBuffer();
        buffer->m_Base.m_Size = size;
        buffer->m_Base.m_Usage = buffer_usage;
        buffer->m_Buffer = new uint8_t[size];

        if (data)
        {
            memcpy(buffer->m_Buffer, data, size);
        }
        else
        {
            memset(buffer->m_Buffer, 0, size);
        }
        return (HStorageBuffer) buffer;
    }

    static void NullDisableStorageBuffer(HContext _context, HStorageBuffer storage_buffer)
    {
        NullContext* context = (NullContext*) _context;
        NullStorageBuffer* buffer = (NullStorageBuffer*) storage_buffer;
        for (uint32_t set = 0; set < MAX_SET_COUNT; ++set)
        {
            for (uint32_t binding = 0; binding < MAX_BINDINGS_PER_SET_COUNT; ++binding)
            {
                if (context->m_StorageBuffers[set][binding] == buffer)
                {
                    context->m_StorageBuffers[set][binding] = 0;
                }
            }
        }
    }

    static void NullDeleteStorageBuffer(HContext _context, HStorageBuffer storage_buffer)
    {
        NullStorageBuffer* buffer = (NullStorageBuffer*) storage_buffer;
        NullDisableStorageBuffer(_context, storage_buffer);
        delete[] buffer->m_Buffer;
        delete buffer;
    }

    static void NullSetStorageBufferData(HContext _context, HStorageBuffer storage_buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        NullStorageBuffer* buffer = (NullStorageBuffer*) storage_buffer;
        if (size != buffer->m_Base.m_Size)
        {
            delete[] buffer->m_Buffer;
            buffer->m_Buffer = new uint8_t[size];
            buffer->m_Base.m_Size = size;
        }
        buffer->m_Base.m_Usage = buffer_usage;
        if (data)
        {
            memcpy(buffer->m_Buffer, data, size);
        }
        else
        {
            memset(buffer->m_Buffer, 0, size);
        }
    }

    static void NullSetStorageBufferSubData(HContext _context, HStorageBuffer storage_buffer, uint32_t offset, uint32_t size, const void* data)
    {
        NullStorageBuffer* buffer = (NullStorageBuffer*) storage_buffer;
        assert(offset + size <= buffer->m_Base.m_Size);
        memcpy(buffer->m_Buffer + offset, data, size);
    }

    static uint32_t NullGetStorageBufferSize(HContext _context, HStorageBuffer storage_buffer)
    {
        return ((NullStorageBuffer*) storage_buffer)->m_Base.m_Size;
    }

    static void NullEnableStorageBuffer(HContext _context, HStorageBuffer storage_buffer, uint32_t binding, uint32_t set)
    {
        assert(set < MAX_SET_COUNT && binding < MAX_BINDINGS_PER_SET_COUNT);
        ((NullContext*) _context)->m_StorageBuffers[set][binding] = (NullStorageBuffer*) storage_buffer;
    }

    static HVertexBuffer NullNewVertexBuffer(HContext context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        if (((NullContext*)context)->m_FailVertexBufferCreation)
        {
            return 0;
        }

        char* buffer;
        if (dmMemory::AlignedMalloc((void**)&buffer, alignof(Vector4), size ? size : 1) != dmMemory::RESULT_OK)
        {
            return 0;
        }

        VertexBuffer* vb = new VertexBuffer();
        vb->m_Buffer = buffer;
        vb->m_Copy = 0x0;
        vb->m_Base.m_Size = size;
        vb->m_GpuGeneration = g_NullContext->m_GpuGeneration;
        vb->m_DataSetCount = 0;
        vb->m_DataSetBytes = 0;
        vb->m_SubDataSetCount = 0;
        vb->m_SubDataSetBytes = 0;
        if (size > 0 && data != 0x0)
            memcpy(vb->m_Buffer, data, size);
        return (uintptr_t)vb;
    }

    static void NullDeleteVertexBuffer(HVertexBuffer buffer)
    {
        if (!buffer)
            return;
        VertexBuffer* vb = (VertexBuffer*)buffer;
        assert(vb->m_Copy == 0x0);
        dmMemory::AlignedFree(vb->m_Buffer);
        delete vb;
    }

    static void NullSetVertexBufferData(HVertexBuffer buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        VertexBuffer* vb = (VertexBuffer*)buffer;
        assert(vb->m_Copy == 0x0);
        char* new_buffer;
        if (dmMemory::AlignedMalloc((void**)&new_buffer, alignof(Vector4), size ? size : 1) != dmMemory::RESULT_OK)
        {
            return;
        }

        if (data)
        {
            memcpy(new_buffer, data, size);
        }

        ++vb->m_DataSetCount;
        vb->m_DataSetBytes += size;
        dmMemory::AlignedFree(vb->m_Buffer);
        vb->m_Buffer = new_buffer;
        vb->m_Base.m_Size = size;
        vb->m_GpuGeneration = g_NullContext->m_GpuGeneration; // re-uploading data revalidates the GPU object
    }

    static void NullSetVertexBufferSubData(HVertexBuffer buffer, uint32_t offset, uint32_t size, const void* data)
    {
        VertexBuffer* vb = (VertexBuffer*)buffer;
        ++vb->m_SubDataSetCount;
        vb->m_SubDataSetBytes += size;
        if (offset + size <= vb->m_Base.m_Size && data != 0x0)
            memcpy(&(vb->m_Buffer)[offset], data, size);
    }

    static uint32_t NullGetMaxElementsVertices(HContext context)
    {
        return 65536;
    }

    static HIndexBuffer NullNewIndexBuffer(HContext context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        if (((NullContext*)context)->m_FailIndexBufferCreation)
        {
            return 0;
        }
        IndexBuffer* ib = new IndexBuffer();
        ib->m_Buffer = new char[size];
        ib->m_Copy = 0x0;
        ib->m_Base.m_Size = size;
        ib->m_GpuGeneration = g_NullContext->m_GpuGeneration;
        if (size > 0 && data != 0x0)
            memcpy(ib->m_Buffer, data, size);
        return (uintptr_t)ib;
    }

    static void NullDeleteIndexBuffer(HIndexBuffer buffer)
    {
        if (!buffer)
            return;
        IndexBuffer* ib = (IndexBuffer*)buffer;
        assert(ib->m_Copy == 0x0);
        delete [] ib->m_Buffer;
        delete ib;
    }

    static void NullSetIndexBufferData(HIndexBuffer buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        if (!buffer)
            return;
        IndexBuffer* ib = (IndexBuffer*)buffer;
        assert(ib->m_Copy == 0x0);
        delete [] ib->m_Buffer;
        ib->m_Buffer = new char[size];
        ib->m_Base.m_Size = size;
        ib->m_GpuGeneration = g_NullContext->m_GpuGeneration; // re-uploading data revalidates the GPU object
        if (data != 0x0)
            memcpy(ib->m_Buffer, data, size);
    }

    static void NullSetIndexBufferSubData(HIndexBuffer buffer, uint32_t offset, uint32_t size, const void* data)
    {
        IndexBuffer* ib = (IndexBuffer*)buffer;
        if (offset + size <= ib->m_Base.m_Size && data != 0x0)
            memcpy(&(ib->m_Buffer)[offset], data, size);
    }

    static bool NullIsIndexBufferFormatSupported(HContext context, IndexBufferFormat format)
    {
        return format != INDEXBUFFER_FORMAT_32 || !((NullContext*)context)->m_Disable32BitIndices;
    }

    static uint32_t NullGetMaxElementsIndices(HContext context)
    {
        return 65536;
    }

    static HVertexDeclaration NullNewVertexDeclaration(HContext context, HVertexStreamDeclaration stream_declaration)
    {
        VertexDeclaration* vd = new VertexDeclaration;
        memset(vd, 0, sizeof(VertexDeclaration));
        if (stream_declaration)
        {
            uint32_t stream_count = stream_declaration->m_Streams.Size();
            vd->m_Streams = new VertexDeclaration::Stream[stream_count];

            for (uint32_t i=0; i<stream_count; i++)
            {
                VertexStream& stream = stream_declaration->m_Streams[i];
                vd->m_Streams[i].m_NameHash  = stream.m_NameHash;
                vd->m_Streams[i].m_Location  = -1;
                vd->m_Streams[i].m_Size      = stream.m_Size;
                vd->m_Streams[i].m_Type      = stream.m_Type;
                vd->m_Streams[i].m_Normalize = stream.m_Normalize;
                vd->m_Streams[i].m_Offset    = vd->m_Stride;
                vd->m_Streams[i].m_Reserved0 = 0;
                memset(vd->m_Streams[i].m_Reserved1, 0, sizeof(vd->m_Streams[i].m_Reserved1));

                vd->m_Stride += stream.m_Size * GetTypeSize(stream.m_Type);
            }
            vd->m_StreamCount = stream_count;
            vd->m_StepFunction = stream_declaration->m_StepFunction;
        }
        return vd;
    }

    static HVertexDeclaration NullNewVertexDeclarationStride(HContext context, HVertexStreamDeclaration stream_declaration, uint32_t stride)
    {
        HVertexDeclaration vertex_declaration = NullNewVertexDeclaration(context, stream_declaration);
        vertex_declaration->m_Stride = stride;
        return vertex_declaration;
    }

    static void EnableVertexStream(HContext _context, uint32_t binding_index, uint16_t stream, uint16_t size, Type type, uint16_t stride, const void* vertex_buffer)
    {
        assert(_context);
        assert(vertex_buffer);

        NullContext* context = (NullContext*) _context;

        VertexStreamBufferList& stream_list = context->m_VertexStreams[binding_index];

        if (stream >= stream_list.Size())
        {
            stream_list.SetCapacity(stream + 1);

            VertexStreamBuffer default_stream = {};
            uint32_t old_size = stream_list.Size();
            stream_list.SetSize(stream + 1);

            for (uint32_t i = old_size; i < stream_list.Size(); ++i)
            {
                stream_list[i] = default_stream;
            }
        }

        VertexStreamBuffer& s = stream_list[stream];
        assert(s.m_Source == 0x0);
        assert(s.m_Buffer == 0x0);
        s.m_Source = vertex_buffer;
        s.m_Size   = size * TYPE_SIZE[type - dmGraphics::TYPE_BYTE];
        s.m_Stride = stride;
    }

    static void DisableVertexStream(HContext context, uint32_t binding_index, uint16_t stream)
    {
        assert(context);
        VertexStreamBuffer& s = ((NullContext*) context)->m_VertexStreams[binding_index][stream];
        s.m_Size = 0;
        if (s.m_Buffer != 0x0)
        {
            delete [] (char*)s.m_Buffer;
            s.m_Buffer = 0x0;
        }
        s.m_Source = 0x0;
    }

    static void NullEnableVertexBuffer(HContext _context, HVertexBuffer vertex_buffer, uint32_t binding_index)
    {
        NullContext* context = (NullContext*) _context;
        context->m_VertexBuffers[binding_index] = vertex_buffer;
    }

    static void NullDisableVertexBuffer(HContext _context, HVertexBuffer vertex_buffer)
    {
        NullContext* context = (NullContext*) _context;

        for (int i = 0; i < MAX_VERTEX_BUFFERS; ++i)
        {
            if (context->m_VertexBuffers[i] == vertex_buffer)
            {
                context->m_VertexBuffers[i] = 0x0;
                break;
            }
        }
    }

    void EnableVertexDeclaration(HContext _context, HVertexDeclaration vertex_declaration, uint32_t binding_index)
    {
        assert(_context);
        assert(vertex_declaration);

        NullContext* context = (NullContext*) _context;

        VertexBuffer* vb = (VertexBuffer*) context->m_VertexBuffers[binding_index];
        assert(vb);

        uint16_t stride = 0;

        for (uint32_t i = 0; i < vertex_declaration->m_StreamCount; ++i)
        {
            stride += vertex_declaration->m_Streams[i].m_Size * TYPE_SIZE[vertex_declaration->m_Streams[i].m_Type - dmGraphics::TYPE_BYTE];
        }

        uint32_t offset = 0;
        for (uint16_t i = 0; i < vertex_declaration->m_StreamCount; ++i)
        {
            VertexDeclaration::Stream& stream = vertex_declaration->m_Streams[i];
            if (stream.m_Size > 0)
            {
                stream.m_Location = i;
                EnableVertexStream(_context, binding_index, i, stream.m_Size, stream.m_Type, stride, &vb->m_Buffer[offset]);
                offset += stream.m_Size * TYPE_SIZE[stream.m_Type - dmGraphics::TYPE_BYTE];
            }
        }

        context->m_VertexDeclarations[binding_index] = vertex_declaration;
    }

    static void NullEnableVertexDeclaration(HContext context, HVertexDeclaration vertex_declaration, uint32_t binding_index, uint32_t base_offset, HProgram program)
    {
        EnableVertexDeclaration(context, vertex_declaration, binding_index);
    }

    static void NullDisableVertexDeclaration(HContext _context, HVertexDeclaration vertex_declaration)
    {
        NullContext* context = (NullContext*) _context;
        assert(context);
        assert(vertex_declaration);

        int32_t binding_index = -1;

        for (int i = 0; i < MAX_VERTEX_BUFFERS; ++i)
        {
            if (context->m_VertexDeclarations[i] == vertex_declaration)
            {
                binding_index = i;
                break;
            }
        }

        if (binding_index == -1)
            return;

        for (uint32_t i = 0; i < vertex_declaration->m_StreamCount; ++i)
        {
            if (vertex_declaration->m_Streams[i].m_Size > 0)
            {
                DisableVertexStream(_context, binding_index, i);
            }
        }

        context->m_VertexDeclarations[binding_index] = 0;
    }

    static uint32_t GetIndex(Type type, HIndexBuffer ib, uint32_t index)
    {
        const void* index_buffer = ((IndexBuffer*) ib)->m_Buffer;

        if (type == dmGraphics::TYPE_UNSIGNED_SHORT)
        {
            return ((unsigned short*)index_buffer)[index/2];
        }
        else if (type == dmGraphics::TYPE_UNSIGNED_INT)
        {
            return ((unsigned int*)index_buffer)[index/4];
        }

        assert(0);
        return ~0;
    }

    static void DrawSetup(NullContext* context)
    {
        NullProgram* program = context->m_Program;

        if (!program || program->m_UniformBuffers.Size() == 0)
            return;

        if (context->m_PerDrawUniformData.Capacity() < program->m_UniformDataSize)
        {
            context->m_PerDrawUniformData.SetCapacity(program->m_UniformDataSize);
            context->m_PerDrawUniformData.SetSize(program->m_UniformDataSize);
        }
        memset(context->m_PerDrawUniformData.Begin(), 0, context->m_PerDrawUniformData.Size());

        // For tests: reset all UBOs before drawing
        for (int set = 0; set < MAX_SET_COUNT; ++set)
        {
            for (int binding = 0; binding < MAX_BINDINGS_PER_SET_COUNT; ++binding)
            {
                if (context->m_UniformBuffers[set][binding])
                {
                    context->m_UniformBuffers[set][binding]->m_UsedInDraw = 0;
                }
            }
        }

        for (int i = 0; i < program->m_UniformBuffers.Size(); ++i)
        {
            NullUniformBuffer* pgm_ubo = &program->m_UniformBuffers[i];
            NullUniformBuffer* bound_ubo = context->m_UniformBuffers[pgm_ubo->m_BaseUniformBuffer.m_BoundSet][pgm_ubo->m_BaseUniformBuffer.m_BoundBinding];
            ProgramResourceBinding& pgm_res = program->m_BaseProgram.m_ResourceBindings[pgm_ubo->m_BaseUniformBuffer.m_BoundSet][pgm_ubo->m_BaseUniformBuffer.m_BoundBinding];

            pgm_ubo->m_UsedInDraw = 0;

            uint8_t* write_to = context->m_PerDrawUniformData.Begin() + pgm_res.m_UniformBufferOffset;

            if (bound_ubo)
            {
                UniformBufferLayout* pgm_layout = (UniformBufferLayout*) pgm_res.m_BindingUserData;
                if (!IsUniformBufferLayoutCompatible(bound_ubo->m_BaseUniformBuffer.m_Layout, bound_ubo->m_BaseUniformBuffer.m_Size, *pgm_layout, pgm_res.m_Res->m_BindingInfo.m_BlockSize))
                {
                    dmLogWarning("Uniform buffer with hash %d has an incompatible layout with the currently bound program at the shader binding '%s' (hash=%d)",
                        bound_ubo->m_BaseUniformBuffer.m_Layout,
                        pgm_res.m_Res->m_Name,
                        *pgm_layout);

                    // Fallback to the scratch buffer uniform setup
                    NullDisableUniformBuffer((HContext) context, (HUniformBuffer) bound_ubo);
                    bound_ubo = 0;
                }
            }

            if (bound_ubo)
            {
                bound_ubo->m_UsedInDraw = 1;
                memcpy(write_to, bound_ubo->m_Buffer, pgm_res.m_Res->m_BindingInfo.m_BlockSize);
            }
            else
            {
                pgm_ubo->m_UsedInDraw = 1;
                uint8_t* data_from = program->m_UniformData + pgm_res.m_UniformBufferOffset;
                memcpy(write_to, data_from, pgm_res.m_Res->m_BindingInfo.m_BlockSize);
            }
        }
    }

    static void NullDrawElements(HContext _context, PrimitiveType prim_type, uint32_t first, uint32_t count, Type type, HIndexBuffer index_buffer, uint32_t instance_count)
    {
        assert(_context);
        assert(index_buffer);
        NullContext* context = (NullContext*) _context;

        DrawSetup(context);

        uint32_t binding_index = 0;
        VertexStreamBufferList& lst = context->m_VertexStreams[binding_index];

        for (int i = 0; i < lst.Size(); ++i)
        {
            VertexStreamBuffer& vs = lst[i];
            if (vs.m_Size > 0)
            {
                vs.m_Buffer = new char[vs.m_Size * count];
            }
        }

        for (uint32_t i = 0; i < count; ++i)
        {
            uint32_t index = GetIndex(type, index_buffer, i + first);
            for (uint32_t j = 0; j < lst.Size(); ++j)
            {
                VertexStreamBuffer& vs = lst[j];
                if (vs.m_Size > 0)
                {
                    memcpy(&((char*)vs.m_Buffer)[i * vs.m_Size], &((char*)vs.m_Source)[index * vs.m_Stride], vs.m_Size);
                }
            }
        }

        if (g_Flipped)
        {
            g_Flipped = 0;
            g_DrawCount = 0;
        }
        g_DrawCount++;
    }

    static void NullDraw(HContext _context, PrimitiveType prim_type, uint32_t first, uint32_t count, uint32_t instance_count)
    {
        assert(_context);

        NullContext* context = (NullContext*) _context;
        DrawSetup(context);

        if (g_Flipped)
        {
            g_Flipped = 0;
            g_DrawCount = 0;
        }
        g_DrawCount++;
    }

    static void NullDispatchCompute(HContext _context, uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z)
    {
        // Not supported
    }

    // For tests
    void ResetDrawCount()
    {
        g_DrawCount = 0;
    }

    uint64_t GetDrawCount()
    {
        return g_DrawCount;
    }

    static void BuildUniformBuffers(NullProgram* program)
    {
        uint32_t num_ubos = program->m_BaseProgram.m_ShaderMeta.m_UniformBuffers.Size();
        program->m_UniformBuffers.SetCapacity(num_ubos);

        for (int i = 0; i < num_ubos; ++i)
        {
            ShaderResourceBinding& res = program->m_BaseProgram.m_ShaderMeta.m_UniformBuffers[i];

            NullUniformBuffer ubo = {};
            ubo.m_BaseUniformBuffer.m_BoundBinding = res.m_Binding;
            ubo.m_BaseUniformBuffer.m_BoundSet = res.m_Set;

            program->m_UniformBuffers.Push(ubo);
        }
    }

    static void CreateProgramResourceBindings(NullProgram* program, NullShaderModule* vertex_module, NullShaderModule* fragment_module, NullShaderModule* compute_module)
    {
        ResourceBindingDesc bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT] = {};

        uint32_t ubo_alignment = UNIFORM_BUFFERS_ALIGNMENT;
        uint32_t ssbo_alignment = 0;

        ProgramResourceBindingsInfo binding_info = {};
        FillProgramResourceBindings(&program->m_BaseProgram, bindings, ubo_alignment, ssbo_alignment, binding_info);

        program->m_BaseProgram.m_MaxSet     = binding_info.m_MaxSet;
        program->m_BaseProgram.m_MaxBinding = binding_info.m_MaxBinding;
        program->m_UniformDataSize          = binding_info.m_UniformDataSize;
        program->m_UniformData              = new uint8_t[binding_info.m_UniformDataSize];
        memset(program->m_UniformData, 0, binding_info.m_UniformDataSize);

        BuildUniforms(&program->m_BaseProgram, true, false);
        BuildUniformBuffers(program);
    }

    static NullShaderModule* NewShaderModuleFromDDF(HContext context, ShaderDesc::Shader* ddf)
    {
        NullShaderModule* shader = new NullShaderModule();
        shader->m_Data           = new char[ddf->m_Source.m_Count+1];
        shader->m_Language       = ddf->m_Language;

        memcpy(shader->m_Data, ddf->m_Source.m_Data, ddf->m_Source.m_Count);
        shader->m_Data[ddf->m_Source.m_Count] = '\0';
        return shader;
    }

    static HProgram NullNewProgram(HContext _context, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        ShaderDesc::Shader* ddf_vp = 0x0;
        ShaderDesc::Shader* ddf_fp = 0x0;
        ShaderDesc::Shader* ddf_cp = 0x0;

        if (!GetShaderProgram(_context, ddf, &ddf_vp, &ddf_fp, &ddf_cp))
        {
            return 0;
        }

        NullProgram* p = new NullProgram();

        if (ddf_cp)
        {
            p->m_Compute = NewShaderModuleFromDDF(_context, ddf_cp);
        }
        else
        {
            p->m_VP = NewShaderModuleFromDDF(_context, ddf_vp);
            p->m_FP = NewShaderModuleFromDDF(_context, ddf_fp);
        }

        CreateShaderMeta(&ddf->m_Reflection, &p->m_BaseProgram);
        CreateProgramResourceBindings(p, p->m_VP, p->m_FP, p->m_Compute);

        p->m_GpuGeneration = g_NullContext->m_GpuGeneration;

        return (HProgram) p;
    }

    static void DeleteShader(NullShaderModule* shader)
    {
        if (!shader)
            return;
        delete [] (char*) shader->m_Data;
        //DestroyShaderMeta(shader->m_ShaderMeta);
        delete shader;
    }

    static void NullDeleteProgram(HContext context, HProgram _program)
    {
        NullProgram* program = (NullProgram*) _program;

        DeleteShader(program->m_VP);
        DeleteShader(program->m_FP);
        DeleteShader(program->m_Compute);

        delete[] program->m_UniformData;
        delete program;
    }

    static bool NullReloadProgram(HContext _context, HProgram program, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        NullProgram* p = (NullProgram*) program;

        if (g_ForceVertexReloadFail || g_ForceFragmentReloadFail)
            return false;

        ShaderDesc::Shader* ddf_vp = 0x0;
        ShaderDesc::Shader* ddf_fp = 0x0;
        ShaderDesc::Shader* ddf_cp = 0x0;

        if (!GetShaderProgram(_context, ddf, &ddf_vp, &ddf_fp, &ddf_cp))
        {
            return 0;
        }

        if (ddf_cp)
        {
            delete [] (char*) p->m_Compute->m_Data;
            p->m_Compute->m_Data = new char[ddf_cp->m_Source.m_Count];
            memcpy((char*)p->m_Compute->m_Data, ddf_cp->m_Source.m_Data, ddf_cp->m_Source.m_Count);
        }
        else
        {
            // VP
            delete [] (char*) p->m_VP->m_Data;
            p->m_VP->m_Data = new char[ddf_vp->m_Source.m_Count];
            memcpy((char*)p->m_VP->m_Data, ddf_vp->m_Source.m_Data, ddf_vp->m_Source.m_Count);

            // FP
            delete [] (char*) p->m_FP->m_Data;
            p->m_FP->m_Data = new char[ddf_fp->m_Source.m_Count];
            memcpy((char*)p->m_FP->m_Data, ddf_fp->m_Source.m_Data, ddf_fp->m_Source.m_Count);
        }

        p->m_GpuGeneration = g_NullContext->m_GpuGeneration; // reloading the program revalidates the GPU object
        delete[] p->m_UniformData;
        p->m_UniformBuffers.SetSize(0);
        CreateShaderMeta(&ddf->m_Reflection, &p->m_BaseProgram);
        CreateProgramResourceBindings(p, p->m_VP, p->m_FP, p->m_Compute);

        return true;
    }

    static ShaderDesc::Language NullGetProgramLanguage(HProgram program)
    {
        NullProgram* p = (NullProgram*) program;

        if (p->m_VP)
            return p->m_VP->m_Language;
        if (p->m_FP)
            return p->m_FP->m_Language;
        if (p->m_Compute)
            return p->m_Compute->m_Language;

        assert(0);
        return ShaderDesc::LANGUAGE_GLSL_SM330;
    }

    static bool NullIsShaderLanguageSupported(HContext context, ShaderDesc::Language language, ShaderDesc::ShaderType shader_type)
    {
    #if defined(DM_PLATFORM_VENDOR)
        #if defined(DM_GRAPHICS_NULL_SHADER_LANGUAGE)
            return language == ShaderDesc:: DM_GRAPHICS_NULL_SHADER_LANGUAGE ;
        #else
            #error "You must define the platform default shader language using DM_GRAPHICS_NULL_SHADER_LANGUAGE"
        #endif
    #else
        switch(shader_type)
        {
            case ShaderDesc::SHADER_TYPE_VERTEX:
                return language == ShaderDesc::LANGUAGE_GLSL_SM330 ||
                       language == ShaderDesc::LANGUAGE_GLES_SM300 ||
                       language == ShaderDesc::LANGUAGE_MSL_22 ||
                       language == ShaderDesc::LANGUAGE_HLSL_60 ||
                       language == ShaderDesc::LANGUAGE_SPIRV;
            case ShaderDesc::SHADER_TYPE_FRAGMENT:
                return language == ShaderDesc::LANGUAGE_GLSL_SM330 ||
                       language == ShaderDesc::LANGUAGE_GLES_SM300 ||
                       language == ShaderDesc::LANGUAGE_MSL_22 ||
                       language == ShaderDesc::LANGUAGE_HLSL_60 ||
                       language == ShaderDesc::LANGUAGE_SPIRV;
            case ShaderDesc::SHADER_TYPE_COMPUTE:
                return language == ShaderDesc::LANGUAGE_GLSL_SM430 ||
                       language == ShaderDesc::LANGUAGE_MSL_22 ||
                       language == ShaderDesc::LANGUAGE_HLSL_60 ||
                       language == ShaderDesc::LANGUAGE_SPIRV;
        }
    #endif
        return false;
    }

    static void NullEnableProgram(HContext context, HProgram program)
    {
        assert(context);
        ((NullContext*) context)->m_Program = (NullProgram*) program;
    }

    static void NullDisableProgram(HContext context)
    {
        assert(context);
        ((NullContext*) context)->m_Program = 0x0;
    }

    static uint32_t NullGetAttributeCount(HProgram prog)
    {
        NullProgram* program_ptr = (NullProgram*) prog;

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

    static void NullGetAttribute(HProgram prog, uint32_t index, dmhash_t* name_hash, Type* type, uint32_t* element_count, uint32_t* num_values, int32_t* location)
    {
        NullProgram* program = (NullProgram*) prog;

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

    const Uniform* GetUniform(HProgram prog, dmhash_t name_hash)
    {
        NullProgram* program = (NullProgram*)prog;
        uint32_t count = program->m_BaseProgram.m_Uniforms.Size();
        for (uint32_t i = 0; i < count; ++i)
        {
            Uniform& uniform = program->m_BaseProgram.m_Uniforms[i];
            if (uniform.m_NameHash == name_hash)
            {
                return &uniform;
            }
        }
        return 0x0;
    }

    static void NullSetViewport(HContext context, int32_t x, int32_t y, int32_t width, int32_t height)
    {
        assert(context);
    }

    // Tests Only
    Vector4 GetConstantV4(HContext _context, HUniformLocation base_location)
    {
        assert(_context);
        NullContext* context = (NullContext*) _context;
        assert(context->m_Program != 0x0);

        uint32_t set           = UNIFORM_LOCATION_GET_OP0(base_location);
        uint32_t binding       = UNIFORM_LOCATION_GET_OP1(base_location);
        uint32_t buffer_offset = UNIFORM_LOCATION_GET_OP2(base_location);
        assert(!(set == UNIFORM_LOCATION_MAX && binding == UNIFORM_LOCATION_MAX));

        NullProgram* program            = context->m_Program;
        ProgramResourceBinding& pgm_res = program->m_BaseProgram.m_ResourceBindings[set][binding];
        uint32_t offset                 = pgm_res.m_UniformBufferOffset + buffer_offset;

        Vector4 value;
        memcpy(&value, program->m_UniformData + offset, sizeof(value));
        return value;
    }

    static inline void WriteConstantData(NullProgram* program, uint32_t offset, uint8_t* data_ptr, uint32_t data_size)
    {
        assert(offset + data_size <= program->m_UniformDataSize);
        memcpy(program->m_UniformData + offset, data_ptr, data_size);
    }

    static void NullSetConstantV4(HContext _context, const Vector4* data, int count, HUniformLocation base_location)
    {
        assert(_context);
        NullContext* context = (NullContext*) _context;
        assert(context->m_Program != 0x0);

        uint32_t set           = UNIFORM_LOCATION_GET_OP0(base_location);
        uint32_t binding       = UNIFORM_LOCATION_GET_OP1(base_location);
        uint32_t buffer_offset = UNIFORM_LOCATION_GET_OP2(base_location);
        assert(!(set == UNIFORM_LOCATION_MAX && binding == UNIFORM_LOCATION_MAX));

        NullProgram* program            = context->m_Program;
        ProgramResourceBinding& pgm_res = program->m_BaseProgram.m_ResourceBindings[set][binding];
        uint32_t offset                 = pgm_res.m_UniformBufferOffset + buffer_offset;

        WriteConstantData(program, offset, (uint8_t*) data, sizeof(dmVMath::Vector4) * count);
    }

    static void NullSetConstantM4(HContext _context, const Vector4* data, int count, HUniformLocation base_location)
    {
        assert(_context);
        NullContext* context = (NullContext*) _context;
        assert(context->m_Program != 0x0);

        uint32_t set           = UNIFORM_LOCATION_GET_OP0(base_location);
        uint32_t binding       = UNIFORM_LOCATION_GET_OP1(base_location);
        uint32_t buffer_offset = UNIFORM_LOCATION_GET_OP2(base_location);
        assert(!(set == UNIFORM_LOCATION_MAX && binding == UNIFORM_LOCATION_MAX));

        NullProgram* program            = context->m_Program;
        ProgramResourceBinding& pgm_res = program->m_BaseProgram.m_ResourceBindings[set][binding];
        uint32_t offset                 = pgm_res.m_UniformBufferOffset + buffer_offset;

        WriteConstantData(program, offset, (uint8_t*) data, sizeof(dmVMath::Vector4) * 4 * count);
    }

    static void NullSetSampler(HContext context, HUniformLocation location, int32_t unit)
    {
    }

    static inline uint32_t GetBufferSize(const TextureParams& params)
    {
        uint32_t bytes_per_pixel = dmGraphics::GetTextureFormatBitsPerPixel(params.m_Format) / 3;
        return sizeof(uint32_t) * params.m_Width * params.m_Height * bytes_per_pixel;
    }

    static void UpdateNullCubeMapFrameBuffers(NullRenderTarget* rt)
    {
        if (rt->m_Base.m_TextureType != TEXTURE_TYPE_CUBE_MAP)
            return;

        for (uint32_t face = 0; face < CUBEMAP_FACE_COUNT; ++face)
        {
            FrameBuffer& frame_buffer = rt->m_CubeMapFrameBuffers[face];
            frame_buffer = rt->m_FrameBuffer;
            for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
            {
                if (frame_buffer.m_ColorBuffer[i])
                    frame_buffer.m_ColorBuffer[i] = (uint8_t*) frame_buffer.m_ColorBuffer[i] + face * frame_buffer.m_ColorBufferSize[i];
            }
            if (frame_buffer.m_DepthTextureBuffer)
                frame_buffer.m_DepthTextureBuffer = (uint8_t*) frame_buffer.m_DepthTextureBuffer + face * frame_buffer.m_DepthTextureBufferSize;
            if (frame_buffer.m_StencilTextureBuffer)
                frame_buffer.m_StencilTextureBuffer = (uint8_t*) frame_buffer.m_StencilTextureBuffer + face * frame_buffer.m_StencilTextureBufferSize;
        }
    }

    static HRenderTarget NullNewRenderTarget(HContext _context, uint32_t buffer_type_flags, const RenderTargetCreationParams params)
    {
        NullContext* context = (NullContext*) _context;
        NullRenderTarget* rt = new NullRenderTarget();
        uint32_t supported_sample_counts = params.m_TextureType == TEXTURE_TYPE_CUBE_MAP ? 1 : 255;
        rt->m_Base.m_SampleCount = ConformRenderTargetSampleCount(params.m_SampleCount, supported_sample_counts, "Null");
        rt->m_Base.m_TextureType = params.m_TextureType;
        memcpy(rt->m_ColorBufferLoadOps, params.m_ColorBufferLoadOps, sizeof(rt->m_ColorBufferLoadOps));
        memcpy(rt->m_ColorBufferStoreOps, params.m_ColorBufferStoreOps, sizeof(rt->m_ColorBufferStoreOps));

        BufferType color_buffer_flags[] = {
            BUFFER_TYPE_COLOR0_BIT,
            BUFFER_TYPE_COLOR1_BIT,
            BUFFER_TYPE_COLOR2_BIT,
            BUFFER_TYPE_COLOR3_BIT,
        };

        void** color_buffers[MAX_BUFFER_COLOR_ATTACHMENTS] = {
            &rt->m_FrameBuffer.m_ColorBuffer[0],
            &rt->m_FrameBuffer.m_ColorBuffer[1],
            &rt->m_FrameBuffer.m_ColorBuffer[2],
            &rt->m_FrameBuffer.m_ColorBuffer[3]
        };

        uint32_t* color_buffer_sizes[MAX_BUFFER_COLOR_ATTACHMENTS] = {
            &rt->m_FrameBuffer.m_ColorBufferSize[0],
            &rt->m_FrameBuffer.m_ColorBufferSize[1],
            &rt->m_FrameBuffer.m_ColorBufferSize[2],
            &rt->m_FrameBuffer.m_ColorBufferSize[3]
        };

        DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_NullContext->m_BaseContext.m_AssetHandleContainerMutex);
        uint8_t color_attachment_count = 0;
        for (int i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (buffer_type_flags & color_buffer_flags[i])
            {
                rt->m_Base.m_ColorTextureParams[i] = params.m_ColorBufferParams[i];
                ClearTextureParamsData(rt->m_Base.m_ColorTextureParams[i]);
                uint32_t buffer_size                    = GetBufferSize(params.m_ColorBufferParams[i]);
                rt->m_Base.m_ColorTextureParams[i].m_DataSize  = buffer_size;
                rt->m_Base.m_TextureColor[i]             = NewTexture(_context, params.m_ColorBufferCreationParams[i]);
                NullTexture* attachment_tex = 0x0;
                {
                    attachment_tex                 = GetAssetFromContainer<NullTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_Base.m_TextureColor[i]);
                }
                TextureParams upload_params = rt->m_Base.m_ColorTextureParams[i];
                upload_params.m_DataSize *= params.m_TextureType == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
                SetTexture(_context, rt->m_Base.m_TextureColor[i], upload_params);
                *(color_buffer_sizes[i]) = buffer_size;
                *(color_buffers[i])      = attachment_tex->m_Data;
                ++color_attachment_count;
            }
        }
        rt->m_Base.m_ColorAttachmentCount = color_attachment_count;

        if (buffer_type_flags & BUFFER_TYPE_DEPTH_BIT)
        {
            rt->m_Base.m_DepthBufferParams = params.m_DepthBufferParams;
            ClearTextureParamsData(rt->m_Base.m_DepthBufferParams);
            if (params.m_DepthTexture)
            {
                uint32_t buffer_size               = sizeof(float) * params.m_DepthBufferParams.m_Width * params.m_DepthBufferParams.m_Height;
                rt->m_Base.m_DepthBufferParams.m_DataSize = buffer_size;
                rt->m_Base.m_TextureDepth           = NewTexture(_context, params.m_DepthBufferCreationParams);
                NullTexture* attachment_tex = 0x0;
                {
                    attachment_tex            = GetAssetFromContainer<NullTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_Base.m_TextureDepth);
                }
                TextureParams upload_params = rt->m_Base.m_DepthBufferParams;
                upload_params.m_DataSize *= params.m_TextureType == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
                SetTexture(_context, rt->m_Base.m_TextureDepth, upload_params);

                rt->m_FrameBuffer.m_DepthTextureBufferSize = buffer_size;
                rt->m_FrameBuffer.m_DepthTextureBuffer     = attachment_tex->m_Data;
            }
            else
            {
                rt->m_FrameBuffer.m_DepthBuffer = new char[GetBufferSize(params.m_DepthBufferParams)];
            }
        }
        if (buffer_type_flags & BUFFER_TYPE_STENCIL_BIT)
        {
            rt->m_Base.m_StencilBufferParams = params.m_StencilBufferParams;
            ClearTextureParamsData(rt->m_Base.m_StencilBufferParams);
            if (params.m_StencilTexture)
            {
                uint32_t buffer_size                 = sizeof(float) * params.m_StencilBufferParams.m_Width * params.m_StencilBufferParams.m_Height;
                rt->m_Base.m_StencilBufferParams.m_DataSize = buffer_size;
                rt->m_Base.m_TextureStencil           = NewTexture(_context, params.m_StencilBufferCreationParams);
                NullTexture* attachment_tex = 0x0;
                {
                    attachment_tex              = GetAssetFromContainer<NullTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_Base.m_TextureStencil);
                }
                TextureParams upload_params = rt->m_Base.m_StencilBufferParams;
                upload_params.m_DataSize *= params.m_TextureType == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
                SetTexture(_context, rt->m_Base.m_TextureStencil, upload_params);

                rt->m_FrameBuffer.m_StencilTextureBufferSize = buffer_size;
                rt->m_FrameBuffer.m_StencilTextureBuffer     = attachment_tex->m_Data;
            }
            else
            {
                rt->m_FrameBuffer.m_StencilBuffer = new char[GetBufferSize(params.m_StencilBufferParams)];
            }
        }

        rt->m_GpuGeneration = context->m_GpuGeneration;
        UpdateNullCubeMapFrameBuffers(rt);
        return StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, rt, ASSET_TYPE_RENDER_TARGET);
    }

    static void NullDeleteRenderTarget(HContext context, HRenderTarget render_target)
    {
        if (context->m_BoundRenderTarget == render_target)
        {
            g_NullContext->m_CurrentFrameBuffer = &g_NullContext->m_MainFrameBuffer;
        }
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_NullContext->m_BaseContext.m_AssetHandleContainerMutex);
        NullRenderTarget* rt = GetAssetFromContainer<NullRenderTarget>(g_NullContext->m_BaseContext.m_AssetHandleContainer, render_target);

        for (int i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (rt->m_Base.m_TextureColor[i])
            {
                DeleteTexture(context, rt->m_Base.m_TextureColor[i]);
            }
        }
        if (rt->m_Base.m_TextureDepth)
        {
            DeleteTexture(context, rt->m_Base.m_TextureDepth);
        }
        if (rt->m_Base.m_TextureStencil)
        {
            DeleteTexture(context, rt->m_Base.m_TextureStencil);
        }
        delete [] (char*)rt->m_FrameBuffer.m_DepthBuffer;
        delete [] (char*)rt->m_FrameBuffer.m_StencilBuffer;
        delete rt;

        g_NullContext->m_BaseContext.m_AssetHandleContainer.Release(render_target);
    }

    static void NullSetRenderTarget(HContext _context, HRenderTarget render_target, const RenderTargetBindingParams& params)
    {
        assert(_context);
        NullContext* context = (NullContext*) _context;

        NullRenderTarget* rt = 0;
        if (render_target != 0)
        {
            assert(GetAssetType(render_target) == dmGraphics::ASSET_TYPE_RENDER_TARGET);
            DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_NullContext->m_BaseContext.m_AssetHandleContainerMutex);
            rt = GetAssetFromContainer<NullRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_target);
            if (rt)
            {
                rt->m_Base.m_CubeMapFace = params.m_CubeMapFace;
            }
        }

        context->m_BaseContext.m_BoundRenderTarget = rt ? render_target : DM_RENDER_TARGET_BACKBUFFER;
        context->m_CurrentFrameBuffer = rt ?
            (rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP ? &rt->m_CubeMapFrameBuffers[params.m_CubeMapFace] : &rt->m_FrameBuffer) :
            &context->m_MainFrameBuffer;
    }

    static void NullSetRenderTargetSize(HContext context, HRenderTarget render_target, uint32_t width, uint32_t height)
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_NullContext->m_BaseContext.m_AssetHandleContainerMutex);
        NullRenderTarget* rt = GetAssetFromContainer<NullRenderTarget>(g_NullContext->m_BaseContext.m_AssetHandleContainer, render_target);

        uint32_t buffer_size = sizeof(uint32_t) * width * height;
        void** color_buffers[MAX_BUFFER_COLOR_ATTACHMENTS] = {
            &rt->m_FrameBuffer.m_ColorBuffer[0],
            &rt->m_FrameBuffer.m_ColorBuffer[1],
            &rt->m_FrameBuffer.m_ColorBuffer[2],
            &rt->m_FrameBuffer.m_ColorBuffer[3],
        };

        uint32_t* color_buffer_sizes[MAX_BUFFER_COLOR_ATTACHMENTS] = {
            &rt->m_FrameBuffer.m_ColorBufferSize[0],
            &rt->m_FrameBuffer.m_ColorBufferSize[1],
            &rt->m_FrameBuffer.m_ColorBufferSize[2],
            &rt->m_FrameBuffer.m_ColorBufferSize[3],
        };

        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (color_buffers[i])
            {
                *(color_buffer_sizes[i])             = buffer_size;
                rt->m_Base.m_ColorTextureParams[i].m_Width  = width;
                rt->m_Base.m_ColorTextureParams[i].m_Height = height;

                if (rt->m_Base.m_TextureColor[i])
                {
                    rt->m_Base.m_ColorTextureParams[i].m_DataSize = buffer_size;
                    TextureParams upload_params = rt->m_Base.m_ColorTextureParams[i];
                    upload_params.m_DataSize *= rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
                    SetTexture((HContext)g_NullContext, rt->m_Base.m_TextureColor[i], upload_params);
                    NullTexture* tex = GetAssetFromContainer<NullTexture>(g_NullContext->m_BaseContext.m_AssetHandleContainer, rt->m_Base.m_TextureColor[i]);
                    *(color_buffers[i]) = tex->m_Data;
                }
            }
        }

        if (rt->m_Base.m_TextureDepth)
        {
            rt->m_FrameBuffer.m_DepthTextureBufferSize = buffer_size;
            rt->m_Base.m_DepthBufferParams.m_Width            = width;
            rt->m_Base.m_DepthBufferParams.m_Height           = height;
            rt->m_Base.m_DepthBufferParams.m_DataSize         = buffer_size;
            TextureParams upload_params = rt->m_Base.m_DepthBufferParams;
            upload_params.m_DataSize *= rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
            SetTexture((HContext)g_NullContext, rt->m_Base.m_TextureDepth, upload_params);
            NullTexture* tex = GetAssetFromContainer<NullTexture>(g_NullContext->m_BaseContext.m_AssetHandleContainer, rt->m_Base.m_TextureDepth);
            rt->m_FrameBuffer.m_DepthTextureBuffer = tex->m_Data;
        }
        else if (rt->m_FrameBuffer.m_DepthBuffer)
        {
            rt->m_FrameBuffer.m_DepthTextureBufferSize = buffer_size;
            rt->m_Base.m_DepthBufferParams.m_Width            = width;
            rt->m_Base.m_DepthBufferParams.m_Height           = height;
            rt->m_Base.m_DepthBufferParams.m_DataSize         = buffer_size;
            delete [] (char*) rt->m_FrameBuffer.m_DepthBuffer;
            rt->m_FrameBuffer.m_DepthBuffer = new char[buffer_size];
        }

        if (rt->m_Base.m_TextureStencil)
        {
            rt->m_FrameBuffer.m_StencilTextureBufferSize = buffer_size;
            rt->m_Base.m_StencilBufferParams.m_Width            = width;
            rt->m_Base.m_StencilBufferParams.m_Height           = height;
            rt->m_Base.m_StencilBufferParams.m_DataSize         = buffer_size;
            TextureParams upload_params = rt->m_Base.m_StencilBufferParams;
            upload_params.m_DataSize *= rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
            SetTexture((HContext)g_NullContext, rt->m_Base.m_TextureStencil, upload_params);
            NullTexture* tex = GetAssetFromContainer<NullTexture>(g_NullContext->m_BaseContext.m_AssetHandleContainer, rt->m_Base.m_TextureStencil);
            rt->m_FrameBuffer.m_StencilTextureBuffer = tex->m_Data;
        }
        else if (rt->m_FrameBuffer.m_StencilBuffer)
        {
            rt->m_FrameBuffer.m_StencilTextureBufferSize = buffer_size;
            rt->m_Base.m_StencilBufferParams.m_Width            = width;
            rt->m_Base.m_StencilBufferParams.m_Height           = height;
            rt->m_Base.m_StencilBufferParams.m_DataSize         = buffer_size;
            delete [] (char*) rt->m_FrameBuffer.m_StencilBuffer;
            rt->m_FrameBuffer.m_StencilBuffer = new char[buffer_size];
        }
        UpdateNullCubeMapFrameBuffers(rt);
    }

    static uint32_t NullGetMaxTextureSize(HContext context)
    {
        return 1024;
    }

    static HTexture NullNewTexture(HContext _context, const TextureCreationParams& params)
    {
        NullContext* context  = (NullContext*) _context;

        uint16_t num_texture_ids = 1;
        TextureType texture_type = params.m_Type;

        if (params.m_Type == TEXTURE_TYPE_2D_ARRAY && !IsContextFeatureSupported(_context, CONTEXT_FEATURE_TEXTURE_ARRAY))
        {
            num_texture_ids = params.m_Depth;
            texture_type    = TEXTURE_TYPE_2D;
        }
        else if (IsTextureType3D(params.m_Type) && !IsContextFeatureSupported(_context, CONTEXT_FEATURE_3D_TEXTURES))
        {
            return 0;
        }

        NullTexture* tex = new NullTexture();
        tex->m_Data          = 0;
        tex->m_AllocatedMipMapMask = 0;
        tex->m_LastBoundUnit = new int32_t[num_texture_ids];
        tex->m_GpuGeneration = context->m_GpuGeneration;

        Texture& b     = tex->m_Base;
        b.m_Type           = texture_type;
        b.m_Format         = TEXTURE_FORMAT_RGBA;
        b.m_Width          = params.m_Width;
        b.m_Height         = params.m_Height;
        b.m_Depth          = params.m_Depth;
        b.m_OriginalDepth  = params.m_OriginalDepth;
        b.m_MipMapCount    = 0;
        b.m_NumTextureIds  = num_texture_ids;
        b.m_UsageHintFlags = params.m_UsageHintBits;
        b.m_PageCount      = params.m_LayerCount;
        b.m_ResourceSize   = 0;
        b.m_Mip0ResourceSize = 0;
        dmAtomicStore32(&b.m_DataState, 0);

        for (int i = 0; i < num_texture_ids; ++i)
        {
            tex->m_LastBoundUnit[i] = -1;
        }

        if (params.m_OriginalWidth == 0)
        {
            b.m_OriginalWidth  = params.m_Width;
            b.m_OriginalHeight = params.m_Height;
        }
        else
        {
            b.m_OriginalWidth  = params.m_OriginalWidth;
            b.m_OriginalHeight = params.m_OriginalHeight;
        }

        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        return StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, tex, ASSET_TYPE_TEXTURE);
    }

    static void DoDeleteTexture(NullContext* context, HTexture texture)
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        NullTexture* tex = GetAssetFromContainer<NullTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
        if (tex)
        {
            if (tex->m_Data != 0x0)
            {
                delete [] (char*)tex->m_Data;
            }

            delete [] tex->m_LastBoundUnit;
            delete tex;
            context->m_BaseContext.m_AssetHandleContainer.Release(texture);
        }
    }

    static int AsyncDeleteTextureProcess(HJobContext, HJob, void* _context, void* data)
    {
        NullContext* context = (NullContext*) _context;
        HTexture texture = (HTexture) (uintptr_t) data;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        DoDeleteTexture(context, texture);
        for (uint32_t i = 0; i < context->m_AsyncDeleteTextures.Size(); ++i)
        {
            if (context->m_AsyncDeleteTextures[i] == texture)
            {
                context->m_AsyncDeleteTextures.EraseSwap(i);
                break;
            }
        }
        return 0;
    }

    static void NullDeleteTextureAsync(NullContext* context, HTexture texture)
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        // Keep ownership until the worker frees the texture, including jobs
        // cancelled by JobSystemDestroy() before they can run.
        if (context->m_AsyncDeleteTextures.Full())
            context->m_AsyncDeleteTextures.OffsetCapacity(16);
        context->m_AsyncDeleteTextures.Push(texture);

        Job job = {0};
        job.m_Process = AsyncDeleteTextureProcess;
        job.m_Context = context;
        job.m_Data = (void*) (uintptr_t) texture;

        HJob hjob = JobSystemCreateJob(context->m_JobContext, &job);
        JobSystemPushJob(context->m_JobContext, hjob);
    }

    static void PostDeleteTextures(NullContext* context, bool force_delete)
    {
        if (force_delete)
        {
            DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            for (uint32_t i = 0; i < context->m_AsyncDeleteTextures.Size(); ++i)
            {
                DoDeleteTexture(context, context->m_AsyncDeleteTextures[i]);
            }
            context->m_AsyncDeleteTextures.SetSize(0);

            uint32_t size = context->m_SetTextureAsyncState.m_PostDeleteTextures.Size();
            for (uint32_t i = 0; i < size; ++i)
            {
                DoDeleteTexture(context, context->m_SetTextureAsyncState.m_PostDeleteTextures[i]);
            }
            context->m_SetTextureAsyncState.m_PostDeleteTextures.SetSize(0);
            return;
        }

        uint32_t i = 0;
        while(i < context->m_SetTextureAsyncState.m_PostDeleteTextures.Size())
        {
            HTexture texture = context->m_SetTextureAsyncState.m_PostDeleteTextures[i];
            if(!(dmGraphics::GetTextureStatusFlags((HContext) context, texture) & dmGraphics::TEXTURE_STATUS_DATA_PENDING))
            {
                NullDeleteTextureAsync(context, texture);
                context->m_SetTextureAsyncState.m_PostDeleteTextures.EraseSwap(i);
            }
            else
            {
                ++i;
            }
        }
    }

    static void NullDeleteTexture(HContext _context, HTexture texture)
    {
        NullContext* context = (NullContext*)_context;
        if (context->m_AsyncProcessingSupport && context->m_UseAsyncTextureLoad)
        {
            // If they're not uploaded yet, we cannot delete them.
            if (dmGraphics::GetTextureStatusFlags(_context, texture) & dmGraphics::TEXTURE_STATUS_DATA_PENDING)
                PushSetTextureAsyncDeleteTexture(context->m_SetTextureAsyncState, texture);
            else
                NullDeleteTextureAsync(context, texture);
        }
        else
        {
            DoDeleteTexture(context, texture);
        }
    }

    static HandleResult NullGetTextureHandle(HTexture texture, void** out_handle)
    {
        *out_handle = 0x0;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_NullContext->m_BaseContext.m_AssetHandleContainerMutex);
        NullTexture* tex = GetAssetFromContainer<NullTexture>(g_NullContext->m_BaseContext.m_AssetHandleContainer, texture);

        if (!tex)
        {
            return HANDLE_RESULT_ERROR;
        }

        *out_handle = tex->m_Data;

        return HANDLE_RESULT_OK;
    }

    static void NullSetTextureParams(HContext context, HTexture texture, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, float max_anisotropy)
    {
        assert(texture);
        g_NullContext->m_Samplers[g_NullContext->m_TextureUnit].m_MinFilter = minfilter == TEXTURE_FILTER_DEFAULT ? g_NullContext->m_BaseContext.m_DefaultTextureMinFilter : minfilter;
        g_NullContext->m_Samplers[g_NullContext->m_TextureUnit].m_MagFilter = magfilter == TEXTURE_FILTER_DEFAULT ? g_NullContext->m_BaseContext.m_DefaultTextureMagFilter : magfilter;
    }

    static bool NullIsTextureUploadValid(HContext context, HTexture texture, const TextureParams& params)
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_NullContext->m_BaseContext.m_AssetHandleContainerMutex);
        const NullTexture* tex = GetAssetFromContainer<NullTexture>(g_NullContext->m_BaseContext.m_AssetHandleContainer, texture);
        return !params.m_SubUpdate || (tex->m_AllocatedMipMapMask & (1u << params.m_MipMap));
    }

    static void NullSetTexture(HContext context, HTexture texture, const TextureParams& params)
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_NullContext->m_BaseContext.m_AssetHandleContainerMutex);
        NullTexture* tex = GetAssetFromContainer<NullTexture>(g_NullContext->m_BaseContext.m_AssetHandleContainer, texture);
        assert(tex);
        assert(!params.m_SubUpdate || (params.m_X + params.m_Width <= tex->m_Base.m_Width));
        assert(!params.m_SubUpdate || (params.m_Y + params.m_Height <= tex->m_Base.m_Height));

        if (tex->m_Data != 0x0)
        {
            delete [] (char*)tex->m_Data;
        }

        tex->m_GpuGeneration = g_NullContext->m_GpuGeneration; // uploading data (re)validates the GPU object
        tex->m_UploadSize = params.m_Data && !params.m_SubUpdate ? params.m_DataSize : 0;
        tex->m_UploadMip = params.m_MipMap;
        tex->m_Base.m_Format = params.m_Format;
        // Allocate even for 0x0 size so that the rendertarget dummies will work.
        tex->m_Data = new char[params.m_DataSize];
        if (params.m_Data != 0x0)
        {
            memcpy(tex->m_Data, params.m_Data, params.m_DataSize);
        }

        // The width/height of the texture can change from this function as well
        if (!params.m_SubUpdate && params.m_MipMap == 0)
        {
            if (tex->m_Base.m_Width != params.m_Width || tex->m_Base.m_Height != params.m_Height)
            {
                tex->m_AllocatedMipMapMask = 0;
            }

            tex->m_Base.m_Width  = params.m_Width;
            tex->m_Base.m_Height = params.m_Height;
        }

        if (!params.m_SubUpdate && params.m_MipMap < 16)
        {
            tex->m_AllocatedMipMapMask |= 1u << params.m_MipMap;
        }

        tex->m_Base.m_Depth        = dmMath::Max(1u, (uint32_t)params.m_Depth);
        tex->m_Base.m_MipMapCount  = dmMath::Max(tex->m_Base.m_MipMapCount, (uint8_t) (params.m_MipMap+1));
        tex->m_Base.m_MipMapCount  = dmMath::Clamp(tex->m_Base.m_MipMapCount, (uint8_t) 0, GetMipmapCount(dmMath::Max(tex->m_Base.m_Width, tex->m_Base.m_Height)));
        tex->m_Sampler.m_MinFilter = params.m_MinFilter;
        tex->m_Sampler.m_MagFilter = params.m_MagFilter;
        tex->m_Sampler.m_UWrap     = params.m_UWrap;
        tex->m_Sampler.m_VWrap     = params.m_VWrap;
        tex->m_Sampler.m_WWrap     = params.m_WWrap;
        SetTextureResourceSize(&tex->m_Base, sizeof(NullTexture));
    }

    static void NullEnableTexture(HContext _context, uint32_t unit, uint8_t id_index, HTexture texture)
    {
        assert(_context);
        assert(unit < MAX_TEXTURE_COUNT);
        assert(texture);
        NullContext* context = (NullContext*) _context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_NullContext->m_BaseContext.m_AssetHandleContainerMutex);
        NullTexture* tex = GetAssetFromContainer<NullTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
        assert(tex->m_Data);
        context->m_Textures[unit] = texture;
        context->m_TextureUnit = unit;
        NullSetTextureParams(_context, texture, tex->m_Sampler.m_MinFilter, tex->m_Sampler.m_MagFilter, tex->m_Sampler.m_UWrap, tex->m_Sampler.m_VWrap, tex->m_Sampler.m_WWrap, tex->m_Sampler.m_Anisotropy);

        tex->m_LastBoundUnit[id_index] = unit;
    }

    static void NullDisableTexture(HContext context, uint32_t unit, HTexture texture)
    {
        assert(context);
        assert(unit < MAX_TEXTURE_COUNT);
        ((NullContext*) context)->m_Textures[unit] = 0;
    }

    static Result NullReadbackPixels(HContext context, const PixelReadback& read, void* buffer)
    {
        // The null adapter only retains the last complete upload.
        if (!read.m_Texture)
        {
            return RESULT_NOT_SUPPORTED;
        }
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_AssetHandleContainerMutex);
        const NullTexture* texture = GetAssetFromContainer<NullTexture>(context->m_AssetHandleContainer, read.m_Texture);
        const ReadbackParams& p = read.m_Params;
        if (!texture || !texture->m_Data || !texture->m_UploadSize || texture->m_UploadMip != p.m_MipMap)
        {
            return RESULT_NOT_SUPPORTED;
        }
        const uint32_t width = dmMath::Max(1u, (uint32_t)texture->m_Base.m_Width >> p.m_MipMap);
        const uint32_t height = dmMath::Max(1u, (uint32_t)texture->m_Base.m_Height >> p.m_MipMap);
        PixelReadbackLayout layout = GetReadbackLayout(read, texture->m_Base.m_Format, 1, 1);
        layout.m_RowPitch = width * layout.m_PixelSize;
        layout.m_SlicePitch = (uint64_t)height * layout.m_RowPitch;
        const uint32_t first = p.m_Z + p.m_Slice;
        if ((first + read.m_SliceCount) * layout.m_SlicePitch > texture->m_UploadSize)
        {
            return RESULT_NOT_SUPPORTED;
        }
        const uint8_t* src = (const uint8_t*)texture->m_Data + first * layout.m_SlicePitch + p.m_Y * layout.m_RowPitch + p.m_X * layout.m_PixelSize;
        CopyReadback(read, layout, src, buffer);
        return RESULT_OK;
    }

    static void NullEnableState(HContext context, State state)
    {
        assert(context);
        SetPipelineStateValue(((NullContext*) context)->m_PipelineState, state, 1);
    }

    static void NullDisableState(HContext context, State state)
    {
        assert(context);
        SetPipelineStateValue(((NullContext*) context)->m_PipelineState, state, 0);
    }

    static void NullSetBlendFunc(HContext _context, BlendFactor source_factor, BlendFactor destinaton_factor)
    {
        assert(_context);
        NullContext* context = (NullContext*) _context;
        context->m_PipelineState.m_BlendSrcFactor      = source_factor;
        context->m_PipelineState.m_BlendDstFactor      = destinaton_factor;
        context->m_PipelineState.m_BlendSrcFactorAlpha = source_factor;
        context->m_PipelineState.m_BlendDstFactorAlpha = destinaton_factor;
        context->m_PipelineState.m_BlendEquationColor  = BLEND_EQUATION_ADD;
        context->m_PipelineState.m_BlendEquationAlpha  = BLEND_EQUATION_ADD;
    }

    static void NullSetBlendFuncSeparate(HContext _context, BlendFactor src_factor_color, BlendFactor dst_factor_color, BlendFactor src_factor_alpha, BlendFactor dst_factor_alpha)
    {
        assert(_context);
        NullContext* context = (NullContext*) _context;
        context->m_PipelineState.m_BlendSrcFactor      = src_factor_color;
        context->m_PipelineState.m_BlendDstFactor      = dst_factor_color;
        context->m_PipelineState.m_BlendSrcFactorAlpha = src_factor_alpha;
        context->m_PipelineState.m_BlendDstFactorAlpha = dst_factor_alpha;
    }

    static void NullSetBlendEquationSeparate(HContext _context, BlendEquation equation_color, BlendEquation equation_alpha)
    {
        assert(_context);
        NullContext* context = (NullContext*) _context;
        context->m_PipelineState.m_BlendEquationColor  = equation_color;
        context->m_PipelineState.m_BlendEquationAlpha  = equation_alpha;
    }

    static void NullSetColorMask(HContext context, bool red, bool green, bool blue, bool alpha)
    {
        // Replace above
        uint8_t write_mask = red   ? DM_GRAPHICS_STATE_WRITE_R : 0;
        write_mask        |= green ? DM_GRAPHICS_STATE_WRITE_G : 0;
        write_mask        |= blue  ? DM_GRAPHICS_STATE_WRITE_B : 0;
        write_mask        |= alpha ? DM_GRAPHICS_STATE_WRITE_A : 0;
        ((NullContext*) context)->m_PipelineState.m_WriteColorMask = write_mask;
    }

    static void NullSetDepthMask(HContext context, bool enable_mask)
    {
        assert(context);
        ((NullContext*) context)->m_PipelineState.m_WriteDepth = enable_mask;
    }

    static void NullSetDepthFunc(HContext context, CompareFunc func)
    {
        assert(context);
        ((NullContext*) context)->m_PipelineState.m_DepthTestFunc = func;
    }

    static void NullSetScissor(HContext _context, int32_t x, int32_t y, int32_t width, int32_t height)
    {
        assert(_context);
        NullContext* context = (NullContext*) _context;
        context->m_ScissorRect[0] = (int32_t) x;
        context->m_ScissorRect[1] = (int32_t) y;
        context->m_ScissorRect[2] = (int32_t) x+width;
        context->m_ScissorRect[3] = (int32_t) y+height;
    }

    static void NullSetStencilMask(HContext context, uint32_t mask)
    {
        assert(context);
        ((NullContext*) context)->m_PipelineState.m_StencilWriteMask = mask;
    }

    static void NullSetStencilFunc(HContext _context, CompareFunc func, uint32_t ref, uint32_t mask)
    {
        assert(_context);
        NullContext* context = (NullContext*) _context;
        context->m_PipelineState.m_StencilFrontTestFunc = (uint8_t) func;
        context->m_PipelineState.m_StencilBackTestFunc  = (uint8_t) func;
        context->m_PipelineState.m_StencilReference     = (uint8_t) ref;
        context->m_PipelineState.m_StencilCompareMask   = (uint8_t) mask;
    }

    static void NullSetStencilOp(HContext _context, StencilOp sfail, StencilOp dpfail, StencilOp dppass)
    {
        assert(_context);
        NullContext* context = (NullContext*) _context;
        context->m_PipelineState.m_StencilFrontOpFail      = sfail;
        context->m_PipelineState.m_StencilFrontOpDepthFail = dpfail;
        context->m_PipelineState.m_StencilFrontOpPass      = dppass;
        context->m_PipelineState.m_StencilBackOpFail       = sfail;
        context->m_PipelineState.m_StencilBackOpDepthFail  = dpfail;
        context->m_PipelineState.m_StencilBackOpPass       = dppass;
    }

    static void NullSetStencilFuncSeparate(HContext _context, FaceType face_type, CompareFunc func, uint32_t ref, uint32_t mask)
    {
        NullContext* context = (NullContext*) _context;

        if (face_type == FACE_TYPE_BACK)
        {
            context->m_PipelineState.m_StencilBackTestFunc = (uint8_t) func;
        }
        else
        {
            context->m_PipelineState.m_StencilFrontTestFunc = (uint8_t) func;
        }
        context->m_PipelineState.m_StencilReference   = (uint8_t) ref;
        context->m_PipelineState.m_StencilCompareMask = (uint8_t) mask;
    }

    static void NullSetStencilOpSeparate(HContext _context, FaceType face_type, StencilOp sfail, StencilOp dpfail, StencilOp dppass)
    {
        NullContext* context = (NullContext*) _context;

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

    static void NullSetFaceWinding(HContext context, FaceWinding face_winding)
    {
        ((NullContext*) context)->m_PipelineState.m_FaceWinding = face_winding;
    }

    static void NullSetCullFace(HContext context, FaceType face_type)
    {
        assert(context);
    }

    static void NullSetPolygonOffset(HContext context, float factor, float units)
    {
        assert(context);
    }

    static PipelineState NullGetPipelineState(HContext context)
    {
        return ((NullContext*) context)->m_PipelineState;
    }

    // Called on worker thread
    static int AsyncProcessCallback(HJobContext, HJob hjob, void* pcontext, void* data)
    {
        HContext _context          = (HContext)pcontext;
        NullContext* context       = (NullContext*) _context;
        uint16_t param_array_index = (uint16_t) (size_t) data;
        SetTextureAsyncParams ap   = GetSetTextureAsyncParams(context->m_SetTextureAsyncState, param_array_index);

        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        NullTexture* tex = GetAssetFromContainer<NullTexture>(context->m_BaseContext.m_AssetHandleContainer, ap.m_Texture);
        if (tex)
        {
            SetTexture(_context, ap.m_Texture, ap.m_Params);
            int32_t v = dmAtomicGet32(&tex->m_Base.m_DataState);
            dmAtomicStore32(&tex->m_Base.m_DataState, v & ~(1<<ap.m_Params.m_MipMap));
        }

        return 0;
    }

    // Called on thread where we update (which should be the main thread)
    static void AsyncCompleteCallback(HJobContext, HJob hjob, JobSystemStatus status, void* _context, void* data, int result)
    {
        NullContext* context       = (NullContext*) _context;
        uint16_t param_array_index = (uint16_t) (size_t) data;
        SetTextureAsyncParams ap   = GetSetTextureAsyncParams(context->m_SetTextureAsyncState, param_array_index);

        if (ap.m_Callback)
        {
            ap.m_Callback(ap.m_Texture, ap.m_UserData);
        }

        ReturnSetTextureAsyncIndex(context->m_SetTextureAsyncState, param_array_index);
    }

    static void NullSetTextureAsync(HContext context, HTexture texture, const TextureParams& params, SetTextureAsyncCallback callback, void* user_data)
    {
        if (g_NullContext->m_AsyncProcessingSupport && g_NullContext->m_UseAsyncTextureLoad)
        {
            {
                DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_NullContext->m_BaseContext.m_AssetHandleContainerMutex);
                NullTexture* tex      = GetAssetFromContainer<NullTexture>(g_NullContext->m_BaseContext.m_AssetHandleContainer, texture);
                int32_t v = dmAtomicGet32(&tex->m_Base.m_DataState);
                dmAtomicStore32(&tex->m_Base.m_DataState, v | (1 << params.m_MipMap));
            }
            uint16_t param_array_index = PushSetTextureAsyncState(g_NullContext->m_SetTextureAsyncState, texture, params, callback, user_data);

            Job job = {0};
            job.m_Process = AsyncProcessCallback;
            job.m_Callback = AsyncCompleteCallback;
            job.m_Context = (void*) g_NullContext;
            job.m_Data = (void*) (uintptr_t) param_array_index;

            HJob hjob = JobSystemCreateJob(g_NullContext->m_JobContext, &job);
            JobSystemPushJob(g_NullContext->m_JobContext, hjob);
        }
        else
        {
            SetTexture(context, texture, params);
            if (callback)
            {
                callback(texture, user_data);
            }
        }
    }

    // Tests only
    void SetForceFragmentReloadFail(bool should_fail)
    {
        g_ForceFragmentReloadFail = should_fail;
    }

    // Tests only
    void SetForceVertexReloadFail(bool should_fail)
    {
        g_ForceVertexReloadFail = should_fail;
    }

    static bool NullIsExtensionSupported(HContext context, const char* extension)
    {
        return true;
    }

    static uint32_t NullGetNumSupportedExtensions(HContext context)
    {
        return 0;
    }

    static const char* NullGetSupportedExtension(HContext context, uint32_t index)
    {
        return "";
    }

    static void NullInvalidateGraphicsHandles(HContext context)
    {
        // Simulate a WebGL context loss: bumping the generation makes every existing asset's recorded
        // generation stale, i.e. GPU-invalid, until it is recreated/re-uploaded (which restamps it).
        NullContext* ctx = (NullContext*) context;
        ctx->m_GpuGeneration++;
    }

    static void NullRecreateGraphicsHandles(HContext context)
    {
        // Mirror the OpenGL adapter: render targets (and the attachment textures they own) have no
        // resource recreate path — runtime-created ones are not resources at all — and their contents
        // are transient, so a context restore revalidates them wholesale here. Every other asset is
        // revalidated by its own re-upload/reload path.
        NullContext* ctx = (NullContext*) context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(ctx->m_BaseContext.m_AssetHandleContainerMutex);
        dmArray<HRenderTarget>& render_targets = ctx->m_BaseContext.m_RenderTargets;
        for (uint32_t i = 0; i < render_targets.Size(); ++i)
        {
            NullRenderTarget* rt = GetAssetFromContainer<NullRenderTarget>(ctx->m_BaseContext.m_AssetHandleContainer, render_targets[i]);
            if (rt == 0x0)
            {
                continue;
            }
            rt->m_GpuGeneration = ctx->m_GpuGeneration;

            HTexture attachments[MAX_BUFFER_COLOR_ATTACHMENTS + 3];
            uint32_t num_attachments = 0;
            for (int j = 0; j < MAX_BUFFER_COLOR_ATTACHMENTS; ++j)
            {
                attachments[num_attachments++] = rt->m_Base.m_TextureColor[j];
            }
            attachments[num_attachments++] = rt->m_Base.m_TextureDepth;
            attachments[num_attachments++] = rt->m_Base.m_TextureStencil;
            attachments[num_attachments++] = rt->m_Base.m_TextureDepthStencil;

            for (uint32_t j = 0; j < num_attachments; ++j)
            {
                if (attachments[j])
                {
                    NullTexture* tex = GetAssetFromContainer<NullTexture>(ctx->m_BaseContext.m_AssetHandleContainer, attachments[j]);
                    if (tex)
                    {
                        tex->m_GpuGeneration = ctx->m_GpuGeneration;
                    }
                }
            }
        }
    }

    static ContextEvent NullPollContextEvent(HContext context)
    {
        NullContext* ctx = (NullContext*) context;
        ContextEvent event = ctx->m_PendingContextEvent;
        ctx->m_PendingContextEvent = CONTEXT_EVENT_NONE;
        return event;
    }

    static void NullGetViewport(HContext context, int32_t* x, int32_t* y, uint32_t* width, uint32_t* height)
    {
        assert(context);
        *x = 0, *y = 0, *width = 1000, *height = 1000;
    }

    bool UnmapIndexBuffer(HContext context, HIndexBuffer buffer)
    {
        IndexBuffer* ib = (IndexBuffer*)buffer;
        memcpy(ib->m_Buffer, ib->m_Copy, ib->m_Base.m_Size);
        delete [] ib->m_Copy;
        ib->m_Copy = 0x0;
        return true;
    }

    void* MapVertexBuffer(HContext context, HVertexBuffer buffer, BufferAccess access)
    {
        VertexBuffer* vb = (VertexBuffer*)buffer;
        uint32_t size = vb->m_Base.m_Size;
        if (dmMemory::AlignedMalloc((void**)&vb->m_Copy, alignof(Vector4), size ? size : 1) != dmMemory::RESULT_OK)
        {
            return 0;
        }

        memcpy(vb->m_Copy, vb->m_Buffer, size);
        return vb->m_Copy;
    }

    bool UnmapVertexBuffer(HContext context, HVertexBuffer buffer)
    {
        VertexBuffer* vb = (VertexBuffer*)buffer;
        memcpy(vb->m_Buffer, vb->m_Copy, vb->m_Base.m_Size);
        dmMemory::AlignedFree(vb->m_Copy);
        vb->m_Copy = 0x0;
        return true;
    }

    void* MapIndexBuffer(HContext context, HIndexBuffer buffer, BufferAccess access)
    {
        IndexBuffer* ib = (IndexBuffer*)buffer;
        ib->m_Copy = new char[ib->m_Base.m_Size];
        memcpy(ib->m_Copy, ib->m_Buffer, ib->m_Base.m_Size);
        return ib->m_Copy;
    }

    void GetTextureFilters(HContext context, uint32_t unit, TextureFilter& min_filter, TextureFilter& mag_filter)
    {
        min_filter = ((NullContext*) context)->m_Samplers[unit].m_MinFilter;
        mag_filter = ((NullContext*) context)->m_Samplers[unit].m_MagFilter;
    }

    static GraphicsAdapterFunctionTable NullRegisterFunctionTable()
    {
        GraphicsAdapterFunctionTable fn_table = {};
        DM_REGISTER_GRAPHICS_FUNCTION_TABLE(fn_table, Null);
        return fn_table;
    }
}
