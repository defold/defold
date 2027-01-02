// basisu_etc2f_neon.inl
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
// 100% first-party, 100% bit-exact baseline ARMv8-A AArch64 NEON kernels for etc2f
// (compute_stats, etc1_block_sse, planar_sse, analyze_th, finish_th, solid_search, exact_mean_search).
// Zero dotprod (vdotq) / ARMv8.2-only instructions. Uses 2x vld2q_u8 + 3x vuzp (never vld4q_u8)
// for RGB deinterleaving to avoid MSVC 19.52 ARM64 C1001 ICE.
// Included ONCE from basisu_etc2f.inl inside namespace basist::etc2f under
// #if BASISD_TRANSCODER_SIMD && !BASISD_IS_BIG_ENDIAN && BASISD_TRANSCODER_NEON.

	// Accumulates exact squared differences sum_{i=0..15} (a[i] - b[i])^2 into acc32 (uint32x4_t).
	static BASISU_FORCE_INLINE uint32x4_t etc2f_acc_u8_sse_neon(uint32x4_t acc32, uint8x16_t a, uint8x16_t b)
	{
		const uint8x16_t d = vabdq_u8(a, b);
		const uint16x8_t d2_lo = vmull_u8(vget_low_u8(d), vget_low_u8(d));
		const uint16x8_t d2_hi = vmull_high_u8(d, d);
		acc32 = vpadalq_u16(acc32, d2_lo);
		return vpadalq_u16(acc32, d2_hi);
	}

	//------------------------------------------------------------------------------------------------
	// Kernel 1: Exact RGB SSE of a plain ETC1 block

	static uint32_t etc1_block_sse_neon(const uint8_t* pBlock, uint8x16_t r8, uint8x16_t g8, uint8x16_t b8)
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
		const int16x8_t v_off = vcombine_s16(
			vld1_s16(&g_etc1_inten_sel_order[b3 >> 5][0]),
			vld1_s16(&g_etc1_inten_sel_order[(b3 >> 2) & 7][0]));

		const int16x8_t vr_base = vcombine_s16(vdup_n_s16((int16_t)base8_r[0]), vdup_n_s16((int16_t)base8_r[1]));
		const int16x8_t vg_base = vcombine_s16(vdup_n_s16((int16_t)base8_g[0]), vdup_n_s16((int16_t)base8_g[1]));
		const int16x8_t vb_base = vcombine_s16(vdup_n_s16((int16_t)base8_b[0]), vdup_n_s16((int16_t)base8_b[1]));

		const uint8x8_t zero8 = vdup_n_u8(0);
		const uint8x16_t pal_r = vcombine_u8(vqmovun_s16(vaddq_s16(vr_base, v_off)), zero8);
		const uint8x16_t pal_g = vcombine_u8(vqmovun_s16(vaddq_s16(vg_base, v_off)), zero8);
		const uint8x16_t pal_b = vcombine_u8(vqmovun_s16(vaddq_s16(vb_base, v_off)), zero8);

		// Unpack 16 column-major selector bits from pBlock[4..7] directly into 16 row-major palette indices [0..7].
		const uint32_t msb_w = (uint32_t)pBlock[5] | ((uint32_t)pBlock[5] << 8) | ((uint32_t)pBlock[4] << 16) | ((uint32_t)pBlock[4] << 24);
		const uint32_t lsb_w = (uint32_t)pBlock[7] | ((uint32_t)pBlock[7] << 8) | ((uint32_t)pBlock[6] << 16) | ((uint32_t)pBlock[6] << 24);
		const uint8x16_t v_msb = vreinterpretq_u8_u32(vdupq_n_u32(msb_w));
		const uint8x16_t v_lsb = vreinterpretq_u8_u32(vdupq_n_u32(lsb_w));

		static const uint8_t s_bits[16] = {
			0x01, 0x10, 0x01, 0x10,
			0x02, 0x20, 0x02, 0x20,
			0x04, 0x40, 0x04, 0x40,
			0x08, 0x80, 0x08, 0x80
		};
		static const uint8_t s_sub_flip1[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 4, 4, 4, 4, 4, 4, 4, 4 };
		static const uint8_t s_sub_flip0[16] = { 0, 0, 4, 4, 0, 0, 4, 4, 0, 0, 4, 4, 0, 0, 4, 4 };

		const uint8x16_t k_bits = vld1q_u8(s_bits);
		const uint8x16_t msb_set = vtstq_u8(v_msb, k_bits);
		const uint8x16_t lsb_set = vtstq_u8(v_lsb, k_bits);
		const uint8x16_t sub_off = vld1q_u8((b3 & 1) ? s_sub_flip1 : s_sub_flip0);

		const uint8x16_t idx = vorrq_u8(sub_off,
			vorrq_u8(vandq_u8(msb_set, vdupq_n_u8(2)), vandq_u8(lsb_set, vdupq_n_u8(1))));

		const uint8x16_t pr8 = vqtbl1q_u8(pal_r, idx);
		const uint8x16_t pg8 = vqtbl1q_u8(pal_g, idx);
		const uint8x16_t pb8 = vqtbl1q_u8(pal_b, idx);

		uint32x4_t acc = vdupq_n_u32(0);
		acc = etc2f_acc_u8_sse_neon(acc, pr8, r8);
		acc = etc2f_acc_u8_sse_neon(acc, pg8, g8);
		acc = etc2f_acc_u8_sse_neon(acc, pb8, b8);
		return vaddvq_u32(acc);
	}

	//------------------------------------------------------------------------------------------------
	// Kernel 2: Single-pass block statistics & plane moments

	static void compute_stats_neon(uint8x16_t r8, uint8x16_t g8, uint8x16_t b8, block_stats& st)
	{
		BASIST_ETC2F_SIMD_DISPATCH_HOOK(cETC2FSimd_ComputeStats);

		const int sr = (int)vaddlvq_u8(r8);
		const int sg = (int)vaddlvq_u8(g8);
		const int sb = (int)vaddlvq_u8(b8);

		const int16x8_t r_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(r8)));
		const int16x8_t r_hi = vreinterpretq_s16_u16(vmovl_high_u8(r8));
		const int16x8_t g_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(g8)));
		const int16x8_t g_hi = vreinterpretq_s16_u16(vmovl_high_u8(g8));
		const int16x8_t b_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(b8)));
		const int16x8_t b_hi = vreinterpretq_s16_u16(vmovl_high_u8(b8));

		const int16x8_t s_lo = vaddq_s16(vaddq_s16(r_lo, g_lo), b_lo);
		const int16x8_t s_hi = vaddq_s16(vaddq_s16(r_hi, g_hi), b_hi);

		const int mins = (int)vminvq_s16(vminq_s16(s_lo, s_hi));
		const int maxs = (int)vmaxvq_s16(vmaxq_s16(s_lo, s_hi));

		uint32x4_t q_v = vpaddlq_u16(vmull_u8(vget_low_u8(r8), vget_low_u8(r8)));
		q_v = vpadalq_u16(q_v, vmull_high_u8(r8, r8));
		q_v = vpadalq_u16(q_v, vmull_u8(vget_low_u8(g8), vget_low_u8(g8)));
		q_v = vpadalq_u16(q_v, vmull_high_u8(g8, g8));
		q_v = vpadalq_u16(q_v, vmull_u8(vget_low_u8(b8), vget_low_u8(b8)));
		q_v = vpadalq_u16(q_v, vmull_high_u8(b8, b8));
		const int q = (int)vaddvq_u32(q_v);

		int32x4_t qs_v = vmull_s16(vget_low_s16(s_lo), vget_low_s16(s_lo));
		qs_v = vmlal_high_s16(qs_v, s_lo, s_lo);
		qs_v = vmlal_s16(qs_v, vget_low_s16(s_hi), vget_low_s16(s_hi));
		qs_v = vmlal_high_s16(qs_v, s_hi, s_hi);
		const int qs = vaddvq_s32(qs_v);

		static const int16_t s_wx[8] = { -3, -1, 1, 3, -3, -1, 1, 3 };
		static const int16_t s_wy_lo[8] = { -3, -3, -3, -3, -1, -1, -1, -1 };
		static const int16_t s_wy_hi[8] = { 1, 1, 1, 1, 3, 3, 3, 3 };
		const int16x8_t k_wx = vld1q_s16(s_wx);
		const int16x8_t k_wy_lo = vld1q_s16(s_wy_lo);
		const int16x8_t k_wy_hi = vld1q_s16(s_wy_hi);

		const int pxr = (int)vaddlvq_s16(vmulq_s16(vaddq_s16(r_lo, r_hi), k_wx));
		const int pxg = (int)vaddlvq_s16(vmulq_s16(vaddq_s16(g_lo, g_hi), k_wx));
		const int pxb = (int)vaddlvq_s16(vmulq_s16(vaddq_s16(b_lo, b_hi), k_wx));

		const int pyr = (int)vaddlvq_s16(vmlaq_s16(vmulq_s16(r_lo, k_wy_lo), r_hi, k_wy_hi));
		const int pyg = (int)vaddlvq_s16(vmlaq_s16(vmulq_s16(g_lo, k_wy_lo), g_hi, k_wy_hi));
		const int pyb = (int)vaddlvq_s16(vmlaq_s16(vmulq_s16(b_lo, k_wy_lo), b_hi, k_wy_hi));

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

	static uint32_t planar_sse_neon(const int o[3], const int h[3], const int v[3], uint8x16_t r8, uint8x16_t g8, uint8x16_t b8)
	{
		BASIST_ETC2F_SIMD_DISPATCH_HOOK(cETC2FSimd_PlanarSSE);

		static const int16_t s_x[8] = { 0, 1, 2, 3, 0, 1, 2, 3 };
		static const int16_t s_y01[8] = { 0, 0, 0, 0, 1, 1, 1, 1 };
		const int16x8_t k_x = vld1q_s16(s_x);
		const int16x8_t k_y01 = vld1q_s16(s_y01);

		auto eval_ch = [&](int oo, int hh, int vv, uint8x16_t c8, uint32x4_t acc) -> uint32x4_t
		{
			const int o8 = 4 * oo + 2;
			const int dh = hh - oo;
			const int dv = vv - oo;
			int16x8_t v_row01 = vmlaq_n_s16(vdupq_n_s16((int16_t)o8), k_x, (int16_t)dh);
			v_row01 = vmlaq_n_s16(v_row01, k_y01, (int16_t)dv);
			const int16x8_t v_row23 = vaddq_s16(v_row01, vdupq_n_s16((int16_t)(2 * dv)));
			const uint8x16_t p8 = vcombine_u8(vqmovun_s16(vshrq_n_s16(v_row01, 2)), vqmovun_s16(vshrq_n_s16(v_row23, 2)));
			return etc2f_acc_u8_sse_neon(acc, p8, c8);
		};

		uint32x4_t acc = vdupq_n_u32(0);
		acc = eval_ch(expand6(o[0]), expand6(h[0]), expand6(v[0]), r8, acc);
		acc = eval_ch(expand7(o[1]), expand7(h[1]), expand7(v[1]), g8, acc);
		acc = eval_ch(expand6(o[2]), expand6(h[2]), expand6(v[2]), b8, acc);
		return vaddvq_u32(acc);
	}

	//------------------------------------------------------------------------------------------------
	// Kernel 4: Two-cluster T/H analysis

	static BASISU_FORCE_INLINE int best_distance_neon(int sumA, int sumAbsB, int n, int constant, int& best_sse)
	{
		static const int32_t s_2d_lo[4] = { 6, 12, 22, 32 };
		static const int32_t s_2d_hi[4] = { 46, 64, 82, 128 };
		static const int32_t s_3d2_lo[4] = { 27, 108, 363, 768 };
		static const int32_t s_3d2_hi[4] = { 1587, 3072, 5043, 12288 };
		static const int32_t s_idx_lo[4] = { 0, 1, 2, 3 };
		static const int32_t s_idx_hi[4] = { 4, 5, 6, 7 };

		const int32x4_t e_lo = vmlsq_n_s32(vmulq_n_s32(vld1q_s32(s_3d2_lo), n), vld1q_s32(s_2d_lo), sumAbsB);
		const int32x4_t e_hi = vmlsq_n_s32(vmulq_n_s32(vld1q_s32(s_3d2_hi), n), vld1q_s32(s_2d_hi), sumAbsB);

		const int32x4_t key_lo = vorrq_s32(vshlq_n_s32(e_lo, 3), vld1q_s32(s_idx_lo));
		const int32x4_t key_hi = vorrq_s32(vshlq_n_s32(e_hi, 3), vld1q_s32(s_idx_hi));

		const int32_t min_key = vminvq_s32(vminq_s32(key_lo, key_hi));
		const int best = (int)(min_key & 7);
		const int best_var = (int)vgetq_lane_s32(vshrq_n_s32(vdupq_n_s32(min_key), 3), 0);
		best_sse = basisu::maximum(constant + sumA + best_var, 0);
		return best;
	}

	static bool analyze_th_neon(uint8x16_t r8, uint8x16_t g8, uint8x16_t b8, const block_stats& st, th_analysis& th)
	{
		if (st.m_sse_total <= 0)
			return false;

		BASIST_ETC2F_SIMD_DISPATCH_HOOK(cETC2FSimd_AnalyzeTH);

		auto dot_u8 = [](uint8x16_t a, uint8x16_t b) -> int
		{
			uint32x4_t s = vpaddlq_u16(vmull_u8(vget_low_u8(a), vget_low_u8(b)));
			s = vpadalq_u16(s, vmull_high_u8(a, b));
			return (int)vaddvq_u32(s);
		};

		const int crr = dot_u8(r8, r8);
		const int cgg = dot_u8(g8, g8);
		const int cbb = dot_u8(b8, b8);
		const int crg = dot_u8(r8, g8);
		const int crb = dot_u8(r8, b8);
		const int cgb = dot_u8(g8, b8);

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

		// Integer axis (<= 11 bits, fits in int16_t) and 16 projections in int32x4
		const int iax = (int)(vx >> 4), iay = (int)(vy >> 4), iaz = (int)(vz >> 4);
		const int16x8_t r_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(r8)));
		const int16x8_t r_hi = vreinterpretq_s16_u16(vmovl_high_u8(r8));
		const int16x8_t g_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(g8)));
		const int16x8_t g_hi = vreinterpretq_s16_u16(vmovl_high_u8(g8));
		const int16x8_t b_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(b8)));
		const int16x8_t b_hi = vreinterpretq_s16_u16(vmovl_high_u8(b8));

		const int16x8_t v_ax = vdupq_n_s16((int16_t)iax);
		const int16x8_t v_ay = vdupq_n_s16((int16_t)iay);
		const int16x8_t v_az = vdupq_n_s16((int16_t)iaz);

		const int32x4_t proj0 = vmlal_s16(vmlal_s16(vmull_s16(vget_low_s16(r_lo), vget_low_s16(v_ax)), vget_low_s16(g_lo), vget_low_s16(v_ay)), vget_low_s16(b_lo), vget_low_s16(v_az));
		const int32x4_t proj1 = vmlal_high_s16(vmlal_high_s16(vmull_high_s16(r_lo, v_ax), g_lo, v_ay), b_lo, v_az);
		const int32x4_t proj2 = vmlal_s16(vmlal_s16(vmull_s16(vget_low_s16(r_hi), vget_low_s16(v_ax)), vget_low_s16(g_hi), vget_low_s16(v_ay)), vget_low_s16(b_hi), vget_low_s16(v_az));
		const int32x4_t proj3 = vmlal_high_s16(vmlal_high_s16(vmull_high_s16(r_hi, v_ax), g_hi, v_ay), b_hi, v_az);

		const int64_t total_proj = (int64_t)sr * iax + (int64_t)sg * iay + (int64_t)sb * iaz;
		int thresh = (int)floor_div64(total_proj, 16);
		uint32x4_t gt0 = vdupq_n_u32(0), gt1 = vdupq_n_u32(0), gt2 = vdupq_n_u32(0), gt3 = vdupq_n_u32(0);
		int n0 = 0, n1 = 0;

		for (int it = 0; it < 2; it++)
		{
			const int32x4_t v_th = vdupq_n_s32(thresh);
			gt0 = vcgtq_s32(proj0, v_th);
			gt1 = vcgtq_s32(proj1, v_th);
			gt2 = vcgtq_s32(proj2, v_th);
			gt3 = vcgtq_s32(proj3, v_th);

			const int32x4_t neg_cnt = vaddq_s32(
				vaddq_s32(vreinterpretq_s32_u32(gt0), vreinterpretq_s32_u32(gt1)),
				vaddq_s32(vreinterpretq_s32_u32(gt2), vreinterpretq_s32_u32(gt3)));
			n1 = -vaddvq_s32(neg_cnt);
			n0 = 16 - n1;
			if ((!n0) || (!n1))
				return false;

			if (!it)
			{
				const int32x4_t s1_v = vaddq_s32(
					vaddq_s32(vandq_s32(proj0, vreinterpretq_s32_u32(gt0)), vandq_s32(proj1, vreinterpretq_s32_u32(gt1))),
					vaddq_s32(vandq_s32(proj2, vreinterpretq_s32_u32(gt2)), vandq_s32(proj3, vreinterpretq_s32_u32(gt3))));
				const int64_t s1 = (int64_t)vaddvq_s32(s1_v);
				const int64_t s0 = total_proj - s1;
				thresh = (int)floor_div64(s0 * n1 + s1 * n0, 2 * (int64_t)n0 * n1);
			}
		}

		// Cluster 1 masks
		const int16x8_t m1_16_lo = vreinterpretq_s16_u16(vcombine_u16(vmovn_u32(gt0), vmovn_u32(gt1)));
		const int16x8_t m1_16_hi = vreinterpretq_s16_u16(vcombine_u16(vmovn_u32(gt2), vmovn_u32(gt3)));
		const uint8x16_t m1_8 = vcombine_u8(vmovn_u16(vreinterpretq_u16_s16(m1_16_lo)), vmovn_u16(vreinterpretq_u16_s16(m1_16_hi)));

		const int n[2] = { n0, n1 };
		const int sum1_r = (int)vaddlvq_u8(vandq_u8(r8, m1_8));
		const int sum1_g = (int)vaddlvq_u8(vandq_u8(g8, m1_8));
		const int sum1_b = (int)vaddlvq_u8(vandq_u8(b8, m1_8));
		const int sum[2][3] = { { sr - sum1_r, sg - sum1_g, sb - sum1_b }, { sum1_r, sum1_g, sum1_b } };

		int hb8[2][3], t0_8[2][3];
		for (uint32_t c = 0; c < 2; c++)
		{
			int mean8[3];
			for (uint32_t ch = 0; ch < 3; ch++)
				mean8[ch] = round_div(sum[c][ch], n[c]);

			etc1f::etc1f_corr_round_444_neon(mean8[0], mean8[1], mean8[2], th.m_base_h[c][0], th.m_base_h[c][1], th.m_base_h[c][2]);

			for (uint32_t ch = 0; ch < 3; ch++)
			{
				th.m_base_t0[c][ch] = q4(mean8[ch]);
				hb8[c][ch] = etc1f::expand4(th.m_base_h[c][ch]);
				t0_8[c][ch] = etc1f::expand4(th.m_base_t0[c][ch]);
			}
		}

		// A/B pass against H bases and T0 single colors
		const uint8x16_t hb_r8 = vbslq_u8(m1_8, vdupq_n_u8((uint8_t)hb8[1][0]), vdupq_n_u8((uint8_t)hb8[0][0]));
		const uint8x16_t hb_g8 = vbslq_u8(m1_8, vdupq_n_u8((uint8_t)hb8[1][1]), vdupq_n_u8((uint8_t)hb8[0][1]));
		const uint8x16_t hb_b8 = vbslq_u8(m1_8, vdupq_n_u8((uint8_t)hb8[1][2]), vdupq_n_u8((uint8_t)hb8[0][2]));

		const int16x8_t dr_lo = vsubq_s16(r_lo, vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(hb_r8))));
		const int16x8_t dr_hi = vsubq_s16(r_hi, vreinterpretq_s16_u16(vmovl_high_u8(hb_r8)));
		const int16x8_t dg_lo = vsubq_s16(g_lo, vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(hb_g8))));
		const int16x8_t dg_hi = vsubq_s16(g_hi, vreinterpretq_s16_u16(vmovl_high_u8(hb_g8)));
		const int16x8_t db_lo = vsubq_s16(b_lo, vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(hb_b8))));
		const int16x8_t db_hi = vsubq_s16(b_hi, vreinterpretq_s16_u16(vmovl_high_u8(hb_b8)));

		const int16x8_t absB_lo = vabsq_s16(vaddq_s16(vaddq_s16(dr_lo, dg_lo), db_lo));
		const int16x8_t absB_hi = vabsq_s16(vaddq_s16(vaddq_s16(dr_hi, dg_hi), db_hi));
		const int sumAbsB_tot = (int)vaddlvq_s16(vaddq_s16(absB_lo, absB_hi));
		const int sumAbsB_1 = (int)vaddlvq_s16(vaddq_s16(vandq_s16(absB_lo, m1_16_lo), vandq_s16(absB_hi, m1_16_hi)));
		const int sumAbsB[2] = { sumAbsB_tot - sumAbsB_1, sumAbsB_1 };

		const uint8x16_t ad_r8 = vabdq_u8(r8, hb_r8);
		const uint8x16_t ad_g8 = vabdq_u8(g8, hb_g8);
		const uint8x16_t ad_b8 = vabdq_u8(b8, hb_b8);
		const int sumA_tot = dot_u8(ad_r8, ad_r8) + dot_u8(ad_g8, ad_g8) + dot_u8(ad_b8, ad_b8);
		const uint8x16_t ad_r1 = vandq_u8(ad_r8, m1_8), ad_g1 = vandq_u8(ad_g8, m1_8), ad_b1 = vandq_u8(ad_b8, m1_8);
		const int sumA_1 = dot_u8(ad_r1, ad_r1) + dot_u8(ad_g1, ad_g1) + dot_u8(ad_b1, ad_b1);
		const int sumA[2] = { sumA_tot - sumA_1, sumA_1 };

		const uint8x16_t t0_r8 = vbslq_u8(m1_8, vdupq_n_u8((uint8_t)t0_8[1][0]), vdupq_n_u8((uint8_t)t0_8[0][0]));
		const uint8x16_t t0_g8 = vbslq_u8(m1_8, vdupq_n_u8((uint8_t)t0_8[1][1]), vdupq_n_u8((uint8_t)t0_8[0][1]));
		const uint8x16_t t0_b8 = vbslq_u8(m1_8, vdupq_n_u8((uint8_t)t0_8[1][2]), vdupq_n_u8((uint8_t)t0_8[0][2]));

		const uint8x16_t td_r8 = vabdq_u8(r8, t0_r8);
		const uint8x16_t td_g8 = vabdq_u8(g8, t0_g8);
		const uint8x16_t td_b8 = vabdq_u8(b8, t0_b8);
		const int sumA_t0_tot = dot_u8(td_r8, td_r8) + dot_u8(td_g8, td_g8) + dot_u8(td_b8, td_b8);
		const uint8x16_t td_r1 = vandq_u8(td_r8, m1_8), td_g1 = vandq_u8(td_g8, m1_8), td_b1 = vandq_u8(td_b8, m1_8);
		const int sumA_t0_1 = dot_u8(td_r1, td_r1) + dot_u8(td_g1, td_g1) + dot_u8(td_b1, td_b1);
		const int sumA_t0[2] = { sumA_t0_tot - sumA_t0_1, sumA_t0_1 };

		th.m_d_h = best_distance_neon(sumA_tot, sumAbsB_tot, 16, 0, th.m_est_h);

		int est_t[2], d_t[2];
		for (int k = 0; k < 2; k++)
			d_t[k] = best_distance_neon(sumA[k ^ 1], sumAbsB[k ^ 1], n[k ^ 1], sumA_t0[k], est_t[k]);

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

	static uint32_t finish_th_neon(uint8x16_t r8, uint8x16_t g8, uint8x16_t b8, const th_analysis& th, bool t_mode, int tight, int d_idx, uint64_t& out_block)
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

		auto eval_pal = [&](uint32_t s, uint32x4_t& k0, uint32x4_t& k1, uint32x4_t& k2, uint32x4_t& k3)
		{
			const uint8x16_t dr = vabdq_u8(r8, vdupq_n_u8((uint8_t)pal[s][0]));
			const uint8x16_t dg = vabdq_u8(g8, vdupq_n_u8((uint8_t)pal[s][1]));
			const uint8x16_t db = vabdq_u8(b8, vdupq_n_u8((uint8_t)pal[s][2]));

			const uint16x8_t dr2_lo = vmull_u8(vget_low_u8(dr), vget_low_u8(dr)), dr2_hi = vmull_high_u8(dr, dr);
			const uint16x8_t dg2_lo = vmull_u8(vget_low_u8(dg), vget_low_u8(dg)), dg2_hi = vmull_high_u8(dg, dg);
			const uint16x8_t db2_lo = vmull_u8(vget_low_u8(db), vget_low_u8(db)), db2_hi = vmull_high_u8(db, db);

			const uint32x4_t e0 = vaddw_u16(vaddl_u16(vget_low_u16(dr2_lo), vget_low_u16(dg2_lo)), vget_low_u16(db2_lo));
			const uint32x4_t e1 = vaddw_high_u16(vaddl_high_u16(dr2_lo, dg2_lo), db2_lo);
			const uint32x4_t e2 = vaddw_u16(vaddl_u16(vget_low_u16(dr2_hi), vget_low_u16(dg2_hi)), vget_low_u16(db2_hi));
			const uint32x4_t e3 = vaddw_high_u16(vaddl_high_u16(dr2_hi, dg2_hi), db2_hi);

			const uint32x4_t vs = vdupq_n_u32(s);
			k0 = vorrq_u32(vshlq_n_u32(e0, 2), vs);
			k1 = vorrq_u32(vshlq_n_u32(e1, 2), vs);
			k2 = vorrq_u32(vshlq_n_u32(e2, 2), vs);
			k3 = vorrq_u32(vshlq_n_u32(e3, 2), vs);
		};

		uint32x4_t best0, best1, best2, best3;
		eval_pal(0, best0, best1, best2, best3);
		for (uint32_t s = 1; s < 4; s++)
		{
			uint32x4_t k0, k1, k2, k3;
			eval_pal(s, k0, k1, k2, k3);
			best0 = vminq_u32(best0, k0);
			best1 = vminq_u32(best1, k1);
			best2 = vminq_u32(best2, k2);
			best3 = vminq_u32(best3, k3);
		}

		const uint32x4_t sse_v = vaddq_u32(
			vaddq_u32(vshrq_n_u32(best0, 2), vshrq_n_u32(best1, 2)),
			vaddq_u32(vshrq_n_u32(best2, 2), vshrq_n_u32(best3, 2)));
		const uint32_t sse = vaddvq_u32(sse_v);

		const uint16x8_t s01 = vcombine_u16(vmovn_u32(best0), vmovn_u32(best1));
		const uint16x8_t s23 = vcombine_u16(vmovn_u32(best2), vmovn_u32(best3));
		const uint8x16_t sels8 = vandq_u8(vcombine_u8(vmovn_u16(s01), vmovn_u16(s23)), vdupq_n_u8(3));

		static const uint8_t s_trans[16] = { 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15 };
		static const uint8_t s_bits[16] = { 1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128 };
		const uint8x16_t st = vqtbl1q_u8(sels8, vld1q_u8(s_trans));
		const uint8x16_t k_bits = vld1q_u8(s_bits);

		const uint8x16_t l_a = vandq_u8(vtstq_u8(st, vdupq_n_u8(1)), k_bits);
		const uint8x16_t m_a = vandq_u8(vtstq_u8(st, vdupq_n_u8(2)), k_bits);
		const uint8x16_t p1_v = vpaddq_u8(l_a, m_a);
		const uint8x16_t p2_v = vpaddq_u8(p1_v, p1_v);
		const uint8x16_t p3_v = vpaddq_u8(p2_v, p2_v);
		// Little-endian bytes [lsb_lo, lsb_hi, msb_lo, msb_hi] == (msb << 16) | lsb.
		const uint64_t sel_bits = (uint64_t)vgetq_lane_u32(vreinterpretq_u32_u8(p3_v), 0);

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

	static uint32_t fit_th_neon(uint8x16_t r8, uint8x16_t g8, uint8x16_t b8, const th_analysis& th, bool t_mode, int tight, int d, bool saturated, uint64_t& out_block)
	{
		out_block = 0;
		uint32_t best = finish_th_neon(r8, g8, b8, th, t_mode, tight, d, out_block);
		if (best == UINT32_MAX)
		{
			d ^= 1;
			best = finish_th_neon(r8, g8, b8, th, t_mode, tight, d, out_block);
		}

		if (saturated)
		{
			for (int nd = d - 1; nd <= d + 1; nd += 2)
			{
				if ((nd < 0) || (nd > 7))
					continue;

				uint64_t blk = 0;
				const uint32_t e = finish_th_neon(r8, g8, b8, th, t_mode, tight, nd, blk);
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

	static void solid_search_neon(int r, int g, int b, solid_pick& pk)
	{
		static_assert(etc1f::NUM_SOLID_MODS == 4, "solid_search_neon assumes 4x4=16 solid ETC1 entries");
		static_assert(etc1f::NUM_SOLID_TH == 17, "solid_search_neon assumes 17 solid T/H entries");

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

		auto sum3_u8_to_u16_keys = [](const uint8_t* pr, const uint8_t* pg, const uint8_t* pb, uint8x16_t mask_u8, uint16x8_t rank_lo, uint16x8_t rank_hi) -> uint16x8_t
		{
			const uint8x16_t vr = vandq_u8(vld1q_u8(pr), mask_u8);
			const uint8x16_t vg = vandq_u8(vld1q_u8(pg), mask_u8);
			const uint8x16_t vb = vandq_u8(vld1q_u8(pb), mask_u8);

			const uint16x8_t s_lo = vaddw_u8(vaddl_u8(vget_low_u8(vr), vget_low_u8(vg)), vget_low_u8(vb));
			const uint16x8_t s_hi = vaddw_high_u8(vaddl_high_u8(vr, vg), vb);

			const uint16x8_t k_lo = vorrq_u16(vshlq_n_u16(s_lo, 6), rank_lo);
			const uint16x8_t k_hi = vorrq_u16(vshlq_n_u16(s_hi, 6), rank_hi);
			return vminq_u16(k_lo, k_hi);
		};

		static const uint16_t s_r5_lo[8] = { 1, 3, 5, 7, 9, 11, 13, 15 };
		static const uint16_t s_r5_hi[8] = { 17, 19, 21, 23, 25, 27, 29, 31 };
		static const uint16_t s_r4_lo[8] = { 2, 4, 6, 8, 10, 12, 14, 16 };
		static const uint16_t s_r4_hi[8] = { 18, 20, 22, 24, 26, 28, 30, 32 };
		static const uint16_t s_rt_lo[8] = { 33, 34, 35, 36, 37, 38, 39, 40 };
		static const uint16_t s_rt_hi[8] = { 41, 42, 43, 44, 45, 46, 47, 48 };

		const uint8x16_t k_ff = vdupq_n_u8(0xFF);
		const uint8x16_t k_0f = vdupq_n_u8(0x0F);

		const uint16x8_t m5 = sum3_u8_to_u16_keys(
			&etc1f::g_solid8_5_err[r][0][0], &etc1f::g_solid8_5_err[g][0][0], &etc1f::g_solid8_5_err[b][0][0], k_ff,
			vld1q_u16(s_r5_lo), vld1q_u16(s_r5_hi));
		const uint16x8_t m4 = sum3_u8_to_u16_keys(
			&etc1f::g_solid8_4_err[r][0][0], &etc1f::g_solid8_4_err[g][0][0], &etc1f::g_solid8_4_err[b][0][0], k_ff,
			vld1q_u16(s_r4_lo), vld1q_u16(s_r4_hi));
		const uint16x8_t mt = sum3_u8_to_u16_keys(
			&etc1f::g_solid8_th[r][0], &etc1f::g_solid8_th[g][0], &etc1f::g_solid8_th[b][0], k_0f,
			vld1q_u16(s_rt_lo), vld1q_u16(s_rt_hi));

		uint32_t best_key = planar_err << 6;
		const uint32_t vec_min = (uint32_t)vminvq_u16(vminq_u16(vminq_u16(m5, m4), mt));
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

	static uint32_t pack_solid_no_hint_neon(uint8_t* pBlock, int r, int g, int b, pack_etc1_etc2_state& state)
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
		solid_search_neon(r, g, b, pk);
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

	static uint32_t exact_mean_search_neon(const int S[3], uint32_t lb, int v[3], solid_pick& pk)
	{
		static_assert(etc1f::NUM_SOLID_MODS == 4, "exact_mean_search_neon assumes 4x4=16 solid ETC1 entries");
		static_assert(etc1f::NUM_SOLID_TH == 17, "exact_mean_search_neon assumes 17 solid T/H entries");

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

		const int16x8_t vSr = vdupq_n_s16((int16_t)S[0]);
		const int16x8_t vSg = vdupq_n_s16((int16_t)S[1]);
		const int16x8_t vSb = vdupq_n_s16((int16_t)S[2]);

		auto eval_16 = [&](const uint8_t* pLoR, const uint8_t* pHiR,
			const uint8_t* pLoG, const uint8_t* pHiG,
			const uint8_t* pLoB, const uint8_t* pHiB,
			uint32x4_t r0, uint32x4_t r1, uint32x4_t r2, uint32x4_t r3) -> uint32x4_t
		{
			const uint8x16_t loR = vld1q_u8(pLoR), hiR = vld1q_u8(pHiR);
			const uint8x16_t loG = vld1q_u8(pLoG), hiG = vld1q_u8(pHiG);
			const uint8x16_t loB = vld1q_u8(pLoB), hiB = vld1q_u8(pHiB);

			auto min_abs8 = [](uint16x8_t a16, uint16x8_t b16, int16x8_t vS) -> int16x8_t
			{
				const int16x8_t da = vabdq_s16(vreinterpretq_s16_u16(vshlq_n_u16(a16, 4)), vS);
				const int16x8_t db = vabdq_s16(vreinterpretq_s16_u16(vshlq_n_u16(b16, 4)), vS);
				return vminq_s16(da, db);
			};

			auto eval_half = [](int16x8_t mr, int16x8_t mg, int16x8_t mb, uint32x4_t ra, uint32x4_t rb) -> uint32x4_t
			{
				const int32x4_t ea = vmlal_s16(vmlal_s16(vmull_s16(vget_low_s16(mr), vget_low_s16(mr)), vget_low_s16(mg), vget_low_s16(mg)), vget_low_s16(mb), vget_low_s16(mb));
				const int32x4_t eb = vmlal_high_s16(vmlal_high_s16(vmull_high_s16(mr, mr), mg, mg), mb, mb);
				const uint32x4_t ka = vorrq_u32(vshlq_n_u32(vreinterpretq_u32_s32(ea), 6), ra);
				const uint32x4_t kb = vorrq_u32(vshlq_n_u32(vreinterpretq_u32_s32(eb), 6), rb);
				return vminq_u32(ka, kb);
			};

			const int16x8_t mr0 = min_abs8(vmovl_u8(vget_low_u8(loR)), vmovl_u8(vget_low_u8(hiR)), vSr);
			const int16x8_t mg0 = min_abs8(vmovl_u8(vget_low_u8(loG)), vmovl_u8(vget_low_u8(hiG)), vSg);
			const int16x8_t mb0 = min_abs8(vmovl_u8(vget_low_u8(loB)), vmovl_u8(vget_low_u8(hiB)), vSb);
			const uint32x4_t m01 = eval_half(mr0, mg0, mb0, r0, r1);

			const int16x8_t mr1 = min_abs8(vmovl_high_u8(loR), vmovl_high_u8(hiR), vSr);
			const int16x8_t mg1 = min_abs8(vmovl_high_u8(loG), vmovl_high_u8(hiG), vSg);
			const int16x8_t mb1 = min_abs8(vmovl_high_u8(loB), vmovl_high_u8(hiB), vSb);
			const uint32x4_t m23 = eval_half(mr1, mg1, mb1, r2, r3);

			return vminq_u32(m01, m23);
		};

		static const uint32_t s_r5_0[4] = { 1, 3, 5, 7 }, s_r5_1[4] = { 9, 11, 13, 15 }, s_r5_2[4] = { 17, 19, 21, 23 }, s_r5_3[4] = { 25, 27, 29, 31 };
		static const uint32_t s_r4_0[4] = { 2, 4, 6, 8 }, s_r4_1[4] = { 10, 12, 14, 16 }, s_r4_2[4] = { 18, 20, 22, 24 }, s_r4_3[4] = { 26, 28, 30, 32 };
		static const uint32_t s_rt_0[4] = { 33, 34, 35, 36 }, s_rt_1[4] = { 37, 38, 39, 40 }, s_rt_2[4] = { 41, 42, 43, 44 }, s_rt_3[4] = { 45, 46, 47, 48 };

		const uint32x4_t m5 = eval_16(
			&g_solid_dec5[lo[0]][0][0], &g_solid_dec5[hi[0]][0][0],
			&g_solid_dec5[lo[1]][0][0], &g_solid_dec5[hi[1]][0][0],
			&g_solid_dec5[lo[2]][0][0], &g_solid_dec5[hi[2]][0][0],
			vld1q_u32(s_r5_0), vld1q_u32(s_r5_1), vld1q_u32(s_r5_2), vld1q_u32(s_r5_3));

		const uint32x4_t m4 = eval_16(
			&g_solid_dec4[lo[0]][0][0], &g_solid_dec4[hi[0]][0][0],
			&g_solid_dec4[lo[1]][0][0], &g_solid_dec4[hi[1]][0][0],
			&g_solid_dec4[lo[2]][0][0], &g_solid_dec4[hi[2]][0][0],
			vld1q_u32(s_r4_0), vld1q_u32(s_r4_1), vld1q_u32(s_r4_2), vld1q_u32(s_r4_3));

		const uint32x4_t mt = eval_16(
			&g_solid_decT[lo[0]][0], &g_solid_decT[hi[0]][0],
			&g_solid_decT[lo[1]][0], &g_solid_decT[hi[1]][0],
			&g_solid_decT[lo[2]][0], &g_solid_decT[hi[2]][0],
			vld1q_u32(s_rt_0), vld1q_u32(s_rt_1), vld1q_u32(s_rt_2), vld1q_u32(s_rt_3));

		uint32_t best_key = best << 6;
		const uint32_t vec_min = vminvq_u32(vminq_u32(vminq_u32(m5, m4), mt));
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

	static uint32_t try_near_solid_neon(uint8_t* pBlock, const color_rgba* pPixels, const block_stats& st, int out_sse)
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
		const uint32_t score = exact_mean_search_neon(st.m_sum, (uint32_t)(lb16 - st.m_sse16), v, pk);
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
	// Top-level baseline ARMv8-A NEON encoder (100% bit-exact with scalar pack_etc2_internal)

	static uint32_t pack_etc2_internal_neon(uint8_t* pBlock, const color_rgba* pPixels, pack_etc1_etc2_state& etc1_state, bool high_quality, const uint8_t* pHint)
	{
		const pack_params& p = high_quality ? g_hq_params : g_default_params;

		// Deinterleave 16 RGBA pixels into R, G, B (alpha ignored) via 2x vld2q_u8 + 3x vuzp.
		// NOTE: Do NOT simplify to vld4q_u8 — MSVC 19.52 (VS 2026) ARM64 hits C1001 ICE when a vld4q_u8
		// component stays live across an early-return branch and a subsequent call.
		const uint8_t* pSrc = reinterpret_cast<const uint8_t*>(pPixels);
		const uint8x16x2_t px_lo = vld2q_u8(pSrc);
		const uint8x16x2_t px_hi = vld2q_u8(pSrc + 32);
		const uint8x16_t r8 = vuzp1q_u8(px_lo.val[0], px_hi.val[0]);
		const uint8x16_t g8 = vuzp1q_u8(px_lo.val[1], px_hi.val[1]);
		const uint8x16_t b8 = vuzp2q_u8(px_lo.val[0], px_hi.val[0]);

		uint8_t hint_blk[8];
		const bool have_hint = (pHint != nullptr);
		int hint_sse = -1;
		if (have_hint)
		{
			memcpy(hint_blk, pHint, 8);
			hint_sse = (int)etc1_block_sse_neon(hint_blk, r8, g8, b8);
		}

		// RGB-only solid block check (alpha ignored)
		{
			const uint8x16_t dr = veorq_u8(r8, vdupq_laneq_u8(r8, 0));
			const uint8x16_t dg = veorq_u8(g8, vdupq_laneq_u8(g8, 0));
			const uint8x16_t db = veorq_u8(b8, vdupq_laneq_u8(b8, 0));
			const uint8x16_t d = vorrq_u8(vorrq_u8(dr, dg), db);
			if (vmaxvq_u32(vreinterpretq_u32_u8(d)) == 0)
			{
				const int r0 = (int)vgetq_lane_u8(r8, 0);
				const int g0 = (int)vgetq_lane_u8(g8, 0);
				const int b0 = (int)vgetq_lane_u8(b8, 0);

				if (!have_hint)
					return pack_solid_no_hint_neon(pBlock, r0, g0, b0, etc1_state);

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
		compute_stats_neon(r8, g8, b8, st);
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
				etc1_sse = (int)etc1_block_sse_neon(pBlock, r8, g8, b8);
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
				take = (int)planar_sse_neon(o, h, v, r8, g8, b8) < get_etc1_sse();
			else if (clamped)
				take = false;
			else if (flat)
			{
				const int e = (int)planar_sse_neon(o, h, v, r8, g8, b8);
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
		if ((want_th) && (analyze_th_neon(r8, g8, b8, st, th)) && (lt_k_pred(basisu::minimum(th.m_est_t, th.m_est_h), p.m_th_k, pred_q)))
		{
			uint32_t best = UINT32_MAX;
			uint64_t best_blk = 0;

			if ((p.m_th_fit_both) || (th.m_est_t <= th.m_est_h))
			{
				uint64_t blk = 0;
				uint32_t e = fit_th_neon(r8, g8, b8, th, true, th.m_tight, th.m_d_t, th.m_sat_t, blk);
				if (p.m_th_fit_both)
				{
					uint64_t blk2 = 0;
					const uint32_t e2 = fit_th_neon(r8, g8, b8, th, true, th.m_tight ^ 1, th.m_d_t_other, true, blk2);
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
				const uint32_t e = fit_th_neon(r8, g8, b8, th, false, th.m_tight, th.m_d_h, th.m_sat_h, blk);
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
				mode = try_near_solid_neon(pBlock, pPixels, st, get_etc1_sse());
		}

		return mode;
	}
