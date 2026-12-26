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

#include <dmsdk/dlib/atomic.h>
#include <dmsdk/dlib/memory.h>
#include <stdint.h>

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

// Taking the addresses forces the SDK atomics used by scope caches to link even without inlining.
TEST(dmMemoryC, ScopeCacheAtomics)
{
    int32_atomic_t cache = 0;
    void(*volatile store)(int32_atomic_t*, int32_t) = dmAtomicStoreRelease32;
    int32_t(*volatile load)(int32_atomic_t*) = dmAtomicLoadAcquire32;
    store(&cache, 123);
    ASSERT_EQ(123, load(&cache));
}

// Compile the SDK header as C and verify ordinary allocations, zeroing and growth.
TEST(dmMemoryC, OrdinaryBlocks)
{
    uint8_t* bytes = dmAlloc(16);
    ASSERT_TRUE(bytes != 0);
    bytes[15] = 123;
    bytes = dmRealloc(bytes, 32);
    ASSERT_TRUE(bytes != 0);
    ASSERT_EQ(123, bytes[15]);
    dmFree(bytes);

    bytes = dmCalloc(4, 8);
    ASSERT_TRUE(bytes != 0);
    for (size_t i = 0; i < 32; ++i)
    {
        ASSERT_EQ(0, bytes[i]);
    }

    dmFree(bytes);

    bytes = dmRealloc(0, 64);
    ASSERT_TRUE(bytes != 0);
    dmFree(bytes);
    dmFree(0);
}

// Aligned blocks have a separate release function on platforms with a distinct aligned heap.
TEST(dmMemoryC, AlignedBlocks)
{
    void* ptr = dmAlignedAlloc(64, 77);
    ASSERT_TRUE(ptr != 0);
    ASSERT_EQ(0U, (uintptr_t)ptr % 64);
    dmAlignedFree(ptr);
    dmAlignedFree(0);
    ASSERT_TRUE(dmAlignedAlloc(0, 64) == 0);
    ASSERT_TRUE(dmAlignedAlloc(24, 64) == 0);
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
