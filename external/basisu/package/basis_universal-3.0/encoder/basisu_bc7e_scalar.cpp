// File: basisu_bc7e_scalar.cpp
// Copyright (C) 2019-2026 Binomial LLC. All Rights Reserved.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//    http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

// bc7e_scalar.cpp - Portable C++17 port of bc7e.ispc (auto-derived, then
// hand-fixed), with optional bit-exact SSE 4.1 / WASM SIMD128, AVX2, and
// ARM64 NEON acceleration (see bc7e_simd_backend in basisu_bc7e_scalar.h;
// honors basisu_encoder_init()'s SIMD toggle and CPUID). Encodes one 4x4 BC7
// block per iteration without requiring the ISPC compiler; logic/math and the
// public API are preserved verbatim.
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

#include "basisu_bc7e_scalar.h"
#include "basisu_bc7e_scalar_simd.h"
#include "basisu_astc_ldr_gencode_cpuid.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>   // memset, memcpy
#include <cassert>
#include <cmath>
#include <cstdio>

#if BASISU_BC7E_HAS_SSE41
#include <smmintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#endif

#if BASISU_BC7E_HAS_NEON
#if defined(_MSC_VER) && defined(_M_ARM64) && !defined(__clang__)
#include <arm64_neon.h>
#else
#include <arm_neon.h>
#endif
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#endif

// Forward-declare lightweight encoder SIMD globals (matching encoder/basisu_resampler_fast.cpp)
// instead of #including basisu_enc.h, avoiding collisions with the ISPC shim's global min/max/clamp/int8.
namespace basisu
{
	extern bool g_library_initialized;
	extern bool g_use_simd_if_available;
	extern bool g_cpu_supports_sse41;
	extern bool g_cpu_supports_avx2;
} // namespace basisu

#if BASISU_BC7E_HAS_SSE41 || BASISU_BC7E_HAS_NEON
namespace bc7e_scalar
{
namespace simd_detail
{
#include "basisu_bc7e_scalar_simd_tables.inl"
} // namespace simd_detail
} // namespace bc7e_scalar
#endif

#if BASISU_BC7E_HAS_SSE41
#define BASISU_BC7E_SIMD_INSTANTIATE_SSE41 1
#include "basisu_bc7e_scalar_simd_kernels.inl"
#undef BASISU_BC7E_SIMD_INSTANTIATE_SSE41
#endif

#if BASISU_BC7E_HAS_NEON
#define BASISU_BC7E_SIMD_INSTANTIATE_NEON 1
#include "basisu_bc7e_scalar_simd_kernels.inl"
#undef BASISU_BC7E_SIMD_INSTANTIATE_NEON
#endif

// --- ISPC compatibility shim (formerly ispc_compat.h, inlined here to keep global
// --- ISPC templates/macros private to this TU rather than leaking into the public header).
// --- Supplies the small ISPC stdlib surface the de-SIMD'd code uses, the base integer
// --- type aliases, and the coherent control-flow keyword macros.

// ISPC base integer type aliases (the fixed-width *_t names come from <cstdint>).
typedef int8_t  int8;
typedef int16_t int16;
typedef int32_t int32;
typedef int64_t int64;

// ISPC "coherent" control-flow keywords -> plain C++ control flow (no-op at gang width 1).
#define cif    if
#define cfor   for
#define cwhile while

// Mark an intentionally-unused variable/parameter (silences C4100/C4189).
#define NOTE_UNUSED(x) (void)(x)

// Range-checked cast for a float that is known to hold a small non-negative integral
// value (e.g. an 8-bit channel min/max). Asserts the value is in [0,255] in debug, then
// narrows to uint32_t. Used at the few float->uint sites so the truncation is explicit
// and guarded rather than an implicit (and portability-warning-triggering) conversion.
static inline uint32_t float_to_uint8(float v) { assert((v >= 0.0f) && (v <= 255.0f)); return (uint32_t)v; }

// ISPC stdlib scalar equivalents. min/max match minss/maxss semantics (the second
// operand is returned on an unordered/NaN comparison), and clamp() is defined as
// min(max(v,lo),hi) -- NOT a direct ternary -- so clamp(NaN,lo,hi) yields lo just as
// it does under ISPC (a direct ternary would yield NaN, which casts to INT_MIN and
// becomes an out-of-bounds index).
template <class T> static inline T min(T a, T b) { return a < b ? a : b; }
template <class T> static inline T max(T a, T b) { return a > b ? a : b; }
template <class T> static inline T clamp(T v, T lo, T hi) { return min(max(v, lo), hi); }
template <class T> static inline T select(bool c, T a, T b) { return c ? a : b; }
template <class T> static inline bool all(T v) { return (bool)v; }
template <class T> static inline bool any(T v) { return (bool)v; }
template <class T> static inline bool none(T v) { return !(bool)v; }
template <class T> static inline T abs(T v) { return v < 0 ? -v : v; }
// Use explicit sqrtf()/floorf() for float math so Linux libstdc++ matches MSVC/libc++ bit-for-bit.

namespace bc7e_scalar {

// Lock-free cached hardware ISA capability bitmask (bit 0 = probed, bit 1 = SSE4.1, bit 2 = AVX2, bit 3 = NEON).
// Avoids std::call_once (incompatible with -fno-exceptions / _HAS_EXCEPTIONS=0) and magic-static locks.
static std::atomic<uint32_t> g_bc7e_hw_caps_mask(0);
static std::atomic<uint32_t> g_bc7e_simd_override((uint32_t)bc7e_simd_backend::cAuto);
static std::atomic<bool> g_bc7e_dispatch_counters_enabled(false);

static std::atomic<uint64_t> g_disp_k1_scalar(0);
static std::atomic<uint64_t> g_disp_k1_sse41(0);
static std::atomic<uint64_t> g_disp_k1_avx2(0);
static std::atomic<uint64_t> g_disp_k1_neon(0);
static std::atomic<uint64_t> g_disp_k2_scalar(0);
static std::atomic<uint64_t> g_disp_k2_sse41(0);
static std::atomic<uint64_t> g_disp_k2_avx2(0);
static std::atomic<uint64_t> g_disp_k2_neon(0);
static std::atomic<uint64_t> g_disp_k3_scalar(0);
static std::atomic<uint64_t> g_disp_k3_sse41(0);
static std::atomic<uint64_t> g_disp_k3_neon(0);

static inline void bc7e_inc_disp(std::atomic<uint64_t>& counter)
{
	if (g_bc7e_dispatch_counters_enabled.load(std::memory_order_relaxed))
		counter.fetch_add(1, std::memory_order_relaxed);
}

static inline uint32_t bc7e_get_hw_caps_mask()
{
	uint32_t mask = g_bc7e_hw_caps_mask.load(std::memory_order_relaxed);
	if (mask != 0)
		return mask;

	basisu::astcg::cpu_caps caps;
	basisu::astcg::detect_cpu_caps(caps);
	uint32_t probed = 1u;
#if BASISU_BC7E_HAS_SSE41
	if (caps.m_has_sse41)
		probed |= 2u;
#endif
#if BASISU_BC7E_HAS_AVX2
	if (caps.m_has_avx2)
		probed |= 4u;
#endif
#if BASISU_BC7E_HAS_NEON
	if (caps.m_has_neon)
		probed |= 8u;
#endif
	g_bc7e_hw_caps_mask.store(probed, std::memory_order_relaxed);
	return probed;
}

const char* bc7e_simd_backend_name(bc7e_simd_backend backend)
{
	switch (backend)
	{
		case bc7e_simd_backend::cAuto:   return "Auto";
		case bc7e_simd_backend::cScalar: return "Scalar";
		case bc7e_simd_backend::cSSE41:
#if defined(__EMSCRIPTEN__) && defined(__wasm_simd128__)
			return "WASM SIMD";
#else
			return "SSE4.1";
#endif
		case bc7e_simd_backend::cAVX2:   return "AVX2";
		case bc7e_simd_backend::cNEON:   return "NEON";
		default:                         return "Unknown";
	}
}

bool bc7e_is_simd_backend_available(bc7e_simd_backend backend)
{
	const uint32_t mask = bc7e_get_hw_caps_mask();
	switch (backend)
	{
		case bc7e_simd_backend::cAuto:
		case bc7e_simd_backend::cScalar:
			return true;
		case bc7e_simd_backend::cSSE41:
			return (mask & 2u) != 0;
		case bc7e_simd_backend::cAVX2:
			return (mask & 4u) != 0;
		case bc7e_simd_backend::cNEON:
			return (mask & 8u) != 0;
		default:
			return false;
	}
}

bc7e_simd_backend bc7e_get_active_simd_backend()
{
	const bc7e_simd_backend ovr = (bc7e_simd_backend)g_bc7e_simd_override.load(std::memory_order_relaxed);
	if (ovr != bc7e_simd_backend::cAuto)
		return bc7e_is_simd_backend_available(ovr) ? ovr : bc7e_simd_backend::cScalar;

	if (!basisu::g_use_simd_if_available)
		return bc7e_simd_backend::cScalar;

	const uint32_t mask = bc7e_get_hw_caps_mask();
#if BASISU_BC7E_HAS_AVX2
	if ((mask & 4u) && (!basisu::g_library_initialized || (basisu::g_cpu_supports_sse41 && basisu::g_cpu_supports_avx2)))
		return bc7e_simd_backend::cAVX2;
#endif
#if BASISU_BC7E_HAS_SSE41
	if ((mask & 2u) && (!basisu::g_library_initialized || basisu::g_cpu_supports_sse41))
		return bc7e_simd_backend::cSSE41;
#endif
#if BASISU_BC7E_HAS_NEON
	if (mask & 8u)
		return bc7e_simd_backend::cNEON;
#endif
	(void)mask;
	return bc7e_simd_backend::cScalar;
}

void bc7e_set_simd_backend_override(bc7e_simd_backend backend)
{
	g_bc7e_simd_override.store((uint32_t)backend, std::memory_order_relaxed);
}

bc7e_simd_backend bc7e_get_simd_backend_override()
{
	return (bc7e_simd_backend)g_bc7e_simd_override.load(std::memory_order_relaxed);
}

void bc7e_set_simd_dispatch_counters_enabled(bool enabled)
{
	g_bc7e_dispatch_counters_enabled.store(enabled, std::memory_order_relaxed);
}

bool bc7e_get_simd_dispatch_counters_enabled()
{
	return g_bc7e_dispatch_counters_enabled.load(std::memory_order_relaxed);
}

bc7e_simd_dispatch_counters bc7e_get_simd_dispatch_counters()
{
	bc7e_simd_dispatch_counters c;
	c.m_k1_scalar = g_disp_k1_scalar.load(std::memory_order_relaxed);
	c.m_k1_sse41  = g_disp_k1_sse41.load(std::memory_order_relaxed);
	c.m_k1_avx2   = g_disp_k1_avx2.load(std::memory_order_relaxed);
	c.m_k1_neon   = g_disp_k1_neon.load(std::memory_order_relaxed);
	c.m_k2_scalar = g_disp_k2_scalar.load(std::memory_order_relaxed);
	c.m_k2_sse41  = g_disp_k2_sse41.load(std::memory_order_relaxed);
	c.m_k2_avx2   = g_disp_k2_avx2.load(std::memory_order_relaxed);
	c.m_k2_neon   = g_disp_k2_neon.load(std::memory_order_relaxed);
	c.m_k3_scalar = g_disp_k3_scalar.load(std::memory_order_relaxed);
	c.m_k3_sse41  = g_disp_k3_sse41.load(std::memory_order_relaxed);
	c.m_k3_neon   = g_disp_k3_neon.load(std::memory_order_relaxed);
	return c;
}

void bc7e_reset_simd_dispatch_counters()
{
	g_disp_k1_scalar.store(0, std::memory_order_relaxed);
	g_disp_k1_sse41.store(0, std::memory_order_relaxed);
	g_disp_k1_avx2.store(0, std::memory_order_relaxed);
	g_disp_k1_neon.store(0, std::memory_order_relaxed);
	g_disp_k2_scalar.store(0, std::memory_order_relaxed);
	g_disp_k2_sse41.store(0, std::memory_order_relaxed);
	g_disp_k2_avx2.store(0, std::memory_order_relaxed);
	g_disp_k2_neon.store(0, std::memory_order_relaxed);
	g_disp_k3_scalar.store(0, std::memory_order_relaxed);
	g_disp_k3_sse41.store(0, std::memory_order_relaxed);
	g_disp_k3_neon.store(0, std::memory_order_relaxed);
}

// Tiny bias added to data-dependent denominators that can legitimately be zero
// (flat blocks / flat channels -> zero endpoint deltas). The original SIMD code
// let the divide produce +/-Inf/NaN and relied on a later min/max clamp to
// sanitize it; in scalar code an unguarded 0/0 NaN can become an INT_MIN array
// index. Biasing keeps the divisor finite and nonzero with negligible effect on
// the result (denominators are otherwise >= 1 in these spots).
static const float BC7E_DENOM_BIAS = 0.0000125f;

// bc7e.ispc - Fast high quality SIMD BC7 encoder
// Copyright (C) 2018-2020 Binomial LLC, All rights reserved. Apache 2.0 license - see LICENSE.
// Typically compiled as: ispc -g -O2 "%(Filename).ispc" -o "$(TargetDir)%(Filename).obj" -h "$(ProjectDir)%(Filename)_ispc.h" --target=sse2,sse4,avx,avx2 --opt=fast-math --opt=disable-assertions
// --opt=fast-math is optional (doesn't make much if any measurable difference). 
// Thanks to ArasP for the determinism fix.

#define BC7E_NON_DETERMINISTIC (0)
#define BC7E_2SUBSET_CHECKERBOARD_PARTITION_INDEX (34)
#define BC7E_BLOCK_SIZE (16)
#define BC7E_MAX_PARTITIONS0 (16)
#define BC7E_MAX_PARTITIONS1 (64)
#define BC7E_MAX_PARTITIONS2 (64)
#define BC7E_MAX_PARTITIONS3 (64)
#define BC7E_MAX_PARTITIONS7 (64)
#define BC7E_MAX_UBER_LEVEL (4)

// endpoint_err::m_error is a real uint16_t (was a 64-bit alias inherited from the ISPC source).
// Verified safe to narrow: all stores are single-channel squared errors (k-c)^2 <= 65025,
// guarded by safe_cast_uint16(); reads only compare or sum 3-4 of them (integer-promoted to
// int, max ~260100), so 16 bits is sufficient and no 64-bit width is relied upon.

#ifndef UINT16_MAX
#define UINT16_MAX (0xFFFF)
#endif

#ifndef UINT_MAX
#define UINT_MAX (0xFFFFFFFFU)
#endif

#ifndef UINT64_MAX
#define UINT64_MAX (0xFFFFFFFFFFFFFFFFULL)
#endif

#ifndef INT64_MAX
#define INT64_MAX (0x7FFFFFFFFFFFFFFFULL)
#endif


static inline  int32_t clampi( int32_t value,  int32_t low,  int32_t high) { return clamp(value, low, high); }
[[maybe_unused]] static inline  uint32_t clampu( uint32_t value,  uint32_t low,  uint32_t high) { return clamp(value, low, high); }
static inline  float clampf( float value,  float low,  float high) { return clamp(value, low, high); }

static inline  float saturate( float value) { return clampf(value, 0, 1.0f); }
[[maybe_unused]] static inline  float saturate255( float value) { return clampf(value, 0, 255.0f); }

[[maybe_unused]] static inline  uint8_t minimumub( uint8_t a,  uint8_t b) { return min(a, b); }
static inline  int32_t minimumi( int32_t a,  int32_t b) { return min(a, b); }
static inline  uint32_t minimumu( uint32_t a,  uint32_t b) { return min(a, b); }
[[maybe_unused]] static inline  uint64_t minimumu64( uint64_t a,  uint64_t b) { return min(a, b); }
static inline  float minimumf( float a,  float b) { return min(a, b); }
				
[[maybe_unused]] static inline  uint8_t maximumub( uint8_t a,  uint8_t b) { return max(a, b); }
static inline  int32_t maximumi( int32_t a,  int32_t b) { return max(a, b); }
static inline  uint32_t maximumu( uint32_t a,  uint32_t b) { return max(a, b); }
static inline  float maximumf( float a,  float b) { return max(a, b); }
				
static inline  int32_t iabs32( int32_t v) {  uint32_t msk = v >> 31; return (v ^ msk) - msk; }

[[maybe_unused]] static inline void swapub( uint8_t *  a,  uint8_t *  b) {  uint8_t t = *a; *a = *b; *b = t; }
static inline void swapu( uint32_t *  a,  uint32_t *  b) {  uint32_t t = *a; *a = *b; *b = t; }
static inline void swapi( int32_t *  a,  int32_t *  b) {  int32_t t = *a; *a = *b; *b = t; }
static inline void swapf( float *  a,  float *  b) {  float t = *a; *a = *b; *b = t; }

static inline float square(float s) { return s * s; }
[[maybe_unused]] static inline int square(int s) { return s * s; }

struct color_quad_u8
{
	uint8_t m_c[4];
};

struct color_quad_i
{
	int32_t m_c[4];
};
static_assert(sizeof(color_quad_i) == 4 * sizeof(int32_t), "color_quad_i must be tightly packed 4x int32_t");
static_assert(offsetof(color_quad_i, m_c) == 0, "color_quad_i::m_c must be at offset 0");

struct color_quad_f
{
	float m_c[4];
};

[[maybe_unused]] static inline color_quad_i component_min_rgb(const  color_quad_i *  pA, const  color_quad_i *  pB)
{ 
	color_quad_i res; 
	res.m_c[0] = minimumi(pA->m_c[0], pB->m_c[0]);
	res.m_c[1] = minimumi(pA->m_c[1], pB->m_c[1]);
	res.m_c[2] = minimumi(pA->m_c[2], pB->m_c[2]);
	res.m_c[3] = 255;
	return res;
}

[[maybe_unused]] static inline color_quad_i component_max_rgb(const  color_quad_i *  pA, const  color_quad_i *  pB) 
{ 
	color_quad_i res;
	res.m_c[0] = maximumi(pA->m_c[0], pB->m_c[0]);
	res.m_c[1] = maximumi(pA->m_c[1], pB->m_c[1]);
	res.m_c[2] = maximumi(pA->m_c[2], pB->m_c[2]);
	res.m_c[3] = 255;
	return res;
}

static inline  color_quad_i *color_quad_i_set_clamped( color_quad_i *  pRes,  int32_t r,  int32_t g,  int32_t b,  int32_t a)
{
	pRes->m_c[0] = clampi(r, 0, 255);
	pRes->m_c[1] = clampi(g, 0, 255);
	pRes->m_c[2] = clampi(b, 0, 255);
	pRes->m_c[3] = clampi(a, 0, 255);
	return pRes;
}

static inline  color_quad_i *color_quad_i_set( color_quad_i *  pRes,  int32_t r,  int32_t g,  int32_t b,  int32_t a)
{
	pRes->m_c[0] = r;
	pRes->m_c[1] = g;
	pRes->m_c[2] = b;
	pRes->m_c[3] = a;
	return pRes;
}

static inline bool color_quad_i_equals(const  color_quad_i *  pLHS, const  color_quad_i *  pRHS)
{
	return (pLHS->m_c[0] == pRHS->m_c[0]) && (pLHS->m_c[1] == pRHS->m_c[1]) && (pLHS->m_c[2] == pRHS->m_c[2]) && (pLHS->m_c[3] == pRHS->m_c[3]);
}

static inline bool color_quad_i_notequals(const  color_quad_i *  pLHS, const  color_quad_i *  pRHS)
{
	return !color_quad_i_equals(pLHS, pRHS);
}

struct vec4F
{
	float m_c[4];
};

static inline  vec4F *  vec4F_set_scalar( vec4F *  pV, float x)
{
	pV->m_c[0] = x;
	pV->m_c[1] = x;
	pV->m_c[2] = x;
	pV->m_c[3] = x;
	return pV;
}

static inline  vec4F *  vec4F_set( vec4F *  pV, float x, float y, float z, float w)
{
	pV->m_c[0] = x;
	pV->m_c[1] = y;
	pV->m_c[2] = z;
	pV->m_c[3] = w;
	return pV;
}

static inline  vec4F *  vec4F_saturate_in_place( vec4F *  pV)
{
	pV->m_c[0] = saturate(pV->m_c[0]);
	pV->m_c[1] = saturate(pV->m_c[1]);
	pV->m_c[2] = saturate(pV->m_c[2]);
	pV->m_c[3] = saturate(pV->m_c[3]);
	return pV;
}

static inline vec4F vec4F_saturate(const  vec4F *  pV)
{
	vec4F res;
	res.m_c[0] = saturate(pV->m_c[0]);
	res.m_c[1] = saturate(pV->m_c[1]);
	res.m_c[2] = saturate(pV->m_c[2]);
	res.m_c[3] = saturate(pV->m_c[3]);
	return res;
}

static inline vec4F vec4F_from_color(const  color_quad_i *  pC)
{
	vec4F res;
	vec4F_set(&res, (float)pC->m_c[0], (float)pC->m_c[1], (float)pC->m_c[2], (float)pC->m_c[3]);
	return res;
}

static inline vec4F vec4F_add(const  vec4F *  pLHS, const  vec4F *  pRHS)
{
	vec4F res;
	vec4F_set(&res, pLHS->m_c[0] + pRHS->m_c[0], pLHS->m_c[1] + pRHS->m_c[1], pLHS->m_c[2] + pRHS->m_c[2], pLHS->m_c[3] + pRHS->m_c[3]);
	return res;
}

static inline vec4F vec4F_sub(const  vec4F *  pLHS, const  vec4F * pRHS)
{
	vec4F res;
	vec4F_set(&res, pLHS->m_c[0] - pRHS->m_c[0], pLHS->m_c[1] - pRHS->m_c[1], pLHS->m_c[2] - pRHS->m_c[2], pLHS->m_c[3] - pRHS->m_c[3]);
	return res;
}

static inline float vec4F_dot(const  vec4F *  pLHS, const  vec4F *  pRHS)
{
	return pLHS->m_c[0] * pRHS->m_c[0] + pLHS->m_c[1] * pRHS->m_c[1] + pLHS->m_c[2] * pRHS->m_c[2] + pLHS->m_c[3] * pRHS->m_c[3];
}

static inline vec4F vec4F_mul(const  vec4F *  pLHS, float s)
{
	vec4F res;
	vec4F_set(&res, pLHS->m_c[0] * s, pLHS->m_c[1] * s, pLHS->m_c[2] * s, pLHS->m_c[3] * s);
	return res;
}

static inline  vec4F *vec4F_normalize_in_place( vec4F *  pV)
{
	float s = pV->m_c[0] * pV->m_c[0] + pV->m_c[1] * pV->m_c[1] + pV->m_c[2] * pV->m_c[2] + pV->m_c[3] * pV->m_c[3];
				
	if (s != 0.0f)
	{
		s = 1.0f / sqrtf(s);

		pV->m_c[0] *= s;
		pV->m_c[1] *= s;
		pV->m_c[2] *= s;
		pV->m_c[3] *= s;
	}

	return pV;
}

static const  uint32_t g_bc7_weights2[4] = { 0, 21, 43, 64 };
static const  uint32_t g_bc7_weights3[8] = { 0, 9, 18, 27, 37, 46, 55, 64 };
static const  uint32_t g_bc7_weights4[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };

// Precomputed weight constants used during least fit determination. For each entry in g_bc7_weights[]: w * w, (1.0f - w) * w, (1.0f - w) * (1.0f - w), w
static const  float g_bc7_weights2x[4 * 4] = { 0.000000f, 0.000000f, 1.000000f, 0.000000f, 0.107666f, 0.220459f, 0.451416f, 0.328125f, 0.451416f, 0.220459f, 0.107666f, 0.671875f, 1.000000f, 0.000000f, 0.000000f, 1.000000f };
static const  float g_bc7_weights3x[8 * 4] = { 0.000000f, 0.000000f, 1.000000f, 0.000000f, 0.019775f, 0.120850f, 0.738525f, 0.140625f, 0.079102f, 0.202148f, 0.516602f, 0.281250f, 0.177979f, 0.243896f, 0.334229f, 0.421875f, 0.334229f, 0.243896f, 0.177979f, 0.578125f, 0.516602f, 0.202148f,
	0.079102f, 0.718750f, 0.738525f, 0.120850f, 0.019775f, 0.859375f, 1.000000f, 0.000000f, 0.000000f, 1.000000f };
static const  float g_bc7_weights4x[16 * 4] = { 0.000000f, 0.000000f, 1.000000f, 0.000000f, 0.003906f, 0.058594f, 0.878906f, 0.062500f, 0.019775f, 0.120850f, 0.738525f, 0.140625f, 0.041260f, 0.161865f, 0.635010f, 0.203125f, 0.070557f, 0.195068f, 0.539307f, 0.265625f, 0.107666f, 0.220459f,
	0.451416f, 0.328125f, 0.165039f, 0.241211f, 0.352539f, 0.406250f, 0.219727f, 0.249023f, 0.282227f, 0.468750f, 0.282227f, 0.249023f, 0.219727f, 0.531250f, 0.352539f, 0.241211f, 0.165039f, 0.593750f, 0.451416f, 0.220459f, 0.107666f, 0.671875f, 0.539307f, 0.195068f, 0.070557f, 0.734375f,
	0.635010f, 0.161865f, 0.041260f, 0.796875f, 0.738525f, 0.120850f, 0.019775f, 0.859375f, 0.878906f, 0.058594f, 0.003906f, 0.937500f, 1.000000f, 0.000000f, 0.000000f, 1.000000f };

static const  int g_bc7_partition1[16] = { 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 };

static const  int g_bc7_partition2[64 * 16] =
{
	0,0,1,1,0,0,1,1,0,0,1,1,0,0,1,1,		0,0,0,1,0,0,0,1,0,0,0,1,0,0,0,1,		0,1,1,1,0,1,1,1,0,1,1,1,0,1,1,1,		0,0,0,1,0,0,1,1,0,0,1,1,0,1,1,1,		0,0,0,0,0,0,0,1,0,0,0,1,0,0,1,1,		0,0,1,1,0,1,1,1,0,1,1,1,1,1,1,1,		0,0,0,1,0,0,1,1,0,1,1,1,1,1,1,1,		0,0,0,0,0,0,0,1,0,0,1,1,0,1,1,1,
	0,0,0,0,0,0,0,0,0,0,0,1,0,0,1,1,		0,0,1,1,0,1,1,1,1,1,1,1,1,1,1,1,		0,0,0,0,0,0,0,1,0,1,1,1,1,1,1,1,		0,0,0,0,0,0,0,0,0,0,0,1,0,1,1,1,		0,0,0,1,0,1,1,1,1,1,1,1,1,1,1,1,		0,0,0,0,0,0,0,0,1,1,1,1,1,1,1,1,		0,0,0,0,1,1,1,1,1,1,1,1,1,1,1,1,		0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,
	0,0,0,0,1,0,0,0,1,1,1,0,1,1,1,1,		0,1,1,1,0,0,0,1,0,0,0,0,0,0,0,0,		0,0,0,0,0,0,0,0,1,0,0,0,1,1,1,0,		0,1,1,1,0,0,1,1,0,0,0,1,0,0,0,0,		0,0,1,1,0,0,0,1,0,0,0,0,0,0,0,0,		0,0,0,0,1,0,0,0,1,1,0,0,1,1,1,0,		0,0,0,0,0,0,0,0,1,0,0,0,1,1,0,0,		0,1,1,1,0,0,1,1,0,0,1,1,0,0,0,1,
	0,0,1,1,0,0,0,1,0,0,0,1,0,0,0,0,		0,0,0,0,1,0,0,0,1,0,0,0,1,1,0,0,		0,1,1,0,0,1,1,0,0,1,1,0,0,1,1,0,		0,0,1,1,0,1,1,0,0,1,1,0,1,1,0,0,		0,0,0,1,0,1,1,1,1,1,1,0,1,0,0,0,		0,0,0,0,1,1,1,1,1,1,1,1,0,0,0,0,		0,1,1,1,0,0,0,1,1,0,0,0,1,1,1,0,		0,0,1,1,1,0,0,1,1,0,0,1,1,1,0,0,
	0,1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,		0,0,0,0,1,1,1,1,0,0,0,0,1,1,1,1,		0,1,0,1,1,0,1,0,0,1,0,1,1,0,1,0,		0,0,1,1,0,0,1,1,1,1,0,0,1,1,0,0,		0,0,1,1,1,1,0,0,0,0,1,1,1,1,0,0,		0,1,0,1,0,1,0,1,1,0,1,0,1,0,1,0,		0,1,1,0,1,0,0,1,0,1,1,0,1,0,0,1,		0,1,0,1,1,0,1,0,1,0,1,0,0,1,0,1,
	0,1,1,1,0,0,1,1,1,1,0,0,1,1,1,0,		0,0,0,1,0,0,1,1,1,1,0,0,1,0,0,0,		0,0,1,1,0,0,1,0,0,1,0,0,1,1,0,0,		0,0,1,1,1,0,1,1,1,1,0,1,1,1,0,0,		0,1,1,0,1,0,0,1,1,0,0,1,0,1,1,0,		0,0,1,1,1,1,0,0,1,1,0,0,0,0,1,1,		0,1,1,0,0,1,1,0,1,0,0,1,1,0,0,1,		0,0,0,0,0,1,1,0,0,1,1,0,0,0,0,0,
	0,1,0,0,1,1,1,0,0,1,0,0,0,0,0,0,		0,0,1,0,0,1,1,1,0,0,1,0,0,0,0,0,		0,0,0,0,0,0,1,0,0,1,1,1,0,0,1,0,		0,0,0,0,0,1,0,0,1,1,1,0,0,1,0,0,		0,1,1,0,1,1,0,0,1,0,0,1,0,0,1,1,		0,0,1,1,0,1,1,0,1,1,0,0,1,0,0,1,		0,1,1,0,0,0,1,1,1,0,0,1,1,1,0,0,		0,0,1,1,1,0,0,1,1,1,0,0,0,1,1,0,
	0,1,1,0,1,1,0,0,1,1,0,0,1,0,0,1,		0,1,1,0,0,0,1,1,0,0,1,1,1,0,0,1,		0,1,1,1,1,1,1,0,1,0,0,0,0,0,0,1,		0,0,0,1,1,0,0,0,1,1,1,0,0,1,1,1,		0,0,0,0,1,1,1,1,0,0,1,1,0,0,1,1,		0,0,1,1,0,0,1,1,1,1,1,1,0,0,0,0,		0,0,1,0,0,0,1,0,1,1,1,0,1,1,1,0,		0,1,0,0,0,1,0,0,0,1,1,1,0,1,1,1
};

static const  int g_bc7_table_anchor_index_second_subset[64] =
{
	15,15,15,15,15,15,15,15,		15,15,15,15,15,15,15,15,		15, 2, 8, 2, 2, 8, 8,15,		2, 8, 2, 2, 8, 8, 2, 2,		15,15, 6, 8, 2, 8,15,15,		2, 8, 2, 2, 2,15,15, 6,		6, 2, 6, 8,15,15, 2, 2,		15,15,15,15,15, 2, 2,15
};

static const  int g_bc7_partition3[64 * 16] =
{
	0,0,1,1,0,0,1,1,0,2,2,1,2,2,2,2,		0,0,0,1,0,0,1,1,2,2,1,1,2,2,2,1,		0,0,0,0,2,0,0,1,2,2,1,1,2,2,1,1,		0,2,2,2,0,0,2,2,0,0,1,1,0,1,1,1,		0,0,0,0,0,0,0,0,1,1,2,2,1,1,2,2,		0,0,1,1,0,0,1,1,0,0,2,2,0,0,2,2,		0,0,2,2,0,0,2,2,1,1,1,1,1,1,1,1,		0,0,1,1,0,0,1,1,2,2,1,1,2,2,1,1,
	0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,		0,0,0,0,1,1,1,1,1,1,1,1,2,2,2,2,		0,0,0,0,1,1,1,1,2,2,2,2,2,2,2,2,		0,0,1,2,0,0,1,2,0,0,1,2,0,0,1,2,		0,1,1,2,0,1,1,2,0,1,1,2,0,1,1,2,		0,1,2,2,0,1,2,2,0,1,2,2,0,1,2,2,		0,0,1,1,0,1,1,2,1,1,2,2,1,2,2,2,		0,0,1,1,2,0,0,1,2,2,0,0,2,2,2,0,
	0,0,0,1,0,0,1,1,0,1,1,2,1,1,2,2,		0,1,1,1,0,0,1,1,2,0,0,1,2,2,0,0,		0,0,0,0,1,1,2,2,1,1,2,2,1,1,2,2,		0,0,2,2,0,0,2,2,0,0,2,2,1,1,1,1,		0,1,1,1,0,1,1,1,0,2,2,2,0,2,2,2,		0,0,0,1,0,0,0,1,2,2,2,1,2,2,2,1,		0,0,0,0,0,0,1,1,0,1,2,2,0,1,2,2,		0,0,0,0,1,1,0,0,2,2,1,0,2,2,1,0,
	0,1,2,2,0,1,2,2,0,0,1,1,0,0,0,0,		0,0,1,2,0,0,1,2,1,1,2,2,2,2,2,2,		0,1,1,0,1,2,2,1,1,2,2,1,0,1,1,0,		0,0,0,0,0,1,1,0,1,2,2,1,1,2,2,1,		0,0,2,2,1,1,0,2,1,1,0,2,0,0,2,2,		0,1,1,0,0,1,1,0,2,0,0,2,2,2,2,2,		0,0,1,1,0,1,2,2,0,1,2,2,0,0,1,1,		0,0,0,0,2,0,0,0,2,2,1,1,2,2,2,1,
	0,0,0,0,0,0,0,2,1,1,2,2,1,2,2,2,		0,2,2,2,0,0,2,2,0,0,1,2,0,0,1,1,		0,0,1,1,0,0,1,2,0,0,2,2,0,2,2,2,		0,1,2,0,0,1,2,0,0,1,2,0,0,1,2,0,		0,0,0,0,1,1,1,1,2,2,2,2,0,0,0,0,		0,1,2,0,1,2,0,1,2,0,1,2,0,1,2,0,		0,1,2,0,2,0,1,2,1,2,0,1,0,1,2,0,		0,0,1,1,2,2,0,0,1,1,2,2,0,0,1,1,
	0,0,1,1,1,1,2,2,2,2,0,0,0,0,1,1,		0,1,0,1,0,1,0,1,2,2,2,2,2,2,2,2,		0,0,0,0,0,0,0,0,2,1,2,1,2,1,2,1,		0,0,2,2,1,1,2,2,0,0,2,2,1,1,2,2,		0,0,2,2,0,0,1,1,0,0,2,2,0,0,1,1,		0,2,2,0,1,2,2,1,0,2,2,0,1,2,2,1,		0,1,0,1,2,2,2,2,2,2,2,2,0,1,0,1,		0,0,0,0,2,1,2,1,2,1,2,1,2,1,2,1,
	0,1,0,1,0,1,0,1,0,1,0,1,2,2,2,2,		0,2,2,2,0,1,1,1,0,2,2,2,0,1,1,1,		0,0,0,2,1,1,1,2,0,0,0,2,1,1,1,2,		0,0,0,0,2,1,1,2,2,1,1,2,2,1,1,2,		0,2,2,2,0,1,1,1,0,1,1,1,0,2,2,2,		0,0,0,2,1,1,1,2,1,1,1,2,0,0,0,2,		0,1,1,0,0,1,1,0,0,1,1,0,2,2,2,2,		0,0,0,0,0,0,0,0,2,1,1,2,2,1,1,2,
	0,1,1,0,0,1,1,0,2,2,2,2,2,2,2,2,		0,0,2,2,0,0,1,1,0,0,1,1,0,0,2,2,		0,0,2,2,1,1,2,2,1,1,2,2,0,0,2,2,		0,0,0,0,0,0,0,0,0,0,0,0,2,1,1,2,		0,0,0,2,0,0,0,1,0,0,0,2,0,0,0,1,		0,2,2,2,1,2,2,2,0,2,2,2,1,2,2,2,		0,1,0,1,2,2,2,2,2,2,2,2,2,2,2,2,		0,1,1,1,2,0,1,1,2,2,0,1,2,2,2,0,
};

static const  int g_bc7_table_anchor_index_third_subset_1[64] =
{
	3, 3,15,15, 8, 3,15,15,		8, 8, 6, 6, 6, 5, 3, 3,		3, 3, 8,15, 3, 3, 6,10,		5, 8, 8, 6, 8, 5,15,15,		8,15, 3, 5, 6,10, 8,15,		15, 3,15, 5,15,15,15,15,		3,15, 5, 5, 5, 8, 5,10,		5,10, 8,13,15,12, 3, 3
};

static const  int g_bc7_table_anchor_index_third_subset_2[64] =
{
	15, 8, 8, 3,15,15, 3, 8,		15,15,15,15,15,15,15, 8,		15, 8,15, 3,15, 8,15, 8,		3,15, 6,10,15,15,10, 8,		15, 3,15,10,10, 8, 9,10,		6,15, 8,15, 3, 6, 6, 8,		15, 3,15,15,15,15,15,15,		15,15,15,15, 3,15,15, 8
};

static const  int g_bc7_num_subsets[8] = { 3, 2, 3, 2, 1, 1, 1, 2 };
static const  int g_bc7_partition_bits[8] = { 4, 6, 6, 6, 0, 0, 0, 6 };
[[maybe_unused]] static const  int g_bc7_rotation_bits[8] = { 0, 0, 0, 0, 2, 2, 0, 0 };
static const  int g_bc7_color_index_bitcount[8] = { 3, 3, 2, 2, 2, 2, 4, 2 };
static int  get_bc7_color_index_size( int mode,  int index_selection_bit) { return g_bc7_color_index_bitcount[mode] + index_selection_bit; }
static  int g_bc7_alpha_index_bitcount[8] = { 0, 0, 0, 0, 3, 2, 4, 2 };
static  int get_bc7_alpha_index_size( int mode,  int index_selection_bit) { return g_bc7_alpha_index_bitcount[mode] - index_selection_bit; }
static const  int g_bc7_mode_has_p_bits[8] = { 1, 1, 0, 1, 0, 0, 1, 1 };
static const  int g_bc7_mode_has_shared_p_bits[8] = { 0, 1, 0, 0, 0, 0, 0, 0 };
static const  int g_bc7_color_precision_table[8] = { 4, 6, 5, 7, 5, 7, 7, 5 };
[[maybe_unused]] static const  int g_bc7_color_precision_plus_pbit_table[8] = { 5, 7, 5, 8, 5, 7, 8, 6 };
static const  int g_bc7_alpha_precision_table[8] = { 0, 0, 0, 0, 6, 8, 7, 5 };
[[maybe_unused]] static const  int g_bc7_alpha_precision_plus_pbit_table[8] = { 0, 0, 0, 0, 6, 8, 8, 6 };
static  bool get_bc7_mode_has_seperate_alpha_selectors( int mode) { return (mode == 4) || (mode == 5); }

struct endpoint_err
{
	uint16_t m_error;
	uint8_t m_lo;
	uint8_t m_hi;
};

// Guarded store into endpoint_err::m_error (a real uint16_t). The stored quantity
// is always a single-channel squared error (k-c)^2 with k,c in [0,255], so it is
// <= 255^2 = 65025 <= UINT16_MAX by construction. This assert verifies that
// invariant on every store; if it ever fires (e.g. a weighted error gets routed
// here), the value would silently truncate at 16 bits, so the assert must hold.
static inline uint16_t safe_cast_uint16(int v)
{
	assert(v >= 0 && v <= (int)UINT16_MAX);
	return (uint16_t)v;
}

static  endpoint_err g_bc7_mode_1_optimal_endpoints[256][2]; // [c][pbit]
const  uint32_t BC7E_MODE_1_OPTIMAL_INDEX = 2;

static  endpoint_err g_bc7_mode_7_optimal_endpoints[256][2][2]; // [c][pbit][hp][lp]
const  uint32_t BC7E_MODE_7_OPTIMAL_INDEX = 1;

static  endpoint_err g_bc7_mode_6_optimal_endpoints[256][2][2]; // [c][hp][lp]
const  uint32_t BC7E_MODE_6_OPTIMAL_INDEX = 5;

static  uint32_t g_bc7_mode_4_optimal_endpoints3[256]; // [c]
static  uint32_t g_bc7_mode_4_optimal_endpoints2[256]; // [c]
const  uint32_t BC7E_MODE_4_OPTIMAL_INDEX3 = 2;
const  uint32_t BC7E_MODE_4_OPTIMAL_INDEX2 = 1;

static  uint32_t g_bc7_mode_5_optimal_endpoints[256]; // [c]
const  uint32_t BC7E_MODE_5_OPTIMAL_INDEX = 1;

static  endpoint_err g_bc7_mode_0_optimal_endpoints[256][2][2]; // [c][hp][lp]
const  uint32_t BC7E_MODE_0_OPTIMAL_INDEX = 2;

static std::atomic<bool> g_codec_initialized(false);

// Pure-scalar O(L*H + 256) optimal single-color endpoint table builder.
// Bitwise-exact match to ascending `for (l) for (h) if (err < best.m_error)` where
//   k = (pLow_vals[l] * (64 - weight) + pHigh_vals[h] * weight + 32) >> 6,
//   err = (k - c)^2, ties broken by lexicographically smallest (l, h).
static void build_optimal_endpoint_table(
	endpoint_err out[256],
	uint32_t num_l, const uint32_t* pLow_vals,
	uint32_t num_h, const uint32_t* pHigh_vals,
	uint32_t weight)
{
	assert((num_l > 0) && (num_l <= 128) && (num_h > 0) && (num_h <= 128));
	assert(weight <= 64);

	uint32_t high_w[128];
	for (uint32_t h = 0; h < num_h; h++)
		high_w[h] = pHigh_vals[h] * weight;

	// Descending (l, h) scan makes the final unconditional write to first_lh[k]
	// the exact lexicographically smallest (l << 8) | h that produces interpolated value k.
	const uint16_t UNREACHABLE = 0xFFFF;
	uint16_t first_lh[256];
	for (uint32_t k = 0; k < 256; k++)
		first_lh[k] = UNREACHABLE;

	const uint32_t inv_weight = 64 - weight;
	for (int l = (int)num_l - 1; l >= 0; l--)
	{
		const uint32_t base = pLow_vals[l] * inv_weight + 32;
		const uint16_t l_hi = (uint16_t)(l << 8);
		for (int h = (int)num_h - 1; h >= 0; h--)
		{
			const uint32_t k = (base + high_w[h]) >> 6;
			assert(k < 256);
			first_lh[k] = (uint16_t)(l_hi | (uint16_t)h);
		}
	}

	// Pass 1 (forward): nearest reachable k <= c
	int nearest_le[256];
	int last = -1;
	for (int c = 0; c < 256; c++)
	{
		if (first_lh[c] != UNREACHABLE)
			last = c;
		nearest_le[c] = last;
	}

	// Pass 2 (backward): nearest reachable k >= c, then choose closer of (kl, kr),
	// breaking exact distance ties by lexicographically smallest (l, h).
	int next = -1;
	for (int c = 255; c >= 0; c--)
	{
		if (first_lh[c] != UNREACHABLE)
			next = c;

		const int kl = nearest_le[c];
		const int kr = next;
		int kb, d;
		if (kl == kr)
		{
			assert(kl == c);
			kb = c;
			d = 0;
		}
		else if (kl < 0)
		{
			assert(kr >= 0);
			kb = kr;
			d = kr - c;
		}
		else if (kr < 0)
		{
			kb = kl;
			d = c - kl;
		}
		else
		{
			const int dl = c - kl;
			const int dr = kr - c;
			if ((dl < dr) || ((dl == dr) && (first_lh[kl] < first_lh[kr])))
			{
				kb = kl;
				d = dl;
			}
			else
			{
				kb = kr;
				d = dr;
			}
		}

		const uint16_t lh = first_lh[kb];
		out[c].m_error = safe_cast_uint16(d * d);
		out[c].m_lo = (uint8_t)(lh >> 8);
		out[c].m_hi = (uint8_t)(lh & 0xFF);
	}
}

