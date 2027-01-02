// File: basisu_astc_ldr_gencode_simd_kernels.inl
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
// Included ONLY by basisu_astc_ldr_gencode.cpp inside namespace basisu::astcg.
// Implements Scalar, SSE4.1 (x86/x64 + Emscripten WASM SIMD), and ARM64 NEON
// Batch S1 + S2 + S3 kernels with zero FMA contraction (obeys FT-FP-DETERMINISM-1).
// NOTE: <smmintrin.h> / <arm_neon.h> / <arm64_neon.h> are included at file scope in basisu_astc_ldr_gencode.cpp.

namespace simd
{
namespace
{
	//================================================================================================
	// 1. SHARED PURE-SCALAR EDGE-CASE FALLBACKS, TINY HELPERS & OPT-IN 1-WIDE FAST SCALAR KERNELS
	//    (The default 19 scalar dispatch kernels live in basisu_astc_ldr_gencode_sse41_emu.cpp,
	//     compiling the exact same 19 SSE4.1 kernels via basisu_sse41_emu.h for 0-ULP parity;
	//     cSimdISAScalar1x opts into the legacy 1-wide scalar_fast_* kernels below.)
	//================================================================================================
#include "basisu_astc_ldr_gencode_simd_helpers.inl"
#include "basisu_astc_ldr_gencode_scalar_fast.inl"

	//================================================================================================
	// 2. SSE4.1 KERNELS (x86/x64 & Emscripten WASM SIMD128)
	//================================================================================================
#if BASISU_ASTCG_HAS_SSE41
#define ASTCG_SSE41_FN_ATTR static
#define ASTCG_SSE41_FN(name) sse41_##name
#include "basisu_astc_ldr_gencode_sse41_kernels.inl"
#undef ASTCG_SSE41_FN
#undef ASTCG_SSE41_FN_ATTR
#endif // BASISU_ASTCG_HAS_SSE41

	//================================================================================================
	// 3. ARM64 NEON KERNELS (Linux ARM64, macOS Apple Silicon, Windows ARM64)
	//================================================================================================
#if BASISU_ASTCG_HAS_NEON

	// NaN-safe clamp matching scalar clampf(v, lo, hi): NaN -> lo via ARMv8-A FMAXNM/FMINNM!
	static inline float32x4_t neon_clamp_f32(float32x4_t x, float32x4_t lo, float32x4_t hi)
	{
		return vminnmq_f32(vmaxnmq_f32(x, lo), hi);
	}

	static inline float neon_hsum_f32(float32x4_t v)
	{
		// Explicit pairwise reduction matching sse_hsum_ps: (v0 + v1) + (v2 + v3),
		// independent of toolchain vaddvq_f32 lowering.
		const float32x2_t p = vpadd_f32(vget_low_f32(v), vget_high_f32(v));
		return vget_lane_f32(p, 0) + vget_lane_f32(p, 1);
	}

	// Horizontal min/max matching SSE4.1 _mm_min_ps/_mm_min_ss & _mm_max_ps/_mm_max_ss
	// reduction order ((v0 op v2) op (v1 op v3)) and exact -0.0f/+0.0f/NaN semantics.
	static inline float neon_hmin_f32_sse(float32x4_t v)
	{
		const float32x2_t lo = vget_low_f32(v);
		const float32x2_t hi = vget_high_f32(v);
		const float32x2_t m = vbsl_f32(vclt_f32(lo, hi), lo, hi);
		const float a = vget_lane_f32(m, 0);
		const float b = vget_lane_f32(m, 1);
		return (a < b) ? a : b;
	}

	static inline float neon_hmax_f32_sse(float32x4_t v)
	{
		const float32x2_t lo = vget_low_f32(v);
		const float32x2_t hi = vget_high_f32(v);
		const float32x2_t m = vbsl_f32(vcgt_f32(lo, hi), lo, hi);
		const float a = vget_lane_f32(m, 0);
		const float b = vget_lane_f32(m, 1);
		return (a > b) ? a : b;
	}

	static inline double neon_hsum_f64(float64x2_t v)
	{
		return vgetq_lane_f64(v, 0) + vgetq_lane_f64(v, 1);
	}

	static inline float32x4_t neon_lut4_f32(float32x4_t tbl, uint8x16_t bsh)
	{
		return vreinterpretq_f32_u8(vqtbl1q_u8(vreinterpretq_u8_f32(tbl), bsh));
	}

	static const int16_t s_neon_keep_hi_mask8[8][8] = {
		{  0,  0,  0,  0,  0,  0,  0,  0 },
		{  0,  0,  0,  0,  0,  0,  0, -1 },
		{  0,  0,  0,  0,  0,  0, -1, -1 },
		{  0,  0,  0,  0,  0, -1, -1, -1 },
		{  0,  0,  0,  0, -1, -1, -1, -1 },
		{  0,  0,  0, -1, -1, -1, -1, -1 },
		{  0,  0, -1, -1, -1, -1, -1, -1 },
		{  0, -1, -1, -1, -1, -1, -1, -1 }
	};

	static void neon_upsample_weights_1plane(
		uint32_t bw, uint32_t bh,
		uint32_t gw, uint32_t gh,
		const uint8_t* pG_val,
		const uint8_t* pYg0,
		const uint8_t* pYg1,
		const uint8_t* pXg_tbl,
		const uint8_t* pXg1_tbl,
		const uint8_t* pRow_wA,
		const uint8_t* pRow_wB,
		const uint8_t* pRow_wC,
		const uint8_t* pRow_wD,
		uint8_t* pOut_up)
	{
		(void)gh;
		const uint8x16_t xg0 = vld1q_u8(pXg_tbl);
		const uint8x16_t xg1 = vld1q_u8(pXg1_tbl);
		for (uint32_t y = 0; y < bh; y++)
		{
			const uint8x16_t row0 = vld1q_u8(pG_val + (uint32_t)pYg0[y] * gw);
			const uint8x16_t row1 = vld1q_u8(pG_val + (uint32_t)pYg1[y] * gw);
			const uint8x16_t v00 = vqtbl1q_u8(row0, xg0);
			const uint8x16_t v01 = vqtbl1q_u8(row0, xg1);
			const uint8x16_t v10 = vqtbl1q_u8(row1, xg0);
			const uint8x16_t v11 = vqtbl1q_u8(row1, xg1);

			const uint8x16_t w00 = vld1q_u8(pRow_wA + y * 16u);
			const uint8x16_t w01 = vld1q_u8(pRow_wB + y * 16u);
			const uint8x16_t w10 = vld1q_u8(pRow_wC + y * 16u);
			const uint8x16_t w11 = vld1q_u8(pRow_wD + y * 16u);

			uint16x8_t lo = vmull_u8(vget_low_u8(v00), vget_low_u8(w00));
			lo = vmlal_u8(lo, vget_low_u8(v01), vget_low_u8(w01));
			lo = vmlal_u8(lo, vget_low_u8(v10), vget_low_u8(w10));
			lo = vmlal_u8(lo, vget_low_u8(v11), vget_low_u8(w11));
			uint8x8_t r_lo = vrshrn_n_u16(lo, 4); // exact (+ 8) >> 4!

			if (bw <= 8u)
			{
				vst1_u8(pOut_up + y * bw, r_lo);
			}
			else
			{
				uint16x8_t hi = vmull_u8(vget_high_u8(v00), vget_high_u8(w00));
				hi = vmlal_u8(hi, vget_high_u8(v01), vget_high_u8(w01));
				hi = vmlal_u8(hi, vget_high_u8(v10), vget_high_u8(w10));
				hi = vmlal_u8(hi, vget_high_u8(v11), vget_high_u8(w11));
				uint8x8_t r_hi = vrshrn_n_u16(hi, 4);
				vst1q_u8(pOut_up + y * bw, vcombine_u8(r_lo, r_hi));
			}
		}
	}

	static inline int16x8_t neon_interp8_srgb(int16x8_t l0_shl6, int16x8_t dl, int16x8_t w8, int16x8_t c32)
	{
		int16x8_t a = vaddq_s16(l0_shl6, vmulq_s16(dl, w8));
		return vshrq_n_s16(vaddq_s16(a, c32), 6);
	}

	static inline int16x8_t neon_interp8_ldr8(int16x8_t l0_shl6, int16x8_t dl, int16x8_t w8, int16x8_t c32)
	{
		int16x8_t a = vaddq_s16(l0_shl6, vmulq_s16(dl, w8));
		int16x8_t corr = vshrq_n_s16(vaddq_s16(a, c32), 8);
		return vshrq_n_s16(vaddq_s16(a, corr), 6);
	}

	static inline int32x4_t neon_sq_accum(int32x4_t acc, int16x8_t diff)
	{
		acc = vmlal_s16(acc, vget_low_s16(diff), vget_low_s16(diff));
		acc = vmlal_s16(acc, vget_high_s16(diff), vget_high_s16(diff));
		return acc;
	}

	template <bool IsSRGB, bool UnitCW>
	static uint64_t neon_eval_wsse_impl(
		uint32_t num_pixels, uint32_t num_parts, const uint8_t* pPart_map,
		bool dual_plane, uint32_t ccs, const int ep8[4][4][2],
		const uint8_t* pW0, const uint8_t* pW1,
		const uint8_t src_u8[4][MAX_BLOCK_PIXELS_PAD], const uint32_t cw[4])
	{
		const int16x8_t c32 = vdupq_n_s16(32);
		int32x4_t acc0 = vdupq_n_s32(0), acc1 = vdupq_n_s32(0), acc2 = vdupq_n_s32(0), acc3 = vdupq_n_s32(0);
		const uint32_t rem = num_pixels & 7u;

		if (num_parts <= 1u)
		{
			int16x8_t l0_shl6[4], dl[4];
			for (uint32_t c = 0; c < 4u; c++)
			{
				l0_shl6[c] = vdupq_n_s16((int16_t)(ep8[0][c][0] << 6));
				dl[c] = vdupq_n_s16((int16_t)(ep8[0][c][1] - ep8[0][c][0]));
			}
			auto do_chunk = [&](uint32_t ofs, bool masked, int16x8_t m8)
			{
				int16x8_t w0 = vreinterpretq_s16_u16(vmovl_u8(vld1_u8(pW0 + ofs)));
				int16x8_t w1 = dual_plane ? vreinterpretq_s16_u16(vmovl_u8(vld1_u8(pW1 + ofs))) : w0;
				const int16x8_t w_ch[4] = {
					(dual_plane && ccs == 0u) ? w1 : w0, (dual_plane && ccs == 1u) ? w1 : w0,
					(dual_plane && ccs == 2u) ? w1 : w0, (dual_plane && ccs == 3u) ? w1 : w0
				};
				for (uint32_t c = 0; c < 4u; c++)
				{
					int16x8_t dec = IsSRGB ? neon_interp8_srgb(l0_shl6[c], dl[c], w_ch[c], c32) : neon_interp8_ldr8(l0_shl6[c], dl[c], w_ch[c], c32);
					int16x8_t src = vreinterpretq_s16_u16(vmovl_u8(vld1_u8(src_u8[c] + ofs)));
					int16x8_t diff = vsubq_s16(dec, src);
					if (masked) diff = vandq_s16(diff, m8);
					if (UnitCW) acc0 = neon_sq_accum(acc0, diff);
					else if (c == 0u) acc0 = neon_sq_accum(acc0, diff);
					else if (c == 1u) acc1 = neon_sq_accum(acc1, diff);
					else if (c == 2u) acc2 = neon_sq_accum(acc2, diff);
					else acc3 = neon_sq_accum(acc3, diff);
				}
			};
			const int16x8_t z16 = vdupq_n_s16(0);
			for (uint32_t i = 0; i + 8u <= num_pixels; i += 8u) do_chunk(i, false, z16);
			if (rem != 0u) do_chunk(num_pixels - 8u, true, vld1q_s16(s_neon_keep_hi_mask8[rem]));
		}
		else
		{
			uint8x16_t l0_lut[4], l1_lut[4];
			for (uint32_t c = 0; c < 4u; c++)
			{
				uint8_t b0[16] = {}, b1[16] = {};
				for (uint32_t p = 0; p < num_parts; p++)
				{
					b0[p] = (uint8_t)ep8[p][c][0];
					b1[p] = (uint8_t)ep8[p][c][1];
				}
				l0_lut[c] = vld1q_u8(b0);
				l1_lut[c] = vld1q_u8(b1);
			}
			auto do_chunk = [&](uint32_t ofs, bool masked, int16x8_t m8)
			{
				uint8x8_t p8 = vld1_u8(pPart_map + ofs);
				int16x8_t w0 = vreinterpretq_s16_u16(vmovl_u8(vld1_u8(pW0 + ofs)));
				int16x8_t w1 = dual_plane ? vreinterpretq_s16_u16(vmovl_u8(vld1_u8(pW1 + ofs))) : w0;
				const int16x8_t w_ch[4] = {
					(dual_plane && ccs == 0u) ? w1 : w0, (dual_plane && ccs == 1u) ? w1 : w0,
					(dual_plane && ccs == 2u) ? w1 : w0, (dual_plane && ccs == 3u) ? w1 : w0
				};
				for (uint32_t c = 0; c < 4u; c++)
				{
					int16x8_t l0_16 = vreinterpretq_s16_u16(vmovl_u8(vqtbl1_u8(l0_lut[c], p8)));
					int16x8_t l1_16 = vreinterpretq_s16_u16(vmovl_u8(vqtbl1_u8(l1_lut[c], p8)));
					int16x8_t dec = IsSRGB
						? neon_interp8_srgb(vshlq_n_s16(l0_16, 6), vsubq_s16(l1_16, l0_16), w_ch[c], c32)
						: neon_interp8_ldr8(vshlq_n_s16(l0_16, 6), vsubq_s16(l1_16, l0_16), w_ch[c], c32);
					int16x8_t src = vreinterpretq_s16_u16(vmovl_u8(vld1_u8(src_u8[c] + ofs)));
					int16x8_t diff = vsubq_s16(dec, src);
					if (masked) diff = vandq_s16(diff, m8);
					if (UnitCW) acc0 = neon_sq_accum(acc0, diff);
					else if (c == 0u) acc0 = neon_sq_accum(acc0, diff);
					else if (c == 1u) acc1 = neon_sq_accum(acc1, diff);
					else if (c == 2u) acc2 = neon_sq_accum(acc2, diff);
					else acc3 = neon_sq_accum(acc3, diff);
				}
			};
			const int16x8_t z16 = vdupq_n_s16(0);
			for (uint32_t i = 0; i + 8u <= num_pixels; i += 8u) do_chunk(i, false, z16);
			if (rem != 0u) do_chunk(num_pixels - 8u, true, vld1q_s16(s_neon_keep_hi_mask8[rem]));
		}

		if (UnitCW)
			return (uint64_t)(uint32_t)vaddvq_s32(acc0);
		return (uint64_t)(uint32_t)vaddvq_s32(acc0) * (uint64_t)cw[0]
		     + (uint64_t)(uint32_t)vaddvq_s32(acc1) * (uint64_t)cw[1]
		     + (uint64_t)(uint32_t)vaddvq_s32(acc2) * (uint64_t)cw[2]
		     + (uint64_t)(uint32_t)vaddvq_s32(acc3) * (uint64_t)cw[3];
	}

	static uint64_t neon_eval_wsse_with_weights(
		uint32_t num_pixels, uint32_t num_parts, const uint8_t* pPart_map,
		bool is_srgb, bool dual_plane, uint32_t ccs, const int ep8[4][4][2],
		const uint8_t* pW0, const uint8_t* pW1,
		const uint8_t src_u8[4][MAX_BLOCK_PIXELS_PAD], const uint32_t cw[4])
	{
		if ((num_parts <= 1u) || !pPart_map)
			pPart_map = s_zero_part_map;
		if (num_pixels < 8u)
			return scalar_eval_wsse_with_weights(num_pixels, num_parts, pPart_map, is_srgb, dual_plane, ccs, ep8, pW0, pW1, src_u8, cw);
		const bool unit_cw = (cw[0] == 1u) && (cw[1] == 1u) && (cw[2] == 1u) && (cw[3] == 1u);
		if (is_srgb)
			return unit_cw
				? neon_eval_wsse_impl<true, true>(num_pixels, num_parts, pPart_map, dual_plane, ccs, ep8, pW0, pW1, src_u8, cw)
				: neon_eval_wsse_impl<true, false>(num_pixels, num_parts, pPart_map, dual_plane, ccs, ep8, pW0, pW1, src_u8, cw);
		else
			return unit_cw
				? neon_eval_wsse_impl<false, true>(num_pixels, num_parts, pPart_map, dual_plane, ccs, ep8, pW0, pW1, src_u8, cw)
				: neon_eval_wsse_impl<false, false>(num_pixels, num_parts, pPart_map, dual_plane, ccs, ep8, pW0, pW1, src_u8, cw);
	}

	static inline float neon_dot_row_12(const float* pMat, float32x4_t r0, float32x4_t r1, float32x4_t r2, uint32_t nvec)
	{
		float32x4_t acc = vmulq_f32(vld1q_f32(pMat), r0);
		if (nvec >= 2u) acc = vaddq_f32(acc, vmulq_f32(vld1q_f32(pMat + 4), r1));
		if (nvec >= 3u) acc = vaddq_f32(acc, vmulq_f32(vld1q_f32(pMat + 8), r2));
		return neon_hsum_f32(acc);
	}

	static inline float32x4_t neon_dot4_rows_12(
		const float* m0, const float* m1, const float* m2, const float* m3,
		float32x4_t r0, float32x4_t r1, float32x4_t r2, uint32_t nvec)
	{
		float32x4_t s0 = vmulq_f32(vld1q_f32(m0), r0);
		float32x4_t s1 = vmulq_f32(vld1q_f32(m1), r0);
		float32x4_t s2 = vmulq_f32(vld1q_f32(m2), r0);
		float32x4_t s3 = vmulq_f32(vld1q_f32(m3), r0);
		if (nvec >= 2u)
		{
			s0 = vaddq_f32(s0, vmulq_f32(vld1q_f32(m0 + 4), r1));
			s1 = vaddq_f32(s1, vmulq_f32(vld1q_f32(m1 + 4), r1));
			s2 = vaddq_f32(s2, vmulq_f32(vld1q_f32(m2 + 4), r1));
			s3 = vaddq_f32(s3, vmulq_f32(vld1q_f32(m3 + 4), r1));
		}
		if (nvec >= 3u)
		{
			s0 = vaddq_f32(s0, vmulq_f32(vld1q_f32(m0 + 8), r2));
			s1 = vaddq_f32(s1, vmulq_f32(vld1q_f32(m1 + 8), r2));
			s2 = vaddq_f32(s2, vmulq_f32(vld1q_f32(m2 + 8), r2));
			s3 = vaddq_f32(s3, vmulq_f32(vld1q_f32(m3 + 8), r2));
		}
		return vpaddq_f32(vpaddq_f32(s0, s1), vpaddq_f32(s2, s3));
	}

