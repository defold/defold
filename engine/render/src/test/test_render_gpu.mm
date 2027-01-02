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

#include <stdio.h>
#include <stdlib.h>
#if defined(DM_TEST_GPU_VULKAN)
#include <dmsdk/graphics/graphics_vulkan.h>
#include "../../../graphics/src/vulkan/graphics_vulkan_private.h"
#elif defined(DM_TEST_GPU_WEBGPU)
#include <dmsdk/graphics/graphics_webgpu.h>
#include "../../../graphics/src/webgpu/graphics_webgpu_private.h"
#else
#include <QuartzCore/QuartzCore.h>
#include <objc/runtime.h>
#include "../../../graphics/src/metal/graphics_metal_private.h"
#endif
#include <dlib/time.h>
#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include <testmain/testmain.h>
#include <dmsdk/dlib/intersection.h>
#include <dmsdk/dlib/jobsystem.h>
#include <graphics/graphics.h>
#include "../../../graphics/src/graphics_private.h"
#include <platform/window.hpp>
#include <resource/resource.h>
#include <script/script.h>
#include "render/render.h"
#include "render/render_private.h"

using namespace dmVMath;

static const dmRender::InstanceTransformLayout WORLD_LAYOUT = { sizeof(Matrix4), 0, -1, 0 };
static const dmRender::InstanceTransformLayout WORLD_NORMAL_LAYOUT = { 2 * sizeof(Matrix4), 0, sizeof(Matrix4), 4 };

#if defined(DM_TEST_GPU_VULKAN)
static uint32_t g_FailedBufferLength;
static uint32_t g_FailedBufferAllocations;
static bool     g_FailVulkanMemoryAllocation;
static bool     g_NextVulkanMemoryAllocation;
static bool     g_FailVulkanMemoryMapping;
static uint32_t g_FailedMemoryMappings;
static bool     g_FailVulkanComputePipeline;
static uint32_t g_FailedComputePipelines;

// The Vulkan device implementation is linked into this test with these
// native calls redirected. All other calls still use the real Vulkan driver.
extern "C" VKAPI_ATTR VkResult VKAPI_CALL TestVkCreateComputePipelines(VkDevice device, VkPipelineCache cache, uint32_t count,
                                                                       const VkComputePipelineCreateInfo* info, const VkAllocationCallbacks* allocator, VkPipeline* pipelines)
{
    if (g_FailVulkanComputePipeline)
    {
        ++g_FailedComputePipelines;
        memset(pipelines, 0, count * sizeof(*pipelines));
        return VK_INCOMPLETE;
    }

    return vkCreateComputePipelines(device, cache, count, info, allocator, pipelines);
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL TestVkCreateBuffer(VkDevice device, const VkBufferCreateInfo* info, const VkAllocationCallbacks* allocator, VkBuffer* buffer)
{
    bool fail = info->size == g_FailedBufferLength;
    if (fail && !g_FailVulkanMemoryAllocation)
    {
        ++g_FailedBufferAllocations;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    VkResult result = vkCreateBuffer(device, info, allocator, buffer);
    g_NextVulkanMemoryAllocation = fail && result == VK_SUCCESS;
    return result;
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL TestVkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* allocator, VkDeviceMemory* memory)
{
    if (g_NextVulkanMemoryAllocation)
    {
        g_NextVulkanMemoryAllocation = false;
        ++g_FailedBufferAllocations;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    return vkAllocateMemory(device, info, allocator, memory);
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL TestVkMapMemory(VkDevice device, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize size, VkMemoryMapFlags flags, void** data)
{
    if (g_FailVulkanMemoryMapping)
    {
        g_FailVulkanMemoryMapping = false;
        ++g_FailedMemoryMappings;
        return VK_ERROR_MEMORY_MAP_FAILED;
    }

    return vkMapMemory(device, memory, offset, size, flags, data);
}

#elif !defined(DM_TEST_GPU_WEBGPU)
static Method     g_BufferAllocationMethod;
static IMP        g_BufferAllocationImplementation;
static NSUInteger g_FailedBufferLength;
static uint32_t   g_FailedBufferAllocations;

static id         FailMetalBufferAllocation(id device, SEL selector, NSUInteger length, NSUInteger options)
{
    if (length == g_FailedBufferLength)
    {
        ++g_FailedBufferAllocations;
        return nil;
    }

    return ((id (*)(id, SEL, NSUInteger, NSUInteger)) g_BufferAllocationImplementation)(device, selector, length, options);
}

static void RestoreMetalBufferAllocation()
{
    if (g_BufferAllocationMethod)
    {
        method_setImplementation(g_BufferAllocationMethod, g_BufferAllocationImplementation);
    }

    g_BufferAllocationMethod = 0;
}

static void FailMetalBufferLength(MTL::Device* device, NSUInteger length)
{
    if (!g_BufferAllocationMethod)
    {
        g_BufferAllocationMethod = class_getInstanceMethod(object_getClass((id)device), sel_registerName("newBufferWithLength:options:"));
        g_BufferAllocationImplementation = method_setImplementation(g_BufferAllocationMethod, (IMP)FailMetalBufferAllocation);
        g_FailedBufferAllocations = 0;
    }

    g_FailedBufferLength = length;
}

#endif

static void NoopDispatch(const dmRender::RenderListDispatchParams& params)
{
}

static void LegacyVisibility(const dmRender::RenderListVisibilityParams& params)
{
    uint32_t* calls = (uint32_t*)params.m_UserData;
    *calls += params.m_NumEntries;
    for (uint32_t i = 0; i < params.m_NumEntries; ++i)
    {
        params.m_Entries[i].m_Visibility = dmRender::VISIBILITY_FULL;
    }
}

struct GpuBatchCapture
{
    dmRender::HRenderItem m_Items[6];
    uint32_t              m_Batches;
    uint32_t              m_GpuItems;
    uint32_t              m_CpuItems;
    uint32_t              m_VisibilityCalls;
    bool                  m_MixedBatch;
};

static void CaptureGpuBatches(const dmRender::RenderListDispatchParams& params)
{
    if (params.m_Operation != dmRender::RENDER_LIST_OPERATION_BATCH)
    {
        return;
    }

    GpuBatchCapture* capture = (GpuBatchCapture*)params.m_UserData;
    bool             gpu = dmRender::IsRenderItemGpuDriven(params.m_Context, capture->m_Items[params.m_Buf[*params.m_Begin].m_UserData]);
    ++capture->m_Batches;
    for (const uint32_t* i = params.m_Begin; i != params.m_End; ++i)
    {
        bool current = dmRender::IsRenderItemGpuDriven(params.m_Context, capture->m_Items[params.m_Buf[*i].m_UserData]);
        capture->m_MixedBatch |= current != gpu;
        if (current)
        {
            ++capture->m_GpuItems;
        }
        else
        {
            ++capture->m_CpuItems;
        }
    }
}

static void CaptureGpuVisibility(const dmRender::RenderListVisibilityParams& params)
{
    GpuBatchCapture* capture = (GpuBatchCapture*)params.m_UserData;
    capture->m_VisibilityCalls += params.m_NumEntries;
    for (uint32_t i = 0; i < params.m_NumEntries; ++i)
    {
        params.m_Entries[i].m_Visibility = dmRender::VISIBILITY_FULL;
    }
}

struct PreparedBatchCapture
{
    uint32_t                      m_Count;
    uint32_t                      m_Batches;
    uint32_t                      m_GpuItems;
    uint64_t                      m_Ids[6];
    dmRender::HRenderListDispatch m_Dispatches[6];
};

static void CapturePreparedBatches(const dmRender::RenderListDispatchParams& params)
{
    PreparedBatchCapture* capture = (PreparedBatchCapture*)params.m_UserData;
    if (params.m_Operation == dmRender::RENDER_LIST_OPERATION_BEGIN)
    {
        memset(capture, 0, sizeof(*capture));
    }

    if (params.m_Operation != dmRender::RENDER_LIST_OPERATION_BATCH)
    {
        return;
    }

    ++capture->m_Batches;
    for (const uint32_t* i = params.m_Begin; i != params.m_End; ++i)
    {
        const dmRender::RenderListEntry& entry = params.m_Buf[*i];
        capture->m_Dispatches[capture->m_Count] = entry.m_Dispatch;
        capture->m_Ids[capture->m_Count++] = entry.m_UserData;
        capture->m_GpuItems += entry.m_FrustumHash == dmRender::FRUSTUM_HASH_GPU_CULLING;
    }
}

static void BeginPreparedFrame(dmRender::HRenderContext context, dmRender::HRenderItemDispatch dispatch, dmRender::HRenderItemDispatch first)
{
    dmRender::RenderListBegin(context);
    if (first)
    {
        dmRender::SubmitRenderListDispatch(context, first);
    }

    dmRender::SubmitRenderListDispatch(context, dispatch);
}

#if defined(DM_TEST_GPU_WEBGPU)
static void QueueWorkDone(WGPUQueueWorkDoneStatus status, WGPUStringView message, void* userdata, void*)
{
    *(bool*)userdata = status == WGPUQueueWorkDoneStatus_Success;
}

#endif

struct OrderedPixelBatch
{
    dmRender::RenderObject    m_Object;
    dmGraphics::HVertexBuffer m_Instances;
};

static void DrawOrderedPixelBatch(const dmRender::RenderListDispatchParams& params)
{
    if (params.m_Operation != dmRender::RENDER_LIST_OPERATION_BATCH)
    {
        return;
    }

    OrderedPixelBatch* batch = (OrderedPixelBatch*)params.m_UserData;
    uint32_t count = params.m_End - params.m_Begin;
    batch->m_Object.m_VertexBuffers[1] = batch->m_Instances;
    batch->m_Object.m_VertexDeclarations[1] = dmRender::GetVertexDeclaration(batch->m_Object.m_Material, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);
    if (params.m_Buf[*params.m_Begin].m_FrustumHash == dmRender::FRUSTUM_HASH_GPU_CULLING)
    {
        ASSERT_EQ(3u, count);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(params.m_Context, &batch->m_Object, params.m_Begin, count, WORLD_LAYOUT));
        return;
    }

    Matrix4 worlds[2];
    ASSERT_EQ(2u, count);
    for (uint32_t i = 0; i < count; ++i)
    {
        worlds[i] = params.m_Context->m_PersistentRenderItems[params.m_Begin[i]].m_WorldTransform;
    }

    dmGraphics::SetVertexBufferData(batch->m_Instances, sizeof(worlds), worlds, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    batch->m_Object.m_InstanceCount = count;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(params.m_Context, &batch->m_Object));
}

class GpuIndirectTest : public jc_test_base_class
{
    protected:
    HWindow                  m_Window;
    dmGraphics::HContext     m_Graphics;
    HJobContext              m_Jobs;
    dmScript::HContext       m_Script;
    dmRender::HRenderContext m_Render;

    void SetUp() override
    {
        SetUpContext();
        ASSERT_TRUE(dmRender::IsGpuIndirectSupported(m_Render));
    }

    void SetUpContext()
    {
#if defined(DM_TEST_GPU_VULKAN)
        ASSERT_EQ(dmGraphics::RESULT_OK, dmGraphics::InstallAdapter(dmGraphics::ADAPTER_FAMILY_VULKAN));
#elif defined(DM_TEST_GPU_WEBGPU)
        ASSERT_EQ(dmGraphics::RESULT_OK, dmGraphics::InstallAdapter(dmGraphics::ADAPTER_FAMILY_WEBGPU));
#else
        ASSERT_EQ(dmGraphics::RESULT_OK, dmGraphics::InstallAdapter(dmGraphics::ADAPTER_FAMILY_METAL));
#endif
        WindowCreateParams window_params;
        WindowCreateParamsInitialize(&window_params);
#if defined(DM_TEST_GPU_VULKAN)
        window_params.m_GraphicsApi = WINDOW_GRAPHICS_API_VULKAN;
#elif defined(DM_TEST_GPU_WEBGPU)
        window_params.m_GraphicsApi = WINDOW_GRAPHICS_API_WEBGPU;
#else
        window_params.m_GraphicsApi = WINDOW_GRAPHICS_API_METAL;
#endif
        window_params.m_Width = 64;
        window_params.m_Height = 64;
        window_params.m_Hidden = true;
        window_params.m_FocusOnShow = false;
        window_params.m_Title = "GPU culling test";
        m_Window = dmPlatform::NewWindow();
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, window_params));
        dmGraphics::ContextParams graphics_params = {};
        JobSystemCreateParams     job_params = {};
        job_params.m_ThreadCount = 1;
        m_Jobs = JobSystemCreate(&job_params);
        graphics_params.m_JobContext = m_Jobs;
#if defined(DM_TEST_GPU_VULKAN)
        // Validation is opt-in because normal macOS tests link MoltenVK directly.
        graphics_params.m_UseValidationLayers = getenv("DM_TEST_VULKAN_VALIDATION") != 0;
#endif
        graphics_params.m_VerifyGraphicsCalls = 1;
        graphics_params.m_Window = m_Window;
        graphics_params.m_Width = 64;
        graphics_params.m_Height = 64;
        m_Graphics = dmGraphics::NewContext(graphics_params);
        ASSERT_NE((dmGraphics::HContext)0, m_Graphics);
        dmScript::ContextParams script_params = {};
        script_params.m_GraphicsContext = m_Graphics;
        m_Script = dmScript::NewContext(script_params);

        dmRender::RenderContextParams render_params;
        render_params.m_ScriptContext = m_Script;
        render_params.m_MaxInstances = 4;
        render_params.m_MaxCharacters = 1;
        render_params.m_MaxBatches = 1;
        m_Render = dmRender::NewRenderContext(m_Graphics, render_params);
        ASSERT_EQ(32u, sizeof(dmRender::GpuCullingBounds));
        // Classification-only fixtures also submit entries without a material.
        dmRender::RegisterMaterialTagList(m_Render, 0, 0);
        dmGraphics::BeginFrame(m_Graphics);
        dmGraphics::EnableState(m_Graphics, dmGraphics::STATE_DEPTH_TEST);
        dmGraphics::SetDepthMask(m_Graphics, true);
        dmGraphics::SetDepthFunc(m_Graphics, dmGraphics::COMPARE_FUNC_LEQUAL);
        // Direct batch tests need the same initialized pass state as render-list callbacks.
        dmRender::RenderListBegin(m_Render);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, 0, dmRender::SORT_NONE));
    }

    dmGraphics::HProgram NewDebugProgram()
    {
        dmGraphics::ShaderDesc* desc = 0;
        if (dmDDF::LoadMessageFromFile(DEBUG_SHADER_FILE, dmGraphics::ShaderDesc::m_DDFDescriptor, (void**)&desc) != dmDDF::RESULT_OK)
        {
            return 0;
        }

        char                 error[512] = {};
        dmGraphics::HProgram program = dmGraphics::NewProgram(m_Graphics, desc, error, sizeof(error));
        dmDDF::FreeMessage(desc);
        return program;
    }

    void CompleteFrame()
    {
#if defined(DM_TEST_GPU_VULKAN)
        dmGraphics::Flip(m_Graphics);
        ASSERT_EQ(VK_SUCCESS, vkQueueWaitIdle(dmGraphics::VulkanGetGraphicsQueue(m_Graphics)));
#elif defined(DM_TEST_GPU_WEBGPU)
        dmGraphics::Flip(m_Graphics);
        bool                          done = false;
        WGPUQueueWorkDoneCallbackInfo callback = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
        callback.mode = WGPUCallbackMode_WaitAnyOnly;
        callback.callback = QueueWorkDone;
        callback.userdata1 = &done;
        WGPUFuture         future = wgpuQueueOnSubmittedWorkDone(dmGraphics::WebGPUGetQueue(m_Graphics), callback);
        WGPUFutureWaitInfo wait = { future, false };
        ASSERT_EQ(WGPUWaitStatus_Success, wgpuInstanceWaitAny(dmGraphics::WebGPUGetInstance(m_Graphics), 1, &wait, UINT64_MAX));
        ASSERT_TRUE(done);
#else
        dmGraphics::MetalContext* metal = (dmGraphics::MetalContext*)m_Graphics;
        MTL::CommandBuffer*       commands = metal->m_FrameResources[metal->m_CurrentFrameInFlight].m_CommandBuffer;
        commands->retain();
        dmGraphics::Flip(m_Graphics);
        commands->waitUntilCompleted();
        ASSERT_EQ(MTL::CommandBufferStatusCompleted, commands->status());
        commands->release();
#endif
    }

    bool ReadSnapshot(dmGraphics::HAsyncBufferReadback snapshot, void* data)
    {
#if defined(DM_TEST_GPU_WEBGPU)
        // Completion is signaled by the mapping callback. The deadline only
        // prevents a broken callback from hanging the native test runner.
        uint64_t deadline = dmTime::GetMonotonicTime() + 30000000;
        dmGraphics::BufferReadbackStatus status;
        while ((status = dmGraphics::PollStorageBufferReadback(snapshot, data)) == dmGraphics::BUFFER_READBACK_PENDING)
        {
            if (dmTime::GetMonotonicTime() > deadline)
            {
                return false;
            }

            wgpuInstanceProcessEvents(dmGraphics::WebGPUGetInstance(m_Graphics));
        }

        return status == dmGraphics::BUFFER_READBACK_READY;
#else
        return dmGraphics::PollStorageBufferReadback(snapshot, data) == dmGraphics::BUFFER_READBACK_READY;
#endif
    }

    bool ReadBuffer(dmGraphics::HContext graphics, dmGraphics::HStorageBuffer buffer, uint32_t offset, uint32_t size, void* data)
    {
        dmGraphics::HAsyncBufferReadback snapshot = dmGraphics::RequestStorageBufferReadback(graphics, buffer, offset, size);
        CompleteFrame();
        bool ready = ReadSnapshot(snapshot, data);
        dmGraphics::DeleteStorageBufferReadback(snapshot);
        dmGraphics::BeginFrame(graphics);
        return ready;
    }

    void CheckOrderedPasses(const dmRender::RenderObject& object, dmGraphics::RenderTargetCreationParams target_params);

    void TearDown() override
    {
#if defined(DM_TEST_GPU_VULKAN)
        g_FailedBufferLength = 0;
        g_NextVulkanMemoryAllocation = false;
        g_FailVulkanMemoryMapping = false;
        g_FailVulkanComputePipeline = false;
#elif !defined(DM_TEST_GPU_WEBGPU)
        RestoreMetalBufferAllocation();
#endif
        CompleteFrame();
        dmRender::DeleteRenderContext(m_Render, 0);
        dmScript::DeleteContext(m_Script);
        dmGraphics::CloseWindow(m_Graphics);
        dmGraphics::DeleteContext(m_Graphics);
        JobSystemDestroy(m_Jobs);
#if !defined(DM_TEST_GPU_WEBGPU)
        dmPlatform::CloseWindow(m_Window);
#endif
        dmPlatform::DeleteWindow(m_Window);
    }

};

#if defined(DM_TEST_GPU_VULKAN)
class GpuPipelineFailureTest : public GpuIndirectTest
{
    void SetUp() override
    {
        g_FailVulkanComputePipeline = true;
        g_FailedComputePipelines = 0;
        SetUpContext();
    }

};

