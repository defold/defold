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
#include <testmain/testmain.h>
#include <dlib/time.h>
#include <platform/window.hpp>
#include "graphics.h"
#include "graphics_test_sanitizers.h"
#if defined(DM_PLATFORM_WINDOWS)
#include <platform/platform_window_win32.h>
#elif defined(DM_PLATFORM_LINUX)
#include <platform/window_desktop.h>
#endif
#if defined(DM_TEST_WINDOW_DX12)
#include "dx12/graphics_dx12_private.h"
extern "C" void GraphicsAdapterDX12();
#else
#include "vulkan/graphics_vulkan_defines.h"
#include "vulkan_depth_test.h"
#include <dmsdk/graphics/graphics_vulkan.h>
extern "C" void GraphicsAdapterVulkan();
#endif

using namespace dmGraphics;

struct WindowResizeTest : public jc_test_base_class
{
    HContext    m_Context;
    HWindow     m_Window;
    HJobContext m_Jobs;
    uint32_t    m_CallbackCount;
    uint32_t    m_CallbackWidth;
    uint32_t    m_CallbackHeight;

    virtual uint32_t GetSamples() const { return 1; }

    static void OnResize(void* user_data, uint32_t width, uint32_t height)
    {
        WindowResizeTest* test = (WindowResizeTest*) user_data;
        ++test->m_CallbackCount;
        test->m_CallbackWidth = width;
        test->m_CallbackHeight = height;
    }

    void OpenWindowAndContext(bool minimized, uint32_t width, uint32_t height)
    {
        m_CallbackCount = 0;
        m_CallbackWidth = m_CallbackHeight = 0;
        m_Window = dmPlatform::NewWindow();
        WindowCreateParams params;
        WindowCreateParamsInitialize(&params);
        params.m_Width = width;
        params.m_Height = height;
        params.m_Title = "Window resize regression";
        params.m_Hidden = 1;
        params.m_FocusOnShow = 0;
        params.m_Samples = GetSamples();
        params.m_ResizeCallback = OnResize;
        params.m_ResizeCallbackUserData = this;
#if defined(DM_TEST_WINDOW_DX12)
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_DIRECTX;
#else
        params.m_GraphicsApi = WINDOW_GRAPHICS_API_VULKAN;
#endif
        ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(m_Window, params));
        if (minimized)
        {
            dmPlatform::IconifyWindow(m_Window);
            ASSERT_EQ(0u, dmPlatform::GetWindowWidth(m_Window));
            ASSERT_EQ(0u, dmPlatform::GetWindowHeight(m_Window));
        }
        JobSystemCreateParams jobs = {};
        jobs.m_ThreadCount = 1;
        m_Jobs = JobSystemCreate(&jobs);
        ContextParams context_params = {};
        context_params.m_Window = m_Window;
        context_params.m_Width = 320;
        context_params.m_Height = 240;
        context_params.m_JobContext = m_Jobs;
        context_params.m_VerifyGraphicsCalls = 1;
#if !defined(DM_TEST_WINDOW_DX12)
        context_params.m_GraphicsApiVersionMajorHint = 1;
#endif
        m_Context = NewContext(context_params);
        ASSERT_NE((HContext)0, m_Context);
    }

    void SetUp()
    {
        OpenWindowAndContext(false, 320, 240);
    }

    void TearDown()
    {
        CloseWindow(m_Context);
        DeleteContext(m_Context);
        JobSystemDestroy(m_Jobs);
        dmPlatform::CloseWindow(m_Window);
        dmPlatform::DeleteWindow(m_Window);
    }

    void CheckSize(uint32_t width, uint32_t height)
    {
        ASSERT_EQ(width, GetWindowWidth(m_Context));
        ASSERT_EQ(height, GetWindowHeight(m_Context));
        ASSERT_EQ(320u, GetWidth(m_Context));
        ASSERT_EQ(240u, GetHeight(m_Context));
#if defined(DM_TEST_WINDOW_DX12)
        DX12Context* context = (DX12Context*) m_Context;
        ASSERT_EQ(width, context->m_BackBufferWidth);
        ASSERT_EQ(height, context->m_BackBufferHeight);
#else
        VulkanContext* context = (VulkanContext*) m_Context;
        ASSERT_EQ(width, context->m_SwapChain->m_ImageExtent.width);
        ASSERT_EQ(height, context->m_SwapChain->m_ImageExtent.height);
#endif
    }

    void DrawFrame()
    {
        BeginFrame(m_Context);
        SetRenderTarget(m_Context, 0, RenderTargetBindingParams());
        Clear(m_Context, BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT, 31, 73, 149, 255, 1.0f, 0);
        Flip(m_Context);
    }

    void WaitForResize(uint32_t width, uint32_t height)
    {
        uint64_t deadline = dmTime::GetMonotonicTime() + 5000000;
        while ((GetWindowWidth(m_Context) != width || GetWindowHeight(m_Context) != height) &&
               dmTime::GetMonotonicTime() < deadline)
        {
            dmPlatform::PollEvents(m_Window);
        }

        ASSERT_EQ(width, GetWindowWidth(m_Context));
        ASSERT_EQ(height, GetWindowHeight(m_Context));
    }
};

#if defined(DM_PLATFORM_WINDOWS) && !defined(DM_TEST_WINDOW_DX12)
// An accepted WM_CLOSE after a frame must retire presentation while the HWND can still complete it.
TEST_F(WindowResizeTest, AcceptedCloseAfterPresent)
{
    HWND hwnd = dmPlatform::GetWindowsHWND(m_Window);
    DrawFrame();
    ASSERT_TRUE(PostMessageW(hwnd, WM_CLOSE, 0, 0));
    dmPlatform::PollEvents(m_Window);
    ASSERT_FALSE(IsWindow(hwnd));

    dmGraphics::CloseWindow(m_Context);
    VulkanContext* context = (VulkanContext*)m_Context;
    EXPECT_TRUE(context->m_LogicalDevice.m_Device == VK_NULL_HANDLE);
    EXPECT_EQ((SwapChain*)0, context->m_SwapChain);
    EXPECT_TRUE(context->m_WindowSurface == VK_NULL_HANDLE);
    EXPECT_TRUE(context->m_Instance == VK_NULL_HANDLE);
}
#endif

#if defined(DM_PLATFORM_LINUX)
extern "C" bool LinuxExtensionHasX11Window();
extern "C" bool LinuxExtensionHasGLXContext();

struct LinuxRestoredWindowTest : public WindowResizeTest
{
    void SetUp()
    {
        OpenWindowAndContext(false, 480, 320);
    }
};

// A restored window can differ from the game's logical size before Vulkan creates its first swapchain.
TEST_F(LinuxRestoredWindowTest, UseInitialDrawableSize)
{
    EXPECT_EQ(0u, m_CallbackCount);
    CheckSize(480, 320);
    DrawFrame();
    CheckSize(480, 320);
}

// An extension sees an XID only on X11 and never sees a GLX context for Vulkan.
TEST_F(WindowResizeTest, LinuxExtensionHandles)
{
    bool x11 = dmPlatform::GetNativeWindowId(m_Window).m_Type == dmPlatform::NATIVE_WINDOW_TYPE_X11;
    ASSERT_EQ(x11, LinuxExtensionHasX11Window());
    ASSERT_FALSE(LinuxExtensionHasGLXContext());
}

// Extensions may query native handles between graphics contexts, including after engine shutdown.
TEST(LinuxNativeHandles, NoGraphicsContext)
{
    ASSERT_FALSE(LinuxExtensionHasX11Window());
    ASSERT_FALSE(LinuxExtensionHasGLXContext());
}

// A native close must release the swapchain before Wayland destroys the surface or X11 disconnects.
TEST_F(WindowResizeTest, LinuxCloseAfterPresent)
{
    DrawFrame();
    dmPlatform::RequestClose(m_Window);
    ASSERT_FALSE(dmPlatform::GetWindowStateParam(m_Window, WINDOW_STATE_OPENED));
    VulkanContext* context = (VulkanContext*)m_Context;
    EXPECT_TRUE(context->m_SwapChain->m_SwapChain == VK_NULL_HANDLE);
    EXPECT_TRUE(context->m_WindowSurface == VK_NULL_HANDLE);
    EXPECT_TRUE(context->m_LogicalDevice.m_Device != VK_NULL_HANDLE);
    EXPECT_FALSE(LinuxExtensionHasX11Window());
    EXPECT_EQ(0u, GetWindowWidth(m_Context));
    EXPECT_EQ(0u, GetWindowHeight(m_Context));
    EXPECT_EQ(1.0f, GetDisplayScaleFactor(m_Context));
    SetSwapInterval(m_Context, 1);
    BeginFrame(m_Context);
    EXPECT_FALSE(context->m_FrameBegun);
}

// Hidden captures must keep rendering on Wayland, including when a visible present is followed immediately by hide or shutdown.
TEST_F(WindowResizeTest, WaylandHiddenPresentation)
{
    if (dmPlatform::GetNativeWindowId(m_Window).m_Type == dmPlatform::NATIVE_WINDOW_TYPE_X11)
    {
        SKIP();
    }

    VulkanContext* context = (VulkanContext*)m_Context;
    ASSERT_TRUE(context->m_SwapChainUnmapped);
    ASSERT_NE(PRESENT_SYNC_SEMAPHORE, context->m_PresentSync);
    for (unsigned i = 0; i <= context->m_SwapChain->m_Images.Size(); ++i)
    {
        DrawFrame();
    }

    dmPlatform::ShowWindow(m_Window);
    DrawFrame();
    EXPECT_FALSE(context->m_SwapChainUnmapped);
    EXPECT_EQ(1u, context->m_SwapInterval);
    if (context->m_PresentSync == PRESENT_SYNC_FENCE)
    {
        EXPECT_TRUE(context->m_SwapChain->m_ImageSync[context->m_SwapChain->m_ImageIndex].m_PresentPending);
    }
    else
    {
        EXPECT_TRUE(context->m_SwapChain->m_ImageSync[context->m_SwapChain->m_ImageIndex].m_RenderFinished == VK_NULL_HANDLE);
    }

    dmPlatform::HideWindow(m_Window);
    DrawFrame();
    DrawFrame();
    EXPECT_TRUE(context->m_SwapChainUnmapped);

    // Exercise the fallback on drivers that also support present fences. Show recreates the swapchain.
    context->m_PresentSync = PRESENT_SYNC_HOST;
    dmPlatform::ShowWindow(m_Window);
    DrawFrame();
    EXPECT_TRUE(context->m_SwapChain->m_ImageSync[context->m_SwapChain->m_ImageIndex].m_RenderFinished == VK_NULL_HANDLE);
    DrawFrame();
    dmPlatform::HideWindow(m_Window);
    // Leave the last visible presentation for TearDown, without another BeginFrame to recreate the swapchain.
}
#endif

// Guards editor resize requests: the native window and swap chain must resize,
// while the logical game dimensions stay unchanged, including on the next frame.
TEST_F(WindowResizeTest, ResizeWindowPreservesLogicalSize)
{
    const uint32_t sizes[][2] = { { 480, 320 }, { 320, 480 }, { 320, 240 } };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sizes); ++i)
    {
        m_CallbackCount = 0;
        ResizeWindow(m_Context, sizes[i][0], sizes[i][1]);
#if defined(DM_PLATFORM_LINUX)
        WaitForResize(sizes[i][0], sizes[i][1]);
        DrawFrame();
#endif
        ASSERT_GT(m_CallbackCount, 0u);
        ASSERT_EQ(sizes[i][0], m_CallbackWidth);
        ASSERT_EQ(sizes[i][1], m_CallbackHeight);
        CheckSize(sizes[i][0], sizes[i][1]);
        DrawFrame();
        CheckSize(sizes[i][0], sizes[i][1]);
        DrawFrame();
        CheckSize(sizes[i][0], sizes[i][1]);
    }
}

