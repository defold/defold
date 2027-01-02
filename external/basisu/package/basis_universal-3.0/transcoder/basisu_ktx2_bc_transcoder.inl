// basisu_ktx2_bc_transcoder.inl
//
// Standard (non-Basis) KTX2 files holding BC1-BC5 or BC7 (LDR) block data: vkFormat BC1_RGB/BC1_RGBA/BC2/BC3/BC4/BC5/BC7, UNORM or SRGB, or
// BC6H UFLOAT (HDR) block data; supercompression NONE or Zstd. get_basis_tex_format() reports them as basis_tex_format::cBC1-cBC5/cBC7/cBC6H
// (KTX2-read-only formats: never valid in a .basis file, and the encoder can't produce them). BC6H's targets: BC6H, ASTC HDR 4x4, RGB/RGBA
// half and RGB 9E5, like dds_transcoder (no ASTC HDR 6x6: the transcoder has no texel -> ASTC HDR 6x6 encoder).
//
// Included at the END of basisu_transcoder.cpp, right after basisu_dds_transcoder.inl and OUTSIDE the file's `namespace basist {` block --
// this .inl reopens namespace basist itself. It reuses (doesn't modify) the DDS transcoder's shared pieces: the bcu:: BC block unpackers and the
// target table (get_target_info()), plus the transcoder's real-time encoders (transcode_4x4_block(), bc7f::fast_pack_astc(), encode_pvrtc1()).
// dds_transcoder itself is untouched. The targets and their output match dds_transcoder's for the same BC data (byte for byte at the default
// pitch/rows), except where ktx2_transcoder's own conventions apply: no cropped output, wider row pitches allowed, PVRTC1 RGBA -> RGB for
// formats without alpha, and the rest of a larger PVRTC1 buffer zeroed (by ktx2_transcoder::transcode_image_level()).
//
// basisu_transcoder.cpp only holds the hooks: the generic basis_tex_format helpers call ktx2_bc_*() (forward declared there), and
// ktx2_transcoder::init()/start_transcoding()/transcode_image_level()/get_level_raw_block_data_size() call the members defined here.

namespace basist
{
	// ------------------------------------------------------------------------------------------------------------------------------------
	// Generic helpers (no file): called by basis_is_format_supported() and basis_get_tex_format_name() for cBC1-cBC5/cBC7/cBC6H.
	// ------------------------------------------------------------------------------------------------------------------------------------

#if (!BASISD_SUPPORT_XUASTC) || BASISD_SUPPORT_KTX2
	// The target that is a straight copy of the source blocks (BC2: BC3, a hint only -- BC2 blocks are never copied, see dds_transcoder).
	// (Only compiled where it's used: ktx2_bc_is_format_supported() without XUASTC, and transcode_bc_image_level() with KTX2, so a
	// build with KTX2 off and XUASTC on doesn't warn about an unused static function.)
	static transcoder_texture_format ktx2_bc_contained_format(basis_tex_format fmt)
	{
		switch (fmt)
		{
		case basis_tex_format::cBC1: return transcoder_texture_format::cTFBC1_RGB;
		case basis_tex_format::cBC2: return transcoder_texture_format::cTFBC3_RGBA;
		case basis_tex_format::cBC3: return transcoder_texture_format::cTFBC3_RGBA;
		case basis_tex_format::cBC4: return transcoder_texture_format::cTFBC4_R;
		case basis_tex_format::cBC5: return transcoder_texture_format::cTFBC5_RG;
		case basis_tex_format::cBC7: return transcoder_texture_format::cTFBC7_RGBA;
		case basis_tex_format::cBC6H: return transcoder_texture_format::cTFBC6H;
		default: break;
		}
		return transcoder_texture_format::cTFTotalTextureFormats;
	}
#endif

	// Is tex_type a target of a cBC1-cBC5/cBC7/cBC6H source? The same list as dds_transcoder for the same BC data. (PVRTC1 also needs power
	// of 2 dimensions, which only ktx2_transcoder::is_transcode_format_supported() can check.)
	bool ktx2_bc_is_format_supported(transcoder_texture_format tex_type, basis_tex_format fmt)
	{
		if (!basis_tex_format_is_bc(fmt))
			return false;

		if (tex_type == transcoder_texture_format::cTFBC7_ALT)
			tex_type = transcoder_texture_format::cTFBC7_RGBA;

		target_info ti;
		if (!get_target_info(tex_type, ti))
			return false;

		if (fmt == basis_tex_format::cBC6H)
		{
			// BC6H (HDR): HDR targets only, like dds_transcoder::is_transcode_format_supported(). Independent of BASISD_SUPPORT_XUASTC.
			// BC6H itself is a straight copy; the others decode the blocks (BASISD_SUPPORT_UASTC_HDR), and ASTC HDR 4x4 then re-encodes with
			// the real-time ASTC HDR 4x4 encoder (BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC). No ASTC HDR 6x6: the transcoder has no texel ->
			// ASTC HDR 6x6 encoder (FUTURE_TASKS FT-ASTC-HDR-6X6-RT-ENC-1), and get_target_info() has no 6x6 entry.
			if (!ti.m_hdr)
				return false;
			switch (ti.m_mode)
			{
			case repack_mode::cBC6H:
				return true;
			case repack_mode::cASTC_HDR4x4:
				return (BASISD_SUPPORT_UASTC_HDR && BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC) != 0;
			case repack_mode::cRGBHalf:
			case repack_mode::cRGB9E5:
				return BASISD_SUPPORT_UASTC_HDR != 0;
			default:
				break;
			}
			return false;
		}

		if (ti.m_hdr)
			return false;

#if BASISD_SUPPORT_XUASTC
		return true;
#else
		// Without XUASTC there's no decode -> re-encode: only a straight copy of the source blocks (never for BC2).
		return (tex_type == ktx2_bc_contained_format(fmt)) && (fmt != basis_tex_format::cBC2);
#endif
	}

