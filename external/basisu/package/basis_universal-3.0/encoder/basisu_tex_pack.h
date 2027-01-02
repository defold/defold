// basisu_tex_pack.h
// Copyright (C) 2019-2025 Binomial LLC. All Rights Reserved.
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
// Basic DX10-style .DDS writer for basisu_tool's -dds command. It consumes the prepared source image
// slices from a basis_compressor that has been run in process_source_images() mode (so all the image
// loading, mipmap generation, and cubemap/array layout is done by the encoder), then packs each slice
// into the requested output format and writes a modern DX10 (DDS_HEADER_DXT10) .dds file.
//
// Supported -dds_format tokens (see parse_dds_output_format):
//   Block compressed: bc1 bc2 bc3 bc4 bc5 bc7
//   Uncompressed:     a8r8g8b8 r8 r8g8 r5g6b5 a1r5g5b5 a4r4g4b4 (and b5g6r5 r4g4b4a4, stored rearranged, see below)
//   HDR:              bc6h (DXGI BC6H_UF16, unsigned; packed with the real-time BC6H encoder)
//   Aliases (the transcoder's names): rgba8 = a8b8g8r8, rgb565 = r5g6b5, bgr565 = b5g6r5, rgba4444 = r4g4b4a4
//
// The LDR formats consume the compressor's LDR slices (prepared in an LDR mode such as XUBC7); bc6h
// consumes its HDR slices (prepared in an HDR mode such as UASTC HDR 4x4, so LDR inputs are upconverted
// to HDR the same way an HDR .KTX2 encode would). See dds_output_format_is_hdr().
//
// The sRGB-vs-UNORM DXGI variant is selected from the compressor's transfer function flag
// (m_ktx2_and_basis_srgb_transfer_function, set by -srgb/-photo/-linear); only bc1/bc2/bc3/bc7/a8r8g8b8/a8b8g8r8
// have an sRGB DXGI variant, the rest are always written as UNORM. No transfer-function conversion is
// ever applied to the texel data - we only pick the format tag and pack the bytes as-is.
#pragma once

#include <string>
#include "../transcoder/basisu.h"		// for basisu::uint8_vec

namespace basisu
{
	class basis_compressor;
	class image;
	class imagef;

	// The output formats supported by the -dds command.
	enum dds_output_format
	{
		cDDSFmtInvalid = -1,

		// Block compressed (packed with the real-time BC encoders).
		cDDSFmtBC1,
		cDDSFmtBC2,
		cDDSFmtBC3,
		cDDSFmtBC4,
		cDDSFmtBC5,
		cDDSFmtBC7,

		// Uncompressed (simple pixel format conversion).
		cDDSFmtA8R8G8B8,	// DXGI B8G8R8A8 (32bpp, BGRA in memory), has sRGB variant
		cDDSFmtA8B8G8R8,	// DXGI R8G8B8A8 (32bpp, RGBA in memory), has sRGB variant
		cDDSFmtR8,			// DXGI R8 (8bpp)
		cDDSFmtR8G8,		// DXGI R8G8 (16bpp), source R->R, source G->G (like BC5)
		cDDSFmtR5G6B5,		// DXGI B5G6R5 (16bpp)
		cDDSFmtA1R5G5B5,	// DXGI B5G5R5A1 (16bpp)
		cDDSFmtA4R4G4B4,	// DXGI B4G4R4A4 (16bpp)

		// HDR block compressed (appended, so the earlier values stay stable for the JS bindings).
		cDDSFmtBC6H,		// DXGI BC6H_UF16 (unsigned half-float RGB)

		// ASTC LDR (basisu_pack; appended). Not DDS formats: KTX1, KTX2 and .astc only (see dds_output_format_is_dds_writable()).
		// Packed by basis_compressor's ASTC LDR encoder (pack_texture_from_comp_ktx2()), or for 4x4 by the real-time bc7f->ASTC
		// encoder (dds_export_params::m_astc_rt, in pack_texture()).
		cDDSFmtASTC_4x4,
		cDDSFmtASTC_5x4,
		cDDSFmtASTC_5x5,
		cDDSFmtASTC_6x5,
		cDDSFmtASTC_6x6,
		cDDSFmtASTC_8x5,
		cDDSFmtASTC_8x6,
		cDDSFmtASTC_8x8,
		cDDSFmtASTC_10x5,
		cDDSFmtASTC_10x6,
		cDDSFmtASTC_10x8,
		cDDSFmtASTC_10x10,
		cDDSFmtASTC_12x10,
		cDDSFmtASTC_12x12,

