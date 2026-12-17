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

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlib/sys.h>
#include "iblc.h"
#include "iblc_preview.h"

static void PrintUsage(FILE* stream)
{
    fprintf(stream,
            "Usage: iblc_standalone [--help | --version | --probe [backend]]\n"
            "       iblc_standalone --input panorama.hdr --output new-directory [--size 256] [--backend auto]\n"
            "       iblc_standalone --preview --input panorama.hdr [--output new-directory] [--exposure 0]\n"
            "       iblc_standalone --brdf-lut --output new-directory [--brdf-size 128] [--samples 1024]\n"
            "       --preview uses full PBR IBL; --reflection selects the unfiltered mirror diagnostic.\n"
            "       --ibl exports a full bake without opening the preview.\n"
            "       --no-brdf-lut skips the shared LUT for --ibl exports.\n"
            "       --diffuse sh|cubemap selects preview diffuse lighting (default sh).\n"
            "       --min-specular-size 16 sets the last mip size (power of two, capped at half --size).\n"
            "       PBR: --metallic 1 --roughness 0.25 (both in [0,1]).\n"
            "       Bake: --irradiance-size 32 --brdf-size 128 --samples 1024 (1..4096).\n"
            "       Full IBL requires a power-of-two --size >= 2.\n"
            "       Preview testing: --frames N --capture image.png (capture defaults to one frame).\n"
            "Backends: auto, opengl, opengles, vulkan, metal, directx, webgpu.\n"
            "Baking currently requires Metal or Vulkan and a desktop graphics session.\n"
            "Input: linear 2:1 equirectangular Radiance HDR, north pole first.\n"
            "Output: environment HDR faces and manifest.json; full IBL also includes\n"
            "        diffuse SH9, irradiance faces, specular roughness mips and an optional BRDF LUT.\n"
            "The output directory must not exist; its parent must exist.\n"
            "--probe creates and destroys a hidden graphics context.\n");
}

static bool ParseBackend(const char* value, dmIblc::Backend* backend)
{
    for (int i = dmIblc::BACKEND_AUTO; i <= dmIblc::BACKEND_WEBGPU; ++i)
    {
        if (!strcmp(value, dmIblc::GetBackendLiteral((dmIblc::Backend)i)))
        {
            *backend = (dmIblc::Backend)i;
            return true;
        }
    }

    fprintf(stderr, "Invalid backend '%s'; expected a backend listed in --help.\n", value);
    return false;
}

static dmIblc::Result ReadHDR(const char* path, dmIblc::Image* image)
{
    dmSys::StatInfo info;
    if (dmSys::Stat(path, &info) != dmSys::RESULT_OK || !dmSys::StatIsFile(&info) || !info.m_Size || info.m_Size > 0x7fffffff)
    {
        return dmIblc::RESULT_IO_ERROR;
    }

    void* data = malloc((size_t)info.m_Size);
    if (!data)
    {
        return dmIblc::RESULT_OUT_OF_MEMORY;
    }

    uint32_t loaded = 0;
    dmIblc::Result result = dmIblc::RESULT_IO_ERROR;
    if (dmSys::LoadResource(path, data, (uint32_t)info.m_Size, &loaded) == dmSys::RESULT_OK && loaded == info.m_Size)
    {
        result = dmIblc::LoadHDR(data, loaded, image);
    }

    free(data);
    return result;
}

