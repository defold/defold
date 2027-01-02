// File: basisu_rt_encode.inl - basisu_rt_encode_image(): real-time raster LDR -> GPU 4x4 block encoding (declarations and docs: basisu_transcoder.h).
//
// Included at the END of basisu_transcoder.cpp (after basisu_dds_transcoder.inl), OUTSIDE the file's `namespace basist {` block: this .inl
// reopens namespace basist itself. Being in the same translation unit gives it direct access to the encoders and helpers it reuses as they are:
// encode_etc2_rgb_color(), pack_eac(), pack_eac_high_quality(), bc7f::fast_pack_bc7_auto_rgb() and g_transcoder_initialized.
//
// No new encoder code: every target calls exactly the encoder functions transcode_4x4_block() calls for it (ASTC LDR 4x4: bc7f::fast_pack_astc(), the
// same as the transcoder's other real-time ASTC 4x4 output), only with separate BC1, BC7, ASTC, etc2f and EAC quality settings. Per 4x4 block:
// a clamped fetch from the caller's raster (the last column/row is replicated), fused with the 1-4 component -> RGBA expansion and the swizzle,
// into a stack color32[16], then the target's encoder(s). Nothing is allocated on the serial path.
//
// Opt-in threading (rt_encode_params::m_allow_job_pool, see transcoder_job_pool in basisu_transcoder.h): bands of whole block rows, one run_tasks() task
// per band, each with its own etc1f/etc2f memo state (a pure memo of the previous solid block, so any split gives the serial bytes). A task reads only
// the source and the immutable job, writes only its own block rows (disjoint: the output pitch is >= the blocks per row), allocates nothing, never
// throws and never waits.

namespace basist
{
	void rt_encode_resolve_swizzle(const rt_encode_params& p, uint32_t num_comps, transcoder_texture_format fmt, uint8_t out[4])
	{
		if (!out)
		{
			BASISU_DEVEL_ERROR("rt_encode_resolve_swizzle: out is nullptr\n");
			BASIST_ASSERT_CALLER_ERROR();
			return;
		}

		const bool all_default =
			(p.m_swizzle[0] == cRTSwizzleDefault) && (p.m_swizzle[1] == cRTSwizzleDefault) &&
			(p.m_swizzle[2] == cRTSwizzleDefault) && (p.m_swizzle[3] == cRTSwizzleDefault);

		if (all_default && (num_comps == 2) &&
			((fmt == transcoder_texture_format::cTFBC5_RG) || (fmt == transcoder_texture_format::cTFETC2_EAC_RG11)))
		{
			out[0] = 0; out[1] = 3; out[2] = 2; out[3] = 3;
			return;
		}

		for (uint32_t i = 0; i < 4; i++)
			out[i] = (p.m_swizzle[i] == cRTSwizzleDefault) ? static_cast<uint8_t>(i) : p.m_swizzle[i];
	}

#if BASISD_SUPPORT_XUASTC
	static_assert(((BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND) >= 0) && ((uint64_t)(BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND) <= 0xFFFFFFFFULL),
		"BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND must be in [0, 0xFFFFFFFF]");
	static_assert(((BASISU_RT_ENCODE_MIN_THREADED_BLOCKS) >= 0) && ((uint64_t)(BASISU_RT_ENCODE_MIN_THREADED_BLOCKS) <= 0xFFFFFFFFULL),
		"BASISU_RT_ENCODE_MIN_THREADED_BLOCKS must be in [0, 0xFFFFFFFF]");

	namespace rt_enc
	{
		// The source raster, and the fused expansion + swizzle: output channel i of a texel at p is (p[m_ofs[i]] & m_and[i]) | m_or[i], where
		// m_and/m_or are 0xFF/0 for a source byte, 0/0xFF for a constant 255 (alpha of a 1 or 3 component image, or swizzle value 5) and 0/0 for a
		// constant 0 (swizzle value 4).
		struct src_desc
		{
			const uint8_t* m_pPixels;
			uint32_t m_width, m_height, m_num_comps;
			size_t m_pitch;				// bytes between source rows
			uint8_t m_ofs[4], m_and[4], m_or[4];
			bool m_identity4;			// 4 components and the identity swizzle: a texel is copied as is
		};

