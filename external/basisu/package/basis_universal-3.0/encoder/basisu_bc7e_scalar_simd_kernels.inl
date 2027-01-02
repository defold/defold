// basisu_bc7e_scalar_simd_kernels.inl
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
// Clean-room bit-exact SIMD kernels (K1, K2, K3) for basisu_bc7e_scalar.cpp.
// Parameterized by ISA traits (SSE4.1 / WASM SIMD128, AVX2, ARM64 NEON) and
// wrapped in an anonymous namespace so zero symbols/COMDATs leak across TUs.
//
// Bit-exactness invariants:
//   - No FMA contraction anywhere (never call vfmaq_f32 / vmlaq_f32 on NEON).
//   - Exact IEEE-754 division (never rcp / vrecpeq_f32).
//   - Exact left-to-right operand grouping: (w * d) * d, ((er + eg) + eb) + ea.
//   - Exact sequential pixel error accumulation (zero horizontal float sums).
//   - Zero strict-aliasing or unaligned-pointer UB (memcpy + loadu/storeu).

namespace bc7e_scalar
{
namespace simd_detail
{
namespace
{
	static constexpr float kDenomBias = 0.0000125f;
	static constexpr uint32_t kCheckerboardPartitionIndex = 34;

	static inline uint32_t bc7e_simd_ctz32(uint32_t x)
	{
		assert(x != 0);
#if defined(_MSC_VER)
		unsigned long r = 0;
		_BitScanForward(&r, x);
		return (uint32_t)r;
#else
		return (uint32_t)__builtin_ctz(x);
#endif
	}

	static inline uint32_t bc7e_simd_bsr32(uint32_t x)
	{
		assert(x != 0);
#if defined(_MSC_VER)
		unsigned long r = 0;
		_BitScanReverse(&r, x);
		return (uint32_t)r;
#else
		return (uint32_t)(31 - __builtin_clz(x));
#endif
	}

	static inline uint32_t bc7e_simd_minu(uint32_t a, uint32_t b) { return (a < b) ? a : b; }
	static inline float bc7e_simd_minf(float a, float b) { return (a < b) ? a : b; }
	static inline float bc7e_simd_maxf(float a, float b) { return (a > b) ? a : b; }
	static inline float bc7e_simd_clampf(float v, float lo, float hi) { return bc7e_simd_minf(bc7e_simd_maxf(v, lo), hi); }

	// =========================================================================
	// ISA Traits
	// =========================================================================

#if defined(BASISU_BC7E_SIMD_INSTANTIATE_SSE41)
	struct sse41_traits
	{
		using f32_t = __m128;
		using mask_t = __m128;
		static constexpr uint32_t kF32Width = 4;
		static constexpr uint32_t kU8Width = 16;

		static inline f32_t f32_zero() { return _mm_setzero_ps(); }
		static inline f32_t f32_splat(float v) { return _mm_set1_ps(v); }
		static inline f32_t f32_loadu(const float* p) { return _mm_loadu_ps(p); }
		static inline void  f32_storeu(float* p, f32_t v) { _mm_storeu_ps(p, v); }
		static inline f32_t f32_add(f32_t a, f32_t b) { return _mm_add_ps(a, b); }
		static inline f32_t f32_sub(f32_t a, f32_t b) { return _mm_sub_ps(a, b); }
		static inline f32_t f32_mul(f32_t a, f32_t b) { return _mm_mul_ps(a, b); }
		static inline f32_t f32_div(f32_t a, f32_t b) { return _mm_div_ps(a, b); }
		static inline f32_t f32_min(f32_t a, f32_t b) { return _mm_min_ps(a, b); }
		static inline f32_t f32_max(f32_t a, f32_t b) { return _mm_max_ps(a, b); }
		static inline f32_t f32_floor(f32_t a) { return _mm_floor_ps(a); }

		static inline mask_t mask_loadu_u32(const uint32_t* p) { return _mm_castsi128_ps(_mm_loadu_si128((const __m128i*)p)); }
		static inline mask_t mask_or(mask_t a, mask_t b) { return _mm_or_ps(a, b); }
		static inline mask_t f32_cmpeq(f32_t a, f32_t b) { return _mm_cmpeq_ps(a, b); }
		static inline f32_t  f32_select(mask_t m, f32_t true_v, f32_t false_v) { return _mm_blendv_ps(false_v, true_v, m); }
		static inline f32_t  f32_and_mask(f32_t v, mask_t m) { return _mm_and_ps(v, m); }
		static inline f32_t  f32_andnot_mask(mask_t m, f32_t v) { return _mm_andnot_ps(m, v); }
		static inline uint32_t mask_movemask(mask_t m) { return (uint32_t)_mm_movemask_ps(m); }

		static inline float f32_hmin(f32_t v, f32_t& bcast_min)
		{
			__m128 m = _mm_min_ps(v, _mm_shuffle_ps(v, v, _MM_SHUFFLE(2, 3, 0, 1)));
			m = _mm_min_ps(m, _mm_shuffle_ps(m, m, _MM_SHUFFLE(1, 0, 3, 2)));
			bcast_min = m;
			return _mm_cvtss_f32(m);
		}

		static inline f32_t load_u8_to_f32(const uint8_t* p)
		{
			uint32_t raw = 0;
			memcpy(&raw, p, sizeof(raw));
			return _mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_cvtsi32_si128((int)raw)));
		}

		static inline void bbox2_chunk(const uint8_t px[16], uint32_t p0,
			uint8_t* lo0_dst, uint8_t* hi0_dst, uint8_t* lo1_dst, uint8_t* hi1_dst)
		{
			const __m128i ff = _mm_set1_epi8(-1);
			__m128i lo0 = ff, hi0 = _mm_setzero_si128();
			__m128i lo1 = ff, hi1 = _mm_setzero_si128();
			for (uint32_t i = 0; i < 16; i++)
			{
				__m128i v = _mm_set1_epi8((char)px[i]);
				__m128i m0 = _mm_loadu_si128((const __m128i*)&g_part2_pix_m0_u8[i][p0]);
				__m128i m1 = _mm_xor_si128(m0, ff);
				lo0 = _mm_min_epu8(lo0, _mm_or_si128(v, m1));
				hi0 = _mm_max_epu8(hi0, _mm_and_si128(v, m0));
				lo1 = _mm_min_epu8(lo1, _mm_or_si128(v, m0));
				hi1 = _mm_max_epu8(hi1, _mm_and_si128(v, m1));
			}
			_mm_storeu_si128((__m128i*)lo0_dst, lo0);
			_mm_storeu_si128((__m128i*)hi0_dst, hi0);
			_mm_storeu_si128((__m128i*)lo1_dst, lo1);
			_mm_storeu_si128((__m128i*)hi1_dst, hi1);
		}

		static inline void bbox3_chunk(const uint8_t px[16], uint32_t p0,
			uint8_t* lo0_dst, uint8_t* hi0_dst, uint8_t* lo1_dst, uint8_t* hi1_dst, uint8_t* lo2_dst, uint8_t* hi2_dst)
		{
			const __m128i ff = _mm_set1_epi8(-1);
			__m128i lo0 = ff, hi0 = _mm_setzero_si128();
			__m128i lo1 = ff, hi1 = _mm_setzero_si128();
			__m128i lo2 = ff, hi2 = _mm_setzero_si128();
			for (uint32_t i = 0; i < 16; i++)
			{
				__m128i v = _mm_set1_epi8((char)px[i]);
				__m128i m0 = _mm_loadu_si128((const __m128i*)&g_part3_pix_m0_u8[i][p0]);
				__m128i m1 = _mm_loadu_si128((const __m128i*)&g_part3_pix_m1_u8[i][p0]);
				__m128i m2 = _mm_loadu_si128((const __m128i*)&g_part3_pix_m2_u8[i][p0]);
				lo0 = _mm_min_epu8(lo0, _mm_or_si128(v, _mm_xor_si128(m0, ff)));
				hi0 = _mm_max_epu8(hi0, _mm_and_si128(v, m0));
				lo1 = _mm_min_epu8(lo1, _mm_or_si128(v, _mm_xor_si128(m1, ff)));
				hi1 = _mm_max_epu8(hi1, _mm_and_si128(v, m1));
				lo2 = _mm_min_epu8(lo2, _mm_or_si128(v, _mm_xor_si128(m2, ff)));
				hi2 = _mm_max_epu8(hi2, _mm_and_si128(v, m2));
			}
			_mm_storeu_si128((__m128i*)lo0_dst, lo0);
			_mm_storeu_si128((__m128i*)hi0_dst, hi0);
			_mm_storeu_si128((__m128i*)lo1_dst, lo1);
			_mm_storeu_si128((__m128i*)hi1_dst, hi1);
			_mm_storeu_si128((__m128i*)lo2_dst, lo2);
			_mm_storeu_si128((__m128i*)hi2_dst, hi2);
		}
	};
#endif // BASISU_BC7E_SIMD_INSTANTIATE_SSE41

#if defined(BASISU_BC7E_SIMD_INSTANTIATE_AVX2)
	struct avx2_traits
	{
		using f32_t = __m256;
		using mask_t = __m256;
		static constexpr uint32_t kF32Width = 8;
		static constexpr uint32_t kU8Width = 32;

		static inline f32_t f32_zero() { return _mm256_setzero_ps(); }
		static inline f32_t f32_splat(float v) { return _mm256_set1_ps(v); }
		static inline f32_t f32_loadu(const float* p) { return _mm256_loadu_ps(p); }
		static inline void  f32_storeu(float* p, f32_t v) { _mm256_storeu_ps(p, v); }
		static inline f32_t f32_add(f32_t a, f32_t b) { return _mm256_add_ps(a, b); }
		static inline f32_t f32_sub(f32_t a, f32_t b) { return _mm256_sub_ps(a, b); }
		static inline f32_t f32_mul(f32_t a, f32_t b) { return _mm256_mul_ps(a, b); }
		static inline f32_t f32_div(f32_t a, f32_t b) { return _mm256_div_ps(a, b); }
		static inline f32_t f32_min(f32_t a, f32_t b) { return _mm256_min_ps(a, b); }
		static inline f32_t f32_max(f32_t a, f32_t b) { return _mm256_max_ps(a, b); }
		static inline f32_t f32_floor(f32_t a) { return _mm256_floor_ps(a); }

		static inline mask_t mask_loadu_u32(const uint32_t* p) { return _mm256_castsi256_ps(_mm256_loadu_si256((const __m256i*)p)); }
		static inline mask_t mask_or(mask_t a, mask_t b) { return _mm256_or_ps(a, b); }
		static inline mask_t f32_cmpeq(f32_t a, f32_t b) { return _mm256_cmp_ps(a, b, _CMP_EQ_OQ); }
		static inline f32_t  f32_select(mask_t m, f32_t true_v, f32_t false_v) { return _mm256_blendv_ps(false_v, true_v, m); }
		static inline f32_t  f32_and_mask(f32_t v, mask_t m) { return _mm256_and_ps(v, m); }
		static inline f32_t  f32_andnot_mask(mask_t m, f32_t v) { return _mm256_andnot_ps(m, v); }
		static inline uint32_t mask_movemask(mask_t m) { return (uint32_t)_mm256_movemask_ps(m); }

		static inline float f32_hmin(f32_t v, f32_t& bcast_min)
		{
			__m256 t = _mm256_min_ps(v, _mm256_permute_ps(v, _MM_SHUFFLE(2, 3, 0, 1)));
			t = _mm256_min_ps(t, _mm256_permute_ps(t, _MM_SHUFFLE(1, 0, 3, 2)));
			__m256 sw = _mm256_permute2f128_ps(t, t, 0x01);
			t = _mm256_min_ps(t, sw);
			bcast_min = t;
			return _mm256_cvtss_f32(t);
		}

		static inline f32_t load_u8_to_f32(const uint8_t* p)
		{
			uint64_t raw = 0;
			memcpy(&raw, p, sizeof(raw));
			return _mm256_cvtepi32_ps(_mm256_cvtepu8_epi32(_mm_cvtsi64_si128((int64_t)raw)));
		}

		static inline void bbox2_chunk(const uint8_t px[16], uint32_t p0,
			uint8_t* lo0_dst, uint8_t* hi0_dst, uint8_t* lo1_dst, uint8_t* hi1_dst)
		{
			const __m256i ff = _mm256_set1_epi8(-1);
			__m256i lo0 = ff, hi0 = _mm256_setzero_si256();
			__m256i lo1 = ff, hi1 = _mm256_setzero_si256();
			for (uint32_t i = 0; i < 16; i++)
			{
				__m256i v = _mm256_set1_epi8((char)px[i]);
				__m256i m0 = _mm256_loadu_si256((const __m256i*)&g_part2_pix_m0_u8[i][p0]);
				__m256i m1 = _mm256_xor_si256(m0, ff);
				lo0 = _mm256_min_epu8(lo0, _mm256_or_si256(v, m1));
				hi0 = _mm256_max_epu8(hi0, _mm256_and_si256(v, m0));
				lo1 = _mm256_min_epu8(lo1, _mm256_or_si256(v, m0));
				hi1 = _mm256_max_epu8(hi1, _mm256_and_si256(v, m1));
			}
			_mm256_storeu_si256((__m256i*)lo0_dst, lo0);
			_mm256_storeu_si256((__m256i*)hi0_dst, hi0);
			_mm256_storeu_si256((__m256i*)lo1_dst, lo1);
			_mm256_storeu_si256((__m256i*)hi1_dst, hi1);
		}

