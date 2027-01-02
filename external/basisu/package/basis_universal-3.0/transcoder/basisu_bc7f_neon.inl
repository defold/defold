// basisu_bc7f_neon.inl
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
// Bit-exact AArch64 NEON kernels for bc7f (included inside namespace basist::bc7f
// under #if BASISD_TRANSCODER_NEON, dispatched at runtime via g_transcoder_use_simd).

	// Horizontal sum of 4 int32x4 vectors into one int32x4: { sum(v0), sum(v1), sum(v2), sum(v3) }.
	static BASISU_FORCE_INLINE int32x4_t bc7f_hsum4_s32_neon(int32x4_t v0, int32x4_t v1, int32x4_t v2, int32x4_t v3)
	{
		const int32x4_t t01 = vpaddq_s32(v0, v1);
		const int32x4_t t23 = vpaddq_s32(v2, v3);
		return vpaddq_s32(t01, t23);
	}

	// Horizontal sum of 2 int32x4 vectors stored directly to dst[0..1].
	static BASISU_FORCE_INLINE void bc7f_hsum2_store_s32_neon(int* pDst, int32x4_t v0, int32x4_t v1)
	{
		const int32x4_t t = vpaddq_s32(v0, v1);
		vst1_s32(pDst, vget_low_s32(vpaddq_s32(t, t)));
	}

	// Accumulate 16-lane signed int16 dot product (a_lo, a_hi) . (b_lo, b_hi) into int32x4.
	// Inputs are bounded by [-255, +255], so each 4-term lane stays within +/-260100 (no overflow).
	static BASISU_FORCE_INLINE int32x4_t bc7f_dot16_s16_acc_neon(
		int16x8_t a_lo, int16x8_t a_hi,
		int16x8_t b_lo, int16x8_t b_hi)
	{
		int32x4_t acc = vmull_s16(vget_low_s16(a_lo), vget_low_s16(b_lo));
		acc = vmlal_high_s16(acc, a_lo, b_lo);
		acc = vmlal_s16(acc, vget_low_s16(a_hi), vget_low_s16(b_hi));
		acc = vmlal_high_s16(acc, a_hi, b_hi);
		return acc;
	}

	static BASISU_FORCE_INLINE uint8x16_t bc7f_weight_tab_neon(uint32_t num_weights)
	{
		static const uint8_t k_w16[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };
		static const uint8_t k_w8[16]  = { 0, 9, 18, 27, 37, 46, 55, 64, 0, 0, 0, 0, 0, 0, 0, 0 };
		static const uint8_t k_w4[16]  = { 0, 21, 43, 64, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
		if (num_weights == 16)
			return vld1q_u8(k_w16);
		if (num_weights == 8)
			return vld1q_u8(k_w8);
		BASIST_ASSERT(num_weights == 4);
		return vld1q_u8(k_w4);
	}

	static BASISD_BC7F_NOINLINE void stats_and_icov_rgb_neon(
		const color_rgba* pPixels,
		int& total_r, int& total_g, int& total_b,
		int& min_r, int& min_g, int& min_b,
		int& max_r, int& max_g, int& max_b,
		int& mean_r, int& mean_g, int& mean_b,
		int icov[6])
	{
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_StatsIcovRGB);
		const uint8x16x4_t px = vld4q_u8(reinterpret_cast<const uint8_t*>(pPixels));
		const uint8x16_t r8 = px.val[0];
		const uint8x16_t g8 = px.val[1];
		const uint8x16_t b8 = px.val[2];

		total_r = (int)vaddlvq_u8(r8);
		total_g = (int)vaddlvq_u8(g8);
		total_b = (int)vaddlvq_u8(b8);

		min_r = (int)vminvq_u8(r8); max_r = (int)vmaxvq_u8(r8);
		min_g = (int)vminvq_u8(g8); max_g = (int)vmaxvq_u8(g8);
		min_b = (int)vminvq_u8(b8); max_b = (int)vmaxvq_u8(b8);

		mean_r = (total_r + 8) >> 4;
		mean_g = (total_g + 8) >> 4;
		mean_b = (total_b + 8) >> 4;

		const int16x8_t vmr = vdupq_n_s16((int16_t)mean_r);
		const int16x8_t vmg = vdupq_n_s16((int16_t)mean_g);
		const int16x8_t vmb = vdupq_n_s16((int16_t)mean_b);

		const int16x8_t r_lo = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(r8))), vmr);
		const int16x8_t r_hi = vsubq_s16(vreinterpretq_s16_u16(vmovl_high_u8(r8)), vmr);
		const int16x8_t g_lo = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(g8))), vmg);
		const int16x8_t g_hi = vsubq_s16(vreinterpretq_s16_u16(vmovl_high_u8(g8)), vmg);
		const int16x8_t b_lo = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(b8))), vmb);
		const int16x8_t b_hi = vsubq_s16(vreinterpretq_s16_u16(vmovl_high_u8(b8)), vmb);

		const int32x4_t c0 = bc7f_dot16_s16_acc_neon(r_lo, r_hi, r_lo, r_hi);
		const int32x4_t c1 = bc7f_dot16_s16_acc_neon(r_lo, r_hi, g_lo, g_hi);
		const int32x4_t c2 = bc7f_dot16_s16_acc_neon(r_lo, r_hi, b_lo, b_hi);
		const int32x4_t c3 = bc7f_dot16_s16_acc_neon(g_lo, g_hi, g_lo, g_hi);
		const int32x4_t c4 = bc7f_dot16_s16_acc_neon(g_lo, g_hi, b_lo, b_hi);
		const int32x4_t c5 = bc7f_dot16_s16_acc_neon(b_lo, b_hi, b_lo, b_hi);

		vst1q_s32(icov, bc7f_hsum4_s32_neon(c0, c1, c2, c3));
		bc7f_hsum2_store_s32_neon(icov + 4, c4, c5);
	}

	static BASISD_BC7F_NOINLINE void stats_and_icov_rgb_a_neon(
		const color_rgba* pPixels,
		int& total_r, int& total_g, int& total_b, int& total_a,
		int& min_a, int& max_a,
		int icov[6])
	{
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_StatsIcovRGB_A);
		const uint8x16x4_t px = vld4q_u8(reinterpret_cast<const uint8_t*>(pPixels));
		const uint8x16_t r8 = px.val[0];
		const uint8x16_t g8 = px.val[1];
		const uint8x16_t b8 = px.val[2];
		const uint8x16_t a8 = px.val[3];

		total_r = (int)vaddlvq_u8(r8);
		total_g = (int)vaddlvq_u8(g8);
		total_b = (int)vaddlvq_u8(b8);
		total_a = (int)vaddlvq_u8(a8);

		min_a = (int)vminvq_u8(a8);
		max_a = (int)vmaxvq_u8(a8);

		const int mean_r = (total_r + 8) >> 4;
		const int mean_g = (total_g + 8) >> 4;
		const int mean_b = (total_b + 8) >> 4;

		const int16x8_t vmr = vdupq_n_s16((int16_t)mean_r);
		const int16x8_t vmg = vdupq_n_s16((int16_t)mean_g);
		const int16x8_t vmb = vdupq_n_s16((int16_t)mean_b);

		const int16x8_t r_lo = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(r8))), vmr);
		const int16x8_t r_hi = vsubq_s16(vreinterpretq_s16_u16(vmovl_high_u8(r8)), vmr);
		const int16x8_t g_lo = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(g8))), vmg);
		const int16x8_t g_hi = vsubq_s16(vreinterpretq_s16_u16(vmovl_high_u8(g8)), vmg);
		const int16x8_t b_lo = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(b8))), vmb);
		const int16x8_t b_hi = vsubq_s16(vreinterpretq_s16_u16(vmovl_high_u8(b8)), vmb);

		const int32x4_t c0 = bc7f_dot16_s16_acc_neon(r_lo, r_hi, r_lo, r_hi);
		const int32x4_t c1 = bc7f_dot16_s16_acc_neon(r_lo, r_hi, g_lo, g_hi);
		const int32x4_t c2 = bc7f_dot16_s16_acc_neon(r_lo, r_hi, b_lo, b_hi);
		const int32x4_t c3 = bc7f_dot16_s16_acc_neon(g_lo, g_hi, g_lo, g_hi);
		const int32x4_t c4 = bc7f_dot16_s16_acc_neon(g_lo, g_hi, b_lo, b_hi);
		const int32x4_t c5 = bc7f_dot16_s16_acc_neon(b_lo, b_hi, b_lo, b_hi);

		vst1q_s32(icov, bc7f_hsum4_s32_neon(c0, c1, c2, c3));
		bc7f_hsum2_store_s32_neon(icov + 4, c4, c5);
	}

	static BASISD_BC7F_NOINLINE void stats_and_icov_rgba_neon(
		const color_rgba* pPixels,
		int& total_r, int& total_g, int& total_b, int& total_a,
		int& min_r, int& min_g, int& min_b, int& min_a,
		int& max_r, int& max_g, int& max_b, int& max_a,
		int& mean_r, int& mean_g, int& mean_b, int& mean_a,
		int icov4[10])
	{
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_StatsIcovRGBA);
		const uint8x16x4_t px = vld4q_u8(reinterpret_cast<const uint8_t*>(pPixels));
		const uint8x16_t r8 = px.val[0];
		const uint8x16_t g8 = px.val[1];
		const uint8x16_t b8 = px.val[2];
		const uint8x16_t a8 = px.val[3];

		total_r = (int)vaddlvq_u8(r8);
		total_g = (int)vaddlvq_u8(g8);
		total_b = (int)vaddlvq_u8(b8);
		total_a = (int)vaddlvq_u8(a8);

		min_r = (int)vminvq_u8(r8); max_r = (int)vmaxvq_u8(r8);
		min_g = (int)vminvq_u8(g8); max_g = (int)vmaxvq_u8(g8);
		min_b = (int)vminvq_u8(b8); max_b = (int)vmaxvq_u8(b8);
		min_a = (int)vminvq_u8(a8); max_a = (int)vmaxvq_u8(a8);

		mean_r = (total_r + 8) >> 4;
		mean_g = (total_g + 8) >> 4;
		mean_b = (total_b + 8) >> 4;
		mean_a = (total_a + 8) >> 4;

		const int16x8_t vmr = vdupq_n_s16((int16_t)mean_r);
		const int16x8_t vmg = vdupq_n_s16((int16_t)mean_g);
		const int16x8_t vmb = vdupq_n_s16((int16_t)mean_b);
		const int16x8_t vma = vdupq_n_s16((int16_t)mean_a);

		const int16x8_t r_lo = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(r8))), vmr);
		const int16x8_t r_hi = vsubq_s16(vreinterpretq_s16_u16(vmovl_high_u8(r8)), vmr);
		const int16x8_t g_lo = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(g8))), vmg);
		const int16x8_t g_hi = vsubq_s16(vreinterpretq_s16_u16(vmovl_high_u8(g8)), vmg);
		const int16x8_t b_lo = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(b8))), vmb);
		const int16x8_t b_hi = vsubq_s16(vreinterpretq_s16_u16(vmovl_high_u8(b8)), vmb);
		const int16x8_t a_lo = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(a8))), vma);
		const int16x8_t a_hi = vsubq_s16(vreinterpretq_s16_u16(vmovl_high_u8(a8)), vma);

		const int32x4_t c0 = bc7f_dot16_s16_acc_neon(r_lo, r_hi, r_lo, r_hi);
		const int32x4_t c1 = bc7f_dot16_s16_acc_neon(r_lo, r_hi, g_lo, g_hi);
		const int32x4_t c2 = bc7f_dot16_s16_acc_neon(r_lo, r_hi, b_lo, b_hi);
		const int32x4_t c3 = bc7f_dot16_s16_acc_neon(r_lo, r_hi, a_lo, a_hi);
		const int32x4_t c4 = bc7f_dot16_s16_acc_neon(g_lo, g_hi, g_lo, g_hi);
		const int32x4_t c5 = bc7f_dot16_s16_acc_neon(g_lo, g_hi, b_lo, b_hi);
		const int32x4_t c6 = bc7f_dot16_s16_acc_neon(g_lo, g_hi, a_lo, a_hi);
		const int32x4_t c7 = bc7f_dot16_s16_acc_neon(b_lo, b_hi, b_lo, b_hi);
		const int32x4_t c8 = bc7f_dot16_s16_acc_neon(b_lo, b_hi, a_lo, a_hi);
		const int32x4_t c9 = bc7f_dot16_s16_acc_neon(a_lo, a_hi, a_lo, a_hi);

		vst1q_s32(icov4 + 0, bc7f_hsum4_s32_neon(c0, c1, c2, c3));
		vst1q_s32(icov4 + 4, bc7f_hsum4_s32_neon(c4, c5, c6, c7));
		bc7f_hsum2_store_s32_neon(icov4 + 8, c8, c9);
	}

	template<bool USE_ALPHA>
	static BASISD_BC7F_NOINLINE void project_minmax_neon(
		const color_rgba* pPixels,
		int ax_r, int ax_g, int ax_b, int ax_a,
		int& low_c, int& high_c)
	{
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_ProjectMinMax);
		BASIST_ASSERT((ax_r >= -32768) && (ax_r <= 32767));
		BASIST_ASSERT((ax_g >= -32768) && (ax_g <= 32767));
		BASIST_ASSERT((ax_b >= -32768) && (ax_b <= 32767));
		BASIST_ASSERT((ax_a >= -32768) && (ax_a <= 32767));

		const uint8x16x4_t px = vld4q_u8(reinterpret_cast<const uint8_t*>(pPixels));
		const int16x8_t r_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(px.val[0])));
		const int16x8_t r_hi = vreinterpretq_s16_u16(vmovl_high_u8(px.val[0]));
		const int16x8_t g_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(px.val[1])));
		const int16x8_t g_hi = vreinterpretq_s16_u16(vmovl_high_u8(px.val[1]));
		const int16x8_t b_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(px.val[2])));
		const int16x8_t b_hi = vreinterpretq_s16_u16(vmovl_high_u8(px.val[2]));

		const int16x8_t v_ar8 = vdupq_n_s16((int16_t)ax_r);
		const int16x8_t v_ag8 = vdupq_n_s16((int16_t)ax_g);
		const int16x8_t v_ab8 = vdupq_n_s16((int16_t)ax_b);

		int32x4_t d0 = vmull_s16(vget_low_s16(r_lo), vget_low_s16(v_ar8));
		d0 = vmlal_s16(d0, vget_low_s16(g_lo), vget_low_s16(v_ag8));
		d0 = vmlal_s16(d0, vget_low_s16(b_lo), vget_low_s16(v_ab8));

		int32x4_t d1 = vmull_high_s16(r_lo, v_ar8);
		d1 = vmlal_high_s16(d1, g_lo, v_ag8);
		d1 = vmlal_high_s16(d1, b_lo, v_ab8);

		int32x4_t d2 = vmull_s16(vget_low_s16(r_hi), vget_low_s16(v_ar8));
		d2 = vmlal_s16(d2, vget_low_s16(g_hi), vget_low_s16(v_ag8));
		d2 = vmlal_s16(d2, vget_low_s16(b_hi), vget_low_s16(v_ab8));

		int32x4_t d3 = vmull_high_s16(r_hi, v_ar8);
		d3 = vmlal_high_s16(d3, g_hi, v_ag8);
		d3 = vmlal_high_s16(d3, b_hi, v_ab8);

		if (USE_ALPHA)
		{
			const int16x8_t a_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(px.val[3])));
			const int16x8_t a_hi = vreinterpretq_s16_u16(vmovl_high_u8(px.val[3]));
			const int16x8_t v_aa8 = vdupq_n_s16((int16_t)ax_a);
			d0 = vmlal_s16(d0, vget_low_s16(a_lo), vget_low_s16(v_aa8));
			d1 = vmlal_high_s16(d1, a_lo, v_aa8);
			d2 = vmlal_s16(d2, vget_low_s16(a_hi), vget_low_s16(v_aa8));
			d3 = vmlal_high_s16(d3, a_hi, v_aa8);
		}

		static const int32_t k_idx0[4] = { 0, 1, 2, 3 };
		static const int32_t k_idx1[4] = { 4, 5, 6, 7 };
		static const int32_t k_idx2[4] = { 8, 9, 10, 11 };
		static const int32_t k_idx3[4] = { 12, 13, 14, 15 };

		d0 = vaddq_s32(vshlq_n_s32(d0, 4), vld1q_s32(k_idx0));
		d1 = vaddq_s32(vshlq_n_s32(d1, 4), vld1q_s32(k_idx1));
		d2 = vaddq_s32(vshlq_n_s32(d2, 4), vld1q_s32(k_idx2));
		d3 = vaddq_s32(vshlq_n_s32(d3, 4), vld1q_s32(k_idx3));

		const int32x4_t v_min = vminq_s32(vminq_s32(d0, d1), vminq_s32(d2, d3));
		const int32x4_t v_max = vmaxq_s32(vmaxq_s32(d0, d1), vmaxq_s32(d2, d3));

		low_c = (int)vminvq_s32(v_min) & 15;
		high_c = (int)vmaxvq_s32(v_max) & 15;
	}

	template<int MAX_W, bool USE_ALPHA_DOT, bool CALC_SSE, bool SSE_ALPHA>
	static BASISU_FORCE_INLINE uint32_t eval_weights_16_rgba_neon(
		const color_rgba* pPixels, uint8_t* pWeights,
		int lr, int lg, int lb, int la,
		int dr, int dg, int db, int da)
	{
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_EvalWeights16RGBA);
		const float f = (float)MAX_W / (float)(basisu::squarei(dr) + basisu::squarei(dg) + basisu::squarei(db) + (USE_ALPHA_DOT ? basisu::squarei(da) : 0) + .00000125f);
		const int sofs = -(lr * dr + lg * dg + lb * db + (USE_ALPHA_DOT ? (la * da) : 0));

		const uint8x16x4_t px = vld4q_u8(reinterpret_cast<const uint8_t*>(pPixels));
		const int16x8_t r_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(px.val[0])));
		const int16x8_t r_hi = vreinterpretq_s16_u16(vmovl_high_u8(px.val[0]));
		const int16x8_t g_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(px.val[1])));
		const int16x8_t g_hi = vreinterpretq_s16_u16(vmovl_high_u8(px.val[1]));
		const int16x8_t b_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(px.val[2])));
		const int16x8_t b_hi = vreinterpretq_s16_u16(vmovl_high_u8(px.val[2]));

		const int32x4_t v_sofs = vdupq_n_s32(sofs);
		const int16x8_t v_dr8 = vdupq_n_s16((int16_t)dr);
		const int16x8_t v_dg8 = vdupq_n_s16((int16_t)dg);
		const int16x8_t v_db8 = vdupq_n_s16((int16_t)db);

		int32x4_t d0 = vmlal_s16(v_sofs, vget_low_s16(r_lo), vget_low_s16(v_dr8));
		d0 = vmlal_s16(d0, vget_low_s16(g_lo), vget_low_s16(v_dg8));
		d0 = vmlal_s16(d0, vget_low_s16(b_lo), vget_low_s16(v_db8));

		int32x4_t d1 = vmlal_high_s16(v_sofs, r_lo, v_dr8);
		d1 = vmlal_high_s16(d1, g_lo, v_dg8);
		d1 = vmlal_high_s16(d1, b_lo, v_db8);

		int32x4_t d2 = vmlal_s16(v_sofs, vget_low_s16(r_hi), vget_low_s16(v_dr8));
		d2 = vmlal_s16(d2, vget_low_s16(g_hi), vget_low_s16(v_dg8));
		d2 = vmlal_s16(d2, vget_low_s16(b_hi), vget_low_s16(v_db8));

		int32x4_t d3 = vmlal_high_s16(v_sofs, r_hi, v_dr8);
		d3 = vmlal_high_s16(d3, g_hi, v_dg8);
		d3 = vmlal_high_s16(d3, b_hi, v_db8);

		if (USE_ALPHA_DOT)
		{
			const int16x8_t a_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(px.val[3])));
			const int16x8_t a_hi = vreinterpretq_s16_u16(vmovl_high_u8(px.val[3]));
			const int16x8_t v_da8 = vdupq_n_s16((int16_t)da);
			d0 = vmlal_s16(d0, vget_low_s16(a_lo), vget_low_s16(v_da8));
			d1 = vmlal_high_s16(d1, a_lo, v_da8);
			d2 = vmlal_s16(d2, vget_low_s16(a_hi), vget_low_s16(v_da8));
			d3 = vmlal_high_s16(d3, a_hi, v_da8);
		}

		const float32x4_t v_f = vdupq_n_f32(f);
		const float32x4_t v_half = vdupq_n_f32(0.5f);

		// Separate mul + add (requires -ffp-contract=off on GCC/Clang or /fp:precise on MSVC) to match x86 SSE 4.1 & WASM SIMD128 bit-for-bit.
		const float32x4_t p0 = vmulq_f32(vcvtq_f32_s32(d0), v_f);
		const float32x4_t p1 = vmulq_f32(vcvtq_f32_s32(d1), v_f);
		const float32x4_t p2 = vmulq_f32(vcvtq_f32_s32(d2), v_f);
		const float32x4_t p3 = vmulq_f32(vcvtq_f32_s32(d3), v_f);

		const int32x4_t s0 = vcvtq_s32_f32(vaddq_f32(p0, v_half));
		const int32x4_t s1 = vcvtq_s32_f32(vaddq_f32(p1, v_half));
		const int32x4_t s2 = vcvtq_s32_f32(vaddq_f32(p2, v_half));
		const int32x4_t s3 = vcvtq_s32_f32(vaddq_f32(p3, v_half));

		// Signed saturate int32->int16, unsigned saturate int16->uint8 (clamps <0 to 0), then min(MAX_W).
		const int16x8_t p01 = vqmovn_high_s32(vqmovn_s32(s0), s1);
		const int16x8_t p23 = vqmovn_high_s32(vqmovn_s32(s2), s3);
		const uint8x16_t w16 = vminq_u8(
			vqmovun_high_s16(vqmovun_s16(p01), p23),
			vdupq_n_u8((uint8_t)MAX_W));
		vst1q_u8(pWeights, w16);

		if (!CALC_SSE)
			return 0;

		const uint8x16_t w64 = vqtbl1q_u8(bc7f_weight_tab_neon(MAX_W + 1), w16);
		const int16x8_t w_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(w64)));
		const int16x8_t w_hi = vreinterpretq_s16_u16(vmovl_high_u8(w64));

		const int16x8_t v_lr = vdupq_n_s16((int16_t)lr);
		const int16x8_t v_lg = vdupq_n_s16((int16_t)lg);
		const int16x8_t v_lb = vdupq_n_s16((int16_t)lb);

		// vrshrq_n_s16(x, 6) computes (x + 32) >> 6 (arithmetic rounding right shift), matching scalar bit-for-bit.
		const int16x8_t er_lo = vsubq_s16(r_lo, vaddq_s16(v_lr, vrshrq_n_s16(vmulq_s16(w_lo, v_dr8), 6)));
		const int16x8_t er_hi = vsubq_s16(r_hi, vaddq_s16(v_lr, vrshrq_n_s16(vmulq_s16(w_hi, v_dr8), 6)));
		const int16x8_t eg_lo = vsubq_s16(g_lo, vaddq_s16(v_lg, vrshrq_n_s16(vmulq_s16(w_lo, v_dg8), 6)));
		const int16x8_t eg_hi = vsubq_s16(g_hi, vaddq_s16(v_lg, vrshrq_n_s16(vmulq_s16(w_hi, v_dg8), 6)));
		const int16x8_t eb_lo = vsubq_s16(b_lo, vaddq_s16(v_lb, vrshrq_n_s16(vmulq_s16(w_lo, v_db8), 6)));
		const int16x8_t eb_hi = vsubq_s16(b_hi, vaddq_s16(v_lb, vrshrq_n_s16(vmulq_s16(w_hi, v_db8), 6)));

		int32x4_t sse_acc = bc7f_dot16_s16_acc_neon(er_lo, er_hi, er_lo, er_hi);
		sse_acc = vaddq_s32(sse_acc, bc7f_dot16_s16_acc_neon(eg_lo, eg_hi, eg_lo, eg_hi));
		sse_acc = vaddq_s32(sse_acc, bc7f_dot16_s16_acc_neon(eb_lo, eb_hi, eb_lo, eb_hi));

		if (SSE_ALPHA)
		{
			const int16x8_t a_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(px.val[3])));
			const int16x8_t a_hi = vreinterpretq_s16_u16(vmovl_high_u8(px.val[3]));
			const int16x8_t v_la = vdupq_n_s16((int16_t)la);
			const int16x8_t v_da8 = vdupq_n_s16((int16_t)da);
			const int16x8_t ea_lo = vsubq_s16(a_lo, vaddq_s16(v_la, vrshrq_n_s16(vmulq_s16(w_lo, v_da8), 6)));
			const int16x8_t ea_hi = vsubq_s16(a_hi, vaddq_s16(v_la, vrshrq_n_s16(vmulq_s16(w_hi, v_da8), 6)));
			sse_acc = vaddq_s32(sse_acc, bc7f_dot16_s16_acc_neon(ea_lo, ea_hi, ea_lo, ea_hi));
		}

		return (uint32_t)vaddvq_s32(sse_acc);
	}

	template<int MAX_W, bool CALC_SSE>
	static BASISU_FORCE_INLINE uint32_t eval_weights_16_1d_neon(
		const color_rgba* pPixels, uint8_t* pWeights1,
		int la, int ha)
	{
		// Ensure |d * f + 0.5f| <= 255 * MAX_W / 1.25e-6 + 0.5 < INT32_MAX when da == 0,
		// avoiding cross-ISA float-to-int overflow divergence (SSE 0x80000000 vs NEON/WASM INT32_MAX).
		static_assert(MAX_W > 0 && MAX_W <= 10, "MAX_W > 10 can overflow int32 float-to-int conversion when da == 0");
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_EvalWeights16_1D);
		const int da = ha - la;
		const float f = (float)MAX_W / (float)(da + .00000125f);

		const uint8x16_t a8 = vld4q_u8(reinterpret_cast<const uint8_t*>(pPixels)).val[3];
		const int16x8_t v_la16 = vdupq_n_s16((int16_t)la);
		const int16x8_t a_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(a8)));
		const int16x8_t a_hi = vreinterpretq_s16_u16(vmovl_high_u8(a8));
		const int16x8_t d_lo = vsubq_s16(a_lo, v_la16);
		const int16x8_t d_hi = vsubq_s16(a_hi, v_la16);

		const float32x4_t v_f = vdupq_n_f32(f);
		const float32x4_t v_half = vdupq_n_f32(0.5f);

		const float32x4_t p0 = vmulq_f32(vcvtq_f32_s32(vmovl_s16(vget_low_s16(d_lo))), v_f);
		const float32x4_t p1 = vmulq_f32(vcvtq_f32_s32(vmovl_high_s16(d_lo)), v_f);
		const float32x4_t p2 = vmulq_f32(vcvtq_f32_s32(vmovl_s16(vget_low_s16(d_hi))), v_f);
		const float32x4_t p3 = vmulq_f32(vcvtq_f32_s32(vmovl_high_s16(d_hi)), v_f);

		const int32x4_t s0 = vcvtq_s32_f32(vaddq_f32(p0, v_half));
		const int32x4_t s1 = vcvtq_s32_f32(vaddq_f32(p1, v_half));
		const int32x4_t s2 = vcvtq_s32_f32(vaddq_f32(p2, v_half));
		const int32x4_t s3 = vcvtq_s32_f32(vaddq_f32(p3, v_half));

		const int16x8_t p01 = vqmovn_high_s32(vqmovn_s32(s0), s1);
		const int16x8_t p23 = vqmovn_high_s32(vqmovn_s32(s2), s3);
		const uint8x16_t w16 = vminq_u8(
			vqmovun_high_s16(vqmovun_s16(p01), p23),
			vdupq_n_u8((uint8_t)MAX_W));
		vst1q_u8(pWeights1, w16);

		if (!CALC_SSE)
			return 0;

		const uint8x16_t w64 = vqtbl1q_u8(bc7f_weight_tab_neon(MAX_W + 1), w16);
		const int16x8_t w_lo = vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(w64)));
		const int16x8_t w_hi = vreinterpretq_s16_u16(vmovl_high_u8(w64));
		const int16x8_t v_da16 = vdupq_n_s16((int16_t)da);

		const int16x8_t ea_lo = vsubq_s16(a_lo, vaddq_s16(v_la16, vrshrq_n_s16(vmulq_s16(w_lo, v_da16), 6)));
		const int16x8_t ea_hi = vsubq_s16(a_hi, vaddq_s16(v_la16, vrshrq_n_s16(vmulq_s16(w_hi, v_da16), 6)));
		return (uint32_t)vaddvq_s32(bc7f_dot16_s16_acc_neon(ea_lo, ea_hi, ea_lo, ea_hi));
	}

	// Exact sum of W_i * c_i over 16 pixels where W_i in [0, 64] and c_i in [0, 255].
	// Each paired uint16 lane <= 2 * 64 * 255 = 32640 < 65535 (no uint16 overflow); vaddlvq_u16 widens to uint32 (<= 261120).
	static BASISU_FORCE_INLINE int bc7f_sum_wc_u8_16_neon(uint8x16_t v_W, uint8x16_t v_c)
	{
		uint16x8_t acc = vmull_u8(vget_low_u8(v_W), vget_low_u8(v_c));
		acc = vmlal_high_u8(acc, v_W, v_c);
		return (int)vaddlvq_u16(acc);
	}

	// Pairwise uint32 partial sums (4 lanes, each <= 4 * 64 * 255 = 65280) for multi-channel vector reduction via bc7f_hsum4_s32_neon.
	static BASISU_FORCE_INLINE int32x4_t bc7f_sum_wc_u8_16_vec_neon(uint8x16_t v_W, uint8x16_t v_c)
	{
		uint16x8_t acc = vmull_u8(vget_low_u8(v_W), vget_low_u8(v_c));
		acc = vmlal_high_u8(acc, v_W, v_c);
		return vreinterpretq_s32_u32(vpaddlq_u16(acc));
	}

	static BASISU_FORCE_INLINE bool compute_ls_endpoints_1D_16_neon(
		const uint8_t* pWeights, uint32_t num_weights,
		float& xl, float& xh,
		const color_rgba* pColors, uint32_t comp_index,
		float t_r)
	{
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_LS1D_16);
		BASIST_ASSERT(comp_index < 4);
		const uint8x16_t v_sels = vld1q_u8(pWeights);
		const uint8x16_t v_W = vqtbl1q_u8(bc7f_weight_tab_neon(num_weights), v_sels);

		const int S1 = (int)vaddlvq_u8(v_W);
		// Each paired uint16 lane <= 2 * 64 * 64 = 8192 < 65535; vaddlvq_u16 widens to uint32 (<= 65536).
		const int S2 = bc7f_sum_wc_u8_16_neon(v_W, v_W);

		const float z00 = (float)S2 * (1.0f / 4096.0f);
		const float z10 = (float)(64 * S1 - S2) * (1.0f / 4096.0f);
		const float z11 = (float)(65536 - 128 * S1 + S2) * (1.0f / 4096.0f);

		const float z01 = z10;
		float det = z00 * z11 - z01 * z10;
		if (fabsf(det) < 1e-8f)
			return false;

		const uint8x16x4_t px = vld4q_u8(reinterpret_cast<const uint8_t*>(pColors));
		const uint8x16_t c8 = (comp_index == 3) ? px.val[3] : (comp_index == 0) ? px.val[0] : (comp_index == 1) ? px.val[1] : px.val[2];

		const int sum_Wc = bc7f_sum_wc_u8_16_neon(v_W, c8);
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

	template<bool OutputZ>
	static BASISU_FORCE_INLINE bool compute_ls_endpoints_3D_16_neon(
		const uint8_t* pWeights, uint32_t num_weights,
		vec4F& xl, vec4F& xh,
		const color_rgba* pColors,
		float t_r, float t_g, float t_b,
		float* pZ00, float* pZ10, float* pZ11,
		vec4F* pUnclamped_xl, vec4F* pUnclamped_xh)
	{
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_LS3D_16);
		const uint8x16_t v_sels = vld1q_u8(pWeights);
		const uint8x16_t v_W = vqtbl1q_u8(bc7f_weight_tab_neon(num_weights), v_sels);

		const int S1 = (int)vaddlvq_u8(v_W);
		const int S2 = bc7f_sum_wc_u8_16_neon(v_W, v_W);

		// Every BC7 weight is an exact dyadic rational W/64, so all sums over 16 pixels fit
		// exactly in IEEE-754 float (< 2^19 << 2^24) and match scalar summation bit-for-bit.
		const float z00 = (float)S2 * (1.0f / 4096.0f);
		const float z10 = (float)(64 * S1 - S2) * (1.0f / 4096.0f);
		const float z11 = (float)(65536 - 128 * S1 + S2) * (1.0f / 4096.0f);

		const float z01 = z10;
		float det = z00 * z11 - z01 * z10;
		if (fabsf(det) < 1e-8f)
			return false;

		const uint8x16x4_t px = vld4q_u8(reinterpret_cast<const uint8_t*>(pColors));

		const int32x4_t sr = bc7f_sum_wc_u8_16_vec_neon(v_W, px.val[0]);
		const int32x4_t sg = bc7f_sum_wc_u8_16_vec_neon(v_W, px.val[1]);
		const int32x4_t sb = bc7f_sum_wc_u8_16_vec_neon(v_W, px.val[2]);
		const int32x4_t sum_wrgb = bc7f_hsum4_s32_neon(sr, sg, sb, vdupq_n_s32(0));

		const float32x4_t v_zero = vdupq_n_f32(0.0f);
		float32x4_t v_t = vsetq_lane_f32(t_r, v_zero, 0);
		v_t = vsetq_lane_f32(t_g, v_t, 1);
		v_t = vsetq_lane_f32(t_b, v_t, 2);

		const float32x4_t v_q00 = vmulq_n_f32(vcvtq_f32_s32(sum_wrgb), 1.0f / 64.0f);
		const float32x4_t v_q10 = vsubq_f32(v_t, v_q00);

		det = 1.0f / det;
		const float iz00 = z11 * det;
		const float iz01 = -z10 * det; // z01 == z10, so iz01 == iz10
		const float iz11 = z00 * det;

		// Separate mul + add (requires -ffp-contract=off on GCC/Clang or /fp:precise on MSVC) to match x86 SSE 4.1 & WASM SIMD128 bit-for-bit.
		const float32x4_t h = vaddq_f32(vmulq_n_f32(v_q00, iz00), vmulq_n_f32(v_q10, iz01));
		const float32x4_t l = vaddq_f32(vmulq_n_f32(v_q00, iz01), vmulq_n_f32(v_q10, iz11));

		if (OutputZ)
		{
			*pZ00 = z00; *pZ10 = z10; *pZ11 = z11;
			vst1q_f32(pUnclamped_xh->c, h);
			vst1q_f32(pUnclamped_xl->c, l);
		}
		const float32x4_t v_max = vdupq_n_f32(255.0f);
		vst1q_f32(xh.c, vminq_f32(vmaxq_f32(h, v_zero), v_max));
		vst1q_f32(xl.c, vminq_f32(vmaxq_f32(l, v_zero), v_max));

		return true;
	}

	static BASISU_FORCE_INLINE bool compute_ls_endpoints_4D_16_neon(
		const uint8_t* pWeights, uint32_t num_weights,
		vec4F& xl, vec4F& xh,
		const color_rgba* pColors,
		float t_r, float t_g, float t_b, float t_a)
	{
		BASIST_BC7F_SIMD_DISPATCH_HOOK(cBC7FSimd_LS4D_16);
		const uint8x16_t v_sels = vld1q_u8(pWeights);
		const uint8x16_t v_W = vqtbl1q_u8(bc7f_weight_tab_neon(num_weights), v_sels);

		const int S1 = (int)vaddlvq_u8(v_W);
		const int S2 = bc7f_sum_wc_u8_16_neon(v_W, v_W);

		const float z00 = (float)S2 * (1.0f / 4096.0f);
		const float z10 = (float)(64 * S1 - S2) * (1.0f / 4096.0f);
		const float z11 = (float)(65536 - 128 * S1 + S2) * (1.0f / 4096.0f);

		const float z01 = z10;
		float det = z00 * z11 - z01 * z10;
		if (fabsf(det) < 1e-8f)
			return false;

		const uint8x16x4_t px = vld4q_u8(reinterpret_cast<const uint8_t*>(pColors));

		const int32x4_t sr = bc7f_sum_wc_u8_16_vec_neon(v_W, px.val[0]);
		const int32x4_t sg = bc7f_sum_wc_u8_16_vec_neon(v_W, px.val[1]);
		const int32x4_t sb = bc7f_sum_wc_u8_16_vec_neon(v_W, px.val[2]);
		const int32x4_t sa = bc7f_sum_wc_u8_16_vec_neon(v_W, px.val[3]);
		const int32x4_t sum_wrgba = bc7f_hsum4_s32_neon(sr, sg, sb, sa);

		float32x4_t v_t = vdupq_n_f32(t_r);
		v_t = vsetq_lane_f32(t_g, v_t, 1);
		v_t = vsetq_lane_f32(t_b, v_t, 2);
		v_t = vsetq_lane_f32(t_a, v_t, 3);

		const float32x4_t v_q00 = vmulq_n_f32(vcvtq_f32_s32(sum_wrgba), 1.0f / 64.0f);
		const float32x4_t v_q10 = vsubq_f32(v_t, v_q00);

		det = 1.0f / det;
		const float iz00 = z11 * det;
		const float iz01 = -z10 * det; // z01 == z10, so iz01 == iz10
		const float iz11 = z00 * det;

		const float32x4_t h = vaddq_f32(vmulq_n_f32(v_q00, iz00), vmulq_n_f32(v_q10, iz01));
		const float32x4_t l = vaddq_f32(vmulq_n_f32(v_q00, iz01), vmulq_n_f32(v_q10, iz11));

		const float32x4_t v_zero = vdupq_n_f32(0.0f);
		const float32x4_t v_max = vdupq_n_f32(255.0f);
		vst1q_f32(xh.c, vminq_f32(vmaxq_f32(h, v_zero), v_max));
		vst1q_f32(xl.c, vminq_f32(vmaxq_f32(l, v_zero), v_max));

		return true;
	}