		static void init_src_desc(src_desc& s, const void* pSrc_pixels, uint32_t width, uint32_t height, uint32_t num_comps, size_t pitch, const uint8_t* pSwizzle)
		{
			s.m_pPixels = static_cast<const uint8_t*>(pSrc_pixels);
			s.m_width = width;
			s.m_height = height;
			s.m_num_comps = num_comps;
			s.m_pitch = pitch;

			for (uint32_t i = 0; i < 4; i++)
			{
				const uint32_t c = pSwizzle[i]; // validated & resolved: 0-3, or 4/5 (the constants 0/255)
				BASIST_ASSERT(c <= 5);
				if (c >= 4)
				{
					s.m_ofs[i] = 0;
					s.m_and[i] = 0;
					s.m_or[i] = (uint8_t)((c == 5) ? 0xFF : 0);
					continue;
				}

				int ofs;
				switch (num_comps)
				{
				case 1: ofs = (c < 3) ? 0 : -1; break;		// gray: g,g,g,255
				case 2: ofs = (c < 3) ? 0 : 1; break;		// gray, alpha: g,g,g,a
				case 3: ofs = (c < 3) ? (int)c : -1; break;	// RGB: r,g,b,255
				default: ofs = (int)c; break;				// RGBA
				}

				s.m_ofs[i] = (uint8_t)((ofs < 0) ? 0 : ofs);
				s.m_and[i] = (uint8_t)((ofs < 0) ? 0 : 0xFF);
				s.m_or[i] = (uint8_t)((ofs < 0) ? 0xFF : 0);
			}

			s.m_identity4 = (num_comps == 4) && (pSwizzle[0] == 0) && (pSwizzle[1] == 1) && (pSwizzle[2] == 2) && (pSwizzle[3] == 3);
		}

		static inline void fetch_texel(const src_desc& s, const uint8_t* p, color32& c)
		{
			c.c[0] = (uint8_t)((p[s.m_ofs[0]] & s.m_and[0]) | s.m_or[0]);
			c.c[1] = (uint8_t)((p[s.m_ofs[1]] & s.m_and[1]) | s.m_or[1]);
			c.c[2] = (uint8_t)((p[s.m_ofs[2]] & s.m_and[2]) | s.m_or[2]);
			c.c[3] = (uint8_t)((p[s.m_ofs[3]] & s.m_and[3]) | s.m_or[3]);
		}

		// Gathers 4x4 block (bx, by) into pDst[y * 4 + x], expanded and swizzled. Texels past the right/bottom edge replicate the last column/row,
		// byte-identical to padding the image by replication first (vector2D::extract_block_clamped()).
		static inline void fetch_block(const src_desc& s, uint32_t bx, uint32_t by, color32* pDst)
		{
			const uint32_t x0 = bx * 4, y0 = by * 4;
			const uint32_t nc = s.m_num_comps;

			if (((x0 + 3) < s.m_width) && ((y0 + 3) < s.m_height))
			{
				// Rows are indexed (not stepped past the last one), so no pointer beyond the source is ever formed.
				const uint8_t* pBlock = s.m_pPixels + (size_t)y0 * s.m_pitch + (size_t)x0 * nc;
				if (s.m_identity4)
				{
					for (uint32_t y = 0; y < 4; y++)
						memcpy(&pDst[y * 4], pBlock + (size_t)y * s.m_pitch, 4 * sizeof(color32));
				}
				else
				{
					for (uint32_t y = 0; y < 4; y++)
					{
						const uint8_t* pRow = pBlock + (size_t)y * s.m_pitch;
						for (uint32_t x = 0; x < 4; x++)
							fetch_texel(s, pRow + x * nc, pDst[y * 4 + x]);
					}
				}
				return;
			}

			// The last block column and/or row: clamp to the image.
			for (uint32_t y = 0; y < 4; y++)
			{
				const uint32_t sy = basisu::minimum<uint32_t>(y0 + y, s.m_height - 1);
				const uint8_t* pRow = s.m_pPixels + (size_t)sy * s.m_pitch;
				for (uint32_t x = 0; x < 4; x++)
				{
					const uint32_t sx = basisu::minimum<uint32_t>(x0 + x, s.m_width - 1);
					fetch_texel(s, pRow + (size_t)sx * nc, pDst[y * 4 + x]);
				}
			}
		}

