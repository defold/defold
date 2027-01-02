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

#define DM_MEMORY_IMPLEMENTATION
#include "memory.h"
#include <stdlib.h>
#include <errno.h>
#if defined(__ANDROID__) || defined(_MSC_VER) || defined(DM_USE_MEMALIGN)
#include <malloc.h>
#endif

void* Alloc(size_t size)
{
    return dmMemory::RecordAllocation(malloc(size), size);
}

void* Calloc(size_t count, size_t size)
{
    void* ptr = calloc(count, size);
    return ptr ? dmMemory::RecordAllocation(ptr, count * size) : 0;
}

static void* NativeRealloc(void*, void* ptr, size_t size)
{
    return realloc(ptr, size);
}

void* Realloc(void* ptr, size_t size)
{
    return dmMemory::ReallocWithCallback(ptr, size, NativeRealloc, 0);
}

void Free(void* ptr)
{
    dmMemory::RecordFree(ptr);
    free(ptr);
}

static dmMemory::Result AllocateAligned(void** memptr, size_t alignment, size_t size)
{
    if (!alignment || (alignment & (alignment - 1)))
    {
        return dmMemory::RESULT_INVAL;
    }

    // posix_memalign requires a multiple of sizeof(void*) even for byte arrays.
    if (alignment < sizeof(void*))
    {
        alignment = sizeof(void*);
    }

#if defined(_MSC_VER)
    *memptr = _aligned_malloc(size, alignment);
#elif defined(__ANDROID__) || defined(DM_USE_MEMALIGN)
    *memptr = memalign(alignment, size);
#elif defined(__GNUC__)
    int error = posix_memalign(memptr, alignment, size);
    if (error)
    {
        return error == EINVAL ? dmMemory::RESULT_INVAL : dmMemory::RESULT_NOMEM;
    }

#else
    #error "Aligned allocation not implemented for this platform."
#endif
    if (!*memptr)
    {
        return dmMemory::RESULT_NOMEM;
    }

    dmMemory::RecordAllocation(*memptr, size);
    return dmMemory::RESULT_OK;
}

void* AlignedAlloc(size_t alignment, size_t size)
{
    void* ptr = 0;
    if (alignment < sizeof(void*) || AllocateAligned(&ptr, alignment, size) != dmMemory::RESULT_OK)
    {
        return 0;
    }

    return ptr;
}

void AlignedFree(void* ptr)
{
    dmMemory::RecordFree(ptr);
#if defined(_MSC_VER)
    _aligned_free(ptr);
#else
    free(ptr);
#endif
}

namespace dmMemory
{
    Result AlignedMalloc(void** memptr, unsigned alignment, unsigned size)
    {
        return AllocateAligned(memptr, alignment, size);
    }

    // Keep the original C++ symbol for extensions compiled with an older SDK.
    void AlignedFree(void* memptr)
    {
        ::AlignedFree(memptr);
    }
}