		// ETC/EAC (basisu_pack; appended). Not DDS formats: KTX1 and KTX2. Packed with the transcoder's real-time encoders (etc1f/etc2f/EAC).
		// (An optional encoder-library ETC1 encoder is currently parked.)
		cDDSFmtETC1,			// ETC1 RGB (KTX2: written as VK_FORMAT_ETC2_R8G8B8, which ETC1 blocks are valid in)
		cDDSFmtETC2_RGB,		// ETC2 RGB (8 bytes)
		cDDSFmtETC2_RGBA,		// ETC2 RGBA: EAC alpha + ETC2 color (16 bytes)
		cDDSFmtEAC_R11,			// EAC R11 unsigned: source R
		cDDSFmtEAC_RG11,		// EAC RG11 unsigned: source R, G (like BC5)

		// HDR (basisu_pack; appended). All are packed from the compressor's HDR slices (UASTC HDR 4x4 prep; LDR inputs upconverted), with
		// the HDR prep's limits: alpha 1.0, negatives/NaN/Inf cleaned to 0, values above 65216 rescaled (KTX2 records it in KTXmapRange).
		cDDSFmtASTC_HDR_4x4,	// ASTC HDR 4x4: basis_compressor's UASTC HDR 4x4 encoder (pack_texture_from_comp_ktx2()), or the real-time
								// ASTC HDR 4x4 encoder (dds_export_params::m_astc_hdr_4x4_rt). KTX1, KTX2, .astc.
		cDDSFmtASTC_HDR_6x6,	// ASTC HDR 6x6: basis_compressor's ASTC HDR 6x6 encoder (pack_texture_from_comp_ktx2()). KTX1, KTX2, .astc.
		cDDSFmtRGBA16F,			// 4 x half float (DXGI R16G16B16A16_FLOAT)
		cDDSFmtRGB16F,			// 3 x half float (no DXGI format: KTX1/KTX2 only)
		cDDSFmtRGBA32F,			// 4 x float (DXGI R32G32B32A32_FLOAT)
		cDDSFmtRGB32F,			// 3 x float (DXGI R32G32B32_FLOAT)
		cDDSFmtRGB9E5,			// shared exponent RGB 9-9-9-5 (DXGI R9G9B9E5_SHAREDEXP; KTX1; not KTX2 by owner decision)

		// PVRTC1 4bpp (basisu_pack; appended). KTX1 and KTX2. Power-of-2 dimensions; every level is stored as at least 2x2 blocks (8x8
		// texels). Packed with the transcoder's real-time PVRTC1 encoder (basist::encode_pvrtc1()).
		cDDSFmtPVRTC1_RGB,		// opaque
		cDDSFmtPVRTC1_RGBA,		// with alpha

		// 16-bit uncompressed in the transcoder's layouts (appended). Names give the fields from the most significant bit down, like
		// cDDSFmtR5G6B5 and Vulkan's PACK16 names; every value is one little-endian 16-bit word per pixel. The payload is always the
		// transcoder's layout; a container that has no format for it gets a lossless bit permutation of the same-size fields at write
		// time (rearrange_packed_uncompressed_for_container()); field sizes never change. No sRGB variants.
		cDDSFmtB5G6R5,			// B 15..11, G 10..5, R 4..0 (transcoder cTFBGR565). KTX2 VK_FORMAT_B5G6R5_UNORM_PACK16 as-is; DDS (DXGI
								// B5G6R5) and KTX1 (GL_RGB / UNSIGNED_SHORT_5_6_5) with the R and B fields swapped (= cDDSFmtR5G6B5 bits).
		cDDSFmtR4G4B4A4,		// R 15..12, G 11..8, B 7..4, A 3..0 (transcoder cTFRGBA4444). KTX2 VK_FORMAT_R4G4B4A4_UNORM_PACK16 and KTX1
								// GL_RGBA / UNSIGNED_SHORT_4_4_4_4 as-is; DDS (DXGI B4G4R4A4) rotated right by 4 bits (A on top, = cDDSFmtA4R4G4B4 bits).

		cDDSFmtTotal
	};
	static_assert((cDDSFmtR5G6B5 == 10) && (cDDSFmtA4R4G4B4 == 12) && (cDDSFmtPVRTC1_RGBA == 41) && (cDDSFmtB5G6R5 == 42) && (cDDSFmtR4G4B4A4 == 43),
		"dds_output_format values are stable (append only)");