	const char* ktx2_bc_get_tex_format_name(basis_tex_format fmt)
	{
		switch (fmt)
		{
		case basis_tex_format::cBC1: return "BC1";
		case basis_tex_format::cBC2: return "BC2";
		case basis_tex_format::cBC3: return "BC3";
		case basis_tex_format::cBC4: return "BC4";
		case basis_tex_format::cBC5: return "BC5";
		case basis_tex_format::cBC7: return "BC7";
		case basis_tex_format::cBC6H: return "BC6H";
		default: break;
		}
		return "";
	}

#if BASISD_SUPPORT_KTX2
	// ------------------------------------------------------------------------------------------------------------------------------------
	// The vkFormats, and what their DFD must say (KTX 2.0 / Khronos Data Format spec). A DFD that disagrees with the vkFormat rejects the file.
	// ------------------------------------------------------------------------------------------------------------------------------------

	enum
	{
		cKTX2_VK_BC1_RGB_UNORM = 131, cKTX2_VK_BC1_RGB_SRGB = 132, cKTX2_VK_BC1_RGBA_UNORM = 133, cKTX2_VK_BC1_RGBA_SRGB = 134,
		cKTX2_VK_BC2_UNORM = 135, cKTX2_VK_BC2_SRGB = 136, cKTX2_VK_BC3_UNORM = 137, cKTX2_VK_BC3_SRGB = 138,
		cKTX2_VK_BC4_UNORM = 139, cKTX2_VK_BC5_UNORM = 141, cKTX2_VK_BC6H_UFLOAT = 143, cKTX2_VK_BC7_UNORM = 145, cKTX2_VK_BC7_SRGB = 146
	};

	// KHR_DF_MODEL_* color models.
	enum { cKTX2_DF_MODEL_BC1A = 128, cKTX2_DF_MODEL_BC2 = 129, cKTX2_DF_MODEL_BC3 = 130, cKTX2_DF_MODEL_BC4 = 131, cKTX2_DF_MODEL_BC5 = 132, cKTX2_DF_MODEL_BC6H = 133,
		cKTX2_DF_MODEL_BC7 = 134 };

	// KHR_DF_SAMPLE_DATATYPE_* qualifiers: the top 4 bits of a DFD sample's first word (bit 31 FLOAT, 30 SIGNED, 29 EXPONENT, 28 LINEAR).
	enum { cKTX2_DF_QUALIFIER_FLOAT = 8 };

	struct ktx2_bc_vk_desc
	{
		uint32_t m_vk;
		basis_tex_format m_fmt;
		uint8_t m_model;
		uint8_t m_bytes_per_block;
		uint8_t m_num_samples;
		uint8_t m_chan0, m_chan1;	// sample 0/1 channel ids (m_chan1 only if 2 samples)
		bool m_srgb;
		bool m_has_alpha;			// BC1_RGB, BC4, BC5, BC6H: false
		int8_t m_qualifiers;		// required sample 0 qualifiers (top 4 bits), or -1 = not checked (the LDR formats)
		uint8_t m_bit_length;		// required sample 0 bitLength field (bits - 1), or 0 = not checked (the LDR formats)
	};

	// Channel ids: BC1A: COLOR = 0, ALPHA = 1. BC2/BC3: ALPHA = 15 (sample 0), COLOR = 0 (sample 1). BC4: DATA = 0. BC5: RED = 0, GREEN = 1. BC7: COLOR = 0.
	// BC6H: COLOR = 0, 128 bits (bitLength 127), qualifiers exactly FLOAT (UFLOAT: not SIGNED; BC6H_SFLOAT, vkFormat 144, isn't supported).
	static const ktx2_bc_vk_desc g_ktx2_bc_vk_descs[] =
	{
		{ cKTX2_VK_BC1_RGB_UNORM,	basis_tex_format::cBC1, cKTX2_DF_MODEL_BC1A, 8, 1, 0, 0, false, false, -1, 0 },
		{ cKTX2_VK_BC1_RGB_SRGB,	basis_tex_format::cBC1, cKTX2_DF_MODEL_BC1A, 8, 1, 0, 0, true, false, -1, 0 },
		{ cKTX2_VK_BC1_RGBA_UNORM,	basis_tex_format::cBC1, cKTX2_DF_MODEL_BC1A, 8, 1, 1, 0, false, true, -1, 0 },
		{ cKTX2_VK_BC1_RGBA_SRGB,	basis_tex_format::cBC1, cKTX2_DF_MODEL_BC1A, 8, 1, 1, 0, true, true, -1, 0 },
		{ cKTX2_VK_BC2_UNORM,		basis_tex_format::cBC2, cKTX2_DF_MODEL_BC2, 16, 2, 15, 0, false, true, -1, 0 },
		{ cKTX2_VK_BC2_SRGB,		basis_tex_format::cBC2, cKTX2_DF_MODEL_BC2, 16, 2, 15, 0, true, true, -1, 0 },
		{ cKTX2_VK_BC3_UNORM,		basis_tex_format::cBC3, cKTX2_DF_MODEL_BC3, 16, 2, 15, 0, false, true, -1, 0 },
		{ cKTX2_VK_BC3_SRGB,		basis_tex_format::cBC3, cKTX2_DF_MODEL_BC3, 16, 2, 15, 0, true, true, -1, 0 },
		{ cKTX2_VK_BC4_UNORM,		basis_tex_format::cBC4, cKTX2_DF_MODEL_BC4, 8, 1, 0, 0, false, false, -1, 0 },
		{ cKTX2_VK_BC5_UNORM,		basis_tex_format::cBC5, cKTX2_DF_MODEL_BC5, 16, 2, 0, 1, false, false, -1, 0 },
		{ cKTX2_VK_BC6H_UFLOAT,		basis_tex_format::cBC6H, cKTX2_DF_MODEL_BC6H, 16, 1, 0, 0, false, false, cKTX2_DF_QUALIFIER_FLOAT, 127 },
		{ cKTX2_VK_BC7_UNORM,		basis_tex_format::cBC7, cKTX2_DF_MODEL_BC7, 16, 1, 0, 0, false, true, -1, 0 },
		{ cKTX2_VK_BC7_SRGB,		basis_tex_format::cBC7, cKTX2_DF_MODEL_BC7, 16, 1, 0, 0, true, true, -1, 0 },
	};

