// File: basisu_image_common.inl - helpers shared by the image APIs (image_transcoder: basisu_image_transcoder.inl, hdr_image_transcoder: basisu_hdr_image_transcoder.inl;
// declarations and docs: basisu_transcoder.h).
// Shared by the LDR and HDR image APIs: any change must pass both test suites.
//
// Included near the END of basisu_transcoder.cpp, before the image API .inl files, OUTSIDE the file's `namespace basist {` block: this .inl
// reopens namespace basist::imgxc itself. The format-specific facts (uncompressed, PVRTC1) and the message prefixes (pWho) are the callers'.

#if BASISD_SUPPORT_IMAGE_INPUT || BASISD_SUPPORT_HDR_IMAGE_INPUT

namespace basist
{
	void image_mip_chain_info::clear()
	{
		memset(this, 0, sizeof(*this));
	}

	namespace imgxc
	{
		static bool dims_ok(uint32_t width, uint32_t height)
		{
			if ((!width) || (!height) || (width > BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION) || (height > BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION))
				return false;
			// The full RGBA image (Wuffs, PVRTC1) must be addressable.
			if (((uint64_t)width * height * 4) > (uint64_t)SIZE_MAX)
				return false;
			return true;
		}

		// Opt-in threading (cDecodeFlagsAllowJobPool): needs a global job pool, and isn't used for tiny images (as XUBC7). pWho: the prefix
		// of the devel message about a missing pool; nullptr: quiet (a second query in the same call).
		static bool use_job_pool_for(uint32_t decode_flags, uint32_t num_blocks_x, uint32_t num_blocks_y, const char* pWho)
		{
			bool use_job_pool = (decode_flags & cDecodeFlagsAllowJobPool) != 0;
			if (use_job_pool && !basisu_transcoder_get_job_pool())
			{
				if (pWho)
				{
					BASISU_DEVEL_ERROR("%s: cDecodeFlagsAllowJobPool set, but no global job pool, transcoding serially\n", pWho);
				}
				use_job_pool = false;
			}
			BASISU_NOTE_UNUSED(pWho);
			if (use_job_pool && (((uint64_t)num_blocks_x * num_blocks_y) <= (uint64_t)BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS))
				use_job_pool = false;
			return use_job_pool;
		}

		// Mip 0's size: the image's, or (div4) rounded up to multiples of 4.
		static inline void div4_padded_dims(uint32_t width, uint32_t height, bool div4, uint32_t& w4, uint32_t& h4)
		{
			w4 = width;
			h4 = height;
			if (div4)
			{
				w4 = (w4 + 3) & ~3U;
				h4 = (h4 + 3) & ~3U;
			}
		}

		// The div4 fix-up's source texel for destination texel x (src: the image's width or height, dst: mip 0's). Replicate: the clamped texel
		// (as the block encoders' padding). Point: source floor((x + 0.5) * src / dst).
		static inline uint32_t div4_src_index(uint32_t x, uint32_t src, uint32_t dst, bool replicate)
		{
			return replicate ? basisu::minimum(x, src - 1) : (uint32_t)(((2ULL * x + 1) * src) / (2ULL * dst));
		}

		// Fills info (cleared first) with the chain's level sizes from mip 0's size (w, h). uncompressed: sizes in pixels; pvrtc1: the 2x2 block
		// minimum; else blocks. pWho: the devel message prefix. False (info cleared): a level too large (a guard; can't trigger).
		static bool fill_mip_chain_info(transcoder_texture_format fmt, uint32_t w, uint32_t h, uint32_t smallest_dimension, uint32_t max_levels,
			bool uncompressed, bool pvrtc1, image_mip_chain_info& info, const char* pWho)
		{
			info.clear();
			BASISU_NOTE_UNUSED(pWho);

			const uint32_t bytes_per_block_or_pixel = basis_get_bytes_per_block_or_pixel(fmt);

			uint32_t total_levels = 0;
			for (;;)
			{
				image_mip_level_info& l = info.m_levels[total_levels++];
				l.m_width = w;
				l.m_height = h;
				l.m_num_blocks_x = (w + 3) >> 2;
				l.m_num_blocks_y = (h + 3) >> 2;

				uint64_t units;
				if (uncompressed)
					units = (uint64_t)w * h;
				else if (pvrtc1)
					units = (uint64_t)basisu::maximum<uint32_t>(l.m_num_blocks_x, 2) * basisu::maximum<uint32_t>(l.m_num_blocks_y, 2);	// the 2x2 block minimum
				else
					units = (uint64_t)l.m_num_blocks_x * l.m_num_blocks_y;

				// Can't trigger for the supported dimensions (the largest is RGBA32 16384 x 16384 = 2^30 bytes): a guard.
				const uint64_t bytes = units * bytes_per_block_or_pixel;
				if (bytes > UINT32_MAX)
				{
					info.clear();
					BASISU_DEVEL_ERROR("%s: a level is too large\n", pWho);
					return false;
				}
				l.m_size_in_blocks_or_pixels = (uint32_t)units;
				l.m_size_in_bytes = (uint32_t)bytes;
				BASIST_ASSERT(l.m_size_in_bytes == basis_compute_transcoded_image_size_in_bytes(fmt, w, h));
				info.m_total_size_in_bytes += bytes;

				// basisu's rule (-mip_smallest): levels are added while max(w, h) > the smallest dimension; and at most max_levels (0 = no limit).
				if (basisu::maximum(w, h) <= smallest_dimension)
					break;
				if ((max_levels) && (total_levels >= max_levels))
					break;
				if (total_levels >= (uint32_t)cImageMaxMipLevels)
				{
					BASIST_ASSERT(0); // can't happen: 16384 has 15 levels
					break;
				}

				w = basisu::maximum<uint32_t>(1, w >> 1);
				h = basisu::maximum<uint32_t>(1, h >> 1);
			}

			info.m_total_levels = total_levels;
			return true;
		}