		static inline void bbox3_chunk(const uint8_t px[16], uint32_t p0,
			uint8_t* lo0_dst, uint8_t* hi0_dst, uint8_t* lo1_dst, uint8_t* hi1_dst, uint8_t* lo2_dst, uint8_t* hi2_dst)
		{
			const __m256i ff = _mm256_set1_epi8(-1);
			__m256i lo0 = ff, hi0 = _mm256_setzero_si256();
			__m256i lo1 = ff, hi1 = _mm256_setzero_si256();
			__m256i lo2 = ff, hi2 = _mm256_setzero_si256();
			for (uint32_t i = 0; i < 16; i++)
			{
				__m256i v = _mm256_set1_epi8((char)px[i]);
				__m256i m0 = _mm256_loadu_si256((const __m256i*)&g_part3_pix_m0_u8[i][p0]);
				__m256i m1 = _mm256_loadu_si256((const __m256i*)&g_part3_pix_m1_u8[i][p0]);
				__m256i m2 = _mm256_loadu_si256((const __m256i*)&g_part3_pix_m2_u8[i][p0]);
				lo0 = _mm256_min_epu8(lo0, _mm256_or_si256(v, _mm256_xor_si256(m0, ff)));
				hi0 = _mm256_max_epu8(hi0, _mm256_and_si256(v, m0));
				lo1 = _mm256_min_epu8(lo1, _mm256_or_si256(v, _mm256_xor_si256(m1, ff)));
				hi1 = _mm256_max_epu8(hi1, _mm256_and_si256(v, m1));
				lo2 = _mm256_min_epu8(lo2, _mm256_or_si256(v, _mm256_xor_si256(m2, ff)));
				hi2 = _mm256_max_epu8(hi2, _mm256_and_si256(v, m2));
			}
			_mm256_storeu_si256((__m256i*)lo0_dst, lo0);
			_mm256_storeu_si256((__m256i*)hi0_dst, hi0);
			_mm256_storeu_si256((__m256i*)lo1_dst, lo1);
			_mm256_storeu_si256((__m256i*)hi1_dst, hi1);
			_mm256_storeu_si256((__m256i*)lo2_dst, lo2);
			_mm256_storeu_si256((__m256i*)hi2_dst, hi2);
		}
	};
#endif // BASISU_BC7E_SIMD_INSTANTIATE_AVX2

#if defined(BASISU_BC7E_SIMD_INSTANTIATE_NEON)
	struct neon_traits
	{
		using f32_t = float32x4_t;
		using mask_t = uint32x4_t;
		static constexpr uint32_t kF32Width = 4;
		static constexpr uint32_t kU8Width = 16;

		static inline f32_t f32_zero() { return vdupq_n_f32(0.0f); }
		static inline f32_t f32_splat(float v) { return vdupq_n_f32(v); }
		static inline f32_t f32_loadu(const float* p) { return vld1q_f32(p); }
		static inline void  f32_storeu(float* p, f32_t v) { vst1q_f32(p, v); }
		static inline f32_t f32_add(f32_t a, f32_t b) { return vaddq_f32(a, b); }
		static inline f32_t f32_sub(f32_t a, f32_t b) { return vsubq_f32(a, b); }
		static inline f32_t f32_mul(f32_t a, f32_t b) { return vmulq_f32(a, b); }
		static inline f32_t f32_div(f32_t a, f32_t b) { return vdivq_f32(a, b); }
		static inline f32_t f32_min(f32_t a, f32_t b) { return vminq_f32(a, b); }
		static inline f32_t f32_max(f32_t a, f32_t b) { return vmaxq_f32(a, b); }
		static inline f32_t f32_floor(f32_t a) { return vrndmq_f32(a); }

		static inline mask_t mask_loadu_u32(const uint32_t* p) { return vld1q_u32(p); }
		static inline mask_t mask_or(mask_t a, mask_t b) { return vorrq_u32(a, b); }
		static inline mask_t f32_cmpeq(f32_t a, f32_t b) { return vceqq_f32(a, b); }
		static inline f32_t  f32_select(mask_t m, f32_t true_v, f32_t false_v) { return vbslq_f32(m, true_v, false_v); }
		static inline f32_t  f32_and_mask(f32_t v, mask_t m) { return vreinterpretq_f32_u32(vandq_u32(vreinterpretq_u32_f32(v), m)); }
		static inline f32_t  f32_andnot_mask(mask_t m, f32_t v) { return vreinterpretq_f32_u32(vbicq_u32(vreinterpretq_u32_f32(v), m)); }

		static inline uint32_t mask_movemask(mask_t m)
		{
			alignas(16) static const uint32_t kBits[4] = { 1u, 2u, 4u, 8u };
			return vaddvq_u32(vandq_u32(m, vld1q_u32(kBits)));
		}

		static inline float f32_hmin(f32_t v, f32_t& bcast_min)
		{
			const float m = vminvq_f32(v);
			bcast_min = vdupq_n_f32(m);
			return m;
		}

		static inline f32_t load_u8_to_f32(const uint8_t* p)
		{
			uint32_t raw = 0;
			memcpy(&raw, p, sizeof(raw));
			const uint8x8_t b = vreinterpret_u8_u32(vdup_n_u32(raw));
			const uint16x8_t u16 = vmovl_u8(b);
			const uint32x4_t u32 = vmovl_u16(vget_low_u16(u16));
			return vcvtq_f32_u32(u32);
		}

		static inline void bbox2_chunk(const uint8_t px[16], uint32_t p0,
			uint8_t* lo0_dst, uint8_t* hi0_dst, uint8_t* lo1_dst, uint8_t* hi1_dst)
		{
			const uint8x16_t ff = vdupq_n_u8(0xFF);
			uint8x16_t lo0 = ff, hi0 = vdupq_n_u8(0);
			uint8x16_t lo1 = ff, hi1 = vdupq_n_u8(0);
			for (uint32_t i = 0; i < 16; i++)
			{
				const uint8x16_t v = vdupq_n_u8(px[i]);
				const uint8x16_t m0 = vld1q_u8(&g_part2_pix_m0_u8[i][p0]);
				const uint8x16_t m1 = veorq_u8(m0, ff);
				lo0 = vminq_u8(lo0, vorrq_u8(v, m1));
				hi0 = vmaxq_u8(hi0, vandq_u8(v, m0));
				lo1 = vminq_u8(lo1, vorrq_u8(v, m0));
				hi1 = vmaxq_u8(hi1, vandq_u8(v, m1));
			}
			vst1q_u8(lo0_dst, lo0);
			vst1q_u8(hi0_dst, hi0);
			vst1q_u8(lo1_dst, lo1);
			vst1q_u8(hi1_dst, hi1);
		}

		static inline void bbox3_chunk(const uint8_t px[16], uint32_t p0,
			uint8_t* lo0_dst, uint8_t* hi0_dst, uint8_t* lo1_dst, uint8_t* hi1_dst, uint8_t* lo2_dst, uint8_t* hi2_dst)
		{
			const uint8x16_t ff = vdupq_n_u8(0xFF);
			uint8x16_t lo0 = ff, hi0 = vdupq_n_u8(0);
			uint8x16_t lo1 = ff, hi1 = vdupq_n_u8(0);
			uint8x16_t lo2 = ff, hi2 = vdupq_n_u8(0);
			for (uint32_t i = 0; i < 16; i++)
			{
				const uint8x16_t v = vdupq_n_u8(px[i]);
				const uint8x16_t m0 = vld1q_u8(&g_part3_pix_m0_u8[i][p0]);
				const uint8x16_t m1 = vld1q_u8(&g_part3_pix_m1_u8[i][p0]);
				const uint8x16_t m2 = vld1q_u8(&g_part3_pix_m2_u8[i][p0]);
				lo0 = vminq_u8(lo0, vorrq_u8(v, veorq_u8(m0, ff)));
				hi0 = vmaxq_u8(hi0, vandq_u8(v, m0));
				lo1 = vminq_u8(lo1, vorrq_u8(v, veorq_u8(m1, ff)));
				hi1 = vmaxq_u8(hi1, vandq_u8(v, m1));
				lo2 = vminq_u8(lo2, vorrq_u8(v, veorq_u8(m2, ff)));
				hi2 = vmaxq_u8(hi2, vandq_u8(v, m2));
			}
			vst1q_u8(lo0_dst, lo0);
			vst1q_u8(hi0_dst, hi0);
			vst1q_u8(lo1_dst, lo1);
			vst1q_u8(hi1_dst, hi1);
			vst1q_u8(lo2_dst, lo2);
			vst1q_u8(hi2_dst, hi2);
		}
	};
#endif // BASISU_BC7E_SIMD_INSTANTIATE_NEON

	// =========================================================================
	// K1: Cross-Partition Estimator (unified traits: 4-wide SSE4.1/NEON, 8-wide AVX2)
	// =========================================================================