// The Adreno 530 can accept a shader module but reject its compute pipeline.
// Both views must submit only the CPU-visible item without retrying the pipeline.
TEST_F(GpuPipelineFailureTest, CpuCullingAfterPipelineFailure)
{
    ASSERT_FALSE(dmRender::IsGpuIndirectSupported(m_Render));
    PreparedBatchCapture          capture = {};
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, CapturePreparedBatches, 0, &capture);
    dmRender::HRenderItem         items[2];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Render, dispatch, i);
        dmRender::SetBoundingSphere(m_Render, items[i], Point3(i * 4.0f, 0, 0), 0.1f);
        dmRender::SetRenderItemGpuDriven(m_Render, items[i], true);
        dmRender::Enable(m_Render, items[i], true);
    }

    dmRender::FrustumOptions options;
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    BeginPreparedFrame(m_Render, dispatch, 0);
    for (uint32_t view = 0; view < 2; ++view)
    {
        options.m_Matrix = Matrix4::translation(Vector3(-4.0f * view, 0, 0));
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
        ASSERT_EQ(1u, capture.m_Count);
        ASSERT_EQ(view, capture.m_Ids[0]);
        ASSERT_EQ(0u, capture.m_GpuItems);
    }

    ASSERT_EQ(1u, g_FailedComputePipelines);

    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        dmRender::DeleteRenderItem(m_Render, items[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}
#endif

// Verifies tag ranges do not invoke unrelated callbacks and mixed GPU/CPU items
// remain in separate batches across blended, overridden and unculled draws.
// Unrelated unculled draws must preserve cached model callback visibility.
TEST_F(GpuIndirectTest, PredicateRangesAndMixedBatches)
{
    dmGraphics::HProgram material_program = NewDebugProgram();
    ASSERT_NE((dmGraphics::HProgram)0, material_program);
    GpuBatchCapture               capture = {};
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, CaptureGpuBatches, CaptureGpuVisibility, &capture);
    dmRender::Material            models;
    dmRender::Material            sprites;
    models.m_RenderContext = sprites.m_RenderContext = m_Render;
    models.m_Program = sprites.m_Program = material_program;
    dmhash_t model_tag = dmHashString64("model");
    dmhash_t sprite_tag = dmHashString64("tile");
    dmRender::SetMaterialTags(&models, 1, &model_tag);
    dmRender::SetMaterialTags(&sprites, 1, &sprite_tag);
    dmRender::HPredicate model_predicate = dmRender::NewPredicate();
    dmRender::HPredicate sprite_predicate = dmRender::NewPredicate();
    dmRender::HPredicate gui_predicate = dmRender::NewPredicate();
    dmRender::AddPredicateTag(model_predicate, model_tag);
    dmRender::AddPredicateTag(sprite_predicate, sprite_tag);
    dmRender::AddPredicateTag(gui_predicate, dmHashString64("gui"));
    dmRender::RenderListBegin(m_Render);
    for (uint32_t i = 0; i < 6; ++i)
    {
        capture.m_Items[i] = dmRender::NewRenderItem(m_Render, dispatch, i);
        dmRender::SetMaterial(m_Render, capture.m_Items[i], i < 4 ? &models : &sprites);
        // Keep GPU and CPU model groups distinct here; the mixed-key case is
        // covered by MixedEligibilityKeepsOneCpuBatch.
        dmRender::SetBatchKey(m_Render, capture.m_Items[i], i < 4 ? i % 2 : 0);
        if (i != 3 && i != 4)
        {
            dmRender::SetBoundingSphere(m_Render, capture.m_Items[i], Point3(i == 0 ? 100 : 0, 0, 0), 0.1f);
        }

        dmRender::SetRenderItemGpuDriven(m_Render, capture.m_Items[i], i == 0 || i == 2 || i == 3);
        dmRender::Enable(m_Render, capture.m_Items[i], true);
    }

    dmRender::SubmitRenderListDispatch(m_Render, dispatch);
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-1, 1, -1, 1, -1, 1);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(1u, capture.m_VisibilityCalls);
    ASSERT_EQ(4u, capture.m_Batches);
    ASSERT_EQ(2u, capture.m_GpuItems);
    ASSERT_EQ(2u, capture.m_CpuItems);
    ASSERT_FALSE(capture.m_MixedBatch);

    capture.m_Batches = capture.m_GpuItems = capture.m_CpuItems = 0;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, gui_predicate, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(0u, capture.m_Batches);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(1u, capture.m_VisibilityCalls);
    ASSERT_EQ(4u, capture.m_Batches);
    ASSERT_EQ(2u, capture.m_GpuItems);
    ASSERT_EQ(2u, capture.m_CpuItems);

    capture.m_Batches = capture.m_GpuItems = capture.m_CpuItems = 0;
    dmGraphics::EnableState(m_Graphics, dmGraphics::STATE_BLEND);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, sprite_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(2u, capture.m_VisibilityCalls);
    ASSERT_EQ(1u, capture.m_Batches);
    ASSERT_EQ(0u, capture.m_GpuItems);
    ASSERT_EQ(2u, capture.m_CpuItems);

    capture.m_Batches = capture.m_GpuItems = capture.m_CpuItems = 0;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(4u, capture.m_Batches);
    ASSERT_EQ(2u, capture.m_GpuItems);
    ASSERT_EQ(2u, capture.m_CpuItems);
    ASSERT_FALSE(capture.m_MixedBatch);

    capture.m_Batches = capture.m_GpuItems = capture.m_CpuItems = 0;
    dmGraphics::DisableState(m_Graphics, dmGraphics::STATE_BLEND);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(4u, capture.m_Batches);
    ASSERT_EQ(2u, capture.m_GpuItems);
    ASSERT_EQ(2u, capture.m_CpuItems);

    capture.m_Batches = capture.m_GpuItems = capture.m_CpuItems = 0;
    m_Render->m_Material = &models;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(3u, capture.m_Batches);
    ASSERT_EQ(0u, capture.m_GpuItems);
    ASSERT_EQ(3u, capture.m_CpuItems);
    m_Render->m_Material = 0;

    capture.m_Batches = capture.m_GpuItems = capture.m_CpuItems = 0;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(4u, capture.m_Batches);
    ASSERT_EQ(2u, capture.m_GpuItems);
    ASSERT_EQ(2u, capture.m_CpuItems);
    ASSERT_FALSE(capture.m_MixedBatch);

    capture.m_Batches = capture.m_GpuItems = capture.m_CpuItems = 0;
    dmRender::SetBoundingAABB(m_Render, capture.m_Items[2], Vector3(1), Vector3(-1));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(4u, capture.m_Batches);
    ASSERT_EQ(1u, capture.m_GpuItems);
    ASSERT_EQ(3u, capture.m_CpuItems);
    ASSERT_FALSE(capture.m_MixedBatch);

    dmGraphics::HProgram program = m_Render->m_GpuCullingContext.m_Program;
    m_Render->m_GpuCullingContext.m_Program = 0;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    uint32_t visibility_calls = capture.m_VisibilityCalls;
    capture.m_Batches = capture.m_GpuItems = capture.m_CpuItems = 0;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, gui_predicate, 0, 0, dmRender::SORT_NONE));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(visibility_calls, capture.m_VisibilityCalls);
    ASSERT_EQ(3u, capture.m_Batches);
    ASSERT_EQ(0u, capture.m_GpuItems);
    ASSERT_EQ(3u, capture.m_CpuItems);
    m_Render->m_GpuCullingContext.m_Program = program;
    for (uint32_t i = 0; i < 6; ++i)
    {
        dmRender::DeleteRenderItem(m_Render, capture.m_Items[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
    dmRender::DeletePredicate(model_predicate);
    dmRender::DeletePredicate(sprite_predicate);
    dmRender::DeletePredicate(gui_predicate);
    dmGraphics::DeleteProgram(m_Graphics, material_program);
}

// Models with one batch key must retain a single instance-index sequence when
// one item cannot use GPU culling; splitting them changes shader output.
TEST_F(GpuIndirectTest, MixedEligibilityKeepsOneCpuBatch)
{
    GpuBatchCapture capture = {};
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, CaptureGpuBatches, CaptureGpuVisibility, &capture);
    dmRender::RenderListBegin(m_Render);
    for (uint32_t i = 0; i < 2; ++i)
    {
        capture.m_Items[i] = dmRender::NewRenderItem(m_Render, dispatch, i);
        dmRender::SetBatchKey(m_Render, capture.m_Items[i], 77);
        dmRender::SetOrder(m_Render, capture.m_Items[i], dmRender::RENDER_ORDER_BEFORE_WORLD, 0);
        dmRender::SetBoundingOBB(m_Render, capture.m_Items[i], Vector3(-0.1f), Vector3(0.1f));
        dmRender::SetRenderItemGpuDriven(m_Render, capture.m_Items[i], i == 0);
        dmRender::Enable(m_Render, capture.m_Items[i], true);
    }

    dmRender::SubmitRenderListDispatch(m_Render, dispatch);
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-1, 1, -1, 1, -1, 1);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(1u, capture.m_Batches);
    ASSERT_EQ(0u, capture.m_GpuItems);
    ASSERT_EQ(2u, capture.m_CpuItems);
    ASSERT_FALSE(capture.m_MixedBatch);

    dmRender::DeleteRenderItem(m_Render, capture.m_Items[0]);
    dmRender::DeleteRenderItem(m_Render, capture.m_Items[1]);
    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

// An empty indirect draw must not displace the only visible mesh.
TEST_F(GpuIndirectTest, DrawBudgetKeepsVisibleBatch)
{
    PreparedBatchCapture capture = {};
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, CapturePreparedBatches, 0, &capture);
    dmRender::HRenderItem items[2];
    for (uint32_t i = 0; i < 2; ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Render, dispatch, i);
        dmRender::SetOrder(m_Render, items[i], dmRender::RENDER_ORDER_BEFORE_WORLD, 0);
        dmRender::SetBatchKey(m_Render, items[i], i);
        dmRender::SetBoundingSphere(m_Render, items[i], Point3(i ? 0 : 100, 0, 0), 0.1f);
        dmRender::SetRenderItemGpuDriven(m_Render, items[i], true);
        dmRender::Enable(m_Render, items[i], true);
    }

    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::identity();
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    for (uint32_t capacity = 2; capacity > 0; --capacity)
    {
        m_Render->m_RenderObjects.SetCapacity(capacity);
        BeginPreparedFrame(m_Render, dispatch, 0);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
        ASSERT_EQ(capacity, capture.m_Count);
        ASSERT_EQ(capacity == 2 ? 2u : 0u, capture.m_GpuItems);
        ASSERT_EQ(1u, capture.m_Ids[capture.m_Count - 1]);
    }

    for (uint32_t i = 0; i < 2; ++i)
    {
        dmRender::DeleteRenderItem(m_Render, items[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

// Only a fully hidden intervening batch can join two matching draws. Recheck
// its visibility when reusing the candidate list and when mixing CPU and GPU items.
TEST_F(GpuIndirectTest, InterleavedBatchVisibility)
{
    dmGraphics::EnableState(m_Graphics, dmGraphics::STATE_BLEND);
    dmGraphics::SetDepthMask(m_Graphics, false);
    PreparedBatchCapture          capture = {};
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, CapturePreparedBatches, 0, &capture);
    dmRender::HRenderItem         items[4];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Render, dispatch, i);
        dmRender::SetOrder(m_Render, items[i], dmRender::RENDER_ORDER_BEFORE_WORLD, 0);
        dmRender::SetBatchKey(m_Render, items[i], i == 1 || i == 2 ? 2 : 1);
        dmRender::SetBoundingSphere(m_Render, items[i], Point3(i == 1 ? 10 : 0, 0, 0), 0.1f);
        dmRender::SetRenderItemGpuDriven(m_Render, items[i], true);
        dmRender::Enable(m_Render, items[i], true);
    }

    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::identity();
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(4u, capture.m_GpuItems);
    ASSERT_EQ(3u, capture.m_Batches);

    dmRender::SetBoundingSphere(m_Render, items[2], Point3(10, 0, 0), 0.1f);
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(0u, capture.m_GpuItems);
    ASSERT_EQ(1u, capture.m_Batches);
    ASSERT_EQ(2u, capture.m_Count);
    ASSERT_EQ(0u, capture.m_Ids[0]);
    ASSERT_EQ(3u, capture.m_Ids[1]);

    dmRender::SetRenderItemGpuDriven(m_Render, items[2], false);
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(1u, capture.m_Batches);
    ASSERT_EQ(2u, capture.m_Count);

    dmRender::SetBoundingSphere(m_Render, items[2], Point3(0, 0, 0), 0.1f);
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(0u, capture.m_GpuItems);
    ASSERT_EQ(3u, capture.m_Count);
    ASSERT_EQ(3u, capture.m_Batches);
    ASSERT_EQ(0u, capture.m_Ids[0]);
    ASSERT_EQ(2u, capture.m_Ids[1]);
    ASSERT_EQ(3u, capture.m_Ids[2]);

    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        dmRender::DeleteRenderItem(m_Render, items[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

// Verifies reused candidate batches across camera/transform changes and
// rebuilds for dispatch order, enable/delete/reuse, sort keys and GPU eligibility.
TEST_F(GpuIndirectTest, PersistentCandidateBatches)
{
    PreparedBatchCapture          capture = {};
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, CapturePreparedBatches, 0, &capture);
    dmRender::HRenderItemDispatch other = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::HRenderItem         items[6];
    for (uint32_t i = 0; i < 6; ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Render, dispatch, i);
        dmRender::SetOrder(m_Render, items[i], dmRender::RENDER_ORDER_BEFORE_WORLD, 0);
        dmRender::SetBatchKey(m_Render, items[i], i / 2);
        dmRender::SetBoundingSphere(m_Render, items[i], Point3(i == 0 ? 100 : 0, 0, 0), 0.1f);
        dmRender::SetRenderItemGpuDriven(m_Render, items[i], true);
        dmRender::Enable(m_Render, items[i], true);
    }

    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-1, 1, -1, 1, -1, 1);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(6u, capture.m_Count);
    ASSERT_EQ(6u, capture.m_GpuItems);
    ASSERT_EQ(3u, capture.m_Batches);
    dmRender::GpuRenderListCache* cache = m_Render->m_GpuCullingContext.m_DrawCaches[0];
    ASSERT_TRUE(cache->m_Prepared);
    uint64_t generation = cache->m_Generation;

    BeginPreparedFrame(m_Render, dispatch, 0);
    options.m_Matrix = Matrix4::orthographic(-2, 2, -2, 2, -1, 1);
    dmRender::SetWorldTransform(m_Render, items[1], Matrix4::translation(Vector3(2, 0, 0)));
    dmRender::SetBoundingSphere(m_Render, items[2], Point3(1, 0, 0), 0.2f);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(generation, cache->m_Generation);
    ASSERT_EQ(6u, capture.m_Count);
    ASSERT_EQ(6u, capture.m_GpuItems);
    ASSERT_EQ(3u, capture.m_Batches);
    for (uint32_t i = 0; i < 6; ++i)
    {
        ASSERT_EQ((uint64_t)i, capture.m_Ids[i]);
    }

    BeginPreparedFrame(m_Render, dispatch, other);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_GT(cache->m_Generation, generation);
    for (uint32_t i = 0; i < 6; ++i)
    {
        ASSERT_EQ(1u, capture.m_Dispatches[i]);
    }

    dmRender::Enable(m_Render, items[1], false);
    dmRender::DeleteRenderItem(m_Render, items[2]);
    items[2] = dmRender::NewRenderItem(m_Render, dispatch, 42);
    dmRender::SetOrder(m_Render, items[2], dmRender::RENDER_ORDER_BEFORE_WORLD, 0);
    dmRender::SetBatchKey(m_Render, items[2], 3);
    dmRender::SetBoundingSphere(m_Render, items[2], Point3(0), 0.1f);
    dmRender::SetRenderItemGpuDriven(m_Render, items[2], true);
    dmRender::Enable(m_Render, items[2], true);
    dmRender::SetBatchKey(m_Render, items[0], 2);
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(5u, capture.m_Count);
    ASSERT_EQ(3u, capture.m_Batches);
    const uint64_t expected[] = { 3, 0, 4, 5, 42 };
    for (uint32_t i = 0; i < 5; ++i)
    {
        ASSERT_EQ(expected[i], capture.m_Ids[i]);
    }

    generation = cache->m_Generation;

    dmRender::SetOrder(m_Render, items[0], dmRender::RENDER_ORDER_BEFORE_WORLD, 1);
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_GT(cache->m_Generation, generation);
    ASSERT_EQ(0u, capture.m_Ids[4]);
    dmRender::SetOrder(m_Render, items[0], dmRender::RENDER_ORDER_WORLD, 0);
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_FALSE(cache->m_Prepared);
    ASSERT_EQ(5u, capture.m_Count);

    dmRender::SetOrder(m_Render, items[0], dmRender::RENDER_ORDER_BEFORE_WORLD, 0);
    dmRender::SetBoundingAABB(m_Render, items[3], Vector3(1), Vector3(-1));
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_FALSE(cache->m_Prepared);
    ASSERT_EQ(4u, capture.m_GpuItems);
    dmRender::SetBoundingSphere(m_Render, items[3], Point3(0), 0.1f);
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, 0, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_TRUE(cache->m_Prepared);
    ASSERT_EQ(5u, capture.m_GpuItems);

    generation = cache->m_Generation;
    dmGraphics::EnableState(m_Graphics, dmGraphics::STATE_BLEND);
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(5u, capture.m_Count);
    ASSERT_EQ(5u, capture.m_GpuItems);
    ASSERT_EQ(generation, cache->m_Generation);
    dmGraphics::DisableState(m_Graphics, dmGraphics::STATE_BLEND);
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_BACK_TO_FRONT));
    ASSERT_EQ(5u, capture.m_Count);
    ASSERT_EQ(5u, capture.m_GpuItems);

    for (uint32_t i = 0; i < 6; ++i)
    {
        dmRender::DeleteRenderItem(m_Render, items[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Render, other);
    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

// Verifies predicate changes, material overrides and legacy entries cannot reuse
// a GPU candidate cache with different membership or CPU visibility.
TEST_F(GpuIndirectTest, CachedPredicatesAndFallback)
{
    dmGraphics::HProgram program = NewDebugProgram();
    ASSERT_NE((dmGraphics::HProgram)0, program);
    dmRender::Material models;
    dmRender::Material others;
    models.m_RenderContext = others.m_RenderContext = m_Render;
    models.m_Program = others.m_Program = program;
    dmhash_t model_tag = dmHashString64("model");
    dmhash_t other_tag = dmHashString64("other");
    dmRender::SetMaterialTags(&models, 1, &model_tag);
    dmRender::SetMaterialTags(&others, 1, &other_tag);
    dmRender::HPredicate model_predicate = dmRender::NewPredicate();
    dmRender::HPredicate other_predicate = dmRender::NewPredicate();
    dmRender::AddPredicateTag(model_predicate, model_tag);
    dmRender::AddPredicateTag(other_predicate, other_tag);
    PreparedBatchCapture          capture = {};
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, CapturePreparedBatches, 0, &capture);
    dmRender::HRenderItem         items[6];
    for (uint32_t i = 0; i < 6; ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Render, dispatch, i);
        dmRender::SetMaterial(m_Render, items[i], i < 4 ? &models : &others);
        dmRender::SetOrder(m_Render, items[i], dmRender::RENDER_ORDER_BEFORE_WORLD, 0);
        dmRender::SetBoundingSphere(m_Render, items[i], Point3(i == 0 ? 100 : 0, 0, 0), 0.1f);
        dmRender::SetRenderItemGpuDriven(m_Render, items[i], true);
        dmRender::Enable(m_Render, items[i], true);
    }

    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-1, 1, -1, 1, -1, 1);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(4u, capture.m_GpuItems);
    dmRender::GpuRenderListCache* cache = m_Render->m_GpuCullingContext.m_DrawCaches[0];
    uint64_t                      generation = cache->m_Generation;

    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, other_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(2u, capture.m_GpuItems);
    ASSERT_EQ(4u, capture.m_Ids[0]);
    ASSERT_EQ(5u, capture.m_Ids[1]);
    ASSERT_GT(cache->m_Generation, generation);

    // Both tag ranges share one dispatch revision. Adding or dropping a range
    // must change the candidates even though no item has been edited.
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(6u, capture.m_GpuItems);
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(4u, capture.m_GpuItems);
    ASSERT_EQ(0u, capture.m_Ids[0]);
    ASSERT_EQ(3u, capture.m_Ids[3]);
    dmRender::SetMaterial(m_Render, items[3], &others);
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(3u, capture.m_GpuItems);

    dmRender::HRenderItemDispatch unrelated = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::HRenderItem         unrelated_item = dmRender::NewRenderItem(m_Render, unrelated, 0);
    dmRender::SetMaterial(m_Render, unrelated_item, &others);
    dmRender::Enable(m_Render, unrelated_item, true);
    BeginPreparedFrame(m_Render, dispatch, unrelated);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    generation = cache->m_Generation;
    dmRender::SetBatchKey(m_Render, unrelated_item, 99);
    BeginPreparedFrame(m_Render, dispatch, unrelated);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(generation, cache->m_Generation);
    ASSERT_EQ(3u, capture.m_GpuItems);

    BeginPreparedFrame(m_Render, dispatch, 0);
    m_Render->m_Material = &models;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(2u, capture.m_Count);
    ASSERT_EQ(0u, capture.m_GpuItems);
    ASSERT_FALSE(cache->m_Prepared);
    m_Render->m_Material = 0;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(3u, capture.m_Count);
    ASSERT_EQ(3u, capture.m_GpuItems);
    generation = cache->m_Generation;
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(generation, cache->m_Generation);

    BeginPreparedFrame(m_Render, dispatch, 0);
    dmRender::HRenderListDispatch legacy = dmRender::RenderListMakeDispatch(m_Render, CapturePreparedBatches, &capture);
    dmRender::RenderListEntry*    entry = dmRender::RenderListAlloc(m_Render, 1);
    memset(entry, 0, sizeof(*entry));
    entry->m_Dispatch = legacy;
    entry->m_UserData = 99;
    entry->m_TagListKey = dmRender::GetMaterialTagListKey(&models);
    entry->m_MajorOrder = dmRender::RENDER_ORDER_BEFORE_WORLD;
    dmRender::RenderListSubmit(m_Render, entry, entry + 1);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_FALSE(cache->m_Prepared);
    ASSERT_EQ(4u, capture.m_Count);
    ASSERT_EQ(3u, capture.m_GpuItems);
    BeginPreparedFrame(m_Render, dispatch, 0);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, model_predicate, 0, &options, dmRender::SORT_NONE));
    ASSERT_TRUE(cache->m_Prepared);
    ASSERT_EQ(3u, capture.m_Count);
    ASSERT_EQ(3u, capture.m_GpuItems);

    for (uint32_t i = 0; i < 6; ++i)
    {
        dmRender::DeleteRenderItem(m_Render, items[i]);
    }

    dmRender::DeleteRenderItem(m_Render, unrelated_item);
    dmRender::UnregisterRenderListDispatch(m_Render, unrelated);
    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
    dmRender::DeletePredicate(model_predicate);
    dmRender::DeletePredicate(other_predicate);
    dmGraphics::DeleteProgram(m_Graphics, program);
}

