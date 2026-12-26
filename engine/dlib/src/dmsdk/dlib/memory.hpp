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

#ifndef DMSDK_MEMORY_HPP
#define DMSDK_MEMORY_HPP

#include <dmsdk/dlib/memory.h>

/*# Memory API documentation
 * Memory allocation functions
 *
 * @document
 * @name Memory
 * @namespace dmMemory
 * @language C++
 */

namespace dmMemory
{
    /*# allocate memory
     * @name Malloc
     * @param size [type:size_t] Number of bytes to allocate.
     * @return ptr [type:void*] Uninitialized storage, or null on failure. Release with dmMemory::Free.
     */
    inline void* Malloc(size_t size)
    {
        return dmAlloc(size);
    }

    /*# allocate zeroed memory
     * @name Calloc
     * @param count [type:size_t] Number of elements.
     * @param size [type:size_t] Size of each element in bytes.
     * @return ptr [type:void*] Zeroed storage, or null on failure. Release with dmMemory::Free.
     */
    inline void* Calloc(size_t count, size_t size)
    {
        return dmCalloc(count, size);
    }

    /*# resize an allocation
     * @name Realloc
     * @param ptr [type:void*] An ordinary allocation, or null to allocate a new block.
     * @param size [type:size_t] New size in bytes.
     * @return ptr [type:void*] Resized storage, or null on failure. Release with dmMemory::Free.
     */
    inline void* Realloc(void* ptr, size_t size)
    {
        return dmRealloc(ptr, size);
    }

    /*# free memory
     * @name Free
     * @param ptr [type:void*] A block from Malloc, Calloc or Realloc. Null is allowed.
     */
    inline void Free(void* ptr)
    {
        dmFree(ptr);
    }

    /*# allocate aligned memory
     * @name AlignedAlloc
     * @param alignment [type:size_t] Power of two in bytes, at least the size of a pointer.
     * @param size [type:size_t] Number of bytes to allocate.
     * @return ptr [type:void*] Aligned storage, or null on failure. Release with dmMemory::AlignedFree.
     */
    inline void* AlignedAlloc(size_t alignment, size_t size)
    {
        return dmAlignedAlloc(alignment, size);
    }

    /*# aligned memory allocation result
     *
     * Aligned memory allocation result
     *
     * @enum
     * @name Result
     * @member dmMemory::RESULT_OK 0
     * @member dmMemory::RESULT_INVAL -1
     * @member dmMemory::RESULT_NOMEM -2
     */
    enum Result
    {
        RESULT_OK             = 0,
        RESULT_INVAL          = -1,
        RESULT_NOMEM          = -2,
    };

    /*#
     * Allocate size bytes of uninitialized storage whose alignment is specified by alignment.
     * @name AlignedMalloc
     * @param memptr [type: void**] Pointer to a void* where the allocated pointer address should be stored.
     * @param alignment [type: uint32_t] The alignment value, which must be an integer power of 2.
     * @param size [type: uint32_t] Size of the requested memory allocation.
     * @return result [type: Result] Returns RESULT_OK on success, RESULT_INVAL if alignment is not a power of 2 and RESULT_NOMEM if out of memory.
     */
    Result AlignedMalloc(void** memptr, unsigned int alignment, unsigned int size);

    /*#
     * Frees a block from dmMemory::AlignedAlloc or dmMemory::AlignedMalloc.
     * @name AlignedFree
     * @param memptr [type: void*] A pointer to the aligned block. Null is allowed.
     */
    void AlignedFree(void* memptr);
}

#endif // DMSDK_MEMORY_HPP
