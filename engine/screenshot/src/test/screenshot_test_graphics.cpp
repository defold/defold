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

#include "screenshot_test_graphics.h"
#include <engine.h>
#include <graphics_adapter.h>
#include <graphics_private.h>

namespace dmEngine
{
    // The test host registers its completed frame counter in place of a full engine.
    uint32_t GetFrameCount(HEngine engine)
    {
        return *(const uint32_t*)engine;
    }

}

namespace dmScreenshotTest
{
    static dmGraphics::GraphicsContext g_Graphics;
    static HWindow g_Window;
    static bool g_ReadFailure;
    static bool g_Noise;

    static dmGraphics::Texture g_Texture;
    static dmGraphics::HTexture g_TextureHandle;
    static dmGraphics::RenderTarget g_Target;
    static dmGraphics::HRenderTarget g_TargetHandle;

    // Distinct sizes and channel values expose reads from the wrong target or row.
    static dmGraphics::Result ReadbackPixels(dmGraphics::HContext, const dmGraphics::PixelReadback& read, void* buffer)
    {
        const dmGraphics::ReadbackParams& region = read.m_Params;
        const bool target = read.m_Texture != 0;
        uint32_t size = read.m_RowSize * region.m_Height;
        uint32_t width = target ? g_Texture.m_Width : 5;
        uint32_t height = target ? g_Texture.m_Height : 3;
        if (g_ReadFailure || (target && read.m_Texture != g_TextureHandle) || region.m_X || region.m_Y ||
            region.m_Width != width || region.m_Height != height || size != width * height * 4)
        {
            return dmGraphics::RESULT_ERROR;
        }

        uint8_t* pixel = (uint8_t*)buffer;
        if (target && g_Noise)
        {
            uint32_t seed = 42;
            for (uint32_t i = 0; i < size; ++i)
            {
                seed = seed * 1664525u + 1013904223u;
                pixel[i] = (uint8_t)(seed >> 24);
            }

            return dmGraphics::RESULT_OK;
        }

        for (uint32_t row = 0; row < height; ++row)
        {
            for (uint32_t col = 0; col < width; ++col, pixel += 4)
            {
                pixel[0] = target ? 91 : 44;
                pixel[1] = (uint8_t)(20 + (target ? height - 1 - row : row));
                pixel[2] = (uint8_t)(10 + col);
                pixel[3] = 183;
            }
        }

        const dmGraphics::PixelReadbackLayout layout = dmGraphics::GetReadbackLayout(read, dmGraphics::TEXTURE_FORMAT_BGRA8U, 1, 1);
        dmGraphics::CopyReadback(read, layout, buffer, buffer);
        return dmGraphics::RESULT_OK;
    }

    static bool IsSupported()
    {
        return true;
    }

    static dmGraphics::HContext GetContext()
    {
        return &g_Graphics;
    }

    static HWindow GetWindow(dmGraphics::HContext)
    {
        return g_Window;
    }

    static dmGraphics::GraphicsAdapterFunctionTable RegisterFunctions()
    {
        dmGraphics::GraphicsAdapterFunctionTable table = {};
        table.m_ReadbackPixels = ReadbackPixels;
        table.m_GetWindow = GetWindow;
        return table;
    }

    bool OpenGraphics()
    {
        WindowCreateParams window_params;
        WindowCreateParamsInitialize(&window_params);
        window_params.m_Width = 5;
        window_params.m_Height = 3;
        g_Window = WindowNew();
        if (WindowOpen(g_Window, &window_params) != WINDOW_RESULT_OK)
        {
            return false;
        }

        // Emulate Metal's opposite window and offscreen row orders on every test host.
        static dmGraphics::GraphicsAdapter adapter(dmGraphics::ADAPTER_FAMILY_METAL);
        dmGraphics::RegisterGraphicsAdapter(&adapter, IsSupported, RegisterFunctions, GetContext, 0);
        dmGraphics::InstallAdapter(dmGraphics::ADAPTER_FAMILY_METAL);
        dmGraphics::SetContextFeatureSupported(&g_Graphics, dmGraphics::CONTEXT_FEATURE_BACKBUFFER_READBACK);

        g_Graphics.m_Window = g_Window;
        g_Target.m_TextureType = dmGraphics::TEXTURE_TYPE_2D;
        g_Texture.m_Type = dmGraphics::TEXTURE_TYPE_2D;
        g_Texture.m_Width = 3;
        g_Texture.m_Height = 2;
        g_Texture.m_Depth = 1;
        g_Texture.m_PageCount = 1;
        g_Texture.m_MipMapCount = 1;
        SetTargetColor(true, dmGraphics::TEXTURE_FORMAT_RGBA, dmGraphics::TEXTURE_USAGE_FLAG_SAMPLE);
        g_TargetHandle = dmGraphics::StoreAssetInContainer(g_Graphics.m_AssetHandleContainer, &g_Target, dmGraphics::ASSET_TYPE_RENDER_TARGET);
        return true;
    }

    dmGraphics::HRenderTarget GetTarget()
    {
        return g_TargetHandle;
    }

    void ResizeTarget(uint32_t width, uint32_t height, bool noise)
    {
        g_Noise = noise;
        g_Texture.m_Width = width;
        g_Texture.m_Height = height;
    }

    void SetTargetColor(bool attached, dmGraphics::TextureFormat format, uint8_t usage)
    {
        // Replace COLOR0 without replacing the target so delayed captures must resolve it again.
        if (g_TextureHandle)
        {
            g_Graphics.m_AssetHandleContainer.Release(dmGraphics::GetOpaqueHandle(g_TextureHandle));
        }

        g_TextureHandle = dmGraphics::StoreAssetInContainer(g_Graphics.m_AssetHandleContainer, &g_Texture, dmGraphics::ASSET_TYPE_TEXTURE);
        g_Target.m_BufferTypes = attached ? dmGraphics::BUFFER_TYPE_COLOR0_BIT : 0;
        g_Target.m_TextureColor[0] = attached ? g_TextureHandle : 0;
        g_Texture.m_Format = format;
        g_Texture.m_UsageHintFlags = usage;
    }

    void DeleteTarget()
    {
        g_Graphics.m_AssetHandleContainer.Release(dmGraphics::GetOpaqueHandle(g_TargetHandle));
        g_TargetHandle = 0;
    }

    void SetReadback(bool supported, bool fail)
    {
        g_Graphics.m_ContextFeatureSupport = 0;
        if (supported)
        {
            dmGraphics::SetContextFeatureSupported(&g_Graphics, dmGraphics::CONTEXT_FEATURE_BACKBUFFER_READBACK);
        }

        g_ReadFailure = fail;
    }

    void CloseGraphics()
    {
        if (g_TargetHandle)
        {
            DeleteTarget();
        }

        g_Graphics.m_AssetHandleContainer.Release(dmGraphics::GetOpaqueHandle(g_TextureHandle));
        g_TextureHandle = 0;
        WindowClose(g_Window);
        WindowDelete(g_Window);
    }

}
