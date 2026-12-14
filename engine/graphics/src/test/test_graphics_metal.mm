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

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

#include <QuartzCore/QuartzCore.h>
#include <platform/window.hpp>

#include "metal/graphics_metal_private.h"
#include "graphics_adapter.h"

extern "C" void GraphicsAdapterMetal();

class MetalArgumentBufferTest : public jc_test_base_class
{
public:
    NS::AutoreleasePool*                m_AutoreleasePool;
    MTL::Device*                        m_Device;
    MTL::ArgumentEncoder*               m_Encoder;
    dmGraphics::MetalArgumentBufferPool m_Pool;

    void SetUp() override
    {
        m_AutoreleasePool = NS::AutoreleasePool::alloc()->init();
        m_Device = MTL::CreateSystemDefaultDevice();
        ASSERT_NE((MTL::Device*)0, m_Device);

        MTL::ArgumentDescriptor* argument = MTL::ArgumentDescriptor::argumentDescriptor();
        argument->setDataType(MTL::DataTypePointer);
        argument->setIndex(0);
        m_Encoder = m_Device->newArgumentEncoder(NS::Array::array(argument));
        ASSERT_NE((MTL::ArgumentEncoder*)0, m_Encoder);

        // Preallocate two buffers so the pool can be tested without a graphics context.
        m_Pool.m_ScratchBufferIndex = 0;
        m_Pool.m_SizePerBuffer = 512;
        m_Pool.m_ScratchBufferPool.SetCapacity(2);
        for (uint32_t i = 0; i < 2; ++i)
        {
            dmGraphics::MetalConstantScratchBuffer buffer = {};
            buffer.m_DeviceBuffer.m_Base.m_Size = m_Pool.m_SizePerBuffer;
            buffer.m_DeviceBuffer.m_Buffer = m_Device->newBuffer(m_Pool.m_SizePerBuffer, MTL::ResourceStorageModeShared);
            m_Pool.m_ScratchBufferPool.Push(buffer);
        }
    }

    void TearDown() override
    {
        m_Encoder->release();
        for (uint32_t i = 0; i < m_Pool.m_ScratchBufferPool.Size(); ++i)
        {
            m_Pool.m_ScratchBufferPool[i].m_DeviceBuffer.m_Buffer->release();
        }
        m_Device->release();
        m_AutoreleasePool->release();
    }
};

TEST_F(MetalArgumentBufferTest, ConsecutiveBindingsAreAligned)
{
    dmGraphics::MetalArgumentBinding first = m_Pool.Bind(0, m_Encoder);
    dmGraphics::MetalArgumentBinding second = m_Pool.Bind(0, m_Encoder);

    ASSERT_EQ(0u, first.m_Offset);
    ASSERT_EQ(first.m_Buffer, second.m_Buffer);
    ASSERT_GE(second.m_Offset, first.m_Offset + m_Encoder->encodedLength());
    ASSERT_EQ(0u, second.m_Offset % m_Encoder->alignment());
    ASSERT_EQ(0u, second.m_Offset % dmGraphics::UNIFORM_BUFFER_ALIGNMENT);
    ASSERT_LE(second.m_Offset + m_Encoder->encodedLength(), m_Pool.m_SizePerBuffer);
}

TEST_F(MetalArgumentBufferTest, AllocationAlignsCursor)
{
    m_Pool.Get()->Advance(8);
    dmGraphics::MetalConstantScratchBuffer* buffer = m_Pool.Allocate(0, 8, 256);

    ASSERT_EQ(0u, m_Pool.m_ScratchBufferIndex);
    ASSERT_EQ(256u, buffer->m_MappedDataCursor);
}

