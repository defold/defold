// basisu_bc7_astc_neon.inl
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
// Bit-exact baseline ARMv8-A AArch64 NEON kernels for BC7 -> ASTC LDR 4x4 transcoding.
// Compatible with GCC, Clang, Apple Clang, and MSVC _M_ARM64 (<arm64_neon.h>).
// Zero vdotq_* (baseline ARMv8-A only) and zero vld4q_* (MSVC ARM64 ICE-safe).
// Included ONCE inside namespace basist::bc7f under #elif BASISD_TRANSCODER_NEON && !BASISD_IS_BIG_ENDIAN.

	static BASISU_FORCE_INLINE uint8x16_t bc7_astc_unpack_w64_neon(uint64_t w64)
	{
		const uint8x16_t v = vreinterpretq_u8_u64(vdupq_n_u64(w64));
		const uint8x16_t lo = vandq_u8(v, vdupq_n_u8(0x0F));
		const uint8x16_t hi = vshrq_n_u8(v, 4);
		return vzip1q_u8(lo, hi);
	}

	// Baseline ARMv8-A NEON bit-exact eval_block_deq64(): evaluates 4 rows (3x4) and 4 cols (4x3) simultaneously.
	// Precondition: every lane of vw is in [0..15] (4-bit) or [0..7] (3-bit), pWTab16 points to 16 bytes with entries in [0..64].
	static BASISU_FORCE_INLINE void bc7_astc_eval_deq64_vec_neon(
		uint8x16_t vw, const uint8_t* pWTab16,
		uint32_t& sse34, uint32_t& max34, uint32_t& sse43, uint32_t& max43)
	{
		BASIST_BC7_ASTC_SIMD_DISPATCH_HOOK(cBC7ASTCSimd_EvalDeq64);

		alignas(16) static constexpr uint8_t k_shuf_outer[16] = { 0, 4, 8, 12, 0, 1, 2, 3, 3, 7, 11, 15, 12, 13, 14, 15 };
		alignas(16) static constexpr uint8_t k_shuf_inner[16] = { 1, 5, 9, 13, 4, 5, 6, 7, 2, 6, 10, 14, 8, 9, 10, 11 };

		const uint8x16_t tab = vld1q_u8(pWTab16);
		const uint8x16_t v_outer = vqtbl1q_u8(vw, vld1q_u8(k_shuf_outer));
		const uint8x16_t v_inner = vqtbl1q_u8(vw, vld1q_u8(k_shuf_inner));
		const uint8x16_t v_inner_swap = vextq_u8(v_inner, v_inner, 8);
		const uint8x16_t v_mid_idx = vrhaddq_u8(v_inner, v_inner_swap);

		const uint8x16_t w_outer = vqtbl1q_u8(tab, v_outer);
		const uint8x16_t w_inner = vqtbl1q_u8(tab, v_inner);
		const uint8x16_t w_mid = vqtbl1q_u8(tab, v_mid_idx);

		const uint8x8_t v5 = vdup_n_u8(5);
		const uint8x8_t v11 = vdup_n_u8(11);

		const uint16x8_t pred1 = vrshrq_n_u16(vmlal_u8(vmull_u8(vget_low_u8(w_outer), v5), vget_low_u8(w_mid), v11), 4);
		const uint16x8_t pred2 = vrshrq_n_u16(vmlal_u8(vmull_u8(vget_high_u8(w_outer), v5), vget_high_u8(w_mid), v11), 4);

		const uint16x8_t d1 = vabdq_u16(pred1, vmovl_u8(vget_low_u8(w_inner)));
		const uint16x8_t d2 = vabdq_u16(pred2, vmovl_u8(vget_high_u8(w_inner)));

		const uint16x8_t mx = vmaxq_u16(d1, d2);
		max34 = (uint32_t)vmaxv_u16(vget_low_u16(mx));
		max43 = (uint32_t)vmaxv_u16(vget_high_u16(mx));

		// Max d1, d2 <= 64, so d1*d1 + d2*d2 <= 8192 (fits in uint16_t with 8x headroom; vaddlv_u16 widens to uint32_t).
		const uint16x8_t sq = vmlaq_u16(vmulq_u16(d1, d1), d2, d2);
		sse34 = (uint32_t)vaddlv_u16(vget_low_u16(sq));
		sse43 = (uint32_t)vaddlv_u16(vget_high_u16(sq));
	}

	static BASISU_FORCE_INLINE void eval_block_deq64_simd(
		const uint8_t* pWeights16, const uint8_t* pWTab16,
		uint32_t& sse34, uint32_t& max34, uint32_t& sse43, uint32_t& max43)
	{
		bc7_astc_eval_deq64_vec_neon(vld1q_u8(pWeights16), pWTab16, sse34, max34, sse43, max43);
	}

	static BASISU_FORCE_INLINE void eval_block_deq64_w64_simd(
		uint64_t w64, const uint8_t* pWTab16,
		uint32_t& sse34, uint32_t& max34, uint32_t& sse43, uint32_t& max43)
	{
		bc7_astc_eval_deq64_vec_neon(bc7_astc_unpack_w64_neon(w64), pWTab16, sse34, max34, sse43, max43);
	}

	static BASISU_FORCE_INLINE void bc7_astc_mode6_rgba_weights_vec_neon(uint8x16_t vw, bool inv, uint8_t* pDst16)
	{
		BASIST_BC7_ASTC_SIMD_DISPATCH_HOOK(cBC7ASTCSimd_Mode6RGBAWeights);
		alignas(16) static constexpr uint8_t k_lut_fwd[16] = { 0, 4, 8, 8, 2, 6, 10, 10, 11, 11, 7, 3, 9, 9, 5, 1 };
		alignas(16) static constexpr uint8_t k_lut_inv[16] = { 1, 5, 9, 9, 3, 7, 11, 11, 10, 10, 6, 2, 8, 8, 4, 0 };
		const uint8x16_t lut = vld1q_u8(inv ? k_lut_inv : k_lut_fwd);
		vst1q_u8(pDst16, vqtbl1q_u8(lut, vw));
	}

	static BASISU_FORCE_INLINE void mode6_rgba_weights_w64_simd(uint64_t w64, bool inv, uint8_t* pDst16)
	{
		bc7_astc_mode6_rgba_weights_vec_neon(bc7_astc_unpack_w64_neon(w64), inv, pDst16);
	}
