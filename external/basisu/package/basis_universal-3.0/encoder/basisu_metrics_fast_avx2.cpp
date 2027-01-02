// basisu_metrics_fast_avx2.cpp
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
// Strictly isolated AVX2 translation unit for fast bitwise-exact LDR PSNR,
// PSNR-HVS, and PSNR-HVS-M.
// Compiled per-file with -mavx2 -mno-fma -fno-lto (GCC/Clang),
// /arch:AVX2 /GL- (MSVC), or /arch:AVX2 /clang:-mno-fma /clang:-fno-lto (ClangCL).
// NEVER includes basisu_enc.h or any STL headers (zero AVX2 COMDAT leakage).

#include "basisu_metrics_fast_simd.h"

#if BASISU_METRICS_HAS_AVX2

#if !defined(__AVX2__)
#error basisu_metrics_fast_avx2.cpp must be compiled with AVX2 enabled (-mavx2 / /arch:AVX2)
#endif

#if (!defined(_MSC_VER) || defined(__clang__)) && defined(__FMA__)
#error basisu_metrics_fast_avx2.cpp must be compiled without FMA (-mno-fma) for 0-ULP parity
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

namespace basisu
{
namespace metrics_fast_detail
{
namespace
{
	struct avx2_f32_traits
	{
		using vec = __m256;
		using mask_t = __m256;
		static constexpr uint32_t kWidth = 8;

		static inline vec zero() { return _mm256_setzero_ps(); }
		static inline vec splat(float v) { return _mm256_set1_ps(v); }
		static inline vec load(const float* p) { return _mm256_loadu_ps(p); }
		static inline void store(float* p, vec v) { _mm256_storeu_ps(p, v); }
		static inline vec add(vec a, vec b) { return _mm256_add_ps(a, b); }
		static inline vec sub(vec a, vec b) { return _mm256_sub_ps(a, b); }
		static inline vec mul(vec a, vec b) { return _mm256_mul_ps(a, b); }
		static inline vec div(vec a, vec b) { return _mm256_div_ps(a, b); }
		static inline vec sqrt(vec a) { return _mm256_sqrt_ps(a); }
		static inline vec abs(vec a) { return _mm256_andnot_ps(_mm256_set1_ps(-0.0f), a); }
		static inline mask_t cmp_lt(vec a, vec b) { return _mm256_cmp_ps(a, b, _CMP_LT_OQ); }
		static inline mask_t cmp_gt(vec a, vec b) { return _mm256_cmp_ps(a, b, _CMP_GT_OQ); }
		static inline mask_t cmp_neq(vec a, vec b) { return _mm256_cmp_ps(a, b, _CMP_NEQ_UQ); }
		static inline vec select(mask_t m, vec t, vec f) { return _mm256_blendv_ps(f, t, m); }
		static inline bool any_true(mask_t m) { return _mm256_movemask_ps(m) != 0; }
	};

	#include "basisu_metrics_fast_kernels.inl"

	static inline uint64_t hsum_u64_avx2(__m256i v)
	{
		alignas(32) uint64_t tmp[4];
		_mm256_storeu_si256(reinterpret_cast<__m256i*>(tmp), v);
		return tmp[0] + tmp[1] + tmp[2] + tmp[3];
	}

	// Unsigned horizontal sum of 8 x uint32_t lanes into uint64_t (never sign-extends!).
	static inline uint64_t hsum_u32_avx2(__m256i v)
	{
		alignas(32) uint32_t tmp[8];
		_mm256_storeu_si256(reinterpret_cast<__m256i*>(tmp), v);
		return (uint64_t)tmp[0] + (uint64_t)tmp[1] + (uint64_t)tmp[2] + (uint64_t)tmp[3] +
			(uint64_t)tmp[4] + (uint64_t)tmp[5] + (uint64_t)tmp[6] + (uint64_t)tmp[7];
	}

