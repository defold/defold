// basisu_deblock_sse41.inl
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
// Bit-exact SSE 4.1 / WASM SIMD128 row kernels for XUASTC LDR / ASTC LDR software deblocking.
// Included ONCE from basisu_deblock.inl inside namespace basist under
// #if BASISD_SUPPORT_XUASTC && BASISD_TRANSCODER_SSE && !BASISD_IS_BIG_ENDIAN.
//
// Pure integer SIMD, zero floating-point, zero integer division, zero slow emulated WASM ops:
//   - Edge 3-tap:   (u + c + d + 1) / 3 == ((u + c + d) * 10923 + 16384) >> 15 == mulhrs(sum, 10923)
//   - Corner 5-tap: (hl + 2*hc + hr + vu + vd + 3) / 6 == ((S * 5462) + 16384) >> 15 == mulhrs(S, 5462)

	static BASISU_FORCE_INLINE __m128i deblock_load16_sse41(const uint8_t* p)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_v128_load(p);
#else
		return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
#endif
	}

	static BASISU_FORCE_INLINE void deblock_store16_sse41(uint8_t* p, __m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		wasm_v128_store(p, (v128_t)v);
#else
		_mm_storeu_si128(reinterpret_cast<__m128i*>(p), v);
#endif
	}

	static BASISU_FORCE_INLINE void deblock_store_lo64_sse41(uint8_t* p, __m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		wasm_v128_store64_lane(p, (v128_t)v, 0);
#else
		// 16-byte aligned local + memcpy: -fsanitize=alignment clean on 32-bit and 64-bit, folds to a single movq.
		alignas(16) uint8_t tmp[16];
		_mm_storel_epi64(reinterpret_cast<__m128i*>(tmp), v);
		memcpy(p, tmp, 8U);
#endif
	}

	static BASISU_FORCE_INLINE void deblock_store_hi64_sse41(uint8_t* p, __m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		wasm_v128_store64_lane(p, (v128_t)v, 1);
#else
		alignas(16) uint8_t tmp[16];
		_mm_store_si128(reinterpret_cast<__m128i*>(tmp), v);
		memcpy(p, tmp + 8U, 8U);
#endif
	}

	static BASISU_FORCE_INLINE __m128i deblock_zext_lo_u8_u16_sse41(__m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_u16x8_extend_low_u8x16((v128_t)v);
#else
		return _mm_cvtepu8_epi16(v);
#endif
	}

	static BASISU_FORCE_INLINE __m128i deblock_zext_hi_u8_u16_sse41(__m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_u16x8_extend_high_u8x16((v128_t)v);
#else
		return _mm_unpackhi_epi8(v, _mm_setzero_si128());
#endif
	}

	static BASISU_FORCE_INLINE __m128i deblock_load_zext2_u8_u16_sse41(const uint8_t* p)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_u16x8_load8x8(p);
#else
		// 16-byte aligned local + memcpy: -fsanitize=alignment clean on 32-bit and 64-bit, folds to pmovzxbw [p].
		alignas(16) uint8_t tmp[16];
		memcpy(tmp, p, 8U);
		return _mm_cvtepu8_epi16(_mm_loadl_epi64(reinterpret_cast<const __m128i*>(tmp)));
