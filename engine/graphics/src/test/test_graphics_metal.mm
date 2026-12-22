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

#include <Metal/Metal.h>
#include <QuartzCore/QuartzCore.h>
#include <platform/window.hpp>

#include "metal/graphics_metal_private.h"
#include "graphics_adapter.h"
#include "test_graphics_util.h"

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

    void BeginComputeFrame()
    {
        dmGraphics::MetalFrameResource& frame = m_Context->m_FrameResources[0];
        m_Context->m_CommandQueue = m_Context->m_Device->newCommandQueue();
        frame.m_CommandBuffer = m_Context->m_CommandQueue->commandBuffer()->retain();
        frame.m_ArgumentBufferPool.Initialize(m_Context, 4096);
    }

    void EndComputeFrame()
    {
        dmGraphics::PipelineCache::Iterator it = m_Context->m_PipelineCache.GetIterator();
        while (it.Next())
        {
            it.GetValue().m_ComputePipelineState->release();
        }
        dmGraphics::MetalFrameResource& frame = m_Context->m_FrameResources[0];
        if (frame.m_ConstantScratchBuffer.m_DeviceBuffer.m_Buffer)
        {
            frame.m_ConstantScratchBuffer.m_DeviceBuffer.m_Buffer->release();
        }
        for (uint32_t i = 0; i < frame.m_ArgumentBufferPool.m_ScratchBufferPool.Size(); ++i)
        {
            frame.m_ArgumentBufferPool.m_ScratchBufferPool[i].m_DeviceBuffer.m_Buffer->release();
        }
        frame.m_CommandBuffer->release();
        m_Context->m_CommandQueue->release();
    }

    void TearDown() override
    {
        dmGraphics::MetalResourcesToDestroyList resources;
        m_Context->m_ResourceRetirementQueue->TakePending(resources);
        for (uint32_t i = 0; i < resources.Size(); ++i)
        {
            if (resources[i].m_ResourceType == dmGraphics::RESOURCE_TYPE_DEVICE_BUFFER)
            {
                resources[i].m_DeviceBuffer->release();
            }
            else
            {
                resources[i].m_Texture->release();
            }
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

// Each dispatch must see the uniforms it recorded, even if the CPU updates them before submission.
TEST_F(MetalRenderTargetTest, UniformUpdatesPreserveRecordedDispatches)
{
    using namespace dmGraphics;
    HContext context = (HContext) m_Context;
    const char source[] =
        "#include <metal_stdlib>\n"
        "using namespace metal;\n"
        "struct Args { constant float4* value [[id(0)]]; texture2d<float, access::write> dst [[id(1)]]; };\n"
        "kernel void main0(constant Args& args [[buffer(0)]]) {\n"
        "    float4 v = *args.value;\n"
        "    args.dst.write(float4(v.xyz, 1.0), uint2(uint(v.w), 0));\n"
        "}\n";
    ShaderDescBuilder builder;
    builder.AddShader(ShaderDesc::SHADER_TYPE_COMPUTE, ShaderDesc::LANGUAGE_MSL_22, source, sizeof(source));
    builder.AddTypeMember("value", ShaderDesc::SHADER_TYPE_VEC4);
    builder.AddUniformBuffer("Params", 0, 0, 4 * sizeof(float));
    builder.AddTexture("dst", 1, ShaderDesc::SHADER_TYPE_IMAGE2D);
    ShaderDesc::MSLResourceMapping mappings[2] = {};
    mappings[1].m_Binding = mappings[1].m_MslIndex = 1;
    ShaderDesc::Shader& shader = builder.Get()->m_Shaders[0];
    shader.m_MslResourceMapping.m_Data = mappings;
    shader.m_MslResourceMapping.m_Count = DM_ARRAY_SIZE(mappings);
    shader.m_WorkGroupSize.m_X = shader.m_WorkGroupSize.m_Y = shader.m_WorkGroupSize.m_Z = 1;
    HProgram program = NewProgram(context, builder.Get(), 0, 0);
    ASSERT_NE((HProgram) 0, program);

    BeginComputeFrame();

    RenderTargetCreationParams params;
    params.m_ColorBufferCreationParams[0].m_Width = params.m_ColorBufferParams[0].m_Width = 3;
    params.m_ColorBufferCreationParams[0].m_Height = params.m_ColorBufferParams[0].m_Height = 1;
    params.m_ColorBufferCreationParams[0].m_UsageHintBits |= TEXTURE_USAGE_FLAG_STORAGE;
    params.m_ColorBufferParams[0].m_Format = TEXTURE_FORMAT_RGBA;
    HRenderTarget target = NewRenderTarget(context, BUFFER_TYPE_COLOR0_BIT, params);
    ASSERT_NE((HRenderTarget) 0, target);
    HTexture dst = GetRenderTargetTexture(context, target, BUFFER_TYPE_COLOR0_BIT);
    SetRenderTarget(context, target, RenderTargetBindingParams());
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 0, 0, 0, 255, 1, 0);
    EnableProgram(context, program);
    EnableTexture(context, 0, 0, dst);

    const float red[] = { 1, 0, 0, 0 };
    const float yellow[] = { 1, 1, 0, 1 };
    const float green[] = { 0, 1, 0, 2 };
    UniformBufferLayout layout = ((MetalProgram*) program)->m_BaseProgram.m_UniformBufferLayouts[0];
    SetContextFeatureSupported(&m_Context->m_BaseContext, CONTEXT_FEATURE_UNIFORM_BUFFER);
    HUniformBuffer buffer = NewUniformBuffer(context, layout, sizeof(red));
    ASSERT_NE((HUniformBuffer) 0, buffer);
    EnableUniformBuffer(context, buffer, 0, 0);
    SetUniformBuffer(context, buffer, 0, sizeof(red), red);
    DispatchCompute(context, 1, 1, 1);

    // Updating separate fields must keep the red channel and preserve the first dispatch.
    SetUniformBuffer(context, buffer, sizeof(float), sizeof(float), yellow + 1);
    SetUniformBuffer(context, buffer, 3 * sizeof(float), sizeof(float), yellow + 3);
    DispatchCompute(context, 1, 1, 1);
    SetUniformBuffer(context, buffer, 0, sizeof(green), green);
    DispatchCompute(context, 1, 1, 1);

    uint8_t bgra[3][4] = {};
    ReadPixels(context, 0, 0, 3, 1, bgra, sizeof(bgra));
    const uint8_t expected[3][4] = { { 0, 0, 255, 255 }, { 0, 255, 255, 255 }, { 0, 255, 0, 255 } };
    for (uint32_t i = 0; i < 3; ++i)
    {
        for (uint32_t j = 0; j < 4; ++j)
        {
            EXPECT_EQ(expected[i][j], bgra[i][j]);
        }
    }

    DisableUniformBuffer(context, buffer);
    DisableTexture(context, 0, dst);
    DisableProgram(context);
    DeleteUniformBuffer(context, buffer);
    DeleteRenderTarget(context, target);
    DeleteProgram(context, program);
    EndComputeFrame();
}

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

// Compute must see a deferred MRT clear even when no draw or target switch precedes the dispatch.
TEST_F(MetalRenderTargetTest, ComputeReadsPendingMRTClear)
{
    using namespace dmGraphics;
    HContext context = (HContext)m_Context;
    const char source[] =
        "#include <metal_stdlib>\n"
        "using namespace metal;\n"
        "struct Args {\n"
        "    texture2d<float, access::read> src0 [[id(0)]];\n"
        "    texture2d<float, access::read> src1 [[id(1)]];\n"
        "    texture2d<float, access::write> dst [[id(2)]];\n"
        "};\n"
        "kernel void main0(constant Args& args [[buffer(0)]]) {\n"
        "    args.dst.write(args.src0.read(uint2(0)), uint2(0, 0));\n"
        "    args.dst.write(args.src1.read(uint2(0)), uint2(1, 0));\n"
        "}\n";
    ShaderDescBuilder builder;
    builder.AddShader(ShaderDesc::SHADER_TYPE_COMPUTE, ShaderDesc::LANGUAGE_MSL_22, source, sizeof(source));
    builder.AddTexture("src0", 0, ShaderDesc::SHADER_TYPE_TEXTURE2D);
    builder.AddTexture("src1", 1, ShaderDesc::SHADER_TYPE_TEXTURE2D);
    builder.AddTexture("dst", 2, ShaderDesc::SHADER_TYPE_IMAGE2D);
    ShaderDesc::MSLResourceMapping mappings[3] = {};
    mappings[1].m_Binding = mappings[1].m_MslIndex = 1;
    mappings[2].m_Binding = mappings[2].m_MslIndex = 2;
    ShaderDesc::Shader& shader = builder.Get()->m_Shaders[0];
    shader.m_MslResourceMapping.m_Data = mappings;
    shader.m_MslResourceMapping.m_Count = DM_ARRAY_SIZE(mappings);
    shader.m_WorkGroupSize.m_X = shader.m_WorkGroupSize.m_Y = shader.m_WorkGroupSize.m_Z = 1;
    HProgram program = NewProgram(context, builder.Get(), 0, 0);
    ASSERT_NE((HProgram)0, program);

    BeginComputeFrame();

    RenderTargetCreationParams params;
    for (uint32_t i = 0; i < 2; ++i)
    {
        params.m_ColorBufferCreationParams[i].m_Width = params.m_ColorBufferParams[i].m_Width = 1;
        params.m_ColorBufferCreationParams[i].m_Height = params.m_ColorBufferParams[i].m_Height = 1;
        params.m_ColorBufferParams[i].m_Format = TEXTURE_FORMAT_RGBA;
        params.m_ColorBufferStoreOps[i] = i == 0 ? ATTACHMENT_OP_STORE : ATTACHMENT_OP_DONT_CARE;
    }

    const uint32_t colors = BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_COLOR1_BIT;
    HRenderTarget target = NewRenderTarget(context, colors, params);
    params.m_ColorBufferCreationParams[0].m_Width = params.m_ColorBufferParams[0].m_Width = 2;
    params.m_ColorBufferCreationParams[0].m_UsageHintBits |= TEXTURE_USAGE_FLAG_STORAGE;
    HRenderTarget output = NewRenderTarget(context, BUFFER_TYPE_COLOR0_BIT, params);
    ASSERT_NE((HRenderTarget)0, target);
    ASSERT_NE((HRenderTarget)0, output);

    // Switching away commits the green clear before the next clear is queued.
    SetRenderTarget(context, target, RenderTargetBindingParams());
    Clear(context, colors, 0, 255, 0, 255, 1, 0);
    SetRenderTarget(context, output, RenderTargetBindingParams());
    SetRenderTarget(context, target, RenderTargetBindingParams());
    Clear(context, colors, 255, 0, 0, 255, 1, 0);
    HTexture src0 = GetRenderTargetTexture(context, target, BUFFER_TYPE_COLOR0_BIT);
    HTexture src1 = GetRenderTargetTexture(context, target, BUFFER_TYPE_COLOR1_BIT);
    HTexture dst = GetRenderTargetTexture(context, output, BUFFER_TYPE_COLOR0_BIT);
    EnableProgram(context, program);
    EnableTexture(context, 0, 0, src0);
    EnableTexture(context, 1, 0, src1);
    EnableTexture(context, 2, 0, dst);
    DispatchCompute(context, 1, 1, 1);
    DisableTexture(context, 2, dst);
    DisableTexture(context, 1, src1);
    DisableTexture(context, 0, src0);
    DisableProgram(context);

    // Read the compute result separately so the target switch cannot hide a missed clear.
    SetRenderTarget(context, output, RenderTargetBindingParams());
    uint8_t bgra[2][4] = {};
    ReadPixels(context, 0, 0, 2, 1, bgra, sizeof(bgra));
    for (uint32_t i = 0; i < 2; ++i)
    {
        EXPECT_EQ(255, bgra[i][2]);
        EXPECT_EQ(0, bgra[i][1]);
    }

    DeleteRenderTarget(context, output);
    DeleteRenderTarget(context, target);
    DeleteProgram(context, program);
    EndComputeFrame();
}

static const char METAL_TEST_VERTEX_PROGRAM[] =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "struct main0_out { float4 gl_Position [[position]]; };\n"
    "vertex main0_out main0(uint vertex_id [[vertex_id]]) { main0_out out = {}; out.gl_Position = float4(float(vertex_id), 0.0, 0.0, 1.0); return out; }\n";

static const char METAL_TEST_FRAGMENT_PROGRAM[] =
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "struct main0_out { float4 color [[color(0)]]; };\n"
    "fragment main0_out main0() { main0_out out = {}; out.color = float4(1.0); return out; }\n";

static const char METAL_TEST_INVALID_PROGRAM[] = "not a metal program";

static uint32_t g_AutoreleasedSentinelDeallocCount = 0;

@interface DMAutoreleasedSentinel : NSObject
@end

@implementation DMAutoreleasedSentinel
- (void)dealloc
{
    ++g_AutoreleasedSentinelDeallocCount;
    [super dealloc];
}
@end

// Forwards everything to the real device, but autoreleases a sentinel on each library creation.
// The sentinel is deallocated only when the pool it was put in drains.
@interface DMSentinelDeviceProxy : NSProxy
{
    id<MTLDevice> m_Device;
}
- (instancetype)initWithDevice:(id<MTLDevice>)device;
@end

@implementation DMSentinelDeviceProxy
- (instancetype)initWithDevice:(id<MTLDevice>)device
{
    m_Device = [device retain];
    return self;
}

- (void)dealloc
{
    [m_Device release];
    [super dealloc];
}

- (id<MTLLibrary>)newLibraryWithSource:(NSString*)source options:(MTLCompileOptions*)options error:(NSError**)error
{
    [[[DMAutoreleasedSentinel alloc] init] autorelease];
    return [m_Device newLibraryWithSource:source options:options error:error];
}

- (id)forwardingTargetForSelector:(SEL)selector
{
    return m_Device;
}

- (NSMethodSignature*)methodSignatureForSelector:(SEL)selector
{
    return [(NSObject*)m_Device methodSignatureForSelector:selector];
}

- (void)forwardInvocation:(NSInvocation*)invocation
{
    [invocation invokeWithTarget:m_Device];
}
@end

// Creating, reloading and failing to create a program must drain what Metal autoreleases during the call,
// instead of leaving it in the caller's pool. The macOS engine loop has no pool that drains, so those
// objects used to add up on every shader hot reload.
TEST_F(MetalRenderTargetTest, ProgramCreationDrainsItsAutoreleasedObjects)
{
    using namespace dmGraphics;
    ShaderDescBuilder builder;
    builder.AddShader(ShaderDesc::SHADER_TYPE_VERTEX, ShaderDesc::LANGUAGE_MSL_22, METAL_TEST_VERTEX_PROGRAM, sizeof(METAL_TEST_VERTEX_PROGRAM));
    builder.AddShader(ShaderDesc::SHADER_TYPE_FRAGMENT, ShaderDesc::LANGUAGE_MSL_22, METAL_TEST_FRAGMENT_PROGRAM, sizeof(METAL_TEST_FRAGMENT_PROGRAM));

    ShaderDescBuilder invalid_builder;
    invalid_builder.AddShader(ShaderDesc::SHADER_TYPE_VERTEX, ShaderDesc::LANGUAGE_MSL_22, METAL_TEST_INVALID_PROGRAM, sizeof(METAL_TEST_INVALID_PROGRAM));
    invalid_builder.AddShader(ShaderDesc::SHADER_TYPE_FRAGMENT, ShaderDesc::LANGUAGE_MSL_22, METAL_TEST_FRAGMENT_PROGRAM, sizeof(METAL_TEST_FRAGMENT_PROGRAM));

    HContext context = (HContext)m_Context;
    MTL::Device* device = m_Context->m_Device;
    DMSentinelDeviceProxy* proxy = [[DMSentinelDeviceProxy alloc] initWithDevice:(id<MTLDevice>)device];
    m_Context->m_Device = (MTL::Device*)proxy;

    // Stays open until every call has returned, so a sentinel left in it is still alive when counted.
    NS::AutoreleasePool* caller_pool = NS::AutoreleasePool::alloc()->init();
    g_AutoreleasedSentinelDeallocCount = 0;

    HProgram program = NewProgram(context, builder.Get(), 0, 0);
    uint32_t drained_after_new = g_AutoreleasedSentinelDeallocCount;

    bool reloaded = program && ReloadProgram(context, program, builder.Get(), 0, 0);
    uint32_t drained_after_reload = g_AutoreleasedSentinelDeallocCount;

    char error_buffer[1024] = {};
    HProgram invalid_program = NewProgram(context, invalid_builder.Get(), error_buffer, sizeof(error_buffer));
    uint32_t drained_after_failure = g_AutoreleasedSentinelDeallocCount;

    if (program)
    {
        DeleteProgram(context, program);
    }
    caller_pool->release();
    m_Context->m_Device = device;
    [proxy release];

    ASSERT_NE((HProgram)0, program);
    ASSERT_EQ(2u, drained_after_new);
    ASSERT_TRUE(reloaded);
    ASSERT_EQ(4u, drained_after_reload);
    ASSERT_EQ((HProgram)0, invalid_program);
    ASSERT_EQ(5u, drained_after_failure);
    ASSERT_NE('\0', error_buffer[0]);
}

int main(int argc, char** argv)
{
    GraphicsAdapterMetal();
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
