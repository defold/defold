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

    void SetDirectional()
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
    SetDirectional();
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

// All radiance products preserve constant HDR, and the complete result outlives the host.
TEST_F(IblcBakeTest, FullConstantAndLifetime)
{
    SetConstant();
    BakeSettings settings;
    settings.m_CubeSize = 8;
    settings.m_MinSpecularSize = 1;
    settings.m_IrradianceSize = 5;
    settings.m_BrdfSize = 16;
    settings.m_SampleCount = 512;
    ASSERT_EQ(RESULT_OK, BakeIBL(m_Context, m_Source, settings, &m_Result));
    ASSERT_EQ(RESULT_OK, DeleteContext(m_Context));
    m_Context = 0;
    ASSERT_EQ(37u, m_Result->m_ImageCount);
    for (uint32_t i = 0; i < m_Result->m_ImageCount; ++i)
    {
        const BakeImage& output = m_Result->m_Images[i];
        const Image& image = output.m_Image;
        for (uint32_t pixel = 0; pixel < image.m_Width * image.m_Height; ++pixel)
        {
            const float* value = image.m_Data + pixel * 4;
            if (output.m_Type != OUTPUT_BRDF_LUT)
            {
                EXPECT_NEAR(100000.25f, value[0], 0.2f);
                EXPECT_NEAR(2.5f, value[1], 0.0001f);
                EXPECT_NEAR(0.125f, value[2], 0.00001f);
            }
            else
            {
                EXPECT_TRUE(value[0] >= 0 && value[1] >= 0 && value[0] + value[1] < 1.2f);
                EXPECT_EQ(0.0f, value[2]);
            }

            EXPECT_EQ(1.0f, value[3]);
        }
    }
}

// Independent uniform-hemisphere quadrature of the BRDF, without GGX importance sampling.
static void ReferenceBrdf(double nv, double roughness, double* a, double* b)
{
    const double pi = 3.14159265358979323846;
    double vx = sqrt(1.0 - nv * nv), alpha = roughness * roughness, a2 = alpha * alpha;
    *a = *b = 0;
    for (uint32_t y = 0; y < 128; ++y)
    {
        double nl = (y + 0.5) / 128, radius = sqrt(1 - nl * nl);
        for (uint32_t x = 0; x < 256; ++x)
        {
            double phi = (x + 0.5) * 2 * pi / 256;
            double hx = vx + radius * cos(phi), hy = radius * sin(phi), hz = nv + nl;
            double length = sqrt(hx * hx + hy * hy + hz * hz);
            hx /= length;
            hz /= length;
            double vh = vx * hx + nv * hz;
            double denominator = hz * hz * (a2 - 1) + 1;
            double distribution = a2 / (pi * denominator * denominator);
            double visibility = 0.5 / (nl * sqrt(nv * nv * (1 - a2) + a2) + nv * sqrt(nl * nl * (1 - a2) + a2));
            double fc = pow(1 - vh, 5.0);
            double weight = distribution * visibility * nl * 2 * pi / (128 * 256);
            *a += (1 - fc) * weight;
            *b += fc * weight;
        }
    }
}