#endif
	}

	static BASISU_FORCE_INLINE __m128i deblock_mulhrs_epi16_sse41(__m128i a, __m128i b)
	{
		// Inputs a in [0, 1530], b in {5462, 10923}: product never overflows or hits (-32768 * -32768),
		// so WASM i16x8.q15mulr_sat_s is 100% bit-identical to SSSE3 pmulhrsw and executes in 1 instruction.
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_i16x8_q15mulr_sat((v128_t)a, (v128_t)b);
#else
		return _mm_mulhrs_epi16(a, b);
#endif
	}

	// Filters one horizontal-seam scanline (ly == 0 or ly == fbh - 1) into non-aliasing pDst[0..W*4-1].
	// pRowU, pRowC, pRowD must already be Y-clamped to valid source rows of width W pixels (W * 4 bytes).
	static void deblock_horiz_seam_row_simd(
		const uint8_t* pRowU, const uint8_t* pRowC, const uint8_t* pRowD,
		uint8_t* pDst, uint32_t W, uint32_t fbw)
	{
		BASIST_ASSERT((pDst != pRowU) && (pDst != pRowC) && (pDst != pRowD));
		BASIST_DEBLOCK_ROW_SIMD_DISPATCH_HOOK(0);

		const __m128i k_div3 = _mm_set1_epi16(10923);

		// Pass 1: contiguous vertical 3-tap average across the entire scanline (8 pixels/iter unrolled, wrap-free bounds).
		const uint32_t x_end8 = W & ~7U;
		const uint32_t x_end4 = W & ~3U;
		uint32_t x = 0U;
		for (; x < x_end8; x += 8U)
		{
			const size_t off0 = (size_t)x * 4U;
			const __m128i u0 = deblock_load16_sse41(pRowU + off0);
			const __m128i c0 = deblock_load16_sse41(pRowC + off0);
			const __m128i d0 = deblock_load16_sse41(pRowD + off0);

			const __m128i s0_lo = _mm_add_epi16(_mm_add_epi16(deblock_zext_lo_u8_u16_sse41(u0), deblock_zext_lo_u8_u16_sse41(c0)), deblock_zext_lo_u8_u16_sse41(d0));
			const __m128i s0_hi = _mm_add_epi16(_mm_add_epi16(deblock_zext_hi_u8_u16_sse41(u0), deblock_zext_hi_u8_u16_sse41(c0)), deblock_zext_hi_u8_u16_sse41(d0));
			const __m128i r0 = _mm_packus_epi16(deblock_mulhrs_epi16_sse41(s0_lo, k_div3), deblock_mulhrs_epi16_sse41(s0_hi, k_div3));
			deblock_store16_sse41(pDst + off0, r0);

			const size_t off1 = off0 + 16U;
			const __m128i u1 = deblock_load16_sse41(pRowU + off1);
			const __m128i c1 = deblock_load16_sse41(pRowC + off1);
			const __m128i d1 = deblock_load16_sse41(pRowD + off1);

			const __m128i s1_lo = _mm_add_epi16(_mm_add_epi16(deblock_zext_lo_u8_u16_sse41(u1), deblock_zext_lo_u8_u16_sse41(c1)), deblock_zext_lo_u8_u16_sse41(d1));
			const __m128i s1_hi = _mm_add_epi16(_mm_add_epi16(deblock_zext_hi_u8_u16_sse41(u1), deblock_zext_hi_u8_u16_sse41(c1)), deblock_zext_hi_u8_u16_sse41(d1));
			const __m128i r1 = _mm_packus_epi16(deblock_mulhrs_epi16_sse41(s1_lo, k_div3), deblock_mulhrs_epi16_sse41(s1_hi, k_div3));
			deblock_store16_sse41(pDst + off1, r1);
		}
		for (; x < x_end4; x += 4U)
		{
			const size_t off = (size_t)x * 4U;
			const __m128i u0 = deblock_load16_sse41(pRowU + off);
			const __m128i c0 = deblock_load16_sse41(pRowC + off);
			const __m128i d0 = deblock_load16_sse41(pRowD + off);

			const __m128i s0_lo = _mm_add_epi16(_mm_add_epi16(deblock_zext_lo_u8_u16_sse41(u0), deblock_zext_lo_u8_u16_sse41(c0)), deblock_zext_lo_u8_u16_sse41(d0));
			const __m128i s0_hi = _mm_add_epi16(_mm_add_epi16(deblock_zext_hi_u8_u16_sse41(u0), deblock_zext_hi_u8_u16_sse41(c0)), deblock_zext_hi_u8_u16_sse41(d0));
			const __m128i r0 = _mm_packus_epi16(deblock_mulhrs_epi16_sse41(s0_lo, k_div3), deblock_mulhrs_epi16_sse41(s0_hi, k_div3));
			deblock_store16_sse41(pDst + off, r0);
		}
		for (; x < W; x++)
		{
			const size_t off = (size_t)x * 4U;
			deblock_avg3_scalar_simd(pRowU + off, pRowC + off, pRowD + off, pDst + off);
		}

		// Pass 2: overwrite corner pixels while pRowU/C/D and pDst are hot in L1 cache.
		deblock_corner_clamped_simd(pRowU, pRowC, pRowD, pDst, 0U, W);

		const __m128i k_div6 = _mm_set1_epi16(5462);
		const uint64_t W64 = (uint64_t)W;
		const uint64_t fbw64 = (uint64_t)fbw;
		const uint64_t limit1 = (W64 > 1ULL) ? (W64 - 1ULL) : 0ULL;
		uint64_t x_seam = fbw64;
		for (; x_seam < limit1; x_seam += fbw64)
		{
			const size_t off_m2 = (size_t)(x_seam - 2ULL) * 4U;
			const size_t off_m1 = off_m2 + 4U;
			const __m128i c4 = deblock_load16_sse41(pRowC + off_m2);
			const __m128i hl = deblock_zext_lo_u8_u16_sse41(c4);
			const __m128i hc = deblock_zext_lo_u8_u16_sse41(_mm_srli_si128(c4, 4));
			const __m128i hr = deblock_zext_hi_u8_u16_sse41(c4);
			const __m128i vu = deblock_load_zext2_u8_u16_sse41(pRowU + off_m1);
			const __m128i vd = deblock_load_zext2_u8_u16_sse41(pRowD + off_m1);

			const __m128i sum_h = _mm_add_epi16(_mm_add_epi16(hl, hr), _mm_slli_epi16(hc, 1));
			const __m128i sum = _mm_add_epi16(sum_h, _mm_add_epi16(vu, vd));
			const __m128i res = deblock_mulhrs_epi16_sse41(sum, k_div6);
			const __m128i out = _mm_packus_epi16(res, res);
			deblock_store_lo64_sse41(pDst + off_m1, out);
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
		const __m128i k_div3 = _mm_set1_epi16(10923);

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

			const __m128i a4 = deblock_load16_sse41(pSrc + off0_m2);
			const __m128i b4 = deblock_load16_sse41(pSrc + off1_m2);

			const __m128i a_sum = _mm_add_epi16(
				_mm_add_epi16(deblock_zext_lo_u8_u16_sse41(a4), deblock_zext_lo_u8_u16_sse41(_mm_srli_si128(a4, 4))),
				deblock_zext_hi_u8_u16_sse41(a4));
			const __m128i b_sum = _mm_add_epi16(
				_mm_add_epi16(deblock_zext_lo_u8_u16_sse41(b4), deblock_zext_lo_u8_u16_sse41(_mm_srli_si128(b4, 4))),
				deblock_zext_hi_u8_u16_sse41(b4));

			const __m128i ab_out = _mm_packus_epi16(
				deblock_mulhrs_epi16_sse41(a_sum, k_div3),
				deblock_mulhrs_epi16_sse41(b_sum, k_div3));

			deblock_store_lo64_sse41(pDst + off0_m2 + 4U, ab_out);
			deblock_store_hi64_sse41(pDst + off1_m2 + 4U, ab_out);
		}
		for (; x_seam < limit1; x_seam += fbw64)
		{
			const size_t off_m2 = (size_t)(x_seam - 2ULL) * 4U;
			const __m128i c4 = deblock_load16_sse41(pSrc + off_m2);
			const __m128i sum = _mm_add_epi16(
				_mm_add_epi16(deblock_zext_lo_u8_u16_sse41(c4), deblock_zext_lo_u8_u16_sse41(_mm_srli_si128(c4, 4))),
				deblock_zext_hi_u8_u16_sse41(c4));
			const __m128i res = deblock_mulhrs_epi16_sse41(sum, k_div3);
			const __m128i out = _mm_packus_epi16(res, res);
			deblock_store_lo64_sse41(pDst + off_m2 + 4U, out);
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
