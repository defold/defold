// basisu_bc7e_scalar_simd.h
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
// Pure-POD internal SIMD ABI header for basisu_bc7e_scalar*.
// Intentionally includes ONLY <stdint.h> and <stddef.h> (zero basisu_enc.h,
// zero STL/containers, zero external-linkage inline functions or templates)
// so basisu_bc7e_scalar_avx2.cpp compiled with -mavx2 / /arch:AVX2 can NEVER
// emit AVX2 COMDATs that might SIGILL on pre-AVX2 CPUs.
#pragma once

#include <stdint.h>
#include <stddef.h>

// Canonical compile-time ISA capability macros (mirroring basisu_metrics_fast_simd.h).

#if !defined(BASISU_BC7E_HAS_SSE41)
	#if defined(BASISU_SUPPORT_SSE) && BASISU_SUPPORT_SSE && !defined(_M_ARM64EC)
		#if defined(__EMSCRIPTEN__)
			#if defined(__wasm_simd128__) && defined(__SSE4_1__)
				#define BASISU_BC7E_HAS_SSE41 1
			#else
				#define BASISU_BC7E_HAS_SSE41 0
			#endif
		#elif (defined(__i386__) || defined(__x86_64__) || defined(_M_IX86) || defined(_M_X64)) && !defined(__wasm__)
			#define BASISU_BC7E_HAS_SSE41 1
		#else
			#define BASISU_BC7E_HAS_SSE41 0
		#endif
	#else
		#define BASISU_BC7E_HAS_SSE41 0
	#endif
#endif

#if !defined(BASISU_BC7E_HAS_AVX2)
	#if defined(BASISU_SUPPORT_AVX2) && BASISU_SUPPORT_AVX2 && BASISU_BC7E_HAS_SSE41 && !defined(_M_ARM64EC) && !defined(__wasm__)
		#if defined(__x86_64__) || defined(_M_X64)
			#define BASISU_BC7E_HAS_AVX2 1
		#else
			#define BASISU_BC7E_HAS_AVX2 0
		#endif
	#else
		#define BASISU_BC7E_HAS_AVX2 0
	#endif
#endif

#if !defined(BASISU_BC7E_HAS_NEON)
	#if !defined(BASISU_SUPPORT_NEON)
		#if defined(BASISD_SUPPORT_NEON) && BASISD_SUPPORT_NEON
			#define BASISU_BC7E_NEON_ENABLED 1
		#else
			#define BASISU_BC7E_NEON_ENABLED 0
		#endif
	#elif BASISU_SUPPORT_NEON
		#define BASISU_BC7E_NEON_ENABLED 1
	#else
		#define BASISU_BC7E_NEON_ENABLED 0
	#endif

	#if BASISU_BC7E_NEON_ENABLED && !defined(_M_ARM64EC) && !defined(__AARCH64EB__) && !defined(__wasm__)
		#if (defined(__aarch64__) && defined(__ARM_NEON)) || (defined(_M_ARM64) && !defined(__clang__))
			#define BASISU_BC7E_HAS_NEON 1
		#else
			#define BASISU_BC7E_HAS_NEON 0
		#endif
	#else
		#define BASISU_BC7E_HAS_NEON 0
	#endif
	#undef BASISU_BC7E_NEON_ENABLED
#endif

#if BASISU_BC7E_HAS_AVX2 && !BASISU_BC7E_HAS_SSE41
#error BASISU_BC7E_HAS_AVX2=1 requires BASISU_BC7E_HAS_SSE41=1
#endif
#if BASISU_BC7E_HAS_SSE41 && BASISU_BC7E_HAS_NEON
#error BASISU_BC7E_HAS_SSE41=1 and BASISU_BC7E_HAS_NEON=1 are mutually exclusive
#endif

namespace bc7e_scalar
{
namespace simd_detail
{
	// Shared compile-time .rodata partition mask tables (defined once in basisu_bc7e_scalar.cpp).
#if BASISU_BC7E_HAS_SSE41 || BASISU_BC7E_HAS_NEON
	extern const uint8_t  g_part2_pix_m0_u8[16][64];
	extern const uint32_t g_part2_pix_m0_u32[16][64];
	extern const uint8_t  g_part3_pix_m0_u8[16][64];
	extern const uint8_t  g_part3_pix_m1_u8[16][64];
	extern const uint8_t  g_part3_pix_m2_u8[16][64];
	extern const uint32_t g_part3_pix_m0_u32[16][64];
	extern const uint32_t g_part3_pix_m1_u32[16][64];
#endif

	// Strictly isolated AVX2 entry points implemented in encoder/basisu_bc7e_scalar_avx2.cpp.
	// K1 (partition estimation) and K2 (evaluate_solution for N == 8, 16) benefit from 8-wide
	// AVX2 registers; K2 (N == 4) and K3 (Mode 4/5 alpha) stay 128-bit inline in basisu_bc7e_scalar.cpp.
#if BASISU_BC7E_HAS_AVX2
	uint32_t k1_estimate_partition_avx2(
		uint32_t mode, uint32_t total_subsets, uint32_t total_partitions, uint32_t N,
		const int32_t* pPixelsRGBA_i32,
		bool weighted, float wr, float wg, float wb, float wa);

	void k1_estimate_partition_scores_avx2(
		uint32_t mode, uint32_t total_subsets, uint32_t total_partitions, uint32_t N,
		const int32_t* pPixelsRGBA_i32,
		bool weighted, float wr, float wg, float wb, float wa,
		uint64_t out_errs[64]);

	float k2_eval_linear_n16_avx2(
		uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const uint8_t wcR_u8[16], const uint8_t wcG_u8[16], const uint8_t wcB_u8[16], const uint8_t wcA_u8[16],
		float wr, float wg, float wb, float wa,
		int32_t* pSelectors_temp);

	float k2_eval_linear_n8_avx2(
		uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const float wcR[8], const float wcG[8], const float wcB[8], const float wcA[8],
		float wr, float wg, float wb, float wa,
		int32_t* pSelectors_temp);

	float k2_eval_perceptual_n8_avx2(
		uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const float wcY[8], const float wcCr[8], const float wcCb[8], const float wcA[8],
		float wr, float wg, float wb, float wa,
		int32_t* pSelectors_temp);

	float k2_eval_perceptual_n16_avx2(
		uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const float wcY[16], const float wcCr[16], const float wcCb[16], const float wcA[16],
		float wr, float wg, float wb, float wa,
		int32_t* pSelectors_temp);
#endif
} // namespace simd_detail
} // namespace bc7e_scalar
