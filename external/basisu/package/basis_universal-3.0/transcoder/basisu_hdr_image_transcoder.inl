// File: basisu_hdr_image_transcoder.inl - the HDR image API: hdr_image_transcoder and hdr_image_get_max_value() (declarations and docs: basisu_transcoder.h).
//
// Included near the END of basisu_transcoder.cpp, after basisu_image_common.inl (the imgxc helpers shared with image_transcoder) and before
// basisu_image_transcoder.inl, OUTSIDE the file's `namespace basist {` block: this .inl reopens namespace basist itself.
//
// Raw float32/half pixels -> the existing half/RGB9E5 packers, real-time BC6H (astc_6x6_hdr::fast_encode_bc6h()) and real-time ASTC HDR 4x4
// (astc_hdr_4x4_rt::encode_block()) encoders. No file decoding, and no new encoder or packer code. Every texel goes through level_view::fetch():
//  - level 0 is a view of the caller's buffer (sanitized, Y flipped and div4 padded/resampled on the fly), never a copy;
//  - the levels below it are box filtered in float, serially, into one level-1-sized buffer (in place below level 1), each level from the previous one.
// Only the encode is threaded (opt-in, bands of whole block rows): every block is a pure function of its texels, so the output doesn't depend on it.

#if BASISD_SUPPORT_HDR_IMAGE_INPUT

namespace basist
{
	static_assert(cHDRImageMaxASTCHDR4x4Bits == astc_hdr_4x4_rt::MAX_ENCODABLE_HALF, "cHDRImageMaxASTCHDR4x4Bits must be the encoder's maximum");
	static_assert(cHDRImageMaxHalfBits == 0x7BFF, "cHDRImageMaxHalfBits must be the largest finite half");
	static_assert(((BASISU_HDR_IMAGE_MIN_BLOCKS_PER_BAND) >= 0) && ((uint64_t)(BASISU_HDR_IMAGE_MIN_BLOCKS_PER_BAND) <= 0xFFFFFFFFULL),
		"BASISU_HDR_IMAGE_MIN_BLOCKS_PER_BAND must be in [0, 0xFFFFFFFF]");
	static_assert(((BASISU_HDR_IMAGE_MIN_THREADED_BLOCKS) >= 0) && ((uint64_t)(BASISU_HDR_IMAGE_MIN_THREADED_BLOCKS) <= 0xFFFFFFFFULL),
		"BASISU_HDR_IMAGE_MIN_THREADED_BLOCKS must be in [0, 0xFFFFFFFF]");

	namespace hdrimgxc
	{
		// The encode-time clamp of a supported format, or 0 for any other format.
		static float max_value(transcoder_texture_format fmt)
		{
			switch (fmt)
			{
			case transcoder_texture_format::cTFRGB_HALF:
			case transcoder_texture_format::cTFRGBA_HALF:
			case transcoder_texture_format::cTFBC6H:
				return cHDRImageMaxHalf;
			case transcoder_texture_format::cTFRGB_9E5:
				return cHDRImageMaxRGB9E5;
			case transcoder_texture_format::cTFASTC_HDR_4x4_RGBA:
				return cHDRImageMaxASTCHDR4x4;
			default:
				break;
			}
			return 0.0f;
		}

		// The sanitized input sample: NaN, negative values and -0 -> 0, above 65504 (+Inf too) -> 65504. Integer tests on the bits (non-negative floats and
		// halfs order like their bits, and the sign bit puts negative values above +Inf), so fast-math can't break them.
		static inline float sanitize_float32(const uint8_t* pSrc)
		{
			uint32_t u;
			memcpy(&u, pSrc, sizeof(u));
			u = (u > 0x7F800000U) ? 0 : basisu::minimum<uint32_t>(u, 0x477FE000U);	// +Inf, 65504.0f
			float f;
			memcpy(&f, &u, sizeof(f));
			return f;
		}

		static inline float sanitize_half(const uint8_t* pSrc)
		{
			half_float h;
			memcpy(&h, pSrc, sizeof(h));
			return half_to_float((h > 0x7C00U) ? (half_float)0 : basisu::minimum<half_float>(h, (half_float)cHDRImageMaxHalfBits));
		}

		// One level's texels: level 0 is the caller's pixels (m_pPixels), the levels below it packed, already sanitized float RGB (m_pRGB).
		struct level_view
		{
			const float* m_pRGB;						// nullptr: level 0
			uint32_t m_width, m_height;					// the level's size (level 0: after the div4 fix-up)

			// Level 0 only
			const uint8_t* m_pPixels;
			uint32_t m_src_width, m_src_height;			// the image's size
			size_t m_texel_bytes, m_row_bytes;
			bool m_is_half, m_y_flip, m_replicate;

			// RGB of the n texels starting at (x, y), x clamped to the level's last column (the block encoders' edge replication). y < m_height.
			void fetch(uint32_t x, uint32_t y, uint32_t n, float* pDst) const
			{
				BASIST_ASSERT((x < m_width) && (y < m_height));

				if (m_pRGB)
				{
					const float* pRow = m_pRGB + (size_t)y * m_width * 3;
					for (uint32_t i = 0; i < n; i++, pDst += 3)
						memcpy(pDst, pRow + (size_t)basisu::minimum(x + i, m_width - 1) * 3, sizeof(float) * 3);
					return;
				}

				// The flip comes first (at the image's own size), then the div4 fix-up: so map y through the fix-up, then flip it.
				uint32_t sy = (m_height == m_src_height) ? y : imgxc::div4_src_index(y, m_src_height, m_height, m_replicate);
				if (m_y_flip)
					sy = m_src_height - 1 - sy;

				const uint8_t* pRow = m_pPixels + sy * m_row_bytes;
				for (uint32_t i = 0; i < n; i++, pDst += 3)
				{
					const uint32_t lx = basisu::minimum(x + i, m_width - 1);
					const uint32_t sx = (m_width == m_src_width) ? lx : imgxc::div4_src_index(lx, m_src_width, m_width, m_replicate);
					const uint8_t* pSrc = pRow + sx * m_texel_bytes;
					for (uint32_t c = 0; c < 3; c++)
						pDst[c] = m_is_half ? sanitize_half(pSrc + c * sizeof(half_float)) : sanitize_float32(pSrc + c * sizeof(float));
				}
			}
		};

		// Optional bit-exact SIMD kernels for plain 2x2 box rows (tx == 2, ty == 2), processing 2 output RGB pixels
		// (6 floats = 3 f64x2 lanes) per iteration. Preserves strict IEEE-754 left-to-right float64 summation order
		// (((a0 + a1) + b0) + b1) * 0.25 -> float32 (no FMA contraction possible; * 0.25 is bit-identical to / 4.0)
		// and exact integer-bit sanitize_float32()/sanitize_half() semantics. Honors g_transcoder_use_simd via
		// basisu_transcoder_is_simd_enabled().
#if BASISD_TRANSCODER_SSE
		static BASISU_FORCE_INLINE __m128i hdr_mip_loadu_si128_bytes(const uint8_t* p)
		{
#if BASISD_TRANSCODER_WASM_SIMD
			return (__m128i)wasm_v128_load(p);
#else
			__m128i v;
			memcpy(&v, p, sizeof(v));
			return v;
#endif
		}

