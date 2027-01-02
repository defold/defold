// basisu_bc4_neon.inl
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
// Bit-exact AArch64 NEON kernels for encode_bc4() (included inside namespace basist
// under #if BASISD_TRANSCODER_NEON, dispatched at runtime via g_transcoder_use_simd).
// Uses Q13 direct reciprocal/bias rank LUTs and Q8 SIMD palettes:
// pure integer SIMD (C++11 + MSVC ARM64 compatible), zero floating-point, zero OOB overread on stride==4.

	static BASISU_FORCE_INLINE uint8x16_t bc4_load_16_neon(const uint8_t* pPixels, uint32_t stride)
	{
		if (stride == 4U)
		{
			// Safe in-bounds loads strictly within pPixels[0..60] (never overreads past &px[15].a).
			static const uint8_t k_idx[16] = { 0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 51, 55, 59, 63 };
			uint8x16x4_t tbl;
			tbl.val[0] = vld1q_u8(pPixels + 0);
			tbl.val[1] = vld1q_u8(pPixels + 16);
			tbl.val[2] = vld1q_u8(pPixels + 32);
			tbl.val[3] = vld1q_u8(pPixels + 45);
			return vqtbl4q_u8(tbl, vld1q_u8(k_idx));
		}
		if (stride == 1U)
		{
			return vld1q_u8(pPixels);
		}
		uint8_t tmp[16];
		for (uint32_t i = 0; i < 16U; i++)
			tmp[i] = pPixels[(size_t)i * (size_t)stride];
		return vld1q_u8(tmp);
	}

	// Multiply-free 48-bit BC4 selector packer: takes 16 lanes in [0..7] -> packed 48-bit integer.
	static BASISU_FORCE_INLINE uint64_t bc4_pack48_neon(uint8x16_t vsel)
	{
		const uint16x8_t v16 = vreinterpretq_u16_u8(vsel);
		const uint16x8_t p16 = vorrq_u16(vandq_u16(v16, vdupq_n_u16(0x0007U)), vshrq_n_u16(v16, 5));
		const uint32x4_t v32 = vreinterpretq_u32_u16(p16);
		const uint32x4_t p32 = vorrq_u32(vandq_u32(v32, vdupq_n_u32(0x0000003FU)), vshrq_n_u32(v32, 10));
		const uint64x2_t v64 = vreinterpretq_u64_u32(p32);
		const uint64x2_t p64 = vorrq_u64(v64, vshrq_n_u64(v64, 20));
		const uint32x4_t r32 = vreinterpretq_u32_u64(p64);
		const uint32_t lo24 = vgetq_lane_u32(r32, 0);
		const uint32_t hi24 = vgetq_lane_u32(r32, 2);
		return (uint64_t)lo24 | ((uint64_t)hi24 << 24U);
	}

	// Exact Q13 direct rank LUT evaluator:
	// Direct NEON load of packed (bias << 16) | mult avoids GPR->NEON transfer; 10 NEON insns for all 16 lanes.
	// Note: little-endian AArch64 guaranteed by BASISD_TRANSCODER_NEON (!defined(__AARCH64EB__)), so lane 0 = mult, lane 1 = bias.
	static BASISU_FORCE_INLINE uint8x16_t bc4_rank_q13_neon(uint8x16_t px, uint32_t min_v, const uint32_t* pParams)
	{
		const uint8x16_t d = vsubq_u8(px, vdupq_n_u8((uint8_t)min_v));
		const uint16x4_t mb = vreinterpret_u16_u32(vld1_dup_u32(pParams));
		const uint16x8_t vb = vdupq_lane_u16(mb, 1);

		const uint16x8_t lo = vmovl_u8(vget_low_u8(d));
		const uint16x8_t hi = vmovl_high_u8(d);

		const uint16x8_t qlo = vshrq_n_u16(vqaddq_u16(vmulq_lane_u16(lo, mb, 0), vb), 13);
		const uint16x8_t qhi = vshrq_n_u16(vqaddq_u16(vmulq_lane_u16(hi, mb, 0), vb), 13);

		return vmovn_high_u16(vmovn_u16(qlo), qhi);
	}

	// Exact Q8 rank-ordered 8-value palette: min_v + floor(k * delta / 7) for k=0..7.
	static BASISU_FORCE_INLINE uint8x16_t bc4_palette8_q8_neon(uint32_t min_v, uint32_t scale8)
	{
		static const uint16_t k_arr[8] = { 0, 2, 4, 6, 8, 10, 12, 14 };
		const uint16x8_t n = vmulq_n_u16(vld1q_u16(k_arr), (uint16_t)scale8);
		const uint8x8_t p8 = vadd_u8(vshrn_n_u16(n, 8), vdup_n_u8((uint8_t)min_v));
		return vcombine_u8(p8, vdup_n_u8(0));
	}

	// Exact Q8 rank-ordered 6-value palette: min_int + floor(k * d6 / 5) for k=0..5, lane 6 = 0, lane 7 = 255.
	static BASISU_FORCE_INLINE uint8x16_t bc4_palette6_q8_neon(uint32_t min_int, uint32_t scale6)
	{
		static const uint16_t k_arr[8] = { 0, 2, 4, 6, 8, 10, 0, 0 };
		const uint16x8_t n = vmulq_n_u16(vld1q_u16(k_arr), (uint16_t)scale6);
		uint8x8_t p6 = vadd_u8(vshrn_n_u16(n, 8), vdup_n_u8((uint8_t)min_int));
		p6 = vset_lane_u8(0, p6, 6);
		p6 = vset_lane_u8(255, p6, 7);
		return vcombine_u8(p6, vdup_n_u8(0));
	}

	// Exact 32-bit SSE between two uint8x16 vectors.
	// Note: 255^2 = 65025 <= 65535 (no uint16 overflow in vmull_u8); vpadalq widens to uint32 (<= 16*65025).
	static BASISU_FORCE_INLINE uint32_t bc4_sse_u8_neon(uint8x16_t a, uint8x16_t b)
	{
		const uint8x16_t ad = vabdq_u8(a, b);
		const uint16x8_t sq_lo = vmull_u8(vget_low_u8(ad), vget_low_u8(ad));
		const uint16x8_t sq_hi = vmull_high_u8(ad, ad);
		return vaddvq_u32(vpadalq_u16(vpaddlq_u16(sq_lo), sq_hi));
	}

	static BASISD_BC4_NOINLINE void encode_bc4_extremes_neon(
		uint8_t* pDst_bytes, uint8x16_t px, uint32_t min_v, uint32_t max_v)
	{
		BASIST_ASSERT((max_v > min_v) && (max_v <= 255U));
		static const uint8_t k_tran8[16] = { 1, 7, 6, 5, 4, 3, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
		static const uint8_t k_tran6[16] = { 0, 2, 3, 4, 5, 1, 6, 7, 0, 0, 0, 0, 0, 0, 0, 0 };

		const uint8x16_t is0 = vceqq_u8(px, vdupq_n_u8(0));
		const uint8x16_t is255 = vceqq_u8(px, vdupq_n_u8(255));

		// Compute interior min/max excluding 0 and 255.
		const uint32_t min_int = (uint32_t)vminvq_u8(vorrq_u8(px, is0));
		const uint32_t max_int = (uint32_t)vmaxvq_u8(vbicq_u8(px, is255));

		const uint8x16_t lut_tran8 = vld1q_u8(k_tran8);
		const uint32_t d8 = max_v - min_v;

		if (min_int <= max_int)
		{
			if (min_int == max_int)
			{
				const uint8x16_t vsel = vorrq_u8(vandq_u8(is0, vdupq_n_u8(6)), vandq_u8(is255, vdupq_n_u8(7)));
				encode_bc4_store(pDst_bytes, min_int, min_int, bc4_pack48_neon(vsel));
				return;
			}

			if ((max_int - min_int) * 7U < d8 * 6U)
			{
				// Evaluate exact 8-value SSE.
				const uint8x16_t rank8 = bc4_rank_q13_neon(px, min_v, &g_bc4_rank8_params[d8]);
				const uint8x16_t v8_tab = bc4_palette8_q8_neon(min_v, bc4_scale8_q8(d8));
				const uint32_t sse8 = bc4_sse_u8_neon(px, vqtbl1q_u8(v8_tab, rank8));
				if (sse8 == 0U)
				{
					encode_bc4_store(pDst_bytes, max_v, min_v, bc4_pack48_neon(vqtbl1q_u8(lut_tran8, rank8)));
					return;
				}

				// Evaluate exact 6-value SSE (min_int < max_int guaranteed here -> d6 in [1..253]).
				const uint32_t d6 = max_int - min_int;
				uint8x16_t rank6 = bc4_rank_q13_neon(px, min_int, &g_bc4_rank6_params[d6]);

				// Override p==0 -> 6, p==255 -> 7 (mutually exclusive masks).
				rank6 = vbslq_u8(is0, vdupq_n_u8(6), rank6);
				rank6 = vbslq_u8(is255, vdupq_n_u8(7), rank6);

				const uint8x16_t v6_tab = bc4_palette6_q8_neon(min_int, bc4_scale6_q8(d6));
				const uint32_t sse6 = bc4_sse_u8_neon(px, vqtbl1q_u8(v6_tab, rank6));

				if (sse6 < sse8)
				{
					encode_bc4_store(pDst_bytes, min_int, max_int, bc4_pack48_neon(vqtbl1q_u8(vld1q_u8(k_tran6), rank6)));
				}
				else
				{
					encode_bc4_store(pDst_bytes, max_v, min_v, bc4_pack48_neon(vqtbl1q_u8(lut_tran8, rank8)));
				}
				return;
			}
		}

		const uint8x16_t rank8 = bc4_rank_q13_neon(px, min_v, &g_bc4_rank8_params[d8]);
		encode_bc4_store(pDst_bytes, max_v, min_v, bc4_pack48_neon(vqtbl1q_u8(lut_tran8, rank8)));
	}

	static BASISD_BC4_NOINLINE void encode_bc4_neon(uint8_t* pDst_bytes, const uint8_t* pPixels, uint32_t stride)
	{
		BASIST_BC4_SIMD_DISPATCH_HOOK();
		static const uint8_t k_tran8[16] = { 1, 7, 6, 5, 4, 3, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0 };

		const uint8x16_t px = bc4_load_16_neon(pPixels, stride);
		const uint32_t min_v = (uint32_t)vminvq_u8(px);
		const uint32_t max_v = (uint32_t)vmaxvq_u8(px);

		if (max_v == min_v)
		{
			pDst_bytes[0] = (uint8_t)max_v;
			pDst_bytes[1] = (uint8_t)min_v;
			memset(pDst_bytes + 2, 0, 6);
			return;
		}

		if ((min_v == 0U) || (max_v == 255U))
		{
			encode_bc4_extremes_neon(pDst_bytes, px, min_v, max_v);
			return;
		}

		const uint8x16_t rank8 = bc4_rank_q13_neon(px, min_v, &g_bc4_rank8_params[max_v - min_v]);
		encode_bc4_store(pDst_bytes, max_v, min_v, bc4_pack48_neon(vqtbl1q_u8(vld1q_u8(k_tran8), rank8)));
	}