// Check E/pi normalization and orientation analytically, and the LUT against an independent integral.
TEST_F(IblcBakeTest, FullDirectionalAndBrdf)
{
    SetDirectional();
    BakeSettings settings;
    settings.m_CubeSize = 16;
    settings.m_MinSpecularSize = 1;
    settings.m_IrradianceSize = 5;
    settings.m_BrdfSize = 32;
    settings.m_SampleCount = 2048;
    ASSERT_EQ(RESULT_OK, BakeIBL(m_Context, m_Source, settings, &m_Result));
    ASSERT_EQ(43u, m_Result->m_ImageCount);
    for (uint32_t face = 0; face < 6; ++face)
    {
        const Image& original = m_Result->m_Images[face].m_Image;
        const Image& specular_zero = m_Result->m_Images[12 + face].m_Image;
        EXPECT_EQ(0, memcmp(original.m_Data, specular_zero.m_Data, original.m_DataSize));
        const Image& image = m_Result->m_Images[6 + face].m_Image;
        for (uint32_t y = 0; y < 5; ++y)
        {
            for (uint32_t x = 0; x < 5; ++x)
            {
                float u = 2.0f * (x + 0.5f) / 5 - 1, v = 2.0f * (y + 0.5f) / 5 - 1;
                const float directions[6][3] = { { 1, -v, -u }, { -1, -v, u }, { u, 1, v }, { u, -1, -v }, { u, -v, 1 }, { -u, -v, -1 } };
                const float* d = directions[face];
                float length = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                const float offsets[] = { 4, 2, 1 };
                for (uint32_t c = 0; c < 3; ++c)
                {
                    EXPECT_NEAR(offsets[c] + (2.0f / 3.0f) * d[c] / length, image.m_Data[(y * 5 + x) * 4 + c], 0.015f);
                }
            }
        }

        // At roughness one, the V=N GGX prefilter is a cosine-weighted hemisphere.
        const BakeImage& rough = m_Result->m_Images[12 + 4 * 6 + face];
        EXPECT_EQ(1u, rough.m_Image.m_Width);
        EXPECT_EQ(1.0f, rough.m_Roughness);
        for (uint32_t c = 0; c < 3; ++c)
        {
            EXPECT_NEAR(image.m_Data[(2 * 5 + 2) * 4 + c], rough.m_Image.m_Data[c], 0.015f);
        }
    }

    const Image& lut = m_Result->m_Images[m_Result->m_ImageCount - 1].m_Image;
    const uint32_t columns[] = { 8, 16, 24, 30 }, rows[] = { 12, 20, 31 };
    for (uint32_t y = 0; y < 3; ++y)
    {
        for (uint32_t x = 0; x < 4; ++x)
        {
            double a, b;
            ReferenceBrdf((columns[x] + 0.5) / 32, (rows[y] + 0.5) / 32, &a, &b);
            const float* value = lut.m_Data + (rows[y] * 32 + columns[x]) * 4;
            EXPECT_NEAR(a, value[0], 0.015);
            EXPECT_NEAR(b, value[1], 0.003);
        }
    }
}

// Odd and minimal panoramas retain HDR radiance through source cube conversion and mip reduction.
TEST_F(IblcBakeTest, SourceCubeDimensions)
{
    const uint32_t widths[] = { 2, 6, 14, 510 };
    for (uint32_t i = 0; i < sizeof(widths) / sizeof(widths[0]); ++i)
    {
        FreeImage(&m_Source);
        m_Source.m_Width = widths[i];
        m_Source.m_Height = widths[i] / 2;
        m_Source.m_DataSize = m_Source.m_Width * m_Source.m_Height * 16;
        m_Source.m_Data = (float*)malloc(m_Source.m_DataSize);
        SetConstant();
        BakeSettings settings;
        settings.m_CubeSize = 2;
        settings.m_IrradianceSize = settings.m_BrdfSize = 1;
        settings.m_SampleCount = 32;
        ASSERT_EQ(RESULT_OK, BakeIBL(m_Context, m_Source, settings, &m_Result));
        ASSERT_EQ(2u, m_Result->m_SpecularMipCount);
        EXPECT_NEAR(100000.25f, m_Result->m_DiffuseSH[0], 0.01f);
        EXPECT_NEAR(2.5f, m_Result->m_DiffuseSH[1], 0.00001f);
        EXPECT_NEAR(0.125f, m_Result->m_DiffuseSH[2], 0.00001f);
        for (uint32_t j = 3; j < 27; ++j)
        {
            EXPECT_NEAR(0.0f, m_Result->m_DiffuseSH[j], 0.00001f);
        }

        for (uint32_t image = 6; image + 1 < m_Result->m_ImageCount; ++image)
        {
            const Image& output = m_Result->m_Images[image].m_Image;
            for (uint32_t pixel = 0; pixel < output.m_Width * output.m_Height; ++pixel)
            {
                EXPECT_NEAR(100000.25f, output.m_Data[pixel * 4], 0.2f);
                EXPECT_NEAR(2.5f, output.m_Data[pixel * 4 + 1], 0.0001f);
                EXPECT_NEAR(0.125f, output.m_Data[pixel * 4 + 2], 0.00001f);
                EXPECT_EQ(1.0f, output.m_Data[pixel * 4 + 3]);
            }
        }

        DeleteBakeResult(m_Result);
        m_Result = 0;
    }
}

