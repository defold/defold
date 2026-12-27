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

#include <stdint.h>
#include <stdio.h>
#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include <dmsdk/dlib/memory.hpp>

// Importing dmMemory must keep the C names unambiguous and allow mixed allocation and release.
TEST(dmMemory, Malloc)
{
    using namespace dmMemory;
    uint8_t* bytes = (uint8_t*)dmMemory::Malloc(16);
    ASSERT_TRUE(bytes != 0);
    bytes[15] = 42;
    bytes = (uint8_t*)Realloc(bytes, 32);
    ASSERT_TRUE(bytes != 0);
    ASSERT_EQ(42, bytes[15]);
    dmMemory::Free(bytes);

    bytes = (uint8_t*)Calloc(4, 8);
    ASSERT_TRUE(bytes != 0);
    ASSERT_EQ(0, bytes[31]);
    bytes = (uint8_t*)dmMemory::Realloc(bytes, 64);
    ASSERT_TRUE(bytes != 0);
    Free(bytes);

    void* aligned = AlignedAlloc(64, 77);
    ASSERT_TRUE(aligned != 0);
    ASSERT_EQ(0U, (uintptr_t)aligned % 64);
    AlignedFree(aligned);
}

// The original result-returning C++ API must still honor alignments larger than the block.
TEST(dmMemory, AlignedMalloc)
{
    void* dummy = 0;
    ASSERT_EQ(dmMemory::RESULT_OK, dmMemory::AlignedMalloc(&dummy, 8, 1024));
    ASSERT_TRUE(dummy != 0);
    ASSERT_EQ(0U, (uintptr_t)dummy % 8);
    dmMemory::AlignedFree(dummy);
    dummy = 0;

    ASSERT_EQ(dmMemory::RESULT_OK, dmMemory::AlignedMalloc(&dummy, 16, 1024));
    ASSERT_TRUE(dummy != 0);
    ASSERT_EQ(0U, (uintptr_t)dummy % 16);
    dmMemory::AlignedFree(dummy);
    dummy = 0;

    ASSERT_EQ(dmMemory::RESULT_OK, dmMemory::AlignedMalloc(&dummy, 1024 * 16, 1024));
    ASSERT_TRUE(dummy != 0);
    ASSERT_EQ(0U, (uintptr_t)dummy % (1024 * 16));
    dmMemory::AlignedFree(dummy);
    dummy = 0;

    // Trying to allocate with non-power-of-2 alignment should fail with RESULT_INVAL.
    ASSERT_EQ(dmMemory::RESULT_INVAL, dmMemory::AlignedMalloc(&dummy, 7, 1024));
    dmMemory::AlignedFree(dummy);
    dummy = 0;
}

int main(int argc, char **argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