		static BASISU_FORCE_INLINE __m128i hdr_mip_loadu_si64_bytes(const uint8_t* p)
		{
#if BASISD_TRANSCODER_WASM_SIMD
			return (__m128i)wasm_v128_load64_zero(p);
#else
			uint64_t u[2] = { 0, 0 };
			memcpy(u, p, 8);
			__m128i v;
			memcpy(&v, u, sizeof(v));
			return v;
#endif
		}

		static BASISU_FORCE_INLINE __m128i hdr_mip_zext_lo_u16_u32(__m128i v)
		{
#if BASISD_TRANSCODER_WASM_SIMD
			return (__m128i)wasm_u32x4_extend_low_u16x8((v128_t)v);
#else
			return _mm_cvtepu16_epi32(v);
#endif
		}

		static BASISU_FORCE_INLINE __m128i hdr_mip_zext_hi_u16_u32(__m128i v)
		{
#if BASISD_TRANSCODER_WASM_SIMD
			return (__m128i)wasm_u32x4_extend_high_u16x8((v128_t)v);
#else
			return _mm_unpackhi_epi16(v, _mm_setzero_si128());
#endif
		}

		// Bit-exact vector sanitize_float32(): NaN, negative, -0.0f -> +0.0f; > 65504.0f (+Inf too) -> 65504.0f.
		static BASISU_FORCE_INLINE __m128 hdr_mip_sanitize_f32x4_sse(__m128i u)
		{
#if BASISD_TRANSCODER_WASM_SIMD
			const v128_t vu = (v128_t)u;
			const v128_t valid = wasm_u32x4_le(vu, wasm_u32x4_splat(0x7F800000U));
			const v128_t clamped = wasm_u32x4_min(vu, wasm_u32x4_splat(0x477FE000U));
			return (__m128)wasm_v128_and(clamped, valid);
#else
			const __m128i inf = _mm_set1_epi32(0x7F800000);
			const __m128i maxv = _mm_set1_epi32(0x477FE000);
			const __m128i valid = _mm_cmpeq_epi32(_mm_min_epu32(u, inf), u);
			const __m128i clamped = _mm_min_epu32(u, maxv);
			return _mm_castsi128_ps(_mm_and_si128(clamped, valid));
#endif
		}

		// Bit-exact vector sanitize_half() for 4 zero-extended uint16_t values in [0, 65535].
		static BASISU_FORCE_INLINE __m128 hdr_mip_sanitize_f16x4_to_f32x4_sse(__m128i h)
		{
#if BASISD_TRANSCODER_WASM_SIMD
			const v128_t vh = (v128_t)h;
			const v128_t valid = wasm_u32x4_le(vh, wasm_u32x4_splat(0x7C00U));
			const v128_t hs = wasm_v128_and(wasm_u32x4_min(vh, wasm_u32x4_splat(0x7BFFU)), valid);
			const v128_t is_sub = wasm_u32x4_lt(hs, wasm_u32x4_splat(0x0400U));
			const v128_t f_norm = wasm_i32x4_add(wasm_i32x4_shl(hs, 13), wasm_i32x4_splat(0x38000000));
			const v128_t f_sub = wasm_f32x4_mul(wasm_f32x4_convert_u32x4(hs), wasm_f32x4_splat(1.0f / 16777216.0f));
			return (__m128)wasm_v128_bitselect(f_sub, f_norm, is_sub);
#else
			const __m128i valid = _mm_cmpgt_epi32(_mm_set1_epi32(0x7C01), h);
			const __m128i hs = _mm_and_si128(_mm_min_epi32(h, _mm_set1_epi32(0x7BFF)), valid);
			const __m128i is_sub = _mm_cmpgt_epi32(_mm_set1_epi32(0x0400), hs);
			const __m128 f_norm = _mm_castsi128_ps(_mm_add_epi32(_mm_slli_epi32(hs, 13), _mm_set1_epi32(0x38000000)));
			const __m128 f_sub = _mm_mul_ps(_mm_cvtepi32_ps(hs), _mm_set1_ps(1.0f / 16777216.0f));
			return _mm_blendv_ps(f_norm, f_sub, _mm_castsi128_ps(is_sub));
#endif
		}

		// Unpacks 3 packed RGB vectors [R0,G0,B0,R1], [G1,B1,R2,G2], [B2,R3,G3,B3] into 4 pixel vectors [Rk,Gk,Bk,_].
		static BASISU_FORCE_INLINE void hdr_mip_unpack_rgb4_sse(__m128 a0, __m128 a1, __m128 a2, __m128& p0, __m128& p1, __m128& p2, __m128& p3)
		{
			p0 = a0;
#if BASISD_TRANSCODER_WASM_SIMD
			p1 = (__m128)wasm_i32x4_shuffle((v128_t)a0, (v128_t)a1, 3, 4, 5, 6);
			p2 = (__m128)wasm_i32x4_shuffle((v128_t)a1, (v128_t)a2, 2, 3, 4, 5);
			p3 = (__m128)wasm_i32x4_shuffle((v128_t)a2, (v128_t)a2, 1, 2, 3, 3);
#else
			p1 = _mm_castsi128_ps(_mm_alignr_epi8(_mm_castps_si128(a1), _mm_castps_si128(a0), 12));
			p2 = _mm_castsi128_ps(_mm_alignr_epi8(_mm_castps_si128(a2), _mm_castps_si128(a1), 8));
			p3 = _mm_shuffle_ps(a2, a2, _MM_SHUFFLE(3, 3, 2, 1));
#endif
		}

