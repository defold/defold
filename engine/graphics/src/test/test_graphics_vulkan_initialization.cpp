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
#include <platform/window_desktop.h>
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
    bool     TestLoadVulkanLibrary();
    bool     TestNativeInitializeContext(HContext context);
    void     TestLoadVulkanFunctions(VkInstance instance);
    VkResult TestCreateInstance(VkInstance* instance, uint32_t api_version,
                                const char** extensions, uint16_t extension_count, const char** layers, uint16_t layer_count,
                                const char** layer_extensions, uint16_t layer_extension_count, SwapChainPresentSync* present_sync);
}

// Exercise the real context lifetime and teardown using deterministic failures,
// without a system Vulkan loader, native window, or GPU.
// Exercise Android's window-size publication against the same null window used by the desktop fixture.
#define NativeSyncWindowSize TestAndroidSyncWindowSize
#include "../vulkan/android/graphics_vulkan_android.h"
#define NativeBeginFrame TestNativeBeginFrame
#define NativeCancelFrame TestNativeCancelFrame
#define NativeInit TestNativeInit
#define LoadVulkanLibrary TestLoadVulkanLibrary
#define NativeInitializeContext TestNativeInitializeContext
#define LoadVulkanFunctions TestLoadVulkanFunctions
#define CreateInstance TestCreateInstance
#include "../vulkan/graphics_vulkan.cpp"
#undef NativeSyncWindowSize
#undef NativeBeginFrame
#undef NativeCancelFrame
#undef NativeInit
#undef LoadVulkanLibrary
#undef NativeInitializeContext
#undef LoadVulkanFunctions
#undef CreateInstance

static bool g_LiveHandles[64];
static uint32_t g_HandleCount;
static uint32_t g_DestroyedInstances;
static uint32_t g_DestroyedSurfaces;
static uint32_t g_DestroyedDevices;
static bool g_HasSurfaceExtensions;
static bool g_ExpectPortabilityEnumeration;
static const uint32_t NO_INITIALIZATION_FAILURE = UINT32_MAX;
static uint32_t g_FailureStage;
static uint32_t g_ResourceCreationAttempts;
static VkResult g_PresentResult;
static VkFence g_PresentFence;
static VkSemaphore g_PresentSemaphore;
static VkSwapchainKHR g_PresentSwapChain;
static uint32_t g_PresentFenceWaits;
#if defined(DM_PLATFORM_LINUX)
static HWindow g_InstanceExtensionWindow;
#endif
static VkAttachmentDescription g_DepthStencilAttachments[4];
static uint32_t g_CapturedRenderPassCount;

static PFN_vkWaitForPresentKHR g_WaitForPresent;
static HWindow g_PresentWindow;
static uint32_t g_PresentWaitCount;
static uint64_t g_PresentedId;

static VkResult VKAPI_CALL RecordPresent(VkQueue, const VkPresentInfoKHR* info)
{
    const VkPresentIdKHR* ids = (const VkPresentIdKHR*)info->pNext;
    g_PresentedId = ids ? ids->pPresentIds[0] : 0;
    return VK_SUCCESS;
}

static VkResult VKAPI_CALL RecordWait(VkDevice device, VkSwapchainKHR chain, uint64_t id, uint64_t timeout)
{
    ++g_PresentWaitCount;
    EXPECT_TRUE(g_LiveHandles[(uintptr_t)device]);
    EXPECT_TRUE(g_LiveHandles[(uintptr_t)chain]);
    EXPECT_TRUE(dmPlatform::GetWindowStateParam(g_PresentWindow, WINDOW_STATE_OPENED));
    EXPECT_EQ(g_PresentedId, id);
    EXPECT_EQ(UINT64_MAX, timeout);
    return VK_SUCCESS;
}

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

static VkResult VKAPI_CALL PresentWithFence(VkQueue, const VkPresentInfoKHR* info)
{
    const VkSwapchainPresentFenceInfoEXT* fences = (const VkSwapchainPresentFenceInfoEXT*)info->pNext;
    EXPECT_EQ(VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT, fences->sType);
    EXPECT_EQ(1u, fences->swapchainCount);
    EXPECT_EQ(1u, info->waitSemaphoreCount);
    g_PresentFence = fences->pFences[0];
    g_PresentSemaphore = info->pWaitSemaphores[0];
    g_PresentSwapChain = info->pSwapchains[0];
    return g_PresentResult;
}

static VkResult VKAPI_CALL WaitForPresentFence(VkDevice, uint32_t count, const VkFence* fences, VkBool32, uint64_t)
{
    EXPECT_EQ(1u, count);
    EXPECT_EQ(g_PresentFence, fences[0]);
    EXPECT_TRUE(g_LiveHandles[(uintptr_t)g_PresentSemaphore]);
    EXPECT_TRUE(g_LiveHandles[(uintptr_t)g_PresentSwapChain]);
    ++g_PresentFenceWaits;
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

static VkResult VKAPI_CALL CaptureRenderPass(VkDevice, const VkRenderPassCreateInfo* info, const VkAllocationCallbacks*, VkRenderPass* render_pass)
{
    assert(g_CapturedRenderPassCount < DM_ARRAY_SIZE(g_DepthStencilAttachments));
    uint32_t attachment = info->pSubpasses[0].pDepthStencilAttachment->attachment;
    g_DepthStencilAttachments[g_CapturedRenderPassCount++] = info->pAttachments[attachment];
    *render_pass = NewHandle<VkRenderPass>();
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
        static const char* extensions[] = { VK_KHR_SURFACE_EXTENSION_NAME, "VK_EXT_test_surface" };
        *count = g_HasSurfaceExtensions ? DM_ARRAY_SIZE(extensions) : 0;
        return g_HasSurfaceExtensions ? extensions : 0;
    }

    void VulkanSetLoader(PFN_vkGetInstanceProcAddr)
    {
    }

#if defined(DM_PLATFORM_LINUX)
    const char** VulkanGetRequiredInstanceExtensions(HWindow window, uint32_t* count)
    {
        g_InstanceExtensionWindow = window;
        return VulkanGetRequiredInstanceExtensions(count);
    }

    bool VulkanIsSurfaceUnmapped(HWindow)
    {
        return false;
    }

#endif

}

namespace dmGraphics
{
    bool TestNativeInit(const ContextParams&)
    {
        return true;
    }

    bool TestLoadVulkanLibrary()
    {
        return true;
    }

    void TestLoadVulkanFunctions(VkInstance)
    {
    }

    VkResult TestCreateInstance(VkInstance* instance, uint32_t, const char** extensions, uint16_t count,
                                const char**, uint16_t, const char**, uint16_t, SwapChainPresentSync*)
    {
        const uint16_t expected_count = g_ExpectPortabilityEnumeration ? 3 : 2;
        EXPECT_EQ(expected_count, count);
        if (count == expected_count)
        {
            EXPECT_STREQ(VK_KHR_SURFACE_EXTENSION_NAME, extensions[0]);
            EXPECT_STREQ("VK_EXT_test_surface", extensions[1]);
            if (g_ExpectPortabilityEnumeration)
            {
                EXPECT_STREQ(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME, extensions[2]);
            }
        }

        *instance = NewHandle<VkInstance>();
        return VK_SUCCESS;
    }

    VkResult CreateWindowSurface(HWindow window, VkInstance, VkSurfaceKHR* surface, bool, void**)
    {
#if defined(DM_PLATFORM_LINUX)
        // The instance must enable the extension for this surface's window.
        EXPECT_EQ(window, g_InstanceExtensionWindow);
#endif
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

        // Track the swap-chain and rendering resources, including gaps in partially filled arrays.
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
                                             capabilities, queues, &context->m_ResolveTexture, g_WaitForPresent);
        context->m_SwapChain->m_ImageIndex = 0;
        if (g_FailureStage == 3 || g_FailureStage == 4)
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
            context->m_SwapChain->m_ImageSync.SetCapacity(2);
            context->m_SwapChain->m_ImageSync.SetSize(2);
            for (uint32_t i = 0; i < 2; ++i)
            {
                context->m_SwapChain->m_ImageViews[i] = (VkImageView) (uintptr_t) 63;
                memset(&context->m_SwapChain->m_ImageSync[i], 0xff, sizeof(SwapChainImageSync));
            }

