// basisu_etc1f_sse41.inl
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
// 100% first-party, 100% bit-exact SSE 4.1 / WASM SIMD128 kernels for Z_231_T8 etc1f
// (pack_etc1, pack_etc1_grayscale, pack_etc1_solid, pack_etc1_solid_subblocks,
// pack_etc1_grayscale_solid_subblocks).
// Included ONCE from basisu_transcoder.cpp inside namespace basist::etc1f under
// #if BASISD_TRANSCODER_SSE && !BASISD_IS_BIG_ENDIAN.

	static BASISU_FORCE_INLINE __m128i etc1f_load16_sse41(const void* p)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_v128_load(p);
#else
		return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
#endif
	}

	static BASISU_FORCE_INLINE bool etc1f_is_zero_sse41(__m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return !wasm_v128_any_true((v128_t)v);
#else
		return _mm_testz_si128(v, v) != 0;
#endif
	}

	static BASISU_FORCE_INLINE __m128i etc1f_zext_lo_u8_u16_sse41(__m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_u16x8_extend_low_u8x16((v128_t)v);
#else
		return _mm_cvtepu8_epi16(v);
#endif
	}

	static BASISU_FORCE_INLINE __m128i etc1f_zext_hi_u8_u16_sse41(__m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_u16x8_extend_high_u8x16((v128_t)v);
#else
		return _mm_unpackhi_epi8(v, _mm_setzero_si128());
#endif
	}

	static BASISU_FORCE_INLINE __m128i etc1f_swizzle_safe_sse41(__m128i tbl, __m128i idx)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		// Caller guarantees all index lanes are in [0, 15].
		return (__m128i)wasm_i8x16_swizzle((v128_t)tbl, (v128_t)idx);
#else
		return _mm_shuffle_epi8(tbl, idx);
#endif
	}

	static BASISU_FORCE_INLINE uint32_t etc1f_hmin_u16_sse41(__m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		v128_t m = (v128_t)v;
		m = wasm_u16x8_min(m, wasm_i16x8_shuffle(m, m, 4, 5, 6, 7, 0, 1, 2, 3));
		m = wasm_u16x8_min(m, wasm_i16x8_shuffle(m, m, 2, 3, 0, 1, 2, 3, 0, 1));
		m = wasm_u16x8_min(m, wasm_i16x8_shuffle(m, m, 1, 0, 1, 0, 1, 0, 1, 0));
		return (uint32_t)wasm_u16x8_extract_lane(m, 0);
#else
		return (uint32_t)(_mm_cvtsi128_si32(_mm_minpos_epu16(v)) & 0xFFFF);
#endif
	}

	static BASISU_FORCE_INLINE uint32_t etc1f_hsum_epi32_sse41(__m128i v)
	{
		__m128i s = _mm_add_epi32(v, _mm_shuffle_epi32(v, _MM_SHUFFLE(1, 0, 3, 2)));
		s = _mm_add_epi32(s, _mm_shuffle_epi32(s, _MM_SHUFFLE(2, 3, 0, 1)));
		return (uint32_t)_mm_cvtsi128_si32(s);
	}

	static BASISU_FORCE_INLINE __m128i etc1f_avg_epu16_sse41(__m128i a, __m128i b)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_u16x8_avgr((v128_t)a, (v128_t)b);
#else
		return _mm_avg_epu16(a, b);
#endif
	}

	static BASISU_FORCE_INLINE __m128 etc1f_ceil_ps_sse41(__m128 v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128)wasm_f32x4_ceil((v128_t)v);
#else
		return _mm_ceil_ps(v);
#endif
	}

	static BASISU_FORCE_INLINE uint32_t etc1f_movemask_epi8_sse41(__m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (uint32_t)wasm_i8x16_bitmask((v128_t)v);
#else
		return (uint32_t)_mm_movemask_epi8(v);
#endif
	}

	// Sums low 8 unsigned bytes into out_lo and high 8 unsigned bytes into out_hi.
	static BASISU_FORCE_INLINE void etc1f_sum_halves_u8_sse41(__m128i v, int& out_lo, int& out_hi)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		const v128_t s16 = wasm_u16x8_extadd_pairwise_u8x16((v128_t)v);
		const v128_t s32 = wasm_u32x4_extadd_pairwise_u16x8(s16);
		out_lo = (int)(wasm_u32x4_extract_lane(s32, 0) + wasm_u32x4_extract_lane(s32, 1));
		out_hi = (int)(wasm_u32x4_extract_lane(s32, 2) + wasm_u32x4_extract_lane(s32, 3));
#else
		const __m128i s = _mm_sad_epu8(v, _mm_setzero_si128());
		out_lo = _mm_cvtsi128_si32(s);
		out_hi = _mm_extract_epi32(s, 2);
#endif
	}

	// Computes unsigned min/max independently over bytes [0..7] and bytes [8..15].
	static BASISU_FORCE_INLINE void etc1f_minmax_halves_u8_sse41(__m128i v, int& min0, int& max0, int& min1, int& max1)
	{
		__m128i mn = _mm_min_epu8(v, _mm_srli_epi64(v, 32));
		__m128i mx = _mm_max_epu8(v, _mm_srli_epi64(v, 32));
		mn = _mm_min_epu8(mn, _mm_srli_epi64(mn, 16));
		mx = _mm_max_epu8(mx, _mm_srli_epi64(mx, 16));
		mn = _mm_min_epu8(mn, _mm_srli_epi64(mn, 8));
		mx = _mm_max_epu8(mx, _mm_srli_epi64(mx, 8));
		min0 = _mm_cvtsi128_si32(mn) & 0xFF;
		max0 = _mm_cvtsi128_si32(mx) & 0xFF;
		min1 = _mm_extract_epi8(mn, 8);
		max1 = _mm_extract_epi8(mx, 8);
	}

	// Converts row-pair sums p_lo = [Q00_r0, Q01_r0, Q00_r1, Q01_r1] and
	// p_hi = [Q10_r2, Q11_r2, Q10_r3, Q11_r3] into [LEFT, RIGHT, TOP, BOT].
	static BASISU_FORCE_INLINE __m128i etc1f_quad_to_hv_epi32_sse41(__m128i p_lo, __m128i p_hi)
	{
		const __m128i q = _mm_add_epi32(_mm_unpacklo_epi64(p_lo, p_hi), _mm_unpackhi_epi64(p_lo, p_hi));
		const __m128i a = _mm_shuffle_epi32(q, _MM_SHUFFLE(2, 0, 1, 0));
		const __m128i b = _mm_shuffle_epi32(q, _MM_SHUFFLE(3, 1, 3, 2));
		return _mm_add_epi32(a, b);
	}

	// Exact 4-lane IEEE-754 binary32 fast_stddev_bucket: div -> mul(9.0f) -> ceil -> trunc_i32 -> -1 -> clamp(0, 7).
	static BASISU_FORCE_INLINE __m128i etc1f_stddev_buckets4_sse41(__m128 v_sdy, __m128i v_hs_i32)
	{
		const __m128 v_hs = _mm_cvtepi32_ps(_mm_max_epi32(v_hs_i32, _mm_set1_epi32(1)));
		const __m128 v_scaled = _mm_mul_ps(_mm_div_ps(v_sdy, v_hs), _mm_set1_ps(9.0f));
		__m128i v_sd = _mm_sub_epi32(cvttps_epi32_sse41(etc1f_ceil_ps_sse41(v_scaled)), _mm_set1_epi32(1));
		return _mm_min_epi32(_mm_max_epi32(v_sd, _mm_setzero_si128()), _mm_set1_epi32(7));
	}

	// Computes 16-pixel ETC1 l/h bitmasks from row-major 16-byte masks (0x00 / 0xFF) and stores pBlock[4..7].
	static BASISU_FORCE_INLINE void etc1f_transpose_and_store_sels_sse41(uint8_t* pBlock, __m128i m0, __m128i m1, __m128i m2)
	{
		const __m128i k_trans = _mm_setr_epi8(0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
		const __m128i h_bytes = etc1f_swizzle_safe_sse41(m1, k_trans);
		const __m128i l_bytes = etc1f_swizzle_safe_sse41(_mm_cmpeq_epi8(m0, m2), k_trans);

		const uint32_t h_bitmask = etc1f_movemask_epi8_sse41(h_bytes);
		const uint32_t l_bitmask = etc1f_movemask_epi8_sse41(l_bytes);

		pBlock[4] = (uint8_t)(h_bitmask >> 8);
		pBlock[5] = (uint8_t)(h_bitmask);
		pBlock[6] = (uint8_t)(l_bitmask >> 8);
		pBlock[7] = (uint8_t)(l_bitmask);
	}

	// Spreads 4 bits [b3 b2 b1 b0] to nibbles [b3 0 0 0 b2 0 0 0 b1 0 0 0 b0] for flip=1 ETC1 bitmask assembly.
	static const uint16_t s_etc1f_spread4_sse41[16] = {
		0x0000, 0x0001, 0x0010, 0x0011, 0x0100, 0x0101, 0x0110, 0x0111,
		0x1000, 0x1001, 0x1010, 0x1011, 0x1100, 0x1101, 0x1110, 0x1111
	};

	static BASISU_FORCE_INLINE uint16_t etc1f_sub_mask8_to_etc1_sse41(uint32_t mask8, uint32_t flip, uint32_t subblock)
	{
		if (flip)
			return (uint16_t)((s_etc1f_spread4_sse41[mask8 & 15U] | (s_etc1f_spread4_sse41[mask8 >> 4] << 1)) << (subblock * 2U));
		return (uint16_t)(mask8 << (subblock * 8U));
	}

	// Branchless 8-lane correlated RGB555 rounding (100% bit-exact with scalar corr_round_555).
	static BASISU_FORCE_INLINE void etc1f_corr_round_555_sse41(int R, int G, int B, int& qR, int& qG, int& qB)
	{
		// Exact floor((x * 31) / 255) for all x in [0, 255]: (x * 7968) >> 16.
		const int rL = (R * 7968) >> 16;
		const int gL = (G * 7968) >> 16;
		const int bL = (B * 7968) >> 16;
		const int rH = (rL < 31) ? (rL + 1) : 31;
		const int gH = (gL < 31) ? (gL + 1) : 31;
		const int bH = (bL < 31) ? (bL + 1) : 31;

		const int eR0 = R - ((rL << 3) | (rL >> 2)), eR1 = R - ((rH << 3) | (rH >> 2));
		const int eG0 = G - ((gL << 3) | (gL >> 2)), eG1 = G - ((gH << 3) | (gH >> 2));
		const int eB0 = B - ((bL << 3) | (bL >> 2)), eB1 = B - ((bH << 3) | (bH >> 2));

		const uint32_t r01 = ((uint32_t)(uint16_t)eR0) | (((uint32_t)(uint16_t)eR1) << 16);
		const uint32_t g00 = ((uint32_t)(uint16_t)eG0) * 0x00010001U;
		const uint32_t g11 = ((uint32_t)(uint16_t)eG1) * 0x00010001U;
		const uint32_t b00 = ((uint32_t)(uint16_t)eB0) * 0x00010001U;
		const uint32_t b11 = ((uint32_t)(uint16_t)eB1) * 0x00010001U;

		const __m128i vR = _mm_set1_epi32((int)r01);
		const __m128i vG = _mm_setr_epi32((int)g00, (int)g11, (int)g00, (int)g11);
		const __m128i vB = _mm_setr_epi32((int)b00, (int)b00, (int)b11, (int)b11);

		const __m128i dRG = _mm_sub_epi16(vR, vG);
		const __m128i dGB = _mm_sub_epi16(vG, vB);
		const __m128i dBR = _mm_sub_epi16(vB, vR);
		const __m128i vJ = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(dRG, dRG), _mm_mullo_epi16(dGB, dGB)), _mm_mullo_epi16(dBR, dBR));

#if BASISD_TRANSCODER_WASM_SIMD
		// Max J = 512 -> (512 << 3) | 7 = 4103 <= 65535.
		const __m128i key = _mm_or_si128(_mm_slli_epi16(vJ, 3), _mm_setr_epi16(0, 1, 2, 3, 4, 5, 6, 7));
		const uint32_t best_m = etc1f_hmin_u16_sse41(key) & 7U;
#else
		const uint32_t best_m = (uint32_t)_mm_extract_epi16(_mm_minpos_epu16(vJ), 1);
