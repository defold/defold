// basisu_bc7_astc_sse41.inl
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
// Bit-exact SSE 4.1 and native WASM SIMD128 kernels for BC7 -> ASTC LDR 4x4 transcoding.
// Included ONCE inside namespace basist::bc7f under #if BASISD_TRANSCODER_SSE && !BASISD_IS_BIG_ENDIAN.
// Zero WASM_SIMD_COMPAT_SLOW dependencies: native <wasm_simd128.h> ops on WASM SIMD128.

#if BASISD_TRANSCODER_WASM_SIMD

	static BASISU_FORCE_INLINE v128_t bc7_astc_unpack_w64_wasm_simd(uint64_t w64)
	{
		const v128_t v = wasm_v128_load64_zero(&w64);
		const v128_t m0f = wasm_i8x16_splat(0x0F);
		const v128_t lo = wasm_v128_and(v, m0f);
		const v128_t hi = wasm_v128_and(wasm_u16x8_shr(v, 4), m0f);
		return wasm_i8x16_shuffle(lo, hi, 0, 16, 1, 17, 2, 18, 3, 19, 4, 20, 5, 21, 6, 22, 7, 23);
	}

	// Native WASM SIMD128 bit-exact eval_block_deq64(): evaluates 4 rows (3x4) and 4 cols (4x3) simultaneously.
	// Precondition: every lane of vw is in [0..15] (4-bit) or [0..7] (3-bit), pWTab16 points to 16 bytes with entries in [0..64].
	static BASISU_FORCE_INLINE void bc7_astc_eval_deq64_vec_wasm_simd(
		v128_t vw, const uint8_t* pWTab16,
		uint32_t& sse34, uint32_t& max34, uint32_t& sse43, uint32_t& max43)
	{
		BASIST_BC7_ASTC_SIMD_DISPATCH_HOOK(cBC7ASTCSimd_EvalDeq64);

		const v128_t tab = wasm_v128_load(pWTab16);
		const v128_t shuf_outer = wasm_i8x16_const(0, 4, 8, 12, 0, 1, 2, 3, 3, 7, 11, 15, 12, 13, 14, 15);
		const v128_t shuf_inner = wasm_i8x16_const(1, 5, 9, 13, 4, 5, 6, 7, 2, 6, 10, 14, 8, 9, 10, 11);

		const v128_t v_outer = wasm_i8x16_swizzle(vw, shuf_outer);
		const v128_t v_inner = wasm_i8x16_swizzle(vw, shuf_inner);
		const v128_t v_inner_swap = wasm_i64x2_shuffle(v_inner, v_inner, 1, 0);
		const v128_t v_mid_idx = wasm_u8x16_avgr(v_inner, v_inner_swap);

		const v128_t w_outer = wasm_i8x16_swizzle(tab, v_outer);
		const v128_t w_inner = wasm_i8x16_swizzle(tab, v_inner);
		const v128_t w_mid = wasm_i8x16_swizzle(tab, v_mid_idx);

		const v128_t v5 = wasm_i16x8_splat(5);
		const v128_t v11 = wasm_i16x8_splat(11);
		const v128_t v8 = wasm_i16x8_splat(8);

		const v128_t o1 = wasm_u16x8_extend_low_u8x16(w_outer);
		const v128_t m1 = wasm_u16x8_extend_low_u8x16(w_mid);
		const v128_t i1 = wasm_u16x8_extend_low_u8x16(w_inner);
		const v128_t pred1 = wasm_u16x8_shr(wasm_i16x8_add(wasm_i16x8_add(wasm_i16x8_mul(o1, v5), wasm_i16x8_mul(m1, v11)), v8), 4);
		const v128_t d1 = wasm_i16x8_abs(wasm_i16x8_sub(pred1, i1));

		const v128_t o2 = wasm_u16x8_extend_high_u8x16(w_outer);
		const v128_t m2 = wasm_u16x8_extend_high_u8x16(w_mid);
		const v128_t i2 = wasm_u16x8_extend_high_u8x16(w_inner);
		const v128_t pred2 = wasm_u16x8_shr(wasm_i16x8_add(wasm_i16x8_add(wasm_i16x8_mul(o2, v5), wasm_i16x8_mul(m2, v11)), v8), 4);
		const v128_t d2 = wasm_i16x8_abs(wasm_i16x8_sub(pred2, i2));

		v128_t mx = wasm_u16x8_max(d1, d2);
		mx = wasm_u16x8_max(mx, wasm_i32x4_shuffle(mx, mx, 1, 0, 3, 2));
		mx = wasm_u16x8_max(mx, wasm_u32x4_shr(mx, 16));
		max34 = (uint32_t)wasm_u16x8_extract_lane(mx, 0);
		max43 = (uint32_t)wasm_u16x8_extract_lane(mx, 4);

		const v128_t sq = wasm_i32x4_add(wasm_i32x4_dot_i16x8(d1, d1), wasm_i32x4_dot_i16x8(d2, d2));
		sse34 = (uint32_t)(wasm_i32x4_extract_lane(sq, 0) + wasm_i32x4_extract_lane(sq, 1));
		sse43 = (uint32_t)(wasm_i32x4_extract_lane(sq, 2) + wasm_i32x4_extract_lane(sq, 3));
	}

	static BASISU_FORCE_INLINE void eval_block_deq64_simd(
		const uint8_t* pWeights16, const uint8_t* pWTab16,
		uint32_t& sse34, uint32_t& max34, uint32_t& sse43, uint32_t& max43)
	{
		bc7_astc_eval_deq64_vec_wasm_simd(wasm_v128_load(pWeights16), pWTab16, sse34, max34, sse43, max43);
	}

	static BASISU_FORCE_INLINE void eval_block_deq64_w64_simd(
		uint64_t w64, const uint8_t* pWTab16,
		uint32_t& sse34, uint32_t& max34, uint32_t& sse43, uint32_t& max43)
	{
		bc7_astc_eval_deq64_vec_wasm_simd(bc7_astc_unpack_w64_wasm_simd(w64), pWTab16, sse34, max34, sse43, max43);
	}

	static BASISU_FORCE_INLINE void bc7_astc_mode6_rgba_weights_vec_wasm_simd(v128_t vw, bool inv, uint8_t* pDst16)
	{
		BASIST_BC7_ASTC_SIMD_DISPATCH_HOOK(cBC7ASTCSimd_Mode6RGBAWeights);
		const v128_t lut = inv
			? wasm_i8x16_const(1, 5, 9, 9, 3, 7, 11, 11, 10, 10, 6, 2, 8, 8, 4, 0)
			: wasm_i8x16_const(0, 4, 8, 8, 2, 6, 10, 10, 11, 11, 7, 3, 9, 9, 5, 1);
		wasm_v128_store(pDst16, wasm_i8x16_swizzle(lut, vw));
	}

	static BASISU_FORCE_INLINE void mode6_rgba_weights_w64_simd(uint64_t w64, bool inv, uint8_t* pDst16)
	{
		bc7_astc_mode6_rgba_weights_vec_wasm_simd(bc7_astc_unpack_w64_wasm_simd(w64), inv, pDst16);
	}

