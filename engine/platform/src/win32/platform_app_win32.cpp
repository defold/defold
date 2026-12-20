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

#include "../platform_app.h"
#include <Windows.h>
#include <limits.h>
#include <locale.h>
#include <stdio.h>
#include <dlib/array.h>

namespace dmPlatform
{
    int RunWindowsMain(int argc, const wchar_t* const* argv, int (*main_fn)(int, char**))
    {
        // Match the UTF-8 paths passed to fopen while keeping numeric options independent of the user's locale.
        if (!setlocale(LC_CTYPE, ".UTF8"))
        {
            fprintf(stderr, "Failed to enable UTF-8 file paths.\n");
            return 1;
        }

        dmArray<char*> arguments;
        arguments.SetCapacity(argc + 1);
        dmArray<char> utf8;
        int bytes = 0;
        for (int i = 0; i < argc; ++i)
        {
            int size = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, 0, 0, 0, 0);
            if (!size || size > INT_MAX - bytes)
            {
                return 1;
            }

            bytes += size;
        }

        utf8.SetCapacity(bytes);
        char* next = utf8.Begin();
        for (int i = 0; i < argc; ++i)
        {
            int size = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, next, bytes, 0, 0);
            if (!size)
            {
                return 1;
            }

            arguments.Push(next);
            next += size;
            bytes -= size;
        }

        arguments.Push(0);
        return main_fn(argc, arguments.Begin());
    }

}
