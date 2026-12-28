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

#include "array.h"

#include <stdlib.h>
#include <string.h>

namespace dmArrayUtil
{
    void SetCapacity(uint32_t capacity, uint32_t type_size, uintptr_t* first, uintptr_t* last, uintptr_t* end)
    {
        // Older SDKs allocate and release the backing array with new[] and delete[].
        uintptr_t previous = *first;
        SetCapacity(capacity, type_size, 0, first, last, end);
        if (previous != *first)
        {
            delete[] (uint8_t*)previous;
        }
    }

    void SetCapacity(uint32_t capacity, uint32_t type_size, uint32_t alignment, uintptr_t* first, uintptr_t* last, uintptr_t* end)
    {
        uintptr_t old_capacity = (*last - *first) / type_size;
        // early-out for now change
        if (capacity == old_capacity)
        {
            return;
        }

        if (capacity > UINT32_MAX / type_size)
        {
            abort();
        }

        uint32_t bytes = capacity * type_size;
        void* new_storage = 0;
        if (capacity)
        {
            if (!alignment)
            {
                new_storage = new uint8_t[bytes];
            }
            else if (dmMemory::AlignedMalloc(&new_storage, alignment, bytes) != dmMemory::RESULT_OK)
            {
                abort();
            }
        }

        uintptr_t old_size = (*end - *first) / type_size;
        // truncate size if the new capacity is less
        uintptr_t new_size = old_size < capacity ? old_size : capacity;

        // copy content if any
        if (new_size)
        {
            memcpy(new_storage, (void*)*first, type_size * new_size);
        }

        *first = (uintptr_t)new_storage;
        *end   = (uintptr_t)new_storage + (new_size * type_size);
        *last  = (uintptr_t)new_storage + bytes;
    }
}