	// Which container a write-time rearrangement is for.
	enum packed_container { cPackedContainerDDS, cPackedContainerKTX1, cPackedContainerKTX2 };

	// The lossless write-time rearrangement of an uncompressed payload (one little-endian 16-bit word per pixel) for a container, in place:
	//   cDDSFmtB5G6R5   -> DDS, KTX1: v = ((v & 0x001F) << 11) | (v & 0x07E0) | (v >> 11)	(swap the 5-bit R and B fields)
	//   cDDSFmtR4G4B4A4 -> DDS:       v = (v >> 4) | ((v & 0x000F) << 12)					(rotate right by 4: R4G4B4A4 -> A4R4G4B4)
	// (bit 0 = the least significant bit of the word). Every other (format, container) pair is written as-is: returns false with the data
	// untouched. Returns true if the data was rearranged. size is in bytes and must be even (an odd size is a caller error: Debug assert,
	// returns false with the data untouched).
	bool rearrange_packed_uncompressed_for_container(dds_output_format fmt, packed_container container, uint8_t* pData, size_t size);

	// True if rearrange_packed_uncompressed_for_container() changes fmt's payload for container (the pairs listed above).
	bool packed_format_needs_rearrange(dds_output_format fmt, packed_container container);

	// Parses a -dds_format token (case-insensitive) into a dds_output_format. Returns false (and sets
	// fmt to cDDSFmtInvalid) on an unrecognized token.
	bool parse_dds_output_format(const char* pToken, dds_output_format& fmt);

	// Returns the canonical token string for a format (for messages), or "?" if invalid.
	const char* get_dds_output_format_string(dds_output_format fmt);

	// True if the format has a distinct sRGB DXGI variant in DDS (bc1/bc2/bc3/bc7/a8r8g8b8/a8b8g8r8); false for the formats that are
	// always written UNORM, and for the non-DDS formats. Lets a caller report the actually-emitted variant accurately.
	bool dds_output_format_has_srgb_variant(dds_output_format fmt);

	// True if the format has an sRGB variant in some container (KTX1/KTX2/DDS): the DDS ones above plus every ASTC LDR format, ETC1
	// (KTX2 only) and ETC2 RGB/RGBA. What basisu_pack's -out_srgb checks.
	bool pack_format_has_srgb_variant(dds_output_format fmt);

	// True for the ASTC formats, LDR and HDR.
	bool dds_output_format_is_astc(dds_output_format fmt);

	// True for the ASTC HDR formats.
	bool dds_output_format_is_astc_hdr(dds_output_format fmt);

	// True for the ETC1/ETC2/EAC formats.
	bool dds_output_format_is_etc(dds_output_format fmt);

	// True for the PVRTC1 formats (power-of-2 dimensions; each level stored as at least 2x2 blocks).
	bool dds_output_format_is_pvrtc1(dds_output_format fmt);

	// True if the format can be written to a DDS file, i.e. it has a DXGI format: everything but ASTC (LDR and HDR), ETC/EAC, PVRTC1 and RGB16F.
	bool dds_output_format_is_dds_writable(dds_output_format fmt);

	// Block dimensions in pixels: 4x4 for BC, WxH for ASTC, 1x1 for uncompressed. Returns false for invalid formats.
	bool dds_output_format_block_dims(dds_output_format fmt, uint32_t& block_width, uint32_t& block_height);

	// Maps an ASTC format to its basis_compressor format mode (basist::basis_tex_format, as an int): cASTC_LDR_WxH, cUASTC_HDR_4x4 for
	// ASTC HDR 4x4, cASTC_HDR_6x6 for ASTC HDR 6x6; -1 otherwise.
	int dds_output_format_to_astc_ldr_mode(dds_output_format fmt);

	// True for the HDR output formats (bc6h), which build_dds() packs from the compressor's HDR slices, so the
	// caller must prepare the source images in an HDR mode. False for all the LDR formats (and invalid values).
	bool dds_output_format_is_hdr(dds_output_format fmt);

	// Which BC7 base packer to use for bc7 output. (Eventually a third encoder may be added.)
	enum dds_bc7_encoder
	{
		cDDSBC7Encoder_Default = -1,		// "not specified" sentinel (CLI use); resolves to the dds_export_params default
		cDDSBC7Encoder_BC7F = 0,			// built-in fast real-time packer (basist::bc7f), default
		cDDSBC7Encoder_BC7E_Scalar = 1		// higher-quality (slower) scalar bc7e encoder
	};