// Both adapters must read the new corner of a larger backbuffer, beyond the original drawable.
TEST_F(WindowResizeTest, ReadPixelsAfterResize)
{
    const uint32_t original_width = GetWindowWidth(m_Context);
    const uint32_t original_height = GetWindowHeight(m_Context);
    // At high DPI the initial client can already exceed a fixed resize request.
    uint32_t client_width, client_height;
    ASSERT_TRUE(dmPlatform::GetWindowClientSize(m_Window, &client_width, &client_height));
    const uint32_t requested_width = client_width + 32;
    const uint32_t requested_height = client_height + 32;
    ResizeWindow(m_Context, requested_width, requested_height);
#if defined(DM_PLATFORM_LINUX)
    WaitForResize(requested_width, requested_height);
#endif
    DrawFrame();

    // ResizeWindow takes client units. ReadPixels takes drawable pixels.
    const uint32_t width = dmPlatform::GetWindowWidth(m_Window);
    const uint32_t height = dmPlatform::GetWindowHeight(m_Window);
    ASSERT_GT(width, original_width);
    ASSERT_GT(height, original_height);
    CheckSize(width, height);
    if (!IsContextFeatureSupported(m_Context, CONTEXT_FEATURE_BACKBUFFER_READBACK))
    {
        SKIP();
    }

    uint8_t pixel[4] = {};
    BeginFrame(m_Context);
    SetRenderTarget(m_Context, 0, RenderTargetBindingParams());
    Clear(m_Context, BUFFER_TYPE_COLOR0_BIT, 255, 0, 0, 255, 1.0f, 0);
    ReadPixels(m_Context, width - 1, height - 1, 1, 1, pixel, sizeof(pixel));
    Flip(m_Context);

    const uint8_t red_bgra[] = { 0, 0, 255, 255 };
    ASSERT_ARRAY_EQ_LEN(red_bgra, pixel, sizeof(pixel));
}

// Keeps the separate SetWindowSize contract intact when sharing resize code.
TEST_F(WindowResizeTest, SetWindowSizeUpdatesLogicalSize)
{
    SetWindowSize(m_Context, 480, 320);
#if defined(DM_PLATFORM_LINUX)
    WaitForResize(480, 320);
#endif
    DrawFrame();
    ASSERT_EQ(480u, GetWidth(m_Context));
    ASSERT_EQ(320u, GetHeight(m_Context));
    ASSERT_EQ(480u, GetWindowWidth(m_Context));
    ASSERT_EQ(320u, GetWindowHeight(m_Context));
}

#if !defined(DM_TEST_WINDOW_DX12)
// A single-sample depth/stencil buffer used only for testing must work without sampled-format support.
TEST_F(WindowResizeTest, AttachmentOnlyDepthStencil)
{
    RenderTargetCreationParams params;
    params.m_DepthBufferCreationParams.m_Width = params.m_DepthBufferParams.m_Width = 32;
    params.m_DepthBufferCreationParams.m_Height = params.m_DepthBufferParams.m_Height = 32;
    params.m_DepthBufferParams.m_Format = TEXTURE_FORMAT_DEPTH;
    params.m_StencilBufferCreationParams.m_Width = params.m_StencilBufferParams.m_Width = 32;
    params.m_StencilBufferCreationParams.m_Height = params.m_StencilBufferParams.m_Height = 32;
    params.m_StencilBufferParams.m_Format = TEXTURE_FORMAT_STENCIL;
    HRenderTarget target = NewRenderTarget(m_Context, BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT, params);
    ASSERT_NE((HRenderTarget) 0, target);

    VulkanContext* context = (VulkanContext*) m_Context;
    VulkanRenderTarget* rt = GetAssetFromContainer<VulkanRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, target);
    VulkanTexture* depth = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_TextureDepthStencil);
    ASSERT_NE((VulkanTexture*) 0, depth);
    EXPECT_EQ(0u, depth->m_UsageFlags & VK_IMAGE_USAGE_SAMPLED_BIT);
    EXPECT_EQ(VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, depth->m_ImageLayout[0]);
    DeleteRenderTarget(m_Context, target);
}

static void CheckSampledDepthTargetResize(HContext graphics_context, uint32_t flags)
{
    RenderTargetCreationParams params = {};
    params.m_DepthTexture = true;
    params.m_DepthBufferCreationParams.m_Width = params.m_DepthBufferParams.m_Width = 64;
    params.m_DepthBufferCreationParams.m_Height = params.m_DepthBufferParams.m_Height = 64;
    params.m_DepthBufferParams.m_Format = TEXTURE_FORMAT_DEPTH;
    params.m_StencilBufferCreationParams.m_Width = params.m_StencilBufferParams.m_Width = 64;
    params.m_StencilBufferCreationParams.m_Height = params.m_StencilBufferParams.m_Height = 64;
    params.m_StencilBufferParams.m_Format = TEXTURE_FORMAT_STENCIL;
    HRenderTarget target = NewRenderTarget(graphics_context, flags, params);
    ASSERT_NE((HRenderTarget) 0, target);

    VulkanContext* context = (VulkanContext*) graphics_context;
    HTexture handle = GetRenderTargetTexture(graphics_context, target, BUFFER_TYPE_DEPTH_BIT);
    VulkanTexture* depth = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, handle);
    ASSERT_NE((VulkanTexture*) 0, depth);
    const VkImageView first_view = depth->m_Handle.m_ImageView;
    ASSERT_NE(VK_NULL_HANDLE, first_view);
    EXPECT_EQ(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, depth->m_ImageLayout[0]);

    SetRenderTargetSize(graphics_context, target, 128, 128);
    EXPECT_EQ(handle, GetRenderTargetTexture(graphics_context, target, BUFFER_TYPE_DEPTH_BIT));
    EXPECT_EQ(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, depth->m_ImageLayout[0]);
    EXPECT_NE(first_view, depth->m_Handle.m_ImageView);
    EXPECT_NE(VK_NULL_HANDLE, depth->m_Handle.m_ImageView);

    DeleteRenderTarget(graphics_context, target);
}

// Resizing a depth texture preserves its handle and layout and replaces the image view, including on supported packed formats.
TEST_F(WindowResizeTest, SampledDepthTargetResize)
{
    CheckSampledDepthTargetResize(m_Context, BUFFER_TYPE_DEPTH_BIT);
    if (SupportsSampledPackedDepthStencil(m_Context, 128))
    {
        CheckSampledDepthTargetResize(m_Context, BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT);
    }
}

// A packed stencil input exposes the stencil handle and retains its aspect across image replacement.
TEST_F(WindowResizeTest, PackedStencilInputResize)
{
    RenderTargetCreationParams params;
    params.m_DepthBufferCreationParams.m_Width = params.m_DepthBufferParams.m_Width = 32;
    params.m_DepthBufferCreationParams.m_Height = params.m_DepthBufferParams.m_Height = 32;
    params.m_StencilBufferCreationParams.m_Width = params.m_StencilBufferParams.m_Width = 32;
    params.m_StencilBufferCreationParams.m_Height = params.m_StencilBufferParams.m_Height = 32;
    params.m_DepthBufferCreationParams.m_UsageHintBits = 0;
    params.m_StencilBufferCreationParams.m_UsageHintBits = TEXTURE_USAGE_FLAG_INPUT;
    HRenderTarget target = NewRenderTarget(m_Context, BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT, params);
    ASSERT_NE((HRenderTarget) 0, target);
    HTexture handle = GetRenderTargetTexture(m_Context, target, BUFFER_TYPE_STENCIL_BIT);
    ASSERT_NE((HTexture) 0, handle);
    EXPECT_EQ((HTexture) 0, GetRenderTargetTexture(m_Context, target, BUFFER_TYPE_DEPTH_BIT));
    VulkanContext* context = (VulkanContext*) m_Context;
    VulkanTexture* stencil = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, handle);
    EXPECT_EQ(TEXTURE_FORMAT_STENCIL, stencil->m_Base.m_Format);
    const VkImageView first_view = stencil->m_Handle.m_ImageView;
    SetRenderTargetSize(m_Context, target, 64, 64);
    EXPECT_EQ(handle, GetRenderTargetTexture(m_Context, target, BUFFER_TYPE_STENCIL_BIT));
    EXPECT_EQ((HTexture) 0, GetRenderTargetTexture(m_Context, target, BUFFER_TYPE_DEPTH_BIT));
    EXPECT_NE(first_view, stencil->m_Handle.m_ImageView);
    EXPECT_EQ(TEXTURE_FORMAT_STENCIL, stencil->m_Base.m_Format);
    DeleteRenderTarget(m_Context, target);
}

// Unspecified surface extents must clamp each dimension to the supported range.
TEST(VulkanSwapChainExtent, ClampsRequestedDimensions)
{
    VkSurfaceCapabilitiesKHR capabilities = {};
    capabilities.currentExtent.width = capabilities.currentExtent.height = UINT32_MAX;
    capabilities.minImageExtent.width = 64;
    capabilities.minImageExtent.height = 32;
    capabilities.maxImageExtent.width = 320;
    capabilities.maxImageExtent.height = 240;
    VkExtent2D extent = GetSwapChainExtent(capabilities, 640, 480);
    ASSERT_EQ(320u, extent.width);
    ASSERT_EQ(240u, extent.height);
    extent = GetSwapChainExtent(capabilities, 16, 480);
    ASSERT_EQ(64u, extent.width);
    ASSERT_EQ(240u, extent.height);
    extent = GetSwapChainExtent(capabilities, 160, 16);
    ASSERT_EQ(160u, extent.width);
    ASSERT_EQ(32u, extent.height);
}

// A fixed current extent takes precedence over the requested window size.
TEST(VulkanSwapChainExtent, UsesFixedCurrentExtent)
{
    VkSurfaceCapabilitiesKHR capabilities = {};
    capabilities.currentExtent.width = 320;
    capabilities.currentExtent.height = 240;
    capabilities.maxImageExtent = capabilities.currentExtent;
    VkExtent2D extent = GetSwapChainExtent(capabilities, 640, 480);
    ASSERT_EQ(320u, extent.width);
    ASSERT_EQ(240u, extent.height);
}

// A zero maximum in either dimension must defer creation instead of producing a nonzero extent.
TEST(VulkanSwapChainExtent, DefersZeroMaximumExtent)
{
    VkSurfaceCapabilitiesKHR capabilities = {};
    capabilities.currentExtent.width = capabilities.currentExtent.height = UINT32_MAX;
    capabilities.maxImageExtent.height = 240;
    VkExtent2D extent = GetSwapChainExtent(capabilities, 640, 480);
    ASSERT_EQ(0u, extent.width);
    ASSERT_EQ(0u, extent.height);
    capabilities.maxImageExtent.width = 320;
    capabilities.maxImageExtent.height = 0;
    extent = GetSwapChainExtent(capabilities, 640, 480);
    ASSERT_EQ(0u, extent.width);
    ASSERT_EQ(0u, extent.height);
}