	static inline uint8_t hmax_u8_avx2(__m256i v)
	{
		__m128i lo = _mm256_castsi256_si128(v);
		__m128i hi = _mm256_extracti128_si256(v, 1);
		__m128i m = _mm_max_epu8(lo, hi);
		m = _mm_max_epu8(m, _mm_srli_si128(m, 8));
		m = _mm_max_epu8(m, _mm_srli_si128(m, 4));
		m = _mm_max_epu8(m, _mm_srli_si128(m, 2));
		m = _mm_max_epu8(m, _mm_srli_si128(m, 1));
		return (uint8_t)_mm_cvtsi128_si32(m);
	}

	// Deinterleaves 32 RGBA pixels (128 bytes) into four 32-byte planar channel vectors
	// (same pixel permutation across R, G, B, A and across both images A and B).
	static inline void deinterleave_32_rgba_avx2(
		const uint8_t* pSrc,
		const __m256i shuf,
		__m256i& outR, __m256i& outG, __m256i& outB, __m256i& outA)
	{
		const __m256i s0 = _mm256_shuffle_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(pSrc + 0)), shuf);
		const __m256i s1 = _mm256_shuffle_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(pSrc + 32)), shuf);
		const __m256i s2 = _mm256_shuffle_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(pSrc + 64)), shuf);
		const __m256i s3 = _mm256_shuffle_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(pSrc + 96)), shuf);

		const __m256i rg01 = _mm256_unpacklo_epi32(s0, s1);
		const __m256i ba01 = _mm256_unpackhi_epi32(s0, s1);
		const __m256i rg23 = _mm256_unpacklo_epi32(s2, s3);
		const __m256i ba23 = _mm256_unpackhi_epi32(s2, s3);

		outR = _mm256_unpacklo_epi64(rg01, rg23);
		outG = _mm256_unpackhi_epi64(rg01, rg23);
		outB = _mm256_unpacklo_epi64(ba01, ba23);
		outA = _mm256_unpackhi_epi64(ba01, ba23);
	}

	// Exact integer luma matching color_rgba::get_601_luma() / get_709_luma() for 32 planar pixels.
	// Uses int32_t rounding constant 32768 (never overflows signed int16_t).
	static inline __m256i compute_luma_32_avx2(
		__m256i R, __m256i G, __m256i B,
		const __m256i zero,
		const __m256i coeff_rb,
		const __m256i coeff_gg,
		const __m256i round32)
	{
		const __m256i r_lo = _mm256_unpacklo_epi8(R, zero);
		const __m256i r_hi = _mm256_unpackhi_epi8(R, zero);
		const __m256i g_lo = _mm256_unpacklo_epi8(G, zero);
		const __m256i g_hi = _mm256_unpackhi_epi8(G, zero);
		const __m256i b_lo = _mm256_unpacklo_epi8(B, zero);
		const __m256i b_hi = _mm256_unpackhi_epi8(B, zero);

		// 4 groups of 8 pixels each
		const __m256i y0 = _mm256_srli_epi32(
			_mm256_add_epi32(
				_mm256_add_epi32(
					_mm256_madd_epi16(_mm256_unpacklo_epi16(r_lo, b_lo), coeff_rb),
					_mm256_madd_epi16(_mm256_unpacklo_epi16(g_lo, g_lo), coeff_gg)),
				round32), 16);

		const __m256i y1 = _mm256_srli_epi32(
			_mm256_add_epi32(
				_mm256_add_epi32(
					_mm256_madd_epi16(_mm256_unpackhi_epi16(r_lo, b_lo), coeff_rb),
					_mm256_madd_epi16(_mm256_unpackhi_epi16(g_lo, g_lo), coeff_gg)),
				round32), 16);

		const __m256i y2 = _mm256_srli_epi32(
			_mm256_add_epi32(
				_mm256_add_epi32(
					_mm256_madd_epi16(_mm256_unpacklo_epi16(r_hi, b_hi), coeff_rb),
					_mm256_madd_epi16(_mm256_unpacklo_epi16(g_hi, g_hi), coeff_gg)),
				round32), 16);

		const __m256i y3 = _mm256_srli_epi32(
			_mm256_add_epi32(
				_mm256_add_epi32(
					_mm256_madd_epi16(_mm256_unpackhi_epi16(r_hi, b_hi), coeff_rb),
					_mm256_madd_epi16(_mm256_unpackhi_epi16(g_hi, g_hi), coeff_gg)),
				round32), 16);

		const __m256i y01 = _mm256_packus_epi32(y0, y1);
		const __m256i y23 = _mm256_packus_epi32(y2, y3);
		return _mm256_packus_epi16(y01, y23);
	}

	static inline void accum_diff_32_avx2(
		__m256i va, __m256i vb, const __m256i zero,
		__m256i& vmax, __m256i& vsum_abs, __m256i& vsum_sq32)
	{
		const __m256i diff = _mm256_or_si256(_mm256_subs_epu8(va, vb), _mm256_subs_epu8(vb, va));
		vmax = _mm256_max_epu8(vmax, diff);
		vsum_abs = _mm256_add_epi64(vsum_abs, _mm256_sad_epu8(diff, zero));
		const __m256i d_lo = _mm256_unpacklo_epi8(diff, zero);
		const __m256i d_hi = _mm256_unpackhi_epi8(diff, zero);
		vsum_sq32 = _mm256_add_epi32(vsum_sq32, _mm256_add_epi32(_mm256_madd_epi16(d_lo, d_lo), _mm256_madd_epi16(d_hi, d_hi)));
	}

	static inline uint32_t scalar_luma_601(uint32_t r, uint32_t g, uint32_t b)
	{
		return (19595U * r + 38470U * g + 7471U * b + 32768U) >> 16U;
	}

	static inline uint32_t scalar_luma_709(uint32_t r, uint32_t g, uint32_t b)
	{
		return (13938U * r + 46869U * g + 4729U * b + 32768U) >> 16U;
	}

	static inline uint32_t u8_abs_diff(uint32_t a, uint32_t b)
	{
		return (a >= b) ? (a - b) : (b - a);
	}

} // anonymous namespace