		// Computes 2 output RGB pixels from top-row pixels (p0,p1,p2,p3) and bottom-row pixels (q0,q1,q2,q3).
		// Lane 3 of all 8 input vectors is ignored. Writes exactly 6 floats to pOut.
		static BASISU_FORCE_INLINE void hdr_mip_box2x2_x2_sse(
			__m128 p0, __m128 p1, __m128 p2, __m128 p3,
			__m128 q0, __m128 q1, __m128 q2, __m128 q3,
			float* pOut)
		{
			const __m128d qtr = _mm_set1_pd(0.25);

			const __m128d rg0_s = _mm_mul_pd(
				_mm_add_pd(_mm_add_pd(_mm_add_pd(_mm_cvtps_pd(p0), _mm_cvtps_pd(p1)), _mm_cvtps_pd(q0)), _mm_cvtps_pd(q1)),
				qtr);

			const __m128d rg1_s = _mm_mul_pd(
				_mm_add_pd(_mm_add_pd(_mm_add_pd(_mm_cvtps_pd(p2), _mm_cvtps_pd(p3)), _mm_cvtps_pd(q2)), _mm_cvtps_pd(q3)),
				qtr);

			const __m128d b01_s = _mm_mul_pd(
				_mm_add_pd(_mm_add_pd(_mm_add_pd(
					_mm_cvtps_pd(_mm_unpackhi_ps(p0, p2)),
					_mm_cvtps_pd(_mm_unpackhi_ps(p1, p3))),
					_mm_cvtps_pd(_mm_unpackhi_ps(q0, q2))),
					_mm_cvtps_pd(_mm_unpackhi_ps(q1, q3))),
				qtr);

			const __m128 rg0 = _mm_cvtpd_ps(rg0_s);	// [R_out0, G_out0, 0, 0]
			const __m128 rg1 = _mm_cvtpd_ps(rg1_s);	// [R_out1, G_out1, 0, 0]
			const __m128 b01 = _mm_cvtpd_ps(b01_s);	// [B_out0, B_out1, 0, 0]

			const __m128 b0r1_b1g1 = _mm_unpacklo_ps(b01, rg1);	// [B_out0, R_out1, B_out1, G_out1]
			const __m128 out0 = _mm_movelh_ps(rg0, b0r1_b1g1);	// [R_out0, G_out0, B_out0, R_out1]
			const __m128 out1 = _mm_shuffle_ps(b0r1_b1g1, b0r1_b1g1, _MM_SHUFFLE(2, 3, 2, 3));	// [G_out1, B_out1, G_out1, B_out1]

#if BASISD_TRANSCODER_WASM_SIMD
			wasm_v128_store(pOut, (v128_t)out0);
			wasm_v128_store64_lane(pOut + 4, (v128_t)out1, 0);
#else
			_mm_storeu_ps(pOut, out0);
			alignas(16) float tmp[4];
			_mm_store_ps(tmp, out1);
			memcpy(pOut + 4, tmp, sizeof(float) * 2);
#endif
		}

		// Packed float32 RGB row (levels >= 2, in-place safe: all 24 floats read before 6 floats written).
		static void downsample_row_rgb_simd(const float* pRow0, const float* pRow1, float* pOut, uint32_t n)
		{
			BASIST_ASSERT((n >= 2) && ((n & 1U) == 0));
			BASIST_HDR_MIP_SIMD_DISPATCH_HOOK(basist::cHdrMipSimd_RGB_Box2x2x2);
			for (uint32_t x = 0; x < n; x += 2, pRow0 += 12, pRow1 += 12, pOut += 6)
			{
				const __m128 a0 = _mm_loadu_ps(pRow0);
				const __m128 a1 = _mm_loadu_ps(pRow0 + 4);
				const __m128 a2 = _mm_loadu_ps(pRow0 + 8);
				const __m128 b0 = _mm_loadu_ps(pRow1);
				const __m128 b1 = _mm_loadu_ps(pRow1 + 4);
				const __m128 b2 = _mm_loadu_ps(pRow1 + 8);
				__m128 p0, p1, p2, p3, q0, q1, q2, q3;
				hdr_mip_unpack_rgb4_sse(a0, a1, a2, p0, p1, p2, p3);
				hdr_mip_unpack_rgb4_sse(b0, b1, b2, q0, q1, q2, q3);
				hdr_mip_box2x2_x2_sse(p0, p1, p2, p3, q0, q1, q2, q3, pOut);
			}
		}

		// Level 0 -> 1 float32 3-component RGB row (reads exactly 48 bytes per row per 2 output pixels).
		static void downsample_row_l0_f32_rgb_simd(const uint8_t* pRow0, const uint8_t* pRow1, float* pOut, uint32_t n)
		{
			BASIST_ASSERT((n >= 2) && ((n & 1U) == 0));
			BASIST_HDR_MIP_SIMD_DISPATCH_HOOK(basist::cHdrMipSimd_L0_F32_RGB_Box2x2x2);
			for (uint32_t x = 0; x < n; x += 2, pRow0 += 48, pRow1 += 48, pOut += 6)
			{
				const __m128 a0 = hdr_mip_sanitize_f32x4_sse(hdr_mip_loadu_si128_bytes(pRow0));
				const __m128 a1 = hdr_mip_sanitize_f32x4_sse(hdr_mip_loadu_si128_bytes(pRow0 + 16));
				const __m128 a2 = hdr_mip_sanitize_f32x4_sse(hdr_mip_loadu_si128_bytes(pRow0 + 32));
				const __m128 b0 = hdr_mip_sanitize_f32x4_sse(hdr_mip_loadu_si128_bytes(pRow1));
				const __m128 b1 = hdr_mip_sanitize_f32x4_sse(hdr_mip_loadu_si128_bytes(pRow1 + 16));
				const __m128 b2 = hdr_mip_sanitize_f32x4_sse(hdr_mip_loadu_si128_bytes(pRow1 + 32));
				__m128 p0, p1, p2, p3, q0, q1, q2, q3;
				hdr_mip_unpack_rgb4_sse(a0, a1, a2, p0, p1, p2, p3);
				hdr_mip_unpack_rgb4_sse(b0, b1, b2, q0, q1, q2, q3);
				hdr_mip_box2x2_x2_sse(p0, p1, p2, p3, q0, q1, q2, q3, pOut);
			}
		}

		// Level 0 -> 1 float32 4-component RGBA row (reads 4 RGBA pixels = 64 bytes per row; alpha lane is ignored).
		static void downsample_row_l0_f32_rgba_simd(const uint8_t* pRow0, const uint8_t* pRow1, float* pOut, uint32_t n)
		{
			BASIST_ASSERT((n >= 2) && ((n & 1U) == 0));
			BASIST_HDR_MIP_SIMD_DISPATCH_HOOK(basist::cHdrMipSimd_L0_F32_RGBA_Box2x2x2);
			for (uint32_t x = 0; x < n; x += 2, pRow0 += 64, pRow1 += 64, pOut += 6)
			{
				const __m128 p0 = hdr_mip_sanitize_f32x4_sse(hdr_mip_loadu_si128_bytes(pRow0));
				const __m128 p1 = hdr_mip_sanitize_f32x4_sse(hdr_mip_loadu_si128_bytes(pRow0 + 16));
				const __m128 p2 = hdr_mip_sanitize_f32x4_sse(hdr_mip_loadu_si128_bytes(pRow0 + 32));
				const __m128 p3 = hdr_mip_sanitize_f32x4_sse(hdr_mip_loadu_si128_bytes(pRow0 + 48));
				const __m128 q0 = hdr_mip_sanitize_f32x4_sse(hdr_mip_loadu_si128_bytes(pRow1));
				const __m128 q1 = hdr_mip_sanitize_f32x4_sse(hdr_mip_loadu_si128_bytes(pRow1 + 16));
				const __m128 q2 = hdr_mip_sanitize_f32x4_sse(hdr_mip_loadu_si128_bytes(pRow1 + 32));
				const __m128 q3 = hdr_mip_sanitize_f32x4_sse(hdr_mip_loadu_si128_bytes(pRow1 + 48));
				hdr_mip_box2x2_x2_sse(p0, p1, p2, p3, q0, q1, q2, q3, pOut);
			}
		}

