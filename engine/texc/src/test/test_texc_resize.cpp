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
#include "texc_resize.h"
#include "texc_private.h"

// Exercise the standalone entry point with a non-uniform row and independently filtered color channels.
TEST(TexcStandaloneResize, Downscale)
{
    dmTexc::ResizeRGBA8Fn resize = dmTexc::GetResizeRGBA8Fn(SimdGetVersion());
    const uint8_t src[] = { 0, 20, 84, 180, 100, 60, 200, 80 };
    uint8_t dst[4];
    ASSERT_TRUE(resize(src, 2, 1, dst, 1, 1));
    ASSERT_EQ(50, dst[0]);
    ASSERT_EQ(40, dst[1]);
    ASSERT_EQ(142, dst[2]);
    ASSERT_EQ(130, dst[3]);
}

// Reject invalid dimensions before accessing either buffer.
TEST(TexcStandaloneResize, InvalidDimensions)
{
    dmTexc::ResizeRGBA8Fn resize = dmTexc::GetResizeRGBA8Fn(SimdGetVersion());
    ASSERT_FALSE(resize(0, 0, 1, 0, 1, 1));
    ASSERT_FALSE(resize(0, 1, dmTexc::MAX_RESIZE_DIMENSION + 1, 0, 1, 1));
    ASSERT_FALSE(resize(0, 1, 1, 0, dmTexc::MAX_RESIZE_DIMENSION + 1, 1));
}

// Inspect pointers without executing instructions unavailable on the test machine.
TEST(TexcStandaloneResize, RuntimeDispatch)
{
    using namespace dmTexc;
    ASSERT_TRUE(Scalar::ResizeRGBA8 == GetResizeRGBA8Fn(DSIMD_VERSION_SCALAR));
    ASSERT_TRUE(Scalar::ResizeRGBA8 == GetResizeRGBA8Fn(DSIMD_VERSION_SSE2));
#if defined(DM_TEXC_HAS_NEON)
    ASSERT_TRUE(NEON::ResizeRGBA8 == GetResizeRGBA8Fn(DSIMD_VERSION_NEON));
    ASSERT_TRUE(Scalar::ResizeRGBA8 == GetResizeRGBA8Fn(DSIMD_VERSION_AVX512));
#elif defined(DM_TEXC_HAS_SSE3)
    ASSERT_TRUE(SSE3::ResizeRGBA8 == GetResizeRGBA8Fn(DSIMD_VERSION_SSE41));
    ASSERT_TRUE(SSE42::ResizeRGBA8 == GetResizeRGBA8Fn(DSIMD_VERSION_SSE42));
    ASSERT_TRUE(AVX2::ResizeRGBA8 == GetResizeRGBA8Fn(DSIMD_VERSION_AVX2));
    ASSERT_TRUE(AVX512::ResizeRGBA8 == GetResizeRGBA8Fn(DSIMD_VERSION_AVX512));
    ASSERT_TRUE(Scalar::ResizeRGBA8 == GetResizeRGBA8Fn(DSIMD_VERSION_NEON));
#endif
}

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
