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

#include <stdint.h>
#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

#include <dlib/log.h>
#include <dlib/atomic.h>
#include <dlib/memprofile.h>
#include <dlib/time.h>
#include <ddf/ddf.h>
#include <platform/window.hpp>
#include <dmsdk/dlib/dstrings.h> // dmStrCaseCmp

#include "graphics.h"
#include "graphics_adapter.h"
#include "graphics_util.h"
#include "graphics_private.h"
#include "graphics_resource_retirement.h"
#include <dlib/thread.h>
#include <dlib/condition_variable.h>
#include "graphics_native.h"

#include "test_graphics_util.h"

#include "null/graphics_null_private.h"
#include "dx12/graphics_dx12_storage_buffer.h"

#define APP_TITLE "GraphicsTest"
#define WIDTH 8u
#define HEIGHT 4u

// Array layers and cube faces stay constant, volume slices halve with each
// mip and compressed textures consume at least one full block per slice.
TEST(GraphicsMemory, PhysicalTextureStorage)
{
    using namespace dmGraphics;
    ASSERT_EQ(6u * (64 + 16 + 4), EstimateTextureStorageSize(TEXTURE_FORMAT_RGBA, 4, 4, 1, 6, 3, 1));
    ASSERT_EQ(4u * 64 + 2u * 16 + 4, EstimateTextureStorageSize(TEXTURE_FORMAT_RGBA, 4, 4, 4, 1, 3, 1));
    ASSERT_EQ(2u * (32 + 8 + 8 + 8), EstimateTextureStorageSize(TEXTURE_FORMAT_RGB_BC1, 8, 8, 1, 2, 4, 1));
    ASSERT_EQ(16u * (4 + 1 + 1), EstimateTextureStorageSize(TEXTURE_FORMAT_RGBA_ASTC_6X6, 12, 12, 1, 1, 3, 1));
    ASSERT_EQ(4u * 4 * 4 * 8, EstimateTextureStorageSize(TEXTURE_FORMAT_RGBA16F, 4, 4, 1, 1, 1, 4));
    ASSERT_EQ(1ULL << 33, EstimateTextureStorageSize(TEXTURE_FORMAT_RGBA32F, 16384, 16384, 1, 2, 1, 1));
}

// Deferred releases must debit the same fixed graphics category as the allocation.
TEST(GraphicsMemory, StorageByCategory)
{
    using namespace dmGraphics;
    MemoryTracker tracker = {};
    tracker.Initialize();
    MemoryStats stats;
    uint64_t by_scope[dmMemProfile::MAX_SCOPES];
    tracker.Add(MEMORY_TYPE_TEXTURE, 32);
    tracker.Snapshot(&stats, by_scope, 1);
    ASSERT_EQ(0u, stats.GetTotalBytes());
    ASSERT_EQ(0u, by_scope[0]);

    SetMemoryTrackingEnabled(true);
    tracker.Initialize();
    SetMemoryTrackingEnabled(false);
    tracker.Add(MEMORY_TYPE_TEXTURE, 1024);
    tracker.Add(MEMORY_TYPE_VERTEX_BUFFER, 512);
    tracker.Snapshot(&stats, by_scope, 1);
    ASSERT_EQ(1536u, stats.GetTotalBytes());
    ASSERT_EQ(stats.GetTotalBytes(), by_scope[0]);

#if defined(DM_MEMORY_SCOPES)
    const HMemoryScope graphics = MemoryScopeRegister(0, "Graphics");
    const HMemoryScope texture = MemoryScopeRegister(graphics, "Texture");
    const HMemoryScope buffer = MemoryScopeRegister(graphics, "VertexBuffer");
    tracker.Snapshot(&stats, by_scope, dmMemProfile::MAX_SCOPES);
    ASSERT_EQ(0u, by_scope[0]);
    ASSERT_EQ(1024u, by_scope[texture]);
    ASSERT_EQ(512u, by_scope[buffer]);
#endif
    tracker.Add(MEMORY_TYPE_TEXTURE, -1024);
    tracker.Snapshot(&stats, by_scope, dmMemProfile::MAX_SCOPES);
    ASSERT_EQ(0u, stats.m_Bytes[MEMORY_TYPE_TEXTURE]);
    ASSERT_EQ(512u, stats.GetTotalBytes());
#if defined(DM_MEMORY_SCOPES)
    ASSERT_EQ(0u, by_scope[texture]);
    ASSERT_EQ(512u, by_scope[buffer]);
#endif
}

// Byte colors saturate outside [0, 1], avoiding undefined float-to-byte conversions.
TEST(GraphicsUtil, PackRGBAClampsComponents)
{
    uint32_t packed = dmGraphics::PackRGBA(dmVMath::Vector4(-1.0f, 0.5f, 1.0f, 305.0f));
    const uint8_t* rgba = (const uint8_t*)&packed;
    ASSERT_EQ(0u, rgba[0]);
    ASSERT_EQ(127u, rgba[1]);
    ASSERT_EQ(255u, rgba[2]);
    ASSERT_EQ(255u, rgba[3]);
}

#if defined(DM_HAS_THREADS)
struct RetirementCompletion
{
    dmArray<uint32_t*>                      m_Submitted;
    dmMutex::HMutex                         m_Mutex;
    dmConditionVariable::HConditionVariable m_Condition;
    bool                                   m_Released;
    bool                                   m_Clear;
};

static void CompleteRetirements(void* user_data)
{
    RetirementCompletion* completion = (RetirementCompletion*) user_data;
    for (uint32_t i = 0; i < completion->m_Submitted.Size(); ++i)
    {
        ++*completion->m_Submitted[i];
    }
    DM_MUTEX_SCOPED_LOCK(completion->m_Mutex);
    completion->m_Released = true;
    dmConditionVariable::Signal(completion->m_Condition);
    while (!completion->m_Clear)
    {
        dmConditionVariable::Wait(completion->m_Condition, completion->m_Mutex);
    }
    completion->m_Submitted.SetSize(0);
}

// A pre-BeginFrame update must survive a completion paused between its last release
// and clearing its array, even when new retirements force the pending array to grow.
TEST(ResourceRetirement, UpdateBeforeBeginFrameWhileCompleting)
{
    dmGraphics::ResourceRetirementQueue<uint32_t*> queue;
    uint32_t released[34] = {};
    RetirementCompletion completion;
    completion.m_Mutex = dmMutex::New();
    completion.m_Condition = dmConditionVariable::New();
    completion.m_Released = false;
    completion.m_Clear = false;
    queue.Push(&released[0]);
    queue.TakePending(completion.m_Submitted);

    // A second frame is also in flight when updates start reusing the first slot.
    dmArray<uint32_t*> second_frame;
    queue.Push(&released[1]);
    queue.TakePending(second_frame);
    dmThread::Thread thread = dmThread::New(CompleteRetirements, 0x80000, &completion, "retirement");
    dmMutex::Lock(completion.m_Mutex);
    while (!completion.m_Released)
    {
        dmConditionVariable::Wait(completion.m_Condition, completion.m_Mutex);
    }
    for (uint32_t i = 2; i < DM_ARRAY_SIZE(released); ++i)
    {
        queue.Push(&released[i]);
    }
    completion.m_Clear = true;
    dmConditionVariable::Signal(completion.m_Condition);
    dmMutex::Unlock(completion.m_Mutex);
    dmThread::Join(thread);
    dmConditionVariable::Delete(completion.m_Condition);
    dmMutex::Delete(completion.m_Mutex);

    ASSERT_EQ(1u, released[0]);
    ASSERT_EQ(1u, second_frame.Size());
    ASSERT_EQ(&released[1], second_frame[0]);
    ASSERT_TRUE(completion.m_Submitted.Empty());
    for (uint32_t i = 1; i < DM_ARRAY_SIZE(released); ++i)
    {
        ASSERT_EQ(0u, released[i]);
    }

    // Only the next submission owns the newly retired resources.
    queue.TakePending(completion.m_Submitted);
    ASSERT_EQ(32u, completion.m_Submitted.Size());
    for (uint32_t i = 0; i < completion.m_Submitted.Size(); ++i)
    {
        ASSERT_EQ(&released[i + 2], completion.m_Submitted[i]);
        ++*completion.m_Submitted[i];
    }
    completion.m_Submitted.SetSize(0);
    ++*second_frame[0];
    second_frame.SetSize(0);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(released); ++i)
    {
        ASSERT_EQ(1u, released[i]);
    }
}
#endif

// Deletions after the final submission must remain available for shutdown cleanup.
TEST(ResourceRetirement, DrainWithoutAnotherFrame)
{
    dmGraphics::ResourceRetirementQueue<uint32_t> queue;
    dmArray<uint32_t> submitted;
    queue.Push(1);
    queue.TakePending(submitted);
    queue.Push(2);
    ASSERT_EQ(1u, submitted.Size());
    ASSERT_EQ(1u, submitted[0]);
    submitted.SetSize(0);
    queue.TakePending(submitted);
    ASSERT_EQ(1u, submitted.Size());
    ASSERT_EQ(2u, submitted[0]);
    submitted.SetSize(0);
    queue.TakePending(submitted);
    ASSERT_TRUE(submitted.Empty());
}

TEST(StorageBuffer, LegacyDescriptorFields)
{
    // Legacy wire tags: block_size=11 and sampler_texture_index=12. Keep
    // literal bytes so regenerating current protobuf code cannot hide a break.
    const uint8_t block[] = {0x0a, 1, 'b', 0x10, 1, 0x1a, 0, 0x58, 0x80, 1};
    const uint8_t sampler[] = {0x0a, 1, 's', 0x10, 2, 0x1a, 0, 0x60, 7};
    dmGraphics::ShaderDesc::ResourceBinding* resource = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessage(block, sizeof(block), &resource));
    ASSERT_EQ(128u, resource->m_Bindinginfo.m_BlockSize);
    ASSERT_EQ(0u, resource->m_ResourceAccessFlags);
    dmGraphics::ShaderDesc::ShaderReflection reflection = {};
    reflection.m_StorageBuffers.m_Data = resource;
    reflection.m_StorageBuffers.m_Count = 1;
    dmGraphics::Program program = {};
    dmGraphics::CreateShaderMeta(&reflection, &program);
    ASSERT_TRUE(program.m_WritesStorageBuffers); // Missing metadata is conservative.
    dmGraphics::DestroyShaderMeta(program.m_ShaderMeta);
    dmDDF::FreeMessage(resource);
    resource = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessage(sampler, sizeof(sampler), &resource));
    ASSERT_EQ(7u, resource->m_Bindinginfo.m_SamplerTextureIndex);
    ASSERT_EQ(0u, resource->m_ResourceAccessFlags);
    dmDDF::FreeMessage(resource);
}

TEST(StorageBuffer, FlatBindingsAcrossSetsAndStages)
{
    dmArray<dmGraphics::ShaderResourceBinding> resources;
    resources.SetCapacity(5);
    resources.SetSize(5);
    memset(resources.Begin(), 0, sizeof(resources[0]) * resources.Size());
    resources[0].m_Set = 2; resources[0].m_Binding = 7;
    resources[1].m_Set = 1; resources[1].m_Binding = 0;
    resources[2].m_Set = 0; resources[2].m_Binding = 0;
    resources[3].m_Set = 2; resources[3].m_Binding = 7; // Shared between stages.
    resources[4].m_Set = 0; resources[4].m_Binding = 9;
    const uint32_t expected[] = {3, 2, 0, 3, 1};
    for (uint32_t i = 0; i < resources.Size(); ++i)
        ASSERT_EQ(expected[i], dmGraphics::GetStorageBufferBindingIndex(resources, i));
}

TEST(StorageBuffer, DX12MixedAccessAliases)
{
    using namespace dmGraphics;
    int buffer_a, buffer_b;
    uint32_t first = 99, second = 99;
    ASSERT_FALSE(FindDX12StorageBufferAliasConflict(0, 0, first, second));
    const uint8_t flags[] = {SHADER_RESOURCE_ACCESS_NONE, SHADER_RESOURCE_ACCESS_READ,
                            SHADER_RESOURCE_ACCESS_WRITE, SHADER_RESOURCE_ACCESS_READ | SHADER_RESOURCE_ACCESS_WRITE};
    for (uint32_t a = 0; a < DM_ARRAY_SIZE(flags); ++a)
    {
        for (uint32_t b = 0; b < DM_ARRAY_SIZE(flags); ++b)
        {
            DX12StorageBufferAccess accesses[] = {
                {&buffer_a, flags[a], 0, 3}, {&buffer_b, flags[b], 1, 3}, {&buffer_a, flags[b], 2, 7}
            };
            // Distinct buffers are valid for every combination of access flags.
            ASSERT_FALSE(FindDX12StorageBufferAliasConflict(accesses, 2, first, second));
            // Read/read and UAV/UAV aliases are legal; SRV/UAV aliases are not.
            // Both binding orders and absent access metadata are included.
            const bool conflict = (flags[a] == SHADER_RESOURCE_ACCESS_READ) != (flags[b] == SHADER_RESOURCE_ACCESS_READ);
            ASSERT_EQ(conflict, FindDX12StorageBufferAliasConflict(accesses, 3, first, second));
            if (conflict)
            {
                ASSERT_EQ(0u, first);
                ASSERT_EQ(2u, second);
            }
            accesses[2].m_Resource = 0;
            ASSERT_FALSE(FindDX12StorageBufferAliasConflict(accesses, 3, first, second));
        }
    }
}

#define ASSERT_VECF(exp, act, num_values) \
    for (int i = 0; i < num_values; ++i) \
        ASSERT_NEAR(exp[i], act[i], EPSILON);

#define ASSERT_VEC(exp, act, num_values) \
    for (int i = 0; i < num_values; ++i) \
        ASSERT_EQ(exp[i], act[i]);

const float EPSILON = 0.000001f;

using namespace dmVMath;

template <bool ASYNCHRONOUS, uint32_t WORKER_COUNT = 1, bool DISABLE_DEPTH_STENCIL = false>
class dmGraphicsTestT : public jc_test_base_class
{
public:
    static const bool s_Asynchronous = ASYNCHRONOUS;

    struct ResizeData
    {
        uint32_t m_Width;
        uint32_t m_Height;
    };

    struct CloseData
    {
        int m_ShouldClose;
    };

    HJobContext                 m_JobContext;
    HWindow                     m_Window;
    dmGraphics::HContext        m_Context;
    dmGraphics::NullContext*    m_NullContext;
    ResizeData                  m_ResizeData;
    CloseData                   m_CloseData;

    static void OnWindowResize(void* user_data, uint32_t width, uint32_t height)
    {
        ResizeData* data = (ResizeData*)user_data;
        data->m_Width = width;
        data->m_Height = height;
    }

    static int OnWindowClose(void* user_data)
    {
        CloseData* data = (CloseData*)user_data;
        return data->m_ShouldClose;
    }

    void SetUp() override
    {
        dmGraphics::InstallAdapter();

        WindowCreateParams params;
        WindowCreateParamsInitialize(&params);
        params.m_ResizeCallback = OnWindowResize;
        params.m_ResizeCallbackUserData = &m_ResizeData;
        params.m_CloseCallback = OnWindowClose;
        params.m_CloseCallbackUserData = &m_CloseData;
        params.m_Title = APP_TITLE;
        params.m_Width = WIDTH;
        params.m_Height = HEIGHT;
        params.m_Fullscreen = false;
        params.m_PrintDeviceInfo = false;
        params.m_ContextAlphabits = 8;
        params.m_DisableDepthStencil = DISABLE_DEPTH_STENCIL;

        m_Window = dmPlatform::NewWindow();
        dmPlatform::OpenWindow(m_Window, params);

        JobSystemCreateParams job_thread_create_param = {0};
        job_thread_create_param.m_ThreadCount = WORKER_COUNT;

        if (dmGraphicsTestT::s_Asynchronous)
            m_JobContext = JobSystemCreate(&job_thread_create_param);
        else
            m_JobContext = 0;

        dmGraphics::ContextParams context_params = dmGraphics::ContextParams();
        context_params.m_Window                  = m_Window;
        context_params.m_JobContext              = m_JobContext;
        context_params.m_DisableDepthStencil     = params.m_DisableDepthStencil;

        m_Context = dmGraphics::NewContext(context_params);
        m_NullContext = (dmGraphics::NullContext*) m_Context;
        m_NullContext->m_UseAsyncTextureLoad = 0;

        m_ResizeData.m_Width = 0;
        m_ResizeData.m_Height = 0;
    }

    void TearDown() override
    {
        if (m_JobContext)
            JobSystemDestroy(m_JobContext);
        dmGraphics::CloseWindow(m_Context);
        dmGraphics::DeleteContext(m_Context);
        dmPlatform::DeleteWindow(m_Window);
    }
};

class dmGraphicsTest : public dmGraphicsTestT<true>
{
};

class dmGraphicsSynchronousTest : public dmGraphicsTestT<false>
{
};

#if !defined(DM_PLATFORM_VENDOR)
// Headless engines must accept the HLSL shaders produced by default Windows builds.
TEST_F(dmGraphicsTest, WindowsDefaultShaderLanguage)
{
    ASSERT_TRUE(dmGraphics::IsShaderLanguageSupported(m_Context, dmGraphics::ShaderDesc::LANGUAGE_HLSL_60, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX));
    ASSERT_TRUE(dmGraphics::IsShaderLanguageSupported(m_Context, dmGraphics::ShaderDesc::LANGUAGE_HLSL_60, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT));
    ASSERT_TRUE(dmGraphics::IsShaderLanguageSupported(m_Context, dmGraphics::ShaderDesc::LANGUAGE_HLSL_60, dmGraphics::ShaderDesc::SHADER_TYPE_COMPUTE));
}

#endif

TEST_F(dmGraphicsTest, NewDeleteContext)
{
    ASSERT_NE((void*)0, m_Context);
}

TEST_F(dmGraphicsTest, DoubleNewContext)
{
    ASSERT_NE((void*)0, m_Context);
    ASSERT_EQ((dmGraphics::HContext)0, dmGraphics::NewContext(dmGraphics::ContextParams()));
}

TEST_F(dmGraphicsTest, CloseWindow)
{
    dmGraphics::CloseWindow(m_Context);
    dmGraphics::CloseWindow(m_Context);
}

TEST_F(dmGraphicsTest, TestWindowState)
{
    ASSERT_TRUE(dmGraphics::GetWindowStateParam(m_Context, WINDOW_STATE_OPENED) ? true : false);
    dmGraphics::CloseWindow(m_Context);
    ASSERT_FALSE(dmGraphics::GetWindowStateParam(m_Context, WINDOW_STATE_OPENED));
}

// Zero-size requests expose the reported size while preserving backend buffers and reference dimensions.
TEST_F(dmGraphicsTest, ZeroSizeWindowResize)
{
    uint32_t width = dmGraphics::GetWidth(m_Context);
    uint32_t height = dmGraphics::GetHeight(m_Context);
    void* color_buffer = m_NullContext->m_MainFrameBuffer.m_ColorBuffer[0];
    const uint32_t sizes[][2] = { { 0, 0 }, { WIDTH, 0 }, { 0, HEIGHT } };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sizes); ++i)
    {
        dmGraphics::SetWindowSize(m_Context, sizes[i][0], sizes[i][1]);
        ASSERT_EQ(sizes[i][0], dmGraphics::GetWindowWidth(m_Context));
        ASSERT_EQ(sizes[i][1], dmGraphics::GetWindowHeight(m_Context));
        ASSERT_EQ(width, dmGraphics::GetWidth(m_Context));
        ASSERT_EQ(height, dmGraphics::GetHeight(m_Context));
        ASSERT_EQ(color_buffer, m_NullContext->m_MainFrameBuffer.m_ColorBuffer[0]);
        dmGraphics::ResizeWindow(m_Context, sizes[i][0], sizes[i][1]);
        ASSERT_EQ(sizes[i][0], m_ResizeData.m_Width);
        ASSERT_EQ(sizes[i][1], m_ResizeData.m_Height);
    }

    dmGraphics::SetWindowSize(m_Context, WIDTH * 2, HEIGHT * 2);
    ASSERT_EQ(WIDTH * 2, dmGraphics::GetWindowWidth(m_Context));
    ASSERT_EQ(HEIGHT * 2, dmGraphics::GetWindowHeight(m_Context));
}

// Resize generations retain a zero-size interval even when the window returns to identical dimensions.
TEST_F(dmGraphicsTest, WindowResizeGeneration)
{
    uint32_t original = dmPlatform::GetWindowResizeGeneration(m_Window);
    dmPlatform::SetWindowSize(m_Window, WIDTH, 0);
    uint32_t invalid = dmPlatform::GetWindowResizeGeneration(m_Window);
    ASSERT_NE(original, invalid);
    dmPlatform::SetWindowSize(m_Window, WIDTH, 0);
    ASSERT_EQ(invalid, dmPlatform::GetWindowResizeGeneration(m_Window));
    dmPlatform::SetWindowSize(m_Window, WIDTH, HEIGHT);
    uint32_t restored = dmPlatform::GetWindowResizeGeneration(m_Window);
    ASSERT_NE(invalid, restored);
    ASSERT_NE(original, restored);
    dmPlatform::SetWindowSize(m_Window, WIDTH, HEIGHT);
    ASSERT_EQ(restored, dmPlatform::GetWindowResizeGeneration(m_Window));
}

TEST_F(dmGraphicsTest, TestWindowSize)
{
    ASSERT_EQ(m_NullContext->m_BaseContext.m_Width, dmGraphics::GetWidth(m_Context));
    ASSERT_EQ(m_NullContext->m_BaseContext.m_Height, dmGraphics::GetHeight(m_Context));
    uint32_t width = WIDTH * 2;
    uint32_t height = HEIGHT * 2;
    dmGraphics::SetWindowSize(m_Context, width, height);
    ASSERT_EQ(width, dmGraphics::GetWidth(m_Context));
    ASSERT_EQ(height, dmGraphics::GetHeight(m_Context));
    ASSERT_EQ(width, dmGraphics::GetWindowWidth(m_Context));
    ASSERT_EQ(height, dmGraphics::GetWindowHeight(m_Context));
    ASSERT_EQ(width, m_ResizeData.m_Width);
    ASSERT_EQ(height, m_ResizeData.m_Height);
}

TEST_F(dmGraphicsTest, TestDefaultTextureFilters)
{
    dmGraphics::TextureFilter min_filter;
    dmGraphics::TextureFilter mag_filter;
    dmGraphics::GetDefaultTextureFilters(m_Context, min_filter, mag_filter);
    ASSERT_EQ(dmGraphics::TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST, min_filter);
    ASSERT_EQ(dmGraphics::TEXTURE_FILTER_LINEAR, mag_filter);
}
TEST_F(dmGraphicsTest, Flip)
{
    dmGraphics::Flip(m_Context);
}

// The default framebuffer stores all three clear values when no setting is supplied.
TEST_F(dmGraphicsTest, Clear)
{
    ASSERT_FALSE(dmGraphics::ContextParams().m_DisableDepthStencil);
    const uint32_t flags = dmGraphics::BUFFER_TYPE_COLOR0_BIT | dmGraphics::BUFFER_TYPE_DEPTH_BIT | dmGraphics::BUFFER_TYPE_STENCIL_BIT;
    dmGraphics::Clear(m_Context, flags, 1, 1, 1, 1, 1.0f, 1);
    ASSERT_EQ(1.0f, ((const float*)m_NullContext->m_MainFrameBuffer.m_DepthBuffer)[0]);
    ASSERT_EQ(1u, ((const uint32_t*)m_NullContext->m_MainFrameBuffer.m_StencilBuffer)[0]);
    uint32_t width = WIDTH;
    uint32_t height = HEIGHT;
    uint32_t data_size = sizeof(uint32_t) * width * height;
    uint32_t* data = new uint32_t[width * height];
    memset(data, 1, data_size);
    ASSERT_EQ(0, memcmp(data, m_NullContext->m_CurrentFrameBuffer->m_ColorBuffer[0], data_size));
    delete [] data;
    width *= 2;
    height *= 2;
    data = new uint32_t[width * height];
    data_size = sizeof(uint32_t) * width * height;
    memset(data, 1, data_size);
    dmGraphics::SetWindowSize(m_Context, width, height);
    dmGraphics::Clear(m_Context, flags, 1, 1, 1, 1, 1.0f, 1);
    ASSERT_EQ(0, memcmp(data, m_NullContext->m_CurrentFrameBuffer->m_ColorBuffer[0], data_size));
    delete [] data;
}

