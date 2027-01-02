// basisu_bc7e_scalar_avx2.cpp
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
// Strictly isolated AVX2 translation unit for bitwise-exact bc7e_scalar K1 & K2 kernels.
// Compiled per-file with -mavx2 -mno-fma -ffp-contract=off -fno-lto (GCC/Clang),
// /arch:AVX2 /GL- (MSVC), or /arch:AVX2 /clang:-mno-fma /clang:-ffp-contract=off /clang:-fno-lto (ClangCL).
// NEVER includes basisu_enc.h or any STL headers (zero AVX2 COMDAT leakage).

#include "basisu_bc7e_scalar_simd.h"

#if BASISU_BC7E_HAS_AVX2

#if !defined(__AVX2__)
#error basisu_bc7e_scalar_avx2.cpp must be compiled with AVX2 enabled (-mavx2 / /arch:AVX2)
#endif

#if (!defined(_MSC_VER) || defined(__clang__)) && defined(__FMA__)
#error basisu_bc7e_scalar_avx2.cpp must be compiled without FMA (-mno-fma) for 0-ULP bit-exact parity
#endif

#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#include <assert.h>
#include <math.h>
#include <string.h>

#define BASISU_BC7E_SIMD_INSTANTIATE_AVX2 1
#include "basisu_bc7e_scalar_simd_kernels.inl"
#undef BASISU_BC7E_SIMD_INSTANTIATE_AVX2

namespace bc7e_scalar
{
namespace simd_detail
{
	uint32_t k1_estimate_partition_avx2(
		uint32_t mode, uint32_t total_subsets, uint32_t total_partitions, uint32_t N,
		const int32_t* pPixelsRGBA_i32,
		bool weighted, float wr, float wg, float wb, float wa)
	{
		return k1_estimate_partition_impl<avx2_traits>(mode, total_subsets, total_partitions, N, pPixelsRGBA_i32, weighted, wr, wg, wb, wa);
	}

	void k1_estimate_partition_scores_avx2(
		uint32_t mode, uint32_t total_subsets, uint32_t total_partitions, uint32_t N,
		const int32_t* pPixelsRGBA_i32,
		bool weighted, float wr, float wg, float wb, float wa,
		uint64_t out_errs[64])
	{
		k1_estimate_partition_scores_impl<avx2_traits>(mode, total_subsets, total_partitions, N, pPixelsRGBA_i32, weighted, wr, wg, wb, wa, out_errs);
	}

	float k2_eval_linear_n16_avx2(
		uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const uint8_t wcR_u8[16], const uint8_t wcG_u8[16], const uint8_t wcB_u8[16], const uint8_t wcA_u8[16],
		float wr, float wg, float wb, float wa,
		int32_t* pSelectors_temp)
	{
		return k2_eval_linear_n16_avx2_impl(num_pixels, pPixelsRGBA_i32, has_alpha, wcR_u8, wcG_u8, wcB_u8, wcA_u8, wr, wg, wb, wa, pSelectors_temp);
	}

	float k2_eval_linear_n8_avx2(
		uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const float wcR[8], const float wcG[8], const float wcB[8], const float wcA[8],
		float wr, float wg, float wb, float wa,
		int32_t* pSelectors_temp)
	{
		return k2_eval_linear_n8_impl<avx2_traits>(num_pixels, pPixelsRGBA_i32, has_alpha, wcR, wcG, wcB, wcA, wr, wg, wb, wa, pSelectors_temp);
	}

	float k2_eval_perceptual_n8_avx2(
		uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const float wcY[8], const float wcCr[8], const float wcCb[8], const float wcA[8],
		float wr, float wg, float wb, float wa,
		int32_t* pSelectors_temp)
	{
		return k2_eval_perceptual_n8_impl<avx2_traits>(num_pixels, pPixelsRGBA_i32, has_alpha, wcY, wcCr, wcCb, wcA, wr, wg, wb, wa, pSelectors_temp);
	}

	float k2_eval_perceptual_n16_avx2(
		uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const float wcY[16], const float wcCr[16], const float wcCb[16], const float wcA[16],
		float wr, float wg, float wb, float wa,
		int32_t* pSelectors_temp)
	{
		return k2_eval_perceptual_n16_impl<avx2_traits>(num_pixels, pPixelsRGBA_i32, has_alpha, wcY, wcCr, wcCb, wcA, wr, wg, wb, wa, pSelectors_temp);
	}
} // namespace simd_detail
} // namespace bc7e_scalar

#else

// Non-empty anchor so static libraries never emit MSVC LNK4221 or Apple ranlib "has no symbols" warnings.
namespace bc7e_scalar
{
namespace simd_detail
{
	int g_bc7e_scalar_avx2_stub_anchor = 0;
} // namespace simd_detail
} // namespace bc7e_scalar

#endif // BASISU_BC7E_HAS_AVX2
