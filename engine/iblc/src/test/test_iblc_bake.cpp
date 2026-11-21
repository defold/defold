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
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <dmsdk/dlib/thread.h>
#include "iblc.h"

using namespace dmIblc;

// Decode RGBE into float radiance without gamma conversion, clipping or a vertical flip.
TEST(IblcImage, LoadHDR)
{
    const char header[] = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 4 +X 8\n";
    uint8_t data[sizeof(header) - 1 + 8 * 4 * 4];
    memcpy(data, header, sizeof(header) - 1);
    for (uint32_t i = sizeof(header) - 1; i < sizeof(data); i += 4)
    {
        data[i] = 128;
        data[i + 1] = 64;
        data[i + 2] = 32;
        data[i + 3] = i < sizeof(header) - 1 + 8 * 4 ? 132 : 131;
    }

    Image image;
    ASSERT_EQ(RESULT_OK, LoadHDR(data, sizeof(data), &image));
    ASSERT_EQ(8u, image.m_Width);
    ASSERT_EQ(4u, image.m_Height);
    ASSERT_EQ(8u * 4 * 16, image.m_DataSize);
    ASSERT_EQ(PIXEL_FORMAT_RGBA32F, image.m_Format);
    ASSERT_EQ(8.0f, image.m_Data[0]);
    ASSERT_EQ(4.0f, image.m_Data[1]);
    ASSERT_EQ(2.0f, image.m_Data[2]);
    ASSERT_EQ(1.0f, image.m_Data[3]);
    ASSERT_EQ(4.0f, image.m_Data[8 * 4]);
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, LoadHDR(data, sizeof(data), &image));
    FreeImage(&image);
    ASSERT_EQ((float*)0, image.m_Data);
    ASSERT_EQ(0u, image.m_Width);
    FreeImage(&image);
}

// Reject malformed and non-panorama input before allocating GPU resources.
TEST(IblcImage, RejectInvalidHDR)
{
    Image image;
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, LoadHDR(0, 1, &image));
    ASSERT_EQ(RESULT_IMAGE_ERROR, LoadHDR("not an HDR", 10, &image));
    const char square[] = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 4 +X 4\n";
    ASSERT_EQ(RESULT_IMAGE_ERROR, LoadHDR(square, sizeof(square), &image));
    ASSERT_EQ((float*)0, image.m_Data);
}

// Reject radiance that cannot be represented by RGBE instead of exporting black faces.
TEST(IblcImage, RejectRGBEOverflow)
{
    float pixel[] = { FLT_MAX, 1, 1, 1 };
    BakeImage images[CUBE_FACE_COUNT];
    for (uint32_t i = 0; i < CUBE_FACE_COUNT; ++i)
    {
        images[i].m_Type = OUTPUT_ENVIRONMENT;
        images[i].m_Face = (CubeFace)i;
        images[i].m_MipLevel = 0;
        images[i].m_Image.m_Width = 1;
        images[i].m_Image.m_Height = 1;
        images[i].m_Image.m_DataSize = sizeof(pixel);
        images[i].m_Image.m_Data = pixel;
    }

    BakeResult result = { images, CUBE_FACE_COUNT, 2, 1, BACKEND_METAL };
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, WriteEnvironment(result, "iblc-rejected-overflow"));
}

static Backend GetTestBackend()
{
    const char* backend = getenv("IBLC_TEST_BACKEND");
    if (backend && !strcmp(backend, "vulkan"))
    {
        return BACKEND_VULKAN;
    }

#if defined(__MACH__)
    return BACKEND_METAL;
#else
    return BACKEND_VULKAN;
#endif
}

struct IblcBakeTest : jc_test_base_class
{
    HContext    m_Context;
    Image       m_Source;
    BakeResult* m_Result;

    void SetUp()
    {
        m_Context = 0;
        m_Result = 0;
        ContextParams params;
        params.m_Backend = GetTestBackend();
        ASSERT_EQ(RESULT_OK, NewContext(params, &m_Context));
        m_Source.m_Width = 128;
        m_Source.m_Height = 64;
        m_Source.m_DataSize = m_Source.m_Width * m_Source.m_Height * 16;
        m_Source.m_Data = (float*)malloc(m_Source.m_DataSize);
    }

    void TearDown()
    {
        DeleteBakeResult(m_Result);
        FreeImage(&m_Source);
        if (m_Context)
        {
            ASSERT_EQ(RESULT_OK, DeleteContext(m_Context));
        }
    }

    void SetConstant()
    {
        for (uint32_t i = 0; i < m_Source.m_Width * m_Source.m_Height; ++i)
        {
            m_Source.m_Data[i * 4] = 100000.25f;
            m_Source.m_Data[i * 4 + 1] = 2.5f;
            m_Source.m_Data[i * 4 + 2] = 0.125f;
            m_Source.m_Data[i * 4 + 3] = 1.0f;
        }
    }

};

