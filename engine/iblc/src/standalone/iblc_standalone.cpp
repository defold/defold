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
    fprintf(stream, "Usage: iblc_standalone [--help | --version]\n");
    fprintf(stream, "IBL compiler scaffold. Baking is not implemented yet.\n");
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

    fprintf(stderr, "Invalid arguments; expected --help or --version.\n");
    PrintUsage(stderr);
    return 1;
}