 void bc7e_compress_block_init()
{
	if (g_codec_initialized.load(std::memory_order_acquire))
		return;

	endpoint_err tmp[256];

	// Mode 0: 444.1 (4-bit endpoint + 1-bit p-bit -> 5-bit expanded to 8-bit)
	{
		uint32_t vals[2][16];
		for (uint32_t p = 0; p < 2; p++)
		{
			for (uint32_t x = 0; x < 16; x++)
			{
				uint32_t v = ((x << 1) | p) << 3;
				vals[p][x] = v | (v >> 5);
			}
		}
		const uint32_t w = g_bc7_weights3[BC7E_MODE_0_OPTIMAL_INDEX];
		for (uint32_t hp = 0; hp < 2; hp++)
		{
			for (uint32_t lp = 0; lp < 2; lp++)
			{
				build_optimal_endpoint_table(tmp, 16, vals[lp], 16, vals[hp], w);
				for (uint32_t c = 0; c < 256; c++)
					g_bc7_mode_0_optimal_endpoints[c][hp][lp] = tmp[c];
			}
		}
	}

	// Mode 1: 666.1 (6-bit endpoint + shared 1-bit p-bit -> 7-bit expanded to 8-bit)
	{
		uint32_t vals[2][64];
		for (uint32_t lp = 0; lp < 2; lp++)
		{
			for (uint32_t x = 0; x < 64; x++)
			{
				uint32_t v = ((x << 1) | lp) << 1;
				vals[lp][x] = v | (v >> 7);
			}
		}
		const uint32_t w = g_bc7_weights3[BC7E_MODE_1_OPTIMAL_INDEX];
		for (uint32_t lp = 0; lp < 2; lp++)
		{
			build_optimal_endpoint_table(tmp, 64, vals[lp], 64, vals[lp], w);
			for (uint32_t c = 0; c < 256; c++)
				g_bc7_mode_1_optimal_endpoints[c][lp] = tmp[c];
		}
	}

	// Mode 6: 777.1 4-bit indices (7-bit endpoint + 1-bit p-bit -> 8-bit)
	{
		uint32_t vals[2][128];
		for (uint32_t p = 0; p < 2; p++)
			for (uint32_t x = 0; x < 128; x++)
				vals[p][x] = (x << 1) | p;

		const uint32_t w = g_bc7_weights4[BC7E_MODE_6_OPTIMAL_INDEX];
		for (uint32_t hp = 0; hp < 2; hp++)
		{
			for (uint32_t lp = 0; lp < 2; lp++)
			{
				build_optimal_endpoint_table(tmp, 128, vals[lp], 128, vals[hp], w);
				for (uint32_t c = 0; c < 256; c++)
					g_bc7_mode_6_optimal_endpoints[c][hp][lp] = tmp[c];
			}
		}
	}

	// Mode 5: 777 2-bit indices (7-bit endpoint expanded to 8-bit)
	{
		uint32_t vals[128];
		for (uint32_t x = 0; x < 128; x++)
		{
			uint32_t v = x << 1;
			vals[x] = v | (v >> 7);
		}
		build_optimal_endpoint_table(tmp, 128, vals, 128, vals, g_bc7_weights2[BC7E_MODE_5_OPTIMAL_INDEX]);
		for (uint32_t c = 0; c < 256; c++)
			g_bc7_mode_5_optimal_endpoints[c] = (uint32_t)tmp[c].m_lo | (((uint32_t)tmp[c].m_hi) << 8);
	}

	// Mode 4: 555 3-bit and 2-bit indices (5-bit endpoint expanded to 8-bit)
	{
		uint32_t vals[32];
		for (uint32_t x = 0; x < 32; x++)
		{
			uint32_t v = x << 3;
			vals[x] = v | (v >> 5);
		}
		build_optimal_endpoint_table(tmp, 32, vals, 32, vals, g_bc7_weights3[BC7E_MODE_4_OPTIMAL_INDEX3]);
		for (uint32_t c = 0; c < 256; c++)
			g_bc7_mode_4_optimal_endpoints3[c] = (uint32_t)tmp[c].m_lo | (((uint32_t)tmp[c].m_hi) << 8);

		build_optimal_endpoint_table(tmp, 32, vals, 32, vals, g_bc7_weights2[BC7E_MODE_4_OPTIMAL_INDEX2]);
		for (uint32_t c = 0; c < 256; c++)
			g_bc7_mode_4_optimal_endpoints2[c] = (uint32_t)tmp[c].m_lo | (((uint32_t)tmp[c].m_hi) << 8);
	}

	// Mode 7: 555.1 2-bit indices (5-bit endpoint + 1-bit p-bit -> 6-bit expanded to 8-bit)
	{
		uint32_t vals[2][32];
		for (uint32_t p = 0; p < 2; p++)
		{
			for (uint32_t x = 0; x < 32; x++)
			{
				uint32_t v = ((x << 1) | p) << 2;
				vals[p][x] = v | (v >> 6);
			}
		}
		const uint32_t w = g_bc7_weights2[BC7E_MODE_7_OPTIMAL_INDEX];
		for (uint32_t hp = 0; hp < 2; hp++)
		{
			for (uint32_t lp = 0; lp < 2; lp++)
			{
				build_optimal_endpoint_table(tmp, 32, vals[lp], 32, vals[hp], w);
				for (uint32_t c = 0; c < 256; c++)
					g_bc7_mode_7_optimal_endpoints[c][hp][lp] = tmp[c];
			}
		}
	}

	g_codec_initialized.store(true, std::memory_order_release);
}

static void compute_least_squares_endpoints_rgba(uint32_t N, const  int * pSelectors, const  vec4F * pSelector_weights,  vec4F * pXl,  vec4F * pXh, const  color_quad_i *  pColors)
{
	// Least squares using normal equations: http://www.cs.cornell.edu/~bindel/class/cs3220-s12/notes/lec10.pdf 
	// I did this in matrix form first, expanded out all the ops, then optimized it a bit.
	float z00 = 0.0f, z01 = 0.0f, z10 = 0.0f, z11 = 0.0f;
	float q00_r = 0.0f, q10_r = 0.0f, t_r = 0.0f;
	float q00_g = 0.0f, q10_g = 0.0f, t_g = 0.0f;
	float q00_b = 0.0f, q10_b = 0.0f, t_b = 0.0f;
	float q00_a = 0.0f, q10_a = 0.0f, t_a = 0.0f;
	for ( uint32_t i = 0; i < N; i++)
	{
		const uint32_t sel = pSelectors[i];

		z00 += pSelector_weights[sel].m_c[0];
		z10 += pSelector_weights[sel].m_c[1];
		z11 += pSelector_weights[sel].m_c[2];

		float w = pSelector_weights[sel].m_c[3];

		q00_r += w * (int)pColors[i].m_c[0]; t_r += (int)pColors[i].m_c[0];
		q00_g += w * (int)pColors[i].m_c[1]; t_g += (int)pColors[i].m_c[1];
		q00_b += w * (int)pColors[i].m_c[2]; t_b += (int)pColors[i].m_c[2];
		q00_a += w * (int)pColors[i].m_c[3]; t_a += (int)pColors[i].m_c[3];
	}

	q10_r = t_r - q00_r;
	q10_g = t_g - q00_g;
	q10_b = t_b - q00_b;
	q10_a = t_a - q00_a;

	z01 = z10;

	float det = z00 * z11 - z01 * z10;
	if (det != 0.0f)
		det = 1.0f / det;

	float iz00, iz01, iz10, iz11;
	iz00 = z11 * det;
	iz01 = -z01 * det;
	iz10 = -z10 * det;
	iz11 = z00 * det;

	// TODO: pXl and pXh are reversed here (z00=sum(w^2), q00=sum(w*c), so iz00*q00+iz01*q10 solves for Xh/w=1 and iz10*q00+iz11*q10 solves for Xl/w=0).
	// Masked in bc7e_scalar because evaluate_solution() re-selects selectors against symmetric weights; left unchanged for now to avoid perturbing output.
	pXl->m_c[0] = (float)(iz00 * q00_r + iz01 * q10_r); pXh->m_c[0] = (float)(iz10 * q00_r + iz11 * q10_r);
	pXl->m_c[1] = (float)(iz00 * q00_g + iz01 * q10_g); pXh->m_c[1] = (float)(iz10 * q00_g + iz11 * q10_g);
	pXl->m_c[2] = (float)(iz00 * q00_b + iz01 * q10_b); pXh->m_c[2] = (float)(iz10 * q00_b + iz11 * q10_b);
	pXl->m_c[3] = (float)(iz00 * q00_a + iz01 * q10_a); pXh->m_c[3] = (float)(iz10 * q00_a + iz11 * q10_a);
}

static void compute_least_squares_endpoints_rgb(uint32_t N, const  int * pSelectors, const  vec4F * pSelector_weights,  vec4F * pXl,  vec4F * pXh, const  color_quad_i * pColors)
{
	// Least squares using normal equations: http://www.cs.cornell.edu/~bindel/class/cs3220-s12/notes/lec10.pdf 
	// I did this in matrix form first, expanded out all the ops, then optimized it a bit.
	float z00 = 0.0f, z01 = 0.0f, z10 = 0.0f, z11 = 0.0f;
	float q00_r = 0.0f, q10_r = 0.0f, t_r = 0.0f;
	float q00_g = 0.0f, q10_g = 0.0f, t_g = 0.0f;
	float q00_b = 0.0f, q10_b = 0.0f, t_b = 0.0f;
	for ( uint32_t i = 0; i < N; i++)
	{
		const uint32_t sel = pSelectors[i];

		z00 += pSelector_weights[sel].m_c[0];
		z10 += pSelector_weights[sel].m_c[1];
		z11 += pSelector_weights[sel].m_c[2];
		float w = pSelector_weights[sel].m_c[3];

		q00_r += w * (int)pColors[i].m_c[0]; t_r += (int)pColors[i].m_c[0];
		q00_g += w * (int)pColors[i].m_c[1]; t_g += (int)pColors[i].m_c[1];
		q00_b += w * (int)pColors[i].m_c[2]; t_b += (int)pColors[i].m_c[2];
	}

	q10_r = t_r - q00_r;
	q10_g = t_g - q00_g;
	q10_b = t_b - q00_b;

	z01 = z10;

	float det = z00 * z11 - z01 * z10;
	if (det != 0.0f)
		det = 1.0f / det;

	float iz00, iz01, iz10, iz11;
	iz00 = z11 * det;
	iz01 = -z01 * det;
	iz10 = -z10 * det;
	iz11 = z00 * det;

	// TODO: pXl and pXh are reversed here (z00=sum(w^2), q00=sum(w*c), so iz00*q00+iz01*q10 solves for Xh/w=1 and iz10*q00+iz11*q10 solves for Xl/w=0).
	// Masked in bc7e_scalar because evaluate_solution() re-selects selectors against symmetric weights; left unchanged for now to avoid perturbing output.
	pXl->m_c[0] = (float)(iz00 * q00_r + iz01 * q10_r); pXh->m_c[0] = (float)(iz10 * q00_r + iz11 * q10_r);
	pXl->m_c[1] = (float)(iz00 * q00_g + iz01 * q10_g); pXh->m_c[1] = (float)(iz10 * q00_g + iz11 * q10_g);
	pXl->m_c[2] = (float)(iz00 * q00_b + iz01 * q10_b); pXh->m_c[2] = (float)(iz10 * q00_b + iz11 * q10_b);
}

static void compute_least_squares_endpoints_a(uint32_t N, const  int * pSelectors, const vec4F * pSelector_weights,  float * pXl,  float * pXh, const  color_quad_i * pColors)
{
	// Least squares using normal equations: http://www.cs.cornell.edu/~bindel/class/cs3220-s12/notes/lec10.pdf 
	// I did this in matrix form first, expanded out all the ops, then optimized it a bit.
	float z00 = 0.0f, z01 = 0.0f, z10 = 0.0f, z11 = 0.0f;
	float q00_a = 0.0f, q10_a = 0.0f, t_a = 0.0f;
	for ( uint32_t i = 0; i < N; i++)
	{
		const uint32_t sel = pSelectors[i];

		z00 += pSelector_weights[sel].m_c[0];
		z10 += pSelector_weights[sel].m_c[1];
		z11 += pSelector_weights[sel].m_c[2];
		float w = pSelector_weights[sel].m_c[3];

		q00_a += w * (int)pColors[i].m_c[3]; t_a += (int)pColors[i].m_c[3];
	}

	q10_a = t_a - q00_a;

	z01 = z10;

	float det = z00 * z11 - z01 * z10;
	if (det != 0.0f)
		det = 1.0f / det;

	float iz00, iz01, iz10, iz11;
	iz00 = z11 * det;
	iz01 = -z01 * det;
	iz10 = -z10 * det;
	iz11 = z00 * det;

	// TODO: pXl and pXh are reversed here (see compute_least_squares_endpoints_rgba() above).
	*pXl = (float)(iz00 * q00_a + iz01 * q10_a); *pXh = (float)(iz10 * q00_a + iz11 * q10_a);
}

struct color_cell_compressor_params
{
	 uint32_t m_num_selector_weights;
	const uint32_t * m_pSelector_weights;
	const vec4F * m_pSelector_weightsx;
	 uint32_t m_comp_bits;
	 uint32_t m_weights[4];
	 bool m_has_alpha;
	 bool m_has_pbits;
	 bool m_endpoints_share_pbit;
	 bool m_perceptual;
	 // Exact opaque alpha (bc7e_compress_block_params::m_opaque_settings.m_exact_opaque_alpha): only set
	 // around the opaque mode 6 search. Restricts both endpoints' p-bits to 1, so the opaque block's alpha
	 // endpoints (127) decode to (127 << 1) | 1 = 255 instead of possibly 254.
	 bool m_force_pbits_1;
};

static inline void color_cell_compressor_params_clear( color_cell_compressor_params * p)
{
	p->m_num_selector_weights = 0;
	p->m_pSelector_weights = NULL;
	p->m_pSelector_weightsx = NULL;
	p->m_comp_bits = 0;
	p->m_perceptual = false;
	p->m_weights[0] = 1;
	p->m_weights[1] = 1;
	p->m_weights[2] = 1;
	p->m_weights[3] = 1;
	p->m_has_alpha = false;
	p->m_has_pbits = false;
	p->m_endpoints_share_pbit = false;
	p->m_force_pbits_1 = false;
}

struct color_cell_compressor_results
{
	uint64_t m_best_overall_err;
	color_quad_i m_low_endpoint;
	color_quad_i m_high_endpoint;
	uint32_t m_pbits[2];
	int *m_pSelectors;
	int *m_pSelectors_temp;
	// True if this subset's result was produced by the precomputed "one color"
	// optimal-endpoint lookup tables (the solid/allSame path or the average-color
	// candidate). Those place endpoints at extreme positions that only land at one
	// fixed weight -- a hint to callers that this subset is "weird" (fragile under
	// lossy weight recoding).
	bool m_used_lut;
};

static inline color_quad_i scale_color(const  color_quad_i * pC, const  color_cell_compressor_params * pParams)
{
	color_quad_i results;

	const uint32_t n = pParams->m_comp_bits + (pParams->m_has_pbits ? 1 : 0);
	assert((n >= 4) && (n <= 8));

	for ( uint32_t i = 0; i < 4; i++)
	{
		uint32_t v = pC->m_c[i] << (8 - n);
		v |= (v >> n);
		assert(v <= 255);
		results.m_c[i] = v;
	}

	return results;
}

static const float pr_weight = (.5f / (1.0f - .2126f)) * (.5f / (1.0f - .2126f));
static const float pb_weight = (.5f / (1.0f - .0722f)) * (.5f / (1.0f - .0722f));

static inline uint64_t compute_color_distance_rgb(const  color_quad_i *  pE1, const  color_quad_i * pE2,  bool perceptual, const uint32_t  weights[4])
{
	if (perceptual)
	{
		const float l1 = pE1->m_c[0] * .2126f + pE1->m_c[1] * .7152f + pE1->m_c[2] * .0722f;
		const float cr1 = pE1->m_c[0] - l1;
		const float cb1 = pE1->m_c[2] - l1;

		const float l2 = pE2->m_c[0] * .2126f + pE2->m_c[1] * .7152f + pE2->m_c[2] * .0722f;
		const float cr2 = pE2->m_c[0] - l2;
		const float cb2 = pE2->m_c[2] - l2;

		float dl = l1 - l2;
		float dcr = cr1 - cr2;
		float dcb = cb1 - cb2;

		return (int64_t)(weights[0] * (dl * dl) + weights[1] * pr_weight * (dcr * dcr) + weights[2] * pb_weight * (dcb * dcb));
	}
	else
	{
		float dr = (float)pE1->m_c[0] - (float)pE2->m_c[0];
		float dg = (float)pE1->m_c[1] - (float)pE2->m_c[1];
		float db = (float)pE1->m_c[2] - (float)pE2->m_c[2];
		
		return (int64_t)(weights[0] * dr * dr + weights[1] * dg * dg + weights[2] * db * db);
	}
}

static inline uint64_t compute_color_distance_rgba(const  color_quad_i * pE1, const  color_quad_i * pE2,  bool perceptual, const uint32_t  weights[4])
{
	float da = (float)pE1->m_c[3] - (float)pE2->m_c[3];
	float a_err = weights[3] * (da * da);

	if (perceptual)
	{
		const float l1 = pE1->m_c[0] * .2126f + pE1->m_c[1] * .7152f + pE1->m_c[2] * .0722f;
		const float cr1 = pE1->m_c[0] - l1;
		const float cb1 = pE1->m_c[2] - l1;

		const float l2 = pE2->m_c[0] * .2126f + pE2->m_c[1] * .7152f + pE2->m_c[2] * .0722f;
		const float cr2 = pE2->m_c[0] - l2;
		const float cb2 = pE2->m_c[2] - l2;

		float dl = l1 - l2;
		float dcr = cr1 - cr2;
		float dcb = cb1 - cb2;

		return (int64_t)(weights[0] * (dl * dl) + weights[1] * pr_weight * (dcr * dcr) + weights[2] * pb_weight * (dcb * dcb) + a_err);
	}
	else
	{
		float dr = (float)pE1->m_c[0] - (float)pE2->m_c[0];
		float dg = (float)pE1->m_c[1] - (float)pE2->m_c[1];
		float db = (float)pE1->m_c[2] - (float)pE2->m_c[2];
		
		return (int64_t)(weights[0] * dr * dr + weights[1] * dg * dg + weights[2] * db * db + a_err);
	}
}

static uint64_t pack_mode1_to_one_color(const  color_cell_compressor_params * pParams,  color_cell_compressor_results * pResults, uint32_t r, uint32_t g, uint32_t b, 
	 int * pSelectors, uint32_t num_pixels, const  color_quad_i * pPixels)
{
	uint32_t best_err = UINT_MAX;
	uint32_t best_p = 0;

	for ( uint32_t p = 0; p < 2; p++)
	{
		uint32_t err = g_bc7_mode_1_optimal_endpoints[r][p].m_error + g_bc7_mode_1_optimal_endpoints[g][p].m_error + g_bc7_mode_1_optimal_endpoints[b][p].m_error;
		if (err < best_err)
		{
			best_err = err;
			best_p = p;
		}
	}

	const endpoint_err *pEr = &g_bc7_mode_1_optimal_endpoints[r][best_p];
	const endpoint_err *pEg = &g_bc7_mode_1_optimal_endpoints[g][best_p];
	const endpoint_err *pEb = &g_bc7_mode_1_optimal_endpoints[b][best_p];

	color_quad_i_set(&pResults->m_low_endpoint, pEr->m_lo, pEg->m_lo, pEb->m_lo, 0);
	color_quad_i_set(&pResults->m_high_endpoint, pEr->m_hi, pEg->m_hi, pEb->m_hi, 0);
	pResults->m_pbits[0] = best_p;
	pResults->m_pbits[1] = 0;

	for ( uint32_t i = 0; i < num_pixels; i++)
		pSelectors[i] = BC7E_MODE_1_OPTIMAL_INDEX;

	color_quad_i p;
	
	for ( uint32_t i = 0; i < 3; i++)
	{
		uint32_t low = ((pResults->m_low_endpoint.m_c[i] << 1) | pResults->m_pbits[0]) << 1;
		low |= (low >> 7);

		uint32_t high = ((pResults->m_high_endpoint.m_c[i] << 1) | pResults->m_pbits[0]) << 1;
		high |= (high >> 7);

		p.m_c[i] = (low * (64 - g_bc7_weights3[BC7E_MODE_1_OPTIMAL_INDEX]) + high * g_bc7_weights3[BC7E_MODE_1_OPTIMAL_INDEX] + 32) >> 6;
	}

	p.m_c[3] = 255;

	uint64_t total_err = 0;
	for ( uint32_t i = 0; i < num_pixels; i++)
		total_err += compute_color_distance_rgb(&p, &pPixels[i], pParams->m_perceptual, pParams->m_weights);

	pResults->m_best_overall_err = total_err;

	return total_err;
}

static uint64_t pack_mode24_to_one_color(const  color_cell_compressor_params * pParams,  color_cell_compressor_results * pResults, uint32_t r, uint32_t g, uint32_t b, 
	 int * pSelectors, uint32_t num_pixels, const  color_quad_i * pPixels)
{
	uint32_t er, eg, eb;

	if (pParams->m_num_selector_weights == 8)
	{
		er = g_bc7_mode_4_optimal_endpoints3[r];
		eg = g_bc7_mode_4_optimal_endpoints3[g];
		eb = g_bc7_mode_4_optimal_endpoints3[b];
	}
	else
	{
		er = g_bc7_mode_4_optimal_endpoints2[r];
		eg = g_bc7_mode_4_optimal_endpoints2[g];
		eb = g_bc7_mode_4_optimal_endpoints2[b];
	}
	
	color_quad_i_set(&pResults->m_low_endpoint, er & 0xFF, eg & 0xFF, eb & 0xFF, 0);
	color_quad_i_set(&pResults->m_high_endpoint, er >> 8, eg >> 8, eb >> 8, 0);

	for ( uint32_t i = 0; i < num_pixels; i++)
		pSelectors[i] = (pParams->m_num_selector_weights == 8) ? BC7E_MODE_4_OPTIMAL_INDEX3 : BC7E_MODE_4_OPTIMAL_INDEX2;

	color_quad_i p;
	
	for ( uint32_t i = 0; i < 3; i++)
	{
		uint32_t low = pResults->m_low_endpoint.m_c[i] << 3;
		low |= (low >> 5);

		uint32_t high = pResults->m_high_endpoint.m_c[i] << 3;
		high |= (high >> 5);

		if (pParams->m_num_selector_weights == 8)
			p.m_c[i] = (low * (64 - g_bc7_weights3[BC7E_MODE_4_OPTIMAL_INDEX3]) + high * g_bc7_weights3[BC7E_MODE_4_OPTIMAL_INDEX3] + 32) >> 6;
		else
			p.m_c[i] = (low * (64 - g_bc7_weights2[BC7E_MODE_4_OPTIMAL_INDEX2]) + high * g_bc7_weights2[BC7E_MODE_4_OPTIMAL_INDEX2] + 32) >> 6;
	}
	
	p.m_c[3] = 255;

	uint64_t total_err = 0;
	for ( uint32_t i = 0; i < num_pixels; i++)
		total_err += compute_color_distance_rgb(&p, &pPixels[i], pParams->m_perceptual, pParams->m_weights);

	pResults->m_best_overall_err = total_err;

	return total_err;
}

static uint64_t pack_mode0_to_one_color(const  color_cell_compressor_params * pParams,  color_cell_compressor_results * pResults, uint32_t r, uint32_t g, uint32_t b, 
	 int * pSelectors, uint32_t num_pixels, const  color_quad_i * pPixels)
{
	uint32_t best_err = UINT_MAX;
	uint32_t best_p = 0;

	for ( uint32_t p = 0; p < 4; p++)
	{
		uint32_t err = g_bc7_mode_0_optimal_endpoints[r][p >> 1][p & 1].m_error + g_bc7_mode_0_optimal_endpoints[g][p >> 1][p & 1].m_error + g_bc7_mode_0_optimal_endpoints[b][p >> 1][p & 1].m_error;
		if (err < best_err)
		{
			best_err = err;
			best_p = p;
		}
	}

	const endpoint_err *pEr = &g_bc7_mode_0_optimal_endpoints[r][best_p >> 1][best_p & 1];
	const endpoint_err *pEg = &g_bc7_mode_0_optimal_endpoints[g][best_p >> 1][best_p & 1];
	const endpoint_err *pEb = &g_bc7_mode_0_optimal_endpoints[b][best_p >> 1][best_p & 1];

	color_quad_i_set(&pResults->m_low_endpoint, pEr->m_lo, pEg->m_lo, pEb->m_lo, 0);

	color_quad_i_set(&pResults->m_high_endpoint, pEr->m_hi, pEg->m_hi, pEb->m_hi, 0);

	pResults->m_pbits[0] = best_p & 1;
	pResults->m_pbits[1] = best_p >> 1;

	for ( uint32_t i = 0; i < num_pixels; i++)
		pSelectors[i] = BC7E_MODE_0_OPTIMAL_INDEX;

	color_quad_i p;
	
	for ( uint32_t i = 0; i < 3; i++)
	{
		uint32_t low = ((pResults->m_low_endpoint.m_c[i] << 1) | pResults->m_pbits[0]) << 3;
		low |= (low >> 5);

		uint32_t high = ((pResults->m_high_endpoint.m_c[i] << 1) | pResults->m_pbits[1]) << 3;
		high |= (high >> 5);

		p.m_c[i] = (low * (64 - g_bc7_weights3[BC7E_MODE_0_OPTIMAL_INDEX]) + high * g_bc7_weights3[BC7E_MODE_0_OPTIMAL_INDEX] + 32) >> 6;
	}
	
	p.m_c[3] = 255;

	uint64_t total_err = 0;
	for ( uint32_t i = 0; i < num_pixels; i++)
		total_err += compute_color_distance_rgb(&p, &pPixels[i], pParams->m_perceptual, pParams->m_weights);

	pResults->m_best_overall_err = total_err;

	return total_err;
}

static uint64_t pack_mode6_to_one_color(const  color_cell_compressor_params * pParams,  color_cell_compressor_results * pResults, uint32_t r, uint32_t g, uint32_t b, uint32_t a,
	 int * pSelectors, uint32_t num_pixels, const  color_quad_i * pPixels)
{
	uint32_t best_err = UINT_MAX;
	uint32_t best_p = 0;

	// Exact opaque alpha: only p-bits (1, 1), so A = 255 decodes as 255.
	for ( uint32_t p = pParams->m_force_pbits_1 ? 3 : 0; p < 4; p++)
	{
		 uint32_t hi_p = p >> 1;
		 uint32_t lo_p = p & 1;
		uint32_t err = g_bc7_mode_6_optimal_endpoints[r][hi_p][lo_p].m_error + g_bc7_mode_6_optimal_endpoints[g][hi_p][lo_p].m_error + g_bc7_mode_6_optimal_endpoints[b][hi_p][lo_p].m_error + g_bc7_mode_6_optimal_endpoints[a][hi_p][lo_p].m_error;
		if (err < best_err)
		{
			best_err = err;
			best_p = p;
		}
	}

	uint32_t best_hi_p = best_p >> 1;
	uint32_t best_lo_p = best_p & 1;

	const endpoint_err *pEr = &g_bc7_mode_6_optimal_endpoints[r][best_hi_p][best_lo_p];
	const endpoint_err *pEg = &g_bc7_mode_6_optimal_endpoints[g][best_hi_p][best_lo_p];
	const endpoint_err *pEb = &g_bc7_mode_6_optimal_endpoints[b][best_hi_p][best_lo_p];
	const endpoint_err *pEa = &g_bc7_mode_6_optimal_endpoints[a][best_hi_p][best_lo_p];

	color_quad_i_set(&pResults->m_low_endpoint, pEr->m_lo, pEg->m_lo, pEb->m_lo, pEa->m_lo);

	color_quad_i_set(&pResults->m_high_endpoint, pEr->m_hi, pEg->m_hi, pEb->m_hi, pEa->m_hi);

	pResults->m_pbits[0] = best_lo_p;
	pResults->m_pbits[1] = best_hi_p;

	for ( uint32_t i = 0; i < num_pixels; i++)
		pSelectors[i] = BC7E_MODE_6_OPTIMAL_INDEX;

	color_quad_i p;
	
	for ( uint32_t i = 0; i < 4; i++)
	{
		uint32_t low = (pResults->m_low_endpoint.m_c[i] << 1) | pResults->m_pbits[0];
		uint32_t high = (pResults->m_high_endpoint.m_c[i] << 1) | pResults->m_pbits[1];
		
		p.m_c[i] = (low * (64 - g_bc7_weights4[BC7E_MODE_6_OPTIMAL_INDEX]) + high * g_bc7_weights4[BC7E_MODE_6_OPTIMAL_INDEX] + 32) >> 6;
	}

	uint64_t total_err = 0;
	for ( uint32_t i = 0; i < num_pixels; i++)
		total_err += compute_color_distance_rgba(&p, &pPixels[i], pParams->m_perceptual, pParams->m_weights);

	pResults->m_best_overall_err = total_err;

	return total_err;
}

static uint64_t pack_mode7_to_one_color(const  color_cell_compressor_params * pParams,  color_cell_compressor_results * pResults, uint32_t r, uint32_t g, uint32_t b, uint32_t a,
	 int * pSelectors, uint32_t num_pixels, const  color_quad_i * pPixels)
{
	uint32_t best_err = UINT_MAX;
	uint32_t best_p = 0;

	for ( uint32_t p = 0; p < 4; p++)
	{
		 uint32_t hi_p = p >> 1;
		 uint32_t lo_p = p & 1;
		uint32_t err = g_bc7_mode_7_optimal_endpoints[r][hi_p][lo_p].m_error + g_bc7_mode_7_optimal_endpoints[g][hi_p][lo_p].m_error + g_bc7_mode_7_optimal_endpoints[b][hi_p][lo_p].m_error + g_bc7_mode_7_optimal_endpoints[a][hi_p][lo_p].m_error;
		if (err < best_err)
		{
			best_err = err;
			best_p = p;
		}
	}

	uint32_t best_hi_p = best_p >> 1;
	uint32_t best_lo_p = best_p & 1;

	const endpoint_err *pEr = &g_bc7_mode_7_optimal_endpoints[r][best_hi_p][best_lo_p];
	const endpoint_err *pEg = &g_bc7_mode_7_optimal_endpoints[g][best_hi_p][best_lo_p];
	const endpoint_err *pEb = &g_bc7_mode_7_optimal_endpoints[b][best_hi_p][best_lo_p];
	const endpoint_err *pEa = &g_bc7_mode_7_optimal_endpoints[a][best_hi_p][best_lo_p];

	color_quad_i_set(&pResults->m_low_endpoint, pEr->m_lo, pEg->m_lo, pEb->m_lo, pEa->m_lo);

	color_quad_i_set(&pResults->m_high_endpoint, pEr->m_hi, pEg->m_hi, pEb->m_hi, pEa->m_hi);

	pResults->m_pbits[0] = best_lo_p;
	pResults->m_pbits[1] = best_hi_p;

	for ( uint32_t i = 0; i < num_pixels; i++)
		pSelectors[i] = BC7E_MODE_7_OPTIMAL_INDEX;

	color_quad_i p;
	
	for ( uint32_t i = 0; i < 4; i++)
	{
		uint32_t low = ((pResults->m_low_endpoint.m_c[i] << 1) | pResults->m_pbits[0]) << 2;
		low |= (low >> 6);

		uint32_t high = ((pResults->m_high_endpoint.m_c[i] << 1) | pResults->m_pbits[1]) << 2;
		high |= (high >> 6);
		
		p.m_c[i] = (low * (64 - g_bc7_weights2[BC7E_MODE_7_OPTIMAL_INDEX]) + high * g_bc7_weights2[BC7E_MODE_7_OPTIMAL_INDEX] + 32) >> 6;
	}

	uint64_t total_err = 0;
	for ( uint32_t i = 0; i < num_pixels; i++)
		total_err += compute_color_distance_rgba(&p, &pPixels[i], pParams->m_perceptual, pParams->m_weights);

	pResults->m_best_overall_err = total_err;

	return total_err;
}

#if BASISU_BC7E_HAS_SSE41 || BASISU_BC7E_HAS_NEON
static uint64_t evaluate_solution_simd(bc7e_simd_backend backend, const color_quad_i* pLow, const color_quad_i* pHigh, const uint32_t* pbits,
	const color_cell_compressor_params* pParams, color_cell_compressor_results* pResults, uint32_t num_pixels, const color_quad_i* pPixels)
{
	color_quad_i quantMinColor = *pLow;
	color_quad_i quantMaxColor = *pHigh;

	if (pParams->m_has_pbits)
	{
		uint32_t minPBit, maxPBit;
		if (pParams->m_endpoints_share_pbit)
			maxPBit = minPBit = pbits[0];
		else
		{
			minPBit = pbits[0];
			maxPBit = pbits[1];
		}

		quantMinColor.m_c[0] = (pLow->m_c[0] << 1) | minPBit;
		quantMinColor.m_c[1] = (pLow->m_c[1] << 1) | minPBit;
		quantMinColor.m_c[2] = (pLow->m_c[2] << 1) | minPBit;
		quantMinColor.m_c[3] = (pLow->m_c[3] << 1) | minPBit;

		quantMaxColor.m_c[0] = (pHigh->m_c[0] << 1) | maxPBit;
		quantMaxColor.m_c[1] = (pHigh->m_c[1] << 1) | maxPBit;
		quantMaxColor.m_c[2] = (pHigh->m_c[2] << 1) | maxPBit;
		quantMaxColor.m_c[3] = (pHigh->m_c[3] << 1) | maxPBit;
	}

	const color_quad_i actualMinColor = scale_color(&quantMinColor, pParams);
	const color_quad_i actualMaxColor = scale_color(&quantMaxColor, pParams);

	const uint32_t N = pParams->m_num_selector_weights;
	assert((N == 4) || (N == 8) || (N == 16));
	const bool has_alpha = pParams->m_has_alpha;

	alignas(32) float wcR[16] = {}, wcG[16] = {}, wcB[16] = {}, wcA[16] = {};
	alignas(16) uint8_t wcR_u8[16] = {}, wcG_u8[16] = {}, wcB_u8[16] = {}, wcA_u8[16] = {};

	const int r0 = actualMinColor.m_c[0], g0 = actualMinColor.m_c[1], b0 = actualMinColor.m_c[2], a0 = actualMinColor.m_c[3];
	const int r1 = actualMaxColor.m_c[0], g1 = actualMaxColor.m_c[1], b1 = actualMaxColor.m_c[2], a1 = actualMaxColor.m_c[3];
	const uint32_t* pW = pParams->m_pSelector_weights;

	wcR_u8[0] = (uint8_t)r0; wcG_u8[0] = (uint8_t)g0; wcB_u8[0] = (uint8_t)b0; wcA_u8[0] = (uint8_t)a0;
	wcR[0] = (float)r0; wcG[0] = (float)g0; wcB[0] = (float)b0; wcA[0] = (float)a0;
	wcR_u8[N - 1] = (uint8_t)r1; wcG_u8[N - 1] = (uint8_t)g1; wcB_u8[N - 1] = (uint8_t)b1; wcA_u8[N - 1] = (uint8_t)a1;
	wcR[N - 1] = (float)r1; wcG[N - 1] = (float)g1; wcB[N - 1] = (float)b1; wcA[N - 1] = (float)a1;

	for (uint32_t i = 1; i < N - 1; i++)
	{
		const int w1 = (int)pW[i], w0 = 64 - w1;
		const int vr = (r0 * w0 + r1 * w1 + 32) >> 6;
		const int vg = (g0 * w0 + g1 * w1 + 32) >> 6;
		const int vb = (b0 * w0 + b1 * w1 + 32) >> 6;
		wcR_u8[i] = (uint8_t)vr; wcG_u8[i] = (uint8_t)vg; wcB_u8[i] = (uint8_t)vb;
		wcR[i] = (float)vr; wcG[i] = (float)vg; wcB[i] = (float)vb;
		if (has_alpha)
		{
			const int va = (a0 * w0 + a1 * w1 + 32) >> 6;
			wcA_u8[i] = (uint8_t)va;
			wcA[i] = (float)va;
		}
	}

	const float wr = (float)(pParams->m_weights[0]);
	float wg = (float)(pParams->m_weights[1]);
	float wb = (float)(pParams->m_weights[2]);
	const float wa = (float)(pParams->m_weights[3]);
	const int32_t* pPx = &pPixels[0].m_c[0];
	float total_errf = 0.0f;

	if (!pParams->m_perceptual)
	{
		if (N == 16)
		{
#if BASISU_BC7E_HAS_AVX2
			if (backend == bc7e_simd_backend::cAVX2)
			{
				bc7e_inc_disp(g_disp_k2_avx2);
				total_errf = simd_detail::k2_eval_linear_n16_avx2(num_pixels, pPx, has_alpha, wcR_u8, wcG_u8, wcB_u8, wcA_u8, wr, wg, wb, wa, pResults->m_pSelectors_temp);
			}
			else
#endif
#if BASISU_BC7E_HAS_SSE41
			{
				bc7e_inc_disp(g_disp_k2_sse41);
				total_errf = simd_detail::k2_eval_linear_n16_sse41_impl(num_pixels, pPx, has_alpha, wcR_u8, wcG_u8, wcB_u8, wcA_u8, wr, wg, wb, wa, pResults->m_pSelectors_temp);
			}
#elif BASISU_BC7E_HAS_NEON
			{
				(void)backend;
				bc7e_inc_disp(g_disp_k2_neon);
				total_errf = simd_detail::k2_eval_linear_n16_neon_impl(num_pixels, pPx, has_alpha, wcR_u8, wcG_u8, wcB_u8, wcA_u8, wr, wg, wb, wa, pResults->m_pSelectors_temp);
			}
#endif
		}
		else if (N == 8)
		{
#if BASISU_BC7E_HAS_AVX2
			if (backend == bc7e_simd_backend::cAVX2)
			{
				bc7e_inc_disp(g_disp_k2_avx2);
				total_errf = simd_detail::k2_eval_linear_n8_avx2(num_pixels, pPx, has_alpha, wcR, wcG, wcB, wcA, wr, wg, wb, wa, pResults->m_pSelectors_temp);
			}
			else
#endif
#if BASISU_BC7E_HAS_SSE41
			{
				bc7e_inc_disp(g_disp_k2_sse41);
				total_errf = simd_detail::k2_eval_linear_n8_impl<simd_detail::sse41_traits>(num_pixels, pPx, has_alpha, wcR, wcG, wcB, wcA, wr, wg, wb, wa, pResults->m_pSelectors_temp);
			}
#elif BASISU_BC7E_HAS_NEON
			{
				(void)backend;
				bc7e_inc_disp(g_disp_k2_neon);
				total_errf = simd_detail::k2_eval_linear_n8_impl<simd_detail::neon_traits>(num_pixels, pPx, has_alpha, wcR, wcG, wcB, wcA, wr, wg, wb, wa, pResults->m_pSelectors_temp);
			}
#endif
		}
		else // N == 4 (128-bit inline even under cAVX2; no 8-wide gain)
		{
#if BASISU_BC7E_HAS_SSE41
			(void)backend;
			bc7e_inc_disp(g_disp_k2_sse41);
			total_errf = simd_detail::k2_eval_linear_n4_impl<simd_detail::sse41_traits>(num_pixels, pPx, has_alpha, wcR, wcG, wcB, wcA, wr, wg, wb, wa, pResults->m_pSelectors_temp);
#elif BASISU_BC7E_HAS_NEON
			(void)backend;
			bc7e_inc_disp(g_disp_k2_neon);
			total_errf = simd_detail::k2_eval_linear_n4_impl<simd_detail::neon_traits>(num_pixels, pPx, has_alpha, wcR, wcG, wcB, wcA, wr, wg, wb, wa, pResults->m_pSelectors_temp);
#endif
		}
	}
	else
	{
		wg *= pr_weight;
		wb *= pb_weight;

		alignas(32) float wcY[16] = {}, wcCr[16] = {}, wcCb[16] = {};
		for (uint32_t i = 0; i < N; i++)
		{
			const float r = wcR[i], g = wcG[i], b = wcB[i];
			const float y = r * .2126f + g * .7152f + b * .0722f;
			wcY[i] = y;
			wcCr[i] = r - y;
			wcCb[i] = b - y;
		}

		if (N == 16)
		{
#if BASISU_BC7E_HAS_AVX2
			if (backend == bc7e_simd_backend::cAVX2)
			{
				bc7e_inc_disp(g_disp_k2_avx2);
				total_errf = simd_detail::k2_eval_perceptual_n16_avx2(num_pixels, pPx, has_alpha, wcY, wcCr, wcCb, wcA, wr, wg, wb, wa, pResults->m_pSelectors_temp);
			}
			else
#endif
#if BASISU_BC7E_HAS_SSE41
			{
				bc7e_inc_disp(g_disp_k2_sse41);
				total_errf = simd_detail::k2_eval_perceptual_n16_impl<simd_detail::sse41_traits>(num_pixels, pPx, has_alpha, wcY, wcCr, wcCb, wcA, wr, wg, wb, wa, pResults->m_pSelectors_temp);
			}
#elif BASISU_BC7E_HAS_NEON
			{
				(void)backend;
				bc7e_inc_disp(g_disp_k2_neon);
				total_errf = simd_detail::k2_eval_perceptual_n16_impl<simd_detail::neon_traits>(num_pixels, pPx, has_alpha, wcY, wcCr, wcCb, wcA, wr, wg, wb, wa, pResults->m_pSelectors_temp);
			}
#endif
		}
		else if (N == 8)
		{
#if BASISU_BC7E_HAS_AVX2
			if (backend == bc7e_simd_backend::cAVX2)
			{
				bc7e_inc_disp(g_disp_k2_avx2);
				total_errf = simd_detail::k2_eval_perceptual_n8_avx2(num_pixels, pPx, has_alpha, wcY, wcCr, wcCb, wcA, wr, wg, wb, wa, pResults->m_pSelectors_temp);
			}
			else
#endif
#if BASISU_BC7E_HAS_SSE41
			{
				bc7e_inc_disp(g_disp_k2_sse41);
				total_errf = simd_detail::k2_eval_perceptual_n8_impl<simd_detail::sse41_traits>(num_pixels, pPx, has_alpha, wcY, wcCr, wcCb, wcA, wr, wg, wb, wa, pResults->m_pSelectors_temp);
			}
#elif BASISU_BC7E_HAS_NEON
			{
				(void)backend;
				bc7e_inc_disp(g_disp_k2_neon);
				total_errf = simd_detail::k2_eval_perceptual_n8_impl<simd_detail::neon_traits>(num_pixels, pPx, has_alpha, wcY, wcCr, wcCb, wcA, wr, wg, wb, wa, pResults->m_pSelectors_temp);
			}
#endif
		}
		else // N == 4 (128-bit inline even under cAVX2; no 8-wide gain)
		{
#if BASISU_BC7E_HAS_SSE41
			(void)backend;
			bc7e_inc_disp(g_disp_k2_sse41);
			total_errf = simd_detail::k2_eval_perceptual_n4_impl<simd_detail::sse41_traits>(num_pixels, pPx, has_alpha, wcY, wcCr, wcCb, wcA, wr, wg, wb, wa, pResults->m_pSelectors_temp);
#elif BASISU_BC7E_HAS_NEON
			(void)backend;
			bc7e_inc_disp(g_disp_k2_neon);
			total_errf = simd_detail::k2_eval_perceptual_n4_impl<simd_detail::neon_traits>(num_pixels, pPx, has_alpha, wcY, wcCr, wcCb, wcA, wr, wg, wb, wa, pResults->m_pSelectors_temp);
#endif
		}
	}

	const uint64_t total_err = (int64)total_errf;

	if (total_err < pResults->m_best_overall_err)
	{
		pResults->m_best_overall_err = total_err;
		pResults->m_low_endpoint = *pLow;
		pResults->m_high_endpoint = *pHigh;
		pResults->m_pbits[0] = pbits[0];
		pResults->m_pbits[1] = pbits[1];
		for (uint32_t i = 0; i < num_pixels; i++)
			pResults->m_pSelectors[i] = pResults->m_pSelectors_temp[i];
	}

	return total_err;
}
#endif // BASISU_BC7E_HAS_SSE41 || BASISU_BC7E_HAS_NEON

static uint64_t evaluate_solution(const  color_quad_i * pLow, const  color_quad_i * pHigh, const  uint32_t * pbits, 
	const  color_cell_compressor_params * pParams,  color_cell_compressor_results * pResults, uint32_t num_pixels, const  color_quad_i * pPixels)
{
#if BASISU_BC7E_HAS_SSE41 || BASISU_BC7E_HAS_NEON
	const bc7e_simd_backend active_backend = bc7e_get_active_simd_backend();
	if (active_backend != bc7e_simd_backend::cScalar)
		return evaluate_solution_simd(active_backend, pLow, pHigh, pbits, pParams, pResults, num_pixels, pPixels);
#endif
	bc7e_inc_disp(g_disp_k2_scalar);

	color_quad_i quantMinColor = *pLow;
	color_quad_i quantMaxColor = *pHigh;

	if (pParams->m_has_pbits)
	{
		uint32_t minPBit, maxPBit;

		if (pParams->m_endpoints_share_pbit)
			maxPBit = minPBit = pbits[0];
		else
		{
			minPBit = pbits[0];
			maxPBit = pbits[1];
		}

		quantMinColor.m_c[0] = (pLow->m_c[0] << 1) | minPBit;
		quantMinColor.m_c[1] = (pLow->m_c[1] << 1) | minPBit;
		quantMinColor.m_c[2] = (pLow->m_c[2] << 1) | minPBit;
		quantMinColor.m_c[3] = (pLow->m_c[3] << 1) | minPBit;

		quantMaxColor.m_c[0] = (pHigh->m_c[0] << 1) | maxPBit;
		quantMaxColor.m_c[1] = (pHigh->m_c[1] << 1) | maxPBit;
		quantMaxColor.m_c[2] = (pHigh->m_c[2] << 1) | maxPBit;
		quantMaxColor.m_c[3] = (pHigh->m_c[3] << 1) | maxPBit;
	}

	color_quad_i actualMinColor = scale_color(&quantMinColor, pParams);
	color_quad_i actualMaxColor = scale_color(&quantMaxColor, pParams);

	const  uint32_t N = pParams->m_num_selector_weights;
	const  uint32_t nc = pParams->m_has_alpha ? 4 : 3;		

	float total_errf = 0;

	float wr = (float)(pParams->m_weights[0]);
	float wg = (float)(pParams->m_weights[1]);
	float wb = (float)(pParams->m_weights[2]);
	float wa = (float)(pParams->m_weights[3]);

	color_quad_f weightedColors[16];
	weightedColors[0].m_c[0] = (float)(actualMinColor.m_c[0]);
	weightedColors[0].m_c[1] = (float)(actualMinColor.m_c[1]);
	weightedColors[0].m_c[2] = (float)(actualMinColor.m_c[2]);
	weightedColors[0].m_c[3] = (float)(actualMinColor.m_c[3]);

	weightedColors[N - 1].m_c[0] = (float)(actualMaxColor.m_c[0]);
	weightedColors[N - 1].m_c[1] = (float)(actualMaxColor.m_c[1]);
	weightedColors[N - 1].m_c[2] = (float)(actualMaxColor.m_c[2]);
	weightedColors[N - 1].m_c[3] = (float)(actualMaxColor.m_c[3]);
		
	for ( uint32_t i = 1; i < (N - 1); i++)
		for ( uint32_t j = 0; j < nc; j++)
			weightedColors[i].m_c[j] = floorf((weightedColors[0].m_c[j] * (64.0f - pParams->m_pSelector_weights[i]) + weightedColors[N - 1].m_c[j] * pParams->m_pSelector_weights[i] + 32) * (1.0f / 64.0f));

	if (!pParams->m_perceptual)
	{
		if (!pParams->m_has_alpha)
		{
			if (N == 16)
			{
				float lr = (float)(actualMinColor.m_c[0]);
				float lg = (float)(actualMinColor.m_c[1]);
				float lb = (float)(actualMinColor.m_c[2]);

				float dr = actualMaxColor.m_c[0] - lr;
				float dg = actualMaxColor.m_c[1] - lg;
				float db = actualMaxColor.m_c[2] - lb;
			
				const float f = N / (dr * dr + dg * dg + db * db + BC7E_DENOM_BIAS);

				lr *= -dr;
				lg *= -dg;
				lb *= -db;

				cfor ( uint32_t i = 0; i < num_pixels; i++)
				{
					const  color_quad_i * pC = &pPixels[i];
					float r = (float)(pC->m_c[0]);
					float g = (float)(pC->m_c[1]);
					float b = (float)(pC->m_c[2]);

					float best_sel = floorf(((r * dr + lr) + (g * dg + lg) + (b * db + lb)) * f + .5f);
					best_sel = clamp(best_sel, (float)1, (float)(N - 1));

					float best_sel0 = best_sel - 1;

					float dr0 = weightedColors[(int)best_sel0].m_c[0] - r;

					float dg0 = weightedColors[(int)best_sel0].m_c[1] - g;

					float db0 = weightedColors[(int)best_sel0].m_c[2] - b;

					float err0 = wr * dr0 * dr0 + wg * dg0 * dg0 + wb * db0 * db0;

					float dr1 = weightedColors[(int)best_sel].m_c[0] - r;

					float dg1 = weightedColors[(int)best_sel].m_c[1] - g;

					float db1 = weightedColors[(int)best_sel].m_c[2] - b;

					float err1 = wr * dr1 * dr1 + wg * dg1 * dg1 + wb * db1 * db1;

					float min_err = min(err0, err1);
					total_errf += min_err;
					pResults->m_pSelectors_temp[i] = (int)select(min_err == err0, best_sel0, best_sel);
				}
			}
			else if (N == 8)
			{
				cfor ( uint32_t i = 0; i < num_pixels; i++)
				{
					float pr = (float)pPixels[i].m_c[0];
					float pg = (float)pPixels[i].m_c[1];
					float pb = (float)pPixels[i].m_c[2];
				
					float best_err;
					int best_sel;

					{
						float dr0 = weightedColors[0].m_c[0] - pr;
						float dg0 = weightedColors[0].m_c[1] - pg;
						float db0 = weightedColors[0].m_c[2] - pb;
						float err0 = wr * dr0 * dr0 + wg * dg0 * dg0 + wb * db0 * db0;

						float dr1 = weightedColors[1].m_c[0] - pr;
						float dg1 = weightedColors[1].m_c[1] - pg;
						float db1 = weightedColors[1].m_c[2] - pb;
						float err1 = wr * dr1 * dr1 + wg * dg1 * dg1 + wb * db1 * db1;

						float dr2 = weightedColors[2].m_c[0] - pr;
						float dg2 = weightedColors[2].m_c[1] - pg;
						float db2 = weightedColors[2].m_c[2] - pb;
						float err2 = wr * dr2 * dr2 + wg * dg2 * dg2 + wb * db2 * db2;

						float dr3 = weightedColors[3].m_c[0] - pr;
						float dg3 = weightedColors[3].m_c[1] - pg;
						float db3 = weightedColors[3].m_c[2] - pb;
						float err3 = wr * dr3 * dr3 + wg * dg3 * dg3 + wb * db3 * db3;

						best_err = min(min(min(err0, err1), err2), err3);
									
						best_sel = select(best_err == err1, 1, 0);
						best_sel = select(best_err == err2, 2, best_sel);
						best_sel = select(best_err == err3, 3, best_sel);
					}

					{
						float dr0 = weightedColors[4].m_c[0] - pr;
						float dg0 = weightedColors[4].m_c[1] - pg;
						float db0 = weightedColors[4].m_c[2] - pb;
						float err0 = wr * dr0 * dr0 + wg * dg0 * dg0 + wb * db0 * db0;

						float dr1 = weightedColors[5].m_c[0] - pr;
						float dg1 = weightedColors[5].m_c[1] - pg;
						float db1 = weightedColors[5].m_c[2] - pb;
						float err1 = wr * dr1 * dr1 + wg * dg1 * dg1 + wb * db1 * db1;

						float dr2 = weightedColors[6].m_c[0] - pr;
						float dg2 = weightedColors[6].m_c[1] - pg;
						float db2 = weightedColors[6].m_c[2] - pb;
						float err2 = wr * dr2 * dr2 + wg * dg2 * dg2 + wb * db2 * db2;

						float dr3 = weightedColors[7].m_c[0] - pr;
						float dg3 = weightedColors[7].m_c[1] - pg;
						float db3 = weightedColors[7].m_c[2] - pb;
						float err3 = wr * dr3 * dr3 + wg * dg3 * dg3 + wb * db3 * db3;

						best_err = min(best_err, min(min(min(err0, err1), err2), err3));

						best_sel = select(best_err == err0, 4, best_sel);
						best_sel = select(best_err == err1, 5, best_sel);
						best_sel = select(best_err == err2, 6, best_sel);
						best_sel = select(best_err == err3, 7, best_sel);
					}
				
					total_errf += best_err;

					pResults->m_pSelectors_temp[i] = best_sel;
				}
			}
			else // if (N == 4)
			{
				cfor ( uint32_t i = 0; i < num_pixels; i++)
				{
					float pr = (float)pPixels[i].m_c[0];
					float pg = (float)pPixels[i].m_c[1];
					float pb = (float)pPixels[i].m_c[2];
				
					float dr0 = weightedColors[0].m_c[0] - pr;
					float dg0 = weightedColors[0].m_c[1] - pg;
					float db0 = weightedColors[0].m_c[2] - pb;
					float err0 = wr * dr0 * dr0 + wg * dg0 * dg0 + wb * db0 * db0;

					float dr1 = weightedColors[1].m_c[0] - pr;
					float dg1 = weightedColors[1].m_c[1] - pg;
					float db1 = weightedColors[1].m_c[2] - pb;
					float err1 = wr * dr1 * dr1 + wg * dg1 * dg1 + wb * db1 * db1;

					float dr2 = weightedColors[2].m_c[0] - pr;
					float dg2 = weightedColors[2].m_c[1] - pg;
					float db2 = weightedColors[2].m_c[2] - pb;
					float err2 = wr * dr2 * dr2 + wg * dg2 * dg2 + wb * db2 * db2;

					float dr3 = weightedColors[3].m_c[0] - pr;
					float dg3 = weightedColors[3].m_c[1] - pg;
					float db3 = weightedColors[3].m_c[2] - pb;
					float err3 = wr * dr3 * dr3 + wg * dg3 * dg3 + wb * db3 * db3;

					float best_err = min(min(min(err0, err1), err2), err3);

					int best_sel = select(best_err == err1, 1, 0);
					best_sel = select(best_err == err2, 2, best_sel);
					best_sel = select(best_err == err3, 3, best_sel);
								
					total_errf += best_err;

					pResults->m_pSelectors_temp[i] = best_sel;
				}
			}
		}
		else
		{
			// alpha
			if (N == 16)
			{
				float lr = (float)(actualMinColor.m_c[0]);
				float lg = (float)(actualMinColor.m_c[1]);
				float lb = (float)(actualMinColor.m_c[2]);
				float la = (float)(actualMinColor.m_c[3]);

				float dr = actualMaxColor.m_c[0] - lr;
				float dg = actualMaxColor.m_c[1] - lg;
				float db = actualMaxColor.m_c[2] - lb;
				float da = actualMaxColor.m_c[3] - la;
			
				const float f = N / (dr * dr + dg * dg + db * db + da * da + BC7E_DENOM_BIAS);

				lr *= -dr;
				lg *= -dg;
				lb *= -db;
				la *= -da;

				cfor ( uint32_t i = 0; i < num_pixels; i++)
				{
					const  color_quad_i * pC = &pPixels[i];
					float r = (float)(pC->m_c[0]);
					float g = (float)(pC->m_c[1]);
					float b = (float)(pC->m_c[2]);
					float a = (float)(pC->m_c[3]);

					float best_sel = floorf(((r * dr + lr) + (g * dg + lg) + (b * db + lb) + (a * da + la)) * f + .5f);
					best_sel = clamp(best_sel, (float)1, (float)(N - 1));

					float best_sel0 = best_sel - 1;

					float dr0 = weightedColors[(int)best_sel0].m_c[0] - r;
					float dg0 = weightedColors[(int)best_sel0].m_c[1] - g;
					float db0 = weightedColors[(int)best_sel0].m_c[2] - b;
					float da0 = weightedColors[(int)best_sel0].m_c[3] - a;
					float err0 = (wr * dr0 * dr0) + (wg * dg0 * dg0) + (wb * db0 * db0) + (wa * da0 * da0);

					float dr1 = weightedColors[(int)best_sel].m_c[0] - r;
					float dg1 = weightedColors[(int)best_sel].m_c[1] - g;
					float db1 = weightedColors[(int)best_sel].m_c[2] - b;
					float da1 = weightedColors[(int)best_sel].m_c[3] - a;

					float err1 = (wr * dr1 * dr1) + (wg * dg1 * dg1) + (wb * db1 * db1) + (wa * da1 * da1);

					float min_err = min(err0, err1);
					total_errf += min_err;
					pResults->m_pSelectors_temp[i] = (int)select(min_err == err0, best_sel0, best_sel);
				}
			}
			else if (N == 8)
			{
				cfor ( uint32_t i = 0; i < num_pixels; i++)
				{
					float pr = (float)pPixels[i].m_c[0];
					float pg = (float)pPixels[i].m_c[1];
					float pb = (float)pPixels[i].m_c[2];
					float pa = (float)pPixels[i].m_c[3];
				
					float best_err;
					int best_sel;

					{
						float dr0 = weightedColors[0].m_c[0] - pr;
						float dg0 = weightedColors[0].m_c[1] - pg;
						float db0 = weightedColors[0].m_c[2] - pb;
						float da0 = weightedColors[0].m_c[3] - pa;
						float err0 = wr * dr0 * dr0 + wg * dg0 * dg0 + wb * db0 * db0 + wa * da0 * da0;

						float dr1 = weightedColors[1].m_c[0] - pr;
						float dg1 = weightedColors[1].m_c[1] - pg;
						float db1 = weightedColors[1].m_c[2] - pb;
						float da1 = weightedColors[1].m_c[3] - pa;
						float err1 = wr * dr1 * dr1 + wg * dg1 * dg1 + wb * db1 * db1 + wa * da1 * da1;

						float dr2 = weightedColors[2].m_c[0] - pr;
						float dg2 = weightedColors[2].m_c[1] - pg;
						float db2 = weightedColors[2].m_c[2] - pb;
						float da2 = weightedColors[2].m_c[3] - pa;
						float err2 = wr * dr2 * dr2 + wg * dg2 * dg2 + wb * db2 * db2 + wa * da2 * da2;

						float dr3 = weightedColors[3].m_c[0] - pr;
						float dg3 = weightedColors[3].m_c[1] - pg;
						float db3 = weightedColors[3].m_c[2] - pb;
						float da3 = weightedColors[3].m_c[3] - pa;
						float err3 = wr * dr3 * dr3 + wg * dg3 * dg3 + wb * db3 * db3 + wa * da3 * da3;

						best_err = min(min(min(err0, err1), err2), err3);
									
						best_sel = select(best_err == err1, 1, 0);
						best_sel = select(best_err == err2, 2, best_sel);
						best_sel = select(best_err == err3, 3, best_sel);
					}

					{
						float dr0 = weightedColors[4].m_c[0] - pr;
						float dg0 = weightedColors[4].m_c[1] - pg;
						float db0 = weightedColors[4].m_c[2] - pb;
						float da0 = weightedColors[4].m_c[3] - pa;
						float err0 = wr * dr0 * dr0 + wg * dg0 * dg0 + wb * db0 * db0 + wa * da0 * da0;

						float dr1 = weightedColors[5].m_c[0] - pr;
						float dg1 = weightedColors[5].m_c[1] - pg;
						float db1 = weightedColors[5].m_c[2] - pb;
						float da1 = weightedColors[5].m_c[3] - pa;
						float err1 = wr * dr1 * dr1 + wg * dg1 * dg1 + wb * db1 * db1 + wa * da1 * da1;

						float dr2 = weightedColors[6].m_c[0] - pr;
						float dg2 = weightedColors[6].m_c[1] - pg;
						float db2 = weightedColors[6].m_c[2] - pb;
						float da2 = weightedColors[6].m_c[3] - pa;
						float err2 = wr * dr2 * dr2 + wg * dg2 * dg2 + wb * db2 * db2 + wa * da2 * da2;

						float dr3 = weightedColors[7].m_c[0] - pr;
						float dg3 = weightedColors[7].m_c[1] - pg;
						float db3 = weightedColors[7].m_c[2] - pb;
						float da3 = weightedColors[7].m_c[3] - pa;
						float err3 = wr * dr3 * dr3 + wg * dg3 * dg3 + wb * db3 * db3 + wa * da3 * da3;

						best_err = min(best_err, min(min(min(err0, err1), err2), err3));

						best_sel = select(best_err == err0, 4, best_sel);
						best_sel = select(best_err == err1, 5, best_sel);
						best_sel = select(best_err == err2, 6, best_sel);
						best_sel = select(best_err == err3, 7, best_sel);
					}
				
					total_errf += best_err;

					pResults->m_pSelectors_temp[i] = best_sel;
				}
			}
			else // if (N == 4)
			{
				cfor ( uint32_t i = 0; i < num_pixels; i++)
				{
					float pr = (float)pPixels[i].m_c[0];
					float pg = (float)pPixels[i].m_c[1];
					float pb = (float)pPixels[i].m_c[2];
					float pa = (float)pPixels[i].m_c[3];
				
					float dr0 = weightedColors[0].m_c[0] - pr;
					float dg0 = weightedColors[0].m_c[1] - pg;
					float db0 = weightedColors[0].m_c[2] - pb;
					float da0 = weightedColors[0].m_c[3] - pa;
					float err0 = wr * dr0 * dr0 + wg * dg0 * dg0 + wb * db0 * db0 + wa * da0 * da0;

					float dr1 = weightedColors[1].m_c[0] - pr;
					float dg1 = weightedColors[1].m_c[1] - pg;
					float db1 = weightedColors[1].m_c[2] - pb;
					float da1 = weightedColors[1].m_c[3] - pa;
					float err1 = wr * dr1 * dr1 + wg * dg1 * dg1 + wb * db1 * db1 + wa * da1 * da1;

					float dr2 = weightedColors[2].m_c[0] - pr;
					float dg2 = weightedColors[2].m_c[1] - pg;
					float db2 = weightedColors[2].m_c[2] - pb;
					float da2 = weightedColors[2].m_c[3] - pa;
					float err2 = wr * dr2 * dr2 + wg * dg2 * dg2 + wb * db2 * db2 + wa * da2 * da2;

					float dr3 = weightedColors[3].m_c[0] - pr;
					float dg3 = weightedColors[3].m_c[1] - pg;
					float db3 = weightedColors[3].m_c[2] - pb;
					float da3 = weightedColors[3].m_c[3] - pa;
					float err3 = wr * dr3 * dr3 + wg * dg3 * dg3 + wb * db3 * db3 + wa * da3 * da3;

					float best_err = min(min(min(err0, err1), err2), err3);

					int best_sel = select(best_err == err1, 1, 0);
					best_sel = select(best_err == err2, 2, best_sel);
					best_sel = select(best_err == err3, 3, best_sel);
								
					total_errf += best_err;

					pResults->m_pSelectors_temp[i] = best_sel;
				}
			}
		}
	}
	else
	{
		wg *= pr_weight;
		wb *= pb_weight;

		float weightedColorsY[16], weightedColorsCr[16], weightedColorsCb[16];
		
		for ( uint32_t i = 0; i < N; i++)
		{
			float r = weightedColors[i].m_c[0];
			float g = weightedColors[i].m_c[1];
			float b = weightedColors[i].m_c[2];

			float y = r * .2126f + g * .7152f + b * .0722f;
									
			weightedColorsY[i] = y;
			weightedColorsCr[i] = r - y;
			weightedColorsCb[i] = b - y;
		}

		if (pParams->m_has_alpha)
		{
			for ( uint32_t i = 0; i < num_pixels; i++)
			{
				float r = (float)(pPixels[i].m_c[0]);
				float g = (float)(pPixels[i].m_c[1]);
				float b = (float)(pPixels[i].m_c[2]);
				float a = (float)(pPixels[i].m_c[3]);

				float y = r * .2126f + g * .7152f + b * .0722f;
				float cr = r - y;
				float cb = b - y;

				float best_err = 1e+10f;
				int32_t best_sel = 0;
								
				for ( uint32_t j = 0; j < N; j++)
				{
					float dl = y - weightedColorsY[j];
					float dcr = cr - weightedColorsCr[j];
					float dcb = cb - weightedColorsCb[j];
					float da = a - weightedColors[j].m_c[3];

					float err = (wr * dl * dl) + (wg * dcr * dcr) + (wb * dcb * dcb) + (wa * da * da);
					if (err < best_err)
					{
						best_err = err;
						best_sel = j;
					}
				}
				
				total_errf += best_err;

				pResults->m_pSelectors_temp[i] = best_sel;
			}
		}
		else
		{
			for ( uint32_t i = 0; i < num_pixels; i++)
			{
				float r = (float)(pPixels[i].m_c[0]);
				float g = (float)(pPixels[i].m_c[1]);
				float b = (float)(pPixels[i].m_c[2]);

				float y = r * .2126f + g * .7152f + b * .0722f;
				float cr = r - y;
				float cb = b - y;

				float best_err = 1e+10f;
				int32_t best_sel = 0;
								
				for ( uint32_t j = 0; j < N; j++)
				{
					float dl = y - weightedColorsY[j];
					float dcr = cr - weightedColorsCr[j];
					float dcb = cb - weightedColorsCb[j];

					float err = (wr * dl * dl) + (wg * dcr * dcr) + (wb * dcb * dcb);
					if (err < best_err)
					{
						best_err = err;
						best_sel = j;
					}
				}
				
				total_errf += best_err;

				pResults->m_pSelectors_temp[i] = best_sel;
			}
		}
	}

	uint64_t total_err = (int64)total_errf;

	if (total_err < pResults->m_best_overall_err)
	{
		pResults->m_best_overall_err = total_err;

		pResults->m_low_endpoint = *pLow;
		pResults->m_high_endpoint = *pHigh;

		pResults->m_pbits[0] = pbits[0];
		pResults->m_pbits[1] = pbits[1];

		for ( uint32_t i = 0; i < num_pixels; i++)
			pResults->m_pSelectors[i] = pResults->m_pSelectors_temp[i];
	}
				
	return total_err;
}

static void fixDegenerateEndpoints( uint32_t mode,  color_quad_i * pTrialMinColor,  color_quad_i * pTrialMaxColor, const  vec4F * pXl, const  vec4F * pXh,  uint32_t iscale)
{
	if ((mode == 1) || (mode == 4)) // also mode 2
	{
		// fix degenerate case where the input collapses to a single colorspace voxel, and we loose all freedom (test with grayscale ramps)
		for ( uint32_t i = 0; i < 3; i++)
		{
			if (pTrialMinColor->m_c[i] == pTrialMaxColor->m_c[i])
			{
				if (abs(pXl->m_c[i] - pXh->m_c[i]) > 0.0f)
				{
					if (pTrialMinColor->m_c[i] > (int)(iscale >> 1))
					{
						if (pTrialMinColor->m_c[i] > 0)
							pTrialMinColor->m_c[i]--;
						else
							if (pTrialMaxColor->m_c[i] < (int)iscale)
								pTrialMaxColor->m_c[i]++;
					}
					else
					{
						if (pTrialMaxColor->m_c[i] < (int)iscale)
							pTrialMaxColor->m_c[i]++;
						else if (pTrialMinColor->m_c[i] > 0)
							pTrialMinColor->m_c[i]--;
					}

					if (mode == 4)
					{
						if (pTrialMinColor->m_c[i] > (int)(iscale >> 1))
						{
							if (pTrialMaxColor->m_c[i] < (int)iscale)
								pTrialMaxColor->m_c[i]++;
							else if (pTrialMinColor->m_c[i] > 0)
								pTrialMinColor->m_c[i]--;
						}
						else
						{
							if (pTrialMinColor->m_c[i] > 0)
								pTrialMinColor->m_c[i]--;
							else if (pTrialMaxColor->m_c[i] < (int)iscale)
								pTrialMaxColor->m_c[i]++;
						}
					}
				}
			}
		}
	}
}

// Exact opaque alpha (m_force_pbits_1, opaque mode 6 only): with both p-bits forced to 1 every 8-bit endpoint value is odd, so
// rounding to the nearest odd value can collapse a near-flat channel (e.g. source 254/255: both endpoints round to 255) and
// lose the block's small variation. This evaluates one extra candidate with each RGB channel's endpoints rounded OUTWARD to
// odd values (the low end down, the high end up, so the endpoints bracket [xl, xh]); evaluate_solution() keeps it only if its
// error is lower. A stays 127 (decodes (127 << 1) | 1 = 255). Never called with the flag off.
static inline int mode6_odd7_round_down(float v) { return clampi((int)floorf((v - 1.0f) * .5f + 1e-3f), 0, 127); } // largest odd 8-bit value <= v (7-bit code)
static inline int mode6_odd7_round_up(float v) { return clampi((int)ceilf((v - 1.0f) * .5f - 1e-3f), 0, 127); } // smallest odd 8-bit value >= v (7-bit code)

static void evaluate_mode6_pbits1_outward(const vec4F* pXl, const vec4F* pXh, const color_cell_compressor_params* pParams, color_cell_compressor_results* pResults,
	uint32_t num_pixels, const color_quad_i* pPixels)
{
	assert(pParams->m_has_pbits && !pParams->m_endpoints_share_pbit && (pParams->m_comp_bits == 7) && !pParams->m_has_alpha);

	color_quad_i lo, hi;
	bool differs = false;
	for (uint32_t c = 0; c < 3; c++)
	{
		const float vl = pXl->m_c[c] * 255.0f, vh = pXh->m_c[c] * 255.0f;

		// nearest odd value, as find_optimal_solution() rounds for p-bit 1
		const int nl = clampi((int)((vl - 1.0f) / 2.0f + .5f), 0, 127);
		const int nh = clampi((int)((vh - 1.0f) / 2.0f + .5f), 0, 127);

		int ol = nl, oh = nh;
		if (vl < vh)
		{
			ol = mode6_odd7_round_down(vl);
			oh = mode6_odd7_round_up(vh);
		}
		else if (vl > vh)
		{
			ol = mode6_odd7_round_up(vl);
			oh = mode6_odd7_round_down(vh);
		}

		lo.m_c[c] = ol;
		hi.m_c[c] = oh;
		if ((ol != nl) || (oh != nh))
			differs = true;
	}
	lo.m_c[3] = 127;
	hi.m_c[3] = 127;

	if (differs)
	{
		const uint32_t pbits[2] = { 1, 1 };
		evaluate_solution(&lo, &hi, pbits, pParams, pResults, num_pixels, pPixels);
	}
}

static uint64_t find_optimal_solution( uint32_t mode,  vec4F * pXl,  vec4F * pXh, const  color_cell_compressor_params * pParams,  color_cell_compressor_results * pResults,
	 bool pbit_search, uint32_t num_pixels, const  color_quad_i * pPixels)
{
	vec4F xl = *pXl;
	vec4F xh = *pXh;

	vec4F_saturate_in_place(&xl);
	vec4F_saturate_in_place(&xh);
		
	if (pParams->m_has_pbits)
	{
		if (pbit_search)
		{
			// compensated rounding+pbit search
			const  int iscalep = (1 << (pParams->m_comp_bits + 1)) - 1;
			const  float scalep = (float)iscalep;

			const  int32_t totalComps = pParams->m_has_alpha ? 4 : 3;
			NOTE_UNUSED(totalComps);

			if (!pParams->m_endpoints_share_pbit)
			{
				color_quad_i lo[2], hi[2];
								
				for ( int p = 0; p < 2; p++)
				{
					color_quad_i xMinColor, xMaxColor;

					// Notes: The pbit controls which quantization intervals are selected.
					// total_levels=2^(comp_bits+1), where comp_bits=4 for mode 0, etc.
					// pbit 0: v=(b*2)/(total_levels-1), pbit 1: v=(b*2+1)/(total_levels-1) where b is the component bin from [0,total_levels/2-1] and v is the [0,1] component value
					// rearranging you get for pbit 0: b=floor(v*(total_levels-1)/2+.5)
					// rearranging you get for pbit 1: b=floor((v*(total_levels-1)-1)/2+.5)
					for ( uint32_t c = 0; c < 4; c++)
					{
						xMinColor.m_c[c] = (int)((xl.m_c[c] * scalep - p) / 2.0f + .5f) * 2 + p;
						xMinColor.m_c[c] = clamp(xMinColor.m_c[c], p, iscalep - 1 + p);

						xMaxColor.m_c[c] = (int)((xh.m_c[c] * scalep - p) / 2.0f + .5f) * 2 + p;
						xMaxColor.m_c[c] = clamp(xMaxColor.m_c[c], p, iscalep - 1 + p);
					}
																				
					lo[p] = xMinColor;
					hi[p] = xMaxColor;

					for ( int c = 0; c < 4; c++)
					{
						lo[p].m_c[c] >>= 1;
						hi[p].m_c[c] >>= 1;
					}
				}

				fixDegenerateEndpoints(mode, &lo[0], &hi[0], &xl, &xh, iscalep >> 1);
				fixDegenerateEndpoints(mode, &lo[1], &hi[1], &xl, &xh, iscalep >> 1);

				uint32_t pbits[2];
				
				// Exact opaque alpha: only p-bits (1, 1) are tried.
				if (!pParams->m_force_pbits_1)
				{
					pbits[0] = 0; pbits[1] = 0;
					evaluate_solution(&lo[0], &hi[0], pbits, pParams, pResults, num_pixels, pPixels);

					pbits[0] = 0; pbits[1] = 1;
					evaluate_solution(&lo[0], &hi[1], pbits, pParams, pResults, num_pixels, pPixels);

					pbits[0] = 1; pbits[1] = 0;
					evaluate_solution(&lo[1], &hi[0], pbits, pParams, pResults, num_pixels, pPixels);
				}

				pbits[0] = 1; pbits[1] = 1;
				evaluate_solution(&lo[1], &hi[1], pbits, pParams, pResults, num_pixels, pPixels);
			}
			else
			{
				// Endpoints share pbits
				color_quad_i lo[2], hi[2];

				for ( int p = 0; p < 2; p++)
				{
					color_quad_i xMinColor, xMaxColor;
								
					for ( uint32_t c = 0; c < 4; c++)
					{
						xMinColor.m_c[c] = (int)((xl.m_c[c] * scalep - p) / 2.0f + .5f) * 2 + p;
						xMinColor.m_c[c] = clamp(xMinColor.m_c[c], p, iscalep - 1 + p);

						xMaxColor.m_c[c] = (int)((xh.m_c[c] * scalep - p) / 2.0f + .5f) * 2 + p;
						xMaxColor.m_c[c] = clamp(xMaxColor.m_c[c], p, iscalep - 1 + p);
					}
										
					lo[p] = xMinColor;
					hi[p] = xMaxColor;

					for ( int c = 0; c < 4; c++)
					{
						lo[p].m_c[c] >>= 1;
						hi[p].m_c[c] >>= 1;
					}
				}

				fixDegenerateEndpoints(mode, &lo[0], &hi[0], &xl, &xh, iscalep >> 1);
				fixDegenerateEndpoints(mode, &lo[1], &hi[1], &xl, &xh, iscalep >> 1);
				
				uint32_t pbits[2];
				
				pbits[0] = 0; pbits[1] = 0;
				evaluate_solution(&lo[0], &hi[0], pbits, pParams, pResults, num_pixels, pPixels);

				pbits[0] = 1; pbits[1] = 1;
				evaluate_solution(&lo[1], &hi[1], pbits, pParams, pResults, num_pixels, pPixels);
			}
		}
		else
		{
			// compensated rounding
			const  int iscalep = (1 << (pParams->m_comp_bits + 1)) - 1;
			const  float scalep = (float)iscalep;

			const  int32_t totalComps = pParams->m_has_alpha ? 4 : 3;

			uint32_t best_pbits[2];
			color_quad_i bestMinColor, bestMaxColor;
						
			if (!pParams->m_endpoints_share_pbit)
			{
				float best_err0 = 1e+9;
				float best_err1 = 1e+9;
								
				// Exact opaque alpha: only p-bit 1 for both endpoints.
				for ( int p = pParams->m_force_pbits_1 ? 1 : 0; p < 2; p++)
				{
					color_quad_i xMinColor, xMaxColor;

					// Notes: The pbit controls which quantization intervals are selected.
					// total_levels=2^(comp_bits+1), where comp_bits=4 for mode 0, etc.
					// pbit 0: v=(b*2)/(total_levels-1), pbit 1: v=(b*2+1)/(total_levels-1) where b is the component bin from [0,total_levels/2-1] and v is the [0,1] component value
					// rearranging you get for pbit 0: b=floor(v*(total_levels-1)/2+.5)
					// rearranging you get for pbit 1: b=floor((v*(total_levels-1)-1)/2+.5)
					for ( uint32_t c = 0; c < 4; c++)
					{
						xMinColor.m_c[c] = (int)((xl.m_c[c] * scalep - p) / 2.0f + .5f) * 2 + p;
						xMinColor.m_c[c] = clamp(xMinColor.m_c[c], p, iscalep - 1 + p);

						xMaxColor.m_c[c] = (int)((xh.m_c[c] * scalep - p) / 2.0f + .5f) * 2 + p;
						xMaxColor.m_c[c] = clamp(xMaxColor.m_c[c], p, iscalep - 1 + p);
					}
																				
					color_quad_i scaledLow = scale_color(&xMinColor, pParams);
					color_quad_i scaledHigh = scale_color(&xMaxColor, pParams);

					float err0 = 0;
					float err1 = 0;
					for ( int i = 0; i < totalComps; i++)
					{
						err0 += square(scaledLow.m_c[i] - xl.m_c[i]*255.0f);
						err1 += square(scaledHigh.m_c[i] - xh.m_c[i]*255.0f);
					}

					if (err0 < best_err0)
					{
						best_err0 = err0;
						best_pbits[0] = p;
						
						bestMinColor.m_c[0] = xMinColor.m_c[0] >> 1;
						bestMinColor.m_c[1] = xMinColor.m_c[1] >> 1;
						bestMinColor.m_c[2] = xMinColor.m_c[2] >> 1;
						bestMinColor.m_c[3] = xMinColor.m_c[3] >> 1;
					}

					if (err1 < best_err1)
					{
						best_err1 = err1;
						best_pbits[1] = p;

						bestMaxColor.m_c[0] = xMaxColor.m_c[0] >> 1;
						bestMaxColor.m_c[1] = xMaxColor.m_c[1] >> 1;
						bestMaxColor.m_c[2] = xMaxColor.m_c[2] >> 1;
						bestMaxColor.m_c[3] = xMaxColor.m_c[3] >> 1;
					}
				}
			}
			else
			{
				// Endpoints share pbits
				float best_err = 1e+9;

				for ( int p = 0; p < 2; p++)
				{
					color_quad_i xMinColor, xMaxColor;
								
					for ( uint32_t c = 0; c < 4; c++)
					{
						xMinColor.m_c[c] = (int)((xl.m_c[c] * scalep - p) / 2.0f + .5f) * 2 + p;
						xMinColor.m_c[c] = clamp(xMinColor.m_c[c], p, iscalep - 1 + p);

						xMaxColor.m_c[c] = (int)((xh.m_c[c] * scalep - p) / 2.0f + .5f) * 2 + p;
						xMaxColor.m_c[c] = clamp(xMaxColor.m_c[c], p, iscalep - 1 + p);
					}
										
					color_quad_i scaledLow = scale_color(&xMinColor, pParams);
					color_quad_i scaledHigh = scale_color(&xMaxColor, pParams);

					float err = 0;
					for ( int i = 0; i < totalComps; i++)
						err += square((scaledLow.m_c[i]/255.0f) - xl.m_c[i]) + square((scaledHigh.m_c[i]/255.0f) - xh.m_c[i]);

					if (err < best_err)
					{
						best_err = err;
						best_pbits[0] = p;
						best_pbits[1] = p;
						
						bestMinColor.m_c[0] = xMinColor.m_c[0] >> 1;
						bestMinColor.m_c[1] = xMinColor.m_c[1] >> 1;
						bestMinColor.m_c[2] = xMinColor.m_c[2] >> 1;
						bestMinColor.m_c[3] = xMinColor.m_c[3] >> 1;

						bestMaxColor.m_c[0] = xMaxColor.m_c[0] >> 1;
						bestMaxColor.m_c[1] = xMaxColor.m_c[1] >> 1;
						bestMaxColor.m_c[2] = xMaxColor.m_c[2] >> 1;
						bestMaxColor.m_c[3] = xMaxColor.m_c[3] >> 1;
					}
				}
			}

			fixDegenerateEndpoints(mode, &bestMinColor, &bestMaxColor, &xl, &xh, iscalep >> 1);

			if ((pResults->m_best_overall_err == UINT64_MAX) || color_quad_i_notequals(&bestMinColor, &pResults->m_low_endpoint) || color_quad_i_notequals(&bestMaxColor, &pResults->m_high_endpoint) || (best_pbits[0] != pResults->m_pbits[0]) || (best_pbits[1] != pResults->m_pbits[1]))
			{
				evaluate_solution(&bestMinColor, &bestMaxColor, best_pbits, pParams, pResults, num_pixels, pPixels);
			}
		}
	}
	else
	{
		const  int iscale = (1 << pParams->m_comp_bits) - 1;
		const  float scale = (float)iscale;

		color_quad_i trialMinColor, trialMaxColor;
		color_quad_i_set_clamped(&trialMinColor, (int)(xl.m_c[0] * scale + .5f), (int)(xl.m_c[1] * scale + .5f), (int)(xl.m_c[2] * scale + .5f), (int)(xl.m_c[3] * scale + .5f));
		color_quad_i_set_clamped(&trialMaxColor, (int)(xh.m_c[0] * scale + .5f), (int)(xh.m_c[1] * scale + .5f), (int)(xh.m_c[2] * scale + .5f), (int)(xh.m_c[3] * scale + .5f));

		fixDegenerateEndpoints(mode, &trialMinColor, &trialMaxColor, &xl, &xh, iscale);

		if ((pResults->m_best_overall_err == UINT64_MAX) || color_quad_i_notequals(&trialMinColor, &pResults->m_low_endpoint) || color_quad_i_notequals(&trialMaxColor, &pResults->m_high_endpoint))
		{
			uint32_t pbits[2];
			pbits[0] = 0;
			pbits[1] = 0;

			evaluate_solution(&trialMinColor, &trialMaxColor, pbits, pParams, pResults, num_pixels, pPixels);
		}
	}

	// Exact opaque alpha: one extra candidate (kept only if its error is lower), see evaluate_mode6_pbits1_outward().
	if (pParams->m_force_pbits_1)
		evaluate_mode6_pbits1_outward(&xl, &xh, pParams, pResults, num_pixels, pPixels);

	return pResults->m_best_overall_err;
}

// Note: In mode 6, m_has_alpha will only be true for transparent blocks.
static uint64_t color_cell_compression( uint32_t mode, const  color_cell_compressor_params * pParams,  color_cell_compressor_results * pResults,
	const  bc7e_compress_block_params * pComp_params, uint32_t num_pixels, const  color_quad_i * pPixels,  bool refinement)
{
	pResults->m_best_overall_err = UINT64_MAX;
	pResults->m_used_lut = false; // set true below only if a one-color LUT result wins

	if ((mode != 6) && (mode != 7))
	{
		assert(!pParams->m_has_alpha);
	}

	if ((mode <= 2) || (mode == 4) || (mode >= 6))
	{
		const uint32_t cr = pPixels[0].m_c[0];
		const uint32_t cg = pPixels[0].m_c[1];
		const uint32_t cb = pPixels[0].m_c[2];
		const uint32_t ca = pPixels[0].m_c[3];

		bool allSame = true;
		for ( uint32_t i = 1; i < num_pixels; i++)
		{
			if ((cr != (uint32_t)pPixels[i].m_c[0]) || (cg != (uint32_t)pPixels[i].m_c[1]) || (cb != (uint32_t)pPixels[i].m_c[2]) || (ca != (uint32_t)pPixels[i].m_c[3]))
			{
				allSame = false;
				break;
			}
		}

		cif (allSame && pComp_params->m_use_luts)
		{
			pResults->m_used_lut = true; // solid/allSame subset -> one-color optimal-endpoint LUT
			if (mode == 0)
				return pack_mode0_to_one_color(pParams, pResults, cr, cg, cb, pResults->m_pSelectors, num_pixels, pPixels);
			if (mode == 1)
				return pack_mode1_to_one_color(pParams, pResults, cr, cg, cb, pResults->m_pSelectors, num_pixels, pPixels);
			else if (mode == 6)
				return pack_mode6_to_one_color(pParams, pResults, cr, cg, cb, ca, pResults->m_pSelectors, num_pixels, pPixels);
			else if (mode == 7)
				return pack_mode7_to_one_color(pParams, pResults, cr, cg, cb, ca, pResults->m_pSelectors, num_pixels, pPixels);
			else
				return pack_mode24_to_one_color(pParams, pResults, cr, cg, cb, pResults->m_pSelectors, num_pixels, pPixels);
		}
	}

	vec4F meanColor, axis;
	vec4F_set_scalar(&meanColor, 0.0f);

	for ( uint32_t i = 0; i < num_pixels; i++)
	{
		vec4F color = vec4F_from_color(&pPixels[i]);
		meanColor = vec4F_add(&meanColor, &color);
	}
				
	vec4F meanColorScaled = vec4F_mul(&meanColor, 1.0f / (float)((int)num_pixels));

	meanColor = vec4F_mul(&meanColor, 1.0f / (float)((int)num_pixels * 255.0f));
	vec4F_saturate_in_place(&meanColor);

	if (pParams->m_has_alpha)
	{
		vec4F v;
		vec4F_set_scalar(&v, 0.0f);
		cfor ( uint32_t i = 0; i < num_pixels; i++)
		{
			vec4F color = vec4F_from_color(&pPixels[i]);
			color = vec4F_sub(&color, &meanColorScaled);

			vec4F a = vec4F_mul(&color, color.m_c[0]);
			vec4F b = vec4F_mul(&color, color.m_c[1]);
			vec4F c = vec4F_mul(&color, color.m_c[2]);
			vec4F d = vec4F_mul(&color, color.m_c[3]);

			vec4F n = i ? v : color;
			vec4F_normalize_in_place(&n);

			v.m_c[0] += vec4F_dot(&a, &n);
			v.m_c[1] += vec4F_dot(&b, &n);
			v.m_c[2] += vec4F_dot(&c, &n);
			v.m_c[3] += vec4F_dot(&d, &n);
		}
		axis = v;
		vec4F_normalize_in_place(&axis);
	}
	else
	{
		float cov[6];
		cov[0] = 0; cov[1] = 0; cov[2] = 0; 
		cov[3] = 0; cov[4] = 0;	cov[5] = 0;

		cfor ( uint32_t i = 0; i < num_pixels; i++)
		{
			const  color_quad_i * pV = &pPixels[i];

			float r = pV->m_c[0] - meanColorScaled.m_c[0];
			float g = pV->m_c[1] - meanColorScaled.m_c[1];
			float b = pV->m_c[2] - meanColorScaled.m_c[2];
				
			cov[0] += r*r;
			cov[1] += r*g;
			cov[2] += r*b;
			cov[3] += g*g;
			cov[4] += g*b;
			cov[5] += b*b;
		}

		float vfr, vfg, vfb;
		//vfr = hi[0] - lo[0];
		//vfg = hi[1] - lo[1];
		//vfb = hi[2] - lo[2];
		// This is more stable.
		vfr = .9f;
		vfg = 1.0f;
		vfb = .7f;

		for ( uint32_t iter = 0; iter < 3; iter++)
		{
			float r = vfr*cov[0] + vfg*cov[1] + vfb*cov[2];
			float g = vfr*cov[1] + vfg*cov[3] + vfb*cov[4];
			float b = vfr*cov[2] + vfg*cov[4] + vfb*cov[5];

			float m = maximumf(maximumf(abs(r), abs(g)), abs(b));
			if (m > 1e-10f)
			{
				m = 1.0f / m;
				r *= m;
				g *= m;
				b *= m;
			}

			//float delta = square(vfr - r) + square(vfg - g) + square(vfb - b);

			vfr = r;
			vfg = g;
			vfb = b;

			//if ((iter > 1) && (delta < 1e-8f))
			//	break;
		}

		float len = vfr*vfr + vfg*vfg + vfb*vfb;

		if (len < 1e-10f)
			vec4F_set_scalar(&axis, 0.0f);
		else
		{
			len = 1.0f / sqrtf(len);
			vfr *= len;
			vfg *= len;
			vfb *= len;
			vec4F_set(&axis, vfr, vfg, vfb, 0);
		}
	}

	cif (vec4F_dot(&axis, &axis) < .5f)
	{
		if (pParams->m_perceptual)
			vec4F_set(&axis, .213f, .715f, .072f, pParams->m_has_alpha ? .715f : 0);
		else
			vec4F_set(&axis, 1.0f, 1.0f, 1.0f, pParams->m_has_alpha ? 1.0f : 0);
		vec4F_normalize_in_place(&axis);
	}

	float l = 1e+9f, h = -1e+9f;

	cfor ( uint32_t i = 0; i < num_pixels; i++)
	{
		vec4F color = vec4F_from_color(&pPixels[i]);

		vec4F q = vec4F_sub(&color, &meanColorScaled);
		float d = vec4F_dot(&q, &axis);

		l = minimumf(l, d);
		h = maximumf(h, d);
	}

	l *= (1.0f / 255.0f);
	h *= (1.0f / 255.0f);

	vec4F b0 = vec4F_mul(&axis, l);
	vec4F b1 = vec4F_mul(&axis, h);
	vec4F c0 = vec4F_add(&meanColor, &b0);
	vec4F c1 = vec4F_add(&meanColor, &b1);
	vec4F minColor = vec4F_saturate(&c0);
	vec4F maxColor = vec4F_saturate(&c1);
				
	vec4F whiteVec;
	vec4F_set_scalar(&whiteVec, 1.0f);
	if (vec4F_dot(&minColor, &whiteVec) > vec4F_dot(&maxColor, &whiteVec))
	{
		vec4F temp = minColor;
		minColor = maxColor;
		maxColor = temp;
	}

	if (!find_optimal_solution(mode, &minColor, &maxColor, pParams, pResults, pComp_params->m_pbit_search, num_pixels, pPixels))
		return 0;

	if (!refinement)
		return pResults->m_best_overall_err;

	for ( uint32_t i = 0; i < pComp_params->m_refinement_passes; i++)
	{
		vec4F xl, xh;
		vec4F_set_scalar(&xl, 0.0f);
		vec4F_set_scalar(&xh, 0.0f);
		if (pParams->m_has_alpha)
			compute_least_squares_endpoints_rgba(num_pixels, pResults->m_pSelectors, pParams->m_pSelector_weightsx, &xl, &xh, pPixels);
		else
		{
			compute_least_squares_endpoints_rgb(num_pixels, pResults->m_pSelectors, pParams->m_pSelector_weightsx, &xl, &xh, pPixels);

			xl.m_c[3] = 255.0f;
			xh.m_c[3] = 255.0f;
		}

		xl = vec4F_mul(&xl, (1.0f / 255.0f));
		xh = vec4F_mul(&xh, (1.0f / 255.0f));

		if (!find_optimal_solution(mode, &xl, &xh, pParams, pResults, pComp_params->m_pbit_search, num_pixels, pPixels))
			return 0;
	}

	if (pComp_params->m_uber_level > 0)
	{
		int selectors_temp[16], selectors_temp1[16];
		for ( uint32_t i = 0; i < num_pixels; i++)
			selectors_temp[i] = pResults->m_pSelectors[i];

		const  int max_selector = pParams->m_num_selector_weights - 1;

		uint32_t min_sel = 16;
		uint32_t max_sel = 0;
		for ( uint32_t i = 0; i < num_pixels; i++)
		{
			uint32_t sel = selectors_temp[i];
			min_sel = minimumu(min_sel, sel);
			max_sel = maximumu(max_sel, sel);
		}

		vec4F xl, xh;
		vec4F_set_scalar(&xl, 0.0f);
		vec4F_set_scalar(&xh, 0.0f);

		if (pComp_params->m_uber1_mask & 1)
		{
			for ( uint32_t i = 0; i < num_pixels; i++)
			{
				uint32_t sel = selectors_temp[i];
				if ((sel == min_sel) && (sel < (pParams->m_num_selector_weights - 1)))
					sel++;
				selectors_temp1[i] = sel;
			}
						
			if (pParams->m_has_alpha)
				compute_least_squares_endpoints_rgba(num_pixels, selectors_temp1, pParams->m_pSelector_weightsx, &xl, &xh, pPixels);
			else
			{
				compute_least_squares_endpoints_rgb(num_pixels, selectors_temp1, pParams->m_pSelector_weightsx, &xl, &xh, pPixels);
				xl.m_c[3] = 255.0f;
				xh.m_c[3] = 255.0f;
			}

			xl = vec4F_mul(&xl, (1.0f / 255.0f));
			xh = vec4F_mul(&xh, (1.0f / 255.0f));

			if (!find_optimal_solution(mode, &xl, &xh, pParams, pResults, pComp_params->m_pbit_search, num_pixels, pPixels))
				return 0;
		}

		if (pComp_params->m_uber1_mask & 2)
		{
			for ( uint32_t i = 0; i < num_pixels; i++)
			{
				uint32_t sel = selectors_temp[i];
				if ((sel == max_sel) && (sel > 0))
					sel--;
				selectors_temp1[i] = sel;
			}

			if (pParams->m_has_alpha)
				compute_least_squares_endpoints_rgba(num_pixels, selectors_temp1, pParams->m_pSelector_weightsx, &xl, &xh, pPixels);
			else
			{
				compute_least_squares_endpoints_rgb(num_pixels, selectors_temp1, pParams->m_pSelector_weightsx, &xl, &xh, pPixels);
				xl.m_c[3] = 255.0f;
				xh.m_c[3] = 255.0f;
			}

			xl = vec4F_mul(&xl, (1.0f / 255.0f));
			xh = vec4F_mul(&xh, (1.0f / 255.0f));

			if (!find_optimal_solution(mode, &xl, &xh, pParams, pResults, pComp_params->m_pbit_search, num_pixels, pPixels))
				return 0;
		}

		if (pComp_params->m_uber1_mask & 4)
		{
			for ( uint32_t i = 0; i < num_pixels; i++)
			{
				uint32_t sel = selectors_temp[i];
				if ((sel == min_sel) && (sel < (pParams->m_num_selector_weights - 1)))
					sel++;
				else if ((sel == max_sel) && (sel > 0))
					sel--;
				selectors_temp1[i] = sel;
			}

			if (pParams->m_has_alpha)
				compute_least_squares_endpoints_rgba(num_pixels, selectors_temp1, pParams->m_pSelector_weightsx, &xl, &xh, pPixels);
			else
			{
				compute_least_squares_endpoints_rgb(num_pixels, selectors_temp1, pParams->m_pSelector_weightsx, &xl, &xh, pPixels);
				xl.m_c[3] = 255.0f;
				xh.m_c[3] = 255.0f;
			}

			xl = vec4F_mul(&xl, (1.0f / 255.0f));
			xh = vec4F_mul(&xh, (1.0f / 255.0f));

			if (!find_optimal_solution(mode, &xl, &xh, pParams, pResults, pComp_params->m_pbit_search, num_pixels, pPixels))
				return 0;
		}

		const uint32_t uber_err_thresh = (num_pixels * 56) >> 4;
		if ((pComp_params->m_uber_level >= 2) && (pResults->m_best_overall_err > uber_err_thresh))
		{
			const  int Q = (pComp_params->m_uber_level >= 4) ? (pComp_params->m_uber_level - 2) : 1;
			for ( int ly = -Q; ly <= 1; ly++)
			{
				for ( int hy = max_selector - 1; hy <= (max_selector + Q); hy++)
				{
					if ((ly == 0) && (hy == max_selector))
						continue;

					for ( uint32_t i = 0; i < num_pixels; i++)
						selectors_temp1[i] = (int)clampf(floorf((float)max_selector * ((float)(int)selectors_temp[i] - (float)ly) / ((float)hy - (float)ly) + .5f), 0, (float)max_selector);

					vec4F_set_scalar(&xl, 0.0f);
					vec4F_set_scalar(&xh, 0.0f);
					if (pParams->m_has_alpha)
						compute_least_squares_endpoints_rgba(num_pixels, selectors_temp1, pParams->m_pSelector_weightsx, &xl, &xh, pPixels);
					else
					{
						compute_least_squares_endpoints_rgb(num_pixels, selectors_temp1, pParams->m_pSelector_weightsx, &xl, &xh, pPixels);
						xl.m_c[3] = 255.0f;
						xh.m_c[3] = 255.0f;
					}

					xl = vec4F_mul(&xl, (1.0f / 255.0f));
					xh = vec4F_mul(&xh, (1.0f / 255.0f));

					if (!find_optimal_solution(mode, &xl, &xh, pParams, pResults, pComp_params->m_pbit_search && (pComp_params->m_uber_level >= 2), num_pixels, pPixels))
						return 0;
				}
			}
		}
	}

	if (((mode <= 2) || (mode == 4) || (mode >= 6)) && pComp_params->m_use_luts)
	{
		color_cell_compressor_results avg_results;
		memset(&avg_results, 0, sizeof(avg_results));
							
		avg_results.m_best_overall_err = pResults->m_best_overall_err;
		avg_results.m_pSelectors = pResults->m_pSelectors;
		avg_results.m_pSelectors_temp = pResults->m_pSelectors_temp;
								 
		const uint32_t r = (int)(.5f + meanColor.m_c[0] * 255.0f);
		const uint32_t g = (int)(.5f + meanColor.m_c[1] * 255.0f);
		const uint32_t b = (int)(.5f + meanColor.m_c[2] * 255.0f);
		const uint32_t a = (int)(.5f + meanColor.m_c[3] * 255.0f);

		uint64_t avg_err;
		if (mode == 0)
			avg_err = pack_mode0_to_one_color(pParams, &avg_results, r, g, b, pResults->m_pSelectors_temp, num_pixels, pPixels);
		else if (mode == 1)
			avg_err = pack_mode1_to_one_color(pParams, &avg_results, r, g, b, pResults->m_pSelectors_temp, num_pixels, pPixels);
		else if (mode == 6)
			avg_err = pack_mode6_to_one_color(pParams, &avg_results, r, g, b, a, pResults->m_pSelectors_temp, num_pixels, pPixels);
		else if (mode == 7)
			avg_err = pack_mode7_to_one_color(pParams, &avg_results, r, g, b, a, pResults->m_pSelectors_temp, num_pixels, pPixels);
		else
			avg_err = pack_mode24_to_one_color(pParams, &avg_results, r, g, b, pResults->m_pSelectors_temp, num_pixels, pPixels);

		if (avg_err < pResults->m_best_overall_err)
		{
			pResults->m_best_overall_err = avg_err;
			pResults->m_low_endpoint = avg_results.m_low_endpoint;
			pResults->m_high_endpoint = avg_results.m_high_endpoint;
			pResults->m_pbits[0] = avg_results.m_pbits[0];
			pResults->m_pbits[1] = avg_results.m_pbits[1];

			for ( uint32_t i = 0; i < num_pixels; i++)
				pResults->m_pSelectors[i] = pResults->m_pSelectors_temp[i];

			pResults->m_used_lut = true; // average-color one-color LUT candidate won
		}
	}

	return pResults->m_best_overall_err;
}

static uint64_t color_cell_compression_est( uint32_t mode, const  color_cell_compressor_params * pParams, uint64_t best_err_so_far,  uint32_t num_pixels, const  color_quad_i * pPixels)
{
	NOTE_UNUSED(best_err_so_far);
	assert((pParams->m_num_selector_weights == 4) || (pParams->m_num_selector_weights == 8));

	float lr = 255, lg = 255, lb = 255;
	float hr = 0, hg = 0, hb = 0;
	for ( uint32_t i = 0; i < num_pixels; i++)
	{
		const  color_quad_i * pC = &pPixels[i];

		float r = (float)(pC->m_c[0]);
		float g = (float)(pC->m_c[1]);
		float b = (float)(pC->m_c[2]);
		
		lr = min(lr, r);
		lg = min(lg, g);
		lb = min(lb, b);

		hr = max(hr, r);
		hg = max(hg, g);
		hb = max(hb, b);
	}
			
	const  uint32_t N = 1 << g_bc7_color_index_bitcount[mode];
						
	uint64_t total_err = 0;
	
	float sr = lr;
	float sg = lg;
	float sb = lb;

	float dir = hr - lr;
	float dig = hg - lg;
	float dib = hb - lb;	

	float far = dir;
	float fag = dig;
	float fab = dib;

	float low = far * sr + fag * sg + fab * sb;
	float high = far * hr + fag * hg + fab * hb;

	float scale = ((float)N - 1) / ((float)(high - low) + BC7E_DENOM_BIAS);
	float inv_n = 1.0f / ((float)N - 1);

	float total_errf = 0;

	// We don't handle perceptual very well here, but the difference is very slight (<.05 dB avg Luma PSNR across a large corpus) and the perf lost was high (2x slower).
	// Note: missing !pParams->m_perceptual guard (unlike color_cell_compression_est_mode7()), so perceptual Y/Cr/Cb m_weights are applied to linear R/G/B here; known low-priority issue.
	if ((pParams->m_weights[0] != 1) || (pParams->m_weights[1] != 1) || (pParams->m_weights[2] != 1))
	{
		float wr = (float)(pParams->m_weights[0]);
		float wg = (float)(pParams->m_weights[1]);
		float wb = (float)(pParams->m_weights[2]);

		for ( uint32_t i = 0; i < num_pixels; i++)
		{
			const  color_quad_i * pC = &pPixels[i];

			float d = far * (float)pC->m_c[0] + fag * (float)pC->m_c[1] + fab * (float)pC->m_c[2];

			float s = clamp(floorf((d - low) * scale + .5f) * inv_n, 0.0f, 1.0f);

			float itr = sr + dir * s;
			float itg = sg + dig * s;
			float itb = sb + dib * s;

			float dr = itr - (float)pC->m_c[0];
			float dg = itg - (float)pC->m_c[1];
			float db = itb - (float)pC->m_c[2];

			total_errf += wr * dr * dr + wg * dg * dg + wb * db * db;
		}
	}
	else
	{
		for ( uint32_t i = 0; i < num_pixels; i++)
		{
			const  color_quad_i * pC = &pPixels[i];

			float d = far * (float)pC->m_c[0] + fag * (float)pC->m_c[1] + fab * (float)pC->m_c[2];

			float s = clamp(floorf((d - low) * scale + .5f) * inv_n, 0.0f, 1.0f);

			float itr = sr + dir * s;
			float itg = sg + dig * s;
			float itb = sb + dib * s;

			float dr = itr - (float)pC->m_c[0];
			float dg = itg - (float)pC->m_c[1];
			float db = itb - (float)pC->m_c[2];

			total_errf += dr * dr + dg * dg + db * db;
		}
	}

	total_err = (int64_t)total_errf;

	return total_err;
}

static uint64_t color_cell_compression_est_mode7( uint32_t mode, const  color_cell_compressor_params * pParams, uint64_t best_err_so_far,  uint32_t num_pixels, const  color_quad_i * pPixels)
{
	NOTE_UNUSED(best_err_so_far);
	NOTE_UNUSED(mode); // only referenced by the assert below (compiled out under NDEBUG)
	assert((mode == 7) && (pParams->m_num_selector_weights == 4));

	float lr = 255, lg = 255, lb = 255, la = 255;
	float hr = 0, hg = 0, hb = 0, ha = 0;
	for ( uint32_t i = 0; i < num_pixels; i++)
	{
		const  color_quad_i * pC = &pPixels[i];

		float r = (float)(pC->m_c[0]);
		float g = (float)(pC->m_c[1]);
		float b = (float)(pC->m_c[2]);
		float a = (float)(pC->m_c[3]);
		
		lr = min(lr, r);
		lg = min(lg, g);
		lb = min(lb, b);
		la = min(la, a);

		hr = max(hr, r);
		hg = max(hg, g);
		hb = max(hb, b);
		ha = max(ha, a);
	}
			
	const  uint32_t N = 4;
						
	uint64_t total_err = 0;
	
	float sr = lr;
	float sg = lg;
	float sb = lb;
	float sa = la;

	float dir = hr - lr;
	float dig = hg - lg;
	float dib = hb - lb;	
	float dia = ha - la;	

	float far = dir;
	float fag = dig;
	float fab = dib;
	float faa = dia;

	float low = far * sr + fag * sg + fab * sb + faa * sa;
	float high = far * hr + fag * hg + fab * hb + faa * ha;

	float scale = ((float)N - 1) / ((float)(high - low) + BC7E_DENOM_BIAS);
	float inv_n = 1.0f / ((float)N - 1);

	float total_errf = 0;

	// We don't handle perceptual very well here, but the difference is very slight (<.05 dB avg Luma PSNR across a large corpus) and the perf lost was high (2x slower).
	if ( (!pParams->m_perceptual) && ((pParams->m_weights[0] != 1) || (pParams->m_weights[1] != 1) || (pParams->m_weights[2] != 1) || (pParams->m_weights[3] != 1)) )
	{
		float wr = (float)(pParams->m_weights[0]);
		float wg = (float)(pParams->m_weights[1]);
		float wb = (float)(pParams->m_weights[2]);
		float wa = (float)(pParams->m_weights[3]);

		for ( uint32_t i = 0; i < num_pixels; i++)
		{
			const  color_quad_i * pC = &pPixels[i];

			float d = far * (float)pC->m_c[0] + fag * (float)pC->m_c[1] + fab * (float)pC->m_c[2] + faa * (float)pC->m_c[3];

			float s = clamp(floorf((d - low) * scale + .5f) * inv_n, 0.0f, 1.0f);

			float itr = sr + dir * s;
			float itg = sg + dig * s;
			float itb = sb + dib * s;
			float ita = sa + dia * s;

			float dr = itr - (float)pC->m_c[0];
			float dg = itg - (float)pC->m_c[1];
			float db = itb - (float)pC->m_c[2];
			float da = ita - (float)pC->m_c[3];

			total_errf += wr * dr * dr + wg * dg * dg + wb * db * db + wa * da * da;
		}
	}
	else
	{
		for ( uint32_t i = 0; i < num_pixels; i++)
		{
			const  color_quad_i * pC = &pPixels[i];

			float d = far * (float)pC->m_c[0] + fag * (float)pC->m_c[1] + fab * (float)pC->m_c[2] + faa * (float)pC->m_c[3];

			float s = clamp(floorf((d - low) * scale + .5f) * inv_n, 0.0f, 1.0f);

			float itr = sr + dir * s;
			float itg = sg + dig * s;
			float itb = sb + dib * s;
			float ita = sa + dia * s;

			float dr = itr - (float)pC->m_c[0];
			float dg = itg - (float)pC->m_c[1];
			float db = itb - (float)pC->m_c[2];
			float da = ita - (float)pC->m_c[3];

			total_errf += dr * dr + dg * dg + db * db + da * da;
		}
	}

	total_err = (int64_t)total_errf;

	return total_err;
}

static uint32_t estimate_partition( uint32_t mode, const  color_quad_i * pPixels, const  bc7e_compress_block_params * pComp_params)
{
	const  uint32_t total_subsets = g_bc7_num_subsets[mode];
	 uint32_t total_partitions = minimumu(pComp_params->m_max_partitions_mode[mode], 1U << g_bc7_partition_bits[mode]);

	if (total_partitions <= 1)
		return 0;

#if BASISU_BC7E_HAS_SSE41 || BASISU_BC7E_HAS_NEON
	{
		static_assert(!BC7E_NON_DETERMINISTIC, "SIMD K1 estimate_partition_list requires BC7E_NON_DETERMINISTIC == 0");
		const bc7e_simd_backend active_backend = bc7e_get_active_simd_backend();
		if (active_backend != bc7e_simd_backend::cScalar)
		{
			uint32_t w[4];
			memcpy(w, pComp_params->m_weights, sizeof(w));
			if (mode >= 6)
			{
				w[0] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[0];
				w[1] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[1];
				w[2] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[2];
				w[3] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[3];
			}
			const bool weighted = (mode == 7)
				? ((!pComp_params->m_perceptual) && ((w[0] != 1) || (w[1] != 1) || (w[2] != 1) || (w[3] != 1)))
				: ((w[0] != 1) || (w[1] != 1) || (w[2] != 1));
			const uint32_t N = 1U << g_bc7_color_index_bitcount[mode];
			const int32_t* pPx = &pPixels[0].m_c[0];
#if BASISU_BC7E_HAS_AVX2
			if (active_backend == bc7e_simd_backend::cAVX2)
			{
				bc7e_inc_disp(g_disp_k1_avx2);
				return simd_detail::k1_estimate_partition_avx2(mode, total_subsets, total_partitions, N, pPx, weighted, (float)w[0], (float)w[1], (float)w[2], (float)w[3]);
			}
#endif
#if BASISU_BC7E_HAS_SSE41
			bc7e_inc_disp(g_disp_k1_sse41);
			return simd_detail::k1_estimate_partition_impl<simd_detail::sse41_traits>(mode, total_subsets, total_partitions, N, pPx, weighted, (float)w[0], (float)w[1], (float)w[2], (float)w[3]);
#elif BASISU_BC7E_HAS_NEON
			bc7e_inc_disp(g_disp_k1_neon);
			return simd_detail::k1_estimate_partition_impl<simd_detail::neon_traits>(mode, total_subsets, total_partitions, N, pPx, weighted, (float)w[0], (float)w[1], (float)w[2], (float)w[3]);
#endif
		}
	}
#endif
	bc7e_inc_disp(g_disp_k1_scalar);

	uint64_t best_err = UINT64_MAX;
	uint32_t best_partition = 0;

	 color_cell_compressor_params params;
	color_cell_compressor_params_clear(&params);

	params.m_pSelector_weights = (g_bc7_color_index_bitcount[mode] == 2) ? g_bc7_weights2 : g_bc7_weights3;
	params.m_num_selector_weights = 1 << g_bc7_color_index_bitcount[mode];

	memcpy(params.m_weights, pComp_params->m_weights, sizeof(params.m_weights));
	
	if (mode >= 6)
	{
		params.m_weights[0] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[0];
		params.m_weights[1] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[1];
		params.m_weights[2] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[2];
		params.m_weights[3] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[3];
	}

	params.m_perceptual = pComp_params->m_perceptual;

	for ( uint32_t partition = 0; partition < total_partitions; partition++)
	{
		const int * pPartition = (total_subsets == 3) ? &g_bc7_partition3[partition * 16] : &g_bc7_partition2[partition * 16];

		 color_quad_i subset_colors[3][16];
		 uint32_t subset_total_colors[3];
		subset_total_colors[0] = 0;
		subset_total_colors[1] = 0;
		subset_total_colors[2] = 0;
		
		for ( uint32_t index = 0; index < 16; index++)
		{
			const  uint32_t p = pPartition[index];

			subset_colors[p][subset_total_colors[p]] = pPixels[index];
			subset_total_colors[p]++;
		}

		uint64_t total_subset_err = 0;

		for ( uint32_t subset = 0; subset < total_subsets; subset++)
		{
			uint64_t err;
			if (mode == 7)
				err = color_cell_compression_est_mode7(mode, &params, best_err, subset_total_colors[subset], &subset_colors[subset][0]);
			else
				err = color_cell_compression_est(mode, &params, best_err, subset_total_colors[subset], &subset_colors[subset][0]);

			total_subset_err += err;

		} // subset

		if (total_subset_err < best_err)
		{
			best_err = total_subset_err;
			best_partition = partition;
			if (!best_err)
				break;
		}

		if (total_subsets == 2)
		{
			if ((partition == BC7E_2SUBSET_CHECKERBOARD_PARTITION_INDEX) && (best_partition != BC7E_2SUBSET_CHECKERBOARD_PARTITION_INDEX))
				break;
		}

	} // partition

	return best_partition;
}

struct solution
{
	uint32_t m_index;
	uint64_t m_err;
};

static  uint32_t estimate_partition_list( uint32_t mode, const  color_quad_i * pPixels, const  bc7e_compress_block_params * pComp_params, 
	 solution * pSolutions,  int32_t max_solutions)
{
	const  int32_t orig_max_solutions = max_solutions;

	const  uint32_t total_subsets = g_bc7_num_subsets[mode];
	 uint32_t total_partitions = minimumu(pComp_params->m_max_partitions_mode[mode], 1U << g_bc7_partition_bits[mode]);

	if (total_partitions <= 1)
	{
		pSolutions[0].m_index = 0;
		pSolutions[0].m_err = 0;
		return 1;
	}
	else if (max_solutions >= (int)total_partitions)
	{
		for ( int i = 0; i < (int)total_partitions; i++)
		{
			pSolutions[i].m_index = i;
			pSolutions[i].m_err = i;
		}
		return total_partitions;
	}

	const  int32_t HIGH_FREQUENCY_SORTED_PARTITION_THRESHOLD = 4;
	if (total_subsets == 2)
	{
		if (max_solutions < HIGH_FREQUENCY_SORTED_PARTITION_THRESHOLD)
			max_solutions = HIGH_FREQUENCY_SORTED_PARTITION_THRESHOLD;
	}

#if BASISU_BC7E_HAS_SSE41 || BASISU_BC7E_HAS_NEON
	{
		static_assert(!BC7E_NON_DETERMINISTIC, "SIMD K1 estimate_partition_list requires BC7E_NON_DETERMINISTIC == 0");
		const bc7e_simd_backend active_backend = bc7e_get_active_simd_backend();
		if (active_backend != bc7e_simd_backend::cScalar)
		{
			uint32_t w[4];
			memcpy(w, pComp_params->m_weights, sizeof(w));
			if (mode >= 6)
			{
				w[0] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[0];
				w[1] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[1];
				w[2] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[2];
				w[3] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[3];
			}
			const bool weighted = (mode == 7)
				? ((!pComp_params->m_perceptual) && ((w[0] != 1) || (w[1] != 1) || (w[2] != 1) || (w[3] != 1)))
				: ((w[0] != 1) || (w[1] != 1) || (w[2] != 1));
			const uint32_t N = 1U << g_bc7_color_index_bitcount[mode];
			const int32_t* pPx = &pPixels[0].m_c[0];
			uint64_t all_errs[64];
#if BASISU_BC7E_HAS_AVX2
			if (active_backend == bc7e_simd_backend::cAVX2)
			{
				bc7e_inc_disp(g_disp_k1_avx2);
				simd_detail::k1_estimate_partition_scores_avx2(mode, total_subsets, total_partitions, N, pPx, weighted, (float)w[0], (float)w[1], (float)w[2], (float)w[3], all_errs);
			}
			else
#endif
#if BASISU_BC7E_HAS_SSE41
			{
				bc7e_inc_disp(g_disp_k1_sse41);
				simd_detail::k1_estimate_partition_scores_impl<simd_detail::sse41_traits>(mode, total_subsets, total_partitions, N, pPx, weighted, (float)w[0], (float)w[1], (float)w[2], (float)w[3], all_errs);
			}
#elif BASISU_BC7E_HAS_NEON
			{
				bc7e_inc_disp(g_disp_k1_neon);
				simd_detail::k1_estimate_partition_scores_impl<simd_detail::neon_traits>(mode, total_subsets, total_partitions, N, pPx, weighted, (float)w[0], (float)w[1], (float)w[2], (float)w[3], all_errs);
			}
#endif
			int32_t num_solutions = 0;
			for (uint32_t partition = 0; partition < total_partitions; partition++)
			{
				const uint64_t total_subset_err = all_errs[partition];
				int32_t i;
				for (i = 0; i < num_solutions; i++)
				{
					if (total_subset_err < pSolutions[i].m_err)
						break;
				}
				if (i < num_solutions)
				{
					int32_t solutions_to_move = (max_solutions - 1) - i;
					int32_t num_elements_at_i = num_solutions - i;
					if (solutions_to_move > num_elements_at_i)
						solutions_to_move = num_elements_at_i;
					assert(((i + 1) + solutions_to_move) <= max_solutions);
					assert((i + solutions_to_move) <= num_solutions);
					for (int32_t j = solutions_to_move - 1; j >= 0; --j)
						pSolutions[i + j + 1] = pSolutions[i + j];
				}
				if (num_solutions < max_solutions)
					num_solutions++;
				if (i < num_solutions)
				{
					pSolutions[i].m_err = total_subset_err;
					pSolutions[i].m_index = partition;
				}
			}
			return min(num_solutions, orig_max_solutions);
		}
	}
#endif
	bc7e_inc_disp(g_disp_k1_scalar);
						
	 color_cell_compressor_params params;
	color_cell_compressor_params_clear(&params);

	params.m_pSelector_weights = (g_bc7_color_index_bitcount[mode] == 2) ? g_bc7_weights2 : g_bc7_weights3;
	params.m_num_selector_weights = 1 << g_bc7_color_index_bitcount[mode];

	memcpy(params.m_weights, pComp_params->m_weights, sizeof(params.m_weights));

	if (mode >= 6)
	{
		params.m_weights[0] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[0];
		params.m_weights[1] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[1];
		params.m_weights[2] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[2];
		params.m_weights[3] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[3];
	}

	params.m_perceptual = pComp_params->m_perceptual;

	 int32_t num_solutions = 0;

	for ( uint32_t partition = 0; partition < total_partitions; partition++)
	{
		const int * pPartition = (total_subsets == 3) ? &g_bc7_partition3[partition * 16] : &g_bc7_partition2[partition * 16];

		 color_quad_i subset_colors[3][16];
		 uint32_t subset_total_colors[3];
		subset_total_colors[0] = 0;
		subset_total_colors[1] = 0;
		subset_total_colors[2] = 0;

		for ( uint32_t index = 0; index < 16; index++)
		{
			const  uint32_t p = pPartition[index];

			subset_colors[p][subset_total_colors[p]] = pPixels[index];
			subset_total_colors[p]++;
		}
				
		uint64_t total_subset_err = 0;

		for ( uint32_t subset = 0; subset < total_subsets; subset++)
		{
			uint64_t err;
			if (mode == 7)
				err = color_cell_compression_est_mode7(mode, &params, UINT64_MAX, subset_total_colors[subset], &subset_colors[subset][0]);
			else
				err = color_cell_compression_est(mode, &params, UINT64_MAX, subset_total_colors[subset], &subset_colors[subset][0]);

			total_subset_err += err;

		} // subset

		int32_t i;
		for (i = 0; i < num_solutions; i++)
		{
			if (total_subset_err < pSolutions[i].m_err)
				break;
		}
						
		if (i < num_solutions)
		{
			int32_t solutions_to_move = (max_solutions - 1) - i;
			int32_t num_elements_at_i = num_solutions - i;
			if (solutions_to_move > num_elements_at_i)
				solutions_to_move = num_elements_at_i;
																
			assert(((i + 1) + solutions_to_move) <= max_solutions);
			assert((i + solutions_to_move) <= num_solutions);
			
			for (int32_t j = solutions_to_move - 1; j >= 0; --j)
			{
				pSolutions[i + j + 1] = pSolutions[i + j];
			}
		}

		if (num_solutions < max_solutions)
			num_solutions++;

		if (i < num_solutions)
		{
			pSolutions[i].m_err = total_subset_err;

			pSolutions[i].m_index = partition;
		}

#if BC7E_NON_DETERMINISTIC
		if ((total_subsets == 2) && (partition == BC7E_2SUBSET_CHECKERBOARD_PARTITION_INDEX))
		{
			if (all(i >= HIGH_FREQUENCY_SORTED_PARTITION_THRESHOLD))
				break;
		}
#endif

	} // partition

#if 0
	for ( int i = 0; i < num_solutions; i++)
	{
		assert(pSolutions[i].m_index < total_partitions);
	}

	for ( int i = 0; i < (num_solutions - 1); i++)
	{
		assert(pSolutions[i].m_err <= pSolutions[i + 1].m_err);
	}
#endif

	return min(num_solutions, orig_max_solutions);
}

static inline void set_block_bits(uint8_t *pBytes, uint32_t val, uint32_t num_bits,  uint32_t * pCur_ofs)
{
	assert(num_bits < 32);
	uint32_t limit = 1U << num_bits;
	assert(val < limit);
	NOTE_UNUSED(limit); // only referenced by the assert above (compiled out under NDEBUG)

	while (num_bits)
	{
		const uint32_t n = minimumu(8 - (*pCur_ofs & 7), num_bits);

		pBytes[*pCur_ofs >> 3] |= (uint8_t)(val << (*pCur_ofs & 7));

		val >>= n;
		num_bits -= n;
		*pCur_ofs += n;
	}

	assert(*pCur_ofs <= 128);
}

struct bc7_optimization_results
{
	uint32_t m_mode;
	uint32_t m_partition;
	int m_selectors[16];
	int m_alpha_selectors[16];
	color_quad_i m_low[3];
	color_quad_i m_high[3];
	uint32_t m_pbits[3][2];
	uint32_t m_rotation;
	uint32_t m_index_selector;
	// True if the WINNING encoding used the one-color optimal-endpoint LUT on any
	// subset (OR'd across the winning mode's subsets). Set at each winner-update.
	bool m_used_lut;
};

static void encode_bc7_block(void *pBlock, const  bc7_optimization_results * pResults)
{
	const uint32_t best_mode = pResults->m_mode;

	const uint32_t total_subsets = g_bc7_num_subsets[best_mode];

	const uint32_t total_partitions = 1 << g_bc7_partition_bits[best_mode];

	const int *pPartition;
	if (total_subsets == 1)
		pPartition = &g_bc7_partition1[0];
	else if (total_subsets == 2)
		pPartition = &g_bc7_partition2[pResults->m_partition * 16];
	else
		pPartition = &g_bc7_partition3[pResults->m_partition * 16];

	int color_selectors[16];
	for ( int i = 0; i < 16; i++)
		color_selectors[i] = pResults->m_selectors[i];

	int alpha_selectors[16];
	for ( int i = 0; i < 16; i++)
		alpha_selectors[i] = pResults->m_alpha_selectors[i];

	color_quad_i low[3], high[3];
	low[0] = pResults->m_low[0];
	low[1] = pResults->m_low[1];
	low[2] = pResults->m_low[2];

	high[0] = pResults->m_high[0];
	high[1] = pResults->m_high[1];
	high[2] = pResults->m_high[2];
	
	uint32_t pbits[3][2];
	for ( int i = 0; i < 3; i++)
	{
		pbits[i][0] = pResults->m_pbits[i][0];
		pbits[i][1] = pResults->m_pbits[i][1];
	}

	int anchor[3];
	anchor[0] = -1;
	anchor[1] = -1;
	anchor[2] = -1;

	for ( uint32_t k = 0; k < total_subsets; k++)
	{
		uint32_t anchor_index = 0;
		if (k)
		{
			if ((total_subsets == 3) && (k == 1))
			{
				anchor_index = g_bc7_table_anchor_index_third_subset_1[pResults->m_partition];
			}
			else if ((total_subsets == 3) && (k == 2))
			{
				anchor_index = g_bc7_table_anchor_index_third_subset_2[pResults->m_partition];
			}
			else
			{
				anchor_index = g_bc7_table_anchor_index_second_subset[pResults->m_partition];
			}
		}

		anchor[k] = anchor_index;

		const uint32_t color_index_bits = get_bc7_color_index_size(best_mode, pResults->m_index_selector);
		const uint32_t num_color_indices = 1 << color_index_bits;

		if (color_selectors[anchor_index] & (num_color_indices >> 1))
		{
			for ( uint32_t i = 0; i < 16; i++)
			{
				if ((uint32_t)pPartition[i] == k)
					color_selectors[i] = (num_color_indices - 1) - color_selectors[i];
			}

			if (get_bc7_mode_has_seperate_alpha_selectors(best_mode))
			{
				for ( uint32_t q = 0; q < 3; q++)
				{
					int t = low[k].m_c[q];
					low[k].m_c[q] = high[k].m_c[q];
					high[k].m_c[q] = t;
				}
			}
			else
			{
				color_quad_i tmp = low[k];
				low[k] = high[k];
				high[k] = tmp;
			}

			if (!g_bc7_mode_has_shared_p_bits[best_mode])
			{
				uint32_t t = pbits[k][0];
				pbits[k][0] = pbits[k][1];
				pbits[k][1] = t;
			}
		}

		if (get_bc7_mode_has_seperate_alpha_selectors(best_mode))
		{
			const uint32_t alpha_index_bits = get_bc7_alpha_index_size(best_mode, pResults->m_index_selector);
			const uint32_t num_alpha_indices = 1 << alpha_index_bits;

			if (alpha_selectors[anchor_index] & (num_alpha_indices >> 1))
			{
				for ( uint32_t i = 0; i < 16; i++)
				{
					if ((uint32_t)pPartition[i] == k)
						alpha_selectors[i] = (num_alpha_indices - 1) - alpha_selectors[i];
				}

				int t = low[k].m_c[3];
				low[k].m_c[3] = high[k].m_c[3];
				high[k].m_c[3] = t;
			}
		}
	}

	uint8_t *pBlock_bytes = (uint8_t *)(pBlock);
	memset(pBlock_bytes, 0, BC7E_BLOCK_SIZE);

	uint32_t cur_bit_ofs = 0;
		
	set_block_bits(pBlock_bytes, 1 << best_mode, best_mode + 1, &cur_bit_ofs);

	if ((best_mode == 4) || (best_mode == 5))
		set_block_bits(pBlock_bytes, pResults->m_rotation, 2, &cur_bit_ofs);

	if (best_mode == 4)
		set_block_bits(pBlock_bytes, pResults->m_index_selector, 1, &cur_bit_ofs);

	if (total_partitions > 1)
		set_block_bits(pBlock_bytes, pResults->m_partition, (total_partitions == 64) ? 6 : 4, &cur_bit_ofs);

	const uint32_t total_comps = (best_mode >= 4) ? 4 : 3;
	for ( uint32_t comp = 0; comp < total_comps; comp++)
	{
		for ( uint32_t subset = 0; subset < total_subsets; subset++)
		{
			set_block_bits(pBlock_bytes, low[subset].m_c[comp], (comp == 3) ? g_bc7_alpha_precision_table[best_mode] : g_bc7_color_precision_table[best_mode], &cur_bit_ofs);
			set_block_bits(pBlock_bytes, high[subset].m_c[comp], (comp == 3) ? g_bc7_alpha_precision_table[best_mode] : g_bc7_color_precision_table[best_mode], &cur_bit_ofs);
		}
	}

	if (g_bc7_mode_has_p_bits[best_mode])
	{
		for ( uint32_t subset = 0; subset < total_subsets; subset++)
		{
			set_block_bits(pBlock_bytes, pbits[subset][0], 1, &cur_bit_ofs);
			if (!g_bc7_mode_has_shared_p_bits[best_mode])
				set_block_bits(pBlock_bytes, pbits[subset][1], 1, &cur_bit_ofs);
		}
	}

	for ( uint32_t y = 0; y < 4; y++)
	{
		for ( uint32_t x = 0; x < 4; x++)
		{
			 int idx = x + y * 4;

			uint32_t n = pResults->m_index_selector ? get_bc7_alpha_index_size(best_mode, pResults->m_index_selector) : get_bc7_color_index_size(best_mode, pResults->m_index_selector);

			if ((idx == anchor[0]) || (idx == anchor[1]) || (idx == anchor[2]))
				n--;

			set_block_bits(pBlock_bytes, pResults->m_index_selector ? alpha_selectors[idx] : color_selectors[idx], n, &cur_bit_ofs);
		}
	}

	if (get_bc7_mode_has_seperate_alpha_selectors(best_mode))
	{
		for ( uint32_t y = 0; y < 4; y++)
		{
			for ( uint32_t x = 0; x < 4; x++)
			{
				int idx = x + y * 4;

				uint32_t n = pResults->m_index_selector ? get_bc7_color_index_size(best_mode, pResults->m_index_selector) : get_bc7_alpha_index_size(best_mode, pResults->m_index_selector);

				if ((idx == anchor[0]) || (idx == anchor[1]) || (idx == anchor[2]))
					n--;

				set_block_bits(pBlock_bytes, pResults->m_index_selector ? color_selectors[idx] : alpha_selectors[idx], n, &cur_bit_ofs);
			}
		}
	}

	assert(cur_bit_ofs == 128);
}

static inline void encode_bc7_block_mode6(void *pBlock,  bc7_optimization_results * pResults)
{
	color_quad_i low, high;
	uint32_t pbits[2];
		
	uint32_t invert_selectors = 0;
	if (pResults->m_selectors[0] & 8)
	{
		invert_selectors = 15;
							
		low = pResults->m_high[0];
		high = pResults->m_low[0];

		pbits[0] = pResults->m_pbits[0][1];
		pbits[1] = pResults->m_pbits[0][0];
	}
	else
	{
		low = pResults->m_low[0];
		high = pResults->m_high[0];

		pbits[0] = pResults->m_pbits[0][0];
		pbits[1] = pResults->m_pbits[0][1];
	}

	uint64_t l = 0, h = 0;

	l = 1 << 6;

	l |= (low.m_c[0] << 7);
	l |= (high.m_c[0] << 14);

	l |= (low.m_c[1] << 21);
	l |= ((uint64_t)high.m_c[1] << 28);

	l |= ((uint64_t)low.m_c[2] << 35);
	l |= ((uint64_t)high.m_c[2] << 42);

	l |= ((uint64_t)low.m_c[3] << 49);
	l |= ((uint64_t)high.m_c[3] << 56);

	l |= ((uint64_t)pbits[0] << 63);
		
	h = pbits[1];
		
	h |= ((invert_selectors ^ pResults->m_selectors[0]) << 1);

	// TODO: Just invert all these bits in one single operation, not as individual
	h |= ((invert_selectors ^ pResults->m_selectors[1]) << 4);
	h |= ((invert_selectors ^ pResults->m_selectors[2]) << 8);
	h |= ((invert_selectors ^ pResults->m_selectors[3]) << 12);
	h |= ((invert_selectors ^ pResults->m_selectors[4]) << 16);
	
	h |= ((invert_selectors ^ pResults->m_selectors[5]) << 20);
	h |= ((invert_selectors ^ pResults->m_selectors[6]) << 24);
	h |= ((invert_selectors ^ pResults->m_selectors[7]) << 28);
	h |= ((uint64_t)(invert_selectors ^ pResults->m_selectors[8]) << 32);

	h |= ((uint64_t)(invert_selectors ^ pResults->m_selectors[9]) << 36);
	h |= ((uint64_t)(invert_selectors ^ pResults->m_selectors[10]) << 40);
	h |= ((uint64_t)(invert_selectors ^ pResults->m_selectors[11]) << 44);
	h |= ((uint64_t)(invert_selectors ^ pResults->m_selectors[12]) << 48);

	h |= ((uint64_t)(invert_selectors ^ pResults->m_selectors[13]) << 52);
	h |= ((uint64_t)(invert_selectors ^ pResults->m_selectors[14]) << 56);
	h |= ((uint64_t)(invert_selectors ^ pResults->m_selectors[15]) << 60);

	memcpy(pBlock, &l, 8);
	memcpy((uint8_t*)(pBlock) + 8, &h, 8);
}

static void handle_alpha_block_mode4(const  color_quad_i * pPixels, const  bc7e_compress_block_params * pComp_params,  color_cell_compressor_params * pParams, uint32_t lo_a, uint32_t hi_a, 
	 bc7_optimization_results * pOpt_results4,  uint64_t * pMode4_err)
{
	pParams->m_has_alpha = false;
	pParams->m_comp_bits = 5;
	pParams->m_has_pbits = false;
	pParams->m_endpoints_share_pbit = false;				
	pParams->m_perceptual = pComp_params->m_perceptual;

	for ( uint32_t index_selector = 0; index_selector < 2; index_selector++)
	{
		if ((pComp_params->m_mode4_index_mask & (1 << index_selector)) == 0)
			continue;

		if (index_selector)
		{
			pParams->m_pSelector_weights = g_bc7_weights3;
			pParams->m_pSelector_weightsx = (const vec4F * )&g_bc7_weights3x[0];
			pParams->m_num_selector_weights = 8;
		}
		else
		{
			pParams->m_pSelector_weights = g_bc7_weights2;
			pParams->m_pSelector_weightsx = (const vec4F * )&g_bc7_weights2x[0];
			pParams->m_num_selector_weights = 4;
		}
								
		color_cell_compressor_results results;
		
		int selectors[16];
		results.m_pSelectors = selectors;

		int selectors_temp[16];
		results.m_pSelectors_temp = selectors_temp;
				
		uint64_t trial_err = color_cell_compression(4, pParams, &results, pComp_params, 16, pPixels, true);
		assert(trial_err == results.m_best_overall_err);

		uint32_t la = minimumi((lo_a + 2) >> 2, 63);
		uint32_t ha = minimumi((hi_a + 2) >> 2, 63);

		if (la == ha)
		{
			if (lo_a != hi_a)
			{
				if (ha != 63)
					ha++;
				else if (la != 0)
					la--;
			}
		}

		uint64_t best_alpha_err = UINT64_MAX;
		uint32_t best_la = 0, best_ha = 0;
		int best_alpha_selectors[16] = {};
		const uint32_t num_alpha_vals = (index_selector == 0) ? 8u : 4u;
#if BASISU_BC7E_HAS_SSE41 || BASISU_BC7E_HAS_NEON
		// Guard weight_a <= 66051u so scalar's 32-bit (be * be) * weight_a cannot wrap mod 2^32.
		const bool use_k3_simd = (bc7e_get_active_simd_backend() != bc7e_simd_backend::cScalar) && (pParams->m_weights[3] <= 66051u);
#if BASISU_BC7E_HAS_SSE41
		const __m128i k3_a16 = use_k3_simd ? simd_detail::k3_pack_alpha16_sse41(&pPixels[0].m_c[0]) : _mm_setzero_si128();
#elif BASISU_BC7E_HAS_NEON
		const uint8x16_t k3_a16 = use_k3_simd ? simd_detail::k3_pack_alpha16_neon(&pPixels[0].m_c[0]) : vdupq_n_u8(0);
#endif
#endif
						
		for ( int32_t pass = 0; pass < 2; pass++)
		{
			int32_t vals[8];

			if (index_selector == 0)
			{
				vals[0] = (la << 2) | (la >> 4);
				vals[7] = (ha << 2) | (ha >> 4);

				for ( uint32_t i = 1; i < 7; i++)
					vals[i] = (vals[0] * (64 - g_bc7_weights3[i]) + vals[7] * g_bc7_weights3[i] + 32) >> 6;
			}
			else
			{
				vals[0] = (la << 2) | (la >> 4);
				vals[3] = (ha << 2) | (ha >> 4);

				const  int32_t w_s1 = 21, w_s2 = 43;
				vals[1] = (vals[0] * (64 - w_s1) + vals[3] * w_s1 + 32) >> 6;
				vals[2] = (vals[0] * (64 - w_s2) + vals[3] * w_s2 + 32) >> 6;
			}

			uint64_t trial_alpha_err = 0;

			int trial_alpha_selectors[16];
#if BASISU_BC7E_HAS_SSE41 || BASISU_BC7E_HAS_NEON
			if (use_k3_simd)
			{
#if BASISU_BC7E_HAS_SSE41
				bc7e_inc_disp(g_disp_k3_sse41);
				__m128i sels_u8;
				trial_alpha_err = simd_detail::k3_eval_alpha16_sse41(k3_a16, vals, num_alpha_vals, pParams->m_weights[3], sels_u8);
				if ((pass == 0) || (trial_alpha_err < best_alpha_err))
					simd_detail::k3_unpack_sels16_sse41(sels_u8, trial_alpha_selectors);
#elif BASISU_BC7E_HAS_NEON
				bc7e_inc_disp(g_disp_k3_neon);
				uint8x16_t sels_u8;
				trial_alpha_err = simd_detail::k3_eval_alpha16_neon(k3_a16, vals, num_alpha_vals, pParams->m_weights[3], sels_u8);
				if ((pass == 0) || (trial_alpha_err < best_alpha_err))
					simd_detail::k3_unpack_sels16_neon(sels_u8, trial_alpha_selectors);
#endif
			}
			else
#endif
			{
				(void)num_alpha_vals;
				bc7e_inc_disp(g_disp_k3_scalar);
				for ( uint32_t i = 0; i < 16; i++)
				{
					const int32_t a = pPixels[i].m_c[3];

					int s = 0;
					int32_t be = iabs32(a - vals[0]);

					int e = iabs32(a - vals[1]); if (e < be) { be = e; s = 1; }
					e = iabs32(a - vals[2]); if (e < be) { be = e; s = 2; }
					e = iabs32(a - vals[3]); if (e < be) { be = e; s = 3; }

					if (index_selector == 0)
					{
						e = iabs32(a - vals[4]); if (e < be) { be = e; s = 4; }
						e = iabs32(a - vals[5]); if (e < be) { be = e; s = 5; }
						e = iabs32(a - vals[6]); if (e < be) { be = e; s = 6; }
						e = iabs32(a - vals[7]); if (e < be) { be = e; s = 7; }
					}

					trial_alpha_err += (be * be) * pParams->m_weights[3];

					trial_alpha_selectors[i] = s;
				}
			}

			if (trial_alpha_err < best_alpha_err)
			{
				best_alpha_err = trial_alpha_err;
				best_la = la;
				best_ha = ha;
				for ( uint32_t i = 0; i < 16; i++)
					best_alpha_selectors[i] = trial_alpha_selectors[i];
			}

			if (pass == 0) 
			{
				float xl, xh;
				compute_least_squares_endpoints_a(16, trial_alpha_selectors, index_selector ? (const vec4F * )&g_bc7_weights2x[0] : (const vec4F * )&g_bc7_weights3x[0], &xl, &xh, pPixels);
				if (xl > xh)
					swapf(&xl, &xh);
				la = clampi((int)floorf(xl * (63.0f / 255.0f) + .5f), 0, 63);
				ha = clampi((int)floorf(xh * (63.0f / 255.0f) + .5f), 0, 63);
			}
						
		} // pass

		if (pComp_params->m_uber_level > 0)
		{
			const  int D = min((int)pComp_params->m_uber_level, 3);
			for ( int ld = -D; ld <= D; ld++)
			{
				for ( int hd = -D; hd <= D; hd++)
				{
					la = clamp((int)best_la + ld, 0, 63);
					ha = clamp((int)best_ha + hd, 0, 63);
					
					int32_t vals[8];

					if (index_selector == 0)
					{
						vals[0] = (la << 2) | (la >> 4);
						vals[7] = (ha << 2) | (ha >> 4);

						for ( uint32_t i = 1; i < 7; i++)
							vals[i] = (vals[0] * (64 - g_bc7_weights3[i]) + vals[7] * g_bc7_weights3[i] + 32) >> 6;
					}
					else
					{
						vals[0] = (la << 2) | (la >> 4);
						vals[3] = (ha << 2) | (ha >> 4);

						const  int32_t w_s1 = 21, w_s2 = 43;
						vals[1] = (vals[0] * (64 - w_s1) + vals[3] * w_s1 + 32) >> 6;
						vals[2] = (vals[0] * (64 - w_s2) + vals[3] * w_s2 + 32) >> 6;
					}

					uint64_t trial_alpha_err = 0;

					int trial_alpha_selectors[16];
#if BASISU_BC7E_HAS_SSE41 || BASISU_BC7E_HAS_NEON
					if (use_k3_simd)
					{
#if BASISU_BC7E_HAS_SSE41
						bc7e_inc_disp(g_disp_k3_sse41);
						__m128i sels_u8;
						trial_alpha_err = simd_detail::k3_eval_alpha16_sse41(k3_a16, vals, num_alpha_vals, pParams->m_weights[3], sels_u8);
						if (trial_alpha_err < best_alpha_err)
							simd_detail::k3_unpack_sels16_sse41(sels_u8, trial_alpha_selectors);
#elif BASISU_BC7E_HAS_NEON
						bc7e_inc_disp(g_disp_k3_neon);
						uint8x16_t sels_u8;
						trial_alpha_err = simd_detail::k3_eval_alpha16_neon(k3_a16, vals, num_alpha_vals, pParams->m_weights[3], sels_u8);
						if (trial_alpha_err < best_alpha_err)
							simd_detail::k3_unpack_sels16_neon(sels_u8, trial_alpha_selectors);
#endif
					}
					else
#endif
					{
						bc7e_inc_disp(g_disp_k3_scalar);
						for ( uint32_t i = 0; i < 16; i++)
						{
							const int32_t a = pPixels[i].m_c[3];

							int s = 0;
							int32_t be = iabs32(a - vals[0]);

							int e = iabs32(a - vals[1]); if (e < be) { be = e; s = 1; }
							e = iabs32(a - vals[2]); if (e < be) { be = e; s = 2; }
							e = iabs32(a - vals[3]); if (e < be) { be = e; s = 3; }

							if (index_selector == 0)
							{
								e = iabs32(a - vals[4]); if (e < be) { be = e; s = 4; }
								e = iabs32(a - vals[5]); if (e < be) { be = e; s = 5; }
								e = iabs32(a - vals[6]); if (e < be) { be = e; s = 6; }
								e = iabs32(a - vals[7]); if (e < be) { be = e; s = 7; }
							}

							trial_alpha_err += (be * be) * pParams->m_weights[3];

							trial_alpha_selectors[i] = s;
						}
					}

					if (trial_alpha_err < best_alpha_err)
					{
						best_alpha_err = trial_alpha_err;
						best_la = la;
						best_ha = ha;
						for ( uint32_t i = 0; i < 16; i++)
							best_alpha_selectors[i] = trial_alpha_selectors[i];
					}
				
				} // hd

			} // ld
		}

		trial_err += best_alpha_err;

		if (trial_err < *pMode4_err)
		{
			*pMode4_err = trial_err;

			pOpt_results4->m_mode = 4;
			pOpt_results4->m_index_selector = index_selector;
			pOpt_results4->m_rotation = 0;
			pOpt_results4->m_partition = 0;
			pOpt_results4->m_used_lut = results.m_used_lut;

			pOpt_results4->m_low[0] = results.m_low_endpoint;
			pOpt_results4->m_high[0] = results.m_high_endpoint;
			pOpt_results4->m_low[0].m_c[3] = best_la;
			pOpt_results4->m_high[0].m_c[3] = best_ha;

			for ( uint32_t i = 0; i < 16; i++)
				pOpt_results4->m_selectors[i] = selectors[i];

			for ( uint32_t i = 0; i < 16; i++)
				pOpt_results4->m_alpha_selectors[i] = best_alpha_selectors[i];
		}

	} // index_selector
}

static void handle_alpha_block_mode5(const  color_quad_i * pPixels, const  bc7e_compress_block_params * pComp_params,  color_cell_compressor_params * pParams, uint32_t lo_a, uint32_t hi_a, 
	 bc7_optimization_results * pOpt_results5,  uint64_t * pMode5_err)
{
	pParams->m_pSelector_weights = g_bc7_weights2;
	pParams->m_pSelector_weightsx = (const vec4F * )&g_bc7_weights2x[0];
	pParams->m_num_selector_weights = 4;

	pParams->m_comp_bits = 7;
	pParams->m_has_alpha = false;
	pParams->m_has_pbits = false;
	pParams->m_endpoints_share_pbit = false;				
	
	pParams->m_perceptual = pComp_params->m_perceptual;
		
	color_cell_compressor_results results5;
	results5.m_pSelectors = pOpt_results5->m_selectors;

	int selectors_temp[16];
	results5.m_pSelectors_temp = selectors_temp;

	*pMode5_err = color_cell_compression(5, pParams, &results5, pComp_params, 16, pPixels, true);
	assert(*pMode5_err == results5.m_best_overall_err);

	pOpt_results5->m_low[0] = results5.m_low_endpoint;
	pOpt_results5->m_high[0] = results5.m_high_endpoint;

	cif (lo_a == hi_a)
	{
		pOpt_results5->m_low[0].m_c[3] = lo_a;
		pOpt_results5->m_high[0].m_c[3] = hi_a;
		for ( uint32_t i = 0; i < 16; i++)
			pOpt_results5->m_alpha_selectors[i] = 0;
	}
	else
	{
		uint64_t mode5_alpha_err = UINT64_MAX;
#if BASISU_BC7E_HAS_SSE41 || BASISU_BC7E_HAS_NEON
		// Guard weight_a <= 66051u so scalar's 32-bit (be * be) * weight_a cannot wrap mod 2^32.
		const bool use_k3_simd = (bc7e_get_active_simd_backend() != bc7e_simd_backend::cScalar) && (pParams->m_weights[3] <= 66051u);
#if BASISU_BC7E_HAS_SSE41
		const __m128i k3_a16 = use_k3_simd ? simd_detail::k3_pack_alpha16_sse41(&pPixels[0].m_c[0]) : _mm_setzero_si128();
#elif BASISU_BC7E_HAS_NEON
		const uint8x16_t k3_a16 = use_k3_simd ? simd_detail::k3_pack_alpha16_neon(&pPixels[0].m_c[0]) : vdupq_n_u8(0);
#endif
#endif

		for ( uint32_t pass = 0; pass < 2; pass++)
		{
			int32_t vals[4];
			vals[0] = lo_a;
			vals[3] = hi_a;

			const  int32_t w_s1 = 21, w_s2 = 43;
			vals[1] = (vals[0] * (64 - w_s1) + vals[3] * w_s1 + 32) >> 6;
			vals[2] = (vals[0] * (64 - w_s2) + vals[3] * w_s2 + 32) >> 6;

			int trial_alpha_selectors[16];

			uint64_t trial_alpha_err = 0;
#if BASISU_BC7E_HAS_SSE41 || BASISU_BC7E_HAS_NEON
			if (use_k3_simd)
			{
#if BASISU_BC7E_HAS_SSE41
				bc7e_inc_disp(g_disp_k3_sse41);
				__m128i sels_u8;
				trial_alpha_err = simd_detail::k3_eval_alpha16_sse41(k3_a16, vals, 4u, pParams->m_weights[3], sels_u8);
				if ((!pass) || (trial_alpha_err < mode5_alpha_err))
					simd_detail::k3_unpack_sels16_sse41(sels_u8, trial_alpha_selectors);
#elif BASISU_BC7E_HAS_NEON
				bc7e_inc_disp(g_disp_k3_neon);
				uint8x16_t sels_u8;
				trial_alpha_err = simd_detail::k3_eval_alpha16_neon(k3_a16, vals, 4u, pParams->m_weights[3], sels_u8);
				if ((!pass) || (trial_alpha_err < mode5_alpha_err))
					simd_detail::k3_unpack_sels16_neon(sels_u8, trial_alpha_selectors);
#endif
			}
			else
#endif
			{
				bc7e_inc_disp(g_disp_k3_scalar);
				for ( uint32_t i = 0; i < 16; i++)
				{
					const int32_t a = pPixels[i].m_c[3];

					int s = 0;
					int32_t be = iabs32(a - vals[0]);
					int e = iabs32(a - vals[1]); if (e < be) { be = e; s = 1; }
					e = iabs32(a - vals[2]); if (e < be) { be = e; s = 2; }
					e = iabs32(a - vals[3]); if (e < be) { be = e; s = 3; }

					trial_alpha_selectors[i] = s;

					trial_alpha_err += (be * be) * pParams->m_weights[3];
				}
			}

			if (trial_alpha_err < mode5_alpha_err)
			{
				mode5_alpha_err = trial_alpha_err;
				pOpt_results5->m_low[0].m_c[3] = lo_a;
				pOpt_results5->m_high[0].m_c[3] = hi_a;
				for ( uint32_t i = 0; i < 16; i++)
					pOpt_results5->m_alpha_selectors[i] = trial_alpha_selectors[i];
			}

			if (!pass)
			{
				float xl, xh;
				compute_least_squares_endpoints_a(16, trial_alpha_selectors, (const vec4F * )&g_bc7_weights2x[0], &xl, &xh, pPixels);

				uint32_t new_lo_a = clampi((int)floorf(xl + .5f), 0, 255);
				uint32_t new_hi_a = clampi((int)floorf(xh + .5f), 0, 255);
				if (new_lo_a > new_hi_a)
					swapu(&new_lo_a, &new_hi_a);

				if ((new_lo_a == lo_a) && (new_hi_a == hi_a))
					break;

				lo_a = new_lo_a;
				hi_a = new_hi_a;
			}
		}

		if (pComp_params->m_uber_level > 0)
		{
			const  int D = min((int)pComp_params->m_uber_level, 3);
			for ( int ld = -D; ld <= D; ld++)
			{
				for ( int hd = -D; hd <= D; hd++)
				{
					lo_a = clamp((int)pOpt_results5->m_low[0].m_c[3] + ld, 0, 255);
					hi_a = clamp((int)pOpt_results5->m_high[0].m_c[3] + hd, 0, 255);
					
					int32_t vals[4];
					vals[0] = lo_a;
					vals[3] = hi_a;

					const  int32_t w_s1 = 21, w_s2 = 43;
					vals[1] = (vals[0] * (64 - w_s1) + vals[3] * w_s1 + 32) >> 6;
					vals[2] = (vals[0] * (64 - w_s2) + vals[3] * w_s2 + 32) >> 6;

					int trial_alpha_selectors[16];

					uint64_t trial_alpha_err = 0;
#if BASISU_BC7E_HAS_SSE41 || BASISU_BC7E_HAS_NEON
					if (use_k3_simd)
					{
#if BASISU_BC7E_HAS_SSE41
						bc7e_inc_disp(g_disp_k3_sse41);
						__m128i sels_u8;
						trial_alpha_err = simd_detail::k3_eval_alpha16_sse41(k3_a16, vals, 4u, pParams->m_weights[3], sels_u8);
						if (trial_alpha_err < mode5_alpha_err)
							simd_detail::k3_unpack_sels16_sse41(sels_u8, trial_alpha_selectors);
#elif BASISU_BC7E_HAS_NEON
						bc7e_inc_disp(g_disp_k3_neon);
						uint8x16_t sels_u8;
						trial_alpha_err = simd_detail::k3_eval_alpha16_neon(k3_a16, vals, 4u, pParams->m_weights[3], sels_u8);
						if (trial_alpha_err < mode5_alpha_err)
							simd_detail::k3_unpack_sels16_neon(sels_u8, trial_alpha_selectors);
#endif
					}
					else
#endif
					{
						bc7e_inc_disp(g_disp_k3_scalar);
						for ( uint32_t i = 0; i < 16; i++)
						{
							const int32_t a = pPixels[i].m_c[3];

							int s = 0;
							int32_t be = iabs32(a - vals[0]);
							int e = iabs32(a - vals[1]); if (e < be) { be = e; s = 1; }
							e = iabs32(a - vals[2]); if (e < be) { be = e; s = 2; }
							e = iabs32(a - vals[3]); if (e < be) { be = e; s = 3; }

							trial_alpha_selectors[i] = s;

							trial_alpha_err += (be * be) * pParams->m_weights[3];
						}
					}

					if (trial_alpha_err < mode5_alpha_err)
					{
						mode5_alpha_err = trial_alpha_err;
						pOpt_results5->m_low[0].m_c[3] = lo_a;
						pOpt_results5->m_high[0].m_c[3] = hi_a;
						for ( uint32_t i = 0; i < 16; i++)
							pOpt_results5->m_alpha_selectors[i] = trial_alpha_selectors[i];
					}
				
				} // hd

			} // ld
		}

		*pMode5_err += mode5_alpha_err;
	}

	pOpt_results5->m_mode = 5;
	pOpt_results5->m_index_selector = 0;
	pOpt_results5->m_rotation = 0;
	pOpt_results5->m_partition = 0;
	pOpt_results5->m_used_lut = results5.m_used_lut;
}

static void handle_alpha_block(void * pBlock, const  color_quad_i * pPixels, const  bc7e_compress_block_params * pComp_params,  color_cell_compressor_params * pParams, uint32_t lo_a, uint32_t hi_a, int forced_partition = -1, uint64_t* pBest_err = nullptr, bool* pUsed_lut = nullptr)
{
	pParams->m_perceptual = pComp_params->m_perceptual;

	bc7_optimization_results opt_results = {};
	
	uint64_t best_err = UINT64_MAX;
		
	// Mode 4
	if (pComp_params->m_alpha_settings.m_use_mode4)
	{
		 color_cell_compressor_params params4 = *pParams;

		const  int num_rotations = (pComp_params->m_perceptual || (!pComp_params->m_alpha_settings.m_use_mode4_rotation)) ? 1 : 4;
		for ( uint32_t rotation = 0; rotation < (uint32_t)num_rotations; rotation++)
		{
			if ((pComp_params->m_mode4_rotation_mask & (1 << rotation)) == 0)
				continue;

			memcpy(params4.m_weights, pParams->m_weights, sizeof(params4.m_weights));
			if (rotation)
				swapu(&params4.m_weights[rotation - 1], &params4.m_weights[3]);
							
			color_quad_i rot_pixels[16];
			const  color_quad_i * pTrial_pixels = pPixels;
			uint32_t trial_lo_a = lo_a, trial_hi_a = hi_a;
			if (rotation)
			{
				trial_lo_a = 255;
				trial_hi_a = 0;

				for ( uint32_t i = 0; i < 16; i++)
				{
					color_quad_i c = pPixels[i];
					swapi(&c.m_c[3], &c.m_c[rotation - 1]);
					rot_pixels[i] = c;

					trial_lo_a = minimumu(trial_lo_a, c.m_c[3]);
					trial_hi_a = maximumu(trial_hi_a, c.m_c[3]);
				}

				pTrial_pixels = rot_pixels;
			}

			bc7_optimization_results trial_opt_results4 = {};

			uint64_t trial_mode4_err = best_err;

			handle_alpha_block_mode4(pTrial_pixels, pComp_params, &params4, trial_lo_a, trial_hi_a, &trial_opt_results4, &trial_mode4_err);

			if (trial_mode4_err < best_err)
			{
				best_err = trial_mode4_err;

				opt_results.m_mode = 4;
				opt_results.m_index_selector = trial_opt_results4.m_index_selector;
				opt_results.m_rotation = rotation;
				opt_results.m_partition = 0;
				opt_results.m_used_lut = trial_opt_results4.m_used_lut;

				opt_results.m_low[0] = trial_opt_results4.m_low[0];
				opt_results.m_high[0] = trial_opt_results4.m_high[0];

				for ( uint32_t i = 0; i < 16; i++)
					opt_results.m_selectors[i] = trial_opt_results4.m_selectors[i];
				
				for ( uint32_t i = 0; i < 16; i++)
					opt_results.m_alpha_selectors[i] = trial_opt_results4.m_alpha_selectors[i];
			}
		} // rotation
	}
	
	// Mode 6
	if (pComp_params->m_alpha_settings.m_use_mode6)
	{
		 color_cell_compressor_params params6 = *pParams;

		params6.m_weights[0] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[0];
		params6.m_weights[1] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[1];
		params6.m_weights[2] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[2];
		params6.m_weights[3] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[3];

		color_cell_compressor_results results6;
		
		params6.m_pSelector_weights = g_bc7_weights4;
		params6.m_pSelector_weightsx = (const vec4F *)&g_bc7_weights4x[0];
		params6.m_num_selector_weights = 16;

		params6.m_comp_bits = 7;
		params6.m_has_pbits = true;
		params6.m_endpoints_share_pbit = false;
		params6.m_has_alpha = true;
				
		int selectors[16];
		results6.m_pSelectors = selectors;

		int selectors_temp[16];
		results6.m_pSelectors_temp = selectors_temp;
				
		uint64_t mode6_err = color_cell_compression(6, &params6, &results6, pComp_params, 16, pPixels, true);
		assert(mode6_err == results6.m_best_overall_err);
		
		if (mode6_err < best_err)
		{
			best_err = mode6_err;

			opt_results.m_mode = 6;
			opt_results.m_index_selector = 0;
			opt_results.m_rotation = 0;
			opt_results.m_partition = 0;

			opt_results.m_low[0] = results6.m_low_endpoint;
			opt_results.m_high[0] = results6.m_high_endpoint;

			opt_results.m_pbits[0][0] = results6.m_pbits[0];
			opt_results.m_pbits[0][1] = results6.m_pbits[1];
			opt_results.m_used_lut = results6.m_used_lut;

			for ( int i = 0; i < 16; i++)
				opt_results.m_selectors[i] = selectors[i];
		}
	}

	// Mode 5
	if (pComp_params->m_alpha_settings.m_use_mode5)
	{
		 color_cell_compressor_params params5 = *pParams;

		const  int num_rotations = (pComp_params->m_perceptual || (!pComp_params->m_alpha_settings.m_use_mode5_rotation)) ? 1 : 4;
		for ( uint32_t rotation = 0; rotation < (uint32_t)num_rotations; rotation++)
		{
			if ((pComp_params->m_mode5_rotation_mask & (1 << rotation)) == 0)
				continue;

			memcpy(params5.m_weights, pParams->m_weights, sizeof(params5.m_weights));
			if (rotation)
				swapu(&params5.m_weights[rotation - 1], &params5.m_weights[3]);

			color_quad_i rot_pixels[16];
			const  color_quad_i * pTrial_pixels = pPixels;
			uint32_t trial_lo_a = lo_a, trial_hi_a = hi_a;
			if (rotation)
			{
				trial_lo_a = 255;
				trial_hi_a = 0;

				for ( uint32_t i = 0; i < 16; i++)
				{
					color_quad_i c = pPixels[i];
					swapi(&c.m_c[3], &c.m_c[rotation - 1]);
					rot_pixels[i] = c;

					trial_lo_a = minimumu(trial_lo_a, c.m_c[3]);
					trial_hi_a = maximumu(trial_hi_a, c.m_c[3]);
				}

				pTrial_pixels = rot_pixels;
			}

			bc7_optimization_results trial_opt_results5 = {};

			uint64_t trial_mode5_err = 0;

			handle_alpha_block_mode5(pTrial_pixels, pComp_params, &params5, trial_lo_a, trial_hi_a, &trial_opt_results5, &trial_mode5_err);

			if (trial_mode5_err < best_err)
			{
				best_err = trial_mode5_err;

				opt_results = trial_opt_results5;
				opt_results.m_rotation = rotation;
			}
		} // rotation
	}

	// Mode 7
	if (pComp_params->m_alpha_settings.m_use_mode7)
	{
		solution solutions[BC7E_MAX_PARTITIONS7];
		 uint32_t num_solutions;
		if (forced_partition >= 0)
		{
			solutions[0].m_index = forced_partition;
			num_solutions = 1;
		}
		else
			num_solutions = estimate_partition_list(7, pPixels, pComp_params, solutions, pComp_params->m_alpha_settings.m_max_mode7_partitions_to_try);

		 color_cell_compressor_params params7 = *pParams;
		
		params7.m_weights[0] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[0];
		params7.m_weights[1] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[1];
		params7.m_weights[2] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[2];
		params7.m_weights[3] *= pComp_params->m_alpha_settings.m_mode67_error_weight_mul[3];
		
		params7.m_pSelector_weights = g_bc7_weights2;
		params7.m_pSelector_weightsx = (const vec4F *)&g_bc7_weights2x[0];
		params7.m_num_selector_weights = 4;

		params7.m_comp_bits = 5;
		params7.m_has_pbits = true;
		params7.m_endpoints_share_pbit = false;
				
		params7.m_has_alpha = true;

		int selectors_temp[16];

		const  bool disable_faster_part_selection = false;

		for ( uint32_t solution_index = 0; solution_index < num_solutions; solution_index++)
		{
			const uint32_t trial_partition = solutions[solution_index].m_index;
			assert(trial_partition < 64);

			const int *pPartition = &g_bc7_partition2[trial_partition * 16];

			color_quad_i subset_colors[2][16];

			uint32_t subset_total_colors7[2];
			subset_total_colors7[0] = 0;
			subset_total_colors7[1] = 0;
			 
			int subset_pixel_index7[2][16];
			int subset_selectors7[2][16];
			color_cell_compressor_results subset_results7[2];

			for ( uint32_t idx = 0; idx < 16; idx++)
			{
				const uint32_t p = pPartition[idx];
				assert(p < 2);

				subset_colors[p][subset_total_colors7[p]] = pPixels[idx];
				subset_pixel_index7[p][subset_total_colors7[p]] = idx;
				subset_total_colors7[p]++;
			}

			uint64_t trial_err = 0;
			for ( uint32_t subset = 0; subset < 2; subset++)
			{
				 color_cell_compressor_results * pResults = &subset_results7[subset];

				pResults->m_pSelectors = &subset_selectors7[subset][0];
				pResults->m_pSelectors_temp = selectors_temp;

				uint64_t err = color_cell_compression(7, &params7, pResults, pComp_params, subset_total_colors7[subset], &subset_colors[subset][0], (num_solutions <= 2) || disable_faster_part_selection);
				assert(err == pResults->m_best_overall_err);

				trial_err += err;
				if (trial_err > best_err)
					break;
			} // subset

			if (trial_err < best_err)
			{
				best_err = trial_err;
										
				opt_results.m_mode = 7;
				opt_results.m_index_selector = 0;
				opt_results.m_rotation = 0;
				opt_results.m_partition = trial_partition;

				for ( uint32_t subset = 0; subset < 2; subset++)
				{
					for ( uint32_t i = 0; i < subset_total_colors7[subset]; i++)
					{
						const uint32_t pixel_index = subset_pixel_index7[subset][i];

						opt_results.m_selectors[pixel_index] = subset_selectors7[subset][i];
					}

					opt_results.m_low[subset] = subset_results7[subset].m_low_endpoint;
					opt_results.m_high[subset] = subset_results7[subset].m_high_endpoint;

					opt_results.m_pbits[subset][0] = subset_results7[subset].m_pbits[0];
					opt_results.m_pbits[subset][1] = subset_results7[subset].m_pbits[1];
				}
				opt_results.m_used_lut = subset_results7[0].m_used_lut || subset_results7[1].m_used_lut;
			}

		} // solution_index

		if ((num_solutions > 2) && (opt_results.m_mode == 7) && (!disable_faster_part_selection))
		{
			const uint32_t trial_partition = opt_results.m_partition;
			assert(trial_partition < 64);

			const int *pPartition = &g_bc7_partition2[trial_partition * 16];

			color_quad_i subset_colors[2][16];

			uint32_t subset_total_colors7[2];
			subset_total_colors7[0] = 0;
			subset_total_colors7[1] = 0;
			 
			int subset_pixel_index7[2][16];
			int subset_selectors7[2][16];
			color_cell_compressor_results subset_results7[2];

			for ( uint32_t idx = 0; idx < 16; idx++)
			{
				const uint32_t p = pPartition[idx];
				assert(p < 2);

				subset_colors[p][subset_total_colors7[p]] = pPixels[idx];
				subset_pixel_index7[p][subset_total_colors7[p]] = idx;
				subset_total_colors7[p]++;
			}

			uint64_t trial_err = 0;
			for ( uint32_t subset = 0; subset < 2; subset++)
			{
				 color_cell_compressor_results * pResults = &subset_results7[subset];

				pResults->m_pSelectors = &subset_selectors7[subset][0];
				pResults->m_pSelectors_temp = selectors_temp;

				uint64_t err = color_cell_compression(7, &params7, pResults, pComp_params, subset_total_colors7[subset], &subset_colors[subset][0], true);
				assert(err == pResults->m_best_overall_err);

				trial_err += err;
				if (trial_err > best_err)
					break;
			} // subset

			if (trial_err < best_err)
			{
				best_err = trial_err;
										
				for ( uint32_t subset = 0; subset < 2; subset++)
				{
					for ( uint32_t i = 0; i < subset_total_colors7[subset]; i++)
					{
						const uint32_t pixel_index = subset_pixel_index7[subset][i];

						opt_results.m_selectors[pixel_index] = subset_selectors7[subset][i];
					}

					opt_results.m_low[subset] = subset_results7[subset].m_low_endpoint;
					opt_results.m_high[subset] = subset_results7[subset].m_high_endpoint;

					opt_results.m_pbits[subset][0] = subset_results7[subset].m_pbits[0];
					opt_results.m_pbits[subset][1] = subset_results7[subset].m_pbits[1];
				}
				opt_results.m_used_lut = subset_results7[0].m_used_lut || subset_results7[1].m_used_lut;
			}
		}
	}

	if (pBest_err) *pBest_err = best_err;
	if (pUsed_lut) *pUsed_lut = opt_results.m_used_lut;
	encode_bc7_block(pBlock, &opt_results);
}

// Exact opaque alpha (m_opaque_settings.m_exact_opaque_alpha): for a mode 4/5 trial with a non-zero rotation on an
// opaque block, A is coded in color channel (rotation - 1). Returns true if both endpoints of that channel are the
// channel's maximum (max_val: 31 for mode 4's 5-bit, 127 for mode 5's 7-bit color), i.e. every texel decodes A = 255.
static inline bool rotated_alpha_is_opaque(const bc7_optimization_results* pResults, uint32_t rotation, int max_val)
{
	assert((rotation >= 1) && (rotation <= 3));
	return (pResults->m_low[0].m_c[rotation - 1] == max_val) && (pResults->m_high[0].m_c[rotation - 1] == max_val);
}

static void handle_opaque_block(void * pBlock, const  color_quad_i * pPixels, const  bc7e_compress_block_params * pComp_params,  color_cell_compressor_params * pParams, int forced_partition = -1, uint64_t* pBest_err = nullptr, bool* pUsed_lut = nullptr)
{
	int selectors_temp[16];
		
	bc7_optimization_results opt_results = {};
		
	uint64_t best_err = UINT64_MAX;

	// Mode 6
	if (pComp_params->m_opaque_settings.m_use_mode[6])
	{
		pParams->m_pSelector_weights = g_bc7_weights4;
		pParams->m_pSelector_weightsx = (const vec4F * )&g_bc7_weights4x[0];
		pParams->m_num_selector_weights = 16;

		pParams->m_comp_bits = 7;
		pParams->m_has_pbits = true;
		pParams->m_endpoints_share_pbit = false;

		pParams->m_perceptual = pComp_params->m_perceptual;
				
		color_cell_compressor_results results6;						
		results6.m_pSelectors = opt_results.m_selectors;
		results6.m_pSelectors_temp = selectors_temp;

		// Exact opaque alpha: mode 6's p-bits are shared with A, so force them to 1 (A = 255) for this search only.
		pParams->m_force_pbits_1 = pComp_params->m_opaque_settings.m_exact_opaque_alpha;
		best_err = color_cell_compression(6, pParams, &results6, pComp_params, 16, pPixels, true);
		pParams->m_force_pbits_1 = false;
						
		opt_results.m_mode = 6;
		opt_results.m_index_selector = 0;
		opt_results.m_rotation = 0;
		opt_results.m_partition = 0;
		opt_results.m_used_lut = results6.m_used_lut;

		opt_results.m_low[0] = results6.m_low_endpoint;
		opt_results.m_high[0] = results6.m_high_endpoint;

		opt_results.m_pbits[0][0] = results6.m_pbits[0];
		opt_results.m_pbits[0][1] = results6.m_pbits[1];
	}

	solution solutions2[BC7E_MAX_PARTITIONS3];
	 uint32_t num_solutions2 = 0;
	if (pComp_params->m_opaque_settings.m_use_mode[1] || pComp_params->m_opaque_settings.m_use_mode[3])
	{
		if (forced_partition >= 0)
		{
			solutions2[0].m_index = forced_partition;
			num_solutions2 = 1;
		}
		// Note: hardcodes mode 1 (m_max_partitions_mode[1], 3-bit estimator) for Mode 1+3 shared partition selection;
		// if Mode 1 is ever disabled while Mode 3 is enabled, pass 3 instead (not used in current presets).
		else if (pComp_params->m_opaque_settings.m_max_mode13_partitions_to_try == 1)
		{
			solutions2[0].m_index = estimate_partition(1, pPixels, pComp_params);
			num_solutions2 = 1;
		}
		else
		{
			num_solutions2 = estimate_partition_list(1, pPixels, pComp_params, solutions2, pComp_params->m_opaque_settings.m_max_mode13_partitions_to_try);
		}
	}
		
	const  bool disable_faster_part_selection = false;
								
	// Mode 1
	if (pComp_params->m_opaque_settings.m_use_mode[1])
	{
		pParams->m_pSelector_weights = g_bc7_weights3;
		pParams->m_pSelector_weightsx = (const vec4F *)&g_bc7_weights3x[0];
		pParams->m_num_selector_weights = 8;

		pParams->m_comp_bits = 6;
		pParams->m_has_pbits = true;
		pParams->m_endpoints_share_pbit = true;

		pParams->m_perceptual = pComp_params->m_perceptual;

		for ( uint32_t solution_index = 0; solution_index < num_solutions2; solution_index++)
		{
			const uint32_t trial_partition = solutions2[solution_index].m_index;
			assert(trial_partition < 64);

			const int *pPartition = &g_bc7_partition2[trial_partition * 16];
						
			color_quad_i subset_colors[2][16];

			uint32_t subset_total_colors1[2];
			subset_total_colors1[0] = 0;
			subset_total_colors1[1] = 0;
				
			int subset_pixel_index1[2][16];
			int subset_selectors1[2][16];
			color_cell_compressor_results subset_results1[2];

			for ( uint32_t idx = 0; idx < 16; idx++)
			{
				const uint32_t p = pPartition[idx];
				assert(p < 2);

				subset_colors[p][subset_total_colors1[p]] = pPixels[idx];
				subset_pixel_index1[p][subset_total_colors1[p]] = idx;
				subset_total_colors1[p]++;
			}
								
			uint64_t trial_err = 0;
			for ( uint32_t subset = 0; subset < 2; subset++)
			{
				 color_cell_compressor_results * pResults = &subset_results1[subset];

				pResults->m_pSelectors = &subset_selectors1[subset][0];
				pResults->m_pSelectors_temp = selectors_temp;

				uint64_t err = color_cell_compression(1, pParams, pResults, pComp_params, subset_total_colors1[subset], &subset_colors[subset][0], (num_solutions2 <= 2) || disable_faster_part_selection);
				assert(err == pResults->m_best_overall_err);

				trial_err += err;
				if (trial_err > best_err)
					break;
					
			} // subset

			if (trial_err < best_err)
			{
				best_err = trial_err;

				opt_results.m_mode = 1;
				opt_results.m_index_selector = 0;
				opt_results.m_rotation = 0;
				opt_results.m_partition = trial_partition;
				opt_results.m_used_lut = subset_results1[0].m_used_lut || subset_results1[1].m_used_lut;

				for ( uint32_t subset = 0; subset < 2; subset++)
				{
					for ( uint32_t i = 0; i < subset_total_colors1[subset]; i++)
					{
						const uint32_t pixel_index = subset_pixel_index1[subset][i];

						opt_results.m_selectors[pixel_index] = subset_selectors1[subset][i];
					}

					opt_results.m_low[subset] = subset_results1[subset].m_low_endpoint;
					opt_results.m_high[subset] = subset_results1[subset].m_high_endpoint;

					opt_results.m_pbits[subset][0] = subset_results1[subset].m_pbits[0];
				}
			}
		}

		if ((num_solutions2 > 2) && (opt_results.m_mode == 1) && (!disable_faster_part_selection))
		{
			const uint32_t trial_partition = opt_results.m_partition;
			assert(trial_partition < 64);

			const int *pPartition = &g_bc7_partition2[trial_partition * 16];
						
			color_quad_i subset_colors[2][16];

			uint32_t subset_total_colors1[2];
			subset_total_colors1[0] = 0;
			subset_total_colors1[1] = 0;
				
			int subset_pixel_index1[2][16];
			int subset_selectors1[2][16];
			color_cell_compressor_results subset_results1[2];

			for ( uint32_t idx = 0; idx < 16; idx++)
			{
				const uint32_t p = pPartition[idx];
				assert(p < 2);

				subset_colors[p][subset_total_colors1[p]] = pPixels[idx];
				subset_pixel_index1[p][subset_total_colors1[p]] = idx;
				subset_total_colors1[p]++;
			}
								
			uint64_t trial_err = 0;
			for ( uint32_t subset = 0; subset < 2; subset++)
			{
				 color_cell_compressor_results * pResults = &subset_results1[subset];

				pResults->m_pSelectors = &subset_selectors1[subset][0];
				pResults->m_pSelectors_temp = selectors_temp;

				uint64_t err = color_cell_compression(1, pParams, pResults, pComp_params, subset_total_colors1[subset], &subset_colors[subset][0], true);
				assert(err == pResults->m_best_overall_err);

				trial_err += err;
				if (trial_err > best_err)
					break;
					
			} // subset

			if (trial_err < best_err)
			{
				best_err = trial_err;
				opt_results.m_used_lut = subset_results1[0].m_used_lut || subset_results1[1].m_used_lut;

				for ( uint32_t subset = 0; subset < 2; subset++)
				{
					for ( uint32_t i = 0; i < subset_total_colors1[subset]; i++)
					{
						const uint32_t pixel_index = subset_pixel_index1[subset][i];
						opt_results.m_selectors[pixel_index] = subset_selectors1[subset][i];
					}

					opt_results.m_low[subset] = subset_results1[subset].m_low_endpoint;
					opt_results.m_high[subset] = subset_results1[subset].m_high_endpoint;

					opt_results.m_pbits[subset][0] = subset_results1[subset].m_pbits[0];
				}
			}
		}
	}
		
	// Mode 0
	if (pComp_params->m_opaque_settings.m_use_mode[0])
	{
		solution solutions3[BC7E_MAX_PARTITIONS0];
		 uint32_t num_solutions3 = 0;
		if (forced_partition >= 0)
		{
			solutions3[0].m_index = forced_partition;
			num_solutions3 = 1;
		}
		else if (pComp_params->m_opaque_settings.m_max_mode0_partitions_to_try == 1)
		{
			solutions3[0].m_index = estimate_partition(0, pPixels, pComp_params);
			num_solutions3 = 1;
		}
		else
		{
			num_solutions3 = estimate_partition_list(0, pPixels, pComp_params, solutions3, pComp_params->m_opaque_settings.m_max_mode0_partitions_to_try);
		}

		pParams->m_pSelector_weights = g_bc7_weights3;
		pParams->m_pSelector_weightsx = (const vec4F *)&g_bc7_weights3x[0];
		pParams->m_num_selector_weights = 8;

		pParams->m_comp_bits = 4;
		pParams->m_has_pbits = true;
		pParams->m_endpoints_share_pbit = false;

		pParams->m_perceptual = pComp_params->m_perceptual;
				
		for ( uint32_t solution_index = 0; solution_index < num_solutions3; solution_index++)
		{
			const uint32_t best_partition0 = solutions3[solution_index].m_index;

			const int *pPartition = &g_bc7_partition3[best_partition0 * 16];

			color_quad_i subset_colors[3][16];
						
			uint32_t subset_total_colors0[3];
			subset_total_colors0[0] = 0;
			subset_total_colors0[1] = 0;
			subset_total_colors0[2] = 0;

			int subset_pixel_index0[3][16];
						
			for ( uint32_t idx = 0; idx < 16; idx++)
			{
				const uint32_t p = pPartition[idx];

				subset_colors[p][subset_total_colors0[p]] = pPixels[idx];
				subset_pixel_index0[p][subset_total_colors0[p]] = idx;
				subset_total_colors0[p]++;
			}
									
			color_cell_compressor_results subset_results0[3];
			int subset_selectors0[3][16];			

			uint64_t mode0_err = 0;
			for ( uint32_t subset = 0; subset < 3; subset++)
			{
				 color_cell_compressor_results * pResults = &subset_results0[subset];

				pResults->m_pSelectors = &subset_selectors0[subset][0];
				pResults->m_pSelectors_temp = selectors_temp;

				uint64_t err = color_cell_compression(0, pParams, pResults, pComp_params, subset_total_colors0[subset], &subset_colors[subset][0], true);
				assert(err == pResults->m_best_overall_err);

				mode0_err += err;
				if (mode0_err > best_err)
					break;
			} // subset

			if (mode0_err < best_err)
			{
				best_err = mode0_err;

				opt_results.m_mode = 0;
				opt_results.m_index_selector = 0;
				opt_results.m_rotation = 0;
				opt_results.m_partition = best_partition0;

				for ( uint32_t subset = 0; subset < 3; subset++)
				{
					for ( uint32_t i = 0; i < subset_total_colors0[subset]; i++)
					{
						const uint32_t pixel_index = subset_pixel_index0[subset][i];

						opt_results.m_selectors[pixel_index] = subset_selectors0[subset][i];
					}

					opt_results.m_low[subset] = subset_results0[subset].m_low_endpoint;
					opt_results.m_high[subset] = subset_results0[subset].m_high_endpoint;

					opt_results.m_pbits[subset][0] = subset_results0[subset].m_pbits[0];
					opt_results.m_pbits[subset][1] = subset_results0[subset].m_pbits[1];
				}
				opt_results.m_used_lut = subset_results0[0].m_used_lut || subset_results0[1].m_used_lut || subset_results0[2].m_used_lut;
			}
		}
	}
		
	// Mode 3
	if (pComp_params->m_opaque_settings.m_use_mode[3])
	{
		pParams->m_pSelector_weights = g_bc7_weights2;
		pParams->m_pSelector_weightsx = (const vec4F *)&g_bc7_weights2x[0];
		pParams->m_num_selector_weights = 4;

		pParams->m_comp_bits = 7;
		pParams->m_has_pbits = true;
		pParams->m_endpoints_share_pbit = false;

		pParams->m_perceptual = pComp_params->m_perceptual;

		for ( uint32_t solution_index = 0; solution_index < num_solutions2; solution_index++)
		{
			const uint32_t trial_partition = solutions2[solution_index].m_index;
			assert(trial_partition < 64);

			const int *pPartition = &g_bc7_partition2[trial_partition * 16];

			color_quad_i subset_colors[2][16];

			uint32_t subset_total_colors3[2];
			subset_total_colors3[0] = 0;
			subset_total_colors3[1] = 0;
			 
			int subset_pixel_index3[2][16];
			int subset_selectors3[2][16];
			color_cell_compressor_results subset_results3[2];

			for ( uint32_t idx = 0; idx < 16; idx++)
			{
				const uint32_t p = pPartition[idx];
				assert(p < 2);

				subset_colors[p][subset_total_colors3[p]] = pPixels[idx];

				subset_pixel_index3[p][subset_total_colors3[p]] = idx;

				subset_total_colors3[p]++;
			}

			uint64_t trial_err = 0;
			for ( uint32_t subset = 0; subset < 2; subset++)
			{
				 color_cell_compressor_results * pResults = &subset_results3[subset];

				pResults->m_pSelectors = &subset_selectors3[subset][0];
				pResults->m_pSelectors_temp = selectors_temp;

				uint64_t err = color_cell_compression(3, pParams, pResults, pComp_params, subset_total_colors3[subset], &subset_colors[subset][0], (num_solutions2 <= 2) || disable_faster_part_selection);
				assert(err == pResults->m_best_overall_err);

				trial_err += err;
				if (trial_err > best_err)
					break;
			} // subset

			if (trial_err < best_err)
			{
				best_err = trial_err;
										
				opt_results.m_mode = 3;
				opt_results.m_index_selector = 0;
				opt_results.m_rotation = 0;
				opt_results.m_partition = trial_partition;

				for ( uint32_t subset = 0; subset < 2; subset++)
				{
					for ( uint32_t i = 0; i < subset_total_colors3[subset]; i++)
					{
						const uint32_t pixel_index = subset_pixel_index3[subset][i];

						opt_results.m_selectors[pixel_index] = subset_selectors3[subset][i];
					}

					opt_results.m_low[subset] = subset_results3[subset].m_low_endpoint;
					opt_results.m_high[subset] = subset_results3[subset].m_high_endpoint;

					opt_results.m_pbits[subset][0] = subset_results3[subset].m_pbits[0];
					opt_results.m_pbits[subset][1] = subset_results3[subset].m_pbits[1];
				}
				opt_results.m_used_lut = subset_results3[0].m_used_lut || subset_results3[1].m_used_lut;
			}

		} // solution_index

		if ((num_solutions2 > 2) && (opt_results.m_mode == 3) && (!disable_faster_part_selection))
		{
			const uint32_t trial_partition = opt_results.m_partition;
			assert(trial_partition < 64);

			const int *pPartition = &g_bc7_partition2[trial_partition * 16];

			color_quad_i subset_colors[2][16];

			uint32_t subset_total_colors3[2];
			subset_total_colors3[0] = 0;
			subset_total_colors3[1] = 0;
			 
			int subset_pixel_index3[2][16];
			int subset_selectors3[2][16];
			color_cell_compressor_results subset_results3[2];

			for ( uint32_t idx = 0; idx < 16; idx++)
			{
				const uint32_t p = pPartition[idx];
				assert(p < 2);

				subset_colors[p][subset_total_colors3[p]] = pPixels[idx];

				subset_pixel_index3[p][subset_total_colors3[p]] = idx;

				subset_total_colors3[p]++;
			}

			uint64_t trial_err = 0;
			for ( uint32_t subset = 0; subset < 2; subset++)
			{
				 color_cell_compressor_results * pResults = &subset_results3[subset];

				pResults->m_pSelectors = &subset_selectors3[subset][0];
				pResults->m_pSelectors_temp = selectors_temp;

				uint64_t err = color_cell_compression(3, pParams, pResults, pComp_params, subset_total_colors3[subset], &subset_colors[subset][0], true);
				assert(err == pResults->m_best_overall_err);

				trial_err += err;
				if (trial_err > best_err)
					break;
			} // subset

			if (trial_err < best_err)
			{
				best_err = trial_err;
										
				for ( uint32_t subset = 0; subset < 2; subset++)
				{
					for ( uint32_t i = 0; i < subset_total_colors3[subset]; i++)
					{
						const uint32_t pixel_index = subset_pixel_index3[subset][i];

						opt_results.m_selectors[pixel_index] = subset_selectors3[subset][i];
					}

					opt_results.m_low[subset] = subset_results3[subset].m_low_endpoint;
					opt_results.m_high[subset] = subset_results3[subset].m_high_endpoint;

					opt_results.m_pbits[subset][0] = subset_results3[subset].m_pbits[0];
					opt_results.m_pbits[subset][1] = subset_results3[subset].m_pbits[1];
				}
				opt_results.m_used_lut = subset_results3[0].m_used_lut || subset_results3[1].m_used_lut;
			}
		}
	}

	// Mode 5
	if ((!pComp_params->m_perceptual) && (pComp_params->m_opaque_settings.m_use_mode[5]))
	{
		 color_cell_compressor_params params5 = *pParams;

		for ( uint32_t rotation = 0; rotation < 4; rotation++)
		{
			if ((pComp_params->m_mode5_rotation_mask & (1 << rotation)) == 0)
				continue;

			memcpy(params5.m_weights, pParams->m_weights, sizeof(params5.m_weights));
			if (rotation)
				swapu(&params5.m_weights[rotation - 1], &params5.m_weights[3]);

			color_quad_i rot_pixels[16];
			const  color_quad_i * pTrial_pixels = pPixels;
			uint32_t trial_lo_a = 255, trial_hi_a = 255;
			if (rotation)
			{
				trial_lo_a = 255;
				trial_hi_a = 0;

				for ( uint32_t i = 0; i < 16; i++)
				{
					color_quad_i c = pPixels[i];
					swapi(&c.m_c[3], &c.m_c[rotation - 1]);
					rot_pixels[i] = c;

					trial_lo_a = minimumu(trial_lo_a, c.m_c[3]);
					trial_hi_a = maximumu(trial_hi_a, c.m_c[3]);
				}

				pTrial_pixels = rot_pixels;
			}

			bc7_optimization_results trial_opt_results5 = {};

			uint64_t trial_mode5_err = 0;

			handle_alpha_block_mode5(pTrial_pixels, pComp_params, &params5, trial_lo_a, trial_hi_a, &trial_opt_results5, &trial_mode5_err);

			// Exact opaque alpha: with a rotation, A (255) is coded in the swapped 7-bit color channel, so keep
			// the trial only if both of that channel's endpoints are 127 (A = 255 for every texel).
			if ((trial_mode5_err < best_err) && ((!rotation) || (!pComp_params->m_opaque_settings.m_exact_opaque_alpha) ||
				rotated_alpha_is_opaque(&trial_opt_results5, rotation, 127)))
			{
				best_err = trial_mode5_err;

				opt_results = trial_opt_results5;
				opt_results.m_rotation = rotation;
			}
		} // rotation
	}

	// Mode 2
	if (pComp_params->m_opaque_settings.m_use_mode[2])
	{
		solution solutions3[BC7E_MAX_PARTITIONS2];
		 uint32_t num_solutions3 = 0;
		if (forced_partition >= 0)
		{
			solutions3[0].m_index = forced_partition;
			num_solutions3 = 1;
		}
		else if (pComp_params->m_opaque_settings.m_max_mode2_partitions_to_try == 1)
		{
			solutions3[0].m_index = estimate_partition(2, pPixels, pComp_params);
			num_solutions3 = 1;
		}
		else
		{
			num_solutions3 = estimate_partition_list(2, pPixels, pComp_params, solutions3, pComp_params->m_opaque_settings.m_max_mode2_partitions_to_try);
		}

		pParams->m_pSelector_weights = g_bc7_weights2;
		pParams->m_pSelector_weightsx = (const vec4F *)&g_bc7_weights2x[0];
		pParams->m_num_selector_weights = 4;

		pParams->m_comp_bits = 5;
		pParams->m_has_pbits = false;
		pParams->m_endpoints_share_pbit = false;

		pParams->m_perceptual = pComp_params->m_perceptual;

		for ( uint32_t solution_index = 0; solution_index < num_solutions3; solution_index++)
		{
			const int32_t best_partition2 = solutions3[solution_index].m_index;
						
			uint32_t subset_total_colors2[3];
			subset_total_colors2[0] = 0;
			subset_total_colors2[1] = 0;
			subset_total_colors2[2] = 0;

			int subset_pixel_index2[3][16];
							
			const int *pPartition = &g_bc7_partition3[best_partition2 * 16];

			color_quad_i subset_colors[3][16];

			for ( uint32_t idx = 0; idx < 16; idx++)
			{
				const uint32_t p = pPartition[idx];

				subset_colors[p][subset_total_colors2[p]] = pPixels[idx];

				subset_pixel_index2[p][subset_total_colors2[p]] = idx;

				subset_total_colors2[p]++;
			}
			
			int subset_selectors2[3][16];
			color_cell_compressor_results subset_results2[3];
						
			uint64_t mode2_err = 0;
			for ( uint32_t subset = 0; subset < 3; subset++)
			{
				 color_cell_compressor_results * pResults = &subset_results2[subset];

				pResults->m_pSelectors = &subset_selectors2[subset][0];
				pResults->m_pSelectors_temp = selectors_temp;

				uint64_t err = color_cell_compression(2, pParams, pResults, pComp_params, subset_total_colors2[subset], &subset_colors[subset][0], true);
				assert(err == pResults->m_best_overall_err);

				mode2_err += err;
				if (mode2_err > best_err)
					break;
			} // subset

			if (mode2_err < best_err)
			{
				best_err = mode2_err;

				opt_results.m_mode = 2;
				opt_results.m_index_selector = 0;
				opt_results.m_rotation = 0;
				opt_results.m_partition = best_partition2;

				for ( uint32_t subset = 0; subset < 3; subset++)
				{
					for ( uint32_t i = 0; i < subset_total_colors2[subset]; i++)
					{
						const uint32_t pixel_index = subset_pixel_index2[subset][i];

						opt_results.m_selectors[pixel_index] = subset_selectors2[subset][i];
					}

					opt_results.m_low[subset] = subset_results2[subset].m_low_endpoint;
					opt_results.m_high[subset] = subset_results2[subset].m_high_endpoint;
				}
				opt_results.m_used_lut = subset_results2[0].m_used_lut || subset_results2[1].m_used_lut || subset_results2[2].m_used_lut;
			}
		}
	}

	// Mode 4
	if ((!pComp_params->m_perceptual) && (pComp_params->m_opaque_settings.m_use_mode[4]))
	{
		 color_cell_compressor_params params4 = *pParams;

		for ( uint32_t rotation = 0; rotation < 4; rotation++)
		{
			if ((pComp_params->m_mode4_rotation_mask & (1 << rotation)) == 0)
				continue;

			memcpy(params4.m_weights, pParams->m_weights, sizeof(params4.m_weights));
			if (rotation)
				swapu(&params4.m_weights[rotation - 1], &params4.m_weights[3]);
							
			color_quad_i rot_pixels[16];
			const  color_quad_i * pTrial_pixels = pPixels;
			uint32_t trial_lo_a = 255, trial_hi_a = 255;
			if (rotation)
			{
				trial_lo_a = 255;
				trial_hi_a = 0;

				for ( uint32_t i = 0; i < 16; i++)
				{
					color_quad_i c = pPixels[i];
					swapi(&c.m_c[3], &c.m_c[rotation - 1]);
					rot_pixels[i] = c;

					trial_lo_a = minimumu(trial_lo_a, c.m_c[3]);
					trial_hi_a = maximumu(trial_hi_a, c.m_c[3]);
				}

				pTrial_pixels = rot_pixels;
			}

			bc7_optimization_results trial_opt_results4 = {};

			uint64_t trial_mode4_err = best_err;

			handle_alpha_block_mode4(pTrial_pixels, pComp_params, &params4, trial_lo_a, trial_hi_a, &trial_opt_results4, &trial_mode4_err);

			// Exact opaque alpha: as for mode 5, with a rotation A is coded in the swapped 5-bit color channel,
			// whose endpoints can drift below 31 (e.g. fixDegenerateEndpoints()), so both must be 31.
			if ((trial_mode4_err < best_err) && ((!rotation) || (!pComp_params->m_opaque_settings.m_exact_opaque_alpha) ||
				rotated_alpha_is_opaque(&trial_opt_results4, rotation, 31)))
			{
				best_err = trial_mode4_err;

				opt_results.m_mode = 4;
				opt_results.m_index_selector = trial_opt_results4.m_index_selector;
				opt_results.m_rotation = rotation;
				opt_results.m_partition = 0;
				opt_results.m_used_lut = trial_opt_results4.m_used_lut;

				opt_results.m_low[0] = trial_opt_results4.m_low[0];
				opt_results.m_high[0] = trial_opt_results4.m_high[0];

				for ( uint32_t i = 0; i < 16; i++)
					opt_results.m_selectors[i] = trial_opt_results4.m_selectors[i];
				
				for ( uint32_t i = 0; i < 16; i++)
					opt_results.m_alpha_selectors[i] = trial_opt_results4.m_alpha_selectors[i];
			}
		} // rotation
	}
	
	if (pBest_err) *pBest_err = best_err;
	if (pUsed_lut) *pUsed_lut = opt_results.m_used_lut;
	encode_bc7_block(pBlock, &opt_results);
}

// all solid color blocks can be 100% perfectly encoded with just mode 5
static void handle_block_solid(void * pBlock, uint32_t cr, uint32_t cg, uint32_t cb, uint32_t ca, bool* pUsed_lut = nullptr)
{
	if (pUsed_lut) *pUsed_lut = true; // solid blocks always use the mode-5 optimal-endpoint LUT
	uint32_t er = g_bc7_mode_5_optimal_endpoints[cr];
	uint32_t eg = g_bc7_mode_5_optimal_endpoints[cg];
	uint32_t eb = g_bc7_mode_5_optimal_endpoints[cb];
	color_quad_i lp, hp;
	color_quad_i_set(&lp, er & 0xFF, eg & 0xFF, eb & 0xFF, ca);
	color_quad_i_set(&hp, er >> 8, eg >> 8, eb >> 8, ca);

	bc7_optimization_results opt = {};
	opt.m_mode = 5;
	opt.m_low[0] = lp;
	opt.m_high[0] = hp;
	opt.m_pbits[0][0] = 0;
	opt.m_pbits[0][1] = 0;
	opt.m_index_selector = 0;
	opt.m_rotation = 0;
	opt.m_partition = 0;
	for ( int i = 0; i < 16; ++i)
		opt.m_selectors[i] = BC7E_MODE_5_OPTIMAL_INDEX;
	for ( int i = 0; i < 16; ++i)
		opt.m_alpha_selectors[i] = 0;
	encode_bc7_block(pBlock, &opt);
}

static void handle_opaque_block_mode6(void * pBlock, const  color_quad_i * pPixels, const  bc7e_compress_block_params * pComp_params,  color_cell_compressor_params * pParams, bool* pUsed_lut = nullptr)
{
	int selectors_temp[16];
		
	bc7_optimization_results opt_results = {};
		
	uint64_t best_err = UINT64_MAX;

	// Mode 6
	pParams->m_pSelector_weights = g_bc7_weights4;
	pParams->m_pSelector_weightsx = (const vec4F * )&g_bc7_weights4x[0];
	pParams->m_num_selector_weights = 16;

	pParams->m_comp_bits = 7;
	pParams->m_has_pbits = true;
	pParams->m_endpoints_share_pbit = false;

	pParams->m_perceptual = pComp_params->m_perceptual;
				
	color_cell_compressor_results results6;						
	results6.m_pSelectors = opt_results.m_selectors;
	results6.m_pSelectors_temp = selectors_temp;

	// Exact opaque alpha: as in handle_opaque_block(), mode 6's p-bits are forced to 1 (A = 255).
	pParams->m_force_pbits_1 = pComp_params->m_opaque_settings.m_exact_opaque_alpha;
	best_err = color_cell_compression(6, pParams, &results6, pComp_params, 16, pPixels, true);
	pParams->m_force_pbits_1 = false;
	NOTE_UNUSED(best_err); // mode 6 here is unconditional; the returned error isn't compared - silence clang -Wunused-but-set-variable
						
	opt_results.m_mode = 6;
	opt_results.m_index_selector = 0;
	opt_results.m_rotation = 0;
	opt_results.m_partition = 0;

	opt_results.m_low[0] = results6.m_low_endpoint;
	opt_results.m_high[0] = results6.m_high_endpoint;

	opt_results.m_pbits[0][0] = results6.m_pbits[0];
	opt_results.m_pbits[0][1] = results6.m_pbits[1];

	if (pUsed_lut) *pUsed_lut = results6.m_used_lut;
	encode_bc7_block_mode6(pBlock, &opt_results);
}

// Compress a single 4x4 RGBA block to ONE specified BC7 mode only. Additive API: it does
// not touch bc7e_compress_blocks(). Writes the 16-byte block to pBlock and returns its error.
//   mode           : 0..7
//   partition      : modes 0,1,2,3,7 -> partition pattern index, or -1 to auto-select the
//                    optimal one (existing estimate_partition* logic). Ignored for 4,5,6.
//   rotation       : modes 4,5 -> dual-plane component rotation [0..3] (0 = none).
//   index_selector : mode 4 -> 0 or 1 (which index set is the scalar channel).
// Forcing an opaque mode (0-3) on a block with alpha drops alpha (those modes force A=255).
uint64_t bc7e_compress_block_single_mode(uint64_t* pBlock, const uint32_t* pPixelsRGBA, const bc7e_compress_block_params* pComp_params,
	uint32_t mode, int partition, uint32_t rotation, uint32_t index_selector)
{
	if (!g_codec_initialized.load(std::memory_order_acquire) || (mode > 7))
	{
		assert(0);
		memset(pBlock, 0, 16);
		return UINT64_MAX;
	}

	// Extract the 16 pixels + alpha range (mirrors bc7e_compress_blocks).
	const color_quad_u8* pSrcPixels = (const color_quad_u8*)pPixelsRGBA;
	color_quad_i temp_pixels[16];
	int lo_a = 255, hi_a = 0;
	for (uint32_t i = 0; i < 16; i++)
	{
		color_quad_u8 c = pSrcPixels[i];
		temp_pixels[i].m_c[0] = c.m_c[0];
		temp_pixels[i].m_c[1] = c.m_c[1];
		temp_pixels[i].m_c[2] = c.m_c[2];
		temp_pixels[i].m_c[3] = c.m_c[3];
		lo_a = min(lo_a, (int)c.m_c[3]);
		hi_a = max(hi_a, (int)c.m_c[3]);
	}

	color_cell_compressor_params ccparams;
	color_cell_compressor_params_clear(&ccparams);
	memcpy(ccparams.m_weights, pComp_params->m_weights, sizeof(ccparams.m_weights));

	// Single-mode params: copy caller's settings, disable every mode, enable only this one.
	bc7e_compress_block_params p = *pComp_params;
	for (uint32_t i = 0; i < 7; i++)
		p.m_opaque_settings.m_use_mode[i] = false;
	p.m_alpha_settings.m_use_mode4 = false;
	p.m_alpha_settings.m_use_mode5 = false;
	p.m_alpha_settings.m_use_mode6 = false;
	p.m_alpha_settings.m_use_mode7 = false;
	p.m_mode6_only = false;

	// Validate/clamp a caller-supplied partition to the mode's valid range; -1 means auto-select.
	// Partition field width: mode 0 is 4 bits (16 patterns); modes 1,2,3,7 are 6 bits (64 patterns);
	// modes 4,5,6 have no partition field.
	int forced_partition = partition;
	if (forced_partition >= 0)
	{
		const int num_partitions = 1 << g_bc7_partition_bits[mode]; // 1 for non-partitioned modes
		assert((num_partitions > 1) && "partition index supplied for a non-partitioned BC7 mode (4/5/6)");
		assert((forced_partition < num_partitions) && "partition index out of range for this BC7 mode (mode 0: 0-15, modes 1/2/3/7: 0-63)");
		if (num_partitions <= 1)
			forced_partition = -1;              // mode has no partition field; ignore
		else if (forced_partition >= num_partitions)
			forced_partition = num_partitions - 1;
	}

	uint64_t best_err = UINT64_MAX;

	if (mode <= 3)
	{
		// Opaque-only modes (alpha dropped / forced to 255).
		p.m_opaque_settings.m_use_mode[mode] = true;
		handle_opaque_block(pBlock, temp_pixels, &p, &ccparams, forced_partition, &best_err);
	}
	else if ((mode == 4) || (mode == 5))
	{
		// A non-zero rotation is only reachable under the handler's linear-metric gate, so
		// force linear when one is explicitly requested (keeps the result valid + deterministic).
		if ((rotation != 0) && p.m_perceptual)
		{
			p.m_perceptual = false;
			// Perceptual m_weights are Y/Cr/Cb/A ({128, 64, 16, 256}), not linear R/G/B/A weights.
			for (uint32_t i = 0; i < 4; i++)
				ccparams.m_weights[i] = p.m_weights[i] = 1;
		}

		if (mode == 4)
		{
			p.m_alpha_settings.m_use_mode4 = true;
			p.m_alpha_settings.m_use_mode4_rotation = true;
			p.m_mode4_rotation_mask = 1u << (rotation & 3);
			p.m_mode4_index_mask = 1u << (index_selector & 1);
		}
		else
		{
			p.m_alpha_settings.m_use_mode5 = true;
			p.m_alpha_settings.m_use_mode5_rotation = true;
			p.m_mode5_rotation_mask = 1u << (rotation & 3);
		}
		handle_alpha_block(pBlock, temp_pixels, &p, &ccparams, (uint32_t)lo_a, (uint32_t)hi_a, -1, &best_err);
	}
	else if (mode == 6)
	{
		if (p.m_opaque_settings.m_exact_opaque_alpha && (lo_a == 255))
		{
			// Exact opaque alpha: an opaque block takes the opaque mode 6 path (p-bits 1, A = 255) instead
			// of the alpha path, whose mode 6 picks p-bits from all 4 components.
			p.m_opaque_settings.m_use_mode[6] = true;
			handle_opaque_block(pBlock, temp_pixels, &p, &ccparams, -1, &best_err);
		}
		else
		{
			p.m_alpha_settings.m_use_mode6 = true;
			handle_alpha_block(pBlock, temp_pixels, &p, &ccparams, (uint32_t)lo_a, (uint32_t)hi_a, -1, &best_err);
		}
	}
	else // mode == 7
	{
		p.m_alpha_settings.m_use_mode7 = true;
		handle_alpha_block(pBlock, temp_pixels, &p, &ccparams, (uint32_t)lo_a, (uint32_t)hi_a, forced_partition, &best_err);
	}

	return best_err;
}

