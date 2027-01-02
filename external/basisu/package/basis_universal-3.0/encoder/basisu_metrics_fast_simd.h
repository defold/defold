// basisu_metrics_fast_simd.h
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
// Pure-POD internal SIMD ABI header for basisu_metrics_fast*.
// Intentionally includes ONLY <stdint.h> and <stddef.h> (zero basisu_enc.h,
// zero STL/containers, zero external-linkage inline functions or templates)
// so basisu_metrics_fast_avx2.cpp compiled with -mavx2 / /arch:AVX2 can NEVER
// emit AVX2 COMDATs that might SIGILL on pre-AVX2 CPUs.
#pragma once

#include <stdint.h>
#include <stddef.h>

// Canonical compile-time ISA capability macros (mirroring basisu_astc_ldr_gencode_simd.h
// and basisu_resampler_fast.cpp).

#if !defined(BASISU_METRICS_HAS_SSE41)
	#if defined(BASISU_SUPPORT_SSE) && BASISU_SUPPORT_SSE && !defined(_M_ARM64EC)
		#if defined(__EMSCRIPTEN__)
			#if defined(__wasm_simd128__) && defined(__SSE4_1__)
				#define BASISU_METRICS_HAS_SSE41 1
			#else
				#define BASISU_METRICS_HAS_SSE41 0
			#endif
		#elif (defined(__i386__) || defined(__x86_64__) || defined(_M_IX86) || defined(_M_X64)) && !defined(__wasm__)
			#define BASISU_METRICS_HAS_SSE41 1
		#else
			#define BASISU_METRICS_HAS_SSE41 0
		#endif
	#else
		#define BASISU_METRICS_HAS_SSE41 0
	#endif
#endif

#if !defined(BASISU_METRICS_HAS_AVX2)
	#if defined(BASISU_SUPPORT_AVX2) && BASISU_SUPPORT_AVX2 && BASISU_METRICS_HAS_SSE41 && !defined(_M_ARM64EC) && !defined(__wasm__)
		#if defined(__x86_64__) || defined(_M_X64)
			#define BASISU_METRICS_HAS_AVX2 1
		#else
			#define BASISU_METRICS_HAS_AVX2 0
		#endif
	#else
		#define BASISU_METRICS_HAS_AVX2 0
	#endif
#endif

#if !defined(BASISU_METRICS_HAS_NEON)
	#if !defined(BASISU_SUPPORT_NEON)
		#if defined(BASISD_SUPPORT_NEON) && BASISD_SUPPORT_NEON
			#define BASISU_METRICS_NEON_ENABLED 1
		#else
			#define BASISU_METRICS_NEON_ENABLED 0
		#endif
	#elif BASISU_SUPPORT_NEON
		#define BASISU_METRICS_NEON_ENABLED 1
	#else
		#define BASISU_METRICS_NEON_ENABLED 0
	#endif

	#if BASISU_METRICS_NEON_ENABLED && !defined(_M_ARM64EC) && !defined(__AARCH64EB__) && !defined(__wasm__)
		#if (defined(__aarch64__) && defined(__ARM_NEON)) || (defined(_M_ARM64) && !defined(__clang__))
			#define BASISU_METRICS_HAS_NEON 1
		#else
			#define BASISU_METRICS_HAS_NEON 0
		#endif
	#else
		#define BASISU_METRICS_HAS_NEON 0
	#endif
	#undef BASISU_METRICS_NEON_ENABLED
#endif

namespace basisu
{
namespace metrics_fast_detail
{
	// Raw per-channel LDR accumulators (exact uint64_t sums + uint8_t max).
	// Channels: 0=R, 1=G, 2=B, 3=A, 4=Y709, 5=Y601.
	struct ldr_all_accum_pod
	{
		uint64_t m_sum_abs[6];
		uint64_t m_sum_sq[6];
		uint64_t m_sum_a[4];
		uint64_t m_sum_b[4];
		uint8_t m_max_diff[6];
	};

	struct ldr_single_accum_pod
	{
		uint64_t m_sum_abs;
		uint64_t m_sum_sq;
		uint64_t m_sum_a;
		uint64_t m_sum_b;
		uint8_t m_max_diff;
	};

	// Precomputed compile-time 8x8 DCT tables matching basist::astc_ldr_t::dct2f::init(8, 8).
	struct psnr_hvs_dct8_tables_pod
	{
		float m_c[8][8]; // m_c[u][x] = cosf((pi * (2*x+1)*u) / 16.0f)
		float m_a[8];    // m_a[0] = sqrtf(1/8), m_a[1..7] = sqrtf(2/8)
		float m_csf[64];
		float m_mask[64];
	};

	// AVX2 entry points implemented in encoder/basisu_metrics_fast_avx2.cpp.
	// Zero basisu::image / STL dependencies: pure raw RGBA byte pointers + pixel pitches.
#if BASISU_METRICS_HAS_AVX2
	void ldr_accum_all_rows_avx2(
		const uint8_t* pA, uint32_t pitch_a_px,
		const uint8_t* pB, uint32_t pitch_b_px,
		uint32_t width, uint32_t y_begin, uint32_t y_end,
		ldr_all_accum_pod* pOut);

	void ldr_accum_single_rows_avx2(
		const uint8_t* pA, uint32_t pitch_a_px,
		const uint8_t* pB, uint32_t pitch_b_px,
		uint32_t width, uint32_t y_begin, uint32_t y_end,
		uint32_t first_chan, uint32_t total_chans, bool use_601_luma,
		ldr_single_accum_pod* pOut);

	// Processes up to 8 non-identical 8x8 float blocks in SoA form (a_soa[64][8], b_soa[64][8])
	// and writes per-block squared HVS / HVS-M errors into hvs_sq_out[8][64] and hvsm_sq_out[8][64].
	void psnr_hvs_process_batch8_avx2(
		const float* pA_soa,      // 64 * 8 floats, 32-byte aligned
		const float* pB_soa,      // 64 * 8 floats, 32-byte aligned
		uint32_t active_lanes,    // 1..8 (unused lanes must be finite, e.g. 0.0f)
		const psnr_hvs_dct8_tables_pod* pTables,
		float* pHvs_sq_out,       // 8 * 64 floats (block-major: lane * 64 + i)
		float* pHvsm_sq_out);     // 8 * 64 floats (block-major: lane * 64 + i)
#endif

} // namespace metrics_fast_detail
} // namespace basisu
