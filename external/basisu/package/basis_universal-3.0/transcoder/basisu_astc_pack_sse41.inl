// basisu_astc_pack_sse41.inl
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
// Bit-exact SSE 4.1 and native WASM SIMD128 kernels for XUASTC LDR physical ASTC block packing.
// Included ONCE inside namespace basist from basisu_astc_pack.inl under #if BASISD_TRANSCODER_SSE.
// SSE 4.1 and WASM SIMD128 are strictly separated so WASM SIMD128 never uses slow emulated
// _mm_maddubs_epi16 / _mm_madd_epi16, using native wasm_i8x16_* instructions instead.

#if BASISD_TRANSCODER_SSE41

	static BASISU_FORCE_INLINE __m128i astc_pack_set_u64x2_sse41(uint64_t lo, uint64_t hi)
	{
#if defined(_M_X64) || defined(__x86_64__)
		return _mm_set_epi64x((long long)hi, (long long)lo);
#else
		return _mm_set_epi32((int)(uint32_t)(hi >> 32), (int)(uint32_t)hi, (int)(uint32_t)(lo >> 32), (int)(uint32_t)lo);
#endif
	}

	static BASISU_FORCE_INLINE void astc_pack_mask_weight_bits_sse41(uint64_t& weight_lo, uint64_t& weight_hi, uint32_t total_bits)
	{
		BASIST_ASSERT((total_bits >= 1U) && (total_bits <= 96U));
		if (total_bits <= 64U)
		{
			weight_lo &= (~0ull >> (64U - total_bits));
			weight_hi = 0;
		}
		else
		{
			weight_hi &= (~0ull >> (128U - total_bits));
		}
	}

	// SSE 4.1 n=1 (BISE_2_LEVELS, up to 64 weights): 2 instructions per 16 weights.
	static BASISU_FORCE_INLINE void astc_pack_weights_n1_sse41(uint64_t& weight_lo, uint64_t& weight_hi, const uint8_t* pWeights, uint32_t count)
	{
		BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_N1);
		BASIST_ASSERT((count >= 1U) && (count <= 64U));
		uint64_t lo = (uint64_t)(uint32_t)_mm_movemask_epi8(_mm_slli_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeights)), 7));
		if (count > 16U)
		{
			lo |= (uint64_t)(uint32_t)_mm_movemask_epi8(_mm_slli_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeights + 16)), 7)) << 16;
			if (count > 32U)
			{
				lo |= (uint64_t)(uint32_t)_mm_movemask_epi8(_mm_slli_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeights + 32)), 7)) << 32;
				if (count > 48U)
					lo |= (uint64_t)(uint32_t)_mm_movemask_epi8(_mm_slli_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeights + 48)), 7)) << 48;
			}
		}
		weight_lo = lo & (~0ull >> (64U - count));
		weight_hi = 0;
	}

	// SSE 4.1 n=2 (BISE_4_LEVELS, up to 48 weights): pmaddubsw + pmaddwd + pshufb per 16 weights.
	static BASISU_FORCE_INLINE uint32_t astc_pack_16_n2_sse41(const uint8_t* pSrc, __m128i mask3, __m128i mul1_4, __m128i mul1_16, __m128i pack_shuf)
	{
		const __m128i v = _mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pSrc)), mask3);
		const __m128i t0 = _mm_maddubs_epi16(v, mul1_4);
		const __m128i t1 = _mm_madd_epi16(t0, mul1_16);
		return (uint32_t)_mm_cvtsi128_si32(_mm_shuffle_epi8(t1, pack_shuf));
	}

	static BASISU_FORCE_INLINE void astc_pack_weights_n2_sse41(uint64_t& weight_lo, uint64_t& weight_hi, const uint8_t* pWeights, uint32_t count)
	{
		BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_N2);
		BASIST_ASSERT((count >= 1U) && (count <= 48U));
		const __m128i mask3 = _mm_set1_epi8(0x03);
		const __m128i mul1_4 = _mm_set1_epi16(0x0401);
		const __m128i mul1_16 = _mm_set1_epi32(0x00100001);
		const __m128i pack_shuf = _mm_setr_epi8(0, 4, 8, 12, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);

		uint64_t lo = (uint64_t)astc_pack_16_n2_sse41(pWeights, mask3, mul1_4, mul1_16, pack_shuf);
		uint64_t hi = 0;
		if (count > 16U)
		{
			lo |= (uint64_t)astc_pack_16_n2_sse41(pWeights + 16, mask3, mul1_4, mul1_16, pack_shuf) << 32;
			if (count > 32U)
				hi = (uint64_t)astc_pack_16_n2_sse41(pWeights + 32, mask3, mul1_4, mul1_16, pack_shuf);
		}
		astc_pack_mask_weight_bits_sse41(lo, hi, count * 2U);
		weight_lo = lo;
		weight_hi = hi;
	}

	// SSE 4.1 n=3 (BISE_8_LEVELS, up to 32 weights): pmaddubsw + pmaddwd -> 4x 12-bit lanes -> 48 bits.
	static BASISU_FORCE_INLINE uint64_t astc_pack_16_n3_sse41(const uint8_t* pSrc, __m128i mask7, __m128i mul1_8, __m128i mul1_64)
	{
		const __m128i v = _mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pSrc)), mask7);
		const __m128i t0 = _mm_maddubs_epi16(v, mul1_8);
		const __m128i t1 = _mm_madd_epi16(t0, mul1_64);
		const uint32_t d0 = (uint32_t)_mm_cvtsi128_si32(t1);
		const uint32_t d1 = (uint32_t)_mm_extract_epi32(t1, 1);
		const uint32_t d2 = (uint32_t)_mm_extract_epi32(t1, 2);
		const uint32_t d3 = (uint32_t)_mm_extract_epi32(t1, 3);
		return (uint64_t)(d0 | (d1 << 12)) | ((uint64_t)(d2 | (d3 << 12)) << 24);
	}

	static BASISU_FORCE_INLINE void astc_pack_weights_n3_sse41(uint64_t& weight_lo, uint64_t& weight_hi, const uint8_t* pWeights, uint32_t count)
	{
		BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_N3);
		BASIST_ASSERT((count >= 1U) && (count <= 32U));
		const __m128i mask7 = _mm_set1_epi8(0x07);
		const __m128i mul1_8 = _mm_set1_epi16(0x0801);
		const __m128i mul1_64 = _mm_set1_epi32(0x00400001);

		uint64_t lo = astc_pack_16_n3_sse41(pWeights, mask7, mul1_8, mul1_64);
		uint64_t hi = 0;
		if (count > 16U)
		{
			const uint64_t p1 = astc_pack_16_n3_sse41(pWeights + 16, mask7, mul1_8, mul1_64);
			lo |= p1 << 48;
			hi = p1 >> 16;
		}
		astc_pack_mask_weight_bits_sse41(lo, hi, count * 3U);
		weight_lo = lo;
		weight_hi = hi;
	}

	// SSE 4.1 n=4 (BISE_16_LEVELS, up to 24 weights): mask to 0x0F BEFORE pmaddubsw so stale tails never saturate packus_epi16.
	static BASISU_FORCE_INLINE void astc_pack_weights_n4_sse41(uint64_t& weight_lo, uint64_t& weight_hi, const uint8_t* pWeights, uint32_t count)
	{
		BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_N4);
		BASIST_ASSERT((count >= 1U) && (count <= 24U));
		const __m128i mask15 = _mm_set1_epi8(0x0F);
		const __m128i mul1_16 = _mm_set1_epi16(0x1001);

		const __m128i v0 = _mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeights)), mask15);
		const __m128i t0 = _mm_maddubs_epi16(v0, mul1_16);
		__m128i t1 = _mm_setzero_si128();
		if (count > 16U)
		{
			const __m128i v1 = _mm_and_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pWeights + 16)), mask15);
			t1 = _mm_maddubs_epi16(v1, mul1_16);
		}
		const __m128i packed = _mm_packus_epi16(t0, t1);

