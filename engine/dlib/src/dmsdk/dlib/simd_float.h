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

#ifndef DMSDK_SIMD_FLOAT_H
#define DMSDK_SIMD_FLOAT_H

#include <math.h>
#include <stdint.h>
#include <string.h>

/*# Four-lane floating-point SIMD primitives
 * Temporary registers for vector math. Use float arrays for persistent storage.
 * Selects NEON, SSE2 or scalar at compile time. Web builds and builds with
 * DM_SIMD_FORCE_SCALAR=1 use the scalar implementation.
 * @document
 * @name SIMD Float
 * @language C++
 * @namespace dmSimd
 */

/*
 * dsimd_float4_t: four 32-bit float lanes, numbered X=0, Y=1, Z=2, W=3.
 * SimdMake(x,y,z,w): construct all four lanes in that order.
 * SimdLane(value,index): extract a lane; index must be in [0,3].
 * SimdAdd/Sub/Mul/Div(a,b): component-wise arithmetic. Division is accurate.
 * SimdMulAdd(a,b,c): component-wise a*b+c; ARM64 uses fused multiply-add.
 * Other backends use multiply/add and may contract under native compiler rules.
 * This operation does not promise identical rounding across backends.
 * SimdSqrt(a): component-wise accurate square root, including IEEE NaN/zero.
 * SimdNeg/Abs(a): negate or take the absolute value of each lane.
 * SimdXor(a,b): bitwise XOR of each lane's 32-bit representation, including
 * NaN payloads and signed zeros. No floating-point arithmetic is performed.
 * SimdDot3/4(a,b): return the sum of the first three/all four products.
 * SimdShuffle(a,x,y,z,w): select lanes in [0,3], preserving their bits;
 * use constant indices in hot paths so compilers can use native shuffle ops.
 * SimdShuffle2(a,b,x,y,z,w): select lanes 0..3 from a and 4..7 from b.
 * SimdSplat(x): broadcast x to all four lanes.
 * SimdLoad/Store: read/write four contiguous floats without alignment requirements.
 * SimdTranspose(a,b,c,d): replace four distinct registers with the columns
 * of the matrix formed by their lanes. All pointers must be non-null.
 * Native floating-point modes apply. No reciprocal/square-root estimates are
 * used. Reduction rounding can differ between SIMD backends.
 */

// Shared compiler capabilities and intrinsic includes. Consumer backend choices
// are independent of these capabilities.
#if defined(__wasm_simd128__)
#define DM_SIMD_WASM
#elif defined(__ARM_NEON) || defined(__ARM_NEON__) || defined(_M_ARM64)
#define DM_SIMD_NEON
#if defined(_MSC_VER) && !defined(__clang__) && defined(_M_ARM64)
#include <arm64_neon.h>
#else
#include <arm_neon.h>
#endif
#endif

#if !defined(__wasm__)
#if (defined(__AVX512F__) && defined(__AVX512BW__)) || (defined(_MSC_VER) && defined(DM_SIMD_X86_ISA) && DM_SIMD_X86_ISA == 512)
#define DM_SIMD_AVX512
#endif
#if defined(__AVX2__) || defined(DM_SIMD_AVX512) || (defined(_MSC_VER) && defined(DM_SIMD_X86_ISA) && DM_SIMD_X86_ISA == 256)
#define DM_SIMD_AVX2
#endif
#if defined(__AVX__) || defined(DM_SIMD_AVX2)
#define DM_SIMD_AVX
#endif
#if defined(__SSE4_2__) || defined(DM_SIMD_AVX2) || (defined(_MSC_VER) && defined(DM_SIMD_X86_ISA) && DM_SIMD_X86_ISA == 42)
#define DM_SIMD_SSE42
#endif
#if defined(__SSE4_1__) || defined(DM_SIMD_SSE42)
#define DM_SIMD_SSE41
#endif
#if defined(__SSE3__) || defined(DM_SIMD_SSE41) || (defined(_MSC_VER) && defined(DM_SIMD_X86_ISA) && DM_SIMD_X86_ISA == 3)
#define DM_SIMD_SSE3
#endif
#if defined(__SSE2__) || defined(DM_SIMD_SSE3) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define DM_SIMD_SSE2
#endif
#if defined(__SSE__) || defined(DM_SIMD_SSE2) || (defined(_M_IX86_FP) && _M_IX86_FP >= 1)
#define DM_SIMD_SSE
#endif
#if defined(DM_SIMD_AVX)
#include <immintrin.h>
#elif defined(DM_SIMD_SSE42)
#include <nmmintrin.h>
#elif defined(DM_SIMD_SSE41)
#include <smmintrin.h>
#elif defined(DM_SIMD_SSE3)
#include <pmmintrin.h>
#elif defined(DM_SIMD_SSE2)
#include <emmintrin.h>
#elif defined(DM_SIMD_SSE)
#include <xmmintrin.h>
#endif
#endif

