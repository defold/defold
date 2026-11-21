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

#include <stdio.h>
#include <string.h>

#include "iblc.h"

static void PrintUsage(FILE* stream)
{
    fprintf(stream, "Usage: iblc_standalone [--help | --version | --probe [backend]]\n");
    fprintf(stream, "Backends: auto, opengl, opengles, vulkan, metal, directx, webgpu.\n");
    fprintf(stream, "--probe creates and destroys a hidden graphics context. Baking is not implemented yet.\n");
}

int main(int argc, char** argv)
{
    if (argc == 1 || (argc == 2 && strcmp(argv[1], "--help") == 0))
    {
        PrintUsage(stdout);
        return 0;
    }

    if (argc == 2 && strcmp(argv[1], "--version") == 0)
    {
        printf("iblc %s\n", dmIblc::GetVersion());
        return 0;
    }

    if ((argc == 2 || argc == 3) && strcmp(argv[1], "--probe") == 0)
    {
        dmIblc::ContextParams params;
        if (argc == 3)
        {
            int backend;
            for (backend = dmIblc::BACKEND_AUTO; backend <= dmIblc::BACKEND_WEBGPU; ++backend)
            {
                if (strcmp(argv[2], dmIblc::GetBackendLiteral((dmIblc::Backend)backend)) == 0)
                {
                    break;
                }
            }

            if (backend > dmIblc::BACKEND_WEBGPU)
            {
                fprintf(stderr, "Invalid backend '%s'; expected a backend listed in --help.\n", argv[2]);
                return 1;
            }

            params.m_Backend = (dmIblc::Backend)backend;
        }

        dmIblc::HContext context;
        dmIblc::Result result = dmIblc::NewContext(params, &context);
        if (result != dmIblc::RESULT_OK)
        {
            fprintf(stderr, "Failed to create IBL context for backend '%s': %s\n", dmIblc::GetBackendLiteral(params.m_Backend), dmIblc::GetResultLiteral(result));
            return 1;
        }

        printf("IBL graphics context created with backend '%s'.\n", dmIblc::GetBackendLiteral(dmIblc::GetBackend(context)));
        result = dmIblc::DeleteContext(context);
        if (result != dmIblc::RESULT_OK)
        {
            fprintf(stderr, "Failed to destroy IBL context: %s\n", dmIblc::GetResultLiteral(result));
            return 1;
        }

        return 0;
    }

    fprintf(stderr, "Invalid arguments; expected --help, --version or --probe [backend].\n");
    PrintUsage(stderr);
    return 1;
}