		// Checks each level's destination (pLevels[0, num_levels), num_levels == info.m_total_levels): the row pitch, the buffer size, and no
		// overlap between the extents written. uncompressed/pvrtc1: as fill_mip_chain_info(). pWho: the devel message prefix. Every false is a
		// caller error: the caller asserts (so the caller-error record names the public entry point).
		static bool check_level_dsts(const image_mip_chain_info& info, const image_mip_level_dst* pLevels, uint32_t num_levels, bool uncompressed, bool pvrtc1,
			uint32_t bytes_per_block_or_pixel, const char* pWho)
		{
			BASISU_NOTE_UNUSED(pWho);

			size_t level_bytes[cImageMaxMipLevels];	// each level's extent written: tight (m_size_in_bytes), or (rows - 1) * pitch + row

			// The largest pitch accepted: twice the largest supported width (pixels, or blocks for block formats).
			const uint32_t max_pitch = uncompressed ? (2U * BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION) : ((2U * BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION) / 4U);
			for (uint32_t k = 0; k < num_levels; k++)
			{
				// Row pitch: 0 = tight. Otherwise at least the level's row (blocks, or pixels for uncompressed formats); PVRTC1 is always tight. Pitched
				// writes never touch the padding, so the exact extent is needed: (rows - 1) * pitch + row.
				const image_mip_level_info& li = info.m_levels[k];
				const uint32_t row_units = uncompressed ? li.m_width : li.m_num_blocks_x, num_rows = uncompressed ? li.m_height : li.m_num_blocks_y;
				const uint32_t pitch = pLevels[k].m_row_pitch_in_blocks_or_pixels;
				uint64_t needed = li.m_size_in_blocks_or_pixels;
				if (pitch && (pitch != row_units))
				{
					if ((pitch < row_units) || (pitch > max_pitch) || pvrtc1)
					{
						BASISU_DEVEL_ERROR("%s: level %u: invalid m_row_pitch_in_blocks_or_pixels %u (row %u, max %u; PVRTC1: 0 or the row)\n", pWho, k, pitch, row_units, max_pitch);
						return false;
					}
					needed = (uint64_t)(num_rows - 1) * pitch + row_units;	// < 2^32 * 2^16: no overflow
				}
				if ((!pLevels[k].m_pData) || ((uint64_t)pLevels[k].m_size_in_blocks_or_pixels < needed) || ((needed * bytes_per_block_or_pixel) > (uint64_t)SIZE_MAX))
				{
					BASISU_DEVEL_ERROR("%s: level %u: no buffer, or the buffer is too small\n", pWho, k);
					return false;
				}
				level_bytes[k] = (pitch && (pitch != row_units)) ? (size_t)(needed * bytes_per_block_or_pixel) : (size_t)li.m_size_in_bytes;

				// The extents written may not overlap.
				const uintptr_t a0 = reinterpret_cast<uintptr_t>(pLevels[k].m_pData), a1 = a0 + level_bytes[k];
				for (uint32_t j = 0; j < k; j++)
				{
					const uintptr_t b0 = reinterpret_cast<uintptr_t>(pLevels[j].m_pData), b1 = b0 + level_bytes[j];
					if ((a0 < b1) && (b0 < a1))
					{
						BASISU_DEVEL_ERROR("%s: the buffers of levels %u and %u overlap\n", pWho, j, k);
						return false;
					}
				}
			}
			return true;
		}

	} // namespace imgxc

} // namespace basist

#endif // BASISD_SUPPORT_IMAGE_INPUT || BASISD_SUPPORT_HDR_IMAGE_INPUT