#else // Native x86/x64 SSE 4.1

	static BASISU_FORCE_INLINE __m128i bc7_astc_unpack_w64_sse41(uint64_t w64)
	{
		const __m128i v = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(&w64));
		const __m128i m0f = _mm_set1_epi8(0x0F);
		const __m128i lo = _mm_and_si128(v, m0f);
		const __m128i hi = _mm_and_si128(_mm_srli_epi16(v, 4), m0f);
		return _mm_unpacklo_epi8(lo, hi);
	}

	// Native SSE 4.1 bit-exact eval_block_deq64(): evaluates 4 rows (3x4) and 4 cols (4x3) simultaneously.
	// Precondition: every lane of vw is in [0..15] (4-bit) or [0..7] (3-bit), pWTab16 points to 16 bytes with entries in [0..64].
	static BASISU_FORCE_INLINE void bc7_astc_eval_deq64_vec_sse41(
		__m128i vw, const uint8_t* pWTab16,
		uint32_t& sse34, uint32_t& max34, uint32_t& sse43, uint32_t& max43)
	{
		BASIST_BC7_ASTC_SIMD_DISPATCH_HOOK(cBC7ASTCSimd_EvalDeq64);

		const __m128i tab = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pWTab16));
		const __m128i shuf_outer = _mm_setr_epi8(0, 4, 8, 12, 0, 1, 2, 3, 3, 7, 11, 15, 12, 13, 14, 15);
		const __m128i shuf_inner = _mm_setr_epi8(1, 5, 9, 13, 4, 5, 6, 7, 2, 6, 10, 14, 8, 9, 10, 11);

		const __m128i v_outer = _mm_shuffle_epi8(vw, shuf_outer);
		const __m128i v_inner = _mm_shuffle_epi8(vw, shuf_inner);
		const __m128i v_inner_swap = _mm_shuffle_epi32(v_inner, _MM_SHUFFLE(1, 0, 3, 2));
		const __m128i v_mid_idx = _mm_avg_epu8(v_inner, v_inner_swap);

		const __m128i w_outer = _mm_shuffle_epi8(tab, v_outer);
		const __m128i w_inner = _mm_shuffle_epi8(tab, v_inner);
		const __m128i w_mid = _mm_shuffle_epi8(tab, v_mid_idx);

		const __m128i c5_11 = _mm_set1_epi16(0x0B05);
		const __m128i v8 = _mm_set1_epi16(8);
		const __m128i zero = _mm_setzero_si128();

		const __m128i pair1 = _mm_unpacklo_epi8(w_outer, w_mid);
		const __m128i pred1 = _mm_srli_epi16(_mm_add_epi16(_mm_maddubs_epi16(pair1, c5_11), v8), 4);
		const __m128i in1 = _mm_unpacklo_epi8(w_inner, zero);
		const __m128i d1 = _mm_abs_epi16(_mm_sub_epi16(pred1, in1));

		const __m128i pair2 = _mm_unpackhi_epi8(w_outer, w_mid);
		const __m128i pred2 = _mm_srli_epi16(_mm_add_epi16(_mm_maddubs_epi16(pair2, c5_11), v8), 4);
		const __m128i in2 = _mm_unpackhi_epi8(w_inner, zero);
		const __m128i d2 = _mm_abs_epi16(_mm_sub_epi16(pred2, in2));

		__m128i mx = _mm_max_epi16(d1, d2);
		mx = _mm_max_epi16(mx, _mm_shuffle_epi32(mx, _MM_SHUFFLE(2, 3, 0, 1)));
		mx = _mm_max_epi16(mx, _mm_srli_epi32(mx, 16));
		max34 = (uint32_t)_mm_extract_epi16(mx, 0);
		max43 = (uint32_t)_mm_extract_epi16(mx, 4);

		const __m128i sq = _mm_add_epi32(_mm_madd_epi16(d1, d1), _mm_madd_epi16(d2, d2));
		const __m128i sq_sum = _mm_hadd_epi32(sq, sq);
		sse34 = (uint32_t)_mm_cvtsi128_si32(sq_sum);
		sse43 = (uint32_t)_mm_extract_epi32(sq_sum, 1);
	}

	static BASISU_FORCE_INLINE void eval_block_deq64_simd(
		const uint8_t* pWeights16, const uint8_t* pWTab16,
		uint32_t& sse34, uint32_t& max34, uint32_t& sse43, uint32_t& max43)
	{
		bc7_astc_eval_deq64_vec_sse41(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeights16)), pWTab16, sse34, max34, sse43, max43);
	}

	static BASISU_FORCE_INLINE void eval_block_deq64_w64_simd(
		uint64_t w64, const uint8_t* pWTab16,
		uint32_t& sse34, uint32_t& max34, uint32_t& sse43, uint32_t& max43)
	{
		bc7_astc_eval_deq64_vec_sse41(bc7_astc_unpack_w64_sse41(w64), pWTab16, sse34, max34, sse43, max43);
	}

	static BASISU_FORCE_INLINE void bc7_astc_mode6_rgba_weights_vec_sse41(__m128i vw, bool inv, uint8_t* pDst16)
	{
		BASIST_BC7_ASTC_SIMD_DISPATCH_HOOK(cBC7ASTCSimd_Mode6RGBAWeights);
		const __m128i lut = inv
			? _mm_setr_epi8(1, 5, 9, 9, 3, 7, 11, 11, 10, 10, 6, 2, 8, 8, 4, 0)
			: _mm_setr_epi8(0, 4, 8, 8, 2, 6, 10, 10, 11, 11, 7, 3, 9, 9, 5, 1);
		_mm_storeu_si128(reinterpret_cast<__m128i*>(pDst16), _mm_shuffle_epi8(lut, vw));
	}

	static BASISU_FORCE_INLINE void mode6_rgba_weights_w64_simd(uint64_t w64, bool inv, uint8_t* pDst16)
	{
		bc7_astc_mode6_rgba_weights_vec_sse41(bc7_astc_unpack_w64_sse41(w64), inv, pDst16);
	}

#endif // BASISD_TRANSCODER_WASM_SIMD
