// File: basisu_astc_ldr_gencode_avx2.cpp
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
// Dedicated AVX2 translation unit for astcg Batch S1 + S2 + S3 kernels.
// Compiled per-file with -mavx2 -mno-fma (GCC/Clang) or /arch:AVX2 /GL- (MSVC x64).
//
// STRICT RULES:
// 1. ZERO FMA instructions (obeys FT-FP-DETERMINISM-1: always separate mul + add).
// 2. ALL internal helpers live in an anonymous namespace (static linkage) so zero AVX2
//    COMDATs/templates can ever leak into non-AVX2 callers on pre-AVX2 CPUs.
// 3. Always use unaligned loadu/storeu (zero penalty on Haswell+/Zen+, immune to alignment UB).
#include "basisu_astc_ldr_gencode_simd.h"

#if BASISU_ASTCG_HAS_AVX2

#if !defined(__AVX2__)
#error "basisu_astc_ldr_gencode_avx2.cpp must be compiled with -mavx2 -mno-fma (or /arch:AVX2 on MSVC) when BASISU_SUPPORT_AVX2=1"
#endif

#if (!defined(_MSC_VER) || defined(__clang__)) && defined(__FMA__)
#error "basisu_astc_ldr_gencode_avx2.cpp must be compiled with -mno-fma (or /clang:-mno-fma on clang-cl) (ZERO FMA determinism rule)"
#endif

#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

#include <immintrin.h>
#include <string.h>
#include <math.h>
#if defined(_MSC_VER)
#include <intrin.h>
#endif

namespace basisu
{
namespace astcg
{
namespace simd
{
namespace
{
	static inline uint64_t hsum_epi32_u64(__m256i v)
	{
		__m128i lo = _mm256_castsi256_si128(v);
		__m128i hi = _mm256_extracti128_si256(v, 1);
		__m128i s = _mm_add_epi32(lo, hi);
		s = _mm_add_epi32(s, _mm_shuffle_epi32(s, _MM_SHUFFLE(1, 0, 3, 2)));
		s = _mm_add_epi32(s, _mm_shuffle_epi32(s, _MM_SHUFFLE(0, 1, 0, 1)));
		return (uint64_t)(uint32_t)_mm_cvtsi128_si32(s);
	}

	static inline float hsum_ps_256(__m256 v)
	{
		__m128 lo = _mm256_castps256_ps128(v);
		__m128 hi = _mm256_extractf128_ps(v, 1);
		__m128 s = _mm_add_ps(lo, hi);
		__m128 shuf = _mm_movehdup_ps(s);
		s = _mm_add_ps(s, shuf);
		shuf = _mm_movehl_ps(shuf, s);
		s = _mm_add_ss(s, shuf);
		return _mm_cvtss_f32(s);
	}

	static inline float hsum_ps_128(__m128 s)
	{
		__m128 shuf = _mm_movehdup_ps(s);
		s = _mm_add_ps(s, shuf);
		shuf = _mm_movehl_ps(shuf, s);
		s = _mm_add_ss(s, shuf);
		return _mm_cvtss_f32(s);
	}

	static inline double hsum_pd_256(__m256d v)
	{
		__m128d lo = _mm256_castpd256_pd128(v);
		__m128d hi = _mm256_extractf128_pd(v, 1);
		__m128d s = _mm_add_pd(lo, hi);
		__m128d hi64 = _mm_unpackhi_pd(s, s);
		return _mm_cvtsd_f64(_mm_add_sd(s, hi64));
	}

	// NaN-safe clamp matching scalar clampf(v, lo, hi): NaN -> lo (operand order x first, const second!).
	static inline __m256 clamp_ps_256(__m256 x, __m256 lo, __m256 hi)
	{
		return _mm256_min_ps(_mm256_max_ps(x, lo), hi);
	}

	// Leading-zero lane mask for overlapping 16-lane int16 tail loads (keeps only the top `rem` lanes [16-rem .. 15]).
	static const int16_t s_keep_hi_mask16[16][16] = {
		{  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0 },
		{  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0, -1 },
		{  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0, -1, -1 },
		{  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0, -1, -1, -1 },
		{  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0, -1, -1, -1, -1 },
		{  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0, -1, -1, -1, -1, -1 },
		{  0,  0,  0,  0,  0,  0,  0,  0,  0,  0, -1, -1, -1, -1, -1, -1 },
		{  0,  0,  0,  0,  0,  0,  0,  0,  0, -1, -1, -1, -1, -1, -1, -1 },
		{  0,  0,  0,  0,  0,  0,  0,  0, -1, -1, -1, -1, -1, -1, -1, -1 },
		{  0,  0,  0,  0,  0,  0,  0, -1, -1, -1, -1, -1, -1, -1, -1, -1 },
		{  0,  0,  0,  0,  0,  0, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 },
		{  0,  0,  0,  0,  0, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 },
		{  0,  0,  0,  0, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 },
		{  0,  0,  0, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 },
		{  0,  0, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 },
		{  0, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 }
	};

	static inline __m256i interp_16_srgb(__m256i l0_shl6, __m256i dl, __m256i w16, __m256i c32)
	{
		__m256i a = _mm256_add_epi16(l0_shl6, _mm256_mullo_epi16(dl, w16));
		return _mm256_srli_epi16(_mm256_add_epi16(a, c32), 6);
	}

	static inline __m256i interp_16_ldr8(__m256i l0_shl6, __m256i dl, __m256i w16, __m256i c32)
	{
		__m256i a = _mm256_add_epi16(l0_shl6, _mm256_mullo_epi16(dl, w16));
		__m256i corr = _mm256_srli_epi16(_mm256_add_epi16(a, c32), 8);
		return _mm256_srli_epi16(_mm256_add_epi16(a, corr), 6);
	}

	// Exact 16-pixel chunk accumulator for 1-subset eval_wsse_with_weights
	template <bool IsSRGB, bool UnitCW>
	static inline void eval_chunk_1part(
		uint32_t ofs,
		bool apply_mask,
		__m256i mask16,
		__m256i w_r, __m256i w_g, __m256i w_b, __m256i w_a,
		const __m256i l0_shl6[4],
		const __m256i dl[4],
		__m256i c32,
		const uint8_t src_u8[4][MAX_BLOCK_PIXELS_PAD],
		__m256i& acc0, __m256i& acc1, __m256i& acc2, __m256i& acc3)
	{
		const __m256i w_ch[4] = { w_r, w_g, w_b, w_a };
		__m256i d[4];
		for (uint32_t c = 0; c < 4u; c++)
		{
			__m256i dec = IsSRGB
				? interp_16_srgb(l0_shl6[c], dl[c], w_ch[c], c32)
				: interp_16_ldr8(l0_shl6[c], dl[c], w_ch[c], c32);
			__m256i src = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i*)(src_u8[c] + ofs)));
			__m256i diff = _mm256_sub_epi16(dec, src);
			if (apply_mask)
				diff = _mm256_and_si256(diff, mask16);
			d[c] = _mm256_madd_epi16(diff, diff);
		}
		if (UnitCW)
		{
			__m256i s01 = _mm256_add_epi32(d[0], d[1]);
			__m256i s23 = _mm256_add_epi32(d[2], d[3]);
			acc0 = _mm256_add_epi32(acc0, _mm256_add_epi32(s01, s23));
		}
		else
		{
			acc0 = _mm256_add_epi32(acc0, d[0]);
			acc1 = _mm256_add_epi32(acc1, d[1]);
			acc2 = _mm256_add_epi32(acc2, d[2]);
			acc3 = _mm256_add_epi32(acc3, d[3]);
		}
	}

	// Exact 16-pixel chunk accumulator for multi-subset (2..4 subsets) eval_wsse_with_weights
	template <bool IsSRGB, bool UnitCW>
	static inline void eval_chunk_mpart(
		uint32_t ofs,
		bool apply_mask,
		__m256i mask16,
		const uint8_t* pPart_map,
		__m256i w_r, __m256i w_g, __m256i w_b, __m256i w_a,
		const __m128i l0_lut[4],
		const __m128i l1_lut[4],
		__m256i c32,
		const uint8_t src_u8[4][MAX_BLOCK_PIXELS_PAD],
		__m256i& acc0, __m256i& acc1, __m256i& acc2, __m256i& acc3)
	{
		const __m128i p16 = _mm_loadu_si128((const __m128i*)(pPart_map + ofs));
		const __m256i w_ch[4] = { w_r, w_g, w_b, w_a };
		__m256i d[4];
		for (uint32_t c = 0; c < 4u; c++)
		{
			__m256i l0_16 = _mm256_cvtepu8_epi16(_mm_shuffle_epi8(l0_lut[c], p16));
			__m256i l1_16 = _mm256_cvtepu8_epi16(_mm_shuffle_epi8(l1_lut[c], p16));
			__m256i l0_shl6 = _mm256_slli_epi16(l0_16, 6);
			__m256i dl = _mm256_sub_epi16(l1_16, l0_16);
			__m256i dec = IsSRGB
				? interp_16_srgb(l0_shl6, dl, w_ch[c], c32)
				: interp_16_ldr8(l0_shl6, dl, w_ch[c], c32);
			__m256i src = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i*)(src_u8[c] + ofs)));
			__m256i diff = _mm256_sub_epi16(dec, src);
			if (apply_mask)
				diff = _mm256_and_si256(diff, mask16);
			d[c] = _mm256_madd_epi16(diff, diff);
		}
		if (UnitCW)
		{
			__m256i s01 = _mm256_add_epi32(d[0], d[1]);
			__m256i s23 = _mm256_add_epi32(d[2], d[3]);
			acc0 = _mm256_add_epi32(acc0, _mm256_add_epi32(s01, s23));
		}
		else
		{
			acc0 = _mm256_add_epi32(acc0, d[0]);
			acc1 = _mm256_add_epi32(acc1, d[1]);
			acc2 = _mm256_add_epi32(acc2, d[2]);
			acc3 = _mm256_add_epi32(acc3, d[3]);
		}
	}

	template <bool IsSRGB, bool UnitCW>
	static uint64_t eval_wsse_impl(
		uint32_t num_pixels,
		uint32_t num_parts,
		const uint8_t* pPart_map,
		bool dual_plane,
		uint32_t ccs,
		const int ep8[4][4][2],
		const uint8_t* pW0,
		const uint8_t* pW1,
		const uint8_t src_u8[4][MAX_BLOCK_PIXELS_PAD],
		const uint32_t cw[4])
	{
		const __m256i c32 = _mm256_set1_epi16(32);
		__m256i acc0 = _mm256_setzero_si256();
		__m256i acc1 = _mm256_setzero_si256();
		__m256i acc2 = _mm256_setzero_si256();
		__m256i acc3 = _mm256_setzero_si256();
		const __m256i zero_mask = _mm256_setzero_si256();
		const uint32_t rem = num_pixels & 15u;

		if (num_parts <= 1u)
		{
			__m256i l0_shl6[4], dl[4];
			for (uint32_t c = 0; c < 4u; c++)
			{
				l0_shl6[c] = _mm256_set1_epi16((int16_t)(ep8[0][c][0] << 6));
				dl[c] = _mm256_set1_epi16((int16_t)(ep8[0][c][1] - ep8[0][c][0]));
			}
			if (!dual_plane)
			{
				for (uint32_t i = 0; i + 16u <= num_pixels; i += 16u)
				{
					__m256i w0 = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i*)(pW0 + i)));
					eval_chunk_1part<IsSRGB, UnitCW>(i, false, zero_mask, w0, w0, w0, w0, l0_shl6, dl, c32, src_u8, acc0, acc1, acc2, acc3);
				}
				if (rem != 0u)
				{
					const uint32_t i = num_pixels - 16u;
					__m256i mask16 = _mm256_loadu_si256((const __m256i*)s_keep_hi_mask16[rem]);
					__m256i w0 = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i*)(pW0 + i)));
					eval_chunk_1part<IsSRGB, UnitCW>(i, true, mask16, w0, w0, w0, w0, l0_shl6, dl, c32, src_u8, acc0, acc1, acc2, acc3);
				}
			}
			else
			{
				for (uint32_t i = 0; i + 16u <= num_pixels; i += 16u)
				{
					__m256i w0 = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i*)(pW0 + i)));
					__m256i w1 = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i*)(pW1 + i)));
					eval_chunk_1part<IsSRGB, UnitCW>(
						i, false, zero_mask,
						(ccs == 0u) ? w1 : w0, (ccs == 1u) ? w1 : w0, (ccs == 2u) ? w1 : w0, (ccs == 3u) ? w1 : w0,
						l0_shl6, dl, c32, src_u8, acc0, acc1, acc2, acc3);
				}
				if (rem != 0u)
				{
					const uint32_t i = num_pixels - 16u;
					__m256i mask16 = _mm256_loadu_si256((const __m256i*)s_keep_hi_mask16[rem]);
					__m256i w0 = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i*)(pW0 + i)));
					__m256i w1 = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i*)(pW1 + i)));
					eval_chunk_1part<IsSRGB, UnitCW>(
						i, true, mask16,
						(ccs == 0u) ? w1 : w0, (ccs == 1u) ? w1 : w0, (ccs == 2u) ? w1 : w0, (ccs == 3u) ? w1 : w0,
						l0_shl6, dl, c32, src_u8, acc0, acc1, acc2, acc3);
				}
			}
		}
		else
		{
			__m128i l0_lut[4], l1_lut[4];
			for (uint32_t c = 0; c < 4u; c++)
			{
				const uint32_t p0_0 = (uint32_t)(uint8_t)ep8[0][c][0];
				const uint32_t p1_0 = (num_parts > 1u) ? (uint32_t)(uint8_t)ep8[1][c][0] : 0u;
				const uint32_t p2_0 = (num_parts > 2u) ? (uint32_t)(uint8_t)ep8[2][c][0] : 0u;
				const uint32_t p3_0 = (num_parts > 3u) ? (uint32_t)(uint8_t)ep8[3][c][0] : 0u;
				l0_lut[c] = _mm_set1_epi32((int)(p0_0 | (p1_0 << 8) | (p2_0 << 16) | (p3_0 << 24)));

				const uint32_t p0_1 = (uint32_t)(uint8_t)ep8[0][c][1];
				const uint32_t p1_1 = (num_parts > 1u) ? (uint32_t)(uint8_t)ep8[1][c][1] : 0u;
				const uint32_t p2_1 = (num_parts > 2u) ? (uint32_t)(uint8_t)ep8[2][c][1] : 0u;
				const uint32_t p3_1 = (num_parts > 3u) ? (uint32_t)(uint8_t)ep8[3][c][1] : 0u;
				l1_lut[c] = _mm_set1_epi32((int)(p0_1 | (p1_1 << 8) | (p2_1 << 16) | (p3_1 << 24)));
			}
			if (!dual_plane)
			{
				for (uint32_t i = 0; i + 16u <= num_pixels; i += 16u)
				{
					__m256i w0 = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i*)(pW0 + i)));
					eval_chunk_mpart<IsSRGB, UnitCW>(i, false, zero_mask, pPart_map, w0, w0, w0, w0, l0_lut, l1_lut, c32, src_u8, acc0, acc1, acc2, acc3);
				}
				if (rem != 0u)
				{
					const uint32_t i = num_pixels - 16u;
					__m256i mask16 = _mm256_loadu_si256((const __m256i*)s_keep_hi_mask16[rem]);
					__m256i w0 = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i*)(pW0 + i)));
					eval_chunk_mpart<IsSRGB, UnitCW>(i, true, mask16, pPart_map, w0, w0, w0, w0, l0_lut, l1_lut, c32, src_u8, acc0, acc1, acc2, acc3);
				}
			}
			else
			{
				for (uint32_t i = 0; i + 16u <= num_pixels; i += 16u)
				{
					__m256i w0 = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i*)(pW0 + i)));
					__m256i w1 = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i*)(pW1 + i)));
					eval_chunk_mpart<IsSRGB, UnitCW>(
						i, false, zero_mask, pPart_map,
						(ccs == 0u) ? w1 : w0, (ccs == 1u) ? w1 : w0, (ccs == 2u) ? w1 : w0, (ccs == 3u) ? w1 : w0,
						l0_lut, l1_lut, c32, src_u8, acc0, acc1, acc2, acc3);
				}
				if (rem != 0u)
				{
					const uint32_t i = num_pixels - 16u;
					__m256i mask16 = _mm256_loadu_si256((const __m256i*)s_keep_hi_mask16[rem]);
					__m256i w0 = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i*)(pW0 + i)));
					__m256i w1 = _mm256_cvtepu8_epi16(_mm_loadu_si128((const __m128i*)(pW1 + i)));
					eval_chunk_mpart<IsSRGB, UnitCW>(
						i, true, mask16, pPart_map,
						(ccs == 0u) ? w1 : w0, (ccs == 1u) ? w1 : w0, (ccs == 2u) ? w1 : w0, (ccs == 3u) ? w1 : w0,
						l0_lut, l1_lut, c32, src_u8, acc0, acc1, acc2, acc3);
				}
			}
		}

		if (UnitCW)
			return hsum_epi32_u64(acc0);

		return hsum_epi32_u64(acc0) * (uint64_t)cw[0]
		     + hsum_epi32_u64(acc1) * (uint64_t)cw[1]
		     + hsum_epi32_u64(acc2) * (uint64_t)cw[2]
		     + hsum_epi32_u64(acc3) * (uint64_t)cw[3];
	}

	// Horizontal dot product of row[0..bw-1] (zero-padded to 16 floats) against 1 row of mat[0..15]
	static inline float dot_row_16(const float* pMat, __m256 r_lo, __m256 r_hi, bool wide)
	{
		__m256 p = _mm256_mul_ps(_mm256_loadu_ps(pMat), r_lo);
		if (wide)
			p = _mm256_add_ps(p, _mm256_mul_ps(_mm256_loadu_ps(pMat + 8), r_hi));
		return hsum_ps_256(p);
	}

	// Compute 4 dot products at once (4 rows of pMat against same input row) using 4-way horizontal add
	static inline __m128 dot4_rows_16(
		const float* pM0, const float* pM1, const float* pM2, const float* pM3,
		__m256 r_lo, __m256 r_hi, bool wide)
	{
		__m256 a0 = _mm256_mul_ps(_mm256_loadu_ps(pM0), r_lo);
		__m256 a1 = _mm256_mul_ps(_mm256_loadu_ps(pM1), r_lo);
		__m256 a2 = _mm256_mul_ps(_mm256_loadu_ps(pM2), r_lo);
		__m256 a3 = _mm256_mul_ps(_mm256_loadu_ps(pM3), r_lo);
		if (wide)
		{
			a0 = _mm256_add_ps(a0, _mm256_mul_ps(_mm256_loadu_ps(pM0 + 8), r_hi));
			a1 = _mm256_add_ps(a1, _mm256_mul_ps(_mm256_loadu_ps(pM1 + 8), r_hi));
			a2 = _mm256_add_ps(a2, _mm256_mul_ps(_mm256_loadu_ps(pM2 + 8), r_hi));
			a3 = _mm256_add_ps(a3, _mm256_mul_ps(_mm256_loadu_ps(pM3 + 8), r_hi));
		}
		__m128 s0 = _mm_add_ps(_mm256_castps256_ps128(a0), _mm256_extractf128_ps(a0, 1));
		__m128 s1 = _mm_add_ps(_mm256_castps256_ps128(a1), _mm256_extractf128_ps(a1, 1));
		__m128 s2 = _mm_add_ps(_mm256_castps256_ps128(a2), _mm256_extractf128_ps(a2, 1));
		__m128 s3 = _mm_add_ps(_mm256_castps256_ps128(a3), _mm256_extractf128_ps(a3, 1));
		_MM_TRANSPOSE4_PS(s0, s1, s2, s3);
		return _mm_add_ps(_mm_add_ps(s0, s1), _mm_add_ps(s2, s3));
	}

	static inline void ideal_chunk_1part(
		uint32_t ofs,
		bool dual_plane,
		uint32_t ccs,
		const __m256 e0[4],
		const __m256 d0[4],
		__m256 inv_l2,
		__m256 inv_d1_v,
		__m256 c0, __m256 c64,
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		float out_w0[MAX_BLOCK_PIXELS],
		float out_w1[MAX_BLOCK_PIXELS])
	{
		// Exact left-to-right parenthesization matching scalar compute_ideal_fullres_weights (Tier 1 bit-exact!)
		__m256 t0 = _mm256_mul_ps(_mm256_sub_ps(_mm256_loadu_ps(ch_buf[0] + ofs), e0[0]), d0[0]);
		__m256 t1 = _mm256_mul_ps(_mm256_sub_ps(_mm256_loadu_ps(ch_buf[1] + ofs), e0[1]), d0[1]);
		__m256 t2 = _mm256_mul_ps(_mm256_sub_ps(_mm256_loadu_ps(ch_buf[2] + ofs), e0[2]), d0[2]);
		__m256 t3 = _mm256_mul_ps(_mm256_sub_ps(_mm256_loadu_ps(ch_buf[3] + ofs), e0[3]), d0[3]);
		__m256 dot0 = _mm256_add_ps(_mm256_add_ps(_mm256_add_ps(t0, t1), t2), t3);
		__m256 w0 = clamp_ps_256(_mm256_mul_ps(dot0, inv_l2), c0, c64);
		_mm256_storeu_ps(out_w0 + ofs, w0);
		if (dual_plane && out_w1)
		{
			__m256 w1 = clamp_ps_256(_mm256_mul_ps(_mm256_sub_ps(_mm256_loadu_ps(ch_buf[ccs] + ofs), e0[ccs]), inv_d1_v), c0, c64);
			_mm256_storeu_ps(out_w1 + ofs, w1);
		}
	}

	static inline void ideal_chunk_mpart(
		uint32_t ofs,
		const uint8_t* pPart_map,
		bool dual_plane,
		uint32_t ccs,
		const __m256 e0_tbl[4],
		const __m256 d0_tbl[4],
		__m256 inv_l2_tbl,
		__m256 inv_d1_tbl,
		__m256 c0, __m256 c64,
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		float out_w0[MAX_BLOCK_PIXELS],
		float out_w1[MAX_BLOCK_PIXELS])
	{
		__m256i p8 = _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i*)(pPart_map + ofs)));
		__m256 e0_0 = _mm256_permutevar8x32_ps(e0_tbl[0], p8);
		__m256 e0_1 = _mm256_permutevar8x32_ps(e0_tbl[1], p8);
		__m256 e0_2 = _mm256_permutevar8x32_ps(e0_tbl[2], p8);
		__m256 e0_3 = _mm256_permutevar8x32_ps(e0_tbl[3], p8);
		__m256 d0_0 = _mm256_permutevar8x32_ps(d0_tbl[0], p8);
		__m256 d0_1 = _mm256_permutevar8x32_ps(d0_tbl[1], p8);
		__m256 d0_2 = _mm256_permutevar8x32_ps(d0_tbl[2], p8);
		__m256 d0_3 = _mm256_permutevar8x32_ps(d0_tbl[3], p8);
		__m256 inv_l2 = _mm256_permutevar8x32_ps(inv_l2_tbl, p8);

		__m256 t0 = _mm256_mul_ps(_mm256_sub_ps(_mm256_loadu_ps(ch_buf[0] + ofs), e0_0), d0_0);
		__m256 t1 = _mm256_mul_ps(_mm256_sub_ps(_mm256_loadu_ps(ch_buf[1] + ofs), e0_1), d0_1);
		__m256 t2 = _mm256_mul_ps(_mm256_sub_ps(_mm256_loadu_ps(ch_buf[2] + ofs), e0_2), d0_2);
		__m256 t3 = _mm256_mul_ps(_mm256_sub_ps(_mm256_loadu_ps(ch_buf[3] + ofs), e0_3), d0_3);
		__m256 dot0 = _mm256_add_ps(_mm256_add_ps(_mm256_add_ps(t0, t1), t2), t3);
		__m256 w0 = clamp_ps_256(_mm256_mul_ps(dot0, inv_l2), c0, c64);
		_mm256_storeu_ps(out_w0 + ofs, w0);

		if (dual_plane && out_w1)
		{
			__m256 e0_c = _mm256_permutevar8x32_ps(e0_tbl[ccs], p8);
			__m256 inv_d1 = _mm256_permutevar8x32_ps(inv_d1_tbl, p8);
			__m256 w1 = clamp_ps_256(_mm256_mul_ps(_mm256_sub_ps(_mm256_loadu_ps(ch_buf[ccs] + ofs), e0_c), inv_d1), c0, c64);
			_mm256_storeu_ps(out_w1 + ofs, w1);
		}
	}

} // anonymous namespace