	// bc7f quality level -> which analytical mode flags the bc7f packer uses (higher = slower/better).
	enum dds_bc7f_level
	{
		cDDSBC7FLevel_Analytical = 0,			// cPackBC7FlagDefault
		cDDSBC7FLevel_PartiallyAnalytical = 1,	// cPackBC7FlagDefaultPartiallyAnalytical (default)
		cDDSBC7FLevel_NonAnalytical = 2			// cPackBC7FlagDefaultNonAnalytical (slowest/best)
	};

	// Header sRGB hint for build_dds() (and the basisu_pack containers): selects only the format tag, never the texel data.
	enum dds_srgb_hint
	{
		cDDSSRGBHint_FollowComp = -1,	// default: follow comp's m_ktx2_and_basis_srgb_transfer_function (the -srgb/-linear source-data setting)
		cDDSSRGBHint_Linear = 0,		// force the UNORM variant
		cDDSSRGBHint_SRGB = 1			// force the sRGB variant (the caller must reject formats without one, see dds_output_format_has_srgb_variant())
	};

	// Input parameters for build_dds(). Every default reproduces the original -dds output byte for byte.
	struct dds_export_params
	{
		dds_output_format m_format;

		// BC7-only knobs (ignored for non-bc7 formats):
		dds_bc7_encoder m_bc7_encoder;		// which BC7 base packer
		int m_bc7f_level;					// dds_bc7f_level [0,2]: analytical / partially / non analytical (bc7f only)
		int m_bc7e_scalar_level;			// bc7e_scalar quality level [0,6], 0=ultrafast..6=slowest (bc7e_scalar only)
		int64_t m_bc7f_flags;				// -1 (default): derive the bc7f flags from m_bc7f_level, else the exact bc7f::cPackBC7Flag* value to use (bc7f only)
		bool m_bc7_exact_opaque_alpha;		// opaque blocks decode alpha 255 exactly: ORs in bc7f::cPackBC7FlagExactOpaqueAlpha (bc7f), sets m_opaque_settings.m_exact_opaque_alpha (bc7e_scalar)

		// BC1, and the color half of BC2/BC3: basist::encode_bc1() flags (0, cEncodeBC1HighQuality=1 (default) or cEncodeBC1HigherQuality=2).
		uint32_t m_bc1_flags;

		// BC6H real-time encoder (basist::astc_6x6_hdr::fast_bc6h_params); the defaults match that struct's.
		uint32_t m_bc6h_num_diff_endpoint_modes;	// [0,9]: 0 = none, 2 (default), 4 or 9
		uint32_t m_bc6h_max_2subset_pats;			// [0,32]: 1 (default)
		bool m_bc6h_hq_ls;							// true (default)
		bool m_bc6h_brute_force_weight4;			// false (default)

		// Header-only sRGB vs UNORM selection (see dds_srgb_hint).
		dds_srgb_hint m_srgb_hint;

		// ASTC 4x4 only: pack with the real-time bc7f->ASTC 4x4 encoder (basist::basisu_rt_encode_image(cTFASTC_LDR_4x4_RGBA)) instead of
		// basis_compressor's ASTC LDR encoder. m_astc_rt_bc7f_flags: its rt_encode_params::m_astc_bc7f_flags (0 = the encoder's default set).
		bool m_astc_rt;
		uint32_t m_astc_rt_bc7f_flags;

		// ETC/EAC (real-time encoders, basist::basisu_rt_encode_image()): rt_encode_params::m_etc2_high_quality (ETC2 color),
		// m_eac_high_quality (EAC alpha/R11/RG11), m_full_etc2 (ETC2 planar/T/H modes; false = plain ETC1 blocks). Defaults on/on/on.
		bool m_etc2_high_quality;
		bool m_eac_high_quality;
		bool m_full_etc2;

		// ASTC HDR 4x4 only: true = the transcoder's real-time ASTC HDR 4x4 encoder (basist::astc_hdr_4x4_rt) instead of basis_compressor's
		// UASTC HDR 4x4 encoder, with its encoder_params (defaults match that struct).
		bool m_astc_hdr_4x4_rt;
		uint32_t m_astc_hdr_rt_ls_passes;			// least squares passes, default 2
		float m_astc_hdr_rt_log_bias;				// MSLE log bias (> 0), default 1.0
		float m_astc_hdr_rt_weights[3];				// MSLE channel weights (>= 0), default 2 3 1
		bool m_astc_hdr_rt_refine_weights;			// default true
		bool m_astc_hdr_rt_full_submode_search;		// default false