		// The validated, immutable description of one encode (shared read-only by every band).
		struct job
		{
			src_desc m_src;
			transcoder_texture_format m_fmt;	// cTFETC1_RGB for "two ETC1s" (with m_pDst2)
			uint8_t* m_pDst;					// output blocks (two ETC1s: the RGB plane)
			uint8_t* m_pDst2;					// two ETC1s: the A plane, else nullptr
			size_t m_dst_row_pitch_bytes;		// bytes between output block rows (both planes)
			uint32_t m_bytes_per_block;
			uint32_t m_num_blocks_x, m_num_blocks_y;
			uint32_t m_bc1_flags, m_bc7f_flags, m_astc_bc7f_flags;
			bool m_etc2_hq, m_eac_hq, m_full_etc2;
			bool m_alpha_const255;				// output A is always 255 (BC7: skip the per block alpha scan, same output)
		};

		// One block: the same encoder calls as transcode_4x4_block() (and, for ASTC LDR 4x4, the transcoder's real-time ASTC 4x4 encoder).
		static inline void encode_block(const job& j, const color32* px, uint8_t* pDst, uint8_t* pDst2, pack_etc1_etc2_state& st)
		{
			switch (j.m_fmt)
			{
			case transcoder_texture_format::cTFBC1_RGB:
				encode_bc1(pDst, reinterpret_cast<const uint8_t*>(px), j.m_bc1_flags);
				break;
			case transcoder_texture_format::cTFBC2_RGBA:
				// Explicit 4-bit alpha (exact nearest-round to q*17 for all a in 0..255: ((a * 15 + 135) >> 8) == round(a / 17.0)),
				// packed two texels per byte (low nibble = even texel, high nibble = odd texel), followed by a 4-color BC1 color block.
				for (uint32_t i = 0; i < 8; i++)
				{
					const uint32_t a0 = ((uint32_t)px[i * 2 + 0].c[3] * 15u + 135u) >> 8;
					const uint32_t a1 = ((uint32_t)px[i * 2 + 1].c[3] * 15u + 135u) >> 8;
					pDst[i] = static_cast<uint8_t>(a0 | (a1 << 4));
				}
				encode_bc1(pDst + 8, reinterpret_cast<const uint8_t*>(px), j.m_bc1_flags);
				break;
			case transcoder_texture_format::cTFBC3_RGBA:
				encode_bc4(pDst, &px[0].c[3], sizeof(color32));
				encode_bc1(pDst + 8, reinterpret_cast<const uint8_t*>(px), j.m_bc1_flags);
				break;
			case transcoder_texture_format::cTFBC4_R:
				encode_bc4(pDst, &px[0].c[0], sizeof(color32));
				break;
			case transcoder_texture_format::cTFBC5_RG:
				encode_bc4(pDst, &px[0].c[0], sizeof(color32));
				encode_bc4(pDst + 8, &px[0].c[1], sizeof(color32));
				break;
			case transcoder_texture_format::cTFBC7_RGBA:
				if (j.m_alpha_const255)
					bc7f::fast_pack_bc7_auto_rgb(pDst, reinterpret_cast<const color_rgba*>(px), j.m_bc7f_flags);
				else
					bc7f::fast_pack_bc7_auto_rgba(pDst, reinterpret_cast<const color_rgba*>(px), j.m_bc7f_flags);
				break;
			case transcoder_texture_format::cTFASTC_LDR_4x4_RGBA:
				// Returns false only on an internal failure (it has then asserted and written a zero block): never seen, and not a reason to fail the call.
				bc7f::fast_pack_astc(pDst, reinterpret_cast<const color_rgba*>(px), j.m_astc_bc7f_flags);
				break;
			case transcoder_texture_format::cTFETC1_RGB:
				etc1f::pack_etc1(pDst, reinterpret_cast<const color_rgba*>(px), st);
				if (pDst2)
				{
					// Two ETC1s: the A plane, exactly transcode_4x4_block(cETC1, from_alpha = true)'s block (pack_etc1_grayscale() doesn't use the state).
					uint8_t a[16];
					for (uint32_t i = 0; i < 16; i++)
						a[i] = px[i].c[3];
					etc1f::pack_etc1_grayscale(pDst2, a, st);
				}
				break;
			case transcoder_texture_format::cTFETC2_RGB:
				encode_etc2_rgb_color(pDst, px, j.m_full_etc2, j.m_etc2_hq, st);
				break;
			case transcoder_texture_format::cTFETC2_RGBA:
				(j.m_eac_hq ? pack_eac_high_quality : pack_eac)(pDst, &px[0].c[3], sizeof(color32));
				encode_etc2_rgb_color(pDst + 8, px, j.m_full_etc2, j.m_etc2_hq, st);
				break;
			case transcoder_texture_format::cTFETC2_EAC_R11:
				(j.m_eac_hq ? pack_eac_high_quality : pack_eac)(pDst, &px[0].c[0], sizeof(color32));
				break;
			case transcoder_texture_format::cTFETC2_EAC_RG11:
				(j.m_eac_hq ? pack_eac_high_quality : pack_eac)(pDst, &px[0].c[0], sizeof(color32));
				(j.m_eac_hq ? pack_eac_high_quality : pack_eac)(pDst + 8, &px[0].c[1], sizeof(color32));
				break;
			default:
				// Validated by the caller
				BASIST_ASSERT(0);
				break;
			}
		}

