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

#ifndef DMSDK_MEMORY_H
#define DMSDK_MEMORY_H

#include <stddef.h>

#if defined(__cplusplus)
extern "C" {
#endif

/*# Memory allocation
 * Allocations are attributed to the active memory scope when tracking is enabled.
 * Release ordinary blocks with dmFree and aligned blocks with dmAlignedFree.
 *
 * @document
 * @name Memory
 * @language C
 */

/*# allocate memory
 * @name dmAlloc
 * @param size [type:size_t] Number of bytes to allocate.
 * @return ptr [type:void*] Uninitialized storage, or null on failure.
 */
void* dmAlloc(size_t size);

/*# allocate zeroed memory
 * @name dmCalloc
 * @param count [type:size_t] Number of elements.
 * @param size [type:size_t] Size of each element in bytes.
 * @return ptr [type:void*] Zeroed storage, or null on overflow or allocation failure.
 */
void* dmCalloc(size_t count, size_t size);

/*# resize an allocation
 * The allocation keeps its original memory scope even if it moves.
 * A failed resize to a nonzero size leaves the original block valid.
 * @name dmRealloc
 * @param ptr [type:void*] A block from dmAlloc, dmCalloc or dmRealloc, or null to allocate a new block.
 * @param size [type:size_t] New size in bytes. Use dmFree to release the block.
 * @return ptr [type:void*] Resized storage, or null on failure.
 */
void* dmRealloc(void* ptr, size_t size);

/*# free memory
 * @name dmFree
 * @param ptr [type:void*] A block from dmAlloc, dmCalloc or dmRealloc. Null is allowed.
 */
void dmFree(void* ptr);

/*# allocate aligned memory
 * Release the returned block with dmAlignedFree.
 * @name dmAlignedAlloc
 * @param alignment [type:size_t] Power of two in bytes, at least the size of a pointer.
 * @param size [type:size_t] Number of bytes to allocate.
 * @return ptr [type:void*] Aligned storage, or null on failure.
 */
void* dmAlignedAlloc(size_t alignment, size_t size);

/*# free aligned memory
 * @name dmAlignedFree
 * @param ptr [type:void*] A block from dmAlignedAlloc. Null is allowed.
 */
void dmAlignedFree(void* ptr);

#if defined(__cplusplus)
}

// Keep existing C++ clients of dmMemory::AlignedMalloc and AlignedFree source compatible.
#include <dmsdk/dlib/memory.hpp>
#endif

#endif // DMSDK_MEMORY_H