	// nullptr if vk isn't a BC1-5/BC7/BC6H vkFormat this transcoder reads (BC4/BC5 SNORM and BC6H SFLOAT are rejected).
	const ktx2_bc_vk_desc* ktx2_bc_find_vk_format(uint32_t vk)
	{
		for (uint32_t i = 0; i < BASISU_ARRAY_SIZE(g_ktx2_bc_vk_descs); i++)
			if (g_ktx2_bc_vk_descs[i].m_vk == vk)
				return &g_ktx2_bc_vk_descs[i];
		return nullptr;
	}

	bool ktx2_is_bc_vk_format(uint32_t vk)
	{
		return ktx2_bc_find_vk_format(vk) != nullptr;
	}

	// Called by init() for a BC vkFormat, after the DFD's basic fields (m_dfd_color_model, m_dfd_transfer_func, ...) are read. File data
	// problems return false without asserting.
	bool ktx2_transcoder::init_bc(const uint8_t* pDFD, uint32_t block_width, uint32_t block_height)
	{
		const ktx2_bc_vk_desc* pDesc = ktx2_bc_find_vk_format(m_header.m_vk_format);
		if (!pDesc)
		{
			BASISU_DEVEL_ERROR("ktx2_transcoder::init_bc: not a BC vkFormat\n");
			return false;
		}

		// Supercompression: none or Zstd only (no ZLIB, no BasisLZ, none of our own schemes), and no supercompression global data.
		if ((m_header.m_supercompression_scheme != KTX2_SS_NONE) && (m_header.m_supercompression_scheme != KTX2_SS_ZSTANDARD))
		{
			BASISU_DEVEL_ERROR("ktx2_transcoder::init_bc: BC files must use no supercompression or Zstandard\n");
			return false;
		}

		if (m_header.m_sgd_byte_length.get_uint64())
		{
			BASISU_DEVEL_ERROR("ktx2_transcoder::init_bc: BC files can't have supercompression global data\n");
			return false;
		}

		// The DFD must agree with the vkFormat.
		if (m_dfd_color_model != pDesc->m_model)
		{
			BASISU_DEVEL_ERROR("ktx2_transcoder::init_bc: DFD color model doesn't match the vkFormat\n");
			return false;
		}

		if (m_dfd_transfer_func != (pDesc->m_srgb ? (uint32_t)KTX2_KHR_DF_TRANSFER_SRGB : (uint32_t)KTX2_KHR_DF_TRANSFER_LINEAR))
		{
			BASISU_DEVEL_ERROR("ktx2_transcoder::init_bc: DFD transfer function doesn't match the vkFormat (SRGB vs. UNORM)\n");
			return false;
		}

		const uint32_t texel_block_dimensions = basisu::read_le_dword(pDFD + 4 * sizeof(uint32_t));
		if ((block_width != 4) || (block_height != 4) || (((texel_block_dimensions >> 16) & 0xFFFF) != 0))
		{
			BASISU_DEVEL_ERROR("ktx2_transcoder::init_bc: DFD texel block dimensions aren't 4x4x1\n");
			return false;
		}

		const uint32_t bytes_planes = basisu::read_le_dword(pDFD + 5 * sizeof(uint32_t));
		if ((bytes_planes != pDesc->m_bytes_per_block) || (basisu::read_le_dword(pDFD + 6 * sizeof(uint32_t)) != 0))
		{
			BASISU_DEVEL_ERROR("ktx2_transcoder::init_bc: DFD bytesPlane0 doesn't match the vkFormat\n");
			return false;
		}

		// The DFD is 44 (1 sample) or 60 (2 samples) bytes (checked by init()).
		const uint32_t num_samples = (m_header.m_dfd_byte_length == 60) ? 2 : 1;
		if (num_samples != pDesc->m_num_samples)
		{
			BASISU_DEVEL_ERROR("ktx2_transcoder::init_bc: DFD sample count doesn't match the vkFormat\n");
			return false;
		}

		const uint32_t sample0 = basisu::read_le_dword(pDFD + 7 * sizeof(uint32_t));
		const uint32_t chan0 = (sample0 >> 24) & 15;
		if (chan0 != pDesc->m_chan0)
		{
			BASISU_DEVEL_ERROR("ktx2_transcoder::init_bc: DFD sample 0 channel id doesn't match the vkFormat\n");
			return false;
		}

		// BC6H: the sample must be an unsigned float covering the whole 128-bit block (a SIGNED, EXPONENT or LINEAR qualifier rejects the file).
		if ((pDesc->m_qualifiers >= 0) && ((sample0 >> 28) != (uint32_t)pDesc->m_qualifiers))
		{
			BASISU_DEVEL_ERROR("ktx2_transcoder::init_bc: DFD sample 0 qualifiers don't match the vkFormat (BC6H: FLOAT only, unsigned)\n");
			return false;
		}
		if ((pDesc->m_bit_length) && (((sample0 >> 16) & 0xFF) != pDesc->m_bit_length))
		{
			BASISU_DEVEL_ERROR("ktx2_transcoder::init_bc: DFD sample 0 bitLength doesn't match the vkFormat\n");
			return false;
		}

		uint32_t chan1 = 0;
		if (num_samples == 2)
		{
			const uint32_t sample1 = basisu::read_le_dword(pDFD + 11 * sizeof(uint32_t));
			chan1 = (sample1 >> 24) & 15;
			if (chan1 != pDesc->m_chan1)
			{
				BASISU_DEVEL_ERROR("ktx2_transcoder::init_bc: DFD sample 1 channel id doesn't match the vkFormat\n");
				return false;
			}
		}

		m_format = pDesc->m_fmt;
		m_has_alpha = pDesc->m_has_alpha;
		m_dfd_samples = num_samples;
		m_dfd_chan0 = (ktx2_df_channel_id)chan0;
		m_dfd_chan1 = (ktx2_df_channel_id)chan1;

		return true;
	}