		// Encodes block rows [by_begin, by_end) with the memo state st.
		static void encode_rows(const job& j, uint32_t by_begin, uint32_t by_end, pack_etc1_etc2_state& st)
		{
			color32 px[16];

			for (uint32_t by = by_begin; by < by_end; by++)
			{
				uint8_t* pDst = j.m_pDst + (size_t)by * j.m_dst_row_pitch_bytes;
				uint8_t* pDst2 = j.m_pDst2 ? (j.m_pDst2 + (size_t)by * j.m_dst_row_pitch_bytes) : nullptr;

				for (uint32_t bx = 0; bx < j.m_num_blocks_x; bx++)
				{
					fetch_block(j.m_src, bx, by, px);

					encode_block(j, px, pDst, pDst2, st);

					pDst += j.m_bytes_per_block;
					if (pDst2)
						pDst2 += j.m_bytes_per_block;
				}
			}
		}

		// The known bc7f flag bits are the ones through cPackBC7FlagExactOpaqueAlpha. KEEP IN SYNC: the C API's rt_encode_capi_bc7f_flags_valid().
		static_assert((bc7f::cPackBC7FlagDisableRGBDualPlane == 8192) && (bc7f::cPackBC7FlagExactOpaqueAlpha == 16384), "bc7f flags changed: update bc7f_flags_valid()");

		static bool bc7f_flags_valid(uint32_t flags)
		{
			if (flags & ~(uint32_t)((bc7f::cPackBC7FlagExactOpaqueAlpha << 1) - 1))
				return false;
			if ((flags & bc7f::cPackBC7FlagUse3SubsetsRGB) && (!(flags & bc7f::cPackBC7FlagUse2SubsetsRGB)))
				return false;
			if ((flags & bc7f::cPackBC7FlagNonAnalyticalRGB) && (!(flags & bc7f::cPackBC7FlagPartiallyAnalyticalRGB)))
				return false;
			if ((flags & bc7f::cPackBC7FlagNonAnalyticalRGBA) && (!(flags & bc7f::cPackBC7FlagPartiallyAnalyticalRGBA)))
				return false;
			return true;
		}