// Verifies queued instance draws get independent GPU buffers and clearing the
// draw list reuses those buffers with the newly submitted instance membership.
TEST_F(GpuIndirectTest, RendererOwnedBatchBuffers)
{
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::HRenderItem items[2];
    uint32_t slots[2];
    Matrix4 worlds[2] = { Matrix4::identity(), Matrix4::translation(Vector3(0.25f, 0, 0)) };
    dmRender::RenderObject objects[2];
    for (uint32_t i = 0; i < 2; ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Render, dispatch, 0);
        slots[i] = (uint32_t)items[i];
        dmRender::SetBoundingOBB(m_Render, items[i], Vector3(-0.1f), Vector3(0.1f));
        dmRender::SetWorldTransform(m_Render, items[i], worlds[i]);
        dmRender::SetRenderItemGpuDriven(m_Render, items[i], true);
        dmRender::Enable(m_Render, items[i], true);
        objects[i].m_VertexCount = 3;
        objects[i].m_IndexType = dmGraphics::TYPE_UNSIGNED_INT;
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &objects[i], slots + i, 1, WORLD_LAYOUT));
    }

    ASSERT_EQ(2u, m_Render->m_GpuCullingContext.m_Batches.Size());
    dmRender::HGpuRenderBatch batches[2] = { m_Render->m_GpuCullingContext.m_RenderBatches[0], m_Render->m_GpuCullingContext.m_RenderBatches[1] };
    ASSERT_NE(batches[0], batches[1]);
    ASSERT_NE(batches[0]->m_InstanceBuffer, batches[1]->m_InstanceBuffer);
    ASSERT_NE(batches[0]->m_ArgumentBuffer, batches[1]->m_ArgumentBuffer);
    dmGraphics::HStorageBuffer outputs[2] = { batches[0]->m_InstanceBuffer, batches[1]->m_InstanceBuffer };
    for (uint32_t i = 0; i < 2; ++i)
    {
        Matrix4 actual;
        ASSERT_TRUE(ReadBuffer(m_Graphics, outputs[i], 0, sizeof(actual), &actual));
        ASSERT_EQ(0, memcmp(&actual, &worlds[i], sizeof(actual)));
    }

    // Interleaving CPU draws must neither reuse stale batches nor shift GPU ownership.
    dmRender::ClearRenderObjects(m_Render);
    dmRender::RenderObject direct[2];
    for (uint32_t i = 0; i < 2; ++i)
    {
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &direct[i]));
        ASSERT_EQ((dmRender::HGpuRenderBatch)0, m_Render->m_GpuCullingContext.GetRenderBatch(2 * i));
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &objects[i], slots + 1 - i, 1, WORLD_LAYOUT));
        ASSERT_EQ((dmRender::HGpuRenderBatch)0, m_Render->m_GpuCullingContext.GetRenderBatch(2 * i));
        ASSERT_EQ(batches[i], m_Render->m_GpuCullingContext.GetRenderBatch(2 * i + 1));
        ASSERT_EQ(outputs[i], batches[i]->m_InstanceBuffer);
        Matrix4 actual;
        ASSERT_TRUE(ReadBuffer(m_Graphics, outputs[i], 0, sizeof(actual), &actual));
        ASSERT_EQ(0, memcmp(&actual, &worlds[1 - i], sizeof(actual)));
    }

    // A transform change must only refresh the affected batch's visibility snapshot.
    m_Render->m_GpuCullingContext.m_StatisticsEnabled = 1;
    dmRender::ClearRenderObjects(m_Render);
    for (uint32_t i = 0; i < 2; ++i)
    {
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &objects[i], slots + 1 - i, 1, WORLD_LAYOUT));
        ASSERT_NE((dmGraphics::HAsyncBufferReadback)0, batches[i]->m_Readback);
    }

    CompleteFrame();
    dmGraphics::BeginFrame(m_Graphics);
    dmRender::ClearRenderObjects(m_Render);
    dmRender::SetWorldTransform(m_Render, items[0], Matrix4::translation(Vector3(0.5f, 0, 0)));
    for (uint32_t i = 0; i < 2; ++i)
    {
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &objects[i], slots + 1 - i, 1, WORLD_LAYOUT));
        ASSERT_EQ(i == 1, batches[i]->m_Readback != 0);
    }

    ASSERT_EQ(2u, m_Render->m_GpuCullingContext.m_Batches.Size());
    for (uint32_t i = 0; i < 2; ++i)
    {
        dmRender::DeleteRenderItem(m_Render, items[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

// A caller's compatible or incompatible uniform buffer at the culling program's
// constants binding must neither change visibility nor be lost after compaction.
TEST_F(GpuIndirectTest, CullingRestoresUniformBinding)
{
    dmGraphics::UniformBufferBindingInfo constants = {};
    ASSERT_TRUE(dmGraphics::GetUniformBufferBinding(m_Render->m_GpuCullingContext.m_Program, dmHashString64("Constants"), &constants));
    ASSERT_EQ(0u, constants.m_Set);
    ASSERT_EQ(5u, constants.m_Binding);

    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::HRenderItem item = dmRender::NewRenderItem(m_Render, dispatch, 0);
    uint32_t slot = (uint32_t)item;
    dmRender::SetBoundingOBB(m_Render, item, Vector3(-0.1f), Vector3(0.1f));
    dmRender::SetRenderItemGpuDriven(m_Render, item, true);
    dmRender::Enable(m_Render, item, true);

    dmRender::RenderObject object;
    object.Init();
    object.m_VertexCount = 3;
    object.m_IndexType = dmGraphics::TYPE_UNSIGNED_INT;
    dmArray<uint8_t> zeros;
    zeros.SetCapacity(constants.m_Size);
    zeros.SetSize(constants.m_Size);
    memset(zeros.Begin(), 0, zeros.Size());

    for (uint32_t layout = 0; layout < 2; ++layout)
    {
        dmGraphics::UniformBufferLayout bound_layout = layout ? constants.m_Layout ^ 1u : constants.m_Layout;
        dmGraphics::HUniformBuffer application_buffer = dmGraphics::NewUniformBuffer(m_Graphics, bound_layout, constants.m_Size);
        ASSERT_NE((dmGraphics::HUniformBuffer)0, application_buffer);
        dmGraphics::SetUniformBuffer(m_Graphics, application_buffer, 0, zeros.Size(), zeros.Begin());
        dmGraphics::EnableUniformBuffer(m_Graphics, application_buffer, constants.m_Set, constants.m_Binding);

        Matrix4 projection = Matrix4::orthographic(-1.0f - layout, 1.0f + layout, -1, 1, -1, 1);
        dmIntersection::CreateFrustumFromMatrix(projection, true, 6, m_Render->m_GpuCullingContext.m_Frustum);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
        ASSERT_EQ(application_buffer, dmGraphics::GetBoundUniformBuffer(m_Graphics, constants.m_Set, constants.m_Binding));
        dmRender::HGpuRenderBatch batch = m_Render->m_GpuCullingContext.GetRenderBatch(0);
        ASSERT_NE((dmRender::HGpuRenderBatch)0, batch);
        uint32_t arguments[5] = {};
        ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(arguments), arguments));
        ASSERT_EQ(1u, arguments[1]);

        dmRender::ClearRenderObjects(m_Render);
        dmGraphics::DisableUniformBuffer(m_Graphics, application_buffer);
        dmGraphics::DeleteUniformBuffer(m_Graphics, application_buffer);
    }

    dmRender::DeleteRenderItem(m_Render, item);
    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

// Rejected slot and argument writes must use CPU output for this draw, then
// rebuild the GPU batch rather than accepting the CPU-side cached values.
TEST_F(GpuIndirectTest, FailedBatchUploadsRetry)
{
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::HRenderItem items[2];
    uint32_t slots[2];
    for (uint32_t i = 0; i < 2; ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Render, dispatch, i);
        slots[i] = (uint32_t)items[i];
        dmRender::SetBoundingOBB(m_Render, items[i], Vector3(-0.1f), Vector3(0.1f));
        dmRender::SetWorldTransform(m_Render, items[i], Matrix4::translation(Vector3(i ? 0.75f : 0.25f, 0, 0)));
        dmRender::SetRenderItemGpuDriven(m_Render, items[i], true);
        dmRender::Enable(m_Render, items[i], true);
    }

    dmRender::RenderObject object;
    object.Init();
    object.m_VertexCount = 3;
    object.m_IndexType = dmGraphics::TYPE_UNSIGNED_INT;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots, 2, WORLD_LAYOUT));
    dmRender::HGpuRenderBatch batch = m_Render->m_GpuCullingContext.GetRenderBatch(0);
    ASSERT_NE((dmRender::HGpuRenderBatch)0, batch);
    uint32_t arguments[5] = {};
    ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(arguments), arguments));
    dmRender::ClearRenderObjects(m_Render);

    dmGraphics::DeleteStorageBuffer(m_Graphics, batch->m_SlotBuffer);
    batch->m_SlotBuffer = dmGraphics::NewStorageBuffer(m_Graphics, sizeof(uint32_t), 0, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
    ASSERT_NE((dmGraphics::HStorageBuffer)0, batch->m_SlotBuffer);
    uint32_t reversed[2] = { slots[1], slots[0] };
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, reversed, 2, WORLD_LAYOUT));
    ASSERT_EQ((dmRender::HGpuRenderBatch)0, m_Render->m_GpuCullingContext.GetRenderBatch(0));
    ASSERT_EQ(2u, object.m_InstanceCount);
    dmRender::ClearRenderObjects(m_Render);

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, reversed, 2, WORLD_LAYOUT));
    batch = m_Render->m_GpuCullingContext.GetRenderBatch(0);
    ASSERT_NE((dmRender::HGpuRenderBatch)0, batch);
    Matrix4 actual;
    ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_InstanceBuffer, 0, sizeof(actual), &actual));
    ASSERT_EQ(0.75f, actual.getTranslation().getX());
    dmRender::ClearRenderObjects(m_Render);

    dmGraphics::DeleteStorageBuffer(m_Graphics, batch->m_ArgumentBuffer);
    batch->m_ArgumentBuffer = dmGraphics::NewStorageBuffer(m_Graphics, sizeof(uint32_t), 0, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
    ASSERT_NE((dmGraphics::HStorageBuffer)0, batch->m_ArgumentBuffer);
    object.m_VertexCount = 6;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, reversed, 2, WORLD_LAYOUT));
    ASSERT_EQ((dmRender::HGpuRenderBatch)0, m_Render->m_GpuCullingContext.GetRenderBatch(0));
    ASSERT_EQ(2u, object.m_InstanceCount);
    dmRender::ClearRenderObjects(m_Render);

    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, reversed, 2, WORLD_LAYOUT));
    batch = m_Render->m_GpuCullingContext.GetRenderBatch(0);
    ASSERT_NE((dmRender::HGpuRenderBatch)0, batch);
    ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(arguments), arguments));
    ASSERT_EQ(6u, arguments[0]);
    ASSERT_EQ(2u, arguments[1]);

    for (uint32_t i = 0; i < 2; ++i)
    {
        dmRender::DeleteRenderItem(m_Render, items[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

#if defined(DM_TEST_GPU_VULKAN)
// A failed staging upload must draw through the CPU and retain dirty transforms
// so the next batch retries instead of reusing stale GPU output.
TEST_F(GpuIndirectTest, FailedVulkanWorldUploadRetries)
{
    const uint32_t count = 1025;
    dmArray<dmRender::HRenderItem> items;
    dmArray<uint32_t> slots;
    items.SetCapacity(count);
    slots.SetCapacity(count);
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    for (uint32_t i = 0; i < count - 1; ++i)
    {
        dmRender::HRenderItem item = dmRender::NewRenderItem(m_Render, dispatch, i);
        items.Push(item);
        slots.Push((uint32_t)item);
        dmRender::SetBoundingOBB(m_Render, item, Vector3(-0.1f), Vector3(0.1f));
        dmRender::SetRenderItemGpuDriven(m_Render, item, true);
        dmRender::Enable(m_Render, item, true);
    }

    dmRender::RenderObject object;
    object.Init();
    object.m_VertexCount = 3;
    object.m_IndexType = dmGraphics::TYPE_UNSIGNED_INT;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots.Begin(), count - 1, WORLD_LAYOUT));
    ASSERT_NE((dmRender::HGpuRenderBatch)0, m_Render->m_GpuCullingContext.GetRenderBatch(0));
    dmRender::ClearRenderObjects(m_Render);

    dmRender::HRenderItem last = dmRender::NewRenderItem(m_Render, dispatch, count - 1);
    items.Push(last);
    slots.Push((uint32_t)last);
    dmRender::SetBoundingOBB(m_Render, last, Vector3(-0.1f), Vector3(0.1f));
    dmRender::SetRenderItemGpuDriven(m_Render, last, true);
    dmRender::Enable(m_Render, last, true);

    for (uint32_t i = 0; i < count - 1; ++i)
    {
        if (i != 1)
        {
            dmRender::SetWorldTransform(m_Render, items[i], Matrix4::translation(Vector3(0.25f, 0, 0)));
        }
    }

    g_FailedMemoryMappings = 0;
    g_FailVulkanMemoryMapping = true;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots.Begin(), count, WORLD_LAYOUT));
    ASSERT_EQ(1u, g_FailedMemoryMappings);
    ASSERT_EQ((dmRender::HGpuRenderBatch)0, m_Render->m_GpuCullingContext.GetRenderBatch(0));
    ASSERT_EQ(count, object.m_InstanceCount);
    ASSERT_EQ(count - 1, m_Render->m_GpuCullingContext.m_DirtyWorldSlots.Size());

    dmRender::ClearRenderObjects(m_Render);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots.Begin(), count, WORLD_LAYOUT));
    dmRender::HGpuRenderBatch batch = m_Render->m_GpuCullingContext.GetRenderBatch(0);
    ASSERT_NE((dmRender::HGpuRenderBatch)0, batch);
    ASSERT_TRUE(m_Render->m_GpuCullingContext.m_DirtyWorldSlots.Empty());
    Matrix4 actual;
    ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_InstanceBuffer, 0, sizeof(actual), &actual));
    ASSERT_EQ(0.25f, actual.getTranslation().getX());
    ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_InstanceBuffer, sizeof(actual), sizeof(actual), &actual));
    ASSERT_EQ(0.0f, actual.getTranslation().getX());
    ASSERT_EQ(1.0f, actual.getElem(0, 0));
    ASSERT_EQ(1.0f, actual.getElem(3, 3));

    for (uint32_t i = 0; i < count; ++i)
    {
        dmRender::DeleteRenderItem(m_Render, items[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}
#endif

// A growing batch must reserve output capacity and reuse it for the next draw.
TEST_F(GpuIndirectTest, GrowBatchOutputCapacity)
{
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::HRenderItem items[4];
    uint32_t slots[4];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Render, dispatch, 0);
        slots[i] = (uint32_t)items[i];
        dmRender::SetBoundingOBB(m_Render, items[i], Vector3(-0.1f), Vector3(0.1f));
        dmRender::SetRenderItemGpuDriven(m_Render, items[i], true);
        dmRender::Enable(m_Render, items[i], true);
    }

    dmRender::RenderObject object;
    object.m_VertexCount = 3;
    object.m_IndexType = dmGraphics::TYPE_UNSIGNED_SHORT;
    const uint32_t expected_bytes[] = { 64, 128, 256, 256 };
    dmGraphics::HStorageBuffer third_output = 0;
    for (uint32_t count = 1; count <= DM_ARRAY_SIZE(items); ++count)
    {
        dmRender::ClearRenderObjects(m_Render);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots, count, WORLD_LAYOUT));
        dmRender::HGpuRenderBatch batch = m_Render->m_GpuCullingContext.GetRenderBatch(0);
        ASSERT_NE((dmRender::HGpuRenderBatch)0, batch);
        ASSERT_EQ(expected_bytes[count - 1], dmGraphics::GetStorageBufferSize(m_Graphics, batch->m_InstanceBuffer));
        if (count == 3)
        {
            third_output = batch->m_InstanceBuffer;
        }
        else if (count == 4)
        {
            ASSERT_EQ(third_output, batch->m_InstanceBuffer);
        }
    }

    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        dmRender::DeleteRenderItem(m_Render, items[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

// Two static views must retain independent counts. Moving one camera should
// only recompute its own output, and removing it should release that output.
TEST_F(GpuIndirectTest, ReuseCameraOutputs)
{
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::HRenderItem item = dmRender::NewRenderItem(m_Render, dispatch, 0);
    dmRender::SetBoundingSphere(m_Render, item, Point3(0), 0.1f);
    dmRender::SetRenderItemGpuDriven(m_Render, item, true);
    dmRender::Enable(m_Render, item, true);

    dmRender::GpuCullingContext& gpu = m_Render->m_GpuCullingContext;
    dmRender::RenderObject objects[2];
    dmRender::FrustumOptions options;
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    uint32_t slot = (uint32_t)item;
    for (uint32_t frame = 0; frame < 4; ++frame)
    {
        BeginPreparedFrame(m_Render, dispatch, 0);
        uint32_t views = frame == 3 ? 1 : 2;
        for (uint32_t view = 0; view < views; ++view)
        {
            float x = view == 1 && frame < 2 ? 5.0f : 0.0f;
            options.m_Matrix = Matrix4::orthographic(x - 1, x + 1, -1, 1, -1, 1);
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
            objects[view].m_VertexCount = 3;
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &objects[view], &slot, 1, WORLD_LAYOUT));
            dmRender::HGpuRenderBatch batch = gpu.GetRenderBatch(0);
            ASSERT_NE((dmRender::HGpuRenderBatch)0, batch);
            ASSERT_EQ(frame == 0 || (frame == 2 && view == 1), batch->m_StatisticsDirty != 0);
            batch->m_StatisticsDirty = 0;
        }

        dmRender::ClearRenderObjects(m_Render);
        ASSERT_EQ(views, gpu.m_Batches.Size());
        for (uint32_t view = 0; view < views; ++view)
        {
            uint32_t arguments[5];
            ASSERT_TRUE(ReadBuffer(m_Graphics, gpu.m_Batches[view]->m_ArgumentBuffer, 0, sizeof(arguments), arguments));
            ASSERT_EQ(view == 1 && frame < 2 ? 0u : 1u, arguments[1]);
        }
    }

    dmRender::DeleteRenderItem(m_Render, item);
    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

// Verifies compacted mixed bounds against CPU visibility and checks every matrix;
// guards against omitted workgroups, stale instance data and duplicate instances.
TEST_F(GpuIndirectTest, CompactionAndInstanceMatrices)
{
    m_Render->m_GpuCullingContext.m_StatisticsEnabled = 1;
    const uint32_t                count = 389;
    dmRender::HRenderItem         items[count];
    uint32_t                      slots[count];
    Matrix4                       worlds[count];
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::RenderListBegin(m_Render);
    for (uint32_t i = 0; i < count; ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Render, dispatch, i);
        slots[i] = (uint32_t)items[i];
        Vector3 center((i % 17) * 0.31f - 2.5f, ((i / 17) % 17) * 0.27f - 2.1f, (i % 7) * 0.43f - 1.3f);
        worlds[i] = Matrix4::rotationZ(i * 0.17f) * Matrix4::scale(Vector3(1.5f, -0.4f, 0.8f));
        worlds[i].setTranslation(center);
        worlds[i].setCol(1, worlds[i].getCol(1) + worlds[i].getCol(0) * 0.3f);
        dmRender::SetMaterial(m_Render, items[i], 0);
        if (i % 3 == 0)
        {
            dmRender::SetBoundingSphere(m_Render, items[i], Point3(center), 0.5f);
        }
        else if (i % 3 == 1)
        {
            dmRender::SetBoundingAABB(m_Render, items[i], center - Vector3(0.2f), center + Vector3(0.2f));
        }
        else
        {
            dmRender::SetBoundingOBB(m_Render, items[i], Vector3(-0.2f), Vector3(0.2f));
        }

        dmRender::SetRenderItemGpuDriven(m_Render, items[i], true);
        ASSERT_TRUE(dmRender::SetWorldTransform(m_Render, items[i], worlds[i]));
        ASSERT_TRUE(dmRender::Enable(m_Render, items[i], true));
    }

    // Exact plane contact remains visible; point bounds are valid volumes.
    dmRender::SetBoundingSphere(m_Render, items[0], Point3(1.5f, 0, 0), 0.5f);
    dmRender::SetBoundingSphere(m_Render, items[1], Point3(1.5001f, 0, 0), 0.5f);
    dmRender::SetBoundingAABB(m_Render, items[2], Vector3(1, 0, 0), Vector3(2, 0, 0));
    dmRender::SetBoundingAABB(m_Render, items[3], Vector3(1.0001f, 0, 0), Vector3(2, 0, 0));
    dmRender::SetBoundingOBB(m_Render, items[4], Vector3(-0.5f), Vector3(0.5f));
    worlds[4] = Matrix4::translation(Vector3(1.5f, 0, 0));
    dmRender::SetWorldTransform(m_Render, items[4], worlds[4]);
    dmRender::SetBoundingOBB(m_Render, items[5], Vector3(-0.5f), Vector3(0.5f));
    worlds[5] = Matrix4::translation(Vector3(1.5001f, 0, 0));
    dmRender::SetWorldTransform(m_Render, items[5], worlds[5]);
    dmRender::SetBoundingAABB(m_Render, items[6], Vector3(0), Vector3(0));
    dmRender::SubmitRenderListDispatch(m_Render, dispatch);
    dmRender::HGpuRenderBatch batch = 0;
    dmRender::RenderObject    object;
    object.m_VertexCount = 36;
    object.m_VertexStart = 12;
    object.m_IndexType = dmGraphics::TYPE_UNSIGNED_SHORT;
    dmRender::FrustumOptions options;
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    const Matrix4 matrices[] = {
        Matrix4::orthographic(-1, 1, -1, 1, -1, 1),
        Matrix4::perspective(1.2f, 1.5f, 0.1f, 5.0f) * Matrix4::lookAt(Point3(1, 2, 4), Point3(0, 0, 0), Vector3(0, 1, 0)),
        Matrix4::orthographic(100, 110, 100, 110, 100, 110),
        Matrix4::orthographic(-10, 10, -10, 10, -10, 10)
    };
    for (uint32_t phase = 0; phase < 10; ++phase)
    {
        options.m_Matrix = matrices[phase % 4];
        options.m_NumPlanes = phase % 2 ? dmRender::FRUSTUM_PLANES_SIDES : dmRender::FRUSTUM_PLANES_ALL;
        dmRender::FrustumOptions* frustum_options = phase == 8 ? 0 : &options;
        Matrix4                   view = Matrix4::rotationY(phase * 0.25f);
        dmRender::SetViewMatrix(m_Render, view);
        if (phase == 4)
        {
            ASSERT_TRUE(dmRender::Enable(m_Render, items[10], false));
            ASSERT_TRUE(dmRender::DeleteRenderItem(m_Render, items[11]));
            items[11] = dmRender::NewRenderItem(m_Render, dispatch, 11);
            ASSERT_EQ(slots[11], (uint32_t)items[11]);
            worlds[11] = Matrix4::translation(Vector3(0, 0, 0));
            dmRender::SetMaterial(m_Render, items[11], 0);
            dmRender::SetBoundingSphere(m_Render, items[11], Point3(0, 0, 0), 0.5f);
            dmRender::SetRenderItemGpuDriven(m_Render, items[11], true);
            ASSERT_TRUE(dmRender::SetWorldTransform(m_Render, items[11], worlds[11]));
            ASSERT_TRUE(dmRender::Enable(m_Render, items[11], true));
        }

        dmRender::ClearRenderObjects(m_Render);
        dmGraphics::HProgram program = m_Render->m_GpuCullingContext.m_Program;
        m_Render->m_GpuCullingContext.m_Program = 0;
        for (uint32_t i = 0; i < count; ++i)
        {
            m_Render->m_RenderList[slots[i]].m_FrustumHash = dmRender::FRUSTUM_HASH_UNINITIALIZED;
        }

        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, frustum_options, dmRender::SORT_NONE));
        bool     expected[count];
        uint32_t expected_count = 0;
        for (uint32_t i = 0; i < count; ++i)
        {
            expected[i] = (phase < 4 || i != 10) && m_Render->m_RenderList[slots[i]].m_Visibility == dmRender::VISIBILITY_FULL;
            expected_count += expected[i];
        }

        m_Render->m_GpuCullingContext.m_Program = program;
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, frustum_options, dmRender::SORT_NONE));
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots, count, WORLD_NORMAL_LAYOUT));
        batch = m_Render->m_GpuCullingContext.m_Batches[0];
        uint32_t arguments[5];
        ASSERT_EQ(dmGraphics::BUFFER_READBACK_PENDING, dmGraphics::PollStorageBufferReadback(batch->m_Readback, arguments));
        ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(arguments), arguments));
        uint32_t snapshot[5];
        ASSERT_TRUE(ReadSnapshot(batch->m_Readback, snapshot));
        ASSERT_EQ(36u, arguments[0]);
        ASSERT_EQ(expected_count, arguments[1]);
        ASSERT_EQ(6u, arguments[2]);
        Matrix4 instances[count * 2];
        ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_InstanceBuffer, 0, sizeof(instances), instances));
        // Compare with the conventional draw order across workgroup boundaries.
        uint32_t match = 0;
        for (uint32_t j = 0; j < expected_count; ++j)
        {
            while (match < count && !expected[match])
            {
                ++match;
            }

            ASSERT_LT(match, count);
            ASSERT_EQ(0, memcmp(&worlds[match], &instances[j * 2], sizeof(Matrix4)));
            Matrix4 normal = transpose(inverse(view * worlds[match++]));
            for (uint32_t c = 0; c < 4; ++c)
            {
                for (uint32_t r = 0; r < 4; ++r)
                {
                    ASSERT_NEAR(normal.getElem(c, r), instances[j * 2 + 1].getElem(c, r), 0.0001f);
                }
            }
        }

        dmRender::ClearRenderObjects(m_Render);
        dmGraphics::HStorageBuffer instances_buffer = batch->m_InstanceBuffer;
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, frustum_options, dmRender::SORT_NONE));
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots, count, WORLD_NORMAL_LAYOUT));
        batch = m_Render->m_GpuCullingContext.m_Batches[0];
        ASSERT_EQ(instances_buffer, batch->m_InstanceBuffer);
        ASSERT_EQ(0u, m_Render->m_GpuCullingContext.m_DirtyBoundsSlots.Size());
        ASSERT_EQ(0u, m_Render->m_GpuCullingContext.m_DirtyWorldSlots.Size());
    }

    // Changing only the view still refreshes normal matrices, and changing the
    // indexed subrange cannot reuse stale indirect arguments.
    dmRender::ClearRenderObjects(m_Render);
    Matrix4 view = Matrix4::rotationY(2.0f);
    dmRender::SetViewMatrix(m_Render, view);
    object.m_VertexStart = 20;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots, count, WORLD_NORMAL_LAYOUT));
    batch = m_Render->m_GpuCullingContext.m_Batches[0];
    uint32_t arguments[5];
    ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(arguments), arguments));
    ASSERT_EQ(10u, arguments[2]);
    ASSERT_NE(0u, arguments[1]);
    Matrix4 instance[2];
    ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_InstanceBuffer, 0, sizeof(instance), instance));
    Matrix4 normal = transpose(inverse(view * instance[0]));
    for (uint32_t c = 0; c < 4; ++c)
    {
        for (uint32_t r = 0; r < 4; ++r)
        {
            ASSERT_NEAR(normal.getElem(c, r), instance[1].getElem(c, r), 0.0001f);
        }
    }

    dmRender::ClearRenderObjects(m_Render);
    dmGraphics::EnableState(m_Graphics, dmGraphics::STATE_BLEND);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_TRUE(dmRender::IsRenderItemGpuDriven(m_Render, items[0]));
    dmGraphics::DisableState(m_Graphics, dmGraphics::STATE_BLEND);
    for (uint32_t i = 0; i < count; ++i)
    {
        ASSERT_TRUE(dmRender::DeleteRenderItem(m_Render, items[i]));
    }

    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

