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

#include "testutil.h"
#include <dlib/dstrings.h>
#include <dlib/log.h>
#include <dlib/memory.h>
#include <dlib/path.h>
#include <stdarg.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

#if !defined(DM_HOSTFS)
    #define DM_HOSTFS ""
#endif

static void SetupFS()
{
#if defined(__EMSCRIPTEN__)
    // Pthreads send filesystem calls to the main runtime thread, which owns the mount.
    MAIN_THREAD_EM_ASM({
        if (!FS.analyzePath('/node_vfs').exists)
        {
            FS.mkdir('/node_vfs');
            if (ENVIRONMENT_IS_NODE)
            {
                FS.mount(NODEFS, { root: '.' }, '/node_vfs');
            }
        }
    });
#endif
}

namespace dmTestUtil
{

const char* MakeHostPath(char* dst, uint32_t dst_len, const char* path)
{
    SetupFS();

    int len = dmStrlCpy(dst, DM_HOSTFS, dst_len);
    if (len > 0 && dst[len-1] != '/')
        len = dmStrlCat(dst+len, "/", dst_len-len);
    dmStrlCat(dst+len, path, dst_len-len);

    dmPath::Normalize(dst, dst, dst_len);
    return dst;
}

const char* MakeHostPathf(char* dst, uint32_t dst_len, const char* path_format, ...)
{
    SetupFS();

    int len = dmStrlCpy(dst, DM_HOSTFS, dst_len);
    if (len > 0 && dst[len-1] != '/')
        len += dmStrlCat(dst+len, "/", dst_len-len);

    va_list argp;
    va_start(argp, path_format);
    vsnprintf(dst+len, dst_len-len, path_format, argp);
    va_end(argp);

    dmPath::Normalize(dst, dst, dst_len);
    return dst;
}

uint8_t* ReadFile(const char* path, uint32_t* file_size)
{
    SetupFS();

    FILE* f = fopen(path, "rb");
    if (!f)
    {
        dmLogError("Failed to load file %s", path);
        return 0;
    }

    if (fseek(f, 0, SEEK_END) != 0)
    {
        fclose(f);
        dmLogError("Failed to seek to end of file %s", path);
        return 0;
    }

    size_t size = (size_t)ftell(f);
    if (fseek(f, 0, SEEK_SET) != 0)
    {
        fclose(f);
        dmLogError("Failed to seek to start of file %s", path);
        return 0;
    }

    uint8_t* buffer = (uint8_t*)AlignedAlloc(16, size);
    if (!buffer)
    {
        fclose(f);
        return 0;
    }

    size_t nread = fread(buffer, 1, size, f);
    fclose(f);

    if (nread != size)
    {
        AlignedFree(buffer);
        dmLogError("Failed to read %u bytes from file %s", (uint32_t)size, path);
        return 0;
    }

    *file_size = size;
    return buffer;
}

uint8_t* ReadHostFile(const char* path, uint32_t* file_size)
{
    SetupFS();

    char path_buffer1[256];
    const char* file_path = dmTestUtil::MakeHostPath(path_buffer1, sizeof(path_buffer1), path);
    return dmTestUtil::ReadFile(file_path, file_size);
}


} // namespace