static double PrefilterKernel(double nl)
{
    if (nl <= 0)
    {
        return 0;
    }

    // V=N, perceptual roughness 0.5: the GGX light-direction PDF is D(H)/4.
    double a2 = 0.0625, nh2 = (1.0 + nl) * 0.5;
    double denominator = nh2 * (a2 - 1.0) + 1.0;
    return nl * a2 / (4.0 * 3.14159265358979323846 * denominator * denominator);
}

// Tiny lights at the equator, longitude seam and pole must converge without losing their energy.
TEST_F(IblcBakeTest, FilteredBrightLights)
{
    const double pi = 3.14159265358979323846;
    const uint32_t widths[] = { 512, 510 };
    double normalization = 0;
    for (uint32_t i = 0; i < 16384; ++i)
    {
        normalization += PrefilterKernel((i + 0.5) / 16384) * 2 * pi / 16384;
    }

    for (uint32_t fixture = 0; fixture < 2; ++fixture)
    {
        FreeImage(&m_Source);
        uint32_t w = widths[fixture], h = w / 2;
        m_Source.m_Width = w;
        m_Source.m_Height = h;
        m_Source.m_DataSize = w * h * 16;
        m_Source.m_Data = (float*)calloc(w * h * 4, sizeof(float));
        for (uint32_t i = 0; i < w * h; ++i)
        {
            m_Source.m_Data[i * 4 + 3] = 1;
        }

        const uint32_t rows[] = { h / 2, h / 3, 0 };
        // Integrate the bilinear/clamped reconstruction of the first panorama row.
        // Its triangular tail adds energy relative to a piecewise-constant polar cap.
        double row_angle = pi / h;
        double polar_power = (1 - (sin(1.5 * row_angle) - sin(0.5 * row_angle)) / row_angle) / (1 - cos(row_angle));
        double directions[3][3];
        for (uint32_t c = 0; c < 3; ++c)
        {
            uint32_t row = rows[c];
            double theta = (row + 0.5) * pi / h;
            double phi = c == 0 ? pi / w : -pi;
            directions[c][0] = c == 2 ? 0 : sin(theta) * cos(phi);
            directions[c][1] = c == 2 ? 1 : cos(theta);
            directions[c][2] = c == 2 ? 0 : sin(theta) * sin(phi);
            double angle = (2 * pi / w) * (cos(row * pi / h) - cos((row + 1) * pi / h));
            uint32_t count = c == 0 ? 1 : c == 1 ? 2 : w;
            for (uint32_t i = 0; i < count; ++i)
            {
                uint32_t x = c == 0 ? w / 2 : c == 1 ? (i ? w - 1 : 0) : i;
                m_Source.m_Data[(row * w + x) * 4 + c] = (float)(pi / (angle * count));
            }
        }

        BakeSettings settings;
        settings.m_CubeSize = 64;
        settings.m_MinSpecularSize = 4; // Roughness 0.5 is mip 3 of 5.
        settings.m_IrradianceSize = 8;
        settings.m_BrdfSize = 1;
        settings.m_SampleCount = 512;
        ASSERT_EQ(RESULT_OK, BakeIBL(m_Context, m_Source, settings, &m_Result));
        ASSERT_EQ(5u, m_Result->m_SpecularMipCount);
        ASSERT_EQ(0.5f, m_Result->m_Images[12 + 3 * 6].m_Roughness);
        // The SH addition theorem gives the first three bands of a cosine
        // lobe for a unit-power point light, independently of basis ordering.
        const double normals[][3] = { { 1, 0, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0.36, 0.48, -0.8 } };
        for (uint32_t n = 0; n < 4; ++n)
        {
            double x = normals[n][0], y = normals[n][1], z = normals[n][2];
            const double basis[] = { 1, y, z, x, x* y, y* z, 3 * z * z - 1, x* z, x* x - y * y };
            for (uint32_t c = 0; c < 3; ++c)
            {
                double nl = directions[c][0] * x + directions[c][1] * y + directions[c][2] * z;
                double expected = 0.25 + 0.5 * nl + (5.0 / 32.0) * (3 * nl * nl - 1);
                double actual = 0;
                for (uint32_t i = 0; i < 9; ++i)
                {
                    actual += basis[i] * m_Result->m_DiffuseSH[3 * i + c];
                }

                EXPECT_NEAR(expected, actual, 0.0002);
            }
        }

        for (uint32_t type = 0; type < 2; ++type)
        {
            double error[3] = {}, reference[3] = {}, energy[3] = {}, reference_energy[3] = {};
            for (uint32_t face = 0; face < 6; ++face)
            {
                const Image& image = m_Result->m_Images[(type ? 12 + 3 * 6 : 6) + face].m_Image;
                ASSERT_EQ(8u, image.m_Width);
                for (uint32_t y = 0; y < 8; ++y)
                {
                    for (uint32_t x = 0; x < 8; ++x)
                    {
                        double u = 2 * (x + 0.5) / 8 - 1, v = 2 * (y + 0.5) / 8 - 1;
                        const double faces[6][3] = { { 1, -v, -u }, { -1, -v, u }, { u, 1, v }, { u, -1, -v }, { u, -v, 1 }, { -u, -v, -1 } };
                        double length = sqrt(1 + u * u + v * v), area = 1.0 / (length * length * length);
                        for (uint32_t c = 0; c < 3; ++c)
                        {
                            double nl = 0;
                            for (uint32_t axis = 0; axis < 3; ++axis)
                            {
                                nl += faces[face][axis] * directions[c][axis] / length;
                            }

                            double expected = type ? pi * PrefilterKernel(nl) / normalization : (nl > 0 ? nl : 0);
                            if (c == 2)
                            {
                                expected *= polar_power;
                            }

                            double actual = image.m_Data[(y * 8 + x) * 4 + c];
                            error[c] += (actual - expected) * (actual - expected) * area;
                            reference[c] += expected * expected * area;
                            energy[c] += actual * area;
                            reference_energy[c] += expected * area;
                        }
                    }
                }
            }

            for (uint32_t c = 0; c < 3; ++c)
            {
                double relative_error = sqrt(error[c] / reference[c]);
                double relative_energy = energy[c] / reference_energy[c];
                printf("Filtered lights width=%u type=%u channel=%u relative RMS=%g energy=%g\n", w, type, c, relative_error, relative_energy);
                EXPECT_LT(relative_error, 0.12);
                EXPECT_NEAR(1.0, relative_energy, 0.1);
            }
        }

        DeleteBakeResult(m_Result);
        m_Result = 0;
    }
}

