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

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlib/dstrings.h>
#include <dlib/image.h>
#include <dlib/log.h>
#include <dlib/sys.h>
#include "iblc_private.h"

#define STB_IMAGE_WRITE_STATIC
#define STBIWDEF static inline
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

namespace dmIblc
{
    const CubeFaceInfo CUBE_FACES[CUBE_FACE_COUNT] = {
        { "px", { 1, 0, 0 }, { 0, 0, -1 }, { 0, -1, 0 } },
        { "nx", { -1, 0, 0 }, { 0, 0, 1 }, { 0, -1, 0 } },
        { "py", { 0, 1, 0 }, { 1, 0, 0 }, { 0, 0, 1 } },
        { "ny", { 0, -1, 0 }, { 1, 0, 0 }, { 0, 0, -1 } },
        { "pz", { 0, 0, 1 }, { 1, 0, 0 }, { 0, -1, 0 } },
        { "nz", { 0, 0, -1 }, { -1, 0, 0 }, { 0, -1, 0 } },
    };

    Image::Image() : m_Width(0), m_Height(0), m_DataSize(0), m_Format(PIXEL_FORMAT_RGBA32F), m_Data(0)
    {
    }

    BakeSettings::BakeSettings() : m_CubeSize(256), m_IrradianceSize(32), m_BrdfSize(128), m_SampleCount(1024), m_MinSpecularSize(16), m_IncludeBrdfLut(true)
    {
    }

    const char* GetCubeFaceLiteral(CubeFace face)
    {
        return face >= 0 && face < CUBE_FACE_COUNT ? CUBE_FACES[face].m_Name : "unknown";
    }

    uint32_t SpecularMipCount(const BakeSettings& settings)
    {
        if (settings.m_CubeSize < 2 || (settings.m_CubeSize & (settings.m_CubeSize - 1)) ||
            !settings.m_MinSpecularSize || (settings.m_MinSpecularSize & (settings.m_MinSpecularSize - 1)))
        {
            return 0;
        }

        // Keep both the mirror and rough endpoints even for very small test cubes.
        uint32_t count = 2;
        for (uint32_t size = settings.m_CubeSize / 2; size > settings.m_MinSpecularSize; size >>= 1)
        {
            ++count;
        }

        return count;
    }

    float SpecularRoughness(uint32_t mip, uint32_t mip_count)
    {
        // Inverse of the preview's perceptual roughness to LOD curve.
        return 1.0f - sqrtf(1.0f - (float)mip / (mip_count - 1));
    }

    bool IsValidImage(const Image& image)
    {
        if (!image.m_Data || image.m_Format != PIXEL_FORMAT_RGBA32F || !image.m_Width || !image.m_Height ||
            image.m_Width > 65535 || image.m_Height > 65535 ||
            uint64_t(image.m_Width) * image.m_Height * 4 * sizeof(float) != image.m_DataSize)
        {
            return false;
        }

        const uint32_t count = image.m_Width * image.m_Height * 4;
        for (uint32_t i = 0; i < count; ++i)
        {
            if (!(image.m_Data[i] >= 0.0f && image.m_Data[i] <= FLT_MAX))
            {
                return false;
            }
        }

        return true;
    }

    Result LoadHDR(const void* data, uint32_t data_size, Image* image)
    {
        if (!image || image->m_Data || !data || !data_size || data_size > 0x7fffffffu)
        {
            return RESULT_INVALID_ARGUMENT;
        }

        *image = Image();
        dmImage::ImageInfo info;
        if (!dmImage::IsHDR(data, data_size) || dmImage::GetInfo(data, data_size, &info) != dmImage::RESULT_OK ||
            !info.m_Height || uint64_t(info.m_Height) * 2 != info.m_Width || info.m_Width > 65535 ||
            uint64_t(info.m_Width) * info.m_Height * 16 > 0xffffffffu)
        {
            return RESULT_IMAGE_ERROR;
        }

        dmImage::Image decoded;
        if (dmImage::Load(data, data_size, false, false, &decoded) != dmImage::RESULT_OK)
        {
            return RESULT_IMAGE_ERROR;
        }

        Image loaded;
        loaded.m_Width = decoded.m_Width;
        loaded.m_Height = decoded.m_Height;
        loaded.m_DataSize = decoded.m_Width * decoded.m_Height * 16;
        loaded.m_Data = (float*)decoded.m_Buffer;
        if (!IsValidImage(loaded))
        {
            dmImage::Free(&decoded);
            return RESULT_IMAGE_ERROR;
        }

        *image = loaded;
        return RESULT_OK;
    }

