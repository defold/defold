// basisu_etc2f_sse41.inl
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
// 100% first-party, 100% bit-exact SSE 4.1 / WASM SIMD128 kernels for etc2f
// (compute_stats, etc1_block_sse, planar_sse, analyze_th, finish_th, solid_search, exact_mean_search).
// Zero WASM_SIMD_COMPAT_SLOW fallbacks.
// Included ONCE from basisu_etc2f.inl inside namespace basist::etc2f under
// #if BASISD_TRANSCODER_SIMD && !BASISD_IS_BIG_ENDIAN && BASISD_TRANSCODER_SSE.

	static BASISU_FORCE_INLINE __m128i etc2f_load16_sse41(const void* p)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_v128_load(p);
#else
		return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
#endif
	}

	static BASISU_FORCE_INLINE __m128i etc2f_load8_sse41(const void* p)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_v128_load64_zero(p);
#else
		return _mm_loadl_epi64(reinterpret_cast<const __m128i*>(p));
#endif
	}

	static BASISU_FORCE_INLINE bool etc2f_is_zero_sse41(__m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return !wasm_v128_any_true((v128_t)v);
#else
		return _mm_testz_si128(v, v) != 0;
#endif
	}

	static BASISU_FORCE_INLINE __m128i etc2f_zext_lo_u8_u16_sse41(__m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_u16x8_extend_low_u8x16((v128_t)v);
#else
		return _mm_cvtepu8_epi16(v);
#endif
	}

	static BASISU_FORCE_INLINE __m128i etc2f_zext_hi_u8_u16_sse41(__m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_u16x8_extend_high_u8x16((v128_t)v);
#else
		return _mm_unpackhi_epi8(v, _mm_setzero_si128());
#endif
	}

	static BASISU_FORCE_INLINE __m128i etc2f_swizzle_safe_sse41(__m128i tbl, __m128i idx)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		// Caller guarantees all index lanes are in [0, 15].
		return (__m128i)wasm_i8x16_swizzle((v128_t)tbl, (v128_t)idx);
#else
		return _mm_shuffle_epi8(tbl, idx);
#endif
	}

	static BASISU_FORCE_INLINE __m128i etc2f_blendv_epi8_sse41(__m128i a, __m128i b, __m128i mask)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		// Caller guarantees every mask byte is 0x00 or 0xFF.
		return (__m128i)wasm_v128_bitselect((v128_t)b, (v128_t)a, (v128_t)mask);
#else
		return _mm_blendv_epi8(a, b, mask);