	bool ktx2_transcoder::is_transcode_format_supported(transcoder_texture_format fmt) const
	{
		if (!m_pData)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("ktx2_transcoder::is_transcode_format_supported: Must call init() first\n");
			return false;
		}

		if ((uint32_t)fmt >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
			return false;

		if (!basis_is_format_supported(fmt, m_format))
			return false;

#if !BASISD_SUPPORT_KTX2_ZSTD
		// Zstd compiled out: start_transcoding() fails on a Zstd supercompressed file, so nothing in it can be transcoded.
		if (m_header.m_supercompression_scheme == KTX2_SS_ZSTANDARD)
			return false;

#if BASISD_SUPPORT_XUASTC
		// XUASTC LDR full Zstd profile also fails start_transcoding() when Zstd is compiled out (see read_slice_offset_len_global_data()).
		// Inspect the slice descriptors directly from m_pData without allocating so this stays const and works before start_transcoding().
		if (basis_tex_format_is_xuastc_ldr(m_format) &&
			((m_header.m_supercompression_scheme == KTX2_SS_XUASTC_LDR) || (m_header.m_supercompression_scheme == KTX2_SS_BASISLZ)))
		{
			const uint64_t images_per_level = (uint64_t)basisu::maximum<uint32_t>(m_header.m_layer_count, 1) * m_header.m_face_count;
			const uint64_t image_count = images_per_level * m_header.m_level_count;
			const bool read_std_structs = (m_header.m_supercompression_scheme == KTX2_SS_XUASTC_LDR);
			const uint64_t desc_size = read_std_structs ? sizeof(ktx2_slice_offset_len_desc_std) : sizeof(ktx2_slice_offset_len_desc_orig);
			const uint64_t sgd_ofs = m_header.m_sgd_byte_offset.get_uint64();
			const uint64_t sgd_len = m_header.m_sgd_byte_length.get_uint64();
			if ((images_per_level > 0) && (sgd_ofs <= m_data_size) && (sgd_len <= ((uint64_t)m_data_size - sgd_ofs)) && (sgd_len == image_count * desc_size))
			{
				const uint8_t* pSrc = m_pData + sgd_ofs;
				for (uint64_t i = 0; i < image_count; i++)
				{
					const uint64_t level_index = i / images_per_level;
					if (level_index >= m_levels.size())
						break;
					// Both ktx2_slice_offset_len_desc_orig (8B) and ktx2_slice_offset_len_desc_std (12B) begin with
					// little-endian uint32 m_slice_byte_offset followed by uint32 m_slice_byte_length.
					const uint8_t* pDesc = pSrc + i * desc_size;
					const uint32_t slice_ofs = basisu::read_le_dword(pDesc);
					const uint32_t slice_len = basisu::read_le_dword(pDesc + sizeof(uint32_t));
					const uint64_t level_ofs = m_levels[(size_t)level_index].m_byte_offset.get_uint64();
					if ((level_ofs <= m_data_size) && ((uint64_t)slice_ofs <= ((uint64_t)m_data_size - level_ofs)) &&
						xuastc_ldr_data_needs_zstd(m_pData, level_ofs + slice_ofs, slice_len, m_data_size))
					{
						return false;
					}
				}
			}
		}
#endif
#endif

		// PVRTC1 needs power of 2 dimensions. Mirror each low-level transcoder's own check so this stays truthful with transcode_image_level():
		// the legacy v1.x ETC1S and UASTC LDR 4x4 transcoders check the 4x4 block grid (num_blocks * 4 == ceil4(w) x ceil4(h)), whereas the
		// newer v2.x/v3.0 XUASTC LDR, ASTC LDR, XUBC7 (despite being 4x4), and BC transcoders decode to and check orig_width x orig_height
		// directly (every mip of a PoT texture is PoT too).
		if ((fmt == transcoder_texture_format::cTFPVRTC1_4_RGB) || (fmt == transcoder_texture_format::cTFPVRTC1_4_RGBA))
		{
			const bool block_grid = (m_format == basis_tex_format::cETC1S) || (m_format == basis_tex_format::cUASTC_LDR_4x4);
			const uint32_t pw = m_header.m_pixel_width;
			const uint32_t ph = m_header.m_pixel_height;
			const uint32_t w = block_grid ? ((pw + 3U) & ~3U) : pw;
			const uint32_t h = block_grid ? ((ph + 3U) & ~3U) : ph;
			return basisu::is_pow2(w) && basisu::is_pow2(h);
		}

		return true;
	}