    void FreeImage(Image* image)
    {
        if (image)
        {
            free(image->m_Data);
            *image = Image();
        }
    }

    void DeleteBakeResult(BakeResult* result)
    {
        if (result)
        {
            for (uint32_t i = 0; i < result->m_ImageCount; ++i)
            {
                FreeImage(&result->m_Images[i].m_Image);
            }

            delete[] result->m_Images;
            delete result;
        }
    }

    struct HDRWriter
    {
        FILE* m_File;
        bool  m_Failed;
    };

    static void WriteHDRBytes(void* context, void* data, int size)
    {
        HDRWriter* writer = (HDRWriter*)context;
        if (fwrite(data, 1, size, writer->m_File) != (size_t)size)
        {
            writer->m_Failed = true;
        }
    }

    static bool WriteHDRFile(const char* path, const Image& image)
    {
        HDRWriter writer = { fopen(path, "wb"), false };
        if (!writer.m_File)
        {
            return false;
        }

        bool ok = stbi_write_hdr_to_func(WriteHDRBytes, &writer, image.m_Width, image.m_Height, 4, image.m_Data) != 0;
        int close_result = fclose(writer.m_File);
        return ok && !writer.m_Failed && close_result == 0;
    }

    Result WritePNG(const char* path, const Image& image)
    {
        if (!path || !IsValidImage(image))
        {
            return RESULT_INVALID_ARGUMENT;
        }

        dmSys::StatInfo info;
        if (dmSys::Stat(path, &info) == dmSys::RESULT_OK)
        {
            return RESULT_IO_ERROR;
        }

        uint32_t count = image.m_Width * image.m_Height * 4;
        uint8_t* pixels = (uint8_t*)malloc(count);
        if (!pixels)
        {
            return RESULT_OUT_OF_MEMORY;
        }

        for (uint32_t i = 0; i < count; ++i)
        {
            float value = image.m_Data[i];
            pixels[i] = (uint8_t)((value > 1.0f ? 1.0f : value) * 255.0f + 0.5f);
        }

        HDRWriter writer = { fopen(path, "wb"), false };
        bool ok = false;
        if (writer.m_File)
        {
            ok = stbi_write_png_to_func(WriteHDRBytes, &writer, image.m_Width, image.m_Height, 4, pixels, image.m_Width * 4) != 0;
            ok = fclose(writer.m_File) == 0 && !writer.m_Failed && ok;
        }

        free(pixels);
        return ok ? RESULT_OK : RESULT_IO_ERROR;
    }

    const char* GetOutputTypeLiteral(OutputType type)
    {
        switch (type)
        {
            case OUTPUT_ENVIRONMENT:
            {
                return "environment";
            }
            case OUTPUT_IRRADIANCE:
            {
                return "irradiance";
            }
            case OUTPUT_SPECULAR:
            {
                return "specular";
            }
            case OUTPUT_BRDF_LUT:
            {
                return "brdf_lut";
            }
            default:
            {
                return "unknown";
            }
        }
    }

    static void OutputFilename(const BakeImage& output, char* filename, uint32_t capacity)
    {
        if (output.m_Type == OUTPUT_BRDF_LUT)
        {
            dmSnPrintf(filename, capacity, "brdf_lut_m0.hdr");
        }
        else
        {
            dmSnPrintf(filename, capacity, "%s_%s_m%u.hdr", GetOutputTypeLiteral(output.m_Type), GetCubeFaceLiteral(output.m_Face), output.m_MipLevel);
        }
    }