            uint32_t width = 640, height = 480;
            VkResult result = UpdateSwapChain(&context->m_PhysicalDevice, &context->m_LogicalDevice,
                                              &width, &height, true, capabilities, context->m_SwapChain, PRESENT_SYNC_SEMAPHORE);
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
        SwapChain* chain = context->m_SwapChain;
        chain->m_ImageSync.SetCapacity(2);
        SwapChainImageSync first = {};
        first.m_RenderFinished = NewHandle<VkSemaphore>();
        SwapChainImageSync second = {};
        chain->m_ImageSync.Push(first);
        chain->m_ImageSync.Push(second);
        if (g_FailureStage == 5)
        {
            chain->m_ImageSync[0].m_PresentFence = NewHandle<VkFence>();
            chain->m_ImageSync[1].m_PresentFence = NewHandle<VkFence>();
            chain->m_ImageIndex = 0;
            EXPECT_EQ(g_PresentResult, chain->Present(&context->m_LogicalDevice, VK_NULL_HANDLE));
        }

        context->m_ResolveTexture.m_Handle.m_Image = NewHandle<VkImage>();
        context->m_ResolveTexture.m_DeviceBuffer.m_Allocation.m_Handle.m_Memory = NewHandle<VkDeviceMemory>();
        if (g_FailureStage == NO_INITIALIZATION_FAILURE)
        {
            VulkanRenderTarget* target = new VulkanRenderTarget(DM_RENDERTARGET_BACKBUFFER_ID);
            context->m_MainRenderTarget = StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, target, ASSET_TYPE_RENDER_TARGET);
            context->m_CurrentSwapchainTexture = StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, VulkanNewTextureInternal({}), ASSET_TYPE_TEXTURE);
        }

        return g_FailureStage == NO_INITIALIZATION_FAILURE;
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
        g_HasSurfaceExtensions = true;
        g_ExpectPortabilityEnumeration = false;
        g_FailureStage = 0;
        g_ResourceCreationAttempts = 0;
#if defined(DM_PLATFORM_LINUX)
        g_InstanceExtensionWindow = 0;
#endif
        g_PresentWaitCount = 0;
        g_PresentedId = 0;
        g_WaitForPresent = 0;
        vkQueuePresentKHR = RecordPresent;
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
        g_PresentWindow = m_Params.m_Window;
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

struct UploadProbe
{
    dmGraphics::VulkanContext* m_Context;
    dmMutex::HMutex            m_Gate;
    uint32_t                   m_Uploads;
    uint32_t                   m_Unrelated;
};

static int WaitForTextureDeletion(HJobContext, HJob, void*, void* data)
{
    UploadProbe* probe = (UploadProbe*)data;
    DM_MUTEX_SCOPED_LOCK(probe->m_Gate);
    return 0;
}

static void UnrelatedCompletion(HJobContext, HJob, JobSystemStatus, void*, void* data, int)
{
    ++((UploadProbe*)data)->m_Unrelated;
}

static void CancelledUploadComplete(dmGraphics::HTexture handle, void* data)
{
    using namespace dmGraphics;
    UploadProbe* probe = (UploadProbe*)data;
    VulkanTexture* texture = GetAssetFromContainer<VulkanTexture>(probe->m_Context->m_BaseContext.m_AssetHandleContainer, handle);
    ASSERT_NE((VulkanTexture*)0, texture);
    ASSERT_EQ(0, dmAtomicGet32(&texture->m_Base.m_DataState));
    ++probe->m_Uploads;
}

// Deletion must retain the texture across every accepted upload, even for the same mip.
// Shutdown delivers only this context's upload callbacks before freeing their state.
TEST_F(VulkanInitializationTest, CancelledUploadsDrainBeforeTeardown)
{
    using namespace dmGraphics;
    JobSystemCreateParams jobs = {};
    jobs.m_ThreadCount = 1;
    m_Params.m_JobContext = JobSystemCreate(&jobs);
    VulkanContext context(m_Params, VK_NULL_HANDLE);
    context.m_LogicalDevice.m_Device = NewHandle<VkDevice>();
    context.m_AsyncProcessingSupport = 1;
    context.m_BaseContext.m_AssetHandleContainerMutex = dmMutex::New();
    InitializeSetTextureAsyncState(context.m_SetTextureAsyncState);
    ResourcesToDestroyList destroyed;
    context.m_MainResourcesToDestroy[0] = &destroyed;

    TextureCreationParams creation;
    creation.m_Width = creation.m_Height = 1;
    HTexture handle = VulkanNewTexture((HContext) & context, creation);
    VulkanTexture* texture = GetAssetFromContainer<VulkanTexture>(context.m_BaseContext.m_AssetHandleContainer, handle);
    texture->m_Handle.m_Image = NewHandle<VkImage>();
    texture->m_Format = VK_FORMAT_R8G8B8A8_UNORM;
    TextureParams params;
    params.m_Width = params.m_Height = 1;
    params.m_Format = TEXTURE_FORMAT_RGBA;
    UploadProbe probe = { &context, dmMutex::New(), 0, 0 };
    {
        DM_MUTEX_SCOPED_LOCK(probe.m_Gate);
        Job job = {};
        job.m_Process = WaitForTextureDeletion;
        job.m_Callback = UnrelatedCompletion;
        job.m_Context = &context;
        job.m_Data = &probe;
        JobSystemPushJob(context.m_JobContext, JobSystemCreateJob(context.m_JobContext, &job));
        for (uint32_t i = 0; i < 2; ++i)
        {
            VulkanSetTextureAsync((HContext) & context, handle, params, CancelledUploadComplete, &probe);
        }

        VulkanDeleteTexture((HContext) & context, handle);
        EXPECT_EQ(texture, GetAssetFromContainer<VulkanTexture>(context.m_BaseContext.m_AssetHandleContainer, handle));
        EXPECT_TRUE(destroyed.Empty());
    }

    VulkanStopAsyncProcessing(&context);
    ASSERT_EQ(2u, probe.m_Uploads);
    ASSERT_EQ(0u, probe.m_Unrelated);
    ASSERT_EQ((VulkanTexture*)0, GetAssetFromContainer<VulkanTexture>(context.m_BaseContext.m_AssetHandleContainer, handle));
    FlushResourcesToDestroy(&context, &destroyed);
    ReleaseHandle(context.m_LogicalDevice.m_Device);
    ResetSetTextureAsyncState(context.m_SetTextureAsyncState);
    dmMutex::Delete(context.m_BaseContext.m_AssetHandleContainerMutex);
    JobSystemUpdate(context.m_JobContext, 0);
    ASSERT_EQ(2u, probe.m_Uploads);
    ASSERT_EQ(1u, probe.m_Unrelated);
    JobSystemDestroy(context.m_JobContext);
    dmMutex::Delete(probe.m_Gate);
}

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

