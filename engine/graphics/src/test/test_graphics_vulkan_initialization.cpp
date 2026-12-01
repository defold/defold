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
#include <platform/window.hpp>
#include "../vulkan/graphics_vulkan_private.h"

#if defined(__MACH__)
// These macOS-only queries are never reached by the injected startup failures.
static PFN_vkGetPhysicalDeviceFormatProperties2 vkGetPhysicalDeviceFormatProperties2;
static PFN_vkGetPhysicalDeviceProperties2 vkGetPhysicalDeviceProperties2;
#endif

namespace dmGraphics
{
    static uint32_t g_NativeFrameBegins;
    static uint32_t g_NativeFrameCancels;

    static void TestNativeBeginFrame(HContext)
    {
        ++g_NativeFrameBegins;
    }

    static void TestNativeCancelFrame(VulkanContext*)
    {
        ++g_NativeFrameCancels;
    }

    bool     TestNativeInit(const ContextParams& params);
    bool     TestNativeInitializeContext(HContext context);
    void     TestLoadVulkanFunctions(VkInstance instance);
    VkResult TestCreateInstance(VkInstance* instance, uint32_t api_version,
                                const char** extensions, uint16_t extension_count, const char** layers, uint16_t layer_count,
                                const char** layer_extensions, uint16_t layer_extension_count);
}

// Exercise the real context lifetime and teardown using deterministic failures,
// without a system Vulkan loader, native window, or GPU.
// Exercise Android's window-size publication against the same null window used by the desktop fixture.
#define NativeSyncWindowSize TestAndroidSyncWindowSize
#include "../vulkan/android/graphics_vulkan_android.h"
#define NativeBeginFrame TestNativeBeginFrame
#define NativeCancelFrame TestNativeCancelFrame
#define NativeInit TestNativeInit
#define NativeInitializeContext TestNativeInitializeContext
#define LoadVulkanFunctions TestLoadVulkanFunctions
#define CreateInstance TestCreateInstance
#include "../vulkan/graphics_vulkan.cpp"
#undef NativeSyncWindowSize
#undef NativeBeginFrame
#undef NativeCancelFrame
#undef NativeInit
#undef NativeInitializeContext
#undef LoadVulkanFunctions
#undef CreateInstance

static bool g_LiveHandles[64];
static uint32_t g_HandleCount;
static uint32_t g_DestroyedInstances;
static uint32_t g_DestroyedSurfaces;
static uint32_t g_DestroyedDevices;
static uint32_t g_FailureStage;
static uint32_t g_ResourceCreationAttempts;

template <typename T>
static T NewHandle()
{
    ++g_HandleCount;
    assert(g_HandleCount < DM_ARRAY_SIZE(g_LiveHandles));
    g_LiveHandles[g_HandleCount] = true;
    return (T) (uintptr_t) g_HandleCount;
}

template <typename T>
static void ReleaseHandle(T handle)
{
    if (handle == VK_NULL_HANDLE)
    {
        return;
    }

    uintptr_t index = (uintptr_t) handle;
    ASSERT_LT(index, DM_ARRAY_SIZE(g_LiveHandles));
    ASSERT_TRUE(g_LiveHandles[index]);
    g_LiveHandles[index] = false;
}

template <typename T>
static void VKAPI_CALL DestroyDeviceResource(VkDevice device, T handle, const VkAllocationCallbacks*)
{
    ASSERT_TRUE(g_LiveHandles[(uintptr_t) device]);
    ReleaseHandle(handle);
}

static void VKAPI_CALL DestroyInstance(VkInstance instance, const VkAllocationCallbacks*)
{
    ++g_DestroyedInstances;
    ReleaseHandle(instance);
}

static void VKAPI_CALL DestroySurface(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks*)
{
    ASSERT_TRUE(g_LiveHandles[(uintptr_t) instance]);
    ++g_DestroyedSurfaces;
    ReleaseHandle(surface);
}

static void VKAPI_CALL DestroyDevice(VkDevice device, const VkAllocationCallbacks*)
{
    ++g_DestroyedDevices;
    ReleaseHandle(device);
}