// A format or color space removed from a surface must trigger recreation even when its dimensions stay the same.
TEST_F(WindowResizeTest, RechecksBackbufferFormatAndColorSpace)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    const VkSurfaceFormatKHR supported = context->m_SwapChain->m_SurfaceFormat;
    const VkRenderPass clear_pass = context->m_MainRenderPass;
    const VkRenderPass load_pass = context->m_MainRenderPassLoad;

    // Model a previously supported color space missing from the current driver's list.
    context->m_SwapChain->m_SurfaceFormat.colorSpace = VK_COLOR_SPACE_MAX_ENUM_KHR;
    context->m_SwapChainNeedsRecheck = 1;
    ASSERT_EQ(VK_SUCCESS, EnsureSwapChainReady(context));
    EXPECT_EQ(supported.colorSpace, context->m_SwapChain->m_SurfaceFormat.colorSpace);
    EXPECT_EQ(supported.format, context->m_SwapChain->m_SurfaceFormat.format);
    EXPECT_EQ(clear_pass, context->m_MainRenderPass);
    EXPECT_EQ(load_pass, context->m_MainRenderPassLoad);

    // Replacing an unavailable pixel format also requires compatible render passes.
    context->m_SwapChain->m_SurfaceFormat.format = VK_FORMAT_D32_SFLOAT;
    context->m_MainRenderPassFormat = VK_FORMAT_D32_SFLOAT;
    context->m_SwapChainNeedsRecheck = 1;
    ASSERT_EQ(VK_SUCCESS, EnsureSwapChainReady(context));
    EXPECT_EQ(supported.format, context->m_SwapChain->m_SurfaceFormat.format);
    EXPECT_EQ(supported.format, context->m_MainRenderPassFormat);
    DrawFrame();
}

// A smaller visible region must survive both a suboptimal recheck and a forced rebuild of a fixed-size backing image.
TEST_F(WindowResizeTest, FixedSwapchainPreservesVisibleSize)
{
    DrawFrame();
    VulkanContext* context = (VulkanContext*) m_Context;
    const VkExtent2D backing = context->m_SwapChain->m_ImageExtent;
    context->m_FixedSwapChainExtent = backing;
    context->m_WindowWidth = backing.width / 2;
    context->m_WindowHeight = backing.height / 2;

    // This unused capability bit is restored from the driver only when the swapchain is rebuilt.
    VkSurfaceCapabilitiesKHR& cached = context->m_SwapChainCapabilities.m_SurfaceCapabilities;
    const VkImageUsageFlags usage = cached.supportedUsageFlags;
    cached.supportedUsageFlags ^= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    context->m_SwapChainNeedsRecheck = 1;
    DrawFrame();
    ASSERT_EQ(usage ^ VK_IMAGE_USAGE_TRANSFER_DST_BIT, cached.supportedUsageFlags);
    ASSERT_EQ(backing.width / 2, context->m_WindowWidth);
    ASSERT_EQ(backing.height / 2, context->m_WindowHeight);

    SetSwapInterval(m_Context, context->m_SwapInterval ? 0 : 1);
    DrawFrame();
    ASSERT_EQ(usage, cached.supportedUsageFlags);
    ASSERT_EQ(backing.width, context->m_SwapChain->m_ImageExtent.width);
    ASSERT_EQ(backing.height, context->m_SwapChain->m_ImageExtent.height);
    ASSERT_EQ(backing.width / 2, context->m_WindowWidth);
    ASSERT_EQ(backing.height / 2, context->m_WindowHeight);
}

// Rebuild at the same extent when the selected image usage changes, then keep the matching swapchain.
TEST_F(WindowResizeTest, SuboptimalRecheckUsesSelectedImageUsage)
{
    DrawFrame();
    VulkanContext* context = (VulkanContext*) m_Context;
    const VkExtent2D extent = context->m_SwapChain->m_ImageExtent;
    VkSurfaceCapabilitiesKHR& cached = context->m_SwapChainCapabilities.m_SurfaceCapabilities;
    const VkImageUsageFlags surface_usage = cached.supportedUsageFlags;

    // Model a previous surface snapshot with different transfer-source support.
    cached.supportedUsageFlags ^= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    context->m_SwapChainNeedsRecheck = 1;
    DrawFrame();
    ASSERT_EQ(surface_usage, cached.supportedUsageFlags);
    ASSERT_EQ(extent.width, context->m_SwapChain->m_ImageExtent.width);
    ASSERT_EQ(extent.height, context->m_SwapChain->m_ImageExtent.height);

    // Transfer-destination support does not affect creation. A rebuild would refresh this snapshot.
    cached.supportedUsageFlags ^= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    context->m_SwapChainNeedsRecheck = 1;
    DrawFrame();
    ASSERT_EQ(surface_usage ^ VK_IMAGE_USAGE_TRANSFER_DST_BIT, cached.supportedUsageFlags);
}
#endif

// Windows links the loader directly. Forward these test-local entry points through
// replaceable pointers so the same result injection works as with VK_NO_PROTOTYPES.
#if defined(DM_PLATFORM_WINDOWS) && !defined(DM_TEST_WINDOW_DX12)
static PFN_vkDestroySurfaceKHR g_DestroySurfaceEntryPoint = (PFN_vkDestroySurfaceKHR) GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkDestroySurfaceKHR");
static PFN_vkAcquireNextImageKHR g_AcquireNextImageEntryPoint = (PFN_vkAcquireNextImageKHR) GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkAcquireNextImageKHR");
static PFN_vkQueuePresentKHR g_QueuePresentEntryPoint = (PFN_vkQueuePresentKHR) GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkQueuePresentKHR");
static PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR g_GetSurfaceCapabilitiesEntryPoint = (PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR) GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
static PFN_vkCreateSwapchainKHR g_CreateSwapchainEntryPoint = (PFN_vkCreateSwapchainKHR) GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkCreateSwapchainKHR");
static PFN_vkCreateImage g_CreateImageEntryPoint = (PFN_vkCreateImage) GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkCreateImage");
static PFN_vkCreateBuffer g_CreateBufferEntryPoint = (PFN_vkCreateBuffer) GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkCreateBuffer");
static PFN_vkCreateFence g_CreateFenceEntryPoint = (PFN_vkCreateFence) GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkCreateFence");
static PFN_vkWaitForFences g_WaitForFencesEntryPoint = (PFN_vkWaitForFences) GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkWaitForFences");
static PFN_vkQueueSubmit g_QueueSubmitEntryPoint = (PFN_vkQueueSubmit) GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkQueueSubmit");
static PFN_vkCreateImageView g_CreateImageViewEntryPoint = (PFN_vkCreateImageView) GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkCreateImageView");
static PFN_vkCreateFramebuffer g_CreateFramebufferEntryPoint = (PFN_vkCreateFramebuffer) GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkCreateFramebuffer");

