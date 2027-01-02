// File: basisu_xbc7_decoder.inl
// XBC7 decoder implementation. #included at the END of basisu_transcoder.cpp
// (the transcoder stays a single .cpp). Declarations live in
// basisu_xbc7_decoder.h. Decoding REQUIRES zstd (BASISD_SUPPORT_KTX2_ZSTD); when
// that is disabled the public entry points fail with an error.
namespace basist {
namespace xbc7 {

	// ---- Bit-exact integer SIMD 4x4 fixed16_16 IDCT (WASM SIMD128, native SSE4.1 & AArch64 NEON) ----
	// Exact mathematical identity with dct4::inverse_ortho() + fixed16_16::from_sum() for every
	// possible int32_t Q15.16 input bit-pattern.
	static_assert(sizeof(fixed16_16) == 4 && alignof(fixed16_16) == 4 && std::is_trivially_copyable<fixed16_16>::value,
		"fixed16_16 must be a 4-byte trivially copyable int32 wrapper");
	static_assert(sizeof(int) == 4, "XBC7 IDCT SIMD assumes 32-bit int weight predictions");
	static_assert(dct4::fxk::HALF.v == 32768 && dct4::fxk::C1.v == 42813 && dct4::fxk::C3.v == 17734,
		"XBC7 IDCT SIMD constants must match dct4::fxk");

#if BASISD_TRANSCODER_WASM_SIMD

	// Pure 4-wide i32x4 WASM SIMD128 kernel (avoids i64x2.mul / i64x2.shr_s which lack native x64
	// instructions and suffer heavy emulation in V8 TurboFan). Splits y = y_h*65536 + y_l with
	// signed 16-bit y_l in [-32768, 32767], guaranteeing |y1_l*C1 +/- y3_l*C3| <= 1.984e9 < 2^31
	// and exact 0-ULP parity for all -2^27 <= s <= 2^27 - 1 (all real XUBC7 inputs are << 2^25);
	// out-of-range synthetic inputs fall back to the scalar reference path.
	static inline void xbc7_transpose4x4_i32_wasm(v128_t& r0, v128_t& r1, v128_t& r2, v128_t& r3)
	{
		const v128_t t0 = wasm_i32x4_shuffle(r0, r1, 0, 4, 1, 5);
		const v128_t t1 = wasm_i32x4_shuffle(r0, r1, 2, 6, 3, 7);
		const v128_t t2 = wasm_i32x4_shuffle(r2, r3, 0, 4, 1, 5);
		const v128_t t3 = wasm_i32x4_shuffle(r2, r3, 2, 6, 3, 7);
		r0 = wasm_i64x2_shuffle(t0, t2, 0, 2);
		r1 = wasm_i64x2_shuffle(t0, t2, 1, 3);
		r2 = wasm_i64x2_shuffle(t1, t3, 0, 2);
		r3 = wasm_i64x2_shuffle(t1, t3, 1, 3);
	}

	static inline v128_t xbc7_round_hilo_wasm(v128_t s_hi, v128_t s_lo)
	{
		// Exact S = s_hi * 65536 + s_lo; sign(S) == sign(s_hi + (s_lo >> 16)).
		// Arithmetic shift right of (s_lo + 32768 + neg) absorbs the carry without masking.
		const v128_t neg = wasm_i32x4_shr(wasm_i32x4_add(s_hi, wasm_i32x4_shr(s_lo, 16)), 31);
		const v128_t adj = wasm_i32x4_add(wasm_i32x4_add(s_lo, wasm_i32x4_const_splat(32768)), neg);
		return wasm_i32x4_add(s_hi, wasm_i32x4_shr(adj, 16));
	}

	static inline void xbc7_idct_1d4x4_wasm(
		v128_t y0, v128_t y1, v128_t y2, v128_t y3,
		v128_t& x0, v128_t& x1, v128_t& x2, v128_t& x3)
	{
		const v128_t vMask16 = wasm_i32x4_const_splat(0xFFFF);
		const v128_t vHalf = wasm_i32x4_const_splat(32768);
		const v128_t vC1 = wasm_i32x4_const_splat(dct4::fxk::C1.v);
		const v128_t vC3 = wasm_i32x4_const_splat(dct4::fxk::C3.v);
		const v128_t vOne = wasm_i32x4_const_splat(1);

		const v128_t s02 = wasm_i32x4_add(y0, y2);
		const v128_t d02 = wasm_i32x4_sub(y0, y2);
		const v128_t b0_h = wasm_i32x4_shr(s02, 1);
		const v128_t b0_l = wasm_i32x4_shl(wasm_v128_and(s02, vOne), 15);
		const v128_t b1_h = wasm_i32x4_shr(d02, 1);
		const v128_t b1_l = wasm_i32x4_shl(wasm_v128_and(d02, vOne), 15);

		const v128_t y1_l = wasm_i32x4_shr(wasm_i32x4_shl(y1, 16), 16);
		const v128_t y1_h = wasm_i32x4_shr(wasm_i32x4_add(y1, vHalf), 16);
		const v128_t y3_l = wasm_i32x4_shr(wasm_i32x4_shl(y3, 16), 16);
		const v128_t y3_h = wasm_i32x4_shr(wasm_i32x4_add(y3, vHalf), 16);

		const v128_t t0_l_raw = wasm_i32x4_add(wasm_i32x4_mul(y1_l, vC1), wasm_i32x4_mul(y3_l, vC3));
		const v128_t t0_h = wasm_i32x4_add(wasm_i32x4_add(wasm_i32x4_mul(y1_h, vC1), wasm_i32x4_mul(y3_h, vC3)), wasm_i32x4_shr(t0_l_raw, 16));
		const v128_t t0_l = wasm_v128_and(t0_l_raw, vMask16);

		const v128_t t1_l_raw = wasm_i32x4_sub(wasm_i32x4_mul(y1_l, vC3), wasm_i32x4_mul(y3_l, vC1));
		const v128_t t1_h = wasm_i32x4_add(wasm_i32x4_sub(wasm_i32x4_mul(y1_h, vC3), wasm_i32x4_mul(y3_h, vC1)), wasm_i32x4_shr(t1_l_raw, 16));
		const v128_t t1_l = wasm_v128_and(t1_l_raw, vMask16);

		x0 = xbc7_round_hilo_wasm(wasm_i32x4_add(b0_h, t0_h), wasm_i32x4_add(b0_l, t0_l));
		x3 = xbc7_round_hilo_wasm(wasm_i32x4_sub(b0_h, t0_h), wasm_i32x4_sub(b0_l, t0_l));
		x1 = xbc7_round_hilo_wasm(wasm_i32x4_add(b1_h, t1_h), wasm_i32x4_add(b1_l, t1_l));
		x2 = xbc7_round_hilo_wasm(wasm_i32x4_sub(b1_h, t1_h), wasm_i32x4_sub(b1_l, t1_l));
	}

	static inline bool xbc7_idct_4x4_core_wasm(
		const fixed16_16* pSrc, uint32_t src_stride,
		v128_t& r0, v128_t& r1, v128_t& r2, v128_t& r3)
	{
		const v128_t s0 = wasm_v128_load(pSrc + 0 * src_stride);
		const v128_t s1 = wasm_v128_load(pSrc + 1 * src_stride);
		const v128_t s2 = wasm_v128_load(pSrc + 2 * src_stride);
		const v128_t s3 = wasm_v128_load(pSrc + 3 * src_stride);

		// Guard: ensure -2^27 <= s <= 2^27 - 1 across all 16 inputs so Pass 1 & Pass 2 stay < 2^29 << 2^31.
		const v128_t m0 = wasm_v128_xor(s0, wasm_i32x4_shr(s0, 31));
		const v128_t m1 = wasm_v128_xor(s1, wasm_i32x4_shr(s1, 31));
		const v128_t m2 = wasm_v128_xor(s2, wasm_i32x4_shr(s2, 31));
		const v128_t m3 = wasm_v128_xor(s3, wasm_i32x4_shr(s3, 31));
		const v128_t mag = wasm_v128_or(wasm_v128_or(m0, m1), wasm_v128_or(m2, m3));
		if (wasm_v128_any_true(wasm_u32x4_shr(mag, 27)))
			return false;

		v128_t t0, t1, t2, t3;
		xbc7_idct_1d4x4_wasm(s0, s1, s2, s3, t0, t1, t2, t3);
		xbc7_transpose4x4_i32_wasm(t0, t1, t2, t3);
		xbc7_idct_1d4x4_wasm(t0, t1, t2, t3, r0, r1, r2, r3);
		xbc7_transpose4x4_i32_wasm(r0, r1, r2, r3);
		return true;
	}

	static inline void idct_4x4_wasm(const fixed16_16* pSrc, uint32_t src_stride,
		fixed16_16* pDst, uint32_t dst_stride)
	{
		v128_t r0, r1, r2, r3;
		if (!xbc7_idct_4x4_core_wasm(pSrc, src_stride, r0, r1, r2, r3))
		{
			idct_4x4_scalar(pSrc, src_stride, pDst, dst_stride);
			return;
		}
		BASIST_XBC7_IDCT_SIMD_DISPATCH_HOOK(basist::cXbc7IdctSimd_Idct4x4);
		wasm_v128_store(pDst + 0 * dst_stride, r0);
		wasm_v128_store(pDst + 1 * dst_stride, r1);
		wasm_v128_store(pDst + 2 * dst_stride, r2);
		wasm_v128_store(pDst + 3 * dst_stride, r3);
	}

	static inline void idct_4x4_to_weights_wasm(const fixed16_16 pSrc[16], const int* pWeight_predictions,
		uint32_t num_weight_bits, uint8_t pDst_weights[16])
	{
		BASIST_ASSERT((num_weight_bits >= 2) && (num_weight_bits <= 4));
		BASIST_ASSERT(basist::bc7u::g_weight_quant[2][64]);

		v128_t r0, r1, r2, r3;
		if (!xbc7_idct_4x4_core_wasm(pSrc, 4u, r0, r1, r2, r3))
		{
			idct_4x4_to_weights_scalar(pSrc, pWeight_predictions, num_weight_bits, pDst_weights);
			return;
		}
		BASIST_XBC7_IDCT_SIMD_DISPATCH_HOOK(basist::cXbc7IdctSimd_Idct4x4ToWeights);

		if (pWeight_predictions)
		{
			r0 = wasm_i32x4_add(r0, wasm_i32x4_shl(wasm_v128_load(pWeight_predictions + 0), 16));
			r1 = wasm_i32x4_add(r1, wasm_i32x4_shl(wasm_v128_load(pWeight_predictions + 4), 16));
			r2 = wasm_i32x4_add(r2, wasm_i32x4_shl(wasm_v128_load(pWeight_predictions + 8), 16));
			r3 = wasm_i32x4_add(r3, wasm_i32x4_shl(wasm_v128_load(pWeight_predictions + 12), 16));
		}

		const v128_t vZero = wasm_i32x4_const_splat(0);
		const v128_t vMaxFx = wasm_i32x4_const_splat(64 * fixed16_16::ONE);
		const v128_t vHalfFx = wasm_i32x4_const_splat(fixed16_16::ONE >> 1);
		r0 = wasm_u32x4_shr(wasm_i32x4_add(wasm_i32x4_min(wasm_i32x4_max(r0, vZero), vMaxFx), vHalfFx), 16);
		r1 = wasm_u32x4_shr(wasm_i32x4_add(wasm_i32x4_min(wasm_i32x4_max(r1, vZero), vMaxFx), vHalfFx), 16);
		r2 = wasm_u32x4_shr(wasm_i32x4_add(wasm_i32x4_min(wasm_i32x4_max(r2, vZero), vMaxFx), vHalfFx), 16);
		r3 = wasm_u32x4_shr(wasm_i32x4_add(wasm_i32x4_min(wasm_i32x4_max(r3, vZero), vMaxFx), vHalfFx), 16);

		const v128_t vals = wasm_u8x16_narrow_i16x8(wasm_i16x8_narrow_i32x4(r0, r1), wasm_i16x8_narrow_i32x4(r2, r3));

		const uint8_t* pTab = basist::bc7u::g_weight_quant[num_weight_bits - 2];
		const v128_t tab0 = wasm_v128_load(pTab + 0);
		const v128_t tab1 = wasm_v128_load(pTab + 16);
		const v128_t tab2 = wasm_v128_load(pTab + 32);
		const v128_t tab3 = wasm_v128_load(pTab + 48);
		const v128_t tab64 = wasm_i8x16_splat((int8_t)pTab[64]);

		// WASM i8x16.swizzle returns 0 for any unsigned index >= 16, so subtracting 16/32/48 masks out-of-range lanes automatically.
		v128_t res = wasm_i8x16_swizzle(tab0, vals);
		res = wasm_v128_or(res, wasm_i8x16_swizzle(tab1, wasm_i8x16_sub(vals, wasm_i8x16_const_splat(16))));
		res = wasm_v128_or(res, wasm_i8x16_swizzle(tab2, wasm_i8x16_sub(vals, wasm_i8x16_const_splat(32))));
		res = wasm_v128_or(res, wasm_i8x16_swizzle(tab3, wasm_i8x16_sub(vals, wasm_i8x16_const_splat(48))));
		res = wasm_v128_or(res, wasm_v128_and(wasm_i8x16_eq(vals, wasm_i8x16_const_splat(64)), tab64));

		wasm_v128_store(pDst_weights, res);
	}

#elif BASISD_TRANSCODER_SSE41

	static inline __m128i xbc7_load4_fx_sse(const fixed16_16* p)
	{
		int32_t tmp[4];
		memcpy(tmp, p, sizeof(tmp));
		return _mm_loadu_si128(reinterpret_cast<const __m128i*>(tmp));
	}

	static inline void xbc7_store4_fx_sse(fixed16_16* p, __m128i v)
	{
		int32_t tmp[4];
		_mm_storeu_si128(reinterpret_cast<__m128i*>(tmp), v);
		memcpy(p, tmp, sizeof(tmp));
	}

	static inline void xbc7_transpose4x4_epi32_sse(__m128i& r0, __m128i& r1, __m128i& r2, __m128i& r3)
	{
		const __m128i t0 = _mm_unpacklo_epi32(r0, r1);
		const __m128i t1 = _mm_unpackhi_epi32(r0, r1);
		const __m128i t2 = _mm_unpacklo_epi32(r2, r3);
		const __m128i t3 = _mm_unpackhi_epi32(r2, r3);
		r0 = _mm_unpacklo_epi64(t0, t2);
		r1 = _mm_unpackhi_epi64(t0, t2);
		r2 = _mm_unpacklo_epi64(t1, t3);
		r3 = _mm_unpackhi_epi64(t1, t3);
	}