TEST_F(dmGraphicsTest, VertexBuffer)
{
    char data[16];
    memset(data, 1, sizeof(data));
    dmGraphics::HVertexBuffer vertex_buffer = dmGraphics::NewVertexBuffer(m_Context, 16, data, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    dmGraphics::VertexBuffer* vb = (dmGraphics::VertexBuffer*)vertex_buffer;
    ASSERT_EQ(0, memcmp(data, vb->m_Buffer, sizeof(data)));

    memset(data, 2, sizeof(data));
    dmGraphics::SetVertexBufferData(vertex_buffer, sizeof(data), data, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    ASSERT_EQ(0, memcmp(data, vb->m_Buffer, sizeof(data)));

    memset(&data[4], 3, 4);
    dmGraphics::SetVertexBufferSubData(vertex_buffer, 4, 4, &data[4]);
    ASSERT_EQ(0, memcmp(data, vb->m_Buffer, sizeof(data)));

    // Invalid range
    memset(&data[14], 4, 1);
    dmGraphics::SetVertexBufferSubData(vertex_buffer, 14, 4, data);
    ASSERT_NE(0, memcmp(data, vb->m_Buffer, sizeof(data)));

    memset(data, 4, 4);
    void* copy = dmGraphics::MapVertexBuffer(m_Context, vertex_buffer, dmGraphics::BUFFER_ACCESS_READ_WRITE);
    memcpy(copy, data, sizeof(data));
    ASSERT_NE(0, memcmp(data, vb->m_Buffer, sizeof(data)));
    ASSERT_TRUE(dmGraphics::UnmapVertexBuffer(m_Context, vertex_buffer));
    ASSERT_EQ(0, memcmp(data, vb->m_Buffer, sizeof(data)));

    // Smaller size
    dmGraphics::SetVertexBufferData(vertex_buffer, 1, 0x0, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    ASSERT_EQ(1u, vb->m_Base.m_Size);

    // Bigger size
    dmGraphics::SetVertexBufferData(vertex_buffer, 4, data, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    ASSERT_EQ(4u, vb->m_Base.m_Size);
    ASSERT_EQ(0, memcmp(data, vb->m_Buffer, 4));

    dmGraphics::DeleteVertexBuffer(vertex_buffer);
}

TEST_F(dmGraphicsTest, IndexBuffer)
{
    char data[16];
    memset(data, 1, sizeof(data));
    dmGraphics::HIndexBuffer index_buffer = dmGraphics::NewIndexBuffer(m_Context, 16, data, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    dmGraphics::IndexBuffer* ib = (dmGraphics::IndexBuffer*)index_buffer;
    ASSERT_EQ(0, memcmp(data, ib->m_Buffer, sizeof(data)));

    memset(data, 2, sizeof(data));
    dmGraphics::SetIndexBufferData(index_buffer, sizeof(data), data, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    ASSERT_EQ(0, memcmp(data, ib->m_Buffer, sizeof(data)));

    memset(&data[4], 3, 4);
    dmGraphics::SetIndexBufferSubData(index_buffer, 4, 4, &data[4]);
    ASSERT_EQ(0, memcmp(data, ib->m_Buffer, sizeof(data)));

    // Invalid range
    memset(&data[14], 4, 1);
    dmGraphics::SetIndexBufferSubData(index_buffer, 14, 4, data);
    ASSERT_NE(0, memcmp(data, ib->m_Buffer, sizeof(data)));

    memset(data, 4, 4);
    void* copy = dmGraphics::MapIndexBuffer(m_Context, index_buffer, dmGraphics::BUFFER_ACCESS_READ_WRITE);
    memcpy(copy, data, sizeof(data));
    ASSERT_NE(0, memcmp(data, ib->m_Buffer, sizeof(data)));
    ASSERT_TRUE(dmGraphics::UnmapIndexBuffer(m_Context, index_buffer));
    ASSERT_EQ(0, memcmp(data, ib->m_Buffer, sizeof(data)));

    // Smaller size
    dmGraphics::SetIndexBufferData(index_buffer, 1, 0x0, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    ASSERT_EQ(1u, ib->m_Base.m_Size);

    // Bigger size
    dmGraphics::SetIndexBufferData(index_buffer, 4, data, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    ASSERT_EQ(4u, ib->m_Base.m_Size);
    ASSERT_EQ(0, memcmp(data, ib->m_Buffer, 4));

    dmGraphics::DeleteIndexBuffer(index_buffer);
}

TEST_F(dmGraphicsTest, VertexStreamDeclaration)
{
    dmGraphics::HVertexStreamDeclaration stream_declaration = dmGraphics::NewVertexStreamDeclaration(m_Context);
    dmGraphics::AddVertexStream(stream_declaration, "stream0", 2, dmGraphics::TYPE_BYTE, true);
    dmGraphics::AddVertexStream(stream_declaration, "stream1", 4, dmGraphics::TYPE_FLOAT, false);

    #define TEST_STREAM_DECLARATION(streams, name, ix, size, type, normalize) \
        ASSERT_TRUE(streams[ix].m_NameHash == dmHashString64(name)); \
        ASSERT_EQ(streams[ix].m_Stream, ix); \
        ASSERT_EQ(streams[ix].m_Size, size); \
        ASSERT_EQ(streams[ix].m_Type, type); \
        ASSERT_EQ(streams[ix].m_Normalize, normalize);

    ASSERT_EQ(stream_declaration->m_Streams.Size(), 2);
    TEST_STREAM_DECLARATION(stream_declaration->m_Streams, "stream0", 0, 2, dmGraphics::TYPE_BYTE, true);
    TEST_STREAM_DECLARATION(stream_declaration->m_Streams, "stream1", 1, 4, dmGraphics::TYPE_FLOAT, false);

    #undef TEST_STREAM_DECLARATION

    #define TEST_STREAM(streams, name, ix, location, size, type, normalize) \
        ASSERT_TRUE(streams[ix].m_NameHash == dmHashString64(name)); \
        ASSERT_EQ(streams[ix].m_Location, location); \
        ASSERT_EQ(streams[ix].m_Size, size); \
        ASSERT_EQ(streams[ix].m_Type, type); \
        ASSERT_EQ(streams[ix].m_Normalize, normalize);

    // Test that the stream declaration has been passed to the vertex declaration
    dmGraphics::HVertexDeclaration vertex_declaration = dmGraphics::NewVertexDeclaration(m_Context, stream_declaration);
    dmGraphics::VertexDeclaration* vx = (dmGraphics::VertexDeclaration*) vertex_declaration;
    ASSERT_EQ(vx->m_StreamCount, 2);
    TEST_STREAM(vx->m_Streams, "stream0", 0, -1, 2, dmGraphics::TYPE_BYTE, true);
    TEST_STREAM(vx->m_Streams, "stream1", 1, -1, 4, dmGraphics::TYPE_FLOAT, false);

    #undef TEST_STREAM

    uint32_t vx_stride = dmGraphics::GetVertexDeclarationStride(vertex_declaration);
    ASSERT_EQ(2 + 4 * sizeof(float), vx_stride);

    dmGraphics::DeleteVertexDeclaration(vertex_declaration);
    dmGraphics::DeleteVertexStreamDeclaration(stream_declaration);
}

// Created declarations must initialize reserved bytes and hash identical layouts equally.
TEST_F(dmGraphicsTest, HashInitializedVertexDeclarations)
{
    dmGraphics::HVertexStreamDeclaration stream_declaration = dmGraphics::NewVertexStreamDeclaration(m_Context);
    dmGraphics::AddVertexStream(stream_declaration, "position", 3, dmGraphics::TYPE_FLOAT, false);
    dmGraphics::AddVertexStream(stream_declaration, "texcoord0", 2, dmGraphics::TYPE_FLOAT, false);
    dmGraphics::HVertexDeclaration declarations[] = {
        dmGraphics::NewVertexDeclaration(m_Context, stream_declaration),
        dmGraphics::NewVertexDeclaration(m_Context, stream_declaration),
    };
    for (uint32_t i = 0; i < 2; ++i)
    {
        ASSERT_EQ(2u, declarations[i]->m_StreamCount);
        for (uint32_t j = 0; j < declarations[i]->m_StreamCount; ++j)
        {
            const dmGraphics::VertexDeclaration::Stream& stream = declarations[i]->m_Streams[j];
            ASSERT_EQ(0u, stream.m_Reserved0);
            for (uint32_t k = 0; k < DM_ARRAY_SIZE(stream.m_Reserved1); ++k)
                ASSERT_EQ(0u, stream.m_Reserved1[k]);
        }
    }

    uint32_t hashes[3];
    for (uint32_t i = 0; i < 3; ++i)
    {
        dmGraphics::HVertexDeclaration declaration = declarations[i == 0 ? 0 : 1];
        if (i == 2)
            ASSERT_TRUE(dmGraphics::SetStreamOffset(declaration, 1, 16));
        HashState32 state;
        dmHashInit32(&state, false);
        dmGraphics::HashVertexDeclaration(&state, declaration);
        hashes[i] = dmHashFinal32(&state);
    }
    ASSERT_EQ(hashes[0], hashes[1]);
    ASSERT_NE(hashes[1], hashes[2]);

    const uint32_t offsets[] = { 0, 16 };
    dmGraphics::HVertexDeclaration padded = dmGraphics::NewVertexDeclaration(m_Context, stream_declaration, 24, offsets);
    ASSERT_EQ(16u, padded->m_Streams[1].m_Offset);
    ASSERT_EQ(24u, padded->m_Stride);
    HashState32 state;
    dmHashInit32(&state, false);
    dmGraphics::HashVertexDeclaration(&state, padded);
    ASSERT_EQ(hashes[2], dmHashFinal32(&state));
    dmGraphics::DeleteVertexDeclaration(padded);

    dmGraphics::DeleteVertexDeclaration(declarations[0]);
    dmGraphics::DeleteVertexDeclaration(declarations[1]);
    dmGraphics::DeleteVertexStreamDeclaration(stream_declaration);
}

static dmGraphics::ShaderResourceBinding VertexInput(const char* name, uint16_t binding)
{
    dmGraphics::ShaderResourceBinding input = {};
    input.m_NameHash = dmHashString64(name);
    input.m_Binding = binding;
    input.m_StageFlags = dmGraphics::SHADER_STAGE_FLAG_VERTEX;
    return input;
}

// Pipeline keys must distinguish reordered attributes, packed colors, normalization and instance stepping.
TEST_F(dmGraphicsTest, VertexLayoutPipelineHash)
{
    using namespace dmGraphics;
    struct Layout
    {
        const char*        m_First;
        const char*        m_Second;
        Type               m_Type;
        uint32_t           m_Components;
        bool               m_Normalize;
        VertexStepFunction m_Step;
    };
    const Layout layouts[] = {
        { "color", "tint",  TYPE_FLOAT,         4, false, VERTEX_STEP_FUNCTION_VERTEX },
        { "tint",  "color", TYPE_FLOAT,         4, false, VERTEX_STEP_FUNCTION_VERTEX },
        { "color", "tint",  TYPE_FLOAT,         3, false, VERTEX_STEP_FUNCTION_VERTEX },
        { "color", "tint",  TYPE_UNSIGNED_BYTE, 4, false, VERTEX_STEP_FUNCTION_VERTEX },
        { "color", "tint",  TYPE_UNSIGNED_BYTE, 4, true,  VERTEX_STEP_FUNCTION_VERTEX },
        { "color", "tint",  TYPE_FLOAT,         4, false, VERTEX_STEP_FUNCTION_INSTANCE },
    };
    dmArray<ShaderResourceBinding> inputs;
    inputs.SetCapacity(2);
    inputs.Push(VertexInput("color", 0));
    inputs.Push(VertexInput("tint", 1));
    dmArray<VertexDeclaration::Stream> resolved_streams;
    dmhash_t hashes[DM_ARRAY_SIZE(layouts)];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(layouts); ++i)
    {
        const Layout& layout = layouts[i];
        HVertexStreamDeclaration streams = NewVertexStreamDeclaration(m_Context, layout.m_Step);
        AddVertexStream(streams, layout.m_First, 4, TYPE_FLOAT, false);
        AddVertexStream(streams, layout.m_Second, layout.m_Components, layout.m_Type, layout.m_Normalize);
        HVertexDeclaration declaration = NewVertexDeclaration(m_Context, streams, 32);
        VertexDeclaration resolved;
        ResolveVertexDeclaration(declaration, inputs, resolved_streams, &resolved);
        hashes[i] = resolved.m_PipelineHash;
        for (uint32_t j = 0; j < i; ++j)
        {
            ASSERT_NE(hashes[j], hashes[i]);
        }

        DeleteVertexDeclaration(declaration);
        DeleteVertexStreamDeclaration(streams);
    }
}

// Trailing data must affect fixed-stride pipelines only through stride, even when declared as an unused stream.
TEST_F(dmGraphicsTest, VertexLayoutPipelineStride)
{
    using namespace dmGraphics;
    HVertexStreamDeclaration streams = NewVertexStreamDeclaration(m_Context);
    AddVertexStream(streams, "position", 3, TYPE_FLOAT, false);
    HVertexDeclaration declarations[4] = {
        NewVertexDeclaration(m_Context, streams),
        NewVertexDeclaration(m_Context, streams, 12),
        NewVertexDeclaration(m_Context, streams, 16),
    };
    AddVertexStream(streams, "unused", 1, TYPE_FLOAT, false);
    declarations[3] = NewVertexDeclaration(m_Context, streams);
    dmArray<ShaderResourceBinding> inputs;
    inputs.SetCapacity(1);
    inputs.Push(VertexInput("position", 0));
    dmArray<VertexDeclaration::Stream> resolved_streams;
    dmhash_t layout_hashes[DM_ARRAY_SIZE(declarations)];
    dmhash_t hashes[DM_ARRAY_SIZE(declarations)];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(declarations); ++i)
    {
        VertexDeclaration resolved;
        ResolveVertexDeclaration(declarations[i], inputs, resolved_streams, &resolved);
        layout_hashes[i] = resolved.m_PipelineHash;
        HashState64 state;
        dmHashInit64(&state, false);
        HashVertexDeclarationWithStride(&state, &resolved);
        hashes[i] = dmHashFinal64(&state);
    }

    ASSERT_EQ(hashes[0], hashes[1]);
    ASSERT_NE(hashes[0], hashes[2]);
    ASSERT_EQ(layout_hashes[0], layout_hashes[1]);
    ASSERT_EQ(layout_hashes[0], layout_hashes[2]);
    ASSERT_EQ(layout_hashes[2], layout_hashes[3]);
    ASSERT_EQ(hashes[2], hashes[3]);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(declarations); ++i)
    {
        DeleteVertexDeclaration(declarations[i]);
    }

    DeleteVertexStreamDeclaration(streams);
}

// Each stream field must affect batching, including the upper bits of its name hash.
TEST(VertexDeclaration, HashIncludesStreamFields)
{
    dmGraphics::VertexDeclaration::Stream stream = {};
    stream.m_NameHash = dmHashString64("position");
    stream.m_Location = -1;
    stream.m_Size = 3;
    stream.m_Type = dmGraphics::TYPE_FLOAT;

    dmGraphics::VertexDeclaration::Stream streams[] = { stream, stream, stream, stream, stream, stream, stream };
    streams[1].m_NameHash ^= (uint64_t) 1 << 32;
    streams[2].m_Location = 1;
    streams[3].m_Size = 4;
    streams[4].m_Offset = 4;
    streams[5].m_Type = dmGraphics::TYPE_SHORT;
    streams[6].m_Normalize = true;

    dmGraphics::VertexDeclaration declaration = {};
    declaration.m_StreamCount = 1;
    uint32_t original_hash = 0;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(streams); ++i)
    {
        declaration.m_Streams = &streams[i];
        HashState32 state;
        dmHashInit32(&state, false);
        dmGraphics::HashVertexDeclaration(&state, &declaration);
        uint32_t hash = dmHashFinal32(&state);
        if (i == 0)
            original_hash = hash;
        else
            ASSERT_NE(original_hash, hash);
    }
}

TEST_F(dmGraphicsTest, VertexDeclaration)
{
    float v[] = { 0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f };
    dmGraphics::HVertexBuffer vertex_buffer = dmGraphics::NewVertexBuffer(m_Context, sizeof(v), (void*)v, dmGraphics::BUFFER_USAGE_STREAM_DRAW);

    dmGraphics::HVertexStreamDeclaration stream_declaration = dmGraphics::NewVertexStreamDeclaration(m_Context);
    dmGraphics::AddVertexStream(stream_declaration, "position", 3, dmGraphics::TYPE_FLOAT, false);
    dmGraphics::AddVertexStream(stream_declaration, "uv",       2, dmGraphics::TYPE_FLOAT, false);
    dmGraphics::HVertexDeclaration vertex_declaration = dmGraphics::NewVertexDeclaration(m_Context, stream_declaration);

    dmGraphics::EnableVertexBuffer(m_Context, vertex_buffer, 0);
    dmGraphics::EnableVertexDeclaration(m_Context, vertex_declaration, 0);

    float p[] = { 0.0f, 1.0f, 2.0f, 5.0f, 6.0f, 7.0f };
    ASSERT_EQ(sizeof(p) / 2, m_NullContext->m_VertexStreams[0][0].m_Size);
    ASSERT_EQ(0, memcmp(p, m_NullContext->m_VertexStreams[0][0].m_Source, 3 * sizeof(float)));
    float uv[] = { 3.0f, 4.0f, 8.0f, 9.0f };
    ASSERT_EQ(sizeof(uv) / 2, m_NullContext->m_VertexStreams[0][1].m_Size);
    ASSERT_EQ(0, memcmp(uv, m_NullContext->m_VertexStreams[0][1].m_Source, 2 * sizeof(float)));

    dmGraphics::DisableVertexDeclaration(m_Context, vertex_declaration);

    ASSERT_EQ(0u, m_NullContext->m_VertexStreams[0][0].m_Size);
    ASSERT_EQ(0u, m_NullContext->m_VertexStreams[0][1].m_Size);

    dmGraphics::DeleteVertexDeclaration(vertex_declaration);
    dmGraphics::DeleteVertexBuffer(vertex_buffer);
    dmGraphics::DeleteVertexStreamDeclaration(stream_declaration);
}

TEST_F(dmGraphicsTest, VertexDeclarationMoreThan8Streams)
{
    // Create a vertex declaration with more than 8 streams (e.g. 10)
    const uint32_t num_streams = 10;
    float v[20]; // 2 vertices, 10 floats each (stream0..stream9 per vertex)
    for (uint32_t i = 0; i < 20; ++i)
    {
        v[i] = (float) i;
    }

    dmGraphics::HVertexBuffer vertex_buffer = dmGraphics::NewVertexBuffer(m_Context, sizeof(v), (void*)v, dmGraphics::BUFFER_USAGE_STREAM_DRAW);

    dmGraphics::HVertexStreamDeclaration stream_declaration = dmGraphics::NewVertexStreamDeclaration(m_Context);
    for (uint32_t i = 0; i < num_streams; ++i)
    {
        char name[16];
        dmSnPrintf(name, sizeof(name), "stream%u", i);
        dmGraphics::AddVertexStream(stream_declaration, name, 1, dmGraphics::TYPE_FLOAT, false);
    }

    dmGraphics::HVertexDeclaration vertex_declaration = dmGraphics::NewVertexDeclaration(m_Context, stream_declaration);
    dmGraphics::VertexDeclaration* vx = (dmGraphics::VertexDeclaration*) vertex_declaration;
    ASSERT_EQ(num_streams, (uint32_t) vx->m_StreamCount);
    ASSERT_EQ(num_streams * sizeof(float), (uint32_t) dmGraphics::GetVertexDeclarationStride(vertex_declaration));

    dmGraphics::EnableVertexBuffer(m_Context, vertex_buffer, 0);
    dmGraphics::EnableVertexDeclaration(m_Context, vertex_declaration, 0);

    // Verify that enabling the vertex declaration bound all streams correctly
    for (uint32_t i = 0; i < num_streams; ++i)
    {
        ASSERT_EQ(4u, (uint32_t) m_NullContext->m_VertexStreams[0][i].m_Size);
        ASSERT_EQ(num_streams * sizeof(float), (uint32_t) m_NullContext->m_VertexStreams[0][i].m_Stride);
        const float* src = (const float*) m_NullContext->m_VertexStreams[0][i].m_Source;
        ASSERT_NE((void*)0, (void*)src);
        ASSERT_EQ((float)i, *src);
    }

    dmGraphics::DisableVertexDeclaration(m_Context, vertex_declaration);

    // Verify all streams were disabled
    for (uint32_t i = 0; i < num_streams; ++i)
    {
        ASSERT_EQ(0u, (uint32_t) m_NullContext->m_VertexStreams[0][i].m_Size);
    }

    dmGraphics::DeleteVertexDeclaration(vertex_declaration);
    dmGraphics::DeleteVertexBuffer(vertex_buffer);
    dmGraphics::DeleteVertexStreamDeclaration(stream_declaration);
}

TEST_F(dmGraphicsTest, Drawing)
{
    float v[] = { 0.0f, 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 9.0f, 10.0f, 11.0f, 12.0f, 13.0f, 14.0f };
    uint32_t i[] = { 0, 1, 2, 2, 1, 0 };

    dmGraphics::HVertexStreamDeclaration stream_declaration = dmGraphics::NewVertexStreamDeclaration(m_Context);
    dmGraphics::AddVertexStream(stream_declaration, "position", 3, dmGraphics::TYPE_FLOAT, false);
    dmGraphics::AddVertexStream(stream_declaration, "uv",       2, dmGraphics::TYPE_FLOAT, false);

    dmGraphics::HVertexDeclaration vd = dmGraphics::NewVertexDeclaration(m_Context, stream_declaration);
    dmGraphics::HVertexBuffer vb = dmGraphics::NewVertexBuffer(m_Context, sizeof(v), v, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    dmGraphics::HIndexBuffer ib = dmGraphics::NewIndexBuffer(m_Context, sizeof(i), i, dmGraphics::BUFFER_USAGE_STREAM_DRAW);

    dmGraphics::EnableVertexBuffer(m_Context, vb, 0);

    dmGraphics::EnableVertexDeclaration(m_Context, vd, 0);
    dmGraphics::DrawElements(m_Context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 6, dmGraphics::TYPE_UNSIGNED_INT, ib, 1);
    dmGraphics::DisableVertexDeclaration(m_Context, vd);

    dmGraphics::EnableVertexDeclaration(m_Context, vd, 0);
    dmGraphics::DrawElements(m_Context, dmGraphics::PRIMITIVE_TRIANGLES, 3, 6, dmGraphics::TYPE_UNSIGNED_INT, ib, 1);
    dmGraphics::DisableVertexDeclaration(m_Context, vd);

    dmGraphics::EnableVertexDeclaration(m_Context, vd, 0);
    dmGraphics::Draw(m_Context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 6, 1);
    dmGraphics::DisableVertexDeclaration(m_Context, vd);

    dmGraphics::DisableVertexBuffer(m_Context, vb);

    dmGraphics::DeleteIndexBuffer(ib);
    dmGraphics::DeleteVertexBuffer(vb);
    dmGraphics::DeleteVertexDeclaration(vd);
    dmGraphics::DeleteVertexStreamDeclaration(stream_declaration);
}

// Uniform-buffer allocation follows the context capability, allowing the legacy
// material path to be tested without pretending a supported allocation failed.
TEST_F(dmGraphicsTest, TestUniformBufferCapability)
{
    ASSERT_TRUE(dmGraphics::IsContextFeatureSupported(m_Context, dmGraphics::CONTEXT_FEATURE_UNIFORM_BUFFER));
    dmGraphics::HUniformBuffer buffer = dmGraphics::NewUniformBuffer(m_Context, 0, 16);
    ASSERT_NE((dmGraphics::HUniformBuffer) 0, buffer);
    dmGraphics::DeleteUniformBuffer(m_Context, buffer);

    m_NullContext->m_BaseContext.m_ContextFeatureSupport &= ~(1 << dmGraphics::CONTEXT_FEATURE_UNIFORM_BUFFER);
    ASSERT_FALSE(dmGraphics::IsContextFeatureSupported(m_Context, dmGraphics::CONTEXT_FEATURE_UNIFORM_BUFFER));
    ASSERT_EQ((dmGraphics::HUniformBuffer) 0, dmGraphics::NewUniformBuffer(m_Context, 0, 16));
    dmGraphics::SetContextFeatureSupported(&m_NullContext->m_BaseContext, dmGraphics::CONTEXT_FEATURE_UNIFORM_BUFFER);
}

// Block lookup preserves compiled offsets, padding, and binding locations, and
// its context-local program version invalidates cached reflection after successful or failed reloads.
TEST_F(dmGraphicsTest, TestUniformBufferBindingReflection)
{
    const char* shader_source = "void main() {}";
    dmGraphics::ShaderDescBuilder builder;
    builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, shader_source, strlen(shader_source));
    builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, shader_source, strlen(shader_source));

    dmGraphics::ShaderDesc::ResourceMember factor = {};
    factor.m_Name = "factor";
    factor.m_NameHash = dmHashString64(factor.m_Name);
    factor.m_Type.m_Type.m_ShaderType = dmGraphics::ShaderDesc::SHADER_TYPE_VEC4;
    builder.AddTypeMemberWithMembers("PbrMetallicRoughness", &factor, 1);

    dmGraphics::ShaderDesc::ResourceMember members[2] = {};
    members[0] = factor;
    members[0].m_Name = "common";
    members[0].m_NameHash = dmHashString64(members[0].m_Name);
    members[1].m_Name = "metallicRoughness";
    members[1].m_NameHash = dmHashString64(members[1].m_Name);
    members[1].m_Offset = 16;
    members[1].m_Type.m_UseTypeIndex = true;
    members[1].m_Type.m_Type.m_TypeIndex = 0;
    builder.AddTypeMemberWithMembers("PbrMaterial", members, DM_ARRAY_SIZE(members));
    builder.AddUniformBuffer("PbrMaterial", 3, 1, 48);
    builder.AddTexture("materialTexture", 4, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);
    dmGraphics::ShaderDesc* desc = builder.Get();
    desc->m_Reflection.m_UniformBuffers[0].m_Set = 2;
    desc->m_Reflection.m_UniformBuffers[0].m_InstanceName = "materialInstance";
    desc->m_Reflection.m_UniformBuffers[0].m_InstanceNameHash = dmHashString64("materialInstance");

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_Context, desc, 0, 0);
    ASSERT_NE((dmGraphics::HProgram) 0, program);
    const uint64_t version = dmGraphics::GetProgramVersion(program);
    ASSERT_EQ(1ULL, version); // A new context starts its own sequence.

    dmGraphics::UniformBufferBindingInfo info = {};
    ASSERT_TRUE(dmGraphics::GetUniformBufferBinding(program, dmHashString64("PbrMaterial"), &info));
    ASSERT_STREQ("PbrMaterial", info.m_Name);
    ASSERT_STREQ("materialInstance", info.m_InstanceName);
    ASSERT_EQ(dmHashString64("PbrMaterial"), info.m_NameHash);
    ASSERT_EQ(2u, info.m_NumTypes);
    ASSERT_EQ(1u, info.m_RootTypeIndex);
    ASSERT_EQ(48u, info.m_Size);
    ASSERT_EQ(2u, info.m_Set);
    ASSERT_EQ(3u, info.m_Binding);
    ASSERT_EQ(16u, info.m_Types[info.m_RootTypeIndex].m_Members[1].m_Offset);
    ASSERT_EQ(0u, info.m_Types[info.m_RootTypeIndex].m_Members[1].m_Type.m_TypeIndex);
    ASSERT_EQ(dmGraphics::GetUniformBufferLayout(info.m_RootTypeIndex, info.m_Types, info.m_NumTypes), info.m_Layout);
    ASSERT_FALSE(dmGraphics::GetUniformBufferBinding(program, dmHashString64("materialInstance"), &info));
    ASSERT_FALSE(dmGraphics::GetUniformBufferBinding(program, dmHashString64("materialTexture"), &info));
    ASSERT_EQ(48u, info.m_Size);
    ASSERT_EQ(version, dmGraphics::GetProgramVersion(program));

    desc->m_Reflection.m_UniformBuffers[0].m_Set = 1;
    desc->m_Reflection.m_UniformBuffers[0].m_Binding = 5;
    desc->m_Reflection.m_UniformBuffers[0].m_Bindinginfo.m_BlockSize = 64;
    desc->m_Reflection.m_Types[1].m_Members[1].m_Offset = 32;
    ASSERT_TRUE(dmGraphics::ReloadProgram(m_Context, program, desc, 0, 0));
    const uint64_t reloaded_version = dmGraphics::GetProgramVersion(program);
    ASSERT_NE(version, reloaded_version);
    const dmGraphics::UniformBufferLayout old_layout = info.m_Layout;
    ASSERT_TRUE(dmGraphics::GetUniformBufferBinding(program, dmHashString64("PbrMaterial"), &info));
    ASSERT_EQ(1u, info.m_Set);
    ASSERT_EQ(5u, info.m_Binding);
    ASSERT_EQ(64u, info.m_Size);
    ASSERT_EQ(32u, info.m_Types[info.m_RootTypeIndex].m_Members[1].m_Offset);
    ASSERT_NE(old_layout, info.m_Layout);

    dmGraphics::HProgram second_program = dmGraphics::NewProgram(m_Context, desc, 0, 0);
    ASSERT_NE(reloaded_version, dmGraphics::GetProgramVersion(second_program));
    dmGraphics::DeleteProgram(m_Context, second_program);

    dmGraphics::ShaderDescBuilder invalid_builder;
    ASSERT_FALSE(dmGraphics::ReloadProgram(m_Context, program, invalid_builder.Get(), 0, 0));
    ASSERT_NE(reloaded_version, dmGraphics::GetProgramVersion(program));
    ASSERT_FALSE(dmGraphics::GetUniformBufferBinding(program, dmHashString64("PbrMaterial"), &info));
    dmGraphics::DeleteProgram(m_Context, program);
}

TEST_F(dmGraphicsTest, TestUniformBuffers)
{
    const char* vertex_data = ""
        "void main()\n"
        "{\n"
        "    gl_Position = vec4(1.0);\n"
        "}\n";

    const char* fragment_data = ""
        "uniform buf\n"
        "{\n"
        "    float f;\n"
        "    vec2 v2;\n"
        "    vec3 v3;\n"
        "    vec4 v4;\n"
        "};\n"

        "void main()\n"
        "{\n"
        "    gl_FragColor = vec4(1.0);\n"
        "}\n";

    struct ubo_data_t
    {
        float f;
        float v2[2];
        float v3[3];
        float v4[4];
    } ubo_data;

    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, vertex_data, (uint32_t) strlen(vertex_data));
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, fragment_data, (uint32_t) strlen(fragment_data));

    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);

    uint32_t offset = 0;

    dmGraphics::ShaderDesc::ResourceMember buf_members[4] = {};
    buf_members[0].m_Name                     = "f";
    buf_members[0].m_NameHash                 = dmHashString64(buf_members[0].m_Name);
    buf_members[0].m_Offset                   = offset;
    buf_members[0].m_Type.m_Type.m_ShaderType = dmGraphics::ShaderDesc::SHADER_TYPE_FLOAT;
    offset += sizeof(float);

    buf_members[1].m_Name                     = "v2";
    buf_members[1].m_NameHash                 = dmHashString64(buf_members[1].m_Name);
    buf_members[1].m_Offset                   = offset;
    buf_members[1].m_Type.m_Type.m_ShaderType = dmGraphics::ShaderDesc::SHADER_TYPE_VEC2;
    offset += sizeof(float) * 2;

    buf_members[2].m_Name                     = "v3";
    buf_members[2].m_NameHash                 = dmHashString64(buf_members[2].m_Name);
    buf_members[2].m_Offset                   = offset;
    buf_members[2].m_Type.m_Type.m_ShaderType = dmGraphics::ShaderDesc::SHADER_TYPE_VEC3;
    offset += sizeof(float) * 3;

    buf_members[3].m_Name                     = "v4";
    buf_members[3].m_NameHash                 = dmHashString64(buf_members[3].m_Name);
    buf_members[3].m_Offset                   = offset;
    buf_members[3].m_Type.m_Type.m_ShaderType = dmGraphics::ShaderDesc::SHADER_TYPE_VEC4;
    offset += sizeof(float) * 4;

    shader_desc_builder.AddTypeMemberWithMembers("buf", buf_members, DM_ARRAY_SIZE(buf_members));
    shader_desc_builder.AddUniformBuffer("buf", 0, 0, offset);

    dmGraphics::ShaderDesc* shader = shader_desc_builder.Get();
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_Context, shader, 0, 0);

    dmGraphics::NullProgram* null_program = (dmGraphics::NullProgram*) program;
    ASSERT_EQ(1, null_program->m_UniformBuffers.Size());

    // Create a ubo with the same layout
    {
        dmGraphics::UniformBufferLayout& pgm_ubo_0 = null_program->m_BaseProgram.m_UniformBufferLayouts[0];

        dmGraphics::HUniformBuffer ubo = dmGraphics::NewUniformBuffer(m_Context, pgm_ubo_0, sizeof(ubo_data));
        dmGraphics::NullUniformBuffer* null_ubo = (dmGraphics::NullUniformBuffer*) ubo;

        dmGraphics::EnableProgram(m_Context, program);

        // Set the initial v4s data
        Vector4 constant(1.0f, 2.0f, 3.0f, 4.0f);
        const dmGraphics::Uniform* uniform_v4 = dmGraphics::GetUniform(program, dmHashString64("v4"));
        uint32_t uniform_v4_buffer_offset = UNIFORM_LOCATION_GET_OP2(uniform_v4->m_Location);
        dmGraphics::SetConstantV4(m_Context, &constant, 1, uniform_v4->m_Location);

        dmGraphics::Draw(m_Context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 0, 0);
        ASSERT_FALSE(null_ubo->m_UsedInDraw); // UBO not bound yet

        uint8_t* per_draw_uniforms = m_NullContext->m_PerDrawUniformData.Begin();
        float* written_floats = (float*) (per_draw_uniforms + uniform_v4_buffer_offset);

        ASSERT_NEAR(written_floats[0], 1.0f, EPSILON);
        ASSERT_NEAR(written_floats[1], 2.0f, EPSILON);
        ASSERT_NEAR(written_floats[2], 3.0f, EPSILON);
        ASSERT_NEAR(written_floats[3], 4.0f, EPSILON);

        // Bind a UBO and draw again, it should take values from the UBO instead.
        ubo_data.v4[0] = 5.0f;
        ubo_data.v4[1] = 6.0f;
        ubo_data.v4[2] = 7.0f;
        ubo_data.v4[3] = 8.0f;

        dmGraphics::SetUniformBuffer(m_Context, ubo, 0, sizeof(ubo_data), &ubo_data);
        dmGraphics::EnableUniformBuffer(m_Context, ubo, 0, 0);
        dmGraphics::EnableUniformBuffer(m_Context, ubo, 0, 0);
        ASSERT_EQ(null_ubo, m_NullContext->m_UniformBuffers[0][0]);

        dmGraphics::EnableUniformBuffer(m_Context, ubo, 0, 1);
        ASSERT_EQ(null_ubo, m_NullContext->m_UniformBuffers[0][0]);
        ASSERT_EQ(null_ubo, m_NullContext->m_UniformBuffers[0][1]);

        dmGraphics::Draw(m_Context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 0, 0);
        ASSERT_TRUE(null_ubo->m_UsedInDraw);

        ASSERT_NEAR(written_floats[0], 5.0f, EPSILON);
        ASSERT_NEAR(written_floats[1], 6.0f, EPSILON);
        ASSERT_NEAR(written_floats[2], 7.0f, EPSILON);
        ASSERT_NEAR(written_floats[3], 8.0f, EPSILON);

        dmGraphics::DisableUniformBuffer(m_Context, ubo);
        ASSERT_EQ((dmGraphics::NullUniformBuffer*) 0, m_NullContext->m_UniformBuffers[0][0]);
        ASSERT_EQ((dmGraphics::NullUniformBuffer*) 0, m_NullContext->m_UniformBuffers[0][1]);
        ASSERT_EQ(dmGraphics::UNUSED_BINDING_OR_SET, null_ubo->m_BaseUniformBuffer.m_BoundSet);
        ASSERT_EQ(dmGraphics::UNUSED_BINDING_OR_SET, null_ubo->m_BaseUniformBuffer.m_BoundBinding);
        dmGraphics::DisableProgram(m_Context);
        dmGraphics::DeleteUniformBuffer(m_Context, ubo);
    }

    // Create a ubo that doesn't match
    {
        dmGraphics::UniformBufferLayout mismatched_layout = (dmGraphics::UniformBufferLayout) -1;

        dmGraphics::HUniformBuffer ubo = dmGraphics::NewUniformBuffer(m_Context, mismatched_layout, 1337);
        dmGraphics::NullUniformBuffer* null_ubo = (dmGraphics::NullUniformBuffer*) ubo;

        dmGraphics::EnableUniformBuffer(m_Context, ubo, 0, 0);
        dmGraphics::EnableProgram(m_Context, program);

        dmGraphics::Draw(m_Context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 0, 0);
        ASSERT_FALSE(null_ubo->m_UsedInDraw);
        ASSERT_EQ((dmGraphics::NullUniformBuffer*) 0, m_NullContext->m_UniformBuffers[0][0]);
        ASSERT_EQ(dmGraphics::UNUSED_BINDING_OR_SET, null_ubo->m_BaseUniformBuffer.m_BoundSet);
        ASSERT_EQ(dmGraphics::UNUSED_BINDING_OR_SET, null_ubo->m_BaseUniformBuffer.m_BoundBinding);

        dmGraphics::DisableUniformBuffer(m_Context, ubo);
        dmGraphics::DisableProgram(m_Context);
        dmGraphics::DeleteUniformBuffer(m_Context, ubo);
    }

    dmGraphics::DeleteProgram(m_Context, program);
}