extern "C" VKAPI_ATTR void VKAPI_CALL vkDestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks* allocator)
{
    g_DestroySurfaceEntryPoint(instance, surface, allocator);
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkAcquireNextImageKHR(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout,
                                                                VkSemaphore semaphore, VkFence fence, uint32_t* image_index)
{
    return g_AcquireNextImageEntryPoint(device, swapchain, timeout, semaphore, fence, image_index);
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* present_info)
{
    return g_QueuePresentEntryPoint(queue, present_info);
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice device, VkSurfaceKHR surface,
                                                                                    VkSurfaceCapabilitiesKHR* capabilities)
{
    return g_GetSurfaceCapabilitiesEntryPoint(device, surface, capabilities);
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkCreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* create_info,
                                                               const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain)
{
    return g_CreateSwapchainEntryPoint(device, create_info, allocator, swapchain);
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkCreateFence(VkDevice device, const VkFenceCreateInfo* info,
                                                        const VkAllocationCallbacks* allocator, VkFence* fence)
{
    return g_CreateFenceEntryPoint(device, info, allocator, fence);
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(VkDevice device, const VkBufferCreateInfo* info,
                                                         const VkAllocationCallbacks* allocator, VkBuffer* buffer)
{
    return g_CreateBufferEntryPoint(device, info, allocator, buffer);
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice device, uint32_t count, const VkFence* fences,
                                                          VkBool32 wait_all, uint64_t timeout)
{
    return g_WaitForFencesEntryPoint(device, count, fences, wait_all, timeout);
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit(VkQueue queue, uint32_t count, const VkSubmitInfo* submits, VkFence fence)
{
    return g_QueueSubmitEntryPoint(queue, count, submits, fence);
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice device, const VkImageCreateInfo* create_info,
                                                        const VkAllocationCallbacks* allocator, VkImage* image)
{
    return g_CreateImageEntryPoint(device, create_info, allocator, image);
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(VkDevice device, const VkImageViewCreateInfo* create_info,
                                                            const VkAllocationCallbacks* allocator, VkImageView* view)
{
    return g_CreateImageViewEntryPoint(device, create_info, allocator, view);
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkCreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo* create_info,
                                                              const VkAllocationCallbacks* allocator, VkFramebuffer* framebuffer)
{
    return g_CreateFramebufferEntryPoint(device, create_info, allocator, framebuffer);
}

#define vkDestroySurfaceKHR g_DestroySurfaceEntryPoint
#define vkAcquireNextImageKHR g_AcquireNextImageEntryPoint
#define vkQueuePresentKHR g_QueuePresentEntryPoint
#define vkGetPhysicalDeviceSurfaceCapabilitiesKHR g_GetSurfaceCapabilitiesEntryPoint
#define vkCreateSwapchainKHR g_CreateSwapchainEntryPoint
#define vkCreateImage g_CreateImageEntryPoint
#define vkCreateBuffer g_CreateBufferEntryPoint
#define vkCreateFence g_CreateFenceEntryPoint
#define vkWaitForFences g_WaitForFencesEntryPoint
#define vkQueueSubmit g_QueueSubmitEntryPoint
#define vkCreateImageView g_CreateImageViewEntryPoint
#define vkCreateFramebuffer g_CreateFramebufferEntryPoint
#endif

#if defined(VK_NO_PROTOTYPES) || (defined(DM_PLATFORM_WINDOWS) && !defined(DM_TEST_WINDOW_DX12))
static PFN_vkDestroySurfaceKHR g_DestroySurface;
static VkSurfaceKHR g_LostSurface;
static uint32_t g_DestroyedLostSurfaces;
static PFN_vkAcquireNextImageKHR g_AcquireNextImage;
static PFN_vkQueuePresentKHR g_QueuePresent;
static PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR g_GetSurfaceCapabilities;
static PFN_vkCreateSwapchainKHR g_CreateSwapchain;
static PFN_vkCreateImage g_CreateImage;
static PFN_vkCreateBuffer g_CreateBuffer;
static PFN_vkCreateImageView g_CreateImageView;
static PFN_vkCreateFramebuffer g_CreateFramebuffer;
static uint32_t g_SwapchainCreations;
static uint32_t g_SurfaceQueries;
static uint32_t g_Acquisitions;
static uint32_t g_ImageCreations;
static uint32_t g_ImageViewCreations;
static uint32_t g_FramebufferCreations;
static VkResult g_SwapchainCreationResult;
static bool g_FailImageCreation;
static bool g_FailImageViewCreation;
static bool g_FailFramebufferCreation;
static bool g_ZeroSurfaceExtent;
static bool g_OverrideMaximumExtent;
static VkExtent2D g_MaximumExtent;
static bool g_AcquireOutOfDate;

static void VKAPI_CALL DestroySurface(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks* allocator)
{
    if (surface == g_LostSurface)
    {
        // Drivers can recycle the handle value for the next surface.
        ++g_DestroyedLostSurfaces;
        g_LostSurface = VK_NULL_HANDLE;
    }

    g_DestroySurface(instance, surface, allocator);
}

static VkResult VKAPI_CALL AcquireSurfaceLost(VkDevice, VkSwapchainKHR, uint64_t, VkSemaphore, VkFence, uint32_t*)
{
    return VK_ERROR_SURFACE_LOST_KHR;
}

static VkResult VKAPI_CALL AcquireNextImage(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout,
                                            VkSemaphore semaphore, VkFence fence, uint32_t* image_index)
{
    ++g_Acquisitions;
    if (g_AcquireOutOfDate)
    {
        return VK_ERROR_OUT_OF_DATE_KHR;
    }

    return g_AcquireNextImage(device, swapchain, timeout, semaphore, fence, image_index);
}

static VkResult VKAPI_CALL AcquireSuboptimal(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout,
                                             VkSemaphore semaphore, VkFence fence, uint32_t* image_index)
{
    vkAcquireNextImageKHR = AcquireNextImage;
    VkResult result = AcquireNextImage(device, swapchain, timeout, semaphore, fence, image_index);
    return result == VK_SUCCESS ? VK_SUBOPTIMAL_KHR : result;
}

static VkResult VKAPI_CALL PresentSuboptimal(VkQueue queue, const VkPresentInfoKHR* present_info)
{
    vkQueuePresentKHR = g_QueuePresent;
    VkResult result = g_QueuePresent(queue, present_info);
    return result == VK_SUCCESS ? VK_SUBOPTIMAL_KHR : result;
}

static VkResult VKAPI_CALL PresentOutOfDate(VkQueue queue, const VkPresentInfoKHR* present_info)
{
    vkQueuePresentKHR = g_QueuePresent;
    VkResult result = g_QueuePresent(queue, present_info);
    return result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR ? VK_ERROR_OUT_OF_DATE_KHR : result;
}

static VkResult VKAPI_CALL PresentSurfaceLost(VkQueue queue, const VkPresentInfoKHR* present_info)
{
    vkQueuePresentKHR = g_QueuePresent;
    VkResult result = g_QueuePresent(queue, present_info);
    return result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR ? VK_ERROR_SURFACE_LOST_KHR : result;
}

static VkResult VKAPI_CALL GetSurfaceCapabilities(VkPhysicalDevice device, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR* capabilities)
{
    ++g_SurfaceQueries;
    if (surface == g_LostSurface)
    {
        return VK_ERROR_SURFACE_LOST_KHR;
    }

    VkResult result = g_GetSurfaceCapabilities(device, surface, capabilities);
    if (result == VK_SUCCESS && g_ZeroSurfaceExtent)
    {
        capabilities->currentExtent.width = 0;
        capabilities->currentExtent.height = 0;
    }

    if (result == VK_SUCCESS && g_OverrideMaximumExtent)
    {
        capabilities->currentExtent.width = capabilities->currentExtent.height = UINT32_MAX;
        capabilities->minImageExtent.width = capabilities->minImageExtent.height = 1;
        capabilities->maxImageExtent = g_MaximumExtent;
    }

    return result;
}

static VkResult VKAPI_CALL FailSurfaceQueryOnce(VkPhysicalDevice, VkSurfaceKHR, VkSurfaceCapabilitiesKHR*)
{
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR = GetSurfaceCapabilities;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

static VkResult VKAPI_CALL CountSwapchainCreation(VkDevice device, const VkSwapchainCreateInfoKHR* create_info,
                                                  const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain)
{
    ++g_SwapchainCreations;
    if (g_SwapchainCreationResult == VK_ERROR_SURFACE_LOST_KHR)
    {
        g_LostSurface = create_info->surface;
    }

    if (create_info->surface == g_LostSurface)
    {
        return VK_ERROR_SURFACE_LOST_KHR;
    }
    if (g_SwapchainCreationResult != VK_SUCCESS)
    {
        *swapchain = (VkSwapchainKHR) (uintptr_t) -1;
        return g_SwapchainCreationResult;
    }

    VkResult result = g_CreateSwapchain(device, create_info, allocator, swapchain);
    if (result == VK_SUCCESS)
    {
        g_AcquireOutOfDate = false;
    }

    return result;
}

static VkResult VKAPI_CALL CreateImage(VkDevice device, const VkImageCreateInfo* create_info,
                                       const VkAllocationCallbacks* allocator, VkImage* image)
{
    ++g_ImageCreations;
    if (g_FailImageCreation)
    {
        *image = (VkImage) (uintptr_t) -1;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    return g_CreateImage(device, create_info, allocator, image);
}

static VkResult VKAPI_CALL CreateImageView(VkDevice device, const VkImageViewCreateInfo* create_info,
                                           const VkAllocationCallbacks* allocator, VkImageView* view)
{
    ++g_ImageViewCreations;
    // Fail after one successful view to exercise partial cleanup.
    if (g_FailImageViewCreation && g_ImageViewCreations % 2 == 0)
    {
        *view = (VkImageView) (uintptr_t) -1;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    return g_CreateImageView(device, create_info, allocator, view);
}

static VkResult VKAPI_CALL CreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo* create_info,
                                             const VkAllocationCallbacks* allocator, VkFramebuffer* framebuffer)
{
    ++g_FramebufferCreations;
    // Fail after one successful framebuffer to exercise partial cleanup.
    if (g_FailFramebufferCreation && g_FramebufferCreations % 2 == 0)
    {
        *framebuffer = (VkFramebuffer) (uintptr_t) -1;
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    return g_CreateFramebuffer(device, create_info, allocator, framebuffer);
}

struct VulkanWindowResizeTest : public WindowResizeTest
{
    void SetUp()
    {
        WindowResizeTest::SetUp();
        g_DestroySurface = vkDestroySurfaceKHR;
        g_LostSurface = VK_NULL_HANDLE;
        g_DestroyedLostSurfaces = 0;
        vkDestroySurfaceKHR = DestroySurface;
        g_AcquireNextImage = vkAcquireNextImageKHR;
        g_QueuePresent = vkQueuePresentKHR;
        g_GetSurfaceCapabilities = vkGetPhysicalDeviceSurfaceCapabilitiesKHR;
        g_CreateSwapchain = vkCreateSwapchainKHR;
        g_CreateImage = vkCreateImage;
        g_CreateImageView = vkCreateImageView;
        g_CreateFramebuffer = vkCreateFramebuffer;
        g_SwapchainCreations = 0;
        g_SurfaceQueries = 0;
        g_Acquisitions = 0;
        g_ImageCreations = 0;
        g_ImageViewCreations = 0;
        g_FramebufferCreations = 0;
        g_SwapchainCreationResult = VK_SUCCESS;
        g_FailImageCreation = false;
        g_FailImageViewCreation = false;
        g_FailFramebufferCreation = false;
        g_ZeroSurfaceExtent = false;
        g_OverrideMaximumExtent = false;
        g_MaximumExtent = {};
        g_AcquireOutOfDate = false;
        vkAcquireNextImageKHR = AcquireNextImage;
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR = GetSurfaceCapabilities;
        vkCreateSwapchainKHR = CountSwapchainCreation;
        vkCreateImage = CreateImage;
        vkCreateImageView = CreateImageView;
        vkCreateFramebuffer = CreateFramebuffer;
    }

    void TearDown()
    {
        vkDestroySurfaceKHR = g_DestroySurface;
        vkAcquireNextImageKHR = g_AcquireNextImage;
        vkQueuePresentKHR = g_QueuePresent;
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR = g_GetSurfaceCapabilities;
        vkCreateSwapchainKHR = g_CreateSwapchain;
        vkCreateImage = g_CreateImage;
        vkCreateImageView = g_CreateImageView;
        vkCreateFramebuffer = g_CreateFramebuffer;
        WindowResizeTest::TearDown();
    }

    void CheckRecreationFailure(VkResult expected)
    {
        VulkanContext* context = (VulkanContext*) m_Context;
        context->m_BaseContext.m_VerifyGraphicsCalls = 0;
        SetSwapInterval(m_Context, context->m_SwapInterval ? 0 : 1);
        ASSERT_EQ(expected, EnsureSwapChainReady(context));
        ASSERT_EQ(VK_NULL_HANDLE, context->m_SwapChain->m_SwapChain);
        EXPECT_EQ(0u, context->m_SwapChain->m_ImageViews.Size());
        EXPECT_EQ(0u, context->m_SwapChain->m_ImageSync.Size());
        EXPECT_EQ(0u, context->m_MainFrameBuffers.Size());
        EXPECT_EQ(VK_NULL_HANDLE, context->m_MainTextureDepthStencil.m_Handle.m_Image);
        EXPECT_TRUE(context->m_SwapChainNeedsRebuild);
        EXPECT_TRUE(context->m_SwapIntervalChanged);

        BeginFrame(m_Context);
        EXPECT_FALSE(context->m_FrameBegun);
        EXPECT_EQ(VK_NULL_HANDLE, VulkanGetCurrentFrameCommandBuffer(m_Context));
        EXPECT_EQ(0u, g_Acquisitions);
        EXPECT_EQ(2u, g_SwapchainCreations);
        ASSERT_EQ(VK_SUCCESS, vkGetFenceStatus(context->m_LogicalDevice.m_Device,
                                               context->m_FrameResources[context->m_CurrentFrameInFlight].m_SubmitFence));
        Flip(m_Context);
    }

    void CheckRecreationRecovery()
    {
        g_SwapchainCreationResult = VK_SUCCESS;
        g_FailImageCreation = false;
        g_FailImageViewCreation = false;
        g_FailFramebufferCreation = false;
        VulkanContext* context = (VulkanContext*) m_Context;
        BeginFrame(m_Context);
        ASSERT_TRUE(context->m_FrameBegun);
        EXPECT_FALSE(context->m_SwapChainNeedsRebuild);
        EXPECT_FALSE(context->m_SwapIntervalChanged);
        EXPECT_EQ(3u, g_SwapchainCreations);
        EXPECT_EQ(1u, g_Acquisitions);
        Clear(m_Context, BUFFER_TYPE_COLOR0_BIT, 31, 73, 149, 255, 1.0f, 0);
        Flip(m_Context);
        DrawFrame();
        EXPECT_EQ(3u, g_SwapchainCreations);
    }

};

struct VulkanMsaaWindowResizeTest : public VulkanWindowResizeTest
{
    uint32_t GetSamples() const override { return 4; }
};

static VkResult VKAPI_CALL CheckResolveImageLayout(VkDevice device, const VkImageCreateInfo* info,
                                                   const VkAllocationCallbacks* allocator, VkImage* image)
{
    if (info->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)
    {
        EXPECT_EQ(VK_IMAGE_LAYOUT_UNDEFINED, info->initialLayout);
    }
    return g_CreateImage(device, info, allocator, image);
}

// Rebuilding a multisampled swapchain must start the new color image in a fresh layout and transition it for rendering.
TEST_F(VulkanMsaaWindowResizeTest, RebuildResetsResolveImageLayout)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    if (!context->m_SwapChain->HasMultiSampling())
    {
        SKIP();
    }
    ASSERT_EQ(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, context->m_ResolveTexture.m_ImageLayout[0]);
    vkCreateImage = CheckResolveImageLayout;
    context->m_SwapChainNeedsRebuild = 1;
    DrawFrame();
    ASSERT_EQ(1u, g_SwapchainCreations);
    ASSERT_EQ(1u, g_Acquisitions);
    ASSERT_EQ(VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, context->m_ResolveTexture.m_ImageLayout[0]);
}

// Deferred frames must drain all completed slots and leave unsignaled slots alone.
TEST_F(VulkanWindowResizeTest, DeferredFramesRetireCompletedBuffers)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    VkDevice device = context->m_LogicalDevice.m_Device;
    ASSERT_EQ(VK_SUCCESS, vkDeviceWaitIdle(device));
    VkFence pending = context->m_FrameResources[1].m_SubmitFence;
    ASSERT_EQ(VK_SUCCESS, vkResetFences(device, 1, &pending));

    for (uint32_t i = 0; i < context->m_NumFramesInFlight; ++i)
    {
        HVertexBuffer buffer = NewVertexBuffer(m_Context, 16, 0, BUFFER_USAGE_DYNAMIC_DRAW);
        ((DeviceBuffer*)buffer)->m_Allocation.m_Handle.m_LastUsedFrameSlot = i;
        DeleteVertexBuffer(buffer);
    }

    g_ZeroSurfaceExtent = true;
    context->m_SwapChainNeedsRecheck = 1;
    DrawFrame();
    for (uint32_t i = 0; i < context->m_NumFramesInFlight; ++i)
    {
        EXPECT_EQ(i == 1 ? 1u : 0u, context->m_MainResourcesToDestroy[i]->Size());
    }

    ASSERT_EQ(VK_SUCCESS, QueueSubmit(&context->m_LogicalDevice, 0, 0, pending));
    ASSERT_EQ(VK_SUCCESS, vkWaitForFences(device, 1, &pending, VK_TRUE, UINT64_MAX));
    DrawFrame();
    EXPECT_EQ(0u, context->m_MainResourcesToDestroy[1]->Size());
    EXPECT_EQ(0u, g_Acquisitions);
}

// A signaled frame fence cannot retire an image or its memory while a separate upload is pending.
TEST_F(VulkanWindowResizeTest, DeferredFramesRespectTextureUploadFence)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    VkDevice device = context->m_LogicalDevice.m_Device;
    TextureCreationParams creation_params;
    creation_params.m_Width = creation_params.m_Height = 1;
    HTexture texture = NewTexture(m_Context, creation_params);
    uint32_t pixel = 0;
    TextureParams params;
    params.m_Width = params.m_Height = 1;
    params.m_Data = &pixel;
    params.m_DataSize = sizeof(pixel);
    SetTexture(m_Context, texture, params);
    VulkanTexture* vk_texture = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
    HOpaqueHandle upload = vk_texture->m_PendingUpload;
    ASSERT_NE(INVALID_OPAQUE_HANDLE, upload);
    VkFence fence = context->m_FenceResourcesToDestroy.Get(upload)->m_Fence;
    ASSERT_EQ(VK_SUCCESS, vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX));
    ASSERT_EQ(VK_SUCCESS, vkResetFences(device, 1, &fence));
    DeleteTexture(m_Context, texture);

    g_ZeroSurfaceExtent = true;
    context->m_SwapChainNeedsRecheck = 1;
    DrawFrame();
    EXPECT_EQ(2u, context->m_MainResourcesToDestroy[context->m_CurrentFrameInFlight]->Size());
    ASSERT_EQ(VK_SUCCESS, QueueSubmit(&context->m_LogicalDevice, 0, 0, fence));
    ASSERT_EQ(VK_SUCCESS, vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX));
    DrawFrame();
    EXPECT_EQ((FenceResourcesToDestroy*)0, context->m_FenceResourcesToDestroy.Get(upload));
    EXPECT_EQ(0u, context->m_MainResourcesToDestroy[context->m_CurrentFrameInFlight]->Size());
    EXPECT_EQ(0u, g_Acquisitions);
}

static uint32_t g_StagingCreations;

static VkResult VKAPI_CALL CountStagingCreations(VkDevice device, const VkBufferCreateInfo* info,
                                                 const VkAllocationCallbacks* allocator, VkBuffer* buffer)
{
    if (info->usage == VK_BUFFER_USAGE_TRANSFER_SRC_BIT)
    {
        ++g_StagingCreations;
    }

    return g_CreateBuffer(device, info, allocator, buffer);
}

// Each frame slot should reuse staging for both fixed sizes and a vertex upload that varies by four bytes.
TEST_F(VulkanWindowResizeTest, StagingReuseAfterWorkloadChange)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    const uint32_t storage_size = 6 * 1024 * 1024;
    const uint32_t vertex_size = 48 * 1024 * 1024;
    HStorageBuffer storage = NewStorageBuffer(m_Context, storage_size, 0, BUFFER_USAGE_STATIC_DRAW);
    HVertexBuffer vertices = NewVertexBuffer(m_Context, 0, 0, BUFFER_USAGE_STATIC_DRAW);
    ASSERT_NE((HStorageBuffer) 0, storage);
    ASSERT_NE((HVertexBuffer) 0, vertices);

    g_CreateBuffer = vkCreateBuffer;
    vkCreateBuffer = CountStagingCreations;
    // Warm each slot with one large block, then add the smaller upload and let the pool stabilize.
    // Alternate sizes per pass so every frame slot sees both sizes, regardless of the slot count.
    const uint32_t first_growth_pass = 5;
    for (uint32_t pass = 0; pass < first_growth_pass + 4; ++pass)
    {
        const bool larger = pass >= first_growth_pass && (pass - first_growth_pass) % 2 == 0;
        const uint32_t upload_size = vertex_size + (larger ? 4 : 0);
        g_StagingCreations = 0;
        for (uint32_t i = 0; i < context->m_NumFramesInFlight; ++i)
        {
            BeginFrame(m_Context);
            BufferUploadPool& pool = context->m_BufferUploadPools[context->m_CurrentFrameInFlight];
            uint64_t retained = 0;
            for (uint32_t j = 0; j < pool.m_Blocks.Size(); ++j)
            {
                retained += pool.m_Blocks[j].m_Allocation.m_AllocationSize;
            }

            EXPECT_LE(retained, BUFFER_UPLOAD_FRAME_CACHE_LIMIT);
            if (pass > 0)
            {
                SetStorageBufferSubData(m_Context, storage, 0, storage_size, 0);
            }

            SetVertexBufferData(vertices, upload_size, 0, BUFFER_USAGE_STATIC_DRAW);
            EXPECT_EQ(upload_size, GetVertexBufferSize(vertices));
            Flip(m_Context);
        }

        if (pass == 0)
        {
            EXPECT_EQ((uint32_t) context->m_NumFramesInFlight, g_StagingCreations);
        }

        // The first larger upload may grow each slot once. Both sizes must fit thereafter.
        if (pass >= 3 && pass != first_growth_pass)
        {
            EXPECT_EQ(0u, g_StagingCreations);
        }
    }

    vkCreateBuffer = g_CreateBuffer;
    DeleteVertexBuffer(vertices);
    DeleteStorageBuffer(m_Context, storage);
}

static VkResult VKAPI_CALL FailVertexBufferCreation(VkDevice device, const VkBufferCreateInfo* info,
                                                    const VkAllocationCallbacks* allocator, VkBuffer* buffer)
{
    if (info->usage & VK_BUFFER_USAGE_VERTEX_BUFFER_BIT)
    {
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    return g_CreateBuffer(device, info, allocator, buffer);
}

// Failed growth must preserve queued uploads and prevent a subsequent patch from overwriting the next slice.
TEST_F(VulkanWindowResizeTest, FailedBufferGrowthPreservesStaging)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    DeviceBuffer* buffer = (DeviceBuffer*) NewVertexBuffer(m_Context, 16, 0, BUFFER_USAGE_STATIC_DRAW);
    ASSERT_NE((DeviceBuffer*) 0, buffer);
    const uint32_t indices[] = { 1, 2, 3, 4 };
    DeviceBuffer* index = (DeviceBuffer*) NewIndexBuffer(m_Context, sizeof(indices), indices, BUFFER_USAGE_STATIC_DRAW);
    ASSERT_NE((DeviceBuffer*) 0, index);
    ASSERT_EQ(buffer->m_PendingFullUpload + 16, index->m_PendingFullUpload);
    BufferUploadPool& pool = context->m_PendingBufferUploadPool;
    ASSERT_EQ(1u, pool.m_Blocks.Size());
    const uint32_t cursor = pool.m_Blocks[0].m_Cursor;
    const VkBuffer original = buffer->m_Allocation.m_Handle.m_Buffer;
    context->m_BaseContext.m_VerifyGraphicsCalls = 0;
    g_CreateBuffer = vkCreateBuffer;
    vkCreateBuffer = FailVertexBufferCreation;
    SetVertexBufferData((HVertexBuffer) buffer, 32, 0, BUFFER_USAGE_STATIC_DRAW);
    vkCreateBuffer = g_CreateBuffer;

    ASSERT_EQ(original, buffer->m_Allocation.m_Handle.m_Buffer);
    ASSERT_EQ(16u, buffer->m_Base.m_Size);
    const uint32_t patch = 42;
    SetVertexBufferSubData((HVertexBuffer) buffer, 16, sizeof(patch), &patch);
    SetVertexBufferSubData((HVertexBuffer) buffer, 17, sizeof(patch), &patch);
    ASSERT_EQ(0, memcmp(indices, index->m_PendingFullUpload, sizeof(indices)));
    ASSERT_EQ(2u, context->m_PendingBufferUploads.Size());
    ASSERT_EQ(cursor, pool.m_Blocks[0].m_Cursor);
    SetVertexBufferData((HVertexBuffer) buffer, 32, 0, BUFFER_USAGE_STATIC_DRAW);
    ASSERT_EQ(32u, buffer->m_Base.m_Size);
    DrawFrame();
    DeleteIndexBuffer((HIndexBuffer) index);
    DeleteVertexBuffer((HVertexBuffer) buffer);
}

static VkResult VKAPI_CALL FailFenceCreation(VkDevice, const VkFenceCreateInfo*, const VkAllocationCallbacks*, VkFence*)
{
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

static VkResult VKAPI_CALL FailQueueSubmit(VkQueue, uint32_t, const VkSubmitInfo*, VkFence)
{
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

static VkResult VKAPI_CALL FailFenceWait(VkDevice, uint32_t, const VkFence*, VkBool32, uint64_t)
{
    return VK_ERROR_OUT_OF_HOST_MEMORY;
}

// A failed oversized submission must leave the original buffer usable and release its staging immediately.
TEST_F(VulkanWindowResizeTest, FailedOversizedUploadPreservesBuffer)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    HVertexBuffer buffer = NewVertexBuffer(m_Context, 16, 0, BUFFER_USAGE_STATIC_DRAW);
    DrawFrame();
    VkBuffer original = ((DeviceBuffer*) buffer)->m_Allocation.m_Handle.m_Buffer;
    const uint32_t size = (uint32_t) PENDING_BUFFER_UPLOAD_BYTE_LIMIT + 4;
    context->m_BaseContext.m_VerifyGraphicsCalls = 0;
    PFN_vkCreateFence create_fence = vkCreateFence;
    vkCreateFence = FailFenceCreation;
    SetVertexBufferData(buffer, size, 0, BUFFER_USAGE_STATIC_DRAW);
    vkCreateFence = create_fence;
    EXPECT_EQ(original, ((DeviceBuffer*) buffer)->m_Allocation.m_Handle.m_Buffer);
    EXPECT_EQ(16u, GetVertexBufferSize(buffer));
    EXPECT_TRUE(context->m_PendingBufferUploads.Empty());
    EXPECT_EQ(0u, context->m_PendingBufferUploadBytes);
    SetVertexBufferData(buffer, size, 0, BUFFER_USAGE_STATIC_DRAW);
    EXPECT_EQ(size, GetVertexBufferSize(buffer));
    EXPECT_TRUE(context->m_PendingBufferUploads.Empty());
    DeleteVertexBuffer(buffer);
    DrawFrame();
}

// Fence creation failure must preserve storage-buffer access history and the previous allocation for a retry.
TEST_F(VulkanWindowResizeTest, FailedStorageBufferUploadCanRetry)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    HStorageBuffer storage = NewStorageBuffer(m_Context, 4, 0, BUFFER_USAGE_STATIC_DRAW);
    DeviceBuffer* buffer = (DeviceBuffer*) storage;
    VkBuffer original = buffer->m_Allocation.m_Handle.m_Buffer;
    const uint32_t data[] = { 1, 2 };
    context->m_BaseContext.m_VerifyGraphicsCalls = 0;
    PFN_vkCreateFence create_fence = vkCreateFence;
    vkCreateFence = FailFenceCreation;
    SetStorageBufferSubData(m_Context, storage, 0, sizeof(data[0]), data);
    SetStorageBufferData(m_Context, storage, sizeof(data), data, BUFFER_USAGE_STATIC_DRAW);
    vkCreateFence = create_fence;
    EXPECT_EQ(original, buffer->m_Allocation.m_Handle.m_Buffer);
    EXPECT_EQ(4u, GetStorageBufferSize(m_Context, storage));
    EXPECT_EQ(0u, buffer->m_StorageAccess);
    EXPECT_EQ(0u, buffer->m_StorageStages);
    // The retry submits successfully. Its backing must survive an error waiting
    // for the fence until the GPU has actually completed the copy.
    PFN_vkWaitForFences wait_for_fences = vkWaitForFences;
    vkWaitForFences = FailFenceWait;
    SetStorageBufferData(m_Context, storage, sizeof(data), data, BUFFER_USAGE_STATIC_DRAW);
    vkWaitForFences = wait_for_fences;
    EXPECT_EQ(sizeof(data), GetStorageBufferSize(m_Context, storage));
    EXPECT_EQ((VkAccessFlags) VK_ACCESS_TRANSFER_WRITE_BIT, buffer->m_StorageAccess);
    DeleteStorageBuffer(m_Context, storage);
}

// Unsubmitted texture copies and layout transitions must release their resources and preserve the actual mip layout.
TEST_F(VulkanWindowResizeTest, FailedTextureUploadCanRetry)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    ASSERT_EQ(VK_SUCCESS, vkDeviceWaitIdle(context->m_LogicalDevice.m_Device));
    FlushFenceResourcesToDestroy(context);
    TextureCreationParams creation;
    creation.m_Width = creation.m_Height = 1;
    HTexture handle = NewTexture(m_Context, creation);
    VulkanTexture* texture = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, handle);
    const uint32_t pixel = 0xff00ff00;
    TextureParams params;
    params.m_Width = params.m_Height = 1;
    params.m_Data = &pixel;
    params.m_DataSize = sizeof(pixel);
    context->m_BaseContext.m_VerifyGraphicsCalls = 0;
    PFN_vkQueueSubmit queue_submit = vkQueueSubmit;
    vkQueueSubmit = FailQueueSubmit;
    SetTexture(m_Context, handle, params);
    VkResult transition = TransitionImageLayout(&context->m_LogicalDevice, texture, VK_IMAGE_ASPECT_COLOR_BIT,
                                                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0);
    vkQueueSubmit = queue_submit;
    EXPECT_EQ(VK_ERROR_OUT_OF_HOST_MEMORY, transition);
    EXPECT_EQ(VK_IMAGE_LAYOUT_UNDEFINED, texture->m_ImageLayout[0]);
    EXPECT_EQ(INVALID_OPAQUE_HANDLE, texture->m_PendingUpload);
    for (uint32_t i = 0; i < context->m_TextureUploadPool.m_Blocks.Size(); ++i)
    {
        EXPECT_FALSE(context->m_TextureUploadPool.m_Blocks[i]->m_InUse);
    }

    SetTexture(m_Context, handle, params);
    EXPECT_NE(INVALID_OPAQUE_HANDLE, texture->m_PendingUpload);
    EXPECT_EQ(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, texture->m_ImageLayout[0]);
    DeleteTexture(m_Context, handle);
    DrawFrame();
}