	// Rounds two pairs of int64 sums (s_even = lanes {0,2}, s_odd = lanes {1,3}) half-away-from-zero
	// by 16 bits and packs the 4 int32 results into [lane0, lane1, lane2, lane3].
	static inline __m128i xbc7_round_pack_sse41(__m128i s_even, __m128i s_odd, __m128i vHalf64)
	{
		const __m128i u_even = _mm_sub_epi64(_mm_add_epi64(s_even, vHalf64), _mm_srli_epi64(s_even, 63));
		const __m128i u_odd = _mm_sub_epi64(_mm_add_epi64(s_odd, vHalf64), _mm_srli_epi64(s_odd, 63));
		return _mm_blend_epi16(_mm_srli_epi64(u_even, 16), _mm_slli_epi64(u_odd, 16), 0xCC);
	}

	// 4 parallel 1D 4-point fixed16_16 IDCTs across the 4 int32 lanes of (y0, y1, y2, y3).
	static inline void xbc7_idct_1d4x4_sse41(
		__m128i y0, __m128i y1, __m128i y2, __m128i y3,
		__m128i& x0, __m128i& x1, __m128i& x2, __m128i& x3)
	{
		// _mm_set_epi32(0, 32768, 0, 32768) works both as int64x2 {32768, 32768} and for _mm_mul_epi32 on lanes {0,2}.
		const __m128i vHalf64 = _mm_set_epi32(0, dct4::fxk::HALF.v, 0, dct4::fxk::HALF.v);
		const __m128i vC1 = _mm_set_epi32(0, dct4::fxk::C1.v, 0, dct4::fxk::C1.v);
		const __m128i vC3 = _mm_set_epi32(0, dct4::fxk::C3.v, 0, dct4::fxk::C3.v);

		// Even lanes {0, 2}: directly in lanes 0 and 2 for _mm_mul_epi32
		const __m128i y0h_e = _mm_mul_epi32(y0, vHalf64);
		const __m128i y2h_e = _mm_mul_epi32(y2, vHalf64);
		const __m128i b0_e = _mm_add_epi64(y0h_e, y2h_e);
		const __m128i b1_e = _mm_sub_epi64(y0h_e, y2h_e);
		const __m128i t0_e = _mm_add_epi64(_mm_mul_epi32(y1, vC1), _mm_mul_epi32(y3, vC3));
		const __m128i t1_e = _mm_sub_epi64(_mm_mul_epi32(y1, vC3), _mm_mul_epi32(y3, vC1));

		// Odd lanes {1, 3}: shift down to lanes 0 and 2
		const __m128i y0_o = _mm_srli_epi64(y0, 32);
		const __m128i y1_o = _mm_srli_epi64(y1, 32);
		const __m128i y2_o = _mm_srli_epi64(y2, 32);
		const __m128i y3_o = _mm_srli_epi64(y3, 32);
		const __m128i y0h_o = _mm_mul_epi32(y0_o, vHalf64);
		const __m128i y2h_o = _mm_mul_epi32(y2_o, vHalf64);
		const __m128i b0_o = _mm_add_epi64(y0h_o, y2h_o);
		const __m128i b1_o = _mm_sub_epi64(y0h_o, y2h_o);
		const __m128i t0_o = _mm_add_epi64(_mm_mul_epi32(y1_o, vC1), _mm_mul_epi32(y3_o, vC3));
		const __m128i t1_o = _mm_sub_epi64(_mm_mul_epi32(y1_o, vC3), _mm_mul_epi32(y3_o, vC1));

		x0 = xbc7_round_pack_sse41(_mm_add_epi64(b0_e, t0_e), _mm_add_epi64(b0_o, t0_o), vHalf64);
		x3 = xbc7_round_pack_sse41(_mm_sub_epi64(b0_e, t0_e), _mm_sub_epi64(b0_o, t0_o), vHalf64);
		x1 = xbc7_round_pack_sse41(_mm_add_epi64(b1_e, t1_e), _mm_add_epi64(b1_o, t1_o), vHalf64);
		x2 = xbc7_round_pack_sse41(_mm_sub_epi64(b1_e, t1_e), _mm_sub_epi64(b1_o, t1_o), vHalf64);
	}

	static inline void xbc7_idct_4x4_core_sse41(
		const fixed16_16* pSrc, uint32_t src_stride,
		__m128i& r0, __m128i& r1, __m128i& r2, __m128i& r3)
	{
		const __m128i s0 = xbc7_load4_fx_sse(pSrc + 0 * src_stride);
		const __m128i s1 = xbc7_load4_fx_sse(pSrc + 1 * src_stride);
		const __m128i s2 = xbc7_load4_fx_sse(pSrc + 2 * src_stride);
		const __m128i s3 = xbc7_load4_fx_sse(pSrc + 3 * src_stride);

		// Pass 1: vertical 1D IDCT on all 4 columns in parallel
		__m128i t0, t1, t2, t3;
		xbc7_idct_1d4x4_sse41(s0, s1, s2, s3, t0, t1, t2, t3);

		// Transpose rows -> cols for Pass 2
		xbc7_transpose4x4_epi32_sse(t0, t1, t2, t3);

		// Pass 2: horizontal 1D IDCT on all 4 rows in parallel
		xbc7_idct_1d4x4_sse41(t0, t1, t2, t3, r0, r1, r2, r3);

		// Transpose back to row-major order
		xbc7_transpose4x4_epi32_sse(r0, r1, r2, r3);
	}

	static inline void idct_4x4_sse41(const fixed16_16* pSrc, uint32_t src_stride,
		fixed16_16* pDst, uint32_t dst_stride)
	{
		BASIST_XBC7_IDCT_SIMD_DISPATCH_HOOK(basist::cXbc7IdctSimd_Idct4x4);

		__m128i r0, r1, r2, r3;
		xbc7_idct_4x4_core_sse41(pSrc, src_stride, r0, r1, r2, r3);

		xbc7_store4_fx_sse(pDst + 0 * dst_stride, r0);
		xbc7_store4_fx_sse(pDst + 1 * dst_stride, r1);
		xbc7_store4_fx_sse(pDst + 2 * dst_stride, r2);
		xbc7_store4_fx_sse(pDst + 3 * dst_stride, r3);
	}

	static inline void idct_4x4_to_weights_sse41(const fixed16_16 pSrc[16], const int* pWeight_predictions,
		uint32_t num_weight_bits, uint8_t pDst_weights[16])
	{
		BASIST_XBC7_IDCT_SIMD_DISPATCH_HOOK(basist::cXbc7IdctSimd_Idct4x4ToWeights);
		BASIST_ASSERT((num_weight_bits >= 2) && (num_weight_bits <= 4));
		BASIST_ASSERT(basist::bc7u::g_weight_quant[2][64]);

		__m128i r0, r1, r2, r3;
		xbc7_idct_4x4_core_sse41(pSrc, 4u, r0, r1, r2, r3);

		if (pWeight_predictions)
		{
			r0 = _mm_add_epi32(r0, _mm_slli_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeight_predictions + 0)), 16));
			r1 = _mm_add_epi32(r1, _mm_slli_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeight_predictions + 4)), 16));
			r2 = _mm_add_epi32(r2, _mm_slli_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeight_predictions + 8)), 16));
			r3 = _mm_add_epi32(r3, _mm_slli_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeight_predictions + 12)), 16));
		}

		// Clamp Q15.16 to [0, 64.0], then (v + 0.5) >> 16 == clamp(round_to_int(v), 0, 64) bit-exact for all Q15.16 inputs.
		const __m128i vZero = _mm_setzero_si128();
		const __m128i vMaxFx = _mm_set1_epi32(64 * fixed16_16::ONE);
		const __m128i vHalfFx = _mm_set1_epi32(fixed16_16::ONE >> 1);

		r0 = _mm_srli_epi32(_mm_add_epi32(_mm_min_epi32(_mm_max_epi32(r0, vZero), vMaxFx), vHalfFx), 16);
		r1 = _mm_srli_epi32(_mm_add_epi32(_mm_min_epi32(_mm_max_epi32(r1, vZero), vMaxFx), vHalfFx), 16);
		r2 = _mm_srli_epi32(_mm_add_epi32(_mm_min_epi32(_mm_max_epi32(r2, vZero), vMaxFx), vHalfFx), 16);
		r3 = _mm_srli_epi32(_mm_add_epi32(_mm_min_epi32(_mm_max_epi32(r3, vZero), vMaxFx), vHalfFx), 16);

		const __m128i vals = _mm_packus_epi16(_mm_packs_epi32(r0, r1), _mm_packs_epi32(r2, r3));

		const uint8_t* pTab = basist::bc7u::g_weight_quant[num_weight_bits - 2];
		const __m128i tab0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pTab + 0));
		const __m128i tab1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pTab + 16));
		const __m128i tab2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pTab + 32));
		const __m128i tab3 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pTab + 48));
		const __m128i tab64 = _mm_set1_epi8((char)pTab[64]);

		const __m128i hi = _mm_and_si128(_mm_srli_epi16(vals, 4), _mm_set1_epi8(15));
		__m128i res = _mm_and_si128(_mm_cmpeq_epi8(hi, vZero), _mm_shuffle_epi8(tab0, vals));
		res = _mm_or_si128(res, _mm_and_si128(_mm_cmpeq_epi8(hi, _mm_set1_epi8(1)), _mm_shuffle_epi8(tab1, vals)));
		res = _mm_or_si128(res, _mm_and_si128(_mm_cmpeq_epi8(hi, _mm_set1_epi8(2)), _mm_shuffle_epi8(tab2, vals)));
		res = _mm_or_si128(res, _mm_and_si128(_mm_cmpeq_epi8(hi, _mm_set1_epi8(3)), _mm_shuffle_epi8(tab3, vals)));
		res = _mm_or_si128(res, _mm_and_si128(_mm_cmpeq_epi8(hi, _mm_set1_epi8(4)), tab64));

		_mm_storeu_si128(reinterpret_cast<__m128i*>(pDst_weights), res);
	}

#elif BASISD_TRANSCODER_NEON

	static inline int32x4_t xbc7_load4_fx_neon(const fixed16_16* p)
	{
		int32_t tmp[4];
		memcpy(tmp, p, sizeof(tmp));
		return vld1q_s32(tmp);
	}

	static inline void xbc7_store4_fx_neon(fixed16_16* p, int32x4_t v)
	{
		int32_t tmp[4];
		vst1q_s32(tmp, v);
		memcpy(p, tmp, sizeof(tmp));
	}

	static inline void xbc7_transpose4x4_s32_neon(int32x4_t& r0, int32x4_t& r1, int32x4_t& r2, int32x4_t& r3)
	{
		const int32x4_t t0 = vtrn1q_s32(r0, r1);
		const int32x4_t t1 = vtrn2q_s32(r0, r1);
		const int32x4_t t2 = vtrn1q_s32(r2, r3);
		const int32x4_t t3 = vtrn2q_s32(r2, r3);
		r0 = vreinterpretq_s32_s64(vzip1q_s64(vreinterpretq_s64_s32(t0), vreinterpretq_s64_s32(t2)));
		r1 = vreinterpretq_s32_s64(vzip1q_s64(vreinterpretq_s64_s32(t1), vreinterpretq_s64_s32(t3)));
		r2 = vreinterpretq_s32_s64(vzip2q_s64(vreinterpretq_s64_s32(t0), vreinterpretq_s64_s32(t2)));
		r3 = vreinterpretq_s32_s64(vzip2q_s64(vreinterpretq_s64_s32(t1), vreinterpretq_s64_s32(t3)));
	}

	// Rounds two pairs of int64 sums (s_lo = lanes {0,1}, s_hi = lanes {2,3}) half-away-from-zero
	// by 16 bits and narrows to 4 int32 lanes [lane0, lane1, lane2, lane3].
	static inline int32x4_t xbc7_round_pack_neon(int64x2_t s_lo, int64x2_t s_hi, int64x2_t vHalf64)
	{
		const int64x2_t u_lo = vaddq_s64(vaddq_s64(s_lo, vHalf64), vshrq_n_s64(s_lo, 63));
		const int64x2_t u_hi = vaddq_s64(vaddq_s64(s_hi, vHalf64), vshrq_n_s64(s_hi, 63));
		return vshrn_high_n_s64(vshrn_n_s64(u_lo, 16), u_hi, 16);
	}

	// 4 parallel 1D 4-point fixed16_16 IDCTs across the 4 int32 lanes of (y0, y1, y2, y3).
	static inline void xbc7_idct_1d4x4_neon(
		int32x4_t y0, int32x4_t y1, int32x4_t y2, int32x4_t y3,
		int32x4_t& x0, int32x4_t& x1, int32x4_t& x2, int32x4_t& x3)
	{
		const int64x2_t vHalf64 = vdupq_n_s64(dct4::fxk::HALF.v);
		const int32x2_t vC1_2 = vdup_n_s32(dct4::fxk::C1.v);
		const int32x2_t vC3_2 = vdup_n_s32(dct4::fxk::C3.v);
		const int32x4_t vC1_4 = vdupq_n_s32(dct4::fxk::C1.v);
		const int32x4_t vC3_4 = vdupq_n_s32(dct4::fxk::C3.v);

		// Low lanes {0, 1}
		const int32x2_t y0_lo = vget_low_s32(y0);
		const int32x2_t y1_lo = vget_low_s32(y1);
		const int32x2_t y2_lo = vget_low_s32(y2);
		const int32x2_t y3_lo = vget_low_s32(y3);

		const int64x2_t b0_lo = vshlq_n_s64(vaddl_s32(y0_lo, y2_lo), 15);
		const int64x2_t b1_lo = vshlq_n_s64(vsubl_s32(y0_lo, y2_lo), 15);
		const int64x2_t t0_lo = vmlal_s32(vmull_s32(y1_lo, vC1_2), y3_lo, vC3_2);
		const int64x2_t t1_lo = vmlsl_s32(vmull_s32(y1_lo, vC3_2), y3_lo, vC1_2);

		// High lanes {2, 3}
		const int64x2_t b0_hi = vshlq_n_s64(vaddl_high_s32(y0, y2), 15);
		const int64x2_t b1_hi = vshlq_n_s64(vsubl_high_s32(y0, y2), 15);
		const int64x2_t t0_hi = vmlal_high_s32(vmull_high_s32(y1, vC1_4), y3, vC3_4);
		const int64x2_t t1_hi = vmlsl_high_s32(vmull_high_s32(y1, vC3_4), y3, vC1_4);

		x0 = xbc7_round_pack_neon(vaddq_s64(b0_lo, t0_lo), vaddq_s64(b0_hi, t0_hi), vHalf64);
		x3 = xbc7_round_pack_neon(vsubq_s64(b0_lo, t0_lo), vsubq_s64(b0_hi, t0_hi), vHalf64);
		x1 = xbc7_round_pack_neon(vaddq_s64(b1_lo, t1_lo), vaddq_s64(b1_hi, t1_hi), vHalf64);
		x2 = xbc7_round_pack_neon(vsubq_s64(b1_lo, t1_lo), vsubq_s64(b1_hi, t1_hi), vHalf64);
	}

	static inline void xbc7_idct_4x4_core_neon(
		const fixed16_16* pSrc, uint32_t src_stride,
		int32x4_t& r0, int32x4_t& r1, int32x4_t& r2, int32x4_t& r3)
	{
		const int32x4_t s0 = xbc7_load4_fx_neon(pSrc + 0 * src_stride);
		const int32x4_t s1 = xbc7_load4_fx_neon(pSrc + 1 * src_stride);
		const int32x4_t s2 = xbc7_load4_fx_neon(pSrc + 2 * src_stride);
		const int32x4_t s3 = xbc7_load4_fx_neon(pSrc + 3 * src_stride);

		// Pass 1: vertical 1D IDCT on all 4 columns in parallel
		int32x4_t t0, t1, t2, t3;
		xbc7_idct_1d4x4_neon(s0, s1, s2, s3, t0, t1, t2, t3);

		// Transpose rows -> cols for Pass 2
		xbc7_transpose4x4_s32_neon(t0, t1, t2, t3);

		// Pass 2: horizontal 1D IDCT on all 4 rows in parallel
		xbc7_idct_1d4x4_neon(t0, t1, t2, t3, r0, r1, r2, r3);

		// Transpose back to row-major order
		xbc7_transpose4x4_s32_neon(r0, r1, r2, r3);
	}

	static inline void idct_4x4_neon(const fixed16_16* pSrc, uint32_t src_stride,
		fixed16_16* pDst, uint32_t dst_stride)
	{
		BASIST_XBC7_IDCT_SIMD_DISPATCH_HOOK(basist::cXbc7IdctSimd_Idct4x4);

		int32x4_t r0, r1, r2, r3;
		xbc7_idct_4x4_core_neon(pSrc, src_stride, r0, r1, r2, r3);

		xbc7_store4_fx_neon(pDst + 0 * dst_stride, r0);
		xbc7_store4_fx_neon(pDst + 1 * dst_stride, r1);
		xbc7_store4_fx_neon(pDst + 2 * dst_stride, r2);
		xbc7_store4_fx_neon(pDst + 3 * dst_stride, r3);
	}

	static inline void idct_4x4_to_weights_neon(const fixed16_16 pSrc[16], const int* pWeight_predictions,
		uint32_t num_weight_bits, uint8_t pDst_weights[16])
	{
		BASIST_XBC7_IDCT_SIMD_DISPATCH_HOOK(basist::cXbc7IdctSimd_Idct4x4ToWeights);
		BASIST_ASSERT((num_weight_bits >= 2) && (num_weight_bits <= 4));
		BASIST_ASSERT(basist::bc7u::g_weight_quant[2][64]);

		int32x4_t r0, r1, r2, r3;
		xbc7_idct_4x4_core_neon(pSrc, 4u, r0, r1, r2, r3);

		if (pWeight_predictions)
		{
			r0 = vaddq_s32(r0, vshlq_n_s32(vld1q_s32(pWeight_predictions + 0), 16));
			r1 = vaddq_s32(r1, vshlq_n_s32(vld1q_s32(pWeight_predictions + 4), 16));
			r2 = vaddq_s32(r2, vshlq_n_s32(vld1q_s32(pWeight_predictions + 8), 16));
			r3 = vaddq_s32(r3, vshlq_n_s32(vld1q_s32(pWeight_predictions + 12), 16));
		}

		// Clamp Q15.16 to [0, 64.0], then vrshrn_n_s32(v, 16) == (v + 32768) >> 16 == clamp(round_to_int(v), 0, 64).
		const int32x4_t vZero = vdupq_n_s32(0);
		const int32x4_t vMaxFx = vdupq_n_s32(64 * fixed16_16::ONE);

		r0 = vminq_s32(vmaxq_s32(r0, vZero), vMaxFx);
		r1 = vminq_s32(vmaxq_s32(r1, vZero), vMaxFx);
		r2 = vminq_s32(vmaxq_s32(r2, vZero), vMaxFx);
		r3 = vminq_s32(vmaxq_s32(r3, vZero), vMaxFx);

		const int16x8_t p01 = vrshrn_high_n_s32(vrshrn_n_s32(r0, 16), r1, 16);
		const int16x8_t p23 = vrshrn_high_n_s32(vrshrn_n_s32(r2, 16), r3, 16);
		const uint8x16_t vals = vqmovun_high_s16(vqmovun_s16(p01), p23);

		const uint8_t* pTab = basist::bc7u::g_weight_quant[num_weight_bits - 2];
		const uint8x16x4_t tab = {{ vld1q_u8(pTab), vld1q_u8(pTab + 16), vld1q_u8(pTab + 32), vld1q_u8(pTab + 48) }};
		const uint8x16_t tab64 = vdupq_n_u8(pTab[64]);
		const uint8x16_t res = vbslq_u8(vceqq_u8(vals, vdupq_n_u8(64)), tab64, vqtbl4q_u8(tab, vals));

		vst1q_u8(pDst_weights, res);
	}