	template <typename T, bool Weighted>
	static inline void k1_score_2subset_rgb_batch(
		uint32_t p_base, uint32_t N,
		const float pr[16], const float pg[16], const float pb[16],
		const uint8_t lo0_r[64], const uint8_t hi0_r[64], const uint8_t lo1_r[64], const uint8_t hi1_r[64],
		const uint8_t lo0_g[64], const uint8_t hi0_g[64], const uint8_t lo1_g[64], const uint8_t hi1_g[64],
		const uint8_t lo0_b[64], const uint8_t hi0_b[64], const uint8_t lo1_b[64], const uint8_t hi1_b[64],
		float wr, float wg, float wb,
		uint64_t* out_err)
	{
		using f32 = typename T::f32_t;
		using mask = typename T::mask_t;
		const float nm1 = (float)(N - 1);
		const float inv_n_s = 1.0f / nm1;

		const f32 v_nm1 = T::f32_splat(nm1);
		const f32 v_inv_n = T::f32_splat(inv_n_s);
		const f32 v_bias = T::f32_splat(kDenomBias);
		const f32 v_half = T::f32_splat(0.5f);
		const f32 v_zero = T::f32_zero();
		const f32 v_one = T::f32_splat(1.0f);

		const f32 sr0 = T::load_u8_to_f32(&lo0_r[p_base]), hr0 = T::load_u8_to_f32(&hi0_r[p_base]);
		const f32 sg0 = T::load_u8_to_f32(&lo0_g[p_base]), hg0 = T::load_u8_to_f32(&hi0_g[p_base]);
		const f32 sb0 = T::load_u8_to_f32(&lo0_b[p_base]), hb0 = T::load_u8_to_f32(&hi0_b[p_base]);
		const f32 dir0 = T::f32_sub(hr0, sr0), dig0 = T::f32_sub(hg0, sg0), dib0 = T::f32_sub(hb0, sb0);
		const f32 low0 = T::f32_add(T::f32_add(T::f32_mul(dir0, sr0), T::f32_mul(dig0, sg0)), T::f32_mul(dib0, sb0));
		const f32 high0 = T::f32_add(T::f32_add(T::f32_mul(dir0, hr0), T::f32_mul(dig0, hg0)), T::f32_mul(dib0, hb0));
		const f32 scale0 = T::f32_div(v_nm1, T::f32_add(T::f32_sub(high0, low0), v_bias));

		const f32 sr1 = T::load_u8_to_f32(&lo1_r[p_base]), hr1 = T::load_u8_to_f32(&hi1_r[p_base]);
		const f32 sg1 = T::load_u8_to_f32(&lo1_g[p_base]), hg1 = T::load_u8_to_f32(&hi1_g[p_base]);
		const f32 sb1 = T::load_u8_to_f32(&lo1_b[p_base]), hb1 = T::load_u8_to_f32(&hi1_b[p_base]);
		const f32 dir1 = T::f32_sub(hr1, sr1), dig1 = T::f32_sub(hg1, sg1), dib1 = T::f32_sub(hb1, sb1);
		const f32 low1 = T::f32_add(T::f32_add(T::f32_mul(dir1, sr1), T::f32_mul(dig1, sg1)), T::f32_mul(dib1, sb1));
		const f32 high1 = T::f32_add(T::f32_add(T::f32_mul(dir1, hr1), T::f32_mul(dig1, hg1)), T::f32_mul(dib1, hb1));
		const f32 scale1 = T::f32_div(v_nm1, T::f32_add(T::f32_sub(high1, low1), v_bias));

		f32 err0 = v_zero, err1 = v_zero;
		const f32 v_wr = T::f32_splat(wr), v_wg = T::f32_splat(wg), v_wb = T::f32_splat(wb);

		for (uint32_t i = 0; i < 16; i++)
		{
			const mask m0 = T::mask_loadu_u32(&g_part2_pix_m0_u32[i][p_base]);
			const f32 r = T::f32_splat(pr[i]);
			const f32 g = T::f32_splat(pg[i]);
			const f32 b = T::f32_splat(pb[i]);

			const f32 sr = T::f32_select(m0, sr0, sr1);
			const f32 sg = T::f32_select(m0, sg0, sg1);
			const f32 sb = T::f32_select(m0, sb0, sb1);
			const f32 dir = T::f32_select(m0, dir0, dir1);
			const f32 dig = T::f32_select(m0, dig0, dig1);
			const f32 dib = T::f32_select(m0, dib0, dib1);
			const f32 low = T::f32_select(m0, low0, low1);
			const f32 scale = T::f32_select(m0, scale0, scale1);

			const f32 d = T::f32_add(T::f32_add(T::f32_mul(dir, r), T::f32_mul(dig, g)), T::f32_mul(dib, b));
			f32 s = T::f32_mul(T::f32_floor(T::f32_add(T::f32_mul(T::f32_sub(d, low), scale), v_half)), v_inv_n);
			s = T::f32_min(T::f32_max(s, v_zero), v_one);

			const f32 dr = T::f32_sub(T::f32_add(sr, T::f32_mul(dir, s)), r);
			const f32 dg = T::f32_sub(T::f32_add(sg, T::f32_mul(dig, s)), g);
			const f32 db = T::f32_sub(T::f32_add(sb, T::f32_mul(dib, s)), b);

			f32 pe;
			if constexpr (Weighted)
				pe = T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dr), dr), T::f32_mul(T::f32_mul(v_wg, dg), dg)), T::f32_mul(T::f32_mul(v_wb, db), db));
			else
				pe = T::f32_add(T::f32_add(T::f32_mul(dr, dr), T::f32_mul(dg, dg)), T::f32_mul(db, db));

			err0 = T::f32_add(err0, T::f32_and_mask(pe, m0));
			err1 = T::f32_add(err1, T::f32_andnot_mask(m0, pe));
		}

		alignas(32) float e0[T::kF32Width], e1[T::kF32Width];
		T::f32_storeu(e0, err0);
		T::f32_storeu(e1, err1);
		for (uint32_t k = 0; k < T::kF32Width; k++)
			out_err[k] = (uint64_t)(int64_t)e0[k] + (uint64_t)(int64_t)e1[k];
	}

	template <typename T, bool Weighted>
	static inline void k1_score_2subset_mode7_batch(
		uint32_t p_base,
		const float pr[16], const float pg[16], const float pb[16], const float pa[16],
		const uint8_t lo0_r[64], const uint8_t hi0_r[64], const uint8_t lo1_r[64], const uint8_t hi1_r[64],
		const uint8_t lo0_g[64], const uint8_t hi0_g[64], const uint8_t lo1_g[64], const uint8_t hi1_g[64],
		const uint8_t lo0_b[64], const uint8_t hi0_b[64], const uint8_t lo1_b[64], const uint8_t hi1_b[64],
		const uint8_t lo0_a[64], const uint8_t hi0_a[64], const uint8_t lo1_a[64], const uint8_t hi1_a[64],
		float wr, float wg, float wb, float wa,
		uint64_t* out_err)
	{
		using f32 = typename T::f32_t;
		using mask = typename T::mask_t;
		const f32 v_nm1 = T::f32_splat(3.0f);
		const f32 v_inv_n = T::f32_splat(1.0f / 3.0f);
		const f32 v_bias = T::f32_splat(kDenomBias);
		const f32 v_half = T::f32_splat(0.5f);
		const f32 v_zero = T::f32_zero();
		const f32 v_one = T::f32_splat(1.0f);

		const f32 sr0 = T::load_u8_to_f32(&lo0_r[p_base]), hr0 = T::load_u8_to_f32(&hi0_r[p_base]);
		const f32 sg0 = T::load_u8_to_f32(&lo0_g[p_base]), hg0 = T::load_u8_to_f32(&hi0_g[p_base]);
		const f32 sb0 = T::load_u8_to_f32(&lo0_b[p_base]), hb0 = T::load_u8_to_f32(&hi0_b[p_base]);
		const f32 sa0 = T::load_u8_to_f32(&lo0_a[p_base]), ha0 = T::load_u8_to_f32(&hi0_a[p_base]);
		const f32 dir0 = T::f32_sub(hr0, sr0), dig0 = T::f32_sub(hg0, sg0), dib0 = T::f32_sub(hb0, sb0), dia0 = T::f32_sub(ha0, sa0);
		const f32 low0 = T::f32_add(T::f32_add(T::f32_add(T::f32_mul(dir0, sr0), T::f32_mul(dig0, sg0)), T::f32_mul(dib0, sb0)), T::f32_mul(dia0, sa0));
		const f32 high0 = T::f32_add(T::f32_add(T::f32_add(T::f32_mul(dir0, hr0), T::f32_mul(dig0, hg0)), T::f32_mul(dib0, hb0)), T::f32_mul(dia0, ha0));
		const f32 scale0 = T::f32_div(v_nm1, T::f32_add(T::f32_sub(high0, low0), v_bias));

		const f32 sr1 = T::load_u8_to_f32(&lo1_r[p_base]), hr1 = T::load_u8_to_f32(&hi1_r[p_base]);
		const f32 sg1 = T::load_u8_to_f32(&lo1_g[p_base]), hg1 = T::load_u8_to_f32(&hi1_g[p_base]);
		const f32 sb1 = T::load_u8_to_f32(&lo1_b[p_base]), hb1 = T::load_u8_to_f32(&hi1_b[p_base]);
		const f32 sa1 = T::load_u8_to_f32(&lo1_a[p_base]), ha1 = T::load_u8_to_f32(&hi1_a[p_base]);
		const f32 dir1 = T::f32_sub(hr1, sr1), dig1 = T::f32_sub(hg1, sg1), dib1 = T::f32_sub(hb1, sb1), dia1 = T::f32_sub(ha1, sa1);
		const f32 low1 = T::f32_add(T::f32_add(T::f32_add(T::f32_mul(dir1, sr1), T::f32_mul(dig1, sg1)), T::f32_mul(dib1, sb1)), T::f32_mul(dia1, sa1));
		const f32 high1 = T::f32_add(T::f32_add(T::f32_add(T::f32_mul(dir1, hr1), T::f32_mul(dig1, hg1)), T::f32_mul(dib1, hb1)), T::f32_mul(dia1, ha1));
		const f32 scale1 = T::f32_div(v_nm1, T::f32_add(T::f32_sub(high1, low1), v_bias));

		f32 err0 = v_zero, err1 = v_zero;
		const f32 v_wr = T::f32_splat(wr), v_wg = T::f32_splat(wg), v_wb = T::f32_splat(wb), v_wa = T::f32_splat(wa);

		for (uint32_t i = 0; i < 16; i++)
		{
			const mask m0 = T::mask_loadu_u32(&g_part2_pix_m0_u32[i][p_base]);
			const f32 r = T::f32_splat(pr[i]);
			const f32 g = T::f32_splat(pg[i]);
			const f32 b = T::f32_splat(pb[i]);
			const f32 a = T::f32_splat(pa[i]);

			const f32 sr = T::f32_select(m0, sr0, sr1);
			const f32 sg = T::f32_select(m0, sg0, sg1);
			const f32 sb = T::f32_select(m0, sb0, sb1);
			const f32 sa = T::f32_select(m0, sa0, sa1);
			const f32 dir = T::f32_select(m0, dir0, dir1);
			const f32 dig = T::f32_select(m0, dig0, dig1);
			const f32 dib = T::f32_select(m0, dib0, dib1);
			const f32 dia = T::f32_select(m0, dia0, dia1);
			const f32 low = T::f32_select(m0, low0, low1);
			const f32 scale = T::f32_select(m0, scale0, scale1);

			const f32 d = T::f32_add(T::f32_add(T::f32_add(T::f32_mul(dir, r), T::f32_mul(dig, g)), T::f32_mul(dib, b)), T::f32_mul(dia, a));
			f32 s = T::f32_mul(T::f32_floor(T::f32_add(T::f32_mul(T::f32_sub(d, low), scale), v_half)), v_inv_n);
			s = T::f32_min(T::f32_max(s, v_zero), v_one);

			const f32 dr = T::f32_sub(T::f32_add(sr, T::f32_mul(dir, s)), r);
			const f32 dg = T::f32_sub(T::f32_add(sg, T::f32_mul(dig, s)), g);
			const f32 db = T::f32_sub(T::f32_add(sb, T::f32_mul(dib, s)), b);
			const f32 da = T::f32_sub(T::f32_add(sa, T::f32_mul(dia, s)), a);

			f32 pe;
			if constexpr (Weighted)
				pe = T::f32_add(T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dr), dr), T::f32_mul(T::f32_mul(v_wg, dg), dg)), T::f32_mul(T::f32_mul(v_wb, db), db)), T::f32_mul(T::f32_mul(v_wa, da), da));
			else
				pe = T::f32_add(T::f32_add(T::f32_add(T::f32_mul(dr, dr), T::f32_mul(dg, dg)), T::f32_mul(db, db)), T::f32_mul(da, da));

			err0 = T::f32_add(err0, T::f32_and_mask(pe, m0));
			err1 = T::f32_add(err1, T::f32_andnot_mask(m0, pe));
		}

		alignas(32) float e0[T::kF32Width], e1[T::kF32Width];
		T::f32_storeu(e0, err0);
		T::f32_storeu(e1, err1);
		for (uint32_t k = 0; k < T::kF32Width; k++)
			out_err[k] = (uint64_t)(int64_t)e0[k] + (uint64_t)(int64_t)e1[k];
	}

	template <typename T, bool Weighted>
	static inline void k1_score_3subset_rgb_batch(
		uint32_t p_base, uint32_t N,
		const float pr[16], const float pg[16], const float pb[16],
		const uint8_t lo0_r[64], const uint8_t hi0_r[64], const uint8_t lo1_r[64], const uint8_t hi1_r[64], const uint8_t lo2_r[64], const uint8_t hi2_r[64],
		const uint8_t lo0_g[64], const uint8_t hi0_g[64], const uint8_t lo1_g[64], const uint8_t hi1_g[64], const uint8_t lo2_g[64], const uint8_t hi2_g[64],
		const uint8_t lo0_b[64], const uint8_t hi0_b[64], const uint8_t lo1_b[64], const uint8_t hi1_b[64], const uint8_t lo2_b[64], const uint8_t hi2_b[64],
		float wr, float wg, float wb,
		uint64_t* out_err)
	{
		using f32 = typename T::f32_t;
		using mask = typename T::mask_t;
		const float nm1 = (float)(N - 1);
		const float inv_n_s = 1.0f / nm1;

		const f32 v_nm1 = T::f32_splat(nm1);
		const f32 v_inv_n = T::f32_splat(inv_n_s);
		const f32 v_bias = T::f32_splat(kDenomBias);
		const f32 v_half = T::f32_splat(0.5f);
		const f32 v_zero = T::f32_zero();
		const f32 v_one = T::f32_splat(1.0f);

		const f32 sr0 = T::load_u8_to_f32(&lo0_r[p_base]), hr0 = T::load_u8_to_f32(&hi0_r[p_base]);
		const f32 sg0 = T::load_u8_to_f32(&lo0_g[p_base]), hg0 = T::load_u8_to_f32(&hi0_g[p_base]);
		const f32 sb0 = T::load_u8_to_f32(&lo0_b[p_base]), hb0 = T::load_u8_to_f32(&hi0_b[p_base]);
		const f32 dir0 = T::f32_sub(hr0, sr0), dig0 = T::f32_sub(hg0, sg0), dib0 = T::f32_sub(hb0, sb0);
		const f32 low0 = T::f32_add(T::f32_add(T::f32_mul(dir0, sr0), T::f32_mul(dig0, sg0)), T::f32_mul(dib0, sb0));
		const f32 high0 = T::f32_add(T::f32_add(T::f32_mul(dir0, hr0), T::f32_mul(dig0, hg0)), T::f32_mul(dib0, hb0));
		const f32 scale0 = T::f32_div(v_nm1, T::f32_add(T::f32_sub(high0, low0), v_bias));

		const f32 sr1 = T::load_u8_to_f32(&lo1_r[p_base]), hr1 = T::load_u8_to_f32(&hi1_r[p_base]);
		const f32 sg1 = T::load_u8_to_f32(&lo1_g[p_base]), hg1 = T::load_u8_to_f32(&hi1_g[p_base]);
		const f32 sb1 = T::load_u8_to_f32(&lo1_b[p_base]), hb1 = T::load_u8_to_f32(&hi1_b[p_base]);
		const f32 dir1 = T::f32_sub(hr1, sr1), dig1 = T::f32_sub(hg1, sg1), dib1 = T::f32_sub(hb1, sb1);
		const f32 low1 = T::f32_add(T::f32_add(T::f32_mul(dir1, sr1), T::f32_mul(dig1, sg1)), T::f32_mul(dib1, sb1));
		const f32 high1 = T::f32_add(T::f32_add(T::f32_mul(dir1, hr1), T::f32_mul(dig1, hg1)), T::f32_mul(dib1, hb1));
		const f32 scale1 = T::f32_div(v_nm1, T::f32_add(T::f32_sub(high1, low1), v_bias));

		const f32 sr2 = T::load_u8_to_f32(&lo2_r[p_base]), hr2 = T::load_u8_to_f32(&hi2_r[p_base]);
		const f32 sg2 = T::load_u8_to_f32(&lo2_g[p_base]), hg2 = T::load_u8_to_f32(&hi2_g[p_base]);
		const f32 sb2 = T::load_u8_to_f32(&lo2_b[p_base]), hb2 = T::load_u8_to_f32(&hi2_b[p_base]);
		const f32 dir2 = T::f32_sub(hr2, sr2), dig2 = T::f32_sub(hg2, sg2), dib2 = T::f32_sub(hb2, sb2);
		const f32 low2 = T::f32_add(T::f32_add(T::f32_mul(dir2, sr2), T::f32_mul(dig2, sg2)), T::f32_mul(dib2, sb2));
		const f32 high2 = T::f32_add(T::f32_add(T::f32_mul(dir2, hr2), T::f32_mul(dig2, hg2)), T::f32_mul(dib2, hb2));
		const f32 scale2 = T::f32_div(v_nm1, T::f32_add(T::f32_sub(high2, low2), v_bias));

		f32 err0 = v_zero, err1 = v_zero, err2 = v_zero;
		const f32 v_wr = T::f32_splat(wr), v_wg = T::f32_splat(wg), v_wb = T::f32_splat(wb);

		for (uint32_t i = 0; i < 16; i++)
		{
			const mask m0 = T::mask_loadu_u32(&g_part3_pix_m0_u32[i][p_base]);
			const mask m1 = T::mask_loadu_u32(&g_part3_pix_m1_u32[i][p_base]);
			const f32 r = T::f32_splat(pr[i]);
			const f32 g = T::f32_splat(pg[i]);
			const f32 b = T::f32_splat(pb[i]);

			const f32 sr = T::f32_select(m0, sr0, T::f32_select(m1, sr1, sr2));
			const f32 sg = T::f32_select(m0, sg0, T::f32_select(m1, sg1, sg2));
			const f32 sb = T::f32_select(m0, sb0, T::f32_select(m1, sb1, sb2));
			const f32 dir = T::f32_select(m0, dir0, T::f32_select(m1, dir1, dir2));
			const f32 dig = T::f32_select(m0, dig0, T::f32_select(m1, dig1, dig2));
			const f32 dib = T::f32_select(m0, dib0, T::f32_select(m1, dib1, dib2));
			const f32 low = T::f32_select(m0, low0, T::f32_select(m1, low1, low2));
			const f32 scale = T::f32_select(m0, scale0, T::f32_select(m1, scale1, scale2));

			const f32 d = T::f32_add(T::f32_add(T::f32_mul(dir, r), T::f32_mul(dig, g)), T::f32_mul(dib, b));
			f32 s = T::f32_mul(T::f32_floor(T::f32_add(T::f32_mul(T::f32_sub(d, low), scale), v_half)), v_inv_n);
			s = T::f32_min(T::f32_max(s, v_zero), v_one);

			const f32 dr = T::f32_sub(T::f32_add(sr, T::f32_mul(dir, s)), r);
			const f32 dg = T::f32_sub(T::f32_add(sg, T::f32_mul(dig, s)), g);
			const f32 db = T::f32_sub(T::f32_add(sb, T::f32_mul(dib, s)), b);

			f32 pe;
			if constexpr (Weighted)
				pe = T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dr), dr), T::f32_mul(T::f32_mul(v_wg, dg), dg)), T::f32_mul(T::f32_mul(v_wb, db), db));
			else
				pe = T::f32_add(T::f32_add(T::f32_mul(dr, dr), T::f32_mul(dg, dg)), T::f32_mul(db, db));

			err0 = T::f32_add(err0, T::f32_and_mask(pe, m0));
			err1 = T::f32_add(err1, T::f32_and_mask(pe, m1));
			err2 = T::f32_add(err2, T::f32_andnot_mask(T::mask_or(m0, m1), pe));
		}

		alignas(32) float e0[T::kF32Width], e1[T::kF32Width], e2[T::kF32Width];
		T::f32_storeu(e0, err0);
		T::f32_storeu(e1, err1);
		T::f32_storeu(e2, err2);
		for (uint32_t k = 0; k < T::kF32Width; k++)
			out_err[k] = (uint64_t)(int64_t)e0[k] + (uint64_t)(int64_t)e1[k] + (uint64_t)(int64_t)e2[k];
	}

	template <typename T>
	static uint32_t k1_estimate_partition_impl(
		uint32_t mode, uint32_t total_subsets, uint32_t total_partitions, uint32_t N,
		const int32_t* pPixelsRGBA_i32,
		bool weighted, float wr, float wg, float wb, float wa)
	{
		assert((total_partitions <= 64) && ((total_subsets == 2) || (total_subsets == 3)));
		uint8_t pr_u8[16], pg_u8[16], pb_u8[16], pa_u8[16];
		float pr[16], pg[16], pb[16], pa[16];
		for (uint32_t i = 0; i < 16; i++)
		{
			const int32_t r = pPixelsRGBA_i32[i * 4 + 0];
			const int32_t g = pPixelsRGBA_i32[i * 4 + 1];
			const int32_t b = pPixelsRGBA_i32[i * 4 + 2];
			const int32_t a = pPixelsRGBA_i32[i * 4 + 3];
			pr_u8[i] = (uint8_t)r; pr[i] = (float)r;
			pg_u8[i] = (uint8_t)g; pg[i] = (float)g;
			pb_u8[i] = (uint8_t)b; pb[i] = (float)b;
			pa_u8[i] = (uint8_t)a; pa[i] = (float)a;
		}

		uint64_t best_err = UINT64_MAX;
		uint32_t best_partition = 0;
		const uint32_t STEP = T::kF32Width;
		const uint32_t BBOX_STEP = T::kU8Width;
		static_assert(((T::kU8Width % T::kF32Width) == 0) && ((64 % T::kU8Width) == 0), "BBOX_STEP must be a multiple of STEP and divide 64");

		if (total_subsets == 2)
		{
			alignas(32) uint8_t lo0_r[64], hi0_r[64], lo1_r[64], hi1_r[64];
			alignas(32) uint8_t lo0_g[64], hi0_g[64], lo1_g[64], hi1_g[64];
			alignas(32) uint8_t lo0_b[64], hi0_b[64], lo1_b[64], hi1_b[64];
			alignas(32) uint8_t lo0_a[64], hi0_a[64], lo1_a[64], hi1_a[64];

			const bool is_mode7 = (mode == 7);
			uint32_t bbox_done = 0;

			for (uint32_t p = 0; p < total_partitions; p += STEP)
			{
				if (p >= bbox_done)
				{
					T::bbox2_chunk(pr_u8, p, &lo0_r[p], &hi0_r[p], &lo1_r[p], &hi1_r[p]);
					T::bbox2_chunk(pg_u8, p, &lo0_g[p], &hi0_g[p], &lo1_g[p], &hi1_g[p]);
					T::bbox2_chunk(pb_u8, p, &lo0_b[p], &hi0_b[p], &lo1_b[p], &hi1_b[p]);
					if (is_mode7)
						T::bbox2_chunk(pa_u8, p, &lo0_a[p], &hi0_a[p], &lo1_a[p], &hi1_a[p]);
					bbox_done = p + BBOX_STEP;
				}

				uint64_t errs[T::kF32Width];
				if (is_mode7)
				{
					if (weighted)
						k1_score_2subset_mode7_batch<T, true>(p, pr, pg, pb, pa, lo0_r, hi0_r, lo1_r, hi1_r, lo0_g, hi0_g, lo1_g, hi1_g, lo0_b, hi0_b, lo1_b, hi1_b, lo0_a, hi0_a, lo1_a, hi1_a, wr, wg, wb, wa, errs);
					else
						k1_score_2subset_mode7_batch<T, false>(p, pr, pg, pb, pa, lo0_r, hi0_r, lo1_r, hi1_r, lo0_g, hi0_g, lo1_g, hi1_g, lo0_b, hi0_b, lo1_b, hi1_b, lo0_a, hi0_a, lo1_a, hi1_a, wr, wg, wb, wa, errs);
				}
				else
				{
					if (weighted)
						k1_score_2subset_rgb_batch<T, true>(p, N, pr, pg, pb, lo0_r, hi0_r, lo1_r, hi1_r, lo0_g, hi0_g, lo1_g, hi1_g, lo0_b, hi0_b, lo1_b, hi1_b, wr, wg, wb, errs);
					else
						k1_score_2subset_rgb_batch<T, false>(p, N, pr, pg, pb, lo0_r, hi0_r, lo1_r, hi1_r, lo0_g, hi0_g, lo1_g, hi1_g, lo0_b, hi0_b, lo1_b, hi1_b, wr, wg, wb, errs);
				}

				const uint32_t lim = bc7e_simd_minu(STEP, total_partitions - p);
				for (uint32_t k = 0; k < lim; k++)
				{
					const uint32_t part = p + k;
					if (errs[k] < best_err)
					{
						best_err = errs[k];
						best_partition = part;
						if (!best_err)
							return best_partition;
					}
					if ((part == kCheckerboardPartitionIndex) && (best_partition != kCheckerboardPartitionIndex))
						return best_partition;
				}
			}
		}
		else
		{
			alignas(32) uint8_t lo0_r[64], hi0_r[64], lo1_r[64], hi1_r[64], lo2_r[64], hi2_r[64];
			alignas(32) uint8_t lo0_g[64], hi0_g[64], lo1_g[64], hi1_g[64], lo2_g[64], hi2_g[64];
			alignas(32) uint8_t lo0_b[64], hi0_b[64], lo1_b[64], hi1_b[64], lo2_b[64], hi2_b[64];

			for (uint32_t p0 = 0; p0 < total_partitions; p0 += BBOX_STEP)
			{
				T::bbox3_chunk(pr_u8, p0, &lo0_r[p0], &hi0_r[p0], &lo1_r[p0], &hi1_r[p0], &lo2_r[p0], &hi2_r[p0]);
				T::bbox3_chunk(pg_u8, p0, &lo0_g[p0], &hi0_g[p0], &lo1_g[p0], &hi1_g[p0], &lo2_g[p0], &hi2_g[p0]);
				T::bbox3_chunk(pb_u8, p0, &lo0_b[p0], &hi0_b[p0], &lo1_b[p0], &hi1_b[p0], &lo2_b[p0], &hi2_b[p0]);
			}

			for (uint32_t p = 0; p < total_partitions; p += STEP)
			{
				uint64_t errs[T::kF32Width];
				if (weighted)
					k1_score_3subset_rgb_batch<T, true>(p, N, pr, pg, pb, lo0_r, hi0_r, lo1_r, hi1_r, lo2_r, hi2_r, lo0_g, hi0_g, lo1_g, hi1_g, lo2_g, hi2_g, lo0_b, hi0_b, lo1_b, hi1_b, lo2_b, hi2_b, wr, wg, wb, errs);
				else
					k1_score_3subset_rgb_batch<T, false>(p, N, pr, pg, pb, lo0_r, hi0_r, lo1_r, hi1_r, lo2_r, hi2_r, lo0_g, hi0_g, lo1_g, hi1_g, lo2_g, hi2_g, lo0_b, hi0_b, lo1_b, hi1_b, lo2_b, hi2_b, wr, wg, wb, errs);

				const uint32_t lim = bc7e_simd_minu(STEP, total_partitions - p);
				for (uint32_t k = 0; k < lim; k++)
				{
					const uint32_t part = p + k;
					if (errs[k] < best_err)
					{
						best_err = errs[k];
						best_partition = part;
						if (!best_err)
							return best_partition;
					}
				}
			}
		}

		return best_partition;
	}

	template <typename T>
	static void k1_estimate_partition_scores_impl(
		uint32_t mode, uint32_t total_subsets, uint32_t total_partitions, uint32_t N,
		const int32_t* pPixelsRGBA_i32,
		bool weighted, float wr, float wg, float wb, float wa,
		uint64_t out_errs[64])
	{
		assert((total_partitions <= 64) && ((total_subsets == 2) || (total_subsets == 3)));
		uint8_t pr_u8[16], pg_u8[16], pb_u8[16], pa_u8[16];
		float pr[16], pg[16], pb[16], pa[16];
		for (uint32_t i = 0; i < 16; i++)
		{
			const int32_t r = pPixelsRGBA_i32[i * 4 + 0];
			const int32_t g = pPixelsRGBA_i32[i * 4 + 1];
			const int32_t b = pPixelsRGBA_i32[i * 4 + 2];
			const int32_t a = pPixelsRGBA_i32[i * 4 + 3];
			pr_u8[i] = (uint8_t)r; pr[i] = (float)r;
			pg_u8[i] = (uint8_t)g; pg[i] = (float)g;
			pb_u8[i] = (uint8_t)b; pb[i] = (float)b;
			pa_u8[i] = (uint8_t)a; pa[i] = (float)a;
		}

		const uint32_t STEP = T::kF32Width;
		const uint32_t BBOX_STEP = T::kU8Width;
		static_assert(((T::kU8Width % T::kF32Width) == 0) && ((64 % T::kU8Width) == 0), "BBOX_STEP must be a multiple of STEP and divide 64");

		if (total_subsets == 2)
		{
			alignas(32) uint8_t lo0_r[64], hi0_r[64], lo1_r[64], hi1_r[64];
			alignas(32) uint8_t lo0_g[64], hi0_g[64], lo1_g[64], hi1_g[64];
			alignas(32) uint8_t lo0_b[64], hi0_b[64], lo1_b[64], hi1_b[64];
			alignas(32) uint8_t lo0_a[64], hi0_a[64], lo1_a[64], hi1_a[64];

			const bool is_mode7 = (mode == 7);
			for (uint32_t p0 = 0; p0 < total_partitions; p0 += BBOX_STEP)
			{
				T::bbox2_chunk(pr_u8, p0, &lo0_r[p0], &hi0_r[p0], &lo1_r[p0], &hi1_r[p0]);
				T::bbox2_chunk(pg_u8, p0, &lo0_g[p0], &hi0_g[p0], &lo1_g[p0], &hi1_g[p0]);
				T::bbox2_chunk(pb_u8, p0, &lo0_b[p0], &hi0_b[p0], &lo1_b[p0], &hi1_b[p0]);
				if (is_mode7)
					T::bbox2_chunk(pa_u8, p0, &lo0_a[p0], &hi0_a[p0], &lo1_a[p0], &hi1_a[p0]);
			}

			for (uint32_t p = 0; p < total_partitions; p += STEP)
			{
				assert(p + STEP <= 64);
				uint64_t* dst = &out_errs[p];
				if (is_mode7)
				{
					if (weighted)
						k1_score_2subset_mode7_batch<T, true>(p, pr, pg, pb, pa, lo0_r, hi0_r, lo1_r, hi1_r, lo0_g, hi0_g, lo1_g, hi1_g, lo0_b, hi0_b, lo1_b, hi1_b, lo0_a, hi0_a, lo1_a, hi1_a, wr, wg, wb, wa, dst);
					else
						k1_score_2subset_mode7_batch<T, false>(p, pr, pg, pb, pa, lo0_r, hi0_r, lo1_r, hi1_r, lo0_g, hi0_g, lo1_g, hi1_g, lo0_b, hi0_b, lo1_b, hi1_b, lo0_a, hi0_a, lo1_a, hi1_a, wr, wg, wb, wa, dst);
				}
				else
				{
					if (weighted)
						k1_score_2subset_rgb_batch<T, true>(p, N, pr, pg, pb, lo0_r, hi0_r, lo1_r, hi1_r, lo0_g, hi0_g, lo1_g, hi1_g, lo0_b, hi0_b, lo1_b, hi1_b, wr, wg, wb, dst);
					else
						k1_score_2subset_rgb_batch<T, false>(p, N, pr, pg, pb, lo0_r, hi0_r, lo1_r, hi1_r, lo0_g, hi0_g, lo1_g, hi1_g, lo0_b, hi0_b, lo1_b, hi1_b, wr, wg, wb, dst);
				}
			}
		}
		else
		{
			alignas(32) uint8_t lo0_r[64], hi0_r[64], lo1_r[64], hi1_r[64], lo2_r[64], hi2_r[64];
			alignas(32) uint8_t lo0_g[64], hi0_g[64], lo1_g[64], hi1_g[64], lo2_g[64], hi2_g[64];
			alignas(32) uint8_t lo0_b[64], hi0_b[64], lo1_b[64], hi1_b[64], lo2_b[64], hi2_b[64];

			for (uint32_t p0 = 0; p0 < total_partitions; p0 += BBOX_STEP)
			{
				T::bbox3_chunk(pr_u8, p0, &lo0_r[p0], &hi0_r[p0], &lo1_r[p0], &hi1_r[p0], &lo2_r[p0], &hi2_r[p0]);
				T::bbox3_chunk(pg_u8, p0, &lo0_g[p0], &hi0_g[p0], &lo1_g[p0], &hi1_g[p0], &lo2_g[p0], &hi2_g[p0]);
				T::bbox3_chunk(pb_u8, p0, &lo0_b[p0], &hi0_b[p0], &lo1_b[p0], &hi1_b[p0], &lo2_b[p0], &hi2_b[p0]);
			}

			for (uint32_t p = 0; p < total_partitions; p += STEP)
			{
				assert(p + STEP <= 64);
				uint64_t* dst = &out_errs[p];
				if (weighted)
					k1_score_3subset_rgb_batch<T, true>(p, N, pr, pg, pb, lo0_r, hi0_r, lo1_r, hi1_r, lo2_r, hi2_r, lo0_g, hi0_g, lo1_g, hi1_g, lo2_g, hi2_g, lo0_b, hi0_b, lo1_b, hi1_b, lo2_b, hi2_b, wr, wg, wb, dst);
				else
					k1_score_3subset_rgb_batch<T, false>(p, N, pr, pg, pb, lo0_r, hi0_r, lo1_r, hi1_r, lo2_r, hi2_r, lo0_g, hi0_g, lo1_g, hi1_g, lo2_g, hi2_g, lo0_b, hi0_b, lo1_b, hi1_b, lo2_b, hi2_b, wr, wg, wb, dst);
			}
		}
	}

	// =========================================================================
	// K2: evaluate_solution() SIMD inner loops (all modes & metrics, bit-exact)
	// =========================================================================

	// Linear N=4 (highest tie wins via bsr32; 4-wide only).
	template <typename T>
	[[maybe_unused]] static float k2_eval_linear_n4_impl(
		uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const float wcR[4], const float wcG[4], const float wcB[4], const float wcA[4],
		float wr, float wg, float wb, float wa,
		int32_t* pSelectors_temp)
	{
		using f32 = typename T::f32_t;
		const f32 v_wcR = T::f32_loadu(wcR);
		const f32 v_wcG = T::f32_loadu(wcG);
		const f32 v_wcB = T::f32_loadu(wcB);
		const f32 v_wcA = has_alpha ? T::f32_loadu(wcA) : T::f32_zero();
		const f32 v_wr = T::f32_splat(wr), v_wg = T::f32_splat(wg), v_wb = T::f32_splat(wb), v_wa = T::f32_splat(wa);

		float total_errf = 0.0f;
		for (uint32_t i = 0; i < num_pixels; i++)
		{
			const int32_t* px = pPixelsRGBA_i32 + i * 4;
			const f32 dr = T::f32_sub(v_wcR, T::f32_splat((float)px[0]));
			const f32 dg = T::f32_sub(v_wcG, T::f32_splat((float)px[1]));
			const f32 db = T::f32_sub(v_wcB, T::f32_splat((float)px[2]));
			f32 e0 = T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dr), dr), T::f32_mul(T::f32_mul(v_wg, dg), dg)), T::f32_mul(T::f32_mul(v_wb, db), db));
			if (has_alpha)
			{
				const f32 da = T::f32_sub(v_wcA, T::f32_splat((float)px[3]));
				e0 = T::f32_add(e0, T::f32_mul(T::f32_mul(v_wa, da), da));
			}
			f32 vmin;
			const float best_e = T::f32_hmin(e0, vmin);
			const uint32_t m = T::mask_movemask(T::f32_cmpeq(e0, vmin));
			total_errf += best_e;
			pSelectors_temp[i] = (int32_t)bc7e_simd_bsr32(m);
		}
		return total_errf;
	}

	// Linear N=8 (highest tie wins via bsr32; 8-wide AVX2 or 2x4-wide SSE4.1/NEON).
	template <typename T>
	static float k2_eval_linear_n8_impl(
		uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const float wcR[8], const float wcG[8], const float wcB[8], const float wcA[8],
		float wr, float wg, float wb, float wa,
		int32_t* pSelectors_temp)
	{
		using f32 = typename T::f32_t;
		const f32 v_wr = T::f32_splat(wr), v_wg = T::f32_splat(wg), v_wb = T::f32_splat(wb), v_wa = T::f32_splat(wa);
		float total_errf = 0.0f;

		if constexpr (T::kF32Width == 8)
		{
			const f32 v_wcR = T::f32_loadu(wcR);
			const f32 v_wcG = T::f32_loadu(wcG);
			const f32 v_wcB = T::f32_loadu(wcB);
			const f32 v_wcA = has_alpha ? T::f32_loadu(wcA) : T::f32_zero();
			for (uint32_t i = 0; i < num_pixels; i++)
			{
				const int32_t* px = pPixelsRGBA_i32 + i * 4;
				const f32 dr = T::f32_sub(v_wcR, T::f32_splat((float)px[0]));
				const f32 dg = T::f32_sub(v_wcG, T::f32_splat((float)px[1]));
				const f32 db = T::f32_sub(v_wcB, T::f32_splat((float)px[2]));
				f32 err = T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dr), dr), T::f32_mul(T::f32_mul(v_wg, dg), dg)), T::f32_mul(T::f32_mul(v_wb, db), db));
				if (has_alpha)
				{
					const f32 da = T::f32_sub(v_wcA, T::f32_splat((float)px[3]));
					err = T::f32_add(err, T::f32_mul(T::f32_mul(v_wa, da), da));
				}
				f32 vmin;
				const float best_e = T::f32_hmin(err, vmin);
				const uint32_t m = T::mask_movemask(T::f32_cmpeq(err, vmin));
				total_errf += best_e;
				pSelectors_temp[i] = (int32_t)bc7e_simd_bsr32(m);
			}
		}
		else
		{
			const f32 v_wcR0 = T::f32_loadu(wcR + 0), v_wcR1 = T::f32_loadu(wcR + 4);
			const f32 v_wcG0 = T::f32_loadu(wcG + 0), v_wcG1 = T::f32_loadu(wcG + 4);
			const f32 v_wcB0 = T::f32_loadu(wcB + 0), v_wcB1 = T::f32_loadu(wcB + 4);
			const f32 v_wcA0 = has_alpha ? T::f32_loadu(wcA + 0) : T::f32_zero();
			const f32 v_wcA1 = has_alpha ? T::f32_loadu(wcA + 4) : T::f32_zero();
			for (uint32_t i = 0; i < num_pixels; i++)
			{
				const int32_t* px = pPixelsRGBA_i32 + i * 4;
				const f32 pr = T::f32_splat((float)px[0]);
				const f32 pg = T::f32_splat((float)px[1]);
				const f32 pb = T::f32_splat((float)px[2]);
				const f32 dr0 = T::f32_sub(v_wcR0, pr), dg0 = T::f32_sub(v_wcG0, pg), db0 = T::f32_sub(v_wcB0, pb);
				f32 e0 = T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dr0), dr0), T::f32_mul(T::f32_mul(v_wg, dg0), dg0)), T::f32_mul(T::f32_mul(v_wb, db0), db0));
				const f32 dr1 = T::f32_sub(v_wcR1, pr), dg1 = T::f32_sub(v_wcG1, pg), db1 = T::f32_sub(v_wcB1, pb);
				f32 e1 = T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dr1), dr1), T::f32_mul(T::f32_mul(v_wg, dg1), dg1)), T::f32_mul(T::f32_mul(v_wb, db1), db1));
				if (has_alpha)
				{
					const f32 pa = T::f32_splat((float)px[3]);
					const f32 da0 = T::f32_sub(v_wcA0, pa), da1 = T::f32_sub(v_wcA1, pa);
					e0 = T::f32_add(e0, T::f32_mul(T::f32_mul(v_wa, da0), da0));
					e1 = T::f32_add(e1, T::f32_mul(T::f32_mul(v_wa, da1), da1));
				}
				f32 vmin;
				const float best_e = T::f32_hmin(T::f32_min(e0, e1), vmin);
				const uint32_t m = T::mask_movemask(T::f32_cmpeq(e0, vmin)) | (T::mask_movemask(T::f32_cmpeq(e1, vmin)) << 4);
				total_errf += best_e;
				pSelectors_temp[i] = (int32_t)bc7e_simd_bsr32(m);
			}
		}
		return total_errf;
	}

	// Perceptual N=4 (lowest tie wins via ctz32; 4-wide only).
	template <typename T>
	[[maybe_unused]] static float k2_eval_perceptual_n4_impl(
		uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const float wcY[4], const float wcCr[4], const float wcCb[4], const float wcA[4],
		float wr, float wg, float wb, float wa,
		int32_t* pSelectors_temp)
	{
		using f32 = typename T::f32_t;
		const f32 y0 = T::f32_loadu(wcY), cr0 = T::f32_loadu(wcCr), cb0 = T::f32_loadu(wcCb);
		const f32 a0v = has_alpha ? T::f32_loadu(wcA) : T::f32_zero();
		const f32 v_wr = T::f32_splat(wr), v_wg = T::f32_splat(wg), v_wb = T::f32_splat(wb), v_wa = T::f32_splat(wa);

		float total_errf = 0.0f;
		for (uint32_t i = 0; i < num_pixels; i++)
		{
			const int32_t* px = pPixelsRGBA_i32 + i * 4;
			const float r = (float)px[0], g = (float)px[1], b = (float)px[2];
			const float y = r * .2126f + g * .7152f + b * .0722f;
			const f32 dl = T::f32_sub(T::f32_splat(y), y0);
			const f32 dcr = T::f32_sub(T::f32_splat(r - y), cr0);
			const f32 dcb = T::f32_sub(T::f32_splat(b - y), cb0);
			f32 e0 = T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dl), dl), T::f32_mul(T::f32_mul(v_wg, dcr), dcr)), T::f32_mul(T::f32_mul(v_wb, dcb), dcb));
			if (has_alpha)
			{
				const f32 da = T::f32_sub(T::f32_splat((float)px[3]), a0v);
				e0 = T::f32_add(e0, T::f32_mul(T::f32_mul(v_wa, da), da));
			}
			f32 vmin;
			const float best_e = T::f32_hmin(e0, vmin);
			if (best_e < 1e+10f)
			{
				const uint32_t m = T::mask_movemask(T::f32_cmpeq(e0, vmin));
				total_errf += best_e;
				pSelectors_temp[i] = (int32_t)bc7e_simd_ctz32(m);
			}
			else
			{
				total_errf += 1e+10f;
				pSelectors_temp[i] = 0;
			}
		}
		return total_errf;
	}

	// Perceptual N=8 (lowest tie wins via ctz32; 8-wide AVX2 or 2x4-wide SSE4.1/NEON).
	template <typename T>
	static float k2_eval_perceptual_n8_impl(
		uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const float wcY[8], const float wcCr[8], const float wcCb[8], const float wcA[8],
		float wr, float wg, float wb, float wa,
		int32_t* pSelectors_temp)
	{
		using f32 = typename T::f32_t;
		const f32 v_wr = T::f32_splat(wr), v_wg = T::f32_splat(wg), v_wb = T::f32_splat(wb), v_wa = T::f32_splat(wa);
		float total_errf = 0.0f;

		if constexpr (T::kF32Width == 8)
		{
			const f32 y0 = T::f32_loadu(wcY), cr0 = T::f32_loadu(wcCr), cb0 = T::f32_loadu(wcCb);
			const f32 a0v = has_alpha ? T::f32_loadu(wcA) : T::f32_zero();
			for (uint32_t i = 0; i < num_pixels; i++)
			{
				const int32_t* px = pPixelsRGBA_i32 + i * 4;
				const float r = (float)px[0], g = (float)px[1], b = (float)px[2];
				const float y = r * .2126f + g * .7152f + b * .0722f;
				const f32 dl = T::f32_sub(T::f32_splat(y), y0);
				const f32 dcr = T::f32_sub(T::f32_splat(r - y), cr0);
				const f32 dcb = T::f32_sub(T::f32_splat(b - y), cb0);
				f32 e0 = T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dl), dl), T::f32_mul(T::f32_mul(v_wg, dcr), dcr)), T::f32_mul(T::f32_mul(v_wb, dcb), dcb));
				if (has_alpha)
				{
					const f32 da = T::f32_sub(T::f32_splat((float)px[3]), a0v);
					e0 = T::f32_add(e0, T::f32_mul(T::f32_mul(v_wa, da), da));
				}
				f32 vmin;
				const float best_e = T::f32_hmin(e0, vmin);
				if (best_e < 1e+10f)
				{
					const uint32_t m = T::mask_movemask(T::f32_cmpeq(e0, vmin));
					total_errf += best_e;
					pSelectors_temp[i] = (int32_t)bc7e_simd_ctz32(m);
				}
				else
				{
					total_errf += 1e+10f;
					pSelectors_temp[i] = 0;
				}
			}
		}
		else
		{
			const f32 y0 = T::f32_loadu(wcY + 0), y1 = T::f32_loadu(wcY + 4);
			const f32 cr0 = T::f32_loadu(wcCr + 0), cr1 = T::f32_loadu(wcCr + 4);
			const f32 cb0 = T::f32_loadu(wcCb + 0), cb1 = T::f32_loadu(wcCb + 4);
			const f32 a0v = has_alpha ? T::f32_loadu(wcA + 0) : T::f32_zero();
			const f32 a1v = has_alpha ? T::f32_loadu(wcA + 4) : T::f32_zero();
			for (uint32_t i = 0; i < num_pixels; i++)
			{
				const int32_t* px = pPixelsRGBA_i32 + i * 4;
				const float r = (float)px[0], g = (float)px[1], b = (float)px[2];
				const float y = r * .2126f + g * .7152f + b * .0722f;
				const f32 vy = T::f32_splat(y), vcr = T::f32_splat(r - y), vcb = T::f32_splat(b - y);
				const f32 dl0 = T::f32_sub(vy, y0), dcr0 = T::f32_sub(vcr, cr0), dcb0 = T::f32_sub(vcb, cb0);
				f32 e0 = T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dl0), dl0), T::f32_mul(T::f32_mul(v_wg, dcr0), dcr0)), T::f32_mul(T::f32_mul(v_wb, dcb0), dcb0));
				const f32 dl1 = T::f32_sub(vy, y1), dcr1 = T::f32_sub(vcr, cr1), dcb1 = T::f32_sub(vcb, cb1);
				f32 e1 = T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dl1), dl1), T::f32_mul(T::f32_mul(v_wg, dcr1), dcr1)), T::f32_mul(T::f32_mul(v_wb, dcb1), dcb1));
				if (has_alpha)
				{
					const f32 va = T::f32_splat((float)px[3]);
					const f32 da0 = T::f32_sub(va, a0v), da1 = T::f32_sub(va, a1v);
					e0 = T::f32_add(e0, T::f32_mul(T::f32_mul(v_wa, da0), da0));
					e1 = T::f32_add(e1, T::f32_mul(T::f32_mul(v_wa, da1), da1));
				}
				f32 vmin;
				const float best_e = T::f32_hmin(T::f32_min(e0, e1), vmin);
				if (best_e < 1e+10f)
				{
					const uint32_t m = T::mask_movemask(T::f32_cmpeq(e0, vmin)) | (T::mask_movemask(T::f32_cmpeq(e1, vmin)) << 4);
					total_errf += best_e;
					pSelectors_temp[i] = (int32_t)bc7e_simd_ctz32(m);
				}
				else
				{
					total_errf += 1e+10f;
					pSelectors_temp[i] = 0;
				}
			}
		}
		return total_errf;
	}

	// Perceptual N=16 (lowest tie wins via ctz32; 2x8-wide AVX2 or 4x4-wide SSE4.1/NEON).
	template <typename T>
	static float k2_eval_perceptual_n16_impl(
		uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const float wcY[16], const float wcCr[16], const float wcCb[16], const float wcA[16],
		float wr, float wg, float wb, float wa,
		int32_t* pSelectors_temp)
	{
		using f32 = typename T::f32_t;
		const f32 v_wr = T::f32_splat(wr), v_wg = T::f32_splat(wg), v_wb = T::f32_splat(wb), v_wa = T::f32_splat(wa);
		float total_errf = 0.0f;

		if constexpr (T::kF32Width == 8)
		{
			const f32 y0 = T::f32_loadu(wcY + 0), y1 = T::f32_loadu(wcY + 8);
			const f32 cr0 = T::f32_loadu(wcCr + 0), cr1 = T::f32_loadu(wcCr + 8);
			const f32 cb0 = T::f32_loadu(wcCb + 0), cb1 = T::f32_loadu(wcCb + 8);
			const f32 a0v = has_alpha ? T::f32_loadu(wcA + 0) : T::f32_zero();
			const f32 a1v = has_alpha ? T::f32_loadu(wcA + 8) : T::f32_zero();
			for (uint32_t i = 0; i < num_pixels; i++)
			{
				const int32_t* px = pPixelsRGBA_i32 + i * 4;
				const float r = (float)px[0], g = (float)px[1], b = (float)px[2];
				const float y = r * .2126f + g * .7152f + b * .0722f;
				const f32 vy = T::f32_splat(y), vcr = T::f32_splat(r - y), vcb = T::f32_splat(b - y);

				const f32 dl0 = T::f32_sub(vy, y0), dcr0 = T::f32_sub(vcr, cr0), dcb0 = T::f32_sub(vcb, cb0);
				f32 e0 = T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dl0), dl0), T::f32_mul(T::f32_mul(v_wg, dcr0), dcr0)), T::f32_mul(T::f32_mul(v_wb, dcb0), dcb0));
				const f32 dl1 = T::f32_sub(vy, y1), dcr1 = T::f32_sub(vcr, cr1), dcb1 = T::f32_sub(vcb, cb1);
				f32 e1 = T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dl1), dl1), T::f32_mul(T::f32_mul(v_wg, dcr1), dcr1)), T::f32_mul(T::f32_mul(v_wb, dcb1), dcb1));
				if (has_alpha)
				{
					const f32 va = T::f32_splat((float)px[3]);
					const f32 da0 = T::f32_sub(va, a0v), da1 = T::f32_sub(va, a1v);
					e0 = T::f32_add(e0, T::f32_mul(T::f32_mul(v_wa, da0), da0));
					e1 = T::f32_add(e1, T::f32_mul(T::f32_mul(v_wa, da1), da1));
				}
				f32 vmin;
				const float best_e = T::f32_hmin(T::f32_min(e0, e1), vmin);
				if (best_e < 1e+10f)
				{
					const uint32_t m = T::mask_movemask(T::f32_cmpeq(e0, vmin)) | (T::mask_movemask(T::f32_cmpeq(e1, vmin)) << 8);
					total_errf += best_e;
					pSelectors_temp[i] = (int32_t)bc7e_simd_ctz32(m);
				}
				else
				{
					total_errf += 1e+10f;
					pSelectors_temp[i] = 0;
				}
			}
		}
		else
		{
			const f32 y0 = T::f32_loadu(wcY + 0), y1 = T::f32_loadu(wcY + 4), y2 = T::f32_loadu(wcY + 8), y3 = T::f32_loadu(wcY + 12);
			const f32 cr0 = T::f32_loadu(wcCr + 0), cr1 = T::f32_loadu(wcCr + 4), cr2 = T::f32_loadu(wcCr + 8), cr3 = T::f32_loadu(wcCr + 12);
			const f32 cb0 = T::f32_loadu(wcCb + 0), cb1 = T::f32_loadu(wcCb + 4), cb2 = T::f32_loadu(wcCb + 8), cb3 = T::f32_loadu(wcCb + 12);
			const f32 a0v = has_alpha ? T::f32_loadu(wcA + 0) : T::f32_zero();
			const f32 a1v = has_alpha ? T::f32_loadu(wcA + 4) : T::f32_zero();
			const f32 a2v = has_alpha ? T::f32_loadu(wcA + 8) : T::f32_zero();
			const f32 a3v = has_alpha ? T::f32_loadu(wcA + 12) : T::f32_zero();
			for (uint32_t i = 0; i < num_pixels; i++)
			{
				const int32_t* px = pPixelsRGBA_i32 + i * 4;
				const float r = (float)px[0], g = (float)px[1], b = (float)px[2];
				const float y = r * .2126f + g * .7152f + b * .0722f;
				const f32 vy = T::f32_splat(y), vcr = T::f32_splat(r - y), vcb = T::f32_splat(b - y);

				const f32 dl0 = T::f32_sub(vy, y0), dcr0 = T::f32_sub(vcr, cr0), dcb0 = T::f32_sub(vcb, cb0);
				f32 e0 = T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dl0), dl0), T::f32_mul(T::f32_mul(v_wg, dcr0), dcr0)), T::f32_mul(T::f32_mul(v_wb, dcb0), dcb0));
				const f32 dl1 = T::f32_sub(vy, y1), dcr1 = T::f32_sub(vcr, cr1), dcb1 = T::f32_sub(vcb, cb1);
				f32 e1 = T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dl1), dl1), T::f32_mul(T::f32_mul(v_wg, dcr1), dcr1)), T::f32_mul(T::f32_mul(v_wb, dcb1), dcb1));
				const f32 dl2 = T::f32_sub(vy, y2), dcr2 = T::f32_sub(vcr, cr2), dcb2 = T::f32_sub(vcb, cb2);
				f32 e2 = T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dl2), dl2), T::f32_mul(T::f32_mul(v_wg, dcr2), dcr2)), T::f32_mul(T::f32_mul(v_wb, dcb2), dcb2));
				const f32 dl3 = T::f32_sub(vy, y3), dcr3 = T::f32_sub(vcr, cr3), dcb3 = T::f32_sub(vcb, cb3);
				f32 e3 = T::f32_add(T::f32_add(T::f32_mul(T::f32_mul(v_wr, dl3), dl3), T::f32_mul(T::f32_mul(v_wg, dcr3), dcr3)), T::f32_mul(T::f32_mul(v_wb, dcb3), dcb3));

				if (has_alpha)
				{
					const f32 va = T::f32_splat((float)px[3]);
					const f32 da0 = T::f32_sub(va, a0v), da1 = T::f32_sub(va, a1v), da2 = T::f32_sub(va, a2v), da3 = T::f32_sub(va, a3v);
					e0 = T::f32_add(e0, T::f32_mul(T::f32_mul(v_wa, da0), da0));
					e1 = T::f32_add(e1, T::f32_mul(T::f32_mul(v_wa, da1), da1));
					e2 = T::f32_add(e2, T::f32_mul(T::f32_mul(v_wa, da2), da2));
					e3 = T::f32_add(e3, T::f32_mul(T::f32_mul(v_wa, da3), da3));
				}
				f32 vmin;
				const float best_e = T::f32_hmin(T::f32_min(T::f32_min(e0, e1), T::f32_min(e2, e3)), vmin);
				if (best_e < 1e+10f)
				{
					const uint32_t m = T::mask_movemask(T::f32_cmpeq(e0, vmin))
						| (T::mask_movemask(T::f32_cmpeq(e1, vmin)) << 4)
						| (T::mask_movemask(T::f32_cmpeq(e2, vmin)) << 8)
						| (T::mask_movemask(T::f32_cmpeq(e3, vmin)) << 12);
					total_errf += best_e;
					pSelectors_temp[i] = (int32_t)bc7e_simd_ctz32(m);
				}
				else
				{
					total_errf += 1e+10f;
					pSelectors_temp[i] = 0;
				}
			}
		}
		return total_errf;
	}

	// Scalar tail helper for Linear N=16 (handles num_pixels % width != 0, if ever called with non-multiple-of-4/8 pixels).
	static inline float k2_eval_linear_n16_scalar_tail(
		uint32_t start_i, uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const uint8_t wcR_u8[16], const uint8_t wcG_u8[16], const uint8_t wcB_u8[16], const uint8_t wcA_u8[16],
		float dr, float dg, float db, float da, float lr, float lg, float lb, float la, float f,
		float wr, float wg, float wb, float wa,
		float total_errf, int32_t* pSelectors_temp)
	{
		for (uint32_t i = start_i; i < num_pixels; i++)
		{
			const int32_t* px = pPixelsRGBA_i32 + i * 4;
			const float r = (float)px[0], g = (float)px[1], b = (float)px[2], a = (float)px[3];
			float dot = (r * dr + lr) + (g * dg + lg) + (b * db + lb);
			if (has_alpha)
				dot += (a * da + la);
			const float bsel = bc7e_simd_clampf(floorf(dot * f + 0.5f), 1.0f, 15.0f);
			const int s1 = (int)bsel;
			const int s0 = s1 - 1;
			const float dr0 = (float)wcR_u8[s0] - r, dg0 = (float)wcG_u8[s0] - g, db0 = (float)wcB_u8[s0] - b;
			float err0 = wr * dr0 * dr0 + wg * dg0 * dg0 + wb * db0 * db0;
			const float dr1 = (float)wcR_u8[s1] - r, dg1 = (float)wcG_u8[s1] - g, db1 = (float)wcB_u8[s1] - b;
			float err1 = wr * dr1 * dr1 + wg * dg1 * dg1 + wb * db1 * db1;
			if (has_alpha)
			{
				const float da0 = (float)wcA_u8[s0] - a, da1 = (float)wcA_u8[s1] - a;
				err0 += wa * da0 * da0;
				err1 += wa * da1 * da1;
			}
			const float me = bc7e_simd_minf(err0, err1);
			total_errf += me;
			pSelectors_temp[i] = (me == err0) ? s0 : s1;
		}
		return total_errf;
	}

