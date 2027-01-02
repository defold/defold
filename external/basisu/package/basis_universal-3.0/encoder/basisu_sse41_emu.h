// File: basisu_sse41_emu.h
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
//
// Clean-room, self-contained C++17 scalar emulation of the 96 x86 SSE/SSE2/SSSE3/SSE4.1
// intrinsics (plus 4x4 float transpose) used by Basis Universal's 4-wide SIMD kernels.
//
// Design guarantees:
//   - Zero global symbols, zero exported symbols (every function is static inline in
//     namespace basisu::sse41_emu), zero COMDAT / LTO / LTCG / ODR / unity-build collisions.
//   - Zero macros defined (scoped macro remapping lives strictly in basisu_sse41_emu_map_begin.inl
//     and basisu_sse41_emu_map_end.inl), so this header can safely coexist with <smmintrin.h>
//     in the same translation unit (e.g. for bit-exact hardware parity unit tests).
//   - Strictly memcpy-based type punning (zero strict-aliasing UB, zero alignment UB).
//   - Unsigned arithmetic for wraparound integer ops (zero signed-overflow UBSan errors).
//   - Exact IEEE-754 / Intel x86 ISA semantics:
//     * minps/minss/minpd/minsd: (a < b) ? a : b  (returns b on NaN or +/-0.0 tie)
//     * maxps/maxss/maxpd/maxsd: (a > b) ? a : b  (returns b on NaN or +/-0.0 tie)
//     * Scalar *_ss / *_sd ops preserve upper lanes from operand a
//     * Ordered FP comparisons return all-1s (true) or 0 (false, including on NaN)
//     * blendv_ps / blendv_pd inspect the MSB (sign bit) of mask and copy raw bits
//     * sqrt_ps uses explicit sqrtf() (never double sqrt)
//   - Little-endian host byte order is assumed (matching Basis Universal's packed mask/shuffle layouts).
//   - FP contraction note: this header disables FP contraction via #pragma on Clang and MSVC.
//     On GCC, callers MUST disable FP contraction at TU scope (e.g. CLI -ffp-contract=off and/or
//     #pragma GCC optimize("fp-contract=off") BEFORE including fortified headers such as <string.h>).
//     Do NOT include this header before a runtime FP-contraction probe in the same TU.
#pragma once

#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
#error "basisu_sse41_emu.h requires a little-endian host"
#endif

#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#endif

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>

namespace basisu
{
namespace sse41_emu
{
	// Note: emu_m128i intentionally keeps natural 1-byte alignment (like __m128i_u) so callers casting
	// unaligned byte pointers to (const __m128i*) for _mm_loadu_si128 / _mm_loadl_epi64 / _mm_storeu_si128
	// / _mm_storel_epi64 never trigger UBSan -fsanitize=alignment. All loadu/storeu/loadl/storel functions
	// accept void* / const void* and use memcpy.
	struct emu_m128  { float   f[4];   };
	struct emu_m128d { double  d[2];   };
	struct emu_m128i { uint8_t u8[16]; };

	static_assert(sizeof(emu_m128)  == 16, "emu_m128 must be 16 bytes");
	static_assert(sizeof(emu_m128d) == 16, "emu_m128d must be 16 bytes");
	static_assert(sizeof(emu_m128i) == 16, "emu_m128i must be 16 bytes");

	// Internal raw bit-copy helpers (zero strict-aliasing UB, preserve NaN payloads & -0.0).
	static inline uint32_t f32_to_u32(float v)
	{
		uint32_t u;
		memcpy(&u, &v, sizeof(u));
		return u;
	}

	static inline float u32_to_f32(uint32_t u)
	{
		float v;
		memcpy(&v, &u, sizeof(v));
		return v;
	}

	static inline uint64_t f64_to_u64(double v)
	{
		uint64_t u;
		memcpy(&u, &v, sizeof(u));
		return u;
	}

	static inline double u64_to_f64(uint64_t u)
	{
		double v;
		memcpy(&v, &u, sizeof(v));
		return v;
	}

	//------------------------------------------------------------------------------------------------
	// 1. Float32 (SSE / SSE3 / SSE4.1) — 21 intrinsics + 4x4 transpose
	//------------------------------------------------------------------------------------------------