// All five quadratic basis functions must retain their signs and the E/pi convolution factor of 1/4.
TEST_F(IblcBakeTest, QuadraticDiffuseSH)
{
    SetDirectional();
    for (uint32_t i = 0; i < m_Source.m_Width * m_Source.m_Height; ++i)
    {
        float* p = m_Source.m_Data + i * 4;
        float x = p[0] - 4, y = p[1] - 2, z = p[2] - 1;
        p[0] = 2 + x * y - y * z;
        p[1] = 2 + (3 * z * z - 1);
        p[2] = 2 - x * z + (x * x - y * y);
    }

    BakeSettings settings;
    settings.m_CubeSize = 8;
    settings.m_IrradianceSize = 1;
    settings.m_IncludeBrdfLut = false;
    settings.m_SampleCount = 8;
    ASSERT_EQ(RESULT_OK, BakeIBL(m_Context, m_Source, settings, &m_Result));
    const float expected[9][3] = {
        { 2, 2, 2 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 },
        { 0.25f, 0, 0 }, { -0.25f, 0, 0 }, { 0, 0.25f, 0 }, { 0, 0, -0.25f }, { 0, 0, 0.25f }
    };
    for (uint32_t i = 0; i < 27; ++i)
    {
        EXPECT_NEAR(expected[i / 3][i % 3], m_Result->m_DiffuseSH[i], 0.0005f);
    }
}