		// Level 0 -> 1 half_float 3-component RGB row (reads exactly 24 bytes per row per 2 output pixels).
		static void downsample_row_l0_f16_rgb_simd(const uint8_t* pRow0, const uint8_t* pRow1, float* pOut, uint32_t n)
		{
			BASIST_ASSERT((n >= 2) && ((n & 1U) == 0));
			BASIST_HDR_MIP_SIMD_DISPATCH_HOOK(basist::cHdrMipSimd_L0_F16_RGB_Box2x2x2);
			for (uint32_t x = 0; x < n; x += 2, pRow0 += 24, pRow1 += 24, pOut += 6)
			{
				const __m128i r0_lo = hdr_mip_loadu_si128_bytes(pRow0);
				const __m128i r0_hi = hdr_mip_loadu_si64_bytes(pRow0 + 16);
				const __m128i r1_lo = hdr_mip_loadu_si128_bytes(pRow1);
				const __m128i r1_hi = hdr_mip_loadu_si64_bytes(pRow1 + 16);

				const __m128 a0 = hdr_mip_sanitize_f16x4_to_f32x4_sse(hdr_mip_zext_lo_u16_u32(r0_lo));
				const __m128 a1 = hdr_mip_sanitize_f16x4_to_f32x4_sse(hdr_mip_zext_hi_u16_u32(r0_lo));
				const __m128 a2 = hdr_mip_sanitize_f16x4_to_f32x4_sse(hdr_mip_zext_lo_u16_u32(r0_hi));
				const __m128 b0 = hdr_mip_sanitize_f16x4_to_f32x4_sse(hdr_mip_zext_lo_u16_u32(r1_lo));
				const __m128 b1 = hdr_mip_sanitize_f16x4_to_f32x4_sse(hdr_mip_zext_hi_u16_u32(r1_lo));
				const __m128 b2 = hdr_mip_sanitize_f16x4_to_f32x4_sse(hdr_mip_zext_lo_u16_u32(r1_hi));

				__m128 p0, p1, p2, p3, q0, q1, q2, q3;
				hdr_mip_unpack_rgb4_sse(a0, a1, a2, p0, p1, p2, p3);
				hdr_mip_unpack_rgb4_sse(b0, b1, b2, q0, q1, q2, q3);
				hdr_mip_box2x2_x2_sse(p0, p1, p2, p3, q0, q1, q2, q3, pOut);
			}
		}

		// Level 0 -> 1 half_float 4-component RGBA row (reads 4 RGBA pixels = 32 bytes per row; alpha lane is ignored).
		static void downsample_row_l0_f16_rgba_simd(const uint8_t* pRow0, const uint8_t* pRow1, float* pOut, uint32_t n)
		{
			BASIST_ASSERT((n >= 2) && ((n & 1U) == 0));
			BASIST_HDR_MIP_SIMD_DISPATCH_HOOK(basist::cHdrMipSimd_L0_F16_RGBA_Box2x2x2);
			for (uint32_t x = 0; x < n; x += 2, pRow0 += 32, pRow1 += 32, pOut += 6)
			{
				const __m128i r0_01 = hdr_mip_loadu_si128_bytes(pRow0);
				const __m128i r0_23 = hdr_mip_loadu_si128_bytes(pRow0 + 16);
				const __m128i r1_01 = hdr_mip_loadu_si128_bytes(pRow1);
				const __m128i r1_23 = hdr_mip_loadu_si128_bytes(pRow1 + 16);

				const __m128 p0 = hdr_mip_sanitize_f16x4_to_f32x4_sse(hdr_mip_zext_lo_u16_u32(r0_01));
				const __m128 p1 = hdr_mip_sanitize_f16x4_to_f32x4_sse(hdr_mip_zext_hi_u16_u32(r0_01));
				const __m128 p2 = hdr_mip_sanitize_f16x4_to_f32x4_sse(hdr_mip_zext_lo_u16_u32(r0_23));
				const __m128 p3 = hdr_mip_sanitize_f16x4_to_f32x4_sse(hdr_mip_zext_hi_u16_u32(r0_23));
				const __m128 q0 = hdr_mip_sanitize_f16x4_to_f32x4_sse(hdr_mip_zext_lo_u16_u32(r1_01));
				const __m128 q1 = hdr_mip_sanitize_f16x4_to_f32x4_sse(hdr_mip_zext_hi_u16_u32(r1_01));
				const __m128 q2 = hdr_mip_sanitize_f16x4_to_f32x4_sse(hdr_mip_zext_lo_u16_u32(r1_23));
				const __m128 q3 = hdr_mip_sanitize_f16x4_to_f32x4_sse(hdr_mip_zext_hi_u16_u32(r1_23));
				hdr_mip_box2x2_x2_sse(p0, p1, p2, p3, q0, q1, q2, q3, pOut);
			}
		}
#elif BASISD_TRANSCODER_NEON
		// Bit-exact vector sanitize_float32(): NaN, negative, -0.0f -> +0.0f; > 65504.0f (+Inf too) -> 65504.0f.
		static BASISU_FORCE_INLINE float32x4_t hdr_mip_sanitize_f32x4_neon(uint32x4_t u)
		{
			const uint32x4_t valid = vcleq_u32(u, vdupq_n_u32(0x7F800000U));
			const uint32x4_t clamped = vminq_u32(u, vdupq_n_u32(0x477FE000U));
			return vreinterpretq_f32_u32(vandq_u32(clamped, valid));
		}

		// Bit-exact vector sanitize_half() for 4 zero-extended uint16_t values in [0, 65535].
		static BASISU_FORCE_INLINE float32x4_t hdr_mip_sanitize_f16x4_to_f32x4_neon(uint32x4_t h)
		{
			const uint32x4_t valid = vcleq_u32(h, vdupq_n_u32(0x7C00U));
			const uint32x4_t hs = vandq_u32(vminq_u32(h, vdupq_n_u32(0x7BFFU)), valid);
			const uint32x4_t is_sub = vcltq_u32(hs, vdupq_n_u32(0x0400U));
			const float32x4_t f_norm = vreinterpretq_f32_u32(vaddq_u32(vshlq_n_u32(hs, 13), vdupq_n_u32(0x38000000U)));
			const float32x4_t f_sub = vmulq_f32(vcvtq_f32_u32(hs), vdupq_n_f32(1.0f / 16777216.0f));
			return vbslq_f32(is_sub, f_sub, f_norm);
		}

		// Single-channel 2x2 box for 2 output pixels from 4 top-row samples [c0,c1,c2,c3] and 4 bottom-row samples [d0,d1,d2,d3].
		// Strict IEEE-754 left-to-right float64 order: (((a0 + a1) + b0) + b1) * 0.25 -> float32.
		static BASISU_FORCE_INLINE float32x2_t hdr_mip_box2x2_chan_neon(float32x4_t a, float32x4_t b)
		{
			const float32x2_t a_even = vuzp1_f32(vget_low_f32(a), vget_high_f32(a));
			const float32x2_t a_odd = vuzp2_f32(vget_low_f32(a), vget_high_f32(a));
			const float32x2_t b_even = vuzp1_f32(vget_low_f32(b), vget_high_f32(b));
			const float32x2_t b_odd = vuzp2_f32(vget_low_f32(b), vget_high_f32(b));

			const float64x2_t s0 = vaddq_f64(vcvt_f64_f32(a_even), vcvt_f64_f32(a_odd));
			const float64x2_t s1 = vaddq_f64(s0, vcvt_f64_f32(b_even));
			const float64x2_t s2 = vaddq_f64(s1, vcvt_f64_f32(b_odd));
			return vcvt_f32_f64(vmulq_f64(s2, vdupq_n_f64(0.25)));
		}