	static inline emu_m128 emu_mm_setzero_ps()
	{
		emu_m128 r = { { 0.0f, 0.0f, 0.0f, 0.0f } };
		return r;
	}

	static inline emu_m128 emu_mm_set1_ps(float a)
	{
		emu_m128 r = { { a, a, a, a } };
		return r;
	}

	static inline emu_m128 emu_mm_set_ps(float e3, float e2, float e1, float e0)
	{
		emu_m128 r = { { e0, e1, e2, e3 } };
		return r;
	}

	static inline emu_m128 emu_mm_loadu_ps(const void* p)
	{
		emu_m128 r;
		memcpy(r.f, p, 16);
		return r;
	}

	static inline void emu_mm_storeu_ps(void* p, emu_m128 a)
	{
		memcpy(p, a.f, 16);
	}

	static inline float emu_mm_cvtss_f32(emu_m128 a)
	{
		return a.f[0];
	}

	static inline emu_m128 emu_mm_add_ps(emu_m128 a, emu_m128 b)
	{
		emu_m128 r;
		for (int i = 0; i < 4; i++)
			r.f[i] = a.f[i] + b.f[i];
		return r;
	}

	static inline emu_m128 emu_mm_sub_ps(emu_m128 a, emu_m128 b)
	{
		emu_m128 r;
		for (int i = 0; i < 4; i++)
			r.f[i] = a.f[i] - b.f[i];
		return r;
	}

	static inline emu_m128 emu_mm_mul_ps(emu_m128 a, emu_m128 b)
	{
		emu_m128 r;
		for (int i = 0; i < 4; i++)
			r.f[i] = a.f[i] * b.f[i];
		return r;
	}

	static inline emu_m128 emu_mm_div_ps(emu_m128 a, emu_m128 b)
	{
		emu_m128 r;
		for (int i = 0; i < 4; i++)
			r.f[i] = a.f[i] / b.f[i];
		return r;
	}

	static inline emu_m128 emu_mm_sqrt_ps(emu_m128 a)
	{
		emu_m128 r;
		for (int i = 0; i < 4; i++)
			r.f[i] = sqrtf(a.f[i]);
		return r;
	}

	static inline emu_m128 emu_mm_add_ss(emu_m128 a, emu_m128 b)
	{
		emu_m128 r = a;
		r.f[0] = a.f[0] + b.f[0];
		return r;
	}

	// Exact x86 MINPS: returns b when either operand is NaN or when comparing +0.0 and -0.0.
	static inline emu_m128 emu_mm_min_ps(emu_m128 a, emu_m128 b)
	{
		emu_m128 r;
		for (int i = 0; i < 4; i++)
		{
			const uint32_t bits = (a.f[i] < b.f[i]) ? f32_to_u32(a.f[i]) : f32_to_u32(b.f[i]);
			r.f[i] = u32_to_f32(bits);
		}
		return r;
	}

	// Exact x86 MAXPS: returns b when either operand is NaN or when comparing +0.0 and -0.0.
	static inline emu_m128 emu_mm_max_ps(emu_m128 a, emu_m128 b)
	{
		emu_m128 r;
		for (int i = 0; i < 4; i++)
		{
			const uint32_t bits = (a.f[i] > b.f[i]) ? f32_to_u32(a.f[i]) : f32_to_u32(b.f[i]);
			r.f[i] = u32_to_f32(bits);
		}
		return r;
	}

	static inline emu_m128 emu_mm_min_ss(emu_m128 a, emu_m128 b)
	{
		emu_m128 r = a;
		const uint32_t bits = (a.f[0] < b.f[0]) ? f32_to_u32(a.f[0]) : f32_to_u32(b.f[0]);
		r.f[0] = u32_to_f32(bits);
		return r;
	}

	static inline emu_m128 emu_mm_max_ss(emu_m128 a, emu_m128 b)
	{
		emu_m128 r = a;
		const uint32_t bits = (a.f[0] > b.f[0]) ? f32_to_u32(a.f[0]) : f32_to_u32(b.f[0]);
		r.f[0] = u32_to_f32(bits);
		return r;
	}

	static inline emu_m128 emu_mm_cmpgt_ps(emu_m128 a, emu_m128 b)
	{
		emu_m128 r;
		for (int i = 0; i < 4; i++)
			r.f[i] = u32_to_f32((a.f[i] > b.f[i]) ? 0xFFFFFFFFu : 0u);
		return r;
	}