//----------------------------------------------------------------------------------------------------
// S1.1A: Exact 2D ASTC weight upsampling (1 plane, Tier 1 bit-exact)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE void avx2_upsample_weights_1plane(
	uint32_t bw, uint32_t bh,
	uint32_t gw, uint32_t gh,
	const uint8_t* pG_val,
	const uint8_t* pYg0,
	const uint8_t* pYg1,
	const uint8_t* pXg_tbl,
	const uint8_t* pXg1_tbl,
	const uint8_t* pRow_wA,
	const uint8_t* pRow_wB,
	const uint8_t* pRow_wC,
	const uint8_t* pRow_wD,
	uint8_t* pOut_up)
{
	(void)gh;
	(void)pXg1_tbl;
	(void)pRow_wC;
	(void)pRow_wD;

	if (bw <= 8u)
	{
		const __m128i xg_lo = _mm_loadu_si128((const __m128i*)pXg_tbl);
		const __m128i c8 = _mm_set1_epi16(8);
		for (uint32_t y = 0; y < bh; y++)
		{
			const __m128i row0 = _mm_loadu_si128((const __m128i*)(pG_val + (uint32_t)pYg0[y] * gw));
			const __m128i row1 = _mm_loadu_si128((const __m128i*)(pG_val + (uint32_t)pYg1[y] * gw));
			const __m128i v01 = _mm_shuffle_epi8(row0, xg_lo);
			const __m128i v23 = _mm_shuffle_epi8(row1, xg_lo);
			const __m128i w01 = _mm_loadu_si128((const __m128i*)(pRow_wA + y * 32u));
			const __m128i w23 = _mm_loadu_si128((const __m128i*)(pRow_wB + y * 32u));
			const __m128i s01 = _mm_maddubs_epi16(v01, w01);
			const __m128i s23 = _mm_maddubs_epi16(v23, w23);
			const __m128i sum = _mm_srli_epi16(_mm_add_epi16(_mm_add_epi16(s01, s23), c8), 4);
			const __m128i packed = _mm_packus_epi16(sum, sum);
			_mm_storel_epi64((__m128i*)(pOut_up + y * bw), packed);
		}
	}
	else
	{
		const __m256i xg = _mm256_loadu_si256((const __m256i*)pXg_tbl);
		const __m256i c8 = _mm256_set1_epi16(8);
		for (uint32_t y = 0; y < bh; y++)
		{
			const __m256i row0 = _mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i*)(pG_val + (uint32_t)pYg0[y] * gw)));
			const __m256i row1 = _mm256_broadcastsi128_si256(_mm_loadu_si128((const __m128i*)(pG_val + (uint32_t)pYg1[y] * gw)));
			const __m256i v01 = _mm256_shuffle_epi8(row0, xg);
			const __m256i v23 = _mm256_shuffle_epi8(row1, xg);
			const __m256i w01 = _mm256_loadu_si256((const __m256i*)(pRow_wA + y * 32u));
			const __m256i w23 = _mm256_loadu_si256((const __m256i*)(pRow_wB + y * 32u));
			const __m256i s01 = _mm256_maddubs_epi16(v01, w01);
			const __m256i s23 = _mm256_maddubs_epi16(v23, w23);
			const __m256i sum = _mm256_srli_epi16(_mm256_add_epi16(_mm256_add_epi16(s01, s23), c8), 4);
			const __m256i packed = _mm256_permute4x64_epi64(_mm256_packus_epi16(sum, sum), 0xD8);
			_mm_storeu_si128((__m128i*)(pOut_up + y * bw), _mm256_castsi256_si128(packed));
		}
	}
}

//----------------------------------------------------------------------------------------------------
// S1.1B: Exact 16-bit algebraic eval_wsse_with_weights (Tier 1 bit-exact)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE uint64_t avx2_eval_wsse_with_weights(
	uint32_t num_pixels,
	uint32_t num_parts,
	const uint8_t* pPart_map,
	bool is_srgb,
	bool dual_plane,
	uint32_t ccs,
	const int ep8[4][4][2],
	const uint8_t* pW0,
	const uint8_t* pW1,
	const uint8_t src_u8[4][MAX_BLOCK_PIXELS_PAD],
	const uint32_t cw[4])
{
	if ((num_parts <= 1u) || !pPart_map)
		pPart_map = s_zero_part_map;
	if (!dual_plane || !pW1)
		pW1 = pW0;

	if (num_pixels < 16u)
	{
		uint64_t total = 0;
		for (uint32_t i = 0; i < num_pixels; i++)
		{
			const uint32_t p = (num_parts > 1u) ? (uint32_t)pPart_map[i] : 0u;
			for (uint32_t c = 0; c < 4u; c++)
			{
				const uint32_t w = (dual_plane && (c == ccs)) ? (uint32_t)pW1[i] : (uint32_t)pW0[i];
				const uint32_t l0 = (uint32_t)ep8[p][c][0], l1 = (uint32_t)ep8[p][c][1];
				const uint32_t a = l0 * (64u - w) + l1 * w;
				const int dec = is_srgb ? (int)((a + 32u) >> 6) : (int)((a + ((a + 32u) >> 8)) >> 6);
				const int d = dec - (int)src_u8[c][i];
				total += (uint64_t)(d * d) * (uint64_t)cw[c];
			}
		}
		return total;
	}
	const bool unit_cw = (cw[0] == 1u) && (cw[1] == 1u) && (cw[2] == 1u) && (cw[3] == 1u);
	if (is_srgb)
	{
		if (unit_cw)
			return eval_wsse_impl<true, true>(num_pixels, num_parts, pPart_map, dual_plane, ccs, ep8, pW0, pW1, src_u8, cw);
		else
			return eval_wsse_impl<true, false>(num_pixels, num_parts, pPart_map, dual_plane, ccs, ep8, pW0, pW1, src_u8, cw);
	}
	else
	{
		if (unit_cw)
			return eval_wsse_impl<false, true>(num_pixels, num_parts, pPart_map, dual_plane, ccs, ep8, pW0, pW1, src_u8, cw);
		else
			return eval_wsse_impl<false, false>(num_pixels, num_parts, pPart_map, dual_plane, ccs, ep8, pW0, pW1, src_u8, cw);
	}
}

//----------------------------------------------------------------------------------------------------
// S1.2: Multi-partition weight-field metric sweep across all active (gw, gh) grids (Tier 2)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE void avx2_mp_weight_field_sweep(
	uint32_t bw, uint32_t bh,
	uint32_t max_wbits,
	float inv_base_span,
	const uint16_t* pActive_mask,
	const uint16_t valid_mask[11],
	const float t_field_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
	const float t_true_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
	const float px_w_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
	const float pinv1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
	const uint8_t up1d_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
	const uint8_t up1d_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
	const float up1d_w0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
	const float up1d_w1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
	const uint8_t up1d_shuf4_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][3][16],
	const uint8_t up1d_shuf4_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][3][16],
	const uint32_t up1d_perm8_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][8],
	const uint32_t up1d_perm8_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][8],
	float out_ds_unit[11][11])
{
	bool gw_needed[11] = {};
	for (uint32_t gh = 2u; gh <= bh; gh++)
	{
		const uint16_t vmask = valid_mask[gh - 2u];
		const uint16_t amask = pActive_mask ? pActive_mask[gh - 2u] : 0xFFFFu;
		const uint16_t comb = vmask & amask;
		for (uint32_t gw = 2u; gw <= bw; gw++)
		{
			if (((gw == bw) && (gh == bh)) || (gw * gh > max_wbits))
				continue;
			if (comb & (1u << (gw - 2u)))
				gw_needed[gw - 2u] = true;
		}
	}

	const bool bw_wide = (bw > 8u);
	const __m256 c0 = _mm256_setzero_ps();
	const __m256 c1 = _mm256_set1_ps(1.0f);

	float hx_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
	float gt_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
	float v_row[24];
	memset(v_row, 0, sizeof(v_row));

	for (uint32_t gw = 2u; gw <= bw; gw++)
	{
		if (!gw_needed[gw - 2u])
		{
			for (uint32_t gh = 2u; gh <= bh; gh++)
				out_ds_unit[gh - 2u][gw - 2u] = 0.0f;
			continue;
		}

		const bool gw_wide = (gw > 8u);
		if (gw == bw)
		{
			memcpy(hx_row, t_field_row, sizeof(float) * bh * MAX_BLOCK_DIM_PAD);
		}
		else
		{
			const auto& px = pinv1d[bw][gw];
			for (uint32_t y = 0; y < bh; y++)
			{
				const __m256 r_lo = _mm256_loadu_ps(t_field_row[y]);
				const __m256 r_hi = bw_wide ? _mm256_loadu_ps(t_field_row[y] + 8) : c0;
				float* pDst = hx_row[y];
				uint32_t gx = 0;
				for (; gx + 4u <= gw; gx += 4u)
				{
					__m128 res4 = dot4_rows_16(px[gx], px[gx + 1u], px[gx + 2u], px[gx + 3u], r_lo, r_hi, bw_wide);
					_mm_storeu_ps(pDst + gx, res4);
				}
				for (; gx < gw; gx++)
					pDst[gx] = dot_row_16(px[gx], r_lo, r_hi, bw_wide);
				for (uint32_t k = gw; k < MAX_BLOCK_DIM_PAD; k++)
					pDst[k] = 0.0f;
			}
		}

		// Preload horizontal upsample descriptors for (bw, gw) once outside the gh loop!
		const uint8_t* pXg0 = up1d_g0[bw][gw];
		const uint8_t* pXg1 = up1d_g1[bw][gw];
		const __m256 xw0_lo = _mm256_loadu_ps(up1d_w0[bw][gw]);
		const __m256 xw1_lo = _mm256_loadu_ps(up1d_w1[bw][gw]);
		const __m256i perm8_0 = _mm256_loadu_si256((const __m256i*)up1d_perm8_g0[bw][gw]);
		const __m256i perm8_1 = _mm256_loadu_si256((const __m256i*)up1d_perm8_g1[bw][gw]);
		const uint32_t base0_lo = pXg0[0];
		const uint32_t base1_lo = pXg1[0];
		const __m128 xw0_hi = bw_wide ? _mm_loadu_ps(up1d_w0[bw][gw] + 8) : _mm_setzero_ps();
		const __m128 xw1_hi = bw_wide ? _mm_loadu_ps(up1d_w1[bw][gw] + 8) : _mm_setzero_ps();
		const __m128i shuf4_0_hi = bw_wide ? _mm_loadu_si128((const __m128i*)up1d_shuf4_g0[bw][gw][2]) : _mm_setzero_si128();
		const __m128i shuf4_1_hi = bw_wide ? _mm_loadu_si128((const __m128i*)up1d_shuf4_g1[bw][gw][2]) : _mm_setzero_si128();
		const uint32_t base0_hi = bw_wide ? (uint32_t)pXg0[8] : 0u;
		const uint32_t base1_hi = bw_wide ? (uint32_t)pXg1[8] : 0u;

		for (uint32_t gh = 2u; gh <= bh; gh++)
		{
			if (((gw == bw) && (gh == bh)) || (gw * gh > max_wbits) ||
				!(valid_mask[gh - 2u] & (1u << (gw - 2u))) ||
				(pActive_mask && !(pActive_mask[gh - 2u] & (1u << (gw - 2u)))))
			{
				out_ds_unit[gh - 2u][gw - 2u] = 0.0f;
				continue;
			}

			// Vertical pseudoinverse projection: y outer, gx innermost (zero horizontal reductions!)
			if (gh == bh)
			{
				for (uint32_t gy = 0; gy < gh; gy++)
				{
					_mm256_storeu_ps(gt_row[gy], clamp_ps_256(_mm256_loadu_ps(hx_row[gy]), c0, c1));
					if (gw_wide)
						_mm256_storeu_ps(gt_row[gy] + 8, clamp_ps_256(_mm256_loadu_ps(hx_row[gy] + 8), c0, c1));
				}
			}
			else
			{
				const auto& py = pinv1d[bh][gh];
				for (uint32_t gy = 0; gy < gh; gy++)
				{
					const float* pCoeff = py[gy];
					__m256 cy0 = _mm256_set1_ps(pCoeff[0]);
					__m256 acc_lo = _mm256_mul_ps(cy0, _mm256_loadu_ps(hx_row[0]));
					if (!gw_wide)
					{
						for (uint32_t y = 1u; y < bh; y++)
							acc_lo = _mm256_add_ps(acc_lo, _mm256_mul_ps(_mm256_set1_ps(pCoeff[y]), _mm256_loadu_ps(hx_row[y])));
						_mm256_storeu_ps(gt_row[gy], clamp_ps_256(acc_lo, c0, c1));
					}
					else
					{
						__m256 acc_hi = _mm256_mul_ps(cy0, _mm256_loadu_ps(hx_row[0] + 8));
						for (uint32_t y = 1u; y < bh; y++)
						{
							__m256 cy = _mm256_set1_ps(pCoeff[y]);
							acc_lo = _mm256_add_ps(acc_lo, _mm256_mul_ps(cy, _mm256_loadu_ps(hx_row[y])));
							acc_hi = _mm256_add_ps(acc_hi, _mm256_mul_ps(cy, _mm256_loadu_ps(hx_row[y] + 8)));
						}
						_mm256_storeu_ps(gt_row[gy], clamp_ps_256(acc_lo, c0, c1));
						_mm256_storeu_ps(gt_row[gy] + 8, clamp_ps_256(acc_hi, c0, c1));
					}
				}
			}

			// Separable 2-pass monotonic-window gather-free, blend-free upsample + weighted squared error
			const uint8_t* pYg0 = up1d_g0[bh][gh];
			const uint8_t* pYg1 = up1d_g1[bh][gh];
			const float* pYw0 = up1d_w0[bh][gh];
			const float* pYw1 = up1d_w1[bh][gh];
			__m256 err_lo = _mm256_setzero_ps();
			__m128 err_hi = _mm_setzero_ps();

			for (uint32_t y = 0; y < bh; y++)
			{
				const float* pR0 = gt_row[pYg0[y]];
				const float* pR1 = gt_row[pYg1[y]];
				const __m256 wy0 = _mm256_set1_ps(pYw0[y]);
				const __m256 wy1 = _mm256_set1_ps(pYw1[y]);
				__m256 vr_lo = _mm256_add_ps(_mm256_mul_ps(wy0, _mm256_loadu_ps(pR0)), _mm256_mul_ps(wy1, _mm256_loadu_ps(pR1)));
				_mm256_storeu_ps(v_row, vr_lo);
				if (gw_wide)
				{
					__m256 vr_hi = _mm256_add_ps(_mm256_mul_ps(wy0, _mm256_loadu_ps(pR0 + 8)), _mm256_mul_ps(wy1, _mm256_loadu_ps(pR1 + 8)));
					_mm256_storeu_ps(v_row + 8, vr_hi);
				}

				// Chunk 0 (x = 0..7): monotonic window load + 1 permutevar8x32 (zero blends even for gw in 9..12!)
				__m256 vg0_lo = _mm256_permutevar8x32_ps(_mm256_loadu_ps(v_row + base0_lo), perm8_0);
				__m256 vg1_lo = _mm256_permutevar8x32_ps(_mm256_loadu_ps(v_row + base1_lo), perm8_1);
				__m256 pred_lo = _mm256_add_ps(_mm256_mul_ps(xw0_lo, vg0_lo), _mm256_mul_ps(xw1_lo, vg1_lo));
				__m256 diff_lo = _mm256_sub_ps(_mm256_loadu_ps(t_true_row[y]), pred_lo);
				err_lo = _mm256_add_ps(err_lo, _mm256_mul_ps(_mm256_loadu_ps(px_w_row[y]), _mm256_mul_ps(diff_lo, diff_lo)));

				// Chunk 1 (x = 8..11 when bw > 8): 128-bit monotonic window load + 1-cycle pshufb
				if (bw_wide)
				{
					__m128 vg0_hi = _mm_castsi128_ps(_mm_shuffle_epi8(_mm_castps_si128(_mm_loadu_ps(v_row + base0_hi)), shuf4_0_hi));
					__m128 vg1_hi = _mm_castsi128_ps(_mm_shuffle_epi8(_mm_castps_si128(_mm_loadu_ps(v_row + base1_hi)), shuf4_1_hi));
					__m128 pred_hi = _mm_add_ps(_mm_mul_ps(xw0_hi, vg0_hi), _mm_mul_ps(xw1_hi, vg1_hi));
					__m128 diff_hi = _mm_sub_ps(_mm_loadu_ps(t_true_row[y] + 8), pred_hi);
					err_hi = _mm_add_ps(err_hi, _mm_mul_ps(_mm_loadu_ps(px_w_row[y] + 8), _mm_mul_ps(diff_hi, diff_hi)));
				}
			}

			const float err_sum = hsum_ps_256(err_lo) + (bw_wide ? hsum_ps_128(err_hi) : 0.0f);
			out_ds_unit[gh - 2u][gw - 2u] = err_sum * inv_base_span;
		}
	}
}