static void TextureUploadComplete(HTexture, void* user_data)
{
    *(bool*) user_data = true;
}

static bool UploadTextureAndWait(HContext context, HJobContext jobs, HTexture texture, const TextureParams& params)
{
    bool complete = false;
    SetTextureAsync(context, texture, params, TextureUploadComplete, &complete);
    // The main-thread callback runs after the worker releases its staging allocation.
    const uint64_t deadline = dmTime::GetMonotonicTime() + 5000000;
    while (!complete && dmTime::GetMonotonicTime() < deadline)
    {
        JobSystemUpdate(jobs, 0);
    }

    if (!complete)
    {
        // Drain the worker before restoring the submit hook or releasing the callback data.
        VulkanStopAsyncProcessing((VulkanContext*) context);
        JobSystemUpdate(jobs, 0);
        return false;
    }

    return true;
}

// Failed worker submissions must restore the mip layout and finish the job so the same texture can be retried.
TEST_F(VulkanWindowResizeTest, FailedAsyncTextureUploadCanRetry)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    ASSERT_TRUE(context->m_AsyncProcessingSupport);
    TextureCreationParams creation;
    creation.m_Width = creation.m_Height = 1;
    HTexture handle = NewTexture(m_Context, creation);
    VulkanTexture* texture = GetAssetFromContainer<VulkanTexture>(context->m_BaseContext.m_AssetHandleContainer, handle);
    const uint32_t pixel = 0xff00ff00;
    TextureParams params;
    params.m_Width = params.m_Height = 1;
    params.m_Data = &pixel;
    params.m_DataSize = sizeof(pixel);

    PFN_vkQueueSubmit queue_submit = vkQueueSubmit;
    vkQueueSubmit = FailQueueSubmit;
    bool complete = UploadTextureAndWait(m_Context, m_Jobs, handle, params);
    vkQueueSubmit = queue_submit;
    ASSERT_TRUE(complete);
    EXPECT_EQ(VK_IMAGE_LAYOUT_UNDEFINED, texture->m_ImageLayout[0]);
    EXPECT_EQ(TEXTURE_STATUS_OK, GetTextureStatusFlags(m_Context, handle));

    ASSERT_TRUE(UploadTextureAndWait(m_Context, m_Jobs, handle, params));
    EXPECT_EQ(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, texture->m_ImageLayout[0]);
    EXPECT_EQ(TEXTURE_STATUS_OK, GetTextureStatusFlags(m_Context, handle));
    DeleteTexture(m_Context, handle);
    DrawFrame();
}

