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

    BakeSettings::BakeSettings() : m_CubeSize(256)
    {
    }

    const char* GetCubeFaceLiteral(CubeFace face)
    {
        return face >= 0 && face < CUBE_FACE_COUNT ? CUBE_FACES[face].m_Name : "unknown";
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

    Result WriteEnvironment(const BakeResult& result, const char* directory)
    {
        if (!directory || !directory[0] || strlen(directory) > 4000 || !result.m_Images || result.m_ImageCount != CUBE_FACE_COUNT)
        {
            return RESULT_INVALID_ARGUMENT;
        }

        const uint32_t size = result.m_Images[0].m_Image.m_Width;
        for (uint32_t i = 0; i < CUBE_FACE_COUNT; ++i)
        {
            const BakeImage& output = result.m_Images[i];
            if (output.m_Type != OUTPUT_ENVIRONMENT || output.m_Face != (CubeFace)i || output.m_MipLevel != 0 ||
                output.m_Image.m_Width != size || output.m_Image.m_Height != size || !IsValidImage(output.m_Image))
            {
                return RESULT_INVALID_ARGUMENT;
            }

            // RGBE's largest exponent is 127. Avoid the writer wrapping an
            // exponent of 128 to zero and silently exporting black radiance.
            for (uint32_t pixel = 0; pixel < size * size; ++pixel)
            {
                const float* rgb = output.m_Image.m_Data + pixel * 4;
                if (rgb[0] > 1.6947656946257677e38f || rgb[1] > 1.6947656946257677e38f || rgb[2] > 1.6947656946257677e38f)
                {
                    return RESULT_INVALID_ARGUMENT;
                }
            }
        }

        if (dmSys::Mkdir(directory, 0755) != dmSys::RESULT_OK)
        {
            dmLogError("Failed to create output directory '%s'; expected a new directory with an existing parent.", directory);
            return RESULT_IO_ERROR;
        }

        char path[4096];
        bool ok = true;
        uint32_t created = 0;
        for (uint32_t i = 0; i < CUBE_FACE_COUNT && ok; ++i)
        {
            dmSnPrintf(path, sizeof(path), "%s/environment_%s_m0.hdr", directory, CUBE_FACES[i].m_Name);
            ++created;
            ok = WriteHDRFile(path, result.m_Images[i].m_Image);
        }

        dmSnPrintf(path, sizeof(path), "%s/manifest.json", directory);
        if (ok)
        {
            FILE* manifest = fopen(path, "wb");
            if (manifest)
            {
                fprintf(manifest,
                        "{\n  \"version\": 1,\n  \"generator\": \"iblc %s\",\n  \"backend\": \"%s\",\n"
                        "  \"source\": {\"projection\": \"equirectangular\", \"width\": %u, \"height\": %u},\n"
                        "  \"settings\": {\"cube_size\": %u},\n"
                        "  \"color_space\": \"linear\",\n  \"color_primaries\": \"unchanged_from_input\",\n"
                        "  \"row_order\": \"top_to_bottom\",\n  \"file_format\": \"radiance_rgbe\",\n"
                        "  \"channels\": \"RGB\",\n  \"native_format\": \"RGBA32F\",\n"
                        "  \"direction_formula\": \"normalize(forward + (2*u-1)*right + (2*v-1)*down)\",\n"
                        "  \"images\": [\n",
                        GetVersion(), GetBackendLiteral(result.m_Backend), result.m_SourceWidth, result.m_SourceHeight, size);
                for (uint32_t i = 0; i < CUBE_FACE_COUNT; ++i)
                {
                    const CubeFaceInfo& face = CUBE_FACES[i];
                    fprintf(manifest,
                            "    {\"type\": \"environment\", \"face\": \"%s\", \"face_index\": %u, \"mip\": 0, \"width\": %u, \"height\": %u, "
                            "\"file\": \"environment_%s_m0.hdr\", \"forward\": [%.0f,%.0f,%.0f], \"right\": [%.0f,%.0f,%.0f], \"down\": [%.0f,%.0f,%.0f]}%s\n",
                            face.m_Name, i, size, size, face.m_Name, face.m_Forward[0], face.m_Forward[1], face.m_Forward[2],
                            face.m_Right[0], face.m_Right[1], face.m_Right[2], face.m_Down[0], face.m_Down[1], face.m_Down[2], i == CUBE_FACE_COUNT - 1 ? "" : ",");
                }

                fprintf(manifest, "  ]\n}\n");
                ok = !ferror(manifest);
                ok = fclose(manifest) == 0 && ok;
            }
            else
            {
                ok = false;
            }
        }

        if (!ok)
        {
            dmLogError("Failed to write environment data to '%s'.", directory);
            dmSys::Unlink(path);
            for (uint32_t i = 0; i < created; ++i)
            {
                dmSnPrintf(path, sizeof(path), "%s/environment_%s_m0.hdr", directory, CUBE_FACES[i].m_Name);
                dmSys::Unlink(path);
            }

            dmSys::Rmdir(directory);
            return RESULT_IO_ERROR;
        }

        return RESULT_OK;
    }

}