//----------------------------------------------------------------------------------------------------
// S1.3A: Separable bilinear downsample Gram + projection sweep (Tier 2)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE void avx2_bilinear_ds_sep_sweep(
	uint32_t bw, uint32_t bh,
	uint32_t nch,
	const float cw_f[4],
	const float xc_row[4][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
	const uint16_t sep_gh_mask[11],
	const float orth1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
	const float proj1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_TRI_PAD],
	double out_kept_wsse[11][11])
{
	const uint32_t bw_n4 = (bw + 3u) >> 2;
	const uint32_t tri_bh = (bh * (bh + 1u)) >> 1;
	const double wc0 = (double)cw_f[0], wc1 = (double)cw_f[1], wc2 = (double)cw_f[2], wc3 = (double)cw_f[3];
	const __m256d z256d = _mm256_setzero_pd();

	double hx[4][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
	double gy_packed[MAX_BLOCK_TRI_PAD];

	for (uint32_t gw = 2u; gw <= bw; gw++)
	{
		const uint16_t gh_bits = sep_gh_mask[gw - 2u];
		if (!gh_bits)
			continue;

		const uint32_t gw_n4 = (gw + 3u) >> 2;
		if (gw == bw)
		{
			for (uint32_t c = 0; c < nch; c++)
			{
				for (uint32_t y = 0; y < bh; y++)
				{
					double* pDst = hx[c][y];
					_mm256_storeu_pd(pDst, _mm256_cvtps_pd(_mm_loadu_ps(xc_row[c][y])));
					if (bw_n4 >= 2u) _mm256_storeu_pd(pDst + 4, _mm256_cvtps_pd(_mm_loadu_ps(xc_row[c][y] + 4)));
					if (bw_n4 >= 3u) _mm256_storeu_pd(pDst + 8, _mm256_cvtps_pd(_mm_loadu_ps(xc_row[c][y] + 8)));
					for (uint32_t k = bw_n4 * 4u; k < MAX_BLOCK_DIM_PAD; k++)
						pDst[k] = 0.0;
				}
			}
		}
		else
		{
			const auto& qx = orth1d[bw][gw];
			for (uint32_t c = 0; c < nch; c++)
			{
				for (uint32_t y = 0; y < bh; y++)
				{
					const __m256d r0 = _mm256_cvtps_pd(_mm_loadu_ps(xc_row[c][y]));
					const __m256d r1 = (bw_n4 >= 2u) ? _mm256_cvtps_pd(_mm_loadu_ps(xc_row[c][y] + 4)) : z256d;
					const __m256d r2 = (bw_n4 >= 3u) ? _mm256_cvtps_pd(_mm_loadu_ps(xc_row[c][y] + 8)) : z256d;
					double* pDst = hx[c][y];
					for (uint32_t gx = 0; gx < gw; gx++)
					{
						__m256d acc = _mm256_mul_pd(_mm256_cvtps_pd(_mm_loadu_ps(qx[gx])), r0);
						if (bw_n4 >= 2u) acc = _mm256_add_pd(acc, _mm256_mul_pd(_mm256_cvtps_pd(_mm_loadu_ps(qx[gx] + 4)), r1));
						if (bw_n4 >= 3u) acc = _mm256_add_pd(acc, _mm256_mul_pd(_mm256_cvtps_pd(_mm_loadu_ps(qx[gx] + 8)), r2));
						pDst[gx] = hsum_pd_256(acc);
					}
					for (uint32_t k = gw; k < MAX_BLOCK_DIM_PAD; k++)
						pDst[k] = 0.0;
				}
			}
		}

		// Form bh x bh symmetric Gram matrix G_y in double
		uint32_t pk = 0;
		if (nch == 3u)
		{
			for (uint32_t y1 = 0; y1 < bh; y1++)
			{
				const __m256d a0_0 = _mm256_loadu_pd(hx[0][y1]);
				const __m256d a1_0 = _mm256_loadu_pd(hx[1][y1]);
				const __m256d a2_0 = _mm256_loadu_pd(hx[2][y1]);
				const __m256d a0_1 = (gw_n4 >= 2u) ? _mm256_loadu_pd(hx[0][y1] + 4) : z256d;
				const __m256d a1_1 = (gw_n4 >= 2u) ? _mm256_loadu_pd(hx[1][y1] + 4) : z256d;
				const __m256d a2_1 = (gw_n4 >= 2u) ? _mm256_loadu_pd(hx[2][y1] + 4) : z256d;
				const __m256d a0_2 = (gw_n4 >= 3u) ? _mm256_loadu_pd(hx[0][y1] + 8) : z256d;
				const __m256d a1_2 = (gw_n4 >= 3u) ? _mm256_loadu_pd(hx[1][y1] + 8) : z256d;
				const __m256d a2_2 = (gw_n4 >= 3u) ? _mm256_loadu_pd(hx[2][y1] + 8) : z256d;
				for (uint32_t y2 = y1; y2 < bh; y2++)
				{
					__m256d p0 = _mm256_mul_pd(a0_0, _mm256_loadu_pd(hx[0][y2]));
					__m256d p1 = _mm256_mul_pd(a1_0, _mm256_loadu_pd(hx[1][y2]));
					__m256d p2 = _mm256_mul_pd(a2_0, _mm256_loadu_pd(hx[2][y2]));
					if (gw_n4 >= 2u)
					{
						p0 = _mm256_add_pd(p0, _mm256_mul_pd(a0_1, _mm256_loadu_pd(hx[0][y2] + 4)));
						p1 = _mm256_add_pd(p1, _mm256_mul_pd(a1_1, _mm256_loadu_pd(hx[1][y2] + 4)));
						p2 = _mm256_add_pd(p2, _mm256_mul_pd(a2_1, _mm256_loadu_pd(hx[2][y2] + 4)));
					}
					if (gw_n4 >= 3u)
					{
						p0 = _mm256_add_pd(p0, _mm256_mul_pd(a0_2, _mm256_loadu_pd(hx[0][y2] + 8)));
						p1 = _mm256_add_pd(p1, _mm256_mul_pd(a1_2, _mm256_loadu_pd(hx[1][y2] + 8)));
						p2 = _mm256_add_pd(p2, _mm256_mul_pd(a2_2, _mm256_loadu_pd(hx[2][y2] + 8)));
					}
					gy_packed[pk++] = wc0 * hsum_pd_256(p0) + wc1 * hsum_pd_256(p1) + wc2 * hsum_pd_256(p2);
				}
			}
		}
		else
		{
			for (uint32_t y1 = 0; y1 < bh; y1++)
			{
				const __m256d a0_0 = _mm256_loadu_pd(hx[0][y1]);
				const __m256d a1_0 = _mm256_loadu_pd(hx[1][y1]);
				const __m256d a2_0 = _mm256_loadu_pd(hx[2][y1]);
				const __m256d a3_0 = _mm256_loadu_pd(hx[3][y1]);
				const __m256d a0_1 = (gw_n4 >= 2u) ? _mm256_loadu_pd(hx[0][y1] + 4) : z256d;
				const __m256d a1_1 = (gw_n4 >= 2u) ? _mm256_loadu_pd(hx[1][y1] + 4) : z256d;
				const __m256d a2_1 = (gw_n4 >= 2u) ? _mm256_loadu_pd(hx[2][y1] + 4) : z256d;
				const __m256d a3_1 = (gw_n4 >= 2u) ? _mm256_loadu_pd(hx[3][y1] + 4) : z256d;
				const __m256d a0_2 = (gw_n4 >= 3u) ? _mm256_loadu_pd(hx[0][y1] + 8) : z256d;
				const __m256d a1_2 = (gw_n4 >= 3u) ? _mm256_loadu_pd(hx[1][y1] + 8) : z256d;
				const __m256d a2_2 = (gw_n4 >= 3u) ? _mm256_loadu_pd(hx[2][y1] + 8) : z256d;
				const __m256d a3_2 = (gw_n4 >= 3u) ? _mm256_loadu_pd(hx[3][y1] + 8) : z256d;
				for (uint32_t y2 = y1; y2 < bh; y2++)
				{
					__m256d p0 = _mm256_mul_pd(a0_0, _mm256_loadu_pd(hx[0][y2]));
					__m256d p1 = _mm256_mul_pd(a1_0, _mm256_loadu_pd(hx[1][y2]));
					__m256d p2 = _mm256_mul_pd(a2_0, _mm256_loadu_pd(hx[2][y2]));
					__m256d p3 = _mm256_mul_pd(a3_0, _mm256_loadu_pd(hx[3][y2]));
					if (gw_n4 >= 2u)
					{
						p0 = _mm256_add_pd(p0, _mm256_mul_pd(a0_1, _mm256_loadu_pd(hx[0][y2] + 4)));
						p1 = _mm256_add_pd(p1, _mm256_mul_pd(a1_1, _mm256_loadu_pd(hx[1][y2] + 4)));
						p2 = _mm256_add_pd(p2, _mm256_mul_pd(a2_1, _mm256_loadu_pd(hx[2][y2] + 4)));
						p3 = _mm256_add_pd(p3, _mm256_mul_pd(a3_1, _mm256_loadu_pd(hx[3][y2] + 4)));
					}
					if (gw_n4 >= 3u)
					{
						p0 = _mm256_add_pd(p0, _mm256_mul_pd(a0_2, _mm256_loadu_pd(hx[0][y2] + 8)));
						p1 = _mm256_add_pd(p1, _mm256_mul_pd(a1_2, _mm256_loadu_pd(hx[1][y2] + 8)));
						p2 = _mm256_add_pd(p2, _mm256_mul_pd(a2_2, _mm256_loadu_pd(hx[2][y2] + 8)));
						p3 = _mm256_add_pd(p3, _mm256_mul_pd(a3_2, _mm256_loadu_pd(hx[3][y2] + 8)));
					}
					gy_packed[pk++] = wc0 * hsum_pd_256(p0) + wc1 * hsum_pd_256(p1)
					                + wc2 * hsum_pd_256(p2) + wc3 * hsum_pd_256(p3);
				}
			}
		}
		for (uint32_t k = tri_bh; k < MAX_BLOCK_TRI_PAD; k++)
			gy_packed[k] = 0.0;

		const uint32_t tri_pad4 = (tri_bh + 3u) & ~3u;
		for (uint32_t gh = 2u; gh <= bh; gh++)
		{
			if (!(gh_bits & (1u << (gh - 2u))))
				continue;
			const float* pPy = proj1d[bh][gh];
			__m256d acc = _mm256_setzero_pd();
			for (uint32_t k = 0; k < tri_pad4; k += 4u)
			{
				__m256d py_d = _mm256_cvtps_pd(_mm_loadu_ps(pPy + k));
				__m256d gy_d = _mm256_loadu_pd(gy_packed + k);
				acc = _mm256_add_pd(acc, _mm256_mul_pd(py_d, gy_d));
			}
			out_kept_wsse[gh - 2u][gw - 2u] = hsum_pd_256(acc);
		}
	}
}

//----------------------------------------------------------------------------------------------------
// S1.3B: Non-separable banded Cholesky projection (unified 4-channel 128-bit VEX, Tier 2)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE double avx2_bilinear_ds_nonsep_chol(
	uint32_t ng,
	uint32_t cbw,
	uint32_t nch,
	const float cw_f[4],
	const float xc_aos[MAX_BLOCK_PIXELS][4],
	const uint16_t* pInf_ofs,
	const uint8_t* pInf_texel,
	const float* pInf_wf,
	const float* pChol)
{
	float b_rhs[MAX_GRID_WEIGHTS][4];
	float y_sol[MAX_GRID_WEIGHTS][4];
	const uint32_t stride = cbw + 1u;

	for (uint32_t gi = 0; gi < ng; gi++)
	{
		const uint32_t s = pInf_ofs[gi];
		const uint32_t e = pInf_ofs[gi + 1u];
		__m128 acc = _mm_setzero_ps();
		for (uint32_t k = s; k < e; k++)
		{
			__m128 w = _mm_set1_ps(pInf_wf[k]);
			__m128 x = _mm_loadu_ps(xc_aos[pInf_texel[k]]);
			acc = _mm_add_ps(acc, _mm_mul_ps(w, x));
		}
		_mm_storeu_ps(b_rhs[gi], acc);
	}

	__m128 k_acc = _mm_setzero_ps();
	for (uint32_t i = 0; i < ng; i++)
	{
		const float* pL = pChol + i * stride;
		const __m128 inv_diag = _mm_set1_ps(pL[0]);
		const uint32_t max_d = (i < cbw) ? i : cbw;
		__m128 s = _mm_loadu_ps(b_rhs[i]);
		for (uint32_t d = 1u; d <= max_d; d++)
		{
			__m128 ld = _mm_set1_ps(pL[d]);
			__m128 py = _mm_loadu_ps(y_sol[i - d]);
			s = _mm_sub_ps(s, _mm_mul_ps(ld, py));
		}
		__m128 yv = _mm_mul_ps(s, inv_diag);
		_mm_storeu_ps(y_sol[i], yv);
		k_acc = _mm_add_ps(k_acc, _mm_mul_ps(yv, yv));
	}

	float k_arr[4];
	_mm_storeu_ps(k_arr, k_acc);
	double res = (double)cw_f[0] * (double)k_arr[0] + (double)cw_f[1] * (double)k_arr[1] + (double)cw_f[2] * (double)k_arr[2];
	if (nch > 3u)
		res += (double)cw_f[3] * (double)k_arr[3];
	return res;
}

//----------------------------------------------------------------------------------------------------
// S1.3C: Separable Moore-Penrose pseudoinverse downsample for 3 or 4 channels (Tier 2)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE void avx2_pinv_downsample_rgba(
	uint32_t bw, uint32_t bh,
	uint32_t gw, uint32_t gh,
	uint32_t nch,
	const float src_ch[4][MAX_BLOCK_PIXELS_PAD],
	float dst_ch[4][MAX_GRID_WEIGHTS],
	const float px[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
	const float py[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD])
{
	const uint32_t ng = gw * gh;
	if ((gw == bw) && (gh == bh))
	{
		const uint32_t n = bw * bh;
		for (uint32_t c = 0; c < nch; c++)
			memcpy(dst_ch[c], src_ch[c], n * sizeof(float));
		if (nch < 4u)
		{
			for (uint32_t i = 0; i < ng; i++)
				dst_ch[3][i] = 255.0f;
		}
		return;
	}

	const bool bw_wide = (bw > 8u);
	const bool gw_wide = (gw > 8u);
	const __m256 z256 = _mm256_setzero_ps();
	float row_buf[MAX_BLOCK_DIM_PAD];
	float tmp_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
	float out_row[MAX_BLOCK_DIM_PAD];

	for (uint32_t c = 0; c < nch; c++)
	{
		const float* pSrc = src_ch[c];
		if (gw == bw)
		{
			for (uint32_t y = 0; y < bh; y++)
			{
				memcpy(tmp_row[y], pSrc + y * bw, bw * sizeof(float));
				for (uint32_t k = bw; k < MAX_BLOCK_DIM_PAD; k++)
					tmp_row[y][k] = 0.0f;
			}
		}
		else
		{
			for (uint32_t k = bw; k < MAX_BLOCK_DIM_PAD; k++)
				row_buf[k] = 0.0f;
			for (uint32_t y = 0; y < bh; y++)
			{
				memcpy(row_buf, pSrc + y * bw, bw * sizeof(float));
				const __m256 r_lo = _mm256_loadu_ps(row_buf);
				const __m256 r_hi = bw_wide ? _mm256_loadu_ps(row_buf + 8) : z256;
				float* pTmp = tmp_row[y];
				uint32_t gx = 0;
				for (; gx + 4u <= gw; gx += 4u)
				{
					__m128 res4 = dot4_rows_16(px[gx], px[gx + 1u], px[gx + 2u], px[gx + 3u], r_lo, r_hi, bw_wide);
					_mm_storeu_ps(pTmp + gx, res4);
				}
				for (; gx < gw; gx++)
					pTmp[gx] = dot_row_16(px[gx], r_lo, r_hi, bw_wide);
				for (uint32_t k = gw; k < MAX_BLOCK_DIM_PAD; k++)
					pTmp[k] = 0.0f;
			}
		}

		float* pDst = dst_ch[c];
		if (gh == bh)
		{
			for (uint32_t y = 0; y < bh; y++)
				memcpy(pDst + y * gw, tmp_row[y], gw * sizeof(float));
		}
		else
		{
			for (uint32_t gy = 0; gy < gh; gy++)
			{
				const float* pCoeff = py[gy];
				__m256 cy0 = _mm256_set1_ps(pCoeff[0]);
				__m256 acc_lo = _mm256_mul_ps(cy0, _mm256_loadu_ps(tmp_row[0]));
				if (!gw_wide)
				{
					for (uint32_t y = 1u; y < bh; y++)
						acc_lo = _mm256_add_ps(acc_lo, _mm256_mul_ps(_mm256_set1_ps(pCoeff[y]), _mm256_loadu_ps(tmp_row[y])));
					_mm256_storeu_ps(out_row, acc_lo);
				}
				else
				{
					__m256 acc_hi = _mm256_mul_ps(cy0, _mm256_loadu_ps(tmp_row[0] + 8));
					for (uint32_t y = 1u; y < bh; y++)
					{
						__m256 cy = _mm256_set1_ps(pCoeff[y]);
						acc_lo = _mm256_add_ps(acc_lo, _mm256_mul_ps(cy, _mm256_loadu_ps(tmp_row[y])));
						acc_hi = _mm256_add_ps(acc_hi, _mm256_mul_ps(cy, _mm256_loadu_ps(tmp_row[y] + 8)));
					}
					_mm256_storeu_ps(out_row, acc_lo);
					_mm256_storeu_ps(out_row + 8, acc_hi);
				}
				memcpy(pDst + gy * gw, out_row, gw * sizeof(float));
			}
		}
	}

	if (nch < 4u)
	{
		for (uint32_t i = 0; i < ng; i++)
			dst_ch[3][i] = 255.0f;
	}
}

//----------------------------------------------------------------------------------------------------
// S1.4: Continuous ideal full-res [0, 64] weights (Tier 1 bit-exact elementwise!)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE void avx2_compute_ideal_fullres_weights(
	uint32_t num_pixels,
	uint32_t num_parts,
	const uint8_t* pPart_map,
	bool dual_plane,
	uint32_t ccs,
	const float ep0_f[4][4],
	const float dir0[4][4],
	const float inv_len2_0[4],
	const float inv_d1[4],
	const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
	float out_w0[MAX_BLOCK_PIXELS],
	float out_w1[MAX_BLOCK_PIXELS])
{
	if ((num_parts <= 1u) || !pPart_map)
		pPart_map = s_zero_part_map;

	if (num_pixels < 8u)
	{
		for (uint32_t i = 0; i < num_pixels; i++)
		{
			const uint32_t p = (num_parts > 1u) ? (uint32_t)pPart_map[i] : 0u;
			const float dot0 =
				(ch_buf[0][i] - ep0_f[p][0]) * dir0[p][0] +
				(ch_buf[1][i] - ep0_f[p][1]) * dir0[p][1] +
				(ch_buf[2][i] - ep0_f[p][2]) * dir0[p][2] +
				(ch_buf[3][i] - ep0_f[p][3]) * dir0[p][3];
			const float v0 = dot0 * inv_len2_0[p];
			out_w0[i] = !(v0 > 0.0f) ? 0.0f : ((v0 > 64.0f) ? 64.0f : v0);
			if (dual_plane && out_w1)
			{
				const float v1 = (ch_buf[ccs][i] - ep0_f[p][ccs]) * inv_d1[p];
				out_w1[i] = !(v1 > 0.0f) ? 0.0f : ((v1 > 64.0f) ? 64.0f : v1);
			}
		}
		return;
	}

	const __m256 c0 = _mm256_setzero_ps();
	const __m256 c64 = _mm256_set1_ps(64.0f);

	if (num_parts <= 1u)
	{
		const __m256 e0[4] = {
			_mm256_set1_ps(ep0_f[0][0]), _mm256_set1_ps(ep0_f[0][1]),
			_mm256_set1_ps(ep0_f[0][2]), _mm256_set1_ps(ep0_f[0][3])
		};
		const __m256 d0[4] = {
			_mm256_set1_ps(dir0[0][0]), _mm256_set1_ps(dir0[0][1]),
			_mm256_set1_ps(dir0[0][2]), _mm256_set1_ps(dir0[0][3])
		};
		const __m256 inv_l2 = _mm256_set1_ps(inv_len2_0[0]);
		const __m256 inv_d1_v = _mm256_set1_ps(inv_d1[0]);

		for (uint32_t i = 0; i + 8u <= num_pixels; i += 8u)
			ideal_chunk_1part(i, dual_plane, ccs, e0, d0, inv_l2, inv_d1_v, c0, c64, ch_buf, out_w0, out_w1);
		if (num_pixels & 7u)
			ideal_chunk_1part(num_pixels - 8u, dual_plane, ccs, e0, d0, inv_l2, inv_d1_v, c0, c64, ch_buf, out_w0, out_w1);
	}
	else
	{
		__m256 e0_tbl[4], d0_tbl[4];
		for (uint32_t c = 0; c < 4u; c++)
		{
			e0_tbl[c] = _mm256_set_ps(ep0_f[3][c], ep0_f[2][c], ep0_f[1][c], ep0_f[0][c], ep0_f[3][c], ep0_f[2][c], ep0_f[1][c], ep0_f[0][c]);
			d0_tbl[c] = _mm256_set_ps(dir0[3][c], dir0[2][c], dir0[1][c], dir0[0][c], dir0[3][c], dir0[2][c], dir0[1][c], dir0[0][c]);
		}
		__m256 inv_l2_tbl = _mm256_set_ps(inv_len2_0[3], inv_len2_0[2], inv_len2_0[1], inv_len2_0[0], inv_len2_0[3], inv_len2_0[2], inv_len2_0[1], inv_len2_0[0]);
		__m256 inv_d1_tbl = _mm256_set_ps(inv_d1[3], inv_d1[2], inv_d1[1], inv_d1[0], inv_d1[3], inv_d1[2], inv_d1[1], inv_d1[0]);

		for (uint32_t i = 0; i + 8u <= num_pixels; i += 8u)
			ideal_chunk_mpart(i, pPart_map, dual_plane, ccs, e0_tbl, d0_tbl, inv_l2_tbl, inv_d1_tbl, c0, c64, ch_buf, out_w0, out_w1);
		if (num_pixels & 7u)
			ideal_chunk_mpart(num_pixels - 8u, pPart_map, dual_plane, ccs, e0_tbl, d0_tbl, inv_l2_tbl, inv_d1_tbl, c0, c64, ch_buf, out_w0, out_w1);
	}
}

//====================================================================================================
// BATCH S2 AVX2 KERNELS
//====================================================================================================

namespace
{
	static inline uint32_t avx2_ctz32(uint32_t m)
	{
#if defined(_MSC_VER)
		unsigned long idx = 0;
		_BitScanForward(&idx, m);
		return (uint32_t)idx;
#else
		return (uint32_t)__builtin_ctz(m);
#endif
	}

	static inline uint32_t load_u32_unaligned(const void* p)
	{
		uint32_t v;
		memcpy(&v, p, sizeof(uint32_t));
		return v;
	}

	static inline void store_u32_unaligned(void* p, uint32_t v)
	{
		memcpy(p, &v, sizeof(uint32_t));
	}

	// Build 16 entries of interleaved RGBA8 ASTC interpolated colors using exact 16-bit algebraic identity.
	static inline void avx2_interp_16_rgba(
		const int ep[4][2],
		bool is_srgb,
		__m256i w16,
		uint8_t out_rgba[16][4])
	{
		__m128i ch_u8[4];
		const __m256i c32 = _mm256_set1_epi16(32);
		for (uint32_t c = 0; c < 4u; c++)
		{
			const __m256i l0 = _mm256_set1_epi16((int16_t)(ep[c][0] << 6));
			const __m256i dl = _mm256_set1_epi16((int16_t)(ep[c][1] - ep[c][0]));
			__m256i dec16 = is_srgb ? interp_16_srgb(l0, dl, w16, c32) : interp_16_ldr8(l0, dl, w16, c32);
			__m128i lo = _mm256_castsi256_si128(dec16);
			__m128i hi = _mm256_extracti128_si256(dec16, 1);
			ch_u8[c] = _mm_packus_epi16(lo, hi);
		}
		// Transpose 4x16 bytes -> 16x4 interleaved RGBA8
		__m128i rg_lo = _mm_unpacklo_epi8(ch_u8[0], ch_u8[1]);
		__m128i rg_hi = _mm_unpackhi_epi8(ch_u8[0], ch_u8[1]);
		__m128i ba_lo = _mm_unpacklo_epi8(ch_u8[2], ch_u8[3]);
		__m128i ba_hi = _mm_unpackhi_epi8(ch_u8[2], ch_u8[3]);
		_mm_storeu_si128((__m128i*)(out_rgba[0]),  _mm_unpacklo_epi16(rg_lo, ba_lo));
		_mm_storeu_si128((__m128i*)(out_rgba[4]),  _mm_unpackhi_epi16(rg_lo, ba_lo));
		_mm_storeu_si128((__m128i*)(out_rgba[8]),  _mm_unpacklo_epi16(rg_hi, ba_hi));
		_mm_storeu_si128((__m128i*)(out_rgba[12]), _mm_unpackhi_epi16(rg_hi, ba_hi));
	}

	static inline uint64_t avx2_eval_rgba_u64_scalar(
		const uint8_t dec_c[4],
		const uint8_t px[4],
		const uint32_t cw[4],
		bool dual_plane,
		uint32_t plane,
		uint32_t ccs)
	{
		if (!dual_plane)
		{
			const int dr = (int)dec_c[0] - (int)px[0];
			const int dg = (int)dec_c[1] - (int)px[1];
			const int db = (int)dec_c[2] - (int)px[2];
			const int da = (int)dec_c[3] - (int)px[3];
			return (uint64_t)(dr * dr) * cw[0] + (uint64_t)(dg * dg) * cw[1] +
				(uint64_t)(db * db) * cw[2] + (uint64_t)(da * da) * cw[3];
		}
		if (plane == 1u)
		{
			const int d = (int)dec_c[ccs] - (int)px[ccs];
			return (uint64_t)(d * d) * cw[ccs];
		}
		uint64_t e = 0;
		if (ccs != 0u) { const int d = (int)dec_c[0] - (int)px[0]; e += (uint64_t)(d * d) * cw[0]; }
		if (ccs != 1u) { const int d = (int)dec_c[1] - (int)px[1]; e += (uint64_t)(d * d) * cw[1]; }
		if (ccs != 2u) { const int d = (int)dec_c[2] - (int)px[2]; e += (uint64_t)(d * d) * cw[2]; }
		if (ccs != 3u) { const int d = (int)dec_c[3] - (int)px[3]; e += (uint64_t)(d * d) * cw[3]; }
		return e;
	}