// A failed pre-frame submission must leave the slot fence signaled and the queued copies available for retry.
TEST_F(VulkanWindowResizeTest, FailedPendingUploadBatchCanRetry)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    HVertexBuffer buffer = NewVertexBuffer(m_Context, 16, 0, BUFFER_USAGE_STATIC_DRAW);
    DrawFrame();
    for (uint32_t i = 0; i < PENDING_BUFFER_UPLOAD_COPY_LIMIT; ++i)
    {
        SetVertexBufferSubData(buffer, 0, sizeof(i), &i);
    }

    FrameResource& slot = context->m_FrameResources[context->m_CurrentFrameInFlight];
    VkFence original = slot.m_SubmitFence;
    context->m_BaseContext.m_VerifyGraphicsCalls = 0;
    PFN_vkCreateFence create_fence = vkCreateFence;
    vkCreateFence = FailFenceCreation;
    SetVertexBufferSubData(buffer, 4, 4, 0);
    vkCreateFence = create_fence;
    ASSERT_EQ(original, slot.m_SubmitFence);
    ASSERT_EQ(VK_SUCCESS, vkGetFenceStatus(context->m_LogicalDevice.m_Device, original));
    ASSERT_EQ(PENDING_BUFFER_UPLOAD_COPY_LIMIT, context->m_PendingBufferUploads.Size());
    SetVertexBufferSubData(buffer, 4, 4, 0);
    ASSERT_EQ(1u, context->m_PendingBufferUploads.Size());
    DrawFrame();
    DeleteVertexBuffer(buffer);
}

// Failed acquisition at zero extent must skip rendering and preserve queued uploads until the swapchain recovers.
TEST_F(VulkanWindowResizeTest, OutOfDateAcquireAtZeroExtentSkipsRenderingAndRecovers)
{
    DrawFrame();
    VulkanContext* context = (VulkanContext*) m_Context;
    const uint32_t frame_slot = context->m_CurrentFrameInFlight;
    VkFence submit_fence = context->m_FrameResources[frame_slot].m_SubmitFence;
    VulkanRenderTarget* rt = GetAssetFromContainer<VulkanRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_MainRenderTarget);
    HVertexBuffer buffer = NewVertexBuffer(m_Context, 16, 0, BUFFER_USAGE_STATIC_DRAW);
    ASSERT_NE((HVertexBuffer)0, buffer);
    ASSERT_EQ(1u, context->m_PendingBufferUploads.Size());

    g_ZeroSurfaceExtent = true;
    g_AcquireOutOfDate = true;
    for (uint32_t i = 0; i < 2; ++i)
    {
        BeginFrame(m_Context);
        ASSERT_FALSE(context->m_FrameBegun);
        // The game can keep streaming geometry while acquisition is stalled.
        for (uint32_t write = 0; write < 64; ++write)
        {
            SetVertexBufferData(buffer, 16, 0, BUFFER_USAGE_STATIC_DRAW);
            SetVertexBufferSubData(buffer, 4, sizeof(write), &write);
        }

        EXPECT_EQ(16u, context->m_PendingBufferUploadBytes);
        EXPECT_TRUE(context->m_SwapChainNeedsRecheck);
        EXPECT_TRUE(context->m_SwapChainNeedsRebuild);
        EXPECT_EQ(0u, g_SwapchainCreations);
        EXPECT_EQ(2u, g_Acquisitions);
        EXPECT_EQ(VK_NULL_HANDLE, VulkanGetCurrentFrameCommandBuffer(m_Context));

        // The engine still submits render commands after BeginFrame returns.
        // No program is needed: skipped commands must return before draw/compute setup.
        SetRenderTarget(m_Context, 0, RenderTargetBindingParams());
        Clear(m_Context, BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT, 31, 73, 149, 255, 1.0f, 0);
        Clear(m_Context, BUFFER_TYPE_COLOR0_BIT, 149, 73, 31, 255, 1.0f, 0);
        Draw(m_Context, PRIMITIVE_TRIANGLES, 0, 3, 1);
        DrawElements(m_Context, PRIMITIVE_TRIANGLES, 0, 3, TYPE_UNSIGNED_SHORT, 0, 1);
        DispatchCompute(m_Context, 1, 1, 1);
        Flip(m_Context);

        EXPECT_FALSE(context->m_RenderTargetBound);
        EXPECT_FALSE(rt->m_HasPendingClearColor);
        EXPECT_FALSE(rt->m_HasPendingClearDepth);
        EXPECT_EQ(frame_slot, context->m_CurrentFrameInFlight);
        EXPECT_EQ(1u, context->m_PendingBufferUploads.Size());
        ASSERT_EQ(VK_SUCCESS, vkGetFenceStatus(context->m_LogicalDevice.m_Device, submit_fence));
    }

    // Keep the original window size: OUT_OF_DATE must force a rebuild even at the same extent.
    g_ZeroSurfaceExtent = false;
    BeginFrame(m_Context);
    ASSERT_TRUE(context->m_FrameBegun);
    EXPECT_NE(VK_NULL_HANDLE, VulkanGetCurrentFrameCommandBuffer(m_Context));
    EXPECT_FALSE(context->m_SwapChainNeedsRecheck);
    EXPECT_EQ(1u, g_SwapchainCreations);
    EXPECT_TRUE(context->m_PendingBufferUploads.Empty());
    EXPECT_EQ(VK_NOT_READY, vkGetFenceStatus(context->m_LogicalDevice.m_Device, submit_fence));
    Clear(m_Context, BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT, 31, 73, 149, 255, 1.0f, 0);
    Flip(m_Context);
    EXPECT_EQ(VK_NULL_HANDLE, VulkanGetCurrentFrameCommandBuffer(m_Context));
    EXPECT_EQ((frame_slot + 1) % context->m_NumFramesInFlight, context->m_CurrentFrameInFlight);
    DeleteVertexBuffer(buffer);

    DrawFrame();
    EXPECT_EQ((frame_slot + 2) % context->m_NumFramesInFlight, context->m_CurrentFrameInFlight);
    EXPECT_EQ(1u, g_SwapchainCreations);
}