// Verifies packed mat3 normals in world-first, normal-first and normal-only
// layouts, guarding against writes past the nine-float normal matrix.
TEST_F(GpuIndirectTest, PackedNormalMatrices)
{
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::HRenderItem items[2];
    uint32_t slots[2];
    Matrix4 worlds[2] = {
        Matrix4::rotationY(0.35f) * Matrix4::scale(Vector3(2, 3, 4)),
        Matrix4::translation(Vector3(1, 0, 0)) * Matrix4::rotationX(0.7f) * Matrix4::scale(Vector3(5, 6, 7))
    };
    Matrix4 view = Matrix4::rotationZ(0.2f);
    dmRender::SetViewMatrix(m_Render, view);
    for (uint32_t i = 0; i < 2; ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Render, dispatch, 0);
        slots[i] = (uint32_t)items[i];
        dmRender::SetBoundingOBB(m_Render, items[i], Vector3(-0.1f), Vector3(0.1f));
        dmRender::SetWorldTransform(m_Render, items[i], worlds[i]);
        dmRender::SetRenderItemGpuDriven(m_Render, items[i], true);
        dmRender::Enable(m_Render, items[i], true);
    }

    dmGraphics::HStorageBuffer previous_output = 0;
    const dmRender::InstanceTransformLayout layouts[] = {
        { 100, 0, 64, 3 },
        { 100, 36, 0, 3 },
        { 36, -1, 0, 3 },
    };
    for (uint32_t index = 0; index < DM_ARRAY_SIZE(layouts); ++index)
    {
        const dmRender::InstanceTransformLayout& layout = layouts[index];
        dmRender::ClearRenderObjects(m_Render);
        dmRender::RenderObject object;
        object.m_VertexCount = 36;
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots, 2, layout));
        dmRender::HGpuRenderBatch batch = m_Render->m_GpuCullingContext.m_Batches[0];
        // Swapping the two matrix offsets changes the output, but the same storage still fits.
        if (index && layouts[index - 1].m_Stride == layout.m_Stride)
        {
            ASSERT_EQ(previous_output, batch->m_InstanceBuffer);
        }

        previous_output = batch->m_InstanceBuffer;
        uint32_t arguments[5];
        ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(arguments), arguments));
        ASSERT_EQ(2u, arguments[1]);
        float actual[50];
        ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_InstanceBuffer, 0, 2 * layout.m_Stride, actual));
        bool seen[2] = {};
        for (uint32_t i = 0; i < 2; ++i)
        {
            const uint8_t* instance = (const uint8_t*)actual + i * layout.m_Stride;
            const float* normal = (const float*)(instance + layout.m_NormalOffset);
            uint32_t match = 2;
            for (uint32_t j = 0; j < 2; ++j)
            {
                Matrix4 expected = transpose(inverse(view * worlds[j]));
                if (fabsf(expected.getElem(0, 0) - normal[0]) < 0.0001f)
                {
                    match = j;
                }
            }

            ASSERT_NE(2u, match);
            ASSERT_FALSE(seen[match]);
            seen[match] = true;
            if (layout.m_WorldOffset >= 0)
            {
                ASSERT_EQ(0, memcmp(instance + layout.m_WorldOffset, &worlds[match], sizeof(Matrix4)));
            }

            Matrix4 expected = transpose(inverse(view * worlds[match]));
            for (uint32_t column = 0; column < 3; ++column)
            {
                for (uint32_t row = 0; row < 3; ++row)
                {
                    ASSERT_NEAR(expected.getElem(column, row), normal[column * 3 + row], 0.0001f);
                }
            }
        }
    }

    for (uint32_t i = 0; i < 2; ++i)
    {
        dmRender::DeleteRenderItem(m_Render, items[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

// Verifies rendering needs no visibility readback by default, and opt-in
// statistics catch up after a pending copy, without copying cached counts again.
TEST_F(GpuIndirectTest, OptionalVisibilityStatistics)
{
    ASSERT_FALSE(m_Render->m_GpuCullingContext.m_StatisticsEnabled);
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::RenderListBegin(m_Render);
    dmRender::HRenderItem item = dmRender::NewRenderItem(m_Render, dispatch, 0);
    dmRender::SetBoundingOBB(m_Render, item, Vector3(-0.5f), Vector3(0.5f));
    dmRender::SetRenderItemGpuDriven(m_Render, item, true);
    dmRender::Enable(m_Render, item, true);
    dmRender::SubmitRenderListDispatch(m_Render, dispatch);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, 0, dmRender::SORT_NONE));
    uint32_t                  slot = (uint32_t)item;
    dmRender::HGpuRenderBatch batch = 0;
    dmRender::RenderObject    object;
    object.m_VertexCount = 36;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
    batch = m_Render->m_GpuCullingContext.m_Batches[0];
    ASSERT_EQ((dmGraphics::HAsyncBufferReadback)0, batch->m_Readback);
    uint32_t arguments[5];
    ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(arguments), arguments));
    ASSERT_EQ(1u, arguments[1]);

    m_Render->m_GpuCullingContext.m_StatisticsEnabled = 1;
    dmRender::SetWorldTransform(m_Render, item, Matrix4::translation(Vector3(1, 0, 0)));
    dmRender::ClearRenderObjects(m_Render);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
    batch = m_Render->m_GpuCullingContext.m_Batches[0];
    ASSERT_NE((dmGraphics::HAsyncBufferReadback)0, batch->m_Readback);
    ASSERT_EQ(dmGraphics::BUFFER_READBACK_PENDING, dmGraphics::PollStorageBufferReadback(batch->m_Readback, arguments));
    dmGraphics::HAsyncBufferReadback first = batch->m_Readback;
    dmRender::Enable(m_Render, item, false);
    dmRender::ClearRenderObjects(m_Render);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
    batch = m_Render->m_GpuCullingContext.m_Batches[0];
    ASSERT_EQ(first, batch->m_Readback);
    ASSERT_TRUE(batch->m_StatisticsDirty);
    ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(arguments), arguments));
    ASSERT_EQ(0u, arguments[1]);
    dmRender::ClearRenderObjects(m_Render);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
    batch = m_Render->m_GpuCullingContext.m_Batches[0];
    ASSERT_NE((dmGraphics::HAsyncBufferReadback)0, batch->m_Readback);
    ASSERT_FALSE(batch->m_StatisticsDirty);
    ASSERT_EQ(1u, batch->m_StatisticsCandidates);
    ASSERT_EQ(1u, batch->m_StatisticsVisible);
    CompleteFrame();
    dmGraphics::BeginFrame(m_Graphics);
    dmRender::ClearRenderObjects(m_Render);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
    batch = m_Render->m_GpuCullingContext.m_Batches[0];
    ASSERT_EQ((dmGraphics::HAsyncBufferReadback)0, batch->m_Readback);
    ASSERT_EQ(0u, batch->m_StatisticsVisible);
    dmRender::DeleteRenderItem(m_Render, item);
    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

// Invalid byte ranges must be rejected before backend dispatch, leaving later
// valid partial snapshots and the frame's command encoder usable.
TEST_F(GpuIndirectTest, ReadbackRequestValidation)
{
    uint32_t values[] = { 36, 7, 2, 0, 0 };
    dmGraphics::HStorageBuffer buffer = dmGraphics::NewStorageBuffer(m_Graphics, sizeof(values), values, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
    ASSERT_NE((dmGraphics::HStorageBuffer)0, buffer);
    const uint32_t requests[][2] = { { 1, 4 }, { 0, 1 }, { 0, 0 }, { sizeof(values), 4 } };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(requests); ++i)
    {
        ASSERT_EQ((dmGraphics::HAsyncBufferReadback)0, dmGraphics::RequestStorageBufferReadback(m_Graphics, buffer, requests[i][0], requests[i][1]));
    }

    uint32_t result[2];
    ASSERT_TRUE(ReadBuffer(m_Graphics, buffer, sizeof(uint32_t), sizeof(result), result));
    ASSERT_EQ(7u, result[0]);
    ASSERT_EQ(2u, result[1]);
    dmGraphics::DeleteStorageBuffer(m_Graphics, buffer);
}