	// Evaluate 4 candidate RGBA8 LUT entries against broadcast pixel in 1 AVX2 operation (unit_cw path).
	static inline void avx2_eval4_unit_cw(
		uint32_t v0, uint32_t v1, uint32_t v2, uint32_t v3,
		__m256i px_i16_256,
		__m256i ch_mask_256,
		uint32_t out_e[4])
	{
		__m128i packed = _mm_set_epi32((int)v3, (int)v2, (int)v1, (int)v0);
		__m256i d16 = _mm256_sub_epi16(_mm256_cvtepu8_epi16(packed), px_i16_256);
		d16 = _mm256_and_si256(d16, ch_mask_256);
		__m256i sq = _mm256_madd_epi16(d16, d16);
		__m256i hs = _mm256_hadd_epi32(sq, sq);
		__m128i lo = _mm256_castsi256_si128(hs);
		__m128i hi = _mm256_extracti128_si256(hs, 1);
		out_e[0] = (uint32_t)_mm_cvtsi128_si32(lo);
		out_e[1] = (uint32_t)_mm_extract_epi32(lo, 1);
		out_e[2] = (uint32_t)_mm_cvtsi128_si32(hi);
		out_e[3] = (uint32_t)_mm_extract_epi32(hi, 1);
	}

	// Evaluate 4 candidate RGBA8 LUT entries with general cw[4] (max_cw <= 8192 -> exact signed int32).
	static inline void avx2_eval4_gen_cw32(
		uint32_t v0, uint32_t v1, uint32_t v2, uint32_t v3,
		__m256i px_i16_256,
		__m256i cw_lo_256,
		uint32_t out_e[4])
	{
		__m128i packed = _mm_set_epi32((int)v3, (int)v2, (int)v1, (int)v0);
		__m256i d16 = _mm256_sub_epi16(_mm256_cvtepu8_epi16(packed), px_i16_256);
		__m128i d_lo = _mm256_castsi256_si128(d16);
		__m128i d_hi = _mm256_extracti128_si256(d16, 1);
		__m256i d32_01 = _mm256_cvtepi16_epi32(d_lo);
		__m256i d32_23 = _mm256_cvtepi16_epi32(d_hi);
		__m256i wsq01 = _mm256_mullo_epi32(_mm256_mullo_epi32(d32_01, d32_01), cw_lo_256);
		__m256i wsq23 = _mm256_mullo_epi32(_mm256_mullo_epi32(d32_23, d32_23), cw_lo_256);
		__m256i s1 = _mm256_hadd_epi32(wsq01, wsq23); // [e0a, e0b, e2a, e2b | e1a, e1b, e3a, e3b]
		__m256i s2 = _mm256_hadd_epi32(s1, s1);       // [e0, e2, e0, e2 | e1, e3, e1, e3]
		__m128i lo = _mm256_castsi256_si128(s2);
		__m128i hi = _mm256_extracti128_si256(s2, 1);
		out_e[0] = (uint32_t)_mm_cvtsi128_si32(lo);
		out_e[2] = (uint32_t)_mm_extract_epi32(lo, 1);
		out_e[1] = (uint32_t)_mm_cvtsi128_si32(hi);
		out_e[3] = (uint32_t)_mm_extract_epi32(hi, 1);
	}

	// AVX2 popcount of 4 uint64 lanes (each lane returns byte popcount sum in [0..64]).
	static inline __m256i avx2_popcnt_bytes(__m256i v, __m256i lut, __m256i mask_0f)
	{
		__m256i lo = _mm256_and_si256(v, mask_0f);
		__m256i hi = _mm256_and_si256(_mm256_srli_epi16(v, 4), mask_0f);
		return _mm256_add_epi8(_mm256_shuffle_epi8(lut, lo), _mm256_shuffle_epi8(lut, hi));
	}

	// AVX2 horizontal sum of 4 doubles in __m256d.
	static inline double avx2_hsum_pd(__m256d v)
	{
		__m128d lo = _mm256_castpd256_pd128(v);
		__m128d hi = _mm256_extractf128_pd(v, 1);
		__m128d s = _mm_add_pd(lo, hi);
		return _mm_cvtsd_f64(_mm_add_sd(s, _mm_unpackhi_pd(s, s)));
	}

	// NaN-safe 4-wide double profile objective evaluation for solve_rgb_base_scale_ls (zero FMA!).
	static inline __m256d avx2_eval_profile_x4(
		__m256d va,
		bool is_dp,
		const double s_uu[3],
		const double s_ut[3],
		const double s_tt[3],
		const double s_up[3],
		const double s_tp[3],
		double cw0, double cw1, double cw2)
	{
		const __m256d vzero = _mm256_setzero_pd();
		const __m256d vone  = _mm256_set1_pd(1.0);
		const __m256d vtwo  = _mm256_set1_pd(2.0);
		const __m256d v255  = _mm256_set1_pd(255.0);
		const __m256d va2   = _mm256_mul_pd(va, va);
		const __m256d va2x  = _mm256_mul_pd(vtwo, va);

		if (!is_dp)
		{
			const __m256d d = _mm256_add_pd(
				_mm256_add_pd(_mm256_mul_pd(va2, _mm256_set1_pd(s_uu[0])), _mm256_mul_pd(va2x, _mm256_set1_pd(s_ut[0]))),
				_mm256_set1_pd(s_tt[0]));
			const __m256d d_pos = _mm256_cmp_pd(d, vzero, _CMP_GT_OQ);
			const __m256d safe_d = _mm256_blendv_pd(vone, d, d_pos);
			const __m256d inv_d = _mm256_blendv_pd(vzero, _mm256_div_pd(vone, safe_d), d_pos);
			const __m256d d255 = _mm256_mul_pd(v255, d);

			const __m256d n0 = _mm256_add_pd(_mm256_mul_pd(va, _mm256_set1_pd(s_up[0])), _mm256_set1_pd(s_tp[0]));
			const __m256d n1 = _mm256_add_pd(_mm256_mul_pd(va, _mm256_set1_pd(s_up[1])), _mm256_set1_pd(s_tp[1]));
			const __m256d n2 = _mm256_add_pd(_mm256_mul_pd(va, _mm256_set1_pd(s_up[2])), _mm256_set1_pd(s_tp[2]));

			__m256d b0 = _mm256_mul_pd(n0, inv_d);
			b0 = _mm256_blendv_pd(b0, v255, _mm256_cmp_pd(n0, d255, _CMP_GE_OQ));
			b0 = _mm256_blendv_pd(b0, vzero, _mm256_cmp_pd(n0, vzero, _CMP_LE_OQ));

			__m256d b1 = _mm256_mul_pd(n1, inv_d);
			b1 = _mm256_blendv_pd(b1, v255, _mm256_cmp_pd(n1, d255, _CMP_GE_OQ));
			b1 = _mm256_blendv_pd(b1, vzero, _mm256_cmp_pd(n1, vzero, _CMP_LE_OQ));

			__m256d b2 = _mm256_mul_pd(n2, inv_d);
			b2 = _mm256_blendv_pd(b2, v255, _mm256_cmp_pd(n2, d255, _CMP_GE_OQ));
			b2 = _mm256_blendv_pd(b2, vzero, _mm256_cmp_pd(n2, vzero, _CMP_LE_OQ));

			__m256d t0 = _mm256_mul_pd(_mm256_mul_pd(_mm256_set1_pd(cw0), b0), _mm256_sub_pd(_mm256_mul_pd(b0, d), _mm256_mul_pd(vtwo, n0)));
			__m256d t1 = _mm256_mul_pd(_mm256_mul_pd(_mm256_set1_pd(cw1), b1), _mm256_sub_pd(_mm256_mul_pd(b1, d), _mm256_mul_pd(vtwo, n1)));
			__m256d t2 = _mm256_mul_pd(_mm256_mul_pd(_mm256_set1_pd(cw2), b2), _mm256_sub_pd(_mm256_mul_pd(b2, d), _mm256_mul_pd(vtwo, n2)));
			return _mm256_add_pd(_mm256_add_pd(t0, t1), t2);
		}
		else
		{
			const double cwa[3] = { cw0, cw1, cw2 };
			__m256d total = vzero;
			for (uint32_t c = 0; c < 3u; c++)
			{
				const __m256d dc = _mm256_add_pd(
					_mm256_add_pd(_mm256_mul_pd(va2, _mm256_set1_pd(s_uu[c])), _mm256_mul_pd(va2x, _mm256_set1_pd(s_ut[c]))),
					_mm256_set1_pd(s_tt[c]));
				const __m256d d_pos = _mm256_cmp_pd(dc, vzero, _CMP_GT_OQ);
				const __m256d safe_d = _mm256_blendv_pd(vone, dc, d_pos);
				const __m256d inv_d = _mm256_blendv_pd(vzero, _mm256_div_pd(vone, safe_d), d_pos);
				const __m256d d255 = _mm256_mul_pd(v255, dc);
				const __m256d nc = _mm256_add_pd(_mm256_mul_pd(va, _mm256_set1_pd(s_up[c])), _mm256_set1_pd(s_tp[c]));
				__m256d bc = _mm256_mul_pd(nc, inv_d);
				bc = _mm256_blendv_pd(bc, v255, _mm256_cmp_pd(nc, d255, _CMP_GE_OQ));
				bc = _mm256_blendv_pd(bc, vzero, _mm256_cmp_pd(nc, vzero, _CMP_LE_OQ));
				__m256d tc = _mm256_mul_pd(_mm256_mul_pd(_mm256_set1_pd(cwa[c]), bc), _mm256_sub_pd(_mm256_mul_pd(bc, dc), _mm256_mul_pd(vtwo, nc)));
				total = _mm256_add_pd(total, tc);
			}
			return total;
		}
	}
} // anonymous namespace

//----------------------------------------------------------------------------------------------------
// S2.1A: Exact full-grid (!m_is_upsampling) incremental weight polish (Tier 1 bit-exact!)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE bool avx2_polish_weights_fullgrid(
	uint32_t num_pixels,
	uint32_t num_parts,
	const uint8_t* pPart_map,
	bool is_srgb,
	bool dual_plane,
	uint32_t ccs,
	int num_levels,
	const uint8_t* pISE_to_val,
	const uint8_t* pISE_to_rank,
	const uint8_t* pRank_to_ISE,
	const uint8_t* pVal_to_ise,
	const int ep8[4][4][2],
	const uint8_t* pSrc_rgba,
	const uint32_t cw[4],
	uint32_t max_passes,
	int search_radius,
	uint8_t* pWeights,
	uint64_t& out_total_u64)
{
	if ((num_parts <= 1u) || !pPart_map)
		pPart_map = s_zero_part_map;

	// 1. Build rank_lut[s][r][4] via exact 16-bit algebraic AVX2 interpolation (<= 32 ranks)
	uint8_t rank_lut[4][32][4];
	int16_t w_ranks[32];
	memset(w_ranks, 0, sizeof(w_ranks));
	for (int r = 0; r < num_levels; r++)
		w_ranks[r] = (int16_t)pISE_to_val[pRank_to_ISE[r]];

	const __m256i w_lo16 = _mm256_loadu_si256((const __m256i*)(w_ranks));
	const __m256i w_hi16 = (num_levels > 16) ? _mm256_loadu_si256((const __m256i*)(w_ranks + 16)) : _mm256_setzero_si256();
	for (uint32_t s = 0; s < num_parts; s++)
	{
		avx2_interp_16_rgba(ep8[s], is_srgb, w_lo16, rank_lut[s]);
		if (num_levels > 16)
			avx2_interp_16_rgba(ep8[s], is_srgb, w_hi16, rank_lut[s] + 16);
	}

	uint32_t rank_lut32[4][32];
	for (uint32_t s = 0; s < num_parts; s++)
		for (int r = 0; r < num_levels; r++)
			rank_lut32[s][r] = load_u32_unaligned(rank_lut[s][r]);

	const uint32_t num_planes = dual_plane ? 2u : 1u;
	const bool unit_cw = (cw[0] == 1u) && (cw[1] == 1u) && (cw[2] == 1u) && (cw[3] == 1u);
	const uint32_t max_cw = (cw[0] > cw[1] ? cw[0] : cw[1]) > (cw[2] > cw[3] ? cw[2] : cw[3])
		? (cw[0] > cw[1] ? cw[0] : cw[1]) : (cw[2] > cw[3] ? cw[2] : cw[3]);
	const bool use_cw32 = (!unit_cw) && (max_cw <= 8192u);

	bool any_changed = false;
	uint64_t total_u64 = 0;

	for (uint32_t plane = 0; plane < num_planes; plane++)
	{
		// Precompute per-subset endpoint analytic parameters ONCE outside the pixel loop
		int e0_s[4][4];
		int64_t wd_s[4][4];
		int64_t den_s[4];
		uint32_t eff_cw[4];
		uint16_t mask16[4];
		for (uint32_t c = 0; c < 4u; c++)
		{
			const bool active = (!dual_plane) || ((plane == 1u) ? (c == ccs) : (c != ccs));
			eff_cw[c] = active ? cw[c] : 0u;
			mask16[c] = active ? 0xFFFFu : 0x0000u;
		}
		const __m128i m128 = _mm_set_epi16((short)mask16[3], (short)mask16[2], (short)mask16[1], (short)mask16[0],
			(short)mask16[3], (short)mask16[2], (short)mask16[1], (short)mask16[0]);
		const __m256i ch_mask_256 = _mm256_broadcastsi128_si256(m128);
		const __m128i cw128 = _mm_set_epi32((int)eff_cw[3], (int)eff_cw[2], (int)eff_cw[1], (int)eff_cw[0]);
		const __m256i cw_256 = _mm256_broadcastsi128_si256(cw128);

		for (uint32_t s = 0; s < num_parts; s++)
		{
			int64_t den = 0;
			for (uint32_t c = 0; c < 4u; c++)
			{
				e0_s[s][c] = ep8[s][c][0];
				const int d = ep8[s][c][1] - ep8[s][c][0];
				if (eff_cw[c] != 0u && d != 0)
				{
					wd_s[s][c] = (int64_t)eff_cw[c] * (int64_t)d;
					den += (int64_t)eff_cw[c] * (int64_t)d * (int64_t)d;
				}
				else
				{
					wd_s[s][c] = 0;
				}
			}
			den_s[s] = den;
		}

		for (uint32_t ti = 0; ti < num_pixels; ti++)
		{
			const uint32_t subset = (num_parts > 1u) ? (uint32_t)pPart_map[ti] : 0u;
			const uint8_t* px = pSrc_rgba + ti * 4u;
			const uint32_t w_idx = ti * num_planes + plane;
			const uint8_t orig_ise = pWeights[w_idx];
			int best_rank = (int)pISE_to_rank[orig_ise];
			const uint32_t* lut32 = rank_lut32[subset];

			const __m128i px_u8 = _mm_set1_epi32((int)load_u32_unaligned(px));
			const __m256i px_i16_256 = _mm256_cvtepu8_epi16(px_u8);

			auto eval4 = [&](int r0, int r1, int r2, int r3, uint64_t out64[4])
			{
				if (unit_cw)
				{
					uint32_t e32[4];
					avx2_eval4_unit_cw(lut32[r0], lut32[r1], lut32[r2], lut32[r3], px_i16_256, ch_mask_256, e32);
					out64[0] = e32[0]; out64[1] = e32[1]; out64[2] = e32[2]; out64[3] = e32[3];
				}
				else if (use_cw32)
				{
					uint32_t e32[4];
					avx2_eval4_gen_cw32(lut32[r0], lut32[r1], lut32[r2], lut32[r3], px_i16_256, cw_256, e32);
					out64[0] = e32[0]; out64[1] = e32[1]; out64[2] = e32[2]; out64[3] = e32[3];
				}
				else
				{
					out64[0] = avx2_eval_rgba_u64_scalar(rank_lut[subset][r0], px, cw, dual_plane, plane, ccs);
					out64[1] = avx2_eval_rgba_u64_scalar(rank_lut[subset][r1], px, cw, dual_plane, plane, ccs);
					out64[2] = avx2_eval_rgba_u64_scalar(rank_lut[subset][r2], px, cw, dual_plane, plane, ccs);
					out64[3] = avx2_eval_rgba_u64_scalar(rank_lut[subset][r3], px, cw, dual_plane, plane, ccs);
				}
			};

			// Compute analytic ideal rank and evaluate [orig_rank, r_ideal-1, r_ideal, r_ideal+1] together in 1 SIMD op!
			const int64_t den = den_s[subset];
			int r_ideal = -1;
			if (den > 0)
			{
				int w_ideal;
				if ((max_cw <= 8192u) && (den <= 33292288LL))
				{
					const int32_t num =
						(int32_t)wd_s[subset][0] * ((int32_t)px[0] - e0_s[subset][0]) +
						(int32_t)wd_s[subset][1] * ((int32_t)px[1] - e0_s[subset][1]) +
						(int32_t)wd_s[subset][2] * ((int32_t)px[2] - e0_s[subset][2]) +
						(int32_t)wd_s[subset][3] * ((int32_t)px[3] - e0_s[subset][3]);
					if (num <= 0)
						w_ideal = 0;
					else if (num >= (int32_t)den)
						w_ideal = 64;
					else
						w_ideal = (int)(((uint32_t)num * 64u + ((uint32_t)den >> 1)) / (uint32_t)den);
				}
				else
				{
					const int64_t num =
						wd_s[subset][0] * (int64_t)((int)px[0] - e0_s[subset][0]) +
						wd_s[subset][1] * (int64_t)((int)px[1] - e0_s[subset][1]) +
						wd_s[subset][2] * (int64_t)((int)px[2] - e0_s[subset][2]) +
						wd_s[subset][3] * (int64_t)((int)px[3] - e0_s[subset][3]);
					if (num <= 0)
						w_ideal = 0;
					else if (num >= den)
						w_ideal = 64;
					else
						w_ideal = (int)((num * 64 + (den >> 1)) / den);
				}
				r_ideal = (int)pISE_to_rank[pVal_to_ise[w_ideal]];
			}

			const int rm1 = (r_ideal > 0) ? (r_ideal - 1) : best_rank;
			const int r0p = (r_ideal >= 0) ? r_ideal : best_rank;
			const int rp1 = (r_ideal >= 0 && r_ideal + 1 < num_levels) ? (r_ideal + 1) : best_rank;

			uint64_t e4[4];
			eval4(best_rank, rm1, r0p, rp1, e4);
			uint64_t best_e = e4[0];
			if (best_e == 0)
				continue;

			uint8_t best_ise = orig_ise;
			if (r_ideal >= 0)
			{
				if ((r_ideal > 0) && (e4[1] < best_e))
				{
					best_e = e4[1];
					best_rank = r_ideal - 1;
					best_ise = pRank_to_ISE[best_rank];
					any_changed = true;
				}
				if (e4[2] < best_e)
				{
					best_e = e4[2];
					best_rank = r_ideal;
					best_ise = pRank_to_ISE[best_rank];
					any_changed = true;
				}
				if ((r_ideal + 1 < num_levels) && (e4[3] < best_e))
				{
					best_e = e4[3];
					best_rank = r_ideal + 1;
					best_ise = pRank_to_ISE[best_rank];
					any_changed = true;
				}
			}

			// Exact local coordinate descent in scalar visitation order {c-1, c+1, c-2, c+2, ...}
			for (uint32_t pass = 0; (pass < max_passes) && (best_e > 0); pass++)
			{
				const int center = best_rank;
				bool improved = false;
				for (int base_step = 1; base_step <= search_radius; base_step += 2)
				{
					const int s1 = base_step;
					const int s2 = base_step + 1;
					const bool has_s2 = (s2 <= search_radius);
					const int c0 = center - s1;
					const int c1 = center + s1;
					const int c2 = has_s2 ? (center - s2) : -1;
					const int c3 = has_s2 ? (center + s2) : num_levels;

					const int q0 = (c0 >= 0) ? c0 : center;
					const int q1 = (c1 < num_levels) ? c1 : center;
					const int q2 = (c2 >= 0) ? c2 : center;
					const int q3 = (c3 < num_levels) ? c3 : center;

					eval4(q0, q1, q2, q3, e4);
					if ((c0 >= 0) && (e4[0] < best_e))
					{
						best_e = e4[0]; best_rank = c0; best_ise = pRank_to_ISE[c0]; improved = true; any_changed = true;
					}
					if ((c1 < num_levels) && (e4[1] < best_e))
					{
						best_e = e4[1]; best_rank = c1; best_ise = pRank_to_ISE[c1]; improved = true; any_changed = true;
					}
					if ((c2 >= 0) && (e4[2] < best_e))
					{
						best_e = e4[2]; best_rank = c2; best_ise = pRank_to_ISE[c2]; improved = true; any_changed = true;
					}
					if ((c3 < num_levels) && (e4[3] < best_e))
					{
						best_e = e4[3]; best_rank = c3; best_ise = pRank_to_ISE[c3]; improved = true; any_changed = true;
					}
				}
				if (!improved)
					break;
			}

			pWeights[w_idx] = best_ise;
			total_u64 += best_e;
		}
	}

	out_total_u64 = total_u64;
	return any_changed;
}