static VkResult VKAPI_CALL CreateTestGraphicsPipeline(VkDevice, VkPipelineCache, uint32_t, const VkGraphicsPipelineCreateInfo*,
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
    vkCreateGraphicsPipelines = CreateTestGraphicsPipeline;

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

// Without a presentation path, opening a graphics context must never allocate a Vulkan instance.
TEST_F(VulkanInitializationTest, NoSurfaceExtensions)
{
    g_HasSurfaceExtensions = false;
    EXPECT_EQ((dmGraphics::HContext)0, dmGraphics::VulkanNewContext(m_Params));
    EXPECT_EQ(0u, g_HandleCount);
}

// The probe must only try to create an instance when the backend supplies its presentation extensions.
TEST_F(VulkanInitializationTest, SupportProbeUsesSurfaceExtensions)
{
    g_HasSurfaceExtensions = false;
    EXPECT_FALSE(dmGraphics::VulkanIsSupported());
    EXPECT_EQ(0u, g_HandleCount);

    // The test driver has no devices, but its instance must use the backend's extension list.
    g_HasSurfaceExtensions = true;
#ifdef DM_VULKAN_VALIDATION
    g_ExpectPortabilityEnumeration = true;
#endif
    EXPECT_FALSE(dmGraphics::VulkanIsSupported());
    EXPECT_EQ(1u, g_DestroyedInstances);
}

template <VkResult CountResult, VkResult ListResult>
static VkResult VKAPI_CALL FailPhysicalDeviceEnumeration(VkInstance, uint32_t* count, VkPhysicalDevice* devices)
{
    if (!devices)
    {
        *count = 1;
        return CountResult;
    }

    EXPECT_EQ(VK_SUCCESS, CountResult);
    EXPECT_EQ(1u, *count);
    // The loader may wrap an unwritten handle and leave the count unchanged.
    devices[0] = (VkPhysicalDevice) (uintptr_t) 63;
    return ListResult;
}

static void VKAPI_CALL UnexpectedDeviceProperties(VkPhysicalDevice, VkPhysicalDeviceProperties*)
{
    EXPECT_TRUE(false);
}

static void VKAPI_CALL NoDeviceFeatures(VkPhysicalDevice, VkPhysicalDeviceFeatures*)
{
}

static void VKAPI_CALL NoQueueFamilies(VkPhysicalDevice, uint32_t* count, VkQueueFamilyProperties*)
{
    *count = 0;
}

static VkResult VKAPI_CALL NoDeviceExtensions(VkPhysicalDevice, const char*, uint32_t* count, VkExtensionProperties*)
{
    *count = 0;
    return VK_SUCCESS;
}

// Both vkEnumeratePhysicalDevices calls must return VK_SUCCESS before the support probe queries any device.
// On VK_INCOMPLETE, the loader can return an unchanged count and a non-null but invalid handle.
// Querying its properties can crash startup on Windows before Defold falls back to OpenGL (#14171).
TEST_F(VulkanInitializationTest, RejectFailedPhysicalDeviceEnumeration)
{
#ifdef DM_VULKAN_VALIDATION
    g_ExpectPortabilityEnumeration = true;
#endif
    // Keep an unexpected query observable without dereferencing a fake loader handle.
    vkGetPhysicalDeviceProperties = UnexpectedDeviceProperties;
    vkGetPhysicalDeviceFeatures = NoDeviceFeatures;
    vkGetPhysicalDeviceMemoryProperties = GetMemoryProperties;
    vkGetPhysicalDeviceQueueFamilyProperties = NoQueueFamilies;
    vkEnumerateDeviceExtensionProperties = NoDeviceExtensions;

    vkEnumeratePhysicalDevices = FailPhysicalDeviceEnumeration<VK_ERROR_INITIALIZATION_FAILED, VK_SUCCESS>;
    EXPECT_FALSE(dmGraphics::VulkanIsSupported());
    EXPECT_EQ(1u, g_DestroyedInstances);

    vkEnumeratePhysicalDevices = FailPhysicalDeviceEnumeration<VK_SUCCESS, VK_INCOMPLETE>;
    EXPECT_FALSE(dmGraphics::VulkanIsSupported());
    EXPECT_EQ(2u, g_DestroyedInstances);

    vkEnumeratePhysicalDevices = FailPhysicalDeviceEnumeration<VK_SUCCESS, VK_ERROR_OUT_OF_HOST_MEMORY>;
    EXPECT_FALSE(dmGraphics::VulkanIsSupported());
    EXPECT_EQ(3u, g_DestroyedInstances);
    EXPECT_EQ(0u, g_DestroyedDevices);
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

static uint32_t g_RotationSurfaceQueries;

static VkResult VKAPI_CALL GetLandscapeSurfaceCapabilities(VkPhysicalDevice, VkSurfaceKHR, VkSurfaceCapabilitiesKHR* capabilities)
{
    ++g_RotationSurfaceQueries;
    *capabilities = {};
    capabilities->currentExtent = { 320, 240 };
    capabilities->maxImageExtent = { 4096, 4096 };
    return VK_SUCCESS;
}

// Android can report portrait before Vulkan. Retry the stale landscape extent even when acquire and present succeed.
TEST_F(VulkanInitializationTest, AndroidRotationRetriesStaleSurfaceExtent)
{
    using namespace dmGraphics;
    VulkanContext context(m_Params, VK_NULL_HANDLE);
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR = GetLandscapeSurfaceCapabilities;
    vkGetPhysicalDeviceSurfaceFormatsKHR = GetSurfaceFormats;
    SwapChainCapabilities& cached = context.m_SwapChainCapabilities;
    GetLandscapeSurfaceCapabilities(VK_NULL_HANDLE, VK_NULL_HANDLE, &cached.m_SurfaceCapabilities);
    cached.m_SurfaceFormats.SetCapacity(1);
    VkSurfaceFormatKHR format = { VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
    cached.m_SurfaceFormats.Push(format);
    QueueFamily queues = {};
    SwapChain swapchain(VK_NULL_HANDLE, VK_SAMPLE_COUNT_1_BIT, cached, queues, 0, 0);
    swapchain.m_ImageExtent = cached.m_SurfaceCapabilities.currentExtent;
    context.m_SwapChain = &swapchain;
    context.m_LastCheckedWindowExtent = swapchain.m_ImageExtent;

    g_RotationSurfaceQueries = 0;
    for (uint32_t i = 0; i < 3; ++i)
    {
        // Model the same ANativeWindow dimensions on every frame, independent of the published swapchain size.
        dmPlatform::SetWindowSize(m_Params.m_Window, 240, 320);
        ASSERT_EQ(VK_SUCCESS, EnsureSwapChainReady(&context));
        ASSERT_EQ(i + 1, g_RotationSurfaceQueries);
        ASSERT_EQ(320u, dmPlatform::GetWindowWidth(m_Params.m_Window));
        ASSERT_EQ(240u, dmPlatform::GetWindowHeight(m_Params.m_Window));
    }

    // Matching orientation ends the retry even if the native window and buffer have different sizes.
    for (uint32_t i = 0; i < 2; ++i)
    {
        dmPlatform::SetWindowSize(m_Params.m_Window, 640, 480);
        ASSERT_EQ(VK_SUCCESS, EnsureSwapChainReady(&context));
        ASSERT_EQ(4u, g_RotationSurfaceQueries);
    }

    // A fixed backing can intentionally differ from the visible window in both size and orientation.
    context.m_FixedSwapChainExtent = swapchain.m_ImageExtent;
    context.m_SwapChainNeedsRecheck = 1;
    dmPlatform::SetWindowSize(m_Params.m_Window, 240, 320);
    ASSERT_EQ(VK_SUCCESS, EnsureSwapChainReady(&context));
    ASSERT_FALSE(context.m_SwapChainNeedsRecheck);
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

    // Clamping can also change the orientation without leaving a pending rotation.
    dmPlatform::SetWindowSize(m_Params.m_Window, 480, 640);
    ASSERT_EQ(VK_SUCCESS, EnsureSwapChainReady(&context));
    ASSERT_FALSE(context.m_SwapChainNeedsRecheck);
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

// Accepting a native close before graphics shutdown must still release each Vulkan resource exactly once.
TEST_F(VulkanInitializationTest, CloseAfterNativeWindow)
{
    g_FailureStage = NO_INITIALIZATION_FAILURE;
    dmGraphics::HContext context = dmGraphics::VulkanNewContext(m_Params);
    ASSERT_NE((dmGraphics::HContext)0, context);
    dmPlatform::CloseWindow(m_Params.m_Window);
#if defined(DM_PLATFORM_LINUX)
    // Even without present-wait support the swapchain must go before the display.
    dmGraphics::VulkanContext* vk = (dmGraphics::VulkanContext*)context;
    EXPECT_TRUE(vk->m_SwapChain->m_SwapChain == VK_NULL_HANDLE);
    EXPECT_EQ(1u, g_DestroyedSurfaces);
    EXPECT_EQ(0u, g_DestroyedDevices);
#endif
    dmGraphics::VulkanCloseWindow(context);
    dmGraphics::VulkanCloseWindow(context);
    EXPECT_EQ(1u, g_DestroyedDevices);
    EXPECT_EQ(1u, g_DestroyedSurfaces);
    EXPECT_EQ(1u, g_DestroyedInstances);
    dmGraphics::VulkanDeleteContext(context);
}

static void CountWindowClose(void* data)
{
    ++*(uint32_t*)data;
}

// Native close consumes the pending ID and the hook, even when the handle is reused before graphics cleanup.
TEST_F(VulkanInitializationTest, RetirePresentBeforeNativeClose)
{
    g_FailureStage = NO_INITIALIZATION_FAILURE;
    g_WaitForPresent = RecordWait;
    dmGraphics::HContext handle = dmGraphics::VulkanNewContext(m_Params);
    ASSERT_TRUE(handle);
    dmGraphics::VulkanContext* context = (dmGraphics::VulkanContext*)handle;
    ASSERT_EQ(VK_SUCCESS, context->m_SwapChain->Present(&context->m_LogicalDevice, VK_NULL_HANDLE));
    ASSERT_EQ(1U, g_PresentedId);
    dmPlatform::CloseWindow(m_Params.m_Window);
    EXPECT_EQ(1U, g_PresentWaitCount);
    EXPECT_EQ(0U, context->m_SwapChain->m_LastPresentId);
    EXPECT_TRUE(context->m_SwapChain->m_WaitForPresent == RecordWait);

    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Params.m_Window, params));
    uint32_t closes = 0;
    dmPlatform::SetWindowWillCloseCallback(m_Params.m_Window, { CountWindowClose, &closes });
    dmGraphics::VulkanCloseWindow(handle);
    dmGraphics::VulkanDeleteContext(handle);
    dmPlatform::CloseWindow(m_Params.m_Window);
    EXPECT_EQ(1U, closes);
    EXPECT_EQ(1U, g_PresentWaitCount);
}

static int VetoClose(void* data)
{
    ++*(uint32_t*)data;
    return 0;
}

// A veto leaves presentation active. Graphics-first teardown must wait only for the newer frame.
TEST_F(VulkanInitializationTest, RetirePresentAfterVeto)
{
    dmPlatform::CloseWindow(m_Params.m_Window);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    uint32_t requests = 0;
    params.m_CloseCallback = VetoClose;
    params.m_CloseCallbackUserData = &requests;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Params.m_Window, params));
    g_FailureStage = NO_INITIALIZATION_FAILURE;
    g_WaitForPresent = RecordWait;
    dmGraphics::HContext handle = dmGraphics::VulkanNewContext(m_Params);
    ASSERT_TRUE(handle);
    dmGraphics::VulkanContext* context = (dmGraphics::VulkanContext*)handle;
    ASSERT_EQ(VK_SUCCESS, context->m_SwapChain->Present(&context->m_LogicalDevice, VK_NULL_HANDLE));
    dmPlatform::RequestClose(m_Params.m_Window);
    EXPECT_EQ(1U, requests);
    EXPECT_EQ(0U, g_PresentWaitCount);
    ASSERT_EQ(VK_SUCCESS, context->m_SwapChain->Present(&context->m_LogicalDevice, VK_NULL_HANDLE));
    EXPECT_EQ(2U, g_PresentedId);
    dmGraphics::VulkanCloseWindow(handle);
    dmGraphics::VulkanDeleteContext(handle);
    EXPECT_EQ(1U, g_PresentWaitCount);
    dmPlatform::CloseWindow(m_Params.m_Window);
    EXPECT_EQ(1U, g_PresentWaitCount);
}