// Observing zero surface dimensions must skip acquisition entirely and leave the frame fence signaled.
// Extensions holding the previous texture must see an unavailable image until the next successful acquire.
TEST_F(VulkanWindowResizeTest, ZeroSurfaceExtentSkipsAcquisition)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    EXPECT_EQ((HTexture)0, VulkanGetActiveSwapChainTexture(m_Context));
    BeginFrame(m_Context);
    HTexture previous_texture = VulkanGetActiveSwapChainTexture(m_Context);
    ASSERT_NE((HTexture)0, previous_texture);
    ASSERT_NE(VK_NULL_HANDLE, VulkanGetImage(m_Context, previous_texture));
    ASSERT_NE(VK_NULL_HANDLE, VulkanGetImageView(m_Context, previous_texture));
    Flip(m_Context);
    EXPECT_EQ((HTexture)0, VulkanGetActiveSwapChainTexture(m_Context));
    context->m_SwapChainNeedsRecheck = 1;
    g_ZeroSurfaceExtent = true;
    for (uint32_t i = 0; i < 2; ++i)
    {
        DrawFrame();
        EXPECT_FALSE(context->m_FrameBegun);
        EXPECT_EQ(1u, g_Acquisitions);
        EXPECT_EQ(0u, g_SwapchainCreations);
        EXPECT_EQ((HTexture)0, VulkanGetActiveSwapChainTexture(m_Context));
        EXPECT_EQ(VK_NULL_HANDLE, VulkanGetImage(m_Context, previous_texture));
        EXPECT_EQ(VK_NULL_HANDLE, VulkanGetImageView(m_Context, previous_texture));
        ASSERT_EQ(VK_SUCCESS, vkGetFenceStatus(context->m_LogicalDevice.m_Device, context->m_FrameResources[context->m_CurrentFrameInFlight].m_SubmitFence));
    }

    g_ZeroSurfaceExtent = false;
    BeginFrame(m_Context);
    HTexture active_texture = VulkanGetActiveSwapChainTexture(m_Context);
    ASSERT_NE((HTexture)0, active_texture);
    EXPECT_NE(VK_NULL_HANDLE, VulkanGetImage(m_Context, active_texture));
    EXPECT_NE(VK_NULL_HANDLE, VulkanGetImageView(m_Context, active_texture));
    Flip(m_Context);
    EXPECT_EQ(2u, g_Acquisitions);
    EXPECT_EQ(0u, g_SwapchainCreations);
}

// Unspecified current extent with a zero maximum must also defer both rebuilding and acquisition.
TEST_F(VulkanWindowResizeTest, ZeroMaximumExtentSkipsAcquisition)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    context->m_SwapChainNeedsRecheck = 1;
    g_OverrideMaximumExtent = true;
    EXPECT_EQ(VK_NOT_READY, EnsureSwapChainReady(context));
    DrawFrame();
    EXPECT_EQ(0u, g_Acquisitions);
    EXPECT_EQ(0u, g_SwapchainCreations);
    g_OverrideMaximumExtent = false;
    DrawFrame();
    EXPECT_EQ(1u, g_Acquisitions);
}

// A present-only out-of-date error must force rebuilding at the same extent after any deferred frames.
TEST_F(VulkanWindowResizeTest, OutOfDatePresentPersistsThroughZeroExtent)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    vkQueuePresentKHR = PresentOutOfDate;
    DrawFrame();
    EXPECT_TRUE(context->m_SwapChainNeedsRebuild);
    g_ZeroSurfaceExtent = true;
    DrawFrame();
    DrawFrame();
    EXPECT_TRUE(context->m_SwapChainNeedsRebuild);
    EXPECT_EQ(1u, g_Acquisitions);
    EXPECT_EQ(0u, g_SwapchainCreations);
    g_ZeroSurfaceExtent = false;
    DrawFrame();
    EXPECT_FALSE(context->m_SwapChainNeedsRebuild);
    EXPECT_EQ(2u, g_Acquisitions);
    EXPECT_EQ(1u, g_SwapchainCreations);
    DrawFrame();
    EXPECT_EQ(1u, g_SwapchainCreations);
}

// Explicit resizes must preserve the current swapchain while the surface is zero-sized and recover at the requested size.
TEST_F(VulkanWindowResizeTest, ExplicitResizeDefersAtZeroExtent)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    const VkSwapchainKHR original = context->m_SwapChain->m_SwapChain;
    g_ZeroSurfaceExtent = true;
    ResizeWindow(m_Context, 480, 320);
    WaitForResize(480, 320);
    EXPECT_EQ(original, context->m_SwapChain->m_SwapChain);
    EXPECT_EQ(0u, g_SwapchainCreations);
    DrawFrame();
    EXPECT_EQ(0u, g_Acquisitions);
    EXPECT_EQ(original, context->m_SwapChain->m_SwapChain);
    g_ZeroSurfaceExtent = false;
    DrawFrame();
    CheckSize(480, 320);
    EXPECT_EQ(1u, g_SwapchainCreations);
    EXPECT_EQ(1u, g_Acquisitions);
}

// Explicitly requesting the existing window size must not recreate matching swapchain resources.
TEST_F(VulkanWindowResizeTest, ExplicitResizeKeepsMatchingSwapchain)
{
    ResizeWindow(m_Context, GetWindowWidth(m_Context), GetWindowHeight(m_Context));
    DrawFrame();
    EXPECT_EQ(0u, g_SwapchainCreations);
    EXPECT_EQ(1u, g_Acquisitions);
}

// Resizing during a frame must leave its acquired image alive until Flip and apply the resize on the next frame.
TEST_F(VulkanWindowResizeTest, ExplicitResizeDuringFrameDefersRecreation)
{
    BeginFrame(m_Context);
    ResizeWindow(m_Context, 480, 320);
    WaitForResize(480, 320);
    EXPECT_EQ(0u, g_SwapchainCreations);
    Clear(m_Context, BUFFER_TYPE_COLOR0_BIT, 31, 73, 149, 255, 1.0f, 0);
    Flip(m_Context);
    DrawFrame();
    CheckSize(480, 320);
    EXPECT_EQ(1u, g_SwapchainCreations);
}

// Repeated surface loss during creation must replace each lost surface before retrying.
TEST_F(VulkanWindowResizeTest, SwapchainCreationFailureStopsRendering)
{
    g_SwapchainCreationResult = VK_ERROR_SURFACE_LOST_KHR;
    CheckRecreationFailure(VK_ERROR_SURFACE_LOST_KHR);
    EXPECT_EQ(0u, g_ImageViewCreations);
    EXPECT_EQ(0u, g_ImageCreations);
    EXPECT_EQ(0u, g_FramebufferCreations);
    EXPECT_EQ(1u, g_DestroyedLostSurfaces);
    CheckRecreationRecovery();
    EXPECT_EQ(2u, g_DestroyedLostSurfaces);
}

// A lost surface reported by capability queries, acquisition, or presentation must be replaced before the next acquire.
TEST_F(VulkanWindowResizeTest, LostSurfaceReplacedBeforeRendering)
{
    VulkanContext* context = (VulkanContext*) m_Context;

    g_LostSurface = context->m_WindowSurface;
    context->m_SwapChainNeedsRecheck = 1;
    EXPECT_EQ(VK_ERROR_SURFACE_LOST_KHR, EnsureSwapChainReady(context));
    DrawFrame();
    ASSERT_EQ(1u, g_DestroyedLostSurfaces);
    ASSERT_EQ(1u, g_Acquisitions);

    g_LostSurface = context->m_WindowSurface;
    vkAcquireNextImageKHR = AcquireSurfaceLost;
    BeginFrame(m_Context);
    EXPECT_FALSE(context->m_FrameBegun);
    vkAcquireNextImageKHR = AcquireNextImage;
    DrawFrame();
    ASSERT_EQ(2u, g_DestroyedLostSurfaces);
    ASSERT_EQ(2u, g_Acquisitions);

    BeginFrame(m_Context);
    ASSERT_TRUE(context->m_FrameBegun);
    g_LostSurface = context->m_WindowSurface;
    vkQueuePresentKHR = PresentSurfaceLost;
    Flip(m_Context);
    DrawFrame();
    EXPECT_EQ(3u, g_DestroyedLostSurfaces);
    EXPECT_EQ(4u, g_Acquisitions);
    EXPECT_EQ(3u, g_SwapchainCreations);
}

// Partially created swapchain image views must be cleaned up before retrying or creating dependent depth/framebuffers.
TEST_F(VulkanWindowResizeTest, ImageViewCreationFailureCleansPartialResources)
{
    g_FailImageViewCreation = true;
    CheckRecreationFailure(VK_ERROR_OUT_OF_DEVICE_MEMORY);
    EXPECT_EQ(4u, g_ImageViewCreations);
    EXPECT_EQ(0u, g_ImageCreations);
    EXPECT_EQ(0u, g_FramebufferCreations);
    CheckRecreationRecovery();
}

// Failed depth-image creation must discard the replacement swapchain without attempting to create framebuffers.
TEST_F(VulkanWindowResizeTest, DepthCreationFailureStopsFramebufferCreation)
{
    g_FailImageCreation = true;
    CheckRecreationFailure(VK_ERROR_OUT_OF_DEVICE_MEMORY);
    EXPECT_EQ(2u, g_ImageCreations);
    EXPECT_EQ(0u, g_FramebufferCreations);
    CheckRecreationRecovery();
}

// A failure after one successful framebuffer must release partial resources and keep recreation pending until recovery.
TEST_F(VulkanWindowResizeTest, FramebufferCreationFailureCleansPartialResources)
{
    g_FailFramebufferCreation = true;
    CheckRecreationFailure(VK_ERROR_OUT_OF_DEVICE_MEMORY);
    EXPECT_EQ(4u, g_FramebufferCreations);
    CheckRecreationRecovery();
}

// Closing the context after a failed rebuild must safely handle the already-cleaned partial resources.
TEST_F(VulkanWindowResizeTest, FailedRecreationCanCloseWithoutRecovery)
{
    g_FailFramebufferCreation = true;
    CheckRecreationFailure(VK_ERROR_OUT_OF_DEVICE_MEMORY);
}

