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

#ifndef DM_MEMORY_H
#define DM_MEMORY_H

#include <dmsdk/dlib/memory.h>

#if defined(__cplusplus)
#include "memprofile.h"

namespace dmMemory
{
    // Keep libc's allocator and ownership rules, including failed realloc.
    inline void* RecordAllocation(void* ptr, size_t size)
    {
        if (const dmMemProfile::AllocationHooks* hooks = dmMemProfile::GetAllocationHooks())
        {
            return hooks->m_Allocate(ptr, size);
        }

        return ptr;
    }

    inline void RecordFree(void* ptr)
    {
        if (const dmMemProfile::AllocationHooks* hooks = dmMemProfile::GetAllocationHooks())
        {
            hooks->m_Free(ptr);
        }
    }

    inline void* ReallocWithCallback(void* ptr, size_t size, dmMemProfile::ReallocFn fn, void* context)
    {
        if (const dmMemProfile::AllocationHooks* hooks = dmMemProfile::GetAllocationHooks())
        {
            return hooks->m_Reallocate(fn, context, ptr, size);
        }

        return fn(context, ptr, size);
    }

}
#endif

#endif // DM_MEMORY_H
