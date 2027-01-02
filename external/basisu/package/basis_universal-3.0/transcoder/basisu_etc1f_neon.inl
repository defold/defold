// basisu_etc1f_neon.inl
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
// 100% first-party, 100% bit-exact baseline AArch64 NEON kernels for Z_231_T8 etc1f
// (pack_etc1, pack_etc1_grayscale, pack_etc1_solid, pack_etc1_solid_subblocks,
// pack_etc1_grayscale_solid_subblocks). Zero dotprod (vdotq) / ARMv8.2-only instructions.
// Included ONCE from basisu_transcoder.cpp inside namespace basist::etc1f under
// #if BASISD_TRANSCODER_NEON && !BASISD_IS_BIG_ENDIAN.

	// Converts row-pair sums p_lo = [Q00_r0, Q01_r0, Q00_r1, Q01_r1] and
	// p_hi = [Q10_r2, Q11_r2, Q10_r3, Q11_r3] into [LEFT, RIGHT, TOP, BOT].
	static BASISU_FORCE_INLINE uint32x4_t etc1f_quad_to_hv_u32_neon(uint32x4_t p_lo, uint32x4_t p_hi)
	{
		const uint32x4_t q = vaddq_u32(
			vcombine_u32(vget_low_u32(p_lo), vget_low_u32(p_hi)),
			vcombine_u32(vget_high_u32(p_lo), vget_high_u32(p_hi)));
		// q = [Q00, Q01, Q10, Q11]
		const uint32x2_t lr = vadd_u32(vget_low_u32(q), vget_high_u32(q));   // [Q00+Q10, Q01+Q11]
		const uint32x2_t tb = vpadd_u32(vget_low_u32(q), vget_high_u32(q));  // [Q00+Q01, Q10+Q11]
		return vcombine_u32(lr, tb);
	}

	// Splits 16 row-major bytes into subblock 0 (8 bytes) and subblock 1 (8 bytes) according to flip:
	// flip=1 -> s0=[0,1,2,3,4,5,6,7], s1=[8,9,10,11,12,13,14,15]
	// flip=0 -> s0=[0,1,4,5,8,9,12,13], s1=[2,3,6,7,10,11,14,15]
	static BASISU_FORCE_INLINE void etc1f_split_subblocks_u8_neon(uint8x16_t v, uint32_t flip, uint8x8_t& out_s0, uint8x8_t& out_s1)
	{
		if (flip)
		{
			out_s0 = vget_low_u8(v);
			out_s1 = vget_high_u8(v);
		}
		else
		{
			const uint16x8_t v16 = vreinterpretq_u16_u8(v);
			out_s0 = vreinterpret_u8_u16(vuzp1_u16(vget_low_u16(v16), vget_high_u16(v16)));
			out_s1 = vreinterpret_u8_u16(vuzp2_u16(vget_low_u16(v16), vget_high_u16(v16)));
		}
	}

	// Exact 4-lane IEEE-754 binary32 fast_stddev_bucket: div -> mul(9.0f) -> ceil -> trunc_i32 -> -1 -> clamp(0, 7).
	static BASISU_FORCE_INLINE int32x4_t etc1f_stddev_buckets4_neon(float32x4_t v_sdy, int32x4_t v_hs_i32)
	{
		const float32x4_t v_hs = vcvtq_f32_s32(vmaxq_s32(v_hs_i32, vdupq_n_s32(1)));
		const float32x4_t v_scaled = vmulq_f32(vdivq_f32(v_sdy, v_hs), vdupq_n_f32(9.0f));
		const int32x4_t v_sd = vsubq_s32(vcvtq_s32_f32(vrndpq_f32(v_scaled)), vdupq_n_s32(1));
		return vminq_s32(vmaxq_s32(v_sd, vdupq_n_s32(0)), vdupq_n_s32(7));
	}

	// Computes 16-pixel ETC1 l/h bitmasks from row-major 16-byte masks (0x00 / 0xFF) and stores pBlock[4..7].
	static BASISU_FORCE_INLINE void etc1f_transpose_and_store_sels_neon(uint8_t* pBlock, uint8x16_t m0, uint8x16_t m1, uint8x16_t m2)
	{
		static const uint8_t s_trans[16] = { 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15 };
		static const uint8_t s_bits[16] = { 1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128 };
		const uint8x16_t k_trans = vld1q_u8(s_trans);
		const uint8x16_t k_bits = vld1q_u8(s_bits);

		const uint8x16_t h_a = vandq_u8(vqtbl1q_u8(m1, k_trans), k_bits);
		const uint8x16_t l_a = vandq_u8(vqtbl1q_u8(vceqq_u8(m0, m2), k_trans), k_bits);

		const uint8x16_t p1 = vpaddq_u8(h_a, l_a);
		const uint8x16_t p2 = vpaddq_u8(p1, p1);
		const uint8x16_t p3 = vpaddq_u8(p2, p2);
		// p3 bytes [0..3] = [h_lo, h_hi, l_lo, l_hi]; vrev16q_u8 -> [h_hi, h_lo, l_hi, l_lo].
		const uint32_t hl = vgetq_lane_u32(vreinterpretq_u32_u8(vrev16q_u8(p3)), 0);
		memcpy(pBlock + 4, &hl, 4);
	}

	// Branchless 8-lane correlated RGB555 rounding (100% bit-exact with scalar corr_round_555).
	static BASISU_FORCE_INLINE void etc1f_corr_round_555_neon(int R, int G, int B, int& qR, int& qG, int& qB)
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
		const uint64_t g01 = (uint64_t)g00 | ((uint64_t)g11 << 32);

		const int16x8_t vR = vreinterpretq_s16_u32(vdupq_n_u32(r01));
		const int16x8_t vG = vreinterpretq_s16_u64(vdupq_n_u64(g01));
		const int16x8_t vB = vcombine_s16(vdup_n_s16((int16_t)eB0), vdup_n_s16((int16_t)eB1));

		const int16x8_t dRG = vsubq_s16(vR, vG);
		const int16x8_t dGB = vsubq_s16(vG, vB);
		const int16x8_t dBR = vsubq_s16(vB, vR);
		int16x8_t vJ = vmulq_s16(dRG, dRG);
		vJ = vmlaq_s16(vJ, dGB, dGB);
		vJ = vmlaq_s16(vJ, dBR, dBR);

		static const uint16_t s_m[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
		const uint16x8_t key = vorrq_u16(vshlq_n_u16(vreinterpretq_u16_s16(vJ), 3), vld1q_u16(s_m));
		const uint32_t best_m = (uint32_t)(vminvq_u16(key) & 7U);

		qR = (best_m & 1U) ? rH : rL;
		qG = (best_m & 2U) ? gH : gL;
		qB = (best_m & 4U) ? bH : bL;
	}

	// Branchless 8-lane correlated RGB444 rounding (100% bit-exact with scalar corr_round_444).
	static BASISU_FORCE_INLINE void etc1f_corr_round_444_neon(int R, int G, int B, int& qR, int& qG, int& qB)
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
		const uint64_t g01 = (uint64_t)g00 | ((uint64_t)g11 << 32);

		const int16x8_t vR = vreinterpretq_s16_u32(vdupq_n_u32(r01));
		const int16x8_t vG = vreinterpretq_s16_u64(vdupq_n_u64(g01));
		const int16x8_t vB = vcombine_s16(vdup_n_s16((int16_t)eB0), vdup_n_s16((int16_t)eB1));

		const int16x8_t dRG = vsubq_s16(vR, vG);
		const int16x8_t dGB = vsubq_s16(vG, vB);
		const int16x8_t dBR = vsubq_s16(vB, vR);
		int16x8_t vJ = vmulq_s16(dRG, dRG);
		vJ = vmlaq_s16(vJ, dGB, dGB);
		vJ = vmlaq_s16(vJ, dBR, dBR);

		static const uint16_t s_m[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
		const uint16x8_t key = vorrq_u16(vshlq_n_u16(vreinterpretq_u16_s16(vJ), 3), vld1q_u16(s_m));
		const uint32_t best_m = (uint32_t)(vminvq_u16(key) & 7U);

		qR = (best_m & 1U) ? rH : rL;
		qG = (best_m & 2U) ? gH : gL;
		qB = (best_m & 4U) ? bH : bL;
	}

	// Branchless 8-lane luma-penalized correlated RGB555 rounding (4*J + S^2; 100% bit-exact with scalar corr_round_555_luma).
	static BASISU_FORCE_INLINE void etc1f_corr_round_555_luma_neon(int R, int G, int B, int& qR, int& qG, int& qB)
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
		const uint64_t g01 = (uint64_t)g00 | ((uint64_t)g11 << 32);

		const int16x8_t vR = vreinterpretq_s16_u32(vdupq_n_u32(r01));
		const int16x8_t vG = vreinterpretq_s16_u64(vdupq_n_u64(g01));
		const int16x8_t vB = vcombine_s16(vdup_n_s16((int16_t)eB0), vdup_n_s16((int16_t)eB1));

		const int16x8_t dRG = vsubq_s16(vR, vG);
		const int16x8_t dGB = vsubq_s16(vG, vB);
		const int16x8_t dBR = vsubq_s16(vB, vR);
		int16x8_t vJ = vmulq_s16(dRG, dRG);
		vJ = vmlaq_s16(vJ, dGB, dGB);
		vJ = vmlaq_s16(vJ, dBR, dBR);
		const int16x8_t vS = vaddq_s16(vaddq_s16(vR, vG), vB);
		const uint16x8_t vCost = vreinterpretq_u16_s16(vmlaq_s16(vshlq_n_s16(vJ, 2), vS, vS));

		static const uint16_t s_m[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
		// Max 4*J + S^2 = 2112 -> (2112 << 3) | 7 = 16903 <= 65535.
		const uint16x8_t key = vorrq_u16(vshlq_n_u16(vCost, 3), vld1q_u16(s_m));
		const uint32_t best_m = (uint32_t)(vminvq_u16(key) & 7U);

		qR = (best_m & 1U) ? rH : rL;
		qG = (best_m & 2U) ? gH : gL;
		qB = (best_m & 4U) ? bH : bL;
	}

	// Branchless 8-lane luma-penalized correlated RGB444 rounding (4*J + S^2; 100% bit-exact with scalar corr_round_444_luma).
	static BASISU_FORCE_INLINE void etc1f_corr_round_444_luma_neon(int R, int G, int B, int& qR, int& qG, int& qB)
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
		const uint64_t g01 = (uint64_t)g00 | ((uint64_t)g11 << 32);

		const int16x8_t vR = vreinterpretq_s16_u32(vdupq_n_u32(r01));
		const int16x8_t vG = vreinterpretq_s16_u64(vdupq_n_u64(g01));
		const int16x8_t vB = vcombine_s16(vdup_n_s16((int16_t)eB0), vdup_n_s16((int16_t)eB1));

		const int16x8_t dRG = vsubq_s16(vR, vG);
		const int16x8_t dGB = vsubq_s16(vG, vB);
		const int16x8_t dBR = vsubq_s16(vB, vR);
		int16x8_t vJ = vmulq_s16(dRG, dRG);
		vJ = vmlaq_s16(vJ, dGB, dGB);
		vJ = vmlaq_s16(vJ, dBR, dBR);
		const int16x8_t vS = vaddq_s16(vaddq_s16(vR, vG), vB);
		// Max cost = 9036 (fits in int16/uint16, but (9036 << 3) > 65535); find lowest lane index matching vminvq_u16.
		const uint16x8_t vCost = vreinterpretq_u16_s16(vmlaq_s16(vshlq_n_s16(vJ, 2), vS, vS));

		static const uint16_t s_m[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
		const uint16_t min_cost = vminvq_u16(vCost);
		const uint16x8_t eq = vceqq_u16(vCost, vdupq_n_u16(min_cost));
		const uint32_t best_m = (uint32_t)vminvq_u16(vbslq_u16(eq, vld1q_u16(s_m), vdupq_n_u16(8)));

		qR = (best_m & 1U) ? rH : rL;
		qG = (best_m & 2U) ? gH : gL;
		qB = (best_m & 4U) ? bH : bL;
	}

	// Helper: computes weighted RGB error (2*eR + 4*eG + eB) for 16 (mod, sel) entries as 2 x uint16x8.
	static BASISU_FORCE_INLINE void etc1f_solid_weighted_err16_neon(
		const uint8_t* pR, const uint8_t* pG, const uint8_t* pB,
		uint16x8_t& out_lo, uint16x8_t& out_hi)
	{
		const uint8x16_t r8 = vld1q_u8(pR);
		const uint8x16_t g8 = vld1q_u8(pG);
		const uint8x16_t b8 = vld1q_u8(pB);

		const uint16x8_t r_lo = vmovl_u8(vget_low_u8(r8));
		const uint16x8_t g_lo = vmovl_u8(vget_low_u8(g8));
		const uint16x8_t b_lo = vmovl_u8(vget_low_u8(b8));
		out_lo = vaddq_u16(vaddq_u16(vshlq_n_u16(r_lo, 1), vshlq_n_u16(g_lo, 2)), b_lo);

		const uint16x8_t r_hi = vmovl_high_u8(r8);
		const uint16x8_t g_hi = vmovl_high_u8(g8);
		const uint16x8_t b_hi = vmovl_high_u8(b8);
		out_hi = vaddq_u16(vaddq_u16(vshlq_n_u16(r_hi, 1), vshlq_n_u16(g_hi, 2)), b_hi);
	}

	static BASISD_ETC1F_NOINLINE void pack_etc1_solid_search_neon(uint8_t* pBlock, uint32_t r8, uint32_t g8, uint32_t b8, uint32_t rgb_key, pack_etc1_etc2_state& state)
	{
		BASIST_ETC1F_SIMD_DISPATCH_HOOK(cETC1FSimd_PackETC1Solid);

		uint16x8_t err5_lo, err5_hi, err4_lo, err4_hi;
		etc1f_solid_weighted_err16_neon(&g_solid8_5_err[r8][0][0], &g_solid8_5_err[g8][0][0], &g_solid8_5_err[b8][0][0], err5_lo, err5_hi);
		etc1f_solid_weighted_err16_neon(&g_solid8_4_err[r8][0][0], &g_solid8_4_err[g8][0][0], &g_solid8_4_err[b8][0][0], err4_lo, err4_hi);

		static const uint16_t s_k5_lo[8] = { 0, 2, 4, 6, 8, 10, 12, 14 };
		static const uint16_t s_k5_hi[8] = { 16, 18, 20, 22, 24, 26, 28, 30 };
		static const uint16_t s_k4_lo[8] = { 1, 3, 5, 7, 9, 11, 13, 15 };
		static const uint16_t s_k4_hi[8] = { 17, 19, 21, 23, 25, 27, 29, 31 };

		const uint16x8_t k5_lo = vorrq_u16(vshlq_n_u16(err5_lo, 5), vld1q_u16(s_k5_lo));
		const uint16x8_t k5_hi = vorrq_u16(vshlq_n_u16(err5_hi, 5), vld1q_u16(s_k5_hi));
		const uint16x8_t k4_lo = vorrq_u16(vshlq_n_u16(err4_lo, 5), vld1q_u16(s_k4_lo));
		const uint16x8_t k4_hi = vorrq_u16(vshlq_n_u16(err4_hi, 5), vld1q_u16(s_k4_hi));

		const uint32_t best_key = (uint32_t)vminvq_u16(vminq_u16(vminq_u16(k5_lo, k5_hi), vminq_u16(k4_lo, k4_hi)));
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
	static BASISU_FORCE_INLINE void pack_etc1_solid_inline_neon(uint8_t* pBlock, uint32_t r8, uint32_t g8, uint32_t b8, pack_etc1_etc2_state& state)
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

		pack_etc1_solid_search_neon(pBlock, r8, g8, b8, rgb_key, state);
	}

	static BASISD_ETC1F_NOINLINE void pack_etc1_solid_neon(uint8_t* pBlock, const color_rgba& color, pack_etc1_etc2_state& state)
	{
		pack_etc1_solid_inline_neon(pBlock, color[0], color[1], color[2], state);
	}

	static BASISD_ETC1F_NOINLINE void pack_etc1_solid_subblocks_neon(uint8_t* pBlock, const color_rgba* pPixels, const color_rgba subblock_means[2], uint32_t flip)
	{
		(void)pPixels;
		BASIST_ETC1F_SIMD_DISPATCH_HOOK(cETC1FSimd_PackETC1SolidSubblocks);

		static const uint16_t s_lo_idx[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
		static const uint16_t s_hi_idx[8] = { 8, 9, 10, 11, 12, 13, 14, 15 };
		const uint16x8_t k_lo_idx = vld1q_u16(s_lo_idx);
		const uint16x8_t k_hi_idx = vld1q_u16(s_hi_idx);

		uint32_t best_mod5[2], best_sel5[2], best_err5[2], best_base5[2][3];
		uint32_t best_mod4[2], best_sel4[2], best_err4[2], best_base4[2][3];

		for (uint32_t t = 0; t < 2; t++)
		{
			const uint32_t r8 = subblock_means[t][0];
			const uint32_t g8 = subblock_means[t][1];
			const uint32_t b8 = subblock_means[t][2];

			uint16x8_t e5_lo, e5_hi, e4_lo, e4_hi;
			etc1f_solid_weighted_err16_neon(&g_solid8_5_err[r8][0][0], &g_solid8_5_err[g8][0][0], &g_solid8_5_err[b8][0][0], e5_lo, e5_hi);
			etc1f_solid_weighted_err16_neon(&g_solid8_4_err[r8][0][0], &g_solid8_4_err[g8][0][0], &g_solid8_4_err[b8][0][0], e4_lo, e4_hi);

			const uint32_t b5 = (uint32_t)vminvq_u16(vminq_u16(vorrq_u16(vshlq_n_u16(e5_lo, 5), k_lo_idx), vorrq_u16(vshlq_n_u16(e5_hi, 5), k_hi_idx)));
			const uint32_t b4 = (uint32_t)vminvq_u16(vminq_u16(vorrq_u16(vshlq_n_u16(e4_lo, 5), k_lo_idx), vorrq_u16(vshlq_n_u16(e4_hi, 5), k_hi_idx)));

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

	static BASISD_ETC1F_NOINLINE void pack_etc1_grayscale_solid_subblocks_neon(uint8_t* pBlock, const uint8_t* pPixels, const uint8_t subblock_means[2], uint32_t flip)
	{
		(void)pPixels;
		BASIST_ETC1F_SIMD_DISPATCH_HOOK(cETC1FSimd_PackETC1GraySolidSubblocks);

		static const uint16_t s_lo_idx[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
		static const uint16_t s_hi_idx[8] = { 8, 9, 10, 11, 12, 13, 14, 15 };
		const uint16x8_t k_lo_idx = vld1q_u16(s_lo_idx);
		const uint16x8_t k_hi_idx = vld1q_u16(s_hi_idx);

		uint32_t best_mod5[2], best_sel5[2], best_err5[2], best_base5[2];
		uint32_t best_mod4[2], best_sel4[2], best_err4[2], best_base4[2];

		for (uint32_t t = 0; t < 2; t++)
		{
			const uint32_t y8 = subblock_means[t];
			const uint8x16_t y5 = vld1q_u8(&g_solid8_5_err[y8][0][0]);
			const uint8x16_t y4 = vld1q_u8(&g_solid8_4_err[y8][0][0]);

			const uint16x8_t e5_lo = vorrq_u16(vshlq_n_u16(vmovl_u8(vget_low_u8(y5)), 5), k_lo_idx);
			const uint16x8_t e5_hi = vorrq_u16(vshlq_n_u16(vmovl_high_u8(y5), 5), k_hi_idx);
			const uint32_t b5 = (uint32_t)vminvq_u16(vminq_u16(e5_lo, e5_hi));

			const uint16x8_t e4_lo = vorrq_u16(vshlq_n_u16(vmovl_u8(vget_low_u8(y4)), 5), k_lo_idx);
			const uint16x8_t e4_hi = vorrq_u16(vshlq_n_u16(vmovl_high_u8(y4), 5), k_hi_idx);
			const uint32_t b4 = (uint32_t)vminvq_u16(vminq_u16(e4_lo, e4_hi));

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
	static BASISU_FORCE_INLINE uint32_t etc1f_eval_subblock_gray_sse_neon(uint8x8_t sub_y, int by8, uint32_t mod_tab)
	{
		const int* pInten = g_etc1_inten_tables[mod_tab];
		const uint8_t b0 = (uint8_t)clamp255(by8 + pInten[0]);
		const uint8_t b1 = (uint8_t)clamp255(by8 + pInten[1]);
		const uint8_t b2 = (uint8_t)clamp255(by8 + pInten[2]);
		const uint8_t b3 = (uint8_t)clamp255(by8 + pInten[3]);

		const uint8x8_t vt01 = vdup_n_u8((uint8_t)(((uint32_t)b0 + (uint32_t)b1 + 1U) >> 1));
		const uint8x8_t vt12 = vdup_n_u8((uint8_t)(((uint32_t)b1 + (uint32_t)b2 + 1U) >> 1));
		const uint8x8_t vt23 = vdup_n_u8((uint8_t)(((uint32_t)b2 + (uint32_t)b3 + 1U) >> 1));

		// m_k is 0xFF (-1) when sub_y < t_ab, else 0x00.
		const uint8x8_t m0 = vclt_u8(sub_y, vt01);
		const uint8x8_t m1 = vclt_u8(sub_y, vt12);
		const uint8x8_t m2 = vclt_u8(sub_y, vt23);

		// pal_idx = 3 + m0 + m1 + m2 (mod 256) in [0, 3], indexing ascending palette [b0, b1, b2, b3].
		const uint8x8_t pal_idx = vadd_u8(vdup_n_u8(3), vadd_u8(vadd_u8(m0, m1), m2));
		const uint8x16_t pal_tbl = vreinterpretq_u8_u32(vdupq_n_u32(
			(uint32_t)b0 | ((uint32_t)b1 << 8) | ((uint32_t)b2 << 16) | ((uint32_t)b3 << 24)));
		const uint8x8_t rec = vqtbl1_u8(pal_tbl, pal_idx);

		const uint8x8_t d = vabd_u8(sub_y, rec);
		const uint16x8_t d2 = vmull_u8(d, d);
		return vaddvq_u32(vpaddlq_u16(d2));
	}

	// Internal vector-register grayscale encoder (shared by pack_etc1_grayscale_neon and pack_etc1_neon chroma gate).
	static BASISU_FORCE_INLINE void pack_etc1_grayscale_vec_neon(uint8_t* pBlock, uint8x16_t y8, bool allow_mid)
	{
		BASIST_ETC1F_SIMD_DISPATCH_HOOK(cETC1FSimd_PackETC1Grayscale);

		// Solid block check.
		const uint8x16_t diff = veorq_u8(y8, vdupq_laneq_u8(y8, 0));
		if (vmaxvq_u32(vreinterpretq_u32_u8(diff)) == 0)
		{
			const uint32_t fc = (uint32_t)vgetq_lane_u8(y8, 0);
			memcpy(pBlock, &g_solid_grayscale_etc1_blocks[fc][0], sizeof(decoder_etc_block));
			return;
		}

		const uint16x8_t y_lo = vmovl_u8(vget_low_u8(y8));
		const uint16x8_t y_hi = vmovl_high_u8(y8);

		const uint32x4_t accum_y = etc1f_quad_to_hv_u32_neon(vpaddlq_u16(y_lo), vpaddlq_u16(y_hi));
		const uint32x4_t accum_y2 = etc1f_quad_to_hv_u32_neon(
			vpaddlq_u16(vmulq_u16(y_lo, y_lo)),
			vpaddlq_u16(vmulq_u16(y_hi, y_hi)));

		const int32x4_t ay = vreinterpretq_s32_u32(accum_y);
		const int32x4_t ay2 = vreinterpretq_s32_u32(accum_y2);
		const int32x4_t var_y = vmaxq_s32(vdupq_n_s32(0), vsubq_s32(vshlq_n_s32(ay2, 3), vmulq_s32(ay, ay)));
		const float32x4_t std_luma_v = vsqrtq_f32(vmulq_f32(vcvtq_f32_s32(var_y), vdupq_n_f32(1.0f / 64.0f)));

		const float flip0_score = vgetq_lane_f32(std_luma_v, 0) + vgetq_lane_f32(std_luma_v, 1);
		const float flip1_score = vgetq_lane_f32(std_luma_v, 2) + vgetq_lane_f32(std_luma_v, 3);
		const uint32_t flip = (flip1_score < flip0_score) ? 1U : 0U;

		const int mean8_y_sum0 = flip ? vgetq_lane_s32(ay, 2) : vgetq_lane_s32(ay, 0);
		const int mean8_y_sum1 = flip ? vgetq_lane_s32(ay, 3) : vgetq_lane_s32(ay, 1);

		uint8x8_t y_s0, y_s1;
		etc1f_split_subblocks_u8_neon(y8, flip, y_s0, y_s1);
		const int min_y[2] = { (int)vminv_u8(y_s0), (int)vminv_u8(y_s1) };
		const int max_y[2] = { (int)vmaxv_u8(y_s0), (int)vmaxv_u8(y_s1) };

		if (((max_y[0] - min_y[0]) < 8) && ((max_y[1] - min_y[1]) < 8))
		{
			const uint8_t subblock_means[2] = {
				(uint8_t)((mean8_y_sum0 + 4) >> 3),
				(uint8_t)((mean8_y_sum1 + 4) >> 3)
			};

			if (subblock_means[0] == subblock_means[1])
				memcpy(pBlock, &g_solid_grayscale_etc1_blocks[subblock_means[0]][0], sizeof(decoder_etc_block));
			else
				pack_etc1_grayscale_solid_subblocks_neon(pBlock, nullptr, subblock_means, flip);

			return;
		}

		const int m0_y[2] = { (mean8_y_sum0 + 4) >> 3, (mean8_y_sum1 + 4) >> 3 };
		const int hs0_0 = basisu::maximum<int>(max_y[0] - m0_y[0], m0_y[0] - min_y[0]);
		const int hs0_1 = basisu::maximum<int>(max_y[1] - m0_y[1], m0_y[1] - min_y[1]);

		const int m1_y[2] = { (min_y[0] + max_y[0] + 1) >> 1, (min_y[1] + max_y[1] + 1) >> 1 };
		const int hs1_0 = basisu::maximum<int>(max_y[0] - m1_y[0], m1_y[0] - min_y[0]);
		const int hs1_1 = basisu::maximum<int>(max_y[1] - m1_y[1], m1_y[1] - min_y[1]);

		// Compute all 4 stddev buckets [c0_s0, c0_s1, c1_s0, c1_s1] in 1 4-lane IEEE-754 float32 div/mul/ceil.
		const float32x2_t sdy2 = flip ? vget_high_f32(std_luma_v) : vget_low_f32(std_luma_v);
		const int32_t hs4_arr[4] = { hs0_0, hs0_1, hs1_0, hs1_1 };
		const int32x4_t v_sd4 = etc1f_stddev_buckets4_neon(vcombine_f32(sdy2, sdy2), vld1q_s32(hs4_arr));
		int32_t sd4[4];
		vst1q_s32(sd4, v_sd4);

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
					sse0[0] = etc1f_eval_subblock_gray_sse_neon(y_s0, c0.b8[0], c0.mod[0]);
					sse1[0] = etc1f_eval_subblock_gray_sse_neon(y_s0, c1.b8[0], c1.mod[0]);
				}
				if (!same1)
				{
					sse0[1] = etc1f_eval_subblock_gray_sse_neon(y_s1, c0.b8[1], c0.mod[1]);
					sse1[1] = etc1f_eval_subblock_gray_sse_neon(y_s1, c1.b8[1], c1.mod[1]);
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

		uint8x16_t vt01, vt12, vt23;
		if (flip)
		{
			vt01 = vcombine_u8(vdup_n_u8(t01_0), vdup_n_u8(t01_1));
			vt12 = vcombine_u8(vdup_n_u8(t12_0), vdup_n_u8(t12_1));
			vt23 = vcombine_u8(vdup_n_u8(t23_0), vdup_n_u8(t23_1));
		}
		else
		{
			vt01 = vreinterpretq_u8_u32(vdupq_n_u32((uint32_t)t01_0 | ((uint32_t)t01_0 << 8) | ((uint32_t)t01_1 << 16) | ((uint32_t)t01_1 << 24)));
			vt12 = vreinterpretq_u8_u32(vdupq_n_u32((uint32_t)t12_0 | ((uint32_t)t12_0 << 8) | ((uint32_t)t12_1 << 16) | ((uint32_t)t12_1 << 24)));
			vt23 = vreinterpretq_u8_u32(vdupq_n_u32((uint32_t)t23_0 | ((uint32_t)t23_0 << 8) | ((uint32_t)t23_1 << 16) | ((uint32_t)t23_1 << 24)));
		}

		const uint8x16_t m0 = vcltq_u8(y8, vt01);
		const uint8x16_t m1 = vcltq_u8(y8, vt12);
		const uint8x16_t m2 = vcltq_u8(y8, vt23);
		etc1f_transpose_and_store_sels_neon(pBlock, m0, m1, m2);
	}

	static BASISD_ETC1F_NOINLINE void pack_etc1_grayscale_neon(uint8_t* pBlock, const uint8_t* pPixels, pack_etc1_etc2_state& state)
	{
		(void)state;
		pack_etc1_grayscale_vec_neon(pBlock, vld1q_u8(pPixels), true);
	}

	// Fast 16-pixel RGB header + selector packing using 2:3:1 projection (proj_rgb = 2*r + 3*g + b <= 1530).
	static BASISU_FORCE_INLINE void etc1f_write_and_pack_rgb_fast_neon(
		uint8_t* pBlock, uint32_t flip, const etc1_rgb_cand& cand,
		uint8x16_t r8, uint8x16_t g8, uint8x16_t b8)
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

		// Compute both subblocks' 4-color palettes and 6 midpoint thresholds in 1 uint16x8 vector.
		const int* pInten0 = g_etc1_inten_tables[cand.mod[0]];
		const int* pInten1 = g_etc1_inten_tables[cand.mod[1]];
		const int16_t d_arr[8] = {
			(int16_t)pInten0[0], (int16_t)pInten0[1], (int16_t)pInten0[2], (int16_t)pInten0[3],
			(int16_t)pInten1[0], (int16_t)pInten1[1], (int16_t)pInten1[2], (int16_t)pInten1[3]
		};
		const int16x8_t vd = vld1q_s16(d_arr);
		const int16x8_t v_zero = vdupq_n_s16(0);
		const int16x8_t v_255 = vdupq_n_s16(255);

		const int16x8_t v_br = vcombine_s16(vdup_n_s16((int16_t)cand.b8_r[0]), vdup_n_s16((int16_t)cand.b8_r[1]));
		const int16x8_t v_bg = vcombine_s16(vdup_n_s16((int16_t)cand.b8_g[0]), vdup_n_s16((int16_t)cand.b8_g[1]));
		const int16x8_t v_bb = vcombine_s16(vdup_n_s16((int16_t)cand.b8_b[0]), vdup_n_s16((int16_t)cand.b8_b[1]));

		const uint16x8_t pr = vreinterpretq_u16_s16(vminq_s16(vmaxq_s16(vaddq_s16(v_br, vd), v_zero), v_255));
		const uint16x8_t pg = vreinterpretq_u16_s16(vminq_s16(vmaxq_s16(vaddq_s16(v_bg, vd), v_zero), v_255));
		const uint16x8_t pb = vreinterpretq_u16_s16(vminq_s16(vmaxq_s16(vaddq_s16(v_bb, vd), v_zero), v_255));

		// proj_rgb(r,g,b) = 2*r + 3*g + b = ((r + g) << 1) + (g + b) in [0, 1530].
		const uint16x8_t pal_y = vaddq_u16(vshlq_n_u16(vaddq_u16(pr, pg), 1), vaddq_u16(pg, pb));
		const uint16x8_t pal_y_next = vreinterpretq_u16_u64(vshrq_n_u64(vreinterpretq_u64_u16(pal_y), 16));
		const uint16x8_t vt = vrhaddq_u16(pal_y, pal_y_next);

		const uint16x8_t rg_lo = vaddl_u8(vget_low_u8(r8), vget_low_u8(g8));
		const uint16x8_t gb_lo = vaddl_u8(vget_low_u8(g8), vget_low_u8(b8));
		const uint16x8_t pix_y_lo = vaddq_u16(vshlq_n_u16(rg_lo, 1), gb_lo);

		const uint16x8_t rg_hi = vaddl_high_u8(r8, g8);
		const uint16x8_t gb_hi = vaddl_high_u8(g8, b8);
		const uint16x8_t pix_y_hi = vaddq_u16(vshlq_n_u16(rg_hi, 1), gb_hi);

		uint16x8_t t01_lo, t12_lo, t23_lo, t01_hi, t12_hi, t23_hi;
		if (flip)
		{
			t01_lo = vdupq_laneq_u16(vt, 0);
			t12_lo = vdupq_laneq_u16(vt, 1);
			t23_lo = vdupq_laneq_u16(vt, 2);
			t01_hi = vdupq_laneq_u16(vt, 4);
			t12_hi = vdupq_laneq_u16(vt, 5);
			t23_hi = vdupq_laneq_u16(vt, 6);
		}
		else
		{
			static const uint8_t s_t01[16] = { 0, 1, 0, 1, 8, 9, 8, 9, 0, 1, 0, 1, 8, 9, 8, 9 };
			static const uint8_t s_t12[16] = { 2, 3, 2, 3, 10, 11, 10, 11, 2, 3, 2, 3, 10, 11, 10, 11 };
			static const uint8_t s_t23[16] = { 4, 5, 4, 5, 12, 13, 12, 13, 4, 5, 4, 5, 12, 13, 12, 13 };
			const uint8x16_t vt8 = vreinterpretq_u8_u16(vt);
			t01_lo = vreinterpretq_u16_u8(vqtbl1q_u8(vt8, vld1q_u8(s_t01)));
			t12_lo = vreinterpretq_u16_u8(vqtbl1q_u8(vt8, vld1q_u8(s_t12)));
			t23_lo = vreinterpretq_u16_u8(vqtbl1q_u8(vt8, vld1q_u8(s_t23)));
			t01_hi = t01_lo;
			t12_hi = t12_lo;
			t23_hi = t23_lo;
		}

		const uint8x16_t m0 = vuzp1q_u8(vreinterpretq_u8_u16(vcltq_u16(pix_y_lo, t01_lo)), vreinterpretq_u8_u16(vcltq_u16(pix_y_hi, t01_hi)));
		const uint8x16_t m1 = vuzp1q_u8(vreinterpretq_u8_u16(vcltq_u16(pix_y_lo, t12_lo)), vreinterpretq_u8_u16(vcltq_u16(pix_y_hi, t12_hi)));
		const uint8x16_t m2 = vuzp1q_u8(vreinterpretq_u8_u16(vcltq_u16(pix_y_lo, t23_lo)), vreinterpretq_u8_u16(vcltq_u16(pix_y_hi, t23_hi)));
		etc1f_transpose_and_store_sels_neon(pBlock, m0, m1, m2);
	}

	// Direct 8-lane uint16x8 mask -> 16-bit ETC1 bitmask weights for etc1f_split_subblocks_u8_neon layout:
	// flip=0: lanes are [p0,p1,p4,p5,p8,p9,p12,p13] -> ETC1 bits {0,4,1,5,2,6,3,7} << (subblock*8)
	// flip=1: lanes are [p0,p1,p2,p3,p4,p5,p6,p7]   -> ETC1 bits {0,4,8,12,1,5,9,13} << (subblock*2)
	static BASISU_FORCE_INLINE void etc1f_pack_subblock_rgb_8_neon(
		uint16x8_t proj, uint32_t flip, uint32_t subblock,
		int br, int bg, int bb, uint32_t mod_tab,
		uint16_t& out_l, uint16_t& out_h)
	{
		const int* pInten = g_etc1_inten_tables[mod_tab];
		const int16_t d_arr[4] = { (int16_t)pInten[0], (int16_t)pInten[1], (int16_t)pInten[2], (int16_t)pInten[3] };
		const int16x4_t vd = vld1_s16(d_arr);
		const int16x4_t v_zero = vdup_n_s16(0);
		const int16x4_t v_255 = vdup_n_s16(255);

		const uint16x4_t pr = vreinterpret_u16_s16(vmin_s16(vmax_s16(vadd_s16(vdup_n_s16((int16_t)br), vd), v_zero), v_255));
		const uint16x4_t pg = vreinterpret_u16_s16(vmin_s16(vmax_s16(vadd_s16(vdup_n_s16((int16_t)bg), vd), v_zero), v_255));
		const uint16x4_t pb = vreinterpret_u16_s16(vmin_s16(vmax_s16(vadd_s16(vdup_n_s16((int16_t)bb), vd), v_zero), v_255));

		const uint16x4_t pal_y = vadd_u16(vshl_n_u16(vadd_u16(pr, pg), 1), vadd_u16(pg, pb));
		const uint16x4_t pal_y_next = vreinterpret_u16_u64(vshr_n_u64(vreinterpret_u64_u16(pal_y), 16));
		const uint16x4_t vt = vrhadd_u16(pal_y, pal_y_next);

		const uint16x8_t m0 = vcltq_u16(proj, vdupq_lane_u16(vt, 0));
		const uint16x8_t m1 = vcltq_u16(proj, vdupq_lane_u16(vt, 1));
		const uint16x8_t m2 = vcltq_u16(proj, vdupq_lane_u16(vt, 2));

		static const uint16_t s_bits_f0[8] = { 0x0001, 0x0010, 0x0002, 0x0020, 0x0004, 0x0040, 0x0008, 0x0080 };
		static const uint16_t s_bits_f1[8] = { 0x0001, 0x0010, 0x0100, 0x1000, 0x0002, 0x0020, 0x0200, 0x2000 };
		const uint16x8_t k_bits = vld1q_u16(flip ? s_bits_f1 : s_bits_f0);
		const uint32_t shift = flip ? (subblock * 2U) : (subblock * 8U);

		out_h = (uint16_t)(vaddvq_u16(vandq_u16(m1, k_bits)) << shift);
		out_l = (uint16_t)(vaddvq_u16(vandq_u16(vceqq_u16(m0, m2), k_bits)) << shift);
	}

	// Vectorized 8-pixel RGB SSE + selector packer (100% bit-exact with scalar eval_and_pack_subblock_rgb).
	static BASISU_FORCE_INLINE uint32_t etc1f_eval_and_pack_subblock_rgb_8_neon(
		uint8x8_t r_s, uint8x8_t g_s, uint8x8_t b_s, uint16x8_t proj,
		uint32_t flip, uint32_t subblock,
		int br, int bg, int bb, uint32_t mod_tab,
		uint16_t& out_l, uint16_t& out_h)
	{
		const int* pInten = g_etc1_inten_tables[mod_tab];
		const int16_t d_arr[4] = { (int16_t)pInten[0], (int16_t)pInten[1], (int16_t)pInten[2], (int16_t)pInten[3] };
		const int16x4_t vd = vld1_s16(d_arr);
		const int16x4_t v_zero = vdup_n_s16(0);
		const int16x4_t v_255 = vdup_n_s16(255);

		const uint16x4_t pr = vreinterpret_u16_s16(vmin_s16(vmax_s16(vadd_s16(vdup_n_s16((int16_t)br), vd), v_zero), v_255));
		const uint16x4_t pg = vreinterpret_u16_s16(vmin_s16(vmax_s16(vadd_s16(vdup_n_s16((int16_t)bg), vd), v_zero), v_255));
		const uint16x4_t pb = vreinterpret_u16_s16(vmin_s16(vmax_s16(vadd_s16(vdup_n_s16((int16_t)bb), vd), v_zero), v_255));

		const uint16x4_t pal_y = vadd_u16(vshl_n_u16(vadd_u16(pr, pg), 1), vadd_u16(pg, pb));
		const uint16x4_t pal_y_next = vreinterpret_u16_u64(vshr_n_u64(vreinterpret_u64_u16(pal_y), 16));
		const uint16x4_t vt = vrhadd_u16(pal_y, pal_y_next);

		const uint16x8_t m0 = vcltq_u16(proj, vdupq_lane_u16(vt, 0));
		const uint16x8_t m1 = vcltq_u16(proj, vdupq_lane_u16(vt, 1));
		const uint16x8_t m2 = vcltq_u16(proj, vdupq_lane_u16(vt, 2));

		static const uint16_t s_bits_f0[8] = { 0x0001, 0x0010, 0x0002, 0x0020, 0x0004, 0x0040, 0x0008, 0x0080 };
		static const uint16_t s_bits_f1[8] = { 0x0001, 0x0010, 0x0100, 0x1000, 0x0002, 0x0020, 0x0200, 0x2000 };
		const uint16x8_t k_bits = vld1q_u16(flip ? s_bits_f1 : s_bits_f0);
		const uint32_t shift = flip ? (subblock * 2U) : (subblock * 8U);

		out_h = (uint16_t)(vaddvq_u16(vandq_u16(m1, k_bits)) << shift);
		out_l = (uint16_t)(vaddvq_u16(vandq_u16(vceqq_u16(m0, m2), k_bits)) << shift);

		// Pack [pr0..3, pg0..3, pb0..3, pb0..3] into 16 bytes for 3-channel vqtbl1_u8 LUT reconstruction.
		const uint8x8_t rg_pal = vmovn_u16(vcombine_u16(pr, pg));
		const uint8x8_t b_pal = vmovn_u16(vcombine_u16(pb, pb));
		const uint8x16_t pal_rgb = vcombine_u8(rg_pal, b_pal);

		// pal_idx = 3 + m0 + m1 + m2 (mod 65536 -> low byte) in [0, 3].
		const uint8x8_t idx_r = vmovn_u16(vaddq_u16(vdupq_n_u16(3), vaddq_u16(vaddq_u16(m0, m1), m2)));
		const uint8x8_t idx_g = vadd_u8(idx_r, vdup_n_u8(4));
		const uint8x8_t idx_b = vadd_u8(idx_r, vdup_n_u8(8));

		const uint8x8_t dr = vabd_u8(r_s, vqtbl1_u8(pal_rgb, idx_r));
		const uint8x8_t dg = vabd_u8(g_s, vqtbl1_u8(pal_rgb, idx_g));
		const uint8x8_t db = vabd_u8(b_s, vqtbl1_u8(pal_rgb, idx_b));

		const uint16x8_t s16_r = vmull_u8(dr, dr);
		const uint16x8_t s16_g = vmull_u8(dg, dg);
		const uint16x8_t s16_b = vmull_u8(db, db);
		const uint32x4_t sse_v = vaddq_u32(vaddq_u32(vpaddlq_u16(s16_r), vpaddlq_u16(s16_g)), vpaddlq_u16(s16_b));
		return vaddvq_u32(sse_v);
	}

	static BASISD_ETC1F_NOINLINE void pack_etc1_neon(uint8_t* pBlock, const color_rgba* pPixels, pack_etc1_etc2_state& state)
	{
		// Deinterleave 16 RGBA pixels into R, G, B (alpha ignored) via 2x vld2q_u8 + 3x vuzp.
		// NOTE: Do NOT simplify this to `const uint8x16x4_t px = vld4q_u8(...)` — MSVC 19.52 (VS 2026) ARM64
		// hits an internal compiler error (C1001, p2\main.cpp:281) under /O2 (with assertions enabled) and /O1
		// whenever a vld4q_u8 component stays live across an early-return branch and a subsequent non-noreturn call.
		const uint8_t* pSrc = reinterpret_cast<const uint8_t*>(pPixels);
		const uint8x16x2_t px_lo = vld2q_u8(pSrc);
		const uint8x16x2_t px_hi = vld2q_u8(pSrc + 32);
		const uint8x16_t r8 = vuzp1q_u8(px_lo.val[0], px_hi.val[0]);
		const uint8x16_t g8 = vuzp1q_u8(px_lo.val[1], px_hi.val[1]);
		const uint8x16_t b8 = vuzp2q_u8(px_lo.val[0], px_hi.val[0]);

		// RGB-only solid block check (alpha ignored).
		{
			const uint8x16_t dr = veorq_u8(r8, vdupq_laneq_u8(r8, 0));
			const uint8x16_t dg = veorq_u8(g8, vdupq_laneq_u8(g8, 0));
			const uint8x16_t db = veorq_u8(b8, vdupq_laneq_u8(b8, 0));
			const uint8x16_t d = vorrq_u8(vorrq_u8(dr, dg), db);
			if (vmaxvq_u32(vreinterpretq_u32_u8(d)) == 0)
			{
				pack_etc1_solid_inline_neon(pBlock, vgetq_lane_u8(r8, 0), vgetq_lane_u8(g8, 0), vgetq_lane_u8(b8, 0), state);
				return;
			}
		}

		// Chroma squared differences: |r - g|^2 + |b - g|^2.
		const uint8x16_t abs_rg = vabdq_u8(r8, g8);
		const uint8x16_t abs_bg = vabdq_u8(b8, g8);
		const uint16x8_t rg2_lo = vmull_u8(vget_low_u8(abs_rg), vget_low_u8(abs_rg));
		const uint16x8_t rg2_hi = vmull_high_u8(abs_rg, abs_rg);
		const uint16x8_t bg2_lo = vmull_u8(vget_low_u8(abs_bg), vget_low_u8(abs_bg));
		const uint16x8_t bg2_hi = vmull_high_u8(abs_bg, abs_bg);

		const uint32x4_t c2_p_lo = vaddq_u32(vpaddlq_u16(rg2_lo), vpaddlq_u16(bg2_lo));
		const uint32x4_t c2_p_hi = vaddq_u32(vpaddlq_u16(rg2_hi), vpaddlq_u16(bg2_hi));
		const uint32x4_t accum_c2 = etc1f_quad_to_hv_u32_neon(c2_p_lo, c2_p_hi);

		const uint32_t total_c2 = vgetq_lane_u32(accum_c2, 2) + vgetq_lane_u32(accum_c2, 3);
		if (total_c2 < 300U)
		{
			// Deferred exact max_c2 < 32 check using saturating unsigned 16-bit add.
			const uint16x8_t c2_sat_lo = vqaddq_u16(rg2_lo, bg2_lo);
			const uint16x8_t c2_sat_hi = vqaddq_u16(rg2_hi, bg2_hi);
			if (vmaxvq_u16(vmaxq_u16(c2_sat_lo, c2_sat_hi)) < 32U)
			{
				if (total_c2 == 0U)
				{
					pack_etc1_grayscale_vec_neon(pBlock, r8, true);
					return;
				}
				else
				{
					// Exact get_709_luma() = (13938*r + 46869*g + 4729*b + 32768) >> 16.
					const uint16x8_t r_lo = vmovl_u8(vget_low_u8(r8));
					const uint16x8_t r_hi = vmovl_high_u8(r8);
					const uint16x8_t g_lo = vmovl_u8(vget_low_u8(g8));
					const uint16x8_t g_hi = vmovl_high_u8(g8);
					const uint16x8_t b_lo = vmovl_u8(vget_low_u8(b8));
					const uint16x8_t b_hi = vmovl_high_u8(b8);

					const uint32x4_t k_rnd = vdupq_n_u32(32768U);
					const uint16x4_t k_r = vdup_n_u16(13938U);
					const uint16x4_t k_g = vdup_n_u16(46869U);
					const uint16x4_t k_b = vdup_n_u16(4729U);

					uint32x4_t l0 = vmlal_u16(k_rnd, vget_low_u16(r_lo), k_r);
					l0 = vmlal_u16(l0, vget_low_u16(g_lo), k_g);
					l0 = vmlal_u16(l0, vget_low_u16(b_lo), k_b);

					uint32x4_t l1 = vmlal_u16(k_rnd, vget_high_u16(r_lo), k_r);
					l1 = vmlal_u16(l1, vget_high_u16(g_lo), k_g);
					l1 = vmlal_u16(l1, vget_high_u16(b_lo), k_b);

					uint32x4_t l2 = vmlal_u16(k_rnd, vget_low_u16(r_hi), k_r);
					l2 = vmlal_u16(l2, vget_low_u16(g_hi), k_g);
					l2 = vmlal_u16(l2, vget_low_u16(b_hi), k_b);

					uint32x4_t l3 = vmlal_u16(k_rnd, vget_high_u16(r_hi), k_r);
					l3 = vmlal_u16(l3, vget_high_u16(g_hi), k_g);
					l3 = vmlal_u16(l3, vget_high_u16(b_hi), k_b);

					const uint16x8_t y16_lo = vcombine_u16(vshrn_n_u32(l0, 16), vshrn_n_u32(l1, 16));
					const uint16x8_t y16_hi = vcombine_u16(vshrn_n_u32(l2, 16), vshrn_n_u32(l3, 16));
					const uint8x16_t y709 = vuzp1q_u8(vreinterpretq_u8_u16(y16_lo), vreinterpretq_u8_u16(y16_hi));
					pack_etc1_grayscale_vec_neon(pBlock, y709, false);
					return;
				}
			}
		}

		// Exact y = (r + g + b + 1) / 3 == (2 * (r + g + b + 1) * 10923) >> 16 for sum in [1, 766].
		const uint16x8_t s_lo = vaddw_u8(vaddl_u8(vget_low_u8(r8), vget_low_u8(g8)), vget_low_u8(b8));
		const uint16x8_t s_hi = vaddw_high_u8(vaddl_high_u8(r8, g8), b8);
		const int16x8_t v_div3 = vdupq_n_s16(10923);
		const uint16x8_t y_lo = vreinterpretq_u16_s16(vqdmulhq_s16(vreinterpretq_s16_u16(vaddq_u16(s_lo, vdupq_n_u16(1))), v_div3));
		const uint16x8_t y_hi = vreinterpretq_u16_s16(vqdmulhq_s16(vreinterpretq_s16_u16(vaddq_u16(s_hi, vdupq_n_u16(1))), v_div3));

		const uint32x4_t accum_y = etc1f_quad_to_hv_u32_neon(vpaddlq_u16(y_lo), vpaddlq_u16(y_hi));
		const uint32x4_t accum_y2 = etc1f_quad_to_hv_u32_neon(
			vpaddlq_u16(vmulq_u16(y_lo, y_lo)),
			vpaddlq_u16(vmulq_u16(y_hi, y_hi)));

		const int32x4_t ay = vreinterpretq_s32_u32(accum_y);
		const int32x4_t ay2 = vreinterpretq_s32_u32(accum_y2);
		const int32x4_t var_y = vmaxq_s32(vdupq_n_s32(0), vsubq_s32(vshlq_n_s32(ay2, 3), vmulq_s32(ay, ay)));
		const float32x4_t std_luma_v = vsqrtq_f32(vmulq_f32(vcvtq_f32_s32(var_y), vdupq_n_f32(1.0f / 64.0f)));
		const float32x4_t std_chroma_v = vsqrtq_f32(vmulq_f32(vcvtq_f32_u32(accum_c2), vdupq_n_f32(1.0f / 8.0f)));

		const float flip0_score = (vgetq_lane_f32(std_luma_v, 0) + vgetq_lane_f32(std_luma_v, 1)) * 2.0f + (vgetq_lane_f32(std_chroma_v, 0) + vgetq_lane_f32(std_chroma_v, 1));
		const float flip1_score = (vgetq_lane_f32(std_luma_v, 2) + vgetq_lane_f32(std_luma_v, 3)) * 2.0f + (vgetq_lane_f32(std_chroma_v, 2) + vgetq_lane_f32(std_chroma_v, 3));
		const uint32_t flip = (flip1_score < flip0_score) ? 1U : 0U;

		const int mean8_y[2] = {
			((flip ? vgetq_lane_s32(ay, 2) : vgetq_lane_s32(ay, 0)) + 4) >> 3,
			((flip ? vgetq_lane_s32(ay, 3) : vgetq_lane_s32(ay, 1)) + 4) >> 3
		};

		const uint8x16_t y8 = vuzp1q_u8(vreinterpretq_u8_u16(y_lo), vreinterpretq_u8_u16(y_hi));
		uint8x8_t y_s0, y_s1, r_s0, r_s1, g_s0, g_s1, b_s0, b_s1;
		etc1f_split_subblocks_u8_neon(y8, flip, y_s0, y_s1);
		etc1f_split_subblocks_u8_neon(r8, flip, r_s0, r_s1);
		etc1f_split_subblocks_u8_neon(g8, flip, g_s0, g_s1);
		etc1f_split_subblocks_u8_neon(b8, flip, b_s0, b_s1);

		const int min_y[2] = { (int)vminv_u8(y_s0), (int)vminv_u8(y_s1) };
		const int max_y[2] = { (int)vmaxv_u8(y_s0), (int)vmaxv_u8(y_s1) };

		const int mean8_r[2] = { ((int)vaddlv_u8(r_s0) + 4) >> 3, ((int)vaddlv_u8(r_s1) + 4) >> 3 };
		const int mean8_g[2] = { ((int)vaddlv_u8(g_s0) + 4) >> 3, ((int)vaddlv_u8(g_s1) + 4) >> 3 };
		const int mean8_b[2] = { ((int)vaddlv_u8(b_s0) + 4) >> 3, ((int)vaddlv_u8(b_s1) + 4) >> 3 };

		if (((max_y[0] - min_y[0]) < 8) && ((max_y[1] - min_y[1]) < 8))
		{
			const color_rgba subblock_means[2] = {
				color_rgba(mean8_r[0], mean8_g[0], mean8_b[0], 255),
				color_rgba(mean8_r[1], mean8_g[1], mean8_b[1], 255)
			};

			if (subblock_means[0] == subblock_means[1])
				pack_etc1_solid_inline_neon(pBlock, (uint32_t)mean8_r[0], (uint32_t)mean8_g[0], (uint32_t)mean8_b[0], state);
			else
				pack_etc1_solid_subblocks_neon(pBlock, pPixels, subblock_means, flip);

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

		const float32x2_t sdy2 = flip ? vget_high_f32(std_luma_v) : vget_low_f32(std_luma_v);
		const int32_t hs4_arr[4] = { hs_c0[0], hs_c0[1], hs_c1[0], hs_c1[1] };
		const int32x4_t v_sd4 = etc1f_stddev_buckets4_neon(vcombine_f32(sdy2, sdy2), vld1q_s32(hs4_arr));
		int32_t sd4[4];
		vst1q_s32(sd4, v_sd4);

		// Candidate 0: baseline mean-centered base color with pure chroma-spread correlated rounding.
		etc1_rgb_cand c0;
		c0.mod[0] = g_etc1_mod_tabs[basisu::clamp<int>(hs_c0[0], 1, 255)][sd4[0]];
		c0.mod[1] = g_etc1_mod_tabs[basisu::clamp<int>(hs_c0[1], 1, 255)][sd4[1]];
		etc1f_corr_round_555_neon(mean8_r[0], mean8_g[0], mean8_b[0], c0.q_r[0], c0.q_g[0], c0.q_b[0]);
		etc1f_corr_round_555_neon(mean8_r[1], mean8_g[1], mean8_b[1], c0.q_r[1], c0.q_g[1], c0.q_b[1]);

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
				etc1f_corr_round_444_neon(mean8_r[i], mean8_g[i], mean8_b[i], c0.q_r[i], c0.q_g[i], c0.q_b[i]);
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
			etc1f_write_and_pack_rgb_fast_neon(pBlock, flip, c0, r8, g8, b8);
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
			etc1f_corr_round_555_luma_neon(mr[i], mg[i], mb[i], c1.q_r[i], c1.q_g[i], c1.q_b[i]);
		}

		const int dr1 = c1.q_r[1] - c1.q_r[0];
		const int dg1 = c1.q_g[1] - c1.q_g[0];
		const int db1 = c1.q_b[1] - c1.q_b[0];
		c1.is_444 = (((uint32_t)(dr1 + 4) | (uint32_t)(dg1 + 4) | (uint32_t)(db1 + 4)) > 7U);
		if (c1.is_444)
		{
			int m4_r[2], m4_g[2], m4_b[2];
			for (uint32_t i = 0; i < 2; i++)
				etc1f_corr_round_444_luma_neon(mr[i], mg[i], mb[i], m4_r[i], m4_g[i], m4_b[i]);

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
			etc1f_write_and_pack_rgb_fast_neon(pBlock, flip, c0, r8, g8, b8);
			return;
		}

		BASIST_ETC1F_SIMD_DISPATCH_HOOK(cETC1FSimd_PackETC1Skewed);

		uint32_t sse0[2] = { 0, 0 }, sse1[2] = { 0, 0 };
		uint16_t l0[2] = { 0, 0 }, h0[2] = { 0, 0 };
		uint16_t l1[2] = { 0, 0 }, h1[2] = { 0, 0 };

		{
			const uint16x8_t proj0 = vaddq_u16(vshlq_n_u16(vaddl_u8(r_s0, g_s0), 1), vaddl_u8(g_s0, b_s0));
			if (same0)
			{
				etc1f_pack_subblock_rgb_8_neon(proj0, flip, 0, c0.b8_r[0], c0.b8_g[0], c0.b8_b[0], c0.mod[0], l0[0], h0[0]);
				l1[0] = l0[0]; h1[0] = h0[0];
			}
			else
			{
				sse0[0] = etc1f_eval_and_pack_subblock_rgb_8_neon(r_s0, g_s0, b_s0, proj0, flip, 0, c0.b8_r[0], c0.b8_g[0], c0.b8_b[0], c0.mod[0], l0[0], h0[0]);
				sse1[0] = etc1f_eval_and_pack_subblock_rgb_8_neon(r_s0, g_s0, b_s0, proj0, flip, 0, c1.b8_r[0], c1.b8_g[0], c1.b8_b[0], c1.mod[0], l1[0], h1[0]);
			}
		}

		{
			const uint16x8_t proj1 = vaddq_u16(vshlq_n_u16(vaddl_u8(r_s1, g_s1), 1), vaddl_u8(g_s1, b_s1));
			if (same1)
			{
				etc1f_pack_subblock_rgb_8_neon(proj1, flip, 1, c0.b8_r[1], c0.b8_g[1], c0.b8_b[1], c0.mod[1], l0[1], h0[1]);
				l1[1] = l0[1]; h1[1] = h0[1];
			}
			else
			{
				sse0[1] = etc1f_eval_and_pack_subblock_rgb_8_neon(r_s1, g_s1, b_s1, proj1, flip, 1, c0.b8_r[1], c0.b8_g[1], c0.b8_b[1], c0.mod[1], l0[1], h0[1]);
				sse1[1] = etc1f_eval_and_pack_subblock_rgb_8_neon(r_s1, g_s1, b_s1, proj1, flip, 1, c1.b8_r[1], c1.b8_g[1], c1.b8_b[1], c1.mod[1], l1[1], h1[1]);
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