// A stable native size that clamps to the current swapchain needs only one query until a recheck is requested.
TEST_F(VulkanWindowResizeTest, StableClampedWindowSkipsSurfaceQuery)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    g_OverrideMaximumExtent = true;
    g_MaximumExtent = context->m_SwapChain->m_ImageExtent;
    // High DPI can make the initial drawable larger than the requested window size.
    // Exceed the simulated limit on both axes so the clamped extent stays unchanged.
    const VkExtent2D oversized = { g_MaximumExtent.width + 32, g_MaximumExtent.height + 32 };
    dmPlatform::SetWindowSize(m_Window, oversized.width, oversized.height);
    WaitForResize(oversized.width, oversized.height);

    for (uint32_t i = 0; i < 4; ++i)
    {
        ASSERT_EQ(VK_SUCCESS, EnsureSwapChainReady(context));
    }

    EXPECT_EQ(1u, g_SurfaceQueries);
    EXPECT_EQ(0u, g_SwapchainCreations);

    context->m_SwapChainNeedsRecheck = 1;
    ASSERT_EQ(VK_SUCCESS, EnsureSwapChainReady(context));
    EXPECT_EQ(2u, g_SurfaceQueries);
    EXPECT_EQ(0u, g_SwapchainCreations);

    // A new native size must trigger a check and be remembered after a successful rebuild.
    g_OverrideMaximumExtent = false;
    const VkExtent2D resized = { oversized.width + 32, oversized.height + 32 };
    dmPlatform::SetWindowSize(m_Window, resized.width, resized.height);
    WaitForResize(resized.width, resized.height);
    ASSERT_EQ(VK_SUCCESS, EnsureSwapChainReady(context));
    EXPECT_EQ(3u, g_SurfaceQueries);
    EXPECT_EQ(1u, g_SwapchainCreations);
    CheckSize(resized.width, resized.height);
    ASSERT_EQ(VK_SUCCESS, EnsureSwapChainReady(context));
    EXPECT_EQ(3u, g_SurfaceQueries);
}

// A failed surface query must stop acquisition, retain the old resources, and retry after the query recovers.
TEST_F(VulkanWindowResizeTest, SurfaceQueryFailureDefersRendering)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    const VkSwapchainKHR original = context->m_SwapChain->m_SwapChain;
    context->m_SwapChainNeedsRecheck = 1;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR = FailSurfaceQueryOnce;
    DrawFrame();
    EXPECT_EQ(0u, g_Acquisitions);
    EXPECT_TRUE(context->m_SwapChainNeedsRecheck);
    EXPECT_EQ(original, context->m_SwapChain->m_SwapChain);
    DrawFrame();
    EXPECT_EQ(1u, g_Acquisitions);
    EXPECT_FALSE(context->m_SwapChainNeedsRecheck);
    EXPECT_EQ(0u, g_SwapchainCreations);
}

static VkResult FailSurfaceReplacement(void*)
{
    return VK_ERROR_SURFACE_LOST_KHR;
}

// Native surface-replacement callbacks must propagate errors and leave resources safe for retry and teardown.
TEST_F(VulkanWindowResizeTest, SurfaceReplacementFailureStopsRecreation)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    context->m_BaseContext.m_VerifyGraphicsCalls = 0;
    uint32_t width = GetWindowWidth(m_Context);
    uint32_t height = GetWindowHeight(m_Context);
    EXPECT_EQ(VK_ERROR_SURFACE_LOST_KHR, RecreateSwapChainResources(context, &width, &height, FailSurfaceReplacement, 0));
    EXPECT_EQ(VK_NULL_HANDLE, context->m_SwapChain->m_SwapChain);
    EXPECT_TRUE(context->m_SwapChainNeedsRebuild);
    EXPECT_EQ(0u, g_SwapchainCreations);
    EXPECT_EQ(0u, g_FramebufferCreations);
    DrawFrame();
    EXPECT_EQ(1u, g_SwapchainCreations);
    EXPECT_EQ(1u, g_Acquisitions);
}

// A suboptimal acquire still begins the frame. Defer recreation at zero extent and rebuild once at the new size.
TEST_F(VulkanWindowResizeTest, SuboptimalAcquireDefersRebuild)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    vkAcquireNextImageKHR = AcquireSuboptimal;
    BeginFrame(m_Context);
    EXPECT_TRUE(context->m_FrameBegun);
    EXPECT_TRUE(context->m_SwapChainNeedsRecheck);
    EXPECT_EQ(0u, g_SwapchainCreations);
    Flip(m_Context);

    g_ZeroSurfaceExtent = true;
    DrawFrame();
    EXPECT_TRUE(context->m_SwapChainNeedsRecheck);
    EXPECT_EQ(0u, g_SwapchainCreations);

    g_ZeroSurfaceExtent = false;
    dmPlatform::SetWindowSize(m_Window, 480, 320);
    WaitForResize(480, 320);
    DrawFrame();
    CheckSize(480, 320);
    EXPECT_EQ(1u, g_SwapchainCreations);
    DrawFrame();
    EXPECT_FALSE(context->m_SwapChainNeedsRecheck);
    EXPECT_EQ(1u, g_SwapchainCreations);
}

// A suboptimal present schedules a recheck. Repeated reports at the same size must not recreate the swap chain.
TEST_F(VulkanWindowResizeTest, SuboptimalPresentKeepsMatchingSwapchain)
{
    VulkanContext* context = (VulkanContext*) m_Context;
    for (uint32_t i = 0; i < 2; ++i)
    {
        vkQueuePresentKHR = PresentSuboptimal;
        DrawFrame();
        EXPECT_TRUE(context->m_SwapChainNeedsRecheck);
        EXPECT_EQ(0u, g_SwapchainCreations);
    }

    DrawFrame();
    EXPECT_FALSE(context->m_SwapChainNeedsRecheck);
    EXPECT_EQ(0u, g_SwapchainCreations);
}
#endif

#if defined(DM_TEST_WINDOW_DX12)
// A rejected swap chain must leave graphics free to try another adapter even with verification enabled.
TEST(DX12Window, SwapChainFailureWithVerification)
{
    ContextParams params = {};
    params.m_Window = dmPlatform::NewWindow();
    ASSERT_NE((HWindow)0, params.m_Window);
    params.m_VerifyGraphicsCalls = 1;

    // The window has no HWND yet, so the platform rejects the swap chain.
    EXPECT_EQ((HContext)0, NewContext(params));
    EXPECT_EQ((HContext)0, GetInstalledContext());
    dmPlatform::DeleteWindow(params.m_Window);
}

// Alt+Enter must leave the swap chain windowed so the game can handle fullscreen itself.
TEST_F(WindowResizeTest, AltEnterKeepsSwapChainWindowed)
{
    dmPlatform::ShowWindow(m_Window);
    HWND window = dmPlatform::GetWindowsHWND(m_Window);
    const UINT key_flags = KF_ALTDOWN | MapVirtualKeyW(VK_RETURN, MAPVK_VK_TO_VSC);
    ASSERT_TRUE(PostMessageW(window, WM_SYSKEYDOWN, VK_RETURN, MAKELPARAM(1, key_flags)));
    ASSERT_TRUE(PostMessageW(window, WM_SYSKEYUP, VK_RETURN, MAKELPARAM(1, key_flags | KF_REPEAT | KF_UP)));
    dmPlatform::PollEvents(m_Window);

    DX12Context* context = (DX12Context*) m_Context;
    BOOL fullscreen;
    ASSERT_EQ(S_OK, context->m_SwapChain->GetFullscreenState(&fullscreen, 0));
    ASSERT_FALSE(fullscreen);
    DrawFrame();
}

struct MinimizedDX12Test : public WindowResizeTest
{
    void SetUp()
    {
        OpenWindowAndContext(true, 320, 240);
    }

};

// A game started minimized must render a frame and resize its attachments when the window is restored.
TEST_F(MinimizedDX12Test, DrawBeforeAndAfterRestore)
{
    DX12Context* context = (DX12Context*)m_Context;
    EXPECT_GT(context->m_BackBufferWidth, 0u);
    EXPECT_GT(context->m_BackBufferHeight, 0u);
    DrawFrame();

    ::ShowWindow(dmPlatform::GetWindowsHWND(m_Window), SW_RESTORE);
    dmPlatform::PollEvents(m_Window);
    DrawFrame();
    uint32_t width = dmPlatform::GetWindowWidth(m_Window);
    uint32_t height = dmPlatform::GetWindowHeight(m_Window);
    ASSERT_GT(width, 0u);
    ASSERT_GT(height, 0u);
    CheckSize(width, height);
}

// Verifies native DX12 contexts expose storage buffers and can allocate the
// 12 MiB buffer from issue #13694 through the public API.
TEST_F(WindowResizeTest, StorageBufferCapabilityAndAllocation)
{
    ASSERT_TRUE(IsContextFeatureSupported(m_Context, CONTEXT_FEATURE_STORAGE_BUFFER));

    const uint32_t size = 12 * 1024 * 1024;
    HStorageBuffer buffer = NewStorageBuffer(m_Context, size, 0, BUFFER_USAGE_DYNAMIC_DRAW);
    ASSERT_NE((HStorageBuffer)0, buffer);
    ASSERT_EQ(size, GetStorageBufferSize(m_Context, buffer));
    DeleteStorageBuffer(m_Context, buffer);
}

// Verify DX12 readback uses the replacement swap-chain bounds and origin before Flip.
TEST_F(WindowResizeTest, ResizeDuringFrame)
{
    BeginFrame(m_Context);
    SetRenderTarget(m_Context, 0, RenderTargetBindingParams());
    Clear(m_Context, BUFFER_TYPE_COLOR0_BIT, 31, 73, 149, 255, 1.0f, 0);
    ResizeWindow(m_Context, 480, 320);
    CheckSize(480, 320);
    Clear(m_Context, BUFFER_TYPE_COLOR0_BIT, 149, 73, 31, 255, 1.0f, 0);

    const TextureInfo info = GetTextureInfo(m_Context, DM_TEXTURE_BACKBUFFER);
    ASSERT_EQ(480u, info.m_Width);
    ASSERT_EQ(320u, info.m_Height);

    // Mark the new bottom-left texel so using the old height to invert Y fails.
    DX12Context* context = (DX12Context*) m_Context;
    const D3D12_RECT bottom_left = { 0, 319, 1, 320 };
    const float red[] = { 1.0f, 0.0f, 0.0f, 1.0f };
    context->m_CommandList->ClearRenderTargetView(context->m_RtvHandle, red, 1, &bottom_left);

    ReadbackParams region;
    region.m_Width = region.m_Height = 1;
    region.m_X = 479;
    region.m_Y = 319;
    uint8_t pixel[4];
    ASSERT_EQ(RESULT_OK, ReadTexture(m_Context, DM_TEXTURE_BACKBUFFER, region, pixel, sizeof(pixel)));
    const uint8_t clear_bgra[] = { 31, 73, 149, 255 };
    ASSERT_EQ(0, memcmp(clear_bgra, pixel, sizeof(pixel)));

    region.m_X = region.m_Y = 0;
    ASSERT_EQ(RESULT_OK, ReadTexture(m_Context, DM_TEXTURE_BACKBUFFER, region, pixel, sizeof(pixel)));
    const uint8_t red_bgra[] = { 0, 0, 255, 255 };
    ASSERT_EQ(0, memcmp(red_bgra, pixel, sizeof(pixel)));
    Flip(m_Context);
    DrawFrame();
    CheckSize(480, 320);
}
#endif

int main(int argc, char** argv)
{
    TestMainPlatformInit();
#if defined(DM_TEST_WINDOW_DX12)
    GraphicsAdapterDX12();
    AdapterFamily family = ADAPTER_FAMILY_DIRECTX;
#else
    GraphicsAdapterVulkan();
    AdapterFamily family = ADAPTER_FAMILY_VULKAN;
#endif
    if (InstallAdapter(family) != RESULT_OK || GetInstalledAdapterFamily() != family)
    {
        return 1;
    }
    jc_test_init(&argc, argv);
    int result = jc_test_run_all();
    Finalize();
    return result;
}
