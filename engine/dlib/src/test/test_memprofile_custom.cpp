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

#include <dlib/memprofile.h>
#include <dmsdk/dlib/memory.h>
#include <new>
#include <stdlib.h>

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

static unsigned int g_Allocations;
static unsigned int g_Frees;

void* operator new(size_t size)
{
    void* ptr = dmAlloc(size ? size : 1);
    if (!ptr)
    {
        abort();
    }

    ++g_Allocations;
    return ptr;
}

void operator delete(void* ptr) throw()
{
    ++g_Frees;
    dmFree(ptr);
}

// An extension replacing scalar new/delete must own the array and nothrow forms as well.
TEST(dmMemProfile, ExtensionOperators)
{
    unsigned int allocations = g_Allocations;
    unsigned int frees = g_Frees;
    void* a = ::operator new(32);
    void* b = ::operator new[](64);
    void* c = ::operator new(128, std::nothrow);
    void* d = ::operator new[](256, std::nothrow);
    ::operator delete(a);
    ::operator delete[](b);
    ::operator delete(c);
    ::operator delete[](d);
    ASSERT_EQ(allocations + 4, g_Allocations);
    ASSERT_EQ(frees + 4, g_Frees);
}

int main(int argc, char** argv)
{
    dmMemProfile::Initialize();
    jc_test_init(&argc, argv);
    int result = jc_test_run_all();
    dmMemProfile::Finalize();
    return result;
}