	static inline emu_m128 emu_mm_blendv_ps(emu_m128 a, emu_m128 b, emu_m128 mask)
	{
		emu_m128 r;
		for (int i = 0; i < 4; i++)
		{
			const uint32_t mb = f32_to_u32(mask.f[i]);
			r.f[i] = u32_to_f32((mb & 0x80000000u) ? f32_to_u32(b.f[i]) : f32_to_u32(a.f[i]));
		}
		return r;
	}

	static inline emu_m128 emu_mm_movehdup_ps(emu_m128 a)
	{
		uint32_t u[4], o[4];
		memcpy(u, a.f, 16);
		o[0] = u[1];
		o[1] = u[1];
		o[2] = u[3];
		o[3] = u[3];
		emu_m128 r;
		memcpy(r.f, o, 16);
		return r;
	}

	static inline emu_m128 emu_mm_movehl_ps(emu_m128 a, emu_m128 b)
	{
		uint32_t ua[4], ub[4], o[4];
		memcpy(ua, a.f, 16);
		memcpy(ub, b.f, 16);
		o[0] = ub[2];
		o[1] = ub[3];
		o[2] = ua[2];
		o[3] = ua[3];
		emu_m128 r;
		memcpy(r.f, o, 16);
		return r;
	}

	static inline emu_m128 emu_mm_shuffle_ps(emu_m128 a, emu_m128 b, int imm8)
	{
		const unsigned imm = (unsigned)imm8;
		uint32_t ua[4], ub[4], o[4];
		memcpy(ua, a.f, 16);
		memcpy(ub, b.f, 16);
		o[0] = ua[(imm >> 0) & 3u];
		o[1] = ua[(imm >> 2) & 3u];
		o[2] = ub[(imm >> 4) & 3u];
		o[3] = ub[(imm >> 6) & 3u];
		emu_m128 r;
		memcpy(r.f, o, 16);
		return r;
	}

	static inline void emu_transpose4_ps(emu_m128& row0, emu_m128& row1, emu_m128& row2, emu_m128& row3)
	{
		uint32_t u0[4], u1[4], u2[4], u3[4];
		memcpy(u0, row0.f, 16);
		memcpy(u1, row1.f, 16);
		memcpy(u2, row2.f, 16);
		memcpy(u3, row3.f, 16);
		const uint32_t t0[4] = { u0[0], u1[0], u2[0], u3[0] };
		const uint32_t t1[4] = { u0[1], u1[1], u2[1], u3[1] };
		const uint32_t t2[4] = { u0[2], u1[2], u2[2], u3[2] };
		const uint32_t t3[4] = { u0[3], u1[3], u2[3], u3[3] };
		memcpy(row0.f, t0, 16);
		memcpy(row1.f, t1, 16);
		memcpy(row2.f, t2, 16);
		memcpy(row3.f, t3, 16);
	}

	//------------------------------------------------------------------------------------------------
	// 2. Float64 (SSE2 / SSE4.1) — 20 intrinsics
	//------------------------------------------------------------------------------------------------

	static inline emu_m128d emu_mm_setzero_pd()
	{
		emu_m128d r = { { 0.0, 0.0 } };
		return r;
	}

	static inline emu_m128d emu_mm_set1_pd(double a)
	{
		emu_m128d r = { { a, a } };
		return r;
	}

	static inline emu_m128d emu_mm_set_pd(double e1, double e0)
	{
		emu_m128d r = { { e0, e1 } };
		return r;
	}

	static inline emu_m128d emu_mm_loadu_pd(const void* p)
	{
		emu_m128d r;
		memcpy(r.d, p, 16);
		return r;
	}

	static inline void emu_mm_storeu_pd(void* p, emu_m128d a)
	{
		memcpy(p, a.d, 16);
	}

	static inline double emu_mm_cvtsd_f64(emu_m128d a)
	{
		return a.d[0];
	}

	static inline emu_m128d emu_mm_add_pd(emu_m128d a, emu_m128d b)
	{
		emu_m128d r = { { a.d[0] + b.d[0], a.d[1] + b.d[1] } };
		return r;
	}