#endif // BASISD_TRANSCODER_WASM_SIMD / BASISD_TRANSCODER_SSE41 / BASISD_TRANSCODER_NEON

	void idct_4x4(const fixed16_16* pSrc, uint32_t src_stride, fixed16_16* pDst, uint32_t dst_stride)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		if (g_transcoder_use_simd)
		{
			idct_4x4_wasm(pSrc, src_stride, pDst, dst_stride);
			return;
		}
#elif BASISD_TRANSCODER_SSE41
		if (g_transcoder_use_simd)
		{
			idct_4x4_sse41(pSrc, src_stride, pDst, dst_stride);
			return;
		}
#elif BASISD_TRANSCODER_NEON
		if (g_transcoder_use_simd)
		{
			idct_4x4_neon(pSrc, src_stride, pDst, dst_stride);
			return;
		}
#endif
		idct_4x4_scalar(pSrc, src_stride, pDst, dst_stride);
	}

	void idct_4x4_to_weights(const fixed16_16 pSrc[16], const int* pWeight_predictions,
		uint32_t num_weight_bits, uint8_t pDst_weights[16])
	{
#if BASISD_TRANSCODER_WASM_SIMD
		if (g_transcoder_use_simd)
		{
			idct_4x4_to_weights_wasm(pSrc, pWeight_predictions, num_weight_bits, pDst_weights);
			return;
		}
#elif BASISD_TRANSCODER_SSE41
		if (g_transcoder_use_simd)
		{
			idct_4x4_to_weights_sse41(pSrc, pWeight_predictions, num_weight_bits, pDst_weights);
			return;
		}
#elif BASISD_TRANSCODER_NEON
		if (g_transcoder_use_simd)
		{
			idct_4x4_to_weights_neon(pSrc, pWeight_predictions, num_weight_bits, pDst_weights);
			return;
		}
#endif
		idct_4x4_to_weights_scalar(pSrc, pWeight_predictions, num_weight_bits, pDst_weights);
	}

	bool eval_weight_predictor(
		uint32_t cand_index, uint32_t amp_code,
		uint32_t bx, uint32_t by, uint32_t num_blocks_x,
		const tile_bounds& tile, // every block reference is clamped to this AABB (encoder: the job's tile; decoder: the stripe's tile)
		const vector2D<basist::bc7u::log_bc7_block>& log_blks,
		uint32_t p, int pOut_preds[16])
	{
		BASISU_NOTE_UNUSED(num_blocks_x); // bounds now come from the tile
		BASIST_ASSERT(cand_index != cCandAbsolute);
		BASIST_ASSERT(cand_index < cTotalCandidates);
		BASIST_ASSERT(amp_code < 4);
		BASIST_ASSERT(tile.contains((int)bx, (int)by));

		auto fetch_w = [](const basist::bc7u::log_bc7_block* pBlk, uint32_t plane, uint32_t w) -> int
			{
				const uint32_t sp = pBlk->is_dual_plane() ? plane : 0;
				return basist::bc7u::dequant_weight(pBlk->m_weights[sp][w], pBlk->m_weight_bits[sp]);
			};

		const basist::bc7u::log_bc7_block* pLeft_diag_log_blk = tile.contains((int)bx - 1, (int)by - 1) ? &log_blks(bx - 1, by - 1) : nullptr;
		const basist::bc7u::log_bc7_block* pRight_diag_log_blk = tile.contains((int)bx + 1, (int)by - 1) ? &log_blks(bx + 1, by - 1) : nullptr;
		const basist::bc7u::log_bc7_block* pUp_log_blk = tile.contains((int)bx, (int)by - 1) ? &log_blks(bx, by - 1) : nullptr;
		const basist::bc7u::log_bc7_block* pLeft_log_blk = tile.contains((int)bx - 1, (int)by) ? &log_blks(bx - 1, by) : nullptr;

		const basist::bc7u::log_bc7_block* pCand_log_blk = nullptr;

		if (cand_index == cCandAbsolute)
		{

		}
		else if (cand_index >= cCandFirstXYDelta)
		{
			// generic causal block reference (copy); subsumes the old
			// left/up/left-diag/right-diag copy candidates
			const xbc7_xy_delta& delta = g_xbc7_xy_deltas[cand_index - cCandFirstXYDelta];
			const int nx = (int)bx + delta.m_dx;
			const int ny = (int)by + delta.m_dy;

			if (tile.contains(nx, ny))
				pCand_log_blk = &log_blks(nx, ny);

			if (!pCand_log_blk)
				return false;
		}
		else
		{
			if (cand_index == cCandLeftEdge)
				pCand_log_blk = pLeft_log_blk; // left edge
			else if (cand_index == cCandUpperEdge)
				pCand_log_blk = pUp_log_blk; // upper edge
			else if (cand_index == cCandLUBlend)
				pCand_log_blk = (pLeft_log_blk && pUp_log_blk) ? pLeft_log_blk : nullptr; // left+upper edge blend
			else if (cand_index == cCandReflectLeft)
				pCand_log_blk = pLeft_log_blk; // reflect left
			else if (cand_index == cCandReflectUpper)
				pCand_log_blk = pUp_log_blk; // reflect upper
			else if (cand_index == cCandLUAvg)
				pCand_log_blk = (pLeft_log_blk && pUp_log_blk) ? pLeft_log_blk : nullptr; // left+upper edge avg
			else if (cand_index == cCandLUBlendStrong)
				pCand_log_blk = (pLeft_log_blk && pUp_log_blk) ? pLeft_log_blk : nullptr; // left+upper edge stronger distance blend
			else if (cand_index == cCandGradient)
				pCand_log_blk = (pLeft_log_blk && pUp_log_blk && pLeft_diag_log_blk) ? pLeft_log_blk : nullptr; // gradient
			else if (cand_index == cCandGradientDamped)
				pCand_log_blk = (pLeft_log_blk && pUp_log_blk && pLeft_diag_log_blk) ? pLeft_log_blk : nullptr; // damped gradient
			else if (cand_index == cCandDiagAvg)
				pCand_log_blk = (pLeft_diag_log_blk && pRight_diag_log_blk) ? pLeft_diag_log_blk : nullptr; // left/right diagonal avg
			else if (cand_index == cCandDiagEdgeBlend)
				pCand_log_blk = (pLeft_diag_log_blk && pRight_diag_log_blk) ? pLeft_diag_log_blk : nullptr; // diagonal edge blend
			else if (cand_index == cCandUpperDiagEdgeBlend)
				pCand_log_blk = (pUp_log_blk && pLeft_diag_log_blk && pRight_diag_log_blk) ? pLeft_diag_log_blk : nullptr; // upper + diagonal edge blend
			else if ((cand_index == cCandMED) || (cand_index == cCandGAB))
				pCand_log_blk = (pLeft_log_blk && pUp_log_blk && pLeft_diag_log_blk) ? pLeft_log_blk : nullptr; // MED / gradient-adaptive blend
			else if (cand_index == cCandPlaneFit)
				pCand_log_blk = (pLeft_log_blk && pUp_log_blk) ? pLeft_log_blk : nullptr; // LS plane fit
			else if ((cand_index == cCandDDL) && pUp_log_blk && pRight_diag_log_blk)
				pCand_log_blk = pUp_log_blk;
			else if (cand_index == cCandDDR)
				pCand_log_blk = (pLeft_log_blk && pUp_log_blk && pLeft_diag_log_blk) ? pLeft_log_blk : nullptr;

			if (!pCand_log_blk)
				return false;
		}

		int* pWeight_predictions = nullptr;

		int weight_preds[16];
		if (pCand_log_blk)
		{
			for (uint32_t w = 0; w < 16; w++)
			{
				weight_preds[w] = fetch_w(pCand_log_blk, p, w);
			}

			int orig_weight_preds[16];
			memcpy(orig_weight_preds, weight_preds, sizeof(orig_weight_preds));

			if (cand_index == cCandLeftEdge)
			{
				// left edge
				for (uint32_t y = 0; y < 4; y++)
					for (uint32_t x = 0; x < 4; x++)
						weight_preds[index_from_xy(x, y)] = orig_weight_preds[index_from_xy(3, y)];
			}
			else if (cand_index == cCandUpperEdge)
			{
				// upper edge
				for (uint32_t y = 0; y < 4; y++)
					for (uint32_t x = 0; x < 4; x++)
						weight_preds[index_from_xy(x, y)] = orig_weight_preds[index_from_xy(x, 3)];
			}
			else if ((cand_index == cCandLUBlend) || (cand_index == cCandLUAvg) || (cand_index == cCandLUBlendStrong))
			{
				// left+upper edge blend variants.
				// pCand_log_blk is pLeft_log_blk here, so orig_weight_preds contains the left block.
				// Pull upper edge directly from pUp_log_blk.

				int upper_edge[4];

				for (uint32_t x = 0; x < 4; x++)
				{
					const uint32_t w = index_from_xy(x, 3); // upper block's bottom edge

					upper_edge[x] = fetch_w(pUp_log_blk, p, w);
				}

				for (uint32_t y = 0; y < 4; y++)
				{
					const int left_val = orig_weight_preds[index_from_xy(3, y)]; // left block's right edge

					for (uint32_t x = 0; x < 4; x++)
					{
						const int upper_val = upper_edge[x];
						int pred;

						if (cand_index == cCandLUBlend)
						{
							// Existing distance-weighted blend.
							const int wl = 4 - static_cast<int>(x); // 4,3,2,1
							const int wu = 4 - static_cast<int>(y); // 4,3,2,1
							const int den = wl + wu;

							pred = (wl * left_val + wu * upper_val + (den >> 1)) / den;
						}
						else if (cand_index == cCandLUAvg)
						{
							// Simple average.
							pred = (left_val + upper_val + 1) >> 1;
						}
						else // cCandLUBlendStrong
						{
							// Stronger distance weighting: trust the nearest edge more.
							const int dx = 4 - static_cast<int>(x); // 4,3,2,1
							const int dy = 4 - static_cast<int>(y); // 4,3,2,1
							const int wl = dx * dx; // 16,9,4,1
							const int wu = dy * dy; // 16,9,4,1
							const int den = wl + wu;

							pred = (wl * left_val + wu * upper_val + (den >> 1)) / den;
						}

						weight_preds[index_from_xy(x, y)] = pred;
					}
				}
			}
			else if (cand_index == cCandReflectLeft)
			{
				// reflect left
				for (uint32_t y = 0; y < 4; y++)
					for (uint32_t x = 0; x < 4; x++)
						weight_preds[index_from_xy(x, y)] = orig_weight_preds[index_from_xy(3 - x, y)];
			}
			else if (cand_index == cCandReflectUpper)
			{
				// reflect upper
				for (uint32_t y = 0; y < 4; y++)
					for (uint32_t x = 0; x < 4; x++)
						weight_preds[index_from_xy(x, y)] = orig_weight_preds[index_from_xy(x, 3 - y)];
			}
			else if ((cand_index == cCandGradient) || (cand_index == cCandGradientDamped) || (cand_index == cCandMED) || (cand_index == cCandGAB))
			{
				int upper_edge[4];

				for (uint32_t x = 0; x < 4; x++)
				{
					const uint32_t w = index_from_xy(x, 3); // upper block's bottom edge

					upper_edge[x] = fetch_w(pUp_log_blk, p, w);
				}

				const uint32_t corner_w = index_from_xy(3, 3); // upper-left block's bottom-right

				int corner_val;
				corner_val = fetch_w(pLeft_diag_log_blk, p, corner_w);

				for (uint32_t y = 0; y < 4; y++)
				{
					const int left_val = orig_weight_preds[index_from_xy(3, y)]; // left block's right edge

					for (uint32_t x = 0; x < 4; x++)
					{
						const int upper_val = upper_edge[x];

						if (cand_index == cCandGradient)
						{
							int grad = left_val + upper_val - corner_val;
							grad = basisu::clamp<int>(grad, 0, 64);

							weight_preds[index_from_xy(x, y)] = grad;
						}
						else if (cand_index == cCandGradientDamped)
						{
							int grad = left_val + upper_val - corner_val;
							grad = basisu::clamp<int>(grad, 0, 64);

							// Damped gradient: blend gradient with the proven #7 predictor.
							const int wl = 4 - static_cast<int>(x);
							const int wu = 4 - static_cast<int>(y);
							const int den = wl + wu;
							const int blend7 = (wl * left_val + wu * upper_val + (den >> 1)) / den;

							weight_preds[index_from_xy(x, y)] = (grad + blend7 + 1) >> 1;
						}
						else if (cand_index == cCandMED)
						{
							// MED (Median Edge Detector, JPEG-LS / LOCO-I).
							// Plane predictor wrapped in a per-sample edge switch:
							// if the corner is the local extreme, an edge passes
							// between the neighbors -- predict from the neighbor on
							// the current sample's side instead of extrapolating
							// through the edge (which is #12's overshoot failure).
							const int mn = basisu::minimum(left_val, upper_val);
							const int mx = basisu::maximum(left_val, upper_val);

							int pred;
							if (corner_val >= mx)
								pred = mn;
							else if (corner_val <= mn)
								pred = mx;
							else
								pred = left_val + upper_val - corner_val; // in (mn, mx) here, cannot overshoot

							weight_preds[index_from_xy(x, y)] = basisu::clamp<int>(pred, 0, 64);
						}
						else // cCandGAB
						{
							// GAB: gradient-adaptive blend (CALIC-spirit, 3 samples).
							// |left-corner| large => a horizontal edge crossed between
							// the corner row and this row, so the left sample is on the
							// current sample's side of it: trust it more. Symmetrically
							// for |upper-corner| and vertical edges. A self-normalizing
							// soft MED whose weights come from the data, not position.
							const int wl = basisu::iabs(left_val - corner_val) + 1;
							const int wu = basisu::iabs(upper_val - corner_val) + 1;
							const int den = wl + wu;

							const int pred = (wl * left_val + wu * upper_val + (den >> 1)) / den;

							weight_preds[index_from_xy(x, y)] = pred; // convex blend of in-range values: already in [0,64]
						}
					}
				}
			}
			else if (cand_index == cCandDiagAvg)
			{
				// Average upper-left and upper-right diagonal blocks.
				// pCand_log_blk is pLeft_diag_log_blk here, so orig_weight_preds contains upper-left.
				// Pull upper-right directly from pRight_diag_log_blk.

				for (uint32_t w = 0; w < 16; w++)
				{
					int right_diag_val;

					right_diag_val = fetch_w(pRight_diag_log_blk, p, w);

					weight_preds[w] = (orig_weight_preds[w] + right_diag_val + 1) >> 1;
				}
			}
			else if (cand_index == cCandDiagEdgeBlend)
			{
				// Blend upper-left block's right edge with upper-right block's left edge.
				// pCand_log_blk is pLeft_diag_log_blk, so orig_weight_preds contains upper-left.
				// Pull upper-right left edge directly from pRight_diag_log_blk.
				//
				// For each row y:
				//   L = upper-left[3,y]
				//   R = upper-right[0,y]
				// Then interpolate across x.

				int right_diag_left_edge[4];

				for (uint32_t y = 0; y < 4; y++)
				{
					const uint32_t w = index_from_xy(0, y); // upper-right block's left edge

					right_diag_left_edge[y] = fetch_w(pRight_diag_log_blk, p, w);
				}

				for (uint32_t y = 0; y < 4; y++)
				{
					const int left_val = orig_weight_preds[index_from_xy(3, y)]; // upper-left right edge
					const int right_val = right_diag_left_edge[y];                // upper-right left edge

					for (uint32_t x = 0; x < 4; x++)
					{
						// x=0 mostly left_val, x=3 mostly right_val.
						// Use 4-sample interpolation: 3/0, 2/1, 1/2, 0/3.
						const int pred = ((3 - static_cast<int>(x)) * left_val +
							static_cast<int>(x) * right_val + 1) / 3;

						weight_preds[index_from_xy(x, y)] = pred;
					}
				}
			}
			else if (cand_index == cCandUpperDiagEdgeBlend)
			{
				// Blend upper edge predictor with diagonal edge blend.
				//
				// upper_edge[x] = upper block's bottom edge
				// diag_blend[x,y] = horizontal interpolation between:
				//   upper-left block's right edge and upper-right block's left edge
				//
				// This combines direct top continuation with previous-row lateral structure.

				int upper_edge[4];
				int right_diag_left_edge[4];

				for (uint32_t x = 0; x < 4; x++)
				{
					const uint32_t up_w = index_from_xy(x, 3); // upper block's bottom edge

					upper_edge[x] = fetch_w(pUp_log_blk, p, up_w);
				}

				for (uint32_t y = 0; y < 4; y++)
				{
					const uint32_t rd_w = index_from_xy(0, y); // upper-right block's left edge

					right_diag_left_edge[y] = fetch_w(pRight_diag_log_blk, p, rd_w);
				}

				for (uint32_t y = 0; y < 4; y++)
				{
					const int left_diag_right_val = orig_weight_preds[index_from_xy(3, y)]; // upper-left right edge
					const int right_diag_left_val = right_diag_left_edge[y];

					for (uint32_t x = 0; x < 4; x++)
					{
						// Same as #15: lateral predictor from upper-left/right diagonal edges.
						const int diag_blend =
							((3 - static_cast<int>(x)) * left_diag_right_val +
								static_cast<int>(x) * right_diag_left_val + 1) / 3;

						// Same as #6: direct upper edge replicated downward.
						const int up_val = upper_edge[x];

						// Trust upper edge more near y=0, trust diagonal lateral structure more lower in the block.
						const int wu = 4 - static_cast<int>(y); // 4,3,2,1
						const int wd = 1 + static_cast<int>(y); // 1,2,3,4
						const int den = wu + wd;                // always 5

						weight_preds[index_from_xy(x, y)] =
							(wu * up_val + wd * diag_blend + (den >> 1)) / den;
					}
				}
			}
			else if (cand_index == cCandPlaneFit)
			{
				// LS plane fit through left + upper edges.
				// pCand_log_blk is pLeft_log_blk, so orig_weight_preds holds the left block.
				int upper_edge[4];

				for (uint32_t x = 0; x < 4; x++)
				{
					const uint32_t w = index_from_xy(x, 3); // upper block's bottom edge

					upper_edge[x] = fetch_w(pUp_log_blk, p, w);
				}

				int left_edge[4];
				for (uint32_t y = 0; y < 4; y++)
					left_edge[y] = orig_weight_preds[index_from_xy(3, y)]; // left block's right edge

				const int sum_u = upper_edge[0] + upper_edge[1] + upper_edge[2] + upper_edge[3];
				const int sum_l = left_edge[0] + left_edge[1] + left_edge[2] + left_edge[3];

				// LS slopes * 10
				const int gx10 = -3 * upper_edge[0] - upper_edge[1] + upper_edge[2] + 3 * upper_edge[3];
				const int gy10 = -3 * left_edge[0] - left_edge[1] + left_edge[2] + 3 * left_edge[3];

				const int base = 5 * (sum_u + sum_l); // mean*40, anchored at edge centroid (.25,.25)

				for (uint32_t y = 0; y < 4; y++)
				{
					for (uint32_t x = 0; x < 4; x++)
					{
						const int num = base + gx10 * (4 * (int)x - 1) + gy10 * (4 * (int)y - 1);

						// round-half-up = floor((num + 20) / 40); numerator can be negative
						// (negative slopes), and C++ '/' truncates toward zero, so force floor.
						const int t = num + 20;
						const int pred_unclamped = (t >= 0) ? (t / 40) : -((-t + 39) / 40);

						weight_preds[index_from_xy(x, y)] = basisu::clamp<int>(pred_unclamped, 0, 64);
					}
				}
			}
			else if (cand_index == cCandDDL)
			{
				// Diagonal-down-left (H.264 4x4 intra mode 3 analog): propagate the
				// extended top row (upper block's bottom edge + upper-RIGHT block's
				// bottom edge) down-left at 45 degrees, with 1-2-1 smoothing along the
				// diagonal. Captures 45-degree edges/stripes entering from the top-right
				// quadrant -- a direction nothing else in the bank can represent.
				// pCand_log_blk is pUp_log_blk; requires pRight_diag_log_blk.
				int T[8];

				for (uint32_t x = 0; x < 4; x++)
				{
					const uint32_t w = index_from_xy(x, 3);

					T[x] = fetch_w(pUp_log_blk, p, w);

					T[4 + x] = fetch_w(pRight_diag_log_blk, p, w);
				}

				for (uint32_t y = 0; y < 4; y++)
				{
					for (uint32_t x = 0; x < 4; x++)
					{
						const uint32_t d = x + y; // 0..6
						int pred;

						if (d == 6)
							pred = (T[6] + 3 * T[7] + 2) >> 2;
						else
							pred = (T[d] + 2 * T[d + 1] + T[d + 2] + 2) >> 2;

						weight_preds[index_from_xy(x, y)] = pred; // smoothed avg of [0,64] values: in range
					}
				}
			}
			else if (cand_index == cCandDDR)
			{
				// Diagonal-down-right (H.264 4x4 intra mode 4 analog): propagate at 45
				// degrees from the top-left, sourcing the left column, the corner, and
				// the top row, 1-2-1 smoothed. Captures 45-degree structure entering
				// from the top-left quadrant.
				// pCand_log_blk is pLeft_log_blk; requires pUp_log_blk and pLeft_diag_log_blk.
				// A[0..8]: A[0..3] = left column bottom-to-top, A[4] = corner, A[5..8] = top row.
				int A[9];

				for (uint32_t y = 0; y < 4; y++)
					A[3 - y] = orig_weight_preds[index_from_xy(3, y)]; // left block's right edge, reversed

				{
					const uint32_t cw = index_from_xy(3, 3);
					A[4] = fetch_w(pLeft_diag_log_blk, p, cw);
				}

				for (uint32_t x = 0; x < 4; x++)
				{
					const uint32_t w = index_from_xy(x, 3);
					A[5 + x] = fetch_w(pUp_log_blk, p, w);
				}

				for (uint32_t y = 0; y < 4; y++)
				{
					for (uint32_t x = 0; x < 4; x++)
					{
						const int d = 4 + (int)x - (int)y; // 1..7; texels on diagonal k share A-index k
						const int pred = (A[d - 1] + 2 * A[d] + A[d + 1] + 2) >> 2;

						weight_preds[index_from_xy(x, y)] = pred;
					}
				}
			}

			pWeight_predictions = weight_preds;
		}

		if ((amp_code) && (pWeight_predictions))
		{
			// Amplitude code: generalization of the old inversion flag.
			// All transforms are about the prediction's own mean (per
			// plane), so they negate/scale the ACs while leaving the DC
			// for the DC coefficient -- the old 64-w flip also
			// complemented the DC, forcing a DC correction symbol
			// whenever the content mean wasn't complementary.
			int sum = 0;
			for (uint32_t i = 0; i < 16; i++)
				sum += pWeight_predictions[i];
			const int mean = (sum + 8) >> 4;

			for (uint32_t i = 0; i < 16; i++)
			{
				const int w = pWeight_predictions[i];
				int v;

				if (amp_code == 1)
				{
					// flip about mean (s = -1): pure AC negation
					v = basisu::clamp<int>(2 * mean - w, 0, 64);
					//v = 64 - w;
				}
				else if (amp_code == 2)
				{
					// half contrast (s = +1/2): mean + (w - mean)/2, half-up
					v = (w + mean + 1) >> 1; // closed in [0,64], no clamp needed
				}
				else // amp_code == 3
				{
					// half contrast of the flip (s = -1/2): compose 1 then 2
					const int f = basisu::clamp<int>(2 * mean - w, 0, 64);
					v = (f + mean + 1) >> 1;
				}

				pWeight_predictions[i] = v;
			}
		}

		if (!pWeight_predictions)
			return false;

		memcpy(pOut_preds, pWeight_predictions, 16 * sizeof(int));
		return true;
	}

	static inline int unpack_coeff_b(uint32_t v)
	{
		BASIST_ASSERT(v <= 255);
		return (int)v;
	}

	// LSB-first bit reader matching basisu::bitwise_coder's packing exactly
	// (first bit written lands in bit 0 of byte 0; values may cross byte
	// boundaries). Total: reads past the end return false.
	struct lsb_bit_reader
	{
		const uint8_t* m_p = nullptr;
		uint64_t m_total_bits = 0;
		uint64_t m_bit_ofs = 0;

		void init(const uint8_t* p, size_t size_bytes) { m_p = p; m_total_bits = (uint64_t)size_bytes * 8; m_bit_ofs = 0; }

		// seek to a bit range [start_bit, end_bit) within the blob -- used for
		// per-stripe decoding (the stripe's bits occupy exactly this range)
		void init_range(const uint8_t* p, uint64_t start_bit, uint64_t end_bit) { m_p = p; m_bit_ofs = start_bit; m_total_bits = end_bit; }

		bool get_bits(uint32_t n, uint32_t& v)
		{
			BASIST_ASSERT(n <= 32);
			v = 0;
			if (n > (m_total_bits - m_bit_ofs))
				return false;
			if (!n)
				return true;

			const uint64_t byte_idx = m_bit_ofs >> 3;
			const uint32_t bit_idx = (uint32_t)(m_bit_ofs & 7);
			const uint32_t num_bytes = (bit_idx + n + 7) >> 3; // 1..5

			uint64_t bits = 0;
			for (uint32_t i = 0; i < num_bytes; i++)
				bits |= ((uint64_t)m_p[byte_idx + i]) << (i * 8);

			v = (uint32_t)((bits >> bit_idx) & ((1ull << n) - 1ull));
			m_bit_ofs += n;
			return true;
		}

		// at most 7 zero pad bits may remain
		bool is_fully_consumed() const { return (m_total_bits - m_bit_ofs) < 8; }
	};

	// forward byte cursor over one blob; total
	struct byte_cursor
	{
		const uint8_t* m_p = nullptr;
		uint32_t m_size = 0, m_ofs = 0;

		void init(const blob_stream_reader& rdr, uint32_t id) { m_p = rdr.get_ptr(id); m_size = rdr.get_size(id); m_ofs = 0; }
		// seek to a byte range [start, end) within the blob -- per-stripe decode
		void init_range(const blob_stream_reader& rdr, uint32_t id, uint32_t start, uint32_t end) { m_p = rdr.get_ptr(id); m_ofs = start; m_size = end; }
		bool get(uint8_t& b) { if (m_ofs >= m_size) return false; b = m_p[m_ofs++]; return true; }
		bool is_fully_consumed() const { return m_ofs == m_size; }
	};

	// pass 1 of init_internal(): walk + validate the directory, total the arena size (also used by peek_num_stripes())
	bool blob_stream_reader::parse_directory(const uint8_t* pBytes, size_t data_size, uint64_t max_total_uncomp, dir_entry* entries, uint32_t& num_blobs, uint64_t& total_arena)
	{
		clear();
		num_blobs = 0;
		total_arena = 0;

		if ((!pBytes) || (data_size < 3)) // magic + count + magic minimum
			return false;

		uint64_t ofs = 0;
		if (pBytes[ofs++] != BLOB_STREAM_MAGIC_BEGIN)
			return false;
		num_blobs = pBytes[ofs++];

		for (uint32_t i = 0; i < num_blobs; i++)
		{
			if (ofs >= data_size)
				return false;

			dir_entry& e = entries[i];
			const uint8_t id_flag = pBytes[ofs++];
			e.id = id_flag & 0x7Fu;
			const bool compressed = (id_flag & 0x80u) != 0;

			if (!read_varint(pBytes, data_size, ofs, e.uncomp_size))
				return false;
			e.stored_size = 0;
			if (compressed)
			{
				if (!read_varint(pBytes, data_size, ofs, e.stored_size))
					return false;
				if (!e.stored_size)
					return false;
			}
			e.data_ofs = ofs;

			if (!e.uncomp_size)
				return false; // empty blobs are never stored

			if (m_sizes[e.id] || m_ptrs[e.id])
				return false; // duplicate id

			const uint64_t stored_bytes = e.stored_size ? e.stored_size : e.uncomp_size;
			if ((ofs + stored_bytes) > data_size)
				return false;
			ofs += stored_bytes;

			if (e.stored_size)
			{
				if (e.stored_size >= e.uncomp_size)
					return false; // compressed must be strictly smaller (writer guarantees it)
				total_arena += e.uncomp_size;
				if (total_arena > max_total_uncomp)
					return false;
			}

			// mark id as seen (real ptr/size set in pass 2)
			m_sizes[e.id] = e.uncomp_size;
			m_ptrs[e.id] = pBytes; // placeholder, nonzero for dup detection
		}

		// end marker must be the exact final byte: rejects truncation,
		// trailing garbage, and directory/data length disagreements
		if ((ofs != (data_size - 1)) || (pBytes[ofs] != BLOB_STREAM_MAGIC_END))
			return false;

		return true;
	}

	// The Zstd phase of blob_stream_reader::init_internal() (pass 2), the same way as XUASTC LDR's (astc_ldr_t::xuastc_ldr_open_side_sections()):
	// everything its tasks and the calling thread read or write. It lives on init_internal()'s stack, so it outlives the wait. Each Zstd blob (directory
	// entry i) is decompressed by exactly one task or by the calling thread, the only writer of its own arena range m_pDst[i] and of m_ok[i]; the shared
	// failure flag is the only state with more than one writer.
	struct blob_zstd_phase_context
	{
		// Set (release) when a blob fails to decompress; the blobs not started yet are then skipped (the level fails anyway). Read (acquire) after the wait.
		std::atomic<bool> m_any_failed;

		const uint8_t* m_pBytes;                         // the blob container: entry i's Zstd frame is m_pBytes[data_ofs, data_ofs + stored_size)
		const blob_stream_reader::dir_entry* m_pEntries; // pass 1's directory
		uint8_t* m_pDst[255];                            // entry i's arena range (uncomp_size bytes), set for the Zstd entries only

		uint32_t m_num_big;                              // tasks 0 .. m_num_big - 1: big entry m_big[task_index] each
		uint32_t m_num_small;                            // the small entries m_small[]: task m_num_big if m_small_batch_queued, else the calling thread
		bool m_small_batch_queued;
		uint8_t m_big[255], m_small[255];

		bool m_ok[255];                                  // Zstd entry i was decompressed
	};

	// Decompresses Zstd entry i (one of the phase's tasks, or the calling thread). Never throws; a failure is recorded, never returned.
	static void blob_zstd_phase_decompress(blob_zstd_phase_context& ctx, uint32_t i, zstd_dctx_guard* pDCtx_guard = nullptr)
	{
		// Another blob already failed: the level fails anyway, so skip the work (m_ok[i] stays false)
		if (ctx.m_any_failed.load(std::memory_order_relaxed))
			return;

		const blob_stream_reader::dir_entry& e = ctx.m_pEntries[i];

#if BASISD_SUPPORT_KTX2_ZSTD
		size_t res;
		if (pDCtx_guard)
		{
			ZSTD_DCtx* const pDCtx = pDCtx_guard->get();
			if (!pDCtx)
			{
				BASISU_DEVEL_ERROR("xbc7::blob_zstd_phase_decompress: blob %u: Out of memory (ZSTD_createDCtx failed)\n", e.id);
				ctx.m_any_failed.store(true, std::memory_order_release);
				return;
			}
			res = ZSTD_decompressDCtx(pDCtx, ctx.m_pDst[i], e.uncomp_size, ctx.m_pBytes + e.data_ofs, e.stored_size);
		}
		else
		{
			res = ZSTD_decompress(ctx.m_pDst[i], e.uncomp_size, ctx.m_pBytes + e.data_ofs, e.stored_size);
		}
		if ((!ZSTD_isError(res)) && (res == e.uncomp_size))
		{
			ctx.m_ok[i] = true;
			return;
		}

		if (ZSTD_isError(res))
		{
			BASISU_DEVEL_ERROR("xbc7::blob_zstd_phase_decompress: blob %u: Zstd decompression failed, file is invalid or corrupted\n", e.id);
		}
		else
		{
			BASISU_DEVEL_ERROR("xbc7::blob_zstd_phase_decompress: blob %u: decompressed size %llu != declared size %u\n", e.id, (unsigned long long)res, e.uncomp_size);
		}
#else
		BASISU_NOTE_UNUSED(e); // zstd disabled at compile time: fails
		BASISU_NOTE_UNUSED(pDCtx_guard);
#endif

		ctx.m_any_failed.store(true, std::memory_order_release); // pairs with the acquire load after the wait (wait_group() already orders it)
	}

	// The small entries, in order: the calling thread's inline work between queueing and the wait, or the second task (see init_internal()).
	static void blob_zstd_phase_small_blobs(blob_zstd_phase_context& ctx)
	{
		zstd_dctx_guard dctx;
		for (uint32_t i = 0; i < ctx.m_num_small; i++)
			blob_zstd_phase_decompress(ctx, ctx.m_small[i], &dctx);
	}

	static void blob_zstd_phase_task(void* pData, uint32_t task_index)
	{
		blob_zstd_phase_context& ctx = *(blob_zstd_phase_context*)pData;

		if (task_index < ctx.m_num_big)
			blob_zstd_phase_decompress(ctx, ctx.m_big[task_index]);
		else if ((task_index == ctx.m_num_big) && (ctx.m_small_batch_queued))
			blob_zstd_phase_small_blobs(ctx);
		else
		{
			BASIST_ASSERT(0);
			BASISU_DEVEL_ERROR("xbc7::blob_zstd_phase_task: invalid task index %u\n", task_index);
			ctx.m_any_failed.store(true, std::memory_order_release);
		}
	}

	// The calling thread's inline work: the small entries, unless they were queued as a task.
	static void blob_zstd_phase_inline(void* pData)
	{
		blob_zstd_phase_context& ctx = *(blob_zstd_phase_context*)pData;

		if (!ctx.m_small_batch_queued)
			blob_zstd_phase_small_blobs(ctx);
	}

	// The Zstd phase's task size minimum (see basisu_transcoder.h) must be non-negative and fit in 32 bits.
	static_assert(((BASISU_XUBC7_MIN_PARALLEL_ZSTD_BLOB_BYTES) >= 0) && ((uint64_t)(BASISU_XUBC7_MIN_PARALLEL_ZSTD_BLOB_BYTES) <= 0xFFFFFFFFULL),
		"BASISU_XUBC7_MIN_PARALLEL_ZSTD_BLOB_BYTES must be in [0, 0xFFFFFFFF]");

	// pJob_pool (optional): with a pool of > 1 thread, every Zstd blob of >= BASISU_XUBC7_MIN_PARALLEL_ZSTD_BLOB_BYTES (basisu_transcoder.h, default 32768)
	// decompressed bytes is a job pool task (if at least two are: with exactly one, the batch of all the small ones becomes the second task,
	// and with no small one the big one stays inline: a single task gains nothing), and the calling thread decompresses the small ones between queueing and
	// the wait (astc_ldr_t::run_tasks_with_inline_work(), XUASTC LDR's Zstd phase machinery). Otherwise every blob is decompressed on the calling thread, in
	// order: the same code path. Either way each blob goes to the same arena range, so the results are identical.
	bool blob_stream_reader::init_internal(const void* pData, size_t data_size, uint64_t max_total_uncomp, transcoder_job_pool* pJob_pool)
	{
		clear();

		const uint8_t* pBytes = static_cast<const uint8_t*>(pData);

		// pass 1: walk + validate the directory, total the arena size
		dir_entry entries[255];
		uint32_t num_blobs = 0;
		uint64_t total_arena = 0;
		if (!parse_directory(pBytes, data_size, max_total_uncomp, entries, num_blobs, total_arena))
			return false;

		// pass 2: single arena allocation, wire up pointers, then decompress (the Zstd phase)
		if (!m_arena.try_resize((size_t)total_arena))
			return false;

		blob_zstd_phase_context ctx;
		ctx.m_any_failed.store(false, std::memory_order_relaxed); // before any task exists
		ctx.m_pBytes = pBytes;
		ctx.m_pEntries = entries;
		ctx.m_num_big = 0;
		ctx.m_num_small = 0;
		ctx.m_small_batch_queued = false;
		memset(ctx.m_ok, 0, sizeof(ctx.m_ok));

		const bool use_pool = (pJob_pool) && (pJob_pool->get_total_threads() > 1);

		// Big (a task each) or small (inline), both in directory order (the queue order is only a hint to the pool)
		uint64_t arena_ofs = 0;
		for (uint32_t i = 0; i < num_blobs; i++)
		{
			const dir_entry& e = entries[i];

			if (!e.stored_size)
			{
				m_ptrs[e.id] = pBytes + e.data_ofs; // raw: zero copy into input
			}
			else
			{
				uint8_t* pDst = m_arena.data() + arena_ofs;

				ctx.m_pDst[i] = pDst;
				if ((use_pool) && (astc_ldr_t::xuastc_ldr_zstd_phase_is_big(e.uncomp_size, (uint32_t)(BASISU_XUBC7_MIN_PARALLEL_ZSTD_BLOB_BYTES))))
					ctx.m_big[ctx.m_num_big++] = (uint8_t)i;
				else
					ctx.m_small[ctx.m_num_small++] = (uint8_t)i;

				m_ptrs[e.id] = pDst;
				arena_ofs += e.uncomp_size;
			}
		}

		// At least two tasks or none (the bundled job_pool wouldn't wake a worker for a single queued task, see run_tasks_with_inline_work())
		// Every Zstd blob is non-empty (parse_directory() rejects empty blobs), so m_num_small != 0 means real work to overlap with (same as XUASTC LDR's
		// Zstd phase, which also skips empty sections).
		if (ctx.m_num_big == 1)
		{
			if (ctx.m_num_small)
				ctx.m_small_batch_queued = true; // task 1: the small blobs, so the big one and the small ones run concurrently
			else
			{
				ctx.m_small[ctx.m_num_small++] = ctx.m_big[0]; // nothing to overlap it with: inline
				ctx.m_num_big = 0;
			}
		}

		const uint32_t num_tasks = ctx.m_num_big + (ctx.m_small_batch_queued ? 1 : 0);

		// Every path reaches the wait (inside run_tasks_with_inline_work()); the results are only checked after it.
		astc_ldr_t::run_tasks_with_inline_work(use_pool ? pJob_pool : nullptr, num_tasks, blob_zstd_phase_task, blob_zstd_phase_inline, &ctx);

		if (ctx.m_any_failed.load(std::memory_order_acquire))
			return false;

		for (uint32_t i = 0; i < num_blobs; i++)
		{
			if ((entries[i].stored_size) && (!ctx.m_ok[i]))
			{
				BASISU_DEVEL_ERROR("xbc7::blob_stream_reader::init_internal: blob %u was not decompressed\n", entries[i].id);
				return false;
			}
		}

		return true;
	}

	// ---- level validation shared by image_unpacker::init() and peek_num_stripes() ----
	// One set of checks (like XUASTC LDR's xuastc_ldr_validate_striped_container()), so the stripe count query accepts exactly what init() accepts
	// up to the blob contents. Each returns false on any invalid field (total over hostile input, never asserts).

	// Tiny-mip level: [marker 0xB8/0xB9][num_blocks_x:u8][num_blocks_y:u8] then exactly 16 bytes per packed BC7 block (the caller checked the marker).
	static bool parse_tiny_mip_header(const byte_span& comp, uint32_t& num_blocks_x, uint32_t& num_blocks_y)
	{
		if (comp.size() < 3)
			return false;

		const uint32_t nbx = comp[1];
		const uint32_t nby = comp[2];
		if ((!nbx) || (!nby))
			return false;

		// exact-size tripwire: the 3-byte header plus exactly the BC7 blocks
		const uint64_t expected = 3ull + (uint64_t)nbx * (uint64_t)nby * 16ull;
		if ((uint64_t)comp.size() != expected)
			return false;

		num_blocks_x = nbx;
		num_blocks_y = nby;
		return true;
	}

	// The header blob's fields: dims (1..16384 texels), DCT Q (1..100), flags (XBC7_FLAG_HAS_ALPHA only), stripe count (1..min(num_blocks_y,
	// XBC7_MAX_ENCODER_STRIPES)). num_blocks_x/y are written once the dims, Q and flags pass; num_stripes (the header's count) before it's checked.
	static bool validate_level_header(const xbc7_header& hdr, uint32_t& num_blocks_x, uint32_t& num_blocks_y, uint32_t& num_stripes)
	{
		const uint32_t width = hdr.m_width_in_texels;
		const uint32_t height = hdr.m_height_in_texels;
		const uint32_t dct_q = hdr.m_dct_q;

		if ((!width) || (!height))
			return false;
		const uint32_t XBC7_MAX_SUPPORTED_DIM = 16384;
		static_assert(XBC7_MAX_SUPPORTED_DIM == BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION, "XBC7_MAX_SUPPORTED_DIM must equal basist::BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION");
		if ((width > XBC7_MAX_SUPPORTED_DIM) || (height > XBC7_MAX_SUPPORTED_DIM))
			return false;
		if ((dct_q < 1) || (dct_q > 100))
			return false;
		if (hdr.m_flags & ~XBC7_FLAG_HAS_ALPHA)
			return false; // unknown flags

		num_blocks_x = (width + 3) / 4;
		num_blocks_y = (height + 3) / 4;

		num_stripes = hdr.m_num_stripes;
		if ((!num_stripes) || (num_stripes > num_blocks_y))
			return false;
		if (num_stripes > XBC7_MAX_ENCODER_STRIPES)
			return false;

		return true;
	}

	// Upper bound on the bytes per block of the blobs decode_stripe() reads (ids 1..6 and 8..25; validate_blob_sizes() rejects the blobs it
	// never reads: blob 7, ids 27..127, and a seek table in a single-stripe level). A blob decode_stripe() reads must be consumed EXACTLY by
	// its stripes (byte blobs), or to within 7 bits per stripe (the 3 bit blobs), or decoding fails, so a level whose read blobs exceed what
	// total_blocks blocks can consume can never decode. Per block at most (decode_stripe(); <= 3 subsets, <= 4 channels, <= 2 planes):
	//   commands 1, config 1, partition 1, weight predictor 1, DC 2 (1 per plane), AC 60 (per plane at most 15 coefficients x (run + magnitude)
	//   bytes), raw/DPCM weights 16 (<= 8 per plane), EP block index 1, EP deltas 24 (3 subsets x 4 channels x 2), solid deltas 4,
	//   coeff signs 32 bits (1 DC + 15 AC per plane), p-bits 6 bits (2 per subset), raw endpoints 198 bits (3 x 4 x 2 x 8 + 6 p-bits)
	// = 111 bytes + 236 bits < 141 bytes, plus the bit blobs' end-of-stripe slack (3 blobs x 7 bits per stripe < 3 bytes per block, since
	// num_stripes <= num_blocks_y <= total_blocks) < 144 bytes per block. 256 leaves a wide margin, so it never rejects a decodable level.
	static const uint32_t XBC7_MAX_READ_BLOB_BYTES_PER_BLOCK = 256;

	// The seek table's entries per stripe: one per stream id 1..25 (every id below cBlobStripeSeekTable except the header's).
	static const uint32_t SEEK_NUM_STREAMS = (uint32_t)cBlobStripeSeekTable - 1;

	// The structural size checks (sizes only, contents aren't read): the commands blob holds one byte per block (total_blocks <= 4096^2: no
	// overflow), which transitively bounds every allocation (kills the huge-dims DoS); striped levels carry a seek table of num_stripes x 25
	// u32 entries (ids 1..25), single-stripe levels none (rejected if present); the blobs the decoder never reads, which the encoder never
	// writes, are rejected (blob 7 = cBlobDCCoeffsLarge, since all DC coefficients are in cBlobDCCoeffsSmall, and the ids
	// cBlobFirstUnused..127, which the frozen format doesn't define); ids 1..25 total at most XBC7_MAX_READ_BLOB_BYTES_PER_BLOCK bytes per block. So every blob a level can carry is
	// bounded by its block count, and a small level can't make init() allocate and decompress up to the arena cap.
	static bool validate_blob_sizes(const blob_stream_reader& rdr, uint32_t total_blocks, uint32_t num_stripes)
	{
		if (rdr.get_size(cBlobCommands) != total_blocks)
			return false;

		if (num_stripes > 1)
		{
			if (rdr.get_size(cBlobStripeSeekTable) != num_stripes * SEEK_NUM_STREAMS * 4)
				return false;
		}
		else if (rdr.get_size(cBlobStripeSeekTable))
			return false; // never read in a single-stripe level

		if (rdr.get_size(cBlobDCCoeffsLarge))
			return false; // never read

		for (uint32_t id = (uint32_t)cBlobFirstUnused; id < BLOB_STREAM_MAX_IDS; id++)
		{
			if (rdr.get_size(id))
				return false; // not defined by the (frozen) format
		}

		uint64_t total_read_bytes = 0; // <= 25 x (2^32 - 1): no overflow
		for (uint32_t id = cBlobCommands; id < (uint32_t)cBlobStripeSeekTable; id++)
			total_read_bytes += rdr.get_size(id);
		if (total_read_bytes > (uint64_t)total_blocks * XBC7_MAX_READ_BLOB_BYTES_PER_BLOCK)
			return false;

		return true;
	}

	bool image_unpacker::init(
		const byte_span& comp,
		decode_init_callback_ptr pInit_callback, void* pInit_callback_data,
		decode_block_callback_ptr pBlock_callback, void* pBlock_callback_data,
		transcoder_job_pool* pJob_pool)
	{
		m_initialized = false; // set true ONLY on full success below; every failure path leaves it false
		m_tiny_mip = false;
		m_num_stripes = 0; // get_num_stripes() is 0 after any failed init(), never a stale or invalid header value
		m_block_cb = pBlock_callback;
		m_block_data = pBlock_callback_data;

#if !BASISD_SUPPORT_KTX2_ZSTD
		BASIST_ASSERT_CALLER_ERROR(); // XUBC7 always needs Zstd, so it's effectively compiled out: a caller error (basis_is_format_supported() returns false)
		BASISU_DEVEL_ERROR("xbc7::image_unpacker::init: XBC7 decoding requires zstd (BASISD_SUPPORT_KTX2_ZSTD is 0)\n");
		return false;
#endif

		// ---- format dispatch on the leading byte ----
		// 0xB7 = blob container (blob_stream_reader validates this marker itself).
		// 0xB8/0xB9 = tiny-mip ([marker][num_blocks_x:u8][num_blocks_y:u8] then 16
		//        bytes per packed BC7 block); 0xB8 = no alpha, 0xB9 = has alpha
		//        (the has_alpha bit rides in the marker). Anything else: not XBC7.
		if (comp.size() < 1)
			return false;

#if BASISU_DEBUG_CHECKS
		// Debug builds: report the input buffer size and the stream type.
		{
			const char* pType = "regular (blob)";
			if (comp[0] == XBC7_TINY_MIP_MARKER_NO_ALPHA)
				pType = "tiny-mip (no alpha)";
			else if (comp[0] == XBC7_TINY_MIP_MARKER_ALPHA)
				pType = "tiny-mip (alpha)";
			else if (comp[0] != BLOB_STREAM_MAGIC_BEGIN)
				pType = "unknown / invalid marker";
			fmt_debug_printf("XBC7 decode: input {} bytes, type: {}\n", (uint64_t)comp.size(), pType);
		}
#endif

		if ((comp[0] == XBC7_TINY_MIP_MARKER_NO_ALPHA) || (comp[0] == XBC7_TINY_MIP_MARKER_ALPHA))
			return init_tiny_mip(comp, comp[0] == XBC7_TINY_MIP_MARKER_ALPHA, pInit_callback, pInit_callback_data);
		if (comp[0] != BLOB_STREAM_MAGIC_BEGIN)
			return false; // unknown format marker

		// ---- the cheap checks first: peek_num_stripes() validates the directory (pass 1 of the blob reader's init(), same arena cap), the raw
		// header blob, the header fields and stripe count, and the blob sizes (validate_level_header(), validate_blob_sizes()) without allocating
		// or decompressing anything but the header. A level they reject never commits the arena or runs the Zstd phase below; since they reject
		// any blob the decoder never reads and bound the rest by the block count, the arena they admit is bounded by the level's block count.
		// The same checks run again below on the same header bytes (now via the reader), so a level rejected here would have been rejected there. ----
		uint32_t peeked_num_stripes = 0;
		if (!peek_num_stripes(comp, peeked_num_stripes))
			return false;

		if (!m_rdr.init(comp.data(), comp.size(), XBC7_MAX_TOTAL_UNCOMP_BYTES, pJob_pool)) // the default arena cap; the Zstd phase uses pJob_pool if given
			return false;

		// ---- header ----
		if (m_rdr.get_size(cBlobHeader) != sizeof(xbc7_header))
			return false;

		xbc7_header hdr;
		memcpy((void *)&hdr, m_rdr.get_ptr(cBlobHeader), sizeof(hdr));

		m_global_q = hdr.m_dct_q;

		// ---- header fields + stripe count (shared with peek_num_stripes()) ----
		if (!validate_level_header(hdr, m_num_blocks_x, m_num_blocks_y, m_num_stripes))
			return false;

		m_width = hdr.m_width_in_texels;
		m_height = hdr.m_height_in_texels;
		m_has_alpha = (hdr.m_flags & XBC7_FLAG_HAS_ALPHA) != 0;
		const uint32_t total_blocks = m_num_blocks_x * m_num_blocks_y; // <= 4096^2, no overflow

		// ---- stripe geometry (also governs the implicit solid-block clamp) ----
		compute_stripe_ranges(m_num_blocks_y, m_num_stripes, m_stripes);

		// ---- paranoia gate: structural size checks BEFORE the block allocations ----
		// One command byte per block makes this a necessary condition and
		// transitively bounds every allocation, killing the huge-dims DoS.
		// Striped levels: the seek table's size too; no blobs the decoder never
		// reads; and the read blobs' total size (shared with peek_num_stripes(),
		// which ran them before the arena).
		if (!validate_blob_sizes(m_rdr, total_blocks, m_num_stripes))
			return false;

		// ---- per-stripe seek table ----
		// m_seek(id, s) = start offset of stripe s in blob id (a BYTE offset,
		// or a BIT offset for the three bit blobs); row m_num_stripes holds the
		// end sentinel (blob byte size, or total bits). Stripe 0 starts at 0.
		// Single-stripe files carry no table -- the whole blob is stripe 0.
		m_seek.resize((uint32_t)cBlobStripeSeekTable, m_num_stripes + 1); // (id) x (stripe)
		m_seek.set_all(0);
		for (uint32_t id = 1; id < (uint32_t)cBlobStripeSeekTable; id++)
		{
			const bool bit_blob = (id == cBlobCoeffSigns) || (id == cBlobPBits) || (id == cBlobEPRaw);
			m_seek(id, m_num_stripes) = bit_blob ? ((uint64_t)m_rdr.get_size(id) * 8) : (uint64_t)m_rdr.get_size(id);
		}

		if (m_num_stripes > 1)
		{
			// (its size, m_num_stripes * SEEK_NUM_STREAMS * 4 bytes, was checked by validate_blob_sizes() above)
			// Entries are DELTAS from the previous stripe's start, stripe-major,
			// stored byte-plane (SoA) transposed: byte b of entry e lives at
			// pT[b * num_entries + e] (the encoder's inverse of this layout).
			// Reconstruct absolute offsets with a running prefix sum, validating
			// as we go (all BEFORE any block decode): stripe 0's delta must be 0,
			// and each running offset must stay within [0, blob_end] (blob_end =
			// byte size, or total bits for the three bit blobs). Monotonicity is
			// automatic -- deltas are unsigned, so the running sum never
			// decreases. The range test rejects a corrupted table immediately; a
			// wild byte/bit offset can never reach the cursor seek in decode_stripe.
			const uint8_t* pT = m_rdr.get_ptr(cBlobStripeSeekTable);
			const uint32_t num_entries = m_num_stripes * SEEK_NUM_STREAMS;
			for (uint32_t id = 1; id < (uint32_t)cBlobStripeSeekTable; id++)
			{
				const uint64_t blob_end = m_seek(id, m_num_stripes); // sentinel set above
				uint64_t running = 0;
				for (uint32_t st = 0; st < m_num_stripes; st++)
				{
					const uint32_t e = st * SEEK_NUM_STREAMS + (id - 1);
					const uint64_t delta = (uint64_t)pT[e] | ((uint64_t)pT[num_entries + e] << 8) |
						((uint64_t)pT[2u * num_entries + e] << 16) | ((uint64_t)pT[3u * num_entries + e] << 24);

					if ((st == 0) && (delta != 0))
						return false; // stripe 0 must start at offset 0

					running += delta; // unsigned add: offsets are monotonic by construction
					if (running > blob_end)
						return false; // offset past end of blob

					m_seek(id, st) = running;
				}
			}
		}

		// ---- callbacks + decode state ----
		// Hand the caller the header geometry/metadata exactly once, before any
		// block, so it can validate and allocate. A false return aborts. It runs
		// BEFORE the logical-block buffer below is allocated, so a header whose
		// block grid the caller rejects (e.g. it doesn't match the container's
		// level) never sizes that buffer (up to 4096^2 blocks).
		if (pInit_callback)
		{
			if (!pInit_callback(m_num_blocks_x, m_num_blocks_y, m_width, m_height, m_global_q, m_has_alpha, pInit_callback_data))
				return false;
		}

		// The decoder always maintains its own full-image logical-block buffer:
		// causal prediction (endpoint DPCM / repeat / weight predictors) reads
		// already-decoded neighbors. Finished blocks are streamed to the caller
		// via the block callback; the caller owns any persistent storage/packing.
		// try_resize: an allocation failure returns false instead of aborting.
		if (!m_log_blks.try_resize(m_num_blocks_x, m_num_blocks_y))
			return false;

		m_initialized = true;
		return true;
	}

	bool image_unpacker::init_tiny_mip(
		const byte_span& comp, bool has_alpha,
		decode_init_callback_ptr pInit_callback, void* pInit_callback_data)
	{
		// header + exact size (shared with peek_num_stripes())
		uint32_t nbx = 0, nby = 0;
		if (!parse_tiny_mip_header(comp, nbx, nby))
			return false;

		m_tiny_mip = true;
		// checked region pointer to all the BC7 blocks (validated once); aliases
		// the span's underlying buffer, which must outlive the decoder
		m_tiny_blocks = comp.checked_ptr(3, (size_t)nbx * (size_t)nby * 16); // -> first block
		m_num_blocks_x = nbx;
		m_num_blocks_y = nby;
		m_num_stripes = 1;
		m_width = nbx * 4;   // block-aligned; tiny-mip stores no exact texel dims
		m_height = nby * 4;
		m_global_q = 0;      // no DCT in tiny-mip
		m_has_alpha = has_alpha; // from the stream marker (0xB8 = no alpha, 0xB9 = alpha)

		if (pInit_callback)
		{
			if (!pInit_callback(m_num_blocks_x, m_num_blocks_y, m_width, m_height, m_global_q, m_has_alpha, pInit_callback_data))
				return false;
		}

		m_initialized = true;
		return true;
	}

	bool image_unpacker::decode_stripe(uint32_t stripe_index)
	{
		// must follow a successful init() -- guard in ALL builds (assert traps
		// the bug in debug; the return false keeps release total)
		if (!m_initialized)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("xbc7::image_unpacker::decode_stripe: called without a successful init()\n");
			return false;
		}

		if (stripe_index >= m_num_stripes)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("xbc7::image_unpacker::decode_stripe: stripe_index >= get_num_stripes()\n");
			return false;
		}

		// tiny-mip is a single conceptual stripe (m_num_stripes == 1): decode all
		// its blocks straight from the raw BC7 data, no prediction/blobs involved.
		if (m_tiny_mip)
			return decode_tiny_mip();

		const uint32_t first_row = m_stripes[stripe_index].m_first_block_row;
		const uint32_t end_row = first_row + m_stripes[stripe_index].m_num_block_rows;

		// every reference is clamped to this stripe AABB (mirrors the encoder)
		const tile_bounds stripe_tile = { 0, (int)first_row, (int)m_num_blocks_x - 1, (int)end_row - 1 };

		// aliases so the per-block body below resolves to member state
		blob_stream_reader& rdr = m_rdr;
		const uint32_t num_blocks_x = m_num_blocks_x;
		const uint32_t global_q = m_global_q;
		const bool has_alpha = m_has_alpha;
		vector2D<basist::bc7u::log_bc7_block>& log_blks = m_log_blks;

		// cursors seeked to this stripe's range [seek(id,s), seek(id,s+1))
		const uint32_t s = stripe_index;
		byte_cursor commands;		commands.init_range(rdr, cBlobCommands, (uint32_t)m_seek(cBlobCommands, s), (uint32_t)m_seek(cBlobCommands, s + 1));
		byte_cursor configs;		configs.init_range(rdr, cBlobBC7BlockConfig, (uint32_t)m_seek(cBlobBC7BlockConfig, s), (uint32_t)m_seek(cBlobBC7BlockConfig, s + 1));
		byte_cursor partitions2;	partitions2.init_range(rdr, cBlobPartition2, (uint32_t)m_seek(cBlobPartition2, s), (uint32_t)m_seek(cBlobPartition2, s + 1));
		byte_cursor partitions3;	partitions3.init_range(rdr, cBlobPartition3, (uint32_t)m_seek(cBlobPartition3, s), (uint32_t)m_seek(cBlobPartition3, s + 1));
		byte_cursor predictors;		predictors.init_range(rdr, cBlobWeightPredictors, (uint32_t)m_seek(cBlobWeightPredictors, s), (uint32_t)m_seek(cBlobWeightPredictors, s + 1));
		byte_cursor dc_coeffs;		dc_coeffs.init_range(rdr, cBlobDCCoeffsSmall, (uint32_t)m_seek(cBlobDCCoeffsSmall, s), (uint32_t)m_seek(cBlobDCCoeffsSmall, s + 1)); // encoder writes ALL DC here
		byte_cursor ac_coeffs;		ac_coeffs.init_range(rdr, cBlobACCoeffs, (uint32_t)m_seek(cBlobACCoeffs, s), (uint32_t)m_seek(cBlobACCoeffs, s + 1));
		byte_cursor solid_deltas;	solid_deltas.init_range(rdr, cBlobSolidRGBADeltas, (uint32_t)m_seek(cBlobSolidRGBADeltas, s), (uint32_t)m_seek(cBlobSolidRGBADeltas, s + 1));
		byte_cursor ep_block_index;	ep_block_index.init_range(rdr, cBlobEPBlockIndex, (uint32_t)m_seek(cBlobEPBlockIndex, s), (uint32_t)m_seek(cBlobEPBlockIndex, s + 1));
		byte_cursor raw_weights;	raw_weights.init_range(rdr, cBlobRawWeightBits, (uint32_t)m_seek(cBlobRawWeightBits, s), (uint32_t)m_seek(cBlobRawWeightBits, s + 1));

		byte_cursor wt_resid[3];	// DPCM weight residuals by bit width: [0]=2, [1]=3, [2]=4
		wt_resid[0].init_range(rdr, cBlobDPCMWeightResid2, (uint32_t)m_seek(cBlobDPCMWeightResid2, s), (uint32_t)m_seek(cBlobDPCMWeightResid2, s + 1));
		wt_resid[1].init_range(rdr, cBlobDPCMWeightResid3, (uint32_t)m_seek(cBlobDPCMWeightResid3, s), (uint32_t)m_seek(cBlobDPCMWeightResid3, s + 1));
		wt_resid[2].init_range(rdr, cBlobDPCMWeightResid4, (uint32_t)m_seek(cBlobDPCMWeightResid4, s), (uint32_t)m_seek(cBlobDPCMWeightResid4, s + 1));

		byte_cursor ep_deltas[8]; // [0..3] = Fine R,G,B,A; [4..7] = Coarse R,G,B,A
		for (uint32_t i = 0; i < 4; i++)
		{
			ep_deltas[i].init_range(rdr, cBlobEPDeltaFineR + i, (uint32_t)m_seek(cBlobEPDeltaFineR + i, s), (uint32_t)m_seek(cBlobEPDeltaFineR + i, s + 1));
			ep_deltas[4 + i].init_range(rdr, cBlobEPDeltaCoarseR + i, (uint32_t)m_seek(cBlobEPDeltaCoarseR + i, s), (uint32_t)m_seek(cBlobEPDeltaCoarseR + i, s + 1));
		}

		lsb_bit_reader coeff_signs;	coeff_signs.init_range(rdr.get_ptr(cBlobCoeffSigns), m_seek(cBlobCoeffSigns, s), m_seek(cBlobCoeffSigns, s + 1));
		lsb_bit_reader pbits;		pbits.init_range(rdr.get_ptr(cBlobPBits), m_seek(cBlobPBits, s), m_seek(cBlobPBits, s + 1));
		lsb_bit_reader ep_raw;		ep_raw.init_range(rdr.get_ptr(cBlobEPRaw), m_seek(cBlobEPRaw, s), m_seek(cBlobEPRaw, s + 1));

		xbc7::xbc7_weight_grid_dct_fixed weight_grid_dct_fixed;
		weight_grid_dct_fixed.init();
		xbc7::fxvec dct_work_fixed;
		xbc7::dct_syms dct_syms_work; // reused by every DCT block: clear() keeps the capacity, so no per-block heap allocation

		for (uint32_t by = first_row; by < end_row; by++)
		{
			for (uint32_t bx = 0; bx < num_blocks_x; bx++)
			{
				const basist::bc7u::log_bc7_block* pLeft_log_blk = stripe_tile.contains((int)bx - 1, (int)by) ? &log_blks(bx - 1, by) : nullptr;
				const basist::bc7u::log_bc7_block* pUp_log_blk = stripe_tile.contains((int)bx, (int)by - 1) ? &log_blks(bx, by - 1) : nullptr;
				const basist::bc7u::log_bc7_block* pLeft_diag_log_blk = stripe_tile.contains((int)bx - 1, (int)by - 1) ? &log_blks(bx - 1, by - 1) : nullptr;
				const basist::bc7u::log_bc7_block* pRight_diag_log_blk = stripe_tile.contains((int)bx + 1, (int)by - 1) ? &log_blks(bx + 1, by - 1) : nullptr;

				basist::bc7u::log_bc7_block& log_blk = log_blks(bx, by);

				uint8_t cmd_byte;
				if (!commands.get(cmd_byte))
					return false;

				const uint32_t cmd = cmd_byte & 7;
				const uint32_t ep_mode = (cmd_byte >> XBC7_COMMAND_ENDPOINT_MODE_SHIFT) & 7;
				const uint32_t wt_mode = (cmd_byte >> XBC7_COMMAND_WEIGHT_MODE_SHIFT) & 1;

				if (cmd_byte & 0x80)
					return false; // P-frame flag: reserved in v0

				// ---- simple commands: the whole byte is the command id ----
				if (cmd <= (uint32_t)xbc7_command_id::cCmdSolidDPCM)
				{
					if (cmd_byte != cmd)
						return false; // canonical: simple commands carry no EP/WT bits

					if (cmd == (uint32_t)xbc7_command_id::cCmdRepeatLast)
					{
						if (!pLeft_log_blk)
							return false;
						log_blk = *pLeft_log_blk;
					}
					else if (cmd == (uint32_t)xbc7_command_id::cCmdRepeatUpper)
					{
						if (!pUp_log_blk)
							return false;
						log_blk = *pUp_log_blk;
					}
					else // cCmdSolidDPCM
					{
						// neighbor edge-average prediction in decoded-pixel space;
						// mirrors the encoder exactly -- INCLUDING its stripe
						// seam clamp, since this prediction is implicit (the
						// encoder cannot read the stripe above, so neither may we)
						int preds[4] = { 0, 0, 0, 0 };
						int num_preds = 0;

						if (pLeft_log_blk)
						{
							for (uint32_t y = 0; y < 4; y++)
							{
								basist::color_rgba px;
								if (!basist::bc7u::unpack_bc7_texel(*pLeft_log_blk, px, 3, y))
									return false;
								preds[0] += px.r; preds[1] += px.g; preds[2] += px.b; preds[3] += px.a;
							}
							num_preds += 4;
						}

						if (pUp_log_blk) // pUp is already null above the stripe's first row
						{
							for (uint32_t x = 0; x < 4; x++)
							{
								basist::color_rgba px;
								if (!basist::bc7u::unpack_bc7_texel(*pUp_log_blk, px, x, 3))
									return false;
								preds[0] += px.r; preds[1] += px.g; preds[2] += px.b; preds[3] += px.a;
							}
							num_preds += 4;
						}

						if (num_preds)
						{
							for (uint32_t c = 0; c < 4; c++)
								preds[c] = (preds[c] + (num_preds / 2)) / num_preds;
						}

						basist::color_rgba solid_color;
						for (uint32_t c = 0; c < (has_alpha ? 4u : 3u); c++)
						{
							uint8_t delta;
							if (!solid_deltas.get(delta))
								return false;
							solid_color[c] = (uint8_t)(delta + preds[c]);
						}
						if (!has_alpha)
							solid_color.a = 255;

						basist::bc7u::create_solid_blk(log_blk, solid_color);
					}
				}
				else
				{
					// ---- config ----
					if (cmd == (uint32_t)xbc7_command_id::cCmdNewConfig)
					{
						uint8_t config_byte;
						if (!configs.get(config_byte))
							return false;
						if (config_byte & 0xC0)
							return false; // reserved bits

						const uint32_t mode = config_byte & 7;
						const uint32_t rot = (config_byte >> 3) & 3;
						const uint32_t sel = (config_byte >> 5) & 1;

						basist::bc7u::init_log_blk(log_blk, mode);

						if (log_blk.m_num_planes == 2)
							log_blk.m_dp_rotation_index = (uint8_t)rot;
						else if (rot)
							return false; // rotation on a non-dual-plane mode

						if (mode == 4)
							log_blk.m_mode4_index_selector = (uint8_t)sel;
						else if (sel)
							return false; // selector outside mode 4
					}
					else // reuse config from a neighbor
					{
						const basist::bc7u::log_bc7_block* pSrc = nullptr;

						if (cmd == (uint32_t)xbc7_command_id::cCmdReuseConfigLeft)
							pSrc = pLeft_log_blk;
						else if (cmd == (uint32_t)xbc7_command_id::cCmdReuseConfigUpper)
							pSrc = pUp_log_blk;
						else if (cmd == (uint32_t)xbc7_command_id::cCmdReuseConfigLeftDiagonal)
							pSrc = pLeft_diag_log_blk;
						else // cCmdReuseConfigRightDiagonal
							pSrc = pRight_diag_log_blk;

						if (!pSrc)
							return false;

						basist::bc7u::init_log_blk(log_blk, pSrc->m_mode);
						log_blk.m_dp_rotation_index = pSrc->m_dp_rotation_index;
						log_blk.m_mode4_index_selector = pSrc->m_mode4_index_selector;
					}

					// ---- partition index (always sent for partitioned modes) ----
					if (log_blk.m_num_partitions == 2)
					{
						uint8_t pat;
						if (!partitions2.get(pat))
							return false;
						if (pat >= 64)
							return false;
						log_blk.m_pattern_index = pat;
					}
					else if (log_blk.m_num_partitions == 3)
					{
						uint8_t pat;
						if (!partitions3.get(pat))
							return false;
						if (pat >= (1u << log_blk.m_pattern_bits))
							return false; // mode 0: index < 16
						log_blk.m_pattern_index = pat;
					}

					const basist::bc7u::endpoint_format& fmt = basist::bc7u::g_endpoint_formats[log_blk.m_mode];
					const uint32_t num_comps = log_blk.get_num_comps();

					// ---- endpoints ----
					if (ep_mode == (uint32_t)xbc7_command_endpoint_mode::cCmdEndpointRaw)
					{
						for (uint32_t subset = 0; subset < log_blk.m_num_partitions; subset++)
						{
							for (uint32_t c = 0; c < num_comps; c++)
							{
								for (uint32_t e = 0; e < 2; e++)
								{
									uint32_t v;
									if (!ep_raw.get_bits(log_blk.m_endpoint_bits[c == 3], v))
										return false;
									log_blk.m_endpoints[subset][e][c] = (uint8_t)v;
								}
							}
						}

						for (uint32_t pb = 0; pb < log_blk.m_num_pbits; pb++)
						{
							uint32_t v;
							if (!ep_raw.get_bits(1, v))
								return false;
							if (pb < 6) // to shut up gcc bogus warning
								log_blk.m_pbits[pb] = (uint8_t)v;
						}
					}
					else
					{
						// resolve the endpoint predictor block (mirrors the encoder
						// sweep); ep_mode is 3 bits, and 1..7 are all DPCM modes
						const basist::bc7u::log_bc7_block* pEP_pred_blk = nullptr;
						uint32_t ep_pred_subset = 0;

						if (ep_mode == (uint32_t)xbc7_command_endpoint_mode::cCmdEndpointDPCMLeft)
							pEP_pred_blk = pLeft_log_blk;
						else if (ep_mode == (uint32_t)xbc7_command_endpoint_mode::cCmdEndpointDPCMUp)
							pEP_pred_blk = pUp_log_blk;
						else if (ep_mode == (uint32_t)xbc7_command_endpoint_mode::cCmdEndpointDPCMLeftDiagonal)
							pEP_pred_blk = pLeft_diag_log_blk;
						else if (ep_mode == (uint32_t)xbc7_command_endpoint_mode::cCmdEndpointDPCMRightDiagonal)
							pEP_pred_blk = pRight_diag_log_blk;
						else if (ep_mode == (uint32_t)xbc7_command_endpoint_mode::cCmdEndpointDPCMLeftSubset1)
						{
							pEP_pred_blk = pLeft_log_blk;
							ep_pred_subset = 1;
						}
						else if (ep_mode == (uint32_t)xbc7_command_endpoint_mode::cCmdEndpointDPCMUpSubset1)
						{
							pEP_pred_blk = pUp_log_blk;
							ep_pred_subset = 1;
						}
						else // cCmdEndpointDPCMBlockIndex
						{
							uint8_t delta_index;
							if (!ep_block_index.get(delta_index))
								return false;
							if (delta_index >= NUM_XY_DELTAS)
								return false; // top 3 bits reserved-zero

							const xbc7_xy_delta& delta = g_xbc7_xy_deltas[delta_index];
							const int nx = (int)bx + delta.m_dx;
							const int ny = (int)by + delta.m_dy;

							// must reference a block inside this stripe (the encoder
							// never emits a cross-stripe reference); also keeps a
							// worker from reading another stripe's rows
							if (!stripe_tile.contains(nx, ny))
								return false; // reference outside the stripe: malformed stream

							pEP_pred_blk = &log_blks(nx, ny);
						}

						if (!pEP_pred_blk)
							return false;

						// subset-1 references require a partitioned predictor
						if ((ep_pred_subset) && (pEP_pred_blk->m_num_partitions < 2))
							return false;

						const bool fine = (log_blk.m_endpoint_bits[0] >= 6);

						for (uint32_t subset = 0; subset < log_blk.m_num_partitions; subset++)
						{
							uint8_t residuals[8];
							uint32_t num_residuals = num_comps * 2;
							if ((!has_alpha) && (log_blk.m_mode == 6))
							{
								BASIST_ASSERT(num_residuals == 8);
								num_residuals = 6;
								residuals[6] = 0;
								residuals[7] = 0;
							}

							for (uint32_t i = 0; i < num_residuals; i += 2)
							{
								const uint32_t chan = i >> 1;
								byte_cursor& strm = ep_deltas[(fine ? 0 : 4) + chan];
								if (!strm.get(residuals[i + 0]))
									return false;
								if (!strm.get(residuals[i + 1]))
									return false;
							}

							uint8_t residual_pbits[2] = { 0, 0 };
							for (uint32_t pb = 0; pb < fmt.m_num_pbits; pb++)
							{
								uint32_t v;
								if (!pbits.get_bits(1, v))
									return false;
								residual_pbits[pb] = (uint8_t)v;
							}

							uint32_t num_residuals_out, num_residual_pbits_out;
							basist::bc7u::endpoint_dpcm(true,
								*pEP_pred_blk, ep_pred_subset, // mirrors the encoder (subset 1 for EP modes 6/7)
								log_blk, subset,
								residuals, num_residuals_out, residual_pbits, num_residual_pbits_out);
							if ((!has_alpha) && (log_blk.m_mode == 6))
							{
								log_blk.m_endpoints[0][0][3] = 127;
								log_blk.m_endpoints[0][1][3] = 127;
							}
						}
					}

					// ---- weights: residual DCT (wt bit 1) or lossless residual DPCM (wt bit 0) ----
					uint8_t pred_byte;
					if (!predictors.get(pred_byte))
						return false;

					if (pred_byte >= cTotalCandidates * 4)
						return false;

					const uint32_t cand_index = pred_byte % cTotalCandidates;
					const uint32_t amp_code = pred_byte / cTotalCandidates;

					if ((amp_code) && (cand_index == cCandAbsolute))
						return false;

					int weight_preds[16];
					int* pWeight_predictions = nullptr;

					for (uint32_t p = 0; p < log_blk.m_num_planes; p++)
					{
						if (cand_index != cCandAbsolute)
						{
							// the decoder may reference ANY causal block (whole-image
							// tile): the encoder simply never emits a reference
							// that crosses one of its tile boundaries
							if (!eval_weight_predictor(cand_index, amp_code, bx, by, num_blocks_x, stripe_tile, log_blks, p, weight_preds))
								return false; // candidate unavailable here: malformed stream
							pWeight_predictions = weight_preds;
						}

						if (wt_mode != (uint32_t)xbc7_command_weight_mode::cCmdWeightDCT)
						{
							// ---- lossless residual DPCM weights ----
							// Predictions are quantized to the plane's bit depth and
							// the wrapped n-bit index residuals (or, for the absolute
							// predictor, the raw indices) are read back. Exact.
							const uint32_t num_bits = log_blk.m_weight_bits[p];
							const uint32_t mask = (1u << num_bits) - 1;

							byte_cursor& strm = (cand_index == cCandAbsolute) ? raw_weights : wt_resid[num_bits - 2];

							uint8_t syms[16];
							if (num_bits == 2)
							{
								for (uint32_t i = 0; i < 16; i += 4)
								{
									uint8_t b;
									if (!strm.get(b))
										return false;
									syms[i + 0] = b & 3;
									syms[i + 1] = (b >> 2) & 3;
									syms[i + 2] = (b >> 4) & 3;
									syms[i + 3] = (uint8_t)(b >> 6);
								}
							}
							else
							{
								for (uint32_t i = 0; i < 16; i += 2)
								{
									uint8_t b;
									if (!strm.get(b))
										return false;
									const uint8_t lo = b & 0xF, hi = (uint8_t)(b >> 4);
									if ((num_bits == 3) && ((lo > 7) || (hi > 7)))
										return false; // nibble bit 3 reserved-zero
									syms[i + 0] = lo;
									syms[i + 1] = hi;
								}
							}

							for (uint32_t i = 0; i < 16; i++)
							{
								const uint32_t pred_index = pWeight_predictions ?
									basist::bc7u::quant_weight(pWeight_predictions[i], num_bits) : 0;
								log_blk.m_weights[p][i] = (uint8_t)((syms[i] + pred_index) & mask);
							}

							continue; // next plane
						}

						// ---- DC ----
						uint8_t dc_byte;
						if (!dc_coeffs.get(dc_byte))
							return false;

						int dc = unpack_coeff_b(dc_byte);

						if (pred_byte != cCandAbsolute) // joint index 0 == absolute: DC is unsigned
						{
							uint32_t sign;
							if (!coeff_signs.get_bits(1, sign))
								return false;
							if (sign)
								dc = -dc;
						}

						// ---- ACs ----
						dct_syms_work.clear();
						dct_syms_work.m_dc = (int16_t)dc;

						uint32_t zig_idx = 1;

						while (zig_idx < 16)
						{
							uint8_t b;
							if (!ac_coeffs.get(b))
								return false;

							if (b == 0xFF)
							{
								// trailing zeros to the end of the scan
								xbc7::coeff cf;
								cf.m_num_zeros = (int16_t)(16 - zig_idx);
								cf.m_coeff = INT16_MAX;
								dct_syms_work.m_ac_vals.push_back(cf);
								break;
							}

							const uint32_t run = b;
							if ((zig_idx + run) > 15)
								return false; // a real coefficient must land at position <= 15

							uint8_t mag_byte;
							if (!ac_coeffs.get(mag_byte))
								return false;

							const int mag = unpack_coeff_b(mag_byte);
							if (!mag)
								return false; // zero coefficients are never coded

							uint32_t sign;
							if (!coeff_signs.get_bits(1, sign))
								return false;

							xbc7::coeff cf;
							cf.m_num_zeros = (int16_t)run;
							cf.m_coeff = (int16_t)(sign ? -mag : mag);
							dct_syms_work.m_ac_vals.push_back(cf);

							zig_idx += run + 1;
						}

						bool status = weight_grid_dct_fixed.inverse(
							basist::fixed16_16::from_int(global_q), p, pWeight_predictions, dct_syms_work, log_blk, dct_work_fixed);
						if (!status)
							return false;

					} // p
				}
								
				// ---- single emit point: every block path (repeat-last,
				// repeat-upper, solid, config) falls through to here, so the
				// caller's block callback is invoked EXACTLY ONCE per block,
				// after the logical block is stored in m_log_blks. The caller may
				// pack a physical BC7 block, store it, compare it vs a reference,
				// transcode it, etc. A false return aborts the decode. ----
				if (m_block_cb && !m_block_cb(bx, by, log_blk, stripe_index, m_block_data))
					return false;

			} // bx
		} // by

		// ---- per-stripe desync tripwires: each stream consumed exactly its
		// range (cursors were bounded to [seek(s), seek(s+1))) ----
		if (!commands.is_fully_consumed()) return false;
		if (!configs.is_fully_consumed()) return false;
		if (!partitions2.is_fully_consumed()) return false;
		if (!partitions3.is_fully_consumed()) return false;
		if (!predictors.is_fully_consumed()) return false;
		if (!dc_coeffs.is_fully_consumed()) return false;
		if (!ac_coeffs.is_fully_consumed()) return false;
		if (!solid_deltas.is_fully_consumed()) return false;
		if (!ep_block_index.is_fully_consumed()) return false;
		if (!raw_weights.is_fully_consumed()) return false;
		for (uint32_t i = 0; i < 3; i++)
			if (!wt_resid[i].is_fully_consumed()) return false;
		for (uint32_t i = 0; i < 8; i++)
			if (!ep_deltas[i].is_fully_consumed()) return false;
		if (!coeff_signs.is_fully_consumed()) return false;
		if (!pbits.is_fully_consumed()) return false;
		if (!ep_raw.is_fully_consumed()) return false;

		return true;
	} // decode_stripe

	bool image_unpacker::decode_tiny_mip()
	{
		for (uint32_t by = 0; by < m_num_blocks_y; by++)
		{
			for (uint32_t bx = 0; bx < m_num_blocks_x; bx++)
			{
				const uint8_t* p = m_tiny_blocks + ((size_t)by * m_num_blocks_x + bx) * 16;

				basist::bc7u::log_bc7_block log_blk;
				if (!basist::bc7u::unpack_bc7(p, log_blk))
					return false;

				// tiny mips are never striped: always stripe 0
				if (m_block_cb && !m_block_cb(bx, by, log_blk, 0, m_block_data))
					return false;
			}
		}
		return true;
	}

	bool image_unpacker::decode_all()
	{
		// guard here too: with no successful init(), m_num_stripes is 0 and the
		// loop would otherwise return true (false success) without decoding
		if (!m_initialized)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("xbc7::image_unpacker::decode_all: called without a successful init()\n");
			return false;
		}

		for (uint32_t s = 0; s < m_num_stripes; s++)
			if (!decode_stripe(s))
				return false;
		return true;
	}

	// Single-threaded one-shot: prep + serial decode.
	bool unpack_image(
		const byte_span& comp,
		decode_init_callback_ptr pInit_callback, void* pInit_callback_data,
		decode_block_callback_ptr pBlock_callback, void* pBlock_callback_data)
	{
#if !BASISD_SUPPORT_KTX2_ZSTD
		BASISU_NOTE_UNUSED(comp); BASISU_NOTE_UNUSED(pInit_callback); BASISU_NOTE_UNUSED(pInit_callback_data);
		BASISU_NOTE_UNUSED(pBlock_callback); BASISU_NOTE_UNUSED(pBlock_callback_data);
		BASIST_ASSERT_CALLER_ERROR(); // XUBC7 always needs Zstd, so it's effectively compiled out: a caller error (basis_is_format_supported() returns false)
		BASISU_DEVEL_ERROR("xbc7::unpack_image: XBC7 decoding requires zstd (BASISD_SUPPORT_KTX2_ZSTD is 0)\n");
		return false;
#else
		image_unpacker dec;
		if (!dec.init(comp, pInit_callback, pInit_callback_data, pBlock_callback, pBlock_callback_data))
			return false;
		return dec.decode_all();
#endif
	}

	bool peek_num_stripes(const byte_span& comp, uint32_t& num_stripes)
	{
		num_stripes = 0;

#if !BASISD_SUPPORT_KTX2_ZSTD
		BASISU_NOTE_UNUSED(comp);
		return false; // like init(): XBC7 decoding requires zstd
#else
		if (comp.size() < 1)
			return false;

		const uint8_t* pBytes = comp.data();

		// tiny-mip: the same checks as init_tiny_mip(); never striped
		if ((pBytes[0] == XBC7_TINY_MIP_MARKER_NO_ALPHA) || (pBytes[0] == XBC7_TINY_MIP_MARKER_ALPHA))
		{
			uint32_t nbx = 0, nby = 0;
			if (!parse_tiny_mip_header(comp, nbx, nby))
				return false;
			num_stripes = 1;
			return true;
		}
		if (pBytes[0] != BLOB_STREAM_MAGIC_BEGIN)
			return false; // unknown format marker

		// directory: pass 1 of init()'s blob_stream_reader::init() (same default arena cap), no allocation or decompression
		blob_stream_reader rdr;
		blob_stream_reader::dir_entry entries[255];
		uint32_t num_blobs = 0;
		uint64_t total_arena = 0;
		if (!rdr.parse_directory(pBytes, comp.size(), XBC7_MAX_TOTAL_UNCOMP_BYTES, entries, num_blobs, total_arena))
			return false;

		// header blob: stored raw by the writer (7 bytes never shrink); a Zstd frame is decompressed into the header itself (exact size required, like init())
		if (rdr.get_size(cBlobHeader) != sizeof(xbc7_header))
			return false;

		xbc7_header hdr;
		bool found = false;
		for (uint32_t i = 0; i < num_blobs; i++)
		{
			const blob_stream_reader::dir_entry& e = entries[i];
			if (e.id != cBlobHeader)
				continue;
			if (!e.stored_size)
				memcpy((void*)&hdr, pBytes + e.data_ofs, sizeof(hdr));
			else
			{
				const size_t res = ZSTD_decompress((void*)&hdr, sizeof(hdr), pBytes + e.data_ofs, e.stored_size);
				if (ZSTD_isError(res) || (res != sizeof(hdr)))
					return false;
			}
			found = true;
			break;
		}
		if (!found)
			return false;

		// init()'s header checks and its blob size checks (validate_blob_sizes(): sizes only, their contents aren't decompressed here)
		uint32_t num_blocks_x = 0, num_blocks_y = 0, n = 0;
		if (!validate_level_header(hdr, num_blocks_x, num_blocks_y, n))
			return false;
		if (!validate_blob_sizes(rdr, num_blocks_x * num_blocks_y, n))
			return false;

		num_stripes = n;
		return true;
#endif
	}

} // namespace xbc7
} // namespace basist