 void bc7e_compress_blocks( uint32_t num_blocks,  uint64_t *  pBlocks, const  uint32_t *  pPixelsRGBA, const  bc7e_compress_block_params *  pComp_params, uint8_t * pUsed_lut)
{
	if (!g_codec_initialized.load(std::memory_order_acquire))
	{
		// Caller has forgotten to initialize the codec, or another thread is still working on that. We can't continue.
		// What do we do here?
		assert(0);

		memset(pBlocks, 0, num_blocks * 16);
		if (pUsed_lut)
			memset(pUsed_lut, 0, num_blocks);
		return;
	}

	 color_cell_compressor_params params;
	color_cell_compressor_params_clear(&params);

	memcpy(params.m_weights, pComp_params->m_weights, sizeof(params.m_weights));

	assert(pComp_params->m_mode4_rotation_mask != 0);
	assert(pComp_params->m_mode4_index_mask != 0);
	assert(pComp_params->m_mode5_rotation_mask != 0);
	assert(pComp_params->m_uber1_mask != 0);
	
	for (int32_t block_index = 0; block_index < (int32_t)num_blocks; block_index++)
	{
		const  color_quad_u8 * pSrcPixels = &((const  color_quad_u8 *)(pPixelsRGBA))[block_index * 16];

		 color_quad_i temp_pixels[16];

		int lo_r = 255, hi_r = 0;
		int lo_g = 255, hi_g = 0;
		int lo_b = 255, hi_b = 0;
		float lo_a = 255, hi_a = 0;
		
		for ( uint32_t i = 0; i < 16; i++)
		{
			color_quad_u8 c = pSrcPixels[i];

			int r = c.m_c[0];
			int g = c.m_c[1];
			int b = c.m_c[2];
			int a = c.m_c[3];
												
			temp_pixels[i].m_c[0] = r;
			temp_pixels[i].m_c[1] = g;
			temp_pixels[i].m_c[2] = b;
			temp_pixels[i].m_c[3] = a;

			lo_r = min(lo_r, r); hi_r = max(hi_r, r);
			lo_g = min(lo_g, g); hi_g = max(hi_g, g);
			lo_b = min(lo_b, b); hi_b = max(hi_b, b);

			float fa = (float)(a);

			lo_a = min(lo_a, fa);
			hi_a = max(hi_a, fa);
		}

		bool all_same = lo_r==hi_r && lo_g==hi_g && lo_b==hi_b && lo_a==hi_a;

		 uint64_t * pBlock = &pBlocks[block_index * 2];

		bool block_used_lut = false;

		cif (all_same)
			handle_block_solid(pBlock, lo_r, lo_g, lo_b, float_to_uint8(lo_a), &block_used_lut);
		else
		{
			const bool has_alpha = (lo_a < 255);
			// TODO: alpha block mode 6 only
			cif (has_alpha)
				handle_alpha_block(pBlock, temp_pixels, pComp_params, &params, (int)lo_a, (int)hi_a, -1, nullptr, &block_used_lut);
			else
			{
				if (pComp_params->m_mode6_only)
					handle_opaque_block_mode6(pBlock, temp_pixels, pComp_params, &params, &block_used_lut);
				else
					handle_opaque_block(pBlock, temp_pixels, pComp_params, &params, -1, nullptr, &block_used_lut);
			}
		}

		if (pUsed_lut)
			pUsed_lut[block_index] = block_used_lut ? 1 : 0;
	}
}