TEST_F(dmGraphicsTest, TestStorageBuffers)
{
    ASSERT_TRUE(dmGraphics::IsContextFeatureSupported(m_Context, dmGraphics::CONTEXT_FEATURE_STORAGE_BUFFER));

    dmGraphics::GraphicsContextLimits limits = {};
    dmGraphics::GetGraphicsContextLimits(m_Context, limits);
    ASSERT_GT(limits.m_MaxStorageBufferRange, 0u);
    ASSERT_GT(limits.m_MaxStorageBuffersPerStage, 0u);
    ASSERT_EQ((dmGraphics::HStorageBuffer) 0, dmGraphics::NewStorageBuffer(
        m_Context, 3, 0, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW));

    uint32_t initial_data[] = { 1, 2, 3, 4 };
    dmGraphics::HStorageBuffer storage_buffer = dmGraphics::NewStorageBuffer(
        m_Context, sizeof(initial_data), initial_data, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
    ASSERT_NE((dmGraphics::HStorageBuffer) 0, storage_buffer);
    ASSERT_EQ(sizeof(initial_data), dmGraphics::GetStorageBufferSize(m_Context, storage_buffer));

    dmGraphics::NullStorageBuffer* null_buffer = (dmGraphics::NullStorageBuffer*) storage_buffer;
    ASSERT_EQ(0, memcmp(initial_data, null_buffer->m_Buffer, sizeof(initial_data)));

    uint32_t replacement = 42;
    dmGraphics::SetStorageBufferSubData(m_Context, storage_buffer, sizeof(uint32_t), sizeof(replacement), &replacement);
    ASSERT_EQ(replacement, ((uint32_t*) null_buffer->m_Buffer)[1]);

    const uint32_t unchanged = ((uint32_t*) null_buffer->m_Buffer)[3];
    dmGraphics::SetStorageBufferSubData(m_Context, storage_buffer, sizeof(initial_data), sizeof(replacement), &replacement);
    ASSERT_EQ(unchanged, ((uint32_t*) null_buffer->m_Buffer)[3]);

    dmGraphics::SetStorageBufferData(m_Context, storage_buffer, 3, initial_data, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
    ASSERT_EQ(sizeof(initial_data), dmGraphics::GetStorageBufferSize(m_Context, storage_buffer));

    uint32_t resized_data[] = { 5, 6, 7, 8, 9, 10 };
    dmGraphics::SetStorageBufferData(m_Context, storage_buffer, sizeof(resized_data), resized_data, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    ASSERT_EQ(sizeof(resized_data), dmGraphics::GetStorageBufferSize(m_Context, storage_buffer));
    ASSERT_EQ(0, memcmp(resized_data, null_buffer->m_Buffer, sizeof(resized_data)));

    dmGraphics::EnableStorageBuffer(m_Context, storage_buffer, 1, 2);
    ASSERT_EQ(null_buffer, m_NullContext->m_StorageBuffers[1][2]);
    dmGraphics::DisableStorageBuffer(m_Context, storage_buffer);
    ASSERT_EQ((dmGraphics::NullStorageBuffer*) 0, m_NullContext->m_StorageBuffers[1][2]);

    dmGraphics::DeleteStorageBuffer(m_Context, storage_buffer);
}

TEST_F(dmGraphicsTest, TestUniformBufferLayoutCompatibility)
{
    const dmhash_t info_hash   = dmHashString64("info");
    const dmhash_t lights_hash = dmHashString64("lights");
    const dmhash_t tail_hash   = dmHashString64("tail");
    const dmhash_t light_hash  = dmHashString64("Light");
    const dmhash_t buffer_hash = dmHashString64("Buffer");
    const dmhash_t color_hash  = dmHashString64("color");

    auto MakeLayout = [&](uint32_t light_count, bool trailing_array)
    {
        dmGraphics::ShaderResourceMember light_members[1];
        dmGraphics::ShaderResourceMember buffer_members[3];
        dmGraphics::ShaderResourceTypeInfo types[2];
        memset(light_members, 0, sizeof(light_members));
        memset(buffer_members, 0, sizeof(buffer_members));
        memset(types, 0, sizeof(types));

        light_members[0].m_Name                = (char*) "color";
        light_members[0].m_NameHash            = color_hash;
        light_members[0].m_Type.m_ShaderType   = dmGraphics::ShaderDesc::SHADER_TYPE_VEC4;
        light_members[0].m_Type.m_UseTypeIndex = 0;
        light_members[0].m_ElementCount        = 1;

        buffer_members[0].m_Name                = trailing_array ? (char*) "info" : (char*) "lights";
        buffer_members[0].m_NameHash            = trailing_array ? info_hash : lights_hash;
        buffer_members[0].m_ElementCount        = trailing_array ? 1 : light_count;
        buffer_members[0].m_Type.m_UseTypeIndex = trailing_array ? 0 : 1;
        if (trailing_array)
            buffer_members[0].m_Type.m_ShaderType = dmGraphics::ShaderDesc::SHADER_TYPE_VEC4;
        else
            buffer_members[0].m_Type.m_TypeIndex = 1;

        buffer_members[1].m_Name                = trailing_array ? (char*) "lights" : (char*) "tail";
        buffer_members[1].m_NameHash            = trailing_array ? lights_hash : tail_hash;
        buffer_members[1].m_ElementCount        = trailing_array ? light_count : 1;
        buffer_members[1].m_Type.m_UseTypeIndex = trailing_array ? 1 : 0;
        if (trailing_array)
            buffer_members[1].m_Type.m_TypeIndex = 1;
        else
            buffer_members[1].m_Type.m_ShaderType = dmGraphics::ShaderDesc::SHADER_TYPE_VEC4;

        types[0].m_Name        = (char*) "Buffer";
        types[0].m_NameHash    = buffer_hash;
        types[0].m_Members     = buffer_members;
        types[0].m_MemberCount = 2;

        types[1].m_Name        = (char*) "Light";
        types[1].m_NameHash    = light_hash;
        types[1].m_Members     = light_members;
        types[1].m_MemberCount = 1;

        dmGraphics::UpdateShaderTypesOffsets(types, DM_ARRAY_SIZE(types));

        return dmGraphics::GetUniformBufferLayout(0, types, DM_ARRAY_SIZE(types));
    };

    dmGraphics::UniformBufferLayout trailing_4  = MakeLayout(4, true);
    dmGraphics::UniformBufferLayout trailing_32 = MakeLayout(32, true);

    ASSERT_NE(trailing_4, trailing_32);
    ASSERT_TRUE(dmGraphics::IsUniformBufferLayoutCompatible(trailing_4, 64, trailing_4, 16));
    ASSERT_FALSE(dmGraphics::IsUniformBufferLayoutCompatible(trailing_4, 16, trailing_4, 64));
    ASSERT_FALSE(dmGraphics::IsUniformBufferLayoutCompatible(trailing_32, 64, trailing_4, 16));

    dmGraphics::UniformBufferLayout non_trailing_4  = MakeLayout(4, false);
    dmGraphics::UniformBufferLayout non_trailing_32 = MakeLayout(32, false);

    ASSERT_NE(non_trailing_4, non_trailing_32);
    ASSERT_FALSE(dmGraphics::IsUniformBufferLayoutCompatible(non_trailing_32, 64, non_trailing_4, 16));
}

TEST_F(dmGraphicsTest, TestProgram)
{
    const char* vertex_data = ""
            "uniform mediump mat4 view_proj;\n"
            "uniform mediump mat4 world;\n"

            "attribute mediump vec4 position;\n"
            "attribute mediump vec2 texcoord0;\n"

            "varying mediump vec2 var_texcoord0;\n"

            "void main()\n"
            "{\n"
            "    // NOTE: world isn't used here. Sprite positions are already transformed\n"
            "    // prior to rendering but the world-transform is set for sorting.\n"
            "   gl_Position = view_proj * vec4(position.xyz, 1.0);\n"
            "   var_texcoord0 = texcoord0;\n"
            "}\n";
    const char* fragment_data = ""
            "varying mediump vec4 position;\n"
            "varying mediump vec2 var_texcoord0;\n"

            "uniform lowp sampler2D texture_sampler;\n"
            "uniform lowp vec4 tint;\n"

            "void main()\n"
            "{\n"
            "    // Pre-multiply alpha since all runtime textures already are\n"
            "    lowp vec4 tint_pm = vec4(tint.xyz * tint.w, tint.w);\n"
            "    gl_FragColor = texture2D(texture_sampler, var_texcoord0.xy) * tint_pm;\n"
            "}\n";

    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "texcoord0", 1, dmGraphics::ShaderDesc::SHADER_TYPE_VEC2);

    shader_desc_builder.AddTypeMember("view_proj", dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
    shader_desc_builder.AddTypeMember("world", dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
    shader_desc_builder.AddTypeMember("tint", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);

    shader_desc_builder.AddUniformBuffer("view_proj", 0, 0, dmGraphics::GetShaderTypeSize(dmGraphics::ShaderDesc::SHADER_TYPE_MAT4));
    shader_desc_builder.AddUniformBuffer("world", 1, 1, dmGraphics::GetShaderTypeSize(dmGraphics::ShaderDesc::SHADER_TYPE_MAT4));
    shader_desc_builder.AddUniformBuffer("tint", 2, 2, dmGraphics::GetShaderTypeSize(dmGraphics::ShaderDesc::SHADER_TYPE_VEC4));

    shader_desc_builder.AddTexture("texture_sampler", 3, dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D);

    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, vertex_data, (uint32_t) strlen(vertex_data));
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, fragment_data, (uint32_t) strlen(fragment_data));

    dmGraphics::ShaderDesc* shader = shader_desc_builder.Get();

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_Context, shader, 0, 0);
    ASSERT_EQ(4u, dmGraphics::GetUniformCount(program));

    const dmGraphics::Uniform* view_proj       = dmGraphics::GetUniform(program, dmHashString64("view_proj"));
    const dmGraphics::Uniform* world           = dmGraphics::GetUniform(program, dmHashString64("world"));
    const dmGraphics::Uniform* texture_sampler = dmGraphics::GetUniform(program, dmHashString64("texture_sampler"));
    const dmGraphics::Uniform* tint            = dmGraphics::GetUniform(program, dmHashString64("tint"));

    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, view_proj->m_Location);
    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, world->m_Location);
    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, texture_sampler->m_Location);
    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, tint->m_Location);

    ASSERT_STREQ("view_proj", view_proj->m_Name);
    ASSERT_EQ(dmGraphics::TYPE_FLOAT_MAT4, view_proj->m_Type);

    ASSERT_STREQ("world", world->m_Name);
    ASSERT_EQ(dmGraphics::TYPE_FLOAT_MAT4, world->m_Type);

    ASSERT_STREQ("texture_sampler", texture_sampler->m_Name);
    ASSERT_EQ(dmGraphics::TYPE_SAMPLER_2D, texture_sampler->m_Type);

    ASSERT_STREQ("tint", tint->m_Name);
    ASSERT_EQ(dmGraphics::TYPE_FLOAT_VEC4, tint->m_Type);

    uint32_t attribute_count = dmGraphics::GetAttributeCount(program);
    ASSERT_EQ(2, attribute_count);
    {
        dmhash_t         name_hash;
        dmGraphics::Type type;
        uint32_t         element_count;
        uint32_t         num_values;
        int32_t          location;
        dmGraphics::GetAttribute(program, 0, &name_hash, &type, &element_count, &num_values, &location);

        ASSERT_EQ(dmHashString64("position"), name_hash);
        ASSERT_EQ(dmGraphics::TYPE_FLOAT_VEC4, type);
        ASSERT_EQ(4, element_count);
        ASSERT_EQ(1, num_values);
        ASSERT_EQ(0, location);

        dmGraphics::GetAttribute(program, 1, &name_hash, &type, &element_count, &num_values, &location);

        ASSERT_EQ(dmHashString64("texcoord0"), name_hash);
        ASSERT_EQ(dmGraphics::TYPE_FLOAT_VEC2, type);
        ASSERT_EQ(2, element_count);
        ASSERT_EQ(1, num_values);
        ASSERT_EQ(1, location);
    }

    dmGraphics::EnableProgram(m_Context, program);
    Vector4 constant(1.0f, 2.0f, 3.0f, 4.0f);
    dmGraphics::SetConstantV4(m_Context, &constant, 1, tint->m_Location);
    Vector4 matrix[4] = {   Vector4(1.0f, 2.0f, 3.0f, 4.0f),
                            Vector4(5.0f, 6.0f, 7.0f, 8.0f),
                            Vector4(9.0f, 10.0f, 11.0f, 12.0f),
                            Vector4(13.0f, 14.0f, 15.0f, 16.0f) };
    dmGraphics::SetConstantM4(m_Context, matrix, 1, view_proj->m_Location);
    char* program_data_vs = new char[1024];
    *program_data_vs = 0;

    char* program_data_fs = new char[1024];
    *program_data_fs = 0;

    dmGraphics::ShaderDescBuilder shader_desc_reload;
    shader_desc_reload.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, program_data_vs, 1024);
    shader_desc_reload.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, program_data_fs, 1024);
    char error_buffer[4096] = {};
    dmGraphics::ReloadProgram(m_Context, program, shader_desc_reload.Get(), error_buffer, sizeof(error_buffer));

    delete [] program_data_vs;
    delete [] program_data_fs;

    dmGraphics::DisableProgram(m_Context);
    dmGraphics::DeleteProgram(m_Context, program);
}

TEST_F(dmGraphicsTest, TestComputeProgram)
{
    const char* compute_data = ""
        "#version 430 core\n"
        "layout(local_size_x = 1, local_size_y = 1, local_size_z = 1) in;\n"
        "layout(location = 0) uniform vec4 my_uniform;\n"
        "void main() {\n"
        "}\n";

    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddTypeMember("my_uniform", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    shader_desc_builder.AddUniform("my_uniform", 0, 0);

    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_COMPUTE, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM430, compute_data, (uint32_t) strlen(compute_data));

    dmGraphics::ShaderDesc* compute_desc = shader_desc_builder.Get();

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_Context, compute_desc, 0, 0);

    const dmGraphics::Uniform* my_uniform = dmGraphics::GetUniform(program, dmHashString64("my_uniform"));

    ASSERT_EQ(1, dmGraphics::GetUniformCount(program));
    ASSERT_EQ(0, my_uniform->m_Location);

    ASSERT_STREQ("my_uniform", my_uniform->m_Name);
    ASSERT_EQ(dmGraphics::TYPE_FLOAT_VEC4, my_uniform->m_Type);

    dmGraphics::DeleteProgram(m_Context, program);
}

// Verifies ordinary shaders reach the backend even above a conservative storage
// limit, preserving DX12 shaders whose read-only buffers use the larger SRV budget.
TEST_F(dmGraphicsTest, OrdinaryReadOnlyStorageBuffers)
{
    dmGraphics::GraphicsContext* graphics = (dmGraphics::GraphicsContext*)m_Context;
    uint32_t previous_limit = graphics->m_Limits.m_MaxStorageBuffersPerStage;
    graphics->m_Limits.m_MaxStorageBuffersPerStage = 8;
    dmGraphics::ShaderDescBuilder shader;
    shader.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "", 0);
    shader.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, "", 0);
    shader.AddTypeMember("value", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    dmGraphics::ShaderDesc::ResourceBinding storage[9] = {};
    const char* names[] = { "data0", "data1", "data2", "data3", "data4", "data5", "data6", "data7", "data8" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(storage); ++i)
    {
        storage[i].m_Name = names[i];
        storage[i].m_NameHash = dmHashString64(names[i]);
        storage[i].m_Binding = i;
        storage[i].m_StageFlags = dmGraphics::SHADER_STAGE_FLAG_VERTEX;
        storage[i].m_ResourceAccessFlags = dmGraphics::SHADER_RESOURCE_ACCESS_READ;
        storage[i].m_Type.m_UseTypeIndex = true;
        storage[i].m_Type.m_Type.m_TypeIndex = 0;
        storage[i].m_Bindinginfo.m_BlockSize = 16;
    }

    shader.Get()->m_Reflection.m_StorageBuffers.m_Data = storage;
    shader.Get()->m_Reflection.m_StorageBuffers.m_Count = DM_ARRAY_SIZE(storage);
    for (uint32_t mode = 0; mode < 2; ++mode)
    {
        char error[512] = {};
        dmGraphics::HProgram program = dmGraphics::NewProgram(m_Context, shader.Get(), mode ? 0 : error, mode ? 0 : sizeof(error));
        ASSERT_NE((dmGraphics::HProgram)0, program);
        ASSERT_EQ(9u, ((dmGraphics::Program*)program)->m_ShaderMeta.m_StorageBuffers.Size());
        dmGraphics::DeleteProgram(m_Context, program);
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(storage); ++i)
        {
            storage[i].m_StageFlags |= dmGraphics::SHADER_STAGE_FLAG_FRAGMENT;
        }
    }

    graphics->m_Limits.m_MaxStorageBuffersPerStage = previous_limit;
}

// Storage buffers remain bindable resources, but their type indices must not appear as settable uniforms.
TEST_F(dmGraphicsTest, StorageBuffersAreNotUniforms)
{
    dmGraphics::ShaderDescBuilder builder;
    builder.AddTypeMember("u_frame", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);

    const char* type_names[] = { "BufferA", "A", "BufferB", "B", "BufferC", "C", "BufferD", "D", "BufferE" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(type_names); ++i)
    {
        builder.AddTypeMember(type_names[i], dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    }

    builder.AddUniformBuffer("cs_uniforms", 5, 0, sizeof(dmVMath::Vector4));

    const char* buffer_names[] = { "BufferA", "BufferB", "BufferC", "BufferD", "BufferE" };
    dmGraphics::ShaderDesc::ResourceBinding storage_buffers[DM_ARRAY_SIZE(buffer_names)] = {};
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(storage_buffers); ++i)
    {
        storage_buffers[i].m_Name                     = buffer_names[i];
        storage_buffers[i].m_NameHash                 = dmHashString64(buffer_names[i]);
        storage_buffers[i].m_Binding                  = i;
        storage_buffers[i].m_StageFlags               = dmGraphics::SHADER_STAGE_FLAG_COMPUTE;
        storage_buffers[i].m_Type.m_UseTypeIndex      = true;
        storage_buffers[i].m_Type.m_Type.m_TypeIndex  = i * 2 + 1;
    }

    const char* compute_data = "#version 430\nlayout(local_size_x = 1) in;\nvoid main() {}\n";
    builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_COMPUTE, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM430,
                      compute_data, strlen(compute_data));

    dmGraphics::ShaderDesc* shader = builder.Get();
    shader->m_Reflection.m_StorageBuffers.m_Data = storage_buffers;
    shader->m_Reflection.m_StorageBuffers.m_Count = DM_ARRAY_SIZE(storage_buffers);

    dmGraphics::HProgram program = dmGraphics::NewProgram(m_Context, shader, 0, 0);
    ASSERT_NE((dmGraphics::HProgram) 0, program);

    dmGraphics::NullProgram* null_program = (dmGraphics::NullProgram*) program;
    ASSERT_EQ(DM_ARRAY_SIZE(buffer_names), null_program->m_BaseProgram.m_ShaderMeta.m_StorageBuffers.Size());
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(buffer_names); ++i)
    {
        const dmGraphics::ProgramResourceBinding& binding = null_program->m_BaseProgram.m_ResourceBindings[0][i];
        ASSERT_NE((dmGraphics::ShaderResourceBinding*) 0, binding.m_Res);
        ASSERT_EQ(dmGraphics::BINDING_FAMILY_STORAGE_BUFFER, binding.m_Res->m_BindingFamily);
        ASSERT_EQ(i, binding.m_StorageBufferUnit);
    }

    ASSERT_EQ(1u, dmGraphics::GetUniformCount(program));
    ASSERT_EQ(dmGraphics::INVALID_UNIFORM_LOCATION, dmGraphics::FindUniformLocation(program, "BufferE"));

    dmGraphics::Uniform uniform;
    dmGraphics::GetUniform(program, 0, &uniform);
    ASSERT_STREQ("u_frame", uniform.m_Name);
    ASSERT_EQ(dmGraphics::TYPE_FLOAT_VEC4, uniform.m_Type);

    dmGraphics::DeleteProgram(m_Context, program);
}

template <typename T>
struct VectorTypeContainer
{
    T m_Scalar;
    T m_Vec2[2];
    T m_Vec3[3];
    T m_Vec4[4];
    T m_Mat2[4];
    T m_Mat3[9];
    T m_Mat4[16];
};

static inline void AddAttribute(dmGraphics::VertexAttributeInfos& infos,
    float* values, uint32_t num_values,
    dmGraphics::VertexAttribute::SemanticType semantic_type,
    dmGraphics::VertexAttribute::DataType data_type,
    dmGraphics::VertexAttribute::VectorType value_vector_type,
    dmGraphics::VertexAttribute::VectorType vector_type)
{
    dmGraphics::VertexAttributeInfo* infos_array = (dmGraphics::VertexAttributeInfo*) infos.m_Infos;
    infos_array[infos.m_NumInfos].m_SemanticType    = semantic_type;
    infos_array[infos.m_NumInfos].m_DataType        = data_type;
    infos_array[infos.m_NumInfos].m_VectorType      = vector_type;
    infos_array[infos.m_NumInfos].m_ValuePtr        = (uint8_t*) values;
    infos_array[infos.m_NumInfos].m_ValueVectorType = value_vector_type;
    infos_array[infos.m_NumInfos].m_ElementCount   = dmGraphics::VectorTypeToElementCount(vector_type);
    infos.m_SemanticFlags[infos_array[infos.m_NumInfos].m_StepFunction] |= 1u << semantic_type;
    infos.m_NumInfos++;
}

static inline void InitializeVertexAttributeInfos(dmGraphics::VertexAttributeInfos& infos, uint32_t num_streams)
{
    dmGraphics::VertexAttributeInfo* infos_array = new dmGraphics::VertexAttributeInfo[num_streams];
    memset(infos_array, 0, sizeof(dmGraphics::VertexAttributeInfo) * num_streams);
    infos.m_Infos = infos_array;
}

static inline void DestroyVertexAttributeInfos(dmGraphics::VertexAttributeInfos& infos)
{
    delete[] (dmGraphics::VertexAttributeInfo*) infos.m_Infos;
}

static void AssertVectorTypeContainerFloat(const VectorTypeContainer<float>& expected, const VectorTypeContainer<float>& actual)
{
    ASSERT_NEAR(expected.m_Scalar, actual.m_Scalar, EPSILON);
    ASSERT_VECF(expected.m_Vec2, actual.m_Vec2, 2);
    ASSERT_VECF(expected.m_Vec3, actual.m_Vec3, 3);
    ASSERT_VECF(expected.m_Vec4, actual.m_Vec4, 4);
    ASSERT_VECF(expected.m_Mat2, actual.m_Mat2, 4);
    ASSERT_VECF(expected.m_Mat3, actual.m_Mat3, 9);
    ASSERT_VECF(expected.m_Mat4, actual.m_Mat4, 16);
}

static void RunAllAttributeTest(float* values, uint32_t num_values, dmGraphics::VertexAttribute::SemanticType semantic_type, dmGraphics::VertexAttribute::DataType data_type, dmGraphics::VertexAttribute::VectorType value_vector_type, const VectorTypeContainer<float>& expected)
{
    dmGraphics::VertexAttributeInfos attribute_infos;
    InitializeVertexAttributeInfos(attribute_infos, 7);

    AddAttribute(attribute_infos, values, num_values, semantic_type, data_type, value_vector_type, dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR);
    AddAttribute(attribute_infos, values, num_values, semantic_type, data_type, value_vector_type, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2);
    AddAttribute(attribute_infos, values, num_values, semantic_type, data_type, value_vector_type, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC3);
    AddAttribute(attribute_infos, values, num_values, semantic_type, data_type, value_vector_type, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4);
    AddAttribute(attribute_infos, values, num_values, semantic_type, data_type, value_vector_type, dmGraphics::VertexAttribute::VECTOR_TYPE_MAT2);
    AddAttribute(attribute_infos, values, num_values, semantic_type, data_type, value_vector_type, dmGraphics::VertexAttribute::VECTOR_TYPE_MAT3);
    AddAttribute(attribute_infos, values, num_values, semantic_type, data_type, value_vector_type, dmGraphics::VertexAttribute::VECTOR_TYPE_MAT4);
    attribute_infos.m_VertexStride = sizeof(expected);

    dmGraphics::WriteAttributeParams params = {};
    params.m_VertexAttributeInfos           = &attribute_infos;

    VectorTypeContainer<float> actual;

    dmGraphics::WriteAttributes((uint8_t*) &actual, 0, 1, params);
    AssertVectorTypeContainerFloat(expected, actual);

    DestroyVertexAttributeInfos(attribute_infos);
}