#if defined(_M_X64) || defined(__x86_64__)
		uint64_t lo = (uint64_t)_mm_cvtsi128_si64(packed);
		uint64_t hi = (uint64_t)_mm_extract_epi64(packed, 1);
#else
		const uint32_t d0 = (uint32_t)_mm_cvtsi128_si32(packed);
		const uint32_t d1 = (uint32_t)_mm_extract_epi32(packed, 1);
		const uint32_t d2 = (uint32_t)_mm_extract_epi32(packed, 2);
		const uint32_t d3 = (uint32_t)_mm_extract_epi32(packed, 3);
		uint64_t lo = (uint64_t)d0 | ((uint64_t)d1 << 32);
		uint64_t hi = (uint64_t)d2 | ((uint64_t)d3 << 32);
#endif
		astc_pack_mask_weight_bits_sse41(lo, hi, count * 4U);
		weight_lo = lo;
		weight_hi = hi;
	}

	// Full SSE 4.1 block packer (NOINLINE so MSVC/LTO cannot hoist SSE 4.1 instructions above g_transcoder_use_simd).
	static BASISD_ASTC_PACK_NOINLINE bool astc_pack_block_xuastc_ldr_sse41(astc_helpers::astc_block& phys_block, const astc_helpers::log_astc_block& log_block)
	{
		uint64_t lo, hi;
		uint32_t total_grid_weights, weight_range;
		if (!astc_pack_header_and_endpoints(phys_block, log_block, lo, hi, total_grid_weights, weight_range))
			return false;

		uint64_t weight_lo = 0, weight_hi = 0;
		switch (weight_range)
		{
		case 0:  astc_pack_weights_n1_sse41(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 1:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_trits<0>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 2:  astc_pack_weights_n2_sse41(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 3:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_quints<0>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 4:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_trits<1>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 5:  astc_pack_weights_n3_sse41(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 6:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_quints<1>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 7:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_trits<2>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 8:  astc_pack_weights_n4_sse41(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 9:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_quints<2>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 10: BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_trits<3>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 11: BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_bits_4x<5>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		default: break;
		}

		// 128-bit weight bit+byte reversal + OR with header/endpoints + unaligned 16-byte store.
		const __m128i mask_0f = _mm_set1_epi8(0x0F);
		const __m128i lut_hi = _mm_setr_epi8(0x00, 0x08, 0x04, 0x0C, 0x02, 0x0A, 0x06, 0x0E, 0x01, 0x09, 0x05, 0x0D, 0x03, 0x0B, 0x07, 0x0F);
		const __m128i lut_lo = _mm_setr_epi8(0x00, -128, 0x40, -64, 0x20, -96, 0x60, -32,
			0x10, -112, 0x50, -48, 0x30, -80, 0x70, -16);
		const __m128i bswap16 = _mm_setr_epi8(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);

		const __m128i w_vec = astc_pack_set_u64x2_sse41(weight_lo, weight_hi);
		const __m128i hdr_vec = astc_pack_set_u64x2_sse41(lo, hi);
		const __m128i lo_nib = _mm_and_si128(w_vec, mask_0f);
		const __m128i hi_nib = _mm_and_si128(_mm_srli_epi16(w_vec, 4), mask_0f);
		const __m128i rev_bits = _mm_or_si128(_mm_shuffle_epi8(lut_lo, lo_nib), _mm_shuffle_epi8(lut_hi, hi_nib));
		const __m128i rev_all = _mm_shuffle_epi8(rev_bits, bswap16);
		_mm_storeu_si128(reinterpret_cast<__m128i*>(&phys_block), _mm_or_si128(hdr_vec, rev_all));

		return true;
	}

#elif BASISD_TRANSCODER_WASM_SIMD

	static BASISU_FORCE_INLINE void astc_pack_mask_weight_bits_wasm(uint64_t& weight_lo, uint64_t& weight_hi, uint32_t total_bits)
	{
		BASIST_ASSERT((total_bits >= 1U) && (total_bits <= 96U));
		if (total_bits <= 64U)
		{
			weight_lo &= (~0ull >> (64U - total_bits));
			weight_hi = 0;
		}
		else
		{
			weight_hi &= (~0ull >> (128U - total_bits));
		}
	}

	// Native WASM SIMD128 n=1 (BISE_2_LEVELS): branchless 4x16 loads from m_weights[64] + tail mask.
	static BASISU_FORCE_INLINE void astc_pack_weights_n1_wasm(uint64_t& weight_lo, uint64_t& weight_hi, const uint8_t* pWeights, uint32_t count)
	{
		BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_N1);
		BASIST_ASSERT((count >= 1U) && (count <= 64U));
		const uint64_t m0 = (uint64_t)(uint32_t)wasm_i8x16_bitmask(wasm_i8x16_shl(wasm_v128_load(pWeights), 7));
		const uint64_t m1 = (uint64_t)(uint32_t)wasm_i8x16_bitmask(wasm_i8x16_shl(wasm_v128_load(pWeights + 16), 7));
		const uint64_t m2 = (uint64_t)(uint32_t)wasm_i8x16_bitmask(wasm_i8x16_shl(wasm_v128_load(pWeights + 32), 7));
		const uint64_t m3 = (uint64_t)(uint32_t)wasm_i8x16_bitmask(wasm_i8x16_shl(wasm_v128_load(pWeights + 48), 7));
		weight_lo = (m0 | (m1 << 16) | (m2 << 32) | (m3 << 48)) & (~0ull >> (64U - count));
		weight_hi = 0;
	}

	// Native WASM SIMD128 n=2 (BISE_4_LEVELS): branchless 3x16 loads, zero emulated pmaddubsw.
	static BASISU_FORCE_INLINE uint32_t astc_pack_16_n2_wasm(const uint8_t* pSrc, v128_t mask3, v128_t mask0f)
	{
		const v128_t v = wasm_v128_and(wasm_v128_load(pSrc), mask3);
		const v128_t t0 = wasm_v128_and(wasm_v128_or(v, wasm_u16x8_shr(v, 6)), mask0f);
		const v128_t t1 = wasm_v128_or(t0, wasm_u32x4_shr(t0, 12));
		const v128_t p = wasm_i8x16_shuffle(t1, t1, 0, 4, 8, 12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
		return wasm_u32x4_extract_lane(p, 0);
	}

	static BASISU_FORCE_INLINE void astc_pack_weights_n2_wasm(uint64_t& weight_lo, uint64_t& weight_hi, const uint8_t* pWeights, uint32_t count)
	{
		BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_N2);
		BASIST_ASSERT((count >= 1U) && (count <= 48U));
		const v128_t mask3 = wasm_i8x16_splat(0x03);
		const v128_t mask0f = wasm_u16x8_splat(0x000F);

		const uint64_t w0 = (uint64_t)astc_pack_16_n2_wasm(pWeights, mask3, mask0f);
		const uint64_t w1 = (uint64_t)astc_pack_16_n2_wasm(pWeights + 16, mask3, mask0f);
		const uint64_t w2 = (uint64_t)astc_pack_16_n2_wasm(pWeights + 32, mask3, mask0f);
		uint64_t lo = w0 | (w1 << 32);
		uint64_t hi = w2;
		astc_pack_mask_weight_bits_wasm(lo, hi, count * 2U);
		weight_lo = lo;
		weight_hi = hi;
	}

	// Native WASM SIMD128 n=4 (BISE_16_LEVELS): branchless 2x16 loads + i8x16.shuffle + i8x16.shl + v128.or.
	static BASISU_FORCE_INLINE void astc_pack_weights_n4_wasm(uint64_t& weight_lo, uint64_t& weight_hi, const uint8_t* pWeights, uint32_t count)
	{
		BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_N4);
		BASIST_ASSERT((count >= 1U) && (count <= 24U));
		const v128_t mask15 = wasm_i8x16_splat(0x0F);
		const v128_t v0 = wasm_v128_and(wasm_v128_load(pWeights), mask15);
		const v128_t v1 = wasm_v128_and(wasm_v128_load(pWeights + 16), mask15);
		const v128_t even = wasm_i8x16_shuffle(v0, v1, 0, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 22, 24, 26, 28, 30);
		const v128_t odd = wasm_i8x16_shuffle(v0, v1, 1, 3, 5, 7, 9, 11, 13, 15, 17, 19, 21, 23, 25, 27, 29, 31);
		const v128_t packed = wasm_v128_or(even, wasm_i8x16_shl(odd, 4));
		uint64_t lo = wasm_u64x2_extract_lane(packed, 0);
		uint64_t hi = wasm_u64x2_extract_lane(packed, 1);
		astc_pack_mask_weight_bits_wasm(lo, hi, count * 4U);
		weight_lo = lo;
		weight_hi = hi;
	}

	static BASISD_ASTC_PACK_NOINLINE bool astc_pack_block_xuastc_ldr_wasm_simd(astc_helpers::astc_block& phys_block, const astc_helpers::log_astc_block& log_block)
	{
		uint64_t lo, hi;
		uint32_t total_grid_weights, weight_range;
		if (!astc_pack_header_and_endpoints(phys_block, log_block, lo, hi, total_grid_weights, weight_range))
			return false;

		uint64_t weight_lo = 0, weight_hi = 0;
		switch (weight_range)
		{
		case 0:  astc_pack_weights_n1_wasm(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 1:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_trits<0>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 2:  astc_pack_weights_n2_wasm(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 3:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_quints<0>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 4:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_trits<1>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 5:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_bits_4x<3>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 6:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_quints<1>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 7:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_trits<2>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 8:  astc_pack_weights_n4_wasm(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 9:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_quints<2>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 10: BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_trits<3>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 11: BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_bits_4x<5>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		default: break;
		}

		// Native WASM SIMD128 128-bit weight bit+byte reversal + OR + store.
		const v128_t mask_0f = wasm_i8x16_splat(0x0F);
		const v128_t lut_hi = wasm_u8x16_const(0x00, 0x08, 0x04, 0x0C, 0x02, 0x0A, 0x06, 0x0E, 0x01, 0x09, 0x05, 0x0D, 0x03, 0x0B, 0x07, 0x0F);
		const v128_t lut_lo = wasm_u8x16_const(0x00, 0x80, 0x40, 0xC0, 0x20, 0xA0, 0x60, 0xE0, 0x10, 0x90, 0x50, 0xD0, 0x30, 0xB0, 0x70, 0xF0);

		const v128_t w_vec = wasm_u64x2_make(weight_lo, weight_hi);
		const v128_t hdr_vec = wasm_u64x2_make(lo, hi);
		const v128_t lo_nib = wasm_v128_and(w_vec, mask_0f);
		const v128_t hi_nib = wasm_u8x16_shr(w_vec, 4);
		const v128_t rev_bits = wasm_v128_or(wasm_i8x16_swizzle(lut_lo, lo_nib), wasm_i8x16_swizzle(lut_hi, hi_nib));
		const v128_t rev_all = wasm_i8x16_shuffle(rev_bits, rev_bits, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
		wasm_v128_store(&phys_block, wasm_v128_or(hdr_vec, rev_all));

		return true;
	}

#endif