#if !defined(DM_TEST_GPU_WEBGPU)
// Failed optional snapshots must leave indirect rendering usable and retry the
// same cached visibility after native allocation or mapping recovers.
TEST_F(GpuIndirectTest, OptionalStatisticsAllocationFailure)
{
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::RenderListBegin(m_Render);
    dmRender::HRenderItem item = dmRender::NewRenderItem(m_Render, dispatch, 0);
    dmRender::SetBoundingOBB(m_Render, item, Vector3(-0.5f), Vector3(0.5f));
    dmRender::SetRenderItemGpuDriven(m_Render, item, true);
    dmRender::Enable(m_Render, item, true);
    dmRender::SubmitRenderListDispatch(m_Render, dispatch);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, 0, dmRender::SORT_NONE));
    uint32_t slot = (uint32_t)item;
    dmRender::RenderObject object;
    object.m_VertexCount = 36;
    uint32_t failure_count = 1;
#if defined(DM_TEST_GPU_VULKAN)
    failure_count = 3;
#endif
    for (uint32_t failure = 0; failure < failure_count; ++failure)
    {
        m_Render->m_GpuCullingContext.m_StatisticsEnabled = 0;
        dmRender::SetWorldTransform(m_Render, item, Matrix4::translation(Vector3(0.1f * (failure + 1), 0, 0)));
        dmRender::ClearRenderObjects(m_Render);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
        dmRender::HGpuRenderBatch batch = m_Render->m_GpuCullingContext.m_Batches[0];
        ASSERT_TRUE(batch->m_StatisticsDirty);
        ASSERT_EQ((dmGraphics::HAsyncBufferReadback)0, batch->m_Readback);

#if defined(DM_TEST_GPU_VULKAN)
        g_FailedBufferLength = failure < 2 ? 5 * sizeof(uint32_t) : 0;
        g_FailVulkanMemoryAllocation = failure == 1;
        g_FailVulkanMemoryMapping = failure == 2;
        g_FailedBufferAllocations = 0;
        g_FailedMemoryMappings = 0;
#else
        dmGraphics::MetalContext* metal = (dmGraphics::MetalContext*)m_Graphics;
        FailMetalBufferLength(metal->m_Device, 5 * sizeof(uint32_t));
#endif
        m_Render->m_GpuCullingContext.m_StatisticsEnabled = 1;
        dmRender::ClearRenderObjects(m_Render);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
        ASSERT_EQ(batch, m_Render->m_GpuCullingContext.m_RenderBatches.Back());
        ASSERT_EQ((dmGraphics::HAsyncBufferReadback)0, batch->m_Readback);
        ASSERT_TRUE(batch->m_StatisticsDirty);
#if defined(DM_TEST_GPU_VULKAN)
        ASSERT_EQ(failure < 2 ? 1u : 0u, g_FailedBufferAllocations);
        ASSERT_EQ(failure == 2 ? 1u : 0u, g_FailedMemoryMappings);
        g_FailedBufferLength = 0;
#else
        ASSERT_EQ(1u, g_FailedBufferAllocations);
        RestoreMetalBufferAllocation();
#endif

        dmRender::ClearRenderObjects(m_Render);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
        ASSERT_EQ(batch, m_Render->m_GpuCullingContext.m_RenderBatches.Back());
        ASSERT_NE((dmGraphics::HAsyncBufferReadback)0, batch->m_Readback);
        ASSERT_FALSE(batch->m_StatisticsDirty);
        CompleteFrame();
        dmGraphics::BeginFrame(m_Graphics);
        uint32_t arguments[5];
        ASSERT_TRUE(ReadSnapshot(batch->m_Readback, arguments));
        ASSERT_EQ(36u, arguments[0]);
        ASSERT_EQ(1u, arguments[1]);
    }

    dmRender::DeleteRenderItem(m_Render, item);
    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}
#endif

#if defined(DM_TEST_GPU_WEBGPU)
// A resize can discard the encoder before submission. A later frame must
// never make a discarded copy look like a valid visibility count.
TEST_F(GpuIndirectTest, ReadbackDiscardedOnResize)
{
    uint32_t                         value = 7;
    uint32_t                         result = 0;
    dmGraphics::HStorageBuffer       buffer = dmGraphics::NewStorageBuffer(m_Graphics, sizeof(value), &value, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
    dmGraphics::HAsyncBufferReadback snapshot = dmGraphics::RequestStorageBufferReadback(m_Graphics, buffer, 0, sizeof(value));
    ASSERT_NE((dmGraphics::HAsyncBufferReadback)0, snapshot);

    // Simulate a resize after the copy was recorded, without resizing the window.
    dmGraphics::WebGPUContext* context = (dmGraphics::WebGPUContext*)m_Graphics;
    ++context->m_WindowResizeGeneration;
    CompleteFrame();
    dmGraphics::BeginFrame(m_Graphics);
    ASSERT_EQ(dmGraphics::BUFFER_READBACK_FAILED, dmGraphics::PollStorageBufferReadback(snapshot, &result));
    dmGraphics::DeleteStorageBufferReadback(snapshot);
    ASSERT_TRUE(ReadBuffer(m_Graphics, buffer, 0, sizeof(value), &result));
    ASSERT_EQ(value, result);
    dmGraphics::DeleteStorageBuffer(m_Graphics, buffer);
}

// A failed map must release its request and retry even for a stationary view.
TEST_F(GpuIndirectTest, OptionalStatisticsMapFailure)
{
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::HRenderItem item = dmRender::NewRenderItem(m_Render, dispatch, 0);
    dmRender::SetBoundingOBB(m_Render, item, Vector3(-0.5f), Vector3(0.5f));
    dmRender::SetRenderItemGpuDriven(m_Render, item, true);
    dmRender::Enable(m_Render, item, true);
    dmRender::GpuCullingContext& gpu = m_Render->m_GpuCullingContext;
    gpu.m_StatisticsEnabled = 1;

    dmRender::RenderObject object;
    object.m_VertexCount = 36;
    uint32_t slot = (uint32_t)item;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
    dmRender::HGpuRenderBatch batch = gpu.m_Batches[0];
    ASSERT_NE((dmGraphics::HAsyncBufferReadback)0, batch->m_Readback);
    CompleteFrame();
    dmGraphics::BeginFrame(m_Graphics);

    // Simulate the callback's failure result before the first poll. No real
    // mapping is in flight, so this does not depend on GPU completion timing.
    dmGraphics::WebGPUAsyncBufferReadback* request = (dmGraphics::WebGPUAsyncBufferReadback*)batch->m_Readback;
    request->m_MapStarted = true;
    dmAtomicStore32(&request->m_Status, dmGraphics::BUFFER_READBACK_FAILED);
    uint32_t arguments[5];
    ASSERT_EQ(dmGraphics::BUFFER_READBACK_FAILED, dmGraphics::PollStorageBufferReadback(batch->m_Readback, arguments));
    ASSERT_FALSE(batch->m_StatisticsDirty);

    dmRender::ClearRenderObjects(m_Render);
    dmRender::RenderListBegin(m_Render);
    dmRender::RenderListEnd(m_Render);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
    ASSERT_NE((dmGraphics::HAsyncBufferReadback)0, batch->m_Readback);
    ASSERT_EQ(gpu.m_Frame, batch->m_ReadbackFrame);
    ASSERT_EQ(0u, batch->m_StatisticsCandidates);
    CompleteFrame();
    ASSERT_TRUE(ReadSnapshot(batch->m_Readback, arguments));
    ASSERT_EQ(1u, arguments[1]);
    dmGraphics::BeginFrame(m_Graphics);
    dmRender::DeleteRenderItem(m_Render, item);
    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}
#endif

// Checks that asynchronous readback captures the requested GPU ordering point,
// rather than reading a source buffer subsequently overwritten by another draw.
TEST_F(GpuIndirectTest, AsynchronousSnapshot)
{
    uint32_t                         before[] = { 36, 7, 0, 0, 0 };
    uint32_t                         after[] = { 36, 0, 0, 0, 0 };
    uint32_t                         result[5];
    dmGraphics::HStorageBuffer       buffer = dmGraphics::NewStorageBuffer(m_Graphics, sizeof(before), before, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
    dmGraphics::HAsyncBufferReadback snapshot = dmGraphics::RequestStorageBufferReadback(m_Graphics, buffer, 0, sizeof(before));
    ASSERT_EQ(dmGraphics::BUFFER_READBACK_PENDING, dmGraphics::PollStorageBufferReadback(snapshot, result));
    dmGraphics::SetStorageBufferSubData(m_Graphics, buffer, 0, sizeof(after), after);
    ASSERT_TRUE(ReadBuffer(m_Graphics, buffer, 0, sizeof(result), result));
    ASSERT_EQ(0u, result[1]);
    ASSERT_TRUE(ReadSnapshot(snapshot, result));
    ASSERT_EQ(7u, result[1]);
    dmGraphics::DeleteStorageBufferReadback(snapshot);
    dmGraphics::DeleteStorageBuffer(m_Graphics, buffer);
}

// Verifies snapshots survive source replacement and frame-slot reuse without an
// explicit GPU wait between frames, including deletion of a pending mapping.
TEST_F(GpuIndirectTest, ReadbackLifetimeAndFrameReuse)
{
    uint32_t                         before[] = { 36, 7, 2, 0, 0 };
    uint32_t                         after[] = { 12, 0, 1, 0, 0 };
    uint32_t                         result[5];
    dmGraphics::HStorageBuffer       buffer = dmGraphics::NewStorageBuffer(m_Graphics, sizeof(before), before, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
    dmGraphics::HAsyncBufferReadback snapshot = dmGraphics::RequestStorageBufferReadback(m_Graphics, buffer, 0, sizeof(before));
    dmGraphics::HAsyncBufferReadback discarded = dmGraphics::RequestStorageBufferReadback(m_Graphics, buffer, 0, sizeof(before));
    dmGraphics::DeleteStorageBufferReadback(discarded);
    dmGraphics::SetStorageBufferData(m_Graphics, buffer, sizeof(after), after, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
    dmGraphics::HAsyncBufferReadback mapped = dmGraphics::RequestStorageBufferReadback(m_Graphics, buffer, 0, sizeof(after));
    dmGraphics::Flip(m_Graphics);
    dmGraphics::BeginFrame(m_Graphics);
    dmGraphics::PollStorageBufferReadback(mapped, result);
    dmGraphics::DeleteStorageBufferReadback(mapped);
    dmGraphics::HAsyncBufferReadback frames[5];
    for (uint32_t frame = 0; frame < DM_ARRAY_SIZE(frames); ++frame)
    {
        uint32_t values[10] = { 12, frame, 1, 0, 0 };
        if (frame == 2)
        {
            dmGraphics::SetStorageBufferData(m_Graphics, buffer, sizeof(values), values, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
        }
        else
        {
            dmGraphics::SetStorageBufferSubData(m_Graphics, buffer, 0, sizeof(after), values);
        }

        frames[frame] = dmGraphics::RequestStorageBufferReadback(m_Graphics, buffer, 0, sizeof(after));
        dmGraphics::Flip(m_Graphics);
        dmGraphics::BeginFrame(m_Graphics);
    }

    CompleteFrame();
    dmGraphics::BeginFrame(m_Graphics);
    for (uint32_t frame = 0; frame < DM_ARRAY_SIZE(frames); ++frame)
    {
        ASSERT_TRUE(ReadSnapshot(frames[frame], result));
        ASSERT_EQ(frame, result[1]);
        dmGraphics::DeleteStorageBufferReadback(frames[frame]);
    }

    ASSERT_TRUE(ReadSnapshot(snapshot, result));
    ASSERT_EQ(0, memcmp(before, result, sizeof(before)));
    ASSERT_TRUE(ReadBuffer(m_Graphics, buffer, 0, sizeof(result), result));
    after[1] = DM_ARRAY_SIZE(frames) - 1;
    ASSERT_EQ(0, memcmp(after, result, sizeof(after)));
    dmGraphics::DeleteStorageBufferReadback(snapshot);
    dmGraphics::DeleteStorageBuffer(m_Graphics, buffer);
}

#if !defined(DM_TEST_GPU_WEBGPU)
// Native allocation failures must preserve queued GPU work and old storage,
// recover visible matrices on the CPU and allow subsequent indirect draws.
TEST_F(GpuIndirectTest, NativeAllocationFailureFallback)
{
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::HRenderItem         items[2];
    uint32_t                      slots[2];
    Matrix4                       world = Matrix4::translation(Vector3(0.25f, 0, 0));
    for (uint32_t i = 0; i < 2; ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Render, dispatch, 0);
        slots[i] = (uint32_t)items[i];
        dmRender::SetBoundingOBB(m_Render, items[i], Vector3(-0.1f), Vector3(0.1f));
        dmRender::SetWorldTransform(m_Render, items[i], i ? Matrix4::translation(Vector3(100, 0, 0)) : world);
        dmRender::SetRenderItemGpuDriven(m_Render, items[i], true);
        dmRender::Enable(m_Render, items[i], true);
    }

    dmIntersection::CreateFrustumFromMatrix(Matrix4::identity(), true, 6, m_Render->m_GpuCullingContext.m_Frustum);
    dmRender::RenderObject object;
    object.m_VertexCount = 3;
    object.m_IndexType = dmGraphics::TYPE_UNSIGNED_SHORT;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots, 1, WORLD_LAYOUT));
    dmRender::HGpuRenderBatch batch = m_Render->m_GpuCullingContext.m_Batches[0];
    dmGraphics::HStorageBuffer       old_membership = batch->m_SlotBuffer;
    dmGraphics::HAsyncBufferReadback snapshot = dmGraphics::RequestStorageBufferReadback(m_Graphics, batch->m_ArgumentBuffer, 0, 5 * sizeof(uint32_t));

#if defined(DM_TEST_GPU_VULKAN)
    const uint32_t failure_count = 2; // Buffer creation and device memory allocation.
#else
    const uint32_t failure_count = 1;
    dmGraphics::MetalContext* metal = (dmGraphics::MetalContext*)m_Graphics;
    dmGraphics::MetalStorageBuffer* native = (dmGraphics::MetalStorageBuffer*)old_membership;
    MTL::Buffer* allocation = native->m_DeviceBuffer.m_Buffer;
#endif

    for (uint32_t failure = 0; failure < failure_count; ++failure)
    {
        uint32_t data[2] = { 1, 2 };
#if defined(DM_TEST_GPU_VULKAN)
        g_FailedBufferLength = sizeof(data);
        g_FailedBufferAllocations = 0;
        g_FailVulkanMemoryAllocation = failure != 0;
        ASSERT_EQ((dmGraphics::HStorageBuffer)0, dmGraphics::NewStorageBuffer(m_Graphics, sizeof(data), data, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW));
#else
        FailMetalBufferLength(metal->m_Device, sizeof(data));
#endif
        ASSERT_EQ((dmGraphics::HStorageBuffer)0, dmGraphics::NewStorageBuffer(m_Graphics, sizeof(data), 0, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW));
        dmRender::ClearRenderObjects(m_Render);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots, 2, WORLD_LAYOUT));
        batch = m_Render->m_GpuCullingContext.m_Batches[0];
        ASSERT_EQ(old_membership, batch->m_SlotBuffer);
        ASSERT_EQ((dmRender::HGpuRenderBatch)0, m_Render->m_GpuCullingContext.GetRenderBatch(0));
        ASSERT_EQ(1u, object.m_InstanceCount);

#if defined(DM_TEST_GPU_VULKAN)
        g_FailedBufferLength = 0;
        dmGraphics::DeviceBuffer* fallback = (dmGraphics::DeviceBuffer*)object.m_VertexBuffers[1];
        ASSERT_EQ(VK_SUCCESS, fallback->m_Allocation.MapMemory(dmGraphics::VulkanGetDevice(m_Graphics)));
        ASSERT_EQ(0, memcmp(&world, fallback->m_Allocation.m_MappedDataPtr, sizeof(world)));
        fallback->m_Allocation.UnmapMemory(dmGraphics::VulkanGetDevice(m_Graphics));
#else
        dmGraphics::MetalDeviceBuffer* fallback = (dmGraphics::MetalDeviceBuffer*)object.m_VertexBuffers[1];
        ASSERT_EQ(0, memcmp(&world, fallback->m_Buffer->contents(), sizeof(world)));
        dmGraphics::SetStorageBufferData(m_Graphics, old_membership, sizeof(data), data, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
        RestoreMetalBufferAllocation();
        ASSERT_EQ(allocation, native->m_DeviceBuffer.m_Buffer);
#endif
        ASSERT_EQ(3u, g_FailedBufferAllocations);
        ASSERT_EQ(4u, dmGraphics::GetStorageBufferSize(m_Graphics, old_membership));
    }

    uint32_t arguments[5];
    ASSERT_TRUE(ReadBuffer(m_Graphics, old_membership, 0, sizeof(uint32_t), arguments));
    ASSERT_EQ(0u, arguments[0]);
    ASSERT_TRUE(ReadSnapshot(snapshot, arguments));
    ASSERT_EQ(1u, arguments[1]);
    dmGraphics::DeleteStorageBufferReadback(snapshot);
    dmRender::ClearRenderObjects(m_Render);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots, 2, WORLD_LAYOUT));
    batch = m_Render->m_GpuCullingContext.m_Batches[0];
    ASSERT_NE((dmRender::HGpuRenderBatch)0, m_Render->m_GpuCullingContext.m_RenderBatches.Back());
    ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(arguments), arguments));
    ASSERT_EQ(1u, arguments[1]);
    for (uint32_t i = 0; i < 2; ++i)
    {
        dmRender::DeleteRenderItem(m_Render, items[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}
#endif

// Verifies the native indexed indirect draw, including firstIndex and zero
// instances, and that a storage buffer can be consumed directly as vertex data.
TEST_F(GpuIndirectTest, IndirectDrawPixels)
{
    // Both the statistics copy and the indirect draw must see the compute shader's writes.
    m_Render->m_GpuCullingContext.m_StatisticsEnabled = 1;
    dmGraphics::HProgram program = NewDebugProgram();
    ASSERT_NE((dmGraphics::HProgram)0, program);
    dmGraphics::HUniformLocation location = dmGraphics::FindUniformLocation(program, "view_proj");
    ASSERT_NE(dmGraphics::INVALID_UNIFORM_LOCATION, location);

    float                      vertices[] = { -0.8f, -0.8f, 0, 1, 1, 0, 0, 1, 0.8f, -0.8f, 0, 1, 1, 0, 0, 1, 0, 0.8f, 0, 1, 1, 0, 0, 1 };
    uint16_t                   indices[] = { 99, 99, 0, 1, 2 };
    dmGraphics::HStorageBuffer vertex_storage = dmGraphics::NewStorageBuffer(m_Graphics, sizeof(vertices), vertices, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
    dmGraphics::HVertexBuffer  vertex_buffer = dmGraphics::GetStorageBufferVertexView(m_Graphics, vertex_storage);
    uint32_t                   indices32[] = { 99, 99, 0, 1, 2 };
    dmGraphics::HIndexBuffer   index_buffers[] = {
        dmGraphics::NewIndexBuffer(m_Graphics, sizeof(indices), indices, dmGraphics::BUFFER_USAGE_STATIC_DRAW),
        dmGraphics::NewIndexBuffer(m_Graphics, sizeof(indices32), indices32, dmGraphics::BUFFER_USAGE_STATIC_DRAW)
    };
    dmGraphics::HVertexStreamDeclaration streams = dmGraphics::NewVertexStreamDeclaration(m_Graphics);
    dmGraphics::AddVertexStream(streams, "position", 4, dmGraphics::TYPE_FLOAT, false);
    dmGraphics::AddVertexStream(streams, "color", 4, dmGraphics::TYPE_FLOAT, false);
    dmGraphics::HVertexDeclaration declaration = dmGraphics::NewVertexDeclaration(m_Graphics, streams);
    dmGraphics::DeleteVertexStreamDeclaration(streams);
    dmGraphics::RenderTargetCreationParams target_params = {};
    target_params.m_ColorBufferCreationParams[0].m_Width = target_params.m_ColorBufferParams[0].m_Width = 64;
    target_params.m_ColorBufferCreationParams[0].m_Height = target_params.m_ColorBufferParams[0].m_Height = 64;
    target_params.m_ColorBufferParams[0].m_Format = dmGraphics::TEXTURE_FORMAT_RGBA;
    target_params.m_ColorBufferCreationParams[0].m_UsageHintBits = dmGraphics::TEXTURE_USAGE_FLAG_SAMPLE;
    target_params.m_ColorBufferStoreOps[0] = dmGraphics::ATTACHMENT_OP_STORE;
    dmGraphics::HRenderTarget     target = dmGraphics::NewRenderTarget(m_Graphics, dmGraphics::BUFFER_TYPE_COLOR0_BIT, target_params);
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::HRenderItem         item = dmRender::NewRenderItem(m_Render, dispatch, 0);
    dmRender::SetRenderItemGpuDriven(m_Render, item, true);
    dmRender::Enable(m_Render, item, true);
    dmRender::SubmitRenderListDispatch(m_Render, dispatch);
    dmRender::HGpuRenderBatch batch = 0;
    dmRender::RenderObject    object;
    object.m_VertexCount = 3;
    object.m_VertexStart = 4;
    object.m_IndexType = dmGraphics::TYPE_UNSIGNED_SHORT;
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-1, 1, -1, 1, -1, 1);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    Matrix4 identity = Matrix4::identity();
    for (uint32_t format = 0; format < 2; ++format)
    {
        object.m_IndexType = format ? dmGraphics::TYPE_UNSIGNED_INT : dmGraphics::TYPE_UNSIGNED_SHORT;
        object.m_VertexStart = format ? 8 : 4;
        for (uint32_t visible = 0; visible < 2; ++visible)
        {
            dmRender::ClearRenderObjects(m_Render);
            dmRender::SetMaterial(m_Render, item, 0);
            dmRender::SetBoundingSphere(m_Render, item, Point3(visible ? 0 : 100, 0, 0), 0.1f);
            ASSERT_TRUE(dmRender::SetWorldTransform(m_Render, item, identity));
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
            uint32_t slot = (uint32_t)item;
            ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
            batch = m_Render->m_GpuCullingContext.m_Batches[0];
            ASSERT_NE((dmGraphics::HAsyncBufferReadback)0, batch->m_Readback);
            dmGraphics::RenderTargetBindingParams binding = {};
            dmGraphics::SetRenderTarget(m_Graphics, target, binding);
            dmGraphics::SetViewport(m_Graphics, 0, 0, 64, 64);
            dmGraphics::SetColorMask(m_Graphics, true, true, true, true);
            dmGraphics::DisableState(m_Graphics, dmGraphics::STATE_DEPTH_TEST);
            dmGraphics::DisableState(m_Graphics, dmGraphics::STATE_CULL_FACE);
            dmGraphics::Clear(m_Graphics, dmGraphics::BUFFER_TYPE_COLOR0_BIT, 0, 0, 0, 255, 1, 0);
            dmGraphics::EnableProgram(m_Graphics, program);
            dmGraphics::SetConstantM4(m_Graphics, &identity, 1, location);
            dmGraphics::EnableVertexBuffer(m_Graphics, vertex_buffer, 0);
            dmGraphics::EnableVertexDeclaration(m_Graphics, declaration, 0, 0, program);
            dmGraphics::DrawElementsIndirect(m_Graphics, dmGraphics::PRIMITIVE_TRIANGLES, object.m_IndexType, index_buffers[format], batch->m_ArgumentBuffer, 0);
            uint8_t pixel[4] = {};
            dmGraphics::ReadPixels(m_Graphics, 32, 32, 1, 1, pixel, sizeof(pixel));
            ASSERT_EQ(visible ? 255 : 0, pixel[2]);
            ASSERT_EQ(0u, pixel[0]);
            ASSERT_EQ(0u, pixel[1]);
            uint32_t arguments[5];
            ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(arguments), arguments));
            ASSERT_EQ(visible, arguments[1]);
            ASSERT_EQ(2u, arguments[2]);

            dmGraphics::DisableVertexDeclaration(m_Graphics, declaration);
            dmGraphics::DisableVertexBuffer(m_Graphics, vertex_buffer);
            dmGraphics::DisableProgram(m_Graphics);
            dmGraphics::SetRenderTarget(m_Graphics, 0, binding);
        }
    }

    dmRender::ClearRenderObjects(m_Render);
    dmRender::HMaterial override_material = dmRender::NewMaterial(m_Render, program);
    m_Render->m_Material = override_material;
    dmRender::SetBoundingSphere(m_Render, item, Point3(100, 0, 0), 0.1f);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_FALSE(dmRender::IsRenderItemGpuDriven(m_Render, item));
    ASSERT_EQ(dmRender::VISIBILITY_NONE, m_Render->m_RenderList[(uint32_t)item].m_Visibility);
    m_Render->m_Material = 0;
    dmGraphics::EnableState(m_Graphics, dmGraphics::STATE_DEPTH_TEST);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_TRUE(dmRender::IsRenderItemGpuDriven(m_Render, item));
    dmRender::DeleteMaterial(m_Render, override_material);
    dmRender::DeleteRenderItem(m_Render, item);
    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
    dmGraphics::DeleteRenderTarget(m_Graphics, target);
    dmGraphics::DeleteVertexDeclaration(declaration);
    dmGraphics::DeleteIndexBuffer(index_buffers[0]);
    dmGraphics::DeleteIndexBuffer(index_buffers[1]);
    dmGraphics::DeleteStorageBuffer(m_Graphics, vertex_storage);
    dmGraphics::DeleteProgram(m_Graphics, program);
}