 void bc7e_compress_block_params_init(bc7e_compress_block_params *  p,  bool perceptual)
{
	p->m_max_partitions_mode[0] = BC7E_MAX_PARTITIONS0;
	p->m_max_partitions_mode[1] = BC7E_MAX_PARTITIONS1;
	p->m_max_partitions_mode[2] = BC7E_MAX_PARTITIONS2;
	p->m_max_partitions_mode[3] = BC7E_MAX_PARTITIONS3;
	p->m_max_partitions_mode[4] = 0;
	p->m_max_partitions_mode[5] = 0;
	p->m_max_partitions_mode[6] = 0;
	p->m_max_partitions_mode[7] = BC7E_MAX_PARTITIONS7;

	p->m_use_luts = true; // default ON, matching bc7e's original behavior; callers may disable (e.g. XBC7 turns it off below lossless Q)

	p->m_perceptual = perceptual;
	if (perceptual)
	{
		p->m_weights[0] = 128;
		p->m_weights[1] = 64;
		p->m_weights[2] = 16;
		p->m_weights[3] = 256;
	}
	else
	{
		p->m_weights[0] = 1;
		p->m_weights[1] = 1;
		p->m_weights[2] = 1;
		p->m_weights[3] = 1;
	}

	p->m_pbit_search = false;
	p->m_mode6_only = false;
	p->m_refinement_passes = 1;
	p->m_mode4_rotation_mask = 0xF;
	p->m_mode4_index_mask = 3;
	p->m_mode5_rotation_mask = 0xF;
	p->m_uber1_mask = 7;
	for ( uint32_t i = 0; i < 7; i++)
		p->m_opaque_settings.m_use_mode[i] = true;
	p->m_opaque_settings.m_exact_opaque_alpha = false; // opt-in, see bc7e_compress_block_params
	p->m_opaque_settings.m_max_mode13_partitions_to_try = 1;
	p->m_opaque_settings.m_max_mode0_partitions_to_try = 1;
	p->m_opaque_settings.m_max_mode2_partitions_to_try = 1;
	p->m_alpha_settings.m_use_mode4 = true;
	p->m_alpha_settings.m_use_mode5 = true;
	p->m_alpha_settings.m_use_mode6 = true;
	p->m_alpha_settings.m_use_mode7 = true;
	p->m_alpha_settings.m_use_mode4_rotation = true;
	p->m_alpha_settings.m_use_mode5_rotation = true;
	p->m_alpha_settings.m_max_mode7_partitions_to_try = 1;
	p->m_alpha_settings.m_mode67_error_weight_mul[0] = 1;
	p->m_alpha_settings.m_mode67_error_weight_mul[1] = 1;
	p->m_alpha_settings.m_mode67_error_weight_mul[2] = 1;
	p->m_alpha_settings.m_mode67_error_weight_mul[3] = 1;
	p->m_uber_level = 0;
}