TEST_F(MetalArgumentBufferTest, PaddingRolloverAndRewind)
{
    dmGraphics::MetalConstantScratchBuffer* first = m_Pool.Get();
    first->Advance(m_Pool.m_SizePerBuffer - 8);
    dmGraphics::MetalConstantScratchBuffer* second = m_Pool.Allocate(0, 8, 256);

    ASSERT_EQ(1u, m_Pool.m_ScratchBufferIndex);
    ASSERT_EQ(0u, second->m_MappedDataCursor);
    ASSERT_EQ(m_Pool.m_SizePerBuffer - 8, first->m_MappedDataCursor);

    dmGraphics::MetalArgumentBinding binding = m_Pool.Bind(0, m_Encoder);
    ASSERT_EQ(second->m_DeviceBuffer.m_Buffer, binding.m_Buffer);
    ASSERT_EQ(0u, binding.m_Offset);

    m_Pool.Rewind();
    binding = m_Pool.Bind(0, m_Encoder);
    ASSERT_EQ(0u, m_Pool.m_ScratchBufferIndex);
    ASSERT_EQ(first->m_DeviceBuffer.m_Buffer, binding.m_Buffer);
    ASSERT_EQ(0u, binding.m_Offset);
    ASSERT_EQ(0u, second->m_MappedDataCursor);
}

TEST_F(MetalArgumentBufferTest, OversizedAllocationsGrowUnusedBuffers)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams window_params;
    WindowCreateParamsInitialize(&window_params);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, window_params));

    dmGraphics::ContextParams context_params;
    context_params.m_Window = window;
    dmGraphics::MetalContext context(context_params);
    context.m_Device = m_Device;
    dmGraphics::MetalResourcesToDestroyList deferred_resources;

    MTL::Buffer* first_buffer = m_Pool.Get()->m_DeviceBuffer.m_Buffer;
    m_Pool.Get()->Advance(256);
    const uint32_t size = m_Pool.m_SizePerBuffer * 3;
    dmGraphics::MetalConstantScratchBuffer* buffer = m_Pool.Allocate(&context, size, 256);

    ASSERT_EQ(1u, m_Pool.m_ScratchBufferIndex);
    ASSERT_EQ(0u, buffer->m_MappedDataCursor);
    ASSERT_GE(buffer->m_DeviceBuffer.m_Buffer->length(), size);
    ASSERT_TRUE(buffer->CanAllocate(size));
    MTL::Buffer* grown_buffer = buffer->m_DeviceBuffer.m_Buffer;
    buffer->Advance(size);

    buffer = m_Pool.Allocate(&context, size * 2, 256);
    ASSERT_EQ(2u, m_Pool.m_ScratchBufferIndex);
    ASSERT_EQ(0u, buffer->m_MappedDataCursor);
    ASSERT_GE(buffer->m_DeviceBuffer.m_Buffer->length(), size * 2);
    ASSERT_TRUE(buffer->CanAllocate(size * 2));
    ASSERT_EQ(first_buffer, m_Pool.m_ScratchBufferPool[0].m_DeviceBuffer.m_Buffer);
    ASSERT_EQ(256u, m_Pool.m_ScratchBufferPool[0].m_MappedDataCursor);
    ASSERT_EQ(grown_buffer, m_Pool.m_ScratchBufferPool[1].m_DeviceBuffer.m_Buffer);
    ASSERT_EQ(size, m_Pool.m_ScratchBufferPool[1].m_MappedDataCursor);

    m_Pool.Rewind();
    buffer = m_Pool.Allocate(&context, size, 256);
    ASSERT_EQ(grown_buffer, buffer->m_DeviceBuffer.m_Buffer);
    ASSERT_EQ(0u, buffer->m_MappedDataCursor);
    context.m_ResourceRetirementQueue->TakePending(deferred_resources);
    ASSERT_EQ(2u, deferred_resources.Size());

    for (uint32_t i = 0; i < deferred_resources.Size(); ++i)
    {
        deferred_resources[i].m_DeviceBuffer->release();
    }
    delete context.m_ResourceRetirementQueue;
    dmPlatform::CloseWindow(window);
    dmPlatform::DeleteWindow(window);
}

// Truncating an offscreen ID to 16 bits would make target 65536 look like the backbuffer.
TEST(MetalRenderTarget, PreservesFullId)
{
    const uint32_t id = UINT16_MAX + 1u;
    dmGraphics::MetalRenderTarget target(id);
    ASSERT_EQ(id, target.m_Id);
}