		// Validates everything but the pointers and the format; returns nullptr if valid, else what's wrong (for the caller's error message).
		// On success j has everything but m_fmt, m_pDst and m_pDst2, and span_bytes is the bytes from the first output block to the end of the last
		// (for the plane overlap check).
		static const char* validate(job& j, uint32_t& needed_blocks, size_t& span_bytes,
			const void* pSrc_pixels, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t src_row_pitch_in_bytes,
			transcoder_texture_format fmt, uint32_t bytes_per_block, const rt_encode_params& params, uint32_t dst_row_pitch_in_blocks)
		{
			if ((!width) || (!height))
				return "width or height is 0";
			if ((num_comps < 1) || (num_comps > 4))
				return "num_comps must be 1-4";
			for (uint32_t i = 0; i < 4; i++)
				if ((params.m_swizzle[i] > 5) && (params.m_swizzle[i] != cRTSwizzleDefault))
					return "m_swizzle[] values must be 0-5 or cRTSwizzleDefault (0xFF)";
			if (params.m_bc1_flags & ~(uint32_t)(cEncodeBC1HighQuality | cEncodeBC1HigherQuality))
				return "m_bc1_flags has an invalid bit (only cEncodeBC1HighQuality and cEncodeBC1HigherQuality are allowed)";
			if (!bc7f_flags_valid(params.m_bc7f_flags))
				return "m_bc7f_flags is invalid";
			if (!bc7f_flags_valid(params.m_astc_bc7f_flags))
				return "m_astc_bc7f_flags is invalid";

			// Source: rows of width * num_comps bytes, pitch bytes apart. The last byte read is at (height - 1) * pitch + width * num_comps - 1.
			const uint64_t row_bytes = (uint64_t)width * num_comps;
			const uint64_t src_pitch = src_row_pitch_in_bytes ? (uint64_t)src_row_pitch_in_bytes : row_bytes;
			if (src_pitch < row_bytes)
				return "src_row_pitch_in_bytes is smaller than width * num_comps";
			if ((row_bytes > (uint64_t)SIZE_MAX) || ((uint64_t)(height - 1) > (((uint64_t)SIZE_MAX - row_bytes) / src_pitch)))
				return "the source image's size doesn't fit in size_t";

			// Output: ceil(width/4) x ceil(height/4) blocks, block rows pitch blocks apart.
			const uint32_t nbx = (uint32_t)(((uint64_t)width + 3) >> 2), nby = (uint32_t)(((uint64_t)height + 3) >> 2);
			const uint64_t dst_pitch = dst_row_pitch_in_blocks ? (uint64_t)dst_row_pitch_in_blocks : (uint64_t)nbx;
			if (dst_pitch < nbx)
				return "dst_row_pitch_in_blocks is smaller than ceil(width / 4)";
			const uint64_t total_blocks = (uint64_t)(nby - 1) * dst_pitch + nbx;	// < 2^63
			if (total_blocks > 0xFFFFFFFFull)
				return "the output size in blocks doesn't fit in 32 bits";
			const uint64_t total_bytes = total_blocks * bytes_per_block;
			if (total_bytes > (uint64_t)SIZE_MAX)
				return "the output size in bytes doesn't fit in size_t";

			uint8_t swizzle[4];
			rt_encode_resolve_swizzle(params, num_comps, fmt, swizzle);
			init_src_desc(j.m_src, pSrc_pixels, width, height, num_comps, (size_t)src_pitch, swizzle);

			// With 2+ block rows, dst_pitch * bytes_per_block <= total_bytes fits size_t; a single row never uses the pitch (so don't let a huge one truncate).
			j.m_dst_row_pitch_bytes = (size_t)(((nby > 1) ? dst_pitch : (uint64_t)nbx) * bytes_per_block);
			j.m_bytes_per_block = bytes_per_block;
			j.m_num_blocks_x = nbx;
			j.m_num_blocks_y = nby;
			j.m_bc1_flags = params.m_bc1_flags;
			j.m_bc7f_flags = params.m_bc7f_flags | (params.m_bc7_exact_opaque_alpha ? (uint32_t)bc7f::cPackBC7FlagExactOpaqueAlpha : 0);
			j.m_astc_bc7f_flags = params.m_astc_bc7f_flags;
			j.m_etc2_hq = params.m_etc2_high_quality;
			j.m_eac_hq = params.m_eac_high_quality;
			j.m_full_etc2 = params.m_full_etc2;
			j.m_alpha_const255 = (j.m_src.m_or[3] == 0xFF);

			needed_blocks = (uint32_t)total_blocks;
			span_bytes = (size_t)total_bytes;
			return nullptr;
		}

		// One band's memo state, padded to 64 bytes to reduce (not eliminate: the vector's storage is only malloc-aligned) false sharing between bands,
		// like encode_temp_image_4x4_banded()'s.
		struct padded_state
		{
			pack_etc1_etc2_state m_state;
			char m_pad[64 - sizeof(pack_etc1_etc2_state)];
		};
		static_assert(sizeof(padded_state) == 64, "padded_state must be 64 bytes");

		struct band_task_data
		{
			const job* m_pJob;
			uint32_t m_block_rows_per_band;
			padded_state* m_pStates;	// one per band (indexed by band/task index)
		};

		// One job pool task: block rows [band_index * rows, min(+rows, num_blocks_y)) with the band's own memo state. Can't fail, never throws, never
		// waits on another task, and doesn't depend on the order or thread the bands run on.
		static void band_task(void* pData, uint32_t band_index)
		{
			const band_task_data& d = *static_cast<const band_task_data*>(pData);
			const uint32_t by_begin = band_index * d.m_block_rows_per_band;
			const uint32_t by_end = basisu::minimum<uint32_t>(by_begin + d.m_block_rows_per_band, d.m_pJob->m_num_blocks_y);
			encode_rows(*d.m_pJob, by_begin, by_end, d.m_pStates[band_index].m_state);
		}