		dds_export_params()
		{
			clear();
		}
		explicit dds_export_params(dds_output_format format)
		{
			clear();
			m_format = format;
		}

		void clear()
		{
			m_format = cDDSFmtInvalid;
			m_bc7_encoder = cDDSBC7Encoder_BC7F;
			m_bc7f_level = cDDSBC7FLevel_PartiallyAnalytical;
			m_bc7e_scalar_level = 2;
			m_bc7f_flags = -1;
			m_bc7_exact_opaque_alpha = false;
			m_bc1_flags = 1;
			m_bc6h_num_diff_endpoint_modes = 2;
			m_bc6h_max_2subset_pats = 1;
			m_bc6h_hq_ls = true;
			m_bc6h_brute_force_weight4 = false;
			m_srgb_hint = cDDSSRGBHint_FollowComp;
			m_astc_rt = false;
			m_astc_rt_bc7f_flags = 0;
			m_etc2_high_quality = true;
			m_eac_high_quality = true;
			m_full_etc2 = true;
			m_astc_hdr_4x4_rt = false;
			m_astc_hdr_rt_ls_passes = 2;
			m_astc_hdr_rt_log_bias = 1.0f;
			m_astc_hdr_rt_weights[0] = 2.0f; m_astc_hdr_rt_weights[1] = 3.0f; m_astc_hdr_rt_weights[2] = 1.0f;
			m_astc_hdr_rt_refine_weights = true;
			m_astc_hdr_rt_full_submode_search = false;
		}
	};

	// Checks the params' knob ranges (format-independent). Returns false and sets error_msg on a bad value.
	bool validate_dds_export_params(const dds_export_params& params, std::string& error_msg);

	// Resolves the header sRGB flag build_dds() will use for params: false for HDR formats and formats without an sRGB variant.
	bool dds_export_resolve_srgb(const basis_compressor& comp, const dds_export_params& params);

	// True for the block compressed formats (bc1-bc7, bc6h); false for the uncompressed ones.
	bool dds_output_format_is_block_compressed(dds_output_format fmt);

	// Bytes per 4x4 block (block compressed) or per pixel (uncompressed); 0 for invalid formats.
	uint32_t dds_output_format_bytes(dds_output_format fmt);

	// A texture packed to one output format, before any container is written: what every container writer consumes, so the
	// payload is identical across containers.
	struct packed_texture
	{
		dds_output_format m_format = cDDSFmtInvalid;

		uint32_t m_width = 0, m_height = 0;		// level 0 dimensions in pixels
		uint32_t m_levels = 0;					// mip levels
		uint32_t m_layers = 0;					// array layers (cubemaps: number of cubes)
		uint32_t m_faces = 0;					// 1, or 6 for cubemaps / cubemap arrays

		bool m_srgb = false;					// resolved header label: sRGB variant (false for HDR formats and formats without one)

		// HDR metadata (HDR formats only; containers that can record it write it, e.g. KTX2's KTXmapRange and LDR upconversion keys).
		bool m_hdr = false;
		float m_hdr_image_scale = 1.0f;			// the data was scaled by 1/m_hdr_image_scale to fit half float (compressor's get_hdr_image_scale())
		bool m_upconverted_ldr = false;			// some LDR inputs were upconverted to HDR
		float m_ldr_upconversion_nit_multiplier = 1.0f;
		bool m_ldr_upconversion_srgb_to_linear = true;
		bool m_rec2020 = false;					// ASTC HDR 6x6 encoded with BT.2020 primaries (-rec_2020): KTX2 DFD colorPrimaries BT2020

		// ASTC LDR: the raw value of basis_compressor's "DeblockFilterID" KTX2 key (e.g. "1\0"), present when its encoder encoded for a
		// deblocking filter (basisu_comp.cpp: m_scd_will_postfilter). Empty = no key. The KTX2 writer copies it, as basisu's own files have it.
		uint8_vec m_deblock_filter_id;

		// Any source image has alpha: basis_compressor::get_any_source_image_has_alpha(), the same notion basisu uses. The KTX2 writer marks
		// ASTC LDR files with alpha as RGBA in the DFD (channel id 3, non-standard), as basisu does (see build_ktx2_dfd() in basisu_tex_pack_containers.cpp).
		bool m_has_alpha = false;

		// One payload per subresource, indexed by get_index(). Block formats: the level's blocks in raster order. Uncompressed:
		// tightly packed rows (width * bytes per pixel, no row padding; a container that needs padding adds it).
		basisu::vector<uint8_vec> m_subresources;