	// BC6H source -> ASTC HDR 4x4, RGB_HALF/RGBA_HALF or RGB_9E5, for transcode_bc_image_level() (which has already checked the target, the
	// pitch/rows (no cropping) and the buffer size). ASTC HDR 4x4 shares transcode_bc6h_to_astc_hdr_4x4() with
	// dds_transcoder::transcode_bc6h_image_level() (basisu_dds_transcoder.inl), so the output is byte-identical to the same blocks in a .DDS file
	// (api_test group ktx2bc checks it). Only cDecodeFlagsHighQuality and cDecodeFlagsAllowJobPool apply (both to ASTC HDR 4x4: HQ encoder mode
	// and opt-in banded multithreading on large levels); channels don't apply (HDR), like DDS.
	static bool ktx2_bc6h_decode_repack(const uint8_t* pSrc, uint32_t width, uint32_t height, uint32_t num_blocks_x, uint32_t num_blocks_y,
		void* pOutput_blocks, const target_info& ti, transcoder_texture_format fmt, uint32_t decode_flags, uint32_t output_row_pitch_in_blocks_or_pixels)
	{
#if BASISD_SUPPORT_UASTC_HDR
		if (ti.m_mode == repack_mode::cASTC_HDR4x4)
		{
#if BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC
			const uint32_t out_pitch_blocks = output_row_pitch_in_blocks_or_pixels ? output_row_pitch_in_blocks_or_pixels : num_blocks_x;
			return transcode_bc6h_to_astc_hdr_4x4(pSrc, num_blocks_x, num_blocks_y, pOutput_blocks, out_pitch_blocks, decode_flags, "ktx2_transcoder::transcode_bc_image_level");
#else
			(void)decode_flags;
			BASIST_ASSERT(0); // ktx2_bc_is_format_supported() rejects it
			return false;
#endif
		}

		if ((ti.m_mode == repack_mode::cRGBHalf) || (ti.m_mode == repack_mode::cRGB9E5))
		{
			// RGB_HALF (3 halfs/pixel), RGBA_HALF (4 halfs/pixel, A = 1.0: BC6H has no alpha) or RGB_9E5 (pack_rgb9e5() of the halfs).
			// ktx2_transcoder never crops, so every texel row of the image is written; with a pitch wider than the image, the columns past
			// the width up to the last block's edge get that block's texels, like dds_transcoder.
			const uint32_t BC6H_BLOCK_BYTES = 16;
			half_float texels[16 * 3]; // [y][x][c]
			const uint32_t bytes_per_pixel = ti.m_out_bytes;
			const bool has_alpha_channel = (fmt == transcoder_texture_format::cTFRGBA_HALF);
			const bool is_9e5 = (ti.m_mode == repack_mode::cRGB9E5);
			const half_float HALF_ONE = 0x3C00;
			const uint32_t out_row_pitch = output_row_pitch_in_blocks_or_pixels ? output_row_pitch_in_blocks_or_pixels : width;
			const uint32_t out_rows = height;
			uint8_t* pDst = static_cast<uint8_t*>(pOutput_blocks);

			for (uint32_t by = 0; by < num_blocks_y; by++)
			{
				const uint32_t max_y = basisu::minimum<uint32_t>(4, out_rows - by * 4);

				for (uint32_t bx = 0; bx < num_blocks_x; bx++)
				{
					if (bx * 4 >= out_row_pitch)
						break;
					const uint32_t max_x = basisu::minimum<uint32_t>(4, out_row_pitch - bx * 4);

					bcu::unpack_bc6h(pSrc + ((uint64_t)by * num_blocks_x + bx) * BC6H_BLOCK_BYTES, texels, false);

					for (uint32_t y = 0; y < max_y; y++)
					{
						uint8_t* pRow = pDst + ((uint64_t)(by * 4 + y) * out_row_pitch + bx * 4) * bytes_per_pixel;
						if (is_9e5)
						{
							for (uint32_t x = 0; x < max_x; x++)
							{
								const half_float* pT = &texels[(y * 4 + x) * 3];
								const uint32_t packed = astc_helpers::pack_rgb9e5(astc_helpers::half_to_float(pT[0]), astc_helpers::half_to_float(pT[1]), astc_helpers::half_to_float(pT[2]));
								memcpy(pRow + (size_t)x * bytes_per_pixel, &packed, sizeof(packed));
							}
							continue;
						}
						if (!has_alpha_channel)
						{
							memcpy(pRow, &texels[y * 4 * 3], (size_t)max_x * bytes_per_pixel);
							continue;
						}
						for (uint32_t x = 0; x < max_x; x++)
						{
							const half_float rgba[4] = { texels[(y * 4 + x) * 3 + 0], texels[(y * 4 + x) * 3 + 1], texels[(y * 4 + x) * 3 + 2], HALF_ONE };
							memcpy(pRow + (size_t)x * bytes_per_pixel, rgba, sizeof(rgba));
						}
					}
				}
			}
			return true;
		}

		// BC6H -> BC6H is the straight copy in transcode_bc_image_level(); nothing else gets here.
		BASIST_ASSERT(0);
		return false;
#else
		(void)pSrc; (void)width; (void)height; (void)num_blocks_x; (void)num_blocks_y; (void)pOutput_blocks; (void)ti; (void)fmt;
		(void)decode_flags; (void)output_row_pitch_in_blocks_or_pixels;
		BASIST_ASSERT(0); // ktx2_bc_is_format_supported() rejects every decoded target without BASISD_SUPPORT_UASTC_HDR
		return false;
#endif
	}