#if defined(BASISU_BC7E_SIMD_INSTANTIATE_SSE41)
	static float k2_eval_linear_n16_sse41_impl(
		uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const uint8_t wcR_u8[16], const uint8_t wcG_u8[16], const uint8_t wcB_u8[16], const uint8_t wcA_u8[16],
		float wr, float wg, float wb, float wa,
		int32_t* pSelectors_temp)
	{
		float lr = (float)wcR_u8[0], lg = (float)wcG_u8[0], lb = (float)wcB_u8[0];
		float la = has_alpha ? (float)wcA_u8[0] : 0.0f;
		const float dr = (float)wcR_u8[15] - lr, dg = (float)wcG_u8[15] - lg, db = (float)wcB_u8[15] - lb;
		const float da = has_alpha ? ((float)wcA_u8[15] - la) : 0.0f;
		const float denom = has_alpha ? (dr * dr + dg * dg + db * db + da * da + kDenomBias)
		                              : (dr * dr + dg * dg + db * db + kDenomBias);
		const float f = 16.0f / denom;
		lr *= -dr; lg *= -dg; lb *= -db; la *= -da;

		const __m128i lutR = _mm_loadu_si128((const __m128i*)wcR_u8);
		const __m128i lutG = _mm_loadu_si128((const __m128i*)wcG_u8);
		const __m128i lutB = _mm_loadu_si128((const __m128i*)wcB_u8);
		const __m128i lutA = has_alpha ? _mm_loadu_si128((const __m128i*)wcA_u8) : _mm_setzero_si128();

		const __m128 v_dr = _mm_set1_ps(dr), v_dg = _mm_set1_ps(dg), v_db = _mm_set1_ps(db), v_da = _mm_set1_ps(da);
		const __m128 v_lr = _mm_set1_ps(lr), v_lg = _mm_set1_ps(lg), v_lb = _mm_set1_ps(lb), v_la = _mm_set1_ps(la);
		const __m128 v_f = _mm_set1_ps(f), v_half = _mm_set1_ps(0.5f), v_one = _mm_set1_ps(1.0f), v_15 = _mm_set1_ps(15.0f);
		const __m128 v_wr = _mm_set1_ps(wr), v_wg = _mm_set1_ps(wg), v_wb = _mm_set1_ps(wb), v_wa = _mm_set1_ps(wa);
		const __m128i shuf_pack = _mm_setr_epi8(0, 4, 8, 12, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1);

		float total_errf = 0.0f;
		uint32_t i = 0;
		for (; i + 4 <= num_pixels; i += 4)
		{
			const __m128i p0 = _mm_loadu_si128((const __m128i*)(pPixelsRGBA_i32 + (i + 0) * 4));
			const __m128i p1 = _mm_loadu_si128((const __m128i*)(pPixelsRGBA_i32 + (i + 1) * 4));
			const __m128i p2 = _mm_loadu_si128((const __m128i*)(pPixelsRGBA_i32 + (i + 2) * 4));
			const __m128i p3 = _mm_loadu_si128((const __m128i*)(pPixelsRGBA_i32 + (i + 3) * 4));
			const __m128i t0 = _mm_unpacklo_epi32(p0, p1), t1 = _mm_unpackhi_epi32(p0, p1);
			const __m128i t2 = _mm_unpacklo_epi32(p2, p3), t3 = _mm_unpackhi_epi32(p2, p3);
			const __m128 r = _mm_cvtepi32_ps(_mm_unpacklo_epi64(t0, t2));
			const __m128 g = _mm_cvtepi32_ps(_mm_unpackhi_epi64(t0, t2));
			const __m128 b = _mm_cvtepi32_ps(_mm_unpacklo_epi64(t1, t3));
			const __m128 a = has_alpha ? _mm_cvtepi32_ps(_mm_unpackhi_epi64(t1, t3)) : _mm_setzero_ps();

			__m128 dot = _mm_add_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(r, v_dr), v_lr), _mm_add_ps(_mm_mul_ps(g, v_dg), v_lg)), _mm_add_ps(_mm_mul_ps(b, v_db), v_lb));
			if (has_alpha)
				dot = _mm_add_ps(dot, _mm_add_ps(_mm_mul_ps(a, v_da), v_la));

			__m128 bsel = _mm_min_ps(_mm_max_ps(_mm_floor_ps(_mm_add_ps(_mm_mul_ps(dot, v_f), v_half)), v_one), v_15);
			__m128 bsel0 = _mm_sub_ps(bsel, v_one);

			const __m128i s1_i32 = _mm_cvttps_epi32(bsel);
			const __m128i s0_i32 = _mm_cvttps_epi32(bsel0);
			const __m128i s1_b = _mm_shuffle_epi8(s1_i32, shuf_pack);
			const __m128i s0_b = _mm_shuffle_epi8(s0_i32, shuf_pack);

			const __m128 dr0 = _mm_sub_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_shuffle_epi8(lutR, s0_b))), r);
			const __m128 dg0 = _mm_sub_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_shuffle_epi8(lutG, s0_b))), g);
			const __m128 db0 = _mm_sub_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_shuffle_epi8(lutB, s0_b))), b);
			__m128 err0 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_mul_ps(v_wr, dr0), dr0), _mm_mul_ps(_mm_mul_ps(v_wg, dg0), dg0)), _mm_mul_ps(_mm_mul_ps(v_wb, db0), db0));

			const __m128 dr1 = _mm_sub_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_shuffle_epi8(lutR, s1_b))), r);
			const __m128 dg1 = _mm_sub_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_shuffle_epi8(lutG, s1_b))), g);
			const __m128 db1 = _mm_sub_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_shuffle_epi8(lutB, s1_b))), b);
			__m128 err1 = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_mul_ps(v_wr, dr1), dr1), _mm_mul_ps(_mm_mul_ps(v_wg, dg1), dg1)), _mm_mul_ps(_mm_mul_ps(v_wb, db1), db1));

			if (has_alpha)
			{
				const __m128 da0 = _mm_sub_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_shuffle_epi8(lutA, s0_b))), a);
				const __m128 da1 = _mm_sub_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_shuffle_epi8(lutA, s1_b))), a);
				err0 = _mm_add_ps(err0, _mm_mul_ps(_mm_mul_ps(v_wa, da0), da0));
				err1 = _mm_add_ps(err1, _mm_mul_ps(_mm_mul_ps(v_wa, da1), da1));
			}

			const __m128 min_e = _mm_min_ps(err0, err1);
			const __m128 eq0 = _mm_cmpeq_ps(min_e, err0);
			const __m128i sel = _mm_blendv_epi8(s1_i32, s0_i32, _mm_castps_si128(eq0));
			_mm_storeu_si128((__m128i*)&pSelectors_temp[i], sel);

			alignas(16) float me[4];
			_mm_storeu_ps(me, min_e);
			total_errf = (((total_errf + me[0]) + me[1]) + me[2]) + me[3];
		}
		if (i < num_pixels)
			total_errf = k2_eval_linear_n16_scalar_tail(i, num_pixels, pPixelsRGBA_i32, has_alpha, wcR_u8, wcG_u8, wcB_u8, wcA_u8, dr, dg, db, da, lr, lg, lb, la, f, wr, wg, wb, wa, total_errf, pSelectors_temp);
		return total_errf;
	}