// Direct context deletion must retire the last present and detach the callback before the window closes.
TEST_F(VulkanInitializationTest, DeleteContextBeforeNativeClose)
{
    g_FailureStage = NO_INITIALIZATION_FAILURE;
    g_WaitForPresent = RecordWait;
    dmGraphics::HContext handle = dmGraphics::VulkanNewContext(m_Params);
    ASSERT_TRUE(handle);
    dmGraphics::VulkanContext* context = (dmGraphics::VulkanContext*)handle;
    ASSERT_EQ(VK_SUCCESS, context->m_SwapChain->Present(&context->m_LogicalDevice, VK_NULL_HANDLE));

    dmGraphics::VulkanDeleteContext(handle);
    EXPECT_EQ(1U, g_PresentWaitCount);
    EXPECT_EQ(1U, g_DestroyedDevices);
    EXPECT_EQ(1U, g_DestroyedSurfaces);
    EXPECT_EQ(1U, g_DestroyedInstances);
    dmPlatform::CloseWindow(m_Params.m_Window);
    EXPECT_EQ(1U, g_PresentWaitCount);
}

// A swapchain closed before the first frame has no presentation to wait for.
TEST_F(VulkanInitializationTest, NoPendingPresent)
{
    g_FailureStage = NO_INITIALIZATION_FAILURE;
    g_WaitForPresent = RecordWait;
    dmGraphics::HContext handle = dmGraphics::VulkanNewContext(m_Params);
    ASSERT_TRUE(handle);
    dmPlatform::CloseWindow(m_Params.m_Window);
    dmGraphics::VulkanCloseWindow(handle);
    dmGraphics::VulkanDeleteContext(handle);
    EXPECT_EQ(0U, g_PresentWaitCount);
}

// Without present-wait support the adapter submits no ID. Linux still needs the close hook for its swapchain.
TEST_F(VulkanInitializationTest, NoPresentWaitExtension)
{
    g_FailureStage = NO_INITIALIZATION_FAILURE;
#if !defined(DM_PLATFORM_LINUX)
    uint32_t closes = 0;
    dmPlatform::SetWindowWillCloseCallback(m_Params.m_Window, { CountWindowClose, &closes });
#endif
    dmGraphics::HContext handle = dmGraphics::VulkanNewContext(m_Params);
    ASSERT_TRUE(handle);
    dmGraphics::VulkanContext* context = (dmGraphics::VulkanContext*)handle;
    ASSERT_EQ(VK_SUCCESS, context->m_SwapChain->Present(&context->m_LogicalDevice, VK_NULL_HANDLE));
    EXPECT_EQ(0U, g_PresentedId);
    dmGraphics::VulkanCloseWindow(handle);
    dmGraphics::VulkanDeleteContext(handle);
    dmPlatform::CloseWindow(m_Params.m_Window);
#if !defined(DM_PLATFORM_LINUX)
    EXPECT_EQ(1U, closes);
#endif
    EXPECT_EQ(0U, g_PresentWaitCount);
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

// Teardown must wait for accepted and out-of-date presents before freeing their resources, and skip fences never submitted.
TEST_F(VulkanInitializationTest, RetirePresentationFences)
{
    g_FailureStage = 5;
    vkQueuePresentKHR = PresentWithFence;
    vkWaitForFences = WaitForPresentFence;
    const VkResult results[] = { VK_SUCCESS, VK_ERROR_OUT_OF_DATE_KHR, VK_ERROR_OUT_OF_HOST_MEMORY };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(results); ++i)
    {
        g_PresentResult = results[i];
        g_PresentFenceWaits = 0;
        // Each failed startup constructs and tears down a swapchain with one presentation.
        ASSERT_EQ((dmGraphics::HContext)0, dmGraphics::VulkanNewContext(m_Params));
        EXPECT_EQ(results[i] == VK_ERROR_OUT_OF_HOST_MEMORY ? 0u : 1u, g_PresentFenceWaits);
        // All mock handles must be released before their small backing table is reused.
        for (uint32_t j = 1; j <= g_HandleCount; ++j)
        {
            ASSERT_FALSE(g_LiveHandles[j]);
        }

        g_HandleCount = 0;
    }
}

static void VKAPI_CALL GetStagingRequirements(VkDevice, VkBuffer, VkMemoryRequirements* requirements)
{
    requirements->size = 256 * 1024;
    requirements->alignment = 1;
    requirements->memoryTypeBits = 1;
}

static void VKAPI_CALL GetStagingMemoryProperties(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties* properties)
{
    properties->memoryTypeCount = 1;
    properties->memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
}

static VkResult VKAPI_CALL BindStagingMemory(VkDevice, VkBuffer, VkDeviceMemory, VkDeviceSize)
{
    return VK_SUCCESS;
}

static VkResult VKAPI_CALL MapStagingMemory(VkDevice, VkDeviceMemory, VkDeviceSize, VkDeviceSize, VkMemoryMapFlags, void** data)
{
    static uint8_t staging[256 * 1024];
    *data = staging;
    return VK_SUCCESS;
}

static void VKAPI_CALL UnmapStagingMemory(VkDevice, VkDeviceMemory)
{
}

static void SetUpBufferAllocationMocks()
{
    vkDestroyBuffer = DestroyDeviceResource<VkBuffer>;
    vkGetBufferMemoryRequirements = GetStagingRequirements;
    vkGetPhysicalDeviceMemoryProperties = GetStagingMemoryProperties;
    vkAllocateMemory = CreateDeviceResource<VkMemoryAllocateInfo, VkDeviceMemory>;
    vkBindBufferMemory = BindStagingMemory;
    vkMapMemory = MapStagingMemory;
    vkUnmapMemory = UnmapStagingMemory;
}

// Failed Vulkan calls write invalid handles. Retrying the same staging block must never destroy those outputs.
TEST_F(VulkanInitializationTest, FailedStagingAllocationCanRetry)
{
    using namespace dmGraphics;
    VulkanContext context(m_Params, VK_NULL_HANDLE);
    context.m_LogicalDevice.m_Device = NewHandle<VkDevice>();
    context.m_BaseContext.m_VerifyGraphicsCalls = 0;
    g_VulkanContext = &context;
    SetUpBufferAllocationMocks();
    BufferUploadPool* pool = &context.m_PendingBufferUploadPool;
    uint32_t offset;

    vkCreateBuffer = FailCreateDeviceResource<VkBufferCreateInfo, VkBuffer>;
    EXPECT_EQ((DeviceBufferAllocation*) 0, AllocateBufferUpload(&context, pool, 16, &offset));
    vkCreateBuffer = CreateDeviceResource<VkBufferCreateInfo, VkBuffer>;
    vkAllocateMemory = FailCreateDeviceResource<VkMemoryAllocateInfo, VkDeviceMemory>;
    EXPECT_EQ((DeviceBufferAllocation*) 0, AllocateBufferUpload(&context, pool, 16, &offset));
    vkAllocateMemory = CreateDeviceResource<VkMemoryAllocateInfo, VkDeviceMemory>;
    EXPECT_NE((DeviceBufferAllocation*) 0, AllocateBufferUpload(&context, pool, 16, &offset));
    EXPECT_EQ(0u, offset);
    EXPECT_EQ(1u, pool->m_Blocks.Size());

    DestroyBufferUploadPool(context.m_LogicalDevice.m_Device, pool);
    ReleaseHandle(context.m_LogicalDevice.m_Device);
    g_VulkanContext = 0;
}

