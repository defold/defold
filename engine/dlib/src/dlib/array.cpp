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

#include <string.h>

namespace dmArrayUtil
{
    void SetCapacity(uint32_t capacity, uint32_t type_size, uint32_t alignment, uintptr_t* first, uintptr_t* last, uintptr_t* end)
    {
        uintptr_t old_capacity = (*last - *first) / type_size;
        // early-out for now change
        if (capacity == old_capacity)
            return;

        // new backing storage
        if (capacity > UINT32_MAX / type_size)
        {
            return;
        }

        const size_t storage_alignment = alignment < sizeof(void*) ? sizeof(void*) : alignment;
        const size_t storage_size = (size_t)capacity * type_size;
        void* new_storage = capacity ? AlignedAlloc(storage_alignment, storage_size) : 0;
        if (capacity && !new_storage)
        {
            return;
        }

        uintptr_t old_size = (*end - *first) / type_size;
        // truncate size if the new capacity is less
        uintptr_t new_size = old_size < capacity ? old_size : capacity;

        // copy content if any
        if (*first)
        {
            if (new_size)
                memcpy(new_storage, (void *)*first, (size_t)(type_size * (size_t)new_size));
            AlignedFree((void*)*first);
        }

        *first = (uintptr_t)new_storage;
        *end   = (uintptr_t)new_storage + (new_size * type_size);
        *last  = (uintptr_t)new_storage + storage_size;
    }
}

