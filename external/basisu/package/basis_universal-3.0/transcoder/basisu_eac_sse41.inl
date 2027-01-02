// basisu_eac_sse41.inl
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
// 100% first-party, 100% bit-exact SSE 4.1 / native WASM SIMD128 kernels for pack_eac()
// and pack_eac_high_quality() (zero WASM_SIMD_COMPAT_SLOW, zero floating-point).
// Included ONCE from basisu_transcoder.cpp inside namespace basist under
// #if BASISD_TRANSCODER_SIMD && !BASISD_IS_BIG_ENDIAN && BASISD_TRANSCODER_SSE.

#if BASISD_TRANSCODER_WASM_SIMD

	static BASISU_FORCE_INLINE v128_t eac_load_16_sse41(const uint8_t* pPixels, uint32_t stride)
	{
		BASIST_ASSERT(pPixels != nullptr);
		BASIST_ASSERT(stride >= 1U);
		if (stride == 1U)
			return wasm_v128_load(pPixels);
		if (stride == 4U)
		{
			// Safe in-bounds loads strictly within pPixels[0..60] (never over-reads past &px[15].a).
			const v128_t v0 = wasm_v128_load(pPixels + 0);
			const v128_t v1 = wasm_v128_load(pPixels + 16);
			const v128_t v2 = wasm_v128_load(pPixels + 32);
			const v128_t v3 = wasm_v128_load(pPixels + 45);
			const v128_t lo = wasm_i8x16_shuffle(v0, v1, 0, 4, 8, 12, 16, 20, 24, 28, 0, 0, 0, 0, 0, 0, 0, 0);
			const v128_t hi = wasm_i8x16_shuffle(v2, v3, 0, 4, 8, 12, 19, 23, 27, 31, 0, 0, 0, 0, 0, 0, 0, 0);
			return wasm_i64x2_shuffle(lo, hi, 0, 2);
		}
		alignas(16) uint8_t tmp[16];
		for (uint32_t i = 0; i < 16U; i++)
			tmp[i] = pPixels[(size_t)i * (size_t)stride];
		return wasm_v128_load(tmp);
	}

	static BASISU_FORCE_INLINE bool eac_is_solid_u8_sse41(v128_t v)
	{
		const v128_t rep = wasm_i8x16_shuffle(v, v, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
		return !wasm_v128_any_true(wasm_v128_xor(v, rep));
	}

	static BASISU_FORCE_INLINE void eac_minmax_u8_sse41(v128_t v, uint32_t& out_min, uint32_t& out_max)
	{
		v128_t mn = wasm_u8x16_min(v, wasm_i8x16_shuffle(v, v, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7));
		v128_t mx = wasm_u8x16_max(v, wasm_i8x16_shuffle(v, v, 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7));
		mn = wasm_u8x16_min(mn, wasm_i8x16_shuffle(mn, mn, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3));
		mx = wasm_u8x16_max(mx, wasm_i8x16_shuffle(mx, mx, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3));
		mn = wasm_u8x16_min(mn, wasm_i8x16_shuffle(mn, mn, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1));
		mx = wasm_u8x16_max(mx, wasm_i8x16_shuffle(mx, mx, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1, 2, 3, 0, 1));
		mn = wasm_u8x16_min(mn, wasm_i8x16_shuffle(mn, mn, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0));
		mx = wasm_u8x16_max(mx, wasm_i8x16_shuffle(mx, mx, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0));
		out_min = (uint32_t)wasm_u8x16_extract_lane(mn, 0);
		out_max = (uint32_t)wasm_u8x16_extract_lane(mx, 0);
	}

	static BASISU_FORCE_INLINE uint32_t eac_sum_u8_sse41(v128_t v)
	{
		const v128_t s16 = wasm_u16x8_extadd_pairwise_u8x16(v);
		const v128_t s32 = wasm_u32x4_extadd_pairwise_u16x8(s16);
		const v128_t s2 = wasm_i32x4_add(s32, wasm_i32x4_shuffle(s32, s32, 2, 3, 0, 1));
		return (uint32_t)(wasm_u32x4_extract_lane(s2, 0) + wasm_u32x4_extract_lane(s2, 1));
	}

	static BASISU_FORCE_INLINE int eac_hsum_i32_sse41(v128_t v)
	{
		const v128_t s = wasm_i32x4_add(v, wasm_i32x4_shuffle(v, v, 2, 3, 0, 1));
		return wasm_i32x4_extract_lane(s, 0) + wasm_i32x4_extract_lane(s, 1);
	}

	// Packs 16 row-major 3-bit EAC selectors (each lane in [0..7]) into the 48-bit column-major MSB-first payload.
	static BASISU_FORCE_INLINE uint64_t eac_pack48_colmajor_sse41(v128_t vsel_rm)
	{
		const v128_t c = wasm_i8x16_shuffle(vsel_rm, vsel_rm, 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
		const v128_t p16 = wasm_v128_or(wasm_i16x8_shl(wasm_v128_and(c, wasm_i16x8_splat(0x0007)), 3), wasm_u16x8_shr(c, 8));
		const v128_t p32 = wasm_i32x4_dot_i16x8(p16, wasm_i16x8_const(64, 1, 64, 1, 64, 1, 64, 1));
		const v128_t p64 = wasm_v128_or(wasm_i64x2_shl(wasm_v128_and(p32, wasm_i64x2_splat(0x00000FFFLL)), 12), wasm_u64x2_shr(p32, 32));
		const uint32_t hi24 = (uint32_t)wasm_u32x4_extract_lane(p64, 0);
		const uint32_t lo24 = (uint32_t)wasm_u32x4_extract_lane(p64, 2);
		return ((uint64_t)hi24 << 24) | (uint64_t)lo24;
	}

	static BASISU_FORCE_INLINE void eac_pack_range5_vec_sse41(uint8_t* pDst, v128_t v_px, uint32_t max_alpha)
	{
		BASIST_ASSERT(pDst != nullptr);
		BASIST_ASSERT((max_alpha >= 1U) && (max_alpha <= 255U));
		const int base = clamp255((int)max_alpha - 2);
		const uint8_t base_m3 = static_cast<uint8_t>(base - 3);
		const v128_t idx = wasm_i8x16_sub(v_px, wasm_i8x16_splat((int8_t)base_m3));
		const v128_t lut = wasm_i8x16_const(2, 1, 0, 4, 5, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
		const v128_t vsel = wasm_i8x16_swizzle(lut, idx);
		eac_write_raw_block(pDst, static_cast<uint8_t>(base), 1, 13, eac_pack48_colmajor_sse41(vsel));
	}

	static BASISU_FORCE_INLINE void eac_emit_two_value_block_sse41(
		uint8_t* pDst, const uint8_t px[16], uint32_t min_a,
		uint8_t base, uint8_t mul, uint8_t table, uint8_t sel_lo, uint8_t sel_hi)
	{
		BASIST_ASSERT(pDst != nullptr);
		BASIST_ASSERT(px != nullptr);
		BASIST_ASSERT(min_a <= 255U);
		BASIST_ASSERT((mul >= 1U) && (mul <= 15U));
		BASIST_ASSERT(table < 16U);
		BASIST_ASSERT((sel_lo < 8U) && (sel_hi < 8U));
		const v128_t v_px = wasm_v128_load(px);
		const v128_t eq_min = wasm_i8x16_eq(v_px, wasm_i8x16_splat((int8_t)min_a));
		const v128_t vsel = wasm_v128_bitselect(wasm_i8x16_splat((int8_t)sel_lo), wasm_i8x16_splat((int8_t)sel_hi), eq_min);
		eac_write_raw_block(pDst, base, mul, table, eac_pack48_colmajor_sse41(vsel));
	}

	static BASISU_FORCE_INLINE void eac_gather_stats_sse41(
		v128_t v_px, uint32_t min_alpha, uint32_t max_alpha,
		uint8_t px[16], uint32_t& out_non_two, uint32_t& out_sum_alpha,
		uint32_t* pOut_sum_int, uint32_t* pOut_cnt_int)
	{
		BASIST_ASSERT(px != nullptr);
		BASIST_ASSERT((min_alpha <= max_alpha) && (max_alpha <= 255U));
		BASIST_ASSERT((pOut_sum_int == nullptr) == (pOut_cnt_int == nullptr));
		wasm_v128_store(px, v_px);
		const v128_t ne_min = wasm_i8x16_ne(v_px, wasm_i8x16_splat((int8_t)min_alpha));
		const v128_t ne_max = wasm_i8x16_ne(v_px, wasm_i8x16_splat((int8_t)max_alpha));
		out_non_two = wasm_v128_any_true(wasm_v128_and(ne_min, ne_max)) ? 1U : 0U;
		out_sum_alpha = eac_sum_u8_sse41(v_px);
		if (pOut_sum_int)
		{
			const v128_t m_int = wasm_v128_and(wasm_u8x16_gt(v_px, wasm_i8x16_splat(0)), wasm_u8x16_lt(v_px, wasm_i8x16_splat(-1)));
			*pOut_sum_int = eac_sum_u8_sse41(wasm_v128_and(v_px, m_int));
			*pOut_cnt_int = eac_sum_u8_sse41(wasm_v128_and(m_int, wasm_i8x16_splat(1)));
		}
	}

	// Exact 7-threshold sorted-palette classifier: returns sorted slot idx in [0..7] for all 16 pixels.
	static BASISU_FORCE_INLINE v128_t eac_classify_slots_sse41(
		v128_t v_px, int tbl, int mul, int base, v128_t& out_pal, v128_t& out_raw16, v128_t& out_smod16)
	{
		BASIST_ASSERT((tbl >= 0) && (tbl < 16));
		BASIST_ASSERT((mul >= 1) && (mul <= 15));
		BASIST_ASSERT((base >= 0) && (base <= 255));
		const v128_t v_smod16 = wasm_v128_load(s_eac_sorted_mod16[tbl]);
		const v128_t v_raw16 = wasm_i16x8_add(wasm_i16x8_splat((int16_t)base), wasm_i16x8_mul(v_smod16, wasm_i16x8_splat((int16_t)mul)));
		const v128_t v_pal = wasm_u8x16_narrow_i16x8(v_raw16, v_raw16);
		out_smod16 = v_smod16;
		out_raw16 = v_raw16;
		out_pal = v_pal;

		// floor((p[k] + p[k+1]) / 2) = ~avgr(~p[k], ~p[k+1])
		const v128_t v_not_pal = wasm_v128_not(v_pal);
		const v128_t v_not_pal_sh = wasm_i8x16_shuffle(v_not_pal, v_not_pal, 1, 2, 3, 4, 5, 6, 7, 7, 0, 0, 0, 0, 0, 0, 0, 0);
		const v128_t v_t = wasm_v128_not(wasm_u8x16_avgr(v_not_pal, v_not_pal_sh));

		const v128_t m0 = wasm_u8x16_gt(v_px, wasm_i8x16_shuffle(v_t, v_t, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0));
		const v128_t m1 = wasm_u8x16_gt(v_px, wasm_i8x16_shuffle(v_t, v_t, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1));
		const v128_t m2 = wasm_u8x16_gt(v_px, wasm_i8x16_shuffle(v_t, v_t, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2));
		const v128_t m3 = wasm_u8x16_gt(v_px, wasm_i8x16_shuffle(v_t, v_t, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3));
		const v128_t m4 = wasm_u8x16_gt(v_px, wasm_i8x16_shuffle(v_t, v_t, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4));
		const v128_t m5 = wasm_u8x16_gt(v_px, wasm_i8x16_shuffle(v_t, v_t, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5));
		const v128_t m6 = wasm_u8x16_gt(v_px, wasm_i8x16_shuffle(v_t, v_t, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6));

		const v128_t s01 = wasm_i8x16_add(m0, m1);
		const v128_t s23 = wasm_i8x16_add(m2, m3);
		const v128_t s45 = wasm_i8x16_add(m4, m5);
		const v128_t neg_idx = wasm_i8x16_add(wasm_i8x16_add(s01, s23), wasm_i8x16_add(s45, m6));
		return wasm_i8x16_neg(neg_idx);
	}

	static BASISD_EAC_NOINLINE void eac_emit_winning_block_sse41(uint8_t* pDst, const uint8_t px[16], int base, int mul, int table)
	{
		BASIST_ASSERT(pDst != nullptr);
		BASIST_ASSERT(px != nullptr);
		BASIST_ASSERT((base >= 0) && (base <= 255));
		BASIST_ASSERT((mul >= 1) && (mul <= 15));
		BASIST_ASSERT((table >= 0) && (table < 16));
		BASIST_EAC_SIMD_DISPATCH_HOOK(cEACSimd_EmitWinning);
		const v128_t v_px = wasm_v128_load(px);
		v128_t v_pal, v_raw16, v_smod16;
		const v128_t idx = eac_classify_slots_sse41(v_px, table, mul, base, v_pal, v_raw16, v_smod16);
		const v128_t slot_to_sel = wasm_i8x16_const(3, 2, 1, 0, 4, 5, 6, 7, 0, 0, 0, 0, 0, 0, 0, 0);
		const v128_t vsel = wasm_i8x16_swizzle(slot_to_sel, idx);
		eac_write_raw_block(pDst, static_cast<uint8_t>(base), static_cast<uint8_t>(mul), static_cast<uint8_t>(table), eac_pack48_colmajor_sse41(vsel));
	}

	static BASISD_EAC_NOINLINE void eac_eval_batch_sq_err_sse41(
		const uint8_t px[16], uint32_t min_a, uint32_t max_a,
		const eac_cand* cands, uint32_t n_cands,
		uint32_t& best_sse, int& best_tbl, int& best_mul, int& best_base)
	{
		BASIST_ASSERT(px != nullptr);
		BASIST_ASSERT((min_a <= max_a) && (max_a <= 255U));
		BASIST_ASSERT((cands != nullptr) && (n_cands > 0U));
		BASIST_ASSERT((best_tbl >= 0) && (best_tbl < 16));
		BASIST_ASSERT((best_mul >= 1) && (best_mul <= 15));
		BASIST_ASSERT((best_base >= 0) && (best_base <= 255));
		BASIST_EAC_SIMD_DISPATCH_HOOK(cEACSimd_EvalBatchSSE);
		const v128_t v_px = wasm_v128_load(px);
		const v128_t v_px_lo = wasm_u16x8_extend_low_u8x16(v_px);
		const v128_t v_px_hi = wasm_u16x8_extend_high_u8x16(v_px);

		uint32_t cur_best = best_sse;
		int win_tbl = best_tbl, win_mul = best_mul, win_base = best_base;

		for (uint32_t ci = 0; ci < n_cands; ci++)
		{
			const int tbl = cands[ci].tbl;
			const int mul = cands[ci].mul;
			const int base = cands[ci].base;
			BASIST_ASSERT((tbl >= 0) && (tbl < 16));
			BASIST_ASSERT((mul >= 1) && (mul <= 15));
			BASIST_ASSERT((base >= 0) && (base <= 255));
			const int8_t* smod = s_eac_sorted_mod[tbl];
			const int p0i = clamp255(base + mul * (int)smod[0]);
			const int p7i = clamp255(base + mul * (int)smod[7]);

			if (eac_lb_reject(min_a, max_a, p0i, p7i, cur_best))
				continue;

			v128_t v_pal, v_raw16, v_smod16;
			const v128_t idx = eac_classify_slots_sse41(v_px, tbl, mul, base, v_pal, v_raw16, v_smod16);
			const v128_t v_pv = wasm_i8x16_swizzle(v_pal, idx);

			const v128_t diff_lo = wasm_i16x8_sub(v_px_lo, wasm_u16x8_extend_low_u8x16(v_pv));
			const v128_t diff_hi = wasm_i16x8_sub(v_px_hi, wasm_u16x8_extend_high_u8x16(v_pv));
			const v128_t sq = wasm_i32x4_add(wasm_i32x4_dot_i16x8(diff_lo, diff_lo), wasm_i32x4_dot_i16x8(diff_hi, diff_hi));
			const uint32_t sse = (uint32_t)eac_hsum_i32_sse41(sq);

			if (sse < cur_best)
			{
				cur_best = sse;
				win_tbl = tbl;
				win_mul = mul;
				win_base = base;
				if (cur_best == 0)
					break;
			}
		}

		best_sse = cur_best;
		best_tbl = win_tbl;
		best_mul = win_mul;
		best_base = win_base;
	}

	static BASISD_EAC_NOINLINE void eac_eval_batch_ls_sse41(
		const uint8_t px[16], uint32_t min_a, uint32_t max_a,
		const eac_cand* cands, uint32_t n_cands,
		uint32_t* out_sse, uint8_t* out_ls_base, uint32_t lb_mult,
		uint32_t& best_sse, int& best_tbl, int& best_mul, int& best_base, int& best_ls_base)
	{
		BASIST_ASSERT(px != nullptr);
		BASIST_ASSERT((min_a <= max_a) && (max_a <= 255U));
		BASIST_ASSERT((cands != nullptr) && (n_cands > 0U));
		BASIST_ASSERT((best_tbl >= 0) && (best_tbl < 16));
		BASIST_ASSERT((best_mul >= 1) && (best_mul <= 15));
		BASIST_ASSERT((best_base >= 0) && (best_base <= 255));
		BASIST_ASSERT((best_ls_base >= 0) && (best_ls_base <= 255));
		BASIST_EAC_SIMD_DISPATCH_HOOK(cEACSimd_EvalBatchLS);
		const v128_t v_px = wasm_v128_load(px);
		const v128_t v_px_lo = wasm_u16x8_extend_low_u8x16(v_px);
		const v128_t v_px_hi = wasm_u16x8_extend_high_u8x16(v_px);
		const int sum_px = (int)eac_sum_u8_sse41(v_px);

		uint32_t cur_best = best_sse;
		int win_tbl = best_tbl, win_mul = best_mul, win_base = best_base, win_ls = best_ls_base;

		for (uint32_t ci = 0; ci < n_cands; ci++)
		{
			const int tbl = cands[ci].tbl;
			const int mul = cands[ci].mul;
			const int base = cands[ci].base;
			BASIST_ASSERT((tbl >= 0) && (tbl < 16));
			BASIST_ASSERT((mul >= 1) && (mul <= 15));
			BASIST_ASSERT((base >= 0) && (base <= 255));
			const int8_t* smod = s_eac_sorted_mod[tbl];
			const int r0 = base + mul * (int)smod[0];
			const int r7 = base + mul * (int)smod[7];
			const int p0i = clamp255(r0);
			const int p7i = clamp255(r7);

			if (lb_mult > 0 && cur_best < (UINT32_MAX >> 3) && eac_lb_reject(min_a, max_a, p0i, p7i, cur_best * lb_mult))
			{
				if (out_sse) out_sse[ci] = UINT32_MAX;
				if (out_ls_base) out_ls_base[ci] = static_cast<uint8_t>(base);
				continue;
			}

			v128_t v_pal, v_raw16, v_smod16;
			const v128_t idx = eac_classify_slots_sse41(v_px, tbl, mul, base, v_pal, v_raw16, v_smod16);
			const v128_t v_pv = wasm_i8x16_swizzle(v_pal, idx);

			const v128_t diff_lo = wasm_i16x8_sub(v_px_lo, wasm_u16x8_extend_low_u8x16(v_pv));
			const v128_t diff_hi = wasm_i16x8_sub(v_px_hi, wasm_u16x8_extend_high_u8x16(v_pv));
			const v128_t sq = wasm_i32x4_add(wasm_i32x4_dot_i16x8(diff_lo, diff_lo), wasm_i32x4_dot_i16x8(diff_hi, diff_hi));
			const uint32_t sse = (uint32_t)eac_hsum_i32_sse41(sq);

			int ls_b = base;
			if (r0 >= 0 && r7 <= 255)
			{
				const int sum_d = sum_px - (int)eac_sum_u8_sse41(v_pv);
				ls_b = eac_ls_base_shift16(base, sum_d);
			}
			else
			{
				v128_t mask_u = wasm_i8x16_splat(-1);
				if (r0 < 0)
					mask_u = wasm_v128_and(mask_u, wasm_i8x16_ne(v_pv, wasm_i8x16_splat(0)));
				if (r7 > 255)
					mask_u = wasm_v128_and(mask_u, wasm_i8x16_ne(v_pv, wasm_i8x16_splat(-1)));
				const int cnt_u = (int)eac_sum_u8_sse41(wasm_v128_and(mask_u, wasm_i8x16_splat(1)));
				if (cnt_u > 0)
				{
					const int sum_d = (int)eac_sum_u8_sse41(wasm_v128_and(v_px, mask_u)) - (int)eac_sum_u8_sse41(wasm_v128_and(v_pv, mask_u));
					ls_b = eac_ls_base_delta(base, sum_d, cnt_u);
				}
			}

			if (out_sse) out_sse[ci] = sse;
			if (out_ls_base) out_ls_base[ci] = static_cast<uint8_t>(ls_b);

			if (sse < cur_best)
			{
				cur_best = sse;
				win_tbl = tbl;
				win_mul = mul;
				win_base = base;
				win_ls = ls_b;
				if (cur_best == 0)
				{
					eac_fill_early_exit(out_sse, out_ls_base, cands, ci + 1, n_cands);
					break;
				}
			}
		}

		best_sse = cur_best;
		best_tbl = win_tbl;
		best_mul = win_mul;
		best_base = win_base;
		best_ls_base = win_ls;
	}

	static BASISD_EAC_NOINLINE uint32_t eac_eval_16_joint_ls_sse41(const uint8_t px[16], int table, int mul, int base, int& out_base, int& out_mul)
	{
		BASIST_ASSERT(px != nullptr);
		BASIST_ASSERT((table >= 0) && (table < 16));
		BASIST_ASSERT((mul >= 1) && (mul <= 15));
		BASIST_ASSERT((base >= 0) && (base <= 255));
		BASIST_EAC_SIMD_DISPATCH_HOOK(cEACSimd_EvalJointLS);
		const v128_t v_px = wasm_v128_load(px);
		v128_t v_pal, v_raw16, v_smod16;
		const v128_t idx = eac_classify_slots_sse41(v_px, table, mul, base, v_pal, v_raw16, v_smod16);
		const v128_t v_pv = wasm_i8x16_swizzle(v_pal, idx);

		const v128_t diff_lo = wasm_i16x8_sub(wasm_u16x8_extend_low_u8x16(v_px), wasm_u16x8_extend_low_u8x16(v_pv));
		const v128_t diff_hi = wasm_i16x8_sub(wasm_u16x8_extend_high_u8x16(v_px), wasm_u16x8_extend_high_u8x16(v_pv));
		const uint32_t sse = (uint32_t)eac_hsum_i32_sse41(wasm_i32x4_add(wasm_i32x4_dot_i16x8(diff_lo, diff_lo), wasm_i32x4_dot_i16x8(diff_hi, diff_hi)));

		const v128_t v_uncl16 = wasm_v128_and(wasm_i16x8_gt(v_raw16, wasm_i16x8_splat(-1)), wasm_i16x8_lt(v_raw16, wasm_i16x8_splat(256)));
		const v128_t v_uncl_lut = wasm_i8x16_narrow_i16x8(v_uncl16, v_uncl16);
		const v128_t v_uncl = wasm_i8x16_swizzle(v_uncl_lut, idx);
		const int s1 = (int)eac_sum_u8_sse41(wasm_v128_and(v_uncl, wasm_i8x16_splat(1)));

		if (s1 > 0)
		{
			const v128_t v_smod8 = wasm_i8x16_narrow_i16x8(v_smod16, v_smod16);
			const v128_t v_m = wasm_v128_and(wasm_i8x16_swizzle(v_smod8, idx), v_uncl);
			const v128_t v_m_lo = wasm_i16x8_extend_low_i8x16(v_m);
			const v128_t v_m_hi = wasm_i16x8_extend_high_i8x16(v_m);
			const v128_t v_a_m = wasm_v128_and(v_px, v_uncl);
			const v128_t v_a_lo = wasm_u16x8_extend_low_u8x16(v_a_m);
			const v128_t v_a_hi = wasm_u16x8_extend_high_u8x16(v_a_m);

			const int sm = eac_hsum_i32_sse41(wasm_i32x4_extadd_pairwise_i16x8(wasm_i16x8_add(v_m_lo, v_m_hi)));
			const int smm = eac_hsum_i32_sse41(wasm_i32x4_add(wasm_i32x4_dot_i16x8(v_m_lo, v_m_lo), wasm_i32x4_dot_i16x8(v_m_hi, v_m_hi)));
			const int sa = (int)eac_sum_u8_sse41(v_a_m);
			const int sma = eac_hsum_i32_sse41(wasm_i32x4_add(wasm_i32x4_dot_i16x8(v_m_lo, v_a_lo), wasm_i32x4_dot_i16x8(v_m_hi, v_a_hi)));

			eac_solve_joint_ls_2x2(s1, sm, smm, sa, sma, mul, out_base, out_mul);
		}
		else
		{
			out_base = base;
			out_mul = mul;
		}
		BASIST_ASSERT((out_base >= 0) && (out_base <= 255));
		BASIST_ASSERT((out_mul >= 1) && (out_mul <= 15));
		return sse;
	}

#else // Native x86/x64 SSE 4.1

	static BASISU_FORCE_INLINE __m128i eac_load_16_sse41(const uint8_t* pPixels, uint32_t stride)
	{
		BASIST_ASSERT(pPixels != nullptr);
		BASIST_ASSERT(stride >= 1U);
		if (stride == 1U)
			return _mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels));
		if (stride == 4U)
		{
			// Safe in-bounds loads strictly within pPixels[0..60] (never over-reads past &px[15].a).
			const __m128i shuf0 = _mm_setr_epi8(0, 4, 8, 12, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
			const __m128i shuf3 = _mm_setr_epi8(3, 7, 11, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
			const __m128i t0 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + 0)), shuf0);
			const __m128i t1 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + 16)), shuf0);
			const __m128i t2 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + 32)), shuf0);
			const __m128i t3 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + 45)), shuf3);
			return _mm_unpacklo_epi64(_mm_unpacklo_epi32(t0, t1), _mm_unpacklo_epi32(t2, t3));
		}
		alignas(16) uint8_t tmp[16];
		for (uint32_t i = 0; i < 16U; i++)
			tmp[i] = pPixels[(size_t)i * (size_t)stride];
		return _mm_load_si128(reinterpret_cast<const __m128i*>(tmp));
	}

	static BASISU_FORCE_INLINE bool eac_is_solid_u8_sse41(__m128i v)
	{
		const __m128i rep = _mm_shuffle_epi8(v, _mm_setzero_si128());
		const __m128i diff = _mm_xor_si128(v, rep);
		return _mm_testz_si128(diff, diff) != 0;
	}

	static BASISU_FORCE_INLINE void eac_minmax_u8_sse41(__m128i v, uint32_t& out_min, uint32_t& out_max)
	{
		__m128i mn = _mm_min_epu8(v, _mm_srli_si128(v, 8));
		__m128i mx = _mm_max_epu8(v, _mm_srli_si128(v, 8));
		mn = _mm_min_epu8(mn, _mm_srli_si128(mn, 4));
		mx = _mm_max_epu8(mx, _mm_srli_si128(mx, 4));
		mn = _mm_min_epu8(mn, _mm_srli_si128(mn, 2));
		mx = _mm_max_epu8(mx, _mm_srli_si128(mx, 2));
		mn = _mm_min_epu8(mn, _mm_srli_si128(mn, 1));
		mx = _mm_max_epu8(mx, _mm_srli_si128(mx, 1));
		out_min = (uint32_t)_mm_cvtsi128_si32(mn) & 0xFFU;
		out_max = (uint32_t)_mm_cvtsi128_si32(mx) & 0xFFU;
	}

	static BASISU_FORCE_INLINE uint32_t eac_sum_u8_sse41(__m128i v)
	{
		const __m128i s = _mm_sad_epu8(v, _mm_setzero_si128());
		return (uint32_t)(_mm_cvtsi128_si32(s) + _mm_extract_epi32(s, 2));
	}

	static BASISU_FORCE_INLINE int eac_hsum_i32_sse41(__m128i v)
	{
		__m128i s = _mm_add_epi32(v, _mm_shuffle_epi32(v, _MM_SHUFFLE(1, 0, 3, 2)));
		s = _mm_add_epi32(s, _mm_shuffle_epi32(s, _MM_SHUFFLE(2, 3, 0, 1)));
		return _mm_cvtsi128_si32(s);
	}

	// Packs 16 row-major 3-bit EAC selectors (each lane in [0..7]) into the 48-bit column-major MSB-first payload.
	static BASISU_FORCE_INLINE uint64_t eac_pack48_colmajor_sse41(__m128i vsel_rm)
	{
		const __m128i k_trans = _mm_setr_epi8(0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
		const __m128i c = _mm_shuffle_epi8(vsel_rm, k_trans);
		const __m128i p16 = _mm_maddubs_epi16(c, _mm_set1_epi16(0x0108));
		const __m128i p32 = _mm_madd_epi16(p16, _mm_set1_epi32(0x00010040));
		const __m128i p64 = _mm_or_si128(
			_mm_slli_epi64(_mm_and_si128(p32, _mm_setr_epi32(0x00000FFF, 0, 0x00000FFF, 0)), 12),
			_mm_srli_epi64(p32, 32));
		const uint32_t hi24 = (uint32_t)_mm_cvtsi128_si32(p64);
		const uint32_t lo24 = (uint32_t)_mm_extract_epi32(p64, 2);
		return ((uint64_t)hi24 << 24) | (uint64_t)lo24;
	}

	static BASISU_FORCE_INLINE void eac_pack_range5_vec_sse41(uint8_t* pDst, __m128i v_px, uint32_t max_alpha)
	{
		BASIST_ASSERT(pDst != nullptr);
		BASIST_ASSERT((max_alpha >= 1U) && (max_alpha <= 255U));
		const int base = clamp255((int)max_alpha - 2);
		const uint8_t base_m3 = static_cast<uint8_t>(base - 3);
		const __m128i idx = _mm_sub_epi8(v_px, _mm_set1_epi8((char)base_m3));
		const __m128i lut = _mm_setr_epi8(2, 1, 0, 4, 5, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
		const __m128i vsel = _mm_shuffle_epi8(lut, idx);
		eac_write_raw_block(pDst, static_cast<uint8_t>(base), 1, 13, eac_pack48_colmajor_sse41(vsel));
	}

	static BASISU_FORCE_INLINE void eac_emit_two_value_block_sse41(
		uint8_t* pDst, const uint8_t px[16], uint32_t min_a,
		uint8_t base, uint8_t mul, uint8_t table, uint8_t sel_lo, uint8_t sel_hi)
	{
		BASIST_ASSERT(pDst != nullptr);
		BASIST_ASSERT(px != nullptr);
		BASIST_ASSERT(min_a <= 255U);
		BASIST_ASSERT((mul >= 1U) && (mul <= 15U));
		BASIST_ASSERT(table < 16U);
		BASIST_ASSERT((sel_lo < 8U) && (sel_hi < 8U));
		const __m128i v_px = _mm_loadu_si128(reinterpret_cast<const __m128i*>(px));
		const __m128i eq_min = _mm_cmpeq_epi8(v_px, _mm_set1_epi8((char)min_a));
		const __m128i vsel = _mm_blendv_epi8(_mm_set1_epi8((char)sel_hi), _mm_set1_epi8((char)sel_lo), eq_min);
		eac_write_raw_block(pDst, base, mul, table, eac_pack48_colmajor_sse41(vsel));
	}

	static BASISU_FORCE_INLINE void eac_gather_stats_sse41(
		__m128i v_px, uint32_t min_alpha, uint32_t max_alpha,
		uint8_t px[16], uint32_t& out_non_two, uint32_t& out_sum_alpha,
		uint32_t* pOut_sum_int, uint32_t* pOut_cnt_int)
	{
		BASIST_ASSERT(px != nullptr);
		BASIST_ASSERT((min_alpha <= max_alpha) && (max_alpha <= 255U));
		BASIST_ASSERT((pOut_sum_int == nullptr) == (pOut_cnt_int == nullptr));
		_mm_storeu_si128(reinterpret_cast<__m128i*>(px), v_px);
		const __m128i eq_min = _mm_cmpeq_epi8(v_px, _mm_set1_epi8((char)min_alpha));
		const __m128i eq_max = _mm_cmpeq_epi8(v_px, _mm_set1_epi8((char)max_alpha));
		const __m128i is_two = _mm_or_si128(eq_min, eq_max);
		const __m128i is_non_two = _mm_andnot_si128(is_two, _mm_set1_epi8(-1));
		out_non_two = (_mm_testz_si128(is_non_two, is_non_two) == 0) ? 1U : 0U;
		out_sum_alpha = eac_sum_u8_sse41(v_px);
		if (pOut_sum_int)
		{
			const __m128i is_ext = _mm_or_si128(_mm_cmpeq_epi8(v_px, _mm_setzero_si128()), _mm_cmpeq_epi8(v_px, _mm_set1_epi8(-1)));
			const __m128i m_int = _mm_andnot_si128(is_ext, _mm_set1_epi8(-1));
			*pOut_sum_int = eac_sum_u8_sse41(_mm_and_si128(v_px, m_int));
			*pOut_cnt_int = eac_sum_u8_sse41(_mm_and_si128(m_int, _mm_set1_epi8(1)));
		}
	}

	// Exact 7-threshold sorted-palette classifier: takes v_px_s8 = v_px ^ 0x80, returns sorted slot idx in [0..7].
	static BASISU_FORCE_INLINE __m128i eac_classify_slots_sse41(
		__m128i v_px_s8, int tbl, int mul, int base, __m128i& out_pal, __m128i& out_raw16, __m128i& out_smod16)
	{
		BASIST_ASSERT((tbl >= 0) && (tbl < 16));
		BASIST_ASSERT((mul >= 1) && (mul <= 15));
		BASIST_ASSERT((base >= 0) && (base <= 255));
		const __m128i v_zero = _mm_setzero_si128();
		const __m128i v_ff = _mm_set1_epi8(-1);
		const __m128i v_7f = _mm_set1_epi8(0x7F);

		const __m128i v_smod16 = _mm_load_si128(reinterpret_cast<const __m128i*>(s_eac_sorted_mod16[tbl]));
		const __m128i v_raw16 = _mm_add_epi16(_mm_set1_epi16((short)base), _mm_mullo_epi16(v_smod16, _mm_set1_epi16((short)mul)));
		const __m128i v_pal = _mm_packus_epi16(v_raw16, v_raw16);
		out_smod16 = v_smod16;
		out_raw16 = v_raw16;
		out_pal = v_pal;

		// floor((p[k] + p[k+1]) / 2) ^ 0x80 = avg_epu8(~p[k], ~p[k+1]) ^ 0x7F
		const __m128i v_not_pal = _mm_xor_si128(v_pal, v_ff);
		const __m128i v_t_inv = _mm_avg_epu8(v_not_pal, _mm_srli_si128(v_not_pal, 1));
		const __m128i v_t_s8 = _mm_xor_si128(v_t_inv, v_7f);

		const __m128i m0 = _mm_cmpgt_epi8(v_px_s8, _mm_shuffle_epi8(v_t_s8, v_zero));
		const __m128i m1 = _mm_cmpgt_epi8(v_px_s8, _mm_shuffle_epi8(v_t_s8, _mm_set1_epi8(1)));
		const __m128i m2 = _mm_cmpgt_epi8(v_px_s8, _mm_shuffle_epi8(v_t_s8, _mm_set1_epi8(2)));
		const __m128i m3 = _mm_cmpgt_epi8(v_px_s8, _mm_shuffle_epi8(v_t_s8, _mm_set1_epi8(3)));
		const __m128i m4 = _mm_cmpgt_epi8(v_px_s8, _mm_shuffle_epi8(v_t_s8, _mm_set1_epi8(4)));
		const __m128i m5 = _mm_cmpgt_epi8(v_px_s8, _mm_shuffle_epi8(v_t_s8, _mm_set1_epi8(5)));
		const __m128i m6 = _mm_cmpgt_epi8(v_px_s8, _mm_shuffle_epi8(v_t_s8, _mm_set1_epi8(6)));

		const __m128i s01 = _mm_add_epi8(m0, m1);
		const __m128i s23 = _mm_add_epi8(m2, m3);
		const __m128i s45 = _mm_add_epi8(m4, m5);
		const __m128i neg_idx = _mm_add_epi8(_mm_add_epi8(s01, s23), _mm_add_epi8(s45, m6));
		return _mm_sub_epi8(v_zero, neg_idx);
	}

	static BASISD_EAC_NOINLINE void eac_emit_winning_block_sse41(uint8_t* pDst, const uint8_t px[16], int base, int mul, int table)
	{
		BASIST_ASSERT(pDst != nullptr);
		BASIST_ASSERT(px != nullptr);
		BASIST_ASSERT((base >= 0) && (base <= 255));
		BASIST_ASSERT((mul >= 1) && (mul <= 15));
		BASIST_ASSERT((table >= 0) && (table < 16));
		BASIST_EAC_SIMD_DISPATCH_HOOK(cEACSimd_EmitWinning);
		const __m128i v_px = _mm_loadu_si128(reinterpret_cast<const __m128i*>(px));
		const __m128i v_px_s8 = _mm_xor_si128(v_px, _mm_set1_epi8(-128));
		__m128i v_pal, v_raw16, v_smod16;
		const __m128i idx = eac_classify_slots_sse41(v_px_s8, table, mul, base, v_pal, v_raw16, v_smod16);
		const __m128i slot_to_sel = _mm_setr_epi8(3, 2, 1, 0, 4, 5, 6, 7, 0, 0, 0, 0, 0, 0, 0, 0);
		const __m128i vsel = _mm_shuffle_epi8(slot_to_sel, idx);
		eac_write_raw_block(pDst, static_cast<uint8_t>(base), static_cast<uint8_t>(mul), static_cast<uint8_t>(table), eac_pack48_colmajor_sse41(vsel));
	}

	static BASISD_EAC_NOINLINE void eac_eval_batch_sq_err_sse41(
		const uint8_t px[16], uint32_t min_a, uint32_t max_a,
		const eac_cand* cands, uint32_t n_cands,
		uint32_t& best_sse, int& best_tbl, int& best_mul, int& best_base)
	{
		BASIST_ASSERT(px != nullptr);
		BASIST_ASSERT((min_a <= max_a) && (max_a <= 255U));
		BASIST_ASSERT((cands != nullptr) && (n_cands > 0U));
		BASIST_ASSERT((best_tbl >= 0) && (best_tbl < 16));
		BASIST_ASSERT((best_mul >= 1) && (best_mul <= 15));
		BASIST_ASSERT((best_base >= 0) && (best_base <= 255));
		BASIST_EAC_SIMD_DISPATCH_HOOK(cEACSimd_EvalBatchSSE);
		const __m128i v_zero = _mm_setzero_si128();
		const __m128i v_px = _mm_loadu_si128(reinterpret_cast<const __m128i*>(px));
		const __m128i v_px_s8 = _mm_xor_si128(v_px, _mm_set1_epi8(-128));
		const __m128i v_px_lo = _mm_cvtepu8_epi16(v_px);
		const __m128i v_px_hi = _mm_unpackhi_epi8(v_px, v_zero);

		uint32_t cur_best = best_sse;
		int win_tbl = best_tbl, win_mul = best_mul, win_base = best_base;

		for (uint32_t ci = 0; ci < n_cands; ci++)
		{
			const int tbl = cands[ci].tbl;
			const int mul = cands[ci].mul;
			const int base = cands[ci].base;
			BASIST_ASSERT((tbl >= 0) && (tbl < 16));
			BASIST_ASSERT((mul >= 1) && (mul <= 15));
			BASIST_ASSERT((base >= 0) && (base <= 255));
			const int8_t* smod = s_eac_sorted_mod[tbl];
			const int p0i = clamp255(base + mul * (int)smod[0]);
			const int p7i = clamp255(base + mul * (int)smod[7]);

			if (eac_lb_reject(min_a, max_a, p0i, p7i, cur_best))
				continue;

			__m128i v_pal, v_raw16, v_smod16;
			const __m128i idx = eac_classify_slots_sse41(v_px_s8, tbl, mul, base, v_pal, v_raw16, v_smod16);
			const __m128i v_pv = _mm_shuffle_epi8(v_pal, idx);

			const __m128i diff_lo = _mm_sub_epi16(v_px_lo, _mm_cvtepu8_epi16(v_pv));
			const __m128i diff_hi = _mm_sub_epi16(v_px_hi, _mm_unpackhi_epi8(v_pv, v_zero));
			const __m128i sq = _mm_add_epi32(_mm_madd_epi16(diff_lo, diff_lo), _mm_madd_epi16(diff_hi, diff_hi));
			const uint32_t sse = (uint32_t)eac_hsum_i32_sse41(sq);

			if (sse < cur_best)
			{
				cur_best = sse;
				win_tbl = tbl;
				win_mul = mul;
				win_base = base;
				if (cur_best == 0)
					break;
			}
		}

		best_sse = cur_best;
		best_tbl = win_tbl;
		best_mul = win_mul;
		best_base = win_base;
	}

	static BASISD_EAC_NOINLINE void eac_eval_batch_ls_sse41(
		const uint8_t px[16], uint32_t min_a, uint32_t max_a,
		const eac_cand* cands, uint32_t n_cands,
		uint32_t* out_sse, uint8_t* out_ls_base, uint32_t lb_mult,
		uint32_t& best_sse, int& best_tbl, int& best_mul, int& best_base, int& best_ls_base)
	{
		BASIST_ASSERT(px != nullptr);
		BASIST_ASSERT((min_a <= max_a) && (max_a <= 255U));
		BASIST_ASSERT((cands != nullptr) && (n_cands > 0U));
		BASIST_ASSERT((best_tbl >= 0) && (best_tbl < 16));
		BASIST_ASSERT((best_mul >= 1) && (best_mul <= 15));
		BASIST_ASSERT((best_base >= 0) && (best_base <= 255));
		BASIST_ASSERT((best_ls_base >= 0) && (best_ls_base <= 255));
		BASIST_EAC_SIMD_DISPATCH_HOOK(cEACSimd_EvalBatchLS);
		const __m128i v_zero = _mm_setzero_si128();
		const __m128i v_ff = _mm_set1_epi8(-1);
		const __m128i v_px = _mm_loadu_si128(reinterpret_cast<const __m128i*>(px));
		const __m128i v_px_s8 = _mm_xor_si128(v_px, _mm_set1_epi8(-128));
		const __m128i v_px_lo = _mm_cvtepu8_epi16(v_px);
		const __m128i v_px_hi = _mm_unpackhi_epi8(v_px, v_zero);
		const int sum_px = (int)eac_sum_u8_sse41(v_px);

		uint32_t cur_best = best_sse;
		int win_tbl = best_tbl, win_mul = best_mul, win_base = best_base, win_ls = best_ls_base;

		for (uint32_t ci = 0; ci < n_cands; ci++)
		{
			const int tbl = cands[ci].tbl;
			const int mul = cands[ci].mul;
			const int base = cands[ci].base;
			BASIST_ASSERT((tbl >= 0) && (tbl < 16));
			BASIST_ASSERT((mul >= 1) && (mul <= 15));
			BASIST_ASSERT((base >= 0) && (base <= 255));
			const int8_t* smod = s_eac_sorted_mod[tbl];
			const int r0 = base + mul * (int)smod[0];
			const int r7 = base + mul * (int)smod[7];
			const int p0i = clamp255(r0);
			const int p7i = clamp255(r7);

			if (lb_mult > 0 && cur_best < (UINT32_MAX >> 3) && eac_lb_reject(min_a, max_a, p0i, p7i, cur_best * lb_mult))
			{
				if (out_sse) out_sse[ci] = UINT32_MAX;
				if (out_ls_base) out_ls_base[ci] = static_cast<uint8_t>(base);
				continue;
			}

			__m128i v_pal, v_raw16, v_smod16;
			const __m128i idx = eac_classify_slots_sse41(v_px_s8, tbl, mul, base, v_pal, v_raw16, v_smod16);
			const __m128i v_pv = _mm_shuffle_epi8(v_pal, idx);

			const __m128i diff_lo = _mm_sub_epi16(v_px_lo, _mm_cvtepu8_epi16(v_pv));
			const __m128i diff_hi = _mm_sub_epi16(v_px_hi, _mm_unpackhi_epi8(v_pv, v_zero));
			const __m128i sq = _mm_add_epi32(_mm_madd_epi16(diff_lo, diff_lo), _mm_madd_epi16(diff_hi, diff_hi));
			const uint32_t sse = (uint32_t)eac_hsum_i32_sse41(sq);

			int ls_b = base;
			if (r0 >= 0 && r7 <= 255)
			{
				const int sum_d = sum_px - (int)eac_sum_u8_sse41(v_pv);
				ls_b = eac_ls_base_shift16(base, sum_d);
			}
			else
			{
				__m128i mask_u = v_ff;
				if (r0 < 0)
					mask_u = _mm_andnot_si128(_mm_cmpeq_epi8(v_pv, v_zero), mask_u);
				if (r7 > 255)
					mask_u = _mm_andnot_si128(_mm_cmpeq_epi8(v_pv, v_ff), mask_u);
				const int cnt_u = (int)eac_sum_u8_sse41(_mm_and_si128(mask_u, _mm_set1_epi8(1)));
				if (cnt_u > 0)
				{
					const int sum_d = (int)eac_sum_u8_sse41(_mm_and_si128(v_px, mask_u)) - (int)eac_sum_u8_sse41(_mm_and_si128(v_pv, mask_u));
					ls_b = eac_ls_base_delta(base, sum_d, cnt_u);
				}
			}

			if (out_sse) out_sse[ci] = sse;
			if (out_ls_base) out_ls_base[ci] = static_cast<uint8_t>(ls_b);

			if (sse < cur_best)
			{
				cur_best = sse;
				win_tbl = tbl;
				win_mul = mul;
				win_base = base;
				win_ls = ls_b;
				if (cur_best == 0)
				{
					eac_fill_early_exit(out_sse, out_ls_base, cands, ci + 1, n_cands);
					break;
				}
			}
		}

		best_sse = cur_best;
		best_tbl = win_tbl;
		best_mul = win_mul;
		best_base = win_base;
		best_ls_base = win_ls;
	}

	static BASISD_EAC_NOINLINE uint32_t eac_eval_16_joint_ls_sse41(const uint8_t px[16], int table, int mul, int base, int& out_base, int& out_mul)
	{
		BASIST_ASSERT(px != nullptr);
		BASIST_ASSERT((table >= 0) && (table < 16));
		BASIST_ASSERT((mul >= 1) && (mul <= 15));
		BASIST_ASSERT((base >= 0) && (base <= 255));
		BASIST_EAC_SIMD_DISPATCH_HOOK(cEACSimd_EvalJointLS);
		const __m128i v_zero = _mm_setzero_si128();
		const __m128i v_px = _mm_loadu_si128(reinterpret_cast<const __m128i*>(px));
		const __m128i v_px_s8 = _mm_xor_si128(v_px, _mm_set1_epi8(-128));
		__m128i v_pal, v_raw16, v_smod16;
		const __m128i idx = eac_classify_slots_sse41(v_px_s8, table, mul, base, v_pal, v_raw16, v_smod16);
		const __m128i v_pv = _mm_shuffle_epi8(v_pal, idx);

		const __m128i diff_lo = _mm_sub_epi16(_mm_cvtepu8_epi16(v_px), _mm_cvtepu8_epi16(v_pv));
		const __m128i diff_hi = _mm_sub_epi16(_mm_unpackhi_epi8(v_px, v_zero), _mm_unpackhi_epi8(v_pv, v_zero));
		const uint32_t sse = (uint32_t)eac_hsum_i32_sse41(_mm_add_epi32(_mm_madd_epi16(diff_lo, diff_lo), _mm_madd_epi16(diff_hi, diff_hi)));

		const __m128i v_uncl16 = _mm_and_si128(_mm_cmpgt_epi16(v_raw16, _mm_set1_epi16(-1)), _mm_cmplt_epi16(v_raw16, _mm_set1_epi16(256)));
		const __m128i v_uncl_lut = _mm_packs_epi16(v_uncl16, v_uncl16);
		const __m128i v_uncl = _mm_shuffle_epi8(v_uncl_lut, idx);
		const int s1 = (int)eac_sum_u8_sse41(_mm_and_si128(v_uncl, _mm_set1_epi8(1)));

		if (s1 > 0)
		{
			const __m128i v_smod8 = _mm_packs_epi16(v_smod16, v_smod16);
			const __m128i v_m = _mm_and_si128(_mm_shuffle_epi8(v_smod8, idx), v_uncl);
			const __m128i v_m_lo = _mm_cvtepi8_epi16(v_m);
			const __m128i v_m_hi = _mm_cvtepi8_epi16(_mm_srli_si128(v_m, 8));
			const __m128i v_a_m = _mm_and_si128(v_px, v_uncl);
			const __m128i v_a_lo = _mm_cvtepu8_epi16(v_a_m);
			const __m128i v_a_hi = _mm_unpackhi_epi8(v_a_m, v_zero);

			const int sm = eac_hsum_i32_sse41(_mm_madd_epi16(_mm_add_epi16(v_m_lo, v_m_hi), _mm_set1_epi16(1)));
			const int smm = eac_hsum_i32_sse41(_mm_add_epi32(_mm_madd_epi16(v_m_lo, v_m_lo), _mm_madd_epi16(v_m_hi, v_m_hi)));
			const int sa = (int)eac_sum_u8_sse41(v_a_m);
			const int sma = eac_hsum_i32_sse41(_mm_add_epi32(_mm_madd_epi16(v_m_lo, v_a_lo), _mm_madd_epi16(v_m_hi, v_a_hi)));

			eac_solve_joint_ls_2x2(s1, sm, smm, sa, sma, mul, out_base, out_mul);
		}
		else
		{
			out_base = base;
			out_mul = mul;
		}
		BASIST_ASSERT((out_base >= 0) && (out_base <= 255));
		BASIST_ASSERT((out_mul >= 1) && (out_mul <= 15));
		return sse;
	}

#endif // BASISD_TRANSCODER_WASM_SIMD
