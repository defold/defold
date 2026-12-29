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

// C++ can allocate and release aligned blocks directly through the C API.
TEST(dmMemory, AlignedAlloc)
{
    const size_t alignments[] = { 8, 16, 16 * 1024 };
    for (size_t i = 0; i < sizeof(alignments) / sizeof(alignments[0]); ++i)
    {
        void* block = AlignedAlloc(alignments[i], 1024);
        ASSERT_TRUE(block != 0);
        ASSERT_EQ(0U, (uintptr_t)block % alignments[i]);
        AlignedFree(block);
    }

    ASSERT_TRUE(AlignedAlloc(7, 1024) == 0);
}

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable:4996)
#endif

// Container elements can have a smaller alignment than the platform allocator accepts.
TEST(dmMemory, SmallAlignments)
{
    for (unsigned alignment = 1; alignment <= 4; alignment *= 2)
    {
        void* data = 0;
        ASSERT_EQ(dmMemory::RESULT_OK, dmMemory::AlignedMalloc(&data, alignment, 3 * alignment));
        ASSERT_NE((void*)0, data);
        ASSERT_EQ(0u, (uintptr_t)data % alignment);
        dmMemory::AlignedFree(data);
    }
}

// Existing extensions can still check result codes and release through either spelling.
TEST(dmMemory, DeprecatedAlignedMalloc)
{
    using namespace dmMemory;
    void* block = 0;
    ASSERT_EQ(RESULT_OK, dmMemory::AlignedMalloc(&block, 16 * 1024, 1024));
    ASSERT_TRUE(block != 0);
    ASSERT_EQ(0U, (uintptr_t)block % (16 * 1024));
    dmMemory::AlignedFree(block);

    block = 0;
    ASSERT_EQ(RESULT_INVAL, dmMemory::AlignedMalloc(&block, 7, 1024));
    AlignedFree(block);
}

#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

int main(int argc, char **argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
