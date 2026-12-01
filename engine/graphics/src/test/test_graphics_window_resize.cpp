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
#include <platform/window.hpp>
#include "graphics.h"
#if defined(DM_PLATFORM_WINDOWS)
#include <platform/platform_window_win32.h>
#endif
#if defined(DM_TEST_WINDOW_DX12)
#include "dx12/graphics_dx12_private.h"
extern "C" void GraphicsAdapterDX12();
#else
#include "vulkan_depth_test.h"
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

    static void OnResize(void* user_data, uint32_t width, uint32_t height)
    {
        WindowResizeTest* test = (WindowResizeTest*) user_data;
        ++test->m_CallbackCount;
        test->m_CallbackWidth = width;
        test->m_CallbackHeight = height;
    }

    void OpenWindowAndContext(bool minimized)
    {
        m_CallbackCount = 0;
        m_CallbackWidth = m_CallbackHeight = 0;
        m_Window = dmPlatform::NewWindow();
        WindowCreateParams params;
        WindowCreateParamsInitialize(&params);
        params.m_Width = 320;
        params.m_Height = 240;
        params.m_Title = "Window resize regression";
        params.m_Hidden = 1;
        params.m_FocusOnShow = 0;
        params.m_Samples = 1;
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
        OpenWindowAndContext(false);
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

// Keeps the separate SetWindowSize contract intact when sharing resize code.
TEST_F(WindowResizeTest, SetWindowSizeUpdatesLogicalSize)
{
    SetWindowSize(m_Context, 480, 320);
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
#endif

#if defined(DM_TEST_WINDOW_DX12)
struct MinimizedDX12Test : public WindowResizeTest
{
    void SetUp()
    {
        OpenWindowAndContext(true);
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

// Guards DX12's swap-chain recreation while commands for a frame are recorded.
TEST_F(WindowResizeTest, ResizeDuringFrame)
{
    BeginFrame(m_Context);
    SetRenderTarget(m_Context, 0, RenderTargetBindingParams());
    Clear(m_Context, BUFFER_TYPE_COLOR0_BIT, 31, 73, 149, 255, 1.0f, 0);
    ResizeWindow(m_Context, 480, 320);
    CheckSize(480, 320);
    Clear(m_Context, BUFFER_TYPE_COLOR0_BIT, 149, 73, 31, 255, 1.0f, 0);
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