void ldr_accum_all_rows_avx2(
	const uint8_t* pA, uint32_t pitch_a_px,
	const uint8_t* pB, uint32_t pitch_b_px,
	uint32_t width, uint32_t y_begin, uint32_t y_end,
	ldr_all_accum_pod* pOut)
{
	memset(pOut, 0, sizeof(*pOut));

	const __m256i zero = _mm256_setzero_si256();
	const __m256i shuf = _mm256_setr_epi8(
		0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15,
		0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
	const __m256i c709_rb = _mm256_set1_epi32((4729 << 16) | 13938);
	const __m256i c709_gg = _mm256_set1_epi32((23435 << 16) | 23434);
	const __m256i c601_rb = _mm256_set1_epi32((7471 << 16) | 19595);
	const __m256i c601_gg = _mm256_set1_epi32((19235 << 16) | 19235);
	const __m256i round32 = _mm256_set1_epi32(32768);

	__m256i vmax[6], vsum_abs[6], vsum_sq32[6];
	__m256i vsum_a[4], vsum_b[4];
	for (uint32_t c = 0; c < 6; ++c)
	{
		vmax[c] = zero;
		vsum_abs[c] = zero;
		vsum_sq32[c] = zero;
	}
	for (uint32_t c = 0; c < 4; ++c)
	{
		vsum_a[c] = zero;
		vsum_b[c] = zero;
	}

	uint64_t sum_sq_u64[6] = { 0, 0, 0, 0, 0, 0 };
	uint32_t sq_chunk_iters = 0;

	// Flush uint32_t squared-diff accumulators unconditionally every <= 128 iterations (<= 4096 pixels).
	// Max per lane per 128 iters = 128 * 4 * 255^2 = 33,292,800 << UINT32_MAX.
	auto flush_sq32 = [&]()
	{
		for (uint32_t c = 0; c < 6; ++c)
		{
			sum_sq_u64[c] += hsum_u32_avx2(vsum_sq32[c]);
			vsum_sq32[c] = zero;
		}
		sq_chunk_iters = 0;
	};

	const size_t stride_a_bytes = (size_t)pitch_a_px * 4u;
	const size_t stride_b_bytes = (size_t)pitch_b_px * 4u;

	for (uint32_t y = y_begin; y < y_end; ++y)
	{
		const uint8_t* pRowA = pA + (size_t)y * stride_a_bytes;
		const uint8_t* pRowB = pB + (size_t)y * stride_b_bytes;

		uint32_t x = 0;
		for (; x + 32u <= width; x += 32u)
		{
			__m256i aR, aG, aB, aA, bR, bG, bB, bA;
			deinterleave_32_rgba_avx2(pRowA + (size_t)x * 4u, shuf, aR, aG, aB, aA);
			deinterleave_32_rgba_avx2(pRowB + (size_t)x * 4u, shuf, bR, bG, bB, bA);

			vsum_a[0] = _mm256_add_epi64(vsum_a[0], _mm256_sad_epu8(aR, zero));
			vsum_a[1] = _mm256_add_epi64(vsum_a[1], _mm256_sad_epu8(aG, zero));
			vsum_a[2] = _mm256_add_epi64(vsum_a[2], _mm256_sad_epu8(aB, zero));
			vsum_a[3] = _mm256_add_epi64(vsum_a[3], _mm256_sad_epu8(aA, zero));

			vsum_b[0] = _mm256_add_epi64(vsum_b[0], _mm256_sad_epu8(bR, zero));
			vsum_b[1] = _mm256_add_epi64(vsum_b[1], _mm256_sad_epu8(bG, zero));
			vsum_b[2] = _mm256_add_epi64(vsum_b[2], _mm256_sad_epu8(bB, zero));
			vsum_b[3] = _mm256_add_epi64(vsum_b[3], _mm256_sad_epu8(bA, zero));

			accum_diff_32_avx2(aR, bR, zero, vmax[0], vsum_abs[0], vsum_sq32[0]);
			accum_diff_32_avx2(aG, bG, zero, vmax[1], vsum_abs[1], vsum_sq32[1]);
			accum_diff_32_avx2(aB, bB, zero, vmax[2], vsum_abs[2], vsum_sq32[2]);
			accum_diff_32_avx2(aA, bA, zero, vmax[3], vsum_abs[3], vsum_sq32[3]);

			const __m256i aY709 = compute_luma_32_avx2(aR, aG, aB, zero, c709_rb, c709_gg, round32);
			const __m256i bY709 = compute_luma_32_avx2(bR, bG, bB, zero, c709_rb, c709_gg, round32);
			accum_diff_32_avx2(aY709, bY709, zero, vmax[4], vsum_abs[4], vsum_sq32[4]);

			const __m256i aY601 = compute_luma_32_avx2(aR, aG, aB, zero, c601_rb, c601_gg, round32);
			const __m256i bY601 = compute_luma_32_avx2(bR, bG, bB, zero, c601_rb, c601_gg, round32);
			accum_diff_32_avx2(aY601, bY601, zero, vmax[5], vsum_abs[5], vsum_sq32[5]);

			if (++sq_chunk_iters == 128u)
				flush_sq32();
		}

		// Scalar tail for remaining < 32 pixels
		for (; x < width; ++x)
		{
			const uint8_t* pa = pRowA + (size_t)x * 4u;
			const uint8_t* pb = pRowB + (size_t)x * 4u;
			for (uint32_t c = 0; c < 4u; ++c)
			{
				const uint32_t av = pa[c], bv = pb[c];
				const uint32_t d = u8_abs_diff(av, bv);
				pOut->m_sum_a[c] += av;
				pOut->m_sum_b[c] += bv;
				pOut->m_sum_abs[c] += d;
				pOut->m_sum_sq[c] += (uint64_t)(d * d);
				if ((uint8_t)d > pOut->m_max_diff[c])
					pOut->m_max_diff[c] = (uint8_t)d;
			}
			const uint32_t d709 = u8_abs_diff(scalar_luma_709(pa[0], pa[1], pa[2]), scalar_luma_709(pb[0], pb[1], pb[2]));
			pOut->m_sum_abs[4] += d709;
			pOut->m_sum_sq[4] += (uint64_t)(d709 * d709);
			if ((uint8_t)d709 > pOut->m_max_diff[4])
				pOut->m_max_diff[4] = (uint8_t)d709;

			const uint32_t d601 = u8_abs_diff(scalar_luma_601(pa[0], pa[1], pa[2]), scalar_luma_601(pb[0], pb[1], pb[2]));
			pOut->m_sum_abs[5] += d601;
			pOut->m_sum_sq[5] += (uint64_t)(d601 * d601);
			if ((uint8_t)d601 > pOut->m_max_diff[5])
				pOut->m_max_diff[5] = (uint8_t)d601;
		}
	}

	if (sq_chunk_iters)
		flush_sq32();

	for (uint32_t c = 0; c < 4u; ++c)
	{
		pOut->m_sum_a[c] += hsum_u64_avx2(vsum_a[c]);
		pOut->m_sum_b[c] += hsum_u64_avx2(vsum_b[c]);
	}
	for (uint32_t c = 0; c < 6u; ++c)
	{
		pOut->m_sum_abs[c] += hsum_u64_avx2(vsum_abs[c]);
		pOut->m_sum_sq[c] += sum_sq_u64[c];
		const uint8_t m = hmax_u8_avx2(vmax[c]);
		if (m > pOut->m_max_diff[c])
			pOut->m_max_diff[c] = m;
	}
}

void ldr_accum_single_rows_avx2(
	const uint8_t* pA, uint32_t pitch_a_px,
	const uint8_t* pB, uint32_t pitch_b_px,
	uint32_t width, uint32_t y_begin, uint32_t y_end,
	uint32_t first_chan, uint32_t total_chans, bool use_601_luma,
	ldr_single_accum_pod* pOut)
{
	memset(pOut, 0, sizeof(*pOut));
	if ((total_chans > 0u) && ((first_chan >= 4u) || (total_chans > (4u - first_chan))))
		return;

	const __m256i zero = _mm256_setzero_si256();
	const __m256i shuf = _mm256_setr_epi8(
		0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15,
		0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
	const __m256i coeff_rb = use_601_luma ? _mm256_set1_epi32((7471 << 16) | 19595) : _mm256_set1_epi32((4729 << 16) | 13938);
	const __m256i coeff_gg = use_601_luma ? _mm256_set1_epi32((19235 << 16) | 19235) : _mm256_set1_epi32((23435 << 16) | 23434);
	const __m256i round32 = _mm256_set1_epi32(32768);

	__m256i vmax = zero, vsum_abs = zero, vsum_sq32 = zero;
	__m256i vsum_a = zero, vsum_b = zero;
	uint64_t sum_sq_u64 = 0;
	uint32_t sq_chunk_iters = 0;

	// Max 4 channels per iter -> flush every <= 32 iterations (1024 px * 4 ch = 4096 samples;
	// max lane = 32 * 16 * 255^2 = 33,292,800 << UINT32_MAX).
	auto flush_sq32 = [&]()
	{
		sum_sq_u64 += hsum_u32_avx2(vsum_sq32);
		vsum_sq32 = zero;
		sq_chunk_iters = 0;
	};

	const size_t stride_a_bytes = (size_t)pitch_a_px * 4u;
	const size_t stride_b_bytes = (size_t)pitch_b_px * 4u;

	for (uint32_t y = y_begin; y < y_end; ++y)
	{
		const uint8_t* pRowA = pA + (size_t)y * stride_a_bytes;
		const uint8_t* pRowB = pB + (size_t)y * stride_b_bytes;

		uint32_t x = 0;
		for (; x + 32u <= width; x += 32u)
		{
			__m256i aCh[4], bCh[4];
			deinterleave_32_rgba_avx2(pRowA + (size_t)x * 4u, shuf, aCh[0], aCh[1], aCh[2], aCh[3]);
			deinterleave_32_rgba_avx2(pRowB + (size_t)x * 4u, shuf, bCh[0], bCh[1], bCh[2], bCh[3]);

			if (total_chans)
			{
				for (uint32_t c = 0; c < total_chans; ++c)
				{
					const uint32_t ch = first_chan + c;
					vsum_a = _mm256_add_epi64(vsum_a, _mm256_sad_epu8(aCh[ch], zero));
					vsum_b = _mm256_add_epi64(vsum_b, _mm256_sad_epu8(bCh[ch], zero));
					accum_diff_32_avx2(aCh[ch], bCh[ch], zero, vmax, vsum_abs, vsum_sq32);
				}
			}
			else
			{
				// Luma mode: m_sum_a / m_sum_b sum R + G + B (matching oracle basisu_enc.cpp:3177-3181!)
				for (uint32_t c = 0; c < 3u; ++c)
				{
					vsum_a = _mm256_add_epi64(vsum_a, _mm256_sad_epu8(aCh[c], zero));
					vsum_b = _mm256_add_epi64(vsum_b, _mm256_sad_epu8(bCh[c], zero));
				}
				const __m256i aY = compute_luma_32_avx2(aCh[0], aCh[1], aCh[2], zero, coeff_rb, coeff_gg, round32);
				const __m256i bY = compute_luma_32_avx2(bCh[0], bCh[1], bCh[2], zero, coeff_rb, coeff_gg, round32);
				accum_diff_32_avx2(aY, bY, zero, vmax, vsum_abs, vsum_sq32);
			}

			if (++sq_chunk_iters == 32u)
				flush_sq32();
		}

		for (; x < width; ++x)
		{
			const uint8_t* pa = pRowA + (size_t)x * 4u;
			const uint8_t* pb = pRowB + (size_t)x * 4u;
			if (total_chans)
			{
				for (uint32_t c = 0; c < total_chans; ++c)
				{
					const uint32_t av = pa[first_chan + c], bv = pb[first_chan + c];
					const uint32_t d = u8_abs_diff(av, bv);
					pOut->m_sum_a += av;
					pOut->m_sum_b += bv;
					pOut->m_sum_abs += d;
					pOut->m_sum_sq += (uint64_t)(d * d);
					if ((uint8_t)d > pOut->m_max_diff)
						pOut->m_max_diff = (uint8_t)d;
				}
			}
			else
			{
				for (uint32_t c = 0; c < 3u; ++c)
				{
					pOut->m_sum_a += pa[c];
					pOut->m_sum_b += pb[c];
				}
				const uint32_t ay = use_601_luma ? scalar_luma_601(pa[0], pa[1], pa[2]) : scalar_luma_709(pa[0], pa[1], pa[2]);
				const uint32_t by = use_601_luma ? scalar_luma_601(pb[0], pb[1], pb[2]) : scalar_luma_709(pb[0], pb[1], pb[2]);
				const uint32_t d = u8_abs_diff(ay, by);
				pOut->m_sum_abs += d;
				pOut->m_sum_sq += (uint64_t)(d * d);
				if ((uint8_t)d > pOut->m_max_diff)
					pOut->m_max_diff = (uint8_t)d;
			}
		}
	}

	if (sq_chunk_iters)
		flush_sq32();

	pOut->m_sum_a += hsum_u64_avx2(vsum_a);
	pOut->m_sum_b += hsum_u64_avx2(vsum_b);
	pOut->m_sum_abs += hsum_u64_avx2(vsum_abs);
	pOut->m_sum_sq += sum_sq_u64;
	const uint8_t m = hmax_u8_avx2(vmax);
	if (m > pOut->m_max_diff)
		pOut->m_max_diff = m;
}

void psnr_hvs_process_batch8_avx2(
	const float* pA_soa,
	const float* pB_soa,
	uint32_t active_lanes,
	const psnr_hvs_dct8_tables_pod* pTables,
	float* pHvs_sq_out,
	float* pHvsm_sq_out)
{
	psnr_hvs_process_batch_soa<avx2_f32_traits>(pA_soa, pB_soa, active_lanes, *pTables, pHvs_sq_out, pHvsm_sq_out);
}

} // namespace metrics_fast_detail
} // namespace basisu

#else

// Dummy internal symbol to avoid MSVC LNK4221 / Apple ranlib empty-object warnings when AVX2 is disabled.
namespace basisu
{
namespace metrics_fast_detail
{
	int g_metrics_fast_avx2_stub_anchor = 0;
}
}

#endif // BASISU_METRICS_HAS_AVX2
