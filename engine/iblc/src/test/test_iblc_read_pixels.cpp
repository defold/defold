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
#include <stdlib.h>
#include <string.h>
#include <dlib/array.h>
#include <graphics/graphics.h>
#include "iblc_private.h"
#include "read_pixels_tests.h"

static dmIblc::Backend g_Backend;

struct IblcReadPixelsTest : jc_test_base_class
{
    dmIblc::HContext          m_Host;
    dmGraphics::HContext      m_Graphics;
    dmGraphics::HRenderTarget m_Target;
    bool                      m_FrameBegun;

    void SetUp()
    {
        m_Host = 0;
        m_Graphics = 0;
        m_Target = 0;
        m_FrameBegun = false;
        dmIblc::ContextParams params;
        params.m_Backend = g_Backend;
#if defined(DM_VULKAN_VALIDATION)
        params.m_UseValidationLayers = true;
#endif
        ASSERT_EQ(dmIblc::RESULT_OK, dmIblc::NewContext(params, &m_Host));
        m_Graphics = dmIblc::GetGraphicsContext(m_Host);
        dmGraphics::BeginFrame(m_Graphics);
        m_FrameBegun = true;
    }

    void TearDown()
    {
        if (m_FrameBegun)
        {
            dmGraphics::SetRenderTarget(m_Graphics, 0, dmGraphics::RenderTargetBindingParams());
            dmGraphics::Flip(m_Graphics);
        }

        if (m_Target)
        {
            dmGraphics::DeleteRenderTarget(m_Graphics, m_Target);
        }

        if (m_Host)
        {
            ASSERT_EQ(dmIblc::RESULT_OK, dmIblc::DeleteContext(m_Host));
        }
    }

    void CreateTarget(dmGraphics::TextureFormat format, dmGraphics::TextureType type, uint32_t samples = 1)
    {
        using namespace dmGraphics;
        RenderTargetCreationParams params;
        params.m_TextureType = type;
        params.m_SampleCount = samples;
        params.m_ColorBufferCreationParams[0].m_Width = 13;
        params.m_ColorBufferCreationParams[0].m_Height = 13;
        params.m_ColorBufferParams[0].m_Width = 13;
        params.m_ColorBufferParams[0].m_Height = 13;
        params.m_ColorBufferParams[0].m_Format = format;
        params.m_ColorBufferLoadOps[0] = ATTACHMENT_OP_LOAD;
        params.m_ColorBufferStoreOps[0] = ATTACHMENT_OP_STORE;
        m_Target = NewRenderTarget(m_Graphics, BUFFER_TYPE_COLOR0_BIT, params);
        ASSERT_NE((HRenderTarget)0, m_Target);
        SetRenderTarget(m_Graphics, m_Target, RenderTargetBindingParams());
    }