static uint32_t g_UploadFenceQueries;
static VkQueue g_UploadQueue;
static VkFence g_UploadFence;
static VkResult g_UploadQueueWaitResult;

static VkResult VKAPI_CALL EndUploadCommandBuffer(VkCommandBuffer)
{
    return VK_SUCCESS;
}

static VkResult VKAPI_CALL SubmitUpload(VkQueue queue, uint32_t, const VkSubmitInfo*, VkFence fence)
{
    g_UploadQueue = queue;
    g_UploadFence = fence;
    return VK_SUCCESS;
}

static VkResult VKAPI_CALL FailUploadFenceWait(VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t)
{
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

static VkResult VKAPI_CALL FailFirstUploadFenceQuery(VkDevice, VkFence)
{
    // Let a regression that polls repeatedly finish and fail the query-count assertion.
    return ++g_UploadFenceQueries == 1 ? VK_ERROR_OUT_OF_HOST_MEMORY : VK_SUCCESS;
}

static VkResult VKAPI_CALL WaitForUploadQueue(VkQueue queue)
{
    EXPECT_EQ(g_UploadQueue, queue);
    EXPECT_TRUE(g_LiveHandles[(uintptr_t)g_UploadFence]);
    if (g_UploadQueueWaitResult == VK_SUCCESS)
    {
        g_UploadFence = VK_NULL_HANDLE;
    }

    return g_UploadQueueWaitResult;
}

static VkResult VKAPI_CALL LoseDeviceDuringUpload(VkDevice)
{
    EXPECT_TRUE(g_LiveHandles[(uintptr_t)g_UploadFence]);
    g_UploadFence = VK_NULL_HANDLE;
    return VK_ERROR_DEVICE_LOST;
}

static void VKAPI_CALL FreeUploadCommands(VkDevice, VkCommandPool, uint32_t count, const VkCommandBuffer* commands)
{
    ASSERT_EQ(VK_NULL_HANDLE, g_UploadFence);
    ASSERT_EQ(1u, count);
    ReleaseHandle(commands[0]);
}

// After fence errors, submitted commands must survive until the queue finishes or the device reports loss.
TEST_F(VulkanInitializationTest, UploadFenceErrorsPreserveSubmittedCommands)
{
    dmGraphics::LogicalDevice device = {};
    device.m_Device = NewHandle<VkDevice>();
    device.m_CommandPool = NewHandle<VkCommandPool>();
    device.m_GraphicsQueue = NewHandle<VkQueue>();
    device.m_QueueMutex = dmMutex::New();
    vkEndCommandBuffer = EndUploadCommandBuffer;
    vkCreateFence = CreateDeviceResource<VkFenceCreateInfo, VkFence>;
    vkQueueSubmit = SubmitUpload;
    vkWaitForFences = FailUploadFenceWait;
    vkGetFenceStatus = FailFirstUploadFenceQuery;
    vkQueueWaitIdle = WaitForUploadQueue;
    vkFreeCommandBuffers = FreeUploadCommands;
    g_UploadQueueWaitResult = VK_SUCCESS;
    g_UploadFenceQueries = 0;
    EXPECT_EQ(VK_SUCCESS, dmGraphics::EndSingleTimeCommands(&device, device.m_CommandPool, NewHandle<VkCommandBuffer>()));
    EXPECT_EQ(1u, g_UploadFenceQueries);

    vkDeviceWaitIdle = LoseDeviceDuringUpload;
    g_UploadQueueWaitResult = VK_ERROR_OUT_OF_HOST_MEMORY;
    g_UploadFenceQueries = 0;
    EXPECT_EQ(VK_ERROR_DEVICE_LOST, dmGraphics::EndSingleTimeCommands(&device, device.m_CommandPool, NewHandle<VkCommandBuffer>()));
    EXPECT_EQ(1u, g_UploadFenceQueries);
    ReleaseHandle(device.m_GraphicsQueue);
    dmGraphics::DestroyLogicalDevice(&device);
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

// Shader-readable multisampled depth/stencil targets must fail before any attachment allocation.
TEST_F(VulkanInitializationTest, RejectShaderReadableMultisampledDepthStencil)
{
    using namespace dmGraphics;
    VulkanContext context(m_Params, VK_NULL_HANDLE);
    VkPhysicalDeviceLimits& limits = context.m_PhysicalDevice.m_Properties.limits;
    limits.framebufferColorSampleCounts = limits.framebufferDepthSampleCounts = limits.framebufferStencilSampleCounts = VK_SAMPLE_COUNT_4_BIT;
    const uint32_t flags = BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT;
    RenderTargetCreationParams params;
    params.m_SampleCount = 4;
    params.m_DepthTexture = true;
    EXPECT_EQ((HRenderTarget) 0, VulkanNewRenderTarget((HContext) &context, flags, params));
    params.m_DepthTexture = false;
    params.m_StencilTexture = true;
    EXPECT_EQ((HRenderTarget) 0, VulkanNewRenderTarget((HContext) &context, flags, params));
    params.m_StencilTexture = false;
    params.m_StencilBufferCreationParams.m_UsageHintBits = TEXTURE_USAGE_FLAG_INPUT;
    EXPECT_EQ((HRenderTarget) 0, VulkanNewRenderTarget((HContext) &context, flags, params));
}

// Reading both packed aspects needs two descriptor views, including when one read is an input attachment.
TEST_F(VulkanInitializationTest, RejectSimultaneousDepthAndStencilReads)
{
    using namespace dmGraphics;
    VulkanContext context(m_Params, VK_NULL_HANDLE);
    const uint32_t flags = BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT;
    RenderTargetCreationParams params;
    params.m_DepthTexture = true;
    params.m_StencilTexture = true;
    EXPECT_EQ((HRenderTarget) 0, VulkanNewRenderTarget((HContext) &context, flags, params));
    params.m_StencilTexture = false;
    params.m_StencilBufferCreationParams.m_UsageHintBits = TEXTURE_USAGE_FLAG_INPUT;
    EXPECT_EQ((HRenderTarget) 0, VulkanNewRenderTarget((HContext) &context, flags, params));
}

static VkFormat g_SampledPackedFormat;

static void VKAPI_CALL GetDepthFormatProperties(VkPhysicalDevice, VkFormat format, VkFormatProperties* properties)
{
    *properties = {};
    properties->optimalTilingFeatures = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (format == VK_FORMAT_D32_SFLOAT || format == VK_FORMAT_S8_UINT || format == g_SampledPackedFormat)
    {
        properties->optimalTilingFeatures |= VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    }
}

// A sampled target must retain every requested aspect even when only a lower-priority packed format supports sampling.
TEST(VulkanFormatTest, SampledDepthStencilFallback)
{
    using namespace dmGraphics;
    PFN_vkGetPhysicalDeviceFormatProperties previous = vkGetPhysicalDeviceFormatProperties;
    vkGetPhysicalDeviceFormatProperties = GetDepthFormatProperties;
    const uint32_t both = BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT;
    VkFormat format;
    VkImageTiling tiling;
    g_SampledPackedFormat = VK_FORMAT_D24_UNORM_S8_UINT;
    GetDepthStencilAttachmentFormat(VK_NULL_HANDLE, both, true, &format, &tiling);
    EXPECT_EQ(VK_FORMAT_D24_UNORM_S8_UINT, format);
    EXPECT_EQ(VK_IMAGE_TILING_OPTIMAL, tiling);

    g_SampledPackedFormat = VK_FORMAT_UNDEFINED;
    GetDepthStencilAttachmentFormat(VK_NULL_HANDLE, both, true, &format, &tiling);
    EXPECT_EQ(VK_FORMAT_UNDEFINED, format);
    GetDepthStencilAttachmentFormat(VK_NULL_HANDLE, both, false, &format, &tiling);
    EXPECT_EQ(VK_FORMAT_D32_SFLOAT_S8_UINT, format);
    GetDepthStencilAttachmentFormat(VK_NULL_HANDLE, BUFFER_TYPE_DEPTH_BIT, true, &format, &tiling);
    EXPECT_EQ(VK_FORMAT_D32_SFLOAT, format);
    GetDepthStencilAttachmentFormat(VK_NULL_HANDLE, BUFFER_TYPE_STENCIL_BIT, true, &format, &tiling);
    EXPECT_EQ(VK_FORMAT_S8_UINT, format);
    vkGetPhysicalDeviceFormatProperties = previous;
}

static VkPipelineStageFlags g_DepthReadStages;
static VkPipelineStageFlags g_BeforeDepthPassStages;
static VkPipelineStageFlags g_AfterDepthPassStages;

static void VKAPI_CALL CaptureDepthReadBarrier(VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags dst_stages,
                                               VkDependencyFlags, uint32_t, const VkMemoryBarrier*,
                                               uint32_t, const VkBufferMemoryBarrier*, uint32_t, const VkImageMemoryBarrier*)
{
    g_DepthReadStages = dst_stages;
}

static VkResult VKAPI_CALL CaptureDepthDependencies(VkDevice, const VkRenderPassCreateInfo* info, const VkAllocationCallbacks*, VkRenderPass* pass)
{
    for (uint32_t i = 0; i < info->dependencyCount; ++i)
    {
        const VkSubpassDependency& dep = info->pDependencies[i];
        if (dep.srcSubpass == VK_SUBPASS_EXTERNAL && (dep.srcAccessMask & VK_ACCESS_SHADER_READ_BIT))
        {
            g_BeforeDepthPassStages = dep.srcStageMask;
        }
        if (dep.dstSubpass == VK_SUBPASS_EXTERNAL && (dep.dstAccessMask & VK_ACCESS_SHADER_READ_BIT))
        {
            g_AfterDepthPassStages = dep.dstStageMask;
        }
    }
    *pass = NewHandle<VkRenderPass>();
    return VK_SUCCESS;
}

// Depth image transitions and both ends of a depth pass must cover shader reads on the selected graphics queue.
TEST_F(VulkanInitializationTest, SampledDepthQueueStages)
{
    using namespace dmGraphics;
    PFN_vkCmdPipelineBarrier previous_barrier = vkCmdPipelineBarrier;
    PFN_vkCreateRenderPass previous_render_pass = vkCreateRenderPass;
    vkCmdPipelineBarrier = CaptureDepthReadBarrier;
    vkCreateRenderPass = CaptureDepthDependencies;

    const VkQueueFlags queues[] = { VK_QUEUE_GRAPHICS_BIT, VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT };
    const VkPipelineStageFlags graphics_stages = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    const VkPipelineStageFlags all_shader_stages = graphics_stages | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    LogicalDevice device = {};
    device.m_Device = NewHandle<VkDevice>();
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(queues); ++i)
    {
        g_DepthReadStages = g_BeforeDepthPassStages = g_AfterDepthPassStages = 0;
        device.m_GraphicsQueueFlags = queues[i];
        VulkanTexture depth;
        InitializeVulkanTexture(&depth);
        depth.m_ImageLayout[0] = VK_IMAGE_LAYOUT_UNDEFINED;
        TransitionImageLayoutWithCmdBuffer(&device, VK_NULL_HANDLE, &depth, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, 1);

        RenderPassAttachment attachment = {};
        attachment.m_Format = VK_FORMAT_D32_SFLOAT;
        attachment.m_ImageLayout = attachment.m_ImageLayoutInitial = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        attachment.m_LoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        attachment.m_StoreOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderPass pass = VK_NULL_HANDLE;
        EXPECT_EQ(VK_SUCCESS, CreateRenderPass(&device, VK_SAMPLE_COUNT_1_BIT, 0, 0, &attachment, 0, &pass));

        const VkPipelineStageFlags expected = (queues[i] & VK_QUEUE_COMPUTE_BIT) ? all_shader_stages : graphics_stages;
        EXPECT_EQ(expected, g_DepthReadStages & all_shader_stages);
        EXPECT_EQ(expected, g_BeforeDepthPassStages & all_shader_stages);
        EXPECT_EQ(expected, g_AfterDepthPassStages & all_shader_stages);
        vkDestroyRenderPass(device.m_Device, pass, 0);
    }
    ReleaseHandle(device.m_Device);
    vkCmdPipelineBarrier = previous_barrier;
    vkCreateRenderPass = previous_render_pass;
}

// Verifies the offscreen pass variants preserve depth/stencil on rebind even
// if the driver happens to leave DONT_CARE attachments intact.
TEST_F(VulkanInitializationTest, OffscreenDepthStencilLoadOps)
{
    using namespace dmGraphics;
    g_CapturedRenderPassCount = 0;
    vkCreateRenderPass = CaptureRenderPass;
    vkCreateFramebuffer = CreateDeviceResource<VkFramebufferCreateInfo, VkFramebuffer>;
    VulkanContext context(m_Params, VK_NULL_HANDLE);
    context.m_LogicalDevice.m_Device = NewHandle<VkDevice>();
    VulkanTexture color;
    InitializeVulkanTexture(&color);
    color.m_Format = VK_FORMAT_R8G8B8A8_UNORM;
    color.m_Handle.m_Image = NewHandle<VkImage>();
    color.m_Handle.m_ImageView = NewHandle<VkImageView>();
    VulkanTexture depth;
    InitializeVulkanTexture(&depth);
    depth.m_Format = VK_FORMAT_D32_SFLOAT_S8_UINT;
    depth.m_UsageFlags = VK_IMAGE_USAGE_SAMPLED_BIT;
    depth.m_Handle.m_ImageView = NewHandle<VkImageView>();

    HTexture colors[] = { StoreAssetInContainer(context.m_BaseContext.m_AssetHandleContainer, &color, ASSET_TYPE_TEXTURE) };
    HTexture depth_handle = StoreAssetInContainer(context.m_BaseContext.m_AssetHandleContainer, &depth, ASSET_TYPE_TEXTURE);
    BufferType buffer_types[] = { BUFFER_TYPE_COLOR0_BIT };
    VulkanRenderTarget target(1);
    target.m_Base.m_ColorTextureParams[0].m_Width = target.m_Base.m_ColorTextureParams[0].m_Height = 32;
    target.m_ColorBufferLoadOps[0] = ATTACHMENT_OP_LOAD;
    ASSERT_EQ(VK_SUCCESS, dmGraphics::CreateRenderTarget(&context, colors, 0, buffer_types, 1, depth_handle,
                                                         VK_SAMPLE_COUNT_1_BIT, 32, 32, &target));
    ASSERT_EQ(DM_ARRAY_SIZE(g_DepthStencilAttachments), g_CapturedRenderPassCount);

    const VkAttachmentLoadOp expected[] = { VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_LOAD_OP_LOAD };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(expected); ++i)
    {
        const VkAttachmentDescription& attachment = g_DepthStencilAttachments[i];
        EXPECT_EQ(expected[i], attachment.loadOp);
        EXPECT_EQ(expected[i], attachment.stencilLoadOp);
        EXPECT_EQ(VK_ATTACHMENT_STORE_OP_STORE, attachment.storeOp);
        EXPECT_EQ(VK_ATTACHMENT_STORE_OP_STORE, attachment.stencilStoreOp);
        EXPECT_EQ(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, attachment.initialLayout);
        EXPECT_EQ(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, attachment.finalLayout);
    }

    DestroyRenderTarget(context.m_LogicalDevice.m_Device, &target.m_Handle);
    DestroyTexture(context.m_LogicalDevice.m_Device, &color.m_Handle);
    DestroyTexture(context.m_LogicalDevice.m_Device, &depth.m_Handle);
    ReleaseHandle(context.m_LogicalDevice.m_Device);
}