//----------------------------------------------------------------------------------------------------
// S2.1B: Exact upsampled (m_is_upsampling) incremental weight polish (Tier 1 bit-exact!)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE bool avx2_polish_weights_upsampled(
	uint32_t num_pixels,
	uint32_t num_grid,
	uint32_t num_parts,
	const uint8_t* pPart_map,
	bool is_srgb,
	bool dual_plane,
	uint32_t ccs,
	int num_levels,
	const uint8_t* pISE_to_val,
	const uint8_t* pISE_to_rank,
	const uint8_t* pRank_to_ISE,
	const int ep8[4][4][2],
	const uint8_t* pSrc_rgba,
	const uint32_t cw[4],
	const uint16_t* pInf_ofs,
	const uint8_t* pInf_texel,
	const uint8_t* pInf_w16,
	const uint64_t* pGrid_nbr_mask,
	uint32_t max_passes,
	int search_radius,
	uint8_t* pWeights,
	uint64_t& out_total_u64)
{
	if ((num_parts <= 1u) || !pPart_map)
		pPart_map = s_zero_part_map;

	// 1. Vectorized exact interp_lut[s][0..64][4] construction
	uint8_t interp_lut[4][65][4];
	const __m256i w_base = _mm256_setr_epi16(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
	const __m256i w_step = _mm256_set1_epi16(16);
	for (uint32_t s = 0; s < num_parts; s++)
	{
		__m256i wv = w_base;
		for (uint32_t b = 0; b < 64u; b += 16u)
		{
			avx2_interp_16_rgba(ep8[s], is_srgb, wv, interp_lut[s] + b);
			wv = _mm256_add_epi16(wv, w_step);
		}
		interp_lut[s][64][0] = (uint8_t)ep8[s][0][1];
		interp_lut[s][64][1] = (uint8_t)ep8[s][1][1];
		interp_lut[s][64][2] = (uint8_t)ep8[s][2][1];
		interp_lut[s][64][3] = (uint8_t)ep8[s][3][1];
	}

	const uint32_t num_planes = dual_plane ? 2u : 1u;
	const bool unit_cw = (cw[0] == 1u) && (cw[1] == 1u) && (cw[2] == 1u) && (cw[3] == 1u);
	const uint32_t wr = cw[0], wg = cw[1], wb = cw[2], wa = cw[3];

	int acc[2][MAX_BLOCK_PIXELS];
	memset(acc, 0, sizeof(acc));
	for (uint32_t plane = 0; plane < num_planes; plane++)
	{
		for (uint32_t g = 0; g < num_grid; g++)
		{
			const int v = (int)pISE_to_val[pWeights[g * num_planes + plane]];
			if (v == 0)
				continue;
			const uint16_t start = pInf_ofs[g];
			const uint16_t end = pInf_ofs[g + 1u];
			for (uint16_t e = start; e < end; e++)
				acc[plane][pInf_texel[e]] += (int)pInf_w16[e] * v;
		}
	}

	auto eval_texel_u64 = [&](uint32_t plane, uint32_t ti, uint32_t w) -> uint64_t
	{
		const uint32_t subset = (num_parts > 1u) ? (uint32_t)pPart_map[ti] : 0u;
		return avx2_eval_rgba_u64_scalar(interp_lut[subset][w], pSrc_rgba + ti * 4u, cw, dual_plane, plane, ccs);
	};

	const uint64_t all_grid_mask = (num_grid >= 64u) ? ~0ULL : (((uint64_t)1u << num_grid) - 1u);
	uint64_t dirty_mask[2] = { all_grid_mask, all_grid_mask };
	bool any_changed = false;

	uint64_t tex_err[2][MAX_BLOCK_PIXELS];
	uint64_t total_wsse_u64 = 0;
	for (uint32_t plane = 0; plane < num_planes; plane++)
	{
		const int* pAcc = acc[plane];
		for (uint32_t ti = 0; ti < num_pixels; ti++)
		{
			const uint32_t w = (uint32_t)(pAcc[ti] + 8) >> 4;
			const uint64_t te = eval_texel_u64(plane, ti, w);
			tex_err[plane][ti] = te;
			total_wsse_u64 += te;
		}
	}

	// Single-pass fused dir=-1 and dir=+1 coordinate descent with independent early-abort
	for (uint32_t pass = 0; pass < max_passes; pass++)
	{
		bool pass_changed = false;
		for (uint32_t plane = 0; plane < num_planes; plane++)
		{
			uint64_t cur_dirty = dirty_mask[plane];
			dirty_mask[plane] = 0ULL;
			if (!cur_dirty)
				continue;

			int* pAcc = acc[plane];
			uint64_t* pTexErr = tex_err[plane];
			for (uint32_t g = 0; g < num_grid; g++)
			{
				if (!((cur_dirty >> g) & 1ULL))
					continue;
				const uint16_t start = pInf_ofs[g];
				const uint16_t end = pInf_ofs[g + 1u];
				if (start == end)
					continue;

				uint64_t orig_local = 0;
				for (uint16_t e = start; e < end; e++)
					orig_local += pTexErr[pInf_texel[e]];
				if (orig_local == 0)
					continue;

				const uint32_t w_idx = g * num_planes + plane;
				const uint8_t orig_ise = pWeights[w_idx];
				const int orig_val = (int)pISE_to_val[orig_ise];
				const int cur_rank = (int)pISE_to_rank[orig_ise];
				uint64_t best_local = orig_local;
				uint8_t best_ise = orig_ise;
				int best_dv = 0;

				for (int step = 1; step <= search_radius; step++)
				{
					const int nr_m = cur_rank - step;
					const int nr_p = cur_rank + step;
					const bool has_m = (nr_m >= 0);
					const bool has_p = (nr_p < num_levels);

					if (has_m && has_p && (!dual_plane) && unit_cw)
					{
						// Fused dir=-1 and dir=+1 in uint32_t (exact, zero cw multiplies, shared loads!)
						const uint8_t ise_m = pRank_to_ISE[nr_m];
						const uint8_t ise_p = pRank_to_ISE[nr_p];
						const int dv_m = (int)pISE_to_val[ise_m] - orig_val;
						const int dv_p = (int)pISE_to_val[ise_p] - orig_val;
						const uint32_t limit32 = (best_local <= 0xFFFFFFFFULL) ? (uint32_t)best_local : 0xFFFFFFFFu;
						uint32_t err_m = 0u, err_p = 0u;
						bool alive_m = true, alive_p = true;

						if (num_parts <= 1u)
						{
							const uint8_t (*lut)[4] = interp_lut[0];
							for (uint16_t e = start; e < end; e++)
							{
								const uint32_t ti = pInf_texel[e];
								const int base_a = pAcc[ti] + 8;
								const int w16 = (int)pInf_w16[e];
								const uint8_t* px = pSrc_rgba + ti * 4u;
								const int pr = (int)px[0], pg = (int)px[1], pb = (int)px[2], pa = (int)px[3];
								if (alive_m)
								{
									const uint8_t* dc = lut[(uint32_t)(base_a + w16 * dv_m) >> 4];
									const int dr = (int)dc[0] - pr, dg = (int)dc[1] - pg, db = (int)dc[2] - pb, da = (int)dc[3] - pa;
									err_m += (uint32_t)(dr * dr + dg * dg + db * db + da * da);
									if (err_m >= limit32) alive_m = false;
								}
								if (alive_p)
								{
									const uint8_t* dc = lut[(uint32_t)(base_a + w16 * dv_p) >> 4];
									const int dr = (int)dc[0] - pr, dg = (int)dc[1] - pg, db = (int)dc[2] - pb, da = (int)dc[3] - pa;
									err_p += (uint32_t)(dr * dr + dg * dg + db * db + da * da);
									if (err_p >= limit32) alive_p = false;
								}
								if (!(alive_m | alive_p))
									break;
							}
						}
						else
						{
							for (uint16_t e = start; e < end; e++)
							{
								const uint32_t ti = pInf_texel[e];
								const int base_a = pAcc[ti] + 8;
								const int w16 = (int)pInf_w16[e];
								const uint8_t* px = pSrc_rgba + ti * 4u;
								const uint8_t (*lut)[4] = interp_lut[pPart_map[ti]];
								const int pr = (int)px[0], pg = (int)px[1], pb = (int)px[2], pa = (int)px[3];
								if (alive_m)
								{
									const uint8_t* dc = lut[(uint32_t)(base_a + w16 * dv_m) >> 4];
									const int dr = (int)dc[0] - pr, dg = (int)dc[1] - pg, db = (int)dc[2] - pb, da = (int)dc[3] - pa;
									err_m += (uint32_t)(dr * dr + dg * dg + db * db + da * da);
									if (err_m >= limit32) alive_m = false;
								}
								if (alive_p)
								{
									const uint8_t* dc = lut[(uint32_t)(base_a + w16 * dv_p) >> 4];
									const int dr = (int)dc[0] - pr, dg = (int)dc[1] - pg, db = (int)dc[2] - pb, da = (int)dc[3] - pa;
									err_p += (uint32_t)(dr * dr + dg * dg + db * db + da * da);
									if (err_p >= limit32) alive_p = false;
								}
								if (!(alive_m | alive_p))
									break;
							}
						}
						// Exact scalar tie-breaking: check dir=-1 strictly before dir=+1
						if (alive_m && ((uint64_t)err_m < best_local))
						{
							best_local = (uint64_t)err_m;
							best_ise = ise_m;
							best_dv = dv_m;
							pass_changed = true;
							any_changed = true;
						}
						if (alive_p && ((uint64_t)err_p < best_local))
						{
							best_local = (uint64_t)err_p;
							best_ise = ise_p;
							best_dv = dv_p;
							pass_changed = true;
							any_changed = true;
						}
					}
					else
					{
						for (int dir = -1; dir <= 1; dir += 2)
						{
							const int nr = cur_rank + dir * step;
							if ((nr < 0) || (nr >= num_levels))
								continue;
							const uint8_t trial_ise = pRank_to_ISE[nr];
							const int dv = (int)pISE_to_val[trial_ise] - orig_val;
							uint64_t err = 0;
							if (!dual_plane)
							{
								for (uint16_t e = start; e < end; e++)
								{
									const uint32_t ti = pInf_texel[e];
									const uint32_t w = (uint32_t)(pAcc[ti] + (int)pInf_w16[e] * dv + 8) >> 4;
									const uint32_t subset = (num_parts > 1u) ? (uint32_t)pPart_map[ti] : 0u;
									const uint8_t* dc = interp_lut[subset][w];
									const uint8_t* px = pSrc_rgba + ti * 4u;
									const int dr = (int)dc[0] - (int)px[0];
									const int dg = (int)dc[1] - (int)px[1];
									const int db = (int)dc[2] - (int)px[2];
									const int da = (int)dc[3] - (int)px[3];
									err += (uint64_t)(dr * dr) * wr + (uint64_t)(dg * dg) * wg +
										(uint64_t)(db * db) * wb + (uint64_t)(da * da) * wa;
									if (err >= best_local)
										break;
								}
							}
							else
							{
								for (uint16_t e = start; e < end; e++)
								{
									const uint32_t ti = pInf_texel[e];
									const uint32_t w = (uint32_t)(pAcc[ti] + (int)pInf_w16[e] * dv + 8) >> 4;
									err += eval_texel_u64(plane, ti, w);
									if (err >= best_local)
										break;
								}
							}
							if (err < best_local)
							{
								best_local = err;
								best_ise = trial_ise;
								best_dv = dv;
								pass_changed = true;
								any_changed = true;
							}
						}
					}
				}

				if (best_dv != 0)
				{
					pWeights[w_idx] = best_ise;
					total_wsse_u64 = total_wsse_u64 - orig_local + best_local;
					for (uint16_t e = start; e < end; e++)
					{
						const uint32_t ti = pInf_texel[e];
						const int new_acc = pAcc[ti] + (int)pInf_w16[e] * best_dv;
						pAcc[ti] = new_acc;
						pTexErr[ti] = eval_texel_u64(plane, ti, (uint32_t)(new_acc + 8) >> 4);
					}
					const uint64_t nbr = pGrid_nbr_mask[g];
					cur_dirty |= nbr;
					dirty_mask[plane] |= nbr;
				}
			}
		}
		if (!pass_changed)
			break;
	}

	out_total_u64 = total_wsse_u64;
	return any_changed;
}

//----------------------------------------------------------------------------------------------------
// S2.2A: Stage-1 2-subset Hamming distance scan (Tier 1 bit-exact!)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE void avx2_p2_hamming_scan(
	uint32_t num_pats,
	uint32_t num_pixels,
	uint64_t des_w0,
	uint64_t des_w1,
	uint64_t des_w2,
	const uint64_t* pM0_w0,
	const uint64_t* pM0_w1,
	const uint64_t* pM0_w2,
	uint8_t* pOut_dists)
{
	const __m256i lut = _mm256_setr_epi8(
		0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4,
		0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4);
	const __m256i mask_0f = _mm256_set1_epi8(0x0F);
	const __m256i zero = _mm256_setzero_si256();
	const __m256i vdes0 = _mm256_set1_epi64x((long long)des_w0);
	const __m256i vn32 = _mm256_set1_epi32((int)num_pixels);
	// Shuffle 4 low bytes of 4 uint64 lanes (offsets 0, 8 in each 128-bit lane)
	const __m128i pack_q64_to_u8 = _mm_setr_epi8(0, 8, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);

	auto finish4 = [&](__m256i pop_bytes, uint8_t* dst)
	{
		__m256i s64 = _mm256_sad_epu8(pop_bytes, zero); // 4 uint64 popcounts in [0..num_pixels]
		__m256i comp = _mm256_sub_epi32(vn32, s64);
		__m256i mn = _mm256_min_epu32(s64, comp);
		__m128i lo = _mm_shuffle_epi8(_mm256_castsi256_si128(mn), pack_q64_to_u8);
		__m128i hi = _mm_shuffle_epi8(_mm256_extracti128_si256(mn, 1), pack_q64_to_u8);
		const uint32_t out4 = (uint32_t)_mm_extract_epi16(lo, 0) | ((uint32_t)_mm_extract_epi16(hi, 0) << 16);
		store_u32_unaligned(dst, out4);
	};

	if (num_pixels <= 64u)
	{
		for (uint32_t pi = 0; pi < num_pats; pi += 4u)
		{
			__m256i x0 = _mm256_xor_si256(_mm256_loadu_si256((const __m256i*)(pM0_w0 + pi)), vdes0);
			finish4(avx2_popcnt_bytes(x0, lut, mask_0f), pOut_dists + pi);
		}
	}
	else if (num_pixels <= 128u)
	{
		const __m256i vdes1 = _mm256_set1_epi64x((long long)des_w1);
		for (uint32_t pi = 0; pi < num_pats; pi += 4u)
		{
			__m256i x0 = _mm256_xor_si256(_mm256_loadu_si256((const __m256i*)(pM0_w0 + pi)), vdes0);
			__m256i x1 = _mm256_xor_si256(_mm256_loadu_si256((const __m256i*)(pM0_w1 + pi)), vdes1);
			__m256i pb = _mm256_add_epi8(avx2_popcnt_bytes(x0, lut, mask_0f), avx2_popcnt_bytes(x1, lut, mask_0f));
			finish4(pb, pOut_dists + pi);
		}
	}
	else
	{
		const __m256i vdes1 = _mm256_set1_epi64x((long long)des_w1);
		const __m256i vdes2 = _mm256_set1_epi64x((long long)des_w2);
		for (uint32_t pi = 0; pi < num_pats; pi += 4u)
		{
			__m256i x0 = _mm256_xor_si256(_mm256_loadu_si256((const __m256i*)(pM0_w0 + pi)), vdes0);
			__m256i x1 = _mm256_xor_si256(_mm256_loadu_si256((const __m256i*)(pM0_w1 + pi)), vdes1);
			__m256i x2 = _mm256_xor_si256(_mm256_loadu_si256((const __m256i*)(pM0_w2 + pi)), vdes2);
			__m256i pb = _mm256_add_epi8(
				_mm256_add_epi8(avx2_popcnt_bytes(x0, lut, mask_0f), avx2_popcnt_bytes(x1, lut, mask_0f)),
				avx2_popcnt_bytes(x2, lut, mask_0f));
			finish4(pb, pOut_dists + pi);
		}
	}
}

//----------------------------------------------------------------------------------------------------
// S2.2B: Exact O(N) bucket selection of top out_k pattern indices (Tier 1 bit-exact, OOB-safe!)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE void avx2_select_top_k_u8(
	const uint8_t* pDists,
	uint32_t num_pats,
	uint32_t max_dist,
	uint32_t out_k,
	uint16_t* pOut_top)
{
	if (out_k == 0u)
		return;
	const uint32_t md = (max_dist <= 255u) ? max_dist : 255u;

	uint16_t cnt[256];
	const __m256i vmd = _mm256_set1_epi8((char)md);

	// Phase 1: Histogram
	if ((md <= 15u) && (num_pats <= 8160u))
	{
		// Exact AVX2 SIMD bucket count (each uint8 lane increments at most 8160/32 = 255 times -> zero overflow!)
		__m256i acc[16];
		for (uint32_t b = 0; b <= md; b++)
			acc[b] = _mm256_setzero_si256();
		uint32_t pi = 0;
		for (; pi + 32u <= num_pats; pi += 32u)
		{
			__m256i v = _mm256_min_epu8(_mm256_loadu_si256((const __m256i*)(pDists + pi)), vmd);
			for (uint32_t b = 0; b <= md; b++)
				acc[b] = _mm256_sub_epi8(acc[b], _mm256_cmpeq_epi8(v, _mm256_set1_epi8((char)b)));
		}
		const __m256i zero = _mm256_setzero_si256();
		for (uint32_t b = 0; b <= md; b++)
		{
			__m256i s64 = _mm256_sad_epu8(acc[b], zero);
			__m128i lo = _mm256_castsi256_si128(s64);
			__m128i hi = _mm256_extracti128_si256(s64, 1);
			__m128i sm = _mm_add_epi64(lo, hi);
			cnt[b] = (uint16_t)((uint32_t)_mm_extract_epi16(sm, 0) + (uint32_t)_mm_extract_epi16(sm, 4));
		}
		for (; pi < num_pats; pi++)
		{
			const uint32_t d = pDists[pi];
			cnt[(d <= md) ? d : md]++;
		}
	}
	else
	{
		// 4-way interleaved histogram eliminates store-to-load forwarding stalls on medium/large md
		uint16_t c0[256], c1[256], c2[256], c3[256];
		const size_t nbytes = sizeof(uint16_t) * (md + 1u);
		memset(c0, 0, nbytes);
		memset(c1, 0, nbytes);
		memset(c2, 0, nbytes);
		memset(c3, 0, nbytes);
		uint32_t pi = 0;
		for (; pi + 4u <= num_pats; pi += 4u)
		{
			const uint32_t d0 = pDists[pi];
			const uint32_t d1 = pDists[pi + 1u];
			const uint32_t d2 = pDists[pi + 2u];
			const uint32_t d3 = pDists[pi + 3u];
			c0[(d0 <= md) ? d0 : md]++;
			c1[(d1 <= md) ? d1 : md]++;
			c2[(d2 <= md) ? d2 : md]++;
			c3[(d3 <= md) ? d3 : md]++;
		}
		for (; pi < num_pats; pi++)
		{
			const uint32_t d0 = pDists[pi];
			c0[(d0 <= md) ? d0 : md]++;
		}
		for (uint32_t b = 0; b <= md; b++)
			cnt[b] = (uint16_t)(c0[b] + c1[b] + c2[b] + c3[b]);
	}

	// Phase 2: Prefix sum to find exact cutoff_d
	uint16_t ofs[256];
	uint32_t acc_sum = 0;
	uint32_t cutoff_d = md;
	for (uint32_t b = 0; b <= md; b++)
	{
		ofs[b] = (uint16_t)acc_sum;
		acc_sum += (uint32_t)cnt[b];
		if (acc_sum >= out_k)
		{
			cutoff_d = b;
			break;
		}
	}

	// Phase 3: OOB-safe AVX2 early-exit scatter (strictly pi + 32 <= num_pats, then scalar tail)
	uint32_t below_rem = ofs[cutoff_d];
	uint32_t last_rem = out_k - below_rem;
	uint32_t active_cutoff = cutoff_d;
	__m256i vcut = _mm256_set1_epi8((char)active_cutoff);

	uint32_t pi = 0;
	for (; pi + 32u <= num_pats; pi += 32u)
	{
		__m256i bv = _mm256_min_epu8(_mm256_loadu_si256((const __m256i*)(pDists + pi)), vmd);
		__m256i le = _mm256_cmpeq_epi8(_mm256_min_epu8(bv, vcut), bv);
		uint32_t mask = (uint32_t)_mm256_movemask_epi8(le);
		if (mask == 0u)
			continue;
		while (mask != 0u)
		{
			const uint32_t bit = avx2_ctz32(mask);
			mask &= (mask - 1u);
			const uint32_t idx = pi + bit;
			const uint32_t d = pDists[idx];
			const uint32_t b = (d <= md) ? d : md;
			if (b <= active_cutoff)
			{
				const uint32_t pos = ofs[b];
				ofs[b] = (uint16_t)(pos + 1u);
				pOut_top[pos] = (uint16_t)idx;
				if (b < cutoff_d)
				{
					below_rem--;
					if ((below_rem | last_rem) == 0u)
						return;
				}
				else
				{
					last_rem--;
					if (last_rem == 0u)
					{
						if (below_rem == 0u)
							return;
						active_cutoff = cutoff_d - 1u;
						vcut = _mm256_set1_epi8((char)active_cutoff);
					}
				}
			}
		}
	}

	for (; pi < num_pats; pi++)
	{
		const uint32_t d = pDists[pi];
		const uint32_t b = (d <= md) ? d : md;
		if (b <= active_cutoff)
		{
			const uint32_t pos = ofs[b];
			ofs[b] = (uint16_t)(pos + 1u);
			pOut_top[pos] = (uint16_t)pi;
			if (b < cutoff_d)
			{
				below_rem--;
				if ((below_rem | last_rem) == 0u)
					return;
			}
			else
			{
				last_rem--;
				if (last_rem == 0u)
				{
					if (below_rem == 0u)
						return;
					active_cutoff = cutoff_d - 1u;
				}
			}
		}
	}
}

//----------------------------------------------------------------------------------------------------
// S2.3A: Contiguous anchor-shifted double moments for solve_1d_ls_endpoints (Tier 2, zero FMA!)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE void avx2_solve_1d_ls_moments(
	const float* pY,
	const float* pT,
	uint32_t count,
	double& out_M_t,
	double& out_M_y,
	double& out_M_tt,
	double& out_M_ty,
	double& out_t_min,
	double& out_t_max)
{
	const double t_ref = (double)pT[0];
	const double y_ref = (double)pY[0];
	__m256d vt_ref = _mm256_set1_pd(t_ref);
	__m256d vy_ref = _mm256_set1_pd(y_ref);
	__m256d vM_t  = _mm256_setzero_pd();
	__m256d vM_y  = _mm256_setzero_pd();
	__m256d vM_tt = _mm256_setzero_pd();
	__m256d vM_ty = _mm256_setzero_pd();
	__m256d vt_min = vt_ref;
	__m256d vt_max = vt_ref;

	uint32_t k = 0;
	for (; k + 4u <= count; k += 4u)
	{
		__m256d t = _mm256_cvtps_pd(_mm_loadu_ps(pT + k));
		__m256d y = _mm256_cvtps_pd(_mm_loadu_ps(pY + k));
		__m256d dt = _mm256_sub_pd(t, vt_ref);
		__m256d dy = _mm256_sub_pd(y, vy_ref);
		vM_t  = _mm256_add_pd(vM_t, dt);
		vM_y  = _mm256_add_pd(vM_y, dy);
		vM_tt = _mm256_add_pd(vM_tt, _mm256_mul_pd(dt, dt));
		vM_ty = _mm256_add_pd(vM_ty, _mm256_mul_pd(dt, dy));
		vt_min = _mm256_min_pd(vt_min, t);
		vt_max = _mm256_max_pd(vt_max, t);
	}

	double M_t = avx2_hsum_pd(vM_t);
	double M_y = avx2_hsum_pd(vM_y);
	double M_tt = avx2_hsum_pd(vM_tt);
	double M_ty = avx2_hsum_pd(vM_ty);

	__m128d mn2 = _mm_min_pd(_mm256_castpd256_pd128(vt_min), _mm256_extractf128_pd(vt_min, 1));
	__m128d mx2 = _mm_max_pd(_mm256_castpd256_pd128(vt_max), _mm256_extractf128_pd(vt_max, 1));
	double t_min = _mm_cvtsd_f64(_mm_min_sd(mn2, _mm_unpackhi_pd(mn2, mn2)));
	double t_max = _mm_cvtsd_f64(_mm_max_sd(mx2, _mm_unpackhi_pd(mx2, mx2)));

	for (; k < count; k++)
	{
		const double t = (double)pT[k];
		const double dt = t - t_ref;
		const double dy = (double)pY[k] - y_ref;
		M_t += dt;
		M_y += dy;
		M_tt += dt * dt;
		M_ty += dt * dy;
		if (t < t_min) t_min = t;
		if (t > t_max) t_max = t;
	}

	out_M_t = M_t;
	out_M_y = M_y;
	out_M_tt = M_tt;
	out_M_ty = M_ty;
	out_t_min = t_min;
	out_t_max = t_max;
}