	static void neon_mp_weight_field_sweep(
		uint32_t bw, uint32_t bh, uint32_t max_wbits, float inv_base_span,
		const uint16_t* pActive_mask, const uint16_t valid_mask[11],
		const float t_field_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float t_true_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float px_w_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float pinv1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const uint8_t up1d_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
		const uint8_t up1d_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
		const float up1d_w0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
		const float up1d_w1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
		const uint8_t up1d_shuf4_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][3][16],
		const uint8_t up1d_shuf4_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][3][16],
		const uint32_t up1d_perm8_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][8],
		const uint32_t up1d_perm8_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][8],
		float out_ds_unit[11][11])
	{
		(void)up1d_perm8_g0; (void)up1d_perm8_g1;
		bool gw_needed[11] = {};
		for (uint32_t gh = 2u; gh <= bh; gh++)
		{
			const uint16_t comb = valid_mask[gh - 2u] & (pActive_mask ? pActive_mask[gh - 2u] : 0xFFFFu);
			for (uint32_t gw = 2u; gw <= bw; gw++)
			{
				if (((gw == bw) && (gh == bh)) || (gw * gh > max_wbits)) continue;
				if (comb & (1u << (gw - 2u))) gw_needed[gw - 2u] = true;
			}
		}

		const uint32_t bw_nvec = (bw + 3u) >> 2;
		const float32x4_t c0 = vdupq_n_f32(0.0f);
		const float32x4_t c1 = vdupq_n_f32(1.0f);
		float hx_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
		float gt_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
		float v_row[24];
		memset(v_row, 0, sizeof(v_row));

		for (uint32_t gw = 2u; gw <= bw; gw++)
		{
			if (!gw_needed[gw - 2u])
			{
				for (uint32_t gh = 2u; gh <= bh; gh++) out_ds_unit[gh - 2u][gw - 2u] = 0.0f;
				continue;
			}
			const uint32_t gw_nvec = (gw + 3u) >> 2;
			if (gw == bw)
			{
				memcpy(hx_row, t_field_row, sizeof(float) * bh * MAX_BLOCK_DIM_PAD);
			}
			else
			{
				const auto& px = pinv1d[bw][gw];
				for (uint32_t y = 0; y < bh; y++)
				{
					const float32x4_t r0 = vld1q_f32(t_field_row[y]);
					const float32x4_t r1 = (bw_nvec >= 2u) ? vld1q_f32(t_field_row[y] + 4) : c0;
					const float32x4_t r2 = (bw_nvec >= 3u) ? vld1q_f32(t_field_row[y] + 8) : c0;
					uint32_t gx = 0;
					for (; gx + 4u <= gw; gx += 4u)
						vst1q_f32(hx_row[y] + gx, neon_dot4_rows_12(px[gx], px[gx + 1u], px[gx + 2u], px[gx + 3u], r0, r1, r2, bw_nvec));
					for (; gx < gw; gx++)
						hx_row[y][gx] = neon_dot_row_12(px[gx], r0, r1, r2, bw_nvec);
					for (uint32_t k = gw; k < MAX_BLOCK_DIM_PAD; k++)
						hx_row[y][k] = 0.0f;
				}
			}

			const uint8_t* pXg0 = up1d_g0[bw][gw], *pXg1 = up1d_g1[bw][gw];
			float32x4_t xw0[3], xw1[3];
			uint8x16_t sh0[3], sh1[3];
			uint32_t b0[3], b1[3];
			for (uint32_t ch = 0; ch < bw_nvec; ch++)
			{
				xw0[ch] = vld1q_f32(up1d_w0[bw][gw] + ch * 4u);
				xw1[ch] = vld1q_f32(up1d_w1[bw][gw] + ch * 4u);
				sh0[ch] = vld1q_u8(up1d_shuf4_g0[bw][gw][ch]);
				sh1[ch] = vld1q_u8(up1d_shuf4_g1[bw][gw][ch]);
				b0[ch] = pXg0[ch * 4u];
				b1[ch] = pXg1[ch * 4u];
			}

			for (uint32_t gh = 2u; gh <= bh; gh++)
			{
				if (((gw == bw) && (gh == bh)) || (gw * gh > max_wbits) ||
					!(valid_mask[gh - 2u] & (1u << (gw - 2u))) ||
					(pActive_mask && !(pActive_mask[gh - 2u] & (1u << (gw - 2u)))))
				{
					out_ds_unit[gh - 2u][gw - 2u] = 0.0f;
					continue;
				}

				if (gh == bh)
				{
					for (uint32_t gy = 0; gy < gh; gy++)
						for (uint32_t ch = 0; ch < gw_nvec; ch++)
							vst1q_f32(gt_row[gy] + ch * 4u, neon_clamp_f32(vld1q_f32(hx_row[gy] + ch * 4u), c0, c1));
				}
				else
				{
					const auto& py = pinv1d[bh][gh];
					for (uint32_t gy = 0; gy < gh; gy++)
					{
						const float* pCoeff = py[gy];
						float32x4_t a0 = vmulq_f32(vdupq_n_f32(pCoeff[0]), vld1q_f32(hx_row[0]));
						float32x4_t a1 = (gw_nvec >= 2u) ? vmulq_f32(vdupq_n_f32(pCoeff[0]), vld1q_f32(hx_row[0] + 4)) : c0;
						float32x4_t a2 = (gw_nvec >= 3u) ? vmulq_f32(vdupq_n_f32(pCoeff[0]), vld1q_f32(hx_row[0] + 8)) : c0;
						for (uint32_t y = 1u; y < bh; y++)
						{
							float32x4_t cy = vdupq_n_f32(pCoeff[y]);
							a0 = vaddq_f32(a0, vmulq_f32(cy, vld1q_f32(hx_row[y])));
							if (gw_nvec >= 2u) a1 = vaddq_f32(a1, vmulq_f32(cy, vld1q_f32(hx_row[y] + 4)));
							if (gw_nvec >= 3u) a2 = vaddq_f32(a2, vmulq_f32(cy, vld1q_f32(hx_row[y] + 8)));
						}
						vst1q_f32(gt_row[gy], neon_clamp_f32(a0, c0, c1));
						if (gw_nvec >= 2u) vst1q_f32(gt_row[gy] + 4, neon_clamp_f32(a1, c0, c1));
						if (gw_nvec >= 3u) vst1q_f32(gt_row[gy] + 8, neon_clamp_f32(a2, c0, c1));
					}
				}

				const uint8_t* pYg0 = up1d_g0[bh][gh], *pYg1 = up1d_g1[bh][gh];
				const float* pYw0 = up1d_w0[bh][gh], *pYw1 = up1d_w1[bh][gh];
				float32x4_t err_acc = vdupq_n_f32(0.0f);
				for (uint32_t y = 0; y < bh; y++)
				{
					const float* pR0 = gt_row[pYg0[y]];
					const float* pR1 = gt_row[pYg1[y]];
					const float32x4_t wy0 = vdupq_n_f32(pYw0[y]);
					const float32x4_t wy1 = vdupq_n_f32(pYw1[y]);
					for (uint32_t ch = 0; ch < gw_nvec; ch++)
						vst1q_f32(v_row + ch * 4u, vaddq_f32(vmulq_f32(wy0, vld1q_f32(pR0 + ch * 4u)), vmulq_f32(wy1, vld1q_f32(pR1 + ch * 4u))));
					for (uint32_t ch = 0; ch < bw_nvec; ch++)
					{
						float32x4_t vg0 = neon_lut4_f32(vld1q_f32(v_row + b0[ch]), sh0[ch]);
						float32x4_t vg1 = neon_lut4_f32(vld1q_f32(v_row + b1[ch]), sh1[ch]);
						float32x4_t pred = vaddq_f32(vmulq_f32(xw0[ch], vg0), vmulq_f32(xw1[ch], vg1));
						float32x4_t diff = vsubq_f32(vld1q_f32(t_true_row[y] + ch * 4u), pred);
						err_acc = vaddq_f32(err_acc, vmulq_f32(vld1q_f32(px_w_row[y] + ch * 4u), vmulq_f32(diff, diff)));
					}
				}
				out_ds_unit[gh - 2u][gw - 2u] = neon_hsum_f32(err_acc) * inv_base_span;
			}
		}
	}

	static void neon_bilinear_ds_sep_sweep(
		uint32_t bw, uint32_t bh, uint32_t nch, const float cw_f[4],
		const float xc_row[4][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const uint16_t sep_gh_mask[11],
		const float orth1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float proj1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_TRI_PAD],
		double out_kept_wsse[11][11])
	{
		const uint32_t bw_pad2 = (bw + 1u) & ~1u;
		const uint32_t tri_bh = (bh * (bh + 1u)) >> 1;
		const double wc[4] = { (double)cw_f[0], (double)cw_f[1], (double)cw_f[2], (double)cw_f[3] };
		double hx[4][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
		double gy_packed[MAX_BLOCK_TRI_PAD];

		for (uint32_t gw = 2u; gw <= bw; gw++)
		{
			const uint16_t gh_bits = sep_gh_mask[gw - 2u];
			if (!gh_bits) continue;
			const uint32_t gw_pad2 = (gw + 1u) & ~1u;
			if (gw == bw)
			{
				for (uint32_t c = 0; c < nch; c++)
				{
					for (uint32_t y = 0; y < bh; y++)
					{
						for (uint32_t x = 0; x < bw_pad2; x += 2u)
							vst1q_f64(hx[c][y] + x, vcvt_f64_f32(vld1_f32(xc_row[c][y] + x)));
						for (uint32_t k = bw_pad2; k < MAX_BLOCK_DIM_PAD; k++)
							hx[c][y][k] = 0.0;
					}
				}
			}
			else
			{
				const auto& qx = orth1d[bw][gw];
				const uint32_t n2 = bw_pad2 >> 1;
				for (uint32_t c = 0; c < nch; c++)
				{
					for (uint32_t y = 0; y < bh; y++)
					{
						float64x2_t r[6];
						for (uint32_t j = 0; j < n2; j++)
							r[j] = vcvt_f64_f32(vld1_f32(xc_row[c][y] + j * 2u));
						for (uint32_t gx = 0; gx < gw; gx++)
						{
							float64x2_t acc = vdupq_n_f64(0.0);
							for (uint32_t j = 0; j < n2; j++)
								acc = vaddq_f64(acc, vmulq_f64(vcvt_f64_f32(vld1_f32(qx[gx] + j * 2u)), r[j]));
							hx[c][y][gx] = neon_hsum_f64(acc);
						}
						for (uint32_t k = gw; k < MAX_BLOCK_DIM_PAD; k++)
							hx[c][y][k] = 0.0;
					}
				}
			}
			uint32_t pk = 0;
			for (uint32_t y1 = 0; y1 < bh; y1++)
			{
				for (uint32_t y2 = y1; y2 < bh; y2++)
				{
					double sum = 0.0;
					for (uint32_t c = 0; c < nch; c++)
					{
						float64x2_t acc = vdupq_n_f64(0.0);
						for (uint32_t k = 0; k < gw_pad2; k += 2u)
							acc = vaddq_f64(acc, vmulq_f64(vld1q_f64(hx[c][y1] + k), vld1q_f64(hx[c][y2] + k)));
						sum += wc[c] * neon_hsum_f64(acc);
					}
					gy_packed[pk++] = sum;
				}
			}
			for (uint32_t k = tri_bh; k < MAX_BLOCK_TRI_PAD; k++) gy_packed[k] = 0.0;
			const uint32_t tri_pad2 = (tri_bh + 1u) & ~1u;
			for (uint32_t gh = 2u; gh <= bh; gh++)
			{
				if (!(gh_bits & (1u << (gh - 2u)))) continue;
				const float* pPy = proj1d[bh][gh];
				float64x2_t acc = vdupq_n_f64(0.0);
				for (uint32_t k = 0; k < tri_pad2; k += 2u)
				{
					float64x2_t py_d = vcvt_f64_f32(vld1_f32(pPy + k));
					acc = vaddq_f64(acc, vmulq_f64(py_d, vld1q_f64(gy_packed + k)));
				}
				out_kept_wsse[gh - 2u][gw - 2u] = neon_hsum_f64(acc);
			}
		}
	}

	static double neon_bilinear_ds_nonsep_chol(
		uint32_t ng, uint32_t cbw, uint32_t nch, const float cw_f[4],
		const float xc_aos[MAX_BLOCK_PIXELS][4],
		const uint16_t* pInf_ofs, const uint8_t* pInf_texel, const float* pInf_wf, const float* pChol)
	{
		float b_rhs[MAX_GRID_WEIGHTS][4];
		float y_sol[MAX_GRID_WEIGHTS][4];
		const uint32_t stride = cbw + 1u;
		for (uint32_t gi = 0; gi < ng; gi++)
		{
			const uint32_t s = pInf_ofs[gi], e = pInf_ofs[gi + 1u];
			float32x4_t acc = vdupq_n_f32(0.0f);
			for (uint32_t k = s; k < e; k++)
				acc = vaddq_f32(acc, vmulq_f32(vdupq_n_f32(pInf_wf[k]), vld1q_f32(xc_aos[pInf_texel[k]])));
			vst1q_f32(b_rhs[gi], acc);
		}
		float32x4_t k_acc = vdupq_n_f32(0.0f);
		for (uint32_t i = 0; i < ng; i++)
		{
			const float* pL = pChol + i * stride;
			const float32x4_t inv_diag = vdupq_n_f32(pL[0]);
			const uint32_t max_d = (i < cbw) ? i : cbw;
			float32x4_t s = vld1q_f32(b_rhs[i]);
			for (uint32_t d = 1u; d <= max_d; d++)
				s = vsubq_f32(s, vmulq_f32(vdupq_n_f32(pL[d]), vld1q_f32(y_sol[i - d])));
			float32x4_t yv = vmulq_f32(s, inv_diag);
			vst1q_f32(y_sol[i], yv);
			k_acc = vaddq_f32(k_acc, vmulq_f32(yv, yv));
		}
		double res = (double)cw_f[0] * (double)vgetq_lane_f32(k_acc, 0)
		           + (double)cw_f[1] * (double)vgetq_lane_f32(k_acc, 1)
		           + (double)cw_f[2] * (double)vgetq_lane_f32(k_acc, 2);
		if (nch > 3u) res += (double)cw_f[3] * (double)vgetq_lane_f32(k_acc, 3);
		return res;
	}

	static void neon_pinv_downsample_rgba(
		uint32_t bw, uint32_t bh, uint32_t gw, uint32_t gh, uint32_t nch,
		const float src_ch[4][MAX_BLOCK_PIXELS_PAD], float dst_ch[4][MAX_GRID_WEIGHTS],
		const float px[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD], const float py[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD])
	{
		const uint32_t ng = gw * gh;
		if ((gw == bw) && (gh == bh))
		{
			const uint32_t n = bw * bh;
			for (uint32_t c = 0; c < nch; c++) memcpy(dst_ch[c], src_ch[c], n * sizeof(float));
			if (nch < 4u) for (uint32_t i = 0; i < ng; i++) dst_ch[3][i] = 255.0f;
			return;
		}
		const uint32_t bw_nvec = (bw + 3u) >> 2;
		const uint32_t gw_nvec = (gw + 3u) >> 2;
		const float32x4_t z = vdupq_n_f32(0.0f);
		float row_buf[MAX_BLOCK_DIM_PAD];
		float tmp_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
		float out_row[MAX_BLOCK_DIM_PAD];

		for (uint32_t c = 0; c < nch; c++)
		{
			const float* pSrc = src_ch[c];
			if (gw == bw)
			{
				for (uint32_t y = 0; y < bh; y++)
				{
					memcpy(tmp_row[y], pSrc + y * bw, bw * sizeof(float));
					for (uint32_t k = bw; k < MAX_BLOCK_DIM_PAD; k++) tmp_row[y][k] = 0.0f;
				}
			}
			else
			{
				for (uint32_t k = bw; k < MAX_BLOCK_DIM_PAD; k++) row_buf[k] = 0.0f;
				for (uint32_t y = 0; y < bh; y++)
				{
					memcpy(row_buf, pSrc + y * bw, bw * sizeof(float));
					const float32x4_t r0 = vld1q_f32(row_buf);
					const float32x4_t r1 = (bw_nvec >= 2u) ? vld1q_f32(row_buf + 4) : z;
					const float32x4_t r2 = (bw_nvec >= 3u) ? vld1q_f32(row_buf + 8) : z;
					for (uint32_t gx = 0; gx < gw; gx++)
						tmp_row[y][gx] = neon_dot_row_12(px[gx], r0, r1, r2, bw_nvec);
					for (uint32_t k = gw; k < MAX_BLOCK_DIM_PAD; k++) tmp_row[y][k] = 0.0f;
				}
			}
			float* pDst = dst_ch[c];
			if (gh == bh)
			{
				for (uint32_t y = 0; y < bh; y++) memcpy(pDst + y * gw, tmp_row[y], gw * sizeof(float));
			}
			else
			{
				for (uint32_t gy = 0; gy < gh; gy++)
				{
					const float* pCoeff = py[gy];
					float32x4_t a0 = vmulq_f32(vdupq_n_f32(pCoeff[0]), vld1q_f32(tmp_row[0]));
					float32x4_t a1 = (gw_nvec >= 2u) ? vmulq_f32(vdupq_n_f32(pCoeff[0]), vld1q_f32(tmp_row[0] + 4)) : z;
					float32x4_t a2 = (gw_nvec >= 3u) ? vmulq_f32(vdupq_n_f32(pCoeff[0]), vld1q_f32(tmp_row[0] + 8)) : z;
					for (uint32_t y = 1u; y < bh; y++)
					{
						float32x4_t cy = vdupq_n_f32(pCoeff[y]);
						a0 = vaddq_f32(a0, vmulq_f32(cy, vld1q_f32(tmp_row[y])));
						if (gw_nvec >= 2u) a1 = vaddq_f32(a1, vmulq_f32(cy, vld1q_f32(tmp_row[y] + 4)));
						if (gw_nvec >= 3u) a2 = vaddq_f32(a2, vmulq_f32(cy, vld1q_f32(tmp_row[y] + 8)));
					}
					vst1q_f32(out_row, a0);
					if (gw_nvec >= 2u) vst1q_f32(out_row + 4, a1);
					if (gw_nvec >= 3u) vst1q_f32(out_row + 8, a2);
					memcpy(pDst + gy * gw, out_row, gw * sizeof(float));
				}
			}
		}
		if (nch < 4u) for (uint32_t i = 0; i < ng; i++) dst_ch[3][i] = 255.0f;
	}

	static void neon_compute_ideal_fullres_weights(
		uint32_t num_pixels, uint32_t num_parts, const uint8_t* pPart_map,
		bool dual_plane, uint32_t ccs,
		const float ep0_f[4][4], const float dir0[4][4],
		const float inv_len2_0[4], const float inv_d1[4],
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		float out_w0[MAX_BLOCK_PIXELS], float out_w1[MAX_BLOCK_PIXELS])
	{
		if ((num_parts <= 1u) || !pPart_map)
			pPart_map = s_zero_part_map;
		if (num_pixels < 4u)
		{
			scalar_compute_ideal_fullres_weights(num_pixels, num_parts, pPart_map, dual_plane, ccs, ep0_f, dir0, inv_len2_0, inv_d1, ch_buf, out_w0, out_w1);
			return;
		}
		const float32x4_t c0 = vdupq_n_f32(0.0f);
		const float32x4_t c64 = vdupq_n_f32(64.0f);
		if (num_parts <= 1u)
		{
			const float32x4_t e0[4] = { vdupq_n_f32(ep0_f[0][0]), vdupq_n_f32(ep0_f[0][1]), vdupq_n_f32(ep0_f[0][2]), vdupq_n_f32(ep0_f[0][3]) };
			const float32x4_t d0[4] = { vdupq_n_f32(dir0[0][0]), vdupq_n_f32(dir0[0][1]), vdupq_n_f32(dir0[0][2]), vdupq_n_f32(dir0[0][3]) };
			const float32x4_t inv_l2 = vdupq_n_f32(inv_len2_0[0]);
			const float32x4_t inv_d1_v = vdupq_n_f32(inv_d1[0]);
			auto do4 = [&](uint32_t ofs)
			{
				float32x4_t t0 = vmulq_f32(vsubq_f32(vld1q_f32(ch_buf[0] + ofs), e0[0]), d0[0]);
				float32x4_t t1 = vmulq_f32(vsubq_f32(vld1q_f32(ch_buf[1] + ofs), e0[1]), d0[1]);
				float32x4_t t2 = vmulq_f32(vsubq_f32(vld1q_f32(ch_buf[2] + ofs), e0[2]), d0[2]);
				float32x4_t t3 = vmulq_f32(vsubq_f32(vld1q_f32(ch_buf[3] + ofs), e0[3]), d0[3]);
				float32x4_t dot0 = vaddq_f32(vaddq_f32(vaddq_f32(t0, t1), t2), t3);
				vst1q_f32(out_w0 + ofs, neon_clamp_f32(vmulq_f32(dot0, inv_l2), c0, c64));
				if (dual_plane && out_w1)
					vst1q_f32(out_w1 + ofs, neon_clamp_f32(vmulq_f32(vsubq_f32(vld1q_f32(ch_buf[ccs] + ofs), e0[ccs]), inv_d1_v), c0, c64));
			};
			for (uint32_t i = 0; i + 4u <= num_pixels; i += 4u) do4(i);
			if (num_pixels & 3u) do4(num_pixels - 4u);
		}
		else
		{
			float32x4_t e0_tbl[4], d0_tbl[4];
			for (uint32_t c = 0; c < 4u; c++)
			{
				const float ea[4] = { ep0_f[0][c], ep0_f[1][c], ep0_f[2][c], ep0_f[3][c] };
				const float da[4] = { dir0[0][c], dir0[1][c], dir0[2][c], dir0[3][c] };
				e0_tbl[c] = vld1q_f32(ea);
				d0_tbl[c] = vld1q_f32(da);
			}
			float32x4_t inv_l2_tbl = vld1q_f32(inv_len2_0);
			float32x4_t inv_d1_tbl = vld1q_f32(inv_d1);
			auto do4 = [&](uint32_t ofs)
			{
				// Register-only byte-shuffle mask construction (avoids stack store-to-load forwarding stall)
				const uint32_t p0 = (uint32_t)pPart_map[ofs]      * 0x04040404u + 0x03020100u;
				const uint32_t p1 = (uint32_t)pPart_map[ofs + 1u] * 0x04040404u + 0x03020100u;
				const uint32_t p2 = (uint32_t)pPart_map[ofs + 2u] * 0x04040404u + 0x03020100u;
				const uint32_t p3 = (uint32_t)pPart_map[ofs + 3u] * 0x04040404u + 0x03020100u;
				uint32x4_t bsh32 = vdupq_n_u32(p0);
				bsh32 = vsetq_lane_u32(p1, bsh32, 1);
				bsh32 = vsetq_lane_u32(p2, bsh32, 2);
				bsh32 = vsetq_lane_u32(p3, bsh32, 3);
				const uint8x16_t bsh = vreinterpretq_u8_u32(bsh32);
				float32x4_t t0 = vmulq_f32(vsubq_f32(vld1q_f32(ch_buf[0] + ofs), neon_lut4_f32(e0_tbl[0], bsh)), neon_lut4_f32(d0_tbl[0], bsh));
				float32x4_t t1 = vmulq_f32(vsubq_f32(vld1q_f32(ch_buf[1] + ofs), neon_lut4_f32(e0_tbl[1], bsh)), neon_lut4_f32(d0_tbl[1], bsh));
				float32x4_t t2 = vmulq_f32(vsubq_f32(vld1q_f32(ch_buf[2] + ofs), neon_lut4_f32(e0_tbl[2], bsh)), neon_lut4_f32(d0_tbl[2], bsh));
				float32x4_t t3 = vmulq_f32(vsubq_f32(vld1q_f32(ch_buf[3] + ofs), neon_lut4_f32(e0_tbl[3], bsh)), neon_lut4_f32(d0_tbl[3], bsh));
				float32x4_t dot0 = vaddq_f32(vaddq_f32(vaddq_f32(t0, t1), t2), t3);
				vst1q_f32(out_w0 + ofs, neon_clamp_f32(vmulq_f32(dot0, neon_lut4_f32(inv_l2_tbl, bsh)), c0, c64));
				if (dual_plane && out_w1)
					vst1q_f32(out_w1 + ofs, neon_clamp_f32(vmulq_f32(vsubq_f32(vld1q_f32(ch_buf[ccs] + ofs), neon_lut4_f32(e0_tbl[ccs], bsh)), neon_lut4_f32(inv_d1_tbl, bsh)), c0, c64));
			};
			for (uint32_t i = 0; i + 4u <= num_pixels; i += 4u) do4(i);
			if (num_pixels & 3u) do4(num_pixels - 4u);
		}
	}

	// --- Batch S2 ARM64 NEON Helpers & Kernels (zero FP FMA, zero vector subscripting) ---

	static inline void neon_interp_8_rgba(
		const int ep[4][2],
		bool is_srgb,
		int16x8_t w8,
		uint8_t out_rgba[8][4])
	{
		uint8x8x4_t ch;
		const int16x8_t c32 = vdupq_n_s16(32);
		for (uint32_t c = 0; c < 4u; c++)
		{
			const int16x8_t l0 = vdupq_n_s16((int16_t)(ep[c][0] << 6));
			const int16x8_t dl = vdupq_n_s16((int16_t)(ep[c][1] - ep[c][0]));
			int16x8_t dec16 = is_srgb ? neon_interp8_srgb(l0, dl, w8, c32) : neon_interp8_ldr8(l0, dl, w8, c32);
			ch.val[c] = vqmovun_s16(dec16);
		}
		vst4_u8(out_rgba[0], ch);
	}

	static inline void neon_eval4_unit_cw(
		uint32_t v0, uint32_t v1, uint32_t v2, uint32_t v3,
		int16x8_t px_i16,
		int16x8_t ch_mask,
		uint32_t out_e[4])
	{
		uint32x4_t p32 = vdupq_n_u32(v0);
		p32 = vsetq_lane_u32(v1, p32, 1);
		p32 = vsetq_lane_u32(v2, p32, 2);
		p32 = vsetq_lane_u32(v3, p32, 3);
		uint8x16_t packed = vreinterpretq_u8_u32(p32);
		int16x8_t d01 = vandq_s16(vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(packed))), px_i16), ch_mask);
		int16x8_t d23 = vandq_s16(vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_high_u8(packed))), px_i16), ch_mask);
		int32x4_t s0 = vmull_s16(vget_low_s16(d01), vget_low_s16(d01));
		int32x4_t s1 = vmull_s16(vget_high_s16(d01), vget_high_s16(d01));
		int32x4_t s2 = vmull_s16(vget_low_s16(d23), vget_low_s16(d23));
		int32x4_t s3 = vmull_s16(vget_high_s16(d23), vget_high_s16(d23));
		int32x4_t p01 = vpaddq_s32(s0, s1);
		int32x4_t p23 = vpaddq_s32(s2, s3);
		int32x4_t hs = vpaddq_s32(p01, p23);
		vst1q_u32(out_e, vreinterpretq_u32_s32(hs));
	}

	static inline void neon_eval4_gen_cw32(
		uint32_t v0, uint32_t v1, uint32_t v2, uint32_t v3,
		int16x8_t px_i16,
		uint32x4_t cw_u32,
		uint32_t out_e[4])
	{
		uint32x4_t p32 = vdupq_n_u32(v0);
		p32 = vsetq_lane_u32(v1, p32, 1);
		p32 = vsetq_lane_u32(v2, p32, 2);
		p32 = vsetq_lane_u32(v3, p32, 3);
		uint8x16_t packed = vreinterpretq_u8_u32(p32);
		int16x8_t d01 = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(packed))), px_i16);
		int16x8_t d23 = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_high_u8(packed))), px_i16);
		uint32x4_t s0 = vmulq_u32(vreinterpretq_u32_s32(vmull_s16(vget_low_s16(d01), vget_low_s16(d01))), cw_u32);
		uint32x4_t s1 = vmulq_u32(vreinterpretq_u32_s32(vmull_s16(vget_high_s16(d01), vget_high_s16(d01))), cw_u32);
		uint32x4_t s2 = vmulq_u32(vreinterpretq_u32_s32(vmull_s16(vget_low_s16(d23), vget_low_s16(d23))), cw_u32);
		uint32x4_t s3 = vmulq_u32(vreinterpretq_u32_s32(vmull_s16(vget_high_s16(d23), vget_high_s16(d23))), cw_u32);
		uint32x4_t hs = vpaddq_u32(vpaddq_u32(s0, s1), vpaddq_u32(s2, s3));
		vst1q_u32(out_e, hs);
	}

	static bool neon_polish_weights_fullgrid(
		uint32_t num_pixels,
		uint32_t num_parts,
		const uint8_t* pPart_map,
		bool is_srgb,
		bool dual_plane,
		uint32_t ccs,
		int num_levels,
		const uint8_t* pISE_to_val,
		const uint8_t* pISE_to_rank,
		const uint8_t* pRank_to_ISE,
		const uint8_t* pVal_to_ise,
		const int ep8[4][4][2],
		const uint8_t* pSrc_rgba,
		const uint32_t cw[4],
		uint32_t max_passes,
		int search_radius,
		uint8_t* pWeights,
		uint64_t& out_total_u64)
	{
		if ((num_parts <= 1u) || !pPart_map)
			pPart_map = s_zero_part_map;

		uint8_t rank_lut[4][32][4];
		int16_t w_ranks[32];
		memset(w_ranks, 0, sizeof(w_ranks));
		for (int r = 0; r < num_levels; r++)
			w_ranks[r] = (int16_t)pISE_to_val[pRank_to_ISE[r]];

		for (uint32_t s = 0; s < num_parts; s++)
		{
			for (int b = 0; b < num_levels; b += 8)
				neon_interp_8_rgba(ep8[s], is_srgb, vld1q_s16(w_ranks + b), rank_lut[s] + b);
		}

		uint32_t rank_lut32[4][32];
		for (uint32_t s = 0; s < num_parts; s++)
			for (int r = 0; r < num_levels; r++)
				rank_lut32[s][r] = simd_load_u32(rank_lut[s][r]);

		const uint32_t num_planes = dual_plane ? 2u : 1u;
		const bool unit_cw = (cw[0] == 1u) && (cw[1] == 1u) && (cw[2] == 1u) && (cw[3] == 1u);
		const uint32_t max_cw = (cw[0] > cw[1] ? cw[0] : cw[1]) > (cw[2] > cw[3] ? cw[2] : cw[3])
			? (cw[0] > cw[1] ? cw[0] : cw[1]) : (cw[2] > cw[3] ? cw[2] : cw[3]);
		const bool use_cw32 = (!unit_cw) && (max_cw <= 8192u);

		bool any_changed = false;
		uint64_t total_u64 = 0;

		for (uint32_t plane = 0; plane < num_planes; plane++)
		{
			int e0_s[4][4];
			int64_t wd_s[4][4];
			int64_t den_s[4];
			uint32_t eff_cw[4];
			int16_t mask16_arr[8];
			for (uint32_t c = 0; c < 4u; c++)
			{
				const bool active = (!dual_plane) || ((plane == 1u) ? (c == ccs) : (c != ccs));
				eff_cw[c] = active ? cw[c] : 0u;
				mask16_arr[c] = active ? (int16_t)-1 : (int16_t)0;
				mask16_arr[c + 4u] = mask16_arr[c];
			}
			const int16x8_t ch_mask = vld1q_s16(mask16_arr);
			const uint32x4_t cw_u32 = vld1q_u32(eff_cw);

			for (uint32_t s = 0; s < num_parts; s++)
			{
				int64_t den = 0;
				for (uint32_t c = 0; c < 4u; c++)
				{
					e0_s[s][c] = ep8[s][c][0];
					const int d = ep8[s][c][1] - ep8[s][c][0];
					if (eff_cw[c] != 0u && d != 0)
					{
						wd_s[s][c] = (int64_t)eff_cw[c] * (int64_t)d;
						den += (int64_t)eff_cw[c] * (int64_t)d * (int64_t)d;
					}
					else wd_s[s][c] = 0;
				}
				den_s[s] = den;
			}

			for (uint32_t ti = 0; ti < num_pixels; ti++)
			{
				const uint32_t subset = (num_parts > 1u) ? (uint32_t)pPart_map[ti] : 0u;
				const uint8_t* px = pSrc_rgba + ti * 4u;
				const uint32_t w_idx = ti * num_planes + plane;
				const uint8_t orig_ise = pWeights[w_idx];
				int best_rank = (int)pISE_to_rank[orig_ise];
				const uint32_t* lut32 = rank_lut32[subset];

				const uint8x8_t px_u8 = vreinterpret_u8_u32(vdup_n_u32(simd_load_u32(px)));
				const int16x8_t px_i16 = vreinterpretq_s16_u16(vmovl_u8(px_u8));

				auto eval4 = [&](int r0, int r1, int r2, int r3, uint64_t out64[4])
				{
					if (unit_cw)
					{
						uint32_t e32[4];
						neon_eval4_unit_cw(lut32[r0], lut32[r1], lut32[r2], lut32[r3], px_i16, ch_mask, e32);
						out64[0] = e32[0]; out64[1] = e32[1]; out64[2] = e32[2]; out64[3] = e32[3];
					}
					else if (use_cw32)
					{
						uint32_t e32[4];
						neon_eval4_gen_cw32(lut32[r0], lut32[r1], lut32[r2], lut32[r3], px_i16, cw_u32, e32);
						out64[0] = e32[0]; out64[1] = e32[1]; out64[2] = e32[2]; out64[3] = e32[3];
					}
					else
					{
						out64[0] = simd_eval_rgba_u64_scalar(rank_lut[subset][r0], px, cw, dual_plane, plane, ccs);
						out64[1] = simd_eval_rgba_u64_scalar(rank_lut[subset][r1], px, cw, dual_plane, plane, ccs);
						out64[2] = simd_eval_rgba_u64_scalar(rank_lut[subset][r2], px, cw, dual_plane, plane, ccs);
						out64[3] = simd_eval_rgba_u64_scalar(rank_lut[subset][r3], px, cw, dual_plane, plane, ccs);
					}
				};

				const int64_t den = den_s[subset];
				int r_ideal = -1;
				if (den > 0)
				{
					int w_ideal;
					if ((max_cw <= 8192u) && (den <= 33292288LL))
					{
						const int32_t num =
							(int32_t)wd_s[subset][0] * ((int32_t)px[0] - e0_s[subset][0]) +
							(int32_t)wd_s[subset][1] * ((int32_t)px[1] - e0_s[subset][1]) +
							(int32_t)wd_s[subset][2] * ((int32_t)px[2] - e0_s[subset][2]) +
							(int32_t)wd_s[subset][3] * ((int32_t)px[3] - e0_s[subset][3]);
						if (num <= 0) w_ideal = 0;
						else if (num >= (int32_t)den) w_ideal = 64;
						else w_ideal = (int)(((uint32_t)num * 64u + ((uint32_t)den >> 1)) / (uint32_t)den);
					}
					else
					{
						const int64_t num =
							wd_s[subset][0] * (int64_t)((int)px[0] - e0_s[subset][0]) +
							wd_s[subset][1] * (int64_t)((int)px[1] - e0_s[subset][1]) +
							wd_s[subset][2] * (int64_t)((int)px[2] - e0_s[subset][2]) +
							wd_s[subset][3] * (int64_t)((int)px[3] - e0_s[subset][3]);
						if (num <= 0) w_ideal = 0;
						else if (num >= den) w_ideal = 64;
						else w_ideal = (int)((num * 64 + (den >> 1)) / den);
					}
					r_ideal = (int)pISE_to_rank[pVal_to_ise[w_ideal]];
				}

				const int rm1 = (r_ideal > 0) ? (r_ideal - 1) : best_rank;
				const int r0p = (r_ideal >= 0) ? r_ideal : best_rank;
				const int rp1 = (r_ideal >= 0 && r_ideal + 1 < num_levels) ? (r_ideal + 1) : best_rank;

				uint64_t e4[4];
				eval4(best_rank, rm1, r0p, rp1, e4);
				uint64_t best_e = e4[0];
				if (best_e == 0)
					continue;

				uint8_t best_ise = orig_ise;
				if (r_ideal >= 0)
				{
					if ((r_ideal > 0) && (e4[1] < best_e)) { best_e = e4[1]; best_rank = r_ideal - 1; best_ise = pRank_to_ISE[best_rank]; any_changed = true; }
					if (e4[2] < best_e) { best_e = e4[2]; best_rank = r_ideal; best_ise = pRank_to_ISE[best_rank]; any_changed = true; }
					if ((r_ideal + 1 < num_levels) && (e4[3] < best_e)) { best_e = e4[3]; best_rank = r_ideal + 1; best_ise = pRank_to_ISE[best_rank]; any_changed = true; }
				}

				for (uint32_t pass = 0; (pass < max_passes) && (best_e > 0); pass++)
				{
					const int center = best_rank;
					bool improved = false;
					for (int base_step = 1; base_step <= search_radius; base_step += 2)
					{
						const int s1 = base_step, s2 = base_step + 1;
						const bool has_s2 = (s2 <= search_radius);
						const int c0 = center - s1, c1 = center + s1;
						const int c2 = has_s2 ? (center - s2) : -1;
						const int c3 = has_s2 ? (center + s2) : num_levels;
						eval4((c0 >= 0) ? c0 : center, (c1 < num_levels) ? c1 : center,
							(c2 >= 0) ? c2 : center, (c3 < num_levels) ? c3 : center, e4);
						if ((c0 >= 0) && (e4[0] < best_e)) { best_e = e4[0]; best_rank = c0; best_ise = pRank_to_ISE[c0]; improved = true; any_changed = true; }
						if ((c1 < num_levels) && (e4[1] < best_e)) { best_e = e4[1]; best_rank = c1; best_ise = pRank_to_ISE[c1]; improved = true; any_changed = true; }
						if ((c2 >= 0) && (e4[2] < best_e)) { best_e = e4[2]; best_rank = c2; best_ise = pRank_to_ISE[c2]; improved = true; any_changed = true; }
						if ((c3 < num_levels) && (e4[3] < best_e)) { best_e = e4[3]; best_rank = c3; best_ise = pRank_to_ISE[c3]; improved = true; any_changed = true; }
					}
					if (!improved) break;
				}
				pWeights[w_idx] = best_ise;
				total_u64 += best_e;
			}
		}
		out_total_u64 = total_u64;
		return any_changed;
	}

	static bool neon_polish_weights_upsampled(
		uint32_t num_pixels,
		uint32_t num_grid,
		uint32_t num_parts,
		const uint8_t* pPart_map,
		bool is_srgb,
		bool dual_plane,
		uint32_t ccs,
		int num_levels,
		const uint8_t* pISE_to_val,
		const uint8_t* pISE_to_rank,
		const uint8_t* pRank_to_ISE,
		const int ep8[4][4][2],
		const uint8_t* pSrc_rgba,
		const uint32_t cw[4],
		const uint16_t* pInf_ofs,
		const uint8_t* pInf_texel,
		const uint8_t* pInf_w16,
		const uint64_t* pGrid_nbr_mask,
		uint32_t max_passes,
		int search_radius,
		uint8_t* pWeights,
		uint64_t& out_total_u64)
	{
		if ((num_parts <= 1u) || !pPart_map)
			pPart_map = s_zero_part_map;

		uint8_t interp_lut[4][65][4];
		static const int16_t w_init[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
		const int16x8_t w_base = vld1q_s16(w_init);
		const int16x8_t w_step = vdupq_n_s16(8);
		for (uint32_t s = 0; s < num_parts; s++)
		{
			int16x8_t wv = w_base;
			for (uint32_t b = 0; b < 64u; b += 8u)
			{
				neon_interp_8_rgba(ep8[s], is_srgb, wv, interp_lut[s] + b);
				wv = vaddq_s16(wv, w_step);
			}
			interp_lut[s][64][0] = (uint8_t)ep8[s][0][1];
			interp_lut[s][64][1] = (uint8_t)ep8[s][1][1];
			interp_lut[s][64][2] = (uint8_t)ep8[s][2][1];
			interp_lut[s][64][3] = (uint8_t)ep8[s][3][1];
		}

		const uint32_t num_planes = dual_plane ? 2u : 1u;
		const bool unit_cw = (cw[0] == 1u) && (cw[1] == 1u) && (cw[2] == 1u) && (cw[3] == 1u);
		const uint32_t wr = cw[0], wg = cw[1], wb = cw[2], wa = cw[3];

		int acc[2][MAX_BLOCK_PIXELS];
		memset(acc, 0, sizeof(acc));
		for (uint32_t plane = 0; plane < num_planes; plane++)
		{
			for (uint32_t g = 0; g < num_grid; g++)
			{
				const int v = (int)pISE_to_val[pWeights[g * num_planes + plane]];
				if (v == 0) continue;
				const uint16_t start = pInf_ofs[g], end = pInf_ofs[g + 1u];
				for (uint16_t e = start; e < end; e++)
					acc[plane][pInf_texel[e]] += (int)pInf_w16[e] * v;
			}
		}

		auto eval_texel_u64 = [&](uint32_t plane, uint32_t ti, uint32_t w) -> uint64_t
		{
			const uint32_t subset = (num_parts > 1u) ? (uint32_t)pPart_map[ti] : 0u;
			return simd_eval_rgba_u64_scalar(interp_lut[subset][w], pSrc_rgba + ti * 4u, cw, dual_plane, plane, ccs);
		};

		const uint64_t all_grid_mask = (num_grid >= 64u) ? ~0ULL : (((uint64_t)1u << num_grid) - 1u);
		uint64_t dirty_mask[2] = { all_grid_mask, all_grid_mask };
		bool any_changed = false;

		uint64_t tex_err[2][MAX_BLOCK_PIXELS];
		uint64_t total_wsse_u64 = 0;
		for (uint32_t plane = 0; plane < num_planes; plane++)
		{
			const int* pAcc = acc[plane];
			for (uint32_t ti = 0; ti < num_pixels; ti++)
			{
				const uint32_t w = (uint32_t)(pAcc[ti] + 8) >> 4;
				const uint64_t te = eval_texel_u64(plane, ti, w);
				tex_err[plane][ti] = te;
				total_wsse_u64 += te;
			}
		}

		for (uint32_t pass = 0; pass < max_passes; pass++)
		{
			bool pass_changed = false;
			for (uint32_t plane = 0; plane < num_planes; plane++)
			{
				uint64_t cur_dirty = dirty_mask[plane];
				dirty_mask[plane] = 0ULL;
				if (!cur_dirty) continue;

				int* pAcc = acc[plane];
				uint64_t* pTexErr = tex_err[plane];
				for (uint32_t g = 0; g < num_grid; g++)
				{
					if (!((cur_dirty >> g) & 1ULL)) continue;
					const uint16_t start = pInf_ofs[g], end = pInf_ofs[g + 1u];
					if (start == end) continue;

					uint64_t orig_local = 0;
					for (uint16_t e = start; e < end; e++)
						orig_local += pTexErr[pInf_texel[e]];
					if (orig_local == 0) continue;

					const uint32_t w_idx = g * num_planes + plane;
					const uint8_t orig_ise = pWeights[w_idx];
					const int orig_val = (int)pISE_to_val[orig_ise];
					const int cur_rank = (int)pISE_to_rank[orig_ise];
					uint64_t best_local = orig_local;
					uint8_t best_ise = orig_ise;
					int best_dv = 0;

					for (int step = 1; step <= search_radius; step++)
					{
						const int nr_m = cur_rank - step, nr_p = cur_rank + step;
						if ((nr_m >= 0) && (nr_p < num_levels) && (!dual_plane) && unit_cw)
						{
							const uint8_t ise_m = pRank_to_ISE[nr_m], ise_p = pRank_to_ISE[nr_p];
							const int dv_m = (int)pISE_to_val[ise_m] - orig_val;
							const int dv_p = (int)pISE_to_val[ise_p] - orig_val;
							const uint32_t limit32 = (best_local <= 0xFFFFFFFFULL) ? (uint32_t)best_local : 0xFFFFFFFFu;
							uint32_t err_m = 0u, err_p = 0u;
							bool alive_m = true, alive_p = true;
							if (num_parts <= 1u)
							{
								const uint8_t (*lut)[4] = interp_lut[0];
								for (uint16_t e = start; e < end; e++)
								{
									const uint32_t ti = pInf_texel[e];
									const int base_a = pAcc[ti] + 8, w16 = (int)pInf_w16[e];
									const uint8_t* px = pSrc_rgba + ti * 4u;
									const int pr = (int)px[0], pg = (int)px[1], pb = (int)px[2], pa = (int)px[3];
									if (alive_m)
									{
										const uint8_t* dc = lut[(uint32_t)(base_a + w16 * dv_m) >> 4];
										const int dr = (int)dc[0] - pr, dg = (int)dc[1] - pg, db = (int)dc[2] - pb, da = (int)dc[3] - pa;
										err_m += (uint32_t)(dr * dr + dg * dg + db * db + da * da);
										if (err_m >= limit32) alive_m = false;
									}
									if (alive_p)
									{
										const uint8_t* dc = lut[(uint32_t)(base_a + w16 * dv_p) >> 4];
										const int dr = (int)dc[0] - pr, dg = (int)dc[1] - pg, db = (int)dc[2] - pb, da = (int)dc[3] - pa;
										err_p += (uint32_t)(dr * dr + dg * dg + db * db + da * da);
										if (err_p >= limit32) alive_p = false;
									}
									if (!(alive_m | alive_p)) break;
								}
							}
							else
							{
								for (uint16_t e = start; e < end; e++)
								{
									const uint32_t ti = pInf_texel[e];
									const int base_a = pAcc[ti] + 8, w16 = (int)pInf_w16[e];
									const uint8_t* px = pSrc_rgba + ti * 4u;
									const uint8_t (*lut)[4] = interp_lut[pPart_map[ti]];
									const int pr = (int)px[0], pg = (int)px[1], pb = (int)px[2], pa = (int)px[3];
									if (alive_m)
									{
										const uint8_t* dc = lut[(uint32_t)(base_a + w16 * dv_m) >> 4];
										const int dr = (int)dc[0] - pr, dg = (int)dc[1] - pg, db = (int)dc[2] - pb, da = (int)dc[3] - pa;
										err_m += (uint32_t)(dr * dr + dg * dg + db * db + da * da);
										if (err_m >= limit32) alive_m = false;
									}
									if (alive_p)
									{
										const uint8_t* dc = lut[(uint32_t)(base_a + w16 * dv_p) >> 4];
										const int dr = (int)dc[0] - pr, dg = (int)dc[1] - pg, db = (int)dc[2] - pb, da = (int)dc[3] - pa;
										err_p += (uint32_t)(dr * dr + dg * dg + db * db + da * da);
										if (err_p >= limit32) alive_p = false;
									}
									if (!(alive_m | alive_p)) break;
								}
							}
							if (alive_m && ((uint64_t)err_m < best_local)) { best_local = (uint64_t)err_m; best_ise = ise_m; best_dv = dv_m; pass_changed = true; any_changed = true; }
							if (alive_p && ((uint64_t)err_p < best_local)) { best_local = (uint64_t)err_p; best_ise = ise_p; best_dv = dv_p; pass_changed = true; any_changed = true; }
						}
						else
						{
							for (int dir = -1; dir <= 1; dir += 2)
							{
								const int nr = cur_rank + dir * step;
								if ((nr < 0) || (nr >= num_levels)) continue;
								const uint8_t trial_ise = pRank_to_ISE[nr];
								const int dv = (int)pISE_to_val[trial_ise] - orig_val;
								uint64_t err = 0;
								if (!dual_plane)
								{
									for (uint16_t e = start; e < end; e++)
									{
										const uint32_t ti = pInf_texel[e];
										const uint32_t w = (uint32_t)(pAcc[ti] + (int)pInf_w16[e] * dv + 8) >> 4;
										const uint32_t subset = (num_parts > 1u) ? (uint32_t)pPart_map[ti] : 0u;
										const uint8_t* dc = interp_lut[subset][w];
										const uint8_t* px = pSrc_rgba + ti * 4u;
										const int dr = (int)dc[0] - (int)px[0], dg = (int)dc[1] - (int)px[1];
										const int db = (int)dc[2] - (int)px[2], da = (int)dc[3] - (int)px[3];
										err += (uint64_t)(dr * dr) * wr + (uint64_t)(dg * dg) * wg +
											(uint64_t)(db * db) * wb + (uint64_t)(da * da) * wa;
										if (err >= best_local) break;
									}
								}
								else
								{
									for (uint16_t e = start; e < end; e++)
									{
										const uint32_t ti = pInf_texel[e];
										const uint32_t w = (uint32_t)(pAcc[ti] + (int)pInf_w16[e] * dv + 8) >> 4;
										err += eval_texel_u64(plane, ti, w);
										if (err >= best_local) break;
									}
								}
								if (err < best_local) { best_local = err; best_ise = trial_ise; best_dv = dv; pass_changed = true; any_changed = true; }
							}
						}
					}

					if (best_dv != 0)
					{
						pWeights[w_idx] = best_ise;
						total_wsse_u64 = total_wsse_u64 - orig_local + best_local;
						for (uint16_t e = start; e < end; e++)
						{
							const uint32_t ti = pInf_texel[e];
							const int new_acc = pAcc[ti] + (int)pInf_w16[e] * best_dv;
							pAcc[ti] = new_acc;
							pTexErr[ti] = eval_texel_u64(plane, ti, (uint32_t)(new_acc + 8) >> 4);
						}
						const uint64_t nbr = pGrid_nbr_mask[g];
						cur_dirty |= nbr;
						dirty_mask[plane] |= nbr;
					}
				}
			}
			if (!pass_changed) break;
		}
		out_total_u64 = total_wsse_u64;
		return any_changed;
	}

	static void neon_p2_hamming_scan(
		uint32_t num_pats,
		uint32_t num_pixels,
		uint64_t des_w0,
		uint64_t des_w1,
		uint64_t des_w2,
		const uint64_t* pM0_w0,
		const uint64_t* pM0_w1,
		const uint64_t* pM0_w2,
		uint8_t* pOut_dists)
	{
		const uint64x2_t vdes0 = vdupq_n_u64(des_w0);
		auto finish2 = [&](uint8x16_t pop_bytes, uint8_t* dst)
		{
			const uint32_t p0 = (uint32_t)vaddv_u8(vget_low_u8(pop_bytes));
			const uint32_t p1 = (uint32_t)vaddv_u8(vget_high_u8(pop_bytes));
			dst[0] = (uint8_t)((p0 < num_pixels - p0) ? p0 : (num_pixels - p0));
			dst[1] = (uint8_t)((p1 < num_pixels - p1) ? p1 : (num_pixels - p1));
		};

		if (num_pixels <= 64u)
		{
			for (uint32_t pi = 0; pi < num_pats; pi += 2u)
			{
				uint8x16_t x0 = vreinterpretq_u8_u64(veorq_u64(vld1q_u64(pM0_w0 + pi), vdes0));
				finish2(vcntq_u8(x0), pOut_dists + pi);
			}
		}
		else if (num_pixels <= 128u)
		{
			const uint64x2_t vdes1 = vdupq_n_u64(des_w1);
			for (uint32_t pi = 0; pi < num_pats; pi += 2u)
			{
				uint8x16_t x0 = vreinterpretq_u8_u64(veorq_u64(vld1q_u64(pM0_w0 + pi), vdes0));
				uint8x16_t x1 = vreinterpretq_u8_u64(veorq_u64(vld1q_u64(pM0_w1 + pi), vdes1));
				finish2(vaddq_u8(vcntq_u8(x0), vcntq_u8(x1)), pOut_dists + pi);
			}
		}
		else
		{
			const uint64x2_t vdes1 = vdupq_n_u64(des_w1);
			const uint64x2_t vdes2 = vdupq_n_u64(des_w2);
			for (uint32_t pi = 0; pi < num_pats; pi += 2u)
			{
				uint8x16_t x0 = vreinterpretq_u8_u64(veorq_u64(vld1q_u64(pM0_w0 + pi), vdes0));
				uint8x16_t x1 = vreinterpretq_u8_u64(veorq_u64(vld1q_u64(pM0_w1 + pi), vdes1));
				uint8x16_t x2 = vreinterpretq_u8_u64(veorq_u64(vld1q_u64(pM0_w2 + pi), vdes2));
				finish2(vaddq_u8(vaddq_u8(vcntq_u8(x0), vcntq_u8(x1)), vcntq_u8(x2)), pOut_dists + pi);
			}
		}
	}

	static inline uint32_t neon_movemask_u8(uint8x16_t m, uint8x16_t bit_weights)
	{
		uint8x16_t b = vandq_u8(m, bit_weights);
		const uint32_t lo = (uint32_t)vaddv_u8(vget_low_u8(b));
		const uint32_t hi = (uint32_t)vaddv_u8(vget_high_u8(b));
		return lo | (hi << 8);
	}

	static void neon_select_top_k_u8(
		const uint8_t* pDists,
		uint32_t num_pats,
		uint32_t max_dist,
		uint32_t out_k,
		uint16_t* pOut_top)
	{
		if (out_k == 0u)
			return;
		const uint32_t md = (max_dist <= 255u) ? max_dist : 255u;

		uint16_t cnt[256];
		const uint8x16_t vmd = vdupq_n_u8((uint8_t)md);

		if ((md <= 15u) && (num_pats <= 4080u))
		{
			uint8x16_t acc[16];
			for (uint32_t b = 0; b <= md; b++)
				acc[b] = vdupq_n_u8(0);
			uint32_t pi = 0;
			for (; pi + 16u <= num_pats; pi += 16u)
			{
				uint8x16_t v = vminq_u8(vld1q_u8(pDists + pi), vmd);
				for (uint32_t b = 0; b <= md; b++)
					acc[b] = vsubq_u8(acc[b], vceqq_u8(v, vdupq_n_u8((uint8_t)b)));
			}
			for (uint32_t b = 0; b <= md; b++)
				cnt[b] = (uint16_t)vaddlvq_u8(acc[b]);
			for (; pi < num_pats; pi++)
			{
				const uint32_t d = pDists[pi];
				cnt[(d <= md) ? d : md]++;
			}
		}
		else
		{
			uint16_t c0[256], c1[256], c2[256], c3[256];
			const size_t nbytes = sizeof(uint16_t) * (md + 1u);
			memset(c0, 0, nbytes); memset(c1, 0, nbytes); memset(c2, 0, nbytes); memset(c3, 0, nbytes);
			uint32_t pi = 0;
			for (; pi + 4u <= num_pats; pi += 4u)
			{
				const uint32_t d0 = pDists[pi], d1 = pDists[pi + 1u], d2 = pDists[pi + 2u], d3 = pDists[pi + 3u];
				c0[(d0 <= md) ? d0 : md]++; c1[(d1 <= md) ? d1 : md]++;
				c2[(d2 <= md) ? d2 : md]++; c3[(d3 <= md) ? d3 : md]++;
			}
			for (; pi < num_pats; pi++)
			{
				const uint32_t d0 = pDists[pi];
				c0[(d0 <= md) ? d0 : md]++;
			}
			for (uint32_t b = 0; b <= md; b++)
				cnt[b] = (uint16_t)(c0[b] + c1[b] + c2[b] + c3[b]);
		}

		uint16_t ofs[256];
		uint32_t acc_sum = 0;
		uint32_t cutoff_d = md;
		for (uint32_t b = 0; b <= md; b++)
		{
			ofs[b] = (uint16_t)acc_sum;
			acc_sum += (uint32_t)cnt[b];
			if (acc_sum >= out_k) { cutoff_d = b; break; }
		}

		static const uint8_t s_bw[16] = { 1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128 };
		const uint8x16_t bit_weights = vld1q_u8(s_bw);

		uint32_t below_rem = ofs[cutoff_d];
		uint32_t last_rem = out_k - below_rem;
		uint32_t active_cutoff = cutoff_d;
		uint8x16_t vcut = vdupq_n_u8((uint8_t)active_cutoff);

		uint32_t pi = 0;
		for (; pi + 16u <= num_pats; pi += 16u)
		{
			uint8x16_t bv = vminq_u8(vld1q_u8(pDists + pi), vmd);
			uint8x16_t le = vcleq_u8(bv, vcut);
			uint32_t mask = neon_movemask_u8(le, bit_weights);
			if (mask == 0u) continue;
			while (mask != 0u)
			{
				const uint32_t bit = simd_ctz32(mask);
				mask &= (mask - 1u);
				const uint32_t idx = pi + bit;
				const uint32_t d = pDists[idx];
				const uint32_t b = (d <= md) ? d : md;
				if (b <= active_cutoff)
				{
					const uint32_t pos = ofs[b];
					ofs[b] = (uint16_t)(pos + 1u);
					pOut_top[pos] = (uint16_t)idx;
					if (b < cutoff_d)
					{
						below_rem--;
						if ((below_rem | last_rem) == 0u) return;
					}
					else
					{
						last_rem--;
						if (last_rem == 0u)
						{
							if (below_rem == 0u) return;
							active_cutoff = cutoff_d - 1u;
							vcut = vdupq_n_u8((uint8_t)active_cutoff);
						}
					}
				}
			}
		}

		for (; pi < num_pats; pi++)
		{
			const uint32_t d = pDists[pi];
			const uint32_t b = (d <= md) ? d : md;
			if (b <= active_cutoff)
			{
				const uint32_t pos = ofs[b];
				ofs[b] = (uint16_t)(pos + 1u);
				pOut_top[pos] = (uint16_t)pi;
				if (b < cutoff_d) { below_rem--; if ((below_rem | last_rem) == 0u) return; }
				else { last_rem--; if (last_rem == 0u) { if (below_rem == 0u) return; active_cutoff = cutoff_d - 1u; } }
			}
		}
	}

	static void neon_solve_1d_ls_moments(
		const float* pY,
		const float* pT,
		uint32_t count,
		double& out_M_t,
		double& out_M_y,
		double& out_M_tt,
		double& out_M_ty,
		double& out_t_min,
		double& out_t_max)
	{
		const double t_ref = (double)pT[0], y_ref = (double)pY[0];
		float64x2_t vt_ref = vdupq_n_f64(t_ref), vy_ref = vdupq_n_f64(y_ref);
		float64x2_t vM_t = vdupq_n_f64(0.0), vM_y = vdupq_n_f64(0.0);
		float64x2_t vM_tt = vdupq_n_f64(0.0), vM_ty = vdupq_n_f64(0.0);
		float64x2_t vt_min = vt_ref, vt_max = vt_ref;

		uint32_t k = 0;
		for (; k + 2u <= count; k += 2u)
		{
			float64x2_t t = vcvt_f64_f32(vld1_f32(pT + k));
			float64x2_t y = vcvt_f64_f32(vld1_f32(pY + k));
			float64x2_t dt = vsubq_f64(t, vt_ref);
			float64x2_t dy = vsubq_f64(y, vy_ref);
			vM_t  = vaddq_f64(vM_t, dt);
			vM_y  = vaddq_f64(vM_y, dy);
			vM_tt = vaddq_f64(vM_tt, vmulq_f64(dt, dt));
			vM_ty = vaddq_f64(vM_ty, vmulq_f64(dt, dy));
			vt_min = vbslq_f64(vcltq_f64(vt_min, t), vt_min, t);
			vt_max = vbslq_f64(vcgtq_f64(vt_max, t), vt_max, t);
		}
		double M_t = vaddvq_f64(vM_t), M_y = vaddvq_f64(vM_y);
		double M_tt = vaddvq_f64(vM_tt), M_ty = vaddvq_f64(vM_ty);
		const double mn0 = vgetq_lane_f64(vt_min, 0), mn1 = vgetq_lane_f64(vt_min, 1);
		const double mx0 = vgetq_lane_f64(vt_max, 0), mx1 = vgetq_lane_f64(vt_max, 1);
		double t_min = (mn0 < mn1) ? mn0 : mn1;
		double t_max = (mx0 > mx1) ? mx0 : mx1;
		for (; k < count; k++)
		{
			const double t = (double)pT[k];
			const double dt = t - t_ref, dy = (double)pY[k] - y_ref;
			M_t += dt; M_y += dy; M_tt += dt * dt; M_ty += dt * dy;
			if (t < t_min) t_min = t;
			if (t > t_max) t_max = t;
		}
		out_M_t = M_t; out_M_y = M_y; out_M_tt = M_tt; out_M_ty = M_ty;
		out_t_min = t_min; out_t_max = t_max;
	}

	static inline float64x2_t neon_eval_profile_x2(
		float64x2_t va,
		bool is_dp,
		const double s_uu[3],
		const double s_ut[3],
		const double s_tt[3],
		const double s_up[3],
		const double s_tp[3],
		double cw0, double cw1, double cw2)
	{
		const float64x2_t vzero = vdupq_n_f64(0.0);
		const float64x2_t vone  = vdupq_n_f64(1.0);
		const float64x2_t vtwo  = vdupq_n_f64(2.0);
		const float64x2_t v255  = vdupq_n_f64(255.0);
		const float64x2_t va2   = vmulq_f64(va, va);
		const float64x2_t va2x  = vmulq_f64(vtwo, va);

		if (!is_dp)
		{
			const float64x2_t d = vaddq_f64(
				vaddq_f64(vmulq_f64(va2, vdupq_n_f64(s_uu[0])), vmulq_f64(va2x, vdupq_n_f64(s_ut[0]))),
				vdupq_n_f64(s_tt[0]));
			const uint64x2_t d_pos = vcgtq_f64(d, vzero);
			const float64x2_t safe_d = vbslq_f64(d_pos, d, vone);
			const float64x2_t inv_d = vbslq_f64(d_pos, vdivq_f64(vone, safe_d), vzero);
			const float64x2_t d255 = vmulq_f64(v255, d);

			const float64x2_t n0 = vaddq_f64(vmulq_f64(va, vdupq_n_f64(s_up[0])), vdupq_n_f64(s_tp[0]));
			const float64x2_t n1 = vaddq_f64(vmulq_f64(va, vdupq_n_f64(s_up[1])), vdupq_n_f64(s_tp[1]));
			const float64x2_t n2 = vaddq_f64(vmulq_f64(va, vdupq_n_f64(s_up[2])), vdupq_n_f64(s_tp[2]));

			float64x2_t b0 = vmulq_f64(n0, inv_d);
			b0 = vbslq_f64(vcgeq_f64(n0, d255), v255, b0);
			b0 = vbslq_f64(vcleq_f64(n0, vzero), vzero, b0);

			float64x2_t b1 = vmulq_f64(n1, inv_d);
			b1 = vbslq_f64(vcgeq_f64(n1, d255), v255, b1);
			b1 = vbslq_f64(vcleq_f64(n1, vzero), vzero, b1);

			float64x2_t b2 = vmulq_f64(n2, inv_d);
			b2 = vbslq_f64(vcgeq_f64(n2, d255), v255, b2);
			b2 = vbslq_f64(vcleq_f64(n2, vzero), vzero, b2);

			float64x2_t t0 = vmulq_f64(vmulq_f64(vdupq_n_f64(cw0), b0), vsubq_f64(vmulq_f64(b0, d), vmulq_f64(vtwo, n0)));
			float64x2_t t1 = vmulq_f64(vmulq_f64(vdupq_n_f64(cw1), b1), vsubq_f64(vmulq_f64(b1, d), vmulq_f64(vtwo, n1)));
			float64x2_t t2 = vmulq_f64(vmulq_f64(vdupq_n_f64(cw2), b2), vsubq_f64(vmulq_f64(b2, d), vmulq_f64(vtwo, n2)));
			return vaddq_f64(vaddq_f64(t0, t1), t2);
		}
		else
		{
			const double cwa[3] = { cw0, cw1, cw2 };
			float64x2_t total = vzero;
			for (uint32_t c = 0; c < 3u; c++)
			{
				const float64x2_t dc = vaddq_f64(
					vaddq_f64(vmulq_f64(va2, vdupq_n_f64(s_uu[c])), vmulq_f64(va2x, vdupq_n_f64(s_ut[c]))),
					vdupq_n_f64(s_tt[c]));
				const uint64x2_t d_pos = vcgtq_f64(dc, vzero);
				const float64x2_t safe_d = vbslq_f64(d_pos, dc, vone);
				const float64x2_t inv_d = vbslq_f64(d_pos, vdivq_f64(vone, safe_d), vzero);
				const float64x2_t d255 = vmulq_f64(v255, dc);
				const float64x2_t nc = vaddq_f64(vmulq_f64(va, vdupq_n_f64(s_up[c])), vdupq_n_f64(s_tp[c]));
				float64x2_t bc = vmulq_f64(nc, inv_d);
				bc = vbslq_f64(vcgeq_f64(nc, d255), v255, bc);
				bc = vbslq_f64(vcleq_f64(nc, vzero), vzero, bc);
				float64x2_t tc = vmulq_f64(vmulq_f64(vdupq_n_f64(cwa[c]), bc), vsubq_f64(vmulq_f64(bc, dc), vmulq_f64(vtwo, nc)));
				total = vaddq_f64(total, tc);
			}
			return total;
		}
	}

	static void neon_solve_rgb_base_scale_ls(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		const float* pT0,
		const float* pT1,
		bool dual_plane,
		uint32_t ccs,
		uint32_t count,
		const uint8_t* pIndices,
		const float cw_f[4],
		float out_lo[4],
		float out_hi[4])
	{
		double s_uu[3] = { 0, 0, 0 }, s_ut[3] = { 0, 0, 0 }, s_tt[3] = { 0, 0, 0 };
		double s_up[3] = { 0, 0, 0 }, s_tp[3] = { 0, 0, 0 };
		double s_pp = 0.0;
		const bool is_dp = dual_plane && (pT1 != nullptr) && (ccs < 3u);
		const double cw0 = (double)cw_f[0], cw1 = (double)cw_f[1], cw2 = (double)cw_f[2];

		if (!is_dp)
		{
			double suu = 0.0, sut = 0.0, stt = 0.0;
			double sup0 = 0.0, sup1 = 0.0, sup2 = 0.0;
			double stp0 = 0.0, stp1 = 0.0, stp2 = 0.0;
			if (!pIndices)
			{
				float64x2_t v1 = vdupq_n_f64(1.0);
				float64x2_t vcw0 = vdupq_n_f64(cw0), vcw1 = vdupq_n_f64(cw1), vcw2 = vdupq_n_f64(cw2);
				float64x2_t vsuu = vdupq_n_f64(0.0), vsut = vdupq_n_f64(0.0), vstt = vdupq_n_f64(0.0);
				float64x2_t vsup0 = vdupq_n_f64(0.0), vsup1 = vdupq_n_f64(0.0), vsup2 = vdupq_n_f64(0.0);
				float64x2_t vstp0 = vdupq_n_f64(0.0), vstp1 = vdupq_n_f64(0.0), vstp2 = vdupq_n_f64(0.0);
				float64x2_t vspp = vdupq_n_f64(0.0);
				uint32_t k = 0;
				for (; k + 2u <= count; k += 2u)
				{
					float64x2_t t  = vcvt_f64_f32(vld1_f32(pT0 + k));
					float64x2_t u  = vsubq_f64(v1, t);
					float64x2_t p0 = vcvt_f64_f32(vld1_f32(ch_buf[0] + k));
					float64x2_t p1 = vcvt_f64_f32(vld1_f32(ch_buf[1] + k));
					float64x2_t p2 = vcvt_f64_f32(vld1_f32(ch_buf[2] + k));
					vsuu = vaddq_f64(vsuu, vmulq_f64(u, u));
					vsut = vaddq_f64(vsut, vmulq_f64(u, t));
					vstt = vaddq_f64(vstt, vmulq_f64(t, t));
					vsup0 = vaddq_f64(vsup0, vmulq_f64(u, p0));
					vsup1 = vaddq_f64(vsup1, vmulq_f64(u, p1));
					vsup2 = vaddq_f64(vsup2, vmulq_f64(u, p2));
					vstp0 = vaddq_f64(vstp0, vmulq_f64(t, p0));
					vstp1 = vaddq_f64(vstp1, vmulq_f64(t, p1));
					vstp2 = vaddq_f64(vstp2, vmulq_f64(t, p2));
					float64x2_t pp = vaddq_f64(
						vaddq_f64(vmulq_f64(vmulq_f64(vcw0, p0), p0), vmulq_f64(vmulq_f64(vcw1, p1), p1)),
						vmulq_f64(vmulq_f64(vcw2, p2), p2));
					vspp = vaddq_f64(vspp, pp);
				}
				suu = vaddvq_f64(vsuu); sut = vaddvq_f64(vsut); stt = vaddvq_f64(vstt);
				sup0 = vaddvq_f64(vsup0); sup1 = vaddvq_f64(vsup1); sup2 = vaddvq_f64(vsup2);
				stp0 = vaddvq_f64(vstp0); stp1 = vaddvq_f64(vstp1); stp2 = vaddvq_f64(vstp2);
				s_pp = vaddvq_f64(vspp);
				for (; k < count; k++)
				{
					const double t = (double)pT0[k], u = 1.0 - t;
					const double p0 = (double)ch_buf[0][k], p1 = (double)ch_buf[1][k], p2 = (double)ch_buf[2][k];
					suu += u * u; sut += u * t; stt += t * t;
					sup0 += u * p0; sup1 += u * p1; sup2 += u * p2;
					stp0 += t * p0; stp1 += t * p1; stp2 += t * p2;
					s_pp += cw0 * p0 * p0 + cw1 * p1 * p1 + cw2 * p2 * p2;
				}
			}
			else
			{
				for (uint32_t k = 0; k < count; k++)
				{
					const uint32_t idx = (uint32_t)pIndices[k];
					const double t = (double)pT0[idx], u = 1.0 - t;
					const double p0 = (double)ch_buf[0][idx], p1 = (double)ch_buf[1][idx], p2 = (double)ch_buf[2][idx];
					suu += u * u; sut += u * t; stt += t * t;
					sup0 += u * p0; sup1 += u * p1; sup2 += u * p2;
					stp0 += t * p0; stp1 += t * p1; stp2 += t * p2;
					s_pp += cw0 * p0 * p0 + cw1 * p1 * p1 + cw2 * p2 * p2;
				}
			}
			s_uu[0] = s_uu[1] = s_uu[2] = suu;
			s_ut[0] = s_ut[1] = s_ut[2] = sut;
			s_tt[0] = s_tt[1] = s_tt[2] = stt;
			s_up[0] = sup0; s_up[1] = sup1; s_up[2] = sup2;
			s_tp[0] = stp0; s_tp[1] = stp1; s_tp[2] = stp2;
		}
		else
		{
			for (uint32_t k = 0; k < count; k++)
			{
				const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
				const double t0 = (double)pT0[idx], t1 = (double)pT1[idx];
				for (uint32_t c = 0; c < 3u; c++)
				{
					const double t = (c == ccs) ? t1 : t0, u = 1.0 - t;
					const double p = (double)ch_buf[c][idx];
					s_uu[c] += u * u; s_ut[c] += u * t; s_tt[c] += t * t;
					s_up[c] += u * p; s_tp[c] += t * p;
					s_pp += (double)cw_f[c] * p * p;
				}
			}
		}

		if (!(s_pp > 0.0))
		{
			out_lo[0] = out_lo[1] = out_lo[2] = 0.0f;
			out_hi[0] = out_hi[1] = out_hi[2] = 0.0f;
			out_lo[3] = 255.0f;
			out_hi[3] = 255.0f;
			return;
		}

		static const uint32_t NGRID = 16u;
		static const double s_grid16[NGRID] = {
			0.0 / 16.0,  1.0 / 16.0,  2.0 / 16.0,  3.0 / 16.0,
			4.0 / 16.0,  5.0 / 16.0,  6.0 / 16.0,  7.0 / 16.0,
			8.0 / 16.0,  9.0 / 16.0, 10.0 / 16.0, 11.0 / 16.0,
			12.0 / 16.0, 13.0 / 16.0, 14.0 / 16.0, 255.0 / 256.0
		};
		double gf[NGRID];
		for (uint32_t i = 0; i < NGRID; i += 2u)
			vst1q_f64(gf + i, neon_eval_profile_x2(vld1q_f64(s_grid16 + i), is_dp, s_uu, s_ut, s_tt, s_up, s_tp, cw0, cw1, cw2));

		uint32_t global_idx = 0;
		double gf_min = gf[0];
		for (uint32_t i = 1u; i < NGRID; i++)
			if (gf[i] < gf_min) { gf_min = gf[i]; global_idx = i; }

		if ((s_pp + gf_min) < (-1e-9 * s_pp))
		{
			scalar_solve_rgb_base_scale_ls(ch_buf, pT0, pT1, dual_plane, ccs, count, pIndices, cw_f, out_lo, out_hi);
			return;
		}

		double best_alpha = s_grid16[global_idx];
		double best_f = gf_min;

		uint32_t min_idx[2] = { global_idx, global_idx };
		uint32_t num_mins = 1u;
		double second_f = 1e300;
		for (uint32_t i = 0; i < NGRID; i++)
		{
			if (i == global_idx) continue;
			const bool le_left = (i == 0u) || (gf[i] <= gf[i - 1u]);
			const bool le_right = (i + 1u == NGRID) || (gf[i] <= gf[i + 1u]);
			if (le_left && le_right && (gf[i] < second_f))
			{
				if ((i + 1u == global_idx) || (global_idx + 1u == i)) continue;
				second_f = gf[i]; min_idx[1] = i; num_mins = 2u;
			}
		}

		for (uint32_t mi = 0; mi < num_mins; mi++)
		{
			const uint32_t ci = min_idx[mi];
			double a = s_grid16[(ci > 0u) ? (ci - 1u) : 0u];
			double b = s_grid16[(ci + 1u < NGRID) ? (ci + 1u) : (NGRID - 1u)];
			double fa = gf[(ci > 0u) ? (ci - 1u) : 0u];
			double fb = gf[(ci + 1u < NGRID) ? (ci + 1u) : (NGRID - 1u)];
			double xL = a, fL = fa, xM = s_grid16[ci], fM = gf[ci], xR = b, fR = fb;

			for (uint32_t round = 0; round < 4u; round++)
			{
				const double h = (b - a) * 0.2;
				double pa[4] = { a + h, a + 2.0 * h, a + 3.0 * h, a + 4.0 * h };
				double pf[4];
				vst1q_f64(pf,     neon_eval_profile_x2(vld1q_f64(pa),     is_dp, s_uu, s_ut, s_tt, s_up, s_tp, cw0, cw1, cw2));
				vst1q_f64(pf + 2, neon_eval_profile_x2(vld1q_f64(pa + 2), is_dp, s_uu, s_ut, s_tt, s_up, s_tp, cw0, cw1, cw2));

				const double xs[6] = { a, pa[0], pa[1], pa[2], pa[3], b };
				const double fs[6] = { fa, pf[0], pf[1], pf[2], pf[3], fb };
				uint32_t bi = 0;
				for (uint32_t j = 1u; j < 6u; j++)
					if (fs[j] < fs[bi]) bi = j;
				if (fs[bi] < best_f) { best_f = fs[bi]; best_alpha = xs[bi]; }
				const uint32_t li = (bi > 0u) ? (bi - 1u) : 0u;
				const uint32_t ri = (bi < 5u) ? (bi + 1u) : 5u;
				a = xs[li]; fa = fs[li]; b = xs[ri]; fb = fs[ri];
				xL = xs[li]; fL = fs[li]; xM = xs[bi]; fM = fs[bi]; xR = xs[ri]; fR = fs[ri];
			}

			double xp = 0.5 * (xL + xR);
			if ((xM > xL) && (xM < xR))
			{
				const double d1 = xM - xL, d2 = xM - xR;
				const double num_p = d1 * d1 * (fM - fR) - d2 * d2 * (fM - fL);
				const double den_p = 2.0 * (d1 * (fM - fR) - d2 * (fM - fL));
				if (fabs(den_p) > 1e-30)
				{
					const double cand = xM - num_p / den_p;
					if ((cand > xL) && (cand < xR)) xp = cand;
				}
			}
			const double span = xR - xL;
			double qa[4] = {
				xp,
				(xM - 0.1 * span > xL) ? (xM - 0.1 * span) : (0.5 * (xL + xM)),
				(xM + 0.1 * span < xR) ? (xM + 0.1 * span) : (0.5 * (xM + xR)),
				0.5 * (xM + xp)
			};
			double qf[4];
			vst1q_f64(qf,     neon_eval_profile_x2(vld1q_f64(qa),     is_dp, s_uu, s_ut, s_tt, s_up, s_tp, cw0, cw1, cw2));
			vst1q_f64(qf + 2, neon_eval_profile_x2(vld1q_f64(qa + 2), is_dp, s_uu, s_ut, s_tt, s_up, s_tp, cw0, cw1, cw2));
			for (uint32_t j = 0; j < 4u; j++)
				if (qf[j] < best_f) { best_f = qf[j]; best_alpha = qa[j]; }
		}

		double best_B[3] = { 0, 0, 0 };
		const double a2 = best_alpha * best_alpha, a2x = 2.0 * best_alpha;
		if (!is_dp)
		{
			const double denom = a2 * s_uu[0] + a2x * s_ut[0] + s_tt[0];
			const double d255 = 255.0 * denom;
			const double inv_d = (denom > 0.0) ? (1.0 / denom) : 0.0;
			for (uint32_t c = 0; c < 3u; c++)
			{
				const double num = best_alpha * s_up[c] + s_tp[c];
				best_B[c] = (num <= 0.0) ? 0.0 : ((num >= d255) ? 255.0 : (num * inv_d));
			}
		}
		else
		{
			for (uint32_t c = 0; c < 3u; c++)
			{
				const double denom = a2 * s_uu[c] + a2x * s_ut[c] + s_tt[c];
				const double num = best_alpha * s_up[c] + s_tp[c];
				if (num <= 0.0) best_B[c] = 0.0;
				else if (num >= 255.0 * denom) best_B[c] = 255.0;
				else best_B[c] = num / denom;
			}
		}
		for (uint32_t c = 0; c < 3u; c++)
		{
			out_hi[c] = (float)best_B[c];
			out_lo[c] = scalar_clampf_nan_lo((float)(best_B[c] * best_alpha), 0.0f, 255.0f);
		}
		out_lo[3] = 255.0f;
		out_hi[3] = 255.0f;
	}

	static float neon_eval_grid_wsse(
		uint32_t num_grid,
		const float grid_ch_full[4][MAX_BLOCK_PIXELS_PAD],
		const float* pT0,
		const float* pT1,
		bool dual_plane,
		uint32_t ccs,
		bool flip_t0,
		const float e0[4],
		const float ed[4],
		const float cw_f[4])
	{
		const float32x4_t vone = vdupq_n_f32(1.0f);
		const float32x4_t ve0[4] = { vdupq_n_f32(e0[0]), vdupq_n_f32(e0[1]), vdupq_n_f32(e0[2]), vdupq_n_f32(e0[3]) };
		const float32x4_t ved[4] = { vdupq_n_f32(ed[0]), vdupq_n_f32(ed[1]), vdupq_n_f32(ed[2]), vdupq_n_f32(ed[3]) };
		const float32x4_t vcw[4] = { vdupq_n_f32(cw_f[0]), vdupq_n_f32(cw_f[1]), vdupq_n_f32(cw_f[2]), vdupq_n_f32(cw_f[3]) };
		float32x4_t acc = vdupq_n_f32(0.0f);

		uint32_t i = 0;
		if (!dual_plane)
		{
			for (; i + 4u <= num_grid; i += 4u)
			{
				float32x4_t w0 = vld1q_f32(pT0 + i);
				if (flip_t0) w0 = vsubq_f32(vone, w0);
				float32x4_t d0 = vsubq_f32(vaddq_f32(ve0[0], vmulq_f32(ved[0], w0)), vld1q_f32(grid_ch_full[0] + i));
				float32x4_t d1 = vsubq_f32(vaddq_f32(ve0[1], vmulq_f32(ved[1], w0)), vld1q_f32(grid_ch_full[1] + i));
				float32x4_t d2 = vsubq_f32(vaddq_f32(ve0[2], vmulq_f32(ved[2], w0)), vld1q_f32(grid_ch_full[2] + i));
				float32x4_t d3 = vsubq_f32(vaddq_f32(ve0[3], vmulq_f32(ved[3], w0)), vld1q_f32(grid_ch_full[3] + i));
				float32x4_t pe = vaddq_f32(
					vaddq_f32(vmulq_f32(vcw[0], vmulq_f32(d0, d0)), vmulq_f32(vcw[1], vmulq_f32(d1, d1))),
					vaddq_f32(vmulq_f32(vcw[2], vmulq_f32(d2, d2)), vmulq_f32(vcw[3], vmulq_f32(d3, d3))));
				acc = vaddq_f32(acc, pe);
			}
		}
		else
		{
			for (; i + 4u <= num_grid; i += 4u)
			{
				float32x4_t w0 = vld1q_f32(pT0 + i);
				if (flip_t0) w0 = vsubq_f32(vone, w0);
				float32x4_t w1 = vld1q_f32(pT1 + i);
				float32x4_t wc0 = (ccs == 0u) ? w1 : w0;
				float32x4_t wc1 = (ccs == 1u) ? w1 : w0;
				float32x4_t wc2 = (ccs == 2u) ? w1 : w0;
				float32x4_t wc3 = (ccs == 3u) ? w1 : w0;
				float32x4_t d0 = vsubq_f32(vaddq_f32(ve0[0], vmulq_f32(ved[0], wc0)), vld1q_f32(grid_ch_full[0] + i));
				float32x4_t d1 = vsubq_f32(vaddq_f32(ve0[1], vmulq_f32(ved[1], wc1)), vld1q_f32(grid_ch_full[1] + i));
				float32x4_t d2 = vsubq_f32(vaddq_f32(ve0[2], vmulq_f32(ved[2], wc2)), vld1q_f32(grid_ch_full[2] + i));
				float32x4_t d3 = vsubq_f32(vaddq_f32(ve0[3], vmulq_f32(ved[3], wc3)), vld1q_f32(grid_ch_full[3] + i));
				float32x4_t pe = vaddq_f32(
					vaddq_f32(vmulq_f32(vcw[0], vmulq_f32(d0, d0)), vmulq_f32(vcw[1], vmulq_f32(d1, d1))),
					vaddq_f32(vmulq_f32(vcw[2], vmulq_f32(d2, d2)), vmulq_f32(vcw[3], vmulq_f32(d3, d3))));
				acc = vaddq_f32(acc, pe);
			}
		}

		float sse = neon_hsum_f32(acc);
		for (; i < num_grid; i++)
		{
			const float w0 = flip_t0 ? (1.0f - pT0[i]) : pT0[i];
			const float w1 = dual_plane ? pT1[i] : w0;
			float pe = 0.0f;
			for (uint32_t c = 0; c < 4u; c++)
			{
				const float w = (dual_plane && (c == ccs)) ? w1 : w0;
				const float pred = e0[c] + ed[c] * w;
				const float d = pred - grid_ch_full[c][i];
				pe += cw_f[c] * d * d;
			}
			sse += pe;
		}
		return sse;
	}

	//------------------------------------------------------------------------------------------------
	// Batch S3 ARM64 NEON Kernels (zero FP FMA, portable arm_neon.h / arm64_neon.h!)
	//------------------------------------------------------------------------------------------------

	static void neon_sym4x4_principal_eig(
		const double mat[4][4],
		double out_eig[4],
		double* pOut_eig2)
	{
		out_eig[0] = out_eig[1] = out_eig[2] = out_eig[3] = 0.0;
		if (pOut_eig2)
			pOut_eig2[0] = pOut_eig2[1] = pOut_eig2[2] = pOut_eig2[3] = 0.0;

		if (!pOut_eig2)
		{
			const double tr = mat[0][0] + mat[1][1] + mat[2][2] + mat[3][3];
			const double q = 0.25 * tr;
			const double a00 = mat[0][0] - q, a11 = mat[1][1] - q, a22 = mat[2][2] - q, a33 = mat[3][3] - q;
			const double a01 = mat[0][1], a02 = mat[0][2], a03 = mat[0][3];
			const double a12 = mat[1][2], a13 = mat[1][3], a23 = mat[2][3];
			const double frob2 = a00 * a00 + a11 * a11 + a22 * a22 + a33 * a33 +
				2.0 * (a01 * a01 + a02 * a02 + a03 * a03 + a12 * a12 + a13 * a13 + a23 * a23);

			if (frob2 > 1e-18 * tr * tr)
			{
				const double s01 = a00 * a11 - a01 * a01;
				const double s02 = a00 * a12 - a01 * a02;
				const double s03 = a00 * a13 - a01 * a03;
				const double s12 = a01 * a12 - a02 * a11;
				const double s13 = a01 * a13 - a03 * a11;
				const double s23 = a02 * a13 - a03 * a12;
				const double t23 = a22 * a33 - a23 * a23;
				const double t13 = a12 * a33 - a13 * a23;
				const double t12 = a12 * a23 - a13 * a22;
				const double t03 = a02 * a33 - a03 * a23;
				const double t02 = a02 * a23 - a03 * a22;

				const double c0 = s01 * t23 - s02 * t13 + s03 * t12 + s12 * t03 - s13 * t02 + s23 * s23;
				const double c1 = (a11 * t23 - a12 * t13 + a13 * t12) +
					(a00 * t23 - a02 * t03 + a03 * t02) +
					(a33 * s01 - a13 * s03 + a03 * s13) +
					(a22 * s01 - a12 * s02 + a02 * s12);
				const double c2 = -0.5 * frob2;

				double y = sqrt(0.75 * frob2);
				for (uint32_t it = 0; it < 8u; it++)
				{
					const double y2 = y * y;
					const double p = (y2 + c2) * y2 - c1 * y + c0;
					if (p <= 0.0)
						break;
					const double dp = (4.0 * y2 + 2.0 * c2) * y - c1;
					const double ddp = 12.0 * y2 + 2.0 * c2;
					const double disc = 3.0 * (3.0 * dp * dp - 4.0 * p * ddp);
					const double denom = dp + ((disc > 0.0) ? sqrt(disc) : 0.0);
					if (denom <= 0.0)
						break;
					const double dx = (4.0 * p) / denom;
					y -= dx;
					if (dx <= 1e-12 * y)
						break;
				}

				const double lam = q + y;
				const double m00 = mat[0][0] - lam, m11 = mat[1][1] - lam, m22 = mat[2][2] - lam, m33 = mat[3][3] - lam;
				const double p01 = m00 * m11 - a01 * a01;
				const double p02 = m00 * a12 - a01 * a02;
				const double p03 = m00 * a13 - a01 * a03;
				const double p12 = a01 * a12 - a02 * m11;
				const double p13 = a01 * a13 - a03 * m11;
				const double q01 = a02 * a13 - a03 * a12;
				const double q02 = a02 * a23 - m22 * a03;
				const double q03 = a02 * m33 - a23 * a03;
				const double q12 = a12 * a23 - m22 * a13;
				const double q13 = a12 * m33 - a23 * a13;
				const double q23 = m22 * m33 - a23 * a23;

				const double C00 = m11 * q23 - a12 * q13 + a13 * q12;
				const double C01 = -a01 * q23 + a12 * q03 - a13 * q02;
				const double C02 = a01 * q13 - m11 * q03 + a13 * q01;
				const double C03 = -a01 * q12 + m11 * q02 - a12 * q01;
				const double C11 = m00 * q23 - a02 * q03 + a03 * q02;
				const double C12 = -m00 * q13 + a01 * q03 - a03 * q01;
				const double C13 = m00 * q12 - a01 * q02 + a02 * q01;
				const double C22 = a03 * p13 - a13 * p03 + m33 * p01;
				const double C23 = -a03 * p12 + a13 * p02 - a23 * p01;
				const double C33 = a02 * p12 - a12 * p02 + m22 * p01;

				const double rows[4][4] = {
					{ C00, C01, C02, C03 },
					{ C01, C11, C12, C13 },
					{ C02, C12, C22, C23 },
					{ C03, C13, C23, C33 }
				};
				uint32_t best_r = 0;
				double best_n = -1.0;
				for (uint32_t r = 0; r < 4u; r++)
				{
					const float64x2_t rl = vld1q_f64(rows[r]);
					const float64x2_t rh = vld1q_f64(rows[r] + 2u);
					const double nr = vaddvq_f64(vaddq_f64(vmulq_f64(rl, rl), vmulq_f64(rh, rh)));
					if (nr > best_n) { best_n = nr; best_r = r; }
				}

				const double tr_abs = fabs(mat[0][0]) + fabs(mat[1][1]) + fabs(mat[2][2]) + fabs(mat[3][3]) + 1e-12;
				const double tr2 = tr_abs * tr_abs;
				const double tr6 = tr2 * tr2 * tr2;
				if (best_n > 1e-10 * tr6)
				{
					const float64x2_t vinv = vdupq_n_f64(1.0 / sqrt(best_n));
					vst1q_f64(out_eig,      vmulq_f64(vld1q_f64(rows[best_r]),      vinv));
					vst1q_f64(out_eig + 2u, vmulq_f64(vld1q_f64(rows[best_r] + 2u), vinv));
					return;
				}
			}
		}

		// Tier-1 exact unrolled 4x4 Jacobi fallback (column-major V in float64x2_t pairs)
		double A[4][4];
		for (uint32_t r = 0; r < 4u; r++)
			for (uint32_t c = 0; c < 4u; c++)
				A[r][c] = mat[r][c];

		static const double s_id[4][4] = {
			{ 1.0, 0.0, 0.0, 0.0 },
			{ 0.0, 1.0, 0.0, 0.0 },
			{ 0.0, 0.0, 1.0, 0.0 },
			{ 0.0, 0.0, 0.0, 1.0 }
		};
		float64x2_t Vlo[4] = { vld1q_f64(s_id[0]), vld1q_f64(s_id[1]), vld1q_f64(s_id[2]), vld1q_f64(s_id[3]) };
		float64x2_t Vhi[4] = { vld1q_f64(s_id[0] + 2u), vld1q_f64(s_id[1] + 2u), vld1q_f64(s_id[2] + 2u), vld1q_f64(s_id[3] + 2u) };

		static const uint32_t s_pairs[6][4] = {
			{ 0u, 1u, 2u, 3u }, { 0u, 2u, 1u, 3u }, { 0u, 3u, 1u, 2u },
			{ 1u, 2u, 0u, 3u }, { 1u, 3u, 0u, 2u }, { 2u, 3u, 0u, 1u }
		};

		for (uint32_t sweep = 0; sweep < 6u; sweep++)
		{
			double max_off = 0.0;
			for (uint32_t pi = 0; pi < 6u; pi++)
			{
				const uint32_t p = s_pairs[pi][0], q = s_pairs[pi][1];
				const uint32_t k0 = s_pairs[pi][2], k1 = s_pairs[pi][3];
				const double apq = A[p][q];
				const double abs_apq = fabs(apq);
				if (abs_apq > max_off) max_off = abs_apq;
				if (abs_apq <= 1e-9) continue;

				const double tau = (A[q][q] - A[p][p]) / (2.0 * apq);
				const double t = (tau >= 0.0)
					? (1.0 / (tau + sqrt(1.0 + tau * tau)))
					: (-1.0 / (-tau + sqrt(1.0 + tau * tau)));
				const double c = 1.0 / sqrt(1.0 + t * t);
				const double s = t * c;

				A[p][p] -= t * apq;
				A[q][q] += t * apq;
				A[p][q] = A[q][p] = 0.0;

				const double a0p = A[k0][p], a0q = A[k0][q];
				A[k0][p] = A[p][k0] = c * a0p - s * a0q;
				A[k0][q] = A[q][k0] = s * a0p + c * a0q;

				const double a1p = A[k1][p], a1q = A[k1][q];
				A[k1][p] = A[p][k1] = c * a1p - s * a1q;
				A[k1][q] = A[q][k1] = s * a1p + c * a1q;

				const float64x2_t vc = vdupq_n_f64(c), vs = vdupq_n_f64(s);
				const float64x2_t vpl = Vlo[p], vql = Vlo[q];
				const float64x2_t vph = Vhi[p], vqh = Vhi[q];
				Vlo[p] = vsubq_f64(vmulq_f64(vc, vpl), vmulq_f64(vs, vql));
				Vlo[q] = vaddq_f64(vmulq_f64(vs, vpl), vmulq_f64(vc, vql));
				Vhi[p] = vsubq_f64(vmulq_f64(vc, vph), vmulq_f64(vs, vqh));
				Vhi[q] = vaddq_f64(vmulq_f64(vs, vph), vmulq_f64(vc, vqh));
			}
			if (max_off <= 1e-8) break;
		}

		uint32_t best_k = 0;
		for (uint32_t k = 1u; k < 4u; k++)
			if (A[k][k] > A[best_k][best_k]) best_k = k;
		vst1q_f64(out_eig,      Vlo[best_k]);
		vst1q_f64(out_eig + 2u, Vhi[best_k]);

		if (pOut_eig2)
		{
			uint32_t second_k = (best_k == 0u) ? 1u : 0u;
			for (uint32_t k = 0; k < 4u; k++)
				if ((k != best_k) && (A[k][k] > A[second_k][second_k]))
					second_k = k;
			if (A[second_k][second_k] > 1e-6)
			{
				vst1q_f64(pOut_eig2,      Vlo[second_k]);
				vst1q_f64(pOut_eig2 + 2u, Vhi[second_k]);
			}
		}
	}

	static void neon_sym3x3_max_eig_f_x4(
		const float c00[4], const float c01[4], const float c02[4],
		const float c11[4], const float c12[4], const float c22[4],
		float out_lam[4])
	{
		const float32x4_t vc00 = vld1q_f32(c00);
		const float32x4_t vc01 = vld1q_f32(c01);
		const float32x4_t vc02 = vld1q_f32(c02);
		const float32x4_t vc11 = vld1q_f32(c11);
		const float32x4_t vc12 = vld1q_f32(c12);
		const float32x4_t vc22 = vld1q_f32(c22);

		const float32x4_t vzero = vdupq_n_f32(0.0f);
		const float32x4_t vone  = vdupq_n_f32(1.0f);
		const float32x4_t vneg1 = vdupq_n_f32(-1.0f);
		const float32x4_t vhalf = vdupq_n_f32(0.5f);
		const float32x4_t vtwo  = vdupq_n_f32(2.0f);

		const float32x4_t p1 = vaddq_f32(vaddq_f32(vmulq_f32(vc01, vc01), vmulq_f32(vc02, vc02)), vmulq_f32(vc12, vc12));
		const float32x4_t dm12 = vbslq_f32(vcgtq_f32(vc11, vc22), vc11, vc22);
		const float32x4_t diag_max = vbslq_f32(vcgtq_f32(vc00, dm12), vc00, dm12);
		const float32x4_t q = vmulq_f32(vaddq_f32(vaddq_f32(vc00, vc11), vc22), vdupq_n_f32(1.0f / 3.0f));
		const float32x4_t b00 = vsubq_f32(vc00, q);
		const float32x4_t b11 = vsubq_f32(vc11, q);
		const float32x4_t b22 = vsubq_f32(vc22, q);
		const float32x4_t p2 = vaddq_f32(
			vaddq_f32(vaddq_f32(vmulq_f32(b00, b00), vmulq_f32(b11, b11)), vmulq_f32(b22, b22)),
			vmulq_f32(vtwo, p1));
		const float32x4_t p = vsqrtq_f32(vmaxnmq_f32(vmulq_f32(p2, vdupq_n_f32(1.0f / 6.0f)), vzero));
		const uint32x4_t p_pos = vcgtq_f32(p, vzero);
		const float32x4_t safe_p = vbslq_f32(p_pos, p, vone);
		const float32x4_t inv_p = vbslq_f32(p_pos, vdivq_f32(vone, safe_p), vzero);

		const float32x4_t m00 = vmulq_f32(b00, inv_p), m11 = vmulq_f32(b11, inv_p), m22 = vmulq_f32(b22, inv_p);
		const float32x4_t m01 = vmulq_f32(vc01, inv_p), m02 = vmulq_f32(vc02, inv_p), m12 = vmulq_f32(vc12, inv_p);
		const float32x4_t detB = vaddq_f32(
			vsubq_f32(
				vmulq_f32(m00, vsubq_f32(vmulq_f32(m11, m22), vmulq_f32(m12, m12))),
				vmulq_f32(m01, vsubq_f32(vmulq_f32(m01, m22), vmulq_f32(m12, m02)))),
			vmulq_f32(m02, vsubq_f32(vmulq_f32(m01, m12), vmulq_f32(m11, m02))));

		const float32x4_t r = neon_clamp_f32(vmulq_f32(detB, vhalf), vneg1, vone);
		const float32x4_t one_p_r = vaddq_f32(vone, r);
		const float32x4_t u = vsqrtq_f32(vmaxnmq_f32(vmulq_f32(vhalf, one_p_r), vzero));

		float32x4_t p4 = vsubq_f32(vmulq_f32(vdupq_n_f32(0.005475628f), u), vdupq_n_f32(0.022259157f));
		p4 = vaddq_f32(vmulq_f32(p4, u), vdupq_n_f32(0.05014254f));
		p4 = vsubq_f32(vmulq_f32(p4, u), vdupq_n_f32(0.11068631f));
		p4 = vaddq_f32(vmulq_f32(p4, u), vdupq_n_f32(0.5773371f));
		float32x4_t x = vaddq_f32(vhalf, vmulq_f32(u, p4));

		const float32x4_t df = vsubq_f32(vmulq_f32(vdupq_n_f32(12.0f), vmulq_f32(x, x)), vdupq_n_f32(3.0f));
		const uint32x4_t df_ok = vcgtq_f32(df, vdupq_n_f32(1e-6f));
		const float32x4_t t = vsubq_f32(x, vhalf);
		const float32x4_t num = vsubq_f32(
			vmulq_f32(vmulq_f32(t, t), vaddq_f32(vdupq_n_f32(6.0f), vmulq_f32(vdupq_n_f32(4.0f), t))),
			one_p_r);
		const float32x4_t safe_df = vbslq_f32(df_ok, df, vone);
		const float32x4_t dx = vbslq_f32(df_ok, vdivq_f32(num, safe_df), vzero);
		x = vsubq_f32(x, dx);

		float32x4_t res = vaddq_f32(q, vmulq_f32(vmulq_f32(vtwo, p), x));
		res = vbslq_f32(p_pos, res, q);
		res = vbslq_f32(vcgtq_f32(p1, vzero), res, diag_max);
		vst1q_f32(out_lam, res);
	}

	static void neon_analyze_block_pixels(
		uint32_t num_pixels,
		const uint8_t* pSrc_rgba,
		float out_ch[4][MAX_BLOCK_PIXELS_PAD],
		uint8_t out_src_u8[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t out_m1[4],
		uint32_t out_m2[4][4],
		uint8_t out_mn[4],
		uint8_t out_mx[4],
		bool& out_luma_only,
		bool& out_has_alpha)
	{
		uint8x16_t vmn_r = vdupq_n_u8(255u), vmn_g = vmn_r, vmn_b = vmn_r, vmn_a = vmn_r;
		uint8x16_t vmx_r = vdupq_n_u8(0u), vmx_g = vmx_r, vmx_b = vmx_r, vmx_a = vmx_r;
		uint8x16_t vluma_diff = vdupq_n_u8(0u);

		uint32x4_t vs0 = vdupq_n_u32(0u), vs1 = vs0, vs2 = vs0, vs3 = vs0;
		uint32x4_t vm00 = vs0, vm01 = vs0, vm02 = vs0, vm03 = vs0;
		uint32x4_t vm11 = vs0, vm12 = vs0, vm13 = vs0;
		uint32x4_t vm22 = vs0, vm23 = vs0, vm33 = vs0;

		uint32_t i = 0;
		for (; i + 16u <= num_pixels; i += 16u)
		{
			const uint8x16x4_t px = vld4q_u8(pSrc_rgba + i * 4u);
			const uint8x16_t r8 = px.val[0], g8 = px.val[1], b8 = px.val[2], a8 = px.val[3];

			vst1q_u8(out_src_u8[0] + i, r8);
			vst1q_u8(out_src_u8[1] + i, g8);
			vst1q_u8(out_src_u8[2] + i, b8);
			vst1q_u8(out_src_u8[3] + i, a8);

			vmn_r = vminq_u8(vmn_r, r8); vmx_r = vmaxq_u8(vmx_r, r8);
			vmn_g = vminq_u8(vmn_g, g8); vmx_g = vmaxq_u8(vmx_g, g8);
			vmn_b = vminq_u8(vmn_b, b8); vmx_b = vmaxq_u8(vmx_b, b8);
			vmn_a = vminq_u8(vmn_a, a8); vmx_a = vmaxq_u8(vmx_a, a8);
			vluma_diff = vorrq_u8(vluma_diff, vorrq_u8(veorq_u8(r8, g8), veorq_u8(r8, b8)));

			const uint16x8_t r_lo = vmovl_u8(vget_low_u8(r8)),  r_hi = vmovl_u8(vget_high_u8(r8));
			const uint16x8_t g_lo = vmovl_u8(vget_low_u8(g8)),  g_hi = vmovl_u8(vget_high_u8(g8));
			const uint16x8_t b_lo = vmovl_u8(vget_low_u8(b8)),  b_hi = vmovl_u8(vget_high_u8(b8));
			const uint16x8_t a_lo = vmovl_u8(vget_low_u8(a8)),  a_hi = vmovl_u8(vget_high_u8(a8));

			vst1q_f32(out_ch[0] + i,       vcvtq_f32_u32(vmovl_u16(vget_low_u16(r_lo))));
			vst1q_f32(out_ch[0] + i + 4u,  vcvtq_f32_u32(vmovl_u16(vget_high_u16(r_lo))));
			vst1q_f32(out_ch[0] + i + 8u,  vcvtq_f32_u32(vmovl_u16(vget_low_u16(r_hi))));
			vst1q_f32(out_ch[0] + i + 12u, vcvtq_f32_u32(vmovl_u16(vget_high_u16(r_hi))));

			vst1q_f32(out_ch[1] + i,       vcvtq_f32_u32(vmovl_u16(vget_low_u16(g_lo))));
			vst1q_f32(out_ch[1] + i + 4u,  vcvtq_f32_u32(vmovl_u16(vget_high_u16(g_lo))));
			vst1q_f32(out_ch[1] + i + 8u,  vcvtq_f32_u32(vmovl_u16(vget_low_u16(g_hi))));
			vst1q_f32(out_ch[1] + i + 12u, vcvtq_f32_u32(vmovl_u16(vget_high_u16(g_hi))));

			vst1q_f32(out_ch[2] + i,       vcvtq_f32_u32(vmovl_u16(vget_low_u16(b_lo))));
			vst1q_f32(out_ch[2] + i + 4u,  vcvtq_f32_u32(vmovl_u16(vget_high_u16(b_lo))));
			vst1q_f32(out_ch[2] + i + 8u,  vcvtq_f32_u32(vmovl_u16(vget_low_u16(b_hi))));
			vst1q_f32(out_ch[2] + i + 12u, vcvtq_f32_u32(vmovl_u16(vget_high_u16(b_hi))));

			vst1q_f32(out_ch[3] + i,       vcvtq_f32_u32(vmovl_u16(vget_low_u16(a_lo))));
			vst1q_f32(out_ch[3] + i + 4u,  vcvtq_f32_u32(vmovl_u16(vget_high_u16(a_lo))));
			vst1q_f32(out_ch[3] + i + 8u,  vcvtq_f32_u32(vmovl_u16(vget_low_u16(a_hi))));
			vst1q_f32(out_ch[3] + i + 12u, vcvtq_f32_u32(vmovl_u16(vget_high_u16(a_hi))));

			vs0 = vpadalq_u16(vs0, vaddq_u16(r_lo, r_hi));
			vs1 = vpadalq_u16(vs1, vaddq_u16(g_lo, g_hi));
			vs2 = vpadalq_u16(vs2, vaddq_u16(b_lo, b_hi));
			vs3 = vpadalq_u16(vs3, vaddq_u16(a_lo, a_hi));

			const uint16x4_t r0 = vget_low_u16(r_lo), r1 = vget_high_u16(r_lo), r2 = vget_low_u16(r_hi), r3 = vget_high_u16(r_hi);
			const uint16x4_t g0 = vget_low_u16(g_lo), g1 = vget_high_u16(g_lo), g2 = vget_low_u16(g_hi), g3 = vget_high_u16(g_hi);
			const uint16x4_t b0 = vget_low_u16(b_lo), b1 = vget_high_u16(b_lo), b2 = vget_low_u16(b_hi), b3 = vget_high_u16(b_hi);
			const uint16x4_t a0 = vget_low_u16(a_lo), a1 = vget_high_u16(a_lo), a2 = vget_low_u16(a_hi), a3 = vget_high_u16(a_hi);

			vm00 = vmlal_u16(vmlal_u16(vmlal_u16(vmlal_u16(vm00, r0, r0), r1, r1), r2, r2), r3, r3);
			vm01 = vmlal_u16(vmlal_u16(vmlal_u16(vmlal_u16(vm01, r0, g0), r1, g1), r2, g2), r3, g3);
			vm02 = vmlal_u16(vmlal_u16(vmlal_u16(vmlal_u16(vm02, r0, b0), r1, b1), r2, b2), r3, b3);
			vm03 = vmlal_u16(vmlal_u16(vmlal_u16(vmlal_u16(vm03, r0, a0), r1, a1), r2, a2), r3, a3);
			vm11 = vmlal_u16(vmlal_u16(vmlal_u16(vmlal_u16(vm11, g0, g0), g1, g1), g2, g2), g3, g3);
			vm12 = vmlal_u16(vmlal_u16(vmlal_u16(vmlal_u16(vm12, g0, b0), g1, b1), g2, b2), g3, b3);
			vm13 = vmlal_u16(vmlal_u16(vmlal_u16(vmlal_u16(vm13, g0, a0), g1, a1), g2, a2), g3, a3);
			vm22 = vmlal_u16(vmlal_u16(vmlal_u16(vmlal_u16(vm22, b0, b0), b1, b1), b2, b2), b3, b3);
			vm23 = vmlal_u16(vmlal_u16(vmlal_u16(vmlal_u16(vm23, b0, a0), b1, a1), b2, a2), b3, a3);
			vm33 = vmlal_u16(vmlal_u16(vmlal_u16(vmlal_u16(vm33, a0, a0), a1, a1), a2, a2), a3, a3);
		}

		uint32_t s0 = vaddvq_u32(vs0), s1 = vaddvq_u32(vs1), s2 = vaddvq_u32(vs2), s3 = vaddvq_u32(vs3);
		uint32_t m00 = vaddvq_u32(vm00), m01 = vaddvq_u32(vm01), m02 = vaddvq_u32(vm02), m03 = vaddvq_u32(vm03);
		uint32_t m11 = vaddvq_u32(vm11), m12 = vaddvq_u32(vm12), m13 = vaddvq_u32(vm13);
		uint32_t m22 = vaddvq_u32(vm22), m23 = vaddvq_u32(vm23), m33 = vaddvq_u32(vm33);
		uint32_t mn0 = vminvq_u8(vmn_r), mn1 = vminvq_u8(vmn_g), mn2 = vminvq_u8(vmn_b), mn3 = vminvq_u8(vmn_a);
		uint32_t mx0 = vmaxvq_u8(vmx_r), mx1 = vmaxvq_u8(vmx_g), mx2 = vmaxvq_u8(vmx_b), mx3 = vmaxvq_u8(vmx_a);
		bool luma_only = (vmaxvq_u8(vluma_diff) == 0u);

		for (; i < num_pixels; i++)
		{
			const uint32_t r = pSrc_rgba[i * 4u + 0u];
			const uint32_t g = pSrc_rgba[i * 4u + 1u];
			const uint32_t b = pSrc_rgba[i * 4u + 2u];
			const uint32_t a = pSrc_rgba[i * 4u + 3u];
			if ((r != g) || (r != b))
				luma_only = false;
			if (r < mn0) mn0 = r; if (r > mx0) mx0 = r;
			if (g < mn1) mn1 = g; if (g > mx1) mx1 = g;
			if (b < mn2) mn2 = b; if (b > mx2) mx2 = b;
			if (a < mn3) mn3 = a; if (a > mx3) mx3 = a;
			out_ch[0][i] = (float)r; out_ch[1][i] = (float)g; out_ch[2][i] = (float)b; out_ch[3][i] = (float)a;
			out_src_u8[0][i] = (uint8_t)r; out_src_u8[1][i] = (uint8_t)g; out_src_u8[2][i] = (uint8_t)b; out_src_u8[3][i] = (uint8_t)a;
			s0 += r; s1 += g; s2 += b; s3 += a;
			m00 += r * r; m01 += r * g; m02 += r * b; m03 += r * a;
			m11 += g * g; m12 += g * b; m13 += g * a;
			m22 += b * b; m23 += b * a; m33 += a * a;
		}

		if (num_pixels < MAX_BLOCK_PIXELS_PAD)
		{
			for (uint32_t c = 0; c < 4u; c++)
			{
				memset(out_ch[c] + num_pixels, 0, sizeof(float) * (MAX_BLOCK_PIXELS_PAD - num_pixels));
				memset(out_src_u8[c] + num_pixels, 0, MAX_BLOCK_PIXELS_PAD - num_pixels);
			}
		}

		out_m1[0] = s0; out_m1[1] = s1; out_m1[2] = s2; out_m1[3] = s3;
		out_m2[0][0] = m00; out_m2[0][1] = out_m2[1][0] = m01; out_m2[0][2] = out_m2[2][0] = m02; out_m2[0][3] = out_m2[3][0] = m03;
		out_m2[1][1] = m11; out_m2[1][2] = out_m2[2][1] = m12; out_m2[1][3] = out_m2[3][1] = m13;
		out_m2[2][2] = m22; out_m2[2][3] = out_m2[3][2] = m23;
		out_m2[3][3] = m33;
		out_mn[0] = (uint8_t)mn0; out_mn[1] = (uint8_t)mn1; out_mn[2] = (uint8_t)mn2; out_mn[3] = (uint8_t)mn3;
		out_mx[0] = (uint8_t)mx0; out_mx[1] = (uint8_t)mx1; out_mx[2] = (uint8_t)mx2; out_mx[3] = (uint8_t)mx3;
		out_luma_only = luma_only;
		out_has_alpha = (num_pixels > 0u) && (mn3 < 255u);
	}

	static void neon_shared_cov4_moments(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t count,
		const double anchor[4],
		double out_M1[4],
		double out_M2[4][4])
	{
		const float64x2_t va0 = vdupq_n_f64(anchor[0]);
		const float64x2_t va1 = vdupq_n_f64(anchor[1]);
		const float64x2_t va2 = vdupq_n_f64(anchor[2]);
		const float64x2_t va3 = vdupq_n_f64(anchor[3]);

		float64x2_t vM1_0 = vdupq_n_f64(0.0), vM1_1 = vM1_0, vM1_2 = vM1_0, vM1_3 = vM1_0;
		float64x2_t vM2_00 = vM1_0, vM2_01 = vM1_0, vM2_02 = vM1_0, vM2_03 = vM1_0;
		float64x2_t vM2_11 = vM1_0, vM2_12 = vM1_0, vM2_13 = vM1_0;
		float64x2_t vM2_22 = vM1_0, vM2_23 = vM1_0, vM2_33 = vM1_0;

		uint32_t k = 0;
		for (; k + 4u <= count; k += 4u)
		{
			const float32x4_t f0 = vld1q_f32(ch_buf[0] + k);
			const float32x4_t f1 = vld1q_f32(ch_buf[1] + k);
			const float32x4_t f2 = vld1q_f32(ch_buf[2] + k);
			const float32x4_t f3 = vld1q_f32(ch_buf[3] + k);

			const float64x2_t d0a = vsubq_f64(vcvt_f64_f32(vget_low_f32(f0)), va0);
			const float64x2_t d1a = vsubq_f64(vcvt_f64_f32(vget_low_f32(f1)), va1);
			const float64x2_t d2a = vsubq_f64(vcvt_f64_f32(vget_low_f32(f2)), va2);
			const float64x2_t d3a = vsubq_f64(vcvt_f64_f32(vget_low_f32(f3)), va3);

			vM1_0 = vaddq_f64(vM1_0, d0a); vM1_1 = vaddq_f64(vM1_1, d1a);
			vM1_2 = vaddq_f64(vM1_2, d2a); vM1_3 = vaddq_f64(vM1_3, d3a);
			vM2_00 = vaddq_f64(vM2_00, vmulq_f64(d0a, d0a)); vM2_01 = vaddq_f64(vM2_01, vmulq_f64(d0a, d1a));
			vM2_02 = vaddq_f64(vM2_02, vmulq_f64(d0a, d2a)); vM2_03 = vaddq_f64(vM2_03, vmulq_f64(d0a, d3a));
			vM2_11 = vaddq_f64(vM2_11, vmulq_f64(d1a, d1a)); vM2_12 = vaddq_f64(vM2_12, vmulq_f64(d1a, d2a));
			vM2_13 = vaddq_f64(vM2_13, vmulq_f64(d1a, d3a));
			vM2_22 = vaddq_f64(vM2_22, vmulq_f64(d2a, d2a)); vM2_23 = vaddq_f64(vM2_23, vmulq_f64(d2a, d3a));
			vM2_33 = vaddq_f64(vM2_33, vmulq_f64(d3a, d3a));

			const float64x2_t d0b = vsubq_f64(vcvt_f64_f32(vget_high_f32(f0)), va0);
			const float64x2_t d1b = vsubq_f64(vcvt_f64_f32(vget_high_f32(f1)), va1);
			const float64x2_t d2b = vsubq_f64(vcvt_f64_f32(vget_high_f32(f2)), va2);
			const float64x2_t d3b = vsubq_f64(vcvt_f64_f32(vget_high_f32(f3)), va3);

			vM1_0 = vaddq_f64(vM1_0, d0b); vM1_1 = vaddq_f64(vM1_1, d1b);
			vM1_2 = vaddq_f64(vM1_2, d2b); vM1_3 = vaddq_f64(vM1_3, d3b);
			vM2_00 = vaddq_f64(vM2_00, vmulq_f64(d0b, d0b)); vM2_01 = vaddq_f64(vM2_01, vmulq_f64(d0b, d1b));
			vM2_02 = vaddq_f64(vM2_02, vmulq_f64(d0b, d2b)); vM2_03 = vaddq_f64(vM2_03, vmulq_f64(d0b, d3b));
			vM2_11 = vaddq_f64(vM2_11, vmulq_f64(d1b, d1b)); vM2_12 = vaddq_f64(vM2_12, vmulq_f64(d1b, d2b));
			vM2_13 = vaddq_f64(vM2_13, vmulq_f64(d1b, d3b));
			vM2_22 = vaddq_f64(vM2_22, vmulq_f64(d2b, d2b)); vM2_23 = vaddq_f64(vM2_23, vmulq_f64(d2b, d3b));
			vM2_33 = vaddq_f64(vM2_33, vmulq_f64(d3b, d3b));
		}

		double M1_0 = vaddvq_f64(vM1_0), M1_1 = vaddvq_f64(vM1_1), M1_2 = vaddvq_f64(vM1_2), M1_3 = vaddvq_f64(vM1_3);
		double M2_00 = vaddvq_f64(vM2_00), M2_01 = vaddvq_f64(vM2_01), M2_02 = vaddvq_f64(vM2_02), M2_03 = vaddvq_f64(vM2_03);
		double M2_11 = vaddvq_f64(vM2_11), M2_12 = vaddvq_f64(vM2_12), M2_13 = vaddvq_f64(vM2_13);
		double M2_22 = vaddvq_f64(vM2_22), M2_23 = vaddvq_f64(vM2_23), M2_33 = vaddvq_f64(vM2_33);

		for (; k < count; k++)
		{
			const double d0 = (double)ch_buf[0][k] - anchor[0];
			const double d1 = (double)ch_buf[1][k] - anchor[1];
			const double d2 = (double)ch_buf[2][k] - anchor[2];
			const double d3 = (double)ch_buf[3][k] - anchor[3];
			M1_0 += d0; M1_1 += d1; M1_2 += d2; M1_3 += d3;
			M2_00 += d0 * d0; M2_01 += d0 * d1; M2_02 += d0 * d2; M2_03 += d0 * d3;
			M2_11 += d1 * d1; M2_12 += d1 * d2; M2_13 += d1 * d3;
			M2_22 += d2 * d2; M2_23 += d2 * d3; M2_33 += d3 * d3;
		}

		out_M1[0] = M1_0; out_M1[1] = M1_1; out_M1[2] = M1_2; out_M1[3] = M1_3;
		out_M2[0][0] = M2_00; out_M2[0][1] = out_M2[1][0] = M2_01; out_M2[0][2] = out_M2[2][0] = M2_02; out_M2[0][3] = out_M2[3][0] = M2_03;
		out_M2[1][1] = M2_11; out_M2[1][2] = out_M2[2][1] = M2_12; out_M2[1][3] = out_M2[3][1] = M2_13;
		out_M2[2][2] = M2_22; out_M2[2][3] = out_M2[3][2] = M2_23;
		out_M2[3][3] = M2_33;
	}

	static void neon_pca_project_minmax(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t count,
		uint32_t num_act,
		const uint32_t act[4],
		const float we[4],
		float& out_p_min,
		float& out_p_max)
	{
		float32x4_t vmin = vdupq_n_f32(1e30f);
		float32x4_t vmax = vdupq_n_f32(-1e30f);
		uint32_t k = 0;

		if (num_act == 2u)
		{
			const float* p0 = ch_buf[act[0]];
			const float* p1 = ch_buf[act[1]];
			const float w0 = we[act[0]], w1 = we[act[1]];
			const float32x4_t vw0 = vdupq_n_f32(w0), vw1 = vdupq_n_f32(w1);
			for (; k + 4u <= count; k += 4u)
			{
				const float32x4_t proj = vaddq_f32(vmulq_f32(vw0, vld1q_f32(p0 + k)), vmulq_f32(vw1, vld1q_f32(p1 + k)));
				vmin = vbslq_f32(vcltq_f32(proj, vmin), proj, vmin);
				vmax = vbslq_f32(vcgtq_f32(proj, vmax), proj, vmax);
			}
			float p_min = neon_hmin_f32_sse(vmin), p_max = neon_hmax_f32_sse(vmax);
			for (; k < count; k++)
			{
				const float proj = w0 * p0[k] + w1 * p1[k];
				if (proj < p_min) p_min = proj;
				if (proj > p_max) p_max = proj;
			}
			out_p_min = p_min; out_p_max = p_max;
		}
		else if (num_act == 3u)
		{
			const float* p0 = ch_buf[act[0]];
			const float* p1 = ch_buf[act[1]];
			const float* p2 = ch_buf[act[2]];
			const float w0 = we[act[0]], w1 = we[act[1]], w2 = we[act[2]];
			const float32x4_t vw0 = vdupq_n_f32(w0), vw1 = vdupq_n_f32(w1), vw2 = vdupq_n_f32(w2);
			for (; k + 4u <= count; k += 4u)
			{
				const float32x4_t proj = vaddq_f32(
					vaddq_f32(vmulq_f32(vw0, vld1q_f32(p0 + k)), vmulq_f32(vw1, vld1q_f32(p1 + k))),
					vmulq_f32(vw2, vld1q_f32(p2 + k)));
				vmin = vbslq_f32(vcltq_f32(proj, vmin), proj, vmin);
				vmax = vbslq_f32(vcgtq_f32(proj, vmax), proj, vmax);
			}
			float p_min = neon_hmin_f32_sse(vmin), p_max = neon_hmax_f32_sse(vmax);
			for (; k < count; k++)
			{
				const float proj = w0 * p0[k] + w1 * p1[k] + w2 * p2[k];
				if (proj < p_min) p_min = proj;
				if (proj > p_max) p_max = proj;
			}
			out_p_min = p_min; out_p_max = p_max;
		}
		else
		{
			const float* p0 = ch_buf[0];
			const float* p1 = ch_buf[1];
			const float* p2 = ch_buf[2];
			const float* p3 = ch_buf[3];
			const float w0 = we[0], w1 = we[1], w2 = we[2], w3 = we[3];
			const float32x4_t vw0 = vdupq_n_f32(w0), vw1 = vdupq_n_f32(w1), vw2 = vdupq_n_f32(w2), vw3 = vdupq_n_f32(w3);
			for (; k + 4u <= count; k += 4u)
			{
				const float32x4_t proj = vaddq_f32(
					vaddq_f32(vmulq_f32(vw0, vld1q_f32(p0 + k)), vmulq_f32(vw1, vld1q_f32(p1 + k))),
					vaddq_f32(vmulq_f32(vw2, vld1q_f32(p2 + k)), vmulq_f32(vw3, vld1q_f32(p3 + k))));
				vmin = vbslq_f32(vcltq_f32(proj, vmin), proj, vmin);
				vmax = vbslq_f32(vcgtq_f32(proj, vmax), proj, vmax);
			}
			float p_min = neon_hmin_f32_sse(vmin), p_max = neon_hmax_f32_sse(vmax);
			for (; k < count; k++)
			{
				const float proj = w0 * p0[k] + w1 * p1[k] + w2 * p2[k] + w3 * p3[k];
				if (proj < p_min) p_min = proj;
				if (proj > p_max) p_max = proj;
			}
			out_p_min = p_min; out_p_max = p_max;
		}
	}

#endif // BASISU_ASTCG_HAS_NEON

	//================================================================================================
	// 4. STATIC READ-ONLY DISPATCH TABLES (zero mutable global races!)
	//================================================================================================

	static const dispatch_table s_dispatch_scalar = {
		(uint8_t)cSimdISAScalarEmu,
		&scalar_emu_upsample_weights_1plane,
		&scalar_emu_eval_wsse_with_weights,
		&scalar_emu_mp_weight_field_sweep,
		&scalar_emu_bilinear_ds_sep_sweep,
		&scalar_emu_bilinear_ds_nonsep_chol,
		&scalar_emu_pinv_downsample_rgba,
		&scalar_emu_compute_ideal_fullres_weights,
		&scalar_emu_polish_weights_fullgrid,
		&scalar_emu_polish_weights_upsampled,
		&scalar_emu_p2_hamming_scan,
		&scalar_emu_select_top_k_u8,
		&scalar_emu_solve_1d_ls_moments,
		&scalar_emu_solve_rgb_base_scale_ls,
		&scalar_emu_eval_grid_wsse,
		&scalar_emu_sym4x4_principal_eig,
		&scalar_emu_sym3x3_max_eig_f_x4,
		&scalar_emu_analyze_block_pixels,
		&scalar_emu_shared_cov4_moments,
		&scalar_emu_pca_project_minmax
	};

	static const dispatch_table s_dispatch_fast_scalar = {
		(uint8_t)cSimdISAScalar1x,
		&scalar_fast_upsample_weights_1plane,
		&scalar_eval_wsse_with_weights,
		&scalar_fast_mp_weight_field_sweep,
		&scalar_fast_bilinear_ds_sep_sweep,
		&scalar_fast_bilinear_ds_nonsep_chol,
		&scalar_fast_pinv_downsample_rgba,
		&scalar_compute_ideal_fullres_weights,
		&scalar_fast_polish_weights_fullgrid,
		&scalar_fast_polish_weights_upsampled,
		&scalar_fast_p2_hamming_scan,
		&scalar_fast_select_top_k_u8,
		&scalar_fast_solve_1d_ls_moments,
		&scalar_solve_rgb_base_scale_ls,
		&scalar_fast_eval_grid_wsse,
		&scalar_fast_sym4x4_principal_eig,
		&scalar_fast_sym3x3_max_eig_f_x4,
		&scalar_fast_analyze_block_pixels,
		&scalar_fast_shared_cov4_moments,
		&scalar_fast_pca_project_minmax
	};

#if BASISU_ASTCG_HAS_SSE41
	static const dispatch_table s_dispatch_sse41 = {
		(uint8_t)cSimdISASSE41,
		&sse41_upsample_weights_1plane,
		&sse41_eval_wsse_with_weights,
		&sse41_mp_weight_field_sweep,
		&sse41_bilinear_ds_sep_sweep,
		&sse41_bilinear_ds_nonsep_chol,
		&sse41_pinv_downsample_rgba,
		&sse41_compute_ideal_fullres_weights,
		&sse41_polish_weights_fullgrid,
		&sse41_polish_weights_upsampled,
		&sse41_p2_hamming_scan,
		&sse41_select_top_k_u8,
		&sse41_solve_1d_ls_moments,
		&sse41_solve_rgb_base_scale_ls,
		&sse41_eval_grid_wsse,
		&sse41_sym4x4_principal_eig,
		&sse41_sym3x3_max_eig_f_x4,
		&sse41_analyze_block_pixels,
		&sse41_shared_cov4_moments,
		&sse41_pca_project_minmax
	};
#endif

#if BASISU_ASTCG_HAS_AVX2
	static const dispatch_table s_dispatch_avx2 = {
		(uint8_t)cSimdISAAVX2,
		&avx2_upsample_weights_1plane,
		&avx2_eval_wsse_with_weights,
		&avx2_mp_weight_field_sweep,
		&avx2_bilinear_ds_sep_sweep,
		&avx2_bilinear_ds_nonsep_chol,
		&avx2_pinv_downsample_rgba,
		&avx2_compute_ideal_fullres_weights,
		&avx2_polish_weights_fullgrid,
		&avx2_polish_weights_upsampled,
		&avx2_p2_hamming_scan,
		&avx2_select_top_k_u8,
		&avx2_solve_1d_ls_moments,
		&avx2_solve_rgb_base_scale_ls,
		&avx2_eval_grid_wsse,
		&avx2_sym4x4_principal_eig,
		&avx2_sym3x3_max_eig_f_x4,
		&avx2_analyze_block_pixels,
		&avx2_shared_cov4_moments,
		&avx2_pca_project_minmax
	};
#endif

#if BASISU_ASTCG_HAS_NEON
	static const dispatch_table s_dispatch_neon = {
		(uint8_t)cSimdISANEON,
		&neon_upsample_weights_1plane,
		&neon_eval_wsse_with_weights,
		&neon_mp_weight_field_sweep,
		&neon_bilinear_ds_sep_sweep,
		&neon_bilinear_ds_nonsep_chol,
		&neon_pinv_downsample_rgba,
		&neon_compute_ideal_fullres_weights,
		&neon_polish_weights_fullgrid,
		&neon_polish_weights_upsampled,
		&neon_p2_hamming_scan,
		&neon_select_top_k_u8,
		&neon_solve_1d_ls_moments,
		&neon_solve_rgb_base_scale_ls,
		&neon_eval_grid_wsse,
		&neon_sym4x4_principal_eig,
		&neon_sym3x3_max_eig_f_x4,
		&neon_analyze_block_pixels,
		&neon_shared_cov4_moments,
		&neon_pca_project_minmax
	};
#endif

} // anonymous namespace
} // namespace simd