		// Opt-in threading: the block rows per band (and the pool), or 0 (and nullptr) to encode serially. Threading is used only if allow_job_pool AND a
		// global job pool with > 1 thread is set AND the image has more than BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS blocks and at least
		// BASISU_RT_ENCODE_MIN_THREADED_BLOCKS AND it splits into at least 2 bands of BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND blocks (whole block rows). The split
		// is etc1s_chroma_filter_block_rows_per_band()'s, with rt_encode's own minimums: ~4 bands per thread, the block minimum converted to rows in 64 bits and clamped to the image's rows (a huge override means
		// "always serial"). api_test's rt_encode_bands() mirrors it.
		static uint32_t block_rows_per_band(uint32_t num_blocks_x, uint32_t num_blocks_y, bool allow_job_pool, transcoder_job_pool*& pJob_pool)
		{
			pJob_pool = nullptr;

			if (!allow_job_pool)
				return 0;

			transcoder_job_pool* pPool = basisu_transcoder_get_job_pool();
			if (!pPool)
				return 0;

			if (((uint64_t)num_blocks_x * num_blocks_y) <= (uint64_t)BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS)
				return 0;
			const uint64_t min_threaded_blocks = (uint64_t)(BASISU_RT_ENCODE_MIN_THREADED_BLOCKS);	// a local: no -Wtype-limits warning for 0
			if (((uint64_t)num_blocks_x * num_blocks_y) < min_threaded_blocks)
				return 0;

			const uint32_t total_threads = pPool->get_total_threads();
			if (total_threads <= 1)
				return 0;

			const uint32_t target_num_bands = basisu::minimum<uint32_t>(total_threads, 1024U) * 4U;
			const uint64_t min_block_rows = ((uint64_t)(BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND) + num_blocks_x - 1) / basisu::maximum<uint32_t>(num_blocks_x, 1U);
			const uint32_t block_rows_per_band = basisu::maximum<uint32_t>((num_blocks_y + target_num_bands - 1) / target_num_bands,
				(uint32_t)basisu::minimum<uint64_t>(min_block_rows, num_blocks_y), 1U);
			if (block_rows_per_band >= num_blocks_y)
				return 0;

			pJob_pool = pPool;
			return block_rows_per_band;
		}

		// Encodes the validated job: serially on the calling thread with one fresh memo state, or (opt-in) in parallel bands. The output is byte-identical
		// either way. If the band states can't be allocated, it encodes serially (so the call still can't fail after validation).
		static void run(const job& j, bool allow_job_pool)
		{
			transcoder_job_pool* pJob_pool = nullptr;
			const uint32_t rows_per_band = block_rows_per_band(j.m_num_blocks_x, j.m_num_blocks_y, allow_job_pool, pJob_pool);
			if (rows_per_band)
			{
				const uint32_t num_bands = (j.m_num_blocks_y + rows_per_band - 1) / rows_per_band;	// >= 2

				basisu::vector<padded_state> states;
				if (states.try_resize(num_bands))
				{
					band_task_data d;
					d.m_pJob = &j;
					d.m_block_rows_per_band = rows_per_band;
					d.m_pStates = states.data();

					run_tasks(pJob_pool, num_bands, band_task, &d);
					return;
				}
			}

			pack_etc1_etc2_state st;
			encode_rows(j, 0, j.m_num_blocks_y, st);
		}
	} // namespace rt_enc

	void rt_encode_params::clear()
	{
		m_swizzle[0] = cRTSwizzleDefault;
		m_swizzle[1] = cRTSwizzleDefault;
		m_swizzle[2] = cRTSwizzleDefault;
		m_swizzle[3] = cRTSwizzleDefault;
		m_bc1_flags = 0;
		m_bc7f_flags = bc7f::cPackBC7FlagDefault;
		m_astc_bc7f_flags = bc7f::cPackBC7FlagDefault;
		m_bc7_exact_opaque_alpha = false;
		m_etc2_high_quality = false;
		m_eac_high_quality = false;
		m_full_etc2 = true;
		m_allow_job_pool = false;
	}

	void rt_encode_params::set_high_quality(bool hq)
	{
		m_bc1_flags = hq ? (uint32_t)cEncodeBC1HighQuality : 0;
		m_bc7f_flags = hq ? (uint32_t)bc7f::cPackBC7FlagDefaultPartiallyAnalytical : (uint32_t)bc7f::cPackBC7FlagDefault;
		m_etc2_high_quality = hq;
		m_eac_high_quality = hq;
	}

