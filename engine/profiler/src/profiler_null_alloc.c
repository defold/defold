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

#include <stddef.h>

// Extender's debug variant supplies --wrap independently of the app manifest's
// profiler choice. Forward directly to libc when the game selects Profiler None.
// Release builds omit --wrap and never pull this object out of profilerext_null.
void* __real_calloc(size_t count, size_t size);
void* __real_realloc(void* ptr, size_t size);
void* __real_memalign(size_t alignment, size_t size);
int   __real_posix_memalign(void** ptr, size_t alignment, size_t size);

void* __wrap_calloc(size_t count, size_t size)
{
    return __real_calloc(count, size);
}

void* __wrap_realloc(void* ptr, size_t size)
{
    return __real_realloc(ptr, size);
}

void* __wrap_memalign(size_t alignment, size_t size)
{
    return __real_memalign(alignment, size);
}

int __wrap_posix_memalign(void** ptr, size_t alignment, size_t size)
{
    return __real_posix_memalign(ptr, alignment, size);
}

#if defined(__ANDROID__)
void* __real_malloc(size_t size);
void  __real_free(void* ptr);

void* __wrap_malloc(size_t size)
{
    return __real_malloc(size);
}

void __wrap_free(void* ptr)
{
    __real_free(ptr);
}

#endif