//----------------------------------------------------------------------------------------------------
// S2.3B: RGB Base+Scale weighted LS solver (vectorized moments + 4-wide profile narrowing, zero FMA!)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE void avx2_solve_rgb_base_scale_ls(
	const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
	const float* pT0,
	const float* pT1,
	bool dual_plane,
	uint32_t ccs,
	uint32_t count,
	const uint8_t* pIndices,
	const float cw_f[4],
	float out_lo[4],
	float out_hi[4])
{
	double s_uu[3] = { 0, 0, 0 }, s_ut[3] = { 0, 0, 0 }, s_tt[3] = { 0, 0, 0 };
	double s_up[3] = { 0, 0, 0 }, s_tp[3] = { 0, 0, 0 };
	double s_pp = 0.0;
	const bool is_dp = dual_plane && (pT1 != nullptr) && (ccs < 3u);
	const double cw0 = (double)cw_f[0], cw1 = (double)cw_f[1], cw2 = (double)cw_f[2];

	if (!is_dp)
	{
		double suu = 0.0, sut = 0.0, stt = 0.0;
		double sup0 = 0.0, sup1 = 0.0, sup2 = 0.0;
		double stp0 = 0.0, stp1 = 0.0, stp2 = 0.0;
		if (!pIndices)
		{
			__m256d v1 = _mm256_set1_pd(1.0);
			__m256d vcw0 = _mm256_set1_pd(cw0), vcw1 = _mm256_set1_pd(cw1), vcw2 = _mm256_set1_pd(cw2);
			__m256d vsuu = _mm256_setzero_pd(), vsut = _mm256_setzero_pd(), vstt = _mm256_setzero_pd();
			__m256d vsup0 = _mm256_setzero_pd(), vsup1 = _mm256_setzero_pd(), vsup2 = _mm256_setzero_pd();
			__m256d vstp0 = _mm256_setzero_pd(), vstp1 = _mm256_setzero_pd(), vstp2 = _mm256_setzero_pd();
			__m256d vspp = _mm256_setzero_pd();
			uint32_t k = 0;
			for (; k + 4u <= count; k += 4u)
			{
				__m256d t = _mm256_cvtps_pd(_mm_loadu_ps(pT0 + k));
				__m256d u = _mm256_sub_pd(v1, t);
				__m256d p0 = _mm256_cvtps_pd(_mm_loadu_ps(ch_buf[0] + k));
				__m256d p1 = _mm256_cvtps_pd(_mm_loadu_ps(ch_buf[1] + k));
				__m256d p2 = _mm256_cvtps_pd(_mm_loadu_ps(ch_buf[2] + k));
				vsuu = _mm256_add_pd(vsuu, _mm256_mul_pd(u, u));
				vsut = _mm256_add_pd(vsut, _mm256_mul_pd(u, t));
				vstt = _mm256_add_pd(vstt, _mm256_mul_pd(t, t));
				vsup0 = _mm256_add_pd(vsup0, _mm256_mul_pd(u, p0));
				vsup1 = _mm256_add_pd(vsup1, _mm256_mul_pd(u, p1));
				vsup2 = _mm256_add_pd(vsup2, _mm256_mul_pd(u, p2));
				vstp0 = _mm256_add_pd(vstp0, _mm256_mul_pd(t, p0));
				vstp1 = _mm256_add_pd(vstp1, _mm256_mul_pd(t, p1));
				vstp2 = _mm256_add_pd(vstp2, _mm256_mul_pd(t, p2));
				__m256d pp = _mm256_add_pd(
					_mm256_add_pd(_mm256_mul_pd(_mm256_mul_pd(vcw0, p0), p0), _mm256_mul_pd(_mm256_mul_pd(vcw1, p1), p1)),
					_mm256_mul_pd(_mm256_mul_pd(vcw2, p2), p2));
				vspp = _mm256_add_pd(vspp, pp);
			}
			suu = avx2_hsum_pd(vsuu); sut = avx2_hsum_pd(vsut); stt = avx2_hsum_pd(vstt);
			sup0 = avx2_hsum_pd(vsup0); sup1 = avx2_hsum_pd(vsup1); sup2 = avx2_hsum_pd(vsup2);
			stp0 = avx2_hsum_pd(vstp0); stp1 = avx2_hsum_pd(vstp1); stp2 = avx2_hsum_pd(vstp2);
			s_pp = avx2_hsum_pd(vspp);
			for (; k < count; k++)
			{
				const double t = (double)pT0[k], u = 1.0 - t;
				const double p0 = (double)ch_buf[0][k], p1 = (double)ch_buf[1][k], p2 = (double)ch_buf[2][k];
				suu += u * u; sut += u * t; stt += t * t;
				sup0 += u * p0; sup1 += u * p1; sup2 += u * p2;
				stp0 += t * p0; stp1 += t * p1; stp2 += t * p2;
				s_pp += cw0 * p0 * p0 + cw1 * p1 * p1 + cw2 * p2 * p2;
			}
		}
		else
		{
			for (uint32_t k = 0; k < count; k++)
			{
				const uint32_t idx = (uint32_t)pIndices[k];
				const double t = (double)pT0[idx], u = 1.0 - t;
				const double p0 = (double)ch_buf[0][idx], p1 = (double)ch_buf[1][idx], p2 = (double)ch_buf[2][idx];
				suu += u * u; sut += u * t; stt += t * t;
				sup0 += u * p0; sup1 += u * p1; sup2 += u * p2;
				stp0 += t * p0; stp1 += t * p1; stp2 += t * p2;
				s_pp += cw0 * p0 * p0 + cw1 * p1 * p1 + cw2 * p2 * p2;
			}
		}
		s_uu[0] = s_uu[1] = s_uu[2] = suu;
		s_ut[0] = s_ut[1] = s_ut[2] = sut;
		s_tt[0] = s_tt[1] = s_tt[2] = stt;
		s_up[0] = sup0; s_up[1] = sup1; s_up[2] = sup2;
		s_tp[0] = stp0; s_tp[1] = stp1; s_tp[2] = stp2;
	}
	else
	{
		for (uint32_t k = 0; k < count; k++)
		{
			const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
			const double t0 = (double)pT0[idx];
			const double t1 = (double)pT1[idx];
			for (uint32_t c = 0; c < 3u; c++)
			{
				const double t = (c == ccs) ? t1 : t0;
				const double u = 1.0 - t;
				const double p = (double)ch_buf[c][idx];
				s_uu[c] += u * u; s_ut[c] += u * t; s_tt[c] += t * t;
				s_up[c] += u * p; s_tp[c] += t * p;
				s_pp += (double)cw_f[c] * p * p;
			}
		}
	}

	if (!(s_pp > 0.0))
	{
		out_lo[0] = out_lo[1] = out_lo[2] = 0.0f;
		out_hi[0] = out_hi[1] = out_hi[2] = 0.0f;
		out_lo[3] = 255.0f;
		out_hi[3] = 255.0f;
		return;
	}

	auto refit_base = [&](double cur_alpha, double out_B[3])
	{
		const double a2 = cur_alpha * cur_alpha;
		const double a2x = 2.0 * cur_alpha;
		if (!is_dp)
		{
			const double denom = a2 * s_uu[0] + a2x * s_ut[0] + s_tt[0];
			const double d255 = 255.0 * denom;
			const double inv_d = (denom > 0.0) ? (1.0 / denom) : 0.0;
			for (uint32_t c = 0; c < 3u; c++)
			{
				const double num = cur_alpha * s_up[c] + s_tp[c];
				out_B[c] = (num <= 0.0) ? 0.0 : ((num >= d255) ? 255.0 : (num * inv_d));
			}
		}
		else
		{
			for (uint32_t c = 0; c < 3u; c++)
			{
				const double denom = a2 * s_uu[c] + a2x * s_ut[c] + s_tt[c];
				const double num = cur_alpha * s_up[c] + s_tp[c];
				if (num <= 0.0) out_B[c] = 0.0;
				else if (num >= 255.0 * denom) out_B[c] = 255.0;
				else out_B[c] = num / denom;
			}
		}
	};

	auto refit_base_exact = [&](double cur_alpha, double out_B[3])
	{
		double denom[3] = { 0.0, 0.0, 0.0 };
		double num[3] = { 0.0, 0.0, 0.0 };
		for (uint32_t k = 0; k < count; k++)
		{
			const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
			const double t0 = (double)pT0[idx];
			const double t1 = is_dp ? (double)pT1[idx] : t0;
			for (uint32_t c = 0; c < 3u; c++)
			{
				const double t = (is_dp && (c == ccs)) ? t1 : t0;
				const double f = (1.0 - t) * cur_alpha + t;
				denom[c] += f * f;
				num[c] += f * (double)ch_buf[c][idx];
			}
		}
		for (uint32_t c = 0; c < 3u; c++)
		{
			if (num[c] <= 0.0) out_B[c] = 0.0;
			else if (num[c] >= 255.0 * denom[c]) out_B[c] = 255.0;
			else out_B[c] = num[c] / denom[c];
		}
	};

	// 16-point coarse scan in 4 AVX2 calls (bracket width <= 0.125!)
	static const uint32_t NGRID = 16u;
	static const double s_grid16[NGRID] = {
		0.0 / 16.0,  1.0 / 16.0,  2.0 / 16.0,  3.0 / 16.0,
		4.0 / 16.0,  5.0 / 16.0,  6.0 / 16.0,  7.0 / 16.0,
		8.0 / 16.0,  9.0 / 16.0, 10.0 / 16.0, 11.0 / 16.0,
		12.0 / 16.0, 13.0 / 16.0, 14.0 / 16.0, 255.0 / 256.0
	};
	double gf[NGRID];
	for (uint32_t i = 0; i < NGRID; i += 4u)
	{
		__m256d vf = avx2_eval_profile_x4(_mm256_loadu_pd(s_grid16 + i), is_dp, s_uu, s_ut, s_tt, s_up, s_tp, cw0, cw1, cw2);
		_mm256_storeu_pd(gf + i, vf);
	}

	uint32_t global_idx = 0;
	double gf_min = gf[0];
	for (uint32_t i = 1u; i < NGRID; i++)
	{
		if (gf[i] < gf_min) { gf_min = gf[i]; global_idx = i; }
	}
	double best_alpha = s_grid16[global_idx];
	double best_f = gf_min;

	const bool use_exact = ((s_pp + gf_min) < (-1e-9 * s_pp));
	if (!use_exact)
	{
		// Pick up to 2 best non-adjacent local-minimum brackets
		uint32_t min_idx[2] = { global_idx, global_idx };
		uint32_t num_mins = 1u;
		double second_f = 1e300;
		for (uint32_t i = 0; i < NGRID; i++)
		{
			if (i == global_idx) continue;
			const bool le_left = (i == 0u) || (gf[i] <= gf[i - 1u]);
			const bool le_right = (i + 1u == NGRID) || (gf[i] <= gf[i + 1u]);
			if (le_left && le_right && (gf[i] < second_f))
			{
				if ((i + 1u == global_idx) || (global_idx + 1u == i))
					continue;
				second_f = gf[i];
				min_idx[1] = i;
				num_mins = 2u;
			}
		}

		// 4 rounds of 5-section AVX2 bracket narrowing + 1 final parabolic+tight-probe AVX2 call
		for (uint32_t mi = 0; mi < num_mins; mi++)
		{
			const uint32_t ci = min_idx[mi];
			double a = s_grid16[(ci > 0u) ? (ci - 1u) : 0u];
			double b = s_grid16[(ci + 1u < NGRID) ? (ci + 1u) : (NGRID - 1u)];
			double fa = gf[(ci > 0u) ? (ci - 1u) : 0u];
			double fb = gf[(ci + 1u < NGRID) ? (ci + 1u) : (NGRID - 1u)];

			double xL = a, fL = fa, xM = s_grid16[ci], fM = gf[ci], xR = b, fR = fb;
			for (uint32_t round = 0; round < 4u; round++)
			{
				const double h = (b - a) * 0.2;
				double pa[4] = { a + h, a + 2.0 * h, a + 3.0 * h, a + 4.0 * h };
				double pf[4];
				_mm256_storeu_pd(pf, avx2_eval_profile_x4(_mm256_loadu_pd(pa), is_dp, s_uu, s_ut, s_tt, s_up, s_tp, cw0, cw1, cw2));

				const double xs[6] = { a, pa[0], pa[1], pa[2], pa[3], b };
				const double fs[6] = { fa, pf[0], pf[1], pf[2], pf[3], fb };
				uint32_t bi = 0;
				for (uint32_t j = 1u; j < 6u; j++)
					if (fs[j] < fs[bi]) bi = j;
				if (fs[bi] < best_f) { best_f = fs[bi]; best_alpha = xs[bi]; }

				const uint32_t li = (bi > 0u) ? (bi - 1u) : 0u;
				const uint32_t ri = (bi < 5u) ? (bi + 1u) : 5u;
				a = xs[li]; fa = fs[li];
				b = xs[ri]; fb = fs[ri];
				xL = xs[li]; fL = fs[li];
				xM = xs[bi]; fM = fs[bi];
				xR = xs[ri]; fR = fs[ri];
			}

			// Final parabolic vertex + tight bracket polish in 1 AVX2 call
			double xp = 0.5 * (xL + xR);
			if ((xM > xL) && (xM < xR))
			{
				const double d1 = xM - xL, d2 = xM - xR;
				const double num_p = d1 * d1 * (fM - fR) - d2 * d2 * (fM - fL);
				const double den_p = 2.0 * (d1 * (fM - fR) - d2 * (fM - fL));
				if (fabs(den_p) > 1e-30)
				{
					const double cand = xM - num_p / den_p;
					if ((cand > xL) && (cand < xR))
						xp = cand;
				}
			}
			const double span = xR - xL;
			double qa[4] = {
				xp,
				(xM - 0.1 * span > xL) ? (xM - 0.1 * span) : (0.5 * (xL + xM)),
				(xM + 0.1 * span < xR) ? (xM + 0.1 * span) : (0.5 * (xM + xR)),
				0.5 * (xM + xp)
			};
			double qf[4];
			_mm256_storeu_pd(qf, avx2_eval_profile_x4(_mm256_loadu_pd(qa), is_dp, s_uu, s_ut, s_tt, s_up, s_tp, cw0, cw1, cw2));
			for (uint32_t j = 0; j < 4u; j++)
				if (qf[j] < best_f) { best_f = qf[j]; best_alpha = qa[j]; }
		}
	}
	else
	{
		// Exact cancellation-free fallback (rare!)
		auto eval_exact = [&](double cur_alpha) -> double
		{
			double B[3];
			refit_base_exact(cur_alpha, B);
			double val = 0.0;
			for (uint32_t k = 0; k < count; k++)
			{
				const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
				const double t0 = (double)pT0[idx];
				const double t1 = is_dp ? (double)pT1[idx] : t0;
				double pe = 0.0;
				for (uint32_t c = 0; c < 3u; c++)
				{
					const double t = (is_dp && (c == ccs)) ? t1 : t0;
					const double f = (1.0 - t) * cur_alpha + t;
					const double d = f * B[c] - (double)ch_buf[c][idx];
					pe += (double)cw_f[c] * d * d;
				}
				val += pe;
			}
			if (val < best_f) { best_f = val; best_alpha = cur_alpha; }
			return val;
		};

		static const double s_grid9[9] = {
			0.0 / 8.0, 1.0 / 8.0, 2.0 / 8.0, 3.0 / 8.0,
			4.0 / 8.0, 5.0 / 8.0, 6.0 / 8.0, 7.0 / 8.0, 255.0 / 256.0
		};
		double gf9[9];
		best_f = 1e300;
		best_alpha = 255.0 / 256.0;
		uint32_t g9_idx = 0;
		for (uint32_t i = 0; i < 9u; i++)
		{
			gf9[i] = eval_exact(s_grid9[i]);
			if (gf9[i] < gf9[g9_idx]) g9_idx = i;
		}
		uint32_t min_idx[2] = { g9_idx, g9_idx };
		uint32_t num_mins = 1u;
		double second_f = 1e300;
		for (uint32_t i = 0; i < 9u; i++)
		{
			if (i == g9_idx) continue;
			const bool le_left = (i == 0u) || (gf9[i] <= gf9[i - 1u]);
			const bool le_right = (i + 1u == 9u) || (gf9[i] <= gf9[i + 1u]);
			if (le_left && le_right && (gf9[i] < second_f))
			{
				if ((i + 1u == g9_idx) || (g9_idx + 1u == i)) continue;
				second_f = gf9[i]; min_idx[1] = i; num_mins = 2u;
			}
		}
		// 1D minimization via Brent's method (golden-section search + successive parabolic
		// interpolation; R. P. Brent, "Algorithms for Minimization without Derivatives",
		// Prentice-Hall, 1973, Ch. 5, Section 5.8).
		static const double c = 0.38196601125010515; // (3 - sqrt(5)) / 2
		for (uint32_t mi = 0; mi < num_mins; mi++)
		{
			const uint32_t ci = min_idx[mi];
			double a = s_grid9[(ci > 0u) ? (ci - 1u) : 0u];
			double b = s_grid9[(ci + 1u < 9u) ? (ci + 1u) : 8u];
			double x = (ci > 0u && ci + 1u < 9u) ? s_grid9[ci] : (a + c * (b - a));
			double w = x, v = x;
			double fx = (ci > 0u && ci + 1u < 9u) ? gf9[ci] : eval_exact(x);
			double fw = fx, fv = fx, d = 0.0, e = 0.0;
			for (uint32_t iter = 0; iter < 20u; iter++)
			{
				const double m = 0.5 * (a + b);
				const double tol = 1e-8 * fabs(x) + 1e-9;
				const double t2 = 2.0 * tol;
				if (fabs(x - m) <= (t2 - 0.5 * (b - a))) break;
				double p = 0.0, q = 0.0, r = 0.0;
				if (fabs(e) > tol)
				{
					r = (x - w) * (fx - fv);
					q = (x - v) * (fx - fw);
					p = (x - v) * q - (x - w) * r;
					q = 2.0 * (q - r);
					if (q > 0.0) p = -p; else q = -q;
					r = e;
					e = d;
				}
				if ((fabs(p) < fabs(0.5 * q * r)) && (p > q * (a - x)) && (p < q * (b - x)))
				{
					d = p / q;
					const double u_try = x + d;
					if (((u_try - a) < t2) || ((b - u_try) < t2)) d = (x < m) ? tol : -tol;
				}
				else
				{
					e = ((x < m) ? b : a) - x;
					d = c * e;
				}
				const double u = (fabs(d) >= tol) ? (x + d) : (x + ((d > 0.0) ? tol : -tol));
				const double fu = eval_exact(u);
				if (fu <= fx) { if (u >= x) a = x; else b = x; v = w; fv = fw; w = x; fw = fx; x = u; fx = fu; }
				else { if (u < x) a = u; else b = u; if ((fu <= fw) || (w == x)) { v = w; fv = fw; w = u; fw = fu; } else if ((fu <= fv) || (v == x) || (v == w)) { v = u; fv = fu; } }
			}
		}
	}

	double best_B[3] = { 0, 0, 0 };
	if (use_exact)
		refit_base_exact(best_alpha, best_B);
	else
		refit_base(best_alpha, best_B);

	for (uint32_t c = 0; c < 3u; c++)
	{
		out_hi[c] = (float)best_B[c];
		const float lo_v = (float)(best_B[c] * best_alpha);
		out_lo[c] = !(lo_v > 0.0f) ? 0.0f : ((lo_v > 255.0f) ? 255.0f : lo_v);
	}
	out_lo[3] = 255.0f;
	out_hi[3] = 255.0f;
}