// Semantic masks retain the same semantic independently for vertex and instance attributes.
TEST_F(dmGraphicsTest, VertexAttributeSemanticFlags)
{
    dmGraphics::VertexAttributeInfo attributes[4] = {};
    const dmGraphics::VertexAttribute::SemanticType semantics[] = {
        dmGraphics::VertexAttribute::SEMANTIC_TYPE_POSITION,
        dmGraphics::VertexAttribute::SEMANTIC_TYPE_TEXCOORD,
        dmGraphics::VertexAttribute::SEMANTIC_TYPE_POSITION,
        dmGraphics::VertexAttribute::SEMANTIC_TYPE_NORMAL_MATRIX,
    };
    const dmGraphics::VertexStepFunction steps[] = {
        dmGraphics::VERTEX_STEP_FUNCTION_VERTEX,
        dmGraphics::VERTEX_STEP_FUNCTION_VERTEX,
        dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE,
        dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE,
    };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(attributes); ++i)
    {
        attributes[i].m_SemanticType = semantics[i];
        attributes[i].m_StepFunction = steps[i];
    }
    dmGraphics::VertexAttributeInfos infos;
    infos.m_Infos = attributes;
    infos.m_NumInfos = DM_ARRAY_SIZE(attributes);
    dmGraphics::VertexAttributeInfoMetadata metadata = dmGraphics::GetVertexAttributeInfosMetaData(infos);
    ASSERT_EQ((uint32_t)(dmGraphics::SEMANTIC_FLAG_POSITION | dmGraphics::SEMANTIC_FLAG_TEXCOORD), metadata.m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_VERTEX]);
    ASSERT_EQ((uint32_t)(dmGraphics::SEMANTIC_FLAG_POSITION | dmGraphics::SEMANTIC_FLAG_NORMAL_MATRIX), metadata.m_SemanticFlags[dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE]);
}

// Verifies normalized engine colors, defaults and packed overrides without changing raw integer conversion.
TEST_F(dmGraphicsTest, VertexAttributeNormalizedColor)
{
    dmGraphics::VertexAttributeInfos infos;
    InitializeVertexAttributeInfos(infos, 1);
    AddAttribute(infos, 0, 0, dmGraphics::VertexAttribute::SEMANTIC_TYPE_COLOR,
        dmGraphics::VertexAttribute::TYPE_UNSIGNED_BYTE, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4,
        dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4);
    dmGraphics::VertexAttributeInfo& info = ((dmGraphics::VertexAttributeInfo*) infos.m_Infos)[0];
    info.m_Normalize = true;
    infos.m_VertexStride = 4;
    dmGraphics::WriteAttributeParams params = {};
    params.m_VertexAttributeInfos = &infos;
    float colors[] = { -0.5f, 0.5f, 1.5f, 0.0f, 0.25f, 0.75f, 0.0f, 1.0f };
    const float* channels[] = { colors };
    dmGraphics::SetWriteAttributeStreamDesc(&params.m_Colors, channels, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4, 1, false);
    uint8_t actual[8] = {};
    uint8_t expected[] = { 0, 128, 255, 0, 64, 191, 0, 255 };
    ASSERT_EQ(actual + sizeof(actual), dmGraphics::WriteAttributes(actual, 0, 2, params));
    ASSERT_VEC(expected, actual, 8);

    // Missing alpha must be opaque in normalized storage too.
    dmGraphics::SetWriteAttributeStreamDesc(&params.m_Colors, channels, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC3, 1, true);
    uint8_t expected_rgb[] = { 0, 128, 255, 255 };
    dmGraphics::WriteAttributes(actual, 0, 1, params);
    ASSERT_VEC(expected_rgb, actual, 4);

    info.m_Normalize = false;
    uint8_t expected_raw[] = { 0, 0, 1, 1 };
    dmGraphics::WriteAttributes(actual, 0, 1, params);
    ASSERT_VEC(expected_raw, actual, 4);
    info.m_Normalize = true;

    memset(&params.m_Colors, 0, sizeof(params.m_Colors));
    uint8_t expected_default[] = { 255, 255, 255, 255 };
    dmGraphics::WriteAttributes(actual, 0, 1, params);
    ASSERT_VEC(expected_default, actual, 4);

    uint8_t packed[] = { 17, 128, 231, 64 };
    info.m_ValuePtr = packed;
    dmGraphics::WriteAttributes(actual, 0, 1, params);
    ASSERT_VEC(packed, actual, 4);
    info.m_ValueVectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_VEC3;
    uint8_t expected_packed_rgb[] = { 17, 128, 231, 255 };
    dmGraphics::WriteAttributes(actual, 0, 1, params);
    ASSERT_VEC(expected_packed_rgb, actual, 4);
    DestroyVertexAttributeInfos(infos);
}

// Verifies scalar normalization, rounding and clamped 32-bit endpoints without overflow or double-packing.
TEST_F(dmGraphicsTest, VertexAttributeNormalizedIntegerEndpoints)
{
    dmGraphics::VertexAttributeInfos infos;
    InitializeVertexAttributeInfos(infos, 1);
    AddAttribute(infos, 0, 0, dmGraphics::VertexAttribute::SEMANTIC_TYPE_COLOR,
        dmGraphics::VertexAttribute::TYPE_UNSIGNED_INT, dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR,
        dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4);
    dmGraphics::VertexAttributeInfo& info = ((dmGraphics::VertexAttributeInfo*) infos.m_Infos)[0];
    info.m_Normalize = true;
    infos.m_VertexStride = 16;
    dmGraphics::WriteAttributeParams params = {};
    params.m_VertexAttributeInfos = &infos;
    float color[] = { 1.0f };
    const float* channels[] = { color };
    dmGraphics::SetWriteAttributeStreamDesc(&params.m_Colors, channels, dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR, 1, true);
    uint32_t actual[4] = {};
    const float values[] = { -2.0f, -1.0f, -0.99999994f, -0.5f, 0.0f, 0.5f, 0.99999994f, 1.0f, 2.0f };
    const uint32_t expected_unsigned[] = { 0, 0, 0, 0, 0, 0x80000000u, 0xfffffeffu, 0xffffffffu, 0xffffffffu };
    const uint32_t expected_signed[] = { 0x80000000u, 0x80000000u, 0x80000080u, 0xc0000000u, 0, 0x40000000u, 0x7fffff7fu, 0x7fffffffu, 0x7fffffffu };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(values); ++i)
    {
        color[0] = values[i];
        info.m_DataType = dmGraphics::VertexAttribute::TYPE_UNSIGNED_INT;
        dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
        for (uint32_t j = 0; j < DM_ARRAY_SIZE(actual); ++j)
            ASSERT_EQ(expected_unsigned[i], actual[j]);
        info.m_DataType = dmGraphics::VertexAttribute::TYPE_INT;
        dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
        for (uint32_t j = 0; j < DM_ARRAY_SIZE(actual); ++j)
            ASSERT_EQ(expected_signed[i], actual[j]);
    }
    const dmGraphics::VertexAttribute::DataType types[] = {
        dmGraphics::VertexAttribute::TYPE_BYTE, dmGraphics::VertexAttribute::TYPE_UNSIGNED_BYTE,
        dmGraphics::VertexAttribute::TYPE_SHORT, dmGraphics::VertexAttribute::TYPE_UNSIGNED_SHORT,
        dmGraphics::VertexAttribute::TYPE_FLOAT
    };
    const float positive[] = { 64.0f, 128.0f, 16384.0f, 32768.0f, 0.5f };
    const float negative[] = { -64.0f, 0.0f, -16384.0f, 0.0f, -0.5f };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(types); ++i)
    {
        info.m_DataType = types[i];
        color[0] = 0.5f;
        dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
        ASSERT_EQ(positive[i], dmGraphics::VertexAttributeDataTypeToFloat(types[i], (uint8_t*) actual));
        color[0] = -0.5f;
        dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
        ASSERT_EQ(negative[i], dmGraphics::VertexAttributeDataTypeToFloat(types[i], (uint8_t*) actual));
    }
    DestroyVertexAttributeInfos(infos);
}

TEST_F(dmGraphicsTest, VertexAttributeDataTypeConversion)
{
    dmGraphics::VertexAttributeInfos attribute_infos;
    InitializeVertexAttributeInfos(attribute_infos, 1);

    dmGraphics::VertexAttributeInfo* mutable_infos = (dmGraphics::VertexAttributeInfo*) attribute_infos.m_Infos;

    AddAttribute(attribute_infos, 0, 0, dmGraphics::VertexAttribute::SEMANTIC_TYPE_POSITION, dmGraphics::VertexAttribute::TYPE_UNSIGNED_BYTE, dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4);

    dmGraphics::WriteAttributeParams params = {};
    params.m_VertexAttributeInfos = &attribute_infos;

    // Unsigned byte
    {
        mutable_infos[0].m_DataType = dmGraphics::VertexAttribute::TYPE_UNSIGNED_BYTE;
        attribute_infos.m_VertexStride = sizeof(uint8_t) * 4;
        float position_values[] = {128.0, 255.0};
        uint8_t expected[4]     = {128,   255, 0, 1};
        uint8_t actual[4]       = {};

        const float* position_values_channel[] = { position_values };
        dmGraphics::SetWriteAttributeStreamDesc(&params.m_PositionsLocalSpace, position_values_channel, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2, 1, false);
        dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
        ASSERT_VEC(expected, actual, 4);
    }

    // Signed byte
    {
        mutable_infos[0].m_DataType = dmGraphics::VertexAttribute::TYPE_BYTE;
        attribute_infos.m_VertexStride        = sizeof(int8_t) * 4;
        float position_values[]               = {-32.0, -16.0};
        int8_t expected[4]                    = {-32,   -16, 0, 1};
        int8_t actual[4]                      = {};

        const float* position_values_channel[] = { position_values };
        dmGraphics::SetWriteAttributeStreamDesc(&params.m_PositionsLocalSpace, position_values_channel, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2, 1, false);

        dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
        ASSERT_VEC(expected, actual, 4);
    }

    // Unsigned short
    {
        mutable_infos[0].m_DataType = dmGraphics::VertexAttribute::TYPE_UNSIGNED_SHORT;
        attribute_infos.m_VertexStride        = sizeof(uint16_t) * 4;
        float position_values[]               = {32768.0, 65535.0};
        uint16_t expected[4]                  = {32768,   65535, 0, 1};
        uint16_t actual[4]                    = {};

        const float* position_values_channel[] = { position_values };
        dmGraphics::SetWriteAttributeStreamDesc(&params.m_PositionsLocalSpace, position_values_channel, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2, 1, false);

        dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
        ASSERT_VEC(expected, actual, 4);
    }

    // Signed short
    {
        mutable_infos[0].m_DataType = dmGraphics::VertexAttribute::TYPE_SHORT;
        attribute_infos.m_VertexStride        = sizeof(int16_t) * 4;
        float position_values[]               = {-16384.0, -32768.0};
        int16_t expected[4]                   = {-16384,   -32768, 0, 1};
        int16_t actual[4]                     = {};

        const float* position_values_channel[] = { position_values };
        dmGraphics::SetWriteAttributeStreamDesc(&params.m_PositionsLocalSpace, position_values_channel, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2, 1, false);

        dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
        ASSERT_VEC(expected, actual, 4);
    }

    // Unsigned int
    {
        mutable_infos[0].m_DataType = dmGraphics::VertexAttribute::TYPE_UNSIGNED_INT;
        attribute_infos.m_VertexStride        = sizeof(uint32_t) * 4;
        float position_values[]               = {128000.0, 13371337.0};
        uint32_t expected[4]                  = {128000,   13371337, 0, 1};
        uint32_t actual[4]                    = {};

        const float* position_values_channel[] = { position_values };
        dmGraphics::SetWriteAttributeStreamDesc(&params.m_PositionsLocalSpace, position_values_channel, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2, 1, false);

        dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
        ASSERT_VEC(expected, actual, 4);
    }

    // Signed int
    {
        mutable_infos[0].m_DataType = dmGraphics::VertexAttribute::TYPE_INT;
        attribute_infos.m_VertexStride        = sizeof(int32_t) * 4;
        float position_values[]               = {-128000.0, -99999.0};
        int32_t expected[4]                   = {-128000,   -99999, 0, 1};
        int32_t actual[4]                     = {};

        const float* position_values_channel[] = { position_values };
        dmGraphics::SetWriteAttributeStreamDesc(&params.m_PositionsLocalSpace, position_values_channel, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2, 1, false);

        dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
        ASSERT_VEC(expected, actual, 4);
    }

    DestroyVertexAttributeInfos(attribute_infos);
}

TEST_F(dmGraphicsTest, VertexAttributeConversionRulesSemanticTypeNone)
{
    // Passing in no data
    {
        VectorTypeContainer<float> expected = {
            // scalar + vector types
            0.0,
           {0.0, 0.0},
           {0.0, 0.0, 0.0},
           {0.0, 0.0, 0.0, 0.0},
           // mat2
           {1.0, 0.0,
            0.0, 1.0},
           // mat3
           {1.0, 0.0, 0.0,
            0.0, 1.0, 0.0,
            0.0, 0.0, 1.0},
           // mat4
           {1.0, 0.0, 0.0, 0.0,
            0.0, 1.0, 0.0, 0.0,
            0.0, 0.0, 1.0, 0.0,
            0.0, 0.0, 0.0, 1.0},
        };

        RunAllAttributeTest(0, 0,
            dmGraphics::VertexAttribute::SEMANTIC_TYPE_NONE,
            dmGraphics::VertexAttribute::TYPE_FLOAT,
            dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR,
            expected);
    }

    // Passing in scalar value should populate all elements of vectors and the diagonal of matrices
    {
        VectorTypeContainer<float> expected = {
            // scalar + vector types
            1.1,
           {1.1, 1.1},
           {1.1, 1.1, 1.1},
           {1.1, 1.1, 1.1, 1.1},
           // mat2
           {1.1, 0.0,
            0.0, 1.1},
           // mat3
           {1.1, 0.0, 0.0,
            0.0, 1.1, 0.0,
            0.0, 0.0, 1.1},
           // mat4
           {1.1, 0.0, 0.0, 0.0,
            0.0, 1.1, 0.0, 0.0,
            0.0, 0.0, 1.1, 0.0,
            0.0, 0.0, 0.0, 1.1},
        };

        float values[] = { 1.1 };
        RunAllAttributeTest(values, DM_ARRAY_SIZE(values),
            dmGraphics::VertexAttribute::SEMANTIC_TYPE_NONE,
            dmGraphics::VertexAttribute::TYPE_FLOAT,
            dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR,
            expected);
    }

    // Passing in vec2 should populate at most first two elements in scalars, vectors and matrices and then fill rest with zeroes
    {
        VectorTypeContainer<float> expected = {
            // scalar + vector types
            1.1,
           {1.1, 1.2},
           {1.1, 1.2, 0.0},
           {1.1, 1.2, 0.0, 0.0},
           // mat2
           {1.1, 1.2,
            0.0, 0.0},
           // mat3
           {1.1, 1.2, 0.0,
            0.0, 0.0, 0.0,
            0.0, 0.0, 0.0},
           // mat4
           {1.1, 1.2, 0.0, 0.0,
            0.0, 0.0, 0.0, 0.0,
            0.0, 0.0, 0.0, 0.0,
            0.0, 0.0, 0.0, 0.0},
        };

        float values[] = { 1.1, 1.2 };
        RunAllAttributeTest(values, DM_ARRAY_SIZE(values),
            dmGraphics::VertexAttribute::SEMANTIC_TYPE_NONE,
            dmGraphics::VertexAttribute::TYPE_FLOAT,
            dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2,
            expected);
    }

    // Passing in vec3 should populate at most first three elements in scalars, vectors and matrices and then fill rest with zeroes
    {
        VectorTypeContainer<float> expected = {
            // scalar + vector types
            1.1,
           {1.1, 1.2},
           {1.1, 1.2, 1.3},
           {1.1, 1.2, 1.3, 0.0},
           // mat2
           {1.1, 1.2,
            1.3, 0.0},
           // mat3
           {1.1, 1.2, 1.3,
            0.0, 0.0, 0.0,
            0.0, 0.0, 0.0},
           // mat4
           {1.1, 1.2, 1.3, 0.0,
            0.0, 0.0, 0.0, 0.0,
            0.0, 0.0, 0.0, 0.0,
            0.0, 0.0, 0.0, 0.0},
        };

        float values[] = { 1.1, 1.2, 1.3 };
        RunAllAttributeTest(values, DM_ARRAY_SIZE(values),
            dmGraphics::VertexAttribute::SEMANTIC_TYPE_NONE,
            dmGraphics::VertexAttribute::TYPE_FLOAT,
            dmGraphics::VertexAttribute::VECTOR_TYPE_VEC3,
            expected);
    }

    // Passing in vec4 should populate at most first four elements in scalars, vectors and matrices and then fill rest with zeroes
    {
        VectorTypeContainer<float> expected = {
            // scalar + vector types
            1.1,
           {1.1, 1.2},
           {1.1, 1.2, 1.3},
           {1.1, 1.2, 1.3, 4.4},
           // mat2
           {1.1, 1.2,
            1.3, 4.4},
           // mat3
           {1.1, 1.2, 1.3,
            4.4, 0.0, 0.0,
            0.0, 0.0, 0.0},
           // mat4
           {1.1, 1.2, 1.3, 4.4,
            0.0, 0.0, 0.0, 0.0,
            0.0, 0.0, 0.0, 0.0,
            0.0, 0.0, 0.0, 0.0},
        };

        float values[] = { 1.1, 1.2, 1.3, 4.4 };
        RunAllAttributeTest(values, DM_ARRAY_SIZE(values),
            dmGraphics::VertexAttribute::SEMANTIC_TYPE_NONE,
            dmGraphics::VertexAttribute::TYPE_FLOAT,
            dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4,
            expected);
    }

    // Passing in mat2 should populate at most first four elements in scalars, vectors
    // and as much of the top-level corner of matrices as possible and identity for the rest
    {
        VectorTypeContainer<float> expected = {
            // scalar + vector types
            1.1,
           {1.1, 1.2},
           {1.1, 1.2, 1.3},
           {1.1, 1.2, 1.3, 1.4},
           // mat2
           {1.1, 1.2,
            1.3, 1.4},
           // mat3
           {1.1, 1.2, 0.0,
            1.3, 1.4, 0.0,
            0.0, 0.0, 1.0},
           // mat4
           {1.1, 1.2, 0.0, 0.0,
            1.3, 1.4, 0.0, 0.0,
            0.0, 0.0, 1.0, 0.0,
            0.0, 0.0, 0.0, 1.0},
        };

        float values[] = {
            1.1, 1.2,
            1.3, 1.4
        };
        RunAllAttributeTest(values, DM_ARRAY_SIZE(values),
            dmGraphics::VertexAttribute::SEMANTIC_TYPE_NONE,
            dmGraphics::VertexAttribute::TYPE_FLOAT,
            dmGraphics::VertexAttribute::VECTOR_TYPE_MAT2,
            expected);
    }

    // Passing in mat3 should populate at most first four elements in scalars, vectors and mat2
    // and as much of the top-level corner of mat4 matrices as possible and identity for the rest
    {
        VectorTypeContainer<float> expected = {
            // scalar + vector types
            1.1,
           {1.1, 1.2},
           {1.1, 1.2, 1.3},
           {1.1, 1.2, 1.3, 1.4},
           // mat2
           {1.1, 1.2,
            1.4, 1.5},
           // mat3
           {1.1, 1.2, 1.3,
            1.4, 1.5, 1.6,
            1.7, 1.8, 1.9},
           // mat4
           {1.1, 1.2, 1.3, 0.0,
            1.4, 1.5, 1.6, 0.0,
            1.7, 1.8, 1.9, 0.0,
            0.0, 0.0, 0.0, 1.0},
        };

        float values[] = {
            1.1, 1.2, 1.3,
            1.4, 1.5, 1.6,
            1.7, 1.8, 1.9
        };
        RunAllAttributeTest(values, DM_ARRAY_SIZE(values),
            dmGraphics::VertexAttribute::SEMANTIC_TYPE_NONE,
            dmGraphics::VertexAttribute::TYPE_FLOAT,
            dmGraphics::VertexAttribute::VECTOR_TYPE_MAT3,
            expected);
    }

    // Passing in mat4 should populate at most first four elements in scalars, vectors, mat2 and mat3
    {
        VectorTypeContainer<float> expected = {
            // scalar + vector types
            1.1,
           {1.1, 1.2},
           {1.1, 1.2, 1.3},
           {1.1, 1.2, 1.3, 1.4},
           // mat2
           {1.1, 1.2,
            1.5, 1.6},
           // mat3
           {1.1, 1.2, 1.3,
            1.5, 1.6, 1.7,
            1.9, 2.0, 2.1},
           // mat4
           {1.1, 1.2, 1.3, 1.4,
            1.5, 1.6, 1.7, 1.8,
            1.9, 2.0, 2.1, 2.2,
            2.3, 2.4, 2.5, 2.6},
        };

        float values[] = {
            1.1, 1.2, 1.3, 1.4,
            1.5, 1.6, 1.7, 1.8,
            1.9, 2.0, 2.1, 2.2,
            2.3, 2.4, 2.5, 2.6
        };
        RunAllAttributeTest(values, DM_ARRAY_SIZE(values),
            dmGraphics::VertexAttribute::SEMANTIC_TYPE_NONE,
            dmGraphics::VertexAttribute::TYPE_FLOAT,
            dmGraphics::VertexAttribute::VECTOR_TYPE_MAT4,
            expected);
    }
}

// Test multiple channels for engine provided vertex attributes
TEST_F(dmGraphicsTest, VertexAttributeEngineProvidedData)
{
    float attribute_0_data[] = {  1.1,  1.2,  1.3,  1.4 };
    float attribute_1_data[] = { -1.1, -1.2, -1.3, -1.4 };

    dmGraphics::VertexAttributeInfos attribute_infos;
    InitializeVertexAttributeInfos(attribute_infos, 3);

    AddAttribute(attribute_infos, attribute_0_data, 4, dmGraphics::VertexAttribute::SEMANTIC_TYPE_POSITION, dmGraphics::VertexAttribute::TYPE_FLOAT, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4);
    AddAttribute(attribute_infos, attribute_1_data, 4, dmGraphics::VertexAttribute::SEMANTIC_TYPE_POSITION, dmGraphics::VertexAttribute::TYPE_FLOAT, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4);
    AddAttribute(attribute_infos,                0, 0, dmGraphics::VertexAttribute::SEMANTIC_TYPE_POSITION, dmGraphics::VertexAttribute::TYPE_FLOAT, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4);
    attribute_infos.m_VertexStride = sizeof(float) * 4 * 3;

    dmGraphics::WriteAttributeParams params = {};
    params.m_VertexAttributeInfos = &attribute_infos;

    // Provide no position channels at all!
    {
        float expected[3][4] = {
            {  1.1,  1.2,  1.3,  1.4 },
            { -1.1, -1.2, -1.3, -1.4 },
            {  0.0,  0.0,  0.0,  1.0 }, // <- the attribute has no data source, so it will be constructed with a 1.0 as W!
        };
        float actual[3][4] = {};

        dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);

        ASSERT_VECF(expected[0], actual[0], 4);
        ASSERT_VECF(expected[1], actual[1], 4);
        ASSERT_VECF(expected[2], actual[2], 4);
    }

    // Provide a single position data channel from the engine
    {
        float position_values[] = {2.1, 2.2, 2.3};
        float expected[3][4] = {
            {  2.1,  2.2,  2.3,  1.0 },
            { -1.1, -1.2, -1.3, -1.4 },
            {  0.0,  0.0,  0.0,  1.0 }, // <- the attribute has no data source, so it will be constructed with a 1.0 as W!
        };
        float actual[3][4] = {};

        // We provide one channel of data, which means the other two should be filled with the fallback data
        const float* position_values_channel[] = { position_values };
        dmGraphics::SetWriteAttributeStreamDesc(&params.m_PositionsLocalSpace, position_values_channel, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC3, 1, false);

        dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);

        ASSERT_VECF(expected[0], actual[0], 4);
        ASSERT_VECF(expected[1], actual[1], 4);
        ASSERT_VECF(expected[2], actual[2], 4);
    }

    // Provide two position data channel
    {
        float position_values_0[] = {2.1, 2.2, 2.3};
        float position_values_1[] = {3.1, 3.2, 3.3};

        float expected[3][4] = {
            {2.1, 2.2, 2.3, 1.0},
            {3.1, 3.2, 3.3, 1.0}, // <- this has changed
            {0.0, 0.0, 0.0, 1.0 }, // <- the attribute has no data source, so it will be constructed with a 1.0 as W!
        };
        float actual[3][4] = {};

        // We provide TWO channel of data, which means whatever channels comes after will get data from channel 0
        const float* position_values_channel[] = { position_values_0, position_values_1 };
        dmGraphics::SetWriteAttributeStreamDesc(&params.m_PositionsLocalSpace, position_values_channel, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC3, 2, false);

        dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);

        ASSERT_VECF(expected[0], actual[0], 4);
        ASSERT_VECF(expected[1], actual[1], 4);
        ASSERT_VECF(expected[2], actual[2], 4);
    }

    DestroyVertexAttributeInfos(attribute_infos);
}