	static inline emu_m128d emu_mm_sub_pd(emu_m128d a, emu_m128d b)
	{
		emu_m128d r = { { a.d[0] - b.d[0], a.d[1] - b.d[1] } };
		return r;
	}

	static inline emu_m128d emu_mm_mul_pd(emu_m128d a, emu_m128d b)
	{
		emu_m128d r = { { a.d[0] * b.d[0], a.d[1] * b.d[1] } };
		return r;
	}

	static inline emu_m128d emu_mm_div_pd(emu_m128d a, emu_m128d b)
	{
		emu_m128d r = { { a.d[0] / b.d[0], a.d[1] / b.d[1] } };
		return r;
	}

	static inline emu_m128d emu_mm_add_sd(emu_m128d a, emu_m128d b)
	{
		emu_m128d r = a;
		r.d[0] = a.d[0] + b.d[0];
		return r;
	}

	static inline emu_m128d emu_mm_min_pd(emu_m128d a, emu_m128d b)
	{
		emu_m128d r;
		for (int i = 0; i < 2; i++)
		{
			const uint64_t bits = (a.d[i] < b.d[i]) ? f64_to_u64(a.d[i]) : f64_to_u64(b.d[i]);
			r.d[i] = u64_to_f64(bits);
		}
		return r;
	}

	static inline emu_m128d emu_mm_max_pd(emu_m128d a, emu_m128d b)
	{
		emu_m128d r;
		for (int i = 0; i < 2; i++)
		{
			const uint64_t bits = (a.d[i] > b.d[i]) ? f64_to_u64(a.d[i]) : f64_to_u64(b.d[i]);
			r.d[i] = u64_to_f64(bits);
		}
		return r;
	}

	static inline emu_m128d emu_mm_min_sd(emu_m128d a, emu_m128d b)
	{
		emu_m128d r = a;
		const uint64_t bits = (a.d[0] < b.d[0]) ? f64_to_u64(a.d[0]) : f64_to_u64(b.d[0]);
		r.d[0] = u64_to_f64(bits);
		return r;
	}

	static inline emu_m128d emu_mm_max_sd(emu_m128d a, emu_m128d b)
	{
		emu_m128d r = a;
		const uint64_t bits = (a.d[0] > b.d[0]) ? f64_to_u64(a.d[0]) : f64_to_u64(b.d[0]);
		r.d[0] = u64_to_f64(bits);
		return r;
	}

	static inline emu_m128d emu_mm_cmpgt_pd(emu_m128d a, emu_m128d b)
	{
		emu_m128d r;
		for (int i = 0; i < 2; i++)
			r.d[i] = u64_to_f64((a.d[i] > b.d[i]) ? 0xFFFFFFFFFFFFFFFFULL : 0ULL);
		return r;
	}

	static inline emu_m128d emu_mm_cmpge_pd(emu_m128d a, emu_m128d b)
	{
		emu_m128d r;
		for (int i = 0; i < 2; i++)
			r.d[i] = u64_to_f64((a.d[i] >= b.d[i]) ? 0xFFFFFFFFFFFFFFFFULL : 0ULL);
		return r;
	}

	static inline emu_m128d emu_mm_cmple_pd(emu_m128d a, emu_m128d b)
	{
		emu_m128d r;
		for (int i = 0; i < 2; i++)
			r.d[i] = u64_to_f64((a.d[i] <= b.d[i]) ? 0xFFFFFFFFFFFFFFFFULL : 0ULL);
		return r;
	}

	static inline emu_m128d emu_mm_blendv_pd(emu_m128d a, emu_m128d b, emu_m128d mask)
	{
		emu_m128d r;
		for (int i = 0; i < 2; i++)
		{
			const uint64_t mb = f64_to_u64(mask.d[i]);
			r.d[i] = u64_to_f64((mb & 0x8000000000000000ULL) ? f64_to_u64(b.d[i]) : f64_to_u64(a.d[i]));
		}
		return r;
	}

	static inline emu_m128d emu_mm_unpackhi_pd(emu_m128d a, emu_m128d b)
	{
		uint64_t ua[2], ub[2], o[2];
		memcpy(ua, a.d, 16);
		memcpy(ub, b.d, 16);
		o[0] = ua[1];
		o[1] = ub[1];
		emu_m128d r;
		memcpy(r.d, o, 16);
		return r;
	}