		static void downsample_row_rgb_simd(const float* pRow0, const float* pRow1, float* pOut, uint32_t n)
		{
			BASIST_ASSERT((n >= 2) && ((n & 1U) == 0));
			BASIST_HDR_MIP_SIMD_DISPATCH_HOOK(basist::cHdrMipSimd_RGB_Box2x2x2);
			for (uint32_t x = 0; x < n; x += 2, pRow0 += 12, pRow1 += 12, pOut += 6)
			{
				const float32x4x3_t va = vld3q_f32(pRow0);
				const float32x4x3_t vb = vld3q_f32(pRow1);
				float32x2x3_t out;
				out.val[0] = hdr_mip_box2x2_chan_neon(va.val[0], vb.val[0]);
				out.val[1] = hdr_mip_box2x2_chan_neon(va.val[1], vb.val[1]);
				out.val[2] = hdr_mip_box2x2_chan_neon(va.val[2], vb.val[2]);
				vst3_f32(pOut, out);
			}
		}

		static void downsample_row_l0_f32_rgb_simd(const uint8_t* pRow0, const uint8_t* pRow1, float* pOut, uint32_t n)
		{
			BASIST_ASSERT((n >= 2) && ((n & 1U) == 0));
			BASIST_HDR_MIP_SIMD_DISPATCH_HOOK(basist::cHdrMipSimd_L0_F32_RGB_Box2x2x2);
			for (uint32_t x = 0; x < n; x += 2, pRow0 += 48, pRow1 += 48, pOut += 6)
			{
				uint32_t tmp0[12], tmp1[12];
				memcpy(tmp0, pRow0, sizeof(tmp0));
				memcpy(tmp1, pRow1, sizeof(tmp1));
				const uint32x4x3_t va = vld3q_u32(tmp0);
				const uint32x4x3_t vb = vld3q_u32(tmp1);
				float32x2x3_t out;
				out.val[0] = hdr_mip_box2x2_chan_neon(hdr_mip_sanitize_f32x4_neon(va.val[0]), hdr_mip_sanitize_f32x4_neon(vb.val[0]));
				out.val[1] = hdr_mip_box2x2_chan_neon(hdr_mip_sanitize_f32x4_neon(va.val[1]), hdr_mip_sanitize_f32x4_neon(vb.val[1]));
				out.val[2] = hdr_mip_box2x2_chan_neon(hdr_mip_sanitize_f32x4_neon(va.val[2]), hdr_mip_sanitize_f32x4_neon(vb.val[2]));
				vst3_f32(pOut, out);
			}
		}

		static void downsample_row_l0_f32_rgba_simd(const uint8_t* pRow0, const uint8_t* pRow1, float* pOut, uint32_t n)
		{
			BASIST_ASSERT((n >= 2) && ((n & 1U) == 0));
			BASIST_HDR_MIP_SIMD_DISPATCH_HOOK(basist::cHdrMipSimd_L0_F32_RGBA_Box2x2x2);
			for (uint32_t x = 0; x < n; x += 2, pRow0 += 64, pRow1 += 64, pOut += 6)
			{
				uint32_t tmp0[16], tmp1[16];
				memcpy(tmp0, pRow0, sizeof(tmp0));
				memcpy(tmp1, pRow1, sizeof(tmp1));
				const uint32x4x4_t va = vld4q_u32(tmp0);
				const uint32x4x4_t vb = vld4q_u32(tmp1);
				float32x2x3_t out;
				out.val[0] = hdr_mip_box2x2_chan_neon(hdr_mip_sanitize_f32x4_neon(va.val[0]), hdr_mip_sanitize_f32x4_neon(vb.val[0]));
				out.val[1] = hdr_mip_box2x2_chan_neon(hdr_mip_sanitize_f32x4_neon(va.val[1]), hdr_mip_sanitize_f32x4_neon(vb.val[1]));
				out.val[2] = hdr_mip_box2x2_chan_neon(hdr_mip_sanitize_f32x4_neon(va.val[2]), hdr_mip_sanitize_f32x4_neon(vb.val[2]));
				vst3_f32(pOut, out);
			}
		}

		static void downsample_row_l0_f16_rgb_simd(const uint8_t* pRow0, const uint8_t* pRow1, float* pOut, uint32_t n)
		{
			BASIST_ASSERT((n >= 2) && ((n & 1U) == 0));
			BASIST_HDR_MIP_SIMD_DISPATCH_HOOK(basist::cHdrMipSimd_L0_F16_RGB_Box2x2x2);
			for (uint32_t x = 0; x < n; x += 2, pRow0 += 24, pRow1 += 24, pOut += 6)
			{
				uint16_t tmp0[12], tmp1[12];
				memcpy(tmp0, pRow0, sizeof(tmp0));
				memcpy(tmp1, pRow1, sizeof(tmp1));
				const uint16x4x3_t va = vld3_u16(tmp0);
				const uint16x4x3_t vb = vld3_u16(tmp1);
				float32x2x3_t out;
				out.val[0] = hdr_mip_box2x2_chan_neon(hdr_mip_sanitize_f16x4_to_f32x4_neon(vmovl_u16(va.val[0])), hdr_mip_sanitize_f16x4_to_f32x4_neon(vmovl_u16(vb.val[0])));
				out.val[1] = hdr_mip_box2x2_chan_neon(hdr_mip_sanitize_f16x4_to_f32x4_neon(vmovl_u16(va.val[1])), hdr_mip_sanitize_f16x4_to_f32x4_neon(vmovl_u16(vb.val[1])));
				out.val[2] = hdr_mip_box2x2_chan_neon(hdr_mip_sanitize_f16x4_to_f32x4_neon(vmovl_u16(va.val[2])), hdr_mip_sanitize_f16x4_to_f32x4_neon(vmovl_u16(vb.val[2])));
				vst3_f32(pOut, out);
			}
		}