    static bool ValidateOutputs(const BakeResult& result, bool full)
    {
        if (!result.m_Images || !result.m_ImageCount)
        {
            return false;
        }

        bool lut_only = full && result.m_ImageCount == 1;
        const BakeSettings& settings = result.m_Settings;
        uint32_t cube_size = result.m_Images[0].m_Image.m_Width;
        uint32_t mip_count = full ? result.m_SpecularMipCount : 0;
        if (lut_only)
        {
            if (mip_count || !settings.m_IncludeBrdfLut || result.m_SourceWidth || result.m_SourceHeight)
            {
                return false;
            }
        }
        else if (full)
        {
            if (!mip_count || mip_count != SpecularMipCount(settings) || settings.m_CubeSize != cube_size ||
                result.m_ImageCount != 12 + 6 * mip_count + (settings.m_IncludeBrdfLut ? 1 : 0))
            {
                return false;
            }

            for (uint32_t i = 0; i < 27; ++i)
            {
                if (!(fabsf(result.m_DiffuseSH[i]) <= FLT_MAX))
                {
                    return false;
                }
            }
        }
        else if (result.m_ImageCount != 6)
        {
            return false;
        }

        for (uint32_t i = 0; i < result.m_ImageCount; ++i)
        {
            const BakeImage& output = result.m_Images[i];
            OutputType type = (lut_only || i >= 12 + 6 * mip_count) ? OUTPUT_BRDF_LUT :
                              i < 6 ? OUTPUT_ENVIRONMENT : i < 12 ? OUTPUT_IRRADIANCE : OUTPUT_SPECULAR;
            uint32_t mip = type == OUTPUT_SPECULAR ? (i - 12) / 6 : 0;
            CubeFace face = type == OUTPUT_BRDF_LUT ? CUBE_FACE_COUNT : (CubeFace)(i % 6);
            uint32_t size = type == OUTPUT_IRRADIANCE ? settings.m_IrradianceSize : type == OUTPUT_BRDF_LUT ? settings.m_BrdfSize : cube_size >> mip;
            if (output.m_Type != type || output.m_Face != face || output.m_MipLevel != mip ||
                output.m_Image.m_Width != size || output.m_Image.m_Height != size || !IsValidImage(output.m_Image))
            {
                return false;
            }

            if (type == OUTPUT_SPECULAR && output.m_Roughness != SpecularRoughness(mip, mip_count))
            {
                return false;
            }

            // RGBE's largest exponent is 127. Reject overflow rather than exporting black.
            for (uint32_t pixel = 0; pixel < size * size; ++pixel)
            {
                const float* rgb = output.m_Image.m_Data + pixel * 4;
                if (rgb[0] > 1.6947656946257677e38f || rgb[1] > 1.6947656946257677e38f || rgb[2] > 1.6947656946257677e38f)
                {
                    return false;
                }
            }
        }

        return true;
    }

    static bool WriteManifest(const BakeResult& result, const char* path, bool full)
    {
        FILE* manifest = fopen(path, "wb");
        if (!manifest)
        {
            return false;
        }

        const BakeSettings& settings = result.m_Settings;
        bool lut_only = full && result.m_ImageCount == 1;
        fprintf(manifest, "{\n  \"version\": %u,\n  \"generator\": \"iblc %s\",\n  \"backend\": \"%s\",\n",
                full ? 3 : 1, GetVersion(), GetBackendLiteral(result.m_Backend));
        if (lut_only)
        {
            fprintf(manifest, "  \"settings\": {\"brdf_size\": %u, \"sample_count\": %u", settings.m_BrdfSize, settings.m_SampleCount);
        }
        else
        {
            fprintf(manifest, "  \"source\": {\"projection\": \"equirectangular\", \"width\": %u, \"height\": %u},\n"
                    "  \"settings\": {\"cube_size\": %u", result.m_SourceWidth, result.m_SourceHeight, result.m_Images[0].m_Image.m_Width);
            if (full)
            {
                fprintf(manifest, ", \"irradiance_size\": %u, \"min_specular_size\": %u, \"sample_count\": %u",
                        settings.m_IrradianceSize, settings.m_MinSpecularSize, settings.m_SampleCount);
                if (settings.m_IncludeBrdfLut)
                {
                    fprintf(manifest, ", \"brdf_size\": %u", settings.m_BrdfSize);
                }
            }
        }

        fprintf(manifest,
                "},\n  \"color_space\": \"linear\",\n  \"row_order\": \"top_to_bottom\",\n"
                "  \"file_format\": \"radiance_rgbe\",\n  \"channels\": \"RGB\",\n  \"native_format\": \"RGBA32F\",\n");
        if (!lut_only)
        {
            fprintf(manifest,
                    "  \"color_primaries\": \"unchanged_from_input\",\n"
                    "  \"direction_formula\": \"normalize(forward + (2*u-1)*right + (2*v-1)*down)\",\n");
        }

        if (full && !lut_only)
        {
            fprintf(manifest,
                    "  \"irradiance_normalization\": \"E_over_pi\",\n"
                    "  \"diffuse_sh_basis\": [\"1\",\"y\",\"z\",\"x\",\"x*y\",\"y*z\",\"3*z*z-1\",\"x*z\",\"x*x-y*y\"],\n"
                    "  \"diffuse_sh\": [\n");
            for (uint32_t i = 0; i < 9; ++i)
            {
                const float* rgb = result.m_DiffuseSH + i * 3;
                fprintf(manifest, "    [%.9g, %.9g, %.9g]%s\n", rgb[0], rgb[1], rgb[2], i == 8 ? "" : ",");
            }

            fprintf(manifest,
                    "  ],\n  \"specular_distribution\": \"GGX\",\n  \"alpha_roughness\": \"perceptual_roughness_squared\",\n"
                    "  \"specular_mip_count\": %u,\n"
                    "  \"specular_lod\": \"perceptual_roughness * (2 - perceptual_roughness) * (specular_mip_count - 1)\",\n"
                    "  \"prefilter_sampling\": \"filtered_importance\",\n"
                    "  \"source_mips\": \"solid_angle_weighted_cubemap\",\n"
                    "  \"source_lod_bias\": {\"diffuse\": 0, \"specular\": 1},\n", result.m_SpecularMipCount);
        }

        if (full && settings.m_IncludeBrdfLut)
        {
            fprintf(manifest,
                    "  \"brdf\": {\"u\": \"NdotV\", \"v\": \"perceptual_roughness\", \"minimum_roughness\": 0.04, "
                    "\"visibility\": \"height_correlated_Smith_GGX\", \"channels\": \"R=A, G=B, B=0\", \"response\": \"f0*A + f90*B\", \"encoding\": \"linear_coefficients\"},\n");
        }

        fprintf(manifest, "  \"images\": [\n");
        for (uint32_t i = 0; i < result.m_ImageCount; ++i)
        {
            const BakeImage& output = result.m_Images[i];
            char filename[80];
            OutputFilename(output, filename, sizeof(filename));
            fprintf(manifest, "    {\"type\": \"%s\", \"mip\": %u, \"width\": %u, \"height\": %u, \"file\": \"%s\"",
                    GetOutputTypeLiteral(output.m_Type), output.m_MipLevel, output.m_Image.m_Width, output.m_Image.m_Height, filename);
            if (output.m_Type != OUTPUT_BRDF_LUT)
            {
                const CubeFaceInfo& face = CUBE_FACES[output.m_Face];
                fprintf(manifest, ", \"face\": \"%s\", \"face_index\": %u, \"forward\": [%.0f,%.0f,%.0f], \"right\": [%.0f,%.0f,%.0f], \"down\": [%.0f,%.0f,%.0f]",
                        face.m_Name, (uint32_t)output.m_Face, face.m_Forward[0], face.m_Forward[1], face.m_Forward[2],
                        face.m_Right[0], face.m_Right[1], face.m_Right[2], face.m_Down[0], face.m_Down[1], face.m_Down[2]);
            }

            if (output.m_Type == OUTPUT_SPECULAR)
            {
                fprintf(manifest, ", \"roughness\": %.9g", output.m_Roughness);
            }

            fprintf(manifest, "}%s\n", i + 1 == result.m_ImageCount ? "" : ",");
        }

        fprintf(manifest, "  ]\n}\n");
        bool ok = !ferror(manifest);
        return fclose(manifest) == 0 && ok;
    }