 void bc7e_compress_block_params_init_slowest(bc7e_compress_block_params *  p,  bool perceptual)
{
	bc7e_compress_block_params_init(p, perceptual);

	p->m_opaque_settings.m_max_mode13_partitions_to_try = 4;
	p->m_opaque_settings.m_max_mode0_partitions_to_try = 4;
	p->m_opaque_settings.m_max_mode2_partitions_to_try = 4;
	p->m_alpha_settings.m_max_mode7_partitions_to_try = 4;

	p->m_pbit_search = true;
	p->m_uber_level = 4;
}

 void bc7e_compress_block_params_init_veryslow(bc7e_compress_block_params *  p,  bool perceptual)
{
	bc7e_compress_block_params_init(p, perceptual);

	p->m_opaque_settings.m_max_mode13_partitions_to_try = 2;
	p->m_opaque_settings.m_max_mode0_partitions_to_try = 2;
	p->m_opaque_settings.m_max_mode2_partitions_to_try = 2;
	p->m_alpha_settings.m_max_mode7_partitions_to_try = 2;

	p->m_pbit_search = true;
	p->m_uber_level = 2;
}

 void bc7e_compress_block_params_init_slow(bc7e_compress_block_params *  p,  bool perceptual)
{
	bc7e_compress_block_params_init(p, perceptual);

	p->m_alpha_settings.m_max_mode7_partitions_to_try = 2;

	p->m_pbit_search = true;
	p->m_uber_level = 0;
}

