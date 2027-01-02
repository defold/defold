// basisu_bc7f_sse41.inl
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
// Bit-exact SSE 4.1 / WASM SIMD128 kernels for bc7f (included inside namespace basist::bc7f
// under #if BASISD_TRANSCODER_SSE, dispatched at runtime via g_transcoder_use_simd).

	static BASISU_FORCE_INLINE int bc7f_hsum_epi32_sse41(__m128i v)
	{
		const __m128i s = _mm_add_epi32(v, _mm_unpackhi_epi64(v, v));
		return _mm_cvtsi128_si32(_mm_add_epi32(s, _mm_shuffle_epi32(s, _MM_SHUFFLE(1, 1, 1, 1))));
	}

	// Horizontal sum of 4 int32x4 vectors into one int32x4: { sum(v0), sum(v1), sum(v2), sum(v3) }.
	static BASISU_FORCE_INLINE __m128i bc7f_hsum4_epi32_sse41(__m128i v0, __m128i v1, __m128i v2, __m128i v3)
	{
		const __m128i t01 = _mm_hadd_epi32(v0, v1);
		const __m128i t23 = _mm_hadd_epi32(v2, v3);
		return _mm_hadd_epi32(t01, t23);
	}

	static BASISU_FORCE_INLINE int bc7f_sum_u8_16_sse41(__m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		const v128_t s16 = wasm_u16x8_extadd_pairwise_u8x16((v128_t)v);
		const v128_t s32 = wasm_u32x4_extadd_pairwise_u16x8(s16);
		return bc7f_hsum_epi32_sse41((__m128i)s32);
#else
		const __m128i s = _mm_sad_epu8(v, _mm_setzero_si128());
		return _mm_cvtsi128_si32(_mm_add_epi32(s, _mm_srli_si128(s, 8)));
#endif
	}

	static BASISU_FORCE_INLINE void bc7f_minmax_u8_16_sse41(__m128i v, int& out_min, int& out_max)
	{
		__m128i mn = _mm_min_epu8(v, _mm_srli_si128(v, 8));
		__m128i mx = _mm_max_epu8(v, _mm_srli_si128(v, 8));
		mn = _mm_min_epu8(mn, _mm_srli_si128(mn, 4));
		mx = _mm_max_epu8(mx, _mm_srli_si128(mx, 4));
		mn = _mm_min_epu8(mn, _mm_srli_si128(mn, 2));
		mx = _mm_max_epu8(mx, _mm_srli_si128(mx, 2));
		mn = _mm_min_epu8(mn, _mm_srli_si128(mn, 1));
		mx = _mm_max_epu8(mx, _mm_srli_si128(mx, 1));
		out_min = _mm_cvtsi128_si32(mn) & 0xFF;
		out_max = _mm_cvtsi128_si32(mx) & 0xFF;
	}

	static BASISU_FORCE_INLINE void bc7f_deinterleave_rgba16_sse41(
		const color_rgba* pPixels,
		__m128i& r8, __m128i& g8, __m128i& b8, __m128i& a8)
	{
		const __m128i shuf = _mm_setr_epi8(0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
		const __m128i t0 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + 0)), shuf);
		const __m128i t1 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + 4)), shuf);
		const __m128i t2 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + 8)), shuf);
		const __m128i t3 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + 12)), shuf);

		const __m128i rg01 = _mm_unpacklo_epi32(t0, t1);
		const __m128i rg23 = _mm_unpacklo_epi32(t2, t3);
		const __m128i ba01 = _mm_unpackhi_epi32(t0, t1);
		const __m128i ba23 = _mm_unpackhi_epi32(t2, t3);

		r8 = _mm_unpacklo_epi64(rg01, rg23);
		g8 = _mm_unpackhi_epi64(rg01, rg23);
		b8 = _mm_unpacklo_epi64(ba01, ba23);
		a8 = _mm_unpackhi_epi64(ba01, ba23);
	}

	static BASISD_BC7F_NOINLINE void stats_and_icov_rgb_sse41(
		const color_rgba* pPixels,
		int& total_r, int& total_g, int& total_b,
		int& min_r, int& min_g, int& min_b,
		int& max_r, int& max_g, int& max_b,
		int& mean_r, int& mean_g, int& mean_b,
		int icov[6])
	{
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_StatsIcovRGB);
		__m128i r8, g8, b8, a8;
		bc7f_deinterleave_rgba16_sse41(pPixels, r8, g8, b8, a8);

		total_r = bc7f_sum_u8_16_sse41(r8);
		total_g = bc7f_sum_u8_16_sse41(g8);
		total_b = bc7f_sum_u8_16_sse41(b8);

		bc7f_minmax_u8_16_sse41(r8, min_r, max_r);
		bc7f_minmax_u8_16_sse41(g8, min_g, max_g);
		bc7f_minmax_u8_16_sse41(b8, min_b, max_b);

		mean_r = (total_r + 8) >> 4;
		mean_g = (total_g + 8) >> 4;
		mean_b = (total_b + 8) >> 4;

		const __m128i zero = _mm_setzero_si128();
		const __m128i vmr = _mm_set1_epi16((short)mean_r);
		const __m128i vmg = _mm_set1_epi16((short)mean_g);
		const __m128i vmb = _mm_set1_epi16((short)mean_b);

		const __m128i r_lo = _mm_sub_epi16(_mm_unpacklo_epi8(r8, zero), vmr);
		const __m128i r_hi = _mm_sub_epi16(_mm_unpackhi_epi8(r8, zero), vmr);
		const __m128i g_lo = _mm_sub_epi16(_mm_unpacklo_epi8(g8, zero), vmg);
		const __m128i g_hi = _mm_sub_epi16(_mm_unpackhi_epi8(g8, zero), vmg);
		const __m128i b_lo = _mm_sub_epi16(_mm_unpacklo_epi8(b8, zero), vmb);
		const __m128i b_hi = _mm_sub_epi16(_mm_unpackhi_epi8(b8, zero), vmb);

		const __m128i c0 = _mm_add_epi32(_mm_madd_epi16(r_lo, r_lo), _mm_madd_epi16(r_hi, r_hi));
		const __m128i c1 = _mm_add_epi32(_mm_madd_epi16(r_lo, g_lo), _mm_madd_epi16(r_hi, g_hi));
		const __m128i c2 = _mm_add_epi32(_mm_madd_epi16(r_lo, b_lo), _mm_madd_epi16(r_hi, b_hi));
		const __m128i c3 = _mm_add_epi32(_mm_madd_epi16(g_lo, g_lo), _mm_madd_epi16(g_hi, g_hi));
		const __m128i c4 = _mm_add_epi32(_mm_madd_epi16(g_lo, b_lo), _mm_madd_epi16(g_hi, b_hi));
		const __m128i c5 = _mm_add_epi32(_mm_madd_epi16(b_lo, b_lo), _mm_madd_epi16(b_hi, b_hi));

		_mm_storeu_si128(reinterpret_cast<__m128i*>(icov), bc7f_hsum4_epi32_sse41(c0, c1, c2, c3));
		icov[4] = bc7f_hsum_epi32_sse41(c4);
		icov[5] = bc7f_hsum_epi32_sse41(c5);
	}

	static BASISD_BC7F_NOINLINE void stats_and_icov_rgb_a_sse41(
		const color_rgba* pPixels,
		int& total_r, int& total_g, int& total_b, int& total_a,
		int& min_a, int& max_a,
		int icov[6])
	{
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_StatsIcovRGB_A);
		__m128i r8, g8, b8, a8;
		bc7f_deinterleave_rgba16_sse41(pPixels, r8, g8, b8, a8);

		total_r = bc7f_sum_u8_16_sse41(r8);
		total_g = bc7f_sum_u8_16_sse41(g8);
		total_b = bc7f_sum_u8_16_sse41(b8);
		total_a = bc7f_sum_u8_16_sse41(a8);

		bc7f_minmax_u8_16_sse41(a8, min_a, max_a);

		const int mean_r = (total_r + 8) >> 4;
		const int mean_g = (total_g + 8) >> 4;
		const int mean_b = (total_b + 8) >> 4;

		const __m128i zero = _mm_setzero_si128();
		const __m128i vmr = _mm_set1_epi16((short)mean_r);
		const __m128i vmg = _mm_set1_epi16((short)mean_g);
		const __m128i vmb = _mm_set1_epi16((short)mean_b);

		const __m128i r_lo = _mm_sub_epi16(_mm_unpacklo_epi8(r8, zero), vmr);
		const __m128i r_hi = _mm_sub_epi16(_mm_unpackhi_epi8(r8, zero), vmr);
		const __m128i g_lo = _mm_sub_epi16(_mm_unpacklo_epi8(g8, zero), vmg);
		const __m128i g_hi = _mm_sub_epi16(_mm_unpackhi_epi8(g8, zero), vmg);
		const __m128i b_lo = _mm_sub_epi16(_mm_unpacklo_epi8(b8, zero), vmb);
		const __m128i b_hi = _mm_sub_epi16(_mm_unpackhi_epi8(b8, zero), vmb);

		const __m128i c0 = _mm_add_epi32(_mm_madd_epi16(r_lo, r_lo), _mm_madd_epi16(r_hi, r_hi));
		const __m128i c1 = _mm_add_epi32(_mm_madd_epi16(r_lo, g_lo), _mm_madd_epi16(r_hi, g_hi));
		const __m128i c2 = _mm_add_epi32(_mm_madd_epi16(r_lo, b_lo), _mm_madd_epi16(r_hi, b_hi));
		const __m128i c3 = _mm_add_epi32(_mm_madd_epi16(g_lo, g_lo), _mm_madd_epi16(g_hi, g_hi));
		const __m128i c4 = _mm_add_epi32(_mm_madd_epi16(g_lo, b_lo), _mm_madd_epi16(g_hi, b_hi));
		const __m128i c5 = _mm_add_epi32(_mm_madd_epi16(b_lo, b_lo), _mm_madd_epi16(b_hi, b_hi));

		_mm_storeu_si128(reinterpret_cast<__m128i*>(icov), bc7f_hsum4_epi32_sse41(c0, c1, c2, c3));
		icov[4] = bc7f_hsum_epi32_sse41(c4);
		icov[5] = bc7f_hsum_epi32_sse41(c5);
	}

	static BASISD_BC7F_NOINLINE void stats_and_icov_rgba_sse41(
		const color_rgba* pPixels,
		int& total_r, int& total_g, int& total_b, int& total_a,
		int& min_r, int& min_g, int& min_b, int& min_a,
		int& max_r, int& max_g, int& max_b, int& max_a,
		int& mean_r, int& mean_g, int& mean_b, int& mean_a,
		int icov4[10])
	{
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_StatsIcovRGBA);
		__m128i r8, g8, b8, a8;
		bc7f_deinterleave_rgba16_sse41(pPixels, r8, g8, b8, a8);

		total_r = bc7f_sum_u8_16_sse41(r8);
		total_g = bc7f_sum_u8_16_sse41(g8);
		total_b = bc7f_sum_u8_16_sse41(b8);
		total_a = bc7f_sum_u8_16_sse41(a8);

		bc7f_minmax_u8_16_sse41(r8, min_r, max_r);
		bc7f_minmax_u8_16_sse41(g8, min_g, max_g);
		bc7f_minmax_u8_16_sse41(b8, min_b, max_b);
		bc7f_minmax_u8_16_sse41(a8, min_a, max_a);

		mean_r = (total_r + 8) >> 4;
		mean_g = (total_g + 8) >> 4;
		mean_b = (total_b + 8) >> 4;
		mean_a = (total_a + 8) >> 4;

		const __m128i zero = _mm_setzero_si128();
		const __m128i vmr = _mm_set1_epi16((short)mean_r);
		const __m128i vmg = _mm_set1_epi16((short)mean_g);
		const __m128i vmb = _mm_set1_epi16((short)mean_b);
		const __m128i vma = _mm_set1_epi16((short)mean_a);

		const __m128i r_lo = _mm_sub_epi16(_mm_unpacklo_epi8(r8, zero), vmr);
		const __m128i r_hi = _mm_sub_epi16(_mm_unpackhi_epi8(r8, zero), vmr);
		const __m128i g_lo = _mm_sub_epi16(_mm_unpacklo_epi8(g8, zero), vmg);
		const __m128i g_hi = _mm_sub_epi16(_mm_unpackhi_epi8(g8, zero), vmg);
		const __m128i b_lo = _mm_sub_epi16(_mm_unpacklo_epi8(b8, zero), vmb);
		const __m128i b_hi = _mm_sub_epi16(_mm_unpackhi_epi8(b8, zero), vmb);
		const __m128i a_lo = _mm_sub_epi16(_mm_unpacklo_epi8(a8, zero), vma);
		const __m128i a_hi = _mm_sub_epi16(_mm_unpackhi_epi8(a8, zero), vma);

		const __m128i c0 = _mm_add_epi32(_mm_madd_epi16(r_lo, r_lo), _mm_madd_epi16(r_hi, r_hi));
		const __m128i c1 = _mm_add_epi32(_mm_madd_epi16(r_lo, g_lo), _mm_madd_epi16(r_hi, g_hi));
		const __m128i c2 = _mm_add_epi32(_mm_madd_epi16(r_lo, b_lo), _mm_madd_epi16(r_hi, b_hi));
		const __m128i c3 = _mm_add_epi32(_mm_madd_epi16(r_lo, a_lo), _mm_madd_epi16(r_hi, a_hi));
		const __m128i c4 = _mm_add_epi32(_mm_madd_epi16(g_lo, g_lo), _mm_madd_epi16(g_hi, g_hi));
		const __m128i c5 = _mm_add_epi32(_mm_madd_epi16(g_lo, b_lo), _mm_madd_epi16(g_hi, b_hi));
		const __m128i c6 = _mm_add_epi32(_mm_madd_epi16(g_lo, a_lo), _mm_madd_epi16(g_hi, a_hi));
		const __m128i c7 = _mm_add_epi32(_mm_madd_epi16(b_lo, b_lo), _mm_madd_epi16(b_hi, b_hi));
		const __m128i c8 = _mm_add_epi32(_mm_madd_epi16(b_lo, a_lo), _mm_madd_epi16(b_hi, a_hi));
		const __m128i c9 = _mm_add_epi32(_mm_madd_epi16(a_lo, a_lo), _mm_madd_epi16(a_hi, a_hi));

		_mm_storeu_si128(reinterpret_cast<__m128i*>(icov4 + 0), bc7f_hsum4_epi32_sse41(c0, c1, c2, c3));
		_mm_storeu_si128(reinterpret_cast<__m128i*>(icov4 + 4), bc7f_hsum4_epi32_sse41(c4, c5, c6, c7));
		icov4[8] = bc7f_hsum_epi32_sse41(c8);
		icov4[9] = bc7f_hsum_epi32_sse41(c9);
	}

	static BASISD_BC7F_NOINLINE void project_minmax_4d_sse41(
		const color_rgba* pPixels,
		int ax_r, int ax_g, int ax_b, int ax_a,
		int& low_c, int& high_c)
	{
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_ProjectMinMax);
		BASIST_ASSERT((ax_r >= -32768) && (ax_r <= 32767));
		BASIST_ASSERT((ax_g >= -32768) && (ax_g <= 32767));
		BASIST_ASSERT((ax_b >= -32768) && (ax_b <= 32767));
		BASIST_ASSERT((ax_a >= -32768) && (ax_a <= 32767));

		const __m128i v_ax = _mm_setr_epi16(
			(short)ax_r, (short)ax_g, (short)ax_b, (short)ax_a,
			(short)ax_r, (short)ax_g, (short)ax_b, (short)ax_a);
		const __m128i v_four = _mm_set1_epi32(4);
		__m128i v_idx = _mm_setr_epi32(0, 1, 2, 3);
		__m128i v_min = _mm_set1_epi32(INT_MAX);
		__m128i v_max = _mm_set1_epi32(INT_MIN);

		for (uint32_t i = 0; i < 16; i += 4)
		{
			const __m128i px = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + i));
			const __m128i m01 = _mm_madd_epi16(_mm_cvtepu8_epi16(px), v_ax);
			const __m128i m23 = _mm_madd_epi16(_mm_cvtepu8_epi16(_mm_srli_si128(px, 8)), v_ax);
			const __m128i dots = _mm_add_epi32(_mm_slli_epi32(_mm_hadd_epi32(m01, m23), 4), v_idx);
			v_min = _mm_min_epi32(v_min, dots);
			v_max = _mm_max_epi32(v_max, dots);
			v_idx = _mm_add_epi32(v_idx, v_four);
		}

		v_min = _mm_min_epi32(v_min, _mm_unpackhi_epi64(v_min, v_min));
		v_min = _mm_min_epi32(v_min, _mm_shuffle_epi32(v_min, _MM_SHUFFLE(1, 1, 1, 1)));
		v_max = _mm_max_epi32(v_max, _mm_unpackhi_epi64(v_max, v_max));
		v_max = _mm_max_epi32(v_max, _mm_shuffle_epi32(v_max, _MM_SHUFFLE(1, 1, 1, 1)));

		low_c = _mm_cvtsi128_si32(v_min) & 15;
		high_c = _mm_cvtsi128_si32(v_max) & 15;
	}

	static BASISU_FORCE_INLINE __m128i bc7f_weight_tab_sse41(uint32_t num_weights)
	{
		if (num_weights == 16)
			return _mm_setr_epi8(0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64);
		if (num_weights == 8)
			return _mm_setr_epi8(0, 9, 18, 27, 37, 46, 55, 64, 0, 0, 0, 0, 0, 0, 0, 0);
		BASIST_ASSERT(num_weights == 4);
		return _mm_setr_epi8(0, 21, 43, 64, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
	}

	template<int MAX_W, bool USE_ALPHA_DOT, bool CALC_SSE, bool SSE_ALPHA>
	static BASISU_FORCE_INLINE uint32_t eval_weights_16_rgba_sse41(
		const color_rgba* pPixels, uint8_t* pWeights,
		int lr, int lg, int lb, int la,
		int dr, int dg, int db, int da)
	{
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_EvalWeights16RGBA);
		const int da_dot = USE_ALPHA_DOT ? da : 0;
		const float f = (float)MAX_W / (float)(basisu::squarei(dr) + basisu::squarei(dg) + basisu::squarei(db) + (USE_ALPHA_DOT ? basisu::squarei(da) : 0) + .00000125f);
		const int sofs = -(lr * dr + lg * dg + lb * db + (USE_ALPHA_DOT ? (la * da) : 0));

		const __m128i v_d = _mm_setr_epi16(
			(short)dr, (short)dg, (short)db, (short)da_dot,
			(short)dr, (short)dg, (short)db, (short)da_dot);
		const __m128i v_sofs = _mm_set1_epi32(sofs);
		const __m128 v_f = _mm_set1_ps(f);
		const __m128 v_half = _mm_set1_ps(0.5f);

		__m128i sels[4];
		__m128i px_v[4];
		for (uint32_t g = 0; g < 4; g++)
		{
			const __m128i px = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + g * 4));
			px_v[g] = px;
			const __m128i m01 = _mm_madd_epi16(_mm_cvtepu8_epi16(px), v_d);
			const __m128i m23 = _mm_madd_epi16(_mm_cvtepu8_epi16(_mm_srli_si128(px, 8)), v_d);
			const __m128i dots = _mm_add_epi32(_mm_hadd_epi32(m01, m23), v_sofs);
			sels[g] = cvttps_epi32_sse41(_mm_add_ps(_mm_mul_ps(_mm_cvtepi32_ps(dots), v_f), v_half));
		}

		// Signed saturate int32->int16, then unsigned saturate int16->uint8 (clamps <0 to 0), then min_epu8(MAX_W).
		const __m128i w16 = _mm_min_epu8(
			_mm_packus_epi16(_mm_packs_epi32(sels[0], sels[1]), _mm_packs_epi32(sels[2], sels[3])),
			_mm_set1_epi8((char)MAX_W));
		_mm_storeu_si128(reinterpret_cast<__m128i*>(pWeights), w16);

		if (!CALC_SSE)
			return 0;

		const __m128i v_zero = _mm_setzero_si128();
		const __m128i shuf = _mm_setr_epi8(0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
		const __m128i t0 = _mm_shuffle_epi8(px_v[0], shuf);
		const __m128i t1 = _mm_shuffle_epi8(px_v[1], shuf);
		const __m128i t2 = _mm_shuffle_epi8(px_v[2], shuf);
		const __m128i t3 = _mm_shuffle_epi8(px_v[3], shuf);
		const __m128i rg01 = _mm_unpacklo_epi32(t0, t1);
		const __m128i rg23 = _mm_unpacklo_epi32(t2, t3);
		const __m128i ba01 = _mm_unpackhi_epi32(t0, t1);
		const __m128i ba23 = _mm_unpackhi_epi32(t2, t3);

		const __m128i r8 = _mm_unpacklo_epi64(rg01, rg23);
		const __m128i g8 = _mm_unpackhi_epi64(rg01, rg23);
		const __m128i b8 = _mm_unpacklo_epi64(ba01, ba23);

		const __m128i w64 = _mm_shuffle_epi8(bc7f_weight_tab_sse41(MAX_W + 1), w16);
		const __m128i w_lo = _mm_unpacklo_epi8(w64, v_zero);
		const __m128i w_hi = _mm_unpackhi_epi8(w64, v_zero);
		const __m128i v_32 = _mm_set1_epi16(32);

		const __m128i v_lr = _mm_set1_epi16((short)lr), v_dr = _mm_set1_epi16((short)dr);
		const __m128i v_lg = _mm_set1_epi16((short)lg), v_dg = _mm_set1_epi16((short)dg);
		const __m128i v_lb = _mm_set1_epi16((short)lb), v_db = _mm_set1_epi16((short)db);

		const __m128i er_lo = _mm_sub_epi16(_mm_unpacklo_epi8(r8, v_zero), _mm_add_epi16(v_lr, _mm_srai_epi16(_mm_add_epi16(_mm_mullo_epi16(w_lo, v_dr), v_32), 6)));
		const __m128i er_hi = _mm_sub_epi16(_mm_unpackhi_epi8(r8, v_zero), _mm_add_epi16(v_lr, _mm_srai_epi16(_mm_add_epi16(_mm_mullo_epi16(w_hi, v_dr), v_32), 6)));
		const __m128i eg_lo = _mm_sub_epi16(_mm_unpacklo_epi8(g8, v_zero), _mm_add_epi16(v_lg, _mm_srai_epi16(_mm_add_epi16(_mm_mullo_epi16(w_lo, v_dg), v_32), 6)));
		const __m128i eg_hi = _mm_sub_epi16(_mm_unpackhi_epi8(g8, v_zero), _mm_add_epi16(v_lg, _mm_srai_epi16(_mm_add_epi16(_mm_mullo_epi16(w_hi, v_dg), v_32), 6)));
		const __m128i eb_lo = _mm_sub_epi16(_mm_unpacklo_epi8(b8, v_zero), _mm_add_epi16(v_lb, _mm_srai_epi16(_mm_add_epi16(_mm_mullo_epi16(w_lo, v_db), v_32), 6)));
		const __m128i eb_hi = _mm_sub_epi16(_mm_unpackhi_epi8(b8, v_zero), _mm_add_epi16(v_lb, _mm_srai_epi16(_mm_add_epi16(_mm_mullo_epi16(w_hi, v_db), v_32), 6)));

		__m128i sse_acc = _mm_add_epi32(_mm_madd_epi16(er_lo, er_lo), _mm_madd_epi16(er_hi, er_hi));
		sse_acc = _mm_add_epi32(sse_acc, _mm_add_epi32(_mm_madd_epi16(eg_lo, eg_lo), _mm_madd_epi16(eg_hi, eg_hi)));
		sse_acc = _mm_add_epi32(sse_acc, _mm_add_epi32(_mm_madd_epi16(eb_lo, eb_lo), _mm_madd_epi16(eb_hi, eb_hi)));

		if (SSE_ALPHA)
		{
			const __m128i a8 = _mm_unpackhi_epi64(ba01, ba23);
			const __m128i v_la = _mm_set1_epi16((short)la), v_da = _mm_set1_epi16((short)da);
			const __m128i ea_lo = _mm_sub_epi16(_mm_unpacklo_epi8(a8, v_zero), _mm_add_epi16(v_la, _mm_srai_epi16(_mm_add_epi16(_mm_mullo_epi16(w_lo, v_da), v_32), 6)));
			const __m128i ea_hi = _mm_sub_epi16(_mm_unpackhi_epi8(a8, v_zero), _mm_add_epi16(v_la, _mm_srai_epi16(_mm_add_epi16(_mm_mullo_epi16(w_hi, v_da), v_32), 6)));
			sse_acc = _mm_add_epi32(sse_acc, _mm_add_epi32(_mm_madd_epi16(ea_lo, ea_lo), _mm_madd_epi16(ea_hi, ea_hi)));
		}

		return (uint32_t)bc7f_hsum_epi32_sse41(sse_acc);
	}

	template<int MAX_W, bool CALC_SSE>
	static BASISU_FORCE_INLINE uint32_t eval_weights_16_1d_sse41(
		const color_rgba* pPixels, uint8_t* pWeights1,
		int la, int ha)
	{
		// Ensure |d * f + 0.5f| <= 255 * MAX_W / 1.25e-6 + 0.5 < INT32_MAX when da == 0,
		// avoiding cross-ISA float-to-int overflow divergence (SSE 0x80000000 vs NEON/WASM INT32_MAX).
		static_assert(MAX_W > 0 && MAX_W <= 10, "MAX_W > 10 can overflow int32 float-to-int conversion when da == 0");
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_EvalWeights16_1D);
		const int da = ha - la;
		const float f = (float)MAX_W / (float)(da + .00000125f);

		const __m128i shuf_a = _mm_setr_epi8(3, 7, 11, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
		const __m128i a0 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + 0)), shuf_a);
		const __m128i a1 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + 4)), shuf_a);
		const __m128i a2 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + 8)), shuf_a);
		const __m128i a3 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + 12)), shuf_a);
		const __m128i a8 = _mm_unpacklo_epi64(_mm_unpacklo_epi32(a0, a1), _mm_unpacklo_epi32(a2, a3));

		const __m128i v_zero = _mm_setzero_si128();
		const __m128i v_la16 = _mm_set1_epi16((short)la);
		const __m128 v_f = _mm_set1_ps(f);
		const __m128 v_half = _mm_set1_ps(0.5f);

		const __m128i a_lo = _mm_unpacklo_epi8(a8, v_zero);
		const __m128i a_hi = _mm_unpackhi_epi8(a8, v_zero);
		const __m128i d_lo = _mm_sub_epi16(a_lo, v_la16);
		const __m128i d_hi = _mm_sub_epi16(a_hi, v_la16);

		const __m128i s0 = cvttps_epi32_sse41(_mm_add_ps(_mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepi16_epi32(d_lo)), v_f), v_half));
		const __m128i s1 = cvttps_epi32_sse41(_mm_add_ps(_mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepi16_epi32(_mm_srli_si128(d_lo, 8))), v_f), v_half));
		const __m128i s2 = cvttps_epi32_sse41(_mm_add_ps(_mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepi16_epi32(d_hi)), v_f), v_half));
		const __m128i s3 = cvttps_epi32_sse41(_mm_add_ps(_mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepi16_epi32(_mm_srli_si128(d_hi, 8))), v_f), v_half));

		const __m128i w16 = _mm_min_epu8(
			_mm_packus_epi16(_mm_packs_epi32(s0, s1), _mm_packs_epi32(s2, s3)),
			_mm_set1_epi8((char)MAX_W));
		_mm_storeu_si128(reinterpret_cast<__m128i*>(pWeights1), w16);

		if (!CALC_SSE)
			return 0;

		const __m128i w64 = _mm_shuffle_epi8(bc7f_weight_tab_sse41(MAX_W + 1), w16);
		const __m128i w_lo = _mm_unpacklo_epi8(w64, v_zero);
		const __m128i w_hi = _mm_unpackhi_epi8(w64, v_zero);
		const __m128i v_32 = _mm_set1_epi16(32);
		const __m128i v_da16 = _mm_set1_epi16((short)da);

		const __m128i ea_lo = _mm_sub_epi16(a_lo, _mm_add_epi16(v_la16, _mm_srai_epi16(_mm_add_epi16(_mm_mullo_epi16(w_lo, v_da16), v_32), 6)));
		const __m128i ea_hi = _mm_sub_epi16(a_hi, _mm_add_epi16(v_la16, _mm_srai_epi16(_mm_add_epi16(_mm_mullo_epi16(w_hi, v_da16), v_32), 6)));
		return (uint32_t)bc7f_hsum_epi32_sse41(_mm_add_epi32(_mm_madd_epi16(ea_lo, ea_lo), _mm_madd_epi16(ea_hi, ea_hi)));
	}

	static BASISU_FORCE_INLINE bool compute_ls_endpoints_1D_16_sse41(
		const uint8_t* pWeights, uint32_t num_weights,
		float& xl, float& xh,
		const color_rgba* pColors, uint32_t comp_index,
		float t_r)
	{
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_LS1D_16);
		const __m128i zero = _mm_setzero_si128();
		const __m128i v_sels = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeights));
		const __m128i v_W = _mm_shuffle_epi8(bc7f_weight_tab_sse41(num_weights), v_sels);

		const int S1 = bc7f_sum_u8_16_sse41(v_W);
		const __m128i w_lo = _mm_unpacklo_epi8(v_W, zero);
		const __m128i w_hi = _mm_unpackhi_epi8(v_W, zero);
		const int S2 = bc7f_hsum_epi32_sse41(_mm_add_epi32(_mm_madd_epi16(w_lo, w_lo), _mm_madd_epi16(w_hi, w_hi)));

		const float z00 = (float)S2 * (1.0f / 4096.0f);
		const float z10 = (float)(64 * S1 - S2) * (1.0f / 4096.0f);
		const float z11 = (float)(65536 - 128 * S1 + S2) * (1.0f / 4096.0f);

		const float z01 = z10;
		float det = z00 * z11 - z01 * z10;
		if (fabsf(det) < 1e-8f)
			return false;

		const char ci = (char)comp_index;
		const __m128i shuf_c = _mm_setr_epi8(ci, (char)(ci + 4), (char)(ci + 8), (char)(ci + 12), -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
		const __m128i c0 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pColors + 0)), shuf_c);
		const __m128i c1 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pColors + 4)), shuf_c);
		const __m128i c2 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pColors + 8)), shuf_c);
		const __m128i c3 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pColors + 12)), shuf_c);
		const __m128i c8 = _mm_unpacklo_epi64(_mm_unpacklo_epi32(c0, c1), _mm_unpacklo_epi32(c2, c3));

		const int sum_Wc = bc7f_hsum_epi32_sse41(_mm_add_epi32(_mm_madd_epi16(w_lo, _mm_unpacklo_epi8(c8, zero)), _mm_madd_epi16(w_hi, _mm_unpackhi_epi8(c8, zero))));
		const float q00_r = (float)sum_Wc * (1.0f / 64.0f);
		const float q10_r = t_r - q00_r;

		det = 1.0f / det;
		const float iz00 = z11 * det;
		const float iz01 = -z01 * det;
		const float iz10 = -z10 * det;
		const float iz11 = z00 * det;

		xh = basisu::clamp(iz00 * q00_r + iz01 * q10_r, 0.0f, 255.0f);
		xl = basisu::clamp(iz10 * q00_r + iz11 * q10_r, 0.0f, 255.0f);

		return true;
	}

	static BASISU_FORCE_INLINE __m128 bc7f_clamp_0_255_ps_sse41(__m128 v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		// Emscripten's compat <xmmintrin.h> emulates _mm_min_ps/_mm_max_ps via f32x4.lt/gt + v128.bitselect (2 ops each).
		// Use native 1-op f32x4.pmax/pmin directly: pmax(a, b) = (a < b ? b : a), pmin(a, b) = (b < a ? b : a).
		return (__m128)wasm_f32x4_pmin(
			wasm_f32x4_const_splat(255.0f),
			wasm_f32x4_pmax(wasm_f32x4_const_splat(0.0f), (v128_t)v));
#else
		return _mm_min_ps(_mm_max_ps(v, _mm_setzero_ps()), _mm_set1_ps(255.0f));
#endif
	}

	template<bool OutputZ>
	static BASISU_FORCE_INLINE bool compute_ls_endpoints_3D_16_sse41(
		const uint8_t* pWeights, uint32_t num_weights,
		vec4F& xl, vec4F& xh,
		const color_rgba* pColors,
		float t_r, float t_g, float t_b,
		float* pZ00, float* pZ10, float* pZ11,
		vec4F* pUnclamped_xl, vec4F* pUnclamped_xh)
	{
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_LS3D_16);
		const __m128i zero = _mm_setzero_si128();
		const __m128i v_sels = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeights));
		const __m128i v_W = _mm_shuffle_epi8(bc7f_weight_tab_sse41(num_weights), v_sels);

		const int S1 = bc7f_sum_u8_16_sse41(v_W);
		const __m128i w_lo = _mm_unpacklo_epi8(v_W, zero);
		const __m128i w_hi = _mm_unpackhi_epi8(v_W, zero);
		const int S2 = bc7f_hsum_epi32_sse41(_mm_add_epi32(_mm_madd_epi16(w_lo, w_lo), _mm_madd_epi16(w_hi, w_hi)));

		// Every BC7 weight is an exact dyadic rational W/64, so all sums over 16 pixels fit
		// exactly in IEEE-754 float (< 2^19 << 2^24) and match scalar summation bit-for-bit.
		const float z00 = (float)S2 * (1.0f / 4096.0f);
		const float z10 = (float)(64 * S1 - S2) * (1.0f / 4096.0f);
		const float z11 = (float)(65536 - 128 * S1 + S2) * (1.0f / 4096.0f);

		const float z01 = z10;
		float det = z00 * z11 - z01 * z10;
		if (fabsf(det) < 1e-8f)
			return false;

		__m128i r8, g8, b8, a8;
		bc7f_deinterleave_rgba16_sse41(pColors, r8, g8, b8, a8);

		const __m128i sr = _mm_add_epi32(_mm_madd_epi16(w_lo, _mm_unpacklo_epi8(r8, zero)), _mm_madd_epi16(w_hi, _mm_unpackhi_epi8(r8, zero)));
		const __m128i sg = _mm_add_epi32(_mm_madd_epi16(w_lo, _mm_unpacklo_epi8(g8, zero)), _mm_madd_epi16(w_hi, _mm_unpackhi_epi8(g8, zero)));
		const __m128i sb = _mm_add_epi32(_mm_madd_epi16(w_lo, _mm_unpacklo_epi8(b8, zero)), _mm_madd_epi16(w_hi, _mm_unpackhi_epi8(b8, zero)));
		const __m128i sum_wrgb = bc7f_hsum4_epi32_sse41(sr, sg, sb, zero);

		const __m128 v_t   = _mm_setr_ps(t_r, t_g, t_b, 0.0f);
		const __m128 v_q00 = _mm_mul_ps(_mm_cvtepi32_ps(sum_wrgb), _mm_set1_ps(1.0f / 64.0f));
		const __m128 v_q10 = _mm_sub_ps(v_t, v_q00);

		det = 1.0f / det;
		const __m128 v_iz00 = _mm_set1_ps(z11 * det);
		const __m128 v_iz01 = _mm_set1_ps(-z10 * det); // z01 == z10, so iz01 == iz10
		const __m128 v_iz11 = _mm_set1_ps(z00 * det);

		const __m128 h = _mm_add_ps(_mm_mul_ps(v_iz00, v_q00), _mm_mul_ps(v_iz01, v_q10));
		const __m128 l = _mm_add_ps(_mm_mul_ps(v_iz01, v_q00), _mm_mul_ps(v_iz11, v_q10));

		if (OutputZ)
		{
			*pZ00 = z00; *pZ10 = z10; *pZ11 = z11;
			_mm_storeu_ps(pUnclamped_xh->c, h);
			_mm_storeu_ps(pUnclamped_xl->c, l);
		}
		_mm_storeu_ps(xh.c, bc7f_clamp_0_255_ps_sse41(h));
		_mm_storeu_ps(xl.c, bc7f_clamp_0_255_ps_sse41(l));

		return true;
	}

	static BASISU_FORCE_INLINE bool compute_ls_endpoints_4D_16_sse41(
		const uint8_t* pWeights, uint32_t num_weights,
		vec4F& xl, vec4F& xh,
		const color_rgba* pColors,
		float t_r, float t_g, float t_b, float t_a)
	{
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_LS4D_16);
		const __m128i zero = _mm_setzero_si128();
		const __m128i v_sels = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeights));
		const __m128i v_W = _mm_shuffle_epi8(bc7f_weight_tab_sse41(num_weights), v_sels);

		const int S1 = bc7f_sum_u8_16_sse41(v_W);
		const __m128i w_lo = _mm_unpacklo_epi8(v_W, zero);
		const __m128i w_hi = _mm_unpackhi_epi8(v_W, zero);
		const int S2 = bc7f_hsum_epi32_sse41(_mm_add_epi32(_mm_madd_epi16(w_lo, w_lo), _mm_madd_epi16(w_hi, w_hi)));

		const float z00 = (float)S2 * (1.0f / 4096.0f);
		const float z10 = (float)(64 * S1 - S2) * (1.0f / 4096.0f);
		const float z11 = (float)(65536 - 128 * S1 + S2) * (1.0f / 4096.0f);

		const float z01 = z10;
		float det = z00 * z11 - z01 * z10;
		if (fabsf(det) < 1e-8f)
			return false;

		__m128i r8, g8, b8, a8;
		bc7f_deinterleave_rgba16_sse41(pColors, r8, g8, b8, a8);

		const __m128i sr = _mm_add_epi32(_mm_madd_epi16(w_lo, _mm_unpacklo_epi8(r8, zero)), _mm_madd_epi16(w_hi, _mm_unpackhi_epi8(r8, zero)));
		const __m128i sg = _mm_add_epi32(_mm_madd_epi16(w_lo, _mm_unpacklo_epi8(g8, zero)), _mm_madd_epi16(w_hi, _mm_unpackhi_epi8(g8, zero)));
		const __m128i sb = _mm_add_epi32(_mm_madd_epi16(w_lo, _mm_unpacklo_epi8(b8, zero)), _mm_madd_epi16(w_hi, _mm_unpackhi_epi8(b8, zero)));
		const __m128i sa = _mm_add_epi32(_mm_madd_epi16(w_lo, _mm_unpacklo_epi8(a8, zero)), _mm_madd_epi16(w_hi, _mm_unpackhi_epi8(a8, zero)));
		const __m128i sum_wrgba = bc7f_hsum4_epi32_sse41(sr, sg, sb, sa);

		const __m128 v_t   = _mm_setr_ps(t_r, t_g, t_b, t_a);
		const __m128 v_q00 = _mm_mul_ps(_mm_cvtepi32_ps(sum_wrgba), _mm_set1_ps(1.0f / 64.0f));
		const __m128 v_q10 = _mm_sub_ps(v_t, v_q00);

		det = 1.0f / det;
		const __m128 v_iz00 = _mm_set1_ps(z11 * det);
		const __m128 v_iz01 = _mm_set1_ps(-z10 * det); // z01 == z10, so iz01 == iz10
		const __m128 v_iz11 = _mm_set1_ps(z00 * det);

		const __m128 h = _mm_add_ps(_mm_mul_ps(v_iz00, v_q00), _mm_mul_ps(v_iz01, v_q10));
		const __m128 l = _mm_add_ps(_mm_mul_ps(v_iz01, v_q00), _mm_mul_ps(v_iz11, v_q10));

		_mm_storeu_ps(xh.c, bc7f_clamp_0_255_ps_sse41(h));
		_mm_storeu_ps(xl.c, bc7f_clamp_0_255_ps_sse41(l));

		return true;
	}