#ifndef DM_SIMD_FORCE_SCALAR
#define DM_SIMD_FORCE_SCALAR 0
#endif

// C Wasm kernels get native SIMD128 definitions through simd.h.
// C++ keeps the SDK operations separate so both can be used in the same file.
#if defined(__cplusplus) || !defined(DM_SIMD_WASM) || DM_SIMD_FORCE_SCALAR
#ifdef __cplusplus
namespace dmSimd
{
#endif

#if !DM_SIMD_FORCE_SCALAR && !defined(__EMSCRIPTEN__) && defined(DM_SIMD_NEON)
typedef float32x4_t dsimd_float4_t;

// ARMv7 uses scalar division and sqrt to retain full-precision semantics.
static inline dsimd_float4_t SimdMake(float x, float y, float z, float w)
{
    float a[4] = { x, y, z, w };
    return vld1q_f32(a);
}

static inline float SimdLane(dsimd_float4_t v, int i)
{
#if defined(__clang__) || defined(__GNUC__)
    // Vector indexing avoids an addressable temporary for runtime lanes.
    return v[i];
#else
    float a[4];
    vst1q_f32(a, v);
    return a[i];
#endif
}

static inline dsimd_float4_t SimdAdd(dsimd_float4_t a, dsimd_float4_t b)
{
    return vaddq_f32(a, b);
}

static inline dsimd_float4_t SimdSub(dsimd_float4_t a, dsimd_float4_t b)
{
    return vsubq_f32(a, b);
}

static inline dsimd_float4_t SimdMul(dsimd_float4_t a, dsimd_float4_t b)
{
    return vmulq_f32(a, b);
}

static inline dsimd_float4_t SimdMulAdd(dsimd_float4_t a, dsimd_float4_t b, dsimd_float4_t c)
{
#if defined(__aarch64__) || defined(_M_ARM64)
    return vfmaq_f32(c, a, b);
#else
    return vmlaq_f32(c, a, b);
#endif
}

static inline dsimd_float4_t SimdDiv(dsimd_float4_t a, dsimd_float4_t b)
{
#if defined(__aarch64__) || defined(_M_ARM64)
    return vdivq_f32(a, b);
#else
    return SimdMake(SimdLane(a, 0) / SimdLane(b, 0), SimdLane(a, 1) / SimdLane(b, 1), SimdLane(a, 2) / SimdLane(b, 2), SimdLane(a, 3) / SimdLane(b, 3));
#endif
}

static inline dsimd_float4_t SimdSqrt(dsimd_float4_t a)
{
#if defined(__aarch64__) || defined(_M_ARM64)
    return vsqrtq_f32(a);
#else
    return SimdMake(sqrtf(SimdLane(a, 0)), sqrtf(SimdLane(a, 1)), sqrtf(SimdLane(a, 2)), sqrtf(SimdLane(a, 3)));
#endif
}

static inline dsimd_float4_t SimdNeg(dsimd_float4_t a)
{
    return vnegq_f32(a);
}

static inline dsimd_float4_t SimdAbs(dsimd_float4_t a)
{
    return vabsq_f32(a);
}

static inline dsimd_float4_t SimdXor(dsimd_float4_t a, dsimd_float4_t b)
{
    return vreinterpretq_f32_u32(veorq_u32(vreinterpretq_u32_f32(a), vreinterpretq_u32_f32(b)));
}

static inline float SimdDot3(dsimd_float4_t a, dsimd_float4_t b)
{
    dsimd_float4_t p = SimdMul(a, b);
    float32x2_t    sum = vpadd_f32(vget_low_f32(p), vget_low_f32(p));
    return vget_lane_f32(vadd_f32(sum, vget_high_f32(p)), 0);
}

static inline float SimdDot4(dsimd_float4_t a, dsimd_float4_t b)
{
    dsimd_float4_t p = SimdMul(a, b);
    float32x2_t    sum = vpadd_f32(vget_low_f32(p), vget_high_f32(p));
    return vget_lane_f32(vpadd_f32(sum, sum), 0);
}

static inline dsimd_float4_t SimdShuffle(dsimd_float4_t a, int x, int y, int z, int w)
{
#if defined(__clang__) || defined(__GNUC__)
    // Constant lane indices let the compiler emit a register shuffle without a lookup table.
    if (__builtin_constant_p(x) && __builtin_constant_p(y) && __builtin_constant_p(z) && __builtin_constant_p(w))
    {
        return SimdMake(a[x], a[y], a[z], a[w]);
    }

#endif
    uint32_t   indices[4] = { 0x03020100u + x * 0x04040404u, 0x03020100u + y * 0x04040404u, 0x03020100u + z * 0x04040404u, 0x03020100u + w * 0x04040404u };
    uint8x16_t bytes = vreinterpretq_u8_f32(a), lanes = vreinterpretq_u8_u32(vld1q_u32(indices));
#if defined(__aarch64__) || defined(_M_ARM64)
    return vreinterpretq_f32_u8(vqtbl1q_u8(bytes, lanes));
#else
    uint8x8x2_t table;
    table.val[0] = vget_low_u8(bytes);
    table.val[1] = vget_high_u8(bytes);
    return vreinterpretq_f32_u8(vcombine_u8(vtbl2_u8(table, vget_low_u8(lanes)), vtbl2_u8(table, vget_high_u8(lanes))));
#endif
}

static inline void SimdTranspose(dsimd_float4_t* a, dsimd_float4_t* b, dsimd_float4_t* c, dsimd_float4_t* d)
{
    float32x4x2_t ab = vtrnq_f32(*a, *b), cd = vtrnq_f32(*c, *d);
    *a = vcombine_f32(vget_low_f32(ab.val[0]), vget_low_f32(cd.val[0]));
    *b = vcombine_f32(vget_low_f32(ab.val[1]), vget_low_f32(cd.val[1]));
    *c = vcombine_f32(vget_high_f32(ab.val[0]), vget_high_f32(cd.val[0]));
    *d = vcombine_f32(vget_high_f32(ab.val[1]), vget_high_f32(cd.val[1]));
}

#elif !DM_SIMD_FORCE_SCALAR && !defined(__EMSCRIPTEN__) && defined(DM_SIMD_SSE2)
typedef __m128 dsimd_float4_t;

static inline dsimd_float4_t SimdMake(float x, float y, float z, float w)
{
    return _mm_setr_ps(x, y, z, w);
}

static inline float SimdLane(dsimd_float4_t v, int i)
{
#if defined(__clang__) || defined(__GNUC__)
#if defined(DM_SIMD_SSE41) && (!defined(DM_SIMD_X86_ISA) || DM_SIMD_X86_ISA >= 42)
    // Keep runtime selection in registers; constant lanes still fold below.
    if (!__builtin_constant_p(i))
    {
        __m128i mask = _mm_cvtsi32_si128(0x03020100 + i * 0x04040404);
        return _mm_cvtss_f32(_mm_castsi128_ps(_mm_shuffle_epi8(_mm_castps_si128(v), mask)));
    }

#endif
    // Vector indexing lets the compiler load only the selected input lane.
    return v[i];
#else
    float lanes[4];
    _mm_storeu_ps(lanes, v);
    return lanes[i];
#endif
}

static inline dsimd_float4_t SimdAdd(dsimd_float4_t a, dsimd_float4_t b)
{
    return _mm_add_ps(a, b);
}

static inline dsimd_float4_t SimdSub(dsimd_float4_t a, dsimd_float4_t b)
{
    return _mm_sub_ps(a, b);
}

static inline dsimd_float4_t SimdMul(dsimd_float4_t a, dsimd_float4_t b)
{
    return _mm_mul_ps(a, b);
}

static inline dsimd_float4_t SimdMulAdd(dsimd_float4_t a, dsimd_float4_t b, dsimd_float4_t c)
{
    return _mm_add_ps(_mm_mul_ps(a, b), c);
}

static inline dsimd_float4_t SimdDiv(dsimd_float4_t a, dsimd_float4_t b)
{
    return _mm_div_ps(a, b);
}

static inline dsimd_float4_t SimdSqrt(dsimd_float4_t a)
{
    return _mm_sqrt_ps(a);
}

static inline dsimd_float4_t SimdNeg(dsimd_float4_t a)
{
    return _mm_xor_ps(a, _mm_set1_ps(-0.0f));
}

static inline dsimd_float4_t SimdAbs(dsimd_float4_t a)
{
    return _mm_andnot_ps(_mm_set1_ps(-0.0f), a);
}

static inline dsimd_float4_t SimdXor(dsimd_float4_t a, dsimd_float4_t b)
{
    return _mm_xor_ps(a, b);
}

static inline float SimdDot3(dsimd_float4_t a, dsimd_float4_t b)
{
#if defined(DM_SIMD_SSE41) && (!defined(DM_SIMD_X86_ISA) || DM_SIMD_X86_ISA >= 42)
    dsimd_float4_t p = _mm_mul_ps(a, b);
    // Ignore lane 3 even when callers supply a nonzero fourth lane.
    // Horizontal adds also avoid the SSE4 dot instruction's throughput cost.
    p = _mm_and_ps(p, _mm_castsi128_ps(_mm_setr_epi32(-1, -1, -1, 0)));
    p = _mm_hadd_ps(p, p);
    return _mm_cvtss_f32(_mm_hadd_ps(p, p));
#else
    // Sum XYZ directly without adding a masked fourth-lane zero.
    dsimd_float4_t product = _mm_mul_ps(a, b);
    dsimd_float4_t sum01 = _mm_add_ss(product, _mm_shuffle_ps(product, product, _MM_SHUFFLE(1, 1, 1, 1)));
    return _mm_cvtss_f32(_mm_add_ss(sum01, _mm_movehl_ps(product, product)));
#endif
}

static inline float SimdDot4(dsimd_float4_t a, dsimd_float4_t b)
{
    dsimd_float4_t product = _mm_mul_ps(a, b);
#if defined(DM_SIMD_SSE3)
    // Horizontal adds avoid the SSE4 dot instruction's measured throughput cost.
    dsimd_float4_t pairs = _mm_hadd_ps(product, product);
    return _mm_cvtss_f32(_mm_hadd_ps(pairs, pairs));
#else
    // Keep the same (x+y)+(z+w) reduction on the x64 SSE2 baseline.
    dsimd_float4_t pairs = _mm_add_ps(product, _mm_shuffle_ps(product, product, _MM_SHUFFLE(2, 3, 0, 1)));
    return _mm_cvtss_f32(_mm_add_ss(pairs, _mm_movehl_ps(pairs, pairs)));
#endif
}

static inline dsimd_float4_t SimdShuffle(dsimd_float4_t a, int x, int y, int z, int w)
{
#if defined(DM_SIMD_SSE41) && (!defined(DM_SIMD_X86_ISA) || DM_SIMD_X86_ISA >= 42)
    __m128i indices = _mm_setr_epi32(0x03020100 + x * 0x04040404, 0x03020100 + y * 0x04040404, 0x03020100 + z * 0x04040404, 0x03020100 + w * 0x04040404);
    return _mm_castsi128_ps(_mm_shuffle_epi8(_mm_castps_si128(a), indices));
#else
    return SimdMake(SimdLane(a, x), SimdLane(a, y), SimdLane(a, z), SimdLane(a, w));
#endif
}

static inline void SimdTranspose(dsimd_float4_t* a, dsimd_float4_t* b, dsimd_float4_t* c, dsimd_float4_t* d)
{
    _MM_TRANSPOSE4_PS(*a, *b, *c, *d);
}

#else
typedef struct dsimd_float4_t
{
    float m[4];
} dsimd_float4_t;

static inline dsimd_float4_t SimdMake(float x, float y, float z, float w)
{
    dsimd_float4_t r = { { x, y, z, w } };
    return r;
}

static inline float SimdLane(dsimd_float4_t v, int i)
{
    return v.m[i];
}

static inline dsimd_float4_t SimdAdd(dsimd_float4_t a, dsimd_float4_t b)
{
    return SimdMake(a.m[0] + b.m[0], a.m[1] + b.m[1], a.m[2] + b.m[2], a.m[3] + b.m[3]);
}

static inline dsimd_float4_t SimdSub(dsimd_float4_t a, dsimd_float4_t b)
{
    return SimdMake(a.m[0] - b.m[0], a.m[1] - b.m[1], a.m[2] - b.m[2], a.m[3] - b.m[3]);
}

static inline dsimd_float4_t SimdMul(dsimd_float4_t a, dsimd_float4_t b)
{
    return SimdMake(a.m[0] * b.m[0], a.m[1] * b.m[1], a.m[2] * b.m[2], a.m[3] * b.m[3]);
}

static inline dsimd_float4_t SimdMulAdd(dsimd_float4_t a, dsimd_float4_t b, dsimd_float4_t c)
{
    return SimdMake(a.m[0] * b.m[0] + c.m[0], a.m[1] * b.m[1] + c.m[1], a.m[2] * b.m[2] + c.m[2], a.m[3] * b.m[3] + c.m[3]);
}

static inline dsimd_float4_t SimdDiv(dsimd_float4_t a, dsimd_float4_t b)
{
    return SimdMake(a.m[0] / b.m[0], a.m[1] / b.m[1], a.m[2] / b.m[2], a.m[3] / b.m[3]);
}

static inline dsimd_float4_t SimdSqrt(dsimd_float4_t a)
{
    return SimdMake(sqrtf(a.m[0]), sqrtf(a.m[1]), sqrtf(a.m[2]), sqrtf(a.m[3]));
}

static inline dsimd_float4_t SimdNeg(dsimd_float4_t a)
{
    return SimdMake(-a.m[0], -a.m[1], -a.m[2], -a.m[3]);
}

static inline dsimd_float4_t SimdAbs(dsimd_float4_t a)
{
    return SimdMake(fabsf(a.m[0]), fabsf(a.m[1]), fabsf(a.m[2]), fabsf(a.m[3]));
}

static inline dsimd_float4_t SimdXor(dsimd_float4_t a, dsimd_float4_t b)
{
    uint32_t       av[4], bv[4];
    dsimd_float4_t result;
    memcpy(av, a.m, sizeof(av));
    memcpy(bv, b.m, sizeof(bv));
    for (int lane = 0; lane < 4; ++lane)
    {
        av[lane] ^= bv[lane];
    }

    memcpy(result.m, av, sizeof(av));
    return result;
}

static inline float SimdDot3(dsimd_float4_t a, dsimd_float4_t b)
{
    // Keep the legacy accumulation boundaries. A single expression lets
    // ARM compilers contract the first two products in a different order.
    float result = a.m[0] * b.m[0];
    result += a.m[1] * b.m[1];
    result += a.m[2] * b.m[2];
    return result;
}

static inline float SimdDot4(dsimd_float4_t a, dsimd_float4_t b)
{
    float result = SimdDot3(a, b);
    result += a.m[3] * b.m[3];
    return result;
}

static inline dsimd_float4_t SimdShuffle(dsimd_float4_t a, int x, int y, int z, int w)
{
    return SimdMake(SimdLane(a, x), SimdLane(a, y), SimdLane(a, z), SimdLane(a, w));
}

static inline void SimdTranspose(dsimd_float4_t* a, dsimd_float4_t* b, dsimd_float4_t* c, dsimd_float4_t* d)
{
    dsimd_float4_t x = SimdMake(a->m[0], b->m[0], c->m[0], d->m[0]), y = SimdMake(a->m[1], b->m[1], c->m[1], d->m[1]);
    dsimd_float4_t z = SimdMake(a->m[2], b->m[2], c->m[2], d->m[2]), w = SimdMake(a->m[3], b->m[3], c->m[3], d->m[3]);
    *a = x;
    *b = y;
    *c = z;
    *d = w;
}

#endif

static inline dsimd_float4_t SimdShuffle2(dsimd_float4_t a, dsimd_float4_t b, int x, int y, int z, int w)
{
    return SimdMake(SimdLane(x < 4 ? a : b, x & 3), SimdLane(y < 4 ? a : b, y & 3),
                    SimdLane(z < 4 ? a : b, z & 3), SimdLane(w < 4 ? a : b, w & 3));
}

static inline dsimd_float4_t SimdLoad(const void* source)
{
    dsimd_float4_t result;
    memcpy(&result, source, sizeof(result));
    return result;
}

static inline void SimdStore(void* destination, dsimd_float4_t value)
{
#if !DM_SIMD_FORCE_SCALAR && !defined(__EMSCRIPTEN__) && defined(DM_SIMD_NEON)
    // Avoid an addressable temporary in Android's fortified memcpy wrapper.
    vst1q_u8((uint8_t*)destination, vreinterpretq_u8_f32(value));
#else
    memcpy(destination, &value, sizeof(value));
#endif
}

static inline dsimd_float4_t SimdSplat(float value)
{
    return SimdMake(value, value, value, value);
}

#ifdef __cplusplus
namespace detail
{
    // Fixed shuffles take two lanes from each register, numbered 0..3 within each.
    // MSVC needs the indices at compile time to keep the shuffle in registers.
    template <int X, int Y, int Z, int W>
    static inline dsimd_float4_t Shuffle(dsimd_float4_t a, dsimd_float4_t b)
    {
#if !DM_SIMD_FORCE_SCALAR && !defined(__EMSCRIPTEN__) && defined(DM_SIMD_SSE2)
        return _mm_shuffle_ps(a, b, _MM_SHUFFLE(W, Z, Y, X));
#else
        return SimdShuffle2(a, b, X, Y, Z + 4, W + 4);
#endif
    }

    template <int X, int Y, int Z, int W>
    static inline dsimd_float4_t Shuffle(dsimd_float4_t v)
    {
        return Shuffle<X, Y, Z, W>(v, v);
    }

}

} // namespace dmSimd
#endif

#endif
#endif // DMSDK_SIMD_FLOAT_H