		static void downsample_row_l0_f16_rgba_simd(const uint8_t* pRow0, const uint8_t* pRow1, float* pOut, uint32_t n)
		{
			BASIST_ASSERT((n >= 2) && ((n & 1U) == 0));
			BASIST_HDR_MIP_SIMD_DISPATCH_HOOK(basist::cHdrMipSimd_L0_F16_RGBA_Box2x2x2);
			for (uint32_t x = 0; x < n; x += 2, pRow0 += 32, pRow1 += 32, pOut += 6)
			{
				uint16_t tmp0[16], tmp1[16];
				memcpy(tmp0, pRow0, sizeof(tmp0));
				memcpy(tmp1, pRow1, sizeof(tmp1));
				const uint16x4x4_t va = vld4_u16(tmp0);
				const uint16x4x4_t vb = vld4_u16(tmp1);
				float32x2x3_t out;
				out.val[0] = hdr_mip_box2x2_chan_neon(hdr_mip_sanitize_f16x4_to_f32x4_neon(vmovl_u16(va.val[0])), hdr_mip_sanitize_f16x4_to_f32x4_neon(vmovl_u16(vb.val[0])));
				out.val[1] = hdr_mip_box2x2_chan_neon(hdr_mip_sanitize_f16x4_to_f32x4_neon(vmovl_u16(va.val[1])), hdr_mip_sanitize_f16x4_to_f32x4_neon(vmovl_u16(vb.val[1])));
				out.val[2] = hdr_mip_box2x2_chan_neon(hdr_mip_sanitize_f16x4_to_f32x4_neon(vmovl_u16(va.val[2])), hdr_mip_sanitize_f16x4_to_f32x4_neon(vmovl_u16(vb.val[2])));
				vst3_f32(pOut, out);
			}
		}
#endif

		// The next level: the same box as image_transcoder's (2x2; 3 taps for an odd size's last column/row; a 1-wide/1-high axis is passed through).
		// pDst may be src.m_pRGB: every texel still to be read is past the output texel written. The sum is in double: exact for n equal floats (n <= 9),
		// so a solid image stays solid. The input is <= 65504, so the averages are too.
		static void downsample(const level_view& src, float* pDst)
		{
			const uint32_t sw = src.m_width, sh = src.m_height;
			const uint32_t dw = basisu::maximum<uint32_t>(1, sw >> 1), dh = basisu::maximum<uint32_t>(1, sh >> 1);
			const uint32_t last_tx = sw - 2 * (dw - 1);					// 1 (width 1), 2, or 3 (odd width >= 3)
#if BASISD_TRANSCODER_SIMD
			const uint32_t num_2x2 = (last_tx == 2) ? dw : (dw - 1);	// plain 2x2 boxes per two-row band
			const bool use_simd = basisu_transcoder_is_simd_enabled() && (num_2x2 >= 2);
			const bool simd_l0 = use_simd && (!src.m_pRGB) && (src.m_width == src.m_src_width) && (src.m_height == src.m_src_height);
#endif

			for (uint32_t y = 0; y < dh; y++)
			{
				const uint32_t ty = (y == (dh - 1)) ? (sh - 2 * (dh - 1)) : 2;
				float* pOutRow = pDst + (size_t)y * dw * 3;
				uint32_t x = 0;

#if BASISD_TRANSCODER_SIMD
				if (use_simd && (ty == 2))
				{
					const uint32_t n2 = num_2x2 & ~1U;
					if (src.m_pRGB)
					{
						const float* pRow0 = src.m_pRGB + (size_t)(2 * y) * sw * 3;
						const float* pRow1 = pRow0 + (size_t)sw * 3;
						downsample_row_rgb_simd(pRow0, pRow1, pOutRow, n2);
						x = n2;
					}
					else if (simd_l0)
					{
						const uint32_t sy0 = src.m_y_flip ? (sh - 1 - (2 * y)) : (2 * y);
						const uint32_t sy1 = src.m_y_flip ? (sh - 1 - (2 * y + 1)) : (2 * y + 1);
						const uint8_t* pRow0 = src.m_pPixels + (size_t)sy0 * src.m_row_bytes;
						const uint8_t* pRow1 = src.m_pPixels + (size_t)sy1 * src.m_row_bytes;
						if (!src.m_is_half)
						{
							if (src.m_texel_bytes == 12)
							{
								downsample_row_l0_f32_rgb_simd(pRow0, pRow1, pOutRow, n2);
								x = n2;
							}
							else if (src.m_texel_bytes == 16)
							{
								downsample_row_l0_f32_rgba_simd(pRow0, pRow1, pOutRow, n2);
								x = n2;
							}
						}
						else
						{
							if (src.m_texel_bytes == 6)
							{
								downsample_row_l0_f16_rgb_simd(pRow0, pRow1, pOutRow, n2);
								x = n2;
							}
							else if (src.m_texel_bytes == 8)
							{
								downsample_row_l0_f16_rgba_simd(pRow0, pRow1, pOutRow, n2);
								x = n2;
							}
						}
					}
				}
#endif

				for (; x < dw; x++)
				{
					const uint32_t tx = (x == (dw - 1)) ? last_tx : 2;

					double sum[3] = { 0.0, 0.0, 0.0 };
					for (uint32_t j = 0; j < ty; j++)
					{
						float t[3 * 3];
						src.fetch(x * 2, y * 2 + j, tx, t);
						for (uint32_t i = 0; i < tx * 3; i++)
							sum[i % 3] += t[i];
					}

					float* pOut = pOutRow + (size_t)x * 3;
					for (uint32_t c = 0; c < 3; c++)
						pOut[c] = (float)(sum[c] / (double)(tx * ty));
				}
			}
		}

		struct encode_job
		{
			level_view m_src;
			transcoder_texture_format m_fmt;
			bool m_high_quality;
			uint8_t* m_pDst;
			uint32_t m_dst_pitch, m_bytes_per_unit;		// blocks, or pixels for the uncompressed formats
			uint32_t m_block_rows_per_band;
			std::atomic<bool> m_failed;
		};