	bool basisu_rt_encode_is_format_supported(transcoder_texture_format fmt)
	{
		switch (fmt)
		{
		case transcoder_texture_format::cTFBC1_RGB:
		case transcoder_texture_format::cTFBC2_RGBA:
		case transcoder_texture_format::cTFBC3_RGBA:
		case transcoder_texture_format::cTFBC4_R:
		case transcoder_texture_format::cTFBC5_RG:
		case transcoder_texture_format::cTFBC7_RGBA:
		case transcoder_texture_format::cTFETC1_RGB:
		case transcoder_texture_format::cTFETC2_RGB:
		case transcoder_texture_format::cTFETC2_RGBA:
		case transcoder_texture_format::cTFASTC_LDR_4x4_RGBA:
		case transcoder_texture_format::cTFETC2_EAC_R11:
		case transcoder_texture_format::cTFETC2_EAC_RG11:
			return true;
		default:
			break;
		}
		return false;
	}

	bool basisu_rt_encode_image(
		const void* pSrc_pixels, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t src_row_pitch_in_bytes,
		void* pDst_blocks, uint32_t dst_buf_size_in_blocks,
		transcoder_texture_format fmt,
		const rt_encode_params& params,
		uint32_t dst_row_pitch_in_blocks)
	{
		const char* pErr = nullptr;
		rt_enc::job j;
		uint32_t needed_blocks = 0;
		size_t span_bytes = 0;

		if (!g_transcoder_initialized)
			pErr = "basisu_transcoder_init() wasn't called";
		else if (!basisu_rt_encode_is_format_supported(fmt))
			pErr = "fmt isn't supported (see basisu_rt_encode_is_format_supported())";
		else if (!pSrc_pixels)
			pErr = "pSrc_pixels is nullptr";
		else if (!pDst_blocks)
			pErr = "pDst_blocks is nullptr";
		else if ((pErr = rt_enc::validate(j, needed_blocks, span_bytes, pSrc_pixels, width, height, num_comps, src_row_pitch_in_bytes,
			fmt, basis_get_bytes_per_block_or_pixel(fmt), params, dst_row_pitch_in_blocks)) != nullptr)
		{
		}
		else if (needed_blocks > dst_buf_size_in_blocks)
			pErr = "dst_buf_size_in_blocks is too small";

		if (pErr)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("basisu_rt_encode_image: %s\n", pErr);
			return false;
		}

		j.m_fmt = fmt;
		j.m_pDst = static_cast<uint8_t*>(pDst_blocks);
		j.m_pDst2 = nullptr;

		rt_enc::run(j, params.m_allow_job_pool);
		return true;
	}

	bool basisu_rt_encode_image_etc1_rgb_a(
		const void* pSrc_pixels, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t src_row_pitch_in_bytes,
		void* pDst_rgb_blocks, uint32_t dst_rgb_buf_size_in_blocks,
		void* pDst_alpha_blocks, uint32_t dst_alpha_buf_size_in_blocks,
		const rt_encode_params& params,
		uint32_t dst_row_pitch_in_blocks)
	{
		const char* pErr = nullptr;
		rt_enc::job j;
		uint32_t needed_blocks = 0;
		size_t span_bytes = 0;

		if (!g_transcoder_initialized)
			pErr = "basisu_transcoder_init() wasn't called";
		else if (!pSrc_pixels)
			pErr = "pSrc_pixels is nullptr";
		else if (!pDst_rgb_blocks)
			pErr = "pDst_rgb_blocks is nullptr";
		else if (!pDst_alpha_blocks)
			pErr = "pDst_alpha_blocks is nullptr";
		else if ((pErr = rt_enc::validate(j, needed_blocks, span_bytes, pSrc_pixels, width, height, num_comps, src_row_pitch_in_bytes,
			transcoder_texture_format::cTFETC1_RGB, basis_get_bytes_per_block_or_pixel(transcoder_texture_format::cTFETC1_RGB), params, dst_row_pitch_in_blocks)) != nullptr)
		{
		}
		else if (needed_blocks > dst_rgb_buf_size_in_blocks)
			pErr = "dst_rgb_buf_size_in_blocks is too small";
		else if (needed_blocks > dst_alpha_buf_size_in_blocks)
			pErr = "dst_alpha_buf_size_in_blocks is too small";
		else
		{
			// The two planes' spans must not overlap (both span_bytes long; no sum, so nothing can wrap).
			const uintptr_t r0 = reinterpret_cast<uintptr_t>(pDst_rgb_blocks), a0 = reinterpret_cast<uintptr_t>(pDst_alpha_blocks);
			if (((a0 >= r0) ? (a0 - r0) : (r0 - a0)) < span_bytes)
				pErr = "the RGB and alpha output planes overlap";
		}

		if (pErr)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("basisu_rt_encode_image_etc1_rgb_a: %s\n", pErr);
			return false;
		}

		j.m_fmt = transcoder_texture_format::cTFETC1_RGB;
		j.m_pDst = static_cast<uint8_t*>(pDst_rgb_blocks);
		j.m_pDst2 = static_cast<uint8_t*>(pDst_alpha_blocks);

		rt_enc::run(j, params.m_allow_job_pool);
		return true;
	}