static VkRenderPass g_BegunDepthPass;
static VkClearDepthStencilValue g_DepthClearValue;
static VkImageAspectFlags g_ExplicitClearAspects;

static void VKAPI_CALL BeginDepthPass(VkCommandBuffer, const VkRenderPassBeginInfo* info, VkSubpassContents)
{
    ASSERT_EQ(1u, info->clearValueCount);
    g_BegunDepthPass = info->renderPass;
    g_DepthClearValue = info->pClearValues[0].depthStencil;
}

static void VKAPI_CALL EndTestPass(VkCommandBuffer)
{
}

static void VKAPI_CALL ClearDepthAttachments(VkCommandBuffer, uint32_t count, const VkClearAttachment* attachments, uint32_t, const VkClearRect*)
{
    ASSERT_EQ(1u, count);
    g_ExplicitClearAspects = attachments[0].aspectMask;
}

// A target without colors uses CLEAR for a full clear and LOAD to preserve the other aspect on a partial clear.
TEST_F(VulkanInitializationTest, ClearWithoutColorAttachments)
{
    using namespace dmGraphics;
    g_CapturedRenderPassCount = 0;
    g_BegunDepthPass = VK_NULL_HANDLE;
    g_ExplicitClearAspects = 0;
    vkCreateRenderPass = CaptureRenderPass;
    vkCreateFramebuffer = CreateDeviceResource<VkFramebufferCreateInfo, VkFramebuffer>;
    vkCmdBeginRenderPass = BeginDepthPass;
    vkCmdEndRenderPass = EndTestPass;
    vkCmdClearAttachments = ClearDepthAttachments;

    VulkanContext context(m_Params, VK_NULL_HANDLE);
    context.m_FrameBegun = 1;
    context.m_BaseContext.m_AssetHandleContainerMutex = dmMutex::New();
    context.m_LogicalDevice.m_Device = NewHandle<VkDevice>();
    VulkanTexture depth;
    InitializeVulkanTexture(&depth);
    depth.m_Format = VK_FORMAT_D24_UNORM_S8_UINT;
    depth.m_UsageFlags = VK_IMAGE_USAGE_SAMPLED_BIT;
    depth.m_Handle.m_ImageView = NewHandle<VkImageView>();
    HTexture depth_handle = StoreAssetInContainer(context.m_BaseContext.m_AssetHandleContainer, &depth, ASSET_TYPE_TEXTURE);
    VulkanRenderTarget target(1);
    target.m_Base.m_DepthStencilTextureParams.m_Width = target.m_Base.m_DepthStencilTextureParams.m_Height = 32;
    context.m_CurrentRenderTarget = StoreAssetInContainer(context.m_BaseContext.m_AssetHandleContainer, &target, ASSET_TYPE_RENDER_TARGET);
    ASSERT_EQ(VK_SUCCESS, CreateRenderTarget(&context, 0, 0, 0, 0, depth_handle, VK_SAMPLE_COUNT_1_BIT, 32, 32, &target));
    ASSERT_EQ(3u, g_CapturedRenderPassCount);
    EXPECT_EQ(VK_ATTACHMENT_LOAD_OP_LOAD, g_DepthStencilAttachments[0].loadOp);
    EXPECT_EQ(VK_ATTACHMENT_LOAD_OP_CLEAR, g_DepthStencilAttachments[1].loadOp);
    EXPECT_EQ(VK_ATTACHMENT_LOAD_OP_CLEAR, g_DepthStencilAttachments[1].stencilLoadOp);

    VulkanClear((HContext) &context, BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT, 0, 0, 0, 0, 0.25f, 7);
    EXPECT_EQ(target.m_Handle.m_RenderPassClearColorDepth, g_BegunDepthPass);
    EXPECT_EQ(0.25f, g_DepthClearValue.depth);
    EXPECT_EQ(7u, g_DepthClearValue.stencil);
    EXPECT_EQ(0u, g_ExplicitClearAspects);
    EndRenderPass(&context);

    VulkanClear((HContext) &context, BUFFER_TYPE_DEPTH_BIT, 0, 0, 0, 0, 0.75f, 0);
    EXPECT_EQ(target.m_Handle.m_RenderPass, g_BegunDepthPass);
    EXPECT_EQ((VkImageAspectFlags) VK_IMAGE_ASPECT_DEPTH_BIT, g_ExplicitClearAspects);
    EndRenderPass(&context);

    DestroyRenderTarget(context.m_LogicalDevice.m_Device, &target.m_Handle);
    DestroyTexture(context.m_LogicalDevice.m_Device, &depth.m_Handle);
    ReleaseHandle(context.m_LogicalDevice.m_Device);
    dmMutex::Delete(context.m_BaseContext.m_AssetHandleContainerMutex);
}