static VkResult VKAPI_CALL DeviceWaitIdle(VkDevice device)
{
    EXPECT_TRUE(g_LiveHandles[(uintptr_t) device]);
    return VK_SUCCESS;
}

static VkResult VKAPI_CALL EnumeratePhysicalDevices(VkInstance instance, uint32_t* count, VkPhysicalDevice*)
{
    *count = 0;
    return VK_SUCCESS;
}

static VkResult VKAPI_CALL CreateSwapchain(VkDevice, const VkSwapchainCreateInfoKHR*, const VkAllocationCallbacks*, VkSwapchainKHR* swapchain)
{
    *swapchain = NewHandle<VkSwapchainKHR>();
    return VK_SUCCESS;
}

static VkResult VKAPI_CALL GetSwapchainImages(VkDevice, VkSwapchainKHR, uint32_t* count, VkImage* images)
{
    *count = 2;
    if (images)
    {
        // Swap-chain images are owned by Vulkan, not destroyed by the application.
        images[0] = (VkImage) (uintptr_t) 60;
        images[1] = (VkImage) (uintptr_t) 61;
    }

    return VK_SUCCESS;
}

template <typename CreateInfo, typename Handle>
static VkResult VKAPI_CALL CreateDeviceResource(VkDevice, const CreateInfo*, const VkAllocationCallbacks*, Handle* handle)
{
    *handle = NewHandle<Handle>();
    return VK_SUCCESS;
}

template <typename CreateInfo, typename Handle>
static VkResult VKAPI_CALL FailCreateDeviceResource(VkDevice, const CreateInfo*, const VkAllocationCallbacks*, Handle* handle)
{
    *handle = (Handle) (uintptr_t) -1;
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}

template <typename CreateInfo, typename Handle>
static VkResult VKAPI_CALL FailSecondCreateDeviceResource(VkDevice device, const CreateInfo* info, const VkAllocationCallbacks* allocator, Handle* handle)
{
    if (++g_ResourceCreationAttempts == 2)
    {
        return FailCreateDeviceResource(device, info, allocator, handle);
    }

    return CreateDeviceResource(device, info, allocator, handle);
}

static void VKAPI_CALL GetImageMemoryRequirements(VkDevice, VkImage, VkMemoryRequirements* requirements)
{
    requirements->size = 64;
    requirements->alignment = 1;
    requirements->memoryTypeBits = 1;
}

static void VKAPI_CALL GetMemoryProperties(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties* properties)
{
    properties->memoryTypeCount = 1;
    properties->memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
}

static VkResult VKAPI_CALL BindImageMemory(VkDevice, VkImage, VkDeviceMemory, VkDeviceSize)
{
    return VK_SUCCESS;
}

namespace dmPlatform
{
    const char** VulkanGetRequiredInstanceExtensions(uint32_t* count)
    {
        *count = 0;
        return 0;
    }

    void VulkanSetLoader(PFN_vkGetInstanceProcAddr)
    {
    }

}

namespace dmGraphics
{
    bool TestNativeInit(const ContextParams&)
    {
        return true;
    }

    void TestLoadVulkanFunctions(VkInstance)
    {
    }

    VkResult TestCreateInstance(VkInstance* instance, uint32_t, const char**, uint16_t,
                                const char**, uint16_t, const char**, uint16_t)
    {
        *instance = NewHandle<VkInstance>();
        return VK_SUCCESS;
    }

    VkResult CreateWindowSurface(HWindow, VkInstance, VkSurfaceKHR* surface, bool, void**)
    {
        if (g_FailureStage == 0)
        {
            // A failed platform factory may overwrite the output with an invalid handle.
            *surface = (VkSurfaceKHR) (uintptr_t) 63;
            return VK_ERROR_INITIALIZATION_FAILED;
        }

        *surface = NewHandle<VkSurfaceKHR>();
        return VK_SUCCESS;
    }