#endif // BASISU_BC7E_SIMD_INSTANTIATE_SSE41

#if defined(BASISU_BC7E_SIMD_INSTANTIATE_AVX2)
	static float k2_eval_linear_n16_avx2_impl(
		uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const uint8_t wcR_u8[16], const uint8_t wcG_u8[16], const uint8_t wcB_u8[16], const uint8_t wcA_u8[16],
		float wr, float wg, float wb, float wa,
		int32_t* pSelectors_temp)
	{
		float lr = (float)wcR_u8[0], lg = (float)wcG_u8[0], lb = (float)wcB_u8[0];
		float la = has_alpha ? (float)wcA_u8[0] : 0.0f;
		const float dr = (float)wcR_u8[15] - lr, dg = (float)wcG_u8[15] - lg, db = (float)wcB_u8[15] - lb;
		const float da = has_alpha ? ((float)wcA_u8[15] - la) : 0.0f;
		const float denom = has_alpha ? (dr * dr + dg * dg + db * db + da * da + kDenomBias)
		                              : (dr * dr + dg * dg + db * db + kDenomBias);
		const float f = 16.0f / denom;
		lr *= -dr; lg *= -dg; lb *= -db; la *= -da;

		const __m128i lutR = _mm_loadu_si128((const __m128i*)wcR_u8);
		const __m128i lutG = _mm_loadu_si128((const __m128i*)wcG_u8);
		const __m128i lutB = _mm_loadu_si128((const __m128i*)wcB_u8);
		const __m128i lutA = has_alpha ? _mm_loadu_si128((const __m128i*)wcA_u8) : _mm_setzero_si128();

		const __m256 v256_dr = _mm256_set1_ps(dr), v256_dg = _mm256_set1_ps(dg), v256_db = _mm256_set1_ps(db), v256_da = _mm256_set1_ps(da);
		const __m256 v256_lr = _mm256_set1_ps(lr), v256_lg = _mm256_set1_ps(lg), v256_lb = _mm256_set1_ps(lb), v256_la = _mm256_set1_ps(la);
		const __m256 v256_f = _mm256_set1_ps(f), v256_half = _mm256_set1_ps(0.5f), v256_one = _mm256_set1_ps(1.0f), v256_15 = _mm256_set1_ps(15.0f);
		const __m256 v256_wr = _mm256_set1_ps(wr), v256_wg = _mm256_set1_ps(wg), v256_wb = _mm256_set1_ps(wb), v256_wa = _mm256_set1_ps(wa);

		float total_errf = 0.0f;
		uint32_t i = 0;
		for (; i + 8 <= num_pixels; i += 8)
		{
			const __m128i p0 = _mm_loadu_si128((const __m128i*)(pPixelsRGBA_i32 + (i + 0) * 4));
			const __m128i p1 = _mm_loadu_si128((const __m128i*)(pPixelsRGBA_i32 + (i + 1) * 4));
			const __m128i p2 = _mm_loadu_si128((const __m128i*)(pPixelsRGBA_i32 + (i + 2) * 4));
			const __m128i p3 = _mm_loadu_si128((const __m128i*)(pPixelsRGBA_i32 + (i + 3) * 4));
			const __m128i p4 = _mm_loadu_si128((const __m128i*)(pPixelsRGBA_i32 + (i + 4) * 4));
			const __m128i p5 = _mm_loadu_si128((const __m128i*)(pPixelsRGBA_i32 + (i + 5) * 4));
			const __m128i p6 = _mm_loadu_si128((const __m128i*)(pPixelsRGBA_i32 + (i + 6) * 4));
			const __m128i p7 = _mm_loadu_si128((const __m128i*)(pPixelsRGBA_i32 + (i + 7) * 4));
			const __m128i t0 = _mm_unpacklo_epi32(p0, p1), t1 = _mm_unpackhi_epi32(p0, p1);
			const __m128i t2 = _mm_unpacklo_epi32(p2, p3), t3 = _mm_unpackhi_epi32(p2, p3);
			const __m128i u0 = _mm_unpacklo_epi32(p4, p5), u1 = _mm_unpackhi_epi32(p4, p5);
			const __m128i u2 = _mm_unpacklo_epi32(p6, p7), u3 = _mm_unpackhi_epi32(p6, p7);
			const __m256 r = _mm256_cvtepi32_ps(_mm256_inserti128_si256(_mm256_castsi128_si256(_mm_unpacklo_epi64(t0, t2)), _mm_unpacklo_epi64(u0, u2), 1));
			const __m256 g = _mm256_cvtepi32_ps(_mm256_inserti128_si256(_mm256_castsi128_si256(_mm_unpackhi_epi64(t0, t2)), _mm_unpackhi_epi64(u0, u2), 1));
			const __m256 b = _mm256_cvtepi32_ps(_mm256_inserti128_si256(_mm256_castsi128_si256(_mm_unpacklo_epi64(t1, t3)), _mm_unpacklo_epi64(u1, u3), 1));
			const __m256 a = has_alpha ? _mm256_cvtepi32_ps(_mm256_inserti128_si256(_mm256_castsi128_si256(_mm_unpackhi_epi64(t1, t3)), _mm_unpackhi_epi64(u1, u3), 1)) : _mm256_setzero_ps();

			__m256 dot = _mm256_add_ps(_mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(r, v256_dr), v256_lr), _mm256_add_ps(_mm256_mul_ps(g, v256_dg), v256_lg)), _mm256_add_ps(_mm256_mul_ps(b, v256_db), v256_lb));
			if (has_alpha)
				dot = _mm256_add_ps(dot, _mm256_add_ps(_mm256_mul_ps(a, v256_da), v256_la));

			const __m256 bsel = _mm256_min_ps(_mm256_max_ps(_mm256_floor_ps(_mm256_add_ps(_mm256_mul_ps(dot, v256_f), v256_half)), v256_one), v256_15);
			const __m256 bsel0 = _mm256_sub_ps(bsel, v256_one);

			const __m256i s1_i32 = _mm256_cvttps_epi32(bsel);
			const __m256i s0_i32 = _mm256_cvttps_epi32(bsel0);
			const __m128i s1_16 = _mm_packus_epi32(_mm256_castsi256_si128(s1_i32), _mm256_extracti128_si256(s1_i32, 1));
			const __m128i s0_16 = _mm_packus_epi32(_mm256_castsi256_si128(s0_i32), _mm256_extracti128_si256(s0_i32, 1));
			const __m128i s1_b = _mm_packus_epi16(s1_16, s1_16);
			const __m128i s0_b = _mm_packus_epi16(s0_16, s0_16);

			const __m256 dr0 = _mm256_sub_ps(_mm256_cvtepi32_ps(_mm256_cvtepu8_epi32(_mm_shuffle_epi8(lutR, s0_b))), r);
			const __m256 dg0 = _mm256_sub_ps(_mm256_cvtepi32_ps(_mm256_cvtepu8_epi32(_mm_shuffle_epi8(lutG, s0_b))), g);
			const __m256 db0 = _mm256_sub_ps(_mm256_cvtepi32_ps(_mm256_cvtepu8_epi32(_mm_shuffle_epi8(lutB, s0_b))), b);
			__m256 err0 = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_mul_ps(v256_wr, dr0), dr0), _mm256_mul_ps(_mm256_mul_ps(v256_wg, dg0), dg0)), _mm256_mul_ps(_mm256_mul_ps(v256_wb, db0), db0));

			const __m256 dr1 = _mm256_sub_ps(_mm256_cvtepi32_ps(_mm256_cvtepu8_epi32(_mm_shuffle_epi8(lutR, s1_b))), r);
			const __m256 dg1 = _mm256_sub_ps(_mm256_cvtepi32_ps(_mm256_cvtepu8_epi32(_mm_shuffle_epi8(lutG, s1_b))), g);
			const __m256 db1 = _mm256_sub_ps(_mm256_cvtepi32_ps(_mm256_cvtepu8_epi32(_mm_shuffle_epi8(lutB, s1_b))), b);
			__m256 err1 = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_mul_ps(v256_wr, dr1), dr1), _mm256_mul_ps(_mm256_mul_ps(v256_wg, dg1), dg1)), _mm256_mul_ps(_mm256_mul_ps(v256_wb, db1), db1));

			if (has_alpha)
			{
				const __m256 da0 = _mm256_sub_ps(_mm256_cvtepi32_ps(_mm256_cvtepu8_epi32(_mm_shuffle_epi8(lutA, s0_b))), a);
				const __m256 da1 = _mm256_sub_ps(_mm256_cvtepi32_ps(_mm256_cvtepu8_epi32(_mm_shuffle_epi8(lutA, s1_b))), a);
				err0 = _mm256_add_ps(err0, _mm256_mul_ps(_mm256_mul_ps(v256_wa, da0), da0));
				err1 = _mm256_add_ps(err1, _mm256_mul_ps(_mm256_mul_ps(v256_wa, da1), da1));
			}

			const __m256 min_e = _mm256_min_ps(err0, err1);
			const __m256 eq0 = _mm256_cmp_ps(min_e, err0, _CMP_EQ_OQ);
			const __m256i sel = _mm256_blendv_epi8(s1_i32, s0_i32, _mm256_castps_si256(eq0));
			_mm256_storeu_si256((__m256i*)&pSelectors_temp[i], sel);

			alignas(32) float me[8];
			_mm256_storeu_ps(me, min_e);
			total_errf = (((((((total_errf + me[0]) + me[1]) + me[2]) + me[3]) + me[4]) + me[5]) + me[6]) + me[7];
		}
		if (i < num_pixels)
			total_errf = k2_eval_linear_n16_scalar_tail(i, num_pixels, pPixelsRGBA_i32, has_alpha, wcR_u8, wcG_u8, wcB_u8, wcA_u8, dr, dg, db, da, lr, lg, lb, la, f, wr, wg, wb, wa, total_errf, pSelectors_temp);
		return total_errf;
	}