//----------------------------------------------------------------------------------------------------
// S2.3C: Grid-resolution floating-point WSSE evaluation (Tier 2, zero FMA!)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE float avx2_eval_grid_wsse(
	uint32_t num_grid,
	const float grid_ch_full[4][MAX_BLOCK_PIXELS_PAD],
	const float* pT0,
	const float* pT1,
	bool dual_plane,
	uint32_t ccs,
	bool flip_t0,
	const float e0[4],
	const float ed[4],
	const float cw_f[4])
{
	const __m256 vone = _mm256_set1_ps(1.0f);
	const __m256 ve0[4] = { _mm256_set1_ps(e0[0]), _mm256_set1_ps(e0[1]), _mm256_set1_ps(e0[2]), _mm256_set1_ps(e0[3]) };
	const __m256 ved[4] = { _mm256_set1_ps(ed[0]), _mm256_set1_ps(ed[1]), _mm256_set1_ps(ed[2]), _mm256_set1_ps(ed[3]) };
	const __m256 vcw[4] = { _mm256_set1_ps(cw_f[0]), _mm256_set1_ps(cw_f[1]), _mm256_set1_ps(cw_f[2]), _mm256_set1_ps(cw_f[3]) };
	__m256 acc = _mm256_setzero_ps();

	uint32_t i = 0;
	if (!dual_plane)
	{
		for (; i + 8u <= num_grid; i += 8u)
		{
			__m256 w0 = _mm256_loadu_ps(pT0 + i);
			if (flip_t0) w0 = _mm256_sub_ps(vone, w0);
			__m256 d0 = _mm256_sub_ps(_mm256_add_ps(ve0[0], _mm256_mul_ps(ved[0], w0)), _mm256_loadu_ps(grid_ch_full[0] + i));
			__m256 d1 = _mm256_sub_ps(_mm256_add_ps(ve0[1], _mm256_mul_ps(ved[1], w0)), _mm256_loadu_ps(grid_ch_full[1] + i));
			__m256 d2 = _mm256_sub_ps(_mm256_add_ps(ve0[2], _mm256_mul_ps(ved[2], w0)), _mm256_loadu_ps(grid_ch_full[2] + i));
			__m256 d3 = _mm256_sub_ps(_mm256_add_ps(ve0[3], _mm256_mul_ps(ved[3], w0)), _mm256_loadu_ps(grid_ch_full[3] + i));
			__m256 pe = _mm256_add_ps(
				_mm256_add_ps(_mm256_mul_ps(vcw[0], _mm256_mul_ps(d0, d0)), _mm256_mul_ps(vcw[1], _mm256_mul_ps(d1, d1))),
				_mm256_add_ps(_mm256_mul_ps(vcw[2], _mm256_mul_ps(d2, d2)), _mm256_mul_ps(vcw[3], _mm256_mul_ps(d3, d3))));
			acc = _mm256_add_ps(acc, pe);
		}
	}
	else
	{
		for (; i + 8u <= num_grid; i += 8u)
		{
			__m256 w0 = _mm256_loadu_ps(pT0 + i);
			if (flip_t0) w0 = _mm256_sub_ps(vone, w0);
			__m256 w1 = _mm256_loadu_ps(pT1 + i);
			__m256 w_c0 = (ccs == 0u) ? w1 : w0;
			__m256 w_c1 = (ccs == 1u) ? w1 : w0;
			__m256 w_c2 = (ccs == 2u) ? w1 : w0;
			__m256 w_c3 = (ccs == 3u) ? w1 : w0;
			__m256 d0 = _mm256_sub_ps(_mm256_add_ps(ve0[0], _mm256_mul_ps(ved[0], w_c0)), _mm256_loadu_ps(grid_ch_full[0] + i));
			__m256 d1 = _mm256_sub_ps(_mm256_add_ps(ve0[1], _mm256_mul_ps(ved[1], w_c1)), _mm256_loadu_ps(grid_ch_full[1] + i));
			__m256 d2 = _mm256_sub_ps(_mm256_add_ps(ve0[2], _mm256_mul_ps(ved[2], w_c2)), _mm256_loadu_ps(grid_ch_full[2] + i));
			__m256 d3 = _mm256_sub_ps(_mm256_add_ps(ve0[3], _mm256_mul_ps(ved[3], w_c3)), _mm256_loadu_ps(grid_ch_full[3] + i));
			__m256 pe = _mm256_add_ps(
				_mm256_add_ps(_mm256_mul_ps(vcw[0], _mm256_mul_ps(d0, d0)), _mm256_mul_ps(vcw[1], _mm256_mul_ps(d1, d1))),
				_mm256_add_ps(_mm256_mul_ps(vcw[2], _mm256_mul_ps(d2, d2)), _mm256_mul_ps(vcw[3], _mm256_mul_ps(d3, d3))));
			acc = _mm256_add_ps(acc, pe);
		}
	}

	float sse = hsum_ps_256(acc);
	for (; i < num_grid; i++)
	{
		const float w0 = flip_t0 ? (1.0f - pT0[i]) : pT0[i];
		const float w1 = dual_plane ? pT1[i] : w0;
		float pe = 0.0f;
		for (uint32_t c = 0; c < 4u; c++)
		{
			const float w = (dual_plane && (c == ccs)) ? w1 : w0;
			const float pred = e0[c] + ed[c] * w;
			const float d = pred - grid_ch_full[c][i];
			pe += cw_f[c] * d * d;
		}
		sse += pe;
	}
	return sse;
}

//====================================================================================================
// BATCH S3 AVX2 KERNELS (zero FP FMA!)
//====================================================================================================

//----------------------------------------------------------------------------------------------------
// S3.1: 4x4 symmetric principal eigenvector solver (Laguerre + adjugate fast path, AVX2 Jacobi fallback)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE void avx2_sym4x4_principal_eig(
	const double mat[4][4],
	double out_eig[4],
	double* pOut_eig2)
{
	out_eig[0] = out_eig[1] = out_eig[2] = out_eig[3] = 0.0;
	if (pOut_eig2)
		pOut_eig2[0] = pOut_eig2[1] = pOut_eig2[2] = pOut_eig2[3] = 0.0;

	// Fast analytical Laguerre + symmetric 4x4 adjugate nullspace path when only principal eigvec is needed
	if (!pOut_eig2)
	{
		const double tr = mat[0][0] + mat[1][1] + mat[2][2] + mat[3][3];
		const double q = 0.25 * tr;
		const double a00 = mat[0][0] - q, a11 = mat[1][1] - q, a22 = mat[2][2] - q, a33 = mat[3][3] - q;
		const double a01 = mat[0][1], a02 = mat[0][2], a03 = mat[0][3];
		const double a12 = mat[1][2], a13 = mat[1][3], a23 = mat[2][3];
		const double frob2 = a00 * a00 + a11 * a11 + a22 * a22 + a33 * a33 +
			2.0 * (a01 * a01 + a02 * a02 + a03 * a03 + a12 * a12 + a13 * a13 + a23 * a23);

		if (frob2 > 1e-18 * tr * tr)
		{
			const double s01 = a00 * a11 - a01 * a01;
			const double s02 = a00 * a12 - a01 * a02;
			const double s03 = a00 * a13 - a01 * a03;
			const double s12 = a01 * a12 - a02 * a11;
			const double s13 = a01 * a13 - a03 * a11;
			const double s23 = a02 * a13 - a03 * a12;
			const double t23 = a22 * a33 - a23 * a23;
			const double t13 = a12 * a33 - a13 * a23;
			const double t12 = a12 * a23 - a13 * a22;
			const double t03 = a02 * a33 - a03 * a23;
			const double t02 = a02 * a23 - a03 * a22;

			const double c0 = s01 * t23 - s02 * t13 + s03 * t12 + s12 * t03 - s13 * t02 + s23 * s23;
			const double c1 = (a11 * t23 - a12 * t13 + a13 * t12) +
				(a00 * t23 - a02 * t03 + a03 * t02) +
				(a33 * s01 - a13 * s03 + a03 * s13) +
				(a22 * s01 - a12 * s02 + a02 * s12);
			const double c2 = -0.5 * frob2;

			double y = sqrt(0.75 * frob2);
			for (uint32_t it = 0; it < 8u; it++)
			{
				const double y2 = y * y;
				const double p = (y2 + c2) * y2 - c1 * y + c0;
				if (p <= 0.0)
					break;
				const double dp = (4.0 * y2 + 2.0 * c2) * y - c1;
				const double ddp = 12.0 * y2 + 2.0 * c2;
				const double disc = 3.0 * (3.0 * dp * dp - 4.0 * p * ddp);
				const double denom = dp + ((disc > 0.0) ? sqrt(disc) : 0.0);
				if (denom <= 0.0)
					break;
				const double dx = (4.0 * p) / denom;
				y -= dx;
				if (dx <= 1e-12 * y)
					break;
			}

			const double lam = q + y;
			const double m00 = mat[0][0] - lam, m11 = mat[1][1] - lam, m22 = mat[2][2] - lam, m33 = mat[3][3] - lam;
			const double p01 = m00 * m11 - a01 * a01;
			const double p02 = m00 * a12 - a01 * a02;
			const double p03 = m00 * a13 - a01 * a03;
			const double p12 = a01 * a12 - a02 * m11;
			const double p13 = a01 * a13 - a03 * m11;
			const double q01 = a02 * a13 - a03 * a12;
			const double q02 = a02 * a23 - m22 * a03;
			const double q03 = a02 * m33 - a23 * a03;
			const double q12 = a12 * a23 - m22 * a13;
			const double q13 = a12 * m33 - a23 * a13;
			const double q23 = m22 * m33 - a23 * a23;

			// 10 unique cofactors of symmetric adj(mat - lam * I)
			const double C00 = m11 * q23 - a12 * q13 + a13 * q12;
			const double C01 = -a01 * q23 + a12 * q03 - a13 * q02;
			const double C02 = a01 * q13 - m11 * q03 + a13 * q01;
			const double C03 = -a01 * q12 + m11 * q02 - a12 * q01;
			const double C11 = m00 * q23 - a02 * q03 + a03 * q02;
			const double C12 = -m00 * q13 + a01 * q03 - a03 * q01;
			const double C13 = m00 * q12 - a01 * q02 + a02 * q01;
			const double C22 = a03 * p13 - a13 * p03 + m33 * p01;
			const double C23 = -a03 * p12 + a13 * p02 - a23 * p01;
			const double C33 = a02 * p12 - a12 * p02 + m22 * p01;

			const __m256d r0 = _mm256_setr_pd(C00, C01, C02, C03);
			const __m256d r1 = _mm256_setr_pd(C01, C11, C12, C13);
			const __m256d r2 = _mm256_setr_pd(C02, C12, C22, C23);
			const __m256d r3 = _mm256_setr_pd(C03, C13, C23, C33);

			const double n0 = hsum_pd_256(_mm256_mul_pd(r0, r0));
			const double n1 = hsum_pd_256(_mm256_mul_pd(r1, r1));
			const double n2 = hsum_pd_256(_mm256_mul_pd(r2, r2));
			const double n3 = hsum_pd_256(_mm256_mul_pd(r3, r3));

			__m256d best_r = r0;
			double best_n = n0;
			if (n1 > best_n) { best_r = r1; best_n = n1; }
			if (n2 > best_n) { best_r = r2; best_n = n2; }
			if (n3 > best_n) { best_r = r3; best_n = n3; }

			const double tr_abs = fabs(mat[0][0]) + fabs(mat[1][1]) + fabs(mat[2][2]) + fabs(mat[3][3]) + 1e-12;
			const double tr2 = tr_abs * tr_abs;
			const double tr6 = tr2 * tr2 * tr2;
			if (best_n > 1e-10 * tr6)
			{
				const __m256d vinv = _mm256_set1_pd(1.0 / sqrt(best_n));
				_mm256_storeu_pd(out_eig, _mm256_mul_pd(best_r, vinv));
				return;
			}
		}
	}

	// Tier-1 exact unrolled 4x4 Jacobi fallback (column-major V in 4 __m256d registers)
	double A[4][4];
	for (uint32_t r = 0; r < 4u; r++)
		for (uint32_t c = 0; c < 4u; c++)
			A[r][c] = mat[r][c];

	__m256d Vcol[4] = {
		_mm256_setr_pd(1.0, 0.0, 0.0, 0.0),
		_mm256_setr_pd(0.0, 1.0, 0.0, 0.0),
		_mm256_setr_pd(0.0, 0.0, 1.0, 0.0),
		_mm256_setr_pd(0.0, 0.0, 0.0, 1.0)
	};

	static const uint32_t s_pairs[6][4] = {
		{ 0u, 1u, 2u, 3u },
		{ 0u, 2u, 1u, 3u },
		{ 0u, 3u, 1u, 2u },
		{ 1u, 2u, 0u, 3u },
		{ 1u, 3u, 0u, 2u },
		{ 2u, 3u, 0u, 1u }
	};

	for (uint32_t sweep = 0; sweep < 6u; sweep++)
	{
		double max_off = 0.0;
		for (uint32_t pi = 0; pi < 6u; pi++)
		{
			const uint32_t p = s_pairs[pi][0], q = s_pairs[pi][1];
			const uint32_t k0 = s_pairs[pi][2], k1 = s_pairs[pi][3];
			const double apq = A[p][q];
			const double abs_apq = fabs(apq);
			if (abs_apq > max_off)
				max_off = abs_apq;
			if (abs_apq <= 1e-9)
				continue;

			const double tau = (A[q][q] - A[p][p]) / (2.0 * apq);
			const double t = (tau >= 0.0)
				? (1.0 / (tau + sqrt(1.0 + tau * tau)))
				: (-1.0 / (-tau + sqrt(1.0 + tau * tau)));
			const double c = 1.0 / sqrt(1.0 + t * t);
			const double s = t * c;

			A[p][p] -= t * apq;
			A[q][q] += t * apq;
			A[p][q] = A[q][p] = 0.0;

			const double a0p = A[k0][p], a0q = A[k0][q];
			A[k0][p] = A[p][k0] = c * a0p - s * a0q;
			A[k0][q] = A[q][k0] = s * a0p + c * a0q;

			const double a1p = A[k1][p], a1q = A[k1][q];
			A[k1][p] = A[p][k1] = c * a1p - s * a1q;
			A[k1][q] = A[q][k1] = s * a1p + c * a1q;

			const __m256d vc = _mm256_set1_pd(c);
			const __m256d vs = _mm256_set1_pd(s);
			const __m256d vp = Vcol[p], vq = Vcol[q];
			Vcol[p] = _mm256_sub_pd(_mm256_mul_pd(vc, vp), _mm256_mul_pd(vs, vq));
			Vcol[q] = _mm256_add_pd(_mm256_mul_pd(vs, vp), _mm256_mul_pd(vc, vq));
		}
		if (max_off <= 1e-8)
			break;
	}

	uint32_t best_k = 0;
	for (uint32_t k = 1u; k < 4u; k++)
		if (A[k][k] > A[best_k][best_k])
			best_k = k;
	_mm256_storeu_pd(out_eig, Vcol[best_k]);

	if (pOut_eig2)
	{
		uint32_t second_k = (best_k == 0u) ? 1u : 0u;
		for (uint32_t k = 0; k < 4u; k++)
			if ((k != best_k) && (A[k][k] > A[second_k][second_k]))
				second_k = k;
		if (A[second_k][second_k] > 1e-6)
			_mm256_storeu_pd(pOut_eig2, Vcol[second_k]);
	}
}

//----------------------------------------------------------------------------------------------------
// S3.2: 4-way batched float32 closed-form 3x3 symmetric largest eigenvalue (VEX-128, zero FMA!)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE void avx2_sym3x3_max_eig_f_x4(
	const float c00[4], const float c01[4], const float c02[4],
	const float c11[4], const float c12[4], const float c22[4],
	float out_lam[4])
{
	const __m128 vc00 = _mm_loadu_ps(c00);
	const __m128 vc01 = _mm_loadu_ps(c01);
	const __m128 vc02 = _mm_loadu_ps(c02);
	const __m128 vc11 = _mm_loadu_ps(c11);
	const __m128 vc12 = _mm_loadu_ps(c12);
	const __m128 vc22 = _mm_loadu_ps(c22);

	const __m128 vzero = _mm_setzero_ps();
	const __m128 vone  = _mm_set1_ps(1.0f);
	const __m128 vneg1 = _mm_set1_ps(-1.0f);
	const __m128 vhalf = _mm_set1_ps(0.5f);
	const __m128 vtwo  = _mm_set1_ps(2.0f);

	const __m128 p1 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(vc01, vc01), _mm_mul_ps(vc02, vc02)), _mm_mul_ps(vc12, vc12));
	const __m128 diag_max = _mm_max_ps(vc00, _mm_max_ps(vc11, vc22));
	const __m128 q = _mm_mul_ps(_mm_add_ps(_mm_add_ps(vc00, vc11), vc22), _mm_set1_ps(1.0f / 3.0f));
	const __m128 b00 = _mm_sub_ps(vc00, q);
	const __m128 b11 = _mm_sub_ps(vc11, q);
	const __m128 b22 = _mm_sub_ps(vc22, q);
	const __m128 p2 = _mm_add_ps(
		_mm_add_ps(_mm_add_ps(_mm_mul_ps(b00, b00), _mm_mul_ps(b11, b11)), _mm_mul_ps(b22, b22)),
		_mm_mul_ps(vtwo, p1));
	const __m128 p = _mm_sqrt_ps(_mm_max_ps(_mm_mul_ps(p2, _mm_set1_ps(1.0f / 6.0f)), vzero));
	const __m128 p_pos = _mm_cmpgt_ps(p, vzero);
	const __m128 safe_p = _mm_blendv_ps(vone, p, p_pos);
	const __m128 inv_p = _mm_blendv_ps(vzero, _mm_div_ps(vone, safe_p), p_pos);

	const __m128 m00 = _mm_mul_ps(b00, inv_p), m11 = _mm_mul_ps(b11, inv_p), m22 = _mm_mul_ps(b22, inv_p);
	const __m128 m01 = _mm_mul_ps(vc01, inv_p), m02 = _mm_mul_ps(vc02, inv_p), m12 = _mm_mul_ps(vc12, inv_p);
	const __m128 detB = _mm_add_ps(
		_mm_sub_ps(
			_mm_mul_ps(m00, _mm_sub_ps(_mm_mul_ps(m11, m22), _mm_mul_ps(m12, m12))),
			_mm_mul_ps(m01, _mm_sub_ps(_mm_mul_ps(m01, m22), _mm_mul_ps(m12, m02)))),
		_mm_mul_ps(m02, _mm_sub_ps(_mm_mul_ps(m01, m12), _mm_mul_ps(m11, m02))));

	// NaN-safe clamp: value first, const second -> NaN becomes -1.0f
	const __m128 r = _mm_min_ps(_mm_max_ps(_mm_mul_ps(detB, vhalf), vneg1), vone);
	const __m128 one_p_r = _mm_add_ps(vone, r);
	const __m128 u = _mm_sqrt_ps(_mm_max_ps(_mm_mul_ps(vhalf, one_p_r), vzero));

	__m128 p4 = _mm_sub_ps(_mm_mul_ps(_mm_set1_ps(0.005475628f), u), _mm_set1_ps(0.022259157f));
	p4 = _mm_add_ps(_mm_mul_ps(p4, u), _mm_set1_ps(0.05014254f));
	p4 = _mm_sub_ps(_mm_mul_ps(p4, u), _mm_set1_ps(0.11068631f));
	p4 = _mm_add_ps(_mm_mul_ps(p4, u), _mm_set1_ps(0.5773371f));
	__m128 x = _mm_add_ps(vhalf, _mm_mul_ps(u, p4));

	const __m128 df = _mm_sub_ps(_mm_mul_ps(_mm_set1_ps(12.0f), _mm_mul_ps(x, x)), _mm_set1_ps(3.0f));
	const __m128 df_ok = _mm_cmpgt_ps(df, _mm_set1_ps(1e-6f));
	const __m128 t = _mm_sub_ps(x, vhalf);
	const __m128 num = _mm_sub_ps(
		_mm_mul_ps(_mm_mul_ps(t, t), _mm_add_ps(_mm_set1_ps(6.0f), _mm_mul_ps(_mm_set1_ps(4.0f), t))),
		one_p_r);
	const __m128 safe_df = _mm_blendv_ps(vone, df, df_ok);
	const __m128 dx = _mm_blendv_ps(vzero, _mm_div_ps(num, safe_df), df_ok);
	x = _mm_sub_ps(x, dx);

	__m128 res = _mm_add_ps(q, _mm_mul_ps(_mm_mul_ps(vtwo, p), x));
	res = _mm_blendv_ps(q, res, p_pos);
	res = _mm_blendv_ps(diag_max, res, _mm_cmpgt_ps(p1, vzero));
	_mm_storeu_ps(out_lam, res);
}