 void bc7e_compress_block_params_init_basic(bc7e_compress_block_params *  p,  bool perceptual)
{
	bc7e_compress_block_params_init(p, perceptual);

	if (perceptual)
	{
		p->m_opaque_settings.m_use_mode[0] = false;
		p->m_opaque_settings.m_use_mode[2] = false;
		p->m_opaque_settings.m_use_mode[3] = false;
		p->m_opaque_settings.m_use_mode[4] = false;
		p->m_opaque_settings.m_use_mode[5] = false;
		
		p->m_pbit_search = false;
		p->m_uber_level = 1;
	}
	else
	{
		p->m_max_partitions_mode[1] = 32;
		p->m_max_partitions_mode[2] = 32;
		p->m_max_partitions_mode[3] = 32;
		p->m_max_partitions_mode[7] = 32;

		p->m_opaque_settings.m_use_mode[2] = false;
		
		p->m_pbit_search = false;
		p->m_uber_level = 1;
	}
}

 void bc7e_compress_block_params_init_fast(bc7e_compress_block_params *  p,  bool perceptual)
{
	bc7e_compress_block_params_init(p, perceptual);

	if (perceptual)
	{
		p->m_opaque_settings.m_use_mode[0] = false;
		p->m_opaque_settings.m_use_mode[2] = false;
		p->m_opaque_settings.m_use_mode[3] = false;
		p->m_opaque_settings.m_use_mode[4] = false;
		p->m_opaque_settings.m_use_mode[5] = false;

		p->m_alpha_settings.m_use_mode5 = false;
	
		p->m_opaque_settings.m_max_mode13_partitions_to_try = 1;
		
		p->m_pbit_search = false;
		p->m_uber_level = 0;
	}		
	else
	{
		p->m_opaque_settings.m_use_mode[0] = false;
		p->m_opaque_settings.m_use_mode[2] = false;
		p->m_opaque_settings.m_use_mode[4] = false;
		p->m_opaque_settings.m_use_mode[5] = false;

		p->m_alpha_settings.m_use_mode5 = false;
	
		p->m_opaque_settings.m_max_mode13_partitions_to_try = 2;
		
		p->m_pbit_search = false;
		p->m_uber_level = 0;
	}
}