#endif // BASISU_BC7E_SIMD_INSTANTIATE_AVX2

#if defined(BASISU_BC7E_SIMD_INSTANTIATE_NEON)
	static inline float32x4_t neon_lut16_u8_to_f32(uint8x16_t lut, uint8x16_t idx)
	{
		const uint8x16_t gathered = vqtbl1q_u8(lut, idx);
		const uint16x8_t u16 = vmovl_u8(vget_low_u8(gathered));
		const uint32x4_t u32 = vmovl_u16(vget_low_u16(u16));
		return vcvtq_f32_u32(u32);
	}

	static float k2_eval_linear_n16_neon_impl(
		uint32_t num_pixels, const int32_t* pPixelsRGBA_i32, bool has_alpha,
		const uint8_t wcR_u8[16], const uint8_t wcG_u8[16], const uint8_t wcB_u8[16], const uint8_t wcA_u8[16],
		float wr, float wg, float wb, float wa,
		int32_t* pSelectors_temp)
	{
		float lr = (float)wcR_u8[0], lg = (float)wcG_u8[0], lb = (float)wcB_u8[0];
		float la = has_alpha ? (float)wcA_u8[0] : 0.0f;
		const float dr = (float)wcR_u8[15] - lr, dg = (float)wcG_u8[15] - lg, db = (float)wcB_u8[15] - lb;
		const float da = has_alpha ? ((float)wcA_u8[15] - la) : 0.0f;
		const float denom = has_alpha ? (dr * dr + dg * dg + db * db + da * da + kDenomBias)
		                              : (dr * dr + dg * dg + db * db + kDenomBias);
		const float f = 16.0f / denom;
		lr *= -dr; lg *= -dg; lb *= -db; la *= -da;

		const uint8x16_t lutR = vld1q_u8(wcR_u8);
		const uint8x16_t lutG = vld1q_u8(wcG_u8);
		const uint8x16_t lutB = vld1q_u8(wcB_u8);
		const uint8x16_t lutA = has_alpha ? vld1q_u8(wcA_u8) : vdupq_n_u8(0);

		const float32x4_t v_dr = vdupq_n_f32(dr), v_dg = vdupq_n_f32(dg), v_db = vdupq_n_f32(db), v_da = vdupq_n_f32(da);
		const float32x4_t v_lr = vdupq_n_f32(lr), v_lg = vdupq_n_f32(lg), v_lb = vdupq_n_f32(lb), v_la = vdupq_n_f32(la);
		const float32x4_t v_f = vdupq_n_f32(f), v_half = vdupq_n_f32(0.5f), v_one = vdupq_n_f32(1.0f), v_15 = vdupq_n_f32(15.0f);
		const float32x4_t v_wr = vdupq_n_f32(wr), v_wg = vdupq_n_f32(wg), v_wb = vdupq_n_f32(wb), v_wa = vdupq_n_f32(wa);

		float total_errf = 0.0f;
		uint32_t i = 0;
		for (; i + 4 <= num_pixels; i += 4)
		{
			const int32x4x4_t px = vld4q_s32(pPixelsRGBA_i32 + i * 4);
			const float32x4_t r = vcvtq_f32_s32(px.val[0]);
			const float32x4_t g = vcvtq_f32_s32(px.val[1]);
			const float32x4_t b = vcvtq_f32_s32(px.val[2]);
			const float32x4_t a = has_alpha ? vcvtq_f32_s32(px.val[3]) : vdupq_n_f32(0.0f);

			float32x4_t dot = vaddq_f32(vaddq_f32(vaddq_f32(vmulq_f32(r, v_dr), v_lr), vaddq_f32(vmulq_f32(g, v_dg), v_lg)), vaddq_f32(vmulq_f32(b, v_db), v_lb));
			if (has_alpha)
				dot = vaddq_f32(dot, vaddq_f32(vmulq_f32(a, v_da), v_la));

			const float32x4_t bsel = vminq_f32(vmaxq_f32(vrndmq_f32(vaddq_f32(vmulq_f32(dot, v_f), v_half)), v_one), v_15);
			const float32x4_t bsel0 = vsubq_f32(bsel, v_one);

			const uint32x4_t s1_u32 = vcvtq_u32_f32(bsel);
			const uint32x4_t s0_u32 = vcvtq_u32_f32(bsel0);
			const uint16x4_t s1_16 = vmovn_u32(s1_u32);
			const uint16x4_t s0_16 = vmovn_u32(s0_u32);
			const uint8x8_t s1_8 = vmovn_u16(vcombine_u16(s1_16, s1_16));
			const uint8x8_t s0_8 = vmovn_u16(vcombine_u16(s0_16, s0_16));
			const uint8x16_t s1_idx = vcombine_u8(s1_8, s1_8);
			const uint8x16_t s0_idx = vcombine_u8(s0_8, s0_8);

			const float32x4_t dr0 = vsubq_f32(neon_lut16_u8_to_f32(lutR, s0_idx), r);
			const float32x4_t dg0 = vsubq_f32(neon_lut16_u8_to_f32(lutG, s0_idx), g);
			const float32x4_t db0 = vsubq_f32(neon_lut16_u8_to_f32(lutB, s0_idx), b);
			float32x4_t err0 = vaddq_f32(vaddq_f32(vmulq_f32(vmulq_f32(v_wr, dr0), dr0), vmulq_f32(vmulq_f32(v_wg, dg0), dg0)), vmulq_f32(vmulq_f32(v_wb, db0), db0));

			const float32x4_t dr1 = vsubq_f32(neon_lut16_u8_to_f32(lutR, s1_idx), r);
			const float32x4_t dg1 = vsubq_f32(neon_lut16_u8_to_f32(lutG, s1_idx), g);
			const float32x4_t db1 = vsubq_f32(neon_lut16_u8_to_f32(lutB, s1_idx), b);
			float32x4_t err1 = vaddq_f32(vaddq_f32(vmulq_f32(vmulq_f32(v_wr, dr1), dr1), vmulq_f32(vmulq_f32(v_wg, dg1), dg1)), vmulq_f32(vmulq_f32(v_wb, db1), db1));

			if (has_alpha)
			{
				const float32x4_t da0 = vsubq_f32(neon_lut16_u8_to_f32(lutA, s0_idx), a);
				const float32x4_t da1 = vsubq_f32(neon_lut16_u8_to_f32(lutA, s1_idx), a);
				err0 = vaddq_f32(err0, vmulq_f32(vmulq_f32(v_wa, da0), da0));
				err1 = vaddq_f32(err1, vmulq_f32(vmulq_f32(v_wa, da1), da1));
			}

			const float32x4_t min_e = vminq_f32(err0, err1);
			const uint32x4_t eq0 = vceqq_f32(min_e, err0);
			const uint32x4_t sel = vbslq_u32(eq0, s0_u32, s1_u32);
			vst1q_s32(&pSelectors_temp[i], vreinterpretq_s32_u32(sel));

			alignas(16) float me[4];
			vst1q_f32(me, min_e);
			total_errf = (((total_errf + me[0]) + me[1]) + me[2]) + me[3];
		}
		if (i < num_pixels)
			total_errf = k2_eval_linear_n16_scalar_tail(i, num_pixels, pPixelsRGBA_i32, has_alpha, wcR_u8, wcG_u8, wcB_u8, wcA_u8, dr, dg, db, da, lr, lg, lb, la, f, wr, wg, wb, wa, total_errf, pSelectors_temp);
		return total_errf;
	}