		uint32_t get_index(uint32_t layer, uint32_t face, uint32_t level) const { return (layer * m_faces + face) * m_levels + level; }
		uint32_t get_level_width(uint32_t level) const { return maximum<uint32_t>(1, m_width >> level); }
		uint32_t get_level_height(uint32_t level) const { return maximum<uint32_t>(1, m_height >> level); }
		bool is_cubemap() const { return m_faces == 6; }
	};

	// Packs comp's prepared slices (after a successful process_source_images()) into tex, with the same encoders, settings,
	// checks and messages as build_dds(). pContainer_name only labels the status/debug messages. Returns false and sets
	// error_msg on failure.
	// Threading: when comp.get_params().m_multithreading is true and m_pJob_pool is non-null, block-compressed formats
	// (except PVRTC1) dispatch row bands onto m_pJob_pool (byte-identical to serial). The caller must keep m_pJob_pool
	// alive for the duration of the call, must not invoke pack_texture() from inside a worker of that same pool, and
	// must not share one job_pool across concurrent pack_texture() calls (use one pool per thread or m_multithreading = false).
	bool pack_texture(packed_texture& tex, const basis_compressor& comp, const dds_export_params& params, std::string& error_msg,
		const char* pContainer_name = "DDS");

	// ASTC LDR (not -astc_rt): lifts the blocks from a basis_compressor that ran process() in ASTC LDR mode (cASTC_LDR_WxH matching
	// params.m_format) with m_create_ktx2_file and no supercompression (KTX2_SS_NONE): parses comp.get_output_ktx2_file() into tex,
	// the header label following params.m_srgb_hint like pack_texture(). Returns false and sets error_msg on failure.
	bool pack_texture_from_comp_ktx2(packed_texture& tex, const basis_compressor& comp, const dds_export_params& params, std::string& error_msg);

	// Maps each subresource of tex (packed from comp by pack_texture() / pack_texture_from_comp_ktx2()) to the index of the prepared slice it
	// was packed from: slice_map[tex.get_index(layer, face, level)] indexes comp.get_slice_images() / get_slice_images_hdr() /
	// get_slice_descs(). Fails (with error_msg) if they don't line up.
	bool get_packed_slice_map(const packed_texture& tex, const basis_compressor& comp, basisu::vector<int>& slice_map, std::string& error_msg);

	// Decodes one subresource of tex with the library's decoders (gpu_image::unpack()/unpack_hdr(), the transcoder's BC2 unpacker, and
	// plain bit unpacking for the uncompressed formats). LDR formats fill ldr_img (RGBA8; channels a format doesn't store are 0, alpha 255),
	// HDR formats fill hdr_img (alpha 1.0 where not stored). The images are the level's exact size. astc_srgb_profile: the ASTC LDR decode
	// profile; pass the one the encoder used, not the header label. Returns false (with error_msg) on a size mismatch or undecodable blocks.
	bool unpack_packed_subresource(const packed_texture& tex, uint32_t layer, uint32_t face, uint32_t level, bool astc_srgb_profile,
		image& ldr_img, imagef& hdr_img, std::string& error_msg);

	// Writes a DX10 .dds file from a packed texture (what build_dds() does after packing).
	bool write_dds_from_packed(uint8_vec& dds_data, const packed_texture& tex, std::string& error_msg);

	// Builds an in-memory DX10 .dds file from the prepared slices of comp (which must have had a successful
	// process_source_images() call) into dds_data (which is resize(0)'d first, then appended to). The caller
	// is responsible for writing dds_data out (or using it however it likes). Picks the UNORM vs sRGB DXGI
	// variant from comp's transfer function flag. LDR formats need comp's LDR slices and bc6h its HDR slices
	// (see dds_output_format_is_hdr()); a mismatch fails. On failure returns false and sets error_msg. On success,
	// the optional out_* values report the texture's dimensions/structure (for a caller summary).
	// Follows the same m_pJob_pool lifetime, exclusive-use, and non-nesting contract as pack_texture().
	bool build_dds(uint8_vec& dds_data, const basis_compressor& comp, const dds_export_params& params,
		std::string& error_msg,
		uint32_t* pOut_width = nullptr, uint32_t* pOut_height = nullptr,
		uint32_t* pOut_levels = nullptr, uint32_t* pOut_layers = nullptr, uint32_t* pOut_faces = nullptr);

} // namespace basisu