class MetalRenderTargetTest : public jc_test_base_class
{
    public:
    NS::AutoreleasePool*      m_AutoreleasePool;
    HWindow                   m_Window;
    dmGraphics::MetalContext* m_Context;

    void SetUp() override
    {
        m_AutoreleasePool = NS::AutoreleasePool::alloc()->init();
        ASSERT_EQ(dmGraphics::RESULT_OK, dmGraphics::InstallAdapter(dmGraphics::ADAPTER_FAMILY_METAL));
        ASSERT_EQ(dmGraphics::ADAPTER_FAMILY_METAL, dmGraphics::GetInstalledAdapterFamily());
        m_Window = dmPlatform::NewWindow();
        WindowCreateParams window_params;
        WindowCreateParamsInitialize(&window_params);
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, window_params));
        dmGraphics::ContextParams context_params;
        context_params.m_Window = m_Window;
        m_Context = new dmGraphics::MetalContext(context_params);
        m_Context->m_Device = MTL::CreateSystemDefaultDevice();
        ASSERT_NE((MTL::Device*)0, m_Context->m_Device);
        m_Context->m_BaseContext.m_AssetHandleContainerMutex = dmMutex::New();
    }

    void TearDown() override
    {
        dmGraphics::MetalResourcesToDestroyList resources;
        m_Context->m_ResourceRetirementQueue->TakePending(resources);
        for (uint32_t i = 0; i < resources.Size(); ++i)
        {
            resources[i].m_Texture->release();
        }
        delete m_Context->m_ResourceRetirementQueue;
        dmMutex::Delete(m_Context->m_BaseContext.m_AssetHandleContainerMutex);
        m_Context->m_Device->release();
        delete m_Context;
        dmPlatform::CloseWindow(m_Window);
        dmPlatform::DeleteWindow(m_Window);
        m_AutoreleasePool->release();
    }
};

// Sparse attachments must retain their own load/store operations and clear values after packing.
TEST_F(MetalRenderTargetTest, SparseAttachmentOperations)
{
    using namespace dmGraphics;
    for (uint32_t mask = 1; mask < (1u << MAX_BUFFER_COLOR_ATTACHMENTS); ++mask)
    {
        RenderTargetCreationParams params;
        params.m_SampleCount = 1;
        uint32_t buffer_flags = 0;
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (!(mask & (1u << i)))
            {
                continue;
            }
            buffer_flags |= GetBufferTypeFromIndex(i);
            params.m_ColorBufferCreationParams[i].m_Width = 4;
            params.m_ColorBufferCreationParams[i].m_Height = 4;
            params.m_ColorBufferParams[i].m_Width = 4;
            params.m_ColorBufferParams[i].m_Height = 4;
            params.m_ColorBufferParams[i].m_Format = TEXTURE_FORMAT_RGBA;
            params.m_ColorBufferLoadOps[i] = i % 2 ? ATTACHMENT_OP_CLEAR : ATTACHMENT_OP_LOAD;
            params.m_ColorBufferStoreOps[i] = ATTACHMENT_OP_STORE;
            params.m_ColorBufferClearValue[i][i] = 1.0f;
        }
        HContext context = (HContext)m_Context;
        HRenderTarget handle = NewRenderTarget(context, buffer_flags, params);
        ASSERT_NE((HRenderTarget)0, handle);
        MetalRenderTarget* target = GetAssetFromContainer<MetalRenderTarget>(m_Context->m_BaseContext.m_AssetHandleContainer, handle);
        uint32_t attachment = 0;
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (!(mask & (1u << i)))
            {
                continue;
            }
            ASSERT_NE((HTexture)0, target->m_TextureColor[attachment]);
            ASSERT_EQ(params.m_ColorBufferLoadOps[i], target->m_ColorBufferLoadOps[attachment]);
            ASSERT_EQ(params.m_ColorBufferStoreOps[i], target->m_ColorBufferStoreOps[attachment]);
            for (uint32_t component = 0; component < 4; ++component)
            {
                ASSERT_EQ(params.m_ColorBufferClearValue[i][component], target->m_ColorAttachmentClearValue[attachment][component]);
            }
            ++attachment;
        }
        ASSERT_EQ(attachment, target->m_ColorAttachmentCount);
        DeleteRenderTarget(context, handle);
    }
}