#endif // BASISU_BC7E_SIMD_INSTANTIATE_NEON

	// =========================================================================
	// K3: Mode 4/5 16-pixel alpha search (128-bit SSE4.1 & NEON; pure integer)
	// Caller guards weight_a <= 66051u so (be*be)*weight_a matches scalar uint32_t exactly.
	// =========================================================================

#if defined(BASISU_BC7E_SIMD_INSTANTIATE_SSE41)
	static inline __m128i k3_pack_alpha16_sse41(const int32_t* pPixelsRGBA_i32)
	{
		alignas(16) uint8_t a[16];
		for (uint32_t i = 0; i < 16; i++)
			a[i] = (uint8_t)pPixelsRGBA_i32[i * 4 + 3];
		return _mm_loadu_si128((const __m128i*)a);
	}

	static inline uint64_t k3_eval_alpha16_sse41(__m128i a16, const int32_t* vals, uint32_t num_vals, uint32_t weight_a, __m128i& out_sels_u8)
	{
		auto abs_diff_u8 = [](__m128i x, __m128i y) -> __m128i {
			return _mm_or_si128(_mm_subs_epu8(x, y), _mm_subs_epu8(y, x));
		};
		__m128i best_e = abs_diff_u8(a16, _mm_set1_epi8((char)vals[0]));
		__m128i best_s = _mm_setzero_si128();
		const __m128i ff = _mm_set1_epi8(-1);

		for (uint32_t k = 1; k < num_vals; k++)
		{
			const __m128i e = abs_diff_u8(a16, _mm_set1_epi8((char)vals[k]));
			const __m128i new_min = _mm_min_epu8(best_e, e);
			const __m128i lt_mask = _mm_xor_si128(_mm_cmpeq_epi8(new_min, best_e), ff);
			best_e = new_min;
			best_s = _mm_blendv_epi8(best_s, _mm_set1_epi8((char)k), lt_mask);
		}

		out_sels_u8 = best_s;
		const __m128i zero = _mm_setzero_si128();
		const __m128i lo16 = _mm_unpacklo_epi8(best_e, zero);
		const __m128i hi16 = _mm_unpackhi_epi8(best_e, zero);
		__m128i sq = _mm_add_epi32(_mm_madd_epi16(lo16, lo16), _mm_madd_epi16(hi16, hi16));
		sq = _mm_add_epi32(sq, _mm_shuffle_epi32(sq, _MM_SHUFFLE(1, 0, 3, 2)));
		sq = _mm_add_epi32(sq, _mm_shuffle_epi32(sq, _MM_SHUFFLE(2, 3, 0, 1)));
		const uint32_t sum_sq = (uint32_t)_mm_cvtsi128_si32(sq);
		return (uint64_t)sum_sq * (uint64_t)weight_a;
	}

	static inline void k3_unpack_sels16_sse41(__m128i sels_u8, int32_t* dst)
	{
		_mm_storeu_si128((__m128i*)(dst + 0), _mm_cvtepu8_epi32(sels_u8));
		_mm_storeu_si128((__m128i*)(dst + 4), _mm_cvtepu8_epi32(_mm_srli_si128(sels_u8, 4)));
		_mm_storeu_si128((__m128i*)(dst + 8), _mm_cvtepu8_epi32(_mm_srli_si128(sels_u8, 8)));
		_mm_storeu_si128((__m128i*)(dst + 12), _mm_cvtepu8_epi32(_mm_srli_si128(sels_u8, 12)));
	}