// position, color and tangent should have one as W, if there is not enough source data to copy from
TEST_F(dmGraphicsTest, VertexAttributeConversionRulesSemanticTypeOneAsW)
{
    // Position semantic
    {
        dmGraphics::VertexAttributeInfos attribute_infos;
        InitializeVertexAttributeInfos(attribute_infos, 1);

        AddAttribute(attribute_infos, 0, 0, dmGraphics::VertexAttribute::SEMANTIC_TYPE_POSITION, dmGraphics::VertexAttribute::TYPE_FLOAT, dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4);
        attribute_infos.m_VertexStride = sizeof(float) * 4;

        dmGraphics::WriteAttributeParams params = {};
        params.m_VertexAttributeInfos = &attribute_infos;

        // No values available whatsoever
        {
            float expected[4] = {0.0, 0.0, 0.0, 1.0};
            float actual[4]   = {};

            dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
            ASSERT_VECF(expected, actual, 4);
        }

        // Vec2 values
        {
            float position_values[] = {1.1, 1.2};
            float expected[4]       = {1.1, 1.2, 0.0, 1.0};
            float actual[4]         = {};

            const float* position_values_channel[] = { position_values };
            dmGraphics::SetWriteAttributeStreamDesc(&params.m_PositionsLocalSpace, position_values_channel, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2, 1, false);

            dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
            ASSERT_VECF(expected, actual, 4);
        }

        // Vec3 values
        {
            float position_values[] = {1.1, 1.2, 1.3};
            float expected[4]       = {1.1, 1.2, 1.3, 1.0};
            float actual[4]         = {};

            const float* position_values_channel[] = { position_values };
            dmGraphics::SetWriteAttributeStreamDesc(&params.m_PositionsLocalSpace, position_values_channel, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC3, 1, false);

            dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
            ASSERT_VECF(expected, actual, 4);
        }

        DestroyVertexAttributeInfos(attribute_infos);
    }

    // Color semantic
    {
        // No values available whatsoever
        {
            dmGraphics::VertexAttributeInfos attribute_infos;
            InitializeVertexAttributeInfos(attribute_infos, 4);

            AddAttribute(attribute_infos, 0, 0, dmGraphics::VertexAttribute::SEMANTIC_TYPE_COLOR, dmGraphics::VertexAttribute::TYPE_FLOAT, dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR, dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR);
            AddAttribute(attribute_infos, 0, 0, dmGraphics::VertexAttribute::SEMANTIC_TYPE_COLOR, dmGraphics::VertexAttribute::TYPE_FLOAT, dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2);
            AddAttribute(attribute_infos, 0, 0, dmGraphics::VertexAttribute::SEMANTIC_TYPE_COLOR, dmGraphics::VertexAttribute::TYPE_FLOAT, dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC3);
            AddAttribute(attribute_infos, 0, 0, dmGraphics::VertexAttribute::SEMANTIC_TYPE_COLOR, dmGraphics::VertexAttribute::TYPE_FLOAT, dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4);
            attribute_infos.m_VertexStride = sizeof(float) * (1 + 2 + 3 + 4);

            dmGraphics::WriteAttributeParams params = {};
            params.m_VertexAttributeInfos = &attribute_infos;

            VectorTypeContainer<float> actual = {};
            VectorTypeContainer<float> expected = {
                1.0,
                {1.0, 1.0},
                {1.0, 1.0, 1.0},
                {1.0, 1.0, 1.0, 1.0}
            };

            dmGraphics::WriteAttributes((uint8_t*) &actual, 0, 1, params);
            AssertVectorTypeContainerFloat(expected, actual);

            DestroyVertexAttributeInfos(attribute_infos);
        }

        dmGraphics::VertexAttributeInfos attribute_infos;
        InitializeVertexAttributeInfos(attribute_infos, 1);

        AddAttribute(attribute_infos, 0, 0, dmGraphics::VertexAttribute::SEMANTIC_TYPE_COLOR, dmGraphics::VertexAttribute::TYPE_FLOAT, dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4);
        attribute_infos.m_VertexStride = sizeof(float) * 4;

        dmGraphics::WriteAttributeParams params = {};
        params.m_VertexAttributeInfos = &attribute_infos;

        // Vec2 values
        {
            float color_values[] = {1.1, 1.2};
            float expected[4]    = {1.1, 1.2, 0.0, 1.0};
            float actual[4]      = {};

            const float* color_values_channel[] = { color_values };
            dmGraphics::SetWriteAttributeStreamDesc(&params.m_Colors, color_values_channel, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2, 1, false);
            dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
            ASSERT_VECF(expected, actual, 4);
        }

        // Vec3 values
        {
            float color_values[] = {1.1, 1.2, 1.3};
            float expected[4]    = {1.1, 1.2, 1.3, 1.0};
            float actual[4]      = {};

            const float* color_values_channel[] = { color_values };
            dmGraphics::SetWriteAttributeStreamDesc(&params.m_Colors, color_values_channel, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC3, 1, false);
            dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
            ASSERT_VECF(expected, actual, 4);
        }

        DestroyVertexAttributeInfos(attribute_infos);
    }

    // Tangent semantic
    {
        dmGraphics::VertexAttributeInfos attribute_infos;
        InitializeVertexAttributeInfos(attribute_infos, 1);

        AddAttribute(attribute_infos, 0, 0, dmGraphics::VertexAttribute::SEMANTIC_TYPE_TANGENT, dmGraphics::VertexAttribute::TYPE_FLOAT, dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4);
        attribute_infos.m_VertexStride = sizeof(float) * 4;

        dmGraphics::WriteAttributeParams params = {};
        params.m_VertexAttributeInfos = &attribute_infos;

        // No values available whatsoever
        {
            float expected[4] = {0.0, 0.0, 0.0, 1.0};
            float actual[4]   = {};

            dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
            ASSERT_VECF(expected, actual, 4);
        }

        // Vec2 values
        {
            float tangent_values[]  = {1.1, 1.2};
            float expected[4]       = {1.1, 1.2, 0.0, 1.0};
            float actual[4]         = {};

            const float* tangent_values_channel[] = { tangent_values };
            dmGraphics::SetWriteAttributeStreamDesc(&params.m_Tangents, tangent_values_channel, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2, 1, false);
            dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
            ASSERT_VECF(expected, actual, 4);
        }

        // Vec3 values
        {
            float tangent_values[]  = {1.1, 1.2, 1.3};
            float expected[4]       = {1.1, 1.2, 1.3, 1.0};
            float actual[4]         = {};

            const float* tangent_values_channel[] = { tangent_values };
            dmGraphics::SetWriteAttributeStreamDesc(&params.m_Tangents, tangent_values_channel, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC3, 1, false);
            dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
            ASSERT_VECF(expected, actual, 4);
        }

        DestroyVertexAttributeInfos(attribute_infos);
    }

    // TextureTransform2D semantic: metadata and engine-provided MAT3 write
    {
        dmGraphics::VertexAttributeInfos attribute_infos;
        InitializeVertexAttributeInfos(attribute_infos, 1);

        AddAttribute(attribute_infos, 0, 0, dmGraphics::VertexAttribute::SEMANTIC_TYPE_TEXTURE_TRANSFORM_2D, dmGraphics::VertexAttribute::TYPE_FLOAT, dmGraphics::VertexAttribute::VECTOR_TYPE_MAT3, dmGraphics::VertexAttribute::VECTOR_TYPE_MAT3);
        attribute_infos.m_VertexStride = sizeof(float) * 9;

        dmGraphics::VertexAttributeInfoMetadata metadata = dmGraphics::GetVertexAttributeInfosMetaData(attribute_infos);
        ASSERT_TRUE(metadata.m_HasAttributeTextureTransform2D != 0);

        dmGraphics::WriteAttributeParams params = {};
        params.m_VertexAttributeInfos = &attribute_infos;

        // No engine-provided data: default is identity 3x3 (from top-left of default 4x4 identity)
        {
            float expected[9] = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
            float actual[9]   = {};

            dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
            ASSERT_VECF(expected, actual, 9);
        }

        // Engine-provided packed 3x3 (column-major)
        {
            float tt_values[] = {1.0f, 0.0f, 0.0f,  0.0f, 2.0f, 0.0f,  0.5f, 0.25f, 1.0f};
            float expected[9] = {1.0f, 0.0f, 0.0f,  0.0f, 2.0f, 0.0f,  0.5f, 0.25f, 1.0f};
            float actual[9]   = {};

            const float* tt_channel[] = { tt_values };
            dmGraphics::SetWriteAttributeStreamDesc(&params.m_TextureTransform2D, tt_channel, dmGraphics::VertexAttribute::VECTOR_TYPE_MAT3, 1, true);
            dmGraphics::WriteAttributes((uint8_t*) actual, 0, 1, params);
            ASSERT_VECF(expected, actual, 9);
        }

        DestroyVertexAttributeInfos(attribute_infos);
    }
}

TEST_F(dmGraphicsTest, TestVertexAttributesGL3)
{
    const char* vertex_data = ""
        "in mediump vec4 position;\n"
        "in mediump vec2 texcoord0;\n"
        "in lowp vec4 color;\n"

        "uniform highp mat4 view_proj;\n"

        "out mediump vec2 var_texcoord0;\n"
        "out lowp vec4 var_color;\n"
        "void main()\n"
        "{\n"
        "    var_texcoord0 = texcoord0;\n"
        "    var_color = vec4(color.rgb * color.a, color.a);\n"
        "    gl_Position = view_proj * vec4(position.xyz, 1.0);\n"
        "}\n";

    const char* fragment_data = ""
        "void main()\n"
        "{\n"
        "    gl_FragColor = vec4(1.0);\n"
        "}\n";

    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "position", 0, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "texcoord0", 1, dmGraphics::ShaderDesc::SHADER_TYPE_VEC2);
    shader_desc_builder.AddInput(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, "color", 2, dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);

    shader_desc_builder.AddTypeMember("view_proj", dmGraphics::ShaderDesc::SHADER_TYPE_MAT4);
    shader_desc_builder.AddUniform("view_proj", 0, 0);

    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, vertex_data, (uint32_t) strlen(vertex_data));
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, fragment_data, (uint32_t) strlen(fragment_data));

    dmGraphics::ShaderDesc* shader_desc = shader_desc_builder.Get();
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_Context, shader_desc, 0, 0);

    uint32_t attribute_count = dmGraphics::GetAttributeCount(program);
    ASSERT_EQ(3, attribute_count);
    {
        dmhash_t         name_hash;
        dmGraphics::Type type;
        uint32_t         element_count;
        uint32_t         num_values;
        int32_t          location;
        dmGraphics::GetAttribute(program, 0, &name_hash, &type, &element_count, &num_values, &location);

        ASSERT_EQ(dmHashString64("position"), name_hash);
        ASSERT_EQ(dmGraphics::TYPE_FLOAT_VEC4, type);
        ASSERT_EQ(4, element_count);
        ASSERT_EQ(1, num_values);
        ASSERT_EQ(0, location);

        dmGraphics::GetAttribute(program, 1, &name_hash, &type, &element_count, &num_values, &location);

        ASSERT_EQ(dmHashString64("texcoord0"), name_hash);
        ASSERT_EQ(dmGraphics::TYPE_FLOAT_VEC2, type);
        ASSERT_EQ(2, element_count);
        ASSERT_EQ(1, num_values);
        ASSERT_EQ(1, location);

        dmGraphics::GetAttribute(program, 2, &name_hash, &type, &element_count, &num_values, &location);

        ASSERT_EQ(dmHashString64("color"), name_hash);
        ASSERT_EQ(dmGraphics::TYPE_FLOAT_VEC4, type);
        ASSERT_EQ(4, element_count);
        ASSERT_EQ(1, num_values);
        ASSERT_EQ(2, location);
    }

    dmGraphics::DeleteProgram(m_Context, program);
}

TEST_F(dmGraphicsTest, TestViewport)
{
    dmGraphics::SetViewport(m_Context, 0, 0, WIDTH, HEIGHT);
}

TEST_F(dmGraphicsTest, TestTexture)
{
    dmGraphics::TextureCreationParams creation_params;
    dmGraphics::TextureParams params;

    creation_params.m_Width = WIDTH;
    creation_params.m_Height = HEIGHT;
    creation_params.m_OriginalWidth = WIDTH;
    creation_params.m_OriginalHeight = HEIGHT;

    params.m_DataSize = WIDTH * HEIGHT;
    params.m_Data = new char[params.m_DataSize];
    params.m_Width = WIDTH;
    params.m_Height = HEIGHT;
    params.m_Format = dmGraphics::TEXTURE_FORMAT_LUMINANCE;
    dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, creation_params);
    dmGraphics::SetTexture(m_Context, texture, params);

    delete [] (char*)params.m_Data;
    ASSERT_EQ(WIDTH, dmGraphics::GetTextureWidth(m_Context, texture));
    ASSERT_EQ(HEIGHT, dmGraphics::GetTextureHeight(m_Context, texture));
    ASSERT_EQ(WIDTH, dmGraphics::GetOriginalTextureWidth(m_Context, texture));
    ASSERT_EQ(HEIGHT, dmGraphics::GetOriginalTextureHeight(m_Context, texture));
    dmGraphics::EnableTexture(m_Context, 0, 0, texture);
    dmGraphics::DisableTexture(m_Context, 0, texture);
    dmGraphics::DeleteTexture(m_Context, texture);
}

static inline dmGraphics::RenderTargetCreationParams InitializeRenderTargetParams(uint32_t w, uint32_t h)
{
    dmGraphics::RenderTargetCreationParams p = {};

    #define SET_PARAM_DIM(p, cp) \
        p.m_Width  = w; \
        p.m_Height = h; \
        cp.m_Width  = w; \
        cp.m_Height = h;

    for (int i = 0; i < dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
    {
        SET_PARAM_DIM(p.m_ColorBufferParams[i], p.m_ColorBufferCreationParams[i]);
    }
    SET_PARAM_DIM(p.m_DepthBufferParams, p.m_DepthBufferCreationParams);
    SET_PARAM_DIM(p.m_StencilBufferParams, p.m_StencilBufferCreationParams);
    #undef SET_PARAM_DIM
    return p;
}

// Simulates a WebGL-style context loss/restore: after InvalidateGraphicsHandles all GPU-backed assets
// become invalid, and re-uploading their content (as the resource recreate path does) revalidates them
// in place while keeping the engine-visible handles stable.
TEST_F(dmGraphicsTest, ContextRestoreRecreatesGpuHandles)
{
    // Texture
    dmGraphics::TextureCreationParams creation_params;
    dmGraphics::TextureParams params;
    creation_params.m_Width          = WIDTH;
    creation_params.m_Height         = HEIGHT;
    creation_params.m_OriginalWidth  = WIDTH;
    creation_params.m_OriginalHeight = HEIGHT;
    params.m_DataSize = WIDTH * HEIGHT;
    params.m_Data     = new char[params.m_DataSize];
    params.m_Width    = WIDTH;
    params.m_Height   = HEIGHT;
    params.m_Format   = dmGraphics::TEXTURE_FORMAT_LUMINANCE;
    dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, creation_params);
    dmGraphics::SetTexture(m_Context, texture, params);

    // Vertex / index buffers
    float    vdata[4] = { 0.0f, 1.0f, 2.0f, 3.0f };
    uint16_t idata[3] = { 0, 1, 2 };
    dmGraphics::HVertexBuffer vbuffer = dmGraphics::NewVertexBuffer(m_Context, sizeof(vdata), vdata, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    dmGraphics::HIndexBuffer  ibuffer = dmGraphics::NewIndexBuffer(m_Context, sizeof(idata), idata, dmGraphics::BUFFER_USAGE_STREAM_DRAW);

    // Program
    const char* vs = "void main() { gl_Position = vec4(0.0); }\n";
    const char* fs = "void main() { gl_FragColor = vec4(1.0); }\n";
    dmGraphics::ShaderDescBuilder shader_desc_builder;
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX,   dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, vs, (uint32_t) strlen(vs));
    shader_desc_builder.AddShader(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, fs, (uint32_t) strlen(fs));
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_Context, shader_desc_builder.Get(), 0, 0);

    // Render target: unlike the assets above it has no resource recreate path (render scripts
    // create render targets at runtime), so RecreateGraphicsHandles restores it wholesale,
    // together with the attachment textures it owns.
    dmGraphics::RenderTargetCreationParams rt_params = InitializeRenderTargetParams(WIDTH, HEIGHT);
    rt_params.m_ColorBufferParams[0].m_Format        = dmGraphics::TEXTURE_FORMAT_LUMINANCE;
    rt_params.m_DepthBufferParams.m_Format           = dmGraphics::TEXTURE_FORMAT_DEPTH;
    dmGraphics::HRenderTarget rtarget    = dmGraphics::NewRenderTarget(m_Context, dmGraphics::BUFFER_TYPE_COLOR0_BIT | dmGraphics::BUFFER_TYPE_DEPTH_BIT, rt_params);
    dmGraphics::HTexture      rtarget_tex = dmGraphics::GetRenderTargetTexture(m_Context, rtarget, dmGraphics::BUFFER_TYPE_COLOR0_BIT);
    ASSERT_NE((dmGraphics::HTexture) 0, rtarget_tex);

    dmGraphics::NullTexture*      nt  = dmGraphics::GetAssetFromContainer<dmGraphics::NullTexture>(m_NullContext->m_BaseContext.m_AssetHandleContainer, texture);
    dmGraphics::VertexBuffer*     vb  = (dmGraphics::VertexBuffer*) vbuffer;
    dmGraphics::IndexBuffer*      ib  = (dmGraphics::IndexBuffer*) ibuffer;
    dmGraphics::NullProgram*      np  = (dmGraphics::NullProgram*) program;
    dmGraphics::NullRenderTarget* nrt = dmGraphics::GetAssetFromContainer<dmGraphics::NullRenderTarget>(m_NullContext->m_BaseContext.m_AssetHandleContainer, rtarget);
    dmGraphics::NullTexture*      nrt_tex = dmGraphics::GetAssetFromContainer<dmGraphics::NullTexture>(m_NullContext->m_BaseContext.m_AssetHandleContainer, rtarget_tex);

    // Initially valid: each asset's recorded generation matches the context generation.
    ASSERT_EQ(m_NullContext->m_GpuGeneration, nt->m_GpuGeneration);
    ASSERT_EQ(m_NullContext->m_GpuGeneration, vb->m_GpuGeneration);
    ASSERT_EQ(m_NullContext->m_GpuGeneration, ib->m_GpuGeneration);
    ASSERT_EQ(m_NullContext->m_GpuGeneration, np->m_GpuGeneration);
    ASSERT_EQ(m_NullContext->m_GpuGeneration, nrt->m_GpuGeneration);
    ASSERT_EQ(m_NullContext->m_GpuGeneration, nrt_tex->m_GpuGeneration);

    dmGraphics::HTexture      texture_before = texture;
    dmGraphics::HVertexBuffer vbuffer_before = vbuffer;
    dmGraphics::HIndexBuffer  ibuffer_before = ibuffer;
    dmGraphics::HProgram      program_before = program;

    // Context loss: every existing GPU object becomes invalid.
    dmGraphics::InvalidateGraphicsHandles(m_Context);
    ASSERT_NE(m_NullContext->m_GpuGeneration, nt->m_GpuGeneration);
    ASSERT_NE(m_NullContext->m_GpuGeneration, vb->m_GpuGeneration);
    ASSERT_NE(m_NullContext->m_GpuGeneration, ib->m_GpuGeneration);
    ASSERT_NE(m_NullContext->m_GpuGeneration, np->m_GpuGeneration);
    ASSERT_NE(m_NullContext->m_GpuGeneration, nrt->m_GpuGeneration);
    ASSERT_NE(m_NullContext->m_GpuGeneration, nrt_tex->m_GpuGeneration);

    // Recreate content in place, as the resource recreate path would, reusing the same handles.
    // The render target is deliberately not touched: RecreateGraphicsHandles restores it.
    dmGraphics::SetTexture(m_Context, texture, params);
    dmGraphics::SetVertexBufferData(vbuffer, sizeof(vdata), vdata, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    dmGraphics::SetIndexBufferData(ibuffer, sizeof(idata), idata, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    dmGraphics::ReloadProgram(m_Context, program, shader_desc_builder.Get(), 0, 0);
    dmGraphics::RecreateGraphicsHandles(m_Context);

    // Valid again, with the engine-visible handles unchanged.
    ASSERT_EQ(m_NullContext->m_GpuGeneration, nt->m_GpuGeneration);
    ASSERT_EQ(m_NullContext->m_GpuGeneration, vb->m_GpuGeneration);
    ASSERT_EQ(m_NullContext->m_GpuGeneration, ib->m_GpuGeneration);
    ASSERT_EQ(m_NullContext->m_GpuGeneration, np->m_GpuGeneration);
    ASSERT_EQ(m_NullContext->m_GpuGeneration, nrt->m_GpuGeneration);
    ASSERT_EQ(m_NullContext->m_GpuGeneration, nrt_tex->m_GpuGeneration);
    ASSERT_EQ(texture_before, texture);
    ASSERT_EQ(vbuffer_before, vbuffer);
    ASSERT_EQ(ibuffer_before, ibuffer);
    ASSERT_EQ(program_before, program);
    ASSERT_EQ(rtarget_tex, dmGraphics::GetRenderTargetTexture(m_Context, rtarget, dmGraphics::BUFFER_TYPE_COLOR0_BIT));

    delete [] (char*) params.m_Data;
    dmGraphics::DeleteRenderTarget(m_Context, rtarget);
    dmGraphics::DeleteTexture(m_Context, texture);
    dmGraphics::DeleteVertexBuffer(vbuffer);
    dmGraphics::DeleteIndexBuffer(ibuffer);
    dmGraphics::DeleteProgram(m_Context, program);
}

// Batched metadata preserves texture properties and observes subsequent uploads.
TEST_F(dmGraphicsTest, TextureInfo)
{
    dmGraphics::TextureCreationParams creation_params;
    creation_params.m_Type = dmGraphics::TEXTURE_TYPE_2D_ARRAY;
    creation_params.m_Width = 16;
    creation_params.m_Height = 8;
    creation_params.m_Depth = 3;
    creation_params.m_LayerCount = 5;
    creation_params.m_UsageHintBits = dmGraphics::TEXTURE_USAGE_FLAG_SAMPLE | dmGraphics::TEXTURE_USAGE_FLAG_COLOR;
    dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, creation_params);

    dmGraphics::TextureInfo info = dmGraphics::GetTextureInfo(m_Context, texture);
    ASSERT_EQ(dmGraphics::TEXTURE_TYPE_2D_ARRAY, info.m_Type);
    ASSERT_EQ((uint32_t)creation_params.m_UsageHintBits, info.m_UsageHintFlags);
    ASSERT_EQ(16u, info.m_Width);
    ASSERT_EQ(8u, info.m_Height);
    ASSERT_EQ(3u, info.m_Depth);
    ASSERT_EQ(0u, info.m_MipMapCount);
    ASSERT_EQ(5u, info.m_PageCount);

    dmGraphics::TextureParams params;
    params.m_Width = 4;
    params.m_Height = 2;
    params.m_Depth = 3;
    dmGraphics::SetTexture(m_Context, texture, params);
    info = dmGraphics::GetTextureInfo(m_Context, texture);
    ASSERT_EQ(4u, info.m_Width);
    ASSERT_EQ(2u, info.m_Height);
    ASSERT_EQ(3u, info.m_Depth);
    ASSERT_EQ(1u, info.m_MipMapCount);
    ASSERT_EQ(5u, info.m_PageCount);
    dmGraphics::DeleteTexture(m_Context, texture);
}

// The batched query also works when the synchronous context has no asset mutex.
TEST_F(dmGraphicsSynchronousTest, TextureInfoWithoutMutex)
{
    dmGraphics::TextureCreationParams params;
    params.m_Width = 9;
    params.m_Height = 5;
    dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, params);
    dmGraphics::TextureInfo info = dmGraphics::GetTextureInfo(m_Context, texture);
    ASSERT_EQ(9u, info.m_Width);
    ASSERT_EQ(5u, info.m_Height);
    ASSERT_EQ(dmGraphics::TEXTURE_TYPE_2D, info.m_Type);
    dmGraphics::DeleteTexture(m_Context, texture);
}

// Missing and released handles return the same defaults as individual getters.
TEST_F(dmGraphicsTest, TextureInfoInvalidHandle)
{
    dmGraphics::TextureCreationParams params;
    dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, params);
    dmGraphics::DeleteTexture(m_Context, texture);
    dmGraphics::HTexture handles[] = { 0, texture };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(handles); ++i)
    {
        dmGraphics::TextureInfo info = dmGraphics::GetTextureInfo(m_Context, handles[i]);
        ASSERT_EQ(dmGraphics::TEXTURE_TYPE_2D, info.m_Type);
        ASSERT_EQ(0u, info.m_UsageHintFlags);
        ASSERT_EQ(0u, info.m_Width);
        ASSERT_EQ(0u, info.m_Height);
        ASSERT_EQ(0u, info.m_Depth);
        ASSERT_EQ(0u, info.m_MipMapCount);
        ASSERT_EQ(0u, info.m_PageCount);
    }
}

#if defined(DM_HAS_THREADS)
struct TextureInfoWriter
{
    dmGraphics::Texture* m_Texture;
    dmMutex::HMutex      m_Mutex;
    int32_atomic_t       m_Go;
};

static void UpdateTextureInfo(void* data)
{
    TextureInfoWriter* writer = (TextureInfoWriter*)data;
    while (!dmAtomicLoadAcquire32(&writer->m_Go))
    {
    }
    for (uint32_t i = 0; i < 20000; ++i)
    {
        DM_MUTEX_SCOPED_LOCK(writer->m_Mutex);
        writer->m_Texture->m_Width = 1 + i % 64;
        writer->m_Texture->m_Height = writer->m_Texture->m_Width + 64;
    }
}

// One query must copy related fields within the same protected metadata update.
TEST_F(dmGraphicsTest, TextureInfoDuringMetadataUpdates)
{
    dmGraphics::TextureCreationParams params;
    params.m_Width = 1;
    params.m_Height = 65;
    dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, params);
    TextureInfoWriter writer = {};
    writer.m_Texture = dmGraphics::GetAssetFromContainer<dmGraphics::Texture>(m_NullContext->m_BaseContext.m_AssetHandleContainer, texture);
    writer.m_Mutex = m_NullContext->m_BaseContext.m_AssetHandleContainerMutex;
    dmThread::Thread thread = dmThread::New(UpdateTextureInfo, 0x20000, &writer, "texture-info");
    dmAtomicStoreRelease32(&writer.m_Go, 1);
    uint32_t failures = 0;
    for (uint32_t i = 0; i < 20000; ++i)
    {
        dmGraphics::TextureInfo info = dmGraphics::GetTextureInfo(m_Context, texture);
        if (info.m_Height != info.m_Width + 64)
        {
            ++failures;
        }
    }
    dmThread::Join(thread);
    ASSERT_EQ(0u, failures);
    dmGraphics::DeleteTexture(m_Context, texture);
}
#endif

static void TestTextureAsyncCallback(dmGraphics::HTexture texture, void* user_data)
{
    assert(dmGraphics::GetOpaqueHandle(texture) != INVALID_OPAQUE_HANDLE);
    int* value = (int*)user_data;
    *value = 1;
}

#if defined(DM_HAS_THREADS)

class dmGraphicsJobQueueTest : public dmGraphicsTestT<true, 0>
{
};

// Queued texture deletion must remain asynchronous and survive cancellation at shutdown.
TEST_F(dmGraphicsJobQueueTest, TestTextureDeleteBeforeJobSystemShutdown)
{
    m_NullContext->m_UseAsyncTextureLoad = 1;

    dmGraphics::TextureCreationParams creation_params;
    creation_params.m_Width = 2;
    creation_params.m_Height = 2;
    dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, creation_params);

    uint8_t pixels[16] = {};
    dmGraphics::TextureParams params;
    params.m_Data = pixels;
    params.m_DataSize = sizeof(pixels);
    params.m_Width = 2;
    params.m_Height = 2;
    params.m_Format = dmGraphics::TEXTURE_FORMAT_RGBA;
    dmGraphics::SetTexture(m_Context, texture, params);
    dmGraphics::DeleteTexture(m_Context, texture);
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_Context, texture));

    JobSystemDestroy(m_JobContext);
    m_JobContext = 0;
    m_NullContext->m_JobContext = 0;
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_Context, texture));
    dmGraphics::CloseWindow(m_Context);

    ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, texture));
}

// Ready textures must be deleted by a queued job, not synchronously by DeleteTexture.
TEST_F(dmGraphicsJobQueueTest, TestTextureDeleteRunsOnJobSystemUpdate)
{
    m_NullContext->m_UseAsyncTextureLoad = 1;
    dmGraphics::TextureCreationParams params;
    dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, params);

    dmGraphics::DeleteTexture(m_Context, texture);
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_Context, texture));
    JobSystemUpdate(m_JobContext, 0);
    ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, texture));

    dmGraphics::CloseWindow(m_Context);
    ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, texture));
}

// Shutdown must reclaim cancelled deletes without revisiting completed jobs or live textures.
TEST_F(dmGraphicsJobQueueTest, TestCompletedAndCancelledTextureDeletes)
{
    m_NullContext->m_UseAsyncTextureLoad = 1;
    dmGraphics::TextureCreationParams params;
    dmGraphics::HTexture completed = dmGraphics::NewTexture(m_Context, params);
    dmGraphics::HTexture cancelled = dmGraphics::NewTexture(m_Context, params);

    dmGraphics::DeleteTexture(m_Context, completed);
    dmGraphics::DeleteTexture(m_Context, cancelled);
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_Context, completed));
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_Context, cancelled));
    JobSystemUpdate(m_JobContext, 0);
    ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, completed));
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_Context, cancelled));

    dmGraphics::HTexture live = dmGraphics::NewTexture(m_Context, params);
    JobSystemDestroy(m_JobContext);
    m_JobContext = 0;
    m_NullContext->m_JobContext = 0;
    dmGraphics::CloseWindow(m_Context);

    ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, completed));
    ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, cancelled));
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_Context, live));
    m_NullContext->m_UseAsyncTextureLoad = 0;
    dmGraphics::DeleteTexture(m_Context, live);
}

// Deleting a pending upload must defer cleanup until upload cancellation at shutdown.
TEST_F(dmGraphicsJobQueueTest, TestPendingTextureDeleteAtJobSystemShutdown)
{
    m_NullContext->m_UseAsyncTextureLoad = 1;

    dmGraphics::TextureCreationParams creation_params;
    creation_params.m_Width = 2;
    creation_params.m_Height = 2;
    dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, creation_params);

    uint8_t pixels[16] = {};
    dmGraphics::TextureParams params;
    params.m_Data = pixels;
    params.m_DataSize = sizeof(pixels);
    params.m_Width = 2;
    params.m_Height = 2;
    params.m_Format = dmGraphics::TEXTURE_FORMAT_RGBA;
    dmGraphics::SetTextureAsync(m_Context, texture, params, 0, 0);
    ASSERT_TRUE(dmGraphics::GetTextureStatusFlags(m_Context, texture) & dmGraphics::TEXTURE_STATUS_DATA_PENDING);
    dmGraphics::DeleteTexture(m_Context, texture);
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_Context, texture));

    JobSystemDestroy(m_JobContext);
    m_JobContext = 0;
    m_NullContext->m_JobContext = 0;
    dmGraphics::CloseWindow(m_Context);

    ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, texture));
}