    bool TestNativeInitializeContext(HContext hcontext)
    {
        if (g_FailureStage < 2)
        {
            // Real initialization fails either at surface creation or device selection.
            return InitializeVulkan(hcontext);
        }

        // Model failure after only some swap-chain and rendering resources exist.
        // Every live handle is tracked, including gaps in partially filled arrays.
        VulkanContext* context = (VulkanContext*) hcontext;
        context->m_WindowSurface = NewHandle<VkSurfaceKHR>();
        context->m_LogicalDevice.m_Device = NewHandle<VkDevice>();
        context->m_LogicalDevice.m_CommandPool = NewHandle<VkCommandPool>();
        context->m_LogicalDevice.m_QueueMutex = dmMutex::New();
        context->m_PhysicalDevice.m_QueueFamilyProperties = new VkQueueFamilyProperties[1];
        context->m_PhysicalDevice.m_DeviceExtensions = new VkExtensionProperties[1];
        context->m_VkPipelineCache = NewHandle<VkPipelineCache>();
        context->m_DynamicOffsetBuffer = (uint32_t*) malloc(sizeof(uint32_t));
        context->m_MainFrameBuffers.SetCapacity(2);
        context->m_MainFrameBuffers.SetSize(2);
        context->m_MainFrameBuffers[0] = NewHandle<VkFramebuffer>();
        context->m_MainFrameBuffers[1] = VK_NULL_HANDLE;
        context->m_MainRenderPass = NewHandle<VkRenderPass>();
        context->m_MainResourcesToDestroy[0] = new ResourcesToDestroyList;
        context->m_FrameResources[0].m_ImageAvailable = NewHandle<VkSemaphore>();
        context->m_DefaultTexture2D = new VulkanTexture;
        InitializeVulkanTexture(context->m_DefaultTexture2D);
        context->m_DefaultTexture2D->m_Handle.m_Image = NewHandle<VkImage>();
        context->m_DefaultTexture2D->m_Handle.m_ImageView = NewHandle<VkImageView>();
        context->m_DefaultTexture2D->m_DeviceBuffer.m_Allocation.m_Handle.m_Memory = NewHandle<VkDeviceMemory>();

        SwapChainCapabilities capabilities;
        VkSurfaceFormatKHR format = { VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
        capabilities.m_SurfaceFormats.SetCapacity(1);
        capabilities.m_SurfaceFormats.Push(format);
        QueueFamily queues;
        InitializeVulkanTexture(&context->m_ResolveTexture);
        context->m_SwapChain = new SwapChain(context->m_WindowSurface, VK_SAMPLE_COUNT_1_BIT,
                                             capabilities, queues, &context->m_ResolveTexture, 0);
        if (g_FailureStage >= 3)
        {
            memset(&capabilities.m_SurfaceCapabilities, 0, sizeof(capabilities.m_SurfaceCapabilities));
            capabilities.m_SurfaceCapabilities.currentExtent.width = 640;
            capabilities.m_SurfaceCapabilities.currentExtent.height = 480;
            capabilities.m_SurfaceCapabilities.maxImageExtent = capabilities.m_SurfaceCapabilities.currentExtent;
            capabilities.m_SurfaceCapabilities.minImageCount = 1;
            capabilities.m_SurfaceCapabilities.supportedCompositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
            // Poison unused capacity so cleanup cannot accidentally rely on zeroed allocator memory.
            context->m_SwapChain->m_ImageViews.SetCapacity(2);
            context->m_SwapChain->m_ImageViews.SetSize(2);
            context->m_SwapChain->m_RenderFinishedSemaphores.SetCapacity(2);
            context->m_SwapChain->m_RenderFinishedSemaphores.SetSize(2);
            for (uint32_t i = 0; i < 2; ++i)
            {
                context->m_SwapChain->m_ImageViews[i] = (VkImageView) (uintptr_t) 63;
                context->m_SwapChain->m_RenderFinishedSemaphores[i] = (VkSemaphore) (uintptr_t) 63;
            }

            uint32_t width = 640, height = 480;
            VkResult result = UpdateSwapChain(&context->m_PhysicalDevice, &context->m_LogicalDevice,
                                              &width, &height, true, capabilities, context->m_SwapChain);
            if (g_FailureStage == 4 && result == VK_SUCCESS)
            {
                DestroyMainFrameBuffers(context);
                result = CreateMainFrameBuffers(context);
            }
            EXPECT_EQ(VK_ERROR_OUT_OF_DEVICE_MEMORY, result);
            return false;
        }

        context->m_SwapChain->m_SwapChain = NewHandle<VkSwapchainKHR>();
        context->m_SwapChain->m_ImageViews.SetCapacity(2);
        context->m_SwapChain->m_ImageViews.SetSize(2);
        context->m_SwapChain->m_ImageViews[0] = NewHandle<VkImageView>();
        context->m_SwapChain->m_ImageViews[1] = VK_NULL_HANDLE;
        context->m_SwapChain->m_RenderFinishedSemaphores.SetCapacity(2);
        context->m_SwapChain->m_RenderFinishedSemaphores.SetSize(2);
        context->m_SwapChain->m_RenderFinishedSemaphores[0] = NewHandle<VkSemaphore>();
        context->m_SwapChain->m_RenderFinishedSemaphores[1] = VK_NULL_HANDLE;
        context->m_ResolveTexture.m_Handle.m_Image = NewHandle<VkImage>();
        context->m_ResolveTexture.m_DeviceBuffer.m_Allocation.m_Handle.m_Memory = NewHandle<VkDeviceMemory>();
        return false;
    }

}

class VulkanInitializationTest : public jc_test_base_class
{
    public:
    static void CountResize(void* user_data, uint32_t, uint32_t)
    {
        ++*(uint32_t*) user_data;
    }