#endif // BASISU_BC7E_SIMD_INSTANTIATE_SSE41

#if defined(BASISU_BC7E_SIMD_INSTANTIATE_NEON)
	static inline uint8x16_t k3_pack_alpha16_neon(const int32_t* pPixelsRGBA_i32)
	{
		alignas(16) uint8_t a[16];
		for (uint32_t i = 0; i < 16; i++)
			a[i] = (uint8_t)pPixelsRGBA_i32[i * 4 + 3];
		return vld1q_u8(a);
	}

	static inline uint64_t k3_eval_alpha16_neon(uint8x16_t a16, const int32_t* vals, uint32_t num_vals, uint32_t weight_a, uint8x16_t& out_sels_u8)
	{
		uint8x16_t best_e = vabdq_u8(a16, vdupq_n_u8((uint8_t)vals[0]));
		uint8x16_t best_s = vdupq_n_u8(0);

		for (uint32_t k = 1; k < num_vals; k++)
		{
			const uint8x16_t e = vabdq_u8(a16, vdupq_n_u8((uint8_t)vals[k]));
			const uint8x16_t new_min = vminq_u8(best_e, e);
			const uint8x16_t lt_mask = vmvnq_u8(vceqq_u8(new_min, best_e));
			best_e = new_min;
			best_s = vbslq_u8(lt_mask, vdupq_n_u8((uint8_t)k), best_s);
		}

		out_sels_u8 = best_s;
		const uint8x8_t lo8 = vget_low_u8(best_e);
		const uint16x8_t lo_sq = vmull_u8(lo8, lo8);
		const uint16x8_t hi_sq = vmull_high_u8(best_e, best_e);
		const uint32_t sum_sq = (uint32_t)vaddlvq_u16(lo_sq) + (uint32_t)vaddlvq_u16(hi_sq);
		return (uint64_t)sum_sq * (uint64_t)weight_a;
	}

	static inline void k3_unpack_sels16_neon(uint8x16_t sels_u8, int32_t* dst)
	{
		const uint16x8_t lo16 = vmovl_u8(vget_low_u8(sels_u8));
		const uint16x8_t hi16 = vmovl_u8(vget_high_u8(sels_u8));
		vst1q_s32(dst + 0, vreinterpretq_s32_u32(vmovl_u16(vget_low_u16(lo16))));
		vst1q_s32(dst + 4, vreinterpretq_s32_u32(vmovl_u16(vget_high_u16(lo16))));
		vst1q_s32(dst + 8, vreinterpretq_s32_u32(vmovl_u16(vget_low_u16(hi16))));
		vst1q_s32(dst + 12, vreinterpretq_s32_u32(vmovl_u16(vget_high_u16(hi16))));
	}
#endif // BASISU_BC7E_SIMD_INSTANTIATE_NEON

} // anonymous namespace
} // namespace simd_detail
} // namespace bc7e_scalar