int main(int argc, char** argv)
{
    using namespace dmIblc;
    if (argc == 1 || (argc == 2 && !strcmp(argv[1], "--help")))
    {
        PrintUsage(stdout);
        return 0;
    }

    if (argc == 2 && !strcmp(argv[1], "--version"))
    {
        printf("iblc %s\n", GetVersion());
        return 0;
    }

    ContextParams params;
    const bool probe = (argc == 2 || argc == 3) && !strcmp(argv[1], "--probe");
    const char* input = 0;
    const char* output = 0;
    BakeSettings settings;
    PreviewSettings preview_settings;
    bool preview = false;
    bool full = false;
    bool lut_only = false;
    if (probe)
    {
        if (argc == 3 && !ParseBackend(argv[2], &params.m_Backend))
        {
            return 1;
        }
    }
    else
    {
        bool have_size = false, have_min_size = false, have_diffuse = false;
        bool have_backend = false;
        bool have_exposure = false, have_frames = false, have_metallic = false, have_roughness = false;
        bool have_irradiance = false, have_brdf = false, have_samples = false;
        for (int i = 1; i < argc;)
        {
            const char* option = argv[i++];
            if (!strcmp(option, "--preview") && !preview)
            {
                preview = true;
                continue;
            }

            if (!strcmp(option, "--ibl") && !full)
            {
                full = true;
                continue;
            }

            if (!strcmp(option, "--brdf-lut") && !lut_only)
            {
                lut_only = true;
                continue;
            }

            if (!strcmp(option, "--no-brdf-lut") && settings.m_IncludeBrdfLut)
            {
                settings.m_IncludeBrdfLut = false;
                continue;
            }

            if (!strcmp(option, "--reflection") && !preview_settings.m_Reflection)
            {
                preview_settings.m_Reflection = true;
                continue;
            }

            if (i >= argc || !argv[i][0])
            {
                fprintf(stderr, "Missing value for '%s'.\n", option);
                return 1;
            }

            const char* value = argv[i++];
            if (!strcmp(option, "--input") && !input)
            {
                input = value;
            }
            else if (!strcmp(option, "--output") && !output)
            {
                output = value;
            }
            else if (!strcmp(option, "--backend") && !have_backend)
            {
                have_backend = true;
                if (!ParseBackend(value, &params.m_Backend))
                {
                    return 1;
                }
            }
            else if (!strcmp(option, "--diffuse") && !have_diffuse)
            {
                have_diffuse = true;
                if (strcmp(value, "sh") && strcmp(value, "cubemap"))
                {
                    fprintf(stderr, "Invalid diffuse mode '%s'. Expected sh or cubemap.\n", value);
                    return 1;
                }

                preview_settings.m_UseSH = !strcmp(value, "sh");
            }
            else if (!strcmp(option, "--capture") && !preview_settings.m_Capture)
            {
                preview_settings.m_Capture = value;
            }
            else if ((!strcmp(option, "--exposure") && !have_exposure) ||
                     (!strcmp(option, "--metallic") && !have_metallic) ||
                     (!strcmp(option, "--roughness") && !have_roughness))
            {
                bool exposure = !strcmp(option, "--exposure");
                float low = exposure ? -20.0f : 0.0f, high = exposure ? 20.0f : 1.0f;
                char* end;
                errno = 0;
                float number = strtof(value, &end);
                if (end == value || *end || errno == ERANGE || !(number >= low && number <= high))
                {
                    fprintf(stderr, "Invalid %s '%s'; expected a finite value in [%g,%g].\n", option, value, low, high);
                    return 1;
                }

                if (exposure)
                {
                    have_exposure = true;
                    preview_settings.m_Exposure = number;
                }
                else if (!strcmp(option, "--metallic"))
                {
                    have_metallic = true;
                    preview_settings.m_Metallic = number;
                }
                else
                {
                    have_roughness = true;
                    preview_settings.m_Roughness = number;
                }
            }
            else if ((!strcmp(option, "--irradiance-size") && !have_irradiance) ||
                     (!strcmp(option, "--min-specular-size") && !have_min_size) ||
                     (!strcmp(option, "--brdf-size") && !have_brdf) ||
                     (!strcmp(option, "--samples") && !have_samples))
            {
                char* end;
                errno = 0;
                unsigned long number = strtoul(value, &end, 10);
                if (value[0] < '0' || value[0] > '9' || *end || errno == ERANGE || !number || number > 4096)
                {
                    fprintf(stderr, "Invalid %s '%s'; expected an integer in [1,4096].\n", option, value);
                    return 1;
                }

                if (!strcmp(option, "--irradiance-size"))
                {
                    have_irradiance = true;
                    settings.m_IrradianceSize = number;
                }
                else if (!strcmp(option, "--min-specular-size"))
                {
                    if (number & (number - 1))
                    {
                        fprintf(stderr, "Invalid minimum specular size '%s'. Expected a power of two.\n", value);
                        return 1;
                    }

                    have_min_size = true;
                    settings.m_MinSpecularSize = number;
                }
                else if (!strcmp(option, "--brdf-size"))
                {
                    have_brdf = true;
                    settings.m_BrdfSize = number;
                }
                else
                {
                    have_samples = true;
                    settings.m_SampleCount = number;
                }
            }
            else if (!strcmp(option, "--frames") && !have_frames)
            {
                have_frames = true;
                char* end;
                errno = 0;
                unsigned long count = strtoul(value, &end, 10);
                if (value[0] < '0' || value[0] > '9' || *end || errno == ERANGE || !count || count > 10000)
                {
                    fprintf(stderr, "Invalid frame count '%s'; expected an integer in [1,10000].\n", value);
                    return 1;
                }

                preview_settings.m_FrameCount = count;
            }
            else if (!strcmp(option, "--size") && !have_size)
            {
                have_size = true;
                char* end;
                errno = 0;
                unsigned long size = strtoul(value, &end, 10);
                if (value[0] < '0' || value[0] > '9' || *end || errno == ERANGE || size == 0 || size > 65535 || uint64_t(size) * size * 16 >= 0x80000000u)
                {
                    fprintf(stderr, "Invalid cube size '%s'; expected a positive integer with less than 2 GiB per RGBA32F face.\n", value);
                    return 1;
                }

                settings.m_CubeSize = (uint32_t)size;
            }
            else
            {
                fprintf(stderr, "Unknown or repeated option '%s'; see --help.\n", option);
                return 1;
            }
        }

        if (lut_only && (input || full || preview || have_size || have_min_size || have_irradiance || !output))
        {
            fprintf(stderr, "Use --brdf-lut with --output and optional --brdf-size, --samples and --backend.\n");
            return 1;
        }

        if (!lut_only && (!input || (!preview && !output)))
        {
            fprintf(stderr, "Baking requires --input and either --output or --preview; see --help.\n");
            return 1;
        }

        if (have_diffuse && (!preview || preview_settings.m_Reflection))
        {
            fprintf(stderr, "--diffuse requires a PBR preview.\n");
            return 1;
        }

        if (!settings.m_IncludeBrdfLut && (!full || preview || have_brdf))
        {
            fprintf(stderr, "--no-brdf-lut requires --ibl without --preview or --brdf-size.\n");
            return 1;
        }

        if (!preview && (have_exposure || have_frames || have_metallic || have_roughness || preview_settings.m_Reflection || preview_settings.m_Capture))
        {
            fprintf(stderr, "Preview options require --preview.\n");
            return 1;
        }

        full = full || (preview && !preview_settings.m_Reflection);
        if (!full && !lut_only && (have_irradiance || have_min_size || have_brdf || have_samples))
        {
            fprintf(stderr, "IBL bake options require --ibl or a PBR --preview.\n");
            return 1;
        }

        if (full && (settings.m_CubeSize < 2 || (settings.m_CubeSize & (settings.m_CubeSize - 1))))
        {
            fprintf(stderr, "Invalid IBL cube size %u; expected a power of two >= 2.\n", settings.m_CubeSize);
            return 1;
        }

        if (preview)
        {
            params.m_WindowWidth = 800;
            params.m_WindowHeight = 600;
            if (preview_settings.m_Capture && !have_frames)
            {
                preview_settings.m_FrameCount = 1;
            }
        }

        dmSys::StatInfo info;
        if (preview_settings.m_Capture && dmSys::Stat(preview_settings.m_Capture, &info) == dmSys::RESULT_OK)
        {
            fprintf(stderr, "Capture path '%s' already exists.\n", preview_settings.m_Capture);
            return 1;
        }

        if (output && dmSys::Stat(output, &info) == dmSys::RESULT_OK)
        {
            fprintf(stderr, "Output path '%s' already exists; choose a new directory.\n", output);
            return 1;
        }
    }

    Image source;
    if (!probe && !lut_only)
    {
        Result result = ReadHDR(input, &source);
        if (result != RESULT_OK)
        {
            fprintf(stderr, "Failed to load HDR panorama '%s': %s\n", input, GetResultLiteral(result));
            return 1;
        }
    }

    HContext context;
    Result result = NewContext(params, &context);
    if (result != RESULT_OK)
    {
        FreeImage(&source);
        fprintf(stderr, "Failed to create IBL context for backend '%s': %s\n", GetBackendLiteral(params.m_Backend), GetResultLiteral(result));
        return 1;
    }

    BakeResult* baked = 0;
    if (probe)
    {
        printf("IBL graphics context created with backend '%s'.\n", GetBackendLiteral(GetBackend(context)));
    }
    else if (lut_only)
    {
        result = BakeBrdfLut(context, settings, &baked);
    }
    else
    {
        result = full ? BakeIBL(context, source, settings, &baked) : BakeEnvironment(context, source, settings, &baked);
    }

    FreeImage(&source);
    if (result == RESULT_OK && output)
    {
        result = (full || lut_only) ? WriteBakeResult(*baked, output) : WriteEnvironment(*baked, output);
        if (result == RESULT_OK)
        {
            printf("Wrote %u images and manifest.json to '%s' using '%s'.\n", baked->m_ImageCount, output, GetBackendLiteral(baked->m_Backend));
        }
    }

    if (result == RESULT_OK && preview)
    {
        result = Preview(context, *baked, preview_settings);
    }

    Result destroy_result = DeleteContext(context);
    if (result == RESULT_OK)
    {
        result = destroy_result;
    }

    DeleteBakeResult(baked);
    if (result != RESULT_OK)
    {
        fprintf(stderr, "IBL %s failed: %s\n", probe ? "probe" : "conversion", GetResultLiteral(result));
        return 1;
    }

    return 0;
}