static uint32_t g_ComputeClearCommandCount;

static void VKAPI_CALL BeginComputeClear(VkCommandBuffer, const VkRenderPassBeginInfo* info, VkSubpassContents)
{
    EXPECT_EQ(0u, g_ComputeClearCommandCount++);
    ASSERT_EQ(2u, info->clearValueCount);
    EXPECT_EQ(0.25f, info->pClearValues[1].depthStencil.depth);
}

static void VKAPI_CALL EndComputeClear(VkCommandBuffer)
{
    EXPECT_EQ(1u, g_ComputeClearCommandCount++);
}

static VkResult VKAPI_CALL CreateTestComputePipeline(VkDevice, VkPipelineCache, uint32_t, const VkComputePipelineCreateInfo*,
                                                 const VkAllocationCallbacks*, VkPipeline* pipeline)
{
    *pipeline = NewHandle<VkPipeline>();
    return VK_SUCCESS;
}

static void VKAPI_CALL BindTestPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline)
{
}

static void VKAPI_CALL DispatchAfterClear(VkCommandBuffer, uint32_t, uint32_t, uint32_t)
{
    EXPECT_EQ(2u, g_ComputeClearCommandCount++);
}

// A compute dispatch must follow a deferred color/depth clear and leave the target ready to resume with LOAD.
TEST_F(VulkanInitializationTest, DispatchAfterColorDepthClear)
{
    using namespace dmGraphics;
    g_ComputeClearCommandCount = 0;
    vkCmdBeginRenderPass = BeginComputeClear;
    vkCmdEndRenderPass = EndComputeClear;
    vkCreateComputePipelines = CreateTestComputePipeline;
    vkDestroyPipeline = DestroyDeviceResource<VkPipeline>;
    vkCmdBindPipeline = BindTestPipeline;
    vkCmdDispatch = DispatchAfterClear;

    VulkanContext context(m_Params, VK_NULL_HANDLE);
    context.m_FrameBegun = 1;
    context.m_BaseContext.m_AssetHandleContainerMutex = dmMutex::New();
    context.m_LogicalDevice.m_Device = NewHandle<VkDevice>();
    VulkanTexture depth;
    InitializeVulkanTexture(&depth);
    depth.m_Format = VK_FORMAT_D32_SFLOAT;
    VulkanRenderTarget target(1);
    target.m_Base.m_ColorAttachmentCount = 1;
    target.m_TextureDepthStencil = StoreAssetInContainer(context.m_BaseContext.m_AssetHandleContainer, &depth, ASSET_TYPE_TEXTURE);
    target.m_Handle.m_RenderPassClearColorDepth = NewHandle<VkRenderPass>();
    context.m_CurrentRenderTarget = StoreAssetInContainer(context.m_BaseContext.m_AssetHandleContainer, &target, ASSET_TYPE_RENDER_TARGET);

    ShaderModule compute = {};
    VulkanProgram program;
    program.m_ComputeModule = &compute;
    context.m_CurrentProgram = &program;
    uint32_t dynamic_offset = 0;
    context.m_DynamicOffsetBuffer = &dynamic_offset;

    VulkanClear((HContext) &context, BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT, 0, 0, 0, 0, 0.25f, 0);
    g_VulkanContext = &context;
    VulkanDispatchCompute((HContext) &context, 1, 1, 1);
    g_VulkanContext = 0;
    EXPECT_EQ(3u, g_ComputeClearCommandCount);
    EXPECT_TRUE(target.m_ResumePass);
    EXPECT_FALSE(target.m_Base.m_IsBound);

    context.m_PipelineCache.Iterate(DestroyPipelineCacheCb, &context);
    ReleaseHandle(context.m_LogicalDevice.m_Device);
    ReleaseHandle(target.m_Handle.m_RenderPassClearColorDepth);
    dmMutex::Delete(context.m_BaseContext.m_AssetHandleContainerMutex);
}

static VkResult VKAPI_CALL FailStagingBufferCreation(VkDevice device, const VkBufferCreateInfo* info,
                                                     const VkAllocationCallbacks* allocator, VkBuffer* buffer)
{
    if (info->usage == VK_BUFFER_USAGE_TRANSFER_SRC_BIT)
    {
        ++g_ResourceCreationAttempts;
        return FailCreateDeviceResource(device, info, allocator, buffer);
    }

    return CreateDeviceResource(device, info, allocator, buffer);
}

static void VKAPI_CALL CopyGeometry(VkCommandBuffer, VkBuffer source, VkBuffer destination, uint32_t, const VkBufferCopy*)
{
    EXPECT_NE(VK_NULL_HANDLE, source);
    EXPECT_NE(VK_NULL_HANDLE, destination);
}

