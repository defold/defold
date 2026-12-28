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

#include "memory.h"
#include "dalloca.h"
#include <stdlib.h>
#if defined(__ANDROID__) || defined(_MSC_VER)
#include <malloc.h>
#endif

static bool IsValidAlignment(size_t alignment)
{
    return alignment && !(alignment & (alignment - 1));
}

void* AlignedAlloc(size_t alignment, size_t size)
{
    if (!IsValidAlignment(alignment))
    {
        return 0;
    }

    // posix_memalign requires a multiple of sizeof(void*) even for byte arrays.
    if (alignment < sizeof(void*))
    {
        alignment = sizeof(void*);
    }

#if defined(__ANDROID__)
    return memalign(alignment, size);
#elif defined(_MSC_VER)
    return _aligned_malloc(size, alignment);
#else
    void* ptr;
    return posix_memalign(&ptr, alignment, size) == 0 ? ptr : 0;
#endif
}

void AlignedFree(void* ptr)
{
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
        if (!IsValidAlignment(alignment))
        {
            return RESULT_INVAL;
        }

        *memptr = AlignedAlloc(alignment, size);
        return *memptr ? RESULT_OK : RESULT_NOMEM;
    }

    void AlignedFree(void* memptr)
    {
        ::AlignedFree(memptr);
    }
}