    void SetUp()
    {
        memset(g_LiveHandles, 0, sizeof(g_LiveHandles));
        g_HandleCount = 0;
        g_DestroyedInstances = 0;
        g_DestroyedSurfaces = 0;
        g_DestroyedDevices = 0;
        g_FailureStage = 0;
        g_ResourceCreationAttempts = 0;
        vkDestroyInstance = DestroyInstance;
        vkDestroySurfaceKHR = DestroySurface;
        vkDestroyDevice = DestroyDevice;
        vkDeviceWaitIdle = DeviceWaitIdle;
        vkEnumeratePhysicalDevices = EnumeratePhysicalDevices;
        vkDestroyCommandPool = DestroyDeviceResource<VkCommandPool>;
        vkDestroyPipelineCache = DestroyDeviceResource<VkPipelineCache>;
        vkDestroyFramebuffer = DestroyDeviceResource<VkFramebuffer>;
        vkDestroyRenderPass = DestroyDeviceResource<VkRenderPass>;
        vkDestroySemaphore = DestroyDeviceResource<VkSemaphore>;
        vkDestroyFence = DestroyDeviceResource<VkFence>;
        vkDestroyImage = DestroyDeviceResource<VkImage>;
        vkDestroyImageView = DestroyDeviceResource<VkImageView>;
        vkDestroySwapchainKHR = DestroyDeviceResource<VkSwapchainKHR>;
        vkFreeMemory = DestroyDeviceResource<VkDeviceMemory>;
        vkCreateSwapchainKHR = CreateSwapchain;
        vkGetSwapchainImagesKHR = GetSwapchainImages;
        vkCreateImageView = CreateDeviceResource<VkImageViewCreateInfo, VkImageView>;
        vkCreateSemaphore = CreateDeviceResource<VkSemaphoreCreateInfo, VkSemaphore>;
        m_Params = dmGraphics::ContextParams();
        m_Params.m_Window = dmPlatform::NewWindow();
        WindowCreateParams window_params;
        WindowCreateParamsInitialize(&window_params);
        m_ResizeCallbacks = 0;
        window_params.m_ResizeCallback = CountResize;
        window_params.m_ResizeCallbackUserData = &m_ResizeCallbacks;
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Params.m_Window, window_params));
    }

    void TearDown()
    {
        ASSERT_EQ((dmGraphics::HContext) 0, dmGraphics::VulkanGetContext());
        for (uint32_t i = 1; i <= g_HandleCount; ++i)
        {
            EXPECT_FALSE(g_LiveHandles[i]);
        }

        dmPlatform::CloseWindow(m_Params.m_Window);
        dmPlatform::DeleteWindow(m_Params.m_Window);
    }

    dmGraphics::ContextParams m_Params;
    uint32_t                  m_ResizeCallbacks;
};

static uint32_t g_RenderPassCreations;
static bool g_FailLoadPass;