static void VKAPI_CALL GeometryBarrier(VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags,
                                       VkDependencyFlags, uint32_t, const VkMemoryBarrier*,
                                       uint32_t count, const VkBufferMemoryBarrier* barriers, uint32_t, const VkImageMemoryBarrier*)
{
    for (uint32_t i = 0; i < count; ++i)
    {
        EXPECT_NE(VK_NULL_HANDLE, barriers[i].buffer);
    }
}

static void VKAPI_CALL BeginTestPass(VkCommandBuffer, const VkRenderPassBeginInfo*, VkSubpassContents)
{
}

static void VKAPI_CALL BindTestVertices(VkCommandBuffer, uint32_t, uint32_t count, const VkBuffer* buffers, const VkDeviceSize*)
{
    ASSERT_EQ(1u, count);
    EXPECT_NE(VK_NULL_HANDLE, buffers[0]);
}

static void VKAPI_CALL BindTestIndices(VkCommandBuffer, VkBuffer buffer, VkDeviceSize, VkIndexType)
{
    EXPECT_NE(VK_NULL_HANDLE, buffer);
}

static uint32_t g_DrawCount;

static void VKAPI_CALL CountDraw(VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t)
{
    ++g_DrawCount;
}

static void VKAPI_CALL CountIndexedDraw(VkCommandBuffer, uint32_t, uint32_t, uint32_t, int32_t, uint32_t)
{
    ++g_DrawCount;
}

// A failed first upload or resize must skip invalid draws and preserve valid ranges and retries.
TEST_F(VulkanInitializationTest, DrawAfterFailedBufferUpload)
{
    using namespace dmGraphics;
    VulkanContext context(m_Params, VK_NULL_HANDLE);
    HContext handle = (HContext) &context;
    g_VulkanContext = &context;
    context.m_LogicalDevice.m_Device = NewHandle<VkDevice>();
    context.m_BaseContext.m_VerifyGraphicsCalls = 0;
    context.m_BaseContext.m_AssetHandleContainerMutex = dmMutex::New();
    ResourcesToDestroyList resources;
    context.m_MainResourcesToDestroy[0] = &resources;
    VulkanRenderTarget target(1);
    target.m_Base.m_SampleCount = 1;
    context.m_CurrentRenderTarget = StoreAssetInContainer(context.m_BaseContext.m_AssetHandleContainer, &target, ASSET_TYPE_RENDER_TARGET);
    VulkanProgram program;
    context.m_CurrentProgram = &program;
    context.m_PipelineState = GetDefaultPipelineState();
    uint32_t dynamic_offset = 0;
    context.m_DynamicOffsetBuffer = &dynamic_offset;
    context.m_FrameBegun = 1;
    SetUpBufferAllocationMocks();
    vkCreateBuffer = FailStagingBufferCreation;
    vkCmdCopyBuffer = CopyGeometry;
    vkCmdPipelineBarrier = GeometryBarrier;
    vkCmdBeginRenderPass = BeginTestPass;
    vkCmdEndRenderPass = EndTestPass;
    vkCreateGraphicsPipelines = CreateTestGraphicsPipeline;
    vkDestroyPipeline = DestroyDeviceResource<VkPipeline>;
    vkCmdBindPipeline = BindTestPipeline;
    vkCmdBindVertexBuffers = BindTestVertices;
    vkCmdBindIndexBuffer = BindTestIndices;
    vkCmdDraw = CountDraw;
    vkCmdDrawIndexed = CountIndexedDraw;
    g_DrawCount = 0;

    HVertexBuffer vertices = VulkanNewVertexBuffer(handle, 0, 0, BUFFER_USAGE_STATIC_DRAW);
    HIndexBuffer indices = VulkanNewIndexBuffer(handle, 0, 0, BUFFER_USAGE_STATIC_DRAW);
    VertexDeclaration::Stream stream = {};
    stream.m_Size = 1;
    stream.m_Type = TYPE_FLOAT;
    VertexDeclaration decl = {};
    decl.m_StreamCount = 1;
    decl.m_Streams = &stream;
    context.m_CurrentVertexDeclaration[0] = &decl;
    VulkanEnableVertexBuffer(handle, vertices, 0);
    VulkanSetVertexBufferData(vertices, 12, 0, BUFFER_USAGE_STATIC_DRAW);
    VulkanSetIndexBufferData(indices, 6, 0, BUFFER_USAGE_STATIC_DRAW);
    EXPECT_EQ(2u, g_ResourceCreationAttempts);
    VulkanDraw(handle, PRIMITIVE_TRIANGLES, 0, 3, 1);
    VulkanDrawElements(handle, PRIMITIVE_TRIANGLES, 0, 3, TYPE_UNSIGNED_SHORT, indices, 1);
    EXPECT_EQ(0u, g_DrawCount);
    EXPECT_FALSE(context.m_RenderTargetBound);

    // Retrying only the vertex upload makes a regular draw valid while the index buffer is still empty.
    vkCreateBuffer = CreateDeviceResource<VkBufferCreateInfo, VkBuffer>;
    VulkanSetVertexBufferData(vertices, 12, 0, BUFFER_USAGE_STATIC_DRAW);
    VulkanDrawElements(handle, PRIMITIVE_TRIANGLES, 0, 3, TYPE_UNSIGNED_SHORT, indices, 1);
    EXPECT_EQ(0u, g_DrawCount);
    EXPECT_FALSE(context.m_RenderTargetBound);
    VulkanDraw(handle, PRIMITIVE_TRIANGLES, 0, 3, 1);
    EXPECT_EQ(1u, g_DrawCount);
    VulkanSetIndexBufferData(indices, 6, 0, BUFFER_USAGE_STATIC_DRAW);
    VulkanDrawElements(handle, PRIMITIVE_TRIANGLES, 0, 3, TYPE_UNSIGNED_SHORT, indices, 1);
    EXPECT_EQ(2u, g_DrawCount);

    // Exhaust the current staging block so growing the index buffer needs a new one.
    BufferUploadBlock& block = context.m_BufferUploadPools[0].m_Blocks.Back();
    block.m_Cursor = block.m_Allocation.m_Capacity;
    vkCreateBuffer = FailStagingBufferCreation;
    VulkanSetIndexBufferData(indices, 12, 0, BUFFER_USAGE_STATIC_DRAW);
    EXPECT_EQ(3u, g_ResourceCreationAttempts);
    EXPECT_EQ(6u, GetIndexBufferSize(indices));

    // Reject offsets at and beyond the old end, as well as indices too wide for the old range.
    VulkanDrawElements(handle, PRIMITIVE_TRIANGLES, 6, 3, TYPE_UNSIGNED_SHORT, indices, 1);
    VulkanDrawElements(handle, PRIMITIVE_TRIANGLES, 8, 3, TYPE_UNSIGNED_SHORT, indices, 1);
    VulkanDrawElements(handle, PRIMITIVE_TRIANGLES, 0, 3, TYPE_UNSIGNED_INT, indices, 1);
    EXPECT_EQ(2u, g_DrawCount);
    VulkanDrawElements(handle, PRIMITIVE_TRIANGLES, 0, 3, TYPE_UNSIGNED_SHORT, indices, 1);
    EXPECT_EQ(3u, g_DrawCount);

    vkCreateBuffer = CreateDeviceResource<VkBufferCreateInfo, VkBuffer>;
    VulkanSetIndexBufferData(indices, 12, 0, BUFFER_USAGE_STATIC_DRAW);
    EXPECT_EQ(12u, GetIndexBufferSize(indices));
    VulkanDrawElements(handle, PRIMITIVE_TRIANGLES, 6, 3, TYPE_UNSIGNED_SHORT, indices, 1);
    EXPECT_EQ(4u, g_DrawCount);
    VulkanDrawElements(handle, PRIMITIVE_TRIANGLES, 0, 3, TYPE_UNSIGNED_INT, indices, 1);
    EXPECT_EQ(5u, g_DrawCount);

    VulkanDeleteVertexBuffer(vertices);
    VulkanDeleteIndexBuffer(indices);
    FlushResourcesToDestroy(&context, &resources);
    context.m_PipelineCache.Iterate(DestroyPipelineCacheCb, &context);
    DestroyBufferUploadPool(context.m_LogicalDevice.m_Device, &context.m_BufferUploadPools[0]);
    ReleaseHandle(context.m_LogicalDevice.m_Device);
    dmMutex::Delete(context.m_BaseContext.m_AssetHandleContainerMutex);
    g_VulkanContext = 0;
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