// Verifies cleared/unset bounds and dispatch activation retain CPU callback behavior,
// while repeated setters, sparse updates and recycled slots invalidate GPU inputs once.
TEST_F(GpuIndirectTest, LifecycleAndFallback)
{
    uint32_t calls = 0;
    dmRender::RenderListBegin(m_Render);
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, LegacyVisibility, &calls);
    dmRender::HRenderItem         item = dmRender::NewRenderItem(m_Render, dispatch, 0);
    dmRender::SetMaterial(m_Render, item, 0);
    dmRender::Enable(m_Render, item, true);
    dmRender::SetRenderItemGpuDriven(m_Render, item, true);
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-1, 1, -1, 1, -1, 1);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    dmRender::SubmitRenderListDispatch(m_Render, dispatch);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(1u, calls);
    ASSERT_FALSE(dmRender::IsRenderItemGpuDriven(m_Render, item));
    dmRender::HPredicate other = dmRender::NewPredicate();
    dmRender::AddPredicateTag(other, dmHashString64("gui"));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, other, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(1u, calls);
    dmRender::SetBoundingAABB(m_Render, item, Vector3(0), Vector3(0));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_TRUE(dmRender::IsRenderItemGpuDriven(m_Render, item));
    dmRender::HGpuRenderBatch batch = 0;
    dmRender::RenderObject    object;
    object.m_VertexCount = 3;
    object.m_IndexType = dmGraphics::TYPE_UNSIGNED_INT;
    uint32_t slot = (uint32_t)item;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
    batch = m_Render->m_GpuCullingContext.m_Batches[0];
    uint32_t args[5];
    ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(args), args));
    ASSERT_EQ(1u, args[1]);
    // A draw with no matching range must discard the preceding pass's GPU state.
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, other, 0, &options, dmRender::SORT_NONE));
    ASSERT_FALSE(dmRender::IsRenderItemGpuDriven(m_Render, item));
    ASSERT_TRUE(m_Render->m_RenderObjects.Empty());
    ASSERT_TRUE(m_Render->m_GpuCullingContext.m_RenderBatches.Empty());
    dmRender::DeletePredicate(other);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_TRUE(dmRender::IsRenderItemGpuDriven(m_Render, item));
    uint64_t revision = m_Render->m_GpuCullingContext.m_Revision;
    dmRender::SetWorldTransform(m_Render, item, Matrix4::identity());
    dmRender::SetBoundingAABB(m_Render, item, Vector3(0), Vector3(0));
    ASSERT_EQ(revision, m_Render->m_GpuCullingContext.m_Revision);
    ASSERT_TRUE(m_Render->m_GpuCullingContext.m_DirtyBoundsSlots.Empty());
    ASSERT_TRUE(m_Render->m_GpuCullingContext.m_DirtyWorldSlots.Empty());
    // Snapshot the earlier output before a later pass changes the same inputs.
    dmGraphics::HAsyncBufferReadback before = dmGraphics::RequestStorageBufferReadback(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(args));
    dmRender::SetBoundingAABB(m_Render, item, Vector3(100), Vector3(100));
    dmRender::SetBoundingAABB(m_Render, item, Vector3(200), Vector3(200));
    ASSERT_EQ(1u, m_Render->m_GpuCullingContext.m_DirtyBoundsSlots.Size());
    dmRender::ClearRenderObjects(m_Render);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
    batch = m_Render->m_GpuCullingContext.m_Batches[0];
    ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(args), args));
    ASSERT_EQ(0u, args[1]);
    ASSERT_TRUE(ReadSnapshot(before, args));
    ASSERT_EQ(1u, args[1]);
    dmGraphics::DeleteStorageBufferReadback(before);
    dmRender::ClearRenderObjects(m_Render);
    dmRender::SetBoundingAABB(m_Render, item, Vector3(1), Vector3(-1));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(2u, calls);
    ASSERT_FALSE(dmRender::IsRenderItemGpuDriven(m_Render, item));
    dmRender::RenderListBegin(m_Render);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_TRUE(m_Render->m_RenderListScratch.m_SortBuffer.Empty());
    ASSERT_EQ(2u, calls);
    dmRender::SubmitRenderListDispatch(m_Render, dispatch);
    dmRender::SetBoundingSphere(m_Render, item, Point3(0), 0.5f);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
    batch = m_Render->m_GpuCullingContext.m_Batches[0];
    before = dmGraphics::RequestStorageBufferReadback(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(args));
    dmRender::HRenderItem grown[300];
    uint32_t              slots[300];
    slots[0] = slot;
    grown[0] = item;
    for (uint32_t i = 1; i < 300; ++i)
    {
        grown[i] = dmRender::NewRenderItem(m_Render, dispatch, i);
        slots[i] = (uint32_t)grown[i];
        dmRender::SetBoundingSphere(m_Render, grown[i], Point3(0), 0.5f);
        dmRender::SetRenderItemGpuDriven(m_Render, grown[i], true);
        dmRender::Enable(m_Render, grown[i], true);
    }

    dmRender::ClearRenderObjects(m_Render);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots, 300, WORLD_LAYOUT));
    batch = m_Render->m_GpuCullingContext.m_Batches[0];
    ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(args), args));
    ASSERT_EQ(300u, args[1]);
    ASSERT_TRUE(ReadSnapshot(before, args));
    ASSERT_EQ(1u, args[1]);
    dmGraphics::DeleteStorageBufferReadback(before);
    for (uint32_t i = 0; i < 300; ++i)
    {
        dmRender::DeleteRenderItem(m_Render, grown[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

// Verifies span uploads preserve unchanged records between scattered changes and
// update both transformed OBBs and instance matrices without stale visibility.
TEST_F(GpuIndirectTest, ScatteredBoundsAndTransforms)
{
    // More than 128 workgroups makes each scan lane own multiple groups.
    const uint32_t count = 128 * 128 + 5;
    dmArray<dmRender::HRenderItem> items;
    dmArray<uint32_t> slots;
    dmArray<Matrix4> worlds;
    dmArray<Matrix4> instances;
    items.SetCapacity(count);
    items.SetSize(count);
    slots.SetCapacity(count);
    slots.SetSize(count);
    worlds.SetCapacity(count);
    worlds.SetSize(count);
    instances.SetCapacity(count);
    instances.SetSize(count);
    dmRender::RenderListBegin(m_Render);
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    for (uint32_t i = 0; i < count; ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Render, dispatch, i);
        slots[i] = (uint32_t)items[i];
        worlds[i] = Matrix4::translation(Vector3(i * 0.001f, 0, 0));
        dmRender::SetMaterial(m_Render, items[i], 0);
        dmRender::SetWorldTransform(m_Render, items[i], worlds[i]);
        dmRender::SetBoundingOBB(m_Render, items[i], Vector3(-0.01f), Vector3(0.01f));
        dmRender::SetRenderItemGpuDriven(m_Render, items[i], true);
        dmRender::Enable(m_Render, items[i], true);
    }

    dmRender::SubmitRenderListDispatch(m_Render, dispatch);
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-20, 20, -1, 1, -1, 1);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    dmRender::HGpuRenderBatch batch = 0;
    dmRender::RenderObject    object;
    object.m_VertexCount = 3;
    object.m_IndexType = dmGraphics::TYPE_UNSIGNED_INT;
    uint32_t args[5];
    for (uint32_t phase = 0; phase < 2; ++phase)
    {
        dmRender::ClearRenderObjects(m_Render);
        if (phase)
        {
            for (uint32_t i = 0; i < count; i += 4)
            {
                worlds[i] = Matrix4::translation(Vector3(100 + i, 0, 0));
                dmRender::SetWorldTransform(m_Render, items[i], worlds[i]);
            }
        }

        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots.Begin(), count, WORLD_LAYOUT));
        batch = m_Render->m_GpuCullingContext.m_Batches[0];
        ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(args), args));
        uint32_t visible = phase ? count - (count + 3) / 4 : count;
        ASSERT_EQ(visible, args[1]);
        ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_InstanceBuffer, 0, count * sizeof(Matrix4), instances.Begin()));
        uint32_t output = 0;
        for (uint32_t i = 0; i < count; ++i)
        {
            if (!phase || i % 4 != 0)
            {
                ASSERT_EQ(0, memcmp(&worlds[i], &instances[output++], sizeof(Matrix4)));
            }
        }
    }

    for (uint32_t i = 0; i < count; ++i)
    {
        dmRender::DeleteRenderItem(m_Render, items[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

// Verifies offset local OBBs reuse matrix uploads under shear and degenerate
// scale, without dirtying or rewriting bounds when only the transform changes.
TEST_F(GpuIndirectTest, LocalBoundsReuseWorldTransforms)
{
    dmRender::RenderListBegin(m_Render);
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::HRenderItem         item = dmRender::NewRenderItem(m_Render, dispatch, 0);
    Vector3                       min(1, -2, -0.5f);
    Vector3                       max(3, 2, 1.5f);
    dmRender::SetMaterial(m_Render, item, 0);
    dmRender::SetBoundingOBB(m_Render, item, min, max);
    dmRender::SetRenderItemGpuDriven(m_Render, item, true);
    dmRender::Enable(m_Render, item, true);
    dmRender::SubmitRenderListDispatch(m_Render, dispatch);
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-1, 1, -1, 1, -1, 1);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    dmIntersection::Frustum frustum;
    dmIntersection::CreateFrustumFromMatrix(options.m_Matrix, true, (int)options.m_NumPlanes, frustum);
    Matrix4 worlds[5];
    worlds[0] = Matrix4::identity();
    worlds[1] = Matrix4::translation(Vector3(0.0001f, 0, 0));
    worlds[2] = Matrix4::rotationZ(0.7f) * Matrix4::scale(Vector3(1.5f, -0.4f, 0.8f));
    worlds[2].setCol(1, worlds[2].getCol(1) + worlds[2].getCol(0) * 0.3f);
    worlds[2].setTranslation(-(worlds[2] * Point3(2, 0, 0.5f)).getXYZ());
    worlds[3] = Matrix4::scale(Vector3(0));
    worlds[3].setTranslation(Vector3(0.25f));
    worlds[4] = Matrix4::translation(Vector3(100, 0, 0));
    const bool                expected[] = { true, false, true, true, false };
    dmRender::HGpuRenderBatch batch = 0;
    dmRender::RenderObject    object;
    object.m_VertexCount = 3;
    object.m_IndexType = dmGraphics::TYPE_UNSIGNED_INT;
    uint32_t                   slot = (uint32_t)item;
    uint32_t                   args[5];
    dmRender::GpuCullingBounds initial;
    for (uint32_t phase = 0; phase < 5; ++phase)
    {
        dmRender::ClearRenderObjects(m_Render);
        ASSERT_TRUE(dmRender::SetWorldTransform(m_Render, item, worlds[phase]));
        if (phase)
        {
            ASSERT_TRUE(m_Render->m_GpuCullingContext.m_DirtyBoundsSlots.Empty());
            ASSERT_EQ(1u, m_Render->m_GpuCullingContext.m_DirtyWorldSlots.Size());
        }

        ASSERT_EQ(expected[phase], dmIntersection::TestFrustumOBB(frustum, worlds[phase], min, max));
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
        batch = m_Render->m_GpuCullingContext.m_Batches[0];
        ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(args), args));
        ASSERT_EQ(expected[phase] ? 1u : 0u, args[1]);
        dmRender::GpuCullingBounds bounds;
        uint32_t                   gpu_slot = m_Render->m_PersistentRenderItems[slot].m_GpuSlot;
        ASSERT_TRUE(ReadBuffer(m_Graphics, m_Render->m_GpuCullingContext.m_BoundsBuffer, gpu_slot * sizeof(bounds), sizeof(bounds), &bounds));
        if (phase == 0)
        {
            initial = bounds;
            ASSERT_EQ((uint32_t)dmRender::BOUNDING_VOLUME_OBB, bounds.m_Type);
            ASSERT_EQ(2.0f, bounds.m_Data[0]);
            ASSERT_EQ(0.0f, bounds.m_Data[1]);
            ASSERT_EQ(0.5f, bounds.m_Data[2]);
            ASSERT_EQ(1.0f, bounds.m_Data[3]);
            ASSERT_EQ(2.0f, bounds.m_Data[4]);
            ASSERT_EQ(1.0f, bounds.m_Data[5]);
        }
        else
        {
            ASSERT_EQ(0, memcmp(&initial, &bounds, sizeof(bounds)));
        }

        if (expected[phase])
        {
            Matrix4 instance;
            ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_InstanceBuffer, 0, sizeof(instance), &instance));
            ASSERT_EQ(0, memcmp(&worlds[phase], &instance, sizeof(instance)));
        }
    }

    // Changing the local shape still updates bounds and invalidates compaction.
    dmRender::ClearRenderObjects(m_Render);
    dmRender::SetBoundingOBB(m_Render, item, Vector3(-100.25f, -0.25f, -0.25f), Vector3(-99.75f, 0.25f, 0.25f));
    ASSERT_EQ(1u, m_Render->m_GpuCullingContext.m_DirtyBoundsSlots.Size());
    ASSERT_TRUE(m_Render->m_GpuCullingContext.m_DirtyWorldSlots.Empty());
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
    batch = m_Render->m_GpuCullingContext.m_Batches[0];
    ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(args), args));
    ASSERT_EQ(1u, args[1]);
    dmRender::DeleteRenderItem(m_Render, item);
    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