// A shared LUT must be independent of the panorama and match a combined bake byte for byte.
TEST_F(IblcBakeTest, StandaloneBrdfLut)
{
    BakeSettings settings;
    settings.m_BrdfSize = 0;
    EXPECT_EQ(RESULT_INVALID_ARGUMENT, BakeBrdfLut(m_Context, settings, &m_Result));
    EXPECT_EQ((BakeResult*)0, m_Result);
    settings.m_BrdfSize = 16;
    settings.m_SampleCount = 128;
    ASSERT_EQ(RESULT_OK, BakeBrdfLut(m_Context, settings, &m_Result));
    ASSERT_EQ(1u, m_Result->m_ImageCount);
    ASSERT_EQ(OUTPUT_BRDF_LUT, m_Result->m_Images[0].m_Type);
    ASSERT_EQ(0u, m_Result->m_SourceWidth);
    ASSERT_EQ(0u, m_Result->m_SpecularMipCount);
    const Image& lut = m_Result->m_Images[0].m_Image;
    ASSERT_EQ(16u, lut.m_Width);

    SetDirectional();
    settings.m_CubeSize = 32;
    settings.m_IrradianceSize = 4;
    BakeResult* full = 0;
    ASSERT_EQ(RESULT_OK, BakeIBL(m_Context, m_Source, settings, &full));
    ASSERT_EQ(25u, full->m_ImageCount);
    EXPECT_EQ(0, memcmp(lut.m_Data, full->m_Images[24].m_Image.m_Data, lut.m_DataSize));
    DeleteBakeResult(full);
}

// Invalid full-bake settings must return no partial result and leave the context reusable.
TEST_F(IblcBakeTest, RejectInvalidFullBake)
{
    SetConstant();
    BakeSettings settings;
    settings.m_CubeSize = 9;
    EXPECT_EQ(RESULT_INVALID_ARGUMENT, BakeIBL(m_Context, m_Source, settings, &m_Result));
    settings.m_CubeSize = 4;
    settings.m_MinSpecularSize = 0;
    EXPECT_EQ(RESULT_INVALID_ARGUMENT, BakeIBL(m_Context, m_Source, settings, &m_Result));
    settings.m_MinSpecularSize = 3;
    EXPECT_EQ(RESULT_INVALID_ARGUMENT, BakeIBL(m_Context, m_Source, settings, &m_Result));
    settings.m_MinSpecularSize = 1;
    settings.m_SampleCount = 0;
    EXPECT_EQ(RESULT_INVALID_ARGUMENT, BakeIBL(m_Context, m_Source, settings, &m_Result));
    settings.m_SampleCount = 4097;
    EXPECT_EQ(RESULT_INVALID_ARGUMENT, BakeIBL(m_Context, m_Source, settings, &m_Result));
    settings.m_SampleCount = 32;
    settings.m_IrradianceSize = 0;
    EXPECT_EQ(RESULT_INVALID_ARGUMENT, BakeIBL(m_Context, m_Source, settings, &m_Result));
    settings.m_IrradianceSize = 2;
    settings.m_BrdfSize = 0;
    EXPECT_EQ(RESULT_INVALID_ARGUMENT, BakeIBL(m_Context, m_Source, settings, &m_Result));
    EXPECT_EQ((BakeResult*)0, m_Result);
    settings.m_BrdfSize = 4;
    ASSERT_EQ(RESULT_OK, BakeIBL(m_Context, m_Source, settings, &m_Result));
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