#if defined(DM_PLATFORM_MACOS)
class MetalReadbackTest : public jc_test_base_class
{
    public:
    NS::AutoreleasePool*      m_Pool;
    HWindow                   m_Window;
    HJobContext               m_JobContext;
    dmGraphics::HContext      m_Context;
    dmGraphics::HRenderTarget m_Target;

    void SetUp() override
    {
        using namespace dmGraphics;
        m_Pool = NS::AutoreleasePool::alloc()->init();
        ASSERT_EQ(RESULT_OK, InstallAdapter(ADAPTER_FAMILY_METAL));
        m_Window = dmPlatform::NewWindow();
        WindowCreateParams window_params;
        WindowCreateParamsInitialize(&window_params);
        window_params.m_Width = window_params.m_Height = 8;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, window_params));
        JobSystemCreateParams jobs = {};
        jobs.m_ThreadCount = 1;
        m_JobContext = JobSystemCreate(&jobs);
        ContextParams context_params;
        context_params.m_Window = m_Window;
        context_params.m_JobContext = m_JobContext;
        m_Context = NewContext(context_params);
        ASSERT_NE((HContext)0, m_Context);

        RenderTargetCreationParams params;
        params.m_SampleCount = 1;
        for (uint32_t i = 0; i < 2; ++i)
        {
            params.m_ColorBufferCreationParams[i].m_Width = params.m_ColorBufferParams[i].m_Width = 8;
            params.m_ColorBufferCreationParams[i].m_Height = params.m_ColorBufferParams[i].m_Height = 8;
            params.m_ColorBufferParams[i].m_Format = TEXTURE_FORMAT_RGBA;
            params.m_ColorBufferLoadOps[i] = ATTACHMENT_OP_CLEAR;
            params.m_ColorBufferStoreOps[i] = ATTACHMENT_OP_STORE;
        }

        // Suspending this pass must preserve both attachments until the final store.
        params.m_ColorBufferStoreOps[1] = ATTACHMENT_OP_DONT_CARE;
        params.m_ColorBufferClearValue[0][1] = 1.0f;
        params.m_DepthBufferCreationParams.m_Width = params.m_DepthBufferParams.m_Width = 8;
        params.m_DepthBufferCreationParams.m_Height = params.m_DepthBufferParams.m_Height = 8;
        params.m_DepthBufferParams.m_Format = TEXTURE_FORMAT_DEPTH;
        m_Target = NewRenderTarget(m_Context, BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_COLOR1_BIT | BUFFER_TYPE_DEPTH_BIT, params);
        ASSERT_NE((HRenderTarget)0, m_Target);
    }

    void TearDown() override
    {
        dmGraphics::SetRenderTarget(m_Context, 0, dmGraphics::RenderTargetBindingParams());
        if (m_Target)
        {
            dmGraphics::DeleteRenderTarget(m_Context, m_Target);
        }

        dmGraphics::Flip(m_Context);
        dmGraphics::DeleteContext(m_Context);
        JobSystemDestroy(m_JobContext);
        dmPlatform::CloseWindow(m_Window);
        dmPlatform::DeleteWindow(m_Window);
        m_Pool->release();
    }

};

