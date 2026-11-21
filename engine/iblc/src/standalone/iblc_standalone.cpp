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

static void PrintUsage(FILE* stream)
{
    fprintf(stream,
            "Usage: iblc_standalone [--help | --version | --probe [backend]]\n"
            "       iblc_standalone --input panorama.hdr --output new-directory [--size 256] [--backend auto]\n"
            "Backends: auto, opengl, opengles, vulkan, metal, directx, webgpu.\n"
            "Baking currently requires Metal or Vulkan and a desktop graphics session.\n"
            "Input: linear 2:1 equirectangular Radiance HDR, north pole first.\n"
            "Output: six environment HDR faces at mip zero and manifest.json.\n"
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
    if (probe)
    {
        if (argc == 3 && !ParseBackend(argv[2], &params.m_Backend))
        {
            return 1;
        }
    }
    else
    {
        bool have_size = false;
        bool have_backend = false;
        for (int i = 1; i < argc; i += 2)
        {
            if (i + 1 >= argc || !argv[i + 1][0])
            {
                fprintf(stderr, "Missing value for '%s'.\n", argv[i]);
                return 1;
            }

            const char* option = argv[i];
            const char* value = argv[i + 1];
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

        if (!input || !output)
        {
            fprintf(stderr, "Baking requires --input and --output; see --help.\n");
            return 1;
        }

        dmSys::StatInfo info;
        if (dmSys::Stat(output, &info) == dmSys::RESULT_OK)
        {
            fprintf(stderr, "Output path '%s' already exists; choose a new directory.\n", output);
            return 1;
        }
    }

    Image source;
    if (!probe)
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
    else
    {
        result = BakeEnvironment(context, source, settings, &baked);
    }

    FreeImage(&source);
    Result destroy_result = DeleteContext(context);
    if (result == RESULT_OK)
    {
        result = destroy_result;
    }

    if (result == RESULT_OK && !probe)
    {
        result = WriteEnvironment(*baked, output);
        if (result == RESULT_OK)
        {
            printf("Wrote six %u x %u environment faces and manifest.json to '%s' using '%s'.\n", settings.m_CubeSize, settings.m_CubeSize, output, GetBackendLiteral(baked->m_Backend));
        }
    }

    DeleteBakeResult(baked);
    if (result != RESULT_OK)
    {
        fprintf(stderr, "IBL %s failed: %s\n", probe ? "probe" : "conversion", GetResultLiteral(result));
        return 1;
    }

    return 0;
}