#else // !BASISD_SUPPORT_XUASTC

	// rt_encode needs the real-time encoders of XUASTC support: every target is unsupported (a caller error, like any compiled out target).
	void rt_encode_params::clear()
	{
		m_swizzle[0] = cRTSwizzleDefault;
		m_swizzle[1] = cRTSwizzleDefault;
		m_swizzle[2] = cRTSwizzleDefault;
		m_swizzle[3] = cRTSwizzleDefault;
		m_bc1_flags = 0;
		m_bc7f_flags = 0;
		m_astc_bc7f_flags = 0;
		m_bc7_exact_opaque_alpha = false;
		m_etc2_high_quality = false;
		m_eac_high_quality = false;
		m_full_etc2 = true;
		m_allow_job_pool = false;
	}

	void rt_encode_params::set_high_quality(bool hq)
	{
		m_bc1_flags = hq ? (uint32_t)cEncodeBC1HighQuality : 0;
		m_etc2_high_quality = hq;
		m_eac_high_quality = hq;
	}

	bool basisu_rt_encode_is_format_supported(transcoder_texture_format fmt)
	{
		BASISU_NOTE_UNUSED(fmt);
		return false;
	}

	bool basisu_rt_encode_image(
		const void* pSrc_pixels, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t src_row_pitch_in_bytes,
		void* pDst_blocks, uint32_t dst_buf_size_in_blocks,
		transcoder_texture_format fmt,
		const rt_encode_params& params,
		uint32_t dst_row_pitch_in_blocks)
	{
		BASISU_NOTE_UNUSED(pSrc_pixels); BASISU_NOTE_UNUSED(width); BASISU_NOTE_UNUSED(height); BASISU_NOTE_UNUSED(num_comps); BASISU_NOTE_UNUSED(src_row_pitch_in_bytes);
		BASISU_NOTE_UNUSED(pDst_blocks); BASISU_NOTE_UNUSED(dst_buf_size_in_blocks); BASISU_NOTE_UNUSED(fmt); BASISU_NOTE_UNUSED(params); BASISU_NOTE_UNUSED(dst_row_pitch_in_blocks);
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("basisu_rt_encode_image: fmt isn't supported (BASISD_SUPPORT_XUASTC is 0)\n");
		return false;
	}

	bool basisu_rt_encode_image_etc1_rgb_a(
		const void* pSrc_pixels, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t src_row_pitch_in_bytes,
		void* pDst_rgb_blocks, uint32_t dst_rgb_buf_size_in_blocks,
		void* pDst_alpha_blocks, uint32_t dst_alpha_buf_size_in_blocks,
		const rt_encode_params& params,
		uint32_t dst_row_pitch_in_blocks)
	{
		BASISU_NOTE_UNUSED(pSrc_pixels); BASISU_NOTE_UNUSED(width); BASISU_NOTE_UNUSED(height); BASISU_NOTE_UNUSED(num_comps); BASISU_NOTE_UNUSED(src_row_pitch_in_bytes);
		BASISU_NOTE_UNUSED(pDst_rgb_blocks); BASISU_NOTE_UNUSED(dst_rgb_buf_size_in_blocks); BASISU_NOTE_UNUSED(pDst_alpha_blocks); BASISU_NOTE_UNUSED(dst_alpha_buf_size_in_blocks);
		BASISU_NOTE_UNUSED(params); BASISU_NOTE_UNUSED(dst_row_pitch_in_blocks);
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("basisu_rt_encode_image_etc1_rgb_a: ETC1 isn't supported (BASISD_SUPPORT_XUASTC is 0)\n");
		return false;
	}

#endif // BASISD_SUPPORT_XUASTC
} // namespace basist