// Reading the window must resume an offscreen clear queued before the first draw.
TEST_F(MetalReadbackTest, ResumePendingClearAfterWindowRead)
{
    using namespace dmGraphics;
    MetalContext* metal = (MetalContext*)m_Context;
    MetalRenderTarget* target = GetAssetFromContainer<MetalRenderTarget>(metal->m_BaseContext.m_AssetHandleContainer, m_Target);
    target->m_ColorBufferLoadOps[0] = ATTACHMENT_OP_DONT_CARE;
    BeginFrame(m_Context);
    Clear(m_Context, BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1.0f, 0);
    SetRenderTarget(m_Context, m_Target, RenderTargetBindingParams());
    Clear(m_Context, BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_COLOR1_BIT, 255, 0, 0, 255, 1.0f, 0);
    ASSERT_FALSE(metal->m_RenderTargetBound);

    ReadbackParams sample = { 0, 0, 1, 1 };
    uint8_t pixel[4] = {};
    ASSERT_EQ(READBACK_RESULT_OK, GetRenderTargetPixels(m_Context, 0, sample, pixel, sizeof(pixel)));
    EXPECT_EQ(255, pixel[0]);
    EXPECT_TRUE(metal->m_RenderTargetBound);
    EXPECT_EQ(m_Target, metal->m_CurrentRenderTarget);

    // A partial clear draws to COLOR1. It must leave the red COLOR0 pixels intact.
    Clear(m_Context, BUFFER_TYPE_COLOR1_BIT, 0, 255, 0, 255, 1.0f, 0);
    ReadPixels(m_Context, 0, 0, 1, 1, pixel, sizeof(pixel));
    EXPECT_EQ(0, pixel[0]);
    EXPECT_EQ(0, pixel[1]);
    EXPECT_EQ(255, pixel[2]);
}

// Deleting a bound target must finish its deferred stores before releasing the target.
TEST_F(MetalReadbackTest, DeleteActiveTarget)
{
    using namespace dmGraphics;
    MetalContext* metal = (MetalContext*)m_Context;
    BeginFrame(m_Context);
    SetRenderTarget(m_Context, m_Target, RenderTargetBindingParams());
    // Clearing only COLOR0 starts an encoder with a deferred store for COLOR1.
    Clear(m_Context, BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1.0f, 0);
    ASSERT_TRUE(metal->m_RenderTargetBound);
    DeleteRenderTarget(m_Context, m_Target);
    m_Target = 0;
    EXPECT_FALSE(metal->m_RenderTargetBound);
    EXPECT_FALSE(metal->m_BaseContext.m_OffscreenTargetBound);
    EXPECT_EQ(metal->m_MainRenderTarget, metal->m_CurrentRenderTarget);
}

// Reading the window during an offscreen pass must preserve the window's MSAA samples for later rendering.
TEST_F(MetalReadbackTest, FallbackMSAAReadbackPreservesWindow)
{
    using namespace dmGraphics;
    MetalContext* metal = (MetalContext*)m_Context;
    metal->m_CombinedMSAAStoreAndResolveSupport = 0;
    metal->m_MSAASampleCount = 4;
    // The null window reports no MSAA. Resize to allocate the forced multisample attachments.
    dmPlatform::SetWindowSize(m_Window, 16, 16);
    BeginFrame(m_Context);
    Clear(m_Context, BUFFER_TYPE_COLOR0_BIT, 255, 0, 0, 255, 1.0f, 0);
    SetRenderTarget(m_Context, m_Target, RenderTargetBindingParams());
    Clear(m_Context, BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1.0f, 0);
    EXPECT_TRUE(metal->m_RenderTargetBound);
    EXPECT_TRUE(metal->m_MainMSAAColorNeedsResolve);

    ReadbackParams sample = { 0, 0, 1, 1 };
    uint8_t pixel[4] = {};
    EXPECT_EQ(READBACK_RESULT_OK, GetRenderTargetPixels(m_Context, 0, sample, pixel, sizeof(pixel)));
    EXPECT_EQ(255, pixel[2]);
    EXPECT_EQ(READBACK_RESULT_OK, GetRenderTargetPixels(m_Context, m_Target, sample, pixel, sizeof(pixel)));
    EXPECT_EQ(255, pixel[0]);

    // Make a spurious load-action clear distinguishable from the stored red pixels.
    MetalRenderTarget* window = GetAssetFromContainer<MetalRenderTarget>(metal->m_BaseContext.m_AssetHandleContainer, metal->m_MainRenderTarget);
    window->m_ColorAttachmentClearValue[0][0] = 0.0f;
    SetRenderTarget(m_Context, 0, RenderTargetBindingParams());
    Clear(m_Context, BUFFER_TYPE_DEPTH_BIT, 0, 0, 0, 0, 1.0f, 0);
    EXPECT_EQ(READBACK_RESULT_OK, GetRenderTargetPixels(m_Context, 0, sample, pixel, sizeof(pixel)));
    EXPECT_EQ(255, pixel[2]);
}

