// basisu_deblock_neon.inl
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
// Bit-exact AArch64 NEON row kernels for XUASTC LDR / ASTC LDR software deblocking.
// Included ONCE from basisu_deblock.inl inside namespace basist under
// #if BASISD_SUPPORT_XUASTC && BASISD_TRANSCODER_NEON && !BASISD_IS_BIG_ENDIAN.
//
// 100% standard ACLE AArch64 NEON intrinsics (GCC, Clang, Apple Clang, and MSVC _M_ARM64):
//   - Edge 3-tap:   (u + c + d + 1) / 3 == ((u + c + d) * 10923 + 16384) >> 15 == vqrdmulhq_s16(sum, 10923)
//   - Corner 5-tap: (hl + 2*hc + hr + vu + vd + 3) / 6 == ((S * 5462) + 16384) >> 15 == vqrdmulhq_s16(S, 5462)
//   - Narrowing 2x s16x8 in [0..255] -> u8x16 uses a single vuzp1q_u8 (little-endian guaranteed by BASISD_TRANSCODER_NEON).

	// Filters one horizontal-seam scanline (ly == 0 or ly == fbh - 1) into non-aliasing pDst[0..W*4-1].
	// pRowU, pRowC, pRowD must already be Y-clamped to valid source rows of width W pixels (W * 4 bytes).
	static void deblock_horiz_seam_row_simd(
		const uint8_t* pRowU, const uint8_t* pRowC, const uint8_t* pRowD,
		uint8_t* pDst, uint32_t W, uint32_t fbw)
	{
		BASIST_ASSERT((pDst != pRowU) && (pDst != pRowC) && (pDst != pRowD));
		BASIST_DEBLOCK_ROW_SIMD_DISPATCH_HOOK(0);

		const int16x8_t k_div3 = vdupq_n_s16(10923);

		// Pass 1: contiguous vertical 3-tap average across the entire scanline (8 pixels/iter unrolled, wrap-free bounds).
		const uint32_t x_end8 = W & ~7U;
		const uint32_t x_end4 = W & ~3U;
		uint32_t x = 0U;
		for (; x < x_end8; x += 8U)
		{
			const size_t off0 = (size_t)x * 4U;
			const uint8x16_t u0 = vld1q_u8(pRowU + off0);
			const uint8x16_t c0 = vld1q_u8(pRowC + off0);
			const uint8x16_t d0 = vld1q_u8(pRowD + off0);

			const uint16x8_t s0_lo = vaddw_u8(vaddl_u8(vget_low_u8(u0), vget_low_u8(c0)), vget_low_u8(d0));
			const uint16x8_t s0_hi = vaddw_high_u8(vaddl_high_u8(u0, c0), d0);
			const int16x8_t q0_lo = vqrdmulhq_s16(vreinterpretq_s16_u16(s0_lo), k_div3);
			const int16x8_t q0_hi = vqrdmulhq_s16(vreinterpretq_s16_u16(s0_hi), k_div3);
			vst1q_u8(pDst + off0, vuzp1q_u8(vreinterpretq_u8_s16(q0_lo), vreinterpretq_u8_s16(q0_hi)));

			const size_t off1 = off0 + 16U;
			const uint8x16_t u1 = vld1q_u8(pRowU + off1);
			const uint8x16_t c1 = vld1q_u8(pRowC + off1);
			const uint8x16_t d1 = vld1q_u8(pRowD + off1);

			const uint16x8_t s1_lo = vaddw_u8(vaddl_u8(vget_low_u8(u1), vget_low_u8(c1)), vget_low_u8(d1));
			const uint16x8_t s1_hi = vaddw_high_u8(vaddl_high_u8(u1, c1), d1);
			const int16x8_t q1_lo = vqrdmulhq_s16(vreinterpretq_s16_u16(s1_lo), k_div3);
			const int16x8_t q1_hi = vqrdmulhq_s16(vreinterpretq_s16_u16(s1_hi), k_div3);
			vst1q_u8(pDst + off1, vuzp1q_u8(vreinterpretq_u8_s16(q1_lo), vreinterpretq_u8_s16(q1_hi)));
		}
		for (; x < x_end4; x += 4U)
		{
			const size_t off = (size_t)x * 4U;
			const uint8x16_t u0 = vld1q_u8(pRowU + off);
			const uint8x16_t c0 = vld1q_u8(pRowC + off);
			const uint8x16_t d0 = vld1q_u8(pRowD + off);

			const uint16x8_t s0_lo = vaddw_u8(vaddl_u8(vget_low_u8(u0), vget_low_u8(c0)), vget_low_u8(d0));
			const uint16x8_t s0_hi = vaddw_high_u8(vaddl_high_u8(u0, c0), d0);
			const int16x8_t q0_lo = vqrdmulhq_s16(vreinterpretq_s16_u16(s0_lo), k_div3);
			const int16x8_t q0_hi = vqrdmulhq_s16(vreinterpretq_s16_u16(s0_hi), k_div3);
			vst1q_u8(pDst + off, vuzp1q_u8(vreinterpretq_u8_s16(q0_lo), vreinterpretq_u8_s16(q0_hi)));
		}
		for (; x < W; x++)
		{
			const size_t off = (size_t)x * 4U;
			deblock_avg3_scalar_simd(pRowU + off, pRowC + off, pRowD + off, pDst + off);
		}

		// Pass 2: overwrite corner pixels while pRowU/C/D and pDst are hot in L1 cache.
		deblock_corner_clamped_simd(pRowU, pRowC, pRowD, pDst, 0U, W);

		const int16x8_t k_div6 = vdupq_n_s16(5462);
		const uint64_t W64 = (uint64_t)W;
		const uint64_t fbw64 = (uint64_t)fbw;
		const uint64_t limit1 = (W64 > 1ULL) ? (W64 - 1ULL) : 0ULL;
		uint64_t x_seam = fbw64;
		for (; x_seam < limit1; x_seam += fbw64)
		{
			const size_t off_m2 = (size_t)(x_seam - 2ULL) * 4U;
			const size_t off_m1 = off_m2 + 4U;

			const uint8x16_t c4 = vld1q_u8(pRowC + off_m2);
			const uint8x8_t hl = vget_low_u8(c4);
			const uint8x8_t hc = vget_low_u8(vextq_u8(c4, c4, 4));
			const uint8x8_t hr = vget_high_u8(c4);
			const uint8x8_t vu = vld1_u8(pRowU + off_m1);
			const uint8x8_t vd = vld1_u8(pRowD + off_m1);

			const uint16x8_t sum_h = vaddq_u16(vaddl_u8(hl, hr), vshll_n_u8(hc, 1));
			const uint16x8_t sum_v = vaddl_u8(vu, vd);
			const uint16x8_t sum = vaddq_u16(sum_h, sum_v);
			const int16x8_t res = vqrdmulhq_s16(vreinterpretq_s16_u16(sum), k_div6);
			vst1_u8(pDst + off_m1, vmovn_u16(vreinterpretq_u16_s16(res)));
		}

		if (x_seam == W64 - 1ULL)
		{
			deblock_corner_clamped_simd(pRowU, pRowC, pRowD, pDst, (uint32_t)(x_seam - 1ULL), W);
			deblock_corner_clamped_simd(pRowU, pRowC, pRowD, pDst, (uint32_t)x_seam, W);
		}
		else if (x_seam == W64)
		{
			deblock_corner_clamped_simd(pRowU, pRowC, pRowD, pDst, W - 1U, W);
		}
	}

	// Patches vertical-seam pixels (x = 0, (k*fbw - 1, k*fbw), and W - 1 if W % fbw == 0) on an interior scanline.
	// Safe both when pSrc == pDst (in-place, zero interior pixel writes) and when pSrc != pDst (after memcpy).
	static void deblock_vert_seams_row_simd(const uint8_t* pSrc, uint8_t* pDst, uint32_t W, uint32_t fbw)
	{
		BASIST_DEBLOCK_ROW_SIMD_DISPATCH_HOOK(1);
		const int16x8_t k_div3 = vdupq_n_s16(10923);

		// Leftmost column x = 0 (since fbw >= 3, subsequent seams never read pixel 0).
		{
			const uint8_t c0[4] = { pSrc[0], pSrc[1], pSrc[2], pSrc[3] };
			const size_t off1 = (W > 1U) ? 4U : 0U;
			const uint8_t c1[4] = { pSrc[off1 + 0], pSrc[off1 + 1], pSrc[off1 + 2], pSrc[off1 + 3] };
			deblock_avg3_scalar_simd(c0, c0, c1, pDst);
		}

		// Interior vertical seam pairs (x_seam - 1, x_seam), 2 pixels (8 channels) per SIMD op, unrolled 2x (wrap-free 64-bit counters).
		const uint64_t W64 = (uint64_t)W;
		const uint64_t fbw64 = (uint64_t)fbw;
		const uint64_t limit1 = (W64 > 1ULL) ? (W64 - 1ULL) : 0ULL;
		const uint64_t limit2 = (limit1 > fbw64) ? (limit1 - fbw64) : 0ULL;
		const uint64_t fbw2 = fbw64 * 2ULL;
		uint64_t x_seam = fbw64;
		for (; x_seam < limit2; x_seam += fbw2)
		{
			const uint64_t x1 = x_seam + fbw64;
			const size_t off0_m2 = (size_t)(x_seam - 2ULL) * 4U;
			const size_t off1_m2 = (size_t)(x1 - 2ULL) * 4U;

			const uint8x16_t a4 = vld1q_u8(pSrc + off0_m2);
			const uint8x16_t b4 = vld1q_u8(pSrc + off1_m2);

			const uint8x8_t a_mid = vget_low_u8(vextq_u8(a4, a4, 4));
			const uint8x8_t b_mid = vget_low_u8(vextq_u8(b4, b4, 4));

			const uint16x8_t a_sum = vaddw_u8(vaddl_u8(vget_low_u8(a4), a_mid), vget_high_u8(a4));
			const uint16x8_t b_sum = vaddw_u8(vaddl_u8(vget_low_u8(b4), b_mid), vget_high_u8(b4));

			const int16x8_t a_res = vqrdmulhq_s16(vreinterpretq_s16_u16(a_sum), k_div3);
			const int16x8_t b_res = vqrdmulhq_s16(vreinterpretq_s16_u16(b_sum), k_div3);

			const uint8x16_t ab_out = vuzp1q_u8(vreinterpretq_u8_s16(a_res), vreinterpretq_u8_s16(b_res));
			vst1_u8(pDst + off0_m2 + 4U, vget_low_u8(ab_out));
			vst1_u8(pDst + off1_m2 + 4U, vget_high_u8(ab_out));
		}
		for (; x_seam < limit1; x_seam += fbw64)
		{
			const size_t off_m2 = (size_t)(x_seam - 2ULL) * 4U;
			const uint8x16_t c4 = vld1q_u8(pSrc + off_m2);
			const uint8x8_t c_mid = vget_low_u8(vextq_u8(c4, c4, 4));
			const uint16x8_t sum = vaddw_u8(vaddl_u8(vget_low_u8(c4), c_mid), vget_high_u8(c4));
			const int16x8_t res = vqrdmulhq_s16(vreinterpretq_s16_u16(sum), k_div3);
			vst1_u8(pDst + off_m2 + 4U, vmovn_u16(vreinterpretq_u16_s16(res)));
		}

		// Tail seam at W - 1 (copy inputs to locals before writing so pSrc == pDst stays alias-safe).
		if (x_seam == W64 - 1ULL)
		{
			const size_t off_m2 = (size_t)(x_seam - 2ULL) * 4U;
			const uint8_t p0[4] = { pSrc[off_m2 + 0], pSrc[off_m2 + 1], pSrc[off_m2 + 2], pSrc[off_m2 + 3] };
			const uint8_t p1[4] = { pSrc[off_m2 + 4], pSrc[off_m2 + 5], pSrc[off_m2 + 6], pSrc[off_m2 + 7] };
			const uint8_t p2[4] = { pSrc[off_m2 + 8], pSrc[off_m2 + 9], pSrc[off_m2 + 10], pSrc[off_m2 + 11] };
			deblock_avg3_scalar_simd(p0, p1, p2, pDst + off_m2 + 4U);
			deblock_avg3_scalar_simd(p1, p2, p2, pDst + off_m2 + 8U);
		}
		else if (x_seam == W64)
		{
			const size_t off_m2 = (size_t)(W - 2U) * 4U;
			const uint8_t p0[4] = { pSrc[off_m2 + 0], pSrc[off_m2 + 1], pSrc[off_m2 + 2], pSrc[off_m2 + 3] };
			const uint8_t p1[4] = { pSrc[off_m2 + 4], pSrc[off_m2 + 5], pSrc[off_m2 + 6], pSrc[off_m2 + 7] };
			deblock_avg3_scalar_simd(p0, p1, p1, pDst + off_m2 + 4U);
		}
	}