#endif
		qR = (best_m & 1U) ? rH : rL;
		qG = (best_m & 2U) ? gH : gL;
		qB = (best_m & 4U) ? bH : bL;
	}

	// Branchless 8-lane correlated RGB444 rounding (100% bit-exact with scalar corr_round_444).
	static BASISU_FORCE_INLINE void etc1f_corr_round_444_sse41(int R, int G, int B, int& qR, int& qG, int& qB)
	{
		// Exact floor((x * 15) / 255) for all x in [0, 255]: (x * 3856) >> 16.
		const int rL = (R * 3856) >> 16;
		const int gL = (G * 3856) >> 16;
		const int bL = (B * 3856) >> 16;
		const int rH = (rL < 15) ? (rL + 1) : 15;
		const int gH = (gL < 15) ? (gL + 1) : 15;
		const int bH = (bL < 15) ? (bL + 1) : 15;

		const int eR0 = R - ((rL << 4) | rL), eR1 = R - ((rH << 4) | rH);
		const int eG0 = G - ((gL << 4) | gL), eG1 = G - ((gH << 4) | gH);
		const int eB0 = B - ((bL << 4) | bL), eB1 = B - ((bH << 4) | bH);

		const uint32_t r01 = ((uint32_t)(uint16_t)eR0) | (((uint32_t)(uint16_t)eR1) << 16);
		const uint32_t g00 = ((uint32_t)(uint16_t)eG0) * 0x00010001U;
		const uint32_t g11 = ((uint32_t)(uint16_t)eG1) * 0x00010001U;
		const uint32_t b00 = ((uint32_t)(uint16_t)eB0) * 0x00010001U;
		const uint32_t b11 = ((uint32_t)(uint16_t)eB1) * 0x00010001U;

		const __m128i vR = _mm_set1_epi32((int)r01);
		const __m128i vG = _mm_setr_epi32((int)g00, (int)g11, (int)g00, (int)g11);
		const __m128i vB = _mm_setr_epi32((int)b00, (int)b00, (int)b11, (int)b11);

		const __m128i dRG = _mm_sub_epi16(vR, vG);
		const __m128i dGB = _mm_sub_epi16(vG, vB);
		const __m128i dBR = _mm_sub_epi16(vB, vR);
		const __m128i vJ = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(dRG, dRG), _mm_mullo_epi16(dGB, dGB)), _mm_mullo_epi16(dBR, dBR));

#if BASISD_TRANSCODER_WASM_SIMD
		// Max J = 2178 -> (2178 << 3) | 7 = 17431 <= 65535.
		const __m128i key = _mm_or_si128(_mm_slli_epi16(vJ, 3), _mm_setr_epi16(0, 1, 2, 3, 4, 5, 6, 7));
		const uint32_t best_m = etc1f_hmin_u16_sse41(key) & 7U;
#else
		const uint32_t best_m = (uint32_t)_mm_extract_epi16(_mm_minpos_epu16(vJ), 1);
#endif
		qR = (best_m & 1U) ? rH : rL;
		qG = (best_m & 2U) ? gH : gL;
		qB = (best_m & 4U) ? bH : bL;
	}

	// Branchless 8-lane luma-penalized correlated RGB555 rounding (4*J + S^2; 100% bit-exact with scalar corr_round_555_luma).
	static BASISU_FORCE_INLINE void etc1f_corr_round_555_luma_sse41(int R, int G, int B, int& qR, int& qG, int& qB)
	{
		const int rL = (R * 7968) >> 16;
		const int gL = (G * 7968) >> 16;
		const int bL = (B * 7968) >> 16;
		const int rH = (rL < 31) ? (rL + 1) : 31;
		const int gH = (gL < 31) ? (gL + 1) : 31;
		const int bH = (bL < 31) ? (bL + 1) : 31;

		const int eR0 = R - ((rL << 3) | (rL >> 2)), eR1 = R - ((rH << 3) | (rH >> 2));
		const int eG0 = G - ((gL << 3) | (gL >> 2)), eG1 = G - ((gH << 3) | (gH >> 2));
		const int eB0 = B - ((bL << 3) | (bL >> 2)), eB1 = B - ((bH << 3) | (bH >> 2));

		const uint32_t r01 = ((uint32_t)(uint16_t)eR0) | (((uint32_t)(uint16_t)eR1) << 16);
		const uint32_t g00 = ((uint32_t)(uint16_t)eG0) * 0x00010001U;
		const uint32_t g11 = ((uint32_t)(uint16_t)eG1) * 0x00010001U;
		const uint32_t b00 = ((uint32_t)(uint16_t)eB0) * 0x00010001U;
		const uint32_t b11 = ((uint32_t)(uint16_t)eB1) * 0x00010001U;

		const __m128i vR = _mm_set1_epi32((int)r01);
		const __m128i vG = _mm_setr_epi32((int)g00, (int)g11, (int)g00, (int)g11);
		const __m128i vB = _mm_setr_epi32((int)b00, (int)b00, (int)b11, (int)b11);

		const __m128i dRG = _mm_sub_epi16(vR, vG);
		const __m128i dGB = _mm_sub_epi16(vG, vB);
		const __m128i dBR = _mm_sub_epi16(vB, vR);
		const __m128i vJ = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(dRG, dRG), _mm_mullo_epi16(dGB, dGB)), _mm_mullo_epi16(dBR, dBR));
		const __m128i vS = _mm_add_epi16(_mm_add_epi16(vR, vG), vB);
		// Max 4*J + S^2 = 2112 -> (2112 << 3) | 7 = 16903 <= 65535.
		const __m128i vCost = _mm_add_epi16(_mm_slli_epi16(vJ, 2), _mm_mullo_epi16(vS, vS));

#if BASISD_TRANSCODER_WASM_SIMD
		const __m128i key = _mm_or_si128(_mm_slli_epi16(vCost, 3), _mm_setr_epi16(0, 1, 2, 3, 4, 5, 6, 7));
		const uint32_t best_m = etc1f_hmin_u16_sse41(key) & 7U;
#else
		const uint32_t best_m = (uint32_t)_mm_extract_epi16(_mm_minpos_epu16(vCost), 1);
#endif
		qR = (best_m & 1U) ? rH : rL;
		qG = (best_m & 2U) ? gH : gL;
		qB = (best_m & 4U) ? bH : bL;
	}

	// Branchless 8-lane luma-penalized correlated RGB444 rounding (4*J + S^2; 100% bit-exact with scalar corr_round_444_luma).
	static BASISU_FORCE_INLINE void etc1f_corr_round_444_luma_sse41(int R, int G, int B, int& qR, int& qG, int& qB)
	{
		const int rL = (R * 3856) >> 16;
		const int gL = (G * 3856) >> 16;
		const int bL = (B * 3856) >> 16;
		const int rH = (rL < 15) ? (rL + 1) : 15;
		const int gH = (gL < 15) ? (gL + 1) : 15;
		const int bH = (bL < 15) ? (bL + 1) : 15;

		const int eR0 = R - ((rL << 4) | rL), eR1 = R - ((rH << 4) | rH);
		const int eG0 = G - ((gL << 4) | gL), eG1 = G - ((gH << 4) | gH);
		const int eB0 = B - ((bL << 4) | bL), eB1 = B - ((bH << 4) | bH);

		const uint32_t r01 = ((uint32_t)(uint16_t)eR0) | (((uint32_t)(uint16_t)eR1) << 16);
		const uint32_t g00 = ((uint32_t)(uint16_t)eG0) * 0x00010001U;
		const uint32_t g11 = ((uint32_t)(uint16_t)eG1) * 0x00010001U;
		const uint32_t b00 = ((uint32_t)(uint16_t)eB0) * 0x00010001U;
		const uint32_t b11 = ((uint32_t)(uint16_t)eB1) * 0x00010001U;

		const __m128i vR = _mm_set1_epi32((int)r01);
		const __m128i vG = _mm_setr_epi32((int)g00, (int)g11, (int)g00, (int)g11);
		const __m128i vB = _mm_setr_epi32((int)b00, (int)b00, (int)b11, (int)b11);

		const __m128i dRG = _mm_sub_epi16(vR, vG);
		const __m128i dGB = _mm_sub_epi16(vG, vB);
		const __m128i dBR = _mm_sub_epi16(vB, vR);
		const __m128i vJ = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(dRG, dRG), _mm_mullo_epi16(dGB, dGB)), _mm_mullo_epi16(dBR, dBR));
		const __m128i vS = _mm_add_epi16(_mm_add_epi16(vR, vG), vB);
		// Max 4*J + S^2 = 9036 (fits in int16/uint16, but (9036 << 3) > 65535, so widen to u32 on WASM!).
		const __m128i vCost = _mm_add_epi16(_mm_slli_epi16(vJ, 2), _mm_mullo_epi16(vS, vS));

#if BASISD_TRANSCODER_WASM_SIMD
		const v128_t k_lo = wasm_v128_or(wasm_i32x4_shl(wasm_u32x4_extend_low_u16x8((v128_t)vCost), 3), wasm_i32x4_const(0, 1, 2, 3));
		const v128_t k_hi = wasm_v128_or(wasm_i32x4_shl(wasm_u32x4_extend_high_u16x8((v128_t)vCost), 3), wasm_i32x4_const(4, 5, 6, 7));
		v128_t m = wasm_u32x4_min(k_lo, k_hi);
		m = wasm_u32x4_min(m, wasm_i32x4_shuffle(m, m, 2, 3, 0, 1));
		m = wasm_u32x4_min(m, wasm_i32x4_shuffle(m, m, 1, 0, 1, 0));
		const uint32_t best_m = (uint32_t)wasm_u32x4_extract_lane(m, 0) & 7U;
#else
		const uint32_t best_m = (uint32_t)_mm_extract_epi16(_mm_minpos_epu16(vCost), 1);