static VkResult VKAPI_CALL CreateFormatChangeRenderPass(VkDevice, const VkRenderPassCreateInfo* info,
                                                        const VkAllocationCallbacks*, VkRenderPass* pass)
{
    ++g_RenderPassCreations;
    EXPECT_EQ(VK_FORMAT_R8G8B8A8_UNORM, info->pAttachments[0].format);
    if (g_FailLoadPass && info->pAttachments[0].loadOp == VK_ATTACHMENT_LOAD_OP_LOAD)
    {
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    *pass = NewHandle<VkRenderPass>();
    return VK_SUCCESS;
}

// A failed format change must keep both old main render passes usable and retry their replacement as a pair.
TEST_F(VulkanInitializationTest, RetriesMainRenderPassFormatChange)
{
    using namespace dmGraphics;
    VulkanContext context(m_Params, VK_NULL_HANDLE);
    const VkSurfaceFormatKHR format = { VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
    SwapChainCapabilities capabilities;
    capabilities.m_SurfaceFormats.SetCapacity(1);
    capabilities.m_SurfaceFormats.Push(format);
    QueueFamily queues = {};
    SwapChain swapchain(VK_NULL_HANDLE, VK_SAMPLE_COUNT_1_BIT, capabilities, queues, &context.m_ResolveTexture, 0);
    context.m_SwapChain = &swapchain;
    context.m_BaseContext.m_DisableDepthStencil = 1;
    context.m_LogicalDevice.m_Device = NewHandle<VkDevice>();
    const VkRenderPass clear_pass = context.m_MainRenderPass = NewHandle<VkRenderPass>();
    const VkRenderPass load_pass = context.m_MainRenderPassLoad = NewHandle<VkRenderPass>();
    context.m_MainRenderPassFormat = VK_FORMAT_B8G8R8A8_UNORM;

    g_RenderPassCreations = 0;
    g_FailLoadPass = true;
    vkCreateRenderPass = CreateFormatChangeRenderPass;
    EXPECT_EQ(VK_ERROR_OUT_OF_DEVICE_MEMORY, UpdateMainRenderPasses(&context));
    EXPECT_EQ(clear_pass, context.m_MainRenderPass);
    EXPECT_EQ(load_pass, context.m_MainRenderPassLoad);
    EXPECT_EQ(VK_FORMAT_B8G8R8A8_UNORM, context.m_MainRenderPassFormat);

    g_FailLoadPass = false;
    EXPECT_EQ(VK_SUCCESS, UpdateMainRenderPasses(&context));
    EXPECT_EQ(format.format, context.m_MainRenderPassFormat);
    EXPECT_FALSE(g_LiveHandles[(uintptr_t) clear_pass]);
    EXPECT_FALSE(g_LiveHandles[(uintptr_t) load_pass]);
    EXPECT_EQ(VK_SUCCESS, UpdateMainRenderPasses(&context));
    EXPECT_EQ(4u, g_RenderPassCreations);

    ReleaseHandle(context.m_MainRenderPass);
    ReleaseHandle(context.m_MainRenderPassLoad);
    ReleaseHandle(context.m_LogicalDevice.m_Device);
}

static VkResult VKAPI_CALL CreateFormatChangePipeline(VkDevice, VkPipelineCache, uint32_t, const VkGraphicsPipelineCreateInfo*,
                                                      const VkAllocationCallbacks*, VkPipeline* pipeline)
{
    *pipeline = NewHandle<VkPipeline>();
    return VK_SUCCESS;
}

// The backbuffer keeps one target ID across format changes; draws must use a pipeline compatible with its current format.
TEST_F(VulkanInitializationTest, BackbufferPipelinesUseRenderPassFormat)
{
    using namespace dmGraphics;
    VulkanRenderTarget target(DM_RENDERTARGET_BACKBUFFER_ID);
    VulkanProgram program;
    PipelineCache cache;
    cache.SetCapacity(4, 4);
    VertexDeclaration::Stream stream = {};
    stream.m_Size = 1;
    stream.m_Type = TYPE_FLOAT;
    VertexDeclaration decl = {};
    decl.m_StreamCount = 1;
    decl.m_Streams = &stream;
    VertexDeclaration* declaration = &decl;
    const PipelineState state = GetDefaultPipelineState();
    vkCreateGraphicsPipelines = CreateFormatChangePipeline;

    const VkFormat formats[] = { VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM };
    VkPipeline pipelines[DM_ARRAY_SIZE(formats)];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(formats); ++i)
    {
        pipelines[i] = *GetOrCreatePipeline(VK_NULL_HANDLE, VK_NULL_HANDLE, VK_SAMPLE_COUNT_1_BIT, formats[i], state, cache,
                                            &program, &target, &declaration, 1);
    }
    EXPECT_NE(pipelines[0], pipelines[1]);
    EXPECT_EQ(pipelines[0], pipelines[2]);
    ReleaseHandle(pipelines[0]);
    ReleaseHandle(pipelines[1]);
}

// A replacement swapchain can gain or lose backbuffer readback through either its usage flags or its pixel format.
TEST(VulkanSwapChainTest, BackbufferReadbackSupport)
{
    using namespace dmGraphics;
    GraphicsContext context = {};
    const VkImageUsageFlags readback_usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    SetBackbufferReadbackSupport(&context, readback_usage, VK_FORMAT_B8G8R8A8_SRGB);
    ASSERT_TRUE(IsContextFeatureSupported(&context, CONTEXT_FEATURE_BACKBUFFER_READBACK));
    SetBackbufferReadbackSupport(&context, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_FORMAT_B8G8R8A8_UNORM);
    ASSERT_FALSE(IsContextFeatureSupported(&context, CONTEXT_FEATURE_BACKBUFFER_READBACK));
    SetBackbufferReadbackSupport(&context, readback_usage, VK_FORMAT_R8G8B8A8_UNORM);
    ASSERT_TRUE(IsContextFeatureSupported(&context, CONTEXT_FEATURE_BACKBUFFER_READBACK));
    SetBackbufferReadbackSupport(&context, readback_usage, VK_FORMAT_R16G16B16A16_SFLOAT);
    ASSERT_FALSE(IsContextFeatureSupported(&context, CONTEXT_FEATURE_BACKBUFFER_READBACK));
}

// Repeated zero-extent frames must release the Android render lock, and an active frame must never acquire it twice.
TEST_F(VulkanInitializationTest, NativeFrameLifetime)
{
    using namespace dmGraphics;
    VulkanContext context(m_Params, VK_NULL_HANDLE);
    ResourcesToDestroyList resources[DM_MAX_FRAMES_IN_FLIGHT];
    for (uint32_t i = 0; i < context.m_NumFramesInFlight; ++i)
    {
        context.m_MainResourcesToDestroy[i] = &resources[i];
    }

    g_NativeFrameBegins = 0;
    g_NativeFrameCancels = 0;
    context.m_FixedSwapChainExtent.width = 1;
    context.m_FixedSwapChainExtent.height = 0;
    for (uint32_t attempt = 1; attempt <= 2; ++attempt)
    {
        VulkanBeginFrame((HContext) & context);
        ASSERT_FALSE(context.m_FrameBegun);
        ASSERT_EQ(attempt, g_NativeFrameBegins);
        ASSERT_EQ(attempt, g_NativeFrameCancels);
        VulkanFlip((HContext) & context);
        ASSERT_EQ(attempt, g_NativeFrameCancels);
    }

    context.m_FrameBegun = 1;
    VulkanBeginFrame((HContext) & context);
    ASSERT_TRUE(context.m_FrameBegun);
    ASSERT_EQ(2u, g_NativeFrameBegins);
    ASSERT_EQ(2u, g_NativeFrameCancels);
}

static VkResult VKAPI_CALL GetClampedSurfaceCapabilities(VkPhysicalDevice, VkSurfaceKHR, VkSurfaceCapabilitiesKHR* capabilities)
{
    *capabilities = {};
    capabilities->currentExtent = { UINT32_MAX, UINT32_MAX };
    capabilities->maxImageExtent = { 320, 240 };
    return VK_SUCCESS;
}

static VkResult VKAPI_CALL GetSurfaceFormats(VkPhysicalDevice, VkSurfaceKHR, uint32_t* count, VkSurfaceFormatKHR* formats)
{
    *count = 1;
    if (formats)
    {
        formats[0] = { VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
    }

    return VK_SUCCESS;
}

// A larger native window that clamps to the existing swapchain must publish the effective size even when no rebuild occurs.
TEST_F(VulkanInitializationTest, ClampedWindowReportsMatchingSwapChainExtent)
{
    using namespace dmGraphics;
    VulkanContext context(m_Params, VK_NULL_HANDLE);
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR = GetClampedSurfaceCapabilities;
    vkGetPhysicalDeviceSurfaceFormatsKHR = GetSurfaceFormats;
    SwapChainCapabilities& cached = context.m_SwapChainCapabilities;
    GetClampedSurfaceCapabilities(VK_NULL_HANDLE, VK_NULL_HANDLE, &cached.m_SurfaceCapabilities);
    cached.m_SurfaceFormats.SetCapacity(1);
    VkSurfaceFormatKHR format = { VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
    cached.m_SurfaceFormats.Push(format);
    QueueFamily queues = {};
    SwapChain swapchain(VK_NULL_HANDLE, VK_SAMPLE_COUNT_1_BIT, cached, queues, 0, 0);
    swapchain.m_ImageExtent = cached.m_SurfaceCapabilities.maxImageExtent;
    context.m_SwapChain = &swapchain;

    // The second call also covers an Android event that republishes the same native size after the successful check.
    for (uint32_t i = 0; i < 2; ++i)
    {
        dmPlatform::SetWindowSize(m_Params.m_Window, 640, 480);
        m_ResizeCallbacks = 0;
        ASSERT_EQ(VK_SUCCESS, EnsureSwapChainReady(&context));
        ASSERT_EQ(320u, dmPlatform::GetWindowWidth(m_Params.m_Window));
        ASSERT_EQ(240u, dmPlatform::GetWindowHeight(m_Params.m_Window));
        ASSERT_EQ(1u, m_ResizeCallbacks);
        ASSERT_EQ(640u, context.m_LastCheckedWindowExtent.width);
        ASSERT_EQ(480u, context.m_LastCheckedWindowExtent.height);
    }

    ASSERT_EQ(VK_SUCCESS, EnsureSwapChainReady(&context));
    ASSERT_EQ(1u, m_ResizeCallbacks);
}

// A failed surface must release the instance and clear the global context for another attempt.
TEST_F(VulkanInitializationTest, SurfaceFailureCanRetry)
{
    ASSERT_EQ((dmGraphics::HContext) 0, dmGraphics::VulkanNewContext(m_Params));
    ASSERT_EQ((dmGraphics::HContext) 0, dmGraphics::VulkanNewContext(m_Params));
    ASSERT_EQ(2, g_DestroyedInstances);
    ASSERT_EQ(0, g_DestroyedSurfaces);
    ASSERT_EQ(0, g_DestroyedDevices);
}

// A surface without a usable presentation device must be destroyed before its instance.
TEST_F(VulkanInitializationTest, DeviceSelectionFailure)
{
    g_FailureStage = 1;
    ASSERT_EQ((dmGraphics::HContext) 0, dmGraphics::VulkanNewContext(m_Params));
    ASSERT_EQ(1, g_DestroyedInstances);
    ASSERT_EQ(1, g_DestroyedSurfaces);
    ASSERT_EQ(0, g_DestroyedDevices);
}

// Partial swap-chain/default-resource allocation must release every handle exactly once, including resolve memory.
TEST_F(VulkanInitializationTest, PartialRenderingResources)
{
    g_FailureStage = 2;
    ASSERT_EQ((dmGraphics::HContext) 0, dmGraphics::VulkanNewContext(m_Params));
    ASSERT_EQ(1, g_DestroyedInstances);
    ASSERT_EQ(1, g_DestroyedSurfaces);
    ASSERT_EQ(1, g_DestroyedDevices);
}

// A failure partway through swap-chain allocation must not destroy uninitialized array entries.
TEST_F(VulkanInitializationTest, SwapChainSemaphoreFailure)
{
    g_FailureStage = 3;
    vkCreateSemaphore = FailSecondCreateDeviceResource<VkSemaphoreCreateInfo, VkSemaphore>;
    ASSERT_EQ((dmGraphics::HContext) 0, dmGraphics::VulkanNewContext(m_Params));
    ASSERT_EQ(2u, g_ResourceCreationAttempts);
    ASSERT_EQ(1, g_DestroyedInstances);
    ASSERT_EQ(1, g_DestroyedSurfaces);
    ASSERT_EQ(1, g_DestroyedDevices);
}

// A failed second swapchain image view must release the first view and its semaphore exactly once.
TEST_F(VulkanInitializationTest, SwapChainImageViewFailure)
{
    g_FailureStage = 3;
    vkCreateImageView = FailSecondCreateDeviceResource<VkImageViewCreateInfo, VkImageView>;
    ASSERT_EQ((dmGraphics::HContext) 0, dmGraphics::VulkanNewContext(m_Params));
    ASSERT_EQ(2u, g_ResourceCreationAttempts);
}

// A failed second main framebuffer must release the first framebuffer and discard the failed output.
TEST_F(VulkanInitializationTest, SwapChainFramebufferFailure)
{
    g_FailureStage = 4;
    vkCreateFramebuffer = FailSecondCreateDeviceResource<VkFramebufferCreateInfo, VkFramebuffer>;
    ASSERT_EQ((dmGraphics::HContext) 0, dmGraphics::VulkanNewContext(m_Params));
    ASSERT_EQ(2u, g_ResourceCreationAttempts);
}

static void CheckTextureCreationFailure(VkDevice device, dmGraphics::VulkanTexture* texture)
{
    using namespace dmGraphics;
    ASSERT_EQ(VK_ERROR_OUT_OF_DEVICE_MEMORY, CreateTexture(VK_NULL_HANDLE, device, 8, 8, 1, 1, 1, VK_SAMPLE_COUNT_1_BIT,
                                                           VK_FORMAT_D32_SFLOAT, VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, texture));
    ASSERT_EQ(VK_NULL_HANDLE, texture->m_Handle.m_Image);
    ASSERT_EQ(VK_NULL_HANDLE, texture->m_Handle.m_ImageView);
    ASSERT_EQ(VK_NULL_HANDLE, texture->m_DeviceBuffer.m_Allocation.m_Handle.m_Memory);
}

// Image, memory, and view creation failures must discard only the handles created by that attempt.
TEST_F(VulkanInitializationTest, TextureCreationFailuresReleaseOnlyCreatedResources)
{
    using namespace dmGraphics;
    VkDevice device = NewHandle<VkDevice>();
    vkGetImageMemoryRequirements = GetImageMemoryRequirements;
    vkGetPhysicalDeviceMemoryProperties = GetMemoryProperties;
    vkBindImageMemory = BindImageMemory;
    VulkanTexture texture;
    InitializeVulkanTexture(&texture);

    vkCreateImage = FailCreateDeviceResource<VkImageCreateInfo, VkImage>;
    CheckTextureCreationFailure(device, &texture);

    vkCreateImage = CreateDeviceResource<VkImageCreateInfo, VkImage>;
    vkAllocateMemory = FailCreateDeviceResource<VkMemoryAllocateInfo, VkDeviceMemory>;
    CheckTextureCreationFailure(device, &texture);

    vkAllocateMemory = CreateDeviceResource<VkMemoryAllocateInfo, VkDeviceMemory>;
    vkCreateImageView = FailCreateDeviceResource<VkImageViewCreateInfo, VkImageView>;
    CheckTextureCreationFailure(device, &texture);
    ReleaseHandle(device);
}

// A device whose command-pool setup failed has no queue mutex and must still be releasable.
TEST_F(VulkanInitializationTest, PartialLogicalDevice)
{
    dmGraphics::LogicalDevice device = {};
    device.m_Device = NewHandle<VkDevice>();
    device.m_CommandPool = NewHandle<VkCommandPool>();
    dmGraphics::DestroyLogicalDevice(&device);
    ASSERT_TRUE(device.m_Device == VK_NULL_HANDLE);
    ASSERT_EQ(1, g_DestroyedDevices);
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
