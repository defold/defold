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

// Include first from C++ to catch standard library templates inside a C linkage block.
#include <dmsdk/dlib/simd.h>

#include <dmsdk/dlib/static_assert.h>
#include <dmsdk/dlib/vmath.h>

#if defined(__EMSCRIPTEN__) || DM_SIMD_FORCE_SCALAR
// SDK vector math stays scalar even when the translation unit uses the Wasm SIMD128 kernels.
DM_STATIC_ASSERT(alignof(dmSimd::dsimd_float4_t) == alignof(float), Expected_scalar_SDK_SIMD);
#elif defined(DM_SIMD_SSE2)
// Baseline x64 builds must use native registers even when the compiler has no SSE3 target.
DM_STATIC_ASSERT(alignof(dmSimd::dsimd_float4_t) == 16, Expected_native_SDK_SIMD_on_x64);
#endif
