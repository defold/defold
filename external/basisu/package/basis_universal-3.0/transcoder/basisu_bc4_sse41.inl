// basisu_bc4_sse41.inl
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
// Bit-exact SSE 4.1 / WASM SIMD128 kernels for encode_bc4() (included inside namespace basist
// under #if BASISD_TRANSCODER_SSE, dispatched at runtime via g_transcoder_use_simd).
// Uses Q13 direct reciprocal/bias rank LUTs (g_bc4_rank{8,6}_params) and Q8 SIMD palettes:
// pure integer SIMD, zero floating-point, zero i32.div_u in WASM, zero WASM #ifdef divergence.

	static BASISU_FORCE_INLINE __m128i bc4_load_16_sse41(const uint8_t* pPixels, uint32_t stride)
	{
		if (stride == 4U)
		{
			// Safe in-bounds loads strictly within pPixels[0..60] (never overreads past &px[15].a).
			const __m128i shuf0 = _mm_setr_epi8(0, 4, 8, 12, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
			const __m128i shuf3 = _mm_setr_epi8(3, 7, 11, 15, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);
			const __m128i t0 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + 0)), shuf0);
			const __m128i t1 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + 16)), shuf0);
			const __m128i t2 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + 32)), shuf0);
			const __m128i t3 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels + 45)), shuf3);
			return _mm_unpacklo_epi64(_mm_unpacklo_epi32(t0, t1), _mm_unpacklo_epi32(t2, t3));
		}
		if (stride == 1U)
		{
			return _mm_loadu_si128(reinterpret_cast<const __m128i*>(pPixels));
		}
		uint8_t tmp[16];
		for (uint32_t i = 0; i < 16U; i++)
			tmp[i] = pPixels[(size_t)i * (size_t)stride];
		return _mm_loadu_si128(reinterpret_cast<const __m128i*>(tmp));
	}

	static BASISU_FORCE_INLINE void bc4_minmax_u8_sse41(__m128i v, uint32_t& out_min, uint32_t& out_max)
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

	// Multiply-free 48-bit BC4 selector packer: takes 16 lanes in [0..7] -> packed 48-bit integer.
	static BASISU_FORCE_INLINE uint64_t bc4_pack48_sse41(__m128i vsel)
	{
		const __m128i p16 = _mm_or_si128(_mm_and_si128(vsel, _mm_set1_epi16(0x0007)), _mm_srli_epi16(vsel, 5));
		const __m128i p32 = _mm_or_si128(_mm_and_si128(p16, _mm_set1_epi32(0x0000003F)), _mm_srli_epi32(p16, 10));
		const __m128i p64 = _mm_or_si128(p32, _mm_srli_epi64(p32, 20));
		const uint32_t lo24 = (uint32_t)_mm_cvtsi128_si32(p64);
		const uint32_t hi24 = (uint32_t)_mm_extract_epi32(p64, 2);
		return (uint64_t)lo24 | ((uint64_t)hi24 << 24U);
	}

	// Exact Q13 direct rank LUT evaluator:
	// params = (uint32_t(bias) << 16) | mult, indexed by delta in [1..255].
	// Computes rank = min(65535, (px - min_v) * mult + bias) >> 13 across all 16 lanes.
	// For Mode 6, lanes with px in {0, 255} may wrap in unsigned byte subtraction and are overwritten by is0/is255.
	static BASISU_FORCE_INLINE __m128i bc4_rank_q13_sse41(__m128i px, uint32_t min_v, uint32_t params)
	{
		const __m128i d = _mm_sub_epi8(px, _mm_set1_epi8((char)min_v));
		const __m128i mb = _mm_cvtsi32_si128((int)params);
		const __m128i m = _mm_shuffle_epi8(mb, _mm_setr_epi8(0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 1));
		const __m128i b = _mm_shuffle_epi8(mb, _mm_setr_epi8(2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3, 2, 3));
		const __m128i lo = _mm_cvtepu8_epi16(d);
		const __m128i hi = _mm_unpackhi_epi8(d, _mm_setzero_si128());
		const __m128i qlo = _mm_srli_epi16(_mm_adds_epu16(_mm_mullo_epi16(lo, m), b), 13);
		const __m128i qhi = _mm_srli_epi16(_mm_adds_epu16(_mm_mullo_epi16(hi, m), b), 13);
		return _mm_packus_epi16(qlo, qhi);
	}

	// Exact Q8 rank-ordered 8-value palette: min_v + floor(k * delta / 7) for k=0..7.
	static BASISU_FORCE_INLINE __m128i bc4_palette8_q8_sse41(uint32_t min_v, uint32_t scale8)
	{
		const __m128i k = _mm_setr_epi16(0, 2, 4, 6, 8, 10, 12, 14);
		const __m128i n = _mm_mullo_epi16(k, _mm_set1_epi16((short)scale8));
		const __m128i q = _mm_srli_epi16(n, 8);
		return _mm_packus_epi16(_mm_add_epi16(q, _mm_set1_epi16((short)min_v)), _mm_setzero_si128());
	}

	// Exact Q8 rank-ordered 6-value palette: min_int + floor(k * d6 / 5) for k=0..5, lane 6 = 0, lane 7 = 255.
	static BASISU_FORCE_INLINE __m128i bc4_palette6_q8_sse41(uint32_t min_int, uint32_t scale6)
	{
		const __m128i k = _mm_setr_epi16(0, 2, 4, 6, 8, 10, 0, 0);
		const __m128i n = _mm_mullo_epi16(k, _mm_set1_epi16((short)scale6));
		const __m128i q = _mm_srli_epi16(n, 8);
		const __m128i vals = _mm_add_epi16(q, _mm_set1_epi16((short)min_int));
		const __m128i ext = _mm_setr_epi16(0, 0, 0, 0, 0, 0, 0, 255);
		return _mm_packus_epi16(_mm_blend_epi16(vals, ext, 0xC0), _mm_setzero_si128());
	}

	// Exact 32-bit SSE between two uint8x16 vectors.
	static BASISU_FORCE_INLINE uint32_t bc4_sse_u8_sse41(__m128i a, __m128i b)
	{
		const __m128i ad = _mm_sub_epi8(_mm_max_epu8(a, b), _mm_min_epu8(a, b));
		const __m128i zero = _mm_setzero_si128();
		const __m128i lo = _mm_unpacklo_epi8(ad, zero);
		const __m128i hi = _mm_unpackhi_epi8(ad, zero);
		const __m128i sum4 = _mm_add_epi32(_mm_madd_epi16(lo, lo), _mm_madd_epi16(hi, hi));
		const __m128i s = _mm_add_epi32(sum4, _mm_unpackhi_epi64(sum4, sum4));
		return (uint32_t)_mm_cvtsi128_si32(_mm_add_epi32(s, _mm_shuffle_epi32(s, _MM_SHUFFLE(1, 1, 1, 1))));
	}

	static BASISD_BC4_NOINLINE void encode_bc4_extremes_sse41(
		uint8_t* pDst_bytes, __m128i px, uint32_t min_v, uint32_t max_v)
	{
		BASIST_ASSERT((max_v > min_v) && (max_v <= 255U));
		const __m128i zero = _mm_setzero_si128();
		const __m128i allff = _mm_set1_epi8(-1);
		const __m128i is0 = _mm_cmpeq_epi8(px, zero);
		const __m128i is255 = _mm_cmpeq_epi8(px, allff);

		// Compute interior min/max excluding 0 and 255.
		__m128i mn = _mm_or_si128(px, is0);
		__m128i mx = _mm_andnot_si128(is255, px);
		mn = _mm_min_epu8(mn, _mm_srli_si128(mn, 8)); mx = _mm_max_epu8(mx, _mm_srli_si128(mx, 8));
		mn = _mm_min_epu8(mn, _mm_srli_si128(mn, 4)); mx = _mm_max_epu8(mx, _mm_srli_si128(mx, 4));
		mn = _mm_min_epu8(mn, _mm_srli_si128(mn, 2)); mx = _mm_max_epu8(mx, _mm_srli_si128(mx, 2));
		mn = _mm_min_epu8(mn, _mm_srli_si128(mn, 1)); mx = _mm_max_epu8(mx, _mm_srli_si128(mx, 1));
		const uint32_t min_int = (uint32_t)_mm_cvtsi128_si32(mn) & 0xFFU;
		const uint32_t max_int = (uint32_t)_mm_cvtsi128_si32(mx) & 0xFFU;

		const __m128i lut_tran8 = _mm_setr_epi8(1, 7, 6, 5, 4, 3, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0);
		const uint32_t d8 = max_v - min_v;

		if (min_int <= max_int)
		{
			if (min_int == max_int)
			{
				// Lossless 6-value mode for {0, val_int, 255}: p==0 -> 6, p==255 -> 7, interior -> 0.
				const __m128i vsel = _mm_or_si128(_mm_and_si128(is0, _mm_set1_epi8(6)), _mm_and_si128(is255, _mm_set1_epi8(7)));
				encode_bc4_store(pDst_bytes, min_int, min_int, bc4_pack48_sse41(vsel));
				return;
			}

			if ((max_int - min_int) * 7U < d8 * 6U)
			{
				// Evaluate exact 8-value SSE.
				const __m128i rank8 = bc4_rank_q13_sse41(px, min_v, g_bc4_rank8_params[d8]);
				const __m128i v8_tab = bc4_palette8_q8_sse41(min_v, bc4_scale8_q8(d8));
				const uint32_t sse8 = bc4_sse_u8_sse41(px, _mm_shuffle_epi8(v8_tab, rank8));
				if (sse8 == 0U)
				{
					encode_bc4_store(pDst_bytes, max_v, min_v, bc4_pack48_sse41(_mm_shuffle_epi8(lut_tran8, rank8)));
					return;
				}

				// Evaluate exact 6-value SSE (min_int < max_int guaranteed here -> d6 in [1..253]).
				const uint32_t d6 = max_int - min_int;
				__m128i rank6 = bc4_rank_q13_sse41(px, min_int, g_bc4_rank6_params[d6]);

				// Override p==0 -> 6, p==255 -> 7 (mutually exclusive masks).
				const __m128i ext_mask = _mm_or_si128(is0, is255);
				const __m128i ext_val = _mm_or_si128(_mm_and_si128(is0, _mm_set1_epi8(6)), _mm_and_si128(is255, _mm_set1_epi8(7)));
				rank6 = _mm_or_si128(_mm_andnot_si128(ext_mask, rank6), ext_val);

				const __m128i v6_tab = bc4_palette6_q8_sse41(min_int, bc4_scale6_q8(d6));
				const uint32_t sse6 = bc4_sse_u8_sse41(px, _mm_shuffle_epi8(v6_tab, rank6));

				if (sse6 < sse8)
				{
					const __m128i lut_tran6 = _mm_setr_epi8(0, 2, 3, 4, 5, 1, 6, 7, 0, 0, 0, 0, 0, 0, 0, 0);
					encode_bc4_store(pDst_bytes, min_int, max_int, bc4_pack48_sse41(_mm_shuffle_epi8(lut_tran6, rank6)));
				}
				else
				{
					encode_bc4_store(pDst_bytes, max_v, min_v, bc4_pack48_sse41(_mm_shuffle_epi8(lut_tran8, rank8)));
				}
				return;
			}
		}

		const __m128i rank8 = bc4_rank_q13_sse41(px, min_v, g_bc4_rank8_params[d8]);
		encode_bc4_store(pDst_bytes, max_v, min_v, bc4_pack48_sse41(_mm_shuffle_epi8(lut_tran8, rank8)));
	}

	static BASISD_BC4_NOINLINE void encode_bc4_sse41(uint8_t* pDst_bytes, const uint8_t* pPixels, uint32_t stride)
	{
		BASIST_BC4_SIMD_DISPATCH_HOOK();
		const __m128i px = bc4_load_16_sse41(pPixels, stride);

		uint32_t min_v, max_v;
		bc4_minmax_u8_sse41(px, min_v, max_v);

		if (max_v == min_v)
		{
			pDst_bytes[0] = (uint8_t)max_v;
			pDst_bytes[1] = (uint8_t)min_v;
			memset(pDst_bytes + 2, 0, 6);
			return;
		}

		if ((min_v == 0U) || (max_v == 255U))
		{
			encode_bc4_extremes_sse41(pDst_bytes, px, min_v, max_v);
			return;
		}

		const __m128i lut_tran8 = _mm_setr_epi8(1, 7, 6, 5, 4, 3, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0);
		const __m128i rank8 = bc4_rank_q13_sse41(px, min_v, g_bc4_rank8_params[max_v - min_v]);
		encode_bc4_store(pDst_bytes, max_v, min_v, bc4_pack48_sse41(_mm_shuffle_epi8(lut_tran8, rank8)));
	}
