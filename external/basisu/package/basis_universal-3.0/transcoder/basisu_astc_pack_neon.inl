// basisu_astc_pack_neon.inl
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
// Bit-exact AArch64 NEON kernels for XUASTC LDR physical ASTC block packing.
// Compatible with GCC, Clang, Apple Clang, and MSVC _M_ARM64 (<arm64_neon.h>).
// Included ONCE inside namespace basist from basisu_astc_pack.inl under #elif BASISD_TRANSCODER_NEON.

	static BASISU_FORCE_INLINE void astc_pack_mask_weight_bits_neon(uint64_t& weight_lo, uint64_t& weight_hi, uint32_t total_bits)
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

	// NEON n=1 (BISE_2_LEVELS, up to 64 weights): branchless 4x16 loads + vtstq_u8 + vandq_u8 + 4x vpaddq_u8.
	static BASISU_FORCE_INLINE void astc_pack_weights_n1_neon(uint64_t& weight_lo, uint64_t& weight_hi, const uint8_t* pWeights, uint32_t count)
	{
		BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_N1);
		BASIST_ASSERT((count >= 1U) && (count <= 64U));
		alignas(16) static constexpr uint8_t k_bit_w[16] = { 1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128 };
		const uint8x16_t bit_w = vld1q_u8(k_bit_w);
		const uint8x16_t mask1 = vdupq_n_u8(1);

		const uint8x16_t p0 = vandq_u8(vtstq_u8(vld1q_u8(pWeights), mask1), bit_w);
		const uint8x16_t p1 = vandq_u8(vtstq_u8(vld1q_u8(pWeights + 16), mask1), bit_w);
		const uint8x16_t p2 = vandq_u8(vtstq_u8(vld1q_u8(pWeights + 32), mask1), bit_w);
		const uint8x16_t p3 = vandq_u8(vtstq_u8(vld1q_u8(pWeights + 48), mask1), bit_w);

		const uint8x16_t s01 = vpaddq_u8(p0, p1);
		const uint8x16_t s23 = vpaddq_u8(p2, p3);
		const uint8x16_t s0123 = vpaddq_u8(s01, s23);
		const uint8x16_t packed = vpaddq_u8(s0123, s0123);

		weight_lo = vgetq_lane_u64(vreinterpretq_u64_u8(packed), 0) & (~0ull >> (64U - count));
		weight_hi = 0;
	}

	// NEON n=2 (BISE_4_LEVELS, up to 48 weights): branchless 3x16 loads + vandq + vmulq + 3x vpaddq_u8.
	static BASISU_FORCE_INLINE void astc_pack_weights_n2_neon(uint64_t& weight_lo, uint64_t& weight_hi, const uint8_t* pWeights, uint32_t count)
	{
		BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_N2);
		BASIST_ASSERT((count >= 1U) && (count <= 48U));
		alignas(16) static constexpr uint8_t k_mul2[16] = { 1, 4, 16, 64, 1, 4, 16, 64, 1, 4, 16, 64, 1, 4, 16, 64 };
		const uint8x16_t mul2 = vld1q_u8(k_mul2);
		const uint8x16_t mask3 = vdupq_n_u8(3);
		const uint8x16_t zero = vdupq_n_u8(0);

		const uint8x16_t p0 = vmulq_u8(vandq_u8(vld1q_u8(pWeights), mask3), mul2);
		const uint8x16_t p1 = vmulq_u8(vandq_u8(vld1q_u8(pWeights + 16), mask3), mul2);
		const uint8x16_t p2 = vmulq_u8(vandq_u8(vld1q_u8(pWeights + 32), mask3), mul2);

		const uint8x16_t s01 = vpaddq_u8(p0, p1);
		const uint8x16_t s2z = vpaddq_u8(p2, zero);
		const uint8x16_t packed = vpaddq_u8(s01, s2z);

		uint64_t lo = vgetq_lane_u64(vreinterpretq_u64_u8(packed), 0);
		uint64_t hi = vgetq_lane_u64(vreinterpretq_u64_u8(packed), 1);
		astc_pack_mask_weight_bits_neon(lo, hi, count * 2U);
		weight_lo = lo;
		weight_hi = hi;
	}

	// NEON n=4 (BISE_16_LEVELS, up to 24 weights): branchless 2x16 loads + vuzp1q_u8 + vuzp2q_u8 + shift/or.
	static BASISU_FORCE_INLINE void astc_pack_weights_n4_neon(uint64_t& weight_lo, uint64_t& weight_hi, const uint8_t* pWeights, uint32_t count)
	{
		BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_N4);
		BASIST_ASSERT((count >= 1U) && (count <= 24U));
		const uint8x16_t mask15 = vdupq_n_u8(0x0F);
		const uint8x16_t v0 = vandq_u8(vld1q_u8(pWeights), mask15);
		const uint8x16_t v1 = vandq_u8(vld1q_u8(pWeights + 16), mask15);
		const uint8x16_t even = vuzp1q_u8(v0, v1);
		const uint8x16_t odd = vuzp2q_u8(v0, v1);
		const uint8x16_t packed = vorrq_u8(even, vshlq_n_u8(odd, 4));

		uint64_t lo = vgetq_lane_u64(vreinterpretq_u64_u8(packed), 0);
		uint64_t hi = vgetq_lane_u64(vreinterpretq_u64_u8(packed), 1);
		astc_pack_mask_weight_bits_neon(lo, hi, count * 4U);
		weight_lo = lo;
		weight_hi = hi;
	}

	static BASISD_ASTC_PACK_NOINLINE bool astc_pack_block_xuastc_ldr_neon(astc_helpers::astc_block& phys_block, const astc_helpers::log_astc_block& log_block)
	{
		uint64_t lo, hi;
		uint32_t total_grid_weights, weight_range;
		if (!astc_pack_header_and_endpoints(phys_block, log_block, lo, hi, total_grid_weights, weight_range))
			return false;

		uint64_t weight_lo = 0, weight_hi = 0;
		switch (weight_range)
		{
		case 0:  astc_pack_weights_n1_neon(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 1:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_trits<0>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 2:  astc_pack_weights_n2_neon(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 3:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_quints<0>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 4:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_trits<1>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 5:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_bits_4x<3>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 6:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_quints<1>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 7:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_trits<2>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 8:  astc_pack_weights_n4_neon(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 9:  BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_quints<2>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 10: BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_trits<3>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		case 11: BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(cASTCPackSimd_OtherRev128); astc_pack_encode_bise_bits_4x<5>(weight_lo, weight_hi, log_block.m_weights, total_grid_weights); break;
		default: break;
		}

#if BASISD_ASTC_PACK_HAS_BITREVERSE64
		// On Clang AArch64, scalar __builtin_bitreverse64 lowers to a single GPR `rbit` with zero GPR<->SIMD crossing.
		if (weight_hi)
			lo |= __builtin_bitreverse64(weight_hi);
		hi |= __builtin_bitreverse64(weight_lo);
		astc_pack_store_le128(phys_block, lo, hi);
#else
		// On GCC / MSVC ARM64 (no __builtin_bitreverse64), NEON vrbitq_u8 + vrev64q_u8 + vextq_u8 reverses all 128 bits in 3 ops.
		uint64x2_t w64 = vdupq_n_u64(weight_lo);
		w64 = vsetq_lane_u64(weight_hi, w64, 1);
		uint8x16_t rev = vrbitq_u8(vreinterpretq_u8_u64(w64));
		rev = vrev64q_u8(rev);
		rev = vextq_u8(rev, rev, 8);

		uint64x2_t h64 = vdupq_n_u64(lo);
		h64 = vsetq_lane_u64(hi, h64, 1);
		vst1q_u8(reinterpret_cast<uint8_t*>(&phys_block), vorrq_u8(vreinterpretq_u8_u64(h64), rev));
#endif

		return true;
	}