		// Encodes one band of whole block rows (a job pool task). Never throws, allocates or waits, and no band depends on another.
		static void encode_band_task(void* pData, uint32_t band_index)
		{
			encode_job& job = *static_cast<encode_job*>(pData);
			const level_view& src = job.m_src;
			const uint32_t num_blocks_x = (src.m_width + 3) >> 2, num_blocks_y = (src.m_height + 3) >> 2;
			const uint32_t by_begin = band_index * job.m_block_rows_per_band, by_end = basisu::minimum(by_begin + job.m_block_rows_per_band, num_blocks_y);
			const uint32_t bytes_per_unit = job.m_bytes_per_unit;
			const size_t dst_row_bytes = (size_t)job.m_dst_pitch * bytes_per_unit;
			const bool uncompressed = basis_transcoder_format_is_uncompressed(job.m_fmt), is_astc = (job.m_fmt == transcoder_texture_format::cTFASTC_HDR_4x4_RGBA);

			astc_6x6_hdr::fast_bc6h_params bc6h_params;
			bc6h_params.m_max_2subset_pats_to_try = job.m_high_quality ? 1 : 0;	// as the other BC6H transcodes
			astc_hdr_4x4_rt::encoder_params astc_params;
			astc_params.set_high_quality(job.m_high_quality);

			for (uint32_t by = by_begin; by < by_end; by++)
			{
				for (uint32_t bx = 0; bx < num_blocks_x; bx++)
				{
					float texels[16][3];
					for (uint32_t y = 0; y < 4; y++)
						src.fetch(bx * 4, basisu::minimum(by * 4 + y, src.m_height - 1), 4, texels[y * 4]);

					// The texels are in [0, 65504], the half formats' and BC6H's own maximum. The other two are lower: RGB9E5's (65408) is applied by
					// pack_rgb9e5(), ASTC HDR's (65216) here.
					if (!uncompressed)
					{
						// Non-negative halfs order like their bits, so the integer min is an exact clamp.
						const half_float max_half = (half_float)(is_astc ? cHDRImageMaxASTCHDR4x4Bits : cHDRImageMaxHalfBits);
						half_float halfs[16 * 3];
						for (uint32_t i = 0; i < 16 * 3; i++)
							halfs[i] = basisu::minimum(float_to_half(texels[i / 3][i % 3]), max_half);

						uint8_t* pBlock = job.m_pDst + by * dst_row_bytes + (size_t)bx * bytes_per_unit;
						if (is_astc)
						{
							astc_helpers::astc_block blk;
							if (!astc_hdr_4x4_rt::encode_block(halfs, blk, astc_params))
							{
								BASIST_ASSERT(0);	// an internal failure: never seen
								job.m_failed.store(true, std::memory_order_relaxed);
								return;
							}
							memcpy(pBlock, &blk, sizeof(blk));
						}
						else
						{
							bc6h_block blk;
							astc_6x6_hdr::fast_encode_bc6h(halfs, &blk, bc6h_params);
							memcpy(pBlock, &blk, sizeof(blk));
						}
						continue;
					}

					// Only the texels inside the level
					const uint32_t max_x = basisu::minimum<uint32_t>(4, src.m_width - bx * 4), max_y = basisu::minimum<uint32_t>(4, src.m_height - by * 4);
					for (uint32_t y = 0; y < max_y; y++)
					{
						uint8_t* pRow = job.m_pDst + ((size_t)by * 4 + y) * dst_row_bytes + (size_t)bx * 4 * bytes_per_unit;
						for (uint32_t x = 0; x < max_x; x++, pRow += bytes_per_unit)
						{
							const float* pT = texels[y * 4 + x];
							if (job.m_fmt == transcoder_texture_format::cTFRGB_9E5)
							{
								const uint32_t packed = astc_helpers::pack_rgb9e5(pT[0], pT[1], pT[2]);
								memcpy(pRow, &packed, sizeof(packed));
							}
							else
							{
								const half_float rgba[4] = { float_to_half(pT[0]), float_to_half(pT[1]), float_to_half(pT[2]), 0x3C00 };	// A = 1.0
								memcpy(pRow, rgba, bytes_per_unit);	// RGB_HALF: the first 3
							}
						}
					}
				}
			}
		}

		// Encodes the levels of a validated call. False: out of memory (nothing written yet), or the internal encode_block() failure.
		static bool transcode_levels(const level_view& level0, const hdr_image_mip_params& params, const image_mip_chain_info& info, const image_mip_level_dst* pLevels, const char* pWho)
		{
			basisu::vector<float> level_buf;
			if ((info.m_total_levels > 1) && (!level_buf.try_resize((size_t)info.m_levels[1].m_width * info.m_levels[1].m_height * 3)))
			{
				BASISU_DEVEL_ERROR("%s: out of memory\n", pWho);
				return false;
			}

			encode_job job;
			job.m_src = level0;
			job.m_fmt = params.m_fmt;
			job.m_high_quality = (params.m_decode_flags & cDecodeFlagsHighQuality) != 0;
			job.m_bytes_per_unit = basis_get_bytes_per_block_or_pixel(params.m_fmt);
			job.m_failed = false;

			for (uint32_t k = 0; k < info.m_total_levels; k++)
			{
				const image_mip_level_info& l = info.m_levels[k];
				if (k)
				{
					downsample(job.m_src, level_buf.data());
					job.m_src.m_pRGB = level_buf.data();
					job.m_src.m_width = l.m_width;
					job.m_src.m_height = l.m_height;
				}

				job.m_pDst = static_cast<uint8_t*>(pLevels[k].m_pData);
				job.m_dst_pitch = pLevels[k].m_row_pitch_in_blocks_or_pixels;
				if (!job.m_dst_pitch)
					job.m_dst_pitch = basis_transcoder_format_is_uncompressed(params.m_fmt) ? l.m_width : l.m_num_blocks_x;

				// Banded as the ASTC HDR transcodes, but with its own band minimum and serial limit (see basisu_transcoder.h).
				transcoder_job_pool* pJob_pool = imgxc::use_job_pool_for(params.m_decode_flags, l.m_num_blocks_x, l.m_num_blocks_y, k ? nullptr : pWho) ? basisu_transcoder_get_job_pool() : nullptr;
				const uint32_t total_threads = pJob_pool ? pJob_pool->get_total_threads() : 1;
				const uint64_t min_threaded_blocks = (uint64_t)(BASISU_HDR_IMAGE_MIN_THREADED_BLOCKS);	// a local: no -Wtype-limits warning for 0
				job.m_block_rows_per_band = ((total_threads > 1) && (((uint64_t)l.m_num_blocks_x * l.m_num_blocks_y) >= min_threaded_blocks)) ?
					astc_hdr_block_rows_per_band((uint64_t)(BASISU_HDR_IMAGE_MIN_BLOCKS_PER_BAND), l.m_num_blocks_x, l.m_num_blocks_y, total_threads, 1) : 0;
				if (!job.m_block_rows_per_band)
				{
					// Serial: one band
					pJob_pool = nullptr;
					job.m_block_rows_per_band = l.m_num_blocks_y;
				}

				run_tasks(pJob_pool, (l.m_num_blocks_y + job.m_block_rows_per_band - 1) / job.m_block_rows_per_band, encode_band_task, &job);
				if (job.m_failed)
				{
					BASISU_DEVEL_ERROR("%s: ASTC HDR 4x4 encoding failed\n", pWho);
					return false;
				}
			}

			return true;
		}

	} // namespace hdrimgxc

	float hdr_image_get_max_value(transcoder_texture_format fmt)
	{
		return hdrimgxc::max_value(fmt);
	}

	void hdr_image_mip_params::clear()
	{
		m_fmt = transcoder_texture_format::cTFRGBA_HALF;
		m_decode_flags = 0;
		m_y_flip = false;
		m_div4_mode = image_mip0_div4_mode::cNone;
		m_smallest_dimension = 1;
		m_max_levels = 0;
	}

	hdr_image_transcoder::hdr_image_transcoder()
	{
		clear();
	}

	void hdr_image_transcoder::clear()
	{
		m_pPixels = nullptr;
		m_width = 0;
		m_height = 0;
		m_num_comps = 0;
		m_row_pitch = 0;
		m_pixel_type = hdr_image_pixel_type::cFloat32;
		m_init_succeeded = false;
	}

	bool hdr_image_transcoder::init_float32(const float* pPixels, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t row_pitch_in_pixels)
	{
		return init(pPixels, hdr_image_pixel_type::cFloat32, width, height, num_comps, row_pitch_in_pixels);
	}

	bool hdr_image_transcoder::init_half(const half_float* pPixels, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t row_pitch_in_pixels)
	{
		return init(pPixels, hdr_image_pixel_type::cHalf, width, height, num_comps, row_pitch_in_pixels);
	}

