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

#include <stdlib.h>
#include <testmain/testmain.h>
#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include <extension/extension.hpp>
#include <dmsdk/dlib/simd_128.h>
#include <dmsdk/dlib/vmath.h>
#include <dmsdk/engine/engine_event.hpp>


// Extension in a separate library. See comment in test_sdk_lib.cpp
extern int g_TestAppInitCount;
extern int g_TestAppEventCount;
extern int g_TestCustomEventCount;
extern uint32_t g_TestCustomEventValue;
extern bool g_TestCustomEventDTValid;
extern "C" void dmExportedSymbols();

// Extensions can shuffle runtime lanes and call qualified C++ functions without macro collisions.
TEST(testSdk, Simd)
{
    dmVMath::Vector4 input(1, 2, 3, 4);
    dsimd_float4_t v = Simd128Load(&input);
    ASSERT_EQ(10.0f, Simd128Sum(v));
    ASSERT_EQ(4u, SimdGetLaneCount(DSIMD_VERSION_NEON));

    dsimd_float4_t reversed = Simd128Shuffle(v, 3, 2, 1, 0);
    dmSimd::dsimd_float4_t a = dmSimd::SimdLoad(&input);
    dmSimd::dsimd_float4_t b = dmSimd::SimdShuffle(a, 3, 2, 1, 0);
    for (int i = 0; i < 4; ++i)
    {
        float actual = Simd128Lane(Simd128Shuffle2(v, reversed, 4 + i, 1, 2, 3), 0);
        ASSERT_EQ(input[3 - i], actual);
        ASSERT_EQ(actual, dmSimd::SimdLane(dmSimd::SimdShuffle2(a, b, 4 + i, 1, 2, 3), 0));
    }
}

// Installed SDK broadcasts preserve arbitrary payloads and restore Update dt after nested event callbacks.
TEST(testSdk, Basic)
{
    dmExtension::AppParams appparams;
    dmExtension::AppParamsInitialize(&appparams);
    ASSERT_EQ(0, g_TestAppInitCount);
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::AppInitialize(&appparams));
    ASSERT_EQ(1, g_TestAppInitCount);
    ASSERT_EQ(0, dmExtension::GetNextExtension(dmExtension::GetFirstExtension()));

    dmExtension::Params params;
    dmExtension::ParamsInitialize(&params);
    dmEngine::WindowEvent event = { 0, dmEngine::WINDOW_EVENT_FOCUS_GAINED, { { 0, 0 } } };
    dmExtension::BroadcastEvent(dmExtension::ParamsGetContextRegistry(&params), dmEngine::EVENT_WINDOW, &event, sizeof(event));
    ASSERT_EQ(1, g_TestAppEventCount);
    event.m_Type = dmEngine::WINDOW_EVENT_FOCUS_LOST;
    dmExtension::BroadcastEvent(dmExtension::ParamsGetContextRegistry(&params), dmEngine::EVENT_WINDOW, &event, sizeof(event));
    ASSERT_EQ(0, g_TestAppEventCount);

    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::Initialize(&params));
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::Update(&params, 0.1f, 0.1f));
    ASSERT_EQ(1, g_TestCustomEventCount);
    ASSERT_EQ(42u, g_TestCustomEventValue);
    ASSERT_TRUE(g_TestCustomEventDTValid);
    uint32_t value = 99;
    dmExtension::BroadcastEvent(dmExtension::ParamsGetContextRegistry(&params), dmHashString64("sdk.custom_event"), &value, sizeof(value));
    ASSERT_EQ(2, g_TestCustomEventCount);
    ASSERT_EQ(value, g_TestCustomEventValue);
    ASSERT_TRUE(g_TestCustomEventDTValid);
    ASSERT_EQ(dmExtension::RESULT_OK, dmExtension::Finalize(&params));

    dmExtension::AppFinalize(&appparams);
    dmExtension::ParamsFinalize(&params);
    dmExtension::AppParamsFinalize(&appparams);
    ASSERT_EQ(0, g_TestAppInitCount);
}

int main(int argc, char **argv)
{
    dmExportedSymbols();
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