// Appending or removing an unrelated last slot must reuse the computed draw.
// A change to the batch itself must still produce a fresh visibility count.
TEST_F(GpuIndirectTest, UnrelatedSlotChangesReuseCompaction)
{
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::HRenderItem item = dmRender::NewRenderItem(m_Render, dispatch, 0);
    dmRender::HRenderItem other = dmRender::NewRenderItem(m_Render, dispatch, 1);
    dmRender::SetBoundingOBB(m_Render, item, Vector3(-0.5f), Vector3(0.5f));
    dmRender::SetRenderItemGpuDriven(m_Render, item, true);
    dmRender::Enable(m_Render, item, true);
    m_Render->m_GpuCullingContext.m_StatisticsEnabled = 1;

    dmRender::RenderObject object;
    object.m_VertexCount = 36;
    uint32_t slot = (uint32_t)item;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
    dmRender::HGpuRenderBatch batch = m_Render->m_GpuCullingContext.m_Batches[0];
    ASSERT_NE((dmGraphics::HAsyncBufferReadback)0, batch->m_Readback);
    CompleteFrame();
    dmGraphics::BeginFrame(m_Graphics);

    dmRender::ClearRenderObjects(m_Render);
    dmRender::SetRenderItemGpuDriven(m_Render, other, true);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
    EXPECT_EQ((dmGraphics::HAsyncBufferReadback)0, batch->m_Readback);
    ASSERT_EQ(1u, batch->m_StatisticsVisible);

    dmRender::ClearRenderObjects(m_Render);
    dmRender::DeleteRenderItem(m_Render, other);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
    EXPECT_EQ((dmGraphics::HAsyncBufferReadback)0, batch->m_Readback);

    dmRender::ClearRenderObjects(m_Render);
    dmRender::Enable(m_Render, item, false);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
    ASSERT_NE((dmGraphics::HAsyncBufferReadback)0, batch->m_Readback);
    dmRender::DeleteRenderItem(m_Render, item);
    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

// Verifies CPU-only items consume no GPU slots and dense-slot moves refresh
// unchanged batch membership without corrupting earlier submitted GPU work.
TEST_F(GpuIndirectTest, DenseModelSlotsAndRecycling)
{
    const uint32_t        count = 5;
    const uint32_t        gap = 100;
    dmRender::HRenderItem items[count];
    dmRender::HRenderItem cpu[count * gap + 1];
    uint32_t              slots[count];
    Matrix4               worlds[count];
    dmRender::RenderListBegin(m_Render);
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    for (uint32_t i = 0; i < count; ++i)
    {
        for (uint32_t j = 0; j < gap; ++j)
        {
            cpu[i * gap + j] = dmRender::NewRenderItem(m_Render, dispatch, 0);
            dmRender::SetMaterial(m_Render, cpu[i * gap + j], 0);
            dmRender::Enable(m_Render, cpu[i * gap + j], true);
        }

        items[i] = dmRender::NewRenderItem(m_Render, dispatch, 0);
        slots[i] = (uint32_t)items[i];
        worlds[i] = Matrix4::translation(Vector3(i * 0.1f, 0, 0));
        dmRender::SetMaterial(m_Render, items[i], 0);
        dmRender::SetBoundingOBB(m_Render, items[i], Vector3(-0.01f), Vector3(0.01f));
        dmRender::SetWorldTransform(m_Render, items[i], worlds[i]);
        dmRender::SetRenderItemGpuDriven(m_Render, items[i], true);
        dmRender::Enable(m_Render, items[i], true);
        ASSERT_EQ(i, m_Render->m_PersistentRenderItems[slots[i]].m_GpuSlot);
        ASSERT_NE(i, slots[i]);
    }

    dmRender::SubmitRenderListDispatch(m_Render, dispatch);
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-1, 1, -1, 1, -1, 1);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    dmRender::HGpuRenderBatch batch = 0;
    dmRender::HGpuRenderBatch single = 0;
    dmRender::RenderObject    object;
    object.m_VertexCount = 3;
    object.m_IndexType = dmGraphics::TYPE_UNSIGNED_INT;
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots, count, WORLD_LAYOUT));
    batch = m_Render->m_GpuCullingContext.m_Batches[0];
    ASSERT_EQ(count, m_Render->m_GpuCullingContext.m_RenderSlots.Size());
    ASSERT_EQ(count, m_Render->m_GpuCullingContext.m_Worlds.Size());
    ASSERT_EQ(count, m_Render->m_GpuCullingContext.m_Bounds.Size());
    ASSERT_LT(dmGraphics::GetStorageBufferSize(m_Graphics, m_Render->m_GpuCullingContext.m_WorldBuffer), m_Render->m_PersistentRenderItems.Size() * sizeof(Matrix4));
    uint32_t mapping[count];
    ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_SlotBuffer, 0, sizeof(mapping), mapping));
    for (uint32_t i = 0; i < count; ++i)
    {
        ASSERT_EQ(i, mapping[i]);
    }

    uint32_t args[5];
    ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(args), args));
    ASSERT_EQ(count, args[1]);

    dmRender::ClearRenderObjects(m_Render);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slots[count - 1], 1, WORLD_LAYOUT));
    single = m_Render->m_GpuCullingContext.m_Batches[0];
    dmGraphics::HAsyncBufferReadback previous = dmGraphics::RequestStorageBufferReadback(m_Graphics, single->m_InstanceBuffer, 0, sizeof(Matrix4));
    uint64_t                         slot_revision = m_Render->m_GpuCullingContext.m_SlotRevision;
    dmRender::HRenderItem            deleted = items[0];
    ASSERT_TRUE(dmRender::DeleteRenderItem(m_Render, deleted));
    items[0] = 0;
    ASSERT_EQ(0u, m_Render->m_PersistentRenderItems[slots[count - 1]].m_GpuSlot);
    ASSERT_NE(slot_revision, m_Render->m_GpuCullingContext.m_SlotRevision);
    cpu[count * gap] = dmRender::NewRenderItem(m_Render, dispatch, 0);
    ASSERT_EQ(slots[0], (uint32_t)cpu[count * gap]);
    ASSERT_NE(deleted, cpu[count * gap]);
    ASSERT_FALSE(dmRender::SetWorldTransform(m_Render, deleted, Matrix4::identity()));
    dmRender::SetMaterial(m_Render, cpu[count * gap], 0);
    dmRender::Enable(m_Render, cpu[count * gap], true);
    ASSERT_EQ(~0u, m_Render->m_PersistentRenderItems[slots[0]].m_GpuSlot);
    Matrix4 moved = Matrix4::translation(Vector3(0.6f, 0, 0));
    dmRender::SetWorldTransform(m_Render, items[count - 1], moved);
    dmRender::ClearRenderObjects(m_Render);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slots[count - 1], 1, WORLD_LAYOUT));
    single = m_Render->m_GpuCullingContext.m_Batches[0];
    ASSERT_TRUE(ReadBuffer(m_Graphics, single->m_SlotBuffer, 0, sizeof(uint32_t), mapping));
    ASSERT_EQ(0u, mapping[0]);
    Matrix4 instance;
    ASSERT_TRUE(ReadBuffer(m_Graphics, single->m_InstanceBuffer, 0, sizeof(instance), &instance));
    ASSERT_EQ(0, memcmp(&moved, &instance, sizeof(instance)));
    ASSERT_TRUE(ReadSnapshot(previous, &instance));
    ASSERT_EQ(0, memcmp(&worlds[count - 1], &instance, sizeof(instance)));
    dmGraphics::DeleteStorageBufferReadback(previous);
    ASSERT_EQ(count - 1, m_Render->m_GpuCullingContext.m_Worlds.Size());
    ASSERT_TRUE(m_Render->m_GpuCullingContext.m_DirtyWorldSlots.Empty());
    ASSERT_TRUE(m_Render->m_GpuCullingContext.m_DirtyBoundsSlots.Empty());

    // Reuse the renderer slot as a GPU model, then move the surviving model
    // again through an eligibility change without changing its batch list.
    dmRender::SetBoundingOBB(m_Render, cpu[count * gap], Vector3(-0.01f), Vector3(0.01f));
    dmRender::SetRenderItemGpuDriven(m_Render, cpu[count * gap], true);
    dmRender::SetRenderItemGpuDriven(m_Render, items[count - 1], false);
    dmRender::SetRenderItemGpuDriven(m_Render, items[count - 1], true);
    ASSERT_EQ(count - 1, m_Render->m_PersistentRenderItems[slots[count - 1]].m_GpuSlot);
    dmRender::ClearRenderObjects(m_Render);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slots[count - 1], 1, WORLD_LAYOUT));
    single = m_Render->m_GpuCullingContext.m_Batches[0];
    ASSERT_TRUE(ReadBuffer(m_Graphics, single->m_SlotBuffer, 0, sizeof(uint32_t), mapping));
    ASSERT_EQ(count - 1, mapping[0]);
    ASSERT_TRUE(ReadBuffer(m_Graphics, single->m_InstanceBuffer, 0, sizeof(instance), &instance));
    ASSERT_EQ(0, memcmp(&moved, &instance, sizeof(instance)));
    dmRender::Enable(m_Render, items[count - 1], false);
    dmRender::ClearRenderObjects(m_Render);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slots[count - 1], 1, WORLD_LAYOUT));
    single = m_Render->m_GpuCullingContext.m_Batches[0];
    ASSERT_TRUE(ReadBuffer(m_Graphics, single->m_ArgumentBuffer, 0, sizeof(args), args));
    ASSERT_EQ(0u, args[1]);
    ASSERT_EQ(count, m_Render->m_GpuCullingContext.m_RenderSlots.Size());
    dmRender::Enable(m_Render, items[count - 1], true);
    dmRender::ClearRenderObjects(m_Render);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slots[count - 1], 1, WORLD_LAYOUT));
    single = m_Render->m_GpuCullingContext.m_Batches[0];
    ASSERT_TRUE(ReadBuffer(m_Graphics, single->m_ArgumentBuffer, 0, sizeof(args), args));
    ASSERT_EQ(1u, args[1]);
    for (uint32_t i = 1; i < count; ++i)
    {
        dmRender::DeleteRenderItem(m_Render, items[i]);
    }

    for (uint32_t i = 0; i <= count * gap; ++i)
    {
        dmRender::DeleteRenderItem(m_Render, cpu[i]);
    }

    ASSERT_TRUE(m_Render->m_GpuCullingContext.m_RenderSlots.Empty());
    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
}

// Verifies an oversized visible-ID companion preserves the ordinary shader and
// caches its fallback until reload, rather than passing it to the graphics backend.
TEST_F(GpuIndirectTest, VisibleInstanceStorageLimitFallback)
{
    dmGraphics::ShaderDesc* desc = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessageFromFile(VISIBLE_INSTANCE_SHADER_FILE, dmGraphics::ShaderDesc::m_DDFDescriptor, (void**)&desc));
    dmGraphics::GraphicsContext* graphics = (dmGraphics::GraphicsContext*)m_Graphics;
    uint32_t previous_limit = graphics->m_Limits.m_MaxStorageBuffersPerStage;
    graphics->m_Limits.m_MaxStorageBuffersPerStage = 1;
    char error[512] = {};
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_Graphics, desc, error, sizeof(error));
    ASSERT_NE((dmGraphics::HProgram)0, program);
    dmhash_t world_attribute = dmHashString64("custom_world");
    ASSERT_EQ((dmGraphics::HProgram)0, dmGraphics::GetVisibleInstanceProgram(program, world_attribute));
    dmGraphics::LoadVisibleInstanceProgram(m_Graphics, program, world_attribute);
    dmGraphics::HProgram companion = dmGraphics::GetVisibleInstanceProgram(program, world_attribute);
    graphics->m_Limits.m_MaxStorageBuffersPerStage = previous_limit;
    ASSERT_EQ((dmGraphics::HProgram)0, companion);
    ASSERT_EQ((dmGraphics::HProgram)0, dmGraphics::GetVisibleInstanceProgram(program, world_attribute));
    ASSERT_TRUE(dmGraphics::ReloadProgram(m_Graphics, program, desc, error, sizeof(error)));
    ASSERT_NE((dmGraphics::HProgram)0, dmGraphics::GetVisibleInstanceProgram(program, world_attribute));
    dmGraphics::DeleteProgram(m_Graphics, program);
    dmDDF::FreeMessage(desc);
}

// Two triangles overlap and get different colors from gl_InstanceIndex. The
// culled triangle between them must not change their order or instance indices.
void GpuIndirectTest::CheckOrderedPasses(const dmRender::RenderObject& object, dmGraphics::RenderTargetCreationParams target_params)
{
    OrderedPixelBatch ordered;
    ordered.m_Object = object;
    ordered.m_Instances = dmGraphics::NewVertexBuffer(m_Graphics, 2 * sizeof(Matrix4), 0, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, DrawOrderedPixelBatch, 0, &ordered);
    const float positions[] = { -0.05f, 8.0f, 0.05f };
    dmRender::HRenderItem items[DM_ARRAY_SIZE(positions)];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Render, dispatch, i);
        dmRender::SetMaterial(m_Render, items[i], object.m_Material);
        dmRender::SetOrder(m_Render, items[i], dmRender::RENDER_ORDER_BEFORE_WORLD, 0);
        dmRender::SetBoundingOBB(m_Render, items[i], Vector3(-0.2f), Vector3(0.2f));
        dmRender::SetWorldTransform(m_Render, items[i], Matrix4::translation(Vector3(positions[i], 0, 0)));
        dmRender::SetRenderItemGpuDriven(m_Render, items[i], true);
        dmRender::Enable(m_Render, items[i], true);
    }

    target_params.m_DepthBufferCreationParams.m_Width = target_params.m_DepthBufferParams.m_Width = 64;
    target_params.m_DepthBufferCreationParams.m_Height = target_params.m_DepthBufferParams.m_Height = 64;
    target_params.m_DepthBufferParams.m_Format = dmGraphics::TEXTURE_FORMAT_DEPTH;
    target_params.m_StencilBufferCreationParams.m_Width = target_params.m_StencilBufferParams.m_Width = 64;
    target_params.m_StencilBufferCreationParams.m_Height = target_params.m_StencilBufferParams.m_Height = 64;
    target_params.m_StencilBufferParams.m_Format = dmGraphics::TEXTURE_FORMAT_STENCIL;
    uint32_t flags = dmGraphics::BUFFER_TYPE_COLOR0_BIT | dmGraphics::BUFFER_TYPE_DEPTH_BIT | dmGraphics::BUFFER_TYPE_STENCIL_BIT;
    dmGraphics::HRenderTarget target = dmGraphics::NewRenderTarget(m_Graphics, flags, target_params);
    dmRender::FrustumOptions options;
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    dmGraphics::HProgram culling = m_Render->m_GpuCullingContext.m_Program;
    uint8_t actual[64 * 64 * 4], expected[64 * 64 * 4];
    enum
    {
        NO_DEPTH,
        NO_DEPTH_WRITE,
        BLEND,
        STENCIL
    };
    for (uint32_t state = NO_DEPTH; state <= STENCIL; ++state)
    {
        // A compatible pass override must still allow the visible-ID program.
        m_Render->m_Material = state == BLEND ? object.m_Material : 0;
        Vector4 tint(1, 0.25f, 0, state == BLEND ? 0.5f : 1.0f);
        dmRender::SetMaterialProgramConstant(object.m_Material, dmHashString64("tint"), &tint, 1);
        for (uint32_t gpu = 0; gpu < 2; ++gpu)
        {
            m_Render->m_GpuCullingContext.m_Program = gpu ? culling : 0;
            BeginPreparedFrame(m_Render, dispatch, 0);
            dmGraphics::SetRenderTarget(m_Graphics, target, dmGraphics::RenderTargetBindingParams());
            dmGraphics::SetDepthMask(m_Graphics, true);
            dmGraphics::SetStencilMask(m_Graphics, 0xff);
            dmGraphics::Clear(m_Graphics, flags, 0, 0, 0, 255, 1, 0);
            dmGraphics::DisableState(m_Graphics, dmGraphics::STATE_DEPTH_TEST);
            dmGraphics::DisableState(m_Graphics, dmGraphics::STATE_BLEND);
            dmGraphics::DisableState(m_Graphics, dmGraphics::STATE_STENCIL_TEST);
            options.m_Matrix = Matrix4::identity();
            if (state == NO_DEPTH_WRITE)
            {
                dmGraphics::EnableState(m_Graphics, dmGraphics::STATE_DEPTH_TEST);
                dmGraphics::SetDepthMask(m_Graphics, false);
            }
            else if (state == BLEND)
            {
                dmGraphics::EnableState(m_Graphics, dmGraphics::STATE_BLEND);
                dmGraphics::SetBlendFunc(m_Graphics, dmGraphics::BLEND_FACTOR_SRC_ALPHA, dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
            }
            else if (state == STENCIL)
            {
                // Count coverage, then draw only the overlap. Change the frustum
                // to force a compute dispatch between stencil writes and reads.
                dmGraphics::EnableState(m_Graphics, dmGraphics::STATE_STENCIL_TEST);
                dmGraphics::SetStencilFunc(m_Graphics, dmGraphics::COMPARE_FUNC_ALWAYS, 0, 0xff);
                dmGraphics::SetStencilOp(m_Graphics, dmGraphics::STENCIL_OP_KEEP, dmGraphics::STENCIL_OP_KEEP, dmGraphics::STENCIL_OP_INCR);
                dmGraphics::SetColorMask(m_Graphics, false, false, false, false);
                ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
                ASSERT_EQ(gpu != 0, m_Render->m_GpuCullingContext.GetRenderBatch(0) != 0);
                dmGraphics::SetColorMask(m_Graphics, true, true, true, true);
                dmGraphics::SetStencilFunc(m_Graphics, dmGraphics::COMPARE_FUNC_EQUAL, 2, 0xff);
                dmGraphics::SetStencilOp(m_Graphics, dmGraphics::STENCIL_OP_KEEP, dmGraphics::STENCIL_OP_KEEP, dmGraphics::STENCIL_OP_KEEP);
                dmGraphics::SetStencilMask(m_Graphics, 0);
                options.m_Matrix = Matrix4::orthographic(-2, 2, -2, 2, -1, 1);
            }

            ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
            ASSERT_EQ(1u, m_Render->m_RenderObjects.Size());
            dmRender::HGpuRenderBatch batch = m_Render->m_GpuCullingContext.GetRenderBatch(0);
            ASSERT_EQ(gpu != 0, batch != 0);
            if (batch)
            {
                ASSERT_NE((dmGraphics::HProgram)0, batch->m_VisibleInstanceProgram);
                ASSERT_EQ(state == STENCIL ? 2u : 1u, m_Render->m_GpuCullingContext.m_BatchCursor);
            }

            // Repeat the same view in this frame. Its indirect draw should reuse
            // the first pass's output without dispatching compaction again.
            if (state == NO_DEPTH)
            {
                if (batch)
                {
                    batch->m_StatisticsDirty = 0;
                }

                ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
                ASSERT_EQ(batch, m_Render->m_GpuCullingContext.GetRenderBatch(0));
                if (batch)
                {
                    ASSERT_FALSE(batch->m_StatisticsDirty);
                }
            }

            dmGraphics::ReadPixels(m_Graphics, 0, 0, 64, 64, gpu ? actual : expected, sizeof(actual));
        }

        ASSERT_EQ(0, memcmp(actual, expected, sizeof(actual)));
        const uint8_t* center = actual + (32 * 64 + 32) * 4;
        if (state == BLEND)
        {
            ASSERT_NEAR(191, center[2], 1);
            ASSERT_NEAR(128, center[0], 1);
        }
        else
        {
            ASSERT_EQ(255u, center[2]);
            ASSERT_EQ(255u, center[0]);
            // Only the left triangle covers this pixel. Stencil must reject it.
            ASSERT_EQ(state == STENCIL ? 0u : 255u, actual[(32 * 64 + 28) * 4 + 2]);
        }
    }

    m_Render->m_Material = 0;
    dmGraphics::DisableState(m_Graphics, dmGraphics::STATE_STENCIL_TEST);
    dmGraphics::SetStencilMask(m_Graphics, 0xff);
    dmGraphics::SetRenderTarget(m_Graphics, 0, dmGraphics::RenderTargetBindingParams());
    dmGraphics::DeleteRenderTarget(m_Graphics, target);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(items); ++i)
    {
        dmRender::DeleteRenderItem(m_Render, items[i]);
    }

    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
    dmGraphics::DeleteVertexBuffer(ordered.m_Instances);
}

