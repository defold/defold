// basisu_eac_neon.inl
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
// 100% first-party, 100% bit-exact baseline ARMv8-A AArch64 NEON kernels for pack_eac()
// and pack_eac_high_quality() (zero vdotq, zero vld4q, zero floating-point).
// Included ONCE from basisu_transcoder.cpp inside namespace basist under
// #if BASISD_TRANSCODER_SIMD && !BASISD_IS_BIG_ENDIAN && BASISD_TRANSCODER_NEON.

	static BASISU_FORCE_INLINE uint8x16_t eac_load_16_neon(const uint8_t* pPixels, uint32_t stride)
	{
		BASIST_ASSERT(pPixels != nullptr);
		BASIST_ASSERT(stride >= 1U);
		if (stride == 1U)
			return vld1q_u8(pPixels);
		if (stride == 4U)
		{
			// Safe in-bounds loads strictly within pPixels[0..60] (never over-reads past &px[15].a)
			// and avoids vld4q_u8 (prevents MSVC 19.52 ARM64 C1001 ICE).
			const uint8x16_t v0 = vld1q_u8(pPixels + 0);
			const uint8x16_t v1 = vld1q_u8(pPixels + 16);
			const uint8x16_t v2 = vld1q_u8(pPixels + 32);
			const uint8x16_t v3 = vld1q_u8(pPixels + 45);
			const uint8x16_t v3s = vextq_u8(v3, v3, 3);
			return vuzp1q_u8(vuzp1q_u8(v0, v1), vuzp1q_u8(v2, v3s));
		}
		alignas(16) uint8_t tmp[16];
		for (uint32_t i = 0; i < 16U; i++)
			tmp[i] = pPixels[(size_t)i * (size_t)stride];
		return vld1q_u8(tmp);
	}

	static BASISU_FORCE_INLINE void eac_minmax_u8_neon(uint8x16_t v, uint32_t& out_min, uint32_t& out_max)
	{
		out_min = (uint32_t)vminvq_u8(v);
		out_max = (uint32_t)vmaxvq_u8(v);
	}

	// Packs 16 row-major 3-bit EAC selectors (each lane in [0..7]) into the 48-bit column-major MSB-first payload.
	static BASISU_FORCE_INLINE uint64_t eac_pack48_colmajor_neon(uint8x16_t vsel_rm)
	{
		static const uint8_t s_trans[16] = { 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15 };
		const uint8x16_t c = vqtbl1q_u8(vsel_rm, vld1q_u8(s_trans));
		const uint16x8_t c16 = vreinterpretq_u16_u8(c);
		const uint16x8_t p16 = vsraq_n_u16(vshlq_n_u16(vandq_u16(c16, vdupq_n_u16(0x0007U)), 3), c16, 8);
		const uint32x4_t p32_in = vreinterpretq_u32_u16(p16);
		const uint32x4_t p32 = vsraq_n_u32(vshlq_n_u32(vandq_u32(p32_in, vdupq_n_u32(0x0000003FU)), 6), p32_in, 16);
		const uint64x2_t p64_in = vreinterpretq_u64_u32(p32);
		const uint64x2_t p64 = vsraq_n_u64(vshlq_n_u64(vandq_u64(p64_in, vdupq_n_u64(0x00000FFFULL)), 12), p64_in, 32);
		const uint32x4_t p64_u32 = vreinterpretq_u32_u64(p64);
		return ((uint64_t)vgetq_lane_u32(p64_u32, 0) << 24) | (uint64_t)vgetq_lane_u32(p64_u32, 2);
	}

	static BASISU_FORCE_INLINE void eac_pack_range5_vec_neon(uint8_t* pDst, uint8x16_t v_px, uint32_t max_alpha)
	{
		BASIST_ASSERT(pDst != nullptr);
		BASIST_ASSERT((max_alpha >= 1U) && (max_alpha <= 255U));
		static const uint8_t s_lut[16] = { 2, 1, 0, 4, 5, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
		const int base = clamp255((int)max_alpha - 2);
		const uint8_t base_m3 = static_cast<uint8_t>(base - 3);
		const uint8x16_t idx = vsubq_u8(v_px, vdupq_n_u8(base_m3));
		const uint8x16_t vsel = vqtbl1q_u8(vld1q_u8(s_lut), idx);
		eac_write_raw_block(pDst, static_cast<uint8_t>(base), 1, 13, eac_pack48_colmajor_neon(vsel));
	}

	static BASISU_FORCE_INLINE void eac_emit_two_value_block_neon(
		uint8_t* pDst, const uint8_t px[16], uint32_t min_a,
		uint8_t base, uint8_t mul, uint8_t table, uint8_t sel_lo, uint8_t sel_hi)
	{
		BASIST_ASSERT(pDst != nullptr);
		BASIST_ASSERT(px != nullptr);
		BASIST_ASSERT(min_a <= 255U);
		BASIST_ASSERT((mul >= 1U) && (mul <= 15U));
		BASIST_ASSERT(table < 16U);
		BASIST_ASSERT((sel_lo < 8U) && (sel_hi < 8U));
		const uint8x16_t v_px = vld1q_u8(px);
		const uint8x16_t eq_min = vceqq_u8(v_px, vdupq_n_u8(static_cast<uint8_t>(min_a)));
		const uint8x16_t vsel = vbslq_u8(eq_min, vdupq_n_u8(sel_lo), vdupq_n_u8(sel_hi));
		eac_write_raw_block(pDst, base, mul, table, eac_pack48_colmajor_neon(vsel));
	}

	static BASISU_FORCE_INLINE void eac_gather_stats_neon(
		uint8x16_t v_px, uint32_t min_alpha, uint32_t max_alpha,
		uint8_t px[16], uint32_t& out_non_two, uint32_t& out_sum_alpha,
		uint32_t* pOut_sum_int, uint32_t* pOut_cnt_int)
	{
		BASIST_ASSERT(px != nullptr);
		BASIST_ASSERT((min_alpha <= max_alpha) && (max_alpha <= 255U));
		BASIST_ASSERT((pOut_sum_int == nullptr) == (pOut_cnt_int == nullptr));
		vst1q_u8(px, v_px);
		const uint8x16_t eq_min = vceqq_u8(v_px, vdupq_n_u8(static_cast<uint8_t>(min_alpha)));
		const uint8x16_t eq_max = vceqq_u8(v_px, vdupq_n_u8(static_cast<uint8_t>(max_alpha)));
		const uint8x16_t non_two = vmvnq_u8(vorrq_u8(eq_min, eq_max));
		out_non_two = (vmaxvq_u32(vreinterpretq_u32_u8(non_two)) != 0) ? 1U : 0U;
		out_sum_alpha = (uint32_t)vaddlvq_u8(v_px);
		if (pOut_sum_int)
		{
			const uint8x16_t m_int = vandq_u8(vcgtq_u8(v_px, vdupq_n_u8(0)), vcltq_u8(v_px, vdupq_n_u8(255)));
			*pOut_sum_int = (uint32_t)vaddlvq_u8(vandq_u8(v_px, m_int));
			*pOut_cnt_int = (uint32_t)vaddlvq_u8(vshrq_n_u8(m_int, 7));
		}
	}

	// Exact 7-threshold sorted-palette classifier: returns sorted slot idx in [0..7] for all 16 pixels.
	static BASISU_FORCE_INLINE uint8x16_t eac_classify_slots_neon(
		uint8x16_t v_px, int tbl, int mul, int base, uint8x16_t& out_pal, int16x8_t& out_raw16, int16x8_t& out_smod16)
	{
		BASIST_ASSERT((tbl >= 0) && (tbl < 16));
		BASIST_ASSERT((mul >= 1) && (mul <= 15));
		BASIST_ASSERT((base >= 0) && (base <= 255));
		const int16x8_t v_smod16 = vld1q_s16(s_eac_sorted_mod16[tbl]);
		const int16x8_t v_raw16 = vmlaq_n_s16(vdupq_n_s16(static_cast<int16_t>(base)), v_smod16, static_cast<int16_t>(mul));
		const uint8x8_t v_pal8 = vqmovun_s16(v_raw16);
		const uint8x16_t v_pal = vcombine_u8(v_pal8, v_pal8);
		out_smod16 = v_smod16;
		out_raw16 = v_raw16;
		out_pal = v_pal;

		// Exact floor((p[k] + p[k+1]) / 2) in 2 instructions.
		const uint8x8_t v_t8 = vhadd_u8(v_pal8, vext_u8(v_pal8, v_pal8, 1));

		const uint8x16_t m0 = vcgtq_u8(v_px, vdupq_lane_u8(v_t8, 0));
		const uint8x16_t m1 = vcgtq_u8(v_px, vdupq_lane_u8(v_t8, 1));
		const uint8x16_t m2 = vcgtq_u8(v_px, vdupq_lane_u8(v_t8, 2));
		const uint8x16_t m3 = vcgtq_u8(v_px, vdupq_lane_u8(v_t8, 3));
		const uint8x16_t m4 = vcgtq_u8(v_px, vdupq_lane_u8(v_t8, 4));
		const uint8x16_t m5 = vcgtq_u8(v_px, vdupq_lane_u8(v_t8, 5));
		const uint8x16_t m6 = vcgtq_u8(v_px, vdupq_lane_u8(v_t8, 6));

		const uint8x16_t s01 = vaddq_u8(m0, m1);
		const uint8x16_t s23 = vaddq_u8(m2, m3);
		const uint8x16_t s45 = vaddq_u8(m4, m5);
		const uint8x16_t neg_idx = vaddq_u8(vaddq_u8(s01, s23), vaddq_u8(s45, m6));
		return vreinterpretq_u8_s8(vnegq_s8(vreinterpretq_s8_u8(neg_idx)));
	}

	static BASISU_FORCE_INLINE uint32_t eac_sq_err_u8_neon(uint8x16_t v_px, uint8x16_t v_pv)
	{
		const uint8x16_t ad = vabdq_u8(v_px, v_pv);
		const uint16x8_t sq_lo = vmull_u8(vget_low_u8(ad), vget_low_u8(ad));
		const uint16x8_t sq_hi = vmull_high_u8(ad, ad);
		return vaddvq_u32(vaddq_u32(vpaddlq_u16(sq_lo), vpaddlq_u16(sq_hi)));
	}

	static BASISD_EAC_NOINLINE void eac_emit_winning_block_neon(uint8_t* pDst, const uint8_t px[16], int base, int mul, int table)
	{
		BASIST_ASSERT(pDst != nullptr);
		BASIST_ASSERT(px != nullptr);
		BASIST_ASSERT((base >= 0) && (base <= 255));
		BASIST_ASSERT((mul >= 1) && (mul <= 15));
		BASIST_ASSERT((table >= 0) && (table < 16));
		BASIST_EAC_SIMD_DISPATCH_HOOK(cEACSimd_EmitWinning);
		static const uint8_t s_slot_to_sel[16] = { 3, 2, 1, 0, 4, 5, 6, 7, 0, 0, 0, 0, 0, 0, 0, 0 };
		const uint8x16_t v_px = vld1q_u8(px);
		uint8x16_t v_pal;
		int16x8_t v_raw16, v_smod16;
		const uint8x16_t idx = eac_classify_slots_neon(v_px, table, mul, base, v_pal, v_raw16, v_smod16);
		const uint8x16_t vsel = vqtbl1q_u8(vld1q_u8(s_slot_to_sel), idx);
		eac_write_raw_block(pDst, static_cast<uint8_t>(base), static_cast<uint8_t>(mul), static_cast<uint8_t>(table), eac_pack48_colmajor_neon(vsel));
	}

	static BASISD_EAC_NOINLINE void eac_eval_batch_sq_err_neon(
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
		const uint8x16_t v_px = vld1q_u8(px);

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

			uint8x16_t v_pal;
			int16x8_t v_raw16, v_smod16;
			const uint8x16_t idx = eac_classify_slots_neon(v_px, tbl, mul, base, v_pal, v_raw16, v_smod16);
			const uint8x16_t v_pv = vqtbl1q_u8(v_pal, idx);
			const uint32_t sse = eac_sq_err_u8_neon(v_px, v_pv);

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

	static BASISD_EAC_NOINLINE void eac_eval_batch_ls_neon(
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
		const uint8x16_t v_px = vld1q_u8(px);
		const int sum_px = (int)vaddlvq_u8(v_px);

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

			uint8x16_t v_pal;
			int16x8_t v_raw16, v_smod16;
			const uint8x16_t idx = eac_classify_slots_neon(v_px, tbl, mul, base, v_pal, v_raw16, v_smod16);
			const uint8x16_t v_pv = vqtbl1q_u8(v_pal, idx);
			const uint32_t sse = eac_sq_err_u8_neon(v_px, v_pv);

			int ls_b = base;
			if (r0 >= 0 && r7 <= 255)
			{
				const int sum_d = sum_px - (int)vaddlvq_u8(v_pv);
				ls_b = eac_ls_base_shift16(base, sum_d);
			}
			else
			{
				uint8x16_t mask_u = vdupq_n_u8(0xFF);
				if (r0 < 0)
					mask_u = vandq_u8(mask_u, vcgtq_u8(v_pv, vdupq_n_u8(0)));
				if (r7 > 255)
					mask_u = vandq_u8(mask_u, vcltq_u8(v_pv, vdupq_n_u8(255)));
				const int cnt_u = (int)vaddlvq_u8(vshrq_n_u8(mask_u, 7));
				if (cnt_u > 0)
				{
					const int sum_d = (int)vaddlvq_u8(vandq_u8(v_px, mask_u)) - (int)vaddlvq_u8(vandq_u8(v_pv, mask_u));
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

	static BASISD_EAC_NOINLINE uint32_t eac_eval_16_joint_ls_neon(const uint8_t px[16], int table, int mul, int base, int& out_base, int& out_mul)
	{
		BASIST_ASSERT(px != nullptr);
		BASIST_ASSERT((table >= 0) && (table < 16));
		BASIST_ASSERT((mul >= 1) && (mul <= 15));
		BASIST_ASSERT((base >= 0) && (base <= 255));
		BASIST_EAC_SIMD_DISPATCH_HOOK(cEACSimd_EvalJointLS);
		const uint8x16_t v_px = vld1q_u8(px);
		uint8x16_t v_pal;
		int16x8_t v_raw16, v_smod16;
		const uint8x16_t idx = eac_classify_slots_neon(v_px, table, mul, base, v_pal, v_raw16, v_smod16);
		const uint8x16_t v_pv = vqtbl1q_u8(v_pal, idx);
		const uint32_t sse = eac_sq_err_u8_neon(v_px, v_pv);

		const uint16x8_t v_uncl16 = vandq_u16(vcgeq_s16(v_raw16, vdupq_n_s16(0)), vcleq_s16(v_raw16, vdupq_n_s16(255)));
		const uint8x8_t v_uncl8 = vmovn_u16(v_uncl16);
		const uint8x16_t v_uncl_lut = vcombine_u8(v_uncl8, v_uncl8);
		const uint8x16_t v_uncl = vqtbl1q_u8(v_uncl_lut, idx);
		const int s1 = (int)vaddlvq_u8(vshrq_n_u8(v_uncl, 7));

		if (s1 > 0)
		{
			const int8x8_t v_smod8 = vmovn_s16(v_smod16);
			const uint8x16_t v_smod_lut = vreinterpretq_u8_s8(vcombine_s8(v_smod8, v_smod8));
			const int8x16_t v_m = vreinterpretq_s8_u8(vandq_u8(vqtbl1q_u8(v_smod_lut, idx), v_uncl));
			const uint8x16_t v_a_m = vandq_u8(v_px, v_uncl);

			const int sm = (int)vaddlvq_s8(v_m);
			const int16x8_t mm_lo = vmull_s8(vget_low_s8(v_m), vget_low_s8(v_m));
			const int16x8_t mm_hi = vmull_high_s8(v_m, v_m);
			const int smm = (int)vaddlvq_s16(vaddq_s16(mm_lo, mm_hi));
			const int sa = (int)vaddlvq_u8(v_a_m);

			const int16x8_t v_m_lo = vmovl_s8(vget_low_s8(v_m));
			const int16x8_t v_m_hi = vmovl_high_s8(v_m);
			const int16x8_t v_a_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(v_a_m)));
			const int16x8_t v_a_hi = vreinterpretq_s16_u16(vmovl_high_u8(v_a_m));
			int32x4_t p_ma = vmull_s16(vget_low_s16(v_m_lo), vget_low_s16(v_a_lo));
			p_ma = vmlal_high_s16(p_ma, v_m_lo, v_a_lo);
			p_ma = vmlal_s16(p_ma, vget_low_s16(v_m_hi), vget_low_s16(v_a_hi));
			p_ma = vmlal_high_s16(p_ma, v_m_hi, v_a_hi);
			const int sma = vaddvq_s32(p_ma);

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