#endif
		qR = (best_m & 1U) ? rH : rL;
		qG = (best_m & 2U) ? gH : gL;
		qB = (best_m & 4U) ? bH : bL;
	}

	// Helper: computes weighted RGB error (2*eR + 4*eG + eB) for 16 (mod, sel) entries as 2 x uint16x8.
	static BASISU_FORCE_INLINE void etc1f_solid_weighted_err16_sse41(
		const uint8_t* pR, const uint8_t* pG, const uint8_t* pB,
		__m128i& out_lo, __m128i& out_hi)
	{
		const __m128i r8 = etc1f_load16_sse41(pR);
		const __m128i g8 = etc1f_load16_sse41(pG);
		const __m128i b8 = etc1f_load16_sse41(pB);

		const __m128i r_lo = etc1f_zext_lo_u8_u16_sse41(r8);
		const __m128i g_lo = etc1f_zext_lo_u8_u16_sse41(g8);
		const __m128i b_lo = etc1f_zext_lo_u8_u16_sse41(b8);
		out_lo = _mm_add_epi16(_mm_add_epi16(_mm_slli_epi16(r_lo, 1), _mm_slli_epi16(g_lo, 2)), b_lo);

		const __m128i r_hi = etc1f_zext_hi_u8_u16_sse41(r8);
		const __m128i g_hi = etc1f_zext_hi_u8_u16_sse41(g8);
		const __m128i b_hi = etc1f_zext_hi_u8_u16_sse41(b8);
		out_hi = _mm_add_epi16(_mm_add_epi16(_mm_slli_epi16(r_hi, 1), _mm_slli_epi16(g_hi, 2)), b_hi);
	}

	static BASISD_ETC1F_NOINLINE void pack_etc1_solid_search_sse41(uint8_t* pBlock, uint32_t r8, uint32_t g8, uint32_t b8, uint32_t rgb_key, pack_etc1_etc2_state& state)
	{
		BASIST_ETC1F_SIMD_DISPATCH_HOOK(cETC1FSimd_PackETC1Solid);

		__m128i err5_lo, err5_hi, err4_lo, err4_hi;
		etc1f_solid_weighted_err16_sse41(&g_solid8_5_err[r8][0][0], &g_solid8_5_err[g8][0][0], &g_solid8_5_err[b8][0][0], err5_lo, err5_hi);
		etc1f_solid_weighted_err16_sse41(&g_solid8_4_err[r8][0][0], &g_solid8_4_err[g8][0][0], &g_solid8_4_err[b8][0][0], err4_lo, err4_hi);

		// Max weighted err = 7 * 255 = 1785; (1785 << 5) | 31 = 57151 <= 65535 (fits unsigned 16-bit).
		// Lower 5 bits encode (k << 1) | is_4, preserving exact scalar tie-break order.
		const __m128i k5_lo = _mm_or_si128(_mm_slli_epi16(err5_lo, 5), _mm_setr_epi16(0, 2, 4, 6, 8, 10, 12, 14));
		const __m128i k5_hi = _mm_or_si128(_mm_slli_epi16(err5_hi, 5), _mm_setr_epi16(16, 18, 20, 22, 24, 26, 28, 30));
		const __m128i k4_lo = _mm_or_si128(_mm_slli_epi16(err4_lo, 5), _mm_setr_epi16(1, 3, 5, 7, 9, 11, 13, 15));
		const __m128i k4_hi = _mm_or_si128(_mm_slli_epi16(err4_hi, 5), _mm_setr_epi16(17, 19, 21, 23, 25, 27, 29, 31));

		const __m128i best_v = _mm_min_epu16(_mm_min_epu16(k5_lo, k5_hi), _mm_min_epu16(k4_lo, k4_hi));
		const uint32_t best_key = etc1f_hmin_u16_sse41(best_v);
		const uint32_t best4_flag = best_key & 1U;
		const uint32_t best_k = (best_key >> 1) & 15U;
		const uint32_t best_mod = best_k >> 2;
		const uint32_t best_sel = best_k & 3U;

		if (best4_flag)
		{
			const uint32_t best_base_r4 = g_solid8_4_base[r8][best_mod][best_sel];
			const uint32_t best_base_g4 = g_solid8_4_base[g8][best_mod][best_sel];
			const uint32_t best_base_b4 = g_solid8_4_base[b8][best_mod][best_sel];

			pBlock[0] = (uint8_t)(best_base_r4 | (best_base_r4 << 4));
			pBlock[1] = (uint8_t)(best_base_g4 | (best_base_g4 << 4));
			pBlock[2] = (uint8_t)(best_base_b4 | (best_base_b4 << 4));
		}
		else
		{
			pBlock[0] = (uint8_t)(g_solid8_5_base[r8][best_mod][best_sel] << 3);
			pBlock[1] = (uint8_t)(g_solid8_5_base[g8][best_mod][best_sel] << 3);
			pBlock[2] = (uint8_t)(g_solid8_5_base[b8][best_mod][best_sel] << 3);
		}

		const uint32_t diff = (best4_flag == 0);
		pBlock[3] = (uint8_t)((diff << 1) | (best_mod << 5) | (best_mod << 2));

		const uint32_t etc1_sels = g_selector_index_to_etc1[best_sel];
		const uint8_t lb = (etc1_sels & 2) ? 0xFF : 0;
		pBlock[4] = lb;
		pBlock[5] = lb;
		const uint8_t hb = (etc1_sels & 1) ? 0xFF : 0;
		pBlock[6] = hb;
		pBlock[7] = hb;

		state.m_prev_solid_etc1_rgb = rgb_key;
		memcpy(&state.m_prev_solid_etc1_block, pBlock, sizeof(decoder_etc_block));
	}

	// Inline solid-color cache & grayscale LUT fast path (avoids call overhead on repeated solid blocks).
	static BASISU_FORCE_INLINE void pack_etc1_solid_inline_sse41(uint8_t* pBlock, uint32_t r8, uint32_t g8, uint32_t b8, pack_etc1_etc2_state& state)
	{
		if ((r8 == g8) && (r8 == b8))
		{
			memcpy(pBlock, &g_solid_grayscale_etc1_blocks[r8][0], sizeof(decoder_etc_block));
			return;
		}

		const uint32_t rgb_key = r8 | (g8 << 8) | (b8 << 16);
		if (state.m_prev_solid_etc1_rgb == rgb_key)
		{
			memcpy(pBlock, &state.m_prev_solid_etc1_block, sizeof(decoder_etc_block));
			return;
		}

		pack_etc1_solid_search_sse41(pBlock, r8, g8, b8, rgb_key, state);
	}

	static BASISD_ETC1F_NOINLINE void pack_etc1_solid_sse41(uint8_t* pBlock, const color_rgba& color, pack_etc1_etc2_state& state)
	{
		pack_etc1_solid_inline_sse41(pBlock, color[0], color[1], color[2], state);
	}

	static BASISD_ETC1F_NOINLINE void pack_etc1_solid_subblocks_sse41(uint8_t* pBlock, const color_rgba* pPixels, const color_rgba subblock_means[2], uint32_t flip)
	{
		(void)pPixels;
		BASIST_ETC1F_SIMD_DISPATCH_HOOK(cETC1FSimd_PackETC1SolidSubblocks);

		const __m128i k_lo_idx = _mm_setr_epi16(0, 1, 2, 3, 4, 5, 6, 7);
		const __m128i k_hi_idx = _mm_setr_epi16(8, 9, 10, 11, 12, 13, 14, 15);

		uint32_t best_mod5[2], best_sel5[2], best_err5[2], best_base5[2][3];
		uint32_t best_mod4[2], best_sel4[2], best_err4[2], best_base4[2][3];

		for (uint32_t t = 0; t < 2; t++)
		{
			const uint32_t r8 = subblock_means[t][0];
			const uint32_t g8 = subblock_means[t][1];
			const uint32_t b8 = subblock_means[t][2];

			__m128i e5_lo, e5_hi, e4_lo, e4_hi;
			etc1f_solid_weighted_err16_sse41(&g_solid8_5_err[r8][0][0], &g_solid8_5_err[g8][0][0], &g_solid8_5_err[b8][0][0], e5_lo, e5_hi);
			etc1f_solid_weighted_err16_sse41(&g_solid8_4_err[r8][0][0], &g_solid8_4_err[g8][0][0], &g_solid8_4_err[b8][0][0], e4_lo, e4_hi);

			const uint32_t b5 = etc1f_hmin_u16_sse41(_mm_min_epu16(_mm_or_si128(_mm_slli_epi16(e5_lo, 5), k_lo_idx), _mm_or_si128(_mm_slli_epi16(e5_hi, 5), k_hi_idx)));
			const uint32_t b4 = etc1f_hmin_u16_sse41(_mm_min_epu16(_mm_or_si128(_mm_slli_epi16(e4_lo, 5), k_lo_idx), _mm_or_si128(_mm_slli_epi16(e4_hi, 5), k_hi_idx)));

			best_mod5[t] = (b5 >> 2) & 3U;
			best_sel5[t] = b5 & 3U;
			best_err5[t] = b5 >> 5;

			best_mod4[t] = (b4 >> 2) & 3U;
			best_sel4[t] = b4 & 3U;
			best_err4[t] = b4 >> 5;

			best_base5[t][0] = g_solid8_5_base[r8][best_mod5[t]][best_sel5[t]];
			best_base5[t][1] = g_solid8_5_base[g8][best_mod5[t]][best_sel5[t]];
			best_base5[t][2] = g_solid8_5_base[b8][best_mod5[t]][best_sel5[t]];

			best_base4[t][0] = g_solid8_4_base[r8][best_mod4[t]][best_sel4[t]];
			best_base4[t][1] = g_solid8_4_base[g8][best_mod4[t]][best_sel4[t]];
			best_base4[t][2] = g_solid8_4_base[b8][best_mod4[t]][best_sel4[t]];
		}

		const uint32_t total_err4 = best_err4[0] + best_err4[1];
		const uint32_t total_err5 = best_err5[0] + best_err5[1];

		bool use_abs = (total_err4 < total_err5);
		if (!use_abs)
		{
			const int delta_r = (int)best_base5[1][0] - (int)best_base5[0][0];
			const int delta_g = (int)best_base5[1][1] - (int)best_base5[0][1];
			const int delta_b = (int)best_base5[1][2] - (int)best_base5[0][2];

			if (((uint32_t)(delta_r + 4) | (uint32_t)(delta_g + 4) | (uint32_t)(delta_b + 4)) > 7U)
				use_abs = true;
		}

		const uint32_t* pBest_sels;
		if (use_abs)
		{
			pBlock[0] = (uint8_t)(best_base4[1][0] | (best_base4[0][0] << 4));
			pBlock[1] = (uint8_t)(best_base4[1][1] | (best_base4[0][1] << 4));
			pBlock[2] = (uint8_t)(best_base4[1][2] | (best_base4[0][2] << 4));
			pBlock[3] = (uint8_t)(flip | (best_mod4[0] << 5) | (best_mod4[1] << 2));
			pBest_sels = best_sel4;
		}
		else
		{
			const uint32_t delta_r = (best_base5[1][0] - best_base5[0][0]) & 7U;
			const uint32_t delta_g = (best_base5[1][1] - best_base5[0][1]) & 7U;
			const uint32_t delta_b = (best_base5[1][2] - best_base5[0][2]) & 7U;

			pBlock[0] = (uint8_t)(delta_r | (best_base5[0][0] << 3));
			pBlock[1] = (uint8_t)(delta_g | (best_base5[0][1] << 3));
			pBlock[2] = (uint8_t)(delta_b | (best_base5[0][2] << 3));
			pBlock[3] = (uint8_t)(flip | 2U | (best_mod5[0] << 5) | (best_mod5[1] << 2));
			pBest_sels = best_sel5;
		}

		const uint16_t l_bitmask = (uint16_t)(s_sel_bitmasks[flip * 8 + pBest_sels[0]][0] | s_sel_bitmasks[flip * 8 + 4 + pBest_sels[1]][0]);
		const uint16_t h_bitmask = (uint16_t)(s_sel_bitmasks[flip * 8 + pBest_sels[0]][1] | s_sel_bitmasks[flip * 8 + 4 + pBest_sels[1]][1]);

		pBlock[7] = (uint8_t)(l_bitmask);
		pBlock[6] = (uint8_t)(l_bitmask >> 8);
		pBlock[5] = (uint8_t)(h_bitmask);
		pBlock[4] = (uint8_t)(h_bitmask >> 8);
	}

	static BASISD_ETC1F_NOINLINE void pack_etc1_grayscale_solid_subblocks_sse41(uint8_t* pBlock, const uint8_t* pPixels, const uint8_t subblock_means[2], uint32_t flip)
	{
		(void)pPixels;
		BASIST_ETC1F_SIMD_DISPATCH_HOOK(cETC1FSimd_PackETC1GraySolidSubblocks);

		const __m128i k_lo_idx = _mm_setr_epi16(0, 1, 2, 3, 4, 5, 6, 7);
		const __m128i k_hi_idx = _mm_setr_epi16(8, 9, 10, 11, 12, 13, 14, 15);

		uint32_t best_mod5[2], best_sel5[2], best_err5[2], best_base5[2];
		uint32_t best_mod4[2], best_sel4[2], best_err4[2], best_base4[2];

		for (uint32_t t = 0; t < 2; t++)
		{
			const uint32_t y8 = subblock_means[t];
			const __m128i y5 = etc1f_load16_sse41(&g_solid8_5_err[y8][0][0]);
			const __m128i y4 = etc1f_load16_sse41(&g_solid8_4_err[y8][0][0]);

			const __m128i e5_lo = _mm_or_si128(_mm_slli_epi16(etc1f_zext_lo_u8_u16_sse41(y5), 5), k_lo_idx);
			const __m128i e5_hi = _mm_or_si128(_mm_slli_epi16(etc1f_zext_hi_u8_u16_sse41(y5), 5), k_hi_idx);
			const uint32_t b5 = etc1f_hmin_u16_sse41(_mm_min_epu16(e5_lo, e5_hi));

			const __m128i e4_lo = _mm_or_si128(_mm_slli_epi16(etc1f_zext_lo_u8_u16_sse41(y4), 5), k_lo_idx);
			const __m128i e4_hi = _mm_or_si128(_mm_slli_epi16(etc1f_zext_hi_u8_u16_sse41(y4), 5), k_hi_idx);
			const uint32_t b4 = etc1f_hmin_u16_sse41(_mm_min_epu16(e4_lo, e4_hi));

			best_mod5[t] = (b5 >> 2) & 3U;
			best_sel5[t] = b5 & 3U;
			best_err5[t] = b5 >> 5;

			best_mod4[t] = (b4 >> 2) & 3U;
			best_sel4[t] = b4 & 3U;
			best_err4[t] = b4 >> 5;

			best_base5[t] = g_solid8_5_base[y8][best_mod5[t]][best_sel5[t]];
			best_base4[t] = g_solid8_4_base[y8][best_mod4[t]][best_sel4[t]];
		}

		const uint32_t total_err4 = best_err4[0] + best_err4[1];
		const uint32_t total_err5 = best_err5[0] + best_err5[1];

		bool use_abs = (total_err4 < total_err5);
		if (!use_abs)
		{
			const int delta_y = (int)best_base5[1] - (int)best_base5[0];
			if ((uint32_t)(delta_y + 4) > 7U)
				use_abs = true;
		}

		const uint32_t* pBest_sels;
		if (use_abs)
		{
			const uint8_t b = (uint8_t)(best_base4[1] | (best_base4[0] << 4));
			pBlock[0] = b;
			pBlock[1] = b;
			pBlock[2] = b;
			pBlock[3] = (uint8_t)(flip | (best_mod4[0] << 5) | (best_mod4[1] << 2));
			pBest_sels = best_sel4;
		}
		else
		{
			const uint32_t delta_y = (best_base5[1] - best_base5[0]) & 7U;
			const uint8_t b = (uint8_t)(delta_y | (best_base5[0] << 3));
			pBlock[0] = b;
			pBlock[1] = b;
			pBlock[2] = b;
			pBlock[3] = (uint8_t)(flip | 2U | (best_mod5[0] << 5) | (best_mod5[1] << 2));
			pBest_sels = best_sel5;
		}

		const uint16_t l_bitmask = (uint16_t)(s_sel_bitmasks[flip * 8 + pBest_sels[0]][0] | s_sel_bitmasks[flip * 8 + 4 + pBest_sels[1]][0]);
		const uint16_t h_bitmask = (uint16_t)(s_sel_bitmasks[flip * 8 + pBest_sels[0]][1] | s_sel_bitmasks[flip * 8 + 4 + pBest_sels[1]][1]);

		pBlock[7] = (uint8_t)(l_bitmask);
		pBlock[6] = (uint8_t)(l_bitmask >> 8);
		pBlock[5] = (uint8_t)(h_bitmask);
		pBlock[4] = (uint8_t)(h_bitmask >> 8);
	}

	// Vectorized 8-pixel 1D grayscale SSE evaluator (100% bit-exact with scalar eval_subblock_gray_sse).
	// sub_y16 holds the 8 unsigned grayscale pixel values in [0, 255] as int16x8.
	static BASISU_FORCE_INLINE uint32_t etc1f_eval_subblock_gray_sse_sse41(__m128i sub_y16, int by8, uint32_t mod_tab)
	{
		const int* pInten = g_etc1_inten_tables[mod_tab];
		const uint32_t b0 = (uint32_t)clamp255(by8 + pInten[0]);
		const uint32_t b1 = (uint32_t)clamp255(by8 + pInten[1]);
		const uint32_t b2 = (uint32_t)clamp255(by8 + pInten[2]);
		const uint32_t b3 = (uint32_t)clamp255(by8 + pInten[3]);

		// Scalar tests (2*y < b_a + b_b) <=> y < ((b_a + b_b + 1) >> 1), all in [0, 255] (fits signed int16).
		const __m128i vt01 = _mm_set1_epi16((short)((b0 + b1 + 1U) >> 1));
		const __m128i vt12 = _mm_set1_epi16((short)((b1 + b2 + 1U) >> 1));
		const __m128i vt23 = _mm_set1_epi16((short)((b2 + b3 + 1U) >> 1));

		const __m128i m0 = _mm_cmplt_epi16(sub_y16, vt01);
		const __m128i m1 = _mm_cmplt_epi16(sub_y16, vt12);
		const __m128i m2 = _mm_cmplt_epi16(sub_y16, vt23);

		// pal_idx = 3 + m0 + m1 + m2 in [0, 3], indexing ascending palette [b0, b1, b2, b3].
		const __m128i pal_idx = _mm_add_epi16(_mm_set1_epi16(3), _mm_add_epi16(_mm_add_epi16(m0, m1), m2));
		const __m128i pal_idx_b = _mm_packs_epi16(pal_idx, pal_idx);
		const __m128i pal_tbl = _mm_cvtsi32_si128((int)(b0 | (b1 << 8) | (b2 << 16) | (b3 << 24)));
		const __m128i rec16 = etc1f_zext_lo_u8_u16_sse41(etc1f_swizzle_safe_sse41(pal_tbl, pal_idx_b));

		const __m128i d = _mm_sub_epi16(sub_y16, rec16);
		return etc1f_hsum_epi32_sse41(_mm_madd_epi16(d, d));
	}

	// Internal vector-register grayscale encoder (shared by pack_etc1_grayscale_sse41 and pack_etc1_sse41 chroma gate).
	static BASISU_FORCE_INLINE void pack_etc1_grayscale_vec_sse41(uint8_t* pBlock, __m128i y8, bool allow_mid)
	{
		BASIST_ETC1F_SIMD_DISPATCH_HOOK(cETC1FSimd_PackETC1Grayscale);

		// Solid block check.
		const __m128i fc_v = etc1f_swizzle_safe_sse41(y8, _mm_setzero_si128());
		if (etc1f_is_zero_sse41(_mm_xor_si128(y8, fc_v)))
		{
			const uint32_t fc = (uint32_t)(_mm_cvtsi128_si32(y8) & 0xFF);
			memcpy(pBlock, &g_solid_grayscale_etc1_blocks[fc][0], sizeof(decoder_etc_block));
			return;
		}

		const __m128i y_lo = etc1f_zext_lo_u8_u16_sse41(y8);
		const __m128i y_hi = etc1f_zext_hi_u8_u16_sse41(y8);
		const __m128i v_ones = _mm_set1_epi16(1);

		const __m128i accum_y = etc1f_quad_to_hv_epi32_sse41(_mm_madd_epi16(y_lo, v_ones), _mm_madd_epi16(y_hi, v_ones));
		const __m128i accum_y2 = etc1f_quad_to_hv_epi32_sse41(_mm_madd_epi16(y_lo, y_lo), _mm_madd_epi16(y_hi, y_hi));

		const __m128i var_y = _mm_max_epi32(_mm_setzero_si128(), _mm_sub_epi32(_mm_slli_epi32(accum_y2, 3), _mm_mullo_epi32(accum_y, accum_y)));
		const __m128 std_luma_v = _mm_sqrt_ps(_mm_mul_ps(_mm_cvtepi32_ps(var_y), _mm_set1_ps(1.0f / 64.0f)));

		alignas(16) float std_luma[4];
		_mm_store_ps(std_luma, std_luma_v);

		const float flip0_score = std_luma[0] + std_luma[1];
		const float flip1_score = std_luma[2] + std_luma[3];
		const uint32_t flip = (flip1_score < flip0_score) ? 1U : 0U;

		alignas(16) int accum_y_arr[4];
		_mm_store_si128(reinterpret_cast<__m128i*>(accum_y_arr), accum_y);
		const int mean8_y_sum0 = accum_y_arr[flip * 2 + 0];
		const int mean8_y_sum1 = accum_y_arr[flip * 2 + 1];

		// Reorder y8 so bytes [0..7] = subblock 0 and [8..15] = subblock 1.
		const __m128i y_sub = flip ? y8 : etc1f_swizzle_safe_sse41(y8, _mm_setr_epi8(0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15));
		int min_y[2], max_y[2];
		etc1f_minmax_halves_u8_sse41(y_sub, min_y[0], max_y[0], min_y[1], max_y[1]);

		if (((max_y[0] - min_y[0]) < 8) && ((max_y[1] - min_y[1]) < 8))
		{
			const uint8_t subblock_means[2] = {
				(uint8_t)((mean8_y_sum0 + 4) >> 3),
				(uint8_t)((mean8_y_sum1 + 4) >> 3)
			};

			if (subblock_means[0] == subblock_means[1])
				memcpy(pBlock, &g_solid_grayscale_etc1_blocks[subblock_means[0]][0], sizeof(decoder_etc_block));
			else
				pack_etc1_grayscale_solid_subblocks_sse41(pBlock, nullptr, subblock_means, flip);

			return;
		}

		const int m0_y[2] = { (mean8_y_sum0 + 4) >> 3, (mean8_y_sum1 + 4) >> 3 };
		const int hs0_0 = basisu::maximum<int>(max_y[0] - m0_y[0], m0_y[0] - min_y[0]);
		const int hs0_1 = basisu::maximum<int>(max_y[1] - m0_y[1], m0_y[1] - min_y[1]);

		const int m1_y[2] = { (min_y[0] + max_y[0] + 1) >> 1, (min_y[1] + max_y[1] + 1) >> 1 };
		const int hs1_0 = basisu::maximum<int>(max_y[0] - m1_y[0], m1_y[0] - min_y[0]);
		const int hs1_1 = basisu::maximum<int>(max_y[1] - m1_y[1], m1_y[1] - min_y[1]);

		// Compute all 4 stddev buckets [c0_s0, c0_s1, c1_s0, c1_s1] in a single 4-lane IEEE-754 float32 div/mul/ceil.
		const __m128 v_sdy4 = flip
			? _mm_shuffle_ps(std_luma_v, std_luma_v, _MM_SHUFFLE(3, 2, 3, 2))
			: _mm_shuffle_ps(std_luma_v, std_luma_v, _MM_SHUFFLE(1, 0, 1, 0));
		const __m128i v_sd4 = etc1f_stddev_buckets4_sse41(v_sdy4, _mm_setr_epi32(hs0_0, hs0_1, hs1_0, hs1_1));
		alignas(16) int sd4[4];
		_mm_store_si128(reinterpret_cast<__m128i*>(sd4), v_sd4);

		struct gray_cand { bool is_444; int q[2]; int b8[2]; uint32_t mod[2]; };
		gray_cand c0;
		c0.mod[0] = g_etc1_mod_tabs[basisu::clamp<int>(hs0_0, 1, 255)][sd4[0]];
		c0.mod[1] = g_etc1_mod_tabs[basisu::clamp<int>(hs0_1, 1, 255)][sd4[1]];
		c0.q[0] = g_nearest5[m0_y[0]];
		c0.q[1] = g_nearest5[m0_y[1]];
		c0.is_444 = ((uint32_t)(c0.q[1] - c0.q[0] + 4)) > 7U;
		if (c0.is_444)
		{
			c0.q[0] = g_nearest4[m0_y[0]]; c0.b8[0] = expand4(c0.q[0]);
			c0.q[1] = g_nearest4[m0_y[1]]; c0.b8[1] = expand4(c0.q[1]);
		}
		else
		{
			c0.b8[0] = expand5(c0.q[0]);
			c0.b8[1] = expand5(c0.q[1]);
		}

		gray_cand best = c0;
		if (allow_mid)
		{
			gray_cand c1;
			const int hs1_arr[2] = { hs1_0, hs1_1 };
			for (uint32_t i = 0; i < 2; i++)
			{
				const int sd = sd4[2 + i];
				uint32_t m = g_etc1_mod_tabs[basisu::clamp<int>(hs1_arr[i], 1, 255)][sd];
				if ((m == 6) && (sd >= 5))
				{
					const int e6 = basisu::iabs(min_y[i] - clamp255(m1_y[i] - 106)) + basisu::iabs(max_y[i] - clamp255(m1_y[i] + 106));
					const int e7 = basisu::iabs(min_y[i] - clamp255(m1_y[i] - 183)) + basisu::iabs(max_y[i] - clamp255(m1_y[i] + 183));
					if (e7 < e6) m = 7;
				}
				c1.mod[i] = m;
				c1.q[i] = g_nearest5[m1_y[i]];
			}

			const int d1 = c1.q[1] - c1.q[0];
			c1.is_444 = ((uint32_t)(d1 + 4)) > 7U;
			if (c1.is_444)
			{
				const int m4[2] = { g_nearest4[m1_y[0]], g_nearest4[m1_y[1]] };
				const int ey = (d1 > 3) ? (d1 - 3) : ((d1 < -4) ? (-4 - d1) : 0);
				if (ey <= 2)
				{
					int a = c1.q[0], b = c1.q[1];
					if (d1 == 4)
					{
						const int e_dn = basisu::squarei(expand5(a) - m1_y[0]) + basisu::squarei(expand5(a + 3) - m1_y[1]);
						const int e_up = basisu::squarei(expand5(a + 1) - m1_y[0]) + basisu::squarei(expand5(b) - m1_y[1]);
						if (e_up < e_dn) a += 1; else b = a + 3;
					}
					else if (d1 == 5) { a += 1; b -= 1; }
					else if (d1 == -5)
					{
						const int e_up = basisu::squarei(expand5(a) - m1_y[0]) + basisu::squarei(expand5(a - 4) - m1_y[1]);
						const int e_dn = basisu::squarei(expand5(a - 1) - m1_y[0]) + basisu::squarei(expand5(b) - m1_y[1]);
						if (e_dn < e_up) a -= 1; else b = a - 4;
					}
					else if (d1 == -6) { a -= 1; b += 1; }
					const int cost5 = basisu::squarei(expand5(a) - m1_y[0]) + basisu::squarei(expand5(b) - m1_y[1]);
					const int cost4 = basisu::squarei(expand4(m4[0]) - m1_y[0]) + basisu::squarei(expand4(m4[1]) - m1_y[1]);
					if (cost5 < cost4) { c1.q[0] = a; c1.q[1] = b; c1.is_444 = false; }
				}
				if (c1.is_444)
				{
					c1.q[0] = m4[0]; c1.b8[0] = expand4(m4[0]);
					c1.q[1] = m4[1]; c1.b8[1] = expand4(m4[1]);
				}
				else
				{
					c1.b8[0] = expand5(c1.q[0]);
					c1.b8[1] = expand5(c1.q[1]);
				}
			}
			else
			{
				c1.b8[0] = expand5(c1.q[0]);
				c1.b8[1] = expand5(c1.q[1]);
			}

			const bool same0 = (c0.b8[0] == c1.b8[0]) && (c0.mod[0] == c1.mod[0]);
			const bool same1 = (c0.b8[1] == c1.b8[1]) && (c0.mod[1] == c1.mod[1]);
			if (!(same0 && same1))
			{
				uint32_t sse0[2] = { 0, 0 }, sse1[2] = { 0, 0 };
				if (!same0)
				{
					const __m128i sy0 = flip ? y_lo : etc1f_zext_lo_u8_u16_sse41(y_sub);
					sse0[0] = etc1f_eval_subblock_gray_sse_sse41(sy0, c0.b8[0], c0.mod[0]);
					sse1[0] = etc1f_eval_subblock_gray_sse_sse41(sy0, c1.b8[0], c1.mod[0]);
				}
				if (!same1)
				{
					const __m128i sy1 = flip ? y_hi : etc1f_zext_hi_u8_u16_sse41(y_sub);
					sse0[1] = etc1f_eval_subblock_gray_sse_sse41(sy1, c0.b8[1], c0.mod[1]);
					sse1[1] = etc1f_eval_subblock_gray_sse_sse41(sy1, c1.b8[1], c1.mod[1]);
				}

				const bool p0 = (sse1[0] < sse0[0]);
				const bool p1 = (sse1[1] < sse0[1]);
				if (!p0 && !p1)      { best = c0; }
				else if (p0 && p1)   { best = c1; }
				else
				{
					const gray_cand& a0 = p0 ? c1 : c0;
					const gray_cand& a1 = p1 ? c1 : c0;
					const bool hyb = (c0.is_444 && c1.is_444) || (!c0.is_444 && !c1.is_444 && ((uint32_t)(a1.q[1] - a0.q[0] + 4)) <= 7U);
					if (hyb)
					{
						best.is_444 = c0.is_444;
						best.q[0] = a0.q[0]; best.b8[0] = a0.b8[0]; best.mod[0] = a0.mod[0];
						best.q[1] = a1.q[1]; best.b8[1] = a1.b8[1]; best.mod[1] = a1.mod[1];
					}
					else if ((sse1[0] + sse1[1]) < (sse0[0] + sse0[1]))
					{
						best = c1;
					}
					else
					{
						best = c0;
					}
				}
			}
		}

		if (best.is_444)
		{
			const uint8_t b = (uint8_t)(best.q[1] | (best.q[0] << 4));
			pBlock[0] = b; pBlock[1] = b; pBlock[2] = b;
			pBlock[3] = (uint8_t)(flip | (best.mod[0] << 5) | (best.mod[1] << 2));
		}
		else
		{
			const int dy = best.q[1] - best.q[0];
			BASIST_ASSERT((dy >= -4) && (dy <= 3));
			const uint8_t b = (uint8_t)((dy & 7) | (best.q[0] << 3));
			pBlock[0] = b; pBlock[1] = b; pBlock[2] = b;
			pBlock[3] = (uint8_t)(flip | 2U | (best.mod[0] << 5) | (best.mod[1] << 2));
		}

		// Pure 16-wide 8-bit selector classification.
		const int* pInten0 = g_etc1_inten_tables[best.mod[0]];
		const int* pInten1 = g_etc1_inten_tables[best.mod[1]];
		const uint32_t by0_0 = (uint32_t)clamp255(best.b8[0] + pInten0[0]);
		const uint32_t by0_1 = (uint32_t)clamp255(best.b8[0] + pInten0[1]);
		const uint32_t by0_2 = (uint32_t)clamp255(best.b8[0] + pInten0[2]);
		const uint32_t by0_3 = (uint32_t)clamp255(best.b8[0] + pInten0[3]);
		const uint32_t by1_0 = (uint32_t)clamp255(best.b8[1] + pInten1[0]);
		const uint32_t by1_1 = (uint32_t)clamp255(best.b8[1] + pInten1[1]);
		const uint32_t by1_2 = (uint32_t)clamp255(best.b8[1] + pInten1[2]);
		const uint32_t by1_3 = (uint32_t)clamp255(best.b8[1] + pInten1[3]);

		const uint8_t t01_0 = (uint8_t)((by0_0 + by0_1 + 1U) >> 1);
		const uint8_t t12_0 = (uint8_t)((by0_1 + by0_2 + 1U) >> 1);
		const uint8_t t23_0 = (uint8_t)((by0_2 + by0_3 + 1U) >> 1);
		const uint8_t t01_1 = (uint8_t)((by1_0 + by1_1 + 1U) >> 1);
		const uint8_t t12_1 = (uint8_t)((by1_1 + by1_2 + 1U) >> 1);
		const uint8_t t23_1 = (uint8_t)((by1_2 + by1_3 + 1U) >> 1);

		__m128i vt01, vt12, vt23;
		if (flip)
		{
			vt01 = _mm_unpacklo_epi64(_mm_set1_epi8((char)t01_0), _mm_set1_epi8((char)t01_1));
			vt12 = _mm_unpacklo_epi64(_mm_set1_epi8((char)t12_0), _mm_set1_epi8((char)t12_1));
			vt23 = _mm_unpacklo_epi64(_mm_set1_epi8((char)t23_0), _mm_set1_epi8((char)t23_1));
		}
		else
		{
			vt01 = _mm_set1_epi32((int)((uint32_t)t01_0 | ((uint32_t)t01_0 << 8) | ((uint32_t)t01_1 << 16) | ((uint32_t)t01_1 << 24)));
			vt12 = _mm_set1_epi32((int)((uint32_t)t12_0 | ((uint32_t)t12_0 << 8) | ((uint32_t)t12_1 << 16) | ((uint32_t)t12_1 << 24)));
			vt23 = _mm_set1_epi32((int)((uint32_t)t23_0 | ((uint32_t)t23_0 << 8) | ((uint32_t)t23_1 << 16) | ((uint32_t)t23_1 << 24)));
		}

#if BASISD_TRANSCODER_WASM_SIMD
		const __m128i m0 = (__m128i)wasm_u8x16_lt((v128_t)y8, (v128_t)vt01);
		const __m128i m1 = (__m128i)wasm_u8x16_lt((v128_t)y8, (v128_t)vt12);
		const __m128i m2 = (__m128i)wasm_u8x16_lt((v128_t)y8, (v128_t)vt23);
#else
		const __m128i k_bias8 = _mm_set1_epi8(static_cast<char>(-128));
		const __m128i y8_b = _mm_xor_si128(y8, k_bias8);
		const __m128i m0 = _mm_cmplt_epi8(y8_b, _mm_xor_si128(vt01, k_bias8));
		const __m128i m1 = _mm_cmplt_epi8(y8_b, _mm_xor_si128(vt12, k_bias8));
		const __m128i m2 = _mm_cmplt_epi8(y8_b, _mm_xor_si128(vt23, k_bias8));
#endif
		etc1f_transpose_and_store_sels_sse41(pBlock, m0, m1, m2);
	}

	static BASISD_ETC1F_NOINLINE void pack_etc1_grayscale_sse41(uint8_t* pBlock, const uint8_t* pPixels, pack_etc1_etc2_state& state)
	{
		(void)state;
		pack_etc1_grayscale_vec_sse41(pBlock, etc1f_load16_sse41(pPixels), true);
	}

	// Fast 16-pixel RGB header + selector packing using 2:3:1 projection (proj_rgb = 2*r + 3*g + b <= 1530, fits int16_t).
	static BASISU_FORCE_INLINE void etc1f_write_and_pack_rgb_fast_sse41(
		uint8_t* pBlock, uint32_t flip, const etc1_rgb_cand& cand,
		__m128i r_lo, __m128i r_hi, __m128i g_lo, __m128i g_hi, __m128i b_lo, __m128i b_hi)
	{
		BASIST_ETC1F_SIMD_DISPATCH_HOOK(cETC1FSimd_PackETC1Fast);

		if (cand.is_444)
		{
			pBlock[0] = (uint8_t)(cand.q_r[1] | (cand.q_r[0] << 4));
			pBlock[1] = (uint8_t)(cand.q_g[1] | (cand.q_g[0] << 4));
			pBlock[2] = (uint8_t)(cand.q_b[1] | (cand.q_b[0] << 4));
			pBlock[3] = (uint8_t)(flip | (cand.mod[0] << 5) | (cand.mod[1] << 2));
		}
		else
		{
			const int dr = cand.q_r[1] - cand.q_r[0];
			const int dg = cand.q_g[1] - cand.q_g[0];
			const int db = cand.q_b[1] - cand.q_b[0];
			BASIST_ASSERT((dr >= -4) && (dr <= 3));
			BASIST_ASSERT((dg >= -4) && (dg <= 3));
			BASIST_ASSERT((db >= -4) && (db <= 3));
			pBlock[0] = (uint8_t)((dr & 7) | (cand.q_r[0] << 3));
			pBlock[1] = (uint8_t)((dg & 7) | (cand.q_g[0] << 3));
			pBlock[2] = (uint8_t)((db & 7) | (cand.q_b[0] << 3));
			pBlock[3] = (uint8_t)(flip | 2U | (cand.mod[0] << 5) | (cand.mod[1] << 2));
		}

		// Compute both subblocks' 4-color palettes and 6 midpoint thresholds in 1 int16x8 vector.
		const int* pInten0 = g_etc1_inten_tables[cand.mod[0]];
		const int* pInten1 = g_etc1_inten_tables[cand.mod[1]];
		const __m128i vd = _mm_setr_epi16(
			(short)pInten0[0], (short)pInten0[1], (short)pInten0[2], (short)pInten0[3],
			(short)pInten1[0], (short)pInten1[1], (short)pInten1[2], (short)pInten1[3]);
		const __m128i v_zero = _mm_setzero_si128();
		const __m128i v_255 = _mm_set1_epi16(255);

		const __m128i v_br = _mm_unpacklo_epi64(_mm_set1_epi16((short)cand.b8_r[0]), _mm_set1_epi16((short)cand.b8_r[1]));
		const __m128i v_bg = _mm_unpacklo_epi64(_mm_set1_epi16((short)cand.b8_g[0]), _mm_set1_epi16((short)cand.b8_g[1]));
		const __m128i v_bb = _mm_unpacklo_epi64(_mm_set1_epi16((short)cand.b8_b[0]), _mm_set1_epi16((short)cand.b8_b[1]));

		const __m128i pr = _mm_min_epi16(_mm_max_epi16(_mm_add_epi16(v_br, vd), v_zero), v_255);
		const __m128i pg = _mm_min_epi16(_mm_max_epi16(_mm_add_epi16(v_bg, vd), v_zero), v_255);
		const __m128i pb = _mm_min_epi16(_mm_max_epi16(_mm_add_epi16(v_bb, vd), v_zero), v_255);

		// proj_rgb(r,g,b) = 2*r + 3*g + b = ((r + g) << 1) + (g + b) in [0, 1530] (exact signed int16).
		const __m128i pal_y = _mm_add_epi16(_mm_slli_epi16(_mm_add_epi16(pr, pg), 1), _mm_add_epi16(pg, pb));
		const __m128i vt = etc1f_avg_epu16_sse41(pal_y, _mm_srli_epi64(pal_y, 16));
		// vt int16 lanes: [t01_0, t12_0, t23_0, _, t01_1, t12_1, t23_1, _].

		const __m128i pix_y_lo = _mm_add_epi16(_mm_slli_epi16(_mm_add_epi16(r_lo, g_lo), 1), _mm_add_epi16(g_lo, b_lo));
		const __m128i pix_y_hi = _mm_add_epi16(_mm_slli_epi16(_mm_add_epi16(r_hi, g_hi), 1), _mm_add_epi16(g_hi, b_hi));

		__m128i t01_lo, t12_lo, t23_lo, t01_hi, t12_hi, t23_hi;
		if (flip)
		{
			t01_lo = etc1f_swizzle_safe_sse41(vt, _mm_set1_epi16(0x0100));
			t12_lo = etc1f_swizzle_safe_sse41(vt, _mm_set1_epi16(0x0302));
			t23_lo = etc1f_swizzle_safe_sse41(vt, _mm_set1_epi16(0x0504));
			t01_hi = etc1f_swizzle_safe_sse41(vt, _mm_set1_epi16(0x0908));
			t12_hi = etc1f_swizzle_safe_sse41(vt, _mm_set1_epi16(0x0B0A));
			t23_hi = etc1f_swizzle_safe_sse41(vt, _mm_set1_epi16(0x0D0C));
		}
		else
		{
			t01_lo = etc1f_swizzle_safe_sse41(vt, _mm_setr_epi8(0, 1, 0, 1, 8, 9, 8, 9, 0, 1, 0, 1, 8, 9, 8, 9));
			t12_lo = etc1f_swizzle_safe_sse41(vt, _mm_setr_epi8(2, 3, 2, 3, 10, 11, 10, 11, 2, 3, 2, 3, 10, 11, 10, 11));
			t23_lo = etc1f_swizzle_safe_sse41(vt, _mm_setr_epi8(4, 5, 4, 5, 12, 13, 12, 13, 4, 5, 4, 5, 12, 13, 12, 13));
			t01_hi = t01_lo;
			t12_hi = t12_lo;
			t23_hi = t23_lo;
		}

		// Both pix_y and t_ab are in [0, 1530], so signed 16-bit cmplt is 100% exact without sign-bit bias.
		const __m128i m0 = _mm_packs_epi16(_mm_cmplt_epi16(pix_y_lo, t01_lo), _mm_cmplt_epi16(pix_y_hi, t01_hi));
		const __m128i m1 = _mm_packs_epi16(_mm_cmplt_epi16(pix_y_lo, t12_lo), _mm_cmplt_epi16(pix_y_hi, t12_hi));
		const __m128i m2 = _mm_packs_epi16(_mm_cmplt_epi16(pix_y_lo, t23_lo), _mm_cmplt_epi16(pix_y_hi, t23_hi));
		etc1f_transpose_and_store_sels_sse41(pBlock, m0, m1, m2);
	}

	// Fast 8-pixel subblock selector packing (used when one subblock is identical between c0 and c1).
	static BASISU_FORCE_INLINE void etc1f_pack_subblock_rgb_8_sse41(
		__m128i proj, uint32_t flip, uint32_t subblock,
		int br, int bg, int bb, uint32_t mod_tab,
		uint16_t& out_l, uint16_t& out_h)
	{
		const int* pInten = g_etc1_inten_tables[mod_tab];
		const __m128i vd = _mm_setr_epi16((short)pInten[0], (short)pInten[1], (short)pInten[2], (short)pInten[3], 0, 0, 0, 0);
		const __m128i v_zero = _mm_setzero_si128();
		const __m128i v_255 = _mm_set1_epi16(255);

		const __m128i pr = _mm_min_epi16(_mm_max_epi16(_mm_add_epi16(_mm_set1_epi16((short)br), vd), v_zero), v_255);
		const __m128i pg = _mm_min_epi16(_mm_max_epi16(_mm_add_epi16(_mm_set1_epi16((short)bg), vd), v_zero), v_255);
		const __m128i pb = _mm_min_epi16(_mm_max_epi16(_mm_add_epi16(_mm_set1_epi16((short)bb), vd), v_zero), v_255);

		const __m128i pal_y = _mm_add_epi16(_mm_slli_epi16(_mm_add_epi16(pr, pg), 1), _mm_add_epi16(pg, pb));
		const __m128i vt = etc1f_avg_epu16_sse41(pal_y, _mm_srli_epi64(pal_y, 16));

		const __m128i vt01 = _mm_shuffle_epi32(_mm_shufflelo_epi16(vt, 0x00), 0x00);
		const __m128i vt12 = _mm_shuffle_epi32(_mm_shufflelo_epi16(vt, 0x55), 0x00);
		const __m128i vt23 = _mm_shuffle_epi32(_mm_shufflelo_epi16(vt, 0xAA), 0x00);

		const __m128i m0 = _mm_cmplt_epi16(proj, vt01);
		const __m128i m1 = _mm_cmplt_epi16(proj, vt12);
		const __m128i m2 = _mm_cmplt_epi16(proj, vt23);

		const uint32_t hl_mask = etc1f_movemask_epi8_sse41(_mm_packs_epi16(m1, _mm_cmpeq_epi16(m0, m2)));
		out_h = etc1f_sub_mask8_to_etc1_sse41(hl_mask & 0xFFU, flip, subblock);
		out_l = etc1f_sub_mask8_to_etc1_sse41(hl_mask >> 8, flip, subblock);
	}

	// Vectorized 8-pixel RGB SSE + selector packer (100% bit-exact with scalar eval_and_pack_subblock_rgb).
	static BASISU_FORCE_INLINE uint32_t etc1f_eval_and_pack_subblock_rgb_8_sse41(
		__m128i sr, __m128i sg, __m128i sb, __m128i proj,
		uint32_t flip, uint32_t subblock,
		int br, int bg, int bb, uint32_t mod_tab,
		uint16_t& out_l, uint16_t& out_h)
	{
		const int* pInten = g_etc1_inten_tables[mod_tab];
		const __m128i vd = _mm_setr_epi16((short)pInten[0], (short)pInten[1], (short)pInten[2], (short)pInten[3], 0, 0, 0, 0);
		const __m128i v_zero = _mm_setzero_si128();
		const __m128i v_255 = _mm_set1_epi16(255);

		const __m128i pr = _mm_min_epi16(_mm_max_epi16(_mm_add_epi16(_mm_set1_epi16((short)br), vd), v_zero), v_255);
		const __m128i pg = _mm_min_epi16(_mm_max_epi16(_mm_add_epi16(_mm_set1_epi16((short)bg), vd), v_zero), v_255);
		const __m128i pb = _mm_min_epi16(_mm_max_epi16(_mm_add_epi16(_mm_set1_epi16((short)bb), vd), v_zero), v_255);

		const __m128i pal_y = _mm_add_epi16(_mm_slli_epi16(_mm_add_epi16(pr, pg), 1), _mm_add_epi16(pg, pb));
		const __m128i vt = etc1f_avg_epu16_sse41(pal_y, _mm_srli_epi64(pal_y, 16));

		const __m128i vt01 = _mm_shuffle_epi32(_mm_shufflelo_epi16(vt, 0x00), 0x00);
		const __m128i vt12 = _mm_shuffle_epi32(_mm_shufflelo_epi16(vt, 0x55), 0x00);
		const __m128i vt23 = _mm_shuffle_epi32(_mm_shufflelo_epi16(vt, 0xAA), 0x00);

		const __m128i m0 = _mm_cmplt_epi16(proj, vt01);
		const __m128i m1 = _mm_cmplt_epi16(proj, vt12);
		const __m128i m2 = _mm_cmplt_epi16(proj, vt23);

		// Pack h (bytes 0..7) and l (bytes 8..15) and extract both 8-bit masks in one movemask.
		const uint32_t hl_mask = etc1f_movemask_epi8_sse41(_mm_packs_epi16(m1, _mm_cmpeq_epi16(m0, m2)));
		out_h = etc1f_sub_mask8_to_etc1_sse41(hl_mask & 0xFFU, flip, subblock);
		out_l = etc1f_sub_mask8_to_etc1_sse41(hl_mask >> 8, flip, subblock);

		// Pack [pr0..3, pg0..3, pb0..3, ...] into 16 bytes for 3-channel pshufb LUT reconstruction.
		const __m128i pal_rgb = _mm_packus_epi16(_mm_unpacklo_epi64(pr, pg), pb);
		const __m128i pal_idx = _mm_add_epi16(_mm_set1_epi16(3), _mm_add_epi16(_mm_add_epi16(m0, m1), m2));
		const __m128i idx_r = _mm_packs_epi16(pal_idx, pal_idx);
		const __m128i idx_g = _mm_add_epi8(idx_r, _mm_set1_epi8(4));
		const __m128i idx_b = _mm_add_epi8(idx_r, _mm_set1_epi8(8));

		const __m128i dr = _mm_sub_epi16(sr, etc1f_zext_lo_u8_u16_sse41(etc1f_swizzle_safe_sse41(pal_rgb, idx_r)));
		const __m128i dg = _mm_sub_epi16(sg, etc1f_zext_lo_u8_u16_sse41(etc1f_swizzle_safe_sse41(pal_rgb, idx_g)));
		const __m128i db = _mm_sub_epi16(sb, etc1f_zext_lo_u8_u16_sse41(etc1f_swizzle_safe_sse41(pal_rgb, idx_b)));

		const __m128i sse_v = _mm_add_epi32(_mm_add_epi32(_mm_madd_epi16(dr, dr), _mm_madd_epi16(dg, dg)), _mm_madd_epi16(db, db));
		return etc1f_hsum_epi32_sse41(sse_v);
	}

	static BASISD_ETC1F_NOINLINE void pack_etc1_sse41(uint8_t* pBlock, const color_rgba* pPixels, pack_etc1_etc2_state& state)
	{
		const __m128i p0 = etc1f_load16_sse41(pPixels + 0);
		const __m128i p1 = etc1f_load16_sse41(pPixels + 4);
		const __m128i p2 = etc1f_load16_sse41(pPixels + 8);
		const __m128i p3 = etc1f_load16_sse41(pPixels + 12);

		// RGB-only solid block check (alpha ignored).
		{
			const __m128i rgb_mask = _mm_set1_epi32(0x00FFFFFF);
			const __m128i v0 = _mm_and_si128(p0, rgb_mask);
			const __m128i v1 = _mm_and_si128(p1, rgb_mask);
			const __m128i v2 = _mm_and_si128(p2, rgb_mask);
			const __m128i v3 = _mm_and_si128(p3, rgb_mask);
			const __m128i fc = _mm_shuffle_epi32(v0, 0);
			const __m128i diff = _mm_or_si128(
				_mm_or_si128(_mm_xor_si128(v0, fc), _mm_xor_si128(v1, fc)),
				_mm_or_si128(_mm_xor_si128(v2, fc), _mm_xor_si128(v3, fc)));
			if (etc1f_is_zero_sse41(diff))
			{
				const uint32_t rgb0 = (uint32_t)_mm_cvtsi128_si32(v0);
				pack_etc1_solid_inline_sse41(pBlock, rgb0 & 255U, (rgb0 >> 8) & 255U, (rgb0 >> 16) & 255U, state);
				return;
			}
		}

		// Deinterleave 16 RGBA pixels into r8, g8, b8 (row-major 0..15).
		const __m128i k_deint = _mm_setr_epi8(0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
		const __m128i t0 = etc1f_swizzle_safe_sse41(p0, k_deint);
		const __m128i t1 = etc1f_swizzle_safe_sse41(p1, k_deint);
		const __m128i t2 = etc1f_swizzle_safe_sse41(p2, k_deint);
		const __m128i t3 = etc1f_swizzle_safe_sse41(p3, k_deint);

		const __m128i rg01 = _mm_unpacklo_epi32(t0, t1);
		const __m128i rg23 = _mm_unpacklo_epi32(t2, t3);
		const __m128i b01 = _mm_unpackhi_epi32(t0, t1);
		const __m128i b23 = _mm_unpackhi_epi32(t2, t3);

		const __m128i r8 = _mm_unpacklo_epi64(rg01, rg23);
		const __m128i g8 = _mm_unpackhi_epi64(rg01, rg23);
		const __m128i b8 = _mm_unpacklo_epi64(b01, b23);

		const __m128i r_lo = etc1f_zext_lo_u8_u16_sse41(r8);
		const __m128i r_hi = etc1f_zext_hi_u8_u16_sse41(r8);
		const __m128i g_lo = etc1f_zext_lo_u8_u16_sse41(g8);
		const __m128i g_hi = etc1f_zext_hi_u8_u16_sse41(g8);
		const __m128i b_lo = etc1f_zext_lo_u8_u16_sse41(b8);
		const __m128i b_hi = etc1f_zext_hi_u8_u16_sse41(b8);

		// Chroma differences rg = r - g, bg = b - g in [-255, 255].
		const __m128i rg_lo = _mm_sub_epi16(r_lo, g_lo);
		const __m128i rg_hi = _mm_sub_epi16(r_hi, g_hi);
		const __m128i bg_lo = _mm_sub_epi16(b_lo, g_lo);
		const __m128i bg_hi = _mm_sub_epi16(b_hi, g_hi);

		const __m128i c2_p_lo = _mm_add_epi32(_mm_madd_epi16(rg_lo, rg_lo), _mm_madd_epi16(bg_lo, bg_lo));
		const __m128i c2_p_hi = _mm_add_epi32(_mm_madd_epi16(rg_hi, rg_hi), _mm_madd_epi16(bg_hi, bg_hi));
		const __m128i accum_c2 = etc1f_quad_to_hv_epi32_sse41(c2_p_lo, c2_p_hi);

		// total_c2 = TOP + BOT = accum_c2[2] + accum_c2[3].
		const int total_c2 = _mm_extract_epi32(accum_c2, 2) + _mm_extract_epi32(accum_c2, 3);
		if (total_c2 < 300)
		{
			// Deferred exact max_c2 < 32 check using unsigned saturating add (exact even when c2 = 130050 > 65535).
			const __m128i c2_sat_lo = _mm_adds_epu16(_mm_mullo_epi16(rg_lo, rg_lo), _mm_mullo_epi16(bg_lo, bg_lo));
			const __m128i c2_sat_hi = _mm_adds_epu16(_mm_mullo_epi16(rg_hi, rg_hi), _mm_mullo_epi16(bg_hi, bg_hi));
			const __m128i max_c2_v = _mm_max_epu16(c2_sat_lo, c2_sat_hi);
			if (etc1f_is_zero_sse41(_mm_subs_epu16(max_c2_v, _mm_set1_epi16(31))))
			{
				if (total_c2 == 0)
				{
					pack_etc1_grayscale_vec_sse41(pBlock, r8, true);
					return;
				}
				else
				{
					// Exact get_709_luma() = (13938*r + 46869*g + 4729*b + 32768) >> 16.
					// Using 46869*g = 14101*g - (-32768)*g so every coefficient fits in int16_t for madd_epi16.
					const __m128i k_rg = _mm_set1_epi32(13938 | (14101 << 16));
					const __m128i k_bg = _mm_setr_epi16(-4729, (short)-32768, -4729, (short)-32768, -4729, (short)-32768, -4729, (short)-32768);
					const __m128i k_rnd = _mm_set1_epi32(32768);

					const __m128i l0 = _mm_srli_epi32(_mm_add_epi32(_mm_sub_epi32(_mm_madd_epi16(_mm_unpacklo_epi16(r_lo, g_lo), k_rg), _mm_madd_epi16(_mm_unpacklo_epi16(b_lo, g_lo), k_bg)), k_rnd), 16);
					const __m128i l1 = _mm_srli_epi32(_mm_add_epi32(_mm_sub_epi32(_mm_madd_epi16(_mm_unpackhi_epi16(r_lo, g_lo), k_rg), _mm_madd_epi16(_mm_unpackhi_epi16(b_lo, g_lo), k_bg)), k_rnd), 16);
					const __m128i l2 = _mm_srli_epi32(_mm_add_epi32(_mm_sub_epi32(_mm_madd_epi16(_mm_unpacklo_epi16(r_hi, g_hi), k_rg), _mm_madd_epi16(_mm_unpacklo_epi16(b_hi, g_hi), k_bg)), k_rnd), 16);
					const __m128i l3 = _mm_srli_epi32(_mm_add_epi32(_mm_sub_epi32(_mm_madd_epi16(_mm_unpackhi_epi16(r_hi, g_hi), k_rg), _mm_madd_epi16(_mm_unpackhi_epi16(b_hi, g_hi), k_bg)), k_rnd), 16);

					const __m128i y709 = _mm_packus_epi16(_mm_packs_epi32(l0, l1), _mm_packs_epi32(l2, l3));
					pack_etc1_grayscale_vec_sse41(pBlock, y709, false);
					return;
				}
			}
		}

		// Exact y = (r + g + b + 1) / 3 == ((r + g + b + 1) * 21846) >> 16 for sum in [1, 766].
		const __m128i v_ones = _mm_set1_epi16(1);
		const __m128i v_div3 = _mm_set1_epi16(21846);
		const __m128i y_lo = _mm_mulhi_epi16(_mm_add_epi16(_mm_add_epi16(r_lo, g_lo), _mm_add_epi16(b_lo, v_ones)), v_div3);
		const __m128i y_hi = _mm_mulhi_epi16(_mm_add_epi16(_mm_add_epi16(r_hi, g_hi), _mm_add_epi16(b_hi, v_ones)), v_div3);

		// Quadrant luma sums and squared sums -> [LEFT, RIGHT, TOP, BOT].
		const __m128i accum_y = etc1f_quad_to_hv_epi32_sse41(_mm_madd_epi16(y_lo, v_ones), _mm_madd_epi16(y_hi, v_ones));
		const __m128i accum_y2 = etc1f_quad_to_hv_epi32_sse41(_mm_madd_epi16(y_lo, y_lo), _mm_madd_epi16(y_hi, y_hi));

		const __m128i var_y = _mm_max_epi32(_mm_setzero_si128(), _mm_sub_epi32(_mm_slli_epi32(accum_y2, 3), _mm_mullo_epi32(accum_y, accum_y)));
		const __m128 std_luma_v = _mm_sqrt_ps(_mm_mul_ps(_mm_cvtepi32_ps(var_y), _mm_set1_ps(1.0f / 64.0f)));
		const __m128 std_chroma_v = _mm_sqrt_ps(_mm_mul_ps(_mm_cvtepi32_ps(accum_c2), _mm_set1_ps(1.0f / 8.0f)));

		alignas(16) float std_luma[4], std_chroma[4];
		_mm_store_ps(std_luma, std_luma_v);
		_mm_store_ps(std_chroma, std_chroma_v);

		const float flip0_score = (std_luma[0] + std_luma[1]) * 2.0f + (std_chroma[0] + std_chroma[1]);
		const float flip1_score = (std_luma[2] + std_luma[3]) * 2.0f + (std_chroma[2] + std_chroma[3]);
		const uint32_t flip = (flip1_score < flip0_score) ? 1U : 0U;

		alignas(16) int accum_y_arr[4];
		_mm_store_si128(reinterpret_cast<__m128i*>(accum_y_arr), accum_y);
		const int mean8_y[2] = {
			(accum_y_arr[flip * 2 + 0] + 4) >> 3,
			(accum_y_arr[flip * 2 + 1] + 4) >> 3
		};

		const __m128i y8 = _mm_packus_epi16(y_lo, y_hi);
		__m128i y_sub, r_sub, g_sub, b_sub;
		if (flip)
		{
			y_sub = y8;
			r_sub = r8;
			g_sub = g8;
			b_sub = b8;
		}
		else
		{
			// Column-major order: [0..7] = left subblock in exact ETC1 bit order 0..7; [8..15] = right subblock in bit order 8..15.
			const __m128i k_col = _mm_setr_epi8(0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
			y_sub = etc1f_swizzle_safe_sse41(y8, k_col);
			r_sub = etc1f_swizzle_safe_sse41(r8, k_col);
			g_sub = etc1f_swizzle_safe_sse41(g8, k_col);
			b_sub = etc1f_swizzle_safe_sse41(b8, k_col);
		}

		int min_y[2], max_y[2];
		etc1f_minmax_halves_u8_sse41(y_sub, min_y[0], max_y[0], min_y[1], max_y[1]);

		int mean8_r_sum0, mean8_r_sum1, mean8_g_sum0, mean8_g_sum1, mean8_b_sum0, mean8_b_sum1;
		etc1f_sum_halves_u8_sse41(r_sub, mean8_r_sum0, mean8_r_sum1);
		etc1f_sum_halves_u8_sse41(g_sub, mean8_g_sum0, mean8_g_sum1);
		etc1f_sum_halves_u8_sse41(b_sub, mean8_b_sum0, mean8_b_sum1);

		const int mean8_r[2] = { (mean8_r_sum0 + 4) >> 3, (mean8_r_sum1 + 4) >> 3 };
		const int mean8_g[2] = { (mean8_g_sum0 + 4) >> 3, (mean8_g_sum1 + 4) >> 3 };
		const int mean8_b[2] = { (mean8_b_sum0 + 4) >> 3, (mean8_b_sum1 + 4) >> 3 };

		if (((max_y[0] - min_y[0]) < 8) && ((max_y[1] - min_y[1]) < 8))
		{
			const color_rgba subblock_means[2] = {
				color_rgba(mean8_r[0], mean8_g[0], mean8_b[0], 255),
				color_rgba(mean8_r[1], mean8_g[1], mean8_b[1], 255)
			};

			if (subblock_means[0] == subblock_means[1])
				pack_etc1_solid_inline_sse41(pBlock, (uint32_t)mean8_r[0], (uint32_t)mean8_g[0], (uint32_t)mean8_b[0], state);
			else
				pack_etc1_solid_subblocks_sse41(pBlock, pPixels, subblock_means, flip);

			return;
		}

		// Precompute Candidate 0 & Candidate 1 half-spans so all 4 stddev buckets share 1 4-lane IEEE-754 div/mul/ceil.
		const int hs_c0[2] = {
			basisu::maximum<int>(max_y[0] - mean8_y[0], mean8_y[0] - min_y[0]),
			basisu::maximum<int>(max_y[1] - mean8_y[1], mean8_y[1] - min_y[1])
		};
		const int mid_y[2] = {
			(min_y[0] + max_y[0] + 1) >> 1,
			(min_y[1] + max_y[1] + 1) >> 1
		};
		int mr[2], mg[2], mb[2], base_y1[2], hs_c1[2];
		for (uint32_t i = 0; i < 2; i++)
		{
			const int raw_shift = mid_y[i] - mean8_y[i];
			const int min_c = basisu::minimum(mean8_r[i], mean8_g[i], mean8_b[i]);
			const int max_c = basisu::maximum(mean8_r[i], mean8_g[i], mean8_b[i]);
			const int eff_shift = basisu::clamp<int>(raw_shift, -min_c, 255 - max_c);
			base_y1[i] = mean8_y[i] + eff_shift;
			mr[i] = mean8_r[i] + eff_shift;
			mg[i] = mean8_g[i] + eff_shift;
			mb[i] = mean8_b[i] + eff_shift;
			hs_c1[i] = basisu::maximum<int>(max_y[i] - base_y1[i], base_y1[i] - min_y[i]);
		}

		const __m128 v_sdy4 = flip
			? _mm_shuffle_ps(std_luma_v, std_luma_v, _MM_SHUFFLE(3, 2, 3, 2))
			: _mm_shuffle_ps(std_luma_v, std_luma_v, _MM_SHUFFLE(1, 0, 1, 0));
		const __m128i v_sd4 = etc1f_stddev_buckets4_sse41(v_sdy4, _mm_setr_epi32(hs_c0[0], hs_c0[1], hs_c1[0], hs_c1[1]));
		alignas(16) int sd4[4];
		_mm_store_si128(reinterpret_cast<__m128i*>(sd4), v_sd4);

		// Candidate 0: baseline mean-centered base color with pure chroma-spread correlated rounding.
		etc1_rgb_cand c0;
		c0.mod[0] = g_etc1_mod_tabs[basisu::clamp<int>(hs_c0[0], 1, 255)][sd4[0]];
		c0.mod[1] = g_etc1_mod_tabs[basisu::clamp<int>(hs_c0[1], 1, 255)][sd4[1]];
		etc1f_corr_round_555_sse41(mean8_r[0], mean8_g[0], mean8_b[0], c0.q_r[0], c0.q_g[0], c0.q_b[0]);
		etc1f_corr_round_555_sse41(mean8_r[1], mean8_g[1], mean8_b[1], c0.q_r[1], c0.q_g[1], c0.q_b[1]);

		const int dr0 = c0.q_r[1] - c0.q_r[0];
		const int dg0 = c0.q_g[1] - c0.q_g[0];
		const int db0 = c0.q_b[1] - c0.q_b[0];
		c0.is_444 = (((uint32_t)(dr0 + 4) | (uint32_t)(dg0 + 4) | (uint32_t)(db0 + 4)) > 7U);
		bool near_diff = false;
		if (c0.is_444)
		{
			const int er = (dr0 > 3) ? (dr0 - 3) : ((dr0 < -4) ? (-4 - dr0) : 0);
			const int eg = (dg0 > 3) ? (dg0 - 3) : ((dg0 < -4) ? (-4 - dg0) : 0);
			const int eb = (db0 > 3) ? (db0 - 3) : ((db0 < -4) ? (-4 - db0) : 0);
			near_diff = (basisu::maximum(er, eg, eb) <= 2);
			for (uint32_t i = 0; i < 2; i++)
			{
				etc1f_corr_round_444_sse41(mean8_r[i], mean8_g[i], mean8_b[i], c0.q_r[i], c0.q_g[i], c0.q_b[i]);
				c0.b8_r[i] = expand4(c0.q_r[i]);
				c0.b8_g[i] = expand4(c0.q_g[i]);
				c0.b8_b[i] = expand4(c0.q_b[i]);
			}
		}
		else
		{
			for (uint32_t i = 0; i < 2; i++)
			{
				c0.b8_r[i] = expand5(c0.q_r[i]);
				c0.b8_g[i] = expand5(c0.q_g[i]);
				c0.b8_b[i] = expand5(c0.q_b[i]);
			}
		}

		const int MID_SKEW_THRESH = 8;
		const bool want_c1 = (basisu::iabs(mid_y[0] - mean8_y[0]) >= MID_SKEW_THRESH) ||
			(basisu::iabs(mid_y[1] - mean8_y[1]) >= MID_SKEW_THRESH) || near_diff;

		if (!want_c1)
		{
			etc1f_write_and_pack_rgb_fast_sse41(pBlock, flip, c0, r_lo, r_hi, g_lo, g_hi, b_lo, b_hi);
			return;
		}

		// Candidate 1: hue-preserving midrange shift + 4*J + S^2 correlated rounding + mod 6->7 + balanced clamped-555.
		etc1_rgb_cand c1;
		for (uint32_t i = 0; i < 2; i++)
		{
			const int sd = sd4[2 + i];
			uint32_t m = g_etc1_mod_tabs[basisu::clamp<int>(hs_c1[i], 1, 255)][sd];
			if ((m == 6) && (sd >= 5))
			{
				const int e6 = basisu::iabs(min_y[i] - clamp255(base_y1[i] - 106)) + basisu::iabs(max_y[i] - clamp255(base_y1[i] + 106));
				const int e7 = basisu::iabs(min_y[i] - clamp255(base_y1[i] - 183)) + basisu::iabs(max_y[i] - clamp255(base_y1[i] + 183));
				if (e7 < e6) m = 7;
			}
			c1.mod[i] = m;
			etc1f_corr_round_555_luma_sse41(mr[i], mg[i], mb[i], c1.q_r[i], c1.q_g[i], c1.q_b[i]);
		}

		const int dr1 = c1.q_r[1] - c1.q_r[0];
		const int dg1 = c1.q_g[1] - c1.q_g[0];
		const int db1 = c1.q_b[1] - c1.q_b[0];
		c1.is_444 = (((uint32_t)(dr1 + 4) | (uint32_t)(dg1 + 4) | (uint32_t)(db1 + 4)) > 7U);
		if (c1.is_444)
		{
			int m4_r[2], m4_g[2], m4_b[2];
			for (uint32_t i = 0; i < 2; i++)
				etc1f_corr_round_444_luma_sse41(mr[i], mg[i], mb[i], m4_r[i], m4_g[i], m4_b[i]);

			const int er = (dr1 > 3) ? (dr1 - 3) : ((dr1 < -4) ? (-4 - dr1) : 0);
			const int eg = (dg1 > 3) ? (dg1 - 3) : ((dg1 < -4) ? (-4 - dg1) : 0);
			const int eb = (db1 > 3) ? (db1 - 3) : ((db1 < -4) ? (-4 - db1) : 0);
			if (basisu::maximum(er, eg, eb) <= 2)
			{
				auto clamp_pair5 = [](int m0, int m1, int t0, int t1, int& o0, int& o1)
				{
					const int d = m1 - m0;
					if (d == 4)
					{
						const int e_dn = basisu::squarei(expand5(m0) - t0) + basisu::squarei(expand5(m0 + 3) - t1);
						const int e_up = basisu::squarei(expand5(m0 + 1) - t0) + basisu::squarei(expand5(m1) - t1);
						if (e_up < e_dn) { o0 = m0 + 1; o1 = m1; }
						else             { o0 = m0; o1 = m0 + 3; }
					}
					else if (d == 5)  { o0 = m0 + 1; o1 = m1 - 1; }
					else if (d == -5)
					{
						const int e_up = basisu::squarei(expand5(m0) - t0) + basisu::squarei(expand5(m0 - 4) - t1);
						const int e_dn = basisu::squarei(expand5(m0 - 1) - t0) + basisu::squarei(expand5(m1) - t1);
						if (e_dn < e_up) { o0 = m0 - 1; o1 = m1; }
						else             { o0 = m0; o1 = m0 - 4; }
					}
					else if (d == -6) { o0 = m0 - 1; o1 = m1 + 1; }
					else              { o0 = m0; o1 = m1; }
					BASIST_ASSERT((o0 >= 0) && (o0 <= 31) && (o1 >= 0) && (o1 <= 31));
					BASIST_ASSERT(((o1 - o0) >= -4) && ((o1 - o0) <= 3));
				};
				int c5_r[2], c5_g[2], c5_b[2];
				clamp_pair5(c1.q_r[0], c1.q_r[1], mr[0], mr[1], c5_r[0], c5_r[1]);
				clamp_pair5(c1.q_g[0], c1.q_g[1], mg[0], mg[1], c5_g[0], c5_g[1]);
				clamp_pair5(c1.q_b[0], c1.q_b[1], mb[0], mb[1], c5_b[0], c5_b[1]);

				auto bcost = [](int eR, int eG, int eB) -> int
				{
					const int S = eR + eG + eB;
					const int J = basisu::squarei(eR - eG) + basisu::squarei(eG - eB) + basisu::squarei(eB - eR);
					return 4 * J + S * S;
				};
				int cost5 = 0, cost4 = 0;
				for (uint32_t i = 0; i < 2; i++)
				{
					cost5 += bcost(mr[i] - expand5(c5_r[i]), mg[i] - expand5(c5_g[i]), mb[i] - expand5(c5_b[i]));
					cost4 += bcost(mr[i] - expand4(m4_r[i]), mg[i] - expand4(m4_g[i]), mb[i] - expand4(m4_b[i]));
				}
				if (cost5 < cost4)
				{
					c1.q_r[0] = c5_r[0]; c1.q_r[1] = c5_r[1];
					c1.q_g[0] = c5_g[0]; c1.q_g[1] = c5_g[1];
					c1.q_b[0] = c5_b[0]; c1.q_b[1] = c5_b[1];
					c1.is_444 = false;
				}
			}

			if (c1.is_444)
			{
				for (uint32_t i = 0; i < 2; i++)
				{
					c1.q_r[i] = m4_r[i]; c1.q_g[i] = m4_g[i]; c1.q_b[i] = m4_b[i];
					c1.b8_r[i] = expand4(m4_r[i]);
					c1.b8_g[i] = expand4(m4_g[i]);
					c1.b8_b[i] = expand4(m4_b[i]);
				}
			}
			else
			{
				for (uint32_t i = 0; i < 2; i++)
				{
					c1.b8_r[i] = expand5(c1.q_r[i]);
					c1.b8_g[i] = expand5(c1.q_g[i]);
					c1.b8_b[i] = expand5(c1.q_b[i]);
				}
			}
		}
		else
		{
			for (uint32_t i = 0; i < 2; i++)
			{
				c1.b8_r[i] = expand5(c1.q_r[i]);
				c1.b8_g[i] = expand5(c1.q_g[i]);
				c1.b8_b[i] = expand5(c1.q_b[i]);
			}
		}

		const bool same0 = (c0.b8_r[0] == c1.b8_r[0]) && (c0.b8_g[0] == c1.b8_g[0]) && (c0.b8_b[0] == c1.b8_b[0]) && (c0.mod[0] == c1.mod[0]);
		const bool same1 = (c0.b8_r[1] == c1.b8_r[1]) && (c0.b8_g[1] == c1.b8_g[1]) && (c0.b8_b[1] == c1.b8_b[1]) && (c0.mod[1] == c1.mod[1]);

		if (same0 && same1)
		{
			etc1f_write_and_pack_rgb_fast_sse41(pBlock, flip, c0, r_lo, r_hi, g_lo, g_hi, b_lo, b_hi);
			return;
		}

		BASIST_ETC1F_SIMD_DISPATCH_HOOK(cETC1FSimd_PackETC1Skewed);

		uint32_t sse0[2] = { 0, 0 }, sse1[2] = { 0, 0 };
		uint16_t l0[2] = { 0, 0 }, h0[2] = { 0, 0 };
		uint16_t l1[2] = { 0, 0 }, h1[2] = { 0, 0 };

		{
			const __m128i sr0 = flip ? r_lo : etc1f_zext_lo_u8_u16_sse41(r_sub);
			const __m128i sg0 = flip ? g_lo : etc1f_zext_lo_u8_u16_sse41(g_sub);
			const __m128i sb0 = flip ? b_lo : etc1f_zext_lo_u8_u16_sse41(b_sub);
			const __m128i proj0 = _mm_add_epi16(_mm_slli_epi16(_mm_add_epi16(sr0, sg0), 1), _mm_add_epi16(sg0, sb0));
			if (same0)
			{
				etc1f_pack_subblock_rgb_8_sse41(proj0, flip, 0, c0.b8_r[0], c0.b8_g[0], c0.b8_b[0], c0.mod[0], l0[0], h0[0]);
				l1[0] = l0[0]; h1[0] = h0[0];
			}
			else
			{
				sse0[0] = etc1f_eval_and_pack_subblock_rgb_8_sse41(sr0, sg0, sb0, proj0, flip, 0, c0.b8_r[0], c0.b8_g[0], c0.b8_b[0], c0.mod[0], l0[0], h0[0]);
				sse1[0] = etc1f_eval_and_pack_subblock_rgb_8_sse41(sr0, sg0, sb0, proj0, flip, 0, c1.b8_r[0], c1.b8_g[0], c1.b8_b[0], c1.mod[0], l1[0], h1[0]);
			}
		}

		{
			const __m128i sr1 = flip ? r_hi : etc1f_zext_hi_u8_u16_sse41(r_sub);
			const __m128i sg1 = flip ? g_hi : etc1f_zext_hi_u8_u16_sse41(g_sub);
			const __m128i sb1 = flip ? b_hi : etc1f_zext_hi_u8_u16_sse41(b_sub);
			const __m128i proj1 = _mm_add_epi16(_mm_slli_epi16(_mm_add_epi16(sr1, sg1), 1), _mm_add_epi16(sg1, sb1));
			if (same1)
			{
				etc1f_pack_subblock_rgb_8_sse41(proj1, flip, 1, c0.b8_r[1], c0.b8_g[1], c0.b8_b[1], c0.mod[1], l0[1], h0[1]);
				l1[1] = l0[1]; h1[1] = h0[1];
			}
			else
			{
				sse0[1] = etc1f_eval_and_pack_subblock_rgb_8_sse41(sr1, sg1, sb1, proj1, flip, 1, c0.b8_r[1], c0.b8_g[1], c0.b8_b[1], c0.mod[1], l0[1], h0[1]);
				sse1[1] = etc1f_eval_and_pack_subblock_rgb_8_sse41(sr1, sg1, sb1, proj1, flip, 1, c1.b8_r[1], c1.b8_g[1], c1.b8_b[1], c1.mod[1], l1[1], h1[1]);
			}
		}

		const bool pick1_s0 = (sse1[0] < sse0[0]);
		const bool pick1_s1 = (sse1[1] < sse0[1]);

		if (!pick1_s0 && !pick1_s1)
		{
			write_rgb_block_bytes(pBlock, flip, c0, (uint16_t)(l0[0] | l0[1]), (uint16_t)(h0[0] | h0[1]));
			return;
		}
		if (pick1_s0 && pick1_s1)
		{
			write_rgb_block_bytes(pBlock, flip, c1, (uint16_t)(l1[0] | l1[1]), (uint16_t)(h1[0] | h1[1]));
			return;
		}

		const etc1_rgb_cand& a0 = pick1_s0 ? c1 : c0;
		const etc1_rgb_cand& a1 = pick1_s1 ? c1 : c0;
		bool hybrid_ok = false;
		if (c0.is_444 && c1.is_444)
			hybrid_ok = true;
		else if (!c0.is_444 && !c1.is_444)
		{
			const int dr = a1.q_r[1] - a0.q_r[0];
			const int dg = a1.q_g[1] - a0.q_g[0];
			const int db = a1.q_b[1] - a0.q_b[0];
			if (((uint32_t)(dr + 4) | (uint32_t)(dg + 4) | (uint32_t)(db + 4)) <= 7U)
				hybrid_ok = true;
		}
		if (hybrid_ok)
		{
			etc1_rgb_cand best_cand;
			best_cand.is_444 = c0.is_444;
			best_cand.q_r[0] = a0.q_r[0]; best_cand.q_g[0] = a0.q_g[0]; best_cand.q_b[0] = a0.q_b[0];
			best_cand.b8_r[0] = a0.b8_r[0]; best_cand.b8_g[0] = a0.b8_g[0]; best_cand.b8_b[0] = a0.b8_b[0];
			best_cand.mod[0] = a0.mod[0];
			best_cand.q_r[1] = a1.q_r[1]; best_cand.q_g[1] = a1.q_g[1]; best_cand.q_b[1] = a1.q_b[1];
			best_cand.b8_r[1] = a1.b8_r[1]; best_cand.b8_g[1] = a1.b8_g[1]; best_cand.b8_b[1] = a1.b8_b[1];
			best_cand.mod[1] = a1.mod[1];
			write_rgb_block_bytes(pBlock, flip, best_cand,
				(uint16_t)((pick1_s0 ? l1[0] : l0[0]) | (pick1_s1 ? l1[1] : l0[1])),
				(uint16_t)((pick1_s0 ? h1[0] : h0[0]) | (pick1_s1 ? h1[1] : h0[1])));
			return;
		}
		if ((sse1[0] + sse1[1]) < (sse0[0] + sse0[1]))
		{
			write_rgb_block_bytes(pBlock, flip, c1, (uint16_t)(l1[0] | l1[1]), (uint16_t)(h1[0] | h1[1]));
			return;
		}
		write_rgb_block_bytes(pBlock, flip, c0, (uint16_t)(l0[0] | l0[1]), (uint16_t)(h0[0] | h0[1]));
	}