    void CheckFloatPixels(dmGraphics::TextureFormat format, dmGraphics::TextureType type)
    {
        using namespace dmGraphics;
        CreateTarget(format, type);
        const uint32_t size = 13;
        const uint32_t faces = type == TEXTURE_TYPE_CUBE_MAP ? 6 : 1;
        const bool half = format == TEXTURE_FORMAT_RGBA16F;
        const uint32_t pixel_size = half ? 8 : 16;
        const uint32_t face_size = size * size * pixel_size;
        dmArray<uint8_t> input;
        input.SetCapacity(face_size * faces);
        input.SetSize(input.Capacity());
        for (uint32_t face = 0; face < faces; ++face)
        {
            for (uint32_t y = 0; y < size; ++y)
            {
                for (uint32_t x = 0; x < size; ++x)
                {
                    uint8_t* pixel = input.Begin() + ((face * size + y) * size + x) * pixel_size;
                    // Distinct channels, rows and faces, including HDR, negative and fractional values.
                    const uint16_t rgba16[] = { (uint16_t)(0x4000 + face * 0x400), (uint16_t)(0xbc00 + y * 0x40), (uint16_t)(0x3000 + x * 0x40), 0x3800 };
                    const float rgba32[] = { 100000.25f + face, -1.0f - y * 0.0625f, 0.125f + x * 0.0078125f, 0.50000011920928955078125f };
                    memcpy(pixel, half ? (const void*)rgba16 : (const void*)rgba32, pixel_size);
                }
            }
        }

        TextureParams upload;
        upload.m_Format = format;
        upload.m_Width = size;
        upload.m_Height = size;
        upload.m_LayerCount = faces;
        upload.m_Data = input.Begin();
        upload.m_DataSize = face_size;
        SetTexture(m_Graphics, GetRenderTargetTexture(m_Graphics, m_Target, BUFFER_TYPE_COLOR0_BIT), upload);

        dmArray<uint8_t> pixels;
        pixels.SetCapacity(face_size + 16);
        pixels.SetSize(pixels.Capacity());
        for (uint32_t face = 0; face < faces; ++face)
        {
            RenderTargetBindingParams binding = {};
            binding.m_CubeMapFace = (CubeMapFace)face;
            SetRenderTarget(m_Graphics, m_Target, binding);
            memset(pixels.Begin(), 0xa5, pixels.Size());
            ASSERT_EQ(READ_PIXELS_OK, ReadPixels(m_Graphics, 0, 0, size, size, format, pixels.Begin(), pixels.Size()));
            ASSERT_EQ(0, memcmp(input.Begin() + face * face_size, pixels.Begin(), face_size));
            for (uint32_t i = face_size; i < pixels.Size(); ++i)
            {
                ASSERT_EQ(0xa5, pixels[i]);
            }

            // Crops use bottom-left coordinates but return top-to-bottom rows, without GPU row padding.
            const uint32_t ys[] = { 0, 4, 10 };
            const uint32_t crop_width = 7;
            const uint32_t crop_height = 3;
            for (uint32_t region = 0; region < 3; ++region)
            {
                memset(pixels.Begin(), 0xa5, pixels.Size());
                ASSERT_EQ(READ_PIXELS_OK, ReadPixels(m_Graphics, 2, ys[region], crop_width, crop_height, format, pixels.Begin(), pixels.Size()));
                for (uint32_t row = 0; row < crop_height; ++row)
                {
                    const uint8_t* expected = input.Begin() + face * face_size + ((size - ys[region] - crop_height + row) * size + 2) * pixel_size;
                    ASSERT_EQ(0, memcmp(expected, pixels.Begin() + row * crop_width * pixel_size, crop_width * pixel_size));
                }

                for (uint32_t i = crop_width * crop_height * pixel_size; i < pixels.Size(); ++i)
                {
                    ASSERT_EQ(0xa5, pixels[i]);
                }
            }
        }

        // Rendering after several synchronous reads must appear in the next read.
        Clear(m_Graphics, BUFFER_TYPE_COLOR0_BIT, 0, 255, 0, 255, 1.0f, 0);
        ASSERT_EQ(READ_PIXELS_OK, ReadPixels(m_Graphics, 0, 0, 1, 1, format, pixels.Begin(), pixels.Size()));
        const uint16_t green16[] = { 0, 0x3c00, 0, 0x3c00 };
        const float green32[] = { 0, 1, 0, 1 };
        ASSERT_EQ(0, memcmp(half ? (const void*)green16 : (const void*)green32, pixels.Begin(), pixel_size));
    }

};

// Preserve half-float HDR values, signs, channel order and cropped row layout.
TEST_F(IblcReadPixelsTest, Float16Target)
{
    CheckFloatPixels(dmGraphics::TEXTURE_FORMAT_RGBA16F, dmGraphics::TEXTURE_TYPE_2D);
}

// Preserve full float precision without passing through an 8-bit representation.
TEST_F(IblcReadPixelsTest, Float32Target)
{
    CheckFloatPixels(dmGraphics::TEXTURE_FORMAT_RGBA32F, dmGraphics::TEXTURE_TYPE_2D);
}

// Read each half-float cubemap face rather than repeatedly returning face zero.
TEST_F(IblcReadPixelsTest, Float16Cube)
{
    CheckFloatPixels(dmGraphics::TEXTURE_FORMAT_RGBA16F, dmGraphics::TEXTURE_TYPE_CUBE_MAP);
}

// Full-float cubemaps must obey the same face and region contract.
TEST_F(IblcReadPixelsTest, Float32Cube)
{
    CheckFloatPixels(dmGraphics::TEXTURE_FORMAT_RGBA32F, dmGraphics::TEXTURE_TYPE_CUBE_MAP);
}