#endif
	}

	static BASISU_FORCE_INLINE uint32_t etc2f_movemask_epi8_sse41(__m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (uint32_t)wasm_i8x16_bitmask((v128_t)v);
#else
		return (uint32_t)_mm_movemask_epi8(v);
#endif
	}

	static BASISU_FORCE_INLINE int etc2f_hsum_u8_sse41(__m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		const v128_t s16 = wasm_u16x8_extadd_pairwise_u8x16((v128_t)v);
		const v128_t s32 = wasm_u32x4_extadd_pairwise_u16x8(s16);
		const v128_t s64 = wasm_i32x4_add(s32, wasm_i32x4_shuffle(s32, s32, 2, 3, 0, 1));
		return (int)(wasm_u32x4_extract_lane(s64, 0) + wasm_u32x4_extract_lane(s64, 1));
#else
		const __m128i s = _mm_sad_epu8(v, _mm_setzero_si128());
		return _mm_cvtsi128_si32(s) + _mm_extract_epi32(s, 2);
#endif
	}

	static BASISU_FORCE_INLINE int etc2f_hsum_epi32_sse41(__m128i v)
	{
		__m128i s = _mm_add_epi32(v, _mm_shuffle_epi32(v, _MM_SHUFFLE(1, 0, 3, 2)));
		s = _mm_add_epi32(s, _mm_shuffle_epi32(s, _MM_SHUFFLE(2, 3, 0, 1)));
		return _mm_cvtsi128_si32(s);
	}

	static BASISU_FORCE_INLINE int etc2f_hsum_epi16_sse41(__m128i v)
	{
		return etc2f_hsum_epi32_sse41(_mm_madd_epi16(v, _mm_set1_epi16(1)));
	}

	static BASISU_FORCE_INLINE int etc2f_hmin_epi16_sse41(__m128i v)
	{
		__m128i m = _mm_min_epi16(v, _mm_shuffle_epi32(v, _MM_SHUFFLE(1, 0, 3, 2)));
		m = _mm_min_epi16(m, _mm_shuffle_epi32(m, _MM_SHUFFLE(2, 3, 0, 1)));
		m = _mm_min_epi16(m, _mm_shufflelo_epi16(m, _MM_SHUFFLE(2, 3, 0, 1)));
		return (int)(int16_t)_mm_cvtsi128_si32(m);
	}

	static BASISU_FORCE_INLINE int etc2f_hmax_epi16_sse41(__m128i v)
	{
		__m128i m = _mm_max_epi16(v, _mm_shuffle_epi32(v, _MM_SHUFFLE(1, 0, 3, 2)));
		m = _mm_max_epi16(m, _mm_shuffle_epi32(m, _MM_SHUFFLE(2, 3, 0, 1)));
		m = _mm_max_epi16(m, _mm_shufflelo_epi16(m, _MM_SHUFFLE(2, 3, 0, 1)));
		return (int)(int16_t)_mm_cvtsi128_si32(m);
	}

	static BASISU_FORCE_INLINE uint32_t etc2f_hmin_u16_sse41(__m128i v)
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

	static BASISU_FORCE_INLINE uint32_t etc2f_hmin_u32_sse41(__m128i v)
	{
		__m128i m = _mm_min_epu32(v, _mm_shuffle_epi32(v, _MM_SHUFFLE(1, 0, 3, 2)));
		m = _mm_min_epu32(m, _mm_shuffle_epi32(m, _MM_SHUFFLE(2, 3, 0, 1)));
		return (uint32_t)_mm_cvtsi128_si32(m);
	}

	static BASISU_FORCE_INLINE int etc2f_hmin_s32_sse41(__m128i v)
	{
		__m128i m = _mm_min_epi32(v, _mm_shuffle_epi32(v, _MM_SHUFFLE(1, 0, 3, 2)));
		m = _mm_min_epi32(m, _mm_shuffle_epi32(m, _MM_SHUFFLE(2, 3, 0, 1)));
		return _mm_cvtsi128_si32(m);
	}

	// Deinterleaves 16 RGBA pixels (64 bytes, arbitrary alignment) into R, G, B 16-byte vectors (alpha ignored).
	static BASISU_FORCE_INLINE void etc2f_deinterleave_rgb_sse41(const color_rgba* pPixels, __m128i& r8, __m128i& g8, __m128i& b8)
	{
		const uint8_t* pSrc = reinterpret_cast<const uint8_t*>(pPixels);
		const __m128i p0 = etc2f_load16_sse41(pSrc);
		const __m128i p1 = etc2f_load16_sse41(pSrc + 16);
		const __m128i p2 = etc2f_load16_sse41(pSrc + 32);
		const __m128i p3 = etc2f_load16_sse41(pSrc + 48);

#if BASISD_TRANSCODER_WASM_SIMD
		const __m128i t0 = (__m128i)wasm_i8x16_shuffle((v128_t)p0, (v128_t)p0, 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
		const __m128i t1 = (__m128i)wasm_i8x16_shuffle((v128_t)p1, (v128_t)p1, 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
		const __m128i t2 = (__m128i)wasm_i8x16_shuffle((v128_t)p2, (v128_t)p2, 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
		const __m128i t3 = (__m128i)wasm_i8x16_shuffle((v128_t)p3, (v128_t)p3, 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
#else
		const __m128i k_shuf = _mm_setr_epi8(0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, -1, -1, -1, -1);
		const __m128i t0 = _mm_shuffle_epi8(p0, k_shuf);
		const __m128i t1 = _mm_shuffle_epi8(p1, k_shuf);
		const __m128i t2 = _mm_shuffle_epi8(p2, k_shuf);
		const __m128i t3 = _mm_shuffle_epi8(p3, k_shuf);
#endif
		const __m128i rg01 = _mm_unpacklo_epi32(t0, t1);
		const __m128i rg23 = _mm_unpacklo_epi32(t2, t3);
		r8 = _mm_unpacklo_epi64(rg01, rg23);
		g8 = _mm_unpackhi_epi64(rg01, rg23);

		const __m128i b01 = _mm_unpackhi_epi32(t0, t1);
		const __m128i b23 = _mm_unpackhi_epi32(t2, t3);
		b8 = _mm_unpacklo_epi64(b01, b23);
	}

	// Accumulates exact squared differences sum_{i=0..15} (a[i] - b[i])^2 into acc32 (4 x int32 lanes).
	static BASISU_FORCE_INLINE __m128i etc2f_acc_u8_sse_sse41(__m128i acc32, __m128i a, __m128i b)
	{
		const __m128i d8 = _mm_sub_epi8(_mm_max_epu8(a, b), _mm_min_epu8(a, b));
		const __m128i d_lo = etc2f_zext_lo_u8_u16_sse41(d8);
		const __m128i d_hi = etc2f_zext_hi_u8_u16_sse41(d8);
		acc32 = _mm_add_epi32(acc32, _mm_madd_epi16(d_lo, d_lo));
		return _mm_add_epi32(acc32, _mm_madd_epi16(d_hi, d_hi));
	}

	//------------------------------------------------------------------------------------------------
	// Kernel 1: Exact RGB SSE of a plain ETC1 block

	static uint32_t etc1_block_sse_sse41(const uint8_t* pBlock, __m128i r8, __m128i g8, __m128i b8)
	{
		BASIST_ETC2F_SIMD_DISPATCH_HOOK(cETC2FSimd_ETC1BlockSSE);

		const uint32_t b0 = pBlock[0], b1 = pBlock[1], b2 = pBlock[2], b3 = pBlock[3];
		int base8_r[2], base8_g[2], base8_b[2];
		if (b3 & 2)
		{
			base8_r[0] = etc1f::dequant5(b0 >> 3);
			base8_r[1] = etc1f::dequant5((uint32_t)basisu::clamp<int>((int)(b0 >> 3) + (((int)(b0 & 7) ^ 4) - 4), 0, 31));
			base8_g[0] = etc1f::dequant5(b1 >> 3);
			base8_g[1] = etc1f::dequant5((uint32_t)basisu::clamp<int>((int)(b1 >> 3) + (((int)(b1 & 7) ^ 4) - 4), 0, 31));
			base8_b[0] = etc1f::dequant5(b2 >> 3);
			base8_b[1] = etc1f::dequant5((uint32_t)basisu::clamp<int>((int)(b2 >> 3) + (((int)(b2 & 7) ^ 4) - 4), 0, 31));
		}
		else
		{
			base8_r[0] = etc1f::dequant4(b0 >> 4);
			base8_r[1] = etc1f::dequant4(b0 & 15);
			base8_g[0] = etc1f::dequant4(b1 >> 4);
			base8_g[1] = etc1f::dequant4(b1 & 15);
			base8_b[0] = etc1f::dequant4(b2 >> 4);
			base8_b[1] = etc1f::dequant4(b2 & 15);
		}

		// Build 8-entry palettes [sub0(s=0..3), sub1(s=0..3)] in ETC1 selector order.
		const __m128i off0 = etc2f_load8_sse41(&g_etc1_inten_sel_order[b3 >> 5][0]);
		const __m128i off1 = etc2f_load8_sse41(&g_etc1_inten_sel_order[(b3 >> 2) & 7][0]);
		const __m128i v_off = _mm_unpacklo_epi64(off0, off1);
		const __m128i zero = _mm_setzero_si128();

		const __m128i vr_base = _mm_unpacklo_epi64(_mm_set1_epi16((short)base8_r[0]), _mm_set1_epi16((short)base8_r[1]));
		const __m128i vg_base = _mm_unpacklo_epi64(_mm_set1_epi16((short)base8_g[0]), _mm_set1_epi16((short)base8_g[1]));
		const __m128i vb_base = _mm_unpacklo_epi64(_mm_set1_epi16((short)base8_b[0]), _mm_set1_epi16((short)base8_b[1]));

		const __m128i pal_r = _mm_packus_epi16(_mm_add_epi16(vr_base, v_off), zero);
		const __m128i pal_g = _mm_packus_epi16(_mm_add_epi16(vg_base, v_off), zero);
		const __m128i pal_b = _mm_packus_epi16(_mm_add_epi16(vb_base, v_off), zero);

		// Unpack 16 column-major selector bits from pBlock[4..7] directly into 16 row-major palette indices [0..7].
		const uint32_t msb_w = (uint32_t)pBlock[5] | ((uint32_t)pBlock[5] << 8) | ((uint32_t)pBlock[4] << 16) | ((uint32_t)pBlock[4] << 24);
		const uint32_t lsb_w = (uint32_t)pBlock[7] | ((uint32_t)pBlock[7] << 8) | ((uint32_t)pBlock[6] << 16) | ((uint32_t)pBlock[6] << 24);
		const __m128i v_msb = _mm_set1_epi32((int)msb_w);
		const __m128i v_lsb = _mm_set1_epi32((int)lsb_w);
		const __m128i k_bits = _mm_setr_epi8(
			(char)0x01, (char)0x10, (char)0x01, (char)0x10,
			(char)0x02, (char)0x20, (char)0x02, (char)0x20,
			(char)0x04, (char)0x40, (char)0x04, (char)0x40,
			(char)0x08, (char)-128, (char)0x08, (char)-128);

		const __m128i msb_set = _mm_cmpeq_epi8(_mm_and_si128(v_msb, k_bits), k_bits);
		const __m128i lsb_set = _mm_cmpeq_epi8(_mm_and_si128(v_lsb, k_bits), k_bits);
		const __m128i sub_off = (b3 & 1)
			? _mm_setr_epi8(0, 0, 0, 0, 0, 0, 0, 0, 4, 4, 4, 4, 4, 4, 4, 4)
			: _mm_setr_epi8(0, 0, 4, 4, 0, 0, 4, 4, 0, 0, 4, 4, 0, 0, 4, 4);

		const __m128i idx = _mm_or_si128(sub_off,
			_mm_or_si128(_mm_and_si128(msb_set, _mm_set1_epi8(2)), _mm_and_si128(lsb_set, _mm_set1_epi8(1))));

		const __m128i pr8 = etc2f_swizzle_safe_sse41(pal_r, idx);
		const __m128i pg8 = etc2f_swizzle_safe_sse41(pal_g, idx);
		const __m128i pb8 = etc2f_swizzle_safe_sse41(pal_b, idx);

		__m128i acc = zero;
		acc = etc2f_acc_u8_sse_sse41(acc, pr8, r8);
		acc = etc2f_acc_u8_sse_sse41(acc, pg8, g8);
		acc = etc2f_acc_u8_sse_sse41(acc, pb8, b8);
		return (uint32_t)etc2f_hsum_epi32_sse41(acc);
	}

	//------------------------------------------------------------------------------------------------
	// Kernel 2: Single-pass block statistics & plane moments

	static void compute_stats_sse41(__m128i r8, __m128i g8, __m128i b8, block_stats& st)
	{
		BASIST_ETC2F_SIMD_DISPATCH_HOOK(cETC2FSimd_ComputeStats);

		const int sr = etc2f_hsum_u8_sse41(r8);
		const int sg = etc2f_hsum_u8_sse41(g8);
		const int sb = etc2f_hsum_u8_sse41(b8);

		const __m128i r_lo = etc2f_zext_lo_u8_u16_sse41(r8);
		const __m128i r_hi = etc2f_zext_hi_u8_u16_sse41(r8);
		const __m128i g_lo = etc2f_zext_lo_u8_u16_sse41(g8);
		const __m128i g_hi = etc2f_zext_hi_u8_u16_sse41(g8);
		const __m128i b_lo = etc2f_zext_lo_u8_u16_sse41(b8);
		const __m128i b_hi = etc2f_zext_hi_u8_u16_sse41(b8);

		const __m128i s_lo = _mm_add_epi16(_mm_add_epi16(r_lo, g_lo), b_lo);
		const __m128i s_hi = _mm_add_epi16(_mm_add_epi16(r_hi, g_hi), b_hi);

		const int mins = etc2f_hmin_epi16_sse41(_mm_min_epi16(s_lo, s_hi));
		const int maxs = etc2f_hmax_epi16_sse41(_mm_max_epi16(s_lo, s_hi));

		const __m128i q_v = _mm_add_epi32(
			_mm_add_epi32(_mm_add_epi32(_mm_madd_epi16(r_lo, r_lo), _mm_madd_epi16(r_hi, r_hi)),
				_mm_add_epi32(_mm_madd_epi16(g_lo, g_lo), _mm_madd_epi16(g_hi, g_hi))),
			_mm_add_epi32(_mm_madd_epi16(b_lo, b_lo), _mm_madd_epi16(b_hi, b_hi)));
		const int q = etc2f_hsum_epi32_sse41(q_v);

		const int qs = etc2f_hsum_epi32_sse41(_mm_add_epi32(_mm_madd_epi16(s_lo, s_lo), _mm_madd_epi16(s_hi, s_hi)));

		const __m128i k_wx = _mm_setr_epi16(-3, -1, 1, 3, -3, -1, 1, 3);
		const __m128i k_wy_lo = _mm_setr_epi16(-3, -3, -3, -3, -1, -1, -1, -1);
		const __m128i k_wy_hi = _mm_setr_epi16(1, 1, 1, 1, 3, 3, 3, 3);

		const int pxr = etc2f_hsum_epi32_sse41(_mm_madd_epi16(_mm_add_epi16(r_lo, r_hi), k_wx));
		const int pxg = etc2f_hsum_epi32_sse41(_mm_madd_epi16(_mm_add_epi16(g_lo, g_hi), k_wx));
		const int pxb = etc2f_hsum_epi32_sse41(_mm_madd_epi16(_mm_add_epi16(b_lo, b_hi), k_wx));

		const int pyr = etc2f_hsum_epi32_sse41(_mm_add_epi32(_mm_madd_epi16(r_lo, k_wy_lo), _mm_madd_epi16(r_hi, k_wy_hi)));
		const int pyg = etc2f_hsum_epi32_sse41(_mm_add_epi32(_mm_madd_epi16(g_lo, k_wy_lo), _mm_madd_epi16(g_hi, k_wy_hi)));
		const int pyb = etc2f_hsum_epi32_sse41(_mm_add_epi32(_mm_madd_epi16(b_lo, k_wy_lo), _mm_madd_epi16(b_hi, k_wy_hi)));

		st.m_sum[0] = sr; st.m_sum[1] = sg; st.m_sum[2] = sb;
		st.m_min_s = mins; st.m_max_s = maxs;
		st.m_px[0] = pxr; st.m_px[1] = pxg; st.m_px[2] = pxb;
		st.m_py[0] = pyr; st.m_py[1] = pyg; st.m_py[2] = pyb;

		const int ss = sr + sg + sb;
		const int sse16 = 16 * q - (sr * sr + sg * sg + sb * sb);
		st.m_sse16 = sse16;
		st.m_sse_total = sse16 >> 4;
		const int luma16 = (16 * qs - ss * ss) / 3;
		st.m_chroma_sse = basisu::maximum(0, (sse16 - luma16) >> 4);

		const int expl80 = pxr * pxr + pxg * pxg + pxb * pxb + pyr * pyr + pyg * pyg + pyb * pyb;
		st.m_planar_resid = basisu::maximum(0, st.m_sse_total - expl80 / 80);
	}

	//------------------------------------------------------------------------------------------------
	// Kernel 3: Exact SSE of a quantized 6/7/6 plane

	static uint32_t planar_sse_sse41(const int o[3], const int h[3], const int v[3], __m128i r8, __m128i g8, __m128i b8)
	{
		BASIST_ETC2F_SIMD_DISPATCH_HOOK(cETC2FSimd_PlanarSSE);

		const __m128i k_x = _mm_setr_epi16(0, 1, 2, 3, 0, 1, 2, 3);
		const __m128i k_y01 = _mm_setr_epi16(0, 0, 0, 0, 1, 1, 1, 1);

		auto eval_ch = [&](int oo, int hh, int vv, __m128i c8, __m128i acc) -> __m128i
		{
			const int o8 = 4 * oo + 2;
			const int dh = hh - oo;
			const int dv = vv - oo;
			const __m128i v_row01 = _mm_add_epi16(
				_mm_add_epi16(_mm_set1_epi16((short)o8), _mm_mullo_epi16(k_x, _mm_set1_epi16((short)dh))),
				_mm_mullo_epi16(k_y01, _mm_set1_epi16((short)dv)));
			const __m128i v_row23 = _mm_add_epi16(v_row01, _mm_set1_epi16((short)(2 * dv)));
			const __m128i p8 = _mm_packus_epi16(_mm_srai_epi16(v_row01, 2), _mm_srai_epi16(v_row23, 2));
			return etc2f_acc_u8_sse_sse41(acc, p8, c8);
		};

		__m128i acc = _mm_setzero_si128();
		acc = eval_ch(expand6(o[0]), expand6(h[0]), expand6(v[0]), r8, acc);
		acc = eval_ch(expand7(o[1]), expand7(h[1]), expand7(v[1]), g8, acc);
		acc = eval_ch(expand6(o[2]), expand6(h[2]), expand6(v[2]), b8, acc);
		return (uint32_t)etc2f_hsum_epi32_sse41(acc);
	}

	//------------------------------------------------------------------------------------------------
	// Kernel 4: Two-cluster T/H analysis

	static BASISU_FORCE_INLINE int best_distance_sse41(int sumA, int sumAbsB, int n, int constant, int& best_sse)
	{
		const __m128i k_2d_lo = _mm_setr_epi32(6, 12, 22, 32);
		const __m128i k_2d_hi = _mm_setr_epi32(46, 64, 82, 128);
		const __m128i k_3d2_lo = _mm_setr_epi32(27, 108, 363, 768);
		const __m128i k_3d2_hi = _mm_setr_epi32(1587, 3072, 5043, 12288);
		const __m128i k_idx_lo = _mm_setr_epi32(0, 1, 2, 3);
		const __m128i k_idx_hi = _mm_setr_epi32(4, 5, 6, 7);

		const __m128i v_n = _mm_set1_epi32(n);
		const __m128i v_b = _mm_set1_epi32(sumAbsB);

		const __m128i e_lo = _mm_sub_epi32(_mm_mullo_epi32(v_n, k_3d2_lo), _mm_mullo_epi32(v_b, k_2d_lo));
		const __m128i e_hi = _mm_sub_epi32(_mm_mullo_epi32(v_n, k_3d2_hi), _mm_mullo_epi32(v_b, k_2d_hi));

		const __m128i key_lo = _mm_or_si128(_mm_slli_epi32(e_lo, 3), k_idx_lo);
		const __m128i key_hi = _mm_or_si128(_mm_slli_epi32(e_hi, 3), k_idx_hi);

		const int min_key = etc2f_hmin_s32_sse41(_mm_min_epi32(key_lo, key_hi));
		const int best = min_key & 7;
		const int best_var = _mm_cvtsi128_si32(_mm_srai_epi32(_mm_cvtsi32_si128(min_key), 3));
		best_sse = basisu::maximum(constant + sumA + best_var, 0);
		return best;
	}

	static bool analyze_th_sse41(__m128i r8, __m128i g8, __m128i b8, const block_stats& st, th_analysis& th)
	{
		if (st.m_sse_total <= 0)
			return false;

		BASIST_ETC2F_SIMD_DISPATCH_HOOK(cETC2FSimd_AnalyzeTH);

		const __m128i r_lo = etc2f_zext_lo_u8_u16_sse41(r8);
		const __m128i r_hi = etc2f_zext_hi_u8_u16_sse41(r8);
		const __m128i g_lo = etc2f_zext_lo_u8_u16_sse41(g8);
		const __m128i g_hi = etc2f_zext_hi_u8_u16_sse41(g8);
		const __m128i b_lo = etc2f_zext_lo_u8_u16_sse41(b8);
		const __m128i b_hi = etc2f_zext_hi_u8_u16_sse41(b8);

		const int crr = etc2f_hsum_epi32_sse41(_mm_add_epi32(_mm_madd_epi16(r_lo, r_lo), _mm_madd_epi16(r_hi, r_hi)));
		const int cgg = etc2f_hsum_epi32_sse41(_mm_add_epi32(_mm_madd_epi16(g_lo, g_lo), _mm_madd_epi16(g_hi, g_hi)));
		const int cbb = etc2f_hsum_epi32_sse41(_mm_add_epi32(_mm_madd_epi16(b_lo, b_lo), _mm_madd_epi16(b_hi, b_hi)));
		const int crg = etc2f_hsum_epi32_sse41(_mm_add_epi32(_mm_madd_epi16(r_lo, g_lo), _mm_madd_epi16(r_hi, g_hi)));
		const int crb = etc2f_hsum_epi32_sse41(_mm_add_epi32(_mm_madd_epi16(r_lo, b_lo), _mm_madd_epi16(r_hi, b_hi)));
		const int cgb = etc2f_hsum_epi32_sse41(_mm_add_epi32(_mm_madd_epi16(g_lo, b_lo), _mm_madd_epi16(g_hi, b_hi)));

		const int sr = st.m_sum[0], sg = st.m_sum[1], sb = st.m_sum[2];
		const int64_t c00 = 16 * (int64_t)crr - (int64_t)sr * sr, c11 = 16 * (int64_t)cgg - (int64_t)sg * sg, c22 = 16 * (int64_t)cbb - (int64_t)sb * sb;
		const int64_t c01 = 16 * (int64_t)crg - (int64_t)sr * sg, c02 = 16 * (int64_t)crb - (int64_t)sr * sb, c12 = 16 * (int64_t)cgb - (int64_t)sg * sb;

		int64_t vx, vy, vz;
		if ((c00 >= c11) && (c00 >= c22)) { vx = c00; vy = c01; vz = c02; }
		else if (c11 >= c22) { vx = c01; vy = c11; vz = c12; }
		else { vx = c02; vy = c12; vz = c22; }

		for (int it = 0; it < 4; it++)
		{
			const uint64_t m = basisu::maximum(abs64(vx), abs64(vy), abs64(vz));
			if (!m)
				return false;

			const int sh = bit_length64(m) - 15;
			if (sh > 0)
			{
				vx >>= sh; vy >>= sh; vz >>= sh;
			}

			if (it == 3)
				break;

			const int64_t nx = c00 * vx + c01 * vy + c02 * vz, ny = c01 * vx + c11 * vy + c12 * vz, nz = c02 * vx + c12 * vy + c22 * vz;
			vx = nx; vy = ny; vz = nz;
		}

		// Integer axis (<= 11 bits, fits in int16_t) and 16 projections in int32x4 via pmaddwd
		const int iax = (int)(vx >> 4), iay = (int)(vy >> 4), iaz = (int)(vz >> 4);
		const __m128i zero = _mm_setzero_si128();
		const __m128i v_xy = _mm_set1_epi32((int)(((uint32_t)(uint16_t)(int16_t)iax) | (((uint32_t)(uint16_t)(int16_t)iay) << 16)));
		const __m128i v_z0 = _mm_set1_epi32((int)(uint32_t)(uint16_t)(int16_t)iaz);

		const __m128i proj0 = _mm_add_epi32(_mm_madd_epi16(_mm_unpacklo_epi16(r_lo, g_lo), v_xy), _mm_madd_epi16(_mm_unpacklo_epi16(b_lo, zero), v_z0));
		const __m128i proj1 = _mm_add_epi32(_mm_madd_epi16(_mm_unpackhi_epi16(r_lo, g_lo), v_xy), _mm_madd_epi16(_mm_unpackhi_epi16(b_lo, zero), v_z0));
		const __m128i proj2 = _mm_add_epi32(_mm_madd_epi16(_mm_unpacklo_epi16(r_hi, g_hi), v_xy), _mm_madd_epi16(_mm_unpacklo_epi16(b_hi, zero), v_z0));
		const __m128i proj3 = _mm_add_epi32(_mm_madd_epi16(_mm_unpackhi_epi16(r_hi, g_hi), v_xy), _mm_madd_epi16(_mm_unpackhi_epi16(b_hi, zero), v_z0));

		// 2-means (2 passes)
		const int64_t total_proj = (int64_t)sr * iax + (int64_t)sg * iay + (int64_t)sb * iaz;
		int thresh = (int)floor_div64(total_proj, 16);
		__m128i gt0 = zero, gt1 = zero, gt2 = zero, gt3 = zero;
		int n0 = 0, n1 = 0;

		for (int it = 0; it < 2; it++)
		{
			const __m128i v_th = _mm_set1_epi32(thresh);
			gt0 = _mm_cmpgt_epi32(proj0, v_th);
			gt1 = _mm_cmpgt_epi32(proj1, v_th);
			gt2 = _mm_cmpgt_epi32(proj2, v_th);
			gt3 = _mm_cmpgt_epi32(proj3, v_th);

			n1 = -etc2f_hsum_epi32_sse41(_mm_add_epi32(_mm_add_epi32(gt0, gt1), _mm_add_epi32(gt2, gt3)));
			n0 = 16 - n1;
			if ((!n0) || (!n1))
				return false;

			if (!it)
			{
				const __m128i sum1_v = _mm_add_epi32(
					_mm_add_epi32(_mm_and_si128(proj0, gt0), _mm_and_si128(proj1, gt1)),
					_mm_add_epi32(_mm_and_si128(proj2, gt2), _mm_and_si128(proj3, gt3)));
				const int64_t s1 = (int64_t)etc2f_hsum_epi32_sse41(sum1_v);
				const int64_t s0 = total_proj - s1;
				thresh = (int)floor_div64(s0 * n1 + s1 * n0, 2 * (int64_t)n0 * n1);
			}
		}

		// Cluster 1 masks (0xFFFF/0x0000 in 16-bit, 0xFF/0x00 in 8-bit)
		const __m128i m1_16_lo = _mm_packs_epi32(gt0, gt1);
		const __m128i m1_16_hi = _mm_packs_epi32(gt2, gt3);
		const __m128i m1_8 = _mm_packs_epi16(m1_16_lo, m1_16_hi);

		const int n[2] = { n0, n1 };
		const int sum1_r = etc2f_hsum_u8_sse41(_mm_and_si128(r8, m1_8));
		const int sum1_g = etc2f_hsum_u8_sse41(_mm_and_si128(g8, m1_8));
		const int sum1_b = etc2f_hsum_u8_sse41(_mm_and_si128(b8, m1_8));
		const int sum[2][3] = { { sr - sum1_r, sg - sum1_g, sb - sum1_b }, { sum1_r, sum1_g, sum1_b } };

		int hb8[2][3], t0_8[2][3];
		for (uint32_t c = 0; c < 2; c++)
		{
			int mean8[3];
			for (uint32_t ch = 0; ch < 3; ch++)
				mean8[ch] = round_div(sum[c][ch], n[c]);

			etc1f::etc1f_corr_round_444_sse41(mean8[0], mean8[1], mean8[2], th.m_base_h[c][0], th.m_base_h[c][1], th.m_base_h[c][2]);

			for (uint32_t ch = 0; ch < 3; ch++)
			{
				th.m_base_t0[c][ch] = q4(mean8[ch]);
				hb8[c][ch] = etc1f::expand4(th.m_base_h[c][ch]);
				t0_8[c][ch] = etc1f::expand4(th.m_base_t0[c][ch]);
			}
		}

		// A/B pass against H bases and T0 single colors
		const __m128i hb_r8 = etc2f_blendv_epi8_sse41(_mm_set1_epi8((char)(uint8_t)hb8[0][0]), _mm_set1_epi8((char)(uint8_t)hb8[1][0]), m1_8);
		const __m128i hb_g8 = etc2f_blendv_epi8_sse41(_mm_set1_epi8((char)(uint8_t)hb8[0][1]), _mm_set1_epi8((char)(uint8_t)hb8[1][1]), m1_8);
		const __m128i hb_b8 = etc2f_blendv_epi8_sse41(_mm_set1_epi8((char)(uint8_t)hb8[0][2]), _mm_set1_epi8((char)(uint8_t)hb8[1][2]), m1_8);

		const __m128i dr_lo = _mm_sub_epi16(r_lo, etc2f_zext_lo_u8_u16_sse41(hb_r8));
		const __m128i dr_hi = _mm_sub_epi16(r_hi, etc2f_zext_hi_u8_u16_sse41(hb_r8));
		const __m128i dg_lo = _mm_sub_epi16(g_lo, etc2f_zext_lo_u8_u16_sse41(hb_g8));
		const __m128i dg_hi = _mm_sub_epi16(g_hi, etc2f_zext_hi_u8_u16_sse41(hb_g8));
		const __m128i db_lo = _mm_sub_epi16(b_lo, etc2f_zext_lo_u8_u16_sse41(hb_b8));
		const __m128i db_hi = _mm_sub_epi16(b_hi, etc2f_zext_hi_u8_u16_sse41(hb_b8));

		const __m128i absB_lo = _mm_abs_epi16(_mm_add_epi16(_mm_add_epi16(dr_lo, dg_lo), db_lo));
		const __m128i absB_hi = _mm_abs_epi16(_mm_add_epi16(_mm_add_epi16(dr_hi, dg_hi), db_hi));
		const int sumAbsB_tot = etc2f_hsum_epi16_sse41(_mm_add_epi16(absB_lo, absB_hi));
		const int sumAbsB_1 = etc2f_hsum_epi16_sse41(_mm_add_epi16(_mm_and_si128(absB_lo, m1_16_lo), _mm_and_si128(absB_hi, m1_16_hi)));
		const int sumAbsB[2] = { sumAbsB_tot - sumAbsB_1, sumAbsB_1 };

		const __m128i dr_lo1 = _mm_and_si128(dr_lo, m1_16_lo), dr_hi1 = _mm_and_si128(dr_hi, m1_16_hi);
		const __m128i dg_lo1 = _mm_and_si128(dg_lo, m1_16_lo), dg_hi1 = _mm_and_si128(dg_hi, m1_16_hi);
		const __m128i db_lo1 = _mm_and_si128(db_lo, m1_16_lo), db_hi1 = _mm_and_si128(db_hi, m1_16_hi);

		const __m128i a_tot_v = _mm_add_epi32(
			_mm_add_epi32(_mm_add_epi32(_mm_madd_epi16(dr_lo, dr_lo), _mm_madd_epi16(dr_hi, dr_hi)),
				_mm_add_epi32(_mm_madd_epi16(dg_lo, dg_lo), _mm_madd_epi16(dg_hi, dg_hi))),
			_mm_add_epi32(_mm_madd_epi16(db_lo, db_lo), _mm_madd_epi16(db_hi, db_hi)));
		const __m128i a_1_v = _mm_add_epi32(
			_mm_add_epi32(_mm_add_epi32(_mm_madd_epi16(dr_lo1, dr_lo1), _mm_madd_epi16(dr_hi1, dr_hi1)),
				_mm_add_epi32(_mm_madd_epi16(dg_lo1, dg_lo1), _mm_madd_epi16(dg_hi1, dg_hi1))),
			_mm_add_epi32(_mm_madd_epi16(db_lo1, db_lo1), _mm_madd_epi16(db_hi1, db_hi1)));
		const int sumA_tot = etc2f_hsum_epi32_sse41(a_tot_v);
		const int sumA_1 = etc2f_hsum_epi32_sse41(a_1_v);
		const int sumA[2] = { sumA_tot - sumA_1, sumA_1 };

		const __m128i t0_r8 = etc2f_blendv_epi8_sse41(_mm_set1_epi8((char)(uint8_t)t0_8[0][0]), _mm_set1_epi8((char)(uint8_t)t0_8[1][0]), m1_8);
		const __m128i t0_g8 = etc2f_blendv_epi8_sse41(_mm_set1_epi8((char)(uint8_t)t0_8[0][1]), _mm_set1_epi8((char)(uint8_t)t0_8[1][1]), m1_8);
		const __m128i t0_b8 = etc2f_blendv_epi8_sse41(_mm_set1_epi8((char)(uint8_t)t0_8[0][2]), _mm_set1_epi8((char)(uint8_t)t0_8[1][2]), m1_8);

		const __m128i td_r8 = _mm_sub_epi8(_mm_max_epu8(r8, t0_r8), _mm_min_epu8(r8, t0_r8));
		const __m128i td_g8 = _mm_sub_epi8(_mm_max_epu8(g8, t0_g8), _mm_min_epu8(g8, t0_g8));
		const __m128i td_b8 = _mm_sub_epi8(_mm_max_epu8(b8, t0_b8), _mm_min_epu8(b8, t0_b8));

		auto sum_sq_u8 = [&](__m128i x) -> __m128i
		{
			const __m128i x_lo = etc2f_zext_lo_u8_u16_sse41(x);
			const __m128i x_hi = etc2f_zext_hi_u8_u16_sse41(x);
			return _mm_add_epi32(_mm_madd_epi16(x_lo, x_lo), _mm_madd_epi16(x_hi, x_hi));
		};
		const int sumA_t0_tot = etc2f_hsum_epi32_sse41(_mm_add_epi32(_mm_add_epi32(sum_sq_u8(td_r8), sum_sq_u8(td_g8)), sum_sq_u8(td_b8)));
		const int sumA_t0_1 = etc2f_hsum_epi32_sse41(_mm_add_epi32(
			_mm_add_epi32(sum_sq_u8(_mm_and_si128(td_r8, m1_8)), sum_sq_u8(_mm_and_si128(td_g8, m1_8))),
			sum_sq_u8(_mm_and_si128(td_b8, m1_8))));
		const int sumA_t0[2] = { sumA_t0_tot - sumA_t0_1, sumA_t0_1 };

		th.m_d_h = best_distance_sse41(sumA_tot, sumAbsB_tot, 16, 0, th.m_est_h);

		int est_t[2], d_t[2];
		for (int k = 0; k < 2; k++)
			d_t[k] = best_distance_sse41(sumA[k ^ 1], sumAbsB[k ^ 1], n[k ^ 1], sumA_t0[k], est_t[k]);

		th.m_tight = (est_t[0] <= est_t[1]) ? 0 : 1;
		th.m_est_t = est_t[th.m_tight];
		th.m_d_t = d_t[th.m_tight];
		th.m_d_t_other = d_t[th.m_tight ^ 1];

		th.m_sat_h = palette_saturates(hb8[0], g_th_dist[th.m_d_h]) || palette_saturates(hb8[1], g_th_dist[th.m_d_h]);
		th.m_sat_t = palette_saturates(hb8[th.m_tight ^ 1], g_th_dist[th.m_d_t]);

		return true;
	}

	//------------------------------------------------------------------------------------------------
	// Kernel 5: Exact 4-color T/H nearest-palette evaluation & selector packing

	static uint32_t finish_th_sse41(__m128i r8, __m128i g8, __m128i b8, const th_analysis& th, bool t_mode, int tight, int d_idx, uint64_t& out_block)
	{
		const int d = g_th_dist[d_idx];
		int pal[4][3];
		const int* pC0;
		const int* pC1;
		int p0 = 0, p1 = 0;

		if (t_mode)
		{
			pC0 = th.m_base_t0[tight];
			pC1 = th.m_base_h[tight ^ 1];
			for (uint32_t ch = 0; ch < 3; ch++)
			{
				const int c0 = etc1f::expand4(pC0[ch]), c1 = etc1f::expand4(pC1[ch]);
				pal[0][ch] = c0; pal[1][ch] = clamp255(c1 + d); pal[2][ch] = c1; pal[3][ch] = clamp255(c1 - d);
			}
		}
		else
		{
			pC0 = th.m_base_h[0];
			pC1 = th.m_base_h[1];
			p0 = (pC0[0] << 8) | (pC0[1] << 4) | pC0[2];
			p1 = (pC1[0] << 8) | (pC1[1] << 4) | pC1[2];
			if ((p0 == p1) && !(d_idx & 1))
				return UINT32_MAX;

			for (uint32_t ch = 0; ch < 3; ch++)
			{
				const int c0 = etc1f::expand4(pC0[ch]), c1 = etc1f::expand4(pC1[ch]);
				pal[0][ch] = clamp255(c0 + d); pal[1][ch] = clamp255(c0 - d); pal[2][ch] = clamp255(c1 + d); pal[3][ch] = clamp255(c1 - d);
			}
		}

		BASIST_ETC2F_SIMD_DISPATCH_HOOK(cETC2FSimd_FinishTH);

		const __m128i zero = _mm_setzero_si128();
		const __m128i r_lo = etc2f_zext_lo_u8_u16_sse41(r8), r_hi = etc2f_zext_hi_u8_u16_sse41(r8);
		const __m128i g_lo = etc2f_zext_lo_u8_u16_sse41(g8), g_hi = etc2f_zext_hi_u8_u16_sse41(g8);
		const __m128i b_lo = etc2f_zext_lo_u8_u16_sse41(b8), b_hi = etc2f_zext_hi_u8_u16_sse41(b8);

		const __m128i rg0 = _mm_unpacklo_epi16(r_lo, g_lo);
		const __m128i rg1 = _mm_unpackhi_epi16(r_lo, g_lo);
		const __m128i rg2 = _mm_unpacklo_epi16(r_hi, g_hi);
		const __m128i rg3 = _mm_unpackhi_epi16(r_hi, g_hi);

		const __m128i b0 = _mm_unpacklo_epi16(b_lo, zero);
		const __m128i b1 = _mm_unpackhi_epi16(b_lo, zero);
		const __m128i b2 = _mm_unpacklo_epi16(b_hi, zero);
		const __m128i b3 = _mm_unpackhi_epi16(b_hi, zero);

		auto eval_pal = [&](int s, __m128i& k0, __m128i& k1, __m128i& k2, __m128i& k3)
		{
			const __m128i prg = _mm_set1_epi32(pal[s][0] | (pal[s][1] << 16));
			const __m128i pb = _mm_set1_epi32(pal[s][2]);
			const __m128i vs = _mm_set1_epi32(s);

			const __m128i drg0 = _mm_sub_epi16(rg0, prg), db0 = _mm_sub_epi16(b0, pb);
			const __m128i drg1 = _mm_sub_epi16(rg1, prg), db1 = _mm_sub_epi16(b1, pb);
			const __m128i drg2 = _mm_sub_epi16(rg2, prg), db2 = _mm_sub_epi16(b2, pb);
			const __m128i drg3 = _mm_sub_epi16(rg3, prg), db3 = _mm_sub_epi16(b3, pb);

			const __m128i e0 = _mm_add_epi32(_mm_madd_epi16(drg0, drg0), _mm_madd_epi16(db0, db0));
			const __m128i e1 = _mm_add_epi32(_mm_madd_epi16(drg1, drg1), _mm_madd_epi16(db1, db1));
			const __m128i e2 = _mm_add_epi32(_mm_madd_epi16(drg2, drg2), _mm_madd_epi16(db2, db2));
			const __m128i e3 = _mm_add_epi32(_mm_madd_epi16(drg3, drg3), _mm_madd_epi16(db3, db3));

			k0 = _mm_or_si128(_mm_slli_epi32(e0, 2), vs);
			k1 = _mm_or_si128(_mm_slli_epi32(e1, 2), vs);
			k2 = _mm_or_si128(_mm_slli_epi32(e2, 2), vs);
			k3 = _mm_or_si128(_mm_slli_epi32(e3, 2), vs);
		};

		__m128i best0, best1, best2, best3;
		eval_pal(0, best0, best1, best2, best3);
		for (int s = 1; s < 4; s++)
		{
			__m128i k0, k1, k2, k3;
			eval_pal(s, k0, k1, k2, k3);
			best0 = _mm_min_epi32(best0, k0);
			best1 = _mm_min_epi32(best1, k1);
			best2 = _mm_min_epi32(best2, k2);
			best3 = _mm_min_epi32(best3, k3);
		}

		const __m128i sse_v = _mm_add_epi32(
			_mm_add_epi32(_mm_srli_epi32(best0, 2), _mm_srli_epi32(best1, 2)),
			_mm_add_epi32(_mm_srli_epi32(best2, 2), _mm_srli_epi32(best3, 2)));
		const uint32_t sse = (uint32_t)etc2f_hsum_epi32_sse41(sse_v);

		const __m128i k3 = _mm_set1_epi32(3);
		const __m128i s01 = _mm_packs_epi32(_mm_and_si128(best0, k3), _mm_and_si128(best1, k3));
		const __m128i s23 = _mm_packs_epi32(_mm_and_si128(best2, k3), _mm_and_si128(best3, k3));
		const __m128i sels8 = _mm_packus_epi16(s01, s23);

#if BASISD_TRANSCODER_WASM_SIMD
		const __m128i st = (__m128i)wasm_i8x16_shuffle((v128_t)sels8, (v128_t)sels8, 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
#else
		const __m128i k_trans = _mm_setr_epi8(0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
		const __m128i st = _mm_shuffle_epi8(sels8, k_trans);
#endif
		const uint32_t msb = etc2f_movemask_epi8_sse41(_mm_slli_epi16(st, 6));
		const uint32_t lsb = etc2f_movemask_epi8_sse41(_mm_slli_epi16(st, 7));
		const uint64_t sel_bits = (uint64_t)(lsb | (msb << 16));

		if (t_mode)
		{
			out_block = pack_t_with_sels(pC0, pC1, d_idx, sel_bits);
		}
		else
		{
			if ((p0 >= p1) != ((d_idx & 1) != 0))
				out_block = pack_h_with_sels(pC1, pC0, d_idx, sel_bits ^ 0xFFFF0000ULL);
			else
				out_block = pack_h_with_sels(pC0, pC1, d_idx, sel_bits);
		}

		return sse;
	}

	static uint32_t fit_th_sse41(__m128i r8, __m128i g8, __m128i b8, const th_analysis& th, bool t_mode, int tight, int d, bool saturated, uint64_t& out_block)
	{
		out_block = 0;
		uint32_t best = finish_th_sse41(r8, g8, b8, th, t_mode, tight, d, out_block);
		if (best == UINT32_MAX)
		{
			d ^= 1;
			best = finish_th_sse41(r8, g8, b8, th, t_mode, tight, d, out_block);
		}

		if (saturated)
		{
			for (int nd = d - 1; nd <= d + 1; nd += 2)
			{
				if ((nd < 0) || (nd > 7))
					continue;

				uint64_t blk = 0;
				const uint32_t e = finish_th_sse41(r8, g8, b8, th, t_mode, tight, nd, blk);
				if (e < best)
				{
					best = e;
					out_block = blk;
				}
			}
		}

		return best;
	}

	//------------------------------------------------------------------------------------------------
	// Kernel 6: Non-gray solid block 49-candidate search

	static void solid_search_sse41(int r, int g, int b, solid_pick& pk)
	{
		static_assert(etc1f::NUM_SOLID_MODS == 4, "solid_search_sse41 assumes 4x4=16 solid ETC1 entries");
		static_assert(etc1f::NUM_SOLID_TH == 17, "solid_search_sse41 assumes 17 solid T/H entries");

		const uint32_t planar_err = (uint32_t)(basisu::squarei(expand6(q6(r)) - r) + basisu::squarei(expand7(q7(g)) - g) + basisu::squarei(expand6(q6(b)) - b));
		if (planar_err == 0)
		{
			pk.m_mode = cModePlanar;
			pk.m_mod = 0;
			pk.m_sel = 0;
			pk.m_444 = false;
			pk.m_searched = false;
			return;
		}

		BASIST_ETC2F_SIMD_DISPATCH_HOOK(cETC2FSimd_SolidSearch);

		auto sum3_u8_to_u16_keys = [&](const uint8_t* pr, const uint8_t* pg, const uint8_t* pb, __m128i mask_u8, __m128i rank_lo, __m128i rank_hi) -> __m128i
		{
			const __m128i vr = _mm_and_si128(etc2f_load16_sse41(pr), mask_u8);
			const __m128i vg = _mm_and_si128(etc2f_load16_sse41(pg), mask_u8);
			const __m128i vb = _mm_and_si128(etc2f_load16_sse41(pb), mask_u8);

			const __m128i s_lo = _mm_add_epi16(_mm_add_epi16(etc2f_zext_lo_u8_u16_sse41(vr), etc2f_zext_lo_u8_u16_sse41(vg)), etc2f_zext_lo_u8_u16_sse41(vb));
			const __m128i s_hi = _mm_add_epi16(_mm_add_epi16(etc2f_zext_hi_u8_u16_sse41(vr), etc2f_zext_hi_u8_u16_sse41(vg)), etc2f_zext_hi_u8_u16_sse41(vb));

			const __m128i k_lo = _mm_or_si128(_mm_slli_epi16(s_lo, 6), rank_lo);
			const __m128i k_hi = _mm_or_si128(_mm_slli_epi16(s_hi, 6), rank_hi);
			return _mm_min_epu16(k_lo, k_hi);
		};

		const __m128i k_ff = _mm_set1_epi8(-1);
		const __m128i k_0f = _mm_set1_epi8(0x0F);

		const __m128i m5 = sum3_u8_to_u16_keys(
			&etc1f::g_solid8_5_err[r][0][0], &etc1f::g_solid8_5_err[g][0][0], &etc1f::g_solid8_5_err[b][0][0], k_ff,
			_mm_setr_epi16(1, 3, 5, 7, 9, 11, 13, 15), _mm_setr_epi16(17, 19, 21, 23, 25, 27, 29, 31));
		const __m128i m4 = sum3_u8_to_u16_keys(
			&etc1f::g_solid8_4_err[r][0][0], &etc1f::g_solid8_4_err[g][0][0], &etc1f::g_solid8_4_err[b][0][0], k_ff,
			_mm_setr_epi16(2, 4, 6, 8, 10, 12, 14, 16), _mm_setr_epi16(18, 20, 22, 24, 26, 28, 30, 32));
		const __m128i mt = sum3_u8_to_u16_keys(
			&etc1f::g_solid8_th[r][0], &etc1f::g_solid8_th[g][0], &etc1f::g_solid8_th[b][0], k_0f,
			_mm_setr_epi16(33, 34, 35, 36, 37, 38, 39, 40), _mm_setr_epi16(41, 42, 43, 44, 45, 46, 47, 48));

		uint32_t best_key = planar_err << 6; // rank 0 = planar
		const uint32_t vec_min = etc2f_hmin_u16_sse41(_mm_min_epu16(_mm_min_epu16(m5, m4), mt));
		if (vec_min < best_key)
			best_key = vec_min;

		const uint32_t th16_err = (uint32_t)(etc1f::g_solid8_th[r][16] & 15) + (uint32_t)(etc1f::g_solid8_th[g][16] & 15) + (uint32_t)(etc1f::g_solid8_th[b][16] & 15);
		const uint32_t th16_key = (th16_err << 6) | 49u;
		if (th16_key < best_key)
			best_key = th16_key;

		const uint32_t rank = best_key & 63u;
		if (rank == 0)
		{
			pk.m_mode = cModePlanar;
			pk.m_mod = 0;
			pk.m_sel = 0;
			pk.m_444 = false;
		}
		else if (rank <= 32u)
		{
			const uint32_t idx = (rank - 1u) >> 1;
			pk.m_mode = cModeETC1;
			pk.m_mod = idx >> 2;
			pk.m_sel = idx & 3u;
			pk.m_444 = ((rank - 1u) & 1u) != 0;
		}
		else
		{
			pk.m_mode = cModeT;
			pk.m_mod = rank - 33u;
			pk.m_sel = 0;
			pk.m_444 = false;
		}
		pk.m_searched = true;
	}

	static uint32_t pack_solid_no_hint_sse41(uint8_t* pBlock, int r, int g, int b, pack_etc1_etc2_state& state)
	{
		if ((r == g) && (g == b))
		{
			memcpy(pBlock, &etc1f::g_solid_grayscale_etc1_blocks[r][0], 8);
			return cModeETC1;
		}

		const uint32_t key = (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16);
		if (state.m_prev_solid_etc1_etc2_rgb == key)
		{
			memcpy(pBlock, &state.m_prev_solid_etc1_etc2_block, 8);
			return get_block_mode(pBlock);
		}

		solid_pick pk;
		solid_search_sse41(r, g, b, pk);
		write_solid(pBlock, r, g, b, pk);

		if (pk.m_searched)
		{
			state.m_prev_solid_etc1_etc2_rgb = key;
			memcpy(&state.m_prev_solid_etc1_etc2_block, pBlock, 8);
		}
		return pk.m_mode;
	}

	//------------------------------------------------------------------------------------------------
	// Kernel 7: Near-solid exact-mean 49-candidate search (high_quality)

	static uint32_t exact_mean_search_sse41(const int S[3], uint32_t lb, int v[3], solid_pick& pk)
	{
		static_assert(etc1f::NUM_SOLID_MODS == 4, "exact_mean_search_sse41 assumes 4x4=16 solid ETC1 entries");
		static_assert(etc1f::NUM_SOLID_TH == 17, "exact_mean_search_sse41 assumes 17 solid T/H entries");

		int lo[3], hi[3];
		for (uint32_t c = 0; c < 3; c++)
		{
			lo[c] = S[c] >> 4;
			hi[c] = basisu::minimum(255, lo[c] + 1);
		}

		uint32_t best = 0;
		for (uint32_t c = 0; c < 3; c++)
		{
			const int da = (c == 1) ? expand7(q7(lo[c])) : expand6(q6(lo[c])), db = (c == 1) ? expand7(q7(hi[c])) : expand6(q6(hi[c]));
			const uint32_t ea = (uint32_t)basisu::squarei(16 * da - S[c]), eb = (uint32_t)basisu::squarei(16 * db - S[c]);
			v[c] = (eb < ea) ? hi[c] : lo[c];
			best += basisu::minimum(ea, eb);
		}

		pk.m_mode = cModePlanar;
		pk.m_mod = 0;
		pk.m_sel = 0;
		pk.m_444 = false;
		pk.m_searched = (best > lb);
		if (!pk.m_searched)
			return best;

		BASIST_ETC2F_SIMD_DISPATCH_HOOK(cETC2FSimd_ExactMeanSearch);

		const __m128i zero = _mm_setzero_si128();
		const __m128i vSr = _mm_set1_epi16((short)S[0]);
		const __m128i vSg = _mm_set1_epi16((short)S[1]);
		const __m128i vSb = _mm_set1_epi16((short)S[2]);

		auto eval_16 = [&](const uint8_t* pLoR, const uint8_t* pHiR,
			const uint8_t* pLoG, const uint8_t* pHiG,
			const uint8_t* pLoB, const uint8_t* pHiB,
			__m128i r0, __m128i r1, __m128i r2, __m128i r3) -> __m128i
		{
			const __m128i loR = etc2f_load16_sse41(pLoR), hiR = etc2f_load16_sse41(pHiR);
			const __m128i loG = etc2f_load16_sse41(pLoG), hiG = etc2f_load16_sse41(pHiG);
			const __m128i loB = etc2f_load16_sse41(pLoB), hiB = etc2f_load16_sse41(pHiB);

			auto min_abs8 = [&](__m128i a16, __m128i b16, __m128i vS) -> __m128i
			{
				const __m128i da = _mm_abs_epi16(_mm_sub_epi16(_mm_slli_epi16(a16, 4), vS));
				const __m128i db = _mm_abs_epi16(_mm_sub_epi16(_mm_slli_epi16(b16, 4), vS));
				return _mm_min_epi16(da, db);
			};

			auto eval_half = [&](__m128i mr, __m128i mg, __m128i mb, __m128i ra, __m128i rb) -> __m128i
			{
				const __m128i rg_a = _mm_unpacklo_epi16(mr, mg);
				const __m128i rg_b = _mm_unpackhi_epi16(mr, mg);
				const __m128i b_a = _mm_unpacklo_epi16(mb, zero);
				const __m128i b_b = _mm_unpackhi_epi16(mb, zero);
				const __m128i ea = _mm_add_epi32(_mm_madd_epi16(rg_a, rg_a), _mm_madd_epi16(b_a, b_a));
				const __m128i eb = _mm_add_epi32(_mm_madd_epi16(rg_b, rg_b), _mm_madd_epi16(b_b, b_b));
				const __m128i ka = _mm_or_si128(_mm_slli_epi32(ea, 6), ra);
				const __m128i kb = _mm_or_si128(_mm_slli_epi32(eb, 6), rb);
				return _mm_min_epu32(ka, kb);
			};

			const __m128i mr0 = min_abs8(etc2f_zext_lo_u8_u16_sse41(loR), etc2f_zext_lo_u8_u16_sse41(hiR), vSr);
			const __m128i mg0 = min_abs8(etc2f_zext_lo_u8_u16_sse41(loG), etc2f_zext_lo_u8_u16_sse41(hiG), vSg);
			const __m128i mb0 = min_abs8(etc2f_zext_lo_u8_u16_sse41(loB), etc2f_zext_lo_u8_u16_sse41(hiB), vSb);
			const __m128i m01 = eval_half(mr0, mg0, mb0, r0, r1);

			const __m128i mr1 = min_abs8(etc2f_zext_hi_u8_u16_sse41(loR), etc2f_zext_hi_u8_u16_sse41(hiR), vSr);
			const __m128i mg1 = min_abs8(etc2f_zext_hi_u8_u16_sse41(loG), etc2f_zext_hi_u8_u16_sse41(hiG), vSg);
			const __m128i mb1 = min_abs8(etc2f_zext_hi_u8_u16_sse41(loB), etc2f_zext_hi_u8_u16_sse41(hiB), vSb);
			const __m128i m23 = eval_half(mr1, mg1, mb1, r2, r3);

			return _mm_min_epu32(m01, m23);
		};

		const __m128i m5 = eval_16(
			&g_solid_dec5[lo[0]][0][0], &g_solid_dec5[hi[0]][0][0],
			&g_solid_dec5[lo[1]][0][0], &g_solid_dec5[hi[1]][0][0],
			&g_solid_dec5[lo[2]][0][0], &g_solid_dec5[hi[2]][0][0],
			_mm_setr_epi32(1, 3, 5, 7), _mm_setr_epi32(9, 11, 13, 15),
			_mm_setr_epi32(17, 19, 21, 23), _mm_setr_epi32(25, 27, 29, 31));

		const __m128i m4 = eval_16(
			&g_solid_dec4[lo[0]][0][0], &g_solid_dec4[hi[0]][0][0],
			&g_solid_dec4[lo[1]][0][0], &g_solid_dec4[hi[1]][0][0],
			&g_solid_dec4[lo[2]][0][0], &g_solid_dec4[hi[2]][0][0],
			_mm_setr_epi32(2, 4, 6, 8), _mm_setr_epi32(10, 12, 14, 16),
			_mm_setr_epi32(18, 20, 22, 24), _mm_setr_epi32(26, 28, 30, 32));

		const __m128i mt = eval_16(
			&g_solid_decT[lo[0]][0], &g_solid_decT[hi[0]][0],
			&g_solid_decT[lo[1]][0], &g_solid_decT[hi[1]][0],
			&g_solid_decT[lo[2]][0], &g_solid_decT[hi[2]][0],
			_mm_setr_epi32(33, 34, 35, 36), _mm_setr_epi32(37, 38, 39, 40),
			_mm_setr_epi32(41, 42, 43, 44), _mm_setr_epi32(45, 46, 47, 48));

		uint32_t best_key = best << 6;
		const uint32_t vec_min = etc2f_hmin_u32_sse41(_mm_min_epu32(_mm_min_epu32(m5, m4), mt));
		if (vec_min < best_key)
			best_key = vec_min;

		auto ch_err = [&](uint32_t c, int dlo, int dhi)
		{
			return basisu::minimum((uint32_t)basisu::squarei(16 * dlo - S[c]), (uint32_t)basisu::squarei(16 * dhi - S[c]));
		};
		const uint32_t err_t16 = ch_err(0, g_solid_decT[lo[0]][16], g_solid_decT[hi[0]][16]) +
			ch_err(1, g_solid_decT[lo[1]][16], g_solid_decT[hi[1]][16]) +
			ch_err(2, g_solid_decT[lo[2]][16], g_solid_decT[hi[2]][16]);
		const uint32_t key_t16 = (err_t16 << 6) | 49u;
		if (key_t16 < best_key)
			best_key = key_t16;

		best = best_key >> 6;
		const uint32_t rank = best_key & 63u;
		if (rank > 0)
		{
			if (rank <= 32u)
			{
				const uint32_t idx = (rank - 1u) >> 1;
				pk.m_mode = cModeETC1;
				pk.m_mod = idx >> 2;
				pk.m_sel = idx & 3u;
				pk.m_444 = ((rank - 1u) & 1u) != 0;
			}
			else
			{
				pk.m_mode = cModeT;
				pk.m_mod = rank - 33u;
			}

			for (uint32_t c = 0; c < 3; c++)
			{
				int da, db;
				if (pk.m_mode == cModeT)
				{
					da = g_solid_decT[lo[c]][pk.m_mod];
					db = g_solid_decT[hi[c]][pk.m_mod];
				}
				else if (pk.m_444)
				{
					da = g_solid_dec4[lo[c]][pk.m_mod][pk.m_sel];
					db = g_solid_dec4[hi[c]][pk.m_mod][pk.m_sel];
				}
				else
				{
					da = g_solid_dec5[lo[c]][pk.m_mod][pk.m_sel];
					db = g_solid_dec5[hi[c]][pk.m_mod][pk.m_sel];
				}
				v[c] = (basisu::squarei(16 * db - S[c]) < basisu::squarei(16 * da - S[c])) ? hi[c] : lo[c];
			}
		}

		return best;
	}

	static uint32_t try_near_solid_sse41(uint8_t* pBlock, const color_rgba* pPixels, const block_stats& st, int out_sse)
	{
		int v[3];
		int lb16 = st.m_sse16;
		for (uint32_t c = 0; c < 3; c++)
		{
			v[c] = (st.m_sum[c] + 8) >> 4;
			lb16 += basisu::squarei(16 * v[c] - st.m_sum[c]);
		}

		const int out16 = 16 * out_sse;
		if (lb16 >= out16)
			return cModeETC1;

		if ((v[0] == v[1]) && (v[1] == v[2]))
		{
			memcpy(pBlock, &etc1f::g_solid_grayscale_etc1_blocks[v[0]][0], 8);
			return cModeETC1;
		}

		solid_pick pk;
		const uint32_t score = exact_mean_search_sse41(st.m_sum, (uint32_t)(lb16 - st.m_sse16), v, pk);
		const int e16 = st.m_sse16 + (int)score;
#if BASISU_DEBUG_CHECKS
		{
			const uint32_t dec = solid_pick_color(v[0], v[1], v[2], pk);
			uint32_t chk = 0;
			for (uint32_t c = 0; c < 3; c++)
				chk += (uint32_t)basisu::squarei(16 * (int)((dec >> (8 * c)) & 255) - st.m_sum[c]);
			BASIST_ASSERT(chk == score);
			(void)chk;
		}
#endif
		if (e16 >= out16)
			return cModeETC1;

		write_solid(pBlock, v[0], v[1], v[2], pk);
#if BASISU_DEBUG_CHECKS
		if (pk.m_mode == cModeETC1)
		{
			BASIST_ASSERT(16 * (int)etc1_block_sse(pBlock, pPixels) == e16);
		}
		else if (pk.m_mode == cModePlanar)
		{
			const int o[3] = { q6(v[0]), q7(v[1]), q6(v[2]) };
			BASIST_ASSERT(16 * (int)planar_sse(o, o, o, pPixels) == e16);
			(void)o;
		}
#endif
		(void)pPixels;
		return pk.m_mode;
	}

	//------------------------------------------------------------------------------------------------
	// Top-level SSE 4.1 / WASM SIMD128 encoder (100% bit-exact with scalar pack_etc2_internal)

	static uint32_t pack_etc2_internal_sse41(uint8_t* pBlock, const color_rgba* pPixels, pack_etc1_etc2_state& etc1_state, bool high_quality, const uint8_t* pHint)
	{
		const pack_params& p = high_quality ? g_hq_params : g_default_params;

		__m128i r8, g8, b8;
		etc2f_deinterleave_rgb_sse41(pPixels, r8, g8, b8);

		uint8_t hint_blk[8];
		const bool have_hint = (pHint != nullptr);
		int hint_sse = -1;
		if (have_hint)
		{
			memcpy(hint_blk, pHint, 8);
			hint_sse = (int)etc1_block_sse_sse41(hint_blk, r8, g8, b8);
		}

		// RGB-only solid block check (alpha ignored)
		{
			const int r0 = pPixels[0].r, g0 = pPixels[0].g, b0 = pPixels[0].b;
			const __m128i dr = _mm_xor_si128(r8, _mm_set1_epi8((char)(uint8_t)r0));
			const __m128i dg = _mm_xor_si128(g8, _mm_set1_epi8((char)(uint8_t)g0));
			const __m128i db = _mm_xor_si128(b8, _mm_set1_epi8((char)(uint8_t)b0));
			if (etc2f_is_zero_sse41(_mm_or_si128(_mm_or_si128(dr, dg), db)))
			{
				if (!have_hint)
					return pack_solid_no_hint_sse41(pBlock, r0, g0, b0, etc1_state);

				if (p.m_solid_planar_max_sse >= 0)
				{
					const int qr = q6(r0), qg = q7(g0), qb = q6(b0);
					const int perr = basisu::squarei(expand6(qr) - r0) + basisu::squarei(expand7(qg) - g0) + basisu::squarei(expand6(qb) - b0);
					if ((perr <= p.m_solid_planar_max_sse) && (perr * 16 < hint_sse))
					{
						const int o[3] = { qr, qg, qb };
						store_block(pBlock, pack_planar(o, o, o));
						return cModePlanar;
					}
				}

				memcpy(pBlock, hint_blk, 8);
				return cModeETC1;
			}
		}

		block_stats st;
		compute_stats_sse41(r8, g8, b8, st);
		const int luma_range = (st.m_max_s - st.m_min_s) / 3;

		bool have_etc1 = false;
		int etc1_sse = hint_sse;
		auto run_etc1 = [&]()
		{
			if (!have_etc1)
			{
				if (have_hint)
					memcpy(pBlock, hint_blk, 8);
				else
					etc1f::pack_etc1(pBlock, pPixels, etc1_state);
				have_etc1 = true;
			}
		};
		auto get_etc1_sse = [&]()
		{
			run_etc1();
			if (etc1_sse < 0)
				etc1_sse = (int)etc1_block_sse_sse41(pBlock, r8, g8, b8);
			return etc1_sse;
		};

		const int64_t pred_q = have_hint ? ((int64_t)hint_sse << 12) : pred_etc1_sse_q(p, st, luma_range);
		bool want_planar = false, want_th = false, planar_verify = false, flat = false;

		if (st.m_sse_total <= p.m_flat_max_sse_total)
		{
			want_planar = true;
			planar_verify = have_hint;
			flat = true;
		}
		else if ((luma_range <= p.m_planar_max_luma_range) && (st.m_planar_resid <= p.m_planar_max_resid))
		{
			const int64_t lhs = st.m_planar_resid + p.m_planar_quant;
			want_planar = le_k_pred(lhs, have_hint ? basisu::maximum(p.m_planar_k, 1000) : p.m_planar_k, pred_q);
			planar_verify = want_planar && (p.m_planar_verify || have_hint);
		}

		if ((!want_planar) || (have_hint))
			want_th = (st.m_sse_total >= p.m_th_min_sse_total) && ((st.m_chroma_sse >= p.m_th_min_chroma) || (luma_range >= p.m_th_min_luma_range));

		if (want_planar)
		{
			int o[3], h[3], v[3];
			const bool clamped = fit_planar(st, o, h, v);

			bool take = true;
			if (planar_verify)
				take = (int)planar_sse_sse41(o, h, v, r8, g8, b8) < get_etc1_sse();
			else if (clamped)
				take = false;
			else if (flat)
			{
				const int e = (int)planar_sse_sse41(o, h, v, r8, g8, b8);
				if (e * 16 > p.m_flat_verify_k * st.m_sse_total)
					take = e < get_etc1_sse();
			}

			if (take)
			{
				store_block(pBlock, pack_planar(o, h, v));
				return cModePlanar;
			}
		}

		uint32_t mode = cModeETC1;
		th_analysis th;
		if ((want_th) && (analyze_th_sse41(r8, g8, b8, st, th)) && (lt_k_pred(basisu::minimum(th.m_est_t, th.m_est_h), p.m_th_k, pred_q)))
		{
			uint32_t best = UINT32_MAX;
			uint64_t best_blk = 0;

			if ((p.m_th_fit_both) || (th.m_est_t <= th.m_est_h))
			{
				uint64_t blk = 0;
				uint32_t e = fit_th_sse41(r8, g8, b8, th, true, th.m_tight, th.m_d_t, th.m_sat_t, blk);
				if (p.m_th_fit_both)
				{
					uint64_t blk2 = 0;
					const uint32_t e2 = fit_th_sse41(r8, g8, b8, th, true, th.m_tight ^ 1, th.m_d_t_other, true, blk2);
					if (e2 < e)
					{
						e = e2;
						blk = blk2;
					}
				}
				if (e < best)
				{
					best = e;
					best_blk = blk;
					mode = cModeT;
				}
			}

			if ((p.m_th_fit_both) || (th.m_est_h < th.m_est_t))
			{
				uint64_t blk = 0;
				const uint32_t e = fit_th_sse41(r8, g8, b8, th, false, th.m_tight, th.m_d_h, th.m_sat_h, blk);
				if (e < best)
				{
					best = e;
					best_blk = blk;
					mode = cModeH;
				}
			}

			if ((mode != cModeETC1) && ((p.m_th_verify) || (have_hint)) && (best >= (uint32_t)get_etc1_sse()))
				mode = cModeETC1;

			if (mode != cModeETC1)
				store_block(pBlock, best_blk);
		}

		if (mode == cModeETC1)
		{
			run_etc1();

			if ((p.m_near_solid_max_sse > 0) && (st.m_sse_total <= p.m_near_solid_max_sse))
				mode = try_near_solid_sse41(pBlock, pPixels, st, get_etc1_sse());
		}

		return mode;
	}