	bool hdr_image_transcoder::init(const void* pPixels, hdr_image_pixel_type pixel_type, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t row_pitch_in_pixels)
	{
		clear();

		const uint32_t pitch = row_pitch_in_pixels ? row_pitch_in_pixels : width;
		const uint32_t texel_bytes = num_comps * ((pixel_type == hdr_image_pixel_type::cHalf) ? (uint32_t)sizeof(half_float) : (uint32_t)sizeof(float));

		const char* pErr = nullptr;
		if (!pPixels)
			pErr = "null pixels";
		else if (!imgxc::dims_ok(width, height))
			pErr = "width or height is 0 or above BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION";
		else if ((num_comps != 3) && (num_comps != 4))
			pErr = "num_comps isn't 3 or 4";
		else if (pitch < width)
			pErr = "row_pitch_in_pixels is below width";
		else if ((((uint64_t)(height - 1) * pitch + width) * texel_bytes) > (uint64_t)SIZE_MAX)	// < 2^(14 + 32 + 4): no overflow
			pErr = "the pixels' extent doesn't fit size_t";

		if (pErr)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("hdr_image_transcoder::init: %s\n", pErr);
			return false;
		}

		m_pPixels = pPixels;
		m_width = width;
		m_height = height;
		m_num_comps = num_comps;
		m_row_pitch = pitch;
		m_pixel_type = pixel_type;
		m_init_succeeded = true;
		return true;
	}

	bool hdr_image_transcoder::is_transcode_format_supported(transcoder_texture_format fmt) const
	{
		if (!m_init_succeeded)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("hdr_image_transcoder::is_transcode_format_supported: init_float32()/init_half() wasn't called or failed\n");
			return false;
		}
		return hdrimgxc::max_value(fmt) != 0.0f;
	}

	// Validates a call's parameters and fills info. Returns nullptr, or what's wrong (a caller error: the public entry points assert).
	const char* hdr_image_transcoder::validate(const hdr_image_mip_params& params, image_mip_chain_info& info) const
	{
		info.clear();

		if (!m_init_succeeded)
			return "init_float32()/init_half() wasn't called or failed";
		if (!is_transcode_format_supported(params.m_fmt))
			return "unsupported format";
		// An enum class can hold any value of its underlying type.
		if ((uint32_t)params.m_div4_mode > (uint32_t)image_mip0_div4_mode::cPointResample)
			return "invalid div4 mode";
		if (!params.m_smallest_dimension)
			return "m_smallest_dimension is 0";

		uint32_t w, h;
		imgxc::div4_padded_dims(m_width, m_height, params.m_div4_mode != image_mip0_div4_mode::cNone, w, h);
		if (!imgxc::fill_mip_chain_info(params.m_fmt, w, h, params.m_smallest_dimension, params.m_max_levels, basis_transcoder_format_is_uncompressed(params.m_fmt), false,
			info, "hdr_image_transcoder"))
			return "a level is too large";	// can't happen
		return nullptr;
	}

	uint32_t hdr_image_transcoder::get_image_level_size_in_bytes(transcoder_texture_format fmt, image_mip0_div4_mode div4_mode) const
	{
		hdr_image_mip_params params;
		params.m_fmt = fmt;
		params.m_div4_mode = div4_mode;
		params.m_max_levels = 1;

		image_mip_chain_info info;
		const char* pErr = validate(params, info);
		if (pErr)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("hdr_image_transcoder::get_image_level_size_in_bytes: %s\n", pErr);
			return 0;
		}
		return info.m_levels[0].m_size_in_bytes;
	}

	bool hdr_image_transcoder::get_mip_chain_info(const hdr_image_mip_params& params, image_mip_chain_info& info) const
	{
		const char* pErr = validate(params, info);
		if (pErr)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("hdr_image_transcoder::get_mip_chain_info: %s\n", pErr);
			return false;
		}
		return true;
	}

	bool hdr_image_transcoder::transcode_image_level(
		void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
		transcoder_texture_format fmt,
		uint32_t decode_flags,
		uint32_t output_row_pitch_in_blocks_or_pixels,
		uint32_t output_rows_in_pixels,
		image_mip0_div4_mode div4_mode,
		bool y_flip) const
	{
		// The chain's level 0
		hdr_image_mip_params params;
		params.m_fmt = fmt;
		params.m_decode_flags = decode_flags;
		params.m_div4_mode = div4_mode;
		params.m_y_flip = y_flip;
		params.m_max_levels = 1;

		const image_mip_level_dst dst = { pOutput_blocks, output_blocks_buf_size_in_blocks_or_pixels, output_row_pitch_in_blocks_or_pixels };
		return transcode(params, &dst, 1, output_rows_in_pixels, "hdr_image_transcoder::transcode_image_level");
	}

	bool hdr_image_transcoder::transcode_mip_chain(const hdr_image_mip_params& params, const image_mip_level_dst* pLevels, uint32_t num_levels) const
	{
		return transcode(params, pLevels, num_levels, 0, "hdr_image_transcoder::transcode_mip_chain");
	}

	bool hdr_image_transcoder::transcode(const hdr_image_mip_params& params, const image_mip_level_dst* pLevels, uint32_t num_levels, uint32_t output_rows_in_pixels, const char* pWho) const
	{
		// Validate everything first: nothing is allocated or written.
		image_mip_chain_info info;
		const char* pErr = validate(params, info);
		if (!pErr)
		{
			if (!g_transcoder_initialized)
				pErr = "basisu_transcoder_init() wasn't called";
			else if ((!pLevels) || (num_levels != info.m_total_levels))
				pErr = "no level array, or num_levels isn't get_mip_chain_info()'s m_total_levels";
			else if (output_rows_in_pixels && (output_rows_in_pixels < info.m_levels[0].m_height))
				pErr = "output_rows_in_pixels is below the level's height";
			else if (!imgxc::check_level_dsts(info, pLevels, num_levels, basis_transcoder_format_is_uncompressed(params.m_fmt), false, basis_get_bytes_per_block_or_pixel(params.m_fmt), pWho))
				pErr = "invalid output buffer";
		}

		if (pErr)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("%s: %s\n", pWho, pErr);
			return false;
		}

		hdrimgxc::level_view level0;
		level0.m_pRGB = nullptr;
		level0.m_width = info.m_levels[0].m_width;
		level0.m_height = info.m_levels[0].m_height;
		level0.m_pPixels = static_cast<const uint8_t*>(m_pPixels);
		level0.m_src_width = m_width;
		level0.m_src_height = m_height;
		level0.m_is_half = (m_pixel_type == hdr_image_pixel_type::cHalf);
		level0.m_texel_bytes = m_num_comps * (level0.m_is_half ? sizeof(half_float) : sizeof(float));
		level0.m_row_bytes = m_row_pitch * level0.m_texel_bytes;
		level0.m_y_flip = params.m_y_flip;
		level0.m_replicate = (params.m_div4_mode == image_mip0_div4_mode::cReplicate);

		return hdrimgxc::transcode_levels(level0, params, info, pLevels, pWho);
	}
} // namespace basist

#endif // BASISD_SUPPORT_HDR_IMAGE_INPUT