    static Result WriteOutputs(const BakeResult& result, const char* directory, bool full)
    {
        if (!directory || !directory[0] || strlen(directory) > 4000 || !ValidateOutputs(result, full))
        {
            return RESULT_INVALID_ARGUMENT;
        }

        if (dmSys::Mkdir(directory, 0755) != dmSys::RESULT_OK)
        {
            dmLogError("Failed to create output directory '%s'; expected a new directory with an existing parent.", directory);
            return RESULT_IO_ERROR;
        }

        char path[4096], filename[80];
        bool ok = true;
        uint32_t created = 0;
        for (uint32_t i = 0; i < result.m_ImageCount && ok; ++i)
        {
            OutputFilename(result.m_Images[i], filename, sizeof(filename));
            dmSnPrintf(path, sizeof(path), "%s/%s", directory, filename);
            ++created;
            ok = WriteHDRFile(path, result.m_Images[i].m_Image);
        }

        dmSnPrintf(path, sizeof(path), "%s/manifest.json", directory);
        if (ok)
        {
            ok = WriteManifest(result, path, full);
        }

        if (!ok)
        {
            dmLogError("Failed to write IBL data to '%s'.", directory);
            dmSys::Unlink(path);
            for (uint32_t i = 0; i < created; ++i)
            {
                OutputFilename(result.m_Images[i], filename, sizeof(filename));
                dmSnPrintf(path, sizeof(path), "%s/%s", directory, filename);
                dmSys::Unlink(path);
            }

            dmSys::Rmdir(directory);
            return RESULT_IO_ERROR;
        }

        return RESULT_OK;
    }

    Result WriteEnvironment(const BakeResult& result, const char* directory)
    {
        return WriteOutputs(result, directory, false);
    }

    Result WriteBakeResult(const BakeResult& result, const char* directory)
    {
        return WriteOutputs(result, directory, true);
    }

}