// Both a deferred depth clear and a COLOR1-only draw can implicitly clear discarded COLOR0.
TEST_F(MetalReadbackTest, ImplicitColorClearRestoresReadback)
{
    using namespace dmGraphics;
    BeginFrame(m_Context);
    RenderTargetBindingParams transient = {};
    transient.m_TransientBufferTypes = BUFFER_TYPE_COLOR0_BIT;
    ReadbackParams sample = { 0, 0, 1, 1 };
    uint8_t pixel[4] = {};
    const uint32_t flags[] = { BUFFER_TYPE_DEPTH_BIT, BUFFER_TYPE_COLOR1_BIT };
    for (uint32_t i = 0; i < 2; ++i)
    {
        SetRenderTarget(m_Context, m_Target, transient);
        Clear(m_Context, flags[i], 0, 0, 0, 0, 1.0f, 0);
        EXPECT_EQ(READBACK_RESULT_UNSUPPORTED, GetRenderTargetPixels(m_Context, m_Target, sample, pixel, sizeof(pixel)));
        SetRenderTarget(m_Context, 0, RenderTargetBindingParams());
        SetRenderTarget(m_Context, m_Target, RenderTargetBindingParams());
        EXPECT_EQ(READBACK_RESULT_UNSUPPORTED, GetRenderTargetPixels(m_Context, m_Target, sample, pixel, sizeof(pixel)));
        Clear(m_Context, flags[i], 0, 0, 0, 0, 1.0f, 0);
        EXPECT_EQ(READBACK_RESULT_OK, GetRenderTargetPixels(m_Context, m_Target, sample, pixel, sizeof(pixel)));
        EXPECT_EQ(255, pixel[1]);
        SetRenderTarget(m_Context, 0, RenderTargetBindingParams());
    }
}

// A resumed window pass loads discarded color. Only the next frame's initial clear restores it.
TEST_F(MetalReadbackTest, WindowLoadDoesNotRestoreDiscardedColor)
{
    using namespace dmGraphics;
    BeginFrame(m_Context);
    RenderTargetBindingParams transient = {};
    transient.m_TransientBufferTypes = BUFFER_TYPE_COLOR0_BIT;
    SetRenderTarget(m_Context, 0, transient);
    Clear(m_Context, BUFFER_TYPE_COLOR0_BIT, 255, 0, 0, 255, 1.0f, 0);
    SetRenderTarget(m_Context, m_Target, RenderTargetBindingParams());
    SetRenderTarget(m_Context, 0, RenderTargetBindingParams());
    Clear(m_Context, BUFFER_TYPE_DEPTH_BIT, 0, 0, 0, 0, 1.0f, 0);
    ReadbackParams sample = { 0, 0, 1, 1 };
    uint8_t pixel[4] = {};
    EXPECT_EQ(READBACK_RESULT_UNSUPPORTED, GetRenderTargetPixels(m_Context, 0, sample, pixel, sizeof(pixel)));
    Flip(m_Context);
    BeginFrame(m_Context);
    Clear(m_Context, BUFFER_TYPE_DEPTH_BIT, 0, 0, 0, 0, 1.0f, 0);
    EXPECT_EQ(READBACK_RESULT_OK, GetRenderTargetPixels(m_Context, 0, sample, pixel, sizeof(pixel)));
    EXPECT_EQ(255, pixel[2]);
}
#endif

int main(int argc, char** argv)
{
    GraphicsAdapterMetal();
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