// Verifies visible IDs fetch the same persistent matrices as ordinary instancing,
// including earlier draws across remaps and fallback/recreation on shader reload.
// Overlapping ordered passes must match CPU pixels with GPU culling enabled.
TEST_F(GpuIndirectTest, VisibleInstanceIdsAndPixels)
{
    dmGraphics::ShaderDesc* desc = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessageFromFile(VISIBLE_INSTANCE_SHADER_FILE, dmGraphics::ShaderDesc::m_DDFDescriptor, (void**)&desc));
    char                 error[512] = {};
    dmGraphics::HProgram program = dmGraphics::NewProgram(m_Graphics, desc, error, sizeof(error));
    ASSERT_NE((dmGraphics::HProgram)0, program);
    dmhash_t world_attribute = dmHashString64("custom_world");
    ASSERT_EQ((dmGraphics::HProgram)0, dmGraphics::GetVisibleInstanceProgram(program, world_attribute));
    dmGraphics::LoadVisibleInstanceProgram(m_Graphics, program, dmHashString64("different_attribute"));
    ASSERT_EQ((dmGraphics::HProgram)0, dmGraphics::GetVisibleInstanceProgram(program, world_attribute));
    dmGraphics::LoadVisibleInstanceProgram(m_Graphics, program, world_attribute);
    dmGraphics::HProgram companion = dmGraphics::GetVisibleInstanceProgram(program, world_attribute);
    ASSERT_NE((dmGraphics::HProgram)0, companion);
    ASSERT_EQ((dmGraphics::HProgram)0, dmGraphics::GetVisibleInstanceProgram(program, dmHashString64("different_attribute")));
    uint64_t companion_version = dmGraphics::GetProgramVersion(companion);
    ASSERT_NE(0u, companion_version);
    ASSERT_NE(dmGraphics::GetProgramVersion(program), companion_version);
    for (uint32_t i = 0; i < dmGraphics::GetUniformCount(program); ++i)
    {
        dmGraphics::Uniform uniform;
        dmGraphics::GetUniform(program, i, &uniform);
        ASSERT_EQ(uniform.m_Location, dmGraphics::FindUniformLocation(companion, uniform.m_NameHash));
    }

    dmRender::HMaterial material = dmRender::NewMaterial(m_Render, program);
    dmRender::SetMaterialTags(material, 0, 0);
    dmGraphics::VertexAttribute attribute = {};
    attribute.m_Name = (char*)"custom_world";
    attribute.m_NameHash = world_attribute;
    attribute.m_SemanticType = dmGraphics::VertexAttribute::SEMANTIC_TYPE_WORLD_MATRIX;
    attribute.m_DataType = dmGraphics::VertexAttribute::TYPE_FLOAT;
    attribute.m_VectorType = dmGraphics::VertexAttribute::VECTOR_TYPE_MAT4;
    attribute.m_StepFunction = dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE;
    dmRender::SetMaterialProgramAttributes(material, &attribute, 1);
    dmRender::SetMaterialProgramConstantType(material, dmHashString64("view_proj"), dmRenderDDF::MaterialDesc::CONSTANT_TYPE_VIEWPROJ);
    Vector4 tint(1, 0.25f, 0, 1);
    dmRender::SetMaterialProgramConstant(material, dmHashString64("tint"), &tint, 1);
    dmRender::SetViewMatrix(m_Render, Matrix4::identity());
    dmRender::SetProjectionMatrix(m_Render, Matrix4::identity());
    float                                  vertices[] = { -0.2f, -0.2f, 0, 1, 0.2f, -0.2f, 0, 1, 0, 0.2f, 0, 1 };
    uint16_t                               indices[] = { 0, 1, 2 };
    dmGraphics::HStorageBuffer             vertex_storage = dmGraphics::NewStorageBuffer(m_Graphics, sizeof(vertices), vertices, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
    dmGraphics::HIndexBuffer               index_buffer = dmGraphics::NewIndexBuffer(m_Graphics, sizeof(indices), indices, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
    dmGraphics::RenderTargetCreationParams target_params = {};
    target_params.m_ColorBufferCreationParams[0].m_Width = target_params.m_ColorBufferParams[0].m_Width = 64;
    target_params.m_ColorBufferCreationParams[0].m_Height = target_params.m_ColorBufferParams[0].m_Height = 64;
    target_params.m_ColorBufferParams[0].m_Format = dmGraphics::TEXTURE_FORMAT_RGBA;
    target_params.m_ColorBufferCreationParams[0].m_UsageHintBits = dmGraphics::TEXTURE_USAGE_FLAG_SAMPLE;
    target_params.m_ColorBufferStoreOps[0] = dmGraphics::ATTACHMENT_OP_STORE;
    dmGraphics::HRenderTarget targets[3];
    for (uint32_t i = 0; i < 3; ++i)
    {
        targets[i] = dmGraphics::NewRenderTarget(m_Graphics, dmGraphics::BUFFER_TYPE_COLOR0_BIT, target_params);
    }

    dmRender::RenderListBegin(m_Render);
    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::HRenderItem         items[3];
    uint32_t                      slots[3];
    Matrix4                       worlds[2][3] = {
        { Matrix4::translation(Vector3(-0.45f, 0, 0)), Matrix4::translation(Vector3(0.45f, 0, 0)), Matrix4::translation(Vector3(8, 0, 0)) },
        { Matrix4::translation(Vector3(-0.3f, 0, 0)), Matrix4::translation(Vector3(0.35f, 0, 0)), Matrix4::identity() }
    };
    for (uint32_t i = 0; i < 3; ++i)
    {
        items[i] = dmRender::NewRenderItem(m_Render, dispatch, 0);
        slots[i] = (uint32_t)items[i];
        dmRender::SetMaterial(m_Render, items[i], material);
        dmRender::SetBoundingOBB(m_Render, items[i], Vector3(-0.2f), Vector3(0.2f));
        dmRender::SetWorldTransform(m_Render, items[i], worlds[0][i]);
        dmRender::SetRenderItemGpuDriven(m_Render, items[i], true);
        dmRender::Enable(m_Render, items[i], true);
    }

    dmRender::SubmitRenderListDispatch(m_Render, dispatch);
    dmRender::HGpuRenderBatch batch = 0;
    dmRender::RenderObject    object;
    object.m_Material = material;
    object.m_PrimitiveType = dmGraphics::PRIMITIVE_TRIANGLES;
    object.m_VertexBuffers[0] = dmGraphics::GetStorageBufferVertexView(m_Graphics, vertex_storage);
    object.m_VertexDeclarations[0] = dmRender::GetVertexDeclaration(material, dmGraphics::VERTEX_STEP_FUNCTION_VERTEX);
    object.m_IndexBuffer = index_buffer;
    object.m_IndexType = dmGraphics::TYPE_UNSIGNED_SHORT;
    object.m_VertexCount = 3;
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::identity();
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    dmGraphics::HAsyncBufferReadback snapshots[2];
    dmGraphics::HAsyncBufferReadback counts[2];
    dmGraphics::SetViewport(m_Graphics, 0, 0, 64, 64);
    dmGraphics::SetColorMask(m_Graphics, true, true, true, true);
    dmGraphics::DisableState(m_Graphics, dmGraphics::STATE_DEPTH_TEST);
    dmGraphics::DisableState(m_Graphics, dmGraphics::STATE_CULL_FACE);
    // Retain application bindings even when the same buffer occupies several slots.
    dmGraphics::HStorageBuffer application = dmGraphics::NewStorageBuffer(m_Graphics, 64, 0, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
    dmGraphics::EnableStorageBuffer(m_Graphics, application, 0, 0);
    dmGraphics::EnableStorageBuffer(m_Graphics, application, 0, 4);
    dmGraphics::EnableStorageBuffer(m_Graphics, application, 3, 0);
    dmGraphics::EnableStorageBuffer(m_Graphics, application, 3, 1);
    // Encode both GPU draws before waiting: the second changes the shared world
    // buffer, dense mapping, and the reused visible-ID buffer after the first draw.
    for (uint32_t phase = 0; phase < 2; ++phase)
    {
        if (phase)
        {
            dmRender::DeleteRenderItem(m_Render, items[0]);
            dmRender::SetWorldTransform(m_Render, items[1], worlds[1][1]);
            dmRender::SetWorldTransform(m_Render, items[2], worlds[1][0]);
        }

        dmRender::ClearRenderObjects(m_Render);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
        dmRender::InstanceTransformLayout layout = WORLD_LAYOUT;
        if (phase == 0)
        {
            layout.m_Stride = 2 * sizeof(Matrix4);
        }

        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots + phase, 3 - phase, layout));
        batch = m_Render->m_GpuCullingContext.m_Batches[0];
        ASSERT_NE((dmGraphics::HProgram)0, batch->m_VisibleInstanceProgram);
        ASSERT_EQ(4u, batch->m_Layout.m_Stride);
        ASSERT_EQ(12u, dmGraphics::GetStorageBufferSize(m_Graphics, batch->m_InstanceBuffer));
        dmGraphics::SetRenderTarget(m_Graphics, targets[phase], dmGraphics::RenderTargetBindingParams());
        dmGraphics::Clear(m_Graphics, dmGraphics::BUFFER_TYPE_COLOR0_BIT, 0, 0, 0, 255, 1, 0);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::Draw(m_Render, 0, 0));
        ASSERT_EQ(application, dmGraphics::GetBoundStorageBuffer(m_Graphics, 0, 0));
        ASSERT_EQ(application, dmGraphics::GetBoundStorageBuffer(m_Graphics, 0, 4));
        ASSERT_EQ(application, dmGraphics::GetBoundStorageBuffer(m_Graphics, 3, 0));
        ASSERT_EQ(application, dmGraphics::GetBoundStorageBuffer(m_Graphics, 3, 1));
        snapshots[phase] = dmGraphics::RequestStorageBufferReadback(m_Graphics, batch->m_InstanceBuffer, 0, 8);
        counts[phase] = dmGraphics::RequestStorageBufferReadback(m_Graphics, batch->m_ArgumentBuffer, 0, 20);
    }

    CompleteFrame();
    dmGraphics::BeginFrame(m_Graphics);
    uint8_t actual[64 * 64 * 4], expected[64 * 64 * 4];
    for (uint32_t phase = 0; phase < 2; ++phase)
    {
        uint32_t ids[2], arguments[5];
        ASSERT_TRUE(ReadSnapshot(snapshots[phase], ids));
        ASSERT_TRUE(ReadSnapshot(counts[phase], arguments));
        ASSERT_EQ(2u, arguments[1]);
        // Removing the first model moves the last model to dense slot 0.
        // The conventional draw still visits model 1 before model 2.
        ASSERT_EQ(phase, ids[0]);
        ASSERT_EQ(1u - phase, ids[1]);
        Matrix4 matrices[2] = { worlds[phase][phase], worlds[phase][1 - phase] };
        dmGraphics::SetRenderTarget(m_Graphics, targets[phase], dmGraphics::RenderTargetBindingParams());
        dmGraphics::ReadPixels(m_Graphics, 0, 0, 64, 64, actual, sizeof(actual));
        dmGraphics::HStorageBuffer instances = dmGraphics::NewStorageBuffer(m_Graphics, sizeof(matrices), matrices, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
        dmRender::RenderObject     reference = object;
        reference.m_VertexBuffers[1] = dmGraphics::GetStorageBufferVertexView(m_Graphics, instances);
        reference.m_VertexDeclarations[1] = dmRender::GetVertexDeclaration(material, dmGraphics::VERTEX_STEP_FUNCTION_INSTANCE);
        reference.m_InstanceCount = 2;
        dmRender::ClearRenderObjects(m_Render);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &reference));
        dmGraphics::SetRenderTarget(m_Graphics, targets[2], dmGraphics::RenderTargetBindingParams());
        dmGraphics::Clear(m_Graphics, dmGraphics::BUFFER_TYPE_COLOR0_BIT, 0, 0, 0, 255, 1, 0);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::Draw(m_Render, 0, 0));
        dmGraphics::ReadPixels(m_Graphics, 0, 0, 64, 64, expected, sizeof(expected));
        ASSERT_EQ(0, memcmp(actual, expected, sizeof(actual)));
        uint32_t colored = 0;
        for (uint32_t i = 0; i < sizeof(actual); i += 4)
        {
            colored += actual[i + 2] != 0;
        }

        ASSERT_GT(colored, 0u);
        dmGraphics::DeleteStorageBuffer(m_Graphics, instances);
        dmGraphics::DeleteStorageBufferReadback(snapshots[phase]);
        dmGraphics::DeleteStorageBufferReadback(counts[phase]);
    }

    dmGraphics::DisableStorageBuffer(m_Graphics, application);
    dmGraphics::DeleteStorageBuffer(m_Graphics, application);

    CheckOrderedPasses(object, target_params);

    // A resource compiled by an older Bob has no companion and retains the
    // matrix-compaction path. Reloading the companion restores ID output.
    uint32_t companion_size = desc->m_VisibleInstanceProgram.m_Count;
    desc->m_VisibleInstanceProgram.m_Count = 0;
    ASSERT_TRUE(dmGraphics::ReloadProgram(m_Graphics, program, desc, error, sizeof(error)));
    ASSERT_EQ((dmGraphics::HProgram)0, dmGraphics::GetVisibleInstanceProgram(program, world_attribute));
    dmRender::ClearRenderObjects(m_Render);
    ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, slots + 1, 2, WORLD_LAYOUT));
    batch = m_Render->m_GpuCullingContext.m_Batches[0];
    ASSERT_EQ((dmGraphics::HProgram)0, batch->m_VisibleInstanceProgram);
    ASSERT_EQ(64u, batch->m_Layout.m_Stride);
    desc->m_VisibleInstanceProgram.m_Count = companion_size;
    ASSERT_TRUE(dmGraphics::ReloadProgram(m_Graphics, program, desc, error, sizeof(error)));
    ASSERT_EQ((dmGraphics::HProgram)0, dmGraphics::GetVisibleInstanceProgram(program, world_attribute));
    dmGraphics::LoadVisibleInstanceProgram(m_Graphics, program, world_attribute);
    companion = dmGraphics::GetVisibleInstanceProgram(program, world_attribute);
    ASSERT_NE((dmGraphics::HProgram)0, companion);
    ASSERT_NE(companion_version, dmGraphics::GetProgramVersion(companion));
    ASSERT_NE(dmGraphics::GetProgramVersion(program), dmGraphics::GetProgramVersion(companion));
    dmDDF::FreeMessage(desc);
    dmRender::ClearRenderObjects(m_Render);
    dmGraphics::SetRenderTarget(m_Graphics, 0, dmGraphics::RenderTargetBindingParams());
    dmRender::DeleteRenderItem(m_Render, items[1]);
    dmRender::DeleteRenderItem(m_Render, items[2]);
    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
    dmRender::DeleteMaterial(m_Render, material);
    dmGraphics::DeleteProgram(m_Graphics, program);
    dmGraphics::DeleteIndexBuffer(index_buffer);
    dmGraphics::DeleteStorageBuffer(m_Graphics, vertex_storage);
    for (uint32_t i = 0; i < 3; ++i)
    {
        dmGraphics::DeleteRenderTarget(m_Graphics, targets[i]);
    }
}

#if defined(DM_TEST_GPU_WEBGPU)
// Verifies that culling runs again after a lost device is restored, although the view and the items haven't changed.
// Guards against a stale culling program and against reusing outputs that were lost with the device, which would
// leave every instanced model invisible, and against polling forever for a snapshot that was never submitted.
TEST_F(GpuIndirectTest, DeviceLossRecomputesBatches)
{
    dmResource::NewFactoryParams factory_params;
    dmResource::HFactory factory = dmResource::NewFactory(&factory_params, ".");
    ASSERT_NE((dmResource::HFactory)0, factory);
    dmScript::ContextParams script_params = {};
    script_params.m_Factory = factory;
    dmScript::HContext script = dmScript::NewContext(script_params);
    m_Render->m_Recording.m_ScriptContext = script;

    dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(m_Render, NoopDispatch, 0, 0);
    dmRender::HRenderItem item = dmRender::NewRenderItem(m_Render, dispatch, 0);
    Matrix4 world = Matrix4::translation(Vector3(0.25f, 0, 0));
    dmRender::SetBoundingSphere(m_Render, item, Point3(0), 0.1f);
    dmRender::SetWorldTransform(m_Render, item, world);
    dmRender::SetRenderItemGpuDriven(m_Render, item, true);
    dmRender::Enable(m_Render, item, true);

    dmRender::GpuCullingContext& gpu = m_Render->m_GpuCullingContext;
    dmRender::FrustumOptions options;
    options.m_Matrix = Matrix4::orthographic(-1, 1, -1, 1, -1, 1);
    options.m_NumPlanes = dmRender::FRUSTUM_PLANES_ALL;
    dmRender::RenderObject object;
    object.m_VertexCount = 3;
    uint32_t slot = (uint32_t)item;
    for (uint32_t loss = 0; loss < 3; ++loss)
    {
        if (loss)
        {
            CompleteFrame();
            dmGraphics::HAsyncBufferReadback snapshot = dmGraphics::RequestStorageBufferReadback(m_Graphics, gpu.m_WorldBuffer, 0, sizeof(uint32_t));
            wgpuDeviceDestroy(dmGraphics::WebGPUGetDevice(m_Graphics));
            dmRender::UpdateContextEvents(m_Render);
            ASSERT_EQ(1, m_Render->m_IsContextLost);
            dmRender::UpdateContextEvents(m_Render);
            ASSERT_EQ(0, m_Render->m_IsContextLost);
            uint32_t unused;
            ASSERT_EQ(dmGraphics::BUFFER_READBACK_FAILED, dmGraphics::PollStorageBufferReadback(snapshot, &unused));
            dmGraphics::DeleteStorageBufferReadback(snapshot);

            ASSERT_TRUE(dmRender::StartResourceReload(m_Render, 0, 0));
            while (m_Render->m_ResourceReload)
            {
                dmRender::UpdateResourceReload(m_Render, 0);
            }

            dmGraphics::BeginFrame(m_Graphics);
        }

        BeginPreparedFrame(m_Render, dispatch, 0);
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::DrawRenderList(m_Render, 0, 0, &options, dmRender::SORT_NONE));
        ASSERT_EQ(dmRender::RESULT_OK, dmRender::AddToRender(m_Render, &object, &slot, 1, WORLD_LAYOUT));
        dmRender::HGpuRenderBatch batch = gpu.GetRenderBatch(0);
        ASSERT_NE((dmRender::HGpuRenderBatch)0, batch);

        uint32_t arguments[5];
        ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_ArgumentBuffer, 0, sizeof(arguments), arguments));
        ASSERT_EQ(3u, arguments[0]);
        ASSERT_EQ(1u, arguments[1]);
        Matrix4 instance;
        ASSERT_TRUE(ReadBuffer(m_Graphics, batch->m_InstanceBuffer, 0, sizeof(instance), &instance));
        ASSERT_EQ(0, memcmp(&world, &instance, sizeof(world)));
        dmRender::ClearRenderObjects(m_Render);
    }

    dmRender::DeleteRenderItem(m_Render, item);
    dmRender::UnregisterRenderListDispatch(m_Render, dispatch);
    m_Render->m_Recording.m_ScriptContext = m_Script;
    dmScript::DeleteContext(script);
    dmResource::DeleteFactory(factory);
}
#endif

extern "C" void dmExportedSymbols();
int main(int argc, char** argv)
{
#if !defined(DM_TEST_GPU_VULKAN) && !defined(DM_TEST_GPU_WEBGPU)
    MTL::Device* device = MTL::CreateSystemDefaultDevice();
    if (!device)
    {
        printf("Skipping native GPU culling tests. No Metal device available.\n");
        return 0;
    }

    device->release();
#endif
    dmExportedSymbols();
    TestMainPlatformInit();
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