// A deferred deletion must still run as a job after upload completion and survive shutdown.
TEST_F(dmGraphicsJobQueueTest, TestDeferredTextureDeleteBeforeJobSystemShutdown)
{
    m_NullContext->m_UseAsyncTextureLoad = 1;
    dmGraphics::TextureCreationParams creation_params;
    creation_params.m_Width = 2;
    creation_params.m_Height = 2;
    dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, creation_params);

    uint8_t pixels[16] = {};
    dmGraphics::TextureParams params;
    params.m_Data = pixels;
    params.m_DataSize = sizeof(pixels);
    params.m_Width = 2;
    params.m_Height = 2;
    params.m_Format = dmGraphics::TEXTURE_FORMAT_RGBA;
    dmGraphics::SetTextureAsync(m_Context, texture, params, 0, 0);
    dmGraphics::DeleteTexture(m_Context, texture);
    ASSERT_TRUE(dmGraphics::GetTextureStatusFlags(m_Context, texture) & dmGraphics::TEXTURE_STATUS_DATA_PENDING);

    JobSystemUpdate(m_JobContext, 0);
    ASSERT_EQ(dmGraphics::TEXTURE_STATUS_OK, dmGraphics::GetTextureStatusFlags(m_Context, texture));
    dmGraphics::Flip(m_Context);
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_Context, texture));

    JobSystemDestroy(m_JobContext);
    m_JobContext = 0;
    m_NullContext->m_JobContext = 0;
    dmGraphics::CloseWindow(m_Context);
    ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, texture));
}

TEST_F(dmGraphicsTest, TestTextureAsync)
{
    bool tmp_async_load = m_NullContext->m_UseAsyncTextureLoad;
    m_NullContext->m_UseAsyncTextureLoad = 1;

    dmGraphics::TextureCreationParams creation_params;
    dmGraphics::TextureParams params;

    creation_params.m_Width = WIDTH;
    creation_params.m_Height = HEIGHT;
    creation_params.m_OriginalWidth = WIDTH;
    creation_params.m_OriginalHeight = HEIGHT;

    params.m_DataSize = WIDTH * HEIGHT;
    params.m_Data = new char[params.m_DataSize];
    params.m_Width = WIDTH;
    params.m_Height = HEIGHT;
    params.m_Format = dmGraphics::TEXTURE_FORMAT_LUMINANCE;

    const uint32_t TEXTURE_COUNT = 64;
    dmArray<dmGraphics::HTexture> textures;
    textures.SetCapacity(TEXTURE_COUNT);

    int values[TEXTURE_COUNT] = {};

    bool all_complete = false;
    for (int i = 0; i < TEXTURE_COUNT; ++i)
    {
        textures.Push(dmGraphics::NewTexture(m_Context, creation_params));
        dmGraphics::SetTextureAsync(m_Context, textures[i], params, TestTextureAsyncCallback, (void*) (values + i));
    }

    uint64_t stop_time = dmTime::GetMonotonicTime() + 1*1e6; // 1 second
    while(!all_complete && dmTime::GetMonotonicTime() < stop_time)
    {
        JobSystemUpdate(m_JobContext, 0);
        all_complete = true;
        for (int i = 0; i < TEXTURE_COUNT; ++i)
        {
            if (values[i] == 0)
            {
                all_complete = false;
            }
        }
        dmTime::Sleep(20 * 1000);
    }
    ASSERT_TRUE(all_complete);

    delete [] (char*)params.m_Data;

    for (int i = 0; i < TEXTURE_COUNT; ++i)
    {
        ASSERT_EQ(WIDTH, dmGraphics::GetTextureWidth(m_Context, textures[i]));
        ASSERT_EQ(HEIGHT, dmGraphics::GetTextureHeight(m_Context, textures[i]));
        ASSERT_EQ(WIDTH, dmGraphics::GetOriginalTextureWidth(m_Context, textures[i]));
        ASSERT_EQ(HEIGHT, dmGraphics::GetOriginalTextureHeight(m_Context, textures[i]));
        dmGraphics::EnableTexture(m_Context, 0, 0, textures[i]);
        dmGraphics::DisableTexture(m_Context, 0, textures[i]);
        dmGraphics::DeleteTexture(m_Context, textures[i]);
    }

    all_complete = false;
    stop_time = dmTime::GetMonotonicTime() + 1*1e6; // 1 second
    while(!all_complete && dmTime::GetMonotonicTime() < stop_time)
    {
        JobSystemUpdate(m_JobContext, 0);
        all_complete = true;
        for (int i = 0; i < TEXTURE_COUNT; ++i)
        {
            if (dmGraphics::IsAssetHandleValid(m_Context, textures[i]))
                all_complete = false;
        }
        dmTime::Sleep(20 * 1000);
    }
    ASSERT_TRUE(all_complete);

    for (int i = 0; i < TEXTURE_COUNT; ++i)
    {
        ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, textures[i]));
    }

    m_NullContext->m_UseAsyncTextureLoad = tmp_async_load;
}

enum SyncronizedWaitCondition
{
    WAIT_CONDITION_UPLOAD,
    WAIT_CONDITION_DELETE,
};

static bool WaitUntilSyncronizedTextures(dmGraphics::HContext graphics_context, HJobContext job_thread, dmGraphics::HTexture* textures, uint32_t texture_count, SyncronizedWaitCondition cond)
{
    bool all_complete = false;
    uint64_t stop_time = dmTime::GetMonotonicTime() + 1*1e6; // 1 second
    while(!all_complete && dmTime::GetMonotonicTime() < stop_time)
    {
        JobSystemUpdate(job_thread, 0);
        all_complete = true;
        for (int i = 0; i < texture_count; ++i)
        {
            if (cond == WAIT_CONDITION_UPLOAD && dmGraphics::GetTextureStatusFlags(graphics_context, textures[i]) != dmGraphics::TEXTURE_STATUS_OK)
                all_complete = false;
            else if (cond == WAIT_CONDITION_DELETE && dmGraphics::IsAssetHandleValid(graphics_context, textures[i]))
                all_complete = false;
        }
        dmTime::Sleep(20 * 1000);
    }
    return all_complete;
}

TEST_F(dmGraphicsTest, TestTextureAsyncDelete)
{
    bool tmp_async_load = m_NullContext->m_UseAsyncTextureLoad;
    m_NullContext->m_UseAsyncTextureLoad = 1;

    dmGraphics::TextureCreationParams creation_params;
    dmGraphics::TextureParams params;

    creation_params.m_Width = WIDTH;
    creation_params.m_Height = HEIGHT;
    creation_params.m_OriginalWidth = WIDTH;
    creation_params.m_OriginalHeight = HEIGHT;

    params.m_DataSize = WIDTH * HEIGHT;
    params.m_Data = new char[params.m_DataSize];
    params.m_Width = WIDTH;
    params.m_Height = HEIGHT;
    params.m_Format = dmGraphics::TEXTURE_FORMAT_LUMINANCE;

    const uint32_t TEXTURE_COUNT = 512;
    dmArray<dmGraphics::HTexture> textures;
    textures.SetCapacity(TEXTURE_COUNT);

    // Test 1: Deleting textures "in-flight" will not delete them immediately
    //         They will need to be force deleted by a flip
    {
        for (int i = 0; i < TEXTURE_COUNT; ++i)
        {
            textures.Push(dmGraphics::NewTexture(m_Context, creation_params));
            dmGraphics::SetTextureAsync(m_Context, textures[i], params, 0, 0);

            // Immediately delete, so we simulate putting them on a post-delete-queue
            dmGraphics::DeleteTexture(m_Context, textures[i]);
        }

        // Trigger a flush of the post deletion textures by issuing a flip
        int wait_count = 10;
        while (wait_count-- > 0 && !m_NullContext->m_SetTextureAsyncState.m_PostDeleteTextures.Empty())
        {
            dmGraphics::Flip(m_Context);
            dmTime::Sleep(1000); // The sync/deletion is asynchronous, so we have to wait a little bit
        }

        ASSERT_EQ(0, m_NullContext->m_SetTextureAsyncState.m_PostDeleteTextures.Size());

        // Flush any lingering work
        JobSystemUpdate(m_JobContext, 0);

        // Make sure all are deleted
        ASSERT_TRUE(WaitUntilSyncronizedTextures(m_Context, m_JobContext, textures.Begin(), TEXTURE_COUNT, WAIT_CONDITION_DELETE));
    }

    // Test 2: Queue deletion after uploads complete, then update until deletion finishes.
    {
        textures.SetSize(0);

        for (int i = 0; i < TEXTURE_COUNT; ++i)
        {
            textures.Push(dmGraphics::NewTexture(m_Context, creation_params));
            dmGraphics::SetTextureAsync(m_Context, textures[i], params, 0, 0);
        }

        ASSERT_TRUE(WaitUntilSyncronizedTextures(m_Context, m_JobContext, textures.Begin(), TEXTURE_COUNT, WAIT_CONDITION_UPLOAD));

        for (int i = 0; i < TEXTURE_COUNT; ++i)
        {
            dmGraphics::DeleteTexture(m_Context, textures[i]);
        }

        ASSERT_TRUE(WaitUntilSyncronizedTextures(m_Context, m_JobContext, textures.Begin(), TEXTURE_COUNT, WAIT_CONDITION_DELETE));

        for (int i = 0; i < TEXTURE_COUNT; ++i)
        {
            ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, textures[i]));
        }
    }

    delete [] (char*) params.m_Data;

    m_NullContext->m_UseAsyncTextureLoad = tmp_async_load;
}
#endif // DM_HAS_THREADS

TEST_F(dmGraphicsSynchronousTest, TestTextureAsyncCallbackWithoutAsyncSupport)
{
    bool tmp_async_load = m_NullContext->m_UseAsyncTextureLoad;
    m_NullContext->m_UseAsyncTextureLoad = 1;

    dmGraphics::TextureCreationParams creation_params;
    dmGraphics::TextureParams params;

    creation_params.m_Width          = WIDTH;
    creation_params.m_Height         = HEIGHT;
    creation_params.m_OriginalWidth  = WIDTH;
    creation_params.m_OriginalHeight = HEIGHT;

    params.m_DataSize = WIDTH * HEIGHT;
    params.m_Data     = new char[params.m_DataSize];
    params.m_Width    = WIDTH;
    params.m_Height   = HEIGHT;
    params.m_Format   = dmGraphics::TEXTURE_FORMAT_LUMINANCE;

    int callback_value = 0;
    dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, creation_params);
    dmGraphics::SetTextureAsync(m_Context, texture, params, TestTextureAsyncCallback, &callback_value);

    ASSERT_EQ(1, callback_value);
    ASSERT_EQ(WIDTH, dmGraphics::GetTextureWidth(m_Context, texture));
    ASSERT_EQ(HEIGHT, dmGraphics::GetTextureHeight(m_Context, texture));

    dmGraphics::DeleteTexture(m_Context, texture);
    delete [] (char*)params.m_Data;

    m_NullContext->m_UseAsyncTextureLoad = tmp_async_load;
}

TEST_F(dmGraphicsSynchronousTest, TestSetTextureBounds)
{
    // We want to test the assert inside the graphics system.
    // However, the ASSERT_DEATH uses longjmp, which simply skips any desrtuctors,
    // and will leave mutexes locked
    ASSERT_FALSE(s_Asynchronous);
    dmGraphics::TextureCreationParams creation_params;
    dmGraphics::TextureParams params;

    creation_params.m_Width = WIDTH;
    creation_params.m_Height = HEIGHT;
    creation_params.m_OriginalWidth = WIDTH;
    creation_params.m_OriginalHeight = HEIGHT;

    params.m_DataSize  = WIDTH * HEIGHT;
    params.m_Data      = new char[params.m_DataSize];
    params.m_Width     = WIDTH;
    params.m_Height    = HEIGHT;
    params.m_Format    = dmGraphics::TEXTURE_FORMAT_LUMINANCE;
    params.m_SubUpdate = true;
    params.m_X         = WIDTH / 2;
    params.m_Y         = HEIGHT / 2;

    dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, creation_params);
    ASSERT_DEATH(dmGraphics::SetTexture(m_Context, texture, params),"");

    delete [] (char*)params.m_Data;

    params.m_X         = 0;
    params.m_Y         = 0;
    params.m_Width     = WIDTH + 1;
    params.m_Height    = HEIGHT + 1;
    params.m_DataSize  = params.m_Width * params.m_Height;
    params.m_Data      = new char[params.m_DataSize];

    ASSERT_DEATH(dmGraphics::SetTexture(m_Context, texture, params),"");

    delete [] (char*)params.m_Data;

    dmGraphics::DeleteTexture(m_Context, texture);
}

TEST_F(dmGraphicsTest, TestMaxTextureSize)
{
    ASSERT_NE(dmGraphics::GetMaxTextureSize(m_Context), 0);
}

TEST_F(dmGraphicsTest, TestTextureDefautlOriginalDimension)
{
    dmGraphics::TextureCreationParams creation_params;
    dmGraphics::TextureParams params;

    creation_params.m_Width = WIDTH;
    creation_params.m_Height = HEIGHT;

    params.m_DataSize = WIDTH * HEIGHT;
    params.m_Data = new char[params.m_DataSize];
    params.m_Width = WIDTH;
    params.m_Height = HEIGHT;
    params.m_Format = dmGraphics::TEXTURE_FORMAT_LUMINANCE;
    dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, creation_params);
    dmGraphics::SetTexture(m_Context, texture, params);

    delete [] (char*)params.m_Data;
    ASSERT_EQ(WIDTH, dmGraphics::GetTextureWidth(m_Context, texture));
    ASSERT_EQ(HEIGHT, dmGraphics::GetTextureHeight(m_Context, texture));
    ASSERT_EQ(WIDTH, dmGraphics::GetOriginalTextureWidth(m_Context, texture));
    ASSERT_EQ(HEIGHT, dmGraphics::GetOriginalTextureHeight(m_Context, texture));
    dmGraphics::EnableTexture(m_Context, 0, 0, texture);
    dmGraphics::DisableTexture(m_Context, 0, texture);
    dmGraphics::DeleteTexture(m_Context, texture);
}

// A virtual handle must follow the backing surface across resizes, even without a window.
TEST(Graphics, WindowlessBackbufferInfo)
{
    using namespace dmGraphics;
    GraphicsContext context = {};
    context.m_Width = 13;
    context.m_Height = 7;
    HTexture texture = 0;
    CubeMapFace face = CUBEMAP_FACE_NEGATIVE_Z;
    ASSERT_EQ(RESULT_OK, GetRenderTargetTexture(&context, DM_RENDER_TARGET_CURRENTLY_BOUND, BUFFER_TYPE_COLOR0_BIT, &texture, &face));
    ASSERT_EQ(DM_TEXTURE_BACKBUFFER, texture);
    ASSERT_EQ(CUBEMAP_FACE_POSITIVE_X, face);
    TextureInfo info;
    ASSERT_EQ(RESULT_OK, GetTextureInfo(&context, texture, &info));
    ASSERT_EQ(13u, info.m_Width);
    ASSERT_EQ(7u, info.m_Height);
    ASSERT_EQ(TEXTURE_FORMAT_BGRA8U, info.m_Format);
    ASSERT_EQ(1u, info.m_Depth);
    ASSERT_EQ(1u, info.m_MipMapCount);
    ASSERT_EQ(1u, info.m_PageCount);
    ASSERT_EQ(0u, info.m_UsageHintFlags);
    ASSERT_EQ(13u * 7 * 4, GetTextureReadbackSize(info, ReadbackParams()));
    context.m_Width = 19;
    ASSERT_EQ(19u, GetTextureInfo(&context, texture).m_Width);
    uint8_t bytes[4] = { 11 };
    ASSERT_EQ(RESULT_NOT_SUPPORTED, ReadTexture(&context, texture, ReadbackParams(), bytes, sizeof(bytes)));
    ASSERT_EQ(11, bytes[0]);

    context.m_Width = UINT16_MAX;
    ASSERT_EQ(RESULT_OK, GetTextureInfo(&context, texture, &info));
    ASSERT_EQ(UINT16_MAX, info.m_Width);
    context.m_Width++;
    ASSERT_EQ(RESULT_NOT_SUPPORTED, GetTextureInfo(&context, texture, &info));
    ASSERT_EQ(0u, GetTextureInfo(&context, texture).m_Width);
}

// Legacy coordinates and sizes must not wrap into a valid 16-bit readback region.
TEST_F(dmGraphicsTest, ReadPixelsRejectsOversizedRegions)
{
    using namespace dmGraphics;
    const uint32_t overflow = UINT16_MAX + 1u;
    uint32_t pixel = 123;
    ReadPixels(m_Context, overflow, 0, 1, 1, &pixel, sizeof(pixel));
    ReadPixels(m_Context, 0, overflow, 1, 1, &pixel, sizeof(pixel));
    ReadPixels(m_Context, 0, 0, overflow + 1, 1, &pixel, sizeof(pixel));
    ReadPixels(m_Context, 0, 0, 1, overflow + 1, &pixel, sizeof(pixel));
    ASSERT_EQ(123u, pixel);
    ReadPixels(m_Context, 0, 0, 1, 1, &pixel, sizeof(pixel));
    ASSERT_EQ(0u, pixel);
}

// The readback alias must never escape as a native texture or reach a texture mutation.
TEST_F(dmGraphicsTest, VirtualBackbufferTexture)
{
    using namespace dmGraphics;
    HTexture texture = 0;
    ASSERT_EQ(RESULT_OK, GetRenderTargetTexture(m_Context, DM_RENDER_TARGET_BACKBUFFER, BUFFER_TYPE_COLOR0_BIT, &texture, 0));
    ASSERT_EQ(DM_TEXTURE_BACKBUFFER, texture);
    ASSERT_EQ(0u, GetRenderTargetTexture(m_Context, DM_RENDER_TARGET_BACKBUFFER, BUFFER_TYPE_COLOR0_BIT));
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, GetRenderTargetTexture(m_Context, DM_RENDER_TARGET_BACKBUFFER, BUFFER_TYPE_COLOR1_BIT, &texture, 0));
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, GetRenderTargetTexture(m_Context, DM_RENDER_TARGET_BACKBUFFER, BUFFER_TYPE_COLOR0_BIT, 0, 0));
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, GetTextureInfo(m_Context, texture, 0));
    ASSERT_FALSE(IsAssetHandleValid(m_Context, texture));
    void* native = 0;
    ASSERT_EQ(HANDLE_RESULT_NOT_AVAILABLE, GetTextureHandle(texture, &native));
    TextureParams upload;
    upload.m_Width = upload.m_Height = 1;
    ASSERT_FALSE(IsTextureUploadValid(m_Context, texture, upload));
    SetTexture(m_Context, texture, upload);
    EnableTexture(m_Context, 0, 0, texture);
    DisableTexture(m_Context, 0, texture);
    DeleteTexture(m_Context, texture);
    TextureInfo info;
    ASSERT_EQ(RESULT_OK, GetTextureInfo(m_Context, texture, &info));
}

// Select the actual resolve texture, reject missing attachments and invalidate stale handles.
TEST_F(dmGraphicsTest, ReadbackTargetTexture)
{
    using namespace dmGraphics;
    RenderTargetCreationParams params = InitializeRenderTargetParams(8, 4);
    params.m_ColorBufferParams[2].m_Format = TEXTURE_FORMAT_RGBA;
    params.m_ColorBufferStoreOps[2] = ATTACHMENT_OP_STORE;
    params.m_SampleCount = 4;
    HRenderTarget target = NewRenderTarget(m_Context, BUFFER_TYPE_COLOR2_BIT, params);
    ASSERT_NE((HRenderTarget)0, target);
    SetRenderTarget(m_Context, target, RenderTargetBindingParams());
    HTexture texture = 0;
    ASSERT_EQ(RESULT_OK, GetRenderTargetTexture(m_Context, DM_RENDER_TARGET_CURRENTLY_BOUND, BUFFER_TYPE_COLOR2_BIT, &texture, 0));
    ASSERT_EQ(GetRenderTargetTexture(m_Context, target, BUFFER_TYPE_COLOR2_BIT), texture);
    ASSERT_EQ(4u, GetRenderTargetSampleCount(m_Context, target));
    TextureInfo info;
    ASSERT_EQ(RESULT_OK, GetTextureInfo(m_Context, texture, &info));
    ASSERT_EQ(8u, info.m_Width);
    ASSERT_EQ(4u, info.m_Height);
    ASSERT_EQ(TEXTURE_FORMAT_RGBA, info.m_Format);
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, GetTextureInfo(m_Context, target, &info));
    HTexture other = 0;
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, GetRenderTargetTexture(m_Context, target, BUFFER_TYPE_COLOR0_BIT, &other, 0));
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, GetRenderTargetTexture(m_Context, texture, BUFFER_TYPE_COLOR2_BIT, &other, 0));
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, GetRenderTargetTexture(m_Context, target, (BufferType)(BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_COLOR2_BIT), &other, 0));
    DeleteRenderTarget(m_Context, target);
    ASSERT_EQ(RESULT_OK, GetRenderTargetTexture(m_Context, DM_RENDER_TARGET_CURRENTLY_BOUND, BUFFER_TYPE_COLOR0_BIT, &other, 0));
    ASSERT_EQ(DM_TEXTURE_BACKBUFFER, other);
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, GetRenderTargetTexture(m_Context, target, BUFFER_TYPE_COLOR2_BIT, &other, 0));
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, GetTextureInfo(m_Context, texture, &info));
    uint8_t bytes[128] = {};
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, ReadTexture(m_Context, texture, ReadbackParams(), bytes, sizeof(bytes)));
}

// Crop the selected mip and count only the requested slices without changing the caller's region.
TEST(Graphics, TextureReadbackSizeSubresources)
{
    using namespace dmGraphics;
    TextureInfo info = {};
    info.m_Type = TEXTURE_TYPE_3D;
    info.m_Format = TEXTURE_FORMAT_RGB16F;
    info.m_Width = 15;
    info.m_Height = 9;
    info.m_Depth = 7;
    info.m_MipMapCount = 4;
    ReadbackParams region;
    region.m_MipMap = 1;
    region.m_X = 2;
    region.m_Y = 1;
    region.m_Z = 1;
    region.m_Depth = 2;
    // Mip 1 is 7x4x3, leaving 5x3 pixels on each of two slices.
    ASSERT_EQ(5u * 3 * 2 * 6, GetTextureReadbackSize(info, region));
    ASSERT_EQ(0u, region.m_Width);
    ASSERT_EQ(0u, region.m_Height);
    region.m_Origin = READBACK_ORIGIN_TOP_LEFT;
    region.m_Height = 2;
    ASSERT_EQ(5u * 2 * 2 * 6, GetTextureReadbackSize(info, region));
    region.m_Z = 2;
    ASSERT_EQ(0u, GetTextureReadbackSize(info, region));

    info.m_Type = TEXTURE_TYPE_CUBE_MAP;
    info.m_Width = info.m_Height = 8;
    info.m_Depth = 1;
    region = ReadbackParams();
    region.m_MipMap = 3;
    region.m_CubeMapFace = CUBEMAP_FACE_NEGATIVE_Z;
    ASSERT_EQ(6u, GetTextureReadbackSize(info, region));
    region.m_CubeMapFace = CUBEMAP_FACE_COUNT;
    ASSERT_EQ(0u, GetTextureReadbackSize(info, region));
}

// Reject unsupported images and byte counts that would wrap to a smaller destination size.
TEST(Graphics, TextureReadbackSizeLimits)
{
    using namespace dmGraphics;
    TextureInfo info = {};
    ReadbackParams region;
    ASSERT_EQ(0u, GetTextureReadbackSize(info, region));
    info.m_Type = TEXTURE_TYPE_2D_ARRAY;
    info.m_Format = TEXTURE_FORMAT_RGBA32F;
    info.m_Width = info.m_Height = 8192;
    info.m_MipMapCount = 1;
    info.m_PageCount = 5;
    region.m_LayerCount = 3;
    ASSERT_EQ(3u * 1024 * 1024 * 1024, GetTextureReadbackSize(info, region));
    region.m_LayerCount = 5;
    ASSERT_EQ(0u, GetTextureReadbackSize(info, region));
    region.m_LayerCount = 1;
    info.m_UsageHintFlags = TEXTURE_USAGE_FLAG_MEMORYLESS;
    ASSERT_EQ(0u, GetTextureReadbackSize(info, region));
    info.m_UsageHintFlags = 0;
    info.m_Format = TEXTURE_FORMAT_RGB_BC1;
    ASSERT_EQ(0u, GetTextureReadbackSize(info, region));
    info.m_Format = TEXTURE_FORMAT_DEPTH;
    ASSERT_EQ(0u, GetTextureReadbackSize(info, region));
    info.m_Format = TEXTURE_FORMAT_COUNT;
    ASSERT_EQ(0u, GetTextureReadbackSize(info, region));
}

// Exercise layer bounds above 255 on hosts without a DX12 device.
TEST_F(dmGraphicsTest, ReadbackLargeArray)
{
    using namespace dmGraphics;
    TextureCreationParams creation;
    creation.m_Type = TEXTURE_TYPE_2D_ARRAY;
    creation.m_Width = creation.m_Height = 1;
    HTexture texture = NewTexture(m_Context, creation);
    uint8_t pixels[2048 * 4] = {};
    pixels[2046 * 4] = 77;
    pixels[2047 * 4] = 123;
    TextureParams upload;
    upload.m_Width = upload.m_Height = 1;
    upload.m_Format = TEXTURE_FORMAT_RGBA;
    upload.m_Data = pixels;
    upload.m_DataSize = sizeof(pixels);
    SetTexture(m_Context, texture, upload);

    // Simulate the layer count reported by the backend after allocating the array.
    GetAssetFromContainer<Texture>(m_Context->m_AssetHandleContainer, texture)->m_PageCount = 2048;
    const TextureInfo info = GetTextureInfo(m_Context, texture);
    ASSERT_EQ(2048u, info.m_PageCount);
    ASSERT_EQ(2048u, GetTexturePageCount(texture));
    ReadbackParams region;
    region.m_LayerCount = 2048;
    uint8_t all_layers[sizeof(pixels)];
    const uint32_t size = GetTextureReadbackSize(info, region);
    ASSERT_EQ(sizeof(all_layers), size);
    ASSERT_EQ(RESULT_BUFFER_TOO_SMALL, ReadTexture(m_Context, texture, region, all_layers, size - 1));
    ASSERT_EQ(RESULT_OK, ReadTexture(m_Context, texture, region, all_layers, size));
    ASSERT_EQ(0, memcmp(pixels, all_layers, sizeof(pixels)));
    region.m_Slice = 2046;
    region.m_LayerCount = 2;
    uint8_t result[8] = {};
    ASSERT_EQ(sizeof(result), GetTextureReadbackSize(info, region));
    ASSERT_EQ(RESULT_OK, ReadTexture(m_Context, texture, region, result, sizeof(result)));
    ASSERT_EQ(77, result[0]);
    ASSERT_EQ(123, result[4]);
    region.m_Slice = 2047;
    ASSERT_EQ(0u, GetTextureReadbackSize(info, region));
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, ReadTexture(m_Context, texture, region, result, sizeof(result)));
    DeleteTexture(m_Context, texture);
}

// Validate offsets, default extents and destination capacity before touching any bytes.
TEST_F(dmGraphicsTest, ReadbackTextureRegion)
{
    using namespace dmGraphics;
    TextureCreationParams creation;
    creation.m_Width = 3;
    creation.m_Height = 2;
    HTexture texture = NewTexture(m_Context, creation);
    const float data[] = { -5, 0.125f, -2, 1, 25, 1024 };
    TextureParams upload;
    upload.m_Width = 3;
    upload.m_Height = 2;
    upload.m_Format = TEXTURE_FORMAT_R32F;
    upload.m_Data = data;
    upload.m_DataSize = sizeof(data);
    SetTexture(m_Context, texture, upload);
    const TextureInfo info = GetTextureInfo(m_Context, texture);
    ASSERT_EQ(TEXTURE_FORMAT_R32F, info.m_Format);

    float result[4] = {};
    ReadbackParams region;
    region.m_X = 1;
    const uint32_t size = GetTextureReadbackSize(info, region);
    ASSERT_EQ(sizeof(result), size);
    ASSERT_EQ(RESULT_BUFFER_TOO_SMALL, ReadTexture(m_Context, texture, region, result, size - 1));
    ASSERT_EQ(0.0f, result[0]);
    ASSERT_EQ(RESULT_OK, ReadTexture(m_Context, texture, region, result, size));
    ASSERT_EQ(data[1], result[0]);
    ASSERT_EQ(data[2], result[1]);
    ASSERT_EQ(data[4], result[2]);
    ASSERT_EQ(data[5], result[3]);

    ReadbackParams invalid[9];
    invalid[0].m_X = UINT16_MAX;
    invalid[1].m_Y = 2;
    invalid[2].m_MipMap = 1;
    invalid[3].m_Width = UINT16_MAX;
    invalid[4].m_Depth = 2;
    invalid[5].m_LayerCount = 0;
    invalid[6].m_Slice = 1;
    invalid[7].m_CubeMapFace = CUBEMAP_FACE_NEGATIVE_X;
    invalid[8].m_Origin = (ReadbackOrigin)2;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(invalid); ++i)
    {
        ASSERT_EQ(0u, GetTextureReadbackSize(info, invalid[i]));
        ASSERT_EQ(RESULT_INVALID_ARGUMENT, ReadTexture(m_Context, texture, invalid[i], result, sizeof(result)));
    }
    ASSERT_EQ(data[1], result[0]);
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, ReadTexture(m_Context, texture, region, 0, sizeof(result)));
    DeleteTexture(m_Context, texture);
}

