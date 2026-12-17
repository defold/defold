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

#ifndef DM_FONT_TEST_GRAPHICS_H
#define DM_FONT_TEST_GRAPHICS_H

#include <ddf/ddf.h>
#include <dlib/array.h>
#include <dlib/log.h>
#include <graphics/graphics.h>
#include <platform/window.hpp>

static inline WindowsGraphicsApi GetFontTestGraphicsApi()
{
    return dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_DIRECTX ? WINDOW_GRAPHICS_API_DIRECTX : WINDOW_GRAPHICS_API_OPENGL;
}

static inline const char* GetFontTestBackend()
{
    return GetFontTestGraphicsApi() == WINDOW_GRAPHICS_API_DIRECTX ? "dx12" : "opengl";
}

// Window clips use a top-left origin. Only OpenGL needs a bottom-left scissor.
static inline int32_t GetFontTestScissorY(WindowsGraphicsApi api, int32_t window_height, int32_t top, int32_t bottom)
{
    return api == WINDOW_GRAPHICS_API_OPENGL ? window_height - bottom : top;
}

static inline dmGraphics::HProgram NewFontTestProgram(dmGraphics::HContext context, const uint8_t* data, uint32_t size)
{
    dmGraphics::ShaderDesc* desc = 0;
    if (dmDDF::LoadMessage(data, size, &desc) != dmDDF::RESULT_OK)
    {
        dmLogError("Failed to load compiled font shader");
        return 0;
    }

    char error[1024] = {};
    dmGraphics::HProgram program = dmGraphics::NewProgram(context, desc, error, sizeof(error));
    dmDDF::FreeMessage(desc);
    if (!program)
    {
        dmLogError("Failed to create font program: %s", error);
    }

    return program;
}

static inline dmVMath::Matrix4 GetFontTestProjection(uint32_t width, uint32_t height)
{
    // Spatial paths cross z = 0. Center them in the [0, 1] clip depth shared by both adapters.
    dmVMath::Matrix4 projection = dmVMath::Matrix4::orthographic(0, width, 0, height, -1024, 1024);
    projection.setElem(3, 2, 0.5f);
    return projection;
}

static inline void SetFontTestProjection(dmGraphics::HContext context, dmGraphics::HProgram program, uint32_t width, uint32_t height)
{
    dmVMath::Matrix4 projection = GetFontTestProjection(width, height);
    dmGraphics::SetConstantM4(context, &projection, 1, dmGraphics::FindUniformLocation(program, "view_proj"));
}

static inline dmGraphics::HRenderTarget NewFontTestRenderTarget(dmGraphics::HContext context, uint32_t width, uint32_t height)
{
    dmGraphics::RenderTargetCreationParams rt;
    rt.m_ColorBufferCreationParams[0].m_Width = rt.m_ColorBufferParams[0].m_Width = width;
    rt.m_ColorBufferCreationParams[0].m_Height = rt.m_ColorBufferParams[0].m_Height = height;
    rt.m_ColorBufferParams[0].m_Format = dmGraphics::TEXTURE_FORMAT_RGBA;
    rt.m_SampleCount = 1;
    return dmGraphics::NewRenderTarget(context, dmGraphics::BUFFER_TYPE_COLOR0_BIT, rt);
}

static inline void ReadFontTestPixels(dmGraphics::HContext context, uint32_t width, uint32_t height, dmArray<uint8_t>& pixels)
{
    const uint32_t stride = width * 4;
    pixels.SetCapacity(stride * height);
    pixels.SetSize(pixels.Capacity());
    dmGraphics::ReadPixels(context, 0, 0, width, height, pixels.Begin(), pixels.Size());

    // The font comparisons and PNG writer expect the first row at the top.
    if (dmGraphics::GetInstalledAdapterFamily() != dmGraphics::ADAPTER_FAMILY_OPENGL)
    {
        for (uint32_t y = 0; y < height / 2; ++y)
        {
            uint8_t* top = pixels.Begin() + y * stride;
            uint8_t* bottom = pixels.Begin() + (height - 1 - y) * stride;
            for (uint32_t x = 0; x < stride; ++x)
            {
                const uint8_t tmp = top[x];
                top[x] = bottom[x];
                bottom[x] = tmp;
            }
        }
    }
}

#endif