//----------------------------------------------------------------------------------------------------
// S3.3A: Fused block pixel AoS->SoA + exact integer moments + stats (Tier-1 bit-exact!)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE void avx2_analyze_block_pixels(
	uint32_t num_pixels,
	const uint8_t* pSrc_rgba,
	float out_ch[4][MAX_BLOCK_PIXELS_PAD],
	uint8_t out_src_u8[4][MAX_BLOCK_PIXELS_PAD],
	uint32_t out_m1[4],
	uint32_t out_m2[4][4],
	uint8_t out_mn[4],
	uint8_t out_mx[4],
	bool& out_luma_only,
	bool& out_has_alpha)
{
	const __m256i shuf_deint = _mm256_setr_epi8(
		0, 4, 8, 12,  1, 5, 9, 13,  2, 6, 10, 14,  3, 7, 11, 15,
		0, 4, 8, 12,  1, 5, 9, 13,  2, 6, 10, 14,  3, 7, 11, 15);
	const __m256i vone16 = _mm256_set1_epi16(1);
	const __m128i vall_ff = _mm_set1_epi8(-1);
	const __m256 v255_f = _mm256_set1_ps(255.0f);

	__m128i vmn_r = vall_ff, vmn_g = vall_ff, vmn_b = vall_ff, vmn_a = vall_ff;
	__m128i vmx_r = _mm_setzero_si128(), vmx_g = vmx_r, vmx_b = vmx_r, vmx_a = vmx_r;
	__m128i vluma_diff = _mm_setzero_si128();

	__m256i vs0 = _mm256_setzero_si256(), vs1 = vs0, vs2 = vs0, vs3 = vs0;
	__m256i vm00 = vs0, vm01 = vs0, vm02 = vs0, vm03 = vs0;
	__m256i vm11 = vs0, vm12 = vs0, vm13 = vs0;
	__m256i vm22 = vs0, vm23 = vs0, vm33 = vs0;

	bool any_alpha_chunk = false;
	uint32_t opaque_prefix_px = 0u;
	uint32_t opaque_prefix_s0 = 0u, opaque_prefix_s1 = 0u, opaque_prefix_s2 = 0u;

	uint32_t i = 0;
	for (; i + 16u <= num_pixels; i += 16u)
	{
		const __m256i p0 = _mm256_loadu_si256((const __m256i*)(pSrc_rgba + i * 4u));
		const __m256i p1 = _mm256_loadu_si256((const __m256i*)(pSrc_rgba + i * 4u + 32u));
		// Within each 128-bit lane: [R0..3 | G0..3 | B0..3 | A0..3]
		const __m256i d0 = _mm256_shuffle_epi8(p0, shuf_deint);
		const __m256i d1 = _mm256_shuffle_epi8(p1, shuf_deint);
		// Lane 0: [R0..3, R8..11 | G0..3, G8..11], Lane 1: [R4..7, R12..15 | G4..7, G12..15]
		const __m256i rg_lo = _mm256_unpacklo_epi32(d0, d1);
		const __m256i ba_lo = _mm256_unpackhi_epi32(d0, d1);
		// Transpose 128-bit lanes so R0..15, G0..15, B0..15, A0..15 are contiguous in order!
		// rg_lo: lo128 = [R0..3 | R8..11 | G0..3 | G8..11], hi128 = [R4..7 | R12..15 | G4..7 | G12..15]
		const __m128i rg0 = _mm256_castsi256_si128(rg_lo);
		const __m128i rg1 = _mm256_extracti128_si256(rg_lo, 1);
		const __m128i ba0 = _mm256_castsi256_si128(ba_lo);
		const __m128i ba1 = _mm256_extracti128_si256(ba_lo, 1);

		const __m128i r128 = _mm_unpacklo_epi32(rg0, rg1); // [R0..3 | R4..7 | R8..11 | R12..15]
		const __m128i g128 = _mm_unpackhi_epi32(rg0, rg1); // [G0..3 | G4..7 | G8..11 | G12..15]
		const __m128i b128 = _mm_unpacklo_epi32(ba0, ba1); // [B0..3 | B4..7 | B8..11 | B12..15]
		const __m128i a128 = _mm_unpackhi_epi32(ba0, ba1); // [A0..3 | A4..7 | A8..11 | A12..15]

		_mm_storeu_si128((__m128i*)(out_src_u8[0] + i), r128);
		_mm_storeu_si128((__m128i*)(out_src_u8[1] + i), g128);
		_mm_storeu_si128((__m128i*)(out_src_u8[2] + i), b128);
		_mm_storeu_si128((__m128i*)(out_src_u8[3] + i), a128);

		vmn_r = _mm_min_epu8(vmn_r, r128); vmx_r = _mm_max_epu8(vmx_r, r128);
		vmn_g = _mm_min_epu8(vmn_g, g128); vmx_g = _mm_max_epu8(vmx_g, g128);
		vmn_b = _mm_min_epu8(vmn_b, b128); vmx_b = _mm_max_epu8(vmx_b, b128);
		vluma_diff = _mm_or_si128(vluma_diff, _mm_or_si128(_mm_xor_si128(r128, g128), _mm_xor_si128(r128, b128)));

		const __m256i r16 = _mm256_cvtepu8_epi16(r128);
		const __m256i g16 = _mm256_cvtepu8_epi16(g128);
		const __m256i b16 = _mm256_cvtepu8_epi16(b128);

		_mm256_storeu_ps(out_ch[0] + i,      _mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(_mm256_castsi256_si128(r16))));
		_mm256_storeu_ps(out_ch[0] + i + 8u, _mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(_mm256_extracti128_si256(r16, 1))));
		_mm256_storeu_ps(out_ch[1] + i,      _mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(_mm256_castsi256_si128(g16))));
		_mm256_storeu_ps(out_ch[1] + i + 8u, _mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(_mm256_extracti128_si256(g16, 1))));
		_mm256_storeu_ps(out_ch[2] + i,      _mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(_mm256_castsi256_si128(b16))));
		_mm256_storeu_ps(out_ch[2] + i + 8u, _mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(_mm256_extracti128_si256(b16, 1))));

		const bool chunk_opaque = (_mm_movemask_epi8(_mm_cmpeq_epi8(a128, vall_ff)) == 0xFFFF);
		if (!any_alpha_chunk && !chunk_opaque)
		{
			// First non-opaque chunk: fold exact alpha moments of the opaque prefix [0..i) before accumulating this chunk!
			opaque_prefix_px = i;
			if (i > 0u)
			{
				opaque_prefix_s0 = (uint32_t)hsum_epi32_u64(vs0);
				opaque_prefix_s1 = (uint32_t)hsum_epi32_u64(vs1);
				opaque_prefix_s2 = (uint32_t)hsum_epi32_u64(vs2);
			}
			any_alpha_chunk = true;
		}

		vs0 = _mm256_add_epi32(vs0, _mm256_madd_epi16(r16, vone16));
		vs1 = _mm256_add_epi32(vs1, _mm256_madd_epi16(g16, vone16));
		vs2 = _mm256_add_epi32(vs2, _mm256_madd_epi16(b16, vone16));

		vm00 = _mm256_add_epi32(vm00, _mm256_madd_epi16(r16, r16));
		vm01 = _mm256_add_epi32(vm01, _mm256_madd_epi16(r16, g16));
		vm02 = _mm256_add_epi32(vm02, _mm256_madd_epi16(r16, b16));
		vm11 = _mm256_add_epi32(vm11, _mm256_madd_epi16(g16, g16));
		vm12 = _mm256_add_epi32(vm12, _mm256_madd_epi16(g16, b16));
		vm22 = _mm256_add_epi32(vm22, _mm256_madd_epi16(b16, b16));

		if (any_alpha_chunk)
		{
			vmn_a = _mm_min_epu8(vmn_a, a128); vmx_a = _mm_max_epu8(vmx_a, a128);
			const __m256i a16 = _mm256_cvtepu8_epi16(a128);
			_mm256_storeu_ps(out_ch[3] + i,      _mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(_mm256_castsi256_si128(a16))));
			_mm256_storeu_ps(out_ch[3] + i + 8u, _mm256_cvtepi32_ps(_mm256_cvtepu16_epi32(_mm256_extracti128_si256(a16, 1))));
			vs3 = _mm256_add_epi32(vs3, _mm256_madd_epi16(a16, vone16));
			vm03 = _mm256_add_epi32(vm03, _mm256_madd_epi16(r16, a16));
			vm13 = _mm256_add_epi32(vm13, _mm256_madd_epi16(g16, a16));
			vm23 = _mm256_add_epi32(vm23, _mm256_madd_epi16(b16, a16));
			vm33 = _mm256_add_epi32(vm33, _mm256_madd_epi16(a16, a16));
		}
		else
		{
			_mm256_storeu_ps(out_ch[3] + i,      v255_f);
			_mm256_storeu_ps(out_ch[3] + i + 8u, v255_f);
		}
	}

	uint32_t s0 = (uint32_t)hsum_epi32_u64(vs0);
	uint32_t s1 = (uint32_t)hsum_epi32_u64(vs1);
	uint32_t s2 = (uint32_t)hsum_epi32_u64(vs2);
	uint32_t m00 = (uint32_t)hsum_epi32_u64(vm00);
	uint32_t m01 = (uint32_t)hsum_epi32_u64(vm01);
	uint32_t m02 = (uint32_t)hsum_epi32_u64(vm02);
	uint32_t m11 = (uint32_t)hsum_epi32_u64(vm11);
	uint32_t m12 = (uint32_t)hsum_epi32_u64(vm12);
	uint32_t m22 = (uint32_t)hsum_epi32_u64(vm22);
	uint32_t s3, m03, m13, m23, m33;
	if (any_alpha_chunk)
	{
		s3  = (uint32_t)hsum_epi32_u64(vs3)  + opaque_prefix_px * 255u;
		m03 = (uint32_t)hsum_epi32_u64(vm03) + opaque_prefix_s0 * 255u;
		m13 = (uint32_t)hsum_epi32_u64(vm13) + opaque_prefix_s1 * 255u;
		m23 = (uint32_t)hsum_epi32_u64(vm23) + opaque_prefix_s2 * 255u;
		m33 = (uint32_t)hsum_epi32_u64(vm33) + opaque_prefix_px * (255u * 255u);
	}
	else
	{
		s3  = i * 255u;
		m03 = s0 * 255u;
		m13 = s1 * 255u;
		m23 = s2 * 255u;
		m33 = i * (255u * 255u);
	}

	auto hmin_u8_128 = [](__m128i v) -> uint8_t
	{
		v = _mm_min_epu8(v, _mm_srli_si128(v, 8));
		v = _mm_min_epu8(v, _mm_srli_si128(v, 4));
		v = _mm_min_epu8(v, _mm_srli_si128(v, 2));
		v = _mm_min_epu8(v, _mm_srli_si128(v, 1));
		return (uint8_t)_mm_cvtsi128_si32(v);
	};
	auto hmax_u8_128 = [](__m128i v) -> uint8_t
	{
		v = _mm_max_epu8(v, _mm_srli_si128(v, 8));
		v = _mm_max_epu8(v, _mm_srli_si128(v, 4));
		v = _mm_max_epu8(v, _mm_srli_si128(v, 2));
		v = _mm_max_epu8(v, _mm_srli_si128(v, 1));
		return (uint8_t)_mm_cvtsi128_si32(v);
	};

	uint32_t mn0 = hmin_u8_128(vmn_r), mn1 = hmin_u8_128(vmn_g), mn2 = hmin_u8_128(vmn_b);
	uint32_t mx0 = hmax_u8_128(vmx_r), mx1 = hmax_u8_128(vmx_g), mx2 = hmax_u8_128(vmx_b);
	uint32_t mn3 = any_alpha_chunk ? hmin_u8_128(vmn_a) : 255u;
	uint32_t mx3 = any_alpha_chunk ? ((opaque_prefix_px > 0u) ? 255u : hmax_u8_128(vmx_a)) : ((i > 0u) ? 255u : 0u);
	bool luma_only = (_mm_movemask_epi8(_mm_cmpeq_epi8(vluma_diff, _mm_setzero_si128())) == 0xFFFF);

	for (; i < num_pixels; i++)
	{
		const uint32_t r = pSrc_rgba[i * 4u + 0u];
		const uint32_t g = pSrc_rgba[i * 4u + 1u];
		const uint32_t b = pSrc_rgba[i * 4u + 2u];
		const uint32_t a = pSrc_rgba[i * 4u + 3u];
		if ((r != g) || (r != b))
			luma_only = false;
		if (r < mn0) mn0 = r; if (r > mx0) mx0 = r;
		if (g < mn1) mn1 = g; if (g > mx1) mx1 = g;
		if (b < mn2) mn2 = b; if (b > mx2) mx2 = b;
		if (a < mn3) mn3 = a; if (a > mx3) mx3 = a;
		out_ch[0][i] = (float)r; out_ch[1][i] = (float)g; out_ch[2][i] = (float)b; out_ch[3][i] = (float)a;
		out_src_u8[0][i] = (uint8_t)r; out_src_u8[1][i] = (uint8_t)g; out_src_u8[2][i] = (uint8_t)b; out_src_u8[3][i] = (uint8_t)a;
		s0 += r; s1 += g; s2 += b; s3 += a;
		m00 += r * r; m01 += r * g; m02 += r * b; m03 += r * a;
		m11 += g * g; m12 += g * b; m13 += g * a;
		m22 += b * b; m23 += b * a; m33 += a * a;
	}

	if (num_pixels < MAX_BLOCK_PIXELS_PAD)
	{
		for (uint32_t c = 0; c < 4u; c++)
		{
			memset(out_ch[c] + num_pixels, 0, sizeof(float) * (MAX_BLOCK_PIXELS_PAD - num_pixels));
			memset(out_src_u8[c] + num_pixels, 0, MAX_BLOCK_PIXELS_PAD - num_pixels);
		}
	}

	out_m1[0] = s0; out_m1[1] = s1; out_m1[2] = s2; out_m1[3] = s3;
	out_m2[0][0] = m00; out_m2[0][1] = out_m2[1][0] = m01; out_m2[0][2] = out_m2[2][0] = m02; out_m2[0][3] = out_m2[3][0] = m03;
	out_m2[1][1] = m11; out_m2[1][2] = out_m2[2][1] = m12; out_m2[1][3] = out_m2[3][1] = m13;
	out_m2[2][2] = m22; out_m2[2][3] = out_m2[3][2] = m23;
	out_m2[3][3] = m33;
	out_mn[0] = (uint8_t)mn0; out_mn[1] = (uint8_t)mn1; out_mn[2] = (uint8_t)mn2; out_mn[3] = (uint8_t)mn3;
	out_mx[0] = (uint8_t)mx0; out_mx[1] = (uint8_t)mx1; out_mx[2] = (uint8_t)mx2; out_mx[3] = (uint8_t)mx3;
	out_luma_only = luma_only;
	out_has_alpha = (num_pixels > 0u) && (mn3 < 255u);
}

//----------------------------------------------------------------------------------------------------
// S3.3B: Contiguous anchor-shifted double moments for shared_cov4::build (Tier 2, zero FMA!)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE void avx2_shared_cov4_moments(
	const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
	uint32_t count,
	const double anchor[4],
	double out_M1[4],
	double out_M2[4][4])
{
	const __m256d va0 = _mm256_set1_pd(anchor[0]);
	const __m256d va1 = _mm256_set1_pd(anchor[1]);
	const __m256d va2 = _mm256_set1_pd(anchor[2]);
	const __m256d va3 = _mm256_set1_pd(anchor[3]);

	__m256d vM1_0 = _mm256_setzero_pd(), vM1_1 = vM1_0, vM1_2 = vM1_0, vM1_3 = vM1_0;
	__m256d vM2_00 = vM1_0, vM2_01 = vM1_0, vM2_02 = vM1_0, vM2_03 = vM1_0;
	__m256d vM2_11 = vM1_0, vM2_12 = vM1_0, vM2_13 = vM1_0;
	__m256d vM2_22 = vM1_0, vM2_23 = vM1_0, vM2_33 = vM1_0;

	uint32_t k = 0;
	for (; k + 4u <= count; k += 4u)
	{
		const __m256d d0 = _mm256_sub_pd(_mm256_cvtps_pd(_mm_loadu_ps(ch_buf[0] + k)), va0);
		const __m256d d1 = _mm256_sub_pd(_mm256_cvtps_pd(_mm_loadu_ps(ch_buf[1] + k)), va1);
		const __m256d d2 = _mm256_sub_pd(_mm256_cvtps_pd(_mm_loadu_ps(ch_buf[2] + k)), va2);
		const __m256d d3 = _mm256_sub_pd(_mm256_cvtps_pd(_mm_loadu_ps(ch_buf[3] + k)), va3);

		vM1_0 = _mm256_add_pd(vM1_0, d0);
		vM1_1 = _mm256_add_pd(vM1_1, d1);
		vM1_2 = _mm256_add_pd(vM1_2, d2);
		vM1_3 = _mm256_add_pd(vM1_3, d3);

		vM2_00 = _mm256_add_pd(vM2_00, _mm256_mul_pd(d0, d0));
		vM2_01 = _mm256_add_pd(vM2_01, _mm256_mul_pd(d0, d1));
		vM2_02 = _mm256_add_pd(vM2_02, _mm256_mul_pd(d0, d2));
		vM2_03 = _mm256_add_pd(vM2_03, _mm256_mul_pd(d0, d3));
		vM2_11 = _mm256_add_pd(vM2_11, _mm256_mul_pd(d1, d1));
		vM2_12 = _mm256_add_pd(vM2_12, _mm256_mul_pd(d1, d2));
		vM2_13 = _mm256_add_pd(vM2_13, _mm256_mul_pd(d1, d3));
		vM2_22 = _mm256_add_pd(vM2_22, _mm256_mul_pd(d2, d2));
		vM2_23 = _mm256_add_pd(vM2_23, _mm256_mul_pd(d2, d3));
		vM2_33 = _mm256_add_pd(vM2_33, _mm256_mul_pd(d3, d3));
	}

	double M1_0 = hsum_pd_256(vM1_0), M1_1 = hsum_pd_256(vM1_1), M1_2 = hsum_pd_256(vM1_2), M1_3 = hsum_pd_256(vM1_3);
	double M2_00 = hsum_pd_256(vM2_00), M2_01 = hsum_pd_256(vM2_01), M2_02 = hsum_pd_256(vM2_02), M2_03 = hsum_pd_256(vM2_03);
	double M2_11 = hsum_pd_256(vM2_11), M2_12 = hsum_pd_256(vM2_12), M2_13 = hsum_pd_256(vM2_13);
	double M2_22 = hsum_pd_256(vM2_22), M2_23 = hsum_pd_256(vM2_23), M2_33 = hsum_pd_256(vM2_33);

	for (; k < count; k++)
	{
		const double d0 = (double)ch_buf[0][k] - anchor[0];
		const double d1 = (double)ch_buf[1][k] - anchor[1];
		const double d2 = (double)ch_buf[2][k] - anchor[2];
		const double d3 = (double)ch_buf[3][k] - anchor[3];
		M1_0 += d0; M1_1 += d1; M1_2 += d2; M1_3 += d3;
		M2_00 += d0 * d0; M2_01 += d0 * d1; M2_02 += d0 * d2; M2_03 += d0 * d3;
		M2_11 += d1 * d1; M2_12 += d1 * d2; M2_13 += d1 * d3;
		M2_22 += d2 * d2; M2_23 += d2 * d3; M2_33 += d3 * d3;
	}

	out_M1[0] = M1_0; out_M1[1] = M1_1; out_M1[2] = M1_2; out_M1[3] = M1_3;
	out_M2[0][0] = M2_00; out_M2[0][1] = out_M2[1][0] = M2_01; out_M2[0][2] = out_M2[2][0] = M2_02; out_M2[0][3] = out_M2[3][0] = M2_03;
	out_M2[1][1] = M2_11; out_M2[1][2] = out_M2[2][1] = M2_12; out_M2[1][3] = out_M2[3][1] = M2_13;
	out_M2[2][2] = M2_22; out_M2[2][3] = out_M2[3][2] = M2_23;
	out_M2[3][3] = M2_33;
}

//----------------------------------------------------------------------------------------------------
// S3.3C: Contiguous float dot-product projection min/max (Tier 2, zero FMA!)
//----------------------------------------------------------------------------------------------------

ASTCG_SIMD_NOINLINE void avx2_pca_project_minmax(
	const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
	uint32_t count,
	uint32_t num_act,
	const uint32_t act[4],
	const float we[4],
	float& out_p_min,
	float& out_p_max)
{
	__m256 vmin = _mm256_set1_ps(1e30f);
	__m256 vmax = _mm256_set1_ps(-1e30f);
	uint32_t k = 0;

	if (num_act == 2u)
	{
		const float* p0 = ch_buf[act[0]];
		const float* p1 = ch_buf[act[1]];
		const float w0 = we[act[0]], w1 = we[act[1]];
		const __m256 vw0 = _mm256_set1_ps(w0), vw1 = _mm256_set1_ps(w1);
		for (; k + 8u <= count; k += 8u)
		{
			const __m256 proj = _mm256_add_ps(_mm256_mul_ps(vw0, _mm256_loadu_ps(p0 + k)), _mm256_mul_ps(vw1, _mm256_loadu_ps(p1 + k)));
			vmin = _mm256_min_ps(proj, vmin);
			vmax = _mm256_max_ps(proj, vmax);
		}
		__m128 lo_mn = _mm_min_ps(_mm256_castps256_ps128(vmin), _mm256_extractf128_ps(vmin, 1));
		lo_mn = _mm_min_ps(lo_mn, _mm_movehl_ps(lo_mn, lo_mn));
		lo_mn = _mm_min_ss(lo_mn, _mm_shuffle_ps(lo_mn, lo_mn, 1));
		__m128 lo_mx = _mm_max_ps(_mm256_castps256_ps128(vmax), _mm256_extractf128_ps(vmax, 1));
		lo_mx = _mm_max_ps(lo_mx, _mm_movehl_ps(lo_mx, lo_mx));
		lo_mx = _mm_max_ss(lo_mx, _mm_shuffle_ps(lo_mx, lo_mx, 1));
		float p_min = _mm_cvtss_f32(lo_mn), p_max = _mm_cvtss_f32(lo_mx);
		for (; k < count; k++)
		{
			const float proj = w0 * p0[k] + w1 * p1[k];
			if (proj < p_min) p_min = proj;
			if (proj > p_max) p_max = proj;
		}
		out_p_min = p_min; out_p_max = p_max;
	}
	else if (num_act == 3u)
	{
		const float* p0 = ch_buf[act[0]];
		const float* p1 = ch_buf[act[1]];
		const float* p2 = ch_buf[act[2]];
		const float w0 = we[act[0]], w1 = we[act[1]], w2 = we[act[2]];
		const __m256 vw0 = _mm256_set1_ps(w0), vw1 = _mm256_set1_ps(w1), vw2 = _mm256_set1_ps(w2);
		for (; k + 8u <= count; k += 8u)
		{
			const __m256 proj = _mm256_add_ps(
				_mm256_add_ps(_mm256_mul_ps(vw0, _mm256_loadu_ps(p0 + k)), _mm256_mul_ps(vw1, _mm256_loadu_ps(p1 + k))),
				_mm256_mul_ps(vw2, _mm256_loadu_ps(p2 + k)));
			vmin = _mm256_min_ps(proj, vmin);
			vmax = _mm256_max_ps(proj, vmax);
		}
		__m128 lo_mn = _mm_min_ps(_mm256_castps256_ps128(vmin), _mm256_extractf128_ps(vmin, 1));
		lo_mn = _mm_min_ps(lo_mn, _mm_movehl_ps(lo_mn, lo_mn));
		lo_mn = _mm_min_ss(lo_mn, _mm_shuffle_ps(lo_mn, lo_mn, 1));
		__m128 lo_mx = _mm_max_ps(_mm256_castps256_ps128(vmax), _mm256_extractf128_ps(vmax, 1));
		lo_mx = _mm_max_ps(lo_mx, _mm_movehl_ps(lo_mx, lo_mx));
		lo_mx = _mm_max_ss(lo_mx, _mm_shuffle_ps(lo_mx, lo_mx, 1));
		float p_min = _mm_cvtss_f32(lo_mn), p_max = _mm_cvtss_f32(lo_mx);
		for (; k < count; k++)
		{
			const float proj = w0 * p0[k] + w1 * p1[k] + w2 * p2[k];
			if (proj < p_min) p_min = proj;
			if (proj > p_max) p_max = proj;
		}
		out_p_min = p_min; out_p_max = p_max;
	}
	else
	{
		const float* p0 = ch_buf[0];
		const float* p1 = ch_buf[1];
		const float* p2 = ch_buf[2];
		const float* p3 = ch_buf[3];
		const float w0 = we[0], w1 = we[1], w2 = we[2], w3 = we[3];
		const __m256 vw0 = _mm256_set1_ps(w0), vw1 = _mm256_set1_ps(w1), vw2 = _mm256_set1_ps(w2), vw3 = _mm256_set1_ps(w3);
		for (; k + 8u <= count; k += 8u)
		{
			const __m256 proj = _mm256_add_ps(
				_mm256_add_ps(_mm256_mul_ps(vw0, _mm256_loadu_ps(p0 + k)), _mm256_mul_ps(vw1, _mm256_loadu_ps(p1 + k))),
				_mm256_add_ps(_mm256_mul_ps(vw2, _mm256_loadu_ps(p2 + k)), _mm256_mul_ps(vw3, _mm256_loadu_ps(p3 + k))));
			vmin = _mm256_min_ps(proj, vmin);
			vmax = _mm256_max_ps(proj, vmax);
		}
		__m128 lo_mn = _mm_min_ps(_mm256_castps256_ps128(vmin), _mm256_extractf128_ps(vmin, 1));
		lo_mn = _mm_min_ps(lo_mn, _mm_movehl_ps(lo_mn, lo_mn));
		lo_mn = _mm_min_ss(lo_mn, _mm_shuffle_ps(lo_mn, lo_mn, 1));
		__m128 lo_mx = _mm_max_ps(_mm256_castps256_ps128(vmax), _mm256_extractf128_ps(vmax, 1));
		lo_mx = _mm_max_ps(lo_mx, _mm_movehl_ps(lo_mx, lo_mx));
		lo_mx = _mm_max_ss(lo_mx, _mm_shuffle_ps(lo_mx, lo_mx, 1));
		float p_min = _mm_cvtss_f32(lo_mn), p_max = _mm_cvtss_f32(lo_mx);
		for (; k < count; k++)
		{
			const float proj = w0 * p0[k] + w1 * p1[k] + w2 * p2[k] + w3 * p3[k];
			if (proj < p_min) p_min = proj;
			if (proj > p_max) p_max = proj;
		}
		out_p_min = p_min; out_p_max = p_max;
	}
}

} // namespace simd
} // namespace astcg
} // namespace basisu

#endif // BASISU_ASTCG_HAS_AVX2