class ColorOnlyBackbufferTest : public dmGraphicsTestT<false, 1, true>
{
};

// A mixed clear still writes color after resize, and a stencil-only clear preserves those pixels.
TEST_F(ColorOnlyBackbufferTest, ClearAfterResize)
{
    using namespace dmGraphics;
    SetWindowSize(m_Context, 13, 7);
    const FrameBuffer& main = m_NullContext->m_MainFrameBuffer;
    ASSERT_EQ((void*)0, main.m_DepthBuffer);
    ASSERT_EQ((void*)0, main.m_StencilBuffer);
    const uint32_t flags = BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT;
    Clear(m_Context, flags, 12, 34, 56, 255, 0.25f, 3);
    Clear(m_Context, BUFFER_TYPE_STENCIL_BIT, 0, 0, 0, 0, 0, 7);
    ASSERT_EQ(0x0c2238ffu, ((const uint32_t*)main.m_ColorBuffer[0])[13 * 7 - 1]);
}

// Depth and stencil clears still reach an explicitly bound offscreen target, including after a round trip to the backbuffer.
TEST_F(ColorOnlyBackbufferTest, OffscreenDepthStencil)
{
    using namespace dmGraphics;
    RenderTargetCreationParams params = InitializeRenderTargetParams(2, 2);
    params.m_DepthBufferParams.m_Format = TEXTURE_FORMAT_DEPTH;
    params.m_StencilBufferParams.m_Format = TEXTURE_FORMAT_STENCIL;
    params.m_DepthTexture = 1;
    params.m_StencilTexture = 1;
    const uint32_t flags = BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT;
    HRenderTarget target = NewRenderTarget(m_Context, flags, params);
    ASSERT_NE((HRenderTarget)0, target);
    for (uint32_t i = 1; i <= 2; ++i)
    {
        SetRenderTarget(m_Context, target, RenderTargetBindingParams());
        Clear(m_Context, flags, 0, 0, 0, 0, 0.25f * i, i);
        const FrameBuffer* fb = m_NullContext->m_CurrentFrameBuffer;
        SetRenderTarget(m_Context, 0, RenderTargetBindingParams());
        Clear(m_Context, flags, 0, 0, 0, 0, 1.0f, 0);
        ASSERT_EQ(0.25f * i, ((const float*)fb->m_DepthTextureBuffer)[3]);
        ASSERT_EQ(i, ((const uint32_t*)fb->m_StencilTextureBuffer)[3]);
    }

    DeleteRenderTarget(m_Context, target);
}

TEST_F(dmGraphicsTest, TestRenderTargetSampleCountConformance)
{
    const uint32_t supported = 1 | 2 | 4 | 8;
    ASSERT_EQ(1u, dmGraphics::GetClosestSupportedSampleCount(0, supported));
    ASSERT_EQ(2u, dmGraphics::GetClosestSupportedSampleCount(3, supported));
    ASSERT_EQ(4u, dmGraphics::GetClosestSupportedSampleCount(7, supported));
    ASSERT_EQ(8u, dmGraphics::GetClosestSupportedSampleCount(64, supported));
    ASSERT_EQ(4u, dmGraphics::GetClosestSupportedSampleCount(8, 1 | 4));

    ASSERT_EQ(2u, dmGraphics::ConformRenderTargetSampleCount(3, 1 | 2 | 4, "Test"));
}

TEST_F(dmGraphicsTest, TestRenderTarget)
{
    dmGraphics::RenderTargetCreationParams params = InitializeRenderTargetParams(WIDTH, HEIGHT);

    // 4 color buffers + depth + stencil buffers == 8
    assert(dmGraphics::MAX_BUFFER_TYPE_COUNT == 6);

    params.m_ColorBufferParams[0].m_Format = dmGraphics::TEXTURE_FORMAT_LUMINANCE;
    params.m_DepthBufferParams.m_Format    = dmGraphics::TEXTURE_FORMAT_DEPTH;
    params.m_StencilBufferParams.m_Format  = dmGraphics::TEXTURE_FORMAT_STENCIL;
    params.m_SampleCount                   = 4;

    uint32_t flags = dmGraphics::BUFFER_TYPE_COLOR0_BIT | dmGraphics::BUFFER_TYPE_DEPTH_BIT | dmGraphics::BUFFER_TYPE_STENCIL_BIT;
    dmGraphics::HRenderTarget target = dmGraphics::NewRenderTarget(m_Context, flags, params);
    ASSERT_EQ(4u, dmGraphics::GetRenderTargetSampleCount(m_Context, target));
    dmGraphics::SetRenderTarget(m_Context, target, dmGraphics::RenderTargetBindingParams());
    dmGraphics::Clear(m_Context, flags, 1, 1, 1, 1, 1.0f, 1);

    uint32_t width = WIDTH;
    uint32_t height = HEIGHT;
    uint32_t data_size = sizeof(uint32_t) * width * height;
    char* data = new char[data_size];
    memset(data, 1, data_size);
    ASSERT_EQ(0, memcmp(data, m_NullContext->m_CurrentFrameBuffer->m_ColorBuffer[0], data_size));
    delete [] data;
    width *= 2;
    height *= 2;
    data_size = sizeof(uint32_t) * width * height;
    data = new char[data_size];
    memset(data, 1, data_size);
    dmGraphics::SetRenderTargetSize(m_Context, target, width, height);

    uint32_t target_width, target_height;
    GetRenderTargetSize(m_Context, target, dmGraphics::BUFFER_TYPE_COLOR0_BIT, target_width, target_height);
    ASSERT_EQ(width, target_width);
    ASSERT_EQ(height, target_height);
    GetRenderTargetSize(m_Context, target, dmGraphics::BUFFER_TYPE_DEPTH_BIT, target_width, target_height);
    ASSERT_EQ(width, target_width);
    ASSERT_EQ(height, target_height);
    GetRenderTargetSize(m_Context, target, dmGraphics::BUFFER_TYPE_STENCIL_BIT, target_width, target_height);
    ASSERT_EQ(width, target_width);
    ASSERT_EQ(height, target_height);
    ASSERT_EQ(4u, dmGraphics::GetRenderTargetSampleCount(m_Context, target));

    dmGraphics::Clear(m_Context, flags, 1, 1, 1, 1, 1.0f, 1);
    ASSERT_EQ(0, memcmp(data, m_NullContext->m_CurrentFrameBuffer->m_ColorBuffer[0], data_size));
    delete [] data;

    dmGraphics::SetRenderTarget(m_Context, 0x0, dmGraphics::RenderTargetBindingParams());
    dmGraphics::DeleteRenderTarget(m_Context, target);

    // Test multiple color attachments
    params.m_ColorBufferParams[1].m_Format = dmGraphics::TEXTURE_FORMAT_LUMINANCE;
    params.m_ColorBufferParams[2].m_Format = dmGraphics::TEXTURE_FORMAT_RGB;

    flags = dmGraphics::BUFFER_TYPE_COLOR0_BIT |
            dmGraphics::BUFFER_TYPE_COLOR1_BIT |
            dmGraphics::BUFFER_TYPE_COLOR2_BIT;

    target = dmGraphics::NewRenderTarget(m_Context, flags, params);
    dmGraphics::SetRenderTarget(m_Context, target, dmGraphics::RenderTargetBindingParams());
    dmGraphics::Clear(m_Context, dmGraphics::BUFFER_TYPE_COLOR0_BIT, 1, 1, 1, 1, 1.0f, 1);
    dmGraphics::Clear(m_Context, dmGraphics::BUFFER_TYPE_COLOR1_BIT, 2, 2, 2, 2, 1.0f, 1);
    dmGraphics::Clear(m_Context, dmGraphics::BUFFER_TYPE_COLOR2_BIT, 3, 3, 3, 3, 1.0f, 1);

    width = WIDTH;
    height = HEIGHT;

    GetRenderTargetSize(m_Context, target, dmGraphics::BUFFER_TYPE_COLOR0_BIT, target_width, target_height);
    ASSERT_EQ(width, target_width);
    ASSERT_EQ(height, target_height);

    data_size              = sizeof(uint32_t) * width * height;
    uint32_t data_size_rgb = sizeof(uint32_t) * width * height * 3;

    data = new char[data_size];
    char* data_color1 = new char[data_size];
    char* data_color2 = new char[data_size_rgb];
    memset(data, 1, data_size);
    memset(data_color1, 2, data_size);
    memset(data_color2, 3, data_size_rgb);

    ASSERT_EQ(0, memcmp(data, m_NullContext->m_CurrentFrameBuffer->m_ColorBuffer[0], data_size));
    ASSERT_EQ(0, memcmp(data_color1, m_NullContext->m_CurrentFrameBuffer->m_ColorBuffer[1], data_size));
    ASSERT_EQ(0, memcmp(data_color2, m_NullContext->m_CurrentFrameBuffer->m_ColorBuffer[2], data_size_rgb));

    delete [] data;
    delete [] data_color1;
    delete [] data_color2;

    dmGraphics::SetRenderTarget(m_Context, 0x0, dmGraphics::RenderTargetBindingParams());
    dmGraphics::DeleteRenderTarget(m_Context, target);
}

// Reject empty targets and every zero-sized selected attachment before reaching an adapter.
TEST_F(dmGraphicsTest, TestRenderTargetAttachmentValidation)
{
    const dmGraphics::TextureType texture_types[] = {dmGraphics::TEXTURE_TYPE_2D, dmGraphics::TEXTURE_TYPE_CUBE_MAP};
    for (uint32_t type = 0; type < DM_ARRAY_SIZE(texture_types); ++type)
    {
        dmGraphics::RenderTargetCreationParams params = {};
        params.m_TextureType = texture_types[type];
        ASSERT_EQ((dmGraphics::HRenderTarget) 0, dmGraphics::NewRenderTarget(m_Context, 0, params));

        const uint32_t dimensions[][2] = {{0, 0}, {0, HEIGHT}, {WIDTH, 0}};
        for (uint32_t i = 0; i < dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS + 2; ++i)
        {
            dmGraphics::BufferType buffer_type = dmGraphics::GetBufferTypeFromIndex(i);
            for (uint32_t j = 0; j < DM_ARRAY_SIZE(dimensions); ++j)
            {
                params = InitializeRenderTargetParams(WIDTH, texture_types[type] == dmGraphics::TEXTURE_TYPE_CUBE_MAP ? WIDTH : HEIGHT);
                params.m_TextureType = texture_types[type];
                dmGraphics::TextureParams* attachment = i < dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS ? &params.m_ColorBufferParams[i] :
                    (buffer_type == dmGraphics::BUFFER_TYPE_DEPTH_BIT ? &params.m_DepthBufferParams : &params.m_StencilBufferParams);
                attachment->m_Width = dimensions[j][0];
                attachment->m_Height = dimensions[j][1];
                ASSERT_EQ((dmGraphics::HRenderTarget) 0, dmGraphics::NewRenderTarget(m_Context, buffer_type, params));
                // A valid color attachment must not hide an invalid later attachment.
                ASSERT_EQ((dmGraphics::HRenderTarget) 0, dmGraphics::NewRenderTarget(m_Context, buffer_type | dmGraphics::BUFFER_TYPE_COLOR0_BIT, params));
                if (buffer_type == dmGraphics::BUFFER_TYPE_DEPTH_BIT || buffer_type == dmGraphics::BUFFER_TYPE_STENCIL_BIT)
                    ASSERT_EQ((dmGraphics::HRenderTarget) 0, dmGraphics::NewRenderTarget(m_Context, dmGraphics::BUFFER_TYPE_DEPTH_BIT | dmGraphics::BUFFER_TYPE_STENCIL_BIT, params));
            }
        }

        // Unselected zero-sized slots are valid, including disabled depth/stencil.
        const uint32_t valid_dimensions[][2] = {{1, 1}, {WIDTH, HEIGHT}};
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(valid_dimensions); ++i)
        {
            params = InitializeRenderTargetParams(valid_dimensions[i][0], texture_types[type] == dmGraphics::TEXTURE_TYPE_CUBE_MAP ? valid_dimensions[i][0] : valid_dimensions[i][1]);
            params.m_TextureType = texture_types[type];
            params.m_DepthBufferParams.m_Width = params.m_DepthBufferParams.m_Height = 0;
            params.m_StencilBufferParams.m_Width = params.m_StencilBufferParams.m_Height = 0;
            for (uint32_t j = 1; j < dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS; ++j)
                params.m_ColorBufferParams[j].m_Width = params.m_ColorBufferParams[j].m_Height = 0;
            dmGraphics::HRenderTarget target = dmGraphics::NewRenderTarget(m_Context, dmGraphics::BUFFER_TYPE_COLOR0_BIT, params);
            ASSERT_NE((dmGraphics::HRenderTarget) 0, target);
            dmGraphics::DeleteRenderTarget(m_Context, target);

            params = InitializeRenderTargetParams(valid_dimensions[i][0], texture_types[type] == dmGraphics::TEXTURE_TYPE_CUBE_MAP ? valid_dimensions[i][0] : valid_dimensions[i][1]);
            params.m_TextureType = texture_types[type];
            for (uint32_t j = 0; j < dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS; ++j)
                params.m_ColorBufferParams[j].m_Width = params.m_ColorBufferParams[j].m_Height = 0;
            target = dmGraphics::NewRenderTarget(m_Context, dmGraphics::BUFFER_TYPE_DEPTH_BIT | dmGraphics::BUFFER_TYPE_STENCIL_BIT, params);
            ASSERT_NE((dmGraphics::HRenderTarget) 0, target);
            dmGraphics::DeleteRenderTarget(m_Context, target);
        }
    }
}

// Verify cubemap face storage, resizing, and square, equally sized selected attachments.
TEST_F(dmGraphicsTest, TestCubeMapRenderTarget)
{
    dmGraphics::RenderTargetCreationParams params = InitializeRenderTargetParams(WIDTH, WIDTH);
    params.m_TextureType = dmGraphics::TEXTURE_TYPE_CUBE_MAP;
    params.m_SampleCount = 4;
    params.m_ColorBufferParams[0].m_Format = dmGraphics::TEXTURE_FORMAT_RGBA;

    dmGraphics::HRenderTarget target = dmGraphics::NewRenderTarget(m_Context, dmGraphics::BUFFER_TYPE_COLOR0_BIT, params);
    ASSERT_NE((dmGraphics::HRenderTarget) 0, target);
    ASSERT_EQ(dmGraphics::TEXTURE_TYPE_CUBE_MAP, dmGraphics::GetRenderTargetTextureType(m_Context, target));
    ASSERT_EQ(1u, dmGraphics::GetRenderTargetSampleCount(m_Context, target));

    for (uint32_t face = 0; face < dmGraphics::CUBEMAP_FACE_COUNT; ++face)
    {
        dmGraphics::RenderTargetBindingParams binding_params = {};
        binding_params.m_CubeMapFace = (dmGraphics::CubeMapFace) face;
        dmGraphics::SetRenderTarget(m_Context, target, binding_params);
        dmGraphics::Clear(m_Context, dmGraphics::BUFFER_TYPE_COLOR0_BIT, face + 1, face + 1, face + 1, face + 1, 1.0f, 0);
    }

    dmGraphics::HTexture texture = dmGraphics::GetRenderTargetTexture(m_Context, target, dmGraphics::BUFFER_TYPE_COLOR0_BIT);
    uint8_t* texture_data = 0;
    ASSERT_EQ(dmGraphics::HANDLE_RESULT_OK, dmGraphics::GetTextureHandle(texture, (void**) &texture_data));
    const uint32_t face_data_size = m_NullContext->m_CurrentFrameBuffer->m_ColorBufferSize[0];
    for (uint32_t face = 0; face < dmGraphics::CUBEMAP_FACE_COUNT; ++face)
    {
        for (uint32_t byte = 0; byte < face_data_size; ++byte)
        {
            ASSERT_EQ(face + 1, texture_data[face * face_data_size + byte]);
        }
    }

    const uint32_t non_power_of_two_size = 13;
    dmGraphics::SetRenderTargetSize(m_Context, target, non_power_of_two_size, non_power_of_two_size);
    uint32_t target_width, target_height;
    dmGraphics::GetRenderTargetSize(m_Context, target, dmGraphics::BUFFER_TYPE_COLOR0_BIT, target_width, target_height);
    ASSERT_EQ(non_power_of_two_size, target_width);
    ASSERT_EQ(non_power_of_two_size, target_height);

    dmGraphics::SetRenderTargetSize(m_Context, target, non_power_of_two_size, non_power_of_two_size + 1);
    dmGraphics::GetRenderTargetSize(m_Context, target, dmGraphics::BUFFER_TYPE_COLOR0_BIT, target_width, target_height);
    ASSERT_EQ(non_power_of_two_size, target_width);
    ASSERT_EQ(non_power_of_two_size, target_height);

    dmGraphics::SetRenderTarget(m_Context, 0, dmGraphics::RenderTargetBindingParams());
    dmGraphics::DeleteRenderTarget(m_Context, target);

    params.m_ColorBufferParams[0].m_Height = WIDTH + 1;
    ASSERT_EQ((dmGraphics::HRenderTarget) 0,
        dmGraphics::NewRenderTarget(m_Context, dmGraphics::BUFFER_TYPE_COLOR0_BIT, params));

    // Every selected attachment must be square and match the other cubemap attachments.
    const uint32_t invalid_dimensions[][2] = {{WIDTH, WIDTH + 1}, {WIDTH + 1, WIDTH + 1}};
    for (uint32_t i = 0; i < dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS + 2; ++i)
    {
        dmGraphics::BufferType buffer_type = dmGraphics::GetBufferTypeFromIndex(i);
        for (uint32_t j = 0; j < DM_ARRAY_SIZE(invalid_dimensions); ++j)
        {
            params = InitializeRenderTargetParams(WIDTH, WIDTH);
            params.m_TextureType = dmGraphics::TEXTURE_TYPE_CUBE_MAP;
            dmGraphics::TextureParams* attachment = i < dmGraphics::MAX_BUFFER_COLOR_ATTACHMENTS ? &params.m_ColorBufferParams[i] :
                (buffer_type == dmGraphics::BUFFER_TYPE_DEPTH_BIT ? &params.m_DepthBufferParams : &params.m_StencilBufferParams);
            attachment->m_Width = invalid_dimensions[j][0];
            attachment->m_Height = invalid_dimensions[j][1];
            uint32_t flags = buffer_type | dmGraphics::BUFFER_TYPE_COLOR0_BIT | dmGraphics::BUFFER_TYPE_DEPTH_BIT | dmGraphics::BUFFER_TYPE_STENCIL_BIT;
            ASSERT_EQ((dmGraphics::HRenderTarget) 0, dmGraphics::NewRenderTarget(m_Context, flags, params));
            if (buffer_type == dmGraphics::BUFFER_TYPE_DEPTH_BIT || buffer_type == dmGraphics::BUFFER_TYPE_STENCIL_BIT)
                ASSERT_EQ((dmGraphics::HRenderTarget) 0, dmGraphics::NewRenderTarget(m_Context, dmGraphics::BUFFER_TYPE_DEPTH_BIT | dmGraphics::BUFFER_TYPE_STENCIL_BIT, params));
        }
    }
}

TEST_F(dmGraphicsTest, TestGetRTAttachment)
{
    dmGraphics::RenderTargetCreationParams params = InitializeRenderTargetParams(WIDTH, HEIGHT);

    params.m_ColorBufferParams[0].m_Format = dmGraphics::TEXTURE_FORMAT_LUMINANCE;
    params.m_DepthBufferParams.m_Format    = dmGraphics::TEXTURE_FORMAT_DEPTH;
    params.m_StencilBufferParams.m_Format  = dmGraphics::TEXTURE_FORMAT_STENCIL;

    uint32_t flags = dmGraphics::BUFFER_TYPE_COLOR0_BIT | dmGraphics::BUFFER_TYPE_DEPTH_BIT | dmGraphics::BUFFER_TYPE_STENCIL_BIT;
    dmGraphics::HRenderTarget target = dmGraphics::NewRenderTarget(m_Context, flags, params);
    dmGraphics::SetRenderTarget(m_Context, target, dmGraphics::RenderTargetBindingParams());
    dmGraphics::Clear(m_Context, flags, 1, 1, 1, 1, 1.0f, 1);

    dmGraphics::HTexture texture = dmGraphics::GetRenderTargetAttachment(m_Context, target, dmGraphics::ATTACHMENT_DEPTH);
    ASSERT_EQ((dmGraphics::HTexture)0x0, texture);

    texture = dmGraphics::GetRenderTargetAttachment(m_Context, target, dmGraphics::ATTACHMENT_STENCIL);
    ASSERT_EQ((dmGraphics::HTexture)0x0, texture);

    texture = dmGraphics::GetRenderTargetAttachment(m_Context, target, dmGraphics::ATTACHMENT_COLOR);
    ASSERT_NE((dmGraphics::HTexture)0x0, texture);

    char* texture_data = 0x0;
    dmGraphics::HandleResult res = dmGraphics::GetTextureHandle(0x0, (void**)&texture_data);
    ASSERT_EQ(dmGraphics::HANDLE_RESULT_ERROR, res);

    res = dmGraphics::GetTextureHandle(texture, (void**)&texture_data);
    ASSERT_EQ(dmGraphics::HANDLE_RESULT_OK, res);
    ASSERT_NE((char*)0x0, texture_data);

    uint32_t data_size = sizeof(uint32_t) * WIDTH * HEIGHT;
    char* data = new char[data_size];
    memset(data, 1, data_size);
    ASSERT_EQ(0, memcmp(data, texture_data, data_size));
    delete [] data;

    dmGraphics::SetRenderTarget(m_Context, 0x0, dmGraphics::RenderTargetBindingParams());
    dmGraphics::DeleteRenderTarget(m_Context, target);
}

TEST_F(dmGraphicsTest, TestRTDepthStencilTexture)
{
    dmGraphics::RenderTargetCreationParams params = InitializeRenderTargetParams(WIDTH, HEIGHT);
    params.m_DepthBufferParams.m_Format    = dmGraphics::TEXTURE_FORMAT_DEPTH;
    params.m_StencilBufferParams.m_Format  = dmGraphics::TEXTURE_FORMAT_STENCIL;
    params.m_DepthTexture                  = 1;
    params.m_StencilTexture                = 1;

    uint32_t flags = dmGraphics::BUFFER_TYPE_DEPTH_BIT | dmGraphics::BUFFER_TYPE_STENCIL_BIT;
    dmGraphics::HRenderTarget target = dmGraphics::NewRenderTarget(m_Context, flags, params);
    dmGraphics::SetRenderTarget(m_Context, target, dmGraphics::RenderTargetBindingParams());

    float depth_value = 0.5f;
    uint32_t stencil_value = 127;

    dmGraphics::Clear(m_Context, flags, 1, 1, 1, 1, depth_value, stencil_value);

    dmGraphics::HTexture depth_texture = dmGraphics::GetRenderTargetTexture(m_Context, target, dmGraphics::BUFFER_TYPE_DEPTH_BIT);
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_Context, depth_texture));
    {
        float* texture_data = 0x0;
        dmGraphics::HandleResult res = dmGraphics::GetTextureHandle(depth_texture, (void**) &texture_data);
        ASSERT_EQ(dmGraphics::HANDLE_RESULT_OK, res);
        ASSERT_NE((float*)0x0, texture_data);

        for (int i = 0; i < WIDTH * HEIGHT; ++i)
        {
            ASSERT_NEAR(depth_value, texture_data[i], EPSILON);
        }
    }

    dmGraphics::HTexture stencil_texture = dmGraphics::GetRenderTargetTexture(m_Context, target, dmGraphics::BUFFER_TYPE_STENCIL_BIT);
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_Context, stencil_texture));
    {
        uint32_t* texture_data = 0x0;
        dmGraphics::HandleResult res = dmGraphics::GetTextureHandle(stencil_texture, (void**)&texture_data);
        ASSERT_EQ(dmGraphics::HANDLE_RESULT_OK, res);
        ASSERT_NE((uint32_t*)0x0, texture_data);
        for (int i = 0; i < WIDTH * HEIGHT; ++i)
        {
            ASSERT_EQ(stencil_value, texture_data[i]);
        }
    }

    dmGraphics::SetRenderTarget(m_Context, 0x0, dmGraphics::RenderTargetBindingParams());
    dmGraphics::DeleteRenderTarget(m_Context, target);
}

TEST_F(dmGraphicsTest, TestMasks)
{
    dmGraphics::SetColorMask(m_Context, false, false, false, false);
    ASSERT_FALSE(m_NullContext->m_PipelineState.m_WriteColorMask & dmGraphics::DM_GRAPHICS_STATE_WRITE_R);
    ASSERT_FALSE(m_NullContext->m_PipelineState.m_WriteColorMask & dmGraphics::DM_GRAPHICS_STATE_WRITE_G);
    ASSERT_FALSE(m_NullContext->m_PipelineState.m_WriteColorMask & dmGraphics::DM_GRAPHICS_STATE_WRITE_B);
    ASSERT_FALSE(m_NullContext->m_PipelineState.m_WriteColorMask & dmGraphics::DM_GRAPHICS_STATE_WRITE_A);
    dmGraphics::SetColorMask(m_Context, true, true, true, true);
    ASSERT_TRUE(m_NullContext->m_PipelineState.m_WriteColorMask & dmGraphics::DM_GRAPHICS_STATE_WRITE_R);
    ASSERT_TRUE(m_NullContext->m_PipelineState.m_WriteColorMask & dmGraphics::DM_GRAPHICS_STATE_WRITE_G);
    ASSERT_TRUE(m_NullContext->m_PipelineState.m_WriteColorMask & dmGraphics::DM_GRAPHICS_STATE_WRITE_B);
    ASSERT_TRUE(m_NullContext->m_PipelineState.m_WriteColorMask & dmGraphics::DM_GRAPHICS_STATE_WRITE_A);

    dmGraphics::SetDepthMask(m_Context, false);
    ASSERT_FALSE(m_NullContext->m_PipelineState.m_WriteDepth);
    dmGraphics::SetDepthMask(m_Context, true);
    ASSERT_TRUE(m_NullContext->m_PipelineState.m_WriteDepth);

    dmGraphics::SetStencilMask(m_Context, 0xff);
    ASSERT_EQ(0xff, m_NullContext->m_PipelineState.m_StencilWriteMask);
    dmGraphics::SetStencilMask(m_Context, ~0xff);
    ASSERT_EQ(0, m_NullContext->m_PipelineState.m_StencilWriteMask);
    dmGraphics::SetDepthFunc(m_Context, dmGraphics::COMPARE_FUNC_ALWAYS);
    ASSERT_EQ(dmGraphics::COMPARE_FUNC_ALWAYS, (dmGraphics::CompareFunc) m_NullContext->m_PipelineState.m_DepthTestFunc);
    dmGraphics::SetDepthFunc(m_Context, dmGraphics::COMPARE_FUNC_NEVER);
    ASSERT_EQ(dmGraphics::COMPARE_FUNC_NEVER, (dmGraphics::CompareFunc) m_NullContext->m_PipelineState.m_DepthTestFunc);

    dmGraphics::SetStencilFunc(m_Context, dmGraphics::COMPARE_FUNC_ALWAYS, 0xffffffff, 0x0);
    ASSERT_EQ(dmGraphics::COMPARE_FUNC_ALWAYS, (dmGraphics::CompareFunc) m_NullContext->m_PipelineState.m_StencilFrontTestFunc);
    ASSERT_EQ(0xff, m_NullContext->m_PipelineState.m_StencilReference);
    ASSERT_EQ(0x0, m_NullContext->m_PipelineState.m_StencilCompareMask);

    dmGraphics::SetStencilFunc(m_Context, dmGraphics::COMPARE_FUNC_NEVER, 0x0, 0xffffffff);
    ASSERT_EQ(dmGraphics::COMPARE_FUNC_NEVER, (dmGraphics::CompareFunc) m_NullContext->m_PipelineState.m_StencilFrontTestFunc);
    ASSERT_EQ(0x0, m_NullContext->m_PipelineState.m_StencilReference);
    ASSERT_EQ(0xff, m_NullContext->m_PipelineState.m_StencilCompareMask);

    dmGraphics::SetStencilOp(m_Context, dmGraphics::STENCIL_OP_KEEP, dmGraphics::STENCIL_OP_REPLACE, dmGraphics::STENCIL_OP_INVERT);
    ASSERT_EQ(dmGraphics::STENCIL_OP_KEEP,    (dmGraphics::StencilOp) m_NullContext->m_PipelineState.m_StencilFrontOpFail);
    ASSERT_EQ(dmGraphics::STENCIL_OP_REPLACE, (dmGraphics::StencilOp) m_NullContext->m_PipelineState.m_StencilFrontOpDepthFail);
    ASSERT_EQ(dmGraphics::STENCIL_OP_INVERT,  (dmGraphics::StencilOp) m_NullContext->m_PipelineState.m_StencilFrontOpPass);

    dmGraphics::SetStencilOp(m_Context, dmGraphics::STENCIL_OP_INVERT, dmGraphics::STENCIL_OP_KEEP, dmGraphics::STENCIL_OP_REPLACE);
    ASSERT_EQ(dmGraphics::STENCIL_OP_INVERT,  (dmGraphics::StencilOp) m_NullContext->m_PipelineState.m_StencilFrontOpFail);
    ASSERT_EQ(dmGraphics::STENCIL_OP_KEEP,    (dmGraphics::StencilOp) m_NullContext->m_PipelineState.m_StencilFrontOpDepthFail);
    ASSERT_EQ(dmGraphics::STENCIL_OP_REPLACE, (dmGraphics::StencilOp) m_NullContext->m_PipelineState.m_StencilFrontOpPass);
}