	// Transcodes one 2D image (level/layer/face) of a BC file. pSrc is the image's ceil(w/4) x ceil(h/4) source blocks (bounds checked by the
	// caller). Mirrors dds_transcoder::transcode_image_level()'s decode -> re-encode (basisu_dds_transcoder.inl), with ktx2_transcoder's output
	// buffer conventions (no cropping, wider pitches allowed). The caller zeroes the rest of a larger PVRTC1 buffer after a success.
	bool ktx2_transcoder::transcode_bc_image_level(const uint8_t* pSrc, uint32_t width, uint32_t height,
		void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels, transcoder_texture_format fmt,
		uint32_t decode_flags, uint32_t output_row_pitch_in_blocks_or_pixels, uint32_t output_rows_in_pixels, int channel0, int channel1) const
	{
		if (!g_transcoder_initialized)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("ktx2_transcoder::transcode_bc_image_level: basisu_transcoder_init() must be called first\n");
			return false;
		}

		// cTFBC7_ALT is a legacy alias of cTFBC7_RGBA.
		if (fmt == transcoder_texture_format::cTFBC7_ALT)
			fmt = transcoder_texture_format::cTFBC7_RGBA;

		const bool is_pvrtc1 = (fmt == transcoder_texture_format::cTFPVRTC1_4_RGB) || (fmt == transcoder_texture_format::cTFPVRTC1_4_RGBA);

		// PVRTC1 needs power of 2 dimensions: intentionally checked before basis_is_format_supported() and returns a quiet false (not a caller-error assert), like the other formats.
		if ((is_pvrtc1) && ((!basisu::is_pow2(width)) || (!basisu::is_pow2(height))))
		{
			BASISU_PVRTC1_NPOT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("ktx2_transcoder::transcode_bc_image_level: PVRTC1 only supports power of 2 dimensions\n");
			return false;
		}

		// PVRTC1 RGBA from a format that can't have alpha (BC1_RGB, BC4, BC5): use PVRTC1 RGB, like the other KTX2 formats.
		if ((fmt == transcoder_texture_format::cTFPVRTC1_4_RGBA) && (!m_has_alpha))
			fmt = transcoder_texture_format::cTFPVRTC1_4_RGB;

		if (!basis_is_format_supported(fmt, m_format))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("ktx2_transcoder::transcode_bc_image_level: unsupported target format for a BC file\n");
			return false;
		}

		// basis_is_format_supported() passed, so the target exists and is HDR exactly when the source is BC6H.
		target_info ti;
		if ((!get_target_info(fmt, ti)) || (ti.m_hdr != (m_format == basis_tex_format::cBC6H)))
		{
			BASIST_ASSERT(0);
			return false;
		}

		const uint32_t num_blocks_x = (width + 3) >> 2, num_blocks_y = (height + 3) >> 2;

		// Output buffer, ktx2_transcoder conventions: no cropping (a pitch below the image's blocks/pixels per row, or fewer rows than the
		// image, is a caller error), wider row pitches are allowed. basis_validate_output_buffer_size() checks the buffer covers the layout and
		// the PVRTC1 pitch (0 or the blocks per row).
		if (ti.m_uncompressed)
		{
			if (((output_row_pitch_in_blocks_or_pixels) && (output_row_pitch_in_blocks_or_pixels < width)) ||
				((output_rows_in_pixels) && (output_rows_in_pixels < height)))
			{
				BASIST_ASSERT_CALLER_ERROR();
				BASISU_DEVEL_ERROR("ktx2_transcoder::transcode_bc_image_level: output_row_pitch_in_blocks_or_pixels/output_rows_in_pixels are smaller than the image (cropping isn't supported)\n");
				return false;
			}
		}
		else if ((!is_pvrtc1) && (output_row_pitch_in_blocks_or_pixels) && (output_row_pitch_in_blocks_or_pixels < num_blocks_x))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("ktx2_transcoder::transcode_bc_image_level: output_row_pitch_in_blocks_or_pixels is below the blocks per row\n");
			return false;
		}

		if (!basis_validate_output_buffer_size(fmt, output_blocks_buf_size_in_blocks_or_pixels, width, height, output_row_pitch_in_blocks_or_pixels, output_rows_in_pixels))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("ktx2_transcoder::transcode_bc_image_level: output buffer is too small\n");
			return false;
		}

		const uint32_t src_bytes_per_block = ((m_format == basis_tex_format::cBC1) || (m_format == basis_tex_format::cBC4)) ? 8 : 16;

		// Validate channel0/channel1 in [-1, 3] for BC4, BC5, EAC R11 and EAC RG11 BEFORE straight copy so caller errors
		// are caught consistently across every path.
		if (((ti.m_def_channel0 >= 0) && ((channel0 < -1) || (channel0 > 3))) ||
			((ti.m_def_channel1 >= 0) && ((channel1 < -1) || (channel1 > 3))))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("ktx2_transcoder::transcode_bc_image_level: Invalid channel0/channel1\n");
			return false;
		}

		// ---- Straight copy: the target is the source's own format (never BC2, whose BC3 is only a hint),
		// and for BC4/BC5 only when default/identity channels are requested (explicit non-identity channels decode->repack). ----
		const bool identity_channels =
			((fmt != transcoder_texture_format::cTFBC4_R) || (channel0 == -1) || (channel0 == 0)) &&
			((fmt != transcoder_texture_format::cTFBC5_RG) || (((channel0 == -1) || (channel0 == 0)) && ((channel1 == -1) || (channel1 == 1))));

		if ((fmt == ktx2_bc_contained_format(m_format)) && (m_format != basis_tex_format::cBC2) && identity_channels)
		{
			BASIST_ASSERT(src_bytes_per_block == ti.m_out_bytes);
			const uint32_t out_pitch = output_row_pitch_in_blocks_or_pixels ? output_row_pitch_in_blocks_or_pixels : num_blocks_x;
			const size_t row_bytes = (size_t)num_blocks_x * src_bytes_per_block;
			uint8_t* pDst = static_cast<uint8_t*>(pOutput_blocks);
			if (out_pitch == num_blocks_x)
				memcpy(pDst, pSrc, row_bytes * num_blocks_y);
			else
			{
				for (uint32_t by = 0; by < num_blocks_y; by++)
					memcpy(pDst + (uint64_t)by * out_pitch * src_bytes_per_block, pSrc + (uint64_t)by * row_bytes, row_bytes);
			}
			return true;
		}

		// ---- BC6H (HDR) decode -> ASTC HDR 4x4, RGB/RGBA_HALF or RGB_9E5. Independent of BASISD_SUPPORT_XUASTC. ----
		if (m_format == basis_tex_format::cBC6H)
			return ktx2_bc6h_decode_repack(pSrc, width, height, num_blocks_x, num_blocks_y, pOutput_blocks, ti, fmt, decode_flags, output_row_pitch_in_blocks_or_pixels);