// Float readback must include pending MSAA rendering and allow further rendering afterwards.
TEST_F(IblcReadPixelsTest, FloatMultisample)
{
    using namespace dmGraphics;
    CreateTarget(TEXTURE_FORMAT_RGBA16F, TEXTURE_TYPE_2D, 4);
    uint16_t pixel[4];
    for (uint32_t i = 0; i < 2; ++i)
    {
        Clear(m_Graphics, BUFFER_TYPE_COLOR0_BIT, i ? 255 : 0, i ? 0 : 255, 0, 255, 1.0f, 0);
        ASSERT_EQ(READ_PIXELS_OK, ReadPixels(m_Graphics, 3, 7, 1, 1, TEXTURE_FORMAT_RGBA16F, pixel, sizeof(pixel)));
        ASSERT_EQ(i ? 0x3c00 : 0, pixel[0]);
        ASSERT_EQ(i ? 0 : 0x3c00, pixel[1]);
        ASSERT_EQ(0, pixel[2]);
        ASSERT_EQ(0x3c00, pixel[3]);
    }
}

// Invalid bounds, incompatible formats and calls outside a frame must not modify the destination.
TEST_F(IblcReadPixelsTest, RejectInvalidReadback)
{
    using namespace dmGraphics;
    CreateTarget(TEXTURE_FORMAT_RGBA16F, TEXTURE_TYPE_2D);
    uint8_t pixels[32];
    memset(pixels, 0xa5, sizeof(pixels));
    ASSERT_EQ(READ_PIXELS_INVALID_ARGUMENT, ReadPixels(m_Graphics, 13, 0, 1, 1, TEXTURE_FORMAT_RGBA16F, pixels, sizeof(pixels)));
    ASSERT_EQ(READ_PIXELS_INVALID_ARGUMENT, ReadPixels(m_Graphics, 0, 13, 1, 1, TEXTURE_FORMAT_RGBA16F, pixels, sizeof(pixels)));
    ASSERT_EQ(READ_PIXELS_UNSUPPORTED_FORMAT, ReadPixels(m_Graphics, 0, 0, 1, 1, TEXTURE_FORMAT_RGBA32F, pixels, sizeof(pixels)));
    SetRenderTarget(m_Graphics, 0, RenderTargetBindingParams());
    ASSERT_EQ(READ_PIXELS_UNSUPPORTED_FORMAT, ReadPixels(m_Graphics, 0, 0, 1, 1, TEXTURE_FORMAT_RGBA16F, pixels, sizeof(pixels)));
    Flip(m_Graphics);
    m_FrameBegun = false;
    ASSERT_EQ(READ_PIXELS_INVALID_STATE, ReadPixels(m_Graphics, 0, 0, 1, 1, TEXTURE_FORMAT_RGBA16F, pixels, sizeof(pixels)));
    for (uint32_t i = 0; i < sizeof(pixels); ++i)
    {
        ASSERT_EQ(0xa5, pixels[i]);
    }
}

// The shared backend implementation must retain legacy BGRA8, MSAA and cubemap behavior.
TEST_F(IblcReadPixelsTest, LegacyReadPixels)
{
    ASSERT_TRUE(CheckReadPixelsTargets(m_Graphics, 0, 0, 0));
    CreateTarget(dmGraphics::TEXTURE_FORMAT_RGBA, dmGraphics::TEXTURE_TYPE_2D);
    dmGraphics::Clear(m_Graphics, dmGraphics::BUFFER_TYPE_COLOR0_BIT, 31, 73, 149, 255, 1.0f, 0);
    ASSERT_TRUE(CheckReadPixelsRegions(m_Graphics, 13, 13, 0));
}

int main(int argc, char** argv)
{
#if defined(__MACH__)
    g_Backend = dmIblc::BACKEND_METAL;
#else
    g_Backend = dmIblc::BACKEND_VULKAN;
#endif
    const char* backend = getenv("IBLC_TEST_BACKEND");
    if (backend)
    {
        if (!strcmp(backend, "vulkan"))
        {
            g_Backend = dmIblc::BACKEND_VULKAN;
        }
        else if (!strcmp(backend, "metal"))
        {
            g_Backend = dmIblc::BACKEND_METAL;
        }
        else
        {
            fprintf(stderr, "Invalid IBLC_TEST_BACKEND '%s'; expected 'metal' or 'vulkan'.\n", backend);
            return 1;
        }
    }

    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