TEST_F(dmGraphicsTest, TestCloseCallback)
{
    // Stay open
    m_CloseData.m_ShouldClose = 0;
    // Request close
    m_NullContext->m_RequestWindowClose = 1;
    dmGraphics::Flip(m_Context);
    ASSERT_TRUE(dmGraphics::GetWindowStateParam(m_Context, WINDOW_STATE_OPENED) ? true : false);
    // Accept close
    m_CloseData.m_ShouldClose = 1;
    dmGraphics::Flip(m_Context);
    ASSERT_FALSE(dmGraphics::GetWindowStateParam(m_Context, WINDOW_STATE_OPENED));
}

TEST_F(dmGraphicsTest, TestTextureSupport)
{
    ASSERT_TRUE(dmGraphics::IsTextureFormatSupported(m_Context, dmGraphics::TEXTURE_FORMAT_LUMINANCE));
    ASSERT_TRUE(dmGraphics::IsTextureFormatSupported(m_Context, dmGraphics::TEXTURE_FORMAT_RGBA16F));
    ASSERT_TRUE(dmGraphics::IsTextureFormatSupported(m_Context, dmGraphics::TEXTURE_FORMAT_RGBA32F));
    ASSERT_FALSE(dmGraphics::IsTextureFormatSupported(m_Context, dmGraphics::TEXTURE_FORMAT_RGBA_BC7));
}

// Removing row and layer padding must also preserve the channel order and flip each slice independently.
TEST(Graphics, ReadbackPaddedSlices)
{
    using namespace dmGraphics;
    PixelReadback read = {};
    read.m_Params.m_Width = 1;
    read.m_Params.m_Height = 2;
    read.m_SliceCount = 2;
    read.m_RowSize = 4;
    read.m_Format = TEXTURE_FORMAT_BGRA8U;
    read.m_FlipRows = true;
    const PixelReadbackLayout layout = GetReadbackLayout(read, TEXTURE_FORMAT_RGBA, 8, 32);
    ASSERT_EQ(8u, layout.m_RowPitch);
    ASSERT_EQ(32u, layout.m_SlicePitch);
    ASSERT_EQ(64u, layout.m_BufferSize);

    uint8_t input[64];
    memset(input, 0xee, sizeof(input));
    const uint8_t rows[][4] = { { 1, 2, 3, 4 }, { 5, 6, 7, 8 }, { 9, 10, 11, 12 }, { 13, 14, 15, 16 } };
    for (uint32_t i = 0; i < 4; ++i)
    {
        memcpy(input + (i / 2) * 32 + (i % 2) * 8, rows[i], 4);
    }
    const uint8_t expected[] = { 7, 6, 5, 8, 3, 2, 1, 4, 15, 14, 13, 16, 11, 10, 9, 12 };
    uint8_t result[sizeof(expected)] = {};
    CopyReadback(read, layout, input, result);
    ASSERT_EQ(0, memcmp(expected, result, sizeof(expected)));
}

// RGB stored as RGBA must drop the extra component from every pixel and skip row padding.
TEST(Graphics, ReadbackExpandedRGB)
{
    using namespace dmGraphics;
    PixelReadback read = {};
    read.m_Params.m_Width = 2;
    read.m_Params.m_Height = 2;
    read.m_SliceCount = 1;
    read.m_RowSize = 6;
    read.m_Format = TEXTURE_FORMAT_RGB;
    const PixelReadbackLayout layout = GetReadbackLayout(read, TEXTURE_FORMAT_RGBA, 16, 1);
    const uint8_t input[32] = { 1, 2, 3, 99, 4, 5, 6, 99, 0, 0, 0, 0, 0, 0, 0, 0, 7, 8, 9, 99, 10, 11, 12, 99 };
    const uint8_t expected[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    uint8_t result[sizeof(expected)] = {};
    CopyReadback(read, layout, input, result);
    ASSERT_EQ(0, memcmp(expected, result, sizeof(expected)));
}

// GLES can return packed color attachments as normalized RGBA8. Preserve each bit field.
TEST(Graphics, ReadbackPackedColor)
{
    using namespace dmGraphics;
    PixelReadback read = {};
    read.m_Params.m_Width = 2;
    read.m_Params.m_Height = read.m_SliceCount = 1;
    read.m_RowSize = 4;
    const PixelReadbackLayout layout = GetReadbackLayout(read, TEXTURE_FORMAT_RGBA, 1, 1);
    const uint8_t input[] = { 255, 0, 0, 255, 0, 255, 255, 0 };
    uint16_t result[2] = {};
    read.m_Format = TEXTURE_FORMAT_RGB_16BPP;
    CopyReadback(read, layout, input, result);
    ASSERT_EQ(0xf800, result[0]);
    ASSERT_EQ(0x07ff, result[1]);
    read.m_Format = TEXTURE_FORMAT_RGBA_16BPP;
    CopyReadback(read, layout, input, result);
    ASSERT_EQ(0xf00f, result[0]);
    ASSERT_EQ(0x0ff0, result[1]);
}

// An RGBA32F fallback must narrow each channel to half before dropping the extra channels.
TEST(Graphics, ReadbackExpandedHalfFloat)
{
    using namespace dmGraphics;
    PixelReadback read = {};
    read.m_Params.m_Width = 2;
    read.m_Params.m_Height = read.m_SliceCount = 1;
    read.m_RowSize = 8;
    read.m_Format = TEXTURE_FORMAT_RG16F;
    const float input[] = { -2, 0.5f, 0, 1, 4, 1, 0, 1 };
    const uint16_t expected[] = { 0xc000, 0x3800, 0x4400, 0x3c00 };
    uint8_t result[10] = {};
    CopyReadback(read, GetReadbackLayout(read, TEXTURE_FORMAT_RGBA32F, 1, 1), input, result + 1);
    ASSERT_EQ(0, memcmp(expected, result + 1, sizeof(expected)));
    ASSERT_EQ(0, result[0]);
    ASSERT_EQ(0, result[9]);
}

// In-place GL conversion must swizzle the odd middle row exactly once and leave the guard bytes untouched.
TEST(Graphics, ReadbackInPlace)
{
    uint8_t pixels[] = {
        0xa5,
        0x11, 0x22, 0x33, 0x44,
        0x00, 0x55, 0xff, 0x00,
        0xee, 0x66, 0x77, 0xff,
        0x5a,
    };
    const uint8_t expected[] = {
        0xa5,
        0x33, 0x22, 0x11, 0x44,
        0xff, 0x55, 0x00, 0x00,
        0x77, 0x66, 0xee, 0xff,
        0x5a,
    };

    using namespace dmGraphics;
    PixelReadback read = {};
    read.m_Params.m_Width = 1;
    read.m_Params.m_Height = 3;
    read.m_SliceCount = 1;
    read.m_RowSize = 4;
    read.m_Format = TEXTURE_FORMAT_BGRA8U;
    const PixelReadbackLayout layout = GetReadbackLayout(read, TEXTURE_FORMAT_RGBA, 1, 1);
    uint8_t flipped[sizeof(pixels)];
    memcpy(flipped, pixels, sizeof(pixels));
    CopyReadback(read, layout, pixels + 1, pixels + 1);
    ASSERT_EQ(0, memcmp(expected, pixels, sizeof(expected)));

    read.m_FlipRows = true;
    CopyReadback(read, layout, flipped + 1, flipped + 1);
    ASSERT_EQ(0xa5, flipped[0]);
    ASSERT_EQ(0x5a, flipped[sizeof(flipped) - 1]);
    for (uint32_t row = 0; row < 3; ++row)
    {
        ASSERT_EQ(0, memcmp(expected + 1 + 4 * (2 - row), flipped + 1 + 4 * row, 4));
    }
}

TEST_F(dmGraphicsTest, TestTextureFormatBPP)
{
    ASSERT_EQ(64u, dmGraphics::GetTextureFormatBitsPerPixel(dmGraphics::TEXTURE_FORMAT_RGBA16F));
    ASSERT_EQ(128u, dmGraphics::GetTextureFormatBitsPerPixel(dmGraphics::TEXTURE_FORMAT_RGBA32F));

    for(uint32_t i = 0; i < dmGraphics::TEXTURE_FORMAT_COUNT; ++i)
    {
        dmGraphics::TextureFormat format = (dmGraphics::TextureFormat) i;
        // Compressed formats have no meaningful bpp, calling it on them asserts
        if (dmGraphics::IsTextureFormatCompressed(format))
        {
            continue;
        }
        ASSERT_NE(0, dmGraphics::GetTextureFormatBitsPerPixel(format));
    }
}

// Compressed texture uploads need block dimensions and byte sizes to translate
// logical texture dimensions into physical storage/copy extents.
TEST_F(dmGraphicsTest, TestTextureFormatCompressedBlockSize)
{
    dmGraphics::TextureFormatCompressedBlockSize block_size;

    ASSERT_TRUE(dmGraphics::GetTextureFormatCompressedBlockSize(dmGraphics::TEXTURE_FORMAT_RGBA_ASTC_6X6, &block_size));
    ASSERT_EQ(6u, block_size.m_Width);
    ASSERT_EQ(6u, block_size.m_Height);
    ASSERT_EQ(16u, block_size.m_ByteSize);

    const uint32_t block_columns = (4096 + block_size.m_Width - 1) / block_size.m_Width;
    const uint32_t block_rows    = (4096 + block_size.m_Height - 1) / block_size.m_Height;
    ASSERT_EQ(683u, block_columns);
    ASSERT_EQ(683u, block_rows);
    ASSERT_EQ(4098u, block_columns * block_size.m_Width);
    ASSERT_EQ(4098u, block_rows * block_size.m_Height);
    ASSERT_EQ(10928u, block_columns * block_size.m_ByteSize);

    ASSERT_TRUE(dmGraphics::GetTextureFormatCompressedBlockSize(dmGraphics::TEXTURE_FORMAT_RGBA_ETC2, &block_size));
    ASSERT_EQ(4u, block_size.m_Width);
    ASSERT_EQ(4u, block_size.m_Height);
    ASSERT_EQ(16u, block_size.m_ByteSize);

    ASSERT_FALSE(dmGraphics::GetTextureFormatCompressedBlockSize(dmGraphics::TEXTURE_FORMAT_RGBA, &block_size));
}

TEST_F(dmGraphicsTest, TestEstimateTextureResourceDataSize)
{
    dmGraphics::Texture tex = {};
    tex.m_Type              = dmGraphics::TEXTURE_TYPE_2D;

    // Without a supplied mip 0 size every level is computed from its own dimensions. Compressed
    // mips floor at one whole block, so the small end of the chain doesn't decay towards zero.
    tex.m_Format       = dmGraphics::TEXTURE_FORMAT_RGB_BC1;
    tex.m_Width        = 4;
    tex.m_Height       = 4;
    tex.m_MipMapCount  = 3;
    ASSERT_EQ(24u, dmGraphics::EstimateTextureResourceDataSize(&tex, tex.m_Format, 0, false));

    // 16x16 BC1 is 4x4 blocks, then 2x2, then 1x1, then two more levels of a single block
    tex.m_Width       = 16;
    tex.m_Height      = 16;
    tex.m_MipMapCount = 5;
    ASSERT_EQ(128u + 32u + 8u + 8u + 8u, dmGraphics::EstimateTextureResourceDataSize(&tex, tex.m_Format, 0, false));

    // Uncompressed formats keep quartering naturally, since their mips do shrink by 4x
    tex.m_Format      = dmGraphics::TEXTURE_FORMAT_RGBA;
    tex.m_Width       = 16;
    tex.m_Height      = 16;
    tex.m_MipMapCount = 3;
    ASSERT_EQ(1024u + 256u + 64u, dmGraphics::EstimateTextureResourceDataSize(&tex, tex.m_Format, 0, false));

    // A supplied mip 0 size is authoritative for level 0 and scaled for the rest
    ASSERT_EQ(2048u + 512u + 128u, dmGraphics::EstimateTextureResourceDataSize(&tex, tex.m_Format, 2048, false));

    // Cube maps count all six faces
    tex.m_Type        = dmGraphics::TEXTURE_TYPE_CUBE_MAP;
    tex.m_MipMapCount = 1;
    ASSERT_EQ(1024u * 6, dmGraphics::EstimateTextureResourceDataSize(&tex, tex.m_Format, 0, false));
}

TEST_F(dmGraphicsTest, TestTextureFormatDataSize)
{
    // 1580x860 BC4 is 395x215 blocks of 8 bytes
    ASSERT_EQ(679400u, dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_R_BC4, 1580, 860));
    ASSERT_EQ(679400u, dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RGB_BC1, 1580, 860));

    // One block's worth of each block compressed format
    ASSERT_EQ(8u,  dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RGB_ETC1, 4, 4));
    ASSERT_EQ(8u,  dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_R_ETC2, 4, 4));   // EAC R11
    ASSERT_EQ(16u, dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RG_ETC2, 4, 4));  // EAC RG11
    ASSERT_EQ(16u, dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RGBA_ETC2, 4, 4));
    ASSERT_EQ(8u,  dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_R_BC4, 4, 4));
    ASSERT_EQ(16u, dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RGBA_BC3, 4, 4));
    ASSERT_EQ(16u, dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RG_BC5, 4, 4));
    ASSERT_EQ(16u, dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RGBA_BC7, 4, 4));

    // Partial blocks pad to a whole block: 5x5 BC4 is 2x2 blocks
    ASSERT_EQ(32u, dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_R_BC4, 5, 5));

    // 4096x4096 is 683x683 6x6 blocks
    ASSERT_EQ(7463824u, dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RGBA_ASTC_6X6, 4096, 4096));
    ASSERT_EQ(16u, dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RGBA_ASTC_4X4, 4, 4));

    // PVRTC rounds up to a multiple of 4 and clamps to a hardware minimum (8x8 for 4bpp, 16x8 for 2bpp)
    ASSERT_EQ(128u, dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1, 16, 16));
    ASSERT_EQ(128u, dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RGB_PVRTC_4BPPV1, 16, 16));
    ASSERT_EQ(512u, dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1, 32, 32));
    ASSERT_EQ(64u,  dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1, 16, 16));
    // Tiny textures pad up to that minimum
    ASSERT_EQ(32u,  dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1, 4, 4));
    ASSERT_EQ(32u,  dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RGB_PVRTC_2BPPV1, 8, 8));

    // Uncompressed formats go through the bits-per-pixel path
    ASSERT_EQ(256u,  dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_LUMINANCE, 16, 16));
    ASSERT_EQ(768u,  dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RGB, 16, 16));
    ASSERT_EQ(1024u, dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RGBA, 16, 16));

    // 8192x8192 at 128 bpp is 2^33 bits, which wraps a uint32 unless accumulated in 64
    ASSERT_EQ(1073741824u, dmGraphics::GetTextureFormatDataSize(dmGraphics::TEXTURE_FORMAT_RGBA32F, 8192, 8192));
}

TEST_F(dmGraphicsTest, TestIsTextureFormatCompressed)
{
    ASSERT_TRUE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_RGB_PVRTC_2BPPV1));
    ASSERT_TRUE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_RGB_PVRTC_4BPPV1));
    ASSERT_TRUE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1));
    ASSERT_TRUE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1));
    ASSERT_TRUE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_RGB_ETC1));
    ASSERT_TRUE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_R_ETC2));
    ASSERT_TRUE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_RG_ETC2));
    ASSERT_TRUE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_RGBA_ETC2));
    ASSERT_TRUE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_RGB_BC1));
    ASSERT_TRUE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_RGBA_BC3));
    ASSERT_TRUE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_R_BC4));
    ASSERT_TRUE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_RG_BC5));
    ASSERT_TRUE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_RGBA_BC7));
    ASSERT_TRUE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_RGBA_ASTC_4X4));
    ASSERT_TRUE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_RGBA_ASTC_12X12));

    ASSERT_FALSE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_LUMINANCE));
    ASSERT_FALSE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_RGB));
    ASSERT_FALSE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_RGBA));
    ASSERT_FALSE(dmGraphics::IsTextureFormatCompressed(dmGraphics::TEXTURE_FORMAT_RGBA_16BPP));
}

// BC (S3TC/RGTC/BPTC) formats can't be uploaded to array/3D targets on all backends (WebGL2 forbids
// it), so IsTextureFormatSupportedForType gates them behind CONTEXT_FEATURE_BC_ARRAY_TEXTURES while
// still allowing them on plain 2D. This is what makes a WebGL paged atlas fall back from BC4 to ETC2.
TEST_F(dmGraphicsTest, TestBCArrayTextureSupportedForType)
{
    dmGraphics::GraphicsContext* ctx = &m_NullContext->m_BaseContext;

    // Make BC4/BC7 "supported" on the (otherwise BC-less) null context so we isolate the array guard.
    dmGraphics::SetContextTextureFormatSupported(ctx, dmGraphics::TEXTURE_FORMAT_R_BC4);
    dmGraphics::SetContextTextureFormatSupported(ctx, dmGraphics::TEXTURE_FORMAT_RGBA_BC7);

    // The null context does not advertise CONTEXT_FEATURE_BC_ARRAY_TEXTURES, so BC is 2D-only here.
    ASSERT_TRUE (dmGraphics::IsTextureFormatSupportedForType(m_Context, dmGraphics::TEXTURE_TYPE_2D,       dmGraphics::TEXTURE_FORMAT_R_BC4));
    ASSERT_TRUE (dmGraphics::IsTextureFormatSupportedForType(m_Context, dmGraphics::TEXTURE_TYPE_2D,       dmGraphics::TEXTURE_FORMAT_RGBA_BC7));
    ASSERT_FALSE(dmGraphics::IsTextureFormatSupportedForType(m_Context, dmGraphics::TEXTURE_TYPE_2D_ARRAY, dmGraphics::TEXTURE_FORMAT_R_BC4));
    ASSERT_FALSE(dmGraphics::IsTextureFormatSupportedForType(m_Context, dmGraphics::TEXTURE_TYPE_2D_ARRAY, dmGraphics::TEXTURE_FORMAT_RGBA_BC7));
    ASSERT_FALSE(dmGraphics::IsTextureFormatSupportedForType(m_Context, dmGraphics::TEXTURE_TYPE_3D,       dmGraphics::TEXTURE_FORMAT_R_BC4));

    // A non-BC uncompressed format is never gated by the array/3D guard.
    ASSERT_TRUE (dmGraphics::IsTextureFormatSupportedForType(m_Context, dmGraphics::TEXTURE_TYPE_2D_ARRAY, dmGraphics::TEXTURE_FORMAT_RGBA));

    // Once the backend advertises BC array support, BC is allowed on array/3D targets too.
    dmGraphics::SetContextFeatureSupported(ctx, dmGraphics::CONTEXT_FEATURE_BC_ARRAY_TEXTURES);
    ASSERT_TRUE(dmGraphics::IsTextureFormatSupportedForType(m_Context, dmGraphics::TEXTURE_TYPE_2D_ARRAY, dmGraphics::TEXTURE_FORMAT_R_BC4));
    ASSERT_TRUE(dmGraphics::IsTextureFormatSupportedForType(m_Context, dmGraphics::TEXTURE_TYPE_3D,       dmGraphics::TEXTURE_FORMAT_R_BC4));
}

TEST_F(dmGraphicsTest, TestGetTextureParams)
{
    const uint32_t texture_width  = 16;
    const uint32_t texture_height = 16;

    // Texture 2D
    {
        dmGraphics::TextureCreationParams creation_params;
        dmGraphics::TextureParams params;

        creation_params.m_Width          = texture_width;
        creation_params.m_Height         = texture_height;
        creation_params.m_OriginalWidth  = texture_width;
        creation_params.m_OriginalHeight = texture_height;

        // Note: the m_MipMapCount value is ignored on null and opengl, it's only updated in SetTexture
        // creation_params.m_MipMapCount = 255;

        dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, creation_params);

        // JG: I don't think we deal with mipmap data correctly in graphics_null,
        //     we only allocate data for _this_ SetTexture call and not reallocate the buffer
        //     depending on the actual data size..
        params.m_MipMap = 127;
        dmGraphics::SetTexture(m_Context, texture, params);

        ASSERT_EQ(1,                                         dmGraphics::GetTextureDepth(m_Context, texture));
        ASSERT_EQ(dmGraphics::TEXTURE_TYPE_2D,               dmGraphics::GetTextureType(m_Context, texture));
        ASSERT_EQ(dmGraphics::GetMipmapCount(texture_width), dmGraphics::GetTextureMipmapCount(m_Context, texture));

        dmGraphics::DeleteTexture(m_Context, texture);
    }
    // Texture cube
    {
        dmGraphics::TextureCreationParams creation_params;
        dmGraphics::TextureParams params;

        creation_params.m_Type           = dmGraphics::TEXTURE_TYPE_CUBE_MAP;
        creation_params.m_Width          = texture_width;
        creation_params.m_Height         = texture_height;
        creation_params.m_OriginalWidth  = texture_width;
        creation_params.m_OriginalHeight = texture_height;

        dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, creation_params);

        // JG: We don't really do bounds check for the depth either in graphics_null
        params.m_MipMap = 127;
        params.m_Depth  = 6;
        dmGraphics::SetTexture(m_Context, texture, params);

        ASSERT_EQ(params.m_Depth,                            dmGraphics::GetTextureDepth(m_Context, texture));
        ASSERT_EQ(dmGraphics::TEXTURE_TYPE_CUBE_MAP,         dmGraphics::GetTextureType(m_Context, texture));
        ASSERT_EQ(dmGraphics::GetMipmapCount(texture_width), dmGraphics::GetTextureMipmapCount(m_Context, texture));

        dmGraphics::DeleteTexture(m_Context, texture);
    }

    // Texture 2D array
    {
        dmGraphics::TextureCreationParams creation_params;
        dmGraphics::TextureParams params;

        creation_params.m_Type           = dmGraphics::TEXTURE_TYPE_2D_ARRAY;
        creation_params.m_Width          = texture_width;
        creation_params.m_Height         = texture_height;
        creation_params.m_OriginalWidth  = texture_width;
        creation_params.m_OriginalHeight = texture_height;

        dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, creation_params);

        // JG: We don't really do bounds check for the depth either in graphics_null
        params.m_MipMap = 127;
        params.m_Depth  = 1337;
        dmGraphics::SetTexture(m_Context, texture, params);

        ASSERT_EQ(params.m_Depth,                            dmGraphics::GetTextureDepth(m_Context, texture));
        ASSERT_EQ(dmGraphics::TEXTURE_TYPE_2D_ARRAY,         dmGraphics::GetTextureType(m_Context, texture));
        ASSERT_EQ(dmGraphics::GetMipmapCount(texture_width), dmGraphics::GetTextureMipmapCount(m_Context, texture));

        dmGraphics::DeleteTexture(m_Context, texture);
    }
}

TEST_F(dmGraphicsTest, TestGraphicsHandles)
{
    const uint32_t texture_width  = 16;
    const uint32_t texture_height = 16;

    ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, 0));
    ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, 0xFFFF));

    // Test textures
    {
        dmGraphics::TextureCreationParams creation_params;
        dmGraphics::TextureParams params;

        creation_params.m_Width          = texture_width;
        creation_params.m_Height         = texture_height;
        creation_params.m_OriginalWidth  = texture_width;
        creation_params.m_OriginalHeight = texture_height;

        dmGraphics::HTexture texture = dmGraphics::NewTexture(m_Context, creation_params);
        ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_Context, texture));
        dmGraphics::DeleteTexture(m_Context, texture);

        ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, texture));

        dmGraphics::HTexture texture_2 = dmGraphics::NewTexture(m_Context, creation_params);
        ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_Context, texture_2));
        ASSERT_NE(texture, texture_2);
        dmGraphics::DeleteTexture(m_Context, texture_2);
    }

    // Test render targets
    {
        dmGraphics::RenderTargetCreationParams params = InitializeRenderTargetParams(texture_width, texture_height);

        params.m_ColorBufferParams[0].m_Format = dmGraphics::TEXTURE_FORMAT_LUMINANCE;
        params.m_DepthBufferParams.m_Format    = dmGraphics::TEXTURE_FORMAT_DEPTH;
        params.m_StencilBufferParams.m_Format  = dmGraphics::TEXTURE_FORMAT_STENCIL;

        uint32_t flags = dmGraphics::BUFFER_TYPE_COLOR0_BIT |
                         dmGraphics::BUFFER_TYPE_COLOR1_BIT |
                         dmGraphics::BUFFER_TYPE_DEPTH_BIT  |
                         dmGraphics::BUFFER_TYPE_STENCIL_BIT;

        dmGraphics::HRenderTarget target = dmGraphics::NewRenderTarget(m_Context, flags, params);

        ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_Context, target));

        dmGraphics::HTexture color0 = dmGraphics::GetRenderTargetTexture(m_Context, target, dmGraphics::BUFFER_TYPE_COLOR0_BIT);
        ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_Context, color0));

        dmGraphics::TextureCreationParams resolve_params;
        resolve_params.m_Width  = texture_width;
        resolve_params.m_Height = texture_height;
        dmGraphics::HTexture color0_resolve = dmGraphics::NewTexture(m_Context, resolve_params);
        dmGraphics::NullRenderTarget* rt = dmGraphics::GetAssetFromContainer<dmGraphics::NullRenderTarget>(m_NullContext->m_BaseContext.m_AssetHandleContainer, target);
        rt->m_Base.m_TextureColorResolve[0] = color0_resolve;
        ASSERT_EQ(color0_resolve, dmGraphics::GetRenderTargetTexture(m_Context, target, dmGraphics::BUFFER_TYPE_COLOR0_BIT));
        rt->m_Base.m_TextureColorResolve[0] = 0;

        dmGraphics::HTexture color1 = dmGraphics::GetRenderTargetTexture(m_Context, target, dmGraphics::BUFFER_TYPE_COLOR1_BIT);
        ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_Context, color1));

        dmGraphics::HTexture color2_not_exist = dmGraphics::GetRenderTargetTexture(m_Context, target, dmGraphics::BUFFER_TYPE_COLOR2_BIT);
        ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, color2_not_exist));

        dmGraphics::DeleteRenderTarget(m_Context, target);
        dmGraphics::DeleteTexture(m_Context, color0_resolve);
        ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, target));
        ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, color0));
        ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_Context, color1));
    }
}

TEST_F(dmGraphicsTest, TestGraphicsNativeSymbols)
{
    dmGraphics::GetNativeiOSUIWindow();
    dmGraphics::GetNativeiOSUIView();
    dmGraphics::GetNativeiOSEAGLContext();
    dmGraphics::GetNativeOSXNSWindow();
    dmGraphics::GetNativeOSXNSView();
    dmGraphics::GetNativeOSXNSOpenGLContext();
    dmGraphics::GetNativeWindowsHWND();
    dmGraphics::GetNativeWindowsHGLRC();
    dmGraphics::GetNativeAndroidEGLContext();
    dmGraphics::GetNativeAndroidEGLSurface();
    dmGraphics::GetNativeAndroidJavaVM();
    dmGraphics::GetNativeAndroidActivity();
    dmGraphics::GetNativeAndroidApp();
    dmGraphics::GetNativeX11Window();
    dmGraphics::GetNativeX11GLXContext();
}

extern "C" void dmExportedSymbols();

int main(int argc, char **argv)
{
    dmExportedSymbols();
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