#if BASISD_SUPPORT_XUASTC
		// ---- Decode -> re-encode: the same flags, arguments and encoders as dds_transcoder (see basisu_dds_transcoder.inl). ----
		const bool high_quality = (decode_flags & cDecodeFlagsHighQuality) != 0;
		const bool full_etc2 = (decode_flags & cDecodeFlagsNoFullETC2Encoder) == 0;
		const uint32_t bc7f_flags = high_quality ? bc7f::cPackBC7FlagDefaultPartiallyAnalytical : bc7f::cPackBC7FlagDefault;
		// BC7 output only (not the ASTC LDR 4x4 re-encode, which also runs bc7f): cDecodeFlagsBC7ExactOpaqueAlpha.
		const uint32_t bc7_out_flags = bc7f_flags | ((decode_flags & cDecodeFlagsBC7ExactOpaqueAlpha) ? (uint32_t)bc7f::cPackBC7FlagExactOpaqueAlpha : 0);
		const bool from_alpha = m_has_alpha && ((decode_flags & cDecodeFlagsTranscodeAlphaDataToOpaqueFormats) != 0);
		const int has_alpha_arg = m_has_alpha ? 1 : 0;

		// channel0/channel1: range [-1, 3] for BC4/BC5/EAC R11/RG11 was already validated above before straight copy.
		// A caller override (>= 0) wins, else the target's default (R11/BC4 channel0 = 0; RG11/BC5 channel0 = 0, channel1 = 1).
		const int c0 = (channel0 >= 0) ? channel0 : ti.m_def_channel0;
		const int c1 = (channel1 >= 0) ? channel1 : ti.m_def_channel1;

		const basis_tex_format src_fmt = m_format;
		const bool bc1_opaque = (src_fmt == basis_tex_format::cBC1) && (!m_has_alpha);

		// Decodes source block (bx, by) into 16 RGBA texels, exactly like dds_transcoder::decode_source_block() for BC sources, plus BC1_RGB:
		// there index 3 of a 3-color block is opaque black (BC1_RGBA and DDS BC1: transparent black).
		auto decode_block = [&](uint32_t bx, uint32_t by, color32* pTexels)
		{
			const uint8_t* pBlock = pSrc + ((uint64_t)by * num_blocks_x + bx) * src_bytes_per_block;
			switch (src_fmt)
			{
			case basis_tex_format::cBC1:
				if (bc1_opaque)
				{
					const color32 opaque_black(0, 0, 0, 255);
					for (uint32_t i = 0; i < 16; i++)
						pTexels[i] = opaque_black;
					bcu::unpack_bc1(pBlock, reinterpret_cast<color_rgba*>(pTexels), false);
				}
				else
					bcu::unpack_bc1(pBlock, reinterpret_cast<color_rgba*>(pTexels), true);
				break;
			case basis_tex_format::cBC2:
				bcu::unpack_bc2(pBlock, reinterpret_cast<color_rgba*>(pTexels));
				break;
			case basis_tex_format::cBC3:
				bcu::unpack_bc3(pBlock, reinterpret_cast<color_rgba*>(pTexels));
				break;
			case basis_tex_format::cBC4:
			{
				const color32 black_color(0, 0, 0, 255);
				for (uint32_t i = 0; i < 16; i++)
					pTexels[i] = black_color;
				bcu::unpack_bc4(pBlock, (uint8_t*)pTexels, sizeof(color32));
				break;
			}
			case basis_tex_format::cBC5:
			{
				const color32 black_color(0, 0, 0, 255);
				for (uint32_t i = 0; i < 16; i++)
					pTexels[i] = black_color;
				bcu::unpack_bc5(pBlock, reinterpret_cast<color_rgba*>(pTexels));
				break;
			}
			case basis_tex_format::cBC7:
				// A reserved-mode block (first byte 0) has no texels: transparent black, like the D3D11 decoder (and dds_transcoder).
				if (!bc7u::unpack_bc7(pBlock, reinterpret_cast<color_rgba*>(pTexels)))
					memset(pTexels, 0, sizeof(color32) * 16);
				break;
			default:
				BASIST_ASSERT(0);
				memset(pTexels, 0, sizeof(color32) * 16);
				break;
			}
		};

		color32 texels[16];

		if (ti.m_mode == repack_mode::cPVRTC1)
		{
			// Whole-image encode (power of 2 dimensions, checked above).
			basisu::vector2D<color32> temp_image;
			if (!temp_image.try_resize(num_blocks_x * 4, num_blocks_y * 4))
				return false;

			for (uint32_t by = 0; by < num_blocks_y; by++)
			{
				for (uint32_t bx = 0; bx < num_blocks_x; bx++)
				{
					decode_block(bx, by, texels);
					for (uint32_t y = 0; y < 4; y++)
						for (uint32_t x = 0; x < 4; x++)
							temp_image(bx * 4 + x, by * 4 + y) = texels[y * 4 + x];
				}
			}

			encode_pvrtc1(ti.m_bf, pOutput_blocks, temp_image, num_blocks_x, num_blocks_y, from_alpha);

			// Levels smaller than 8x8 texels: fill the 2x2 block minimum (see pvrtc1_4_tile_small_level()).
			pvrtc1_4_tile_small_level(pOutput_blocks, output_blocks_buf_size_in_blocks_or_pixels, num_blocks_x, num_blocks_y);
			return true;
		}

		if (ti.m_mode == repack_mode::cASTC4x4)
		{
			// ASTC LDR 4x4: bc7f::fast_pack_astc(), never transcode_4x4_block() (which ignores the bc7f flags), like dds_transcoder.
			const uint32_t out_pitch_blocks = output_row_pitch_in_blocks_or_pixels ? output_row_pitch_in_blocks_or_pixels : num_blocks_x;
			const bool bc7_source = (src_fmt == basis_tex_format::cBC7);

			for (uint32_t by = 0; by < num_blocks_y; by++)
			{
				for (uint32_t bx = 0; bx < num_blocks_x; bx++)
				{
					uint8_t* pDst = static_cast<uint8_t*>(pOutput_blocks) + ((uint64_t)by * out_pitch_blocks + bx) * 16;
					const uint8_t* pBlock = pSrc + ((uint64_t)by * num_blocks_x + bx) * src_bytes_per_block;

					// BC7 latent to ASTC latent, except reserved-mode blocks (first byte 0), which take the texel path (transparent black).
					if ((bc7_source) && (pBlock[0] != 0))
					{
						// Copy to an aligned local: bc7_block is uint64_t aligned, the file's block data is only byte aligned.
						basist::bc7_block src_bc7;
						memcpy(&src_bc7, pBlock, sizeof(src_bc7));
						if (!bc7f::fast_pack_astc(pDst, src_bc7, bc7f_flags))
							return false;
					}
					else
					{
						decode_block(bx, by, texels);
						if (!bc7f::fast_pack_astc(pDst, reinterpret_cast<const color_rgba*>(texels), bc7f_flags))
							return false;
					}
				}
			}
			return true;
		}

		// transcode_4x4_block() targets: BC1/3/4/5/7, ETC1/ETC2 RGB/ETC2 RGBA/EAC, 32/16 bpp uncompressed.
		const uint32_t out_row_pitch = output_row_pitch_in_blocks_or_pixels ? output_row_pitch_in_blocks_or_pixels : (ti.m_uncompressed ? width : num_blocks_x);
		const uint32_t out_rows = ti.m_uncompressed ? (output_rows_in_pixels ? output_rows_in_pixels : height) : 0;

		pack_etc1_etc2_state etc1_pack_state;

		for (uint32_t by = 0; by < num_blocks_y; by++)
		{
			for (uint32_t bx = 0; bx < num_blocks_x; bx++)
			{
				decode_block(bx, by, texels);

				uint8_t* pDst_block_u8 = static_cast<uint8_t*>(pOutput_blocks) + (uint64_t)by * out_row_pitch * ti.m_out_bytes + (uint64_t)bx * ti.m_out_bytes;

				if (!transcode_4x4_block(
					ti.m_bf, bx, by,
					pOutput_blocks, pDst_block_u8,
					texels,
					ti.m_out_bytes, out_row_pitch, out_rows,
					c0, c1,
					high_quality, from_alpha, full_etc2,
					bc7_out_flags, etc1_pack_state, has_alpha_arg))
				{
					return false;
				}
			}
		}

		return true;
#else
		// Re-encodes need the XUASTC real-time encoders: basis_is_format_supported() rejects them above when compiled out.
		(void)decode_flags; (void)channel0; (void)channel1; (void)output_rows_in_pixels;
		BASIST_ASSERT_CALLER_ERROR();
		BASISU_DEVEL_ERROR("ktx2_transcoder::transcode_bc_image_level: this target needs a re-encode, which is compiled out (BASISD_SUPPORT_XUASTC=0)\n");
		return false;
#endif
	}
#endif // BASISD_SUPPORT_KTX2

} // namespace basist
