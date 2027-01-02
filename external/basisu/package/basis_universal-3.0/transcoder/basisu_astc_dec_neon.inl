// basisu_astc_dec_neon.inl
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
// Bit-exact AArch64 NEON kernels for XUASTC LDR weight dequantization,
// bilinear weight-grid upsampling, and block decoding.
// Included inside namespace basist under #if BASISD_SUPPORT_XUASTC && BASISD_TRANSCODER_NEON,
// dispatched at runtime via get_astc_dec_simd_backend().
// Pure integer SIMD (C++11 + MSVC ARM64 compatible); transcoder/basisu_astc_helpers.h stays untouched.

	// Exact-width row store (0-byte over-write, UBSan alignment-safe).
	static BASISU_FORCE_INLINE void astc_dec_store_row_u8_neon(uint8_t* pDst, uint8x16_t v, uint32_t width)
	{
		BASIST_ASSERT((width >= 1U) && (width <= 16U));
		alignas(16) uint8_t tmp[16];
		vst1q_u8(tmp, v);
		switch (width)
		{
		case 4:  memcpy(pDst, tmp, 4); break;
		case 5:  memcpy(pDst, tmp, 5); break;
		case 6:  memcpy(pDst, tmp, 6); break;
		case 8:  memcpy(pDst, tmp, 8); break;
		case 10: memcpy(pDst, tmp, 10); break;
		case 12: memcpy(pDst, tmp, 12); break;
		default: memcpy(pDst, tmp, width); break;
		}
	}

	// Kernel 1: Dequantize ASTC grid weights (ISE 0..11 -> [0..64]) into 80-byte padded plane buffer(s).
	// Reads strictly within pWeights[0..63] (log_astc_block::m_weights[64]).
	// Always writes a 16-byte zero tail past the rounded-up end so Kernel 2 row loads are ASan/MSan safe.
	static BASISU_FORCE_INLINE void astc_dec_dequant_weights_neon(
		const uint8_t* pWeights,
		uint32_t num_grid_weights,
		uint32_t weight_ise_range,
		bool dual_plane,
		uint8_t* pDeq0,
		uint8_t* pDeq1)
	{
		BASIST_ASSERT(weight_ise_range <= astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE);
		BASIST_ASSERT((num_grid_weights >= 4U) && ((dual_plane ? (num_grid_weights * 2U) : num_grid_weights) <= astc_helpers::MAX_GRID_WEIGHTS));

#if BASISU_DEBUG_CHECKS
		{
			const uint32_t max_levels = astc_helpers::g_dequant_tables.get_weight_tab(weight_ise_range).m_ISE_to_val.size_u32();
			const uint32_t total_check = dual_plane ? (num_grid_weights * 2U) : num_grid_weights;
			for (uint32_t c = 0; c < total_check; c++)
				BASIST_ASSERT(pWeights[c] < max_levels);
		}
#endif

		const bool two_tab = (weight_ise_range >= 9U);
		const uint8x16_t tab0 = vld1q_u8(g_astc_dec_weight_dequant[weight_ise_range]);
		uint8x16x2_t tab2;
		tab2.val[0] = tab0;
		tab2.val[1] = two_tab ? vld1q_u8(g_astc_dec_weight_dequant[weight_ise_range] + 16) : vdupq_n_u8(0);
		const uint8x16_t zero = vdupq_n_u8(0);

		if (!dual_plane)
		{
			uint32_t i = 0;
			for (; i < num_grid_weights; i += 16U)
			{
				const uint8x16_t idx = vld1q_u8(pWeights + i);
				const uint8x16_t dq = two_tab ? vqtbl2q_u8(tab2, idx) : vqtbl1q_u8(tab0, idx);
				vst1q_u8(pDeq0 + i, dq);
			}
			vst1q_u8(pDeq0 + i, zero);
		}
		else
		{
			const uint32_t total_vals = num_grid_weights * 2U;
			uint32_t in_off = 0, out_off = 0;
			for (; in_off < total_vals; in_off += 32U, out_off += 16U)
			{
				const uint8x16_t idx0 = vld1q_u8(pWeights + in_off);
				const uint8x16_t d0 = two_tab ? vqtbl2q_u8(tab2, idx0) : vqtbl1q_u8(tab0, idx0);
				uint8x16_t d1 = zero;
				if (in_off + 16U < total_vals)
				{
					const uint8x16_t idx1 = vld1q_u8(pWeights + in_off + 16U);
					d1 = two_tab ? vqtbl2q_u8(tab2, idx1) : vqtbl1q_u8(tab0, idx1);
				}
				vst1q_u8(pDeq0 + out_off, vuzp1q_u8(d0, d1));
				vst1q_u8(pDeq1 + out_off, vuzp2q_u8(d0, d1));
			}
			vst1q_u8(pDeq0 + out_off, zero);
			vst1q_u8(pDeq1 + out_off, zero);
		}
	}

	static BASISU_FORCE_INLINE uint8x16_t astc_dec_upsample_2tap_row_neon(
		uint8x16_t r0, uint8x16_t vjX, uint8x16_t vjX1,
		uint8x16_t w00, uint8x16_t w01, uint32_t bx)
	{
		const uint8x16_t s00 = vqtbl1q_u8(r0, vjX);
		const uint8x16_t s01 = vqtbl1q_u8(r0, vjX1);

		const uint16x8_t acc_lo = vmlal_u8(
			vmull_u8(vget_low_u8(s00), vget_low_u8(w00)),
			vget_low_u8(s01), vget_low_u8(w01));
		const uint8x8_t res_lo = vrshrn_n_u16(acc_lo, 4);
		uint8x8_t res_hi = vdup_n_u8(0);
		if (bx > 8U)
		{
			const uint16x8_t acc_hi = vmlal_high_u8(
				vmull_high_u8(s00, w00),
				s01, w01);
			res_hi = vrshrn_n_u16(acc_hi, 4);
		}
		return vcombine_u8(res_lo, res_hi);
	}

	static BASISU_FORCE_INLINE uint8x16_t astc_dec_upsample_4tap_row_neon(
		uint8x16_t r0, uint8x16_t r1, uint8x16_t vjX, uint8x16_t vjX1,
		uint8x16_t w00, uint8x16_t w01, uint8x16_t w10, uint8x16_t w11, uint32_t bx)
	{
		const uint8x16_t s00 = vqtbl1q_u8(r0, vjX);
		const uint8x16_t s01 = vqtbl1q_u8(r0, vjX1);
		const uint8x16_t s10 = vqtbl1q_u8(r1, vjX);
		const uint8x16_t s11 = vqtbl1q_u8(r1, vjX1);

		uint16x8_t acc_lo = vmull_u8(vget_low_u8(s00), vget_low_u8(w00));
		acc_lo = vmlal_u8(acc_lo, vget_low_u8(s01), vget_low_u8(w01));
		acc_lo = vmlal_u8(acc_lo, vget_low_u8(s10), vget_low_u8(w10));
		acc_lo = vmlal_u8(acc_lo, vget_low_u8(s11), vget_low_u8(w11));
		const uint8x8_t res_lo = vrshrn_n_u16(acc_lo, 4);

		uint8x8_t res_hi = vdup_n_u8(0);
		if (bx > 8U)
		{
			uint16x8_t acc_hi = vmull_high_u8(s00, w00);
			acc_hi = vmlal_high_u8(acc_hi, s01, w01);
			acc_hi = vmlal_high_u8(acc_hi, s10, w10);
			acc_hi = vmlal_high_u8(acc_hi, s11, w11);
			res_hi = vrshrn_n_u16(acc_hi, 4);
		}
		return vcombine_u8(res_lo, res_hi);
	}

	// Kernel 2: Row-at-a-time branchless 4-tap bilinear weight-grid upsampling (AArch64 NEON).
	// Precondition: pSrc0 (and pSrc1 if pDst1 != nullptr) must have >= 16 readable initialized bytes starting at (wy - 1) * wx.
	static BASISU_FORCE_INLINE void astc_dec_upsample_weights_neon(
		uint32_t bx, uint32_t by,
		uint32_t wx, uint32_t wy,
		const uint8_t* pSrc0, uint8_t* pDst0,
		const uint8_t* pSrc1, uint8_t* pDst1)
	{
		const int bx_idx = astc_dec_dim_to_idx(bx);
		const int by_idx = astc_dec_dim_to_idx(by);
		BASIST_ASSERT((bx_idx >= 0) && (by_idx >= 0));
		BASIST_ASSERT((wx >= 2U) && (wy >= 2U) && (wx <= bx) && (wy <= by));

		const astc_dec_upsample_1d_t& ux = g_astc_dec_upsample_1d[bx_idx][wx];
		const astc_dec_upsample_1d_t& uy = g_astc_dec_upsample_1d[by_idx][wy];

		const uint8x16_t vjX  = vld1q_u8(ux.m_j);
		const uint8x16_t vjX1 = vld1q_u8(ux.m_j1);
		const uint8x16_t vfX  = vld1q_u8(ux.m_f);
		const uint8x16_t v8   = vdupq_n_u8(8);
		const uint8x16_t v16  = vdupq_n_u8(16);

		for (uint32_t y = 0; y < by; y++)
		{
			const uint32_t jY = uy.m_j[y];
			const uint32_t fY = uy.m_f[y];
			const uint32_t row0_off = jY * wx;

			if (fY == 0U)
			{
				const uint8x16_t w01 = vfX;
				const uint8x16_t w00 = vsubq_u8(v16, vfX);

				const uint8x16_t res0 = astc_dec_upsample_2tap_row_neon(vld1q_u8(pSrc0 + row0_off), vjX, vjX1, w00, w01, bx);
				astc_dec_store_row_u8_neon(pDst0 + y * bx, res0, bx);

				if (pDst1)
				{
					const uint8x16_t res1 = astc_dec_upsample_2tap_row_neon(vld1q_u8(pSrc1 + row0_off), vjX, vjX1, w00, w01, bx);
					astc_dec_store_row_u8_neon(pDst1 + y * bx, res1, bx);
				}
			}
			else
			{
				const uint32_t row1_off = uy.m_j1[y] * wx;
				const uint8x16_t vfY = vdupq_n_u8((uint8_t)fY);

				// fX * fY + 8 <= 15*15 + 8 = 233 <= 255: fits cleanly in u8.
				const uint8x16_t w11 = vshrq_n_u8(vaddq_u8(vmulq_u8(vfX, vfY), v8), 4);
				const uint8x16_t w10 = vsubq_u8(vfY, w11);
				const uint8x16_t w01 = vsubq_u8(vfX, w11);
				const uint8x16_t w00 = vsubq_u8(v16, vaddq_u8(w01, vfY));

				const uint8x16_t res0 = astc_dec_upsample_4tap_row_neon(
					vld1q_u8(pSrc0 + row0_off), vld1q_u8(pSrc0 + row1_off),
					vjX, vjX1, w00, w01, w10, w11, bx);
				astc_dec_store_row_u8_neon(pDst0 + y * bx, res0, bx);

				if (pDst1)
				{
					const uint8x16_t res1 = astc_dec_upsample_4tap_row_neon(
						vld1q_u8(pSrc1 + row0_off), vld1q_u8(pSrc1 + row1_off),
						vjX, vjX1, w00, w01, w10, w11, bx);
					astc_dec_store_row_u8_neon(pDst1 + y * bx, res1, bx);
				}
			}
		}
	}

	// Standalone NOINLINE entry point for astc_dec_upsample_weight_grid (isolates NEON insns from runtime dispatch & pads tight caller pSrc).
	static BASISD_ASTC_DEC_NOINLINE void astc_dec_upsample_weight_grid_neon(
		uint32_t bx, uint32_t by,
		uint32_t wx, uint32_t wy,
		const uint8_t* pSrc0, uint8_t* pDst0,
		const uint8_t* pSrc1, uint8_t* pDst1)
	{
		BASIST_ASTC_DEC_SIMD_DISPATCH_HOOK(cASTCDecKernelUpsample);
		const uint32_t n = wx * wy;
		BASIST_ASSERT(n <= astc_helpers::MAX_BLOCK_PIXELS);
		alignas(16) uint8_t src_pad0[kASTCDecPixelBufSize];
		alignas(16) uint8_t src_pad1[kASTCDecPixelBufSize];
		memcpy(src_pad0, pSrc0, n);
		memset(src_pad0 + n, 0, kASTCDecSimdPadBytes);
		if (pDst1)
		{
			memcpy(src_pad1, pSrc1, n);
			memset(src_pad1 + n, 0, kASTCDecSimdPadBytes);
		}
		astc_dec_upsample_weights_neon(bx, by, wx, wy, src_pad0, pDst0, pDst1 ? src_pad1 : nullptr, pDst1);
	}

	// Standalone entry point: dequantize + upsample single-plane weights safely (P0-A: always dequants into stack deq[kASTCDecDeqBufSize] first).
	static BASISD_ASTC_DEC_NOINLINE void astc_dec_dequant_and_upsample_single_plane_neon(
		const astc_helpers::log_astc_block& log_blk,
		uint8_t* pDst_weights,
		uint32_t block_width,
		uint32_t block_height)
	{
		BASIST_ASTC_DEC_SIMD_DISPATCH_HOOK(cASTCDecKernelDequantUpsample1P);
		alignas(16) uint8_t deq[kASTCDecDeqBufSize];
		const uint32_t gw = log_blk.m_grid_width;
		const uint32_t gh = log_blk.m_grid_height;
		astc_dec_dequant_weights_neon(log_blk.m_weights, gw * gh, log_blk.m_weight_ise_range, false, deq, nullptr);

		if ((gw < block_width) || (gh < block_height))
		{
			astc_dec_upsample_weights_neon(block_width, block_height, gw, gh, deq, pDst_weights, nullptr, nullptr);
		}
		else
		{
			memcpy(pDst_weights, deq, block_width * block_height);
		}
	}

	// Exact 16-wide channel interpolation: P = le * (64 - w) + he * w.
	// SRGB8: vrshrn_n_u16(P, 6) == (P + 32) >> 6.
	// LDR8:  vshrn_n_u16(P + ((P + 32) >> 8), 6) (truncating shift, P1-2).
	static BASISU_FORCE_INLINE uint8x16_t astc_dec_interp_chan_neon(
		uint8x16_t vle, uint8x16_t vhe, uint8x16_t vw, uint8x16_t vinvw, bool is_srgb)
	{
		const uint16x8_t p_lo = vmlal_u8(vmull_u8(vget_low_u8(vle), vget_low_u8(vinvw)), vget_low_u8(vhe), vget_low_u8(vw));
		const uint16x8_t p_hi = vmlal_high_u8(vmull_high_u8(vle, vinvw), vhe, vw);

		if (is_srgb)
		{
			return vcombine_u8(vrshrn_n_u16(p_lo, 6), vrshrn_n_u16(p_hi, 6));
		}
		else
		{
			const uint16x8_t v32 = vdupq_n_u16(32);
			const uint16x8_t adj_lo = vaddq_u16(p_lo, vshrq_n_u16(vaddq_u16(p_lo, v32), 8));
			const uint16x8_t adj_hi = vaddq_u16(p_hi, vshrq_n_u16(vaddq_u16(p_hi, v32), 8));
			return vcombine_u8(vshrn_n_u16(adj_lo, 6), vshrn_n_u16(adj_hi, 6));
		}
	}

	static BASISU_FORCE_INLINE void astc_dec_store_rgba16_neon(uint8_t* pDst, uint8x16_t r, uint8x16_t g, uint8x16_t b, uint8x16_t a)
	{
		uint8x16x4_t rgba;
		rgba.val[0] = r;
		rgba.val[1] = g;
		rgba.val[2] = b;
		rgba.val[3] = a;
		vst4q_u8(pDst, rgba);
	}

	// Kernel 3a: 1-subset 16-wide SoA texel interpolation.
	static BASISU_FORCE_INLINE void astc_dec_interp_texels_1subset_neon(
		uint8_t* pDst,
		uint32_t num_pixels,
		const uint8_t le[4],
		const uint8_t he[4],
		const uint8_t* pW0,
		const uint8_t* pW1,
		uint32_t ccs,
		bool any_alpha,
		bool is_srgb)
	{
		const uint8x16_t vle0 = vdupq_n_u8(le[0]), vhe0 = vdupq_n_u8(he[0]);
		const uint8x16_t vle1 = vdupq_n_u8(le[1]), vhe1 = vdupq_n_u8(he[1]);
		const uint8x16_t vle2 = vdupq_n_u8(le[2]), vhe2 = vdupq_n_u8(he[2]);
		const uint8x16_t vle3 = vdupq_n_u8(le[3]), vhe3 = vdupq_n_u8(he[3]);
		const uint8x16_t v64  = vdupq_n_u8(64);
		const uint8x16_t v255 = vdupq_n_u8(255);
		const bool dual_plane = (pW1 != nullptr);

		uint32_t i = 0;
		for (; i + 16U <= num_pixels; i += 16U)
		{
			const uint8x16_t w0 = vld1q_u8(pW0 + i);
			const uint8x16_t inv0 = vsubq_u8(v64, w0);
			uint8x16_t w1 = w0, inv1 = inv0;
			if (dual_plane)
			{
				w1 = vld1q_u8(pW1 + i);
				inv1 = vsubq_u8(v64, w1);
			}

			const uint8x16_t r = astc_dec_interp_chan_neon(vle0, vhe0, (ccs == 0U) ? w1 : w0, (ccs == 0U) ? inv1 : inv0, is_srgb);
			const uint8x16_t g = astc_dec_interp_chan_neon(vle1, vhe1, (ccs == 1U) ? w1 : w0, (ccs == 1U) ? inv1 : inv0, is_srgb);
			const uint8x16_t b = astc_dec_interp_chan_neon(vle2, vhe2, (ccs == 2U) ? w1 : w0, (ccs == 2U) ? inv1 : inv0, is_srgb);
			const uint8x16_t a = any_alpha ? astc_dec_interp_chan_neon(vle3, vhe3, (ccs == 3U) ? w1 : w0, (ccs == 3U) ? inv1 : inv0, is_srgb) : v255;

			astc_dec_store_rgba16_neon(pDst + i * 4U, r, g, b, a);
		}

		const uint32_t rem = num_pixels - i;
		if (rem)
		{
			alignas(16) uint8_t tail_w0[16];
			alignas(16) uint8_t tail_w1[16];
			memset(tail_w0, 0, sizeof(tail_w0));
			memset(tail_w1, 0, sizeof(tail_w1));
			memcpy(tail_w0, pW0 + i, rem);
			if (dual_plane)
				memcpy(tail_w1, pW1 + i, rem);

			const uint8x16_t w0 = vld1q_u8(tail_w0);
			const uint8x16_t inv0 = vsubq_u8(v64, w0);
			uint8x16_t w1 = w0, inv1 = inv0;
			if (dual_plane)
			{
				w1 = vld1q_u8(tail_w1);
				inv1 = vsubq_u8(v64, w1);
			}

			const uint8x16_t r = astc_dec_interp_chan_neon(vle0, vhe0, (ccs == 0U) ? w1 : w0, (ccs == 0U) ? inv1 : inv0, is_srgb);
			const uint8x16_t g = astc_dec_interp_chan_neon(vle1, vhe1, (ccs == 1U) ? w1 : w0, (ccs == 1U) ? inv1 : inv0, is_srgb);
			const uint8x16_t b = astc_dec_interp_chan_neon(vle2, vhe2, (ccs == 2U) ? w1 : w0, (ccs == 2U) ? inv1 : inv0, is_srgb);
			const uint8x16_t a = any_alpha ? astc_dec_interp_chan_neon(vle3, vhe3, (ccs == 3U) ? w1 : w0, (ccs == 3U) ? inv1 : inv0, is_srgb) : v255;

			alignas(16) uint8_t tail_rgba[64];
			astc_dec_store_rgba16_neon(tail_rgba, r, g, b, a);
			memcpy(pDst + i * 4U, tail_rgba, rem * 4U);
		}
	}

	static BASISU_FORCE_INLINE uint8x16_t astc_dec_extract_subset_neon(uint8x16_t vpart, uint32_t part_shift)
	{
		const uint8x16_t v3 = vdupq_n_u8(3);
		switch (part_shift)
		{
		case 0: return vandq_u8(vpart, v3);
		case 2: return vandq_u8(vshrq_n_u8(vpart, 2), v3);
		case 4: return vandq_u8(vshrq_n_u8(vpart, 4), v3);
		case 6: return vandq_u8(vshrq_n_u8(vpart, 6), v3);
		default: return vandq_u8(vshlq_u8(vpart, vdupq_n_s8(-(int8_t)part_shift)), v3);
		}
	}

	// Kernel 3b: Multi-subset (2..3 subsets) 16-wide SoA texel interpolation.
	static BASISU_FORCE_INLINE void astc_dec_interp_texels_multipart_neon(
		uint8_t* pDst,
		uint32_t blk_width,
		uint32_t blk_height,
		uint32_t part_id,
		uint32_t part_shift,
		const uint8_t le_arr[4][4],
		const uint8_t he_arr[4][4],
		const uint8_t* pW0,
		const uint8_t* pW1,
		uint32_t ccs,
		bool any_alpha,
		bool is_srgb)
	{
		const uint32_t num_pixels = blk_width * blk_height;
		const bool dual_plane = (pW1 != nullptr);

		BASIST_ASSERT(part_id < astc_helpers::NUM_PARTITION_PATTERNS);
		alignas(16) uint8_t part_flat[kASTCDecPixelBufSize];
		const uint8_t* pPart = &astc_helpers::g_texel_partitions[part_id][0][0];
		for (uint32_t y = 0; y < blk_height; y++)
			memcpy(part_flat + y * blk_width, pPart + y * 12U, blk_width);
		memset(part_flat + num_pixels, 0, kASTCDecSimdPadBytes);

		alignas(16) uint8_t le_pad[4][16];
		alignas(16) uint8_t he_pad[4][16];
		memset(le_pad, 0, sizeof(le_pad));
		memset(he_pad, 0, sizeof(he_pad));
		for (uint32_t c = 0; c < 4U; c++)
		{
			memcpy(le_pad[c], le_arr[c], 4U);
			memcpy(he_pad[c], he_arr[c], 4U);
		}

		const uint8x16_t le_tab0 = vld1q_u8(le_pad[0]), he_tab0 = vld1q_u8(he_pad[0]);
		const uint8x16_t le_tab1 = vld1q_u8(le_pad[1]), he_tab1 = vld1q_u8(he_pad[1]);
		const uint8x16_t le_tab2 = vld1q_u8(le_pad[2]), he_tab2 = vld1q_u8(he_pad[2]);
		const uint8x16_t le_tab3 = vld1q_u8(le_pad[3]), he_tab3 = vld1q_u8(he_pad[3]);
		const uint8x16_t v64  = vdupq_n_u8(64);
		const uint8x16_t v255 = vdupq_n_u8(255);

		uint32_t i = 0;
		for (; i + 16U <= num_pixels; i += 16U)
		{
			const uint8x16_t vsub = astc_dec_extract_subset_neon(vld1q_u8(part_flat + i), part_shift);
			const uint8x16_t w0 = vld1q_u8(pW0 + i);
			const uint8x16_t inv0 = vsubq_u8(v64, w0);
			uint8x16_t w1 = w0, inv1 = inv0;
			if (dual_plane)
			{
				w1 = vld1q_u8(pW1 + i);
				inv1 = vsubq_u8(v64, w1);
			}

			const uint8x16_t r = astc_dec_interp_chan_neon(vqtbl1q_u8(le_tab0, vsub), vqtbl1q_u8(he_tab0, vsub), (ccs == 0U) ? w1 : w0, (ccs == 0U) ? inv1 : inv0, is_srgb);
			const uint8x16_t g = astc_dec_interp_chan_neon(vqtbl1q_u8(le_tab1, vsub), vqtbl1q_u8(he_tab1, vsub), (ccs == 1U) ? w1 : w0, (ccs == 1U) ? inv1 : inv0, is_srgb);
			const uint8x16_t b = astc_dec_interp_chan_neon(vqtbl1q_u8(le_tab2, vsub), vqtbl1q_u8(he_tab2, vsub), (ccs == 2U) ? w1 : w0, (ccs == 2U) ? inv1 : inv0, is_srgb);
			const uint8x16_t a = any_alpha ? astc_dec_interp_chan_neon(vqtbl1q_u8(le_tab3, vsub), vqtbl1q_u8(he_tab3, vsub), (ccs == 3U) ? w1 : w0, (ccs == 3U) ? inv1 : inv0, is_srgb) : v255;

			astc_dec_store_rgba16_neon(pDst + i * 4U, r, g, b, a);
		}

		const uint32_t rem = num_pixels - i;
		if (rem)
		{
			alignas(16) uint8_t tail_w0[16];
			alignas(16) uint8_t tail_w1[16];
			memset(tail_w0, 0, sizeof(tail_w0));
			memset(tail_w1, 0, sizeof(tail_w1));
			memcpy(tail_w0, pW0 + i, rem);
			if (dual_plane)
				memcpy(tail_w1, pW1 + i, rem);

			const uint8x16_t vsub = astc_dec_extract_subset_neon(vld1q_u8(part_flat + i), part_shift);
			const uint8x16_t w0 = vld1q_u8(tail_w0);
			const uint8x16_t inv0 = vsubq_u8(v64, w0);
			uint8x16_t w1 = w0, inv1 = inv0;
			if (dual_plane)
			{
				w1 = vld1q_u8(tail_w1);
				inv1 = vsubq_u8(v64, w1);
			}

			const uint8x16_t r = astc_dec_interp_chan_neon(vqtbl1q_u8(le_tab0, vsub), vqtbl1q_u8(he_tab0, vsub), (ccs == 0U) ? w1 : w0, (ccs == 0U) ? inv1 : inv0, is_srgb);
			const uint8x16_t g = astc_dec_interp_chan_neon(vqtbl1q_u8(le_tab1, vsub), vqtbl1q_u8(he_tab1, vsub), (ccs == 1U) ? w1 : w0, (ccs == 1U) ? inv1 : inv0, is_srgb);
			const uint8x16_t b = astc_dec_interp_chan_neon(vqtbl1q_u8(le_tab2, vsub), vqtbl1q_u8(he_tab2, vsub), (ccs == 2U) ? w1 : w0, (ccs == 2U) ? inv1 : inv0, is_srgb);
			const uint8x16_t a = any_alpha ? astc_dec_interp_chan_neon(vqtbl1q_u8(le_tab3, vsub), vqtbl1q_u8(he_tab3, vsub), (ccs == 3U) ? w1 : w0, (ccs == 3U) ? inv1 : inv0, is_srgb) : v255;

			alignas(16) uint8_t tail_rgba[64];
			astc_dec_store_rgba16_neon(tail_rgba, r, g, b, a);
			memcpy(pDst + i * 4U, tail_rgba, rem * 4U);
		}
	}

	// Kernel 4: Full-block XUASTC LDR decoder (AArch64 NEON).
	// Sub-rects are already delegated to scalar by the dispatch wrapper.
	static BASISD_ASTC_DEC_NOINLINE bool astc_dec_decode_block_xuastc_ldr_neon(
		const astc_helpers::log_astc_block& log_blk,
		void* pPixels,
		uint32_t blk_width,
		uint32_t blk_height,
		astc_helpers::decode_mode dec_mode,
		const uint8_t* pUpsampled_weights_to_use)
	{
		BASIST_ASTC_DEC_SIMD_DISPATCH_HOOK(cASTCDecKernelDecodeBlock);
		BASIST_ASSERT(astc_helpers::g_dequant_tables.m_endpoints[0].m_ISE_to_val.size());
		BASIST_ASSERT((dec_mode == astc_helpers::cDecodeModeSRGB8) || (dec_mode == astc_helpers::cDecodeModeLDR8));
		BASIST_ASSERT(astc_helpers::is_valid_block_size(blk_width, blk_height));
		BASIST_ASSERT(!log_blk.m_error_flag && !log_blk.m_solid_color_flag_hdr);
		BASIST_ASSERT(astc_helpers::is_block_xuastc_ldr(log_blk));

		uint8_t* pDst = static_cast<uint8_t*>(pPixels);
		const uint32_t num_blk_pixels = blk_width * blk_height;

		if (log_blk.m_solid_color_flag_ldr)
		{
			uint8_t solid[4];
			solid[0] = (uint8_t)(log_blk.m_solid_color[0] >> 8);
			solid[1] = (uint8_t)(log_blk.m_solid_color[1] >> 8);
			solid[2] = (uint8_t)(log_blk.m_solid_color[2] >> 8);
			solid[3] = (uint8_t)(log_blk.m_solid_color[3] >> 8);

			uint32_t solid32 = 0;
			memcpy(&solid32, solid, 4U);
			const uint8x16_t vsolid = vreinterpretq_u8_u32(vdupq_n_u32(solid32));

			uint32_t i = 0;
			for (; i + 4U <= num_blk_pixels; i += 4U)
				vst1q_u8(pDst + i * 4U, vsolid);
			for (; i < num_blk_pixels; i++)
				memcpy(pDst + i * 4U, solid, 4U);

			return true;
		}

		BASIST_ASSERT((log_blk.m_num_partitions >= 1U) && (log_blk.m_num_partitions <= 3U));
		BASIST_ASSERT((log_blk.m_grid_width >= 2U) && (log_blk.m_grid_height >= 2U));
		BASIST_ASSERT((log_blk.m_grid_width <= blk_width) && (log_blk.m_grid_height <= blk_height));
		BASIST_ASSERT((log_blk.m_grid_width * log_blk.m_grid_height) <= astc_helpers::MAX_GRID_WEIGHTS);
		BASIST_ASSERT((log_blk.m_num_partitions > 1U) || (log_blk.m_partition_id == 0U));

		const astc_helpers::dequant_table& endpoint_dequant_tab = astc_helpers::g_dequant_tables.get_endpoint_tab(log_blk.m_endpoint_ise_range);
		const uint8_t* pEndpoint_dequant = endpoint_dequant_tab.m_ISE_to_val.data();

		const uint32_t cem_index = log_blk.m_color_endpoint_modes[0];
		const uint32_t num_cem_vals = astc_helpers::get_num_cem_values(cem_index);
		const uint32_t total_cem_vals = num_cem_vals * log_blk.m_num_partitions;
		BASIST_ASSERT(total_cem_vals <= astc_helpers::MAX_ENDPOINT_VALS);

		uint8_t dequantized_endpoints[astc_helpers::MAX_ENDPOINT_VALS];
		for (uint32_t i = 0; i < total_cem_vals; i++)
		{
			BASIST_ASSERT(log_blk.m_endpoints[i] < endpoint_dequant_tab.m_ISE_to_val.size_u32());
			dequantized_endpoints[i] = pEndpoint_dequant[log_blk.m_endpoints[i]];
		}

		int endpoints[4][4][2];
		uint32_t endpoint_val_index = 0;
		uint32_t alpha_mask = 0xFFU;
		for (uint32_t subset = 0; subset < log_blk.m_num_partitions; subset++)
		{
			BASIST_ASSERT(log_blk.m_color_endpoint_modes[subset] == cem_index);
			astc_helpers::decode_endpoint(cem_index, &endpoints[subset][0], &dequantized_endpoints[endpoint_val_index]);
			alpha_mask &= (uint32_t)endpoints[subset][3][0];
			alpha_mask &= (uint32_t)endpoints[subset][3][1];
			endpoint_val_index += num_cem_vals;
		}
		const bool any_alpha = (alpha_mask != 255U);

		alignas(16) uint8_t deq0[kASTCDecDeqBufSize];
		alignas(16) uint8_t deq1[kASTCDecDeqBufSize];
		alignas(16) uint8_t ups0[kASTCDecPixelBufSize];
		alignas(16) uint8_t ups1[kASTCDecPixelBufSize];

		const uint8_t* pW0 = nullptr;
		const uint8_t* pW1 = nullptr;

		if (pUpsampled_weights_to_use && !log_blk.m_dual_plane)
		{
			pW0 = pUpsampled_weights_to_use;
		}
		else
		{
			const uint32_t gw = log_blk.m_grid_width;
			const uint32_t gh = log_blk.m_grid_height;
			astc_dec_dequant_weights_neon(log_blk.m_weights, gw * gh, log_blk.m_weight_ise_range, log_blk.m_dual_plane, deq0, deq1);

			if ((gw < blk_width) || (gh < blk_height))
			{
				astc_dec_upsample_weights_neon(
					blk_width, blk_height, gw, gh,
					deq0, ups0,
					log_blk.m_dual_plane ? deq1 : nullptr,
					log_blk.m_dual_plane ? ups1 : nullptr);
				pW0 = ups0;
				pW1 = log_blk.m_dual_plane ? ups1 : nullptr;
			}
			else
			{
				pW0 = deq0;
				pW1 = log_blk.m_dual_plane ? deq1 : nullptr;
			}
		}

		const uint32_t ccs = log_blk.m_dual_plane ? (uint32_t)log_blk.m_color_component_selector : UINT32_MAX;
		const bool is_srgb = (dec_mode == astc_helpers::cDecodeModeSRGB8);

		if (log_blk.m_num_partitions == 1U)
		{
			const uint8_t le[4] = { (uint8_t)endpoints[0][0][0], (uint8_t)endpoints[0][1][0], (uint8_t)endpoints[0][2][0], (uint8_t)endpoints[0][3][0] };
			const uint8_t he[4] = { (uint8_t)endpoints[0][0][1], (uint8_t)endpoints[0][1][1], (uint8_t)endpoints[0][2][1], (uint8_t)endpoints[0][3][1] };
			astc_dec_interp_texels_1subset_neon(pDst, num_blk_pixels, le, he, pW0, pW1, ccs, any_alpha, is_srgb);
		}
		else
		{
			uint8_t le_arr[4][4];
			uint8_t he_arr[4][4];
			memset(le_arr, 0, sizeof(le_arr));
			memset(he_arr, 0, sizeof(he_arr));
			for (uint32_t s = 0; s < log_blk.m_num_partitions; s++)
			{
				for (uint32_t c = 0; c < 4U; c++)
				{
					le_arr[c][s] = (uint8_t)endpoints[s][c][0];
					he_arr[c][s] = (uint8_t)endpoints[s][c][1];
				}
			}

			const bool large_block = (num_blk_pixels >= 31U);
			const uint32_t part_shift = ((log_blk.m_num_partitions == 3U) ? 2U : 0U) + (large_block ? 4U : 0U);
			astc_dec_interp_texels_multipart_neon(pDst, blk_width, blk_height, log_blk.m_partition_id, part_shift, le_arr, he_arr, pW0, pW1, ccs, any_alpha, is_srgb);
		}

		return true;
	}
