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

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include <dlib/memprofile.h>
#include <dmsdk/dlib/memory.h>

#include "../profiler_private.h"
#include "../profiler.h"

// A game requesting detailed memory must not activate hooks in the null profiler.
TEST(ProfilerExt, NoMemoryTracking)
{
    dmProfiler::InitializeMemoryProfiler(true);
    DM_MEMORY_SCOPE("Ignored");
    ASSERT_FALSE(dmMemProfile::AreScopesEnabled());
    // Debug app manifests can retain --wrap even when the profiler is excluded.
    uint8_t* bytes = (uint8_t*)dmCalloc(4, 8);
    ASSERT_TRUE(bytes != 0);
    ASSERT_EQ(0, bytes[31]);
    bytes[31] = 123;
    bytes = (uint8_t*)dmRealloc(bytes, 64);
    ASSERT_TRUE(bytes != 0);
    ASSERT_EQ(123, bytes[31]);
    void* aligned = dmAlignedAlloc(64, 256);
    ASSERT_TRUE(aligned != 0);
    ASSERT_EQ(0U, (uintptr_t)aligned % 64);
    dmMemProfile::ScopeStats stats[dmMemProfile::MAX_SCOPES];
    ASSERT_EQ(1U, dmMemProfile::GetScopeStats(stats));
    ASSERT_EQ(0U, stats[0].m_LiveBytes);
    ASSERT_FALSE(dmMemProfile::IsEnabled());
    dmFree(bytes);
    dmAlignedFree(aligned);
    dmProfiler::FinalizeMemoryProfiler();
}

// Exercise the frame functions used by the release engine so missing stubs fail at link time.
TEST(ProfilerExt, ProfilerStubs)
{
    dmProfiler::SetUpdateFrequency(30);
    dmProfiler::ToggleProfiler();
    const ProfilePropertyU32 property = { PROFILE_PROPERTY_INVALID_IDX, 1 };
    ProfilePropertySetU32Batch(&property, 1);
    HProfile profile = dmProfiler::BeginFrame();
    ASSERT_EQ(0u, profile);
    dmProfiler::RenderProfiler(profile, 0, 0, 0);
    ASSERT_EQ(PROFILE_RESULT_NOT_INITIALIZED, dmProfiler::EndFrame(profile));
}

int main(int argc, char **argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