	//------------------------------------------------------------------------------------------------
	// 3. Casts & Type Conversions — 8 intrinsics
	//------------------------------------------------------------------------------------------------

	static inline emu_m128i emu_mm_castps_si128(emu_m128 a)
	{
		emu_m128i r;
		memcpy(r.u8, a.f, 16);
		return r;
	}

	static inline emu_m128 emu_mm_castsi128_ps(emu_m128i a)
	{
		emu_m128 r;
		memcpy(r.f, a.u8, 16);
		return r;
	}

	static inline emu_m128d emu_mm_cvtps_pd(emu_m128 a)
	{
		emu_m128d r = { { (double)a.f[0], (double)a.f[1] } };
		return r;
	}

	static inline emu_m128 emu_mm_cvtepi32_ps(emu_m128i a)
	{
		int32_t v[4];
		memcpy(v, a.u8, 16);
		emu_m128 r = { { (float)v[0], (float)v[1], (float)v[2], (float)v[3] } };
		return r;
	}

	static inline emu_m128i emu_mm_cvtepu8_epi16(emu_m128i a)
	{
		uint16_t o[8];
		for (int i = 0; i < 8; i++)
			o[i] = (uint16_t)a.u8[i];
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_cvtepi16_epi32(emu_m128i a)
	{
		int16_t v[8];
		memcpy(v, a.u8, 16);
		int32_t o[4] = { (int32_t)v[0], (int32_t)v[1], (int32_t)v[2], (int32_t)v[3] };
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_cvtepu16_epi32(emu_m128i a)
	{
		uint16_t v[8];
		memcpy(v, a.u8, 16);
		uint32_t o[4] = { (uint32_t)v[0], (uint32_t)v[1], (uint32_t)v[2], (uint32_t)v[3] };
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline int emu_mm_cvtsi128_si32(emu_m128i a)
	{
		int32_t v;
		memcpy(&v, a.u8, 4);
		return (int)v;
	}

	//------------------------------------------------------------------------------------------------
	// 4. Integer Set / Load / Store / Extract — 16 intrinsics
	//------------------------------------------------------------------------------------------------

	static inline emu_m128i emu_mm_setzero_si128()
	{
		emu_m128i r = { { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 } };
		return r;
	}

	static inline emu_m128i emu_mm_set1_epi8(char a)
	{
		emu_m128i r;
		const uint8_t u = (uint8_t)a;
		for (int i = 0; i < 16; i++)
			r.u8[i] = u;
		return r;
	}

	static inline emu_m128i emu_mm_set1_epi16(short a)
	{
		const int16_t v = (int16_t)a;
		const int16_t o[8] = { v, v, v, v, v, v, v, v };
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_set1_epi32(int a)
	{
		const int32_t v = (int32_t)a;
		const int32_t o[4] = { v, v, v, v };
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_set1_epi64x(long long a)
	{
		const int64_t v = (int64_t)a;
		const int64_t o[2] = { v, v };
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_set_epi16(short e7, short e6, short e5, short e4, short e3, short e2, short e1, short e0)
	{
		const int16_t o[8] = {
			(int16_t)e0, (int16_t)e1, (int16_t)e2, (int16_t)e3,
			(int16_t)e4, (int16_t)e5, (int16_t)e6, (int16_t)e7
		};
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_set_epi32(int e3, int e2, int e1, int e0)
	{
		const int32_t o[4] = { (int32_t)e0, (int32_t)e1, (int32_t)e2, (int32_t)e3 };
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_setr_epi8(
		char e0, char e1, char e2, char e3, char e4, char e5, char e6, char e7,
		char e8, char e9, char e10, char e11, char e12, char e13, char e14, char e15)
	{
		emu_m128i r = { {
			(uint8_t)e0, (uint8_t)e1, (uint8_t)e2, (uint8_t)e3,
			(uint8_t)e4, (uint8_t)e5, (uint8_t)e6, (uint8_t)e7,
			(uint8_t)e8, (uint8_t)e9, (uint8_t)e10, (uint8_t)e11,
			(uint8_t)e12, (uint8_t)e13, (uint8_t)e14, (uint8_t)e15
		} };
		return r;
	}

	static inline emu_m128i emu_mm_setr_epi16(short e0, short e1, short e2, short e3, short e4, short e5, short e6, short e7)
	{
		const int16_t o[8] = {
			(int16_t)e0, (int16_t)e1, (int16_t)e2, (int16_t)e3,
			(int16_t)e4, (int16_t)e5, (int16_t)e6, (int16_t)e7
		};
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_loadu_si128(const void* p)
	{
		emu_m128i r;
		memcpy(r.u8, p, 16);
		return r;
	}

	static inline void emu_mm_storeu_si128(void* p, emu_m128i a)
	{
		memcpy(p, a.u8, 16);
	}

	static inline emu_m128i emu_mm_loadl_epi64(const void* p)
	{
		emu_m128i r = emu_mm_setzero_si128();
		memcpy(r.u8, p, 8);
		return r;
	}

	static inline void emu_mm_storel_epi64(void* p, emu_m128i a)
	{
		memcpy(p, a.u8, 8);
	}

	static inline int emu_mm_extract_epi8(emu_m128i a, int imm8)
	{
		return (int)(uint32_t)a.u8[imm8 & 15];
	}

	static inline int emu_mm_extract_epi16(emu_m128i a, int imm8)
	{
		uint16_t v[8];
		memcpy(v, a.u8, 16);
		return (int)(uint32_t)v[imm8 & 7];
	}

	static inline int emu_mm_extract_epi32(emu_m128i a, int imm8)
	{
		int32_t v[4];
		memcpy(v, a.u8, 16);
		return (int)v[imm8 & 3];
	}

	//------------------------------------------------------------------------------------------------
	// 5. Integer Bitwise / Compare / Min-Max / Movemask — 8 intrinsics
	//------------------------------------------------------------------------------------------------

	static inline emu_m128i emu_mm_and_si128(emu_m128i a, emu_m128i b)
	{
		uint64_t va[2], vb[2], o[2];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		o[0] = va[0] & vb[0];
		o[1] = va[1] & vb[1];
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_or_si128(emu_m128i a, emu_m128i b)
	{
		uint64_t va[2], vb[2], o[2];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		o[0] = va[0] | vb[0];
		o[1] = va[1] | vb[1];
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_xor_si128(emu_m128i a, emu_m128i b)
	{
		uint64_t va[2], vb[2], o[2];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		o[0] = va[0] ^ vb[0];
		o[1] = va[1] ^ vb[1];
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_cmpeq_epi8(emu_m128i a, emu_m128i b)
	{
		emu_m128i r;
		for (int i = 0; i < 16; i++)
			r.u8[i] = (a.u8[i] == b.u8[i]) ? 0xFFu : 0x00u;
		return r;
	}

	static inline emu_m128i emu_mm_min_epu8(emu_m128i a, emu_m128i b)
	{
		emu_m128i r;
		for (int i = 0; i < 16; i++)
			r.u8[i] = (a.u8[i] < b.u8[i]) ? a.u8[i] : b.u8[i];
		return r;
	}

	static inline emu_m128i emu_mm_max_epu8(emu_m128i a, emu_m128i b)
	{
		emu_m128i r;
		for (int i = 0; i < 16; i++)
			r.u8[i] = (a.u8[i] > b.u8[i]) ? a.u8[i] : b.u8[i];
		return r;
	}

	static inline emu_m128i emu_mm_min_epu32(emu_m128i a, emu_m128i b)
	{
		uint32_t va[4], vb[4], o[4];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		for (int i = 0; i < 4; i++)
			o[i] = (va[i] < vb[i]) ? va[i] : vb[i];
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline int emu_mm_movemask_epi8(emu_m128i a)
	{
		uint32_t m = 0;
		for (int i = 0; i < 16; i++)
			m |= ((uint32_t)(a.u8[i] >> 7) << (unsigned)i);
		return (int)m;
	}

	//------------------------------------------------------------------------------------------------
	// 6. Integer Arithmetic (Wraparound, Saturating, Horizontal, Multiply-Add, SAD) — 13 intrinsics
	//------------------------------------------------------------------------------------------------

	static inline emu_m128i emu_mm_add_epi8(emu_m128i a, emu_m128i b)
	{
		emu_m128i r;
		for (int i = 0; i < 16; i++)
			r.u8[i] = (uint8_t)(a.u8[i] + b.u8[i]);
		return r;
	}

	static inline emu_m128i emu_mm_sub_epi8(emu_m128i a, emu_m128i b)
	{
		emu_m128i r;
		for (int i = 0; i < 16; i++)
			r.u8[i] = (uint8_t)(a.u8[i] - b.u8[i]);
		return r;
	}

	static inline emu_m128i emu_mm_add_epi16(emu_m128i a, emu_m128i b)
	{
		uint16_t va[8], vb[8], o[8];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		for (int i = 0; i < 8; i++)
			o[i] = (uint16_t)(va[i] + vb[i]);
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_sub_epi16(emu_m128i a, emu_m128i b)
	{
		uint16_t va[8], vb[8], o[8];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		for (int i = 0; i < 8; i++)
			o[i] = (uint16_t)(va[i] - vb[i]);
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_mullo_epi16(emu_m128i a, emu_m128i b)
	{
		uint16_t va[8], vb[8], o[8];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		for (int i = 0; i < 8; i++)
			o[i] = (uint16_t)((uint32_t)va[i] * (uint32_t)vb[i]);
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_add_epi32(emu_m128i a, emu_m128i b)
	{
		uint32_t va[4], vb[4], o[4];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		for (int i = 0; i < 4; i++)
			o[i] = va[i] + vb[i];
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_sub_epi32(emu_m128i a, emu_m128i b)
	{
		uint32_t va[4], vb[4], o[4];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		for (int i = 0; i < 4; i++)
			o[i] = va[i] - vb[i];
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_mullo_epi32(emu_m128i a, emu_m128i b)
	{
		uint32_t va[4], vb[4], o[4];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		for (int i = 0; i < 4; i++)
			o[i] = va[i] * vb[i];
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_hadd_epi32(emu_m128i a, emu_m128i b)
	{
		uint32_t va[4], vb[4], o[4];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		o[0] = va[0] + va[1];
		o[1] = va[2] + va[3];
		o[2] = vb[0] + vb[1];
		o[3] = vb[2] + vb[3];
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	// PMADDWD: signed 16-bit pair products summed with 32-bit wraparound (computed in int64_t -> zero signed overflow UB).
	static inline emu_m128i emu_mm_madd_epi16(emu_m128i a, emu_m128i b)
	{
		int16_t va[8], vb[8];
		uint32_t o[4];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		for (int i = 0; i < 4; i++)
		{
			const int64_t p0 = (int64_t)va[2 * i]     * (int64_t)vb[2 * i];
			const int64_t p1 = (int64_t)va[2 * i + 1] * (int64_t)vb[2 * i + 1];
			o[i] = (uint32_t)(p0 + p1);
		}
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	// PMADDUBSW: a is unsigned uint8_t, b is signed int8_t, pair sum signed-saturated to [-32768, 32767].
	static inline emu_m128i emu_mm_maddubs_epi16(emu_m128i a, emu_m128i b)
	{
		int16_t o[8];
		for (int i = 0; i < 8; i++)
		{
			int32_t sum =
				(int32_t)a.u8[2 * i]     * (int32_t)(int8_t)b.u8[2 * i] +
				(int32_t)a.u8[2 * i + 1] * (int32_t)(int8_t)b.u8[2 * i + 1];
			if (sum > 32767)
				sum = 32767;
			else if (sum < -32768)
				sum = -32768;
			o[i] = (int16_t)sum;
		}
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	// PACKUSWB: signed int16_t clamped to [0, 255].
	static inline emu_m128i emu_mm_packus_epi16(emu_m128i a, emu_m128i b)
	{
		int16_t va[8], vb[8];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		emu_m128i r;
		for (int i = 0; i < 8; i++)
		{
			const int32_t v = va[i];
			r.u8[i] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
		}
		for (int i = 0; i < 8; i++)
		{
			const int32_t v = vb[i];
			r.u8[8 + i] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
		}
		return r;
	}

	// PSADBW: sum of absolute differences for bytes [0..7] -> u64[0] and [8..15] -> u64[1].
	static inline emu_m128i emu_mm_sad_epu8(emu_m128i a, emu_m128i b)
	{
		uint64_t s0 = 0, s1 = 0;
		for (int i = 0; i < 8; i++)
		{
			const int d = (int)a.u8[i] - (int)b.u8[i];
			s0 += (uint64_t)(d < 0 ? -d : d);
		}
		for (int i = 8; i < 16; i++)
		{
			const int d = (int)a.u8[i] - (int)b.u8[i];
			s1 += (uint64_t)(d < 0 ? -d : d);
		}
		const uint64_t o[2] = { s0, s1 };
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	//------------------------------------------------------------------------------------------------
	// 7. Integer Shifts, Shuffles & Unpacks — 10 intrinsics
	//------------------------------------------------------------------------------------------------

	static inline emu_m128i emu_mm_slli_epi16(emu_m128i a, int imm8)
	{
		if ((imm8 < 0) || (imm8 >= 16))
			return emu_mm_setzero_si128();
		const unsigned cnt = (unsigned)imm8;
		uint16_t va[8], o[8];
		memcpy(va, a.u8, 16);
		for (int i = 0; i < 8; i++)
			o[i] = (uint16_t)((uint32_t)va[i] << cnt);
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_srli_epi16(emu_m128i a, int imm8)
	{
		if ((imm8 < 0) || (imm8 >= 16))
			return emu_mm_setzero_si128();
		const unsigned cnt = (unsigned)imm8;
		uint16_t va[8], o[8];
		memcpy(va, a.u8, 16);
		for (int i = 0; i < 8; i++)
			o[i] = (uint16_t)(va[i] >> cnt);
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_srli_si128(emu_m128i a, int imm8)
	{
		emu_m128i r = emu_mm_setzero_si128();
		const unsigned cnt = (unsigned)(uint8_t)imm8;
		if (cnt < 16u)
			memcpy(r.u8, a.u8 + cnt, 16u - cnt);
		return r;
	}

	// PSHUFB: if bit 7 of b[i] is set -> 0, else a[b[i] & 15].
	static inline emu_m128i emu_mm_shuffle_epi8(emu_m128i a, emu_m128i b)
	{
		emu_m128i r;
		for (int i = 0; i < 16; i++)
			r.u8[i] = (b.u8[i] & 0x80u) ? 0u : a.u8[b.u8[i] & 15u];
		return r;
	}

	static inline emu_m128i emu_mm_shuffle_epi32(emu_m128i a, int imm8)
	{
		const unsigned imm = (unsigned)imm8;
		uint32_t va[4], o[4];
		memcpy(va, a.u8, 16);
		o[0] = va[(imm >> 0) & 3u];
		o[1] = va[(imm >> 2) & 3u];
		o[2] = va[(imm >> 4) & 3u];
		o[3] = va[(imm >> 6) & 3u];
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_unpacklo_epi8(emu_m128i a, emu_m128i b)
	{
		emu_m128i r;
		for (int i = 0; i < 8; i++)
		{
			r.u8[2 * i]     = a.u8[i];
			r.u8[2 * i + 1] = b.u8[i];
		}
		return r;
	}

	static inline emu_m128i emu_mm_unpacklo_epi16(emu_m128i a, emu_m128i b)
	{
		uint16_t va[8], vb[8], o[8];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		for (int i = 0; i < 4; i++)
		{
			o[2 * i]     = va[i];
			o[2 * i + 1] = vb[i];
		}
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_unpackhi_epi16(emu_m128i a, emu_m128i b)
	{
		uint16_t va[8], vb[8], o[8];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		for (int i = 0; i < 4; i++)
		{
			o[2 * i]     = va[4 + i];
			o[2 * i + 1] = vb[4 + i];
		}
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_unpacklo_epi32(emu_m128i a, emu_m128i b)
	{
		uint32_t va[4], vb[4], o[4];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		o[0] = va[0];
		o[1] = vb[0];
		o[2] = va[1];
		o[3] = vb[1];
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

	static inline emu_m128i emu_mm_unpackhi_epi32(emu_m128i a, emu_m128i b)
	{
		uint32_t va[4], vb[4], o[4];
		memcpy(va, a.u8, 16);
		memcpy(vb, b.u8, 16);
		o[0] = va[2];
		o[1] = vb[2];
		o[2] = va[3];
		o[3] = vb[3];
		emu_m128i r;
		memcpy(r.u8, o, 16);
		return r;
	}

} // namespace sse41_emu
} // namespace basisu