 void bc7e_compress_block_params_init_veryfast(bc7e_compress_block_params *  p,  bool perceptual)
{
	bc7e_compress_block_params_init(p, perceptual);

	if (perceptual)
	{
		p->m_opaque_settings.m_use_mode[0] = false;
		p->m_opaque_settings.m_use_mode[2] = false;
		p->m_opaque_settings.m_use_mode[3] = false;
		p->m_opaque_settings.m_use_mode[4] = false;
		p->m_opaque_settings.m_use_mode[5] = false;

		p->m_alpha_settings.m_use_mode5 = false;
		
		p->m_pbit_search = false;
		p->m_uber_level = 0;
	}
	else
	{
		p->m_opaque_settings.m_use_mode[2] = false;
		p->m_opaque_settings.m_use_mode[4] = false;
		p->m_opaque_settings.m_use_mode[5] = false;

		p->m_alpha_settings.m_use_mode5 = false;
		
		p->m_pbit_search = false;
		p->m_uber_level = 0;
	}
}

 void bc7e_compress_block_params_init_ultrafast(bc7e_compress_block_params *  p,  bool perceptual)
{
	bc7e_compress_block_params_init(p, perceptual);

	p->m_mode6_only = true;

	p->m_alpha_settings.m_use_mode4 = true;
	p->m_alpha_settings.m_use_mode5 = true;
	p->m_alpha_settings.m_use_mode7 = false;

	p->m_mode4_rotation_mask = 1+4;
	p->m_mode4_index_mask = 3;
	p->m_mode5_rotation_mask = 1;
				
	p->m_pbit_search = false;
	p->m_uber_level = 0;
}

#if defined(BASISU_BC7E_ENABLE_SELF_TESTS) && BASISU_BC7E_ENABLE_SELF_TESTS
static uint64_t bc7e_st_splitmix64(uint64_t& s)
{
	uint64_t z = (s += 0x9E3779B97F4A7C15ULL);
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
	return z ^ (z >> 31);
}

bool bc7e_run_direct_kernel_parity_tests(bc7e_simd_backend backend, bc7e_direct_kernel_test_stats* pStats)
{
	bc7e_direct_kernel_test_stats st;
	memset(&st, 0, sizeof(st));
	if (pStats) *pStats = st;

	if (!g_codec_initialized)
	{
		fprintf(stderr, "bc7e_run_direct_kernel_parity_tests: codec not initialized\n");
		return false;
	}
	if (backend == bc7e_simd_backend::cAuto)
		backend = bc7e_get_active_simd_backend();
	if (!bc7e_is_simd_backend_available(backend))
	{
		fprintf(stderr, "bc7e_run_direct_kernel_parity_tests: backend %s unavailable\n", bc7e_simd_backend_name(backend));
		return false;
	}

	struct direct_test_scope_guard
	{
		bc7e_simd_backend m_prev_override;
		bc7e_direct_kernel_test_stats* m_pOut;
		const bc7e_direct_kernel_test_stats* m_pLocal;
		~direct_test_scope_guard()
		{
			bc7e_set_simd_backend_override(m_prev_override);
			if (m_pOut)
				*m_pOut = *m_pLocal;
		}
	} scope_guard{ bc7e_get_simd_backend_override(), pStats, &st };

	uint64_t rng = 0xBC7E5E1F7E570001ULL;

	// -------------------------------------------------------------------------
	// 1. Direct K1 tests: estimate_partition() & estimate_partition_list() & raw all_errs[64]
	//    across modes {0,1,2,3,7}, non-mult-8 partition counts incl. 34/35/36,
	//    independent perceptual={0,1} x 4 weight sets (so Mode 7 weighted=true fires with non-zero weights!),
	//    exact zero-error blocks, and BOTH zero-error & noisy checkerboard part==34 continuation blocks!
	// -------------------------------------------------------------------------
	const uint32_t k1_modes[5] = { 0, 1, 2, 3, 7 };
	const uint32_t k1_part_counts[] = { 2, 3, 4, 5, 7, 8, 9, 13, 15, 16, 17, 31, 32, 33, 34, 35, 36, 37, 48, 63, 64 };
	const uint32_t k1_weight_sets[4][4] = {
		{ 1, 1, 1, 1 },
		{ 5, 7, 3, 9 },
		{ 0, 0, 0, 0 },
		{ 128, 64, 32, 16 }
	};

	for (uint32_t mi = 0; mi < 5; mi++)
	{
		const uint32_t mode = k1_modes[mi];
		const uint32_t max_p_mode = 1U << g_bc7_partition_bits[mode];
		const uint32_t total_subsets = g_bc7_num_subsets[mode];

		for (uint32_t pi = 0; pi < sizeof(k1_part_counts) / sizeof(k1_part_counts[0]); pi++)
		{
			const uint32_t tp = k1_part_counts[pi];
			if (tp > max_p_mode) continue;

			for (uint32_t wi = 0; wi < 4; wi++)
			{
				// Test both perceptual=false (required for Mode 7 weighted=true!) and perceptual=true
				for (int perc = 0; perc < 2; perc++)
				{
					// Keep runtime snappy while guaranteeing Mode 7 weighted=true & all weight/metric combos hit
					if (perc == 1 && (wi == 2 || wi == 3)) continue;

					for (uint32_t blk_kind = 0; blk_kind < 7; blk_kind++)
					{
						color_quad_i px[16];
						if (blk_kind == 0)
						{
							// Exact checkerboard pattern (partition 34) with 2 solid colors -> zero-error early-out
							const int* pPart = (total_subsets == 3) ? &g_bc7_partition3[(tp - 1) * 16] : &g_bc7_partition2[34 * 16];
							for (uint32_t i = 0; i < 16; i++)
							{
								int s = pPart[i];
								px[i].m_c[0] = s * 90 + 10; px[i].m_c[1] = 200 - s * 70;
								px[i].m_c[2] = s * 50 + 30; px[i].m_c[3] = (mode == 7) ? (s * 80 + 40) : 255;
							}
						}
						else if (blk_kind == 1)
						{
							// Noisy checkerboard pattern (part==34 wins with err > 0 -> tests continuation into partitions 35..63!)
							const int* pPart = (total_subsets == 3) ? &g_bc7_partition3[(tp - 1) * 16] : &g_bc7_partition2[34 * 16];
							for (uint32_t i = 0; i < 16; i++)
							{
								int s = pPart[i];
								int jit = (int)(i & 3) * 3;
								px[i].m_c[0] = s * 100 + 20 + jit; px[i].m_c[1] = 230 - s * 100 + (jit ^ 3);
								px[i].m_c[2] = s * 90 + 30 + ((i & 1) ? 5 : 0); px[i].m_c[3] = (mode == 7) ? (s * 80 + 40 + jit) : 255;
							}
						}
						else if (blk_kind == 2)
						{
							// Exact ground-truth pattern for partition (tp - 1) -> zero-error early-out on last partition!
							const int* pPart = (total_subsets == 3) ? &g_bc7_partition3[(tp - 1) * 16] : &g_bc7_partition2[(tp - 1) * 16];
							for (uint32_t i = 0; i < 16; i++)
							{
								int s = pPart[i];
								px[i].m_c[0] = s * 110 + 5; px[i].m_c[1] = s * 60 + 40;
								px[i].m_c[2] = 240 - s * 90; px[i].m_c[3] = (mode == 7) ? (255 - s * 100) : 255;
							}
						}
						else if (blk_kind == 3)
						{
							// Solid block (every partition has 0 error -> immediate break on part 0)
							for (uint32_t i = 0; i < 16; i++)
							{
								px[i].m_c[0] = 77; px[i].m_c[1] = 144; px[i].m_c[2] = 211; px[i].m_c[3] = (mode == 7) ? 128 : 255;
							}
						}
						else
						{
							for (uint32_t i = 0; i < 16; i++)
							{
								uint64_t r = bc7e_st_splitmix64(rng);
								if (blk_kind == 4)
								{
									px[i].m_c[0] = (int)(r & 255); px[i].m_c[1] = (int)((r >> 8) & 255);
									px[i].m_c[2] = (int)((r >> 16) & 255); px[i].m_c[3] = (mode == 7) ? (int)((r >> 24) & 255) : 255;
								}
								else if (blk_kind == 5)
								{
									px[i].m_c[0] = 120 + (int)(r & 3); px[i].m_c[1] = 120 + (int)((r >> 2) & 3);
									px[i].m_c[2] = 120 + (int)((r >> 4) & 3); px[i].m_c[3] = (mode == 7) ? (200 + (int)((r >> 6) & 3)) : 255;
								}
								else
								{
									px[i].m_c[0] = ((r & 1) ? 0 : 255); px[i].m_c[1] = ((r & 2) ? 0 : 255);
									px[i].m_c[2] = ((r & 4) ? 0 : 255); px[i].m_c[3] = (mode == 7) ? ((r & 8) ? 0 : 255) : 255;
								}
							}
						}

						bc7e_compress_block_params p;
						bc7e_compress_block_params_init_slow(&p, perc != 0);
						p.m_max_partitions_mode[mode] = tp;
						for (int c = 0; c < 4; c++) p.m_weights[c] = k1_weight_sets[wi][c];
						if (wi == 1 && mode == 7)
						{
							p.m_alpha_settings.m_mode67_error_weight_mul[0] = 3;
							p.m_alpha_settings.m_mode67_error_weight_mul[1] = 5;
							p.m_alpha_settings.m_mode67_error_weight_mul[2] = 2;
							p.m_alpha_settings.m_mode67_error_weight_mul[3] = 7;
						}

						bc7e_set_simd_backend_override(bc7e_simd_backend::cScalar);
						const uint32_t part_sc = estimate_partition(mode, px, &p);
						solution sol_sc[64];
						const uint32_t nsol_sc = estimate_partition_list(mode, px, &p, sol_sc, 8);

						bc7e_set_simd_backend_override(backend);
						const uint32_t part_si = estimate_partition(mode, px, &p);
						solution sol_si[64];
						const uint32_t nsol_si = estimate_partition_list(mode, px, &p, sol_si, 8);

						st.m_k1_checks += 2;
						if (part_sc != part_si)
						{
							fprintf(stderr, "DIRECT K1 estimate_partition MISMATCH backend=%s mode=%u tp=%u wi=%u perc=%d kind=%u: sc=%u si=%u\n",
								bc7e_simd_backend_name(backend), mode, tp, wi, perc, blk_kind, part_sc, part_si);
							return false;
						}
						if (nsol_sc != nsol_si)
						{
							fprintf(stderr, "DIRECT K1 estimate_partition_list count MISMATCH backend=%s mode=%u tp=%u wi=%u perc=%d kind=%u: sc=%u si=%u\n",
								bc7e_simd_backend_name(backend), mode, tp, wi, perc, blk_kind, nsol_sc, nsol_si);
							return false;
						}
						for (uint32_t si_i = 0; si_i < nsol_sc; si_i++)
						{
							if (sol_sc[si_i].m_index != sol_si[si_i].m_index || sol_sc[si_i].m_err != sol_si[si_i].m_err)
							{
								fprintf(stderr, "DIRECT K1 estimate_partition_list[%u] MISMATCH backend=%s mode=%u tp=%u wi=%u perc=%d kind=%u: sc=(%u,%llu) si=(%u,%llu)\n",
									si_i, bc7e_simd_backend_name(backend), mode, tp, wi, perc, blk_kind,
									sol_sc[si_i].m_index, (unsigned long long)sol_sc[si_i].m_err,
									sol_si[si_i].m_index, (unsigned long long)sol_si[si_i].m_err);
								return false;
							}
						}

#if BASISU_BC7E_HAS_SSE41 || BASISU_BC7E_HAS_NEON
						if (backend != bc7e_simd_backend::cScalar)
						{
							uint32_t w[4];
							memcpy(w, p.m_weights, sizeof(w));
							if (mode >= 6)
							{
								for (int c = 0; c < 4; c++) w[c] *= p.m_alpha_settings.m_mode67_error_weight_mul[c];
							}
							const bool weighted = (mode == 7)
								? ((!p.m_perceptual) && ((w[0] != 1) || (w[1] != 1) || (w[2] != 1) || (w[3] != 1)))
								: ((w[0] != 1) || (w[1] != 1) || (w[2] != 1));
							const uint32_t N = 1U << g_bc7_color_index_bitcount[mode];

							color_cell_compressor_params ccp;
							color_cell_compressor_params_clear(&ccp);
							ccp.m_pSelector_weights = (g_bc7_color_index_bitcount[mode] == 2) ? g_bc7_weights2 : g_bc7_weights3;
							ccp.m_num_selector_weights = N;
							memcpy(ccp.m_weights, w, sizeof(w));
							ccp.m_perceptual = p.m_perceptual;

							uint64_t errs_sc[64] = {}, errs_si[64] = {};
							for (uint32_t part = 0; part < tp; part++)
							{
								const int* pPart = (total_subsets == 3) ? &g_bc7_partition3[part * 16] : &g_bc7_partition2[part * 16];
								color_quad_i sc_sub[3][16];
								uint32_t sc_cnt[3] = { 0, 0, 0 };
								for (uint32_t i = 0; i < 16; i++)
								{
									uint32_t s = (uint32_t)pPart[i];
									sc_sub[s][sc_cnt[s]++] = px[i];
								}
								uint64_t sum = 0;
								for (uint32_t s = 0; s < total_subsets; s++)
								{
									sum += (mode == 7)
										? color_cell_compression_est_mode7(mode, &ccp, UINT64_MAX, sc_cnt[s], &sc_sub[s][0])
										: color_cell_compression_est(mode, &ccp, UINT64_MAX, sc_cnt[s], &sc_sub[s][0]);
								}
								errs_sc[part] = sum;
							}
#if BASISU_BC7E_HAS_AVX2
							if (backend == bc7e_simd_backend::cAVX2)
								simd_detail::k1_estimate_partition_scores_avx2(mode, total_subsets, tp, N, &px[0].m_c[0], weighted, (float)w[0], (float)w[1], (float)w[2], (float)w[3], errs_si);
							else
#endif
#if BASISU_BC7E_HAS_SSE41
								simd_detail::k1_estimate_partition_scores_impl<simd_detail::sse41_traits>(mode, total_subsets, tp, N, &px[0].m_c[0], weighted, (float)w[0], (float)w[1], (float)w[2], (float)w[3], errs_si);
#elif BASISU_BC7E_HAS_NEON
								simd_detail::k1_estimate_partition_scores_impl<simd_detail::neon_traits>(mode, total_subsets, tp, N, &px[0].m_c[0], weighted, (float)w[0], (float)w[1], (float)w[2], (float)w[3], errs_si);
#endif
							st.m_k1_checks++;
							for (uint32_t part = 0; part < tp; part++)
							{
								if (errs_sc[part] != errs_si[part])
								{
									fprintf(stderr, "DIRECT K1 all_errs[%u] MISMATCH backend=%s mode=%u tp=%u wi=%u perc=%d kind=%u: sc=%llu si=%llu\n",
										part, bc7e_simd_backend_name(backend), mode, tp, wi, perc, blk_kind,
										(unsigned long long)errs_sc[part], (unsigned long long)errs_si[part]);
									return false;
								}
							}
						}
#endif
					}
				}
			}
		}
	}

	// -------------------------------------------------------------------------
	// 2. Direct K2 tests: evaluate_solution() for N={4,8,16} x linear/perceptual
	//    x opaque/alpha, non-multiple-of-4/8 num_pixels (exercises k2_eval_linear_n16_scalar_tail
	//    directly against independent scalar evaluate_solution!), explicit cross-lane midpoints
	//    for bsr32 vs ctz32 ties, full 16-entry guard-byte check, and 1e+10f sentinel non-vacuity!
	// -------------------------------------------------------------------------
	const uint32_t k2_Ns[3] = { 4, 8, 16 };
	const uint32_t* k2_weights_tbl[3] = { g_bc7_weights2, g_bc7_weights3, g_bc7_weights4 };
	uint64_t k2_lane_tie_hits_lin[3] = { 0, 0, 0 };  // linear exact lane-boundary ties: [0]=3<->4, [1]=7<->8, [2]=11<->12
	uint64_t k2_lane_tie_hits_perc[3] = { 0, 0, 0 }; // perceptual exact lane-boundary ties: [0]=3<->4, [1]=7<->8, [2]=11<->12

	for (uint32_t ni = 0; ni < 3; ni++)
	{
		const uint32_t N = k2_Ns[ni];
		for (int perc = 0; perc < 2; perc++)
		{
			for (int has_alpha = 0; has_alpha < 2; has_alpha++)
			{
				for (uint32_t tc = 0; tc < 48; tc++)
				{
					color_quad_i px[16];
					color_quad_i lo, hi;
					uint32_t pbits[2] = { tc & 1U, (tc >> 1) & 1U };
					// Vary num_pixels in 1..16 for ALL N including N==16 so k2_eval_linear_n16_scalar_tail is verified against independent scalar!
					uint32_t num_pixels = (tc < 4) ? 16U : (1U + (tc % 16U));
					uint32_t w[4] = { 1, 1, 1, 1 };

					color_cell_compressor_params ccp;
					color_cell_compressor_params_clear(&ccp);
					ccp.m_num_selector_weights = N;
					ccp.m_pSelector_weights = k2_weights_tbl[ni];
					ccp.m_comp_bits = 6;
					ccp.m_has_alpha = (has_alpha != 0);
					ccp.m_has_pbits = true;
					ccp.m_endpoints_share_pbit = false;
					ccp.m_perceptual = (perc != 0);

					uint32_t tc1_pal[16] = {};
					if (tc == 0)
					{
						// Exact all-way tie (lo == hi -> ALL N palette entries identical -> forces bsr32=N-1 linear vs ctz32=0 perceptual!)
						lo.m_c[0] = 40; lo.m_c[1] = 40; lo.m_c[2] = 40; lo.m_c[3] = 40;
						hi = lo;
						for (uint32_t i = 0; i < 16; i++) { px[i].m_c[0] = 100; px[i].m_c[1] = 100; px[i].m_c[2] = 100; px[i].m_c[3] = 100; }
					}
					else if (tc == 1)
					{
						// Guaranteed exact integer midpoints across SIMD 4/8-lane boundaries (3<->4, 7<->8, 11<->12)!
						// With pbits={0,0}, comp_bits=6, lo=0, hi=16: scale_color() expands quantMin=0 -> 0 and quantMax=32 -> 64,
						// so pal[s] == k2_weights_tbl[ni][s] exactly, and every target lane boundary pair sums to an even integer!
						// For perceptual+alpha, vary alpha only (RGB=0 -> dl=dcr=dcb=0, da=exact integer) so perceptual error
						// has 0-ULP exact ties at every boundary (testing ctz32), while linear tests exact integer RGB/RGBA ties!
						pbits[0] = 0; pbits[1] = 0;
						lo.m_c[0] = 0; lo.m_c[1] = 0; lo.m_c[2] = 0; lo.m_c[3] = 0;
						const bool alpha_only_tie = (perc != 0) && (has_alpha != 0);
						hi.m_c[0] = alpha_only_tie ? 0 : 16;
						hi.m_c[1] = alpha_only_tie ? 0 : 16;
						hi.m_c[2] = alpha_only_tie ? 0 : 16;
						hi.m_c[3] = 16;
						color_quad_i qLo, qHi;
						for (int c = 0; c < 4; c++)
						{
							qLo.m_c[c] = (lo.m_c[c] << 1) | pbits[0];
							qHi.m_c[c] = (hi.m_c[c] << 1) | pbits[1];
						}
						const color_quad_i actualLo = scale_color(&qLo, &ccp);
						const color_quad_i actualHi = scale_color(&qHi, &ccp);
						const int ref_ch = alpha_only_tie ? 3 : 0;
						tc1_pal[0] = (uint32_t)actualLo.m_c[ref_ch];
						tc1_pal[N - 1] = (uint32_t)actualHi.m_c[ref_ch];
						for (uint32_t s = 1; s < N - 1; s++)
							tc1_pal[s] = (uint32_t)floorf(((float)actualLo.m_c[ref_ch] * (64.0f - (float)k2_weights_tbl[ni][s]) + (float)actualHi.m_c[ref_ch] * (float)k2_weights_tbl[ni][s] + 32.0f) * (1.0f / 64.0f));
						for (uint32_t i = 0; i < 16; i++)
						{
							uint32_t s = i % (N - 1);
							int mid = (int)((tc1_pal[s] + tc1_pal[s + 1]) / 2u);
							px[i].m_c[0] = alpha_only_tie ? 0 : mid;
							px[i].m_c[1] = alpha_only_tie ? 0 : mid;
							px[i].m_c[2] = alpha_only_tie ? 0 : mid;
							px[i].m_c[3] = mid;
						}
					}
					else if (tc == 2)
					{
						// Guaranteed 1e+10f perceptual sentinel trigger
						lo.m_c[0] = 0; lo.m_c[1] = 0; lo.m_c[2] = 0; lo.m_c[3] = 0;
						hi.m_c[0] = 0; hi.m_c[1] = 0; hi.m_c[2] = 0; hi.m_c[3] = 0;
						for (uint32_t i = 0; i < 16; i++) { px[i].m_c[0] = 255; px[i].m_c[1] = 255; px[i].m_c[2] = 255; px[i].m_c[3] = 255; }
						w[0] = 1000000u; w[1] = 1000000u; w[2] = 1000000u; w[3] = 1000000u;
					}
					else if (tc == 3)
					{
						// Zero weights {0,0,0,0} -> all errors 0.0f -> full N-way tie!
						lo.m_c[0] = 5; lo.m_c[1] = 10; lo.m_c[2] = 15; lo.m_c[3] = 20;
						hi.m_c[0] = 50; hi.m_c[1] = 55; hi.m_c[2] = 60; hi.m_c[3] = 63;
						for (uint32_t i = 0; i < 16; i++) { px[i].m_c[0] = (int)(i * 16); px[i].m_c[1] = 255 - (int)(i * 15); px[i].m_c[2] = 128; px[i].m_c[3] = 200; }
						w[0] = 0; w[1] = 0; w[2] = 0; w[3] = 0;
					}
					else
					{
						uint64_t r0 = bc7e_st_splitmix64(rng), r1 = bc7e_st_splitmix64(rng);
						lo.m_c[0] = (int)(r0 & 63); lo.m_c[1] = (int)((r0 >> 6) & 63); lo.m_c[2] = (int)((r0 >> 12) & 63); lo.m_c[3] = (int)((r0 >> 18) & 63);
						hi.m_c[0] = (int)(r1 & 63); hi.m_c[1] = (int)((r1 >> 6) & 63); hi.m_c[2] = (int)((r1 >> 12) & 63); hi.m_c[3] = (int)((r1 >> 18) & 63);
						for (uint32_t i = 0; i < 16; i++)
						{
							uint64_t rp = bc7e_st_splitmix64(rng);
							px[i].m_c[0] = (int)(rp & 255); px[i].m_c[1] = (int)((rp >> 8) & 255);
							px[i].m_c[2] = (int)((rp >> 16) & 255); px[i].m_c[3] = (int)((rp >> 24) & 255);
						}
						if (tc & 1) { w[0] = 5; w[1] = 7; w[2] = 3; w[3] = 9; }
					}

					for (int c = 0; c < 4; c++) ccp.m_weights[c] = w[c];

					int32_t sel_sc[16], tmp_sc[16], sel_si[16], tmp_si[16];
					memset(sel_sc, 0xCC, sizeof(sel_sc)); memset(tmp_sc, 0xCC, sizeof(tmp_sc));
					memset(sel_si, 0xCC, sizeof(sel_si)); memset(tmp_si, 0xCC, sizeof(tmp_si));

					color_cell_compressor_results res_sc, res_si;
					memset(&res_sc, 0, sizeof(res_sc)); memset(&res_si, 0, sizeof(res_si));
					res_sc.m_best_overall_err = UINT64_MAX; res_sc.m_pSelectors = sel_sc; res_sc.m_pSelectors_temp = tmp_sc;
					res_si.m_best_overall_err = UINT64_MAX; res_si.m_pSelectors = sel_si; res_si.m_pSelectors_temp = tmp_si;

					bc7e_set_simd_backend_override(bc7e_simd_backend::cScalar);
					const uint64_t err_sc = evaluate_solution(&lo, &hi, pbits, &ccp, &res_sc, num_pixels, px);

					bc7e_set_simd_backend_override(backend);
					const uint64_t err_si = evaluate_solution(&lo, &hi, pbits, &ccp, &res_si, num_pixels, px);

					st.m_k2_checks++;
					if (perc && tc == 2 && err_sc >= (uint64_t)num_pixels * 10000000000ULL)
						st.m_k2_sentinel_hits[ni]++;

					// Compare full 16-entry buffers (including 0xCC tail guards beyond num_pixels!) and m_pSelectors!
					if (err_sc != err_si || memcmp(tmp_sc, tmp_si, sizeof(tmp_sc)) != 0 || memcmp(sel_sc, sel_si, sizeof(sel_sc)) != 0)
					{
						fprintf(stderr, "DIRECT K2 MISMATCH backend=%s N=%u perc=%d alpha=%d tc=%u np=%u: err sc=%llu si=%llu\n",
							bc7e_simd_backend_name(backend), N, perc, has_alpha, tc, num_pixels,
							(unsigned long long)err_sc, (unsigned long long)err_si);
						return false;
					}

					// Verify tc==1 truly hit exact lane-boundary midpoint ties (3<->4, 7<->8, 11<->12) with expected tie-break:
					// - linear N=16 (RGB/RGBA) uses analytical projection (selects lower index s on err0==err1)
					// - linear N=8 (RGB/RGBA) uses full palette <= / bsr32 (selects higher index s+1)
					// - perceptual+alpha (alpha-only exact tie) uses full palette < / ctz32 (selects lower index s)
					// (perceptual RGB-only has 1-ULP Y=.2126*r+.7152*g+.0722*b rounding so exact tie isn't expected, though scalar==SIMD is still asserted above)
					if ((tc == 1) && (!perc || has_alpha))
					{
						static const uint32_t k_boundaries[3] = { 3u, 7u, 11u };
						for (uint32_t bi = 0; bi < 3u; bi++)
						{
							const uint32_t s = k_boundaries[bi];
							if (s + 1u < N)
							{
								const int32_t want_sel = (perc || (N == 16u)) ? (int32_t)s : (int32_t)(s + 1u);
								if ((((tc1_pal[s] + tc1_pal[s + 1u]) & 1u) != 0u) || (sel_sc[s] != want_sel))
								{
									fprintf(stderr, "DIRECT K2 LANE-BOUNDARY TIE FAIL backend=%s N=%u perc=%d alpha=%d boundary=%u<->%u pal=(%u,%u) sel=%d want=%d\n",
										bc7e_simd_backend_name(backend), N, perc, has_alpha, s, s + 1u, tc1_pal[s], tc1_pal[s + 1u], sel_sc[s], want_sel);
									return false;
								}
								if (perc)
									k2_lane_tie_hits_perc[bi]++;
								else
									k2_lane_tie_hits_lin[bi]++;
							}
						}
					}
				}
			}
		}
	}

	if (k2_lane_tie_hits_lin[0] == 0 || k2_lane_tie_hits_lin[1] == 0 || k2_lane_tie_hits_lin[2] == 0 ||
		k2_lane_tie_hits_perc[0] == 0 || k2_lane_tie_hits_perc[1] == 0 || k2_lane_tie_hits_perc[2] == 0)
	{
		fprintf(stderr, "DIRECT K2 NON-VACUITY FAIL: lane-boundary tie hits lin=(%llu,%llu,%llu) perc=(%llu,%llu,%llu)\n",
			(unsigned long long)k2_lane_tie_hits_lin[0], (unsigned long long)k2_lane_tie_hits_lin[1], (unsigned long long)k2_lane_tie_hits_lin[2],
			(unsigned long long)k2_lane_tie_hits_perc[0], (unsigned long long)k2_lane_tie_hits_perc[1], (unsigned long long)k2_lane_tie_hits_perc[2]);
		return false;
	}

	if (st.m_k2_sentinel_hits[0] == 0 || st.m_k2_sentinel_hits[1] == 0 || st.m_k2_sentinel_hits[2] == 0)
	{
		fprintf(stderr, "DIRECT K2 NON-VACUITY FAIL: 1e+10f sentinel hits = (%llu, %llu, %llu)\n",
			(unsigned long long)st.m_k2_sentinel_hits[0], (unsigned long long)st.m_k2_sentinel_hits[1], (unsigned long long)st.m_k2_sentinel_hits[2]);
		return false;
	}

	// -------------------------------------------------------------------------
	// 3. Direct K3 tests: k3_pack_alpha16_* + k3_eval_alpha16_* + k3_unpack_sels16_*
	//    for num_vals={4,8}, equidistant ties (lowest index wins), weight_a <= 66051
	//    with forced be==255 boundary, PLUS real production Mode 4/5 overflow-guard
	//    parity check for weight_a in {66052, 100000, UINT32_MAX}!
	// -------------------------------------------------------------------------
#if BASISU_BC7E_HAS_SSE41 || BASISU_BC7E_HAS_NEON
	if (backend != bc7e_simd_backend::cScalar)
	{
		const uint32_t k3_num_vals[2] = { 4, 8 };
		const uint32_t k3_simd_weights[] = { 0u, 1u, 9u, 66051u };
		for (uint32_t nvi = 0; nvi < 2; nvi++)
		{
			const uint32_t nv = k3_num_vals[nvi];
			for (uint32_t wi = 0; wi < sizeof(k3_simd_weights) / sizeof(k3_simd_weights[0]); wi++)
			{
				const uint32_t wa = k3_simd_weights[wi];
				for (uint32_t tc = 0; tc < 32; tc++)
				{
					int32_t px_i32[16 * 4];
					memset(px_i32, 0, sizeof(px_i32));
					int32_t vals[8] = {};
					if (tc == 0)
					{
						// Forced be == 255 for all 16 pixels! (exact 255^2 * 66051 <= UINT32_MAX boundary)
						for (uint32_t i = 0; i < 16; i++) px_i32[i * 4 + 3] = 255;
						for (uint32_t s = 0; s < nv; s++) vals[s] = 0;
					}
					else if (tc == 1)
					{
						// Exact equidistant tie: pixel = 100, vals = {80, 120, 80, 120, ...} -> lowest selector 0 must win!
						for (uint32_t i = 0; i < 16; i++) px_i32[i * 4 + 3] = 100;
						for (uint32_t s = 0; s < nv; s++) vals[s] = (s & 1) ? 120 : 80;
					}
					else if (tc == 2)
					{
						// Exact equidistant tie at higher selector indices -> selector 2 must win!
						for (uint32_t i = 0; i < 16; i++) px_i32[i * 4 + 3] = 60;
						vals[0] = 0; vals[1] = 10; vals[2] = 50; vals[3] = 70;
						if (nv == 8) { vals[4] = 50; vals[5] = 70; vals[6] = 200; vals[7] = 255; }
					}
					else
					{
						for (uint32_t i = 0; i < 16; i++) px_i32[i * 4 + 3] = (int32_t)(bc7e_st_splitmix64(rng) & 255);
						uint32_t a0 = (uint32_t)(bc7e_st_splitmix64(rng) & 255);
						uint32_t a1 = (uint32_t)(bc7e_st_splitmix64(rng) & 255);
						const uint32_t* pw = (nv == 4) ? g_bc7_weights2 : g_bc7_weights3;
						for (uint32_t s = 0; s < nv; s++)
							vals[s] = (int32_t)((a0 * (64 - pw[s]) + a1 * pw[s] + 32) >> 6);
					}

					uint64_t err_sc = 0;
					int32_t sel_sc[16];
					for (uint32_t p = 0; p < 16; p++)
					{
						uint32_t be = UINT32_MAX;
						uint32_t bs = 0;
						for (uint32_t s = 0; s < nv; s++)
						{
							const int d = px_i32[p * 4 + 3] - vals[s];
							const uint32_t e = (uint32_t)(d < 0 ? -d : d);
							if (e < be) { be = e; bs = s; }
						}
						if (be == 255u && wa == 66051u)
							st.m_k3_be255_hits++;
						err_sc += (uint64_t)be * (uint64_t)be * (uint64_t)wa;
						sel_sc[p] = (int32_t)bs;
					}

					uint64_t err_si = 0;
					int32_t sel_si[16];
					memset(sel_si, 0xCC, sizeof(sel_si));
#if BASISU_BC7E_HAS_SSE41
					const __m128i a16 = simd_detail::k3_pack_alpha16_sse41(px_i32);
					__m128i sels_u8 = _mm_setzero_si128();
					err_si = simd_detail::k3_eval_alpha16_sse41(a16, vals, nv, wa, sels_u8);
					simd_detail::k3_unpack_sels16_sse41(sels_u8, sel_si);
#elif BASISU_BC7E_HAS_NEON
					const uint8x16_t a16 = simd_detail::k3_pack_alpha16_neon(px_i32);
					uint8x16_t sels_u8 = vdupq_n_u8(0);
					err_si = simd_detail::k3_eval_alpha16_neon(a16, vals, nv, wa, sels_u8);
					simd_detail::k3_unpack_sels16_neon(sels_u8, sel_si);
#endif
					st.m_k3_checks++;
					if (err_sc != err_si || memcmp(sel_sc, sel_si, sizeof(sel_sc)) != 0)
					{
						fprintf(stderr, "DIRECT K3 MISMATCH backend=%s nv=%u wa=%u tc=%u: sc=%llu si=%llu\n",
							bc7e_simd_backend_name(backend), nv, wa, tc,
							(unsigned long long)err_sc, (unsigned long long)err_si);
						return false;
					}
				}
			}
		}

		// Real production overflow-guard verification for weight_a > 66051u (modes 4 & 5, rot=0, alpha 0/255)
		const uint32_t k3_ovf_weights[3] = { 66052u, 100000u, UINT32_MAX };
		uint32_t ovf_px[16];
		for (uint32_t i = 0; i < 16; i++)
			ovf_px[i] = ((i * 17u) & 255u) | (((255u - i * 13u) & 255u) << 8) | (((i * 29u) & 255u) << 16) | (((i & 1u) ? 255u : 0u) << 24);
		const bool prev_cnt_en = bc7e_get_simd_dispatch_counters_enabled();
		bc7e_set_simd_dispatch_counters_enabled(true);
		for (uint32_t oi = 0; oi < 3; oi++)
		{
			for (uint32_t mode = 4; mode <= 5; mode++)
			{
				bc7e_compress_block_params p;
				bc7e_compress_block_params_init_fast(&p, false);
				p.m_alpha_settings.m_use_mode4 = true;
				p.m_alpha_settings.m_use_mode5 = true;
				p.m_uber_level = 2;
				for (int c = 0; c < 4; c++) p.m_weights[c] = k3_ovf_weights[oi];

				uint64_t b_sc[2] = {}, b_si[2] = {};
				bc7e_set_simd_backend_override(bc7e_simd_backend::cScalar);
				const uint64_t e_sc = bc7e_compress_block_single_mode(b_sc, ovf_px, &p, mode, -1, 0, 0);

				bc7e_set_simd_backend_override(backend);
				bc7e_reset_simd_dispatch_counters();
				const uint64_t e_si = bc7e_compress_block_single_mode(b_si, ovf_px, &p, mode, -1, 0, 0);
				const auto cnt = bc7e_get_simd_dispatch_counters();
				st.m_k3_checks++;
				if (e_sc != e_si || b_sc[0] != b_si[0] || b_sc[1] != b_si[1] || cnt.m_k3_scalar == 0 || cnt.m_k3_sse41 != 0 || cnt.m_k3_neon != 0)
				{
					fprintf(stderr, "DIRECT K3 OVERFLOW GUARD FAIL backend=%s mode=%u wa=%u sc=%llu si=%llu k3_cnt=(%llu,%llu,%llu)\n",
						bc7e_simd_backend_name(backend), mode, k3_ovf_weights[oi],
						(unsigned long long)e_sc, (unsigned long long)e_si,
						(unsigned long long)cnt.m_k3_scalar, (unsigned long long)cnt.m_k3_sse41, (unsigned long long)cnt.m_k3_neon);
					bc7e_set_simd_dispatch_counters_enabled(prev_cnt_en);
					return false;
				}
			}
		}
		bc7e_set_simd_dispatch_counters_enabled(prev_cnt_en);

		if (st.m_k3_be255_hits == 0)
		{
			fprintf(stderr, "DIRECT K3 NON-VACUITY FAIL: be==255 hits == 0\n");
			return false;
		}
	}
#endif

	return true;
}
#endif // BASISU_BC7E_ENABLE_SELF_TESTS

} // namespace bc7e_scalar