// Preserve radiance beyond half-float range, and keep results alive after destroying the GPU context.
TEST_F(IblcBakeTest, ConstantAndLifetime)
{
    SetConstant();
    BakeSettings settings;
    settings.m_CubeSize = 9;
    ASSERT_EQ(RESULT_OK, BakeEnvironment(m_Context, m_Source, settings, &m_Result));
    ASSERT_EQ(RESULT_OK, DeleteContext(m_Context));
    m_Context = 0;
    ASSERT_EQ(6u, m_Result->m_ImageCount);
    for (uint32_t face = 0; face < 6; ++face)
    {
        const BakeImage& output = m_Result->m_Images[face];
        ASSERT_EQ((CubeFace)face, output.m_Face);
        ASSERT_EQ(OUTPUT_ENVIRONMENT, output.m_Type);
        ASSERT_EQ(0u, output.m_MipLevel);
        ASSERT_EQ(9u, output.m_Image.m_Width);
        ASSERT_EQ(9u, output.m_Image.m_Height);
        for (uint32_t pixel = 0; pixel < 9 * 9; ++pixel)
        {
            EXPECT_NEAR(100000.25f, output.m_Image.m_Data[pixel * 4], 0.03f);
            EXPECT_NEAR(2.5f, output.m_Image.m_Data[pixel * 4 + 1], 0.00001f);
            EXPECT_NEAR(0.125f, output.m_Image.m_Data[pixel * 4 + 2], 0.00001f);
            ASSERT_EQ(1.0f, output.m_Image.m_Data[pixel * 4 + 3]);
        }
    }
}

// Check every face's handedness, row order, longitude seam and pole sampling against analytic radiance.
TEST_F(IblcBakeTest, DirectionalPanorama)
{
    const double pi = 3.14159265358979323846;
    for (uint32_t y = 0; y < m_Source.m_Height; ++y)
    {
        double theta = (y + 0.5) * pi / m_Source.m_Height;
        for (uint32_t x = 0; x < m_Source.m_Width; ++x)
        {
            double phi = ((x + 0.5) / m_Source.m_Width - 0.5) * 2.0 * pi;
            float* pixel = m_Source.m_Data + (y * m_Source.m_Width + x) * 4;
            pixel[0] = 4.0 + sin(theta) * cos(phi);
            pixel[1] = 2.0 + cos(theta);
            pixel[2] = 1.0 + sin(theta) * sin(phi);
            pixel[3] = 1;
        }
    }

    // Reusing the context must not retain targets or bindings from the preceding bake.
    const uint32_t sizes[] = { 9, 1, 16 };
    for (uint32_t bake = 0; bake < 3; ++bake)
    {
        BakeSettings settings;
        settings.m_CubeSize = sizes[bake];
        ASSERT_EQ(RESULT_OK, BakeEnvironment(m_Context, m_Source, settings, &m_Result));
        for (uint32_t face = 0; face < 6; ++face)
        {
            const Image& image = m_Result->m_Images[face].m_Image;
            for (uint32_t y = 0; y < image.m_Height; ++y)
            {
                for (uint32_t x = 0; x < image.m_Width; ++x)
                {
                    float s = 2.0f * (x + 0.5f) / image.m_Width - 1.0f;
                    float t = 2.0f * (y + 0.5f) / image.m_Height - 1.0f;
                    const float directions[6][3] = { { 1, -t, -s }, { -1, -t, s }, { s, 1, t }, { s, -1, -t }, { s, -t, 1 }, { -s, -t, -1 } };
                    const float* d = directions[face];
                    float inv_length = 1.0f / sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                    const float* pixel = image.m_Data + (y * image.m_Width + x) * 4;
                    EXPECT_NEAR(4.0f + d[0] * inv_length, pixel[0], 0.025f);
                    EXPECT_NEAR(2.0f + d[1] * inv_length, pixel[1], 0.002f);
                    EXPECT_NEAR(1.0f + d[2] * inv_length, pixel[2], 0.025f);
                    ASSERT_EQ(1.0f, pixel[3]);
                }
            }
        }

        DeleteBakeResult(m_Result);
        m_Result = 0;
    }
}

struct BakeThreadRequest
{
    HContext    m_Context;
    Image*      m_Source;
    Result      m_Result;
    BakeResult* m_Output;
};

static void BakeOnWorker(void* data)
{
    BakeThreadRequest* request = (BakeThreadRequest*)data;
    request->m_Result = BakeEnvironment(request->m_Context, *request->m_Source, BakeSettings(), &request->m_Output);
}

// Bad inputs and calls on another thread must return no partial output and leave the host usable.
TEST_F(IblcBakeTest, RejectInvalidBake)
{
    SetConstant();
    BakeSettings settings;
    settings.m_CubeSize = 0;
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, BakeEnvironment(m_Context, m_Source, settings, &m_Result));
    settings.m_CubeSize = 0xffffffffu;
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, BakeEnvironment(m_Context, m_Source, settings, &m_Result));
    settings.m_CubeSize = 1;
    m_Source.m_Data[0] = -1;
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, BakeEnvironment(m_Context, m_Source, settings, &m_Result));
    m_Source.m_Data[0] = HUGE_VALF;
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, BakeEnvironment(m_Context, m_Source, settings, &m_Result));
    m_Source.m_Data[0] = nanf("");
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, BakeEnvironment(m_Context, m_Source, settings, &m_Result));
    SetConstant();
    BakeThreadRequest request = { m_Context, &m_Source, RESULT_OK, (BakeResult*)1 };
    dmThread::Thread worker = dmThread::New(BakeOnWorker, 0x80000, &request, "iblc_bake_test");
    dmThread::Join(worker);
    ASSERT_EQ(RESULT_WRONG_THREAD, request.m_Result);
    ASSERT_EQ((BakeResult*)0, request.m_Output);
    ASSERT_EQ((BakeResult*)0, m_Result);
    ASSERT_EQ(RESULT_OK, BakeEnvironment(m_Context, m_Source, settings, &m_Result));
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
