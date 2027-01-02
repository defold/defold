// basisu_astc_dec_sse41.inl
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
// Bit-exact SSE 4.1 / WASM SIMD128 kernels for XUASTC LDR weight dequantization,
// bilinear weight-grid upsampling, and block decoding.
// Included inside namespace basist under #if BASISD_SUPPORT_XUASTC && BASISD_TRANSCODER_SSE,
// dispatched at runtime via get_astc_dec_simd_backend().
// Pure integer SIMD; transcoder/basisu_astc_helpers.h stays untouched as the scalar reference.

	static BASISU_FORCE_INLINE __m128i astc_dec_swizzle_u8_sse41(__m128i tab, __m128i idx)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_i8x16_swizzle((v128_t)tab, (v128_t)idx);
#else
		return _mm_shuffle_epi8(tab, idx);
#endif
	}

	static BASISU_FORCE_INLINE __m128i astc_dec_zext_lo_u8_u16_sse41(__m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_u16x8_extend_low_u8x16((v128_t)v);
#else
		return _mm_cvtepu8_epi16(v);
#endif
	}

	static BASISU_FORCE_INLINE __m128i astc_dec_zext_hi_u8_u16_sse41(__m128i v)
	{
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_u16x8_extend_high_u8x16((v128_t)v);
#else
		return _mm_unpackhi_epi8(v, _mm_setzero_si128());
#endif
	}

	static BASISU_FORCE_INLINE __m128i astc_dec_dequant_vec_sse41(__m128i idx, __m128i tab0, __m128i tab1, bool two_tab)
	{
		if (!two_tab)
			return astc_dec_swizzle_u8_sse41(tab0, idx);

#if BASISD_TRANSCODER_WASM_SIMD
		const v128_t vidx = (v128_t)idx;
		const v128_t lo = wasm_i8x16_swizzle((v128_t)tab0, vidx);
		const v128_t hi = wasm_i8x16_swizzle((v128_t)tab1, wasm_i8x16_sub(vidx, wasm_i8x16_splat(16)));
		return (__m128i)wasm_v128_or(lo, hi);
#else
		const __m128i v16 = _mm_set1_epi8(16);
		const __m128i v15 = _mm_set1_epi8(15);
		const __m128i lo = _mm_shuffle_epi8(tab0, idx);
		const __m128i hi = _mm_shuffle_epi8(tab1, _mm_sub_epi8(idx, v16));
		return _mm_blendv_epi8(lo, hi, _mm_cmpgt_epi8(idx, v15));
#endif
	}

	// Exact-width row store (0-byte over-write, UBSan alignment-safe).
	static BASISU_FORCE_INLINE void astc_dec_store_row_u8_sse41(uint8_t* pDst, __m128i v, uint32_t width)
	{
		BASIST_ASSERT((width >= 1U) && (width <= 16U));
		alignas(16) uint8_t tmp[16];
		_mm_storeu_si128(reinterpret_cast<__m128i*>(tmp), v);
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
	static BASISU_FORCE_INLINE void astc_dec_dequant_weights_sse41(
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
		const __m128i tab0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(g_astc_dec_weight_dequant[weight_ise_range]));
		const __m128i tab1 = two_tab ? _mm_loadu_si128(reinterpret_cast<const __m128i*>(g_astc_dec_weight_dequant[weight_ise_range] + 16)) : _mm_setzero_si128();
		const __m128i zero = _mm_setzero_si128();

		if (!dual_plane)
		{
			uint32_t i = 0;
			for (; i < num_grid_weights; i += 16U)
			{
				const __m128i idx = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeights + i));
				const __m128i dq = astc_dec_dequant_vec_sse41(idx, tab0, tab1, two_tab);
				_mm_storeu_si128(reinterpret_cast<__m128i*>(pDeq0 + i), dq);
			}
			_mm_storeu_si128(reinterpret_cast<__m128i*>(pDeq0 + i), zero);
		}
		else
		{
			const uint32_t total_vals = num_grid_weights * 2U;
			const __m128i mask_lo = _mm_set1_epi16(0x00FF);
			uint32_t in_off = 0, out_off = 0;
			for (; in_off < total_vals; in_off += 32U, out_off += 16U)
			{
				const __m128i d0 = astc_dec_dequant_vec_sse41(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeights + in_off)), tab0, tab1, two_tab);
				const __m128i d1 = (in_off + 16U < total_vals)
					? astc_dec_dequant_vec_sse41(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeights + in_off + 16U)), tab0, tab1, two_tab)
					: zero;

				const __m128i p0 = _mm_packus_epi16(_mm_and_si128(d0, mask_lo), _mm_and_si128(d1, mask_lo));
				const __m128i p1 = _mm_packus_epi16(_mm_srli_epi16(d0, 8), _mm_srli_epi16(d1, 8));
				_mm_storeu_si128(reinterpret_cast<__m128i*>(pDeq0 + out_off), p0);
				_mm_storeu_si128(reinterpret_cast<__m128i*>(pDeq1 + out_off), p1);
			}
			_mm_storeu_si128(reinterpret_cast<__m128i*>(pDeq0 + out_off), zero);
			_mm_storeu_si128(reinterpret_cast<__m128i*>(pDeq1 + out_off), zero);
		}
	}

	// Kernel 2: Row-at-a-time branchless 4-tap bilinear weight-grid upsampling (SSE 4.1 / WASM SIMD128).
	// Precondition: pSrc0 (and pSrc1 if pDst1 != nullptr) must have >= 16 readable initialized bytes starting at (wy - 1) * wx.
	// Writes exact bx * by bytes to pDst0 (and pDst1 if non-null).
	static BASISU_FORCE_INLINE void astc_dec_upsample_weights_sse41(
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

		const __m128i vjX  = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ux.m_j));
		const __m128i vjX1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ux.m_j1));
		const __m128i vfX  = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ux.m_f));

		const __m128i vfX_lo = astc_dec_zext_lo_u8_u16_sse41(vfX);
		const __m128i vfX_hi = (bx > 8U) ? astc_dec_zext_hi_u8_u16_sse41(vfX) : _mm_setzero_si128();
		const __m128i v8  = _mm_set1_epi16(8);
		const __m128i v16 = _mm_set1_epi16(16);
		const __m128i zero = _mm_setzero_si128();

		for (uint32_t y = 0; y < by; y++)
		{
			const uint32_t jY = uy.m_j[y];
			const uint32_t fY = uy.m_f[y];
			const uint32_t row0_off = jY * wx;

			if (fY == 0U)
			{
				// 2-tap horizontal fast path: w01 = fX, w00 = 16 - fX.
				const __m128i w01_lo = vfX_lo;
				const __m128i w00_lo = _mm_sub_epi16(v16, vfX_lo);
				const __m128i w01_hi = vfX_hi;
				const __m128i w00_hi = (bx > 8U) ? _mm_sub_epi16(v16, vfX_hi) : zero;

				{
					const __m128i r0  = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pSrc0 + row0_off));
					const __m128i s00 = astc_dec_swizzle_u8_sse41(r0, vjX);
					const __m128i s01 = astc_dec_swizzle_u8_sse41(r0, vjX1);

					const __m128i acc_lo = _mm_add_epi16(
						_mm_add_epi16(v8, _mm_mullo_epi16(astc_dec_zext_lo_u8_u16_sse41(s00), w00_lo)),
						_mm_mullo_epi16(astc_dec_zext_lo_u8_u16_sse41(s01), w01_lo));
					const __m128i res_lo = _mm_srli_epi16(acc_lo, 4);
					__m128i res_hi = zero;
					if (bx > 8U)
					{
						const __m128i acc_hi = _mm_add_epi16(
							_mm_add_epi16(v8, _mm_mullo_epi16(astc_dec_zext_hi_u8_u16_sse41(s00), w00_hi)),
							_mm_mullo_epi16(astc_dec_zext_hi_u8_u16_sse41(s01), w01_hi));
						res_hi = _mm_srli_epi16(acc_hi, 4);
					}
					astc_dec_store_row_u8_sse41(pDst0 + y * bx, _mm_packus_epi16(res_lo, res_hi), bx);
				}

				if (pDst1)
				{
					const __m128i r0  = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pSrc1 + row0_off));
					const __m128i s00 = astc_dec_swizzle_u8_sse41(r0, vjX);
					const __m128i s01 = astc_dec_swizzle_u8_sse41(r0, vjX1);

					const __m128i acc_lo = _mm_add_epi16(
						_mm_add_epi16(v8, _mm_mullo_epi16(astc_dec_zext_lo_u8_u16_sse41(s00), w00_lo)),
						_mm_mullo_epi16(astc_dec_zext_lo_u8_u16_sse41(s01), w01_lo));
					const __m128i res_lo = _mm_srli_epi16(acc_lo, 4);
					__m128i res_hi = zero;
					if (bx > 8U)
					{
						const __m128i acc_hi = _mm_add_epi16(
							_mm_add_epi16(v8, _mm_mullo_epi16(astc_dec_zext_hi_u8_u16_sse41(s00), w00_hi)),
							_mm_mullo_epi16(astc_dec_zext_hi_u8_u16_sse41(s01), w01_hi));
						res_hi = _mm_srli_epi16(acc_hi, 4);
					}
					astc_dec_store_row_u8_sse41(pDst1 + y * bx, _mm_packus_epi16(res_lo, res_hi), bx);
				}
			}
			else
			{
				const uint32_t row1_off = uy.m_j1[y] * wx;
				const __m128i vfY = _mm_set1_epi16((short)fY);

				const __m128i w11_lo = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(vfX_lo, vfY), v8), 4);
				const __m128i w10_lo = _mm_sub_epi16(vfY, w11_lo);
				const __m128i w01_lo = _mm_sub_epi16(vfX_lo, w11_lo);
				const __m128i w00_lo = _mm_sub_epi16(v16, _mm_add_epi16(w01_lo, vfY));

				__m128i w11_hi = zero, w10_hi = zero, w01_hi = zero, w00_hi = zero;
				if (bx > 8U)
				{
					w11_hi = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(vfX_hi, vfY), v8), 4);
					w10_hi = _mm_sub_epi16(vfY, w11_hi);
					w01_hi = _mm_sub_epi16(vfX_hi, w11_hi);
					w00_hi = _mm_sub_epi16(v16, _mm_add_epi16(w01_hi, vfY));
				}

				{
					const __m128i r0  = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pSrc0 + row0_off));
					const __m128i r1  = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pSrc0 + row1_off));
					const __m128i s00 = astc_dec_swizzle_u8_sse41(r0, vjX);
					const __m128i s01 = astc_dec_swizzle_u8_sse41(r0, vjX1);
					const __m128i s10 = astc_dec_swizzle_u8_sse41(r1, vjX);
					const __m128i s11 = astc_dec_swizzle_u8_sse41(r1, vjX1);

					const __m128i acc_lo = _mm_add_epi16(
						_mm_add_epi16(
							_mm_add_epi16(v8, _mm_mullo_epi16(astc_dec_zext_lo_u8_u16_sse41(s00), w00_lo)),
							_mm_mullo_epi16(astc_dec_zext_lo_u8_u16_sse41(s01), w01_lo)),
						_mm_add_epi16(
							_mm_mullo_epi16(astc_dec_zext_lo_u8_u16_sse41(s10), w10_lo),
							_mm_mullo_epi16(astc_dec_zext_lo_u8_u16_sse41(s11), w11_lo)));
					const __m128i res_lo = _mm_srli_epi16(acc_lo, 4);
					__m128i res_hi = zero;
					if (bx > 8U)
					{
						const __m128i acc_hi = _mm_add_epi16(
							_mm_add_epi16(
								_mm_add_epi16(v8, _mm_mullo_epi16(astc_dec_zext_hi_u8_u16_sse41(s00), w00_hi)),
								_mm_mullo_epi16(astc_dec_zext_hi_u8_u16_sse41(s01), w01_hi)),
							_mm_add_epi16(
								_mm_mullo_epi16(astc_dec_zext_hi_u8_u16_sse41(s10), w10_hi),
								_mm_mullo_epi16(astc_dec_zext_hi_u8_u16_sse41(s11), w11_hi)));
						res_hi = _mm_srli_epi16(acc_hi, 4);
					}
					astc_dec_store_row_u8_sse41(pDst0 + y * bx, _mm_packus_epi16(res_lo, res_hi), bx);
				}

				if (pDst1)
				{
					const __m128i r0  = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pSrc1 + row0_off));
					const __m128i r1  = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pSrc1 + row1_off));
					const __m128i s00 = astc_dec_swizzle_u8_sse41(r0, vjX);
					const __m128i s01 = astc_dec_swizzle_u8_sse41(r0, vjX1);
					const __m128i s10 = astc_dec_swizzle_u8_sse41(r1, vjX);
					const __m128i s11 = astc_dec_swizzle_u8_sse41(r1, vjX1);

					const __m128i acc_lo = _mm_add_epi16(
						_mm_add_epi16(
							_mm_add_epi16(v8, _mm_mullo_epi16(astc_dec_zext_lo_u8_u16_sse41(s00), w00_lo)),
							_mm_mullo_epi16(astc_dec_zext_lo_u8_u16_sse41(s01), w01_lo)),
						_mm_add_epi16(
							_mm_mullo_epi16(astc_dec_zext_lo_u8_u16_sse41(s10), w10_lo),
							_mm_mullo_epi16(astc_dec_zext_lo_u8_u16_sse41(s11), w11_lo)));
					const __m128i res_lo = _mm_srli_epi16(acc_lo, 4);
					__m128i res_hi = zero;
					if (bx > 8U)
					{
						const __m128i acc_hi = _mm_add_epi16(
							_mm_add_epi16(
								_mm_add_epi16(v8, _mm_mullo_epi16(astc_dec_zext_hi_u8_u16_sse41(s00), w00_hi)),
								_mm_mullo_epi16(astc_dec_zext_hi_u8_u16_sse41(s01), w01_hi)),
							_mm_add_epi16(
								_mm_mullo_epi16(astc_dec_zext_hi_u8_u16_sse41(s10), w10_hi),
								_mm_mullo_epi16(astc_dec_zext_hi_u8_u16_sse41(s11), w11_hi)));
						res_hi = _mm_srli_epi16(acc_hi, 4);
					}
					astc_dec_store_row_u8_sse41(pDst1 + y * bx, _mm_packus_epi16(res_lo, res_hi), bx);
				}
			}
		}
	}

	// Standalone NOINLINE entry point for astc_dec_upsample_weight_grid (isolates SSE4.1 insns from runtime dispatch & pads tight caller pSrc).
	static BASISD_ASTC_DEC_NOINLINE void astc_dec_upsample_weight_grid_sse41(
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
		astc_dec_upsample_weights_sse41(bx, by, wx, wy, src_pad0, pDst0, pDst1 ? src_pad1 : nullptr, pDst1);
	}

	// Standalone entry point: dequantize + upsample single-plane weights safely (P0-A: always dequants into stack deq[kASTCDecDeqBufSize] first).
	static BASISD_ASTC_DEC_NOINLINE void astc_dec_dequant_and_upsample_single_plane_sse41(
		const astc_helpers::log_astc_block& log_blk,
		uint8_t* pDst_weights,
		uint32_t block_width,
		uint32_t block_height)
	{
		BASIST_ASTC_DEC_SIMD_DISPATCH_HOOK(cASTCDecKernelDequantUpsample1P);
		alignas(16) uint8_t deq[kASTCDecDeqBufSize];
		const uint32_t gw = log_blk.m_grid_width;
		const uint32_t gh = log_blk.m_grid_height;
		astc_dec_dequant_weights_sse41(log_blk.m_weights, gw * gh, log_blk.m_weight_ise_range, false, deq, nullptr);

		if ((gw < block_width) || (gh < block_height))
		{
			astc_dec_upsample_weights_sse41(block_width, block_height, gw, gh, deq, pDst_weights, nullptr, nullptr);
		}
		else
		{
			memcpy(pDst_weights, deq, block_width * block_height);
		}
	}

	// SoA 4x16 -> AoS 16xRGBA8 store (64 bytes, unaligned-safe).
	static BASISU_FORCE_INLINE void astc_dec_store_rgba16_sse41(uint8_t* pDst, __m128i r, __m128i g, __m128i b, __m128i a)
	{
		const __m128i rg_lo = _mm_unpacklo_epi8(r, g);
		const __m128i rg_hi = _mm_unpackhi_epi8(r, g);
		const __m128i ba_lo = _mm_unpacklo_epi8(b, a);
		const __m128i ba_hi = _mm_unpackhi_epi8(b, a);

		_mm_storeu_si128(reinterpret_cast<__m128i*>(pDst + 0),  _mm_unpacklo_epi16(rg_lo, ba_lo));
		_mm_storeu_si128(reinterpret_cast<__m128i*>(pDst + 16), _mm_unpackhi_epi16(rg_lo, ba_lo));
		_mm_storeu_si128(reinterpret_cast<__m128i*>(pDst + 32), _mm_unpacklo_epi16(rg_hi, ba_hi));
		_mm_storeu_si128(reinterpret_cast<__m128i*>(pDst + 48), _mm_unpackhi_epi16(rg_hi, ba_hi));
	}

	static BASISU_FORCE_INLINE __m128i astc_dec_finish_interp_sse41(__m128i p_lo, __m128i p_hi, bool is_srgb)
	{
		const __m128i v32 = _mm_set1_epi16(32);
		if (is_srgb)
		{
			const __m128i o_lo = _mm_srli_epi16(_mm_add_epi16(p_lo, v32), 6);
			const __m128i o_hi = _mm_srli_epi16(_mm_add_epi16(p_hi, v32), 6);
			return _mm_packus_epi16(o_lo, o_hi);
		}
		else
		{
			const __m128i o_lo = _mm_srli_epi16(_mm_add_epi16(p_lo, _mm_srli_epi16(_mm_add_epi16(p_lo, v32), 8)), 6);
			const __m128i o_hi = _mm_srli_epi16(_mm_add_epi16(p_hi, _mm_srli_epi16(_mm_add_epi16(p_hi, v32), 8)), 6);
			return _mm_packus_epi16(o_lo, o_hi);
		}
	}

	// Kernel 3a: 1-subset 16-wide SoA texel interpolation.
	static BASISU_FORCE_INLINE void astc_dec_interp_texels_1subset_sse41(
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
		const __m128i le64_0 = _mm_set1_epi16((short)((int)le[0] << 6));
		const __m128i le64_1 = _mm_set1_epi16((short)((int)le[1] << 6));
		const __m128i le64_2 = _mm_set1_epi16((short)((int)le[2] << 6));
		const __m128i le64_3 = _mm_set1_epi16((short)((int)le[3] << 6));

		const __m128i diff_0 = _mm_set1_epi16((short)((int)he[0] - (int)le[0]));
		const __m128i diff_1 = _mm_set1_epi16((short)((int)he[1] - (int)le[1]));
		const __m128i diff_2 = _mm_set1_epi16((short)((int)he[2] - (int)le[2]));
		const __m128i diff_3 = _mm_set1_epi16((short)((int)he[3] - (int)le[3]));

		const __m128i v255 = _mm_set1_epi8((char)-1);
		const bool dual_plane = (pW1 != nullptr);

		uint32_t i = 0;
		for (; i + 16U <= num_pixels; i += 16U)
		{
			const __m128i w0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pW0 + i));
			const __m128i w0_lo = astc_dec_zext_lo_u8_u16_sse41(w0);
			const __m128i w0_hi = astc_dec_zext_hi_u8_u16_sse41(w0);

			__m128i w1_lo = w0_lo, w1_hi = w0_hi;
			if (dual_plane)
			{
				const __m128i w1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pW1 + i));
				w1_lo = astc_dec_zext_lo_u8_u16_sse41(w1);
				w1_hi = astc_dec_zext_hi_u8_u16_sse41(w1);
			}

			const __m128i c0_wlo = (ccs == 0U) ? w1_lo : w0_lo, c0_whi = (ccs == 0U) ? w1_hi : w0_hi;
			const __m128i c1_wlo = (ccs == 1U) ? w1_lo : w0_lo, c1_whi = (ccs == 1U) ? w1_hi : w0_hi;
			const __m128i c2_wlo = (ccs == 2U) ? w1_lo : w0_lo, c2_whi = (ccs == 2U) ? w1_hi : w0_hi;

			const __m128i r = astc_dec_finish_interp_sse41(_mm_add_epi16(le64_0, _mm_mullo_epi16(diff_0, c0_wlo)), _mm_add_epi16(le64_0, _mm_mullo_epi16(diff_0, c0_whi)), is_srgb);
			const __m128i g = astc_dec_finish_interp_sse41(_mm_add_epi16(le64_1, _mm_mullo_epi16(diff_1, c1_wlo)), _mm_add_epi16(le64_1, _mm_mullo_epi16(diff_1, c1_whi)), is_srgb);
			const __m128i b = astc_dec_finish_interp_sse41(_mm_add_epi16(le64_2, _mm_mullo_epi16(diff_2, c2_wlo)), _mm_add_epi16(le64_2, _mm_mullo_epi16(diff_2, c2_whi)), is_srgb);
			__m128i a = v255;
			if (any_alpha)
			{
				const __m128i c3_wlo = (ccs == 3U) ? w1_lo : w0_lo, c3_whi = (ccs == 3U) ? w1_hi : w0_hi;
				a = astc_dec_finish_interp_sse41(_mm_add_epi16(le64_3, _mm_mullo_epi16(diff_3, c3_wlo)), _mm_add_epi16(le64_3, _mm_mullo_epi16(diff_3, c3_whi)), is_srgb);
			}

			astc_dec_store_rgba16_sse41(pDst + i * 4U, r, g, b, a);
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

			const __m128i w0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(tail_w0));
			const __m128i w0_lo = astc_dec_zext_lo_u8_u16_sse41(w0);
			const __m128i w0_hi = astc_dec_zext_hi_u8_u16_sse41(w0);

			__m128i w1_lo = w0_lo, w1_hi = w0_hi;
			if (dual_plane)
			{
				const __m128i w1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(tail_w1));
				w1_lo = astc_dec_zext_lo_u8_u16_sse41(w1);
				w1_hi = astc_dec_zext_hi_u8_u16_sse41(w1);
			}

			const __m128i c0_wlo = (ccs == 0U) ? w1_lo : w0_lo, c0_whi = (ccs == 0U) ? w1_hi : w0_hi;
			const __m128i c1_wlo = (ccs == 1U) ? w1_lo : w0_lo, c1_whi = (ccs == 1U) ? w1_hi : w0_hi;
			const __m128i c2_wlo = (ccs == 2U) ? w1_lo : w0_lo, c2_whi = (ccs == 2U) ? w1_hi : w0_hi;

			const __m128i r = astc_dec_finish_interp_sse41(_mm_add_epi16(le64_0, _mm_mullo_epi16(diff_0, c0_wlo)), _mm_add_epi16(le64_0, _mm_mullo_epi16(diff_0, c0_whi)), is_srgb);
			const __m128i g = astc_dec_finish_interp_sse41(_mm_add_epi16(le64_1, _mm_mullo_epi16(diff_1, c1_wlo)), _mm_add_epi16(le64_1, _mm_mullo_epi16(diff_1, c1_whi)), is_srgb);
			const __m128i b = astc_dec_finish_interp_sse41(_mm_add_epi16(le64_2, _mm_mullo_epi16(diff_2, c2_wlo)), _mm_add_epi16(le64_2, _mm_mullo_epi16(diff_2, c2_whi)), is_srgb);
			__m128i a = v255;
			if (any_alpha)
			{
				const __m128i c3_wlo = (ccs == 3U) ? w1_lo : w0_lo, c3_whi = (ccs == 3U) ? w1_hi : w0_hi;
				a = astc_dec_finish_interp_sse41(_mm_add_epi16(le64_3, _mm_mullo_epi16(diff_3, c3_wlo)), _mm_add_epi16(le64_3, _mm_mullo_epi16(diff_3, c3_whi)), is_srgb);
			}

			alignas(16) uint8_t tail_rgba[64];
			astc_dec_store_rgba16_sse41(tail_rgba, r, g, b, a);
			memcpy(pDst + i * 4U, tail_rgba, rem * 4U);
		}
	}

	static BASISU_FORCE_INLINE __m128i astc_dec_extract_subset_sse41(__m128i vpart, uint32_t part_shift)
	{
		BASIST_ASSERT((part_shift == 0U) || (part_shift == 2U) || (part_shift == 4U) || (part_shift == 6U));
#if BASISD_TRANSCODER_WASM_SIMD
		return (__m128i)wasm_v128_and(wasm_u8x16_shr((v128_t)vpart, part_shift), wasm_i8x16_splat(3));
#else
		const __m128i v3 = _mm_set1_epi8(3);
		switch (part_shift)
		{
		case 0: return _mm_and_si128(vpart, v3);
		case 2: return _mm_and_si128(_mm_srli_epi16(vpart, 2), v3);
		case 4: return _mm_and_si128(_mm_srli_epi16(vpart, 4), v3);
		default: return _mm_and_si128(_mm_srli_epi16(vpart, 6), v3);
		}
#endif
	}

	static BASISU_FORCE_INLINE __m128i astc_dec_interp_chan_multi_sse41(
		__m128i vsub,
		__m128i le_tab,
		__m128i he_tab,
		__m128i w_lo,
		__m128i w_hi,
		bool is_srgb)
	{
		const __m128i vle = astc_dec_swizzle_u8_sse41(le_tab, vsub);
		const __m128i vhe = astc_dec_swizzle_u8_sse41(he_tab, vsub);

		const __m128i le_lo = astc_dec_zext_lo_u8_u16_sse41(vle);
		const __m128i he_lo = astc_dec_zext_lo_u8_u16_sse41(vhe);
		const __m128i le_hi = astc_dec_zext_hi_u8_u16_sse41(vle);
		const __m128i he_hi = astc_dec_zext_hi_u8_u16_sse41(vhe);

		const __m128i p_lo = _mm_add_epi16(_mm_slli_epi16(le_lo, 6), _mm_mullo_epi16(_mm_sub_epi16(he_lo, le_lo), w_lo));
		const __m128i p_hi = _mm_add_epi16(_mm_slli_epi16(le_hi, 6), _mm_mullo_epi16(_mm_sub_epi16(he_hi, le_hi), w_hi));
		return astc_dec_finish_interp_sse41(p_lo, p_hi, is_srgb);
	}

	// Kernel 3b: Multi-subset (2..3 subsets) 16-wide SoA texel interpolation.
	static BASISU_FORCE_INLINE void astc_dec_interp_texels_multipart_sse41(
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

		// Flatten partition rows into contiguous padded buffer (exact-width row copy: safe at seed 1023, MSan clean).
		BASIST_ASSERT(part_id < astc_helpers::NUM_PARTITION_PATTERNS);
		alignas(16) uint8_t part_flat[kASTCDecPixelBufSize];
		const uint8_t* pPart = &astc_helpers::g_texel_partitions[part_id][0][0];
		for (uint32_t y = 0; y < blk_height; y++)
			memcpy(part_flat + y * blk_width, pPart + y * 12U, blk_width);
		memset(part_flat + num_pixels, 0, kASTCDecSimdPadBytes);

		const __m128i le_tab0 = _mm_setr_epi8((char)le_arr[0][0], (char)le_arr[0][1], (char)le_arr[0][2], (char)le_arr[0][3], 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
		const __m128i he_tab0 = _mm_setr_epi8((char)he_arr[0][0], (char)he_arr[0][1], (char)he_arr[0][2], (char)he_arr[0][3], 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
		const __m128i le_tab1 = _mm_setr_epi8((char)le_arr[1][0], (char)le_arr[1][1], (char)le_arr[1][2], (char)le_arr[1][3], 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
		const __m128i he_tab1 = _mm_setr_epi8((char)he_arr[1][0], (char)he_arr[1][1], (char)he_arr[1][2], (char)he_arr[1][3], 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
		const __m128i le_tab2 = _mm_setr_epi8((char)le_arr[2][0], (char)le_arr[2][1], (char)le_arr[2][2], (char)le_arr[2][3], 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
		const __m128i he_tab2 = _mm_setr_epi8((char)he_arr[2][0], (char)he_arr[2][1], (char)he_arr[2][2], (char)he_arr[2][3], 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
		const __m128i le_tab3 = _mm_setr_epi8((char)le_arr[3][0], (char)le_arr[3][1], (char)le_arr[3][2], (char)le_arr[3][3], 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
		const __m128i he_tab3 = _mm_setr_epi8((char)he_arr[3][0], (char)he_arr[3][1], (char)he_arr[3][2], (char)he_arr[3][3], 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
		const __m128i v255 = _mm_set1_epi8((char)-1);

		uint32_t i = 0;
		for (; i + 16U <= num_pixels; i += 16U)
		{
			const __m128i vsub = astc_dec_extract_subset_sse41(_mm_loadu_si128(reinterpret_cast<const __m128i*>(part_flat + i)), part_shift);
			const __m128i w0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pW0 + i));
			const __m128i w0_lo = astc_dec_zext_lo_u8_u16_sse41(w0);
			const __m128i w0_hi = astc_dec_zext_hi_u8_u16_sse41(w0);

			__m128i w1_lo = w0_lo, w1_hi = w0_hi;
			if (dual_plane)
			{
				const __m128i w1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(pW1 + i));
				w1_lo = astc_dec_zext_lo_u8_u16_sse41(w1);
				w1_hi = astc_dec_zext_hi_u8_u16_sse41(w1);
			}

			const __m128i r = astc_dec_interp_chan_multi_sse41(vsub, le_tab0, he_tab0, (ccs == 0U) ? w1_lo : w0_lo, (ccs == 0U) ? w1_hi : w0_hi, is_srgb);
			const __m128i g = astc_dec_interp_chan_multi_sse41(vsub, le_tab1, he_tab1, (ccs == 1U) ? w1_lo : w0_lo, (ccs == 1U) ? w1_hi : w0_hi, is_srgb);
			const __m128i b = astc_dec_interp_chan_multi_sse41(vsub, le_tab2, he_tab2, (ccs == 2U) ? w1_lo : w0_lo, (ccs == 2U) ? w1_hi : w0_hi, is_srgb);
			__m128i a = v255;
			if (any_alpha)
				a = astc_dec_interp_chan_multi_sse41(vsub, le_tab3, he_tab3, (ccs == 3U) ? w1_lo : w0_lo, (ccs == 3U) ? w1_hi : w0_hi, is_srgb);

			astc_dec_store_rgba16_sse41(pDst + i * 4U, r, g, b, a);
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

			const __m128i vsub = astc_dec_extract_subset_sse41(_mm_loadu_si128(reinterpret_cast<const __m128i*>(part_flat + i)), part_shift);
			const __m128i w0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(tail_w0));
			const __m128i w0_lo = astc_dec_zext_lo_u8_u16_sse41(w0);
			const __m128i w0_hi = astc_dec_zext_hi_u8_u16_sse41(w0);

			__m128i w1_lo = w0_lo, w1_hi = w0_hi;
			if (dual_plane)
			{
				const __m128i w1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(tail_w1));
				w1_lo = astc_dec_zext_lo_u8_u16_sse41(w1);
				w1_hi = astc_dec_zext_hi_u8_u16_sse41(w1);
			}

			const __m128i r = astc_dec_interp_chan_multi_sse41(vsub, le_tab0, he_tab0, (ccs == 0U) ? w1_lo : w0_lo, (ccs == 0U) ? w1_hi : w0_hi, is_srgb);
			const __m128i g = astc_dec_interp_chan_multi_sse41(vsub, le_tab1, he_tab1, (ccs == 1U) ? w1_lo : w0_lo, (ccs == 1U) ? w1_hi : w0_hi, is_srgb);
			const __m128i b = astc_dec_interp_chan_multi_sse41(vsub, le_tab2, he_tab2, (ccs == 2U) ? w1_lo : w0_lo, (ccs == 2U) ? w1_hi : w0_hi, is_srgb);
			__m128i a = v255;
			if (any_alpha)
				a = astc_dec_interp_chan_multi_sse41(vsub, le_tab3, he_tab3, (ccs == 3U) ? w1_lo : w0_lo, (ccs == 3U) ? w1_hi : w0_hi, is_srgb);

			alignas(16) uint8_t tail_rgba[64];
			astc_dec_store_rgba16_sse41(tail_rgba, r, g, b, a);
			memcpy(pDst + i * 4U, tail_rgba, rem * 4U);
		}
	}

	// Kernel 4: Full-block XUASTC LDR decoder (SSE 4.1 / WASM SIMD128).
	// Sub-rects are already delegated to scalar by the dispatch wrapper.
	static BASISD_ASTC_DEC_NOINLINE bool astc_dec_decode_block_xuastc_ldr_sse41(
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

			const __m128i vsolid = _mm_setr_epi8(
				(char)solid[0], (char)solid[1], (char)solid[2], (char)solid[3],
				(char)solid[0], (char)solid[1], (char)solid[2], (char)solid[3],
				(char)solid[0], (char)solid[1], (char)solid[2], (char)solid[3],
				(char)solid[0], (char)solid[1], (char)solid[2], (char)solid[3]);

			uint32_t i = 0;
			for (; i + 4U <= num_blk_pixels; i += 4U)
				_mm_storeu_si128(reinterpret_cast<__m128i*>(pDst + i * 4U), vsolid);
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
			astc_dec_dequant_weights_sse41(log_blk.m_weights, gw * gh, log_blk.m_weight_ise_range, log_blk.m_dual_plane, deq0, deq1);

			if ((gw < blk_width) || (gh < blk_height))
			{
				astc_dec_upsample_weights_sse41(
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
			astc_dec_interp_texels_1subset_sse41(pDst, num_blk_pixels, le, he, pW0, pW1, ccs, any_alpha, is_srgb);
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
			astc_dec_interp_texels_multipart_sse41(pDst, blk_width, blk_height, log_blk.m_partition_id, part_shift, le_arr, he_arr, pW0, pW1, ccs, any_alpha, is_srgb);
		}

		return true;
	}
