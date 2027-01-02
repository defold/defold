// basisu_tex_pack_containers.cpp
// Copyright (C) 2019-2026 Binomial LLC. All Rights Reserved.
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
#include "basisu_tex_pack_containers.h"
#include "basisu_gpu_texture.h"
#include "../transcoder/basisu_transcoder.h"		// BASISD_SUPPORT_KTX2_ZSTD

#if BASISD_SUPPORT_KTX2_ZSTD
	#if defined(BASISU_ZSTD_HEADER)
		#include BASISU_ZSTD_HEADER
	#elif BASISD_USE_EXTERNAL_ZSTD
		#include <zstd.h>
	#else
		#include "../zstd/zstd.h"
	#endif
	#if !defined(ZSTD_VERSION_NUMBER) || (ZSTD_VERSION_NUMBER < 10400)
		#error "Basis Universal requires Zstd 1.4.0 or later (ZSTD_VERSION_NUMBER >= 10400)"
	#endif
#endif

#include <algorithm>

namespace basisu
{
	// GL / GLES enums (values from the Khronos GL and GLES headers and extension specs).
	enum
	{
		// Types
		GLPK_UNSIGNED_BYTE = 0x1401,
		GLPK_UNSIGNED_SHORT_5_6_5 = 0x8363,
		GLPK_UNSIGNED_SHORT_4_4_4_4 = 0x8033,
		GLPK_UNSIGNED_SHORT_4_4_4_4_REV = 0x8365,
		GLPK_UNSIGNED_SHORT_1_5_5_5_REV = 0x8366,
		GLPK_HALF_FLOAT = 0x140B,
		GLPK_FLOAT = 0x1406,
		GLPK_UNSIGNED_INT_5_9_9_9_REV = 0x8C3E,
		GLPK_RGBA16F = 0x881A,
		GLPK_RGB16F = 0x881B,
		GLPK_RGBA32F = 0x8814,
		GLPK_RGB32F = 0x8815,
		GLPK_RGB9_E5 = 0x8C3D,

		// Formats / base internal formats
		GLPK_RED = 0x1903,
		GLPK_RGB = 0x1907,
		GLPK_RGBA = 0x1908,
		GLPK_RG = 0x8227,
		GLPK_BGRA = 0x80E1,

		// Sized uncompressed internal formats
		GLPK_R8 = 0x8229,
		GLPK_RG8 = 0x822B,
		GLPK_RGB565 = 0x8D62,
		GLPK_RGB5_A1 = 0x8057,
		GLPK_RGBA4 = 0x8056,
		GLPK_RGBA8 = 0x8058,
		GLPK_SRGB8_ALPHA8 = 0x8C43,

		// Compressed internal formats
		GLPK_COMPRESSED_RGB_S3TC_DXT1 = 0x83F0,
		GLPK_COMPRESSED_SRGB_S3TC_DXT1 = 0x8C4C,
		GLPK_COMPRESSED_RGBA_S3TC_DXT3 = 0x83F2,
		GLPK_COMPRESSED_SRGB_ALPHA_S3TC_DXT3 = 0x8C4E,
		GLPK_COMPRESSED_RGBA_S3TC_DXT5 = 0x83F3,
		GLPK_COMPRESSED_SRGB_ALPHA_S3TC_DXT5 = 0x8C4F,
		GLPK_COMPRESSED_RED_RGTC1 = 0x8DBB,
		GLPK_COMPRESSED_RG_RGTC2 = 0x8DBD,
		GLPK_COMPRESSED_RGBA_BPTC_UNORM = 0x8E8C,
		GLPK_COMPRESSED_SRGB_ALPHA_BPTC_UNORM = 0x8E8D,
		GLPK_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT = 0x8E8F
	};

	struct ktx1_format_row
	{
		dds_output_format m_fmt;
		uint32_t m_gl_type, m_gl_type_size, m_gl_format;
		uint32_t m_internal_unorm, m_internal_srgb;		// m_internal_srgb is 0 when there's no sRGB variant
		uint32_t m_base_internal;
	};

	// Uncompressed BGRA layouts use glFormat GL_BGRA with the RGBA base internal format (GL has no BGRA internal format). The packed
	// 16-bit types match the DXGI layouts bit for bit: B5G6R5 = GL_RGB/5_6_5, B5G5R5A1 = GL_BGRA/1_5_5_5_REV, B4G4R4A4 = GL_BGRA/4_4_4_4_REV.
	static const ktx1_format_row g_ktx1_formats[] =
	{
		// fmt              glType                           size  glFormat     internal (UNORM)                      internal (sRGB)                             base
		{ cDDSFmtBC1,       0,                               1,    0,           GLPK_COMPRESSED_RGB_S3TC_DXT1,         GLPK_COMPRESSED_SRGB_S3TC_DXT1,             GLPK_RGB },
		{ cDDSFmtBC2,       0,                               1,    0,           GLPK_COMPRESSED_RGBA_S3TC_DXT3,        GLPK_COMPRESSED_SRGB_ALPHA_S3TC_DXT3,       GLPK_RGBA },
		{ cDDSFmtBC3,       0,                               1,    0,           GLPK_COMPRESSED_RGBA_S3TC_DXT5,        GLPK_COMPRESSED_SRGB_ALPHA_S3TC_DXT5,       GLPK_RGBA },
		{ cDDSFmtBC4,       0,                               1,    0,           GLPK_COMPRESSED_RED_RGTC1,             0,                                          GLPK_RED },
		{ cDDSFmtBC5,       0,                               1,    0,           GLPK_COMPRESSED_RG_RGTC2,              0,                                          GLPK_RG },
		{ cDDSFmtBC7,       0,                               1,    0,           GLPK_COMPRESSED_RGBA_BPTC_UNORM,       GLPK_COMPRESSED_SRGB_ALPHA_BPTC_UNORM,      GLPK_RGBA },
		{ cDDSFmtA8R8G8B8,  GLPK_UNSIGNED_BYTE,              1,    GLPK_BGRA,   GLPK_RGBA8,                            GLPK_SRGB8_ALPHA8,                          GLPK_RGBA },
		{ cDDSFmtA8B8G8R8,  GLPK_UNSIGNED_BYTE,              1,    GLPK_RGBA,   GLPK_RGBA8,                            GLPK_SRGB8_ALPHA8,                          GLPK_RGBA },
		{ cDDSFmtR8,        GLPK_UNSIGNED_BYTE,              1,    GLPK_RED,    GLPK_R8,                               0,                                          GLPK_RED },
		{ cDDSFmtR8G8,      GLPK_UNSIGNED_BYTE,              1,    GLPK_RG,     GLPK_RG8,                              0,                                          GLPK_RG },
		{ cDDSFmtR5G6B5,    GLPK_UNSIGNED_SHORT_5_6_5,       2,    GLPK_RGB,    GLPK_RGB565,                           0,                                          GLPK_RGB },
		{ cDDSFmtA1R5G5B5,  GLPK_UNSIGNED_SHORT_1_5_5_5_REV, 2,    GLPK_BGRA,   GLPK_RGB5_A1,                          0,                                          GLPK_RGBA },
		{ cDDSFmtA4R4G4B4,  GLPK_UNSIGNED_SHORT_4_4_4_4_REV, 2,    GLPK_BGRA,   GLPK_RGBA4,                            0,                                          GLPK_RGBA },
		{ cDDSFmtBC6H,      0,                               1,    0,           GLPK_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT, 0,                                        GLPK_RGB },
		// ASTC LDR: GL_COMPRESSED_RGBA_ASTC_<WxH>_KHR / GL_COMPRESSED_SRGB8_ALPHA8_ASTC_<WxH>_KHR (KHR_texture_compression_astc_ldr).
		{ cDDSFmtASTC_4x4,   0, 1, 0, 0x93B0, 0x93D0, GLPK_RGBA },
		{ cDDSFmtASTC_5x4,   0, 1, 0, 0x93B1, 0x93D1, GLPK_RGBA },
		{ cDDSFmtASTC_5x5,   0, 1, 0, 0x93B2, 0x93D2, GLPK_RGBA },
		{ cDDSFmtASTC_6x5,   0, 1, 0, 0x93B3, 0x93D3, GLPK_RGBA },
		{ cDDSFmtASTC_6x6,   0, 1, 0, 0x93B4, 0x93D4, GLPK_RGBA },
		{ cDDSFmtASTC_8x5,   0, 1, 0, 0x93B5, 0x93D5, GLPK_RGBA },
		{ cDDSFmtASTC_8x6,   0, 1, 0, 0x93B6, 0x93D6, GLPK_RGBA },
		{ cDDSFmtASTC_8x8,   0, 1, 0, 0x93B7, 0x93D7, GLPK_RGBA },
		{ cDDSFmtASTC_10x5,  0, 1, 0, 0x93B8, 0x93D8, GLPK_RGBA },
		{ cDDSFmtASTC_10x6,  0, 1, 0, 0x93B9, 0x93D9, GLPK_RGBA },
		{ cDDSFmtASTC_10x8,  0, 1, 0, 0x93BA, 0x93DA, GLPK_RGBA },
		{ cDDSFmtASTC_10x10, 0, 1, 0, 0x93BB, 0x93DB, GLPK_RGBA },
		{ cDDSFmtASTC_12x10, 0, 1, 0, 0x93BC, 0x93DC, GLPK_RGBA },
		{ cDDSFmtASTC_12x12, 0, 1, 0, 0x93BD, 0x93DD, GLPK_RGBA },
		// ETC/EAC: GL_ETC1_RGB8_OES (no sRGB variant), GL_COMPRESSED_[S]RGB8_ETC2, GL_COMPRESSED_[S]RGB8_ALPHA8_ETC2_EAC,
		// GL_COMPRESSED_R11_EAC, GL_COMPRESSED_RG11_EAC.
		{ cDDSFmtETC1,      0, 1, 0, 0x8D64, 0,      GLPK_RGB },
		{ cDDSFmtETC2_RGB,  0, 1, 0, 0x9274, 0x9275, GLPK_RGB },
		{ cDDSFmtETC2_RGBA, 0, 1, 0, 0x9278, 0x9279, GLPK_RGBA },
		{ cDDSFmtEAC_R11,   0, 1, 0, 0x9270, 0,      GLPK_RED },
		{ cDDSFmtEAC_RG11,  0, 1, 0, 0x9272, 0,      GLPK_RG },
		// ASTC HDR: GL has no separate HDR enums; the RGBA ASTC enums carry HDR blocks too (KHR_texture_compression_astc_hdr).
		{ cDDSFmtASTC_HDR_4x4, 0, 1, 0, 0x93B0, 0, GLPK_RGBA },
		{ cDDSFmtASTC_HDR_6x6, 0, 1, 0, 0x93B4, 0, GLPK_RGBA },
		// Uncompressed HDR.
		{ cDDSFmtRGBA16F, GLPK_HALF_FLOAT,               2, GLPK_RGBA, GLPK_RGBA16F, 0, GLPK_RGBA },
		{ cDDSFmtRGB16F,  GLPK_HALF_FLOAT,               2, GLPK_RGB,  GLPK_RGB16F,  0, GLPK_RGB },
		{ cDDSFmtRGBA32F, GLPK_FLOAT,                    4, GLPK_RGBA, GLPK_RGBA32F, 0, GLPK_RGBA },
		{ cDDSFmtRGB32F,  GLPK_FLOAT,                    4, GLPK_RGB,  GLPK_RGB32F,  0, GLPK_RGB },
		{ cDDSFmtRGB9E5,  GLPK_UNSIGNED_INT_5_9_9_9_REV, 4, GLPK_RGB,  GLPK_RGB9_E5, 0, GLPK_RGB },
		// PVRTC1 4bpp: GL_COMPRESSED_RGB/RGBA_PVRTC_4BPPV1_IMG, sRGB: GL_COMPRESSED_SRGB/SRGB_ALPHA_PVRTC_4BPPV1_EXT.
		{ cDDSFmtPVRTC1_RGB,  0, 1, 0, 0x8C00, 0x8A55, GLPK_RGB },
		{ cDDSFmtPVRTC1_RGBA, 0, 1, 0, 0x8C02, 0x8A57, GLPK_RGBA },
		// 16-bit, portable GL/GLES forms (no _REV types, no GL_BGRA). B5G6R5 is written with R and B swapped (rearrange_packed_uncompressed_for_container()),
		// which is GL_RGB / 5_6_5 (R in the top bits); R4G4B4A4 is GL_RGBA / 4_4_4_4 (R in the top bits, A in the bottom) as-is.
		{ cDDSFmtB5G6R5,    GLPK_UNSIGNED_SHORT_5_6_5,       2,    GLPK_RGB,    GLPK_RGB565,                           0,                                          GLPK_RGB },
		{ cDDSFmtR4G4B4A4,  GLPK_UNSIGNED_SHORT_4_4_4_4,     2,    GLPK_RGBA,   GLPK_RGBA4,                            0,                                          GLPK_RGBA },
	};
	static_assert(std::size(g_ktx1_formats) == (size_t)cDDSFmtTotal, "g_ktx1_formats out of sync with dds_output_format");

	static const ktx1_format_row* find_ktx1_format(dds_output_format fmt)
	{
		for (const ktx1_format_row& r : g_ktx1_formats)
			if (r.m_fmt == fmt)
				return &r;
		return nullptr;
	}

	static bool validate_packed(const packed_texture& tex, std::string& error_msg)
	{
		if ((tex.m_format < 0) || (tex.m_format >= cDDSFmtTotal) || !tex.m_width || !tex.m_height || !tex.m_levels || !tex.m_layers ||
			((tex.m_faces != 1) && (tex.m_faces != 6)) || (tex.m_subresources.size() != (size_t)tex.m_layers * tex.m_faces * tex.m_levels))
		{
			error_msg = "invalid packed texture";
			return false;
		}
		return true;
	}

	bool write_ktx1_from_packed(uint8_vec& ktx_data, const packed_texture& tex, std::string& error_msg)
	{
		error_msg.clear();
		ktx_data.resize(0);

		if (!validate_packed(tex, error_msg))
			return false;

		const ktx1_format_row* pRow = find_ktx1_format(tex.m_format);
		if (!pRow)
		{
			error_msg = string_format("format %s can't be written to KTX1", get_dds_output_format_string(tex.m_format));
			return false;
		}

		ktx1_raw_format f;
		f.m_gl_type = pRow->m_gl_type;
		f.m_gl_type_size = pRow->m_gl_type_size;
		f.m_gl_format = pRow->m_gl_format;
		f.m_gl_internal_format = (tex.m_srgb && pRow->m_internal_srgb) ? pRow->m_internal_srgb : pRow->m_internal_unorm;
		f.m_gl_base_internal_format = pRow->m_base_internal;

		if (dds_output_format_is_block_compressed(tex.m_format))
		{
			dds_output_format_block_dims(tex.m_format, f.m_block_width, f.m_block_height);
			f.m_bytes_per_block = dds_output_format_bytes(tex.m_format);
			if (dds_output_format_is_pvrtc1(tex.m_format))
				f.m_min_blocks_x = f.m_min_blocks_y = 2;	// PVRTC1 images are at least 2x2 blocks
		}
		else
		{
			f.m_bytes_per_pixel = dds_output_format_bytes(tex.m_format);
		}

		// The payload, rearranged where KTX1 is written in another (portable) layout (B5G6R5; see rearrange_packed_uncompressed_for_container()).
		basisu::vector<uint8_vec> rearranged;
		const basisu::vector<uint8_vec>* pSubresources = &tex.m_subresources;
		if (packed_format_needs_rearrange(tex.m_format, cPackedContainerKTX1))
		{
			// The rearranged formats are whole 16-bit words per pixel.
			for (uint32_t i = 0; i < tex.m_subresources.size(); i++)
			{
				if (tex.m_subresources[i].size() & 1)
				{
					error_msg = string_format("%s subresource %u has an odd size (%zu bytes)", get_dds_output_format_string(tex.m_format), i, tex.m_subresources[i].size());
					return false;
				}
			}

			rearranged = tex.m_subresources;
			for (uint8_vec& s : rearranged)
				rearrange_packed_uncompressed_for_container(tex.m_format, cPackedContainerKTX1, s.data(), s.size());
			pSubresources = &rearranged;
		}

		if (!create_ktx_texture_file_raw(ktx_data, f, tex.m_width, tex.m_height, tex.m_layers, tex.is_cubemap(), tex.m_levels, *pSubresources))
		{
			error_msg = "create_ktx_texture_file_raw() failed (subresource sizes don't match the texture's dimensions)";
			return false;
		}

		return true;
	}

	bool write_ktx1_from_packed_legacy(uint8_vec& ktx_data, const packed_texture& tex, std::string& error_msg)
	{
		error_msg.clear();
		ktx_data.resize(0);

		if (!validate_packed(tex, error_msg))
			return false;

		texture_format tf = texture_format::cInvalidTextureFormat;
		switch (tex.m_format)
		{
		case cDDSFmtBC1: tf = texture_format::cBC1; break;
		case cDDSFmtBC2: tf = texture_format::cBC2; break;
		case cDDSFmtBC3: tf = texture_format::cBC3; break;
		case cDDSFmtBC4: tf = texture_format::cBC4; break;
		case cDDSFmtBC5: tf = texture_format::cBC5; break;
		case cDDSFmtBC7: tf = texture_format::cBC7; break;
		case cDDSFmtBC6H: tf = texture_format::cBC6HUnsigned; break;
		default:
			error_msg = string_format("the legacy KTX1 writer doesn't support format %s", get_dds_output_format_string(tex.m_format));
			return false;
		}

		// [layer * faces + face][level], as create_ktx_texture_file() takes them.
		basisu::vector<gpu_image_vec> images(tex.m_layers * tex.m_faces);
		for (uint32_t layer = 0; layer < tex.m_layers; layer++)
		{
			for (uint32_t face = 0; face < tex.m_faces; face++)
			{
				gpu_image_vec& levels = images[layer * tex.m_faces + face];
				levels.resize(tex.m_levels);
				for (uint32_t level = 0; level < tex.m_levels; level++)
				{
					levels[level].init(tf, tex.get_level_width(level), tex.get_level_height(level));
					const uint8_vec& src = tex.m_subresources[tex.get_index(layer, face, level)];
					if (src.size() != levels[level].get_size_in_bytes())
					{
						error_msg = "subresource size mismatch";
						return false;
					}
					memcpy(levels[level].get_ptr(), src.data(), src.size());
				}
			}
		}

		if (!create_ktx_texture_file(ktx_data, images, tex.is_cubemap(), tex.m_srgb))
		{
			error_msg = "create_ktx_texture_file() failed";
			return false;
		}

		return true;
	}

	//-----------------------------------------------------------------------------------
	// KTX2

	// One DFD sample: bit offset/length, KDF channel id, qualifier bits (0x80 float, 0x40 signed, 0x20 exponent, 0x10 linear), lower/upper.
	struct ktx2_dfd_sample
	{
		uint32_t m_bit_offset, m_bit_length, m_channel, m_qualifiers, m_lower, m_upper;
	};

	enum { cKTX2MaxSamples = 4 };

	struct ktx2_format_row
	{
		dds_output_format m_fmt;
		uint32_t m_vk_unorm, m_vk_srgb;			// m_vk_srgb 0 = no sRGB variant
		uint32_t m_type_size;
		uint32_t m_model;						// KHR_DF_MODEL_*
		uint32_t m_block_w, m_block_h;			// 1x1 for uncompressed
		uint32_t m_bytes_plane0;				// bytes per block / texel
		uint32_t m_num_samples;
		ktx2_dfd_sample m_samples[cKTX2MaxSamples];
	};

	// The DFDs match what KTX-Software (`ktx create --raw`, main a8099246) writes for each VkFormat, byte for byte (see
	// rtenc_scripts/ktx2_ref_dfds.py; its copy basis_universal_test/cli/gates/ktx2_ref_dfds.py also covers B5G6R5 and R4G4B4A4), except ASTC LDR with alpha (channel id 3, like basisu: see build_ktx2_dfd()). Channel ids: RGBSDA R=0 G=1 B=2 A=15; BC models COLOR/DATA=0, ALPHA=15, BC5 RED=0 GREEN=1.
	// With an sRGB label the alpha sample (channel 15) gets the LINEAR qualifier.
	enum { KDF_MODEL_RGBSDA = 1, KDF_MODEL_BC1A = 128, KDF_MODEL_BC2 = 129, KDF_MODEL_BC3 = 130, KDF_MODEL_BC4 = 131, KDF_MODEL_BC5 = 132,
		KDF_MODEL_BC6H = 133, KDF_MODEL_BC7 = 134, KDF_MODEL_ETC2 = 161, KDF_MODEL_ASTC = 162, KDF_MODEL_PVRTC = 164 };

	static const ktx2_format_row g_ktx2_formats[] =
	{
		{ cDDSFmtBC1,      131, 132, 1, KDF_MODEL_BC1A,   4, 4, 8,  1, { { 0, 64, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtBC2,      135, 136, 1, KDF_MODEL_BC2,    4, 4, 16, 2, { { 0, 64, 15, 0, 0, 0xFFFFFFFF }, { 64, 64, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtBC3,      137, 138, 1, KDF_MODEL_BC3,    4, 4, 16, 2, { { 0, 64, 15, 0, 0, 0xFFFFFFFF }, { 64, 64, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtBC4,      139, 0,   1, KDF_MODEL_BC4,    4, 4, 8,  1, { { 0, 64, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtBC5,      141, 0,   1, KDF_MODEL_BC5,    4, 4, 16, 2, { { 0, 64, 0, 0, 0, 0xFFFFFFFF }, { 64, 64, 1, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtBC7,      145, 146, 1, KDF_MODEL_BC7,    4, 4, 16, 1, { { 0, 128, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtBC6H,     143, 0,   1, KDF_MODEL_BC6H,   4, 4, 16, 1, { { 0, 128, 0, 0x80, 0, 0x3F800000 } } },
		{ cDDSFmtA8R8G8B8, 44,  50,  1, KDF_MODEL_RGBSDA, 1, 1, 4,  4, { { 0, 8, 2, 0, 0, 255 }, { 8, 8, 1, 0, 0, 255 }, { 16, 8, 0, 0, 0, 255 }, { 24, 8, 15, 0, 0, 255 } } },
		{ cDDSFmtA8B8G8R8, 37,  43,  1, KDF_MODEL_RGBSDA, 1, 1, 4,  4, { { 0, 8, 0, 0, 0, 255 }, { 8, 8, 1, 0, 0, 255 }, { 16, 8, 2, 0, 0, 255 }, { 24, 8, 15, 0, 0, 255 } } },
		{ cDDSFmtR8,       9,   0,   1, KDF_MODEL_RGBSDA, 1, 1, 1,  1, { { 0, 8, 0, 0, 0, 255 } } },
		{ cDDSFmtR8G8,     16,  0,   1, KDF_MODEL_RGBSDA, 1, 1, 2,  2, { { 0, 8, 0, 0, 0, 255 }, { 8, 8, 1, 0, 0, 255 } } },
		{ cDDSFmtR5G6B5,   4,   0,   2, KDF_MODEL_RGBSDA, 1, 1, 2,  3, { { 0, 5, 2, 0, 0, 31 }, { 5, 6, 1, 0, 0, 63 }, { 11, 5, 0, 0, 0, 31 } } },
		{ cDDSFmtA1R5G5B5, 8,   0,   2, KDF_MODEL_RGBSDA, 1, 1, 2,  4, { { 0, 5, 2, 0, 0, 31 }, { 5, 5, 1, 0, 0, 31 }, { 10, 5, 0, 0, 0, 31 }, { 15, 1, 15, 0, 0, 1 } } },
		// ASTC LDR: VK_FORMAT_ASTC_<WxH>_UNORM_BLOCK = 157 + 2i, _SRGB_BLOCK = 158 + 2i.
		{ cDDSFmtASTC_4x4,   157, 158, 1, KDF_MODEL_ASTC, 4, 4, 16, 1, { { 0, 128, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtASTC_5x4,   159, 160, 1, KDF_MODEL_ASTC, 5, 4, 16, 1, { { 0, 128, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtASTC_5x5,   161, 162, 1, KDF_MODEL_ASTC, 5, 5, 16, 1, { { 0, 128, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtASTC_6x5,   163, 164, 1, KDF_MODEL_ASTC, 6, 5, 16, 1, { { 0, 128, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtASTC_6x6,   165, 166, 1, KDF_MODEL_ASTC, 6, 6, 16, 1, { { 0, 128, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtASTC_8x5,   167, 168, 1, KDF_MODEL_ASTC, 8, 5, 16, 1, { { 0, 128, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtASTC_8x6,   169, 170, 1, KDF_MODEL_ASTC, 8, 6, 16, 1, { { 0, 128, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtASTC_8x8,   171, 172, 1, KDF_MODEL_ASTC, 8, 8, 16, 1, { { 0, 128, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtASTC_10x5,  173, 174, 1, KDF_MODEL_ASTC, 10, 5, 16, 1, { { 0, 128, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtASTC_10x6,  175, 176, 1, KDF_MODEL_ASTC, 10, 6, 16, 1, { { 0, 128, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtASTC_10x8,  177, 178, 1, KDF_MODEL_ASTC, 10, 8, 16, 1, { { 0, 128, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtASTC_10x10, 179, 180, 1, KDF_MODEL_ASTC, 10, 10, 16, 1, { { 0, 128, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtASTC_12x10, 181, 182, 1, KDF_MODEL_ASTC, 12, 10, 16, 1, { { 0, 128, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtASTC_12x12, 183, 184, 1, KDF_MODEL_ASTC, 12, 12, 16, 1, { { 0, 128, 0, 0, 0, 0xFFFFFFFF } } },
		// ETC/EAC (model ETC2 = 161): VK_FORMAT_ETC2_R8G8B8 (also for ETC1 data), ETC2_R8G8B8A8, EAC_R11, EAC_R11G11 (unsigned).
		{ cDDSFmtETC1,       147, 148, 1, KDF_MODEL_ETC2, 4, 4, 8,  1, { { 0, 64, 2, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtETC2_RGB,   147, 148, 1, KDF_MODEL_ETC2, 4, 4, 8,  1, { { 0, 64, 2, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtETC2_RGBA,  151, 152, 1, KDF_MODEL_ETC2, 4, 4, 16, 2, { { 0, 64, 15, 0, 0, 0xFFFFFFFF }, { 64, 64, 2, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtEAC_R11,    153, 0,   1, KDF_MODEL_ETC2, 4, 4, 8,  1, { { 0, 64, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtEAC_RG11,   155, 0,   1, KDF_MODEL_ETC2, 4, 4, 16, 2, { { 0, 64, 0, 0, 0, 0xFFFFFFFF }, { 64, 64, 1, 0, 0, 0xFFFFFFFF } } },
		// ASTC HDR: VK_FORMAT_ASTC_4x4/6x6_SFLOAT_BLOCK (EXT_texture_compression_astc_hdr).
		{ cDDSFmtASTC_HDR_4x4, 1000066000u, 0, 1, KDF_MODEL_ASTC, 4, 4, 16, 1, { { 0, 128, 0, 0xC0, 0xBF800000, 0x3F800000 } } },
		{ cDDSFmtASTC_HDR_6x6, 1000066004u, 0, 1, KDF_MODEL_ASTC, 6, 6, 16, 1, { { 0, 128, 0, 0xC0, 0xBF800000, 0x3F800000 } } },
		// Half / float: VK_FORMAT_R16G16B16A16_SFLOAT 97, R16G16B16_SFLOAT 90, R32G32B32A32_SFLOAT 109, R32G32B32_SFLOAT 106.
		{ cDDSFmtRGBA16F, 97,  0, 2, KDF_MODEL_RGBSDA, 1, 1, 8,  4, { { 0, 16, 0, 0xC0, 0xBF800000, 0x3F800000 }, { 16, 16, 1, 0xC0, 0xBF800000, 0x3F800000 }, { 32, 16, 2, 0xC0, 0xBF800000, 0x3F800000 }, { 48, 16, 15, 0xC0, 0xBF800000, 0x3F800000 } } },
		{ cDDSFmtRGB16F,  90,  0, 2, KDF_MODEL_RGBSDA, 1, 1, 6,  3, { { 0, 16, 0, 0xC0, 0xBF800000, 0x3F800000 }, { 16, 16, 1, 0xC0, 0xBF800000, 0x3F800000 }, { 32, 16, 2, 0xC0, 0xBF800000, 0x3F800000 } } },
		{ cDDSFmtRGBA32F, 109, 0, 4, KDF_MODEL_RGBSDA, 1, 1, 16, 4, { { 0, 32, 0, 0xC0, 0xBF800000, 0x3F800000 }, { 32, 32, 1, 0xC0, 0xBF800000, 0x3F800000 }, { 64, 32, 2, 0xC0, 0xBF800000, 0x3F800000 }, { 96, 32, 15, 0xC0, 0xBF800000, 0x3F800000 } } },
		// PVRTC1 4bpp: VK_FORMAT_PVRTC1_4BPP_UNORM/SRGB_BLOCK_IMG (one vkFormat for RGB and RGBA), model PVRTC (164).
		{ cDDSFmtPVRTC1_RGB,  1000054001u, 1000054005u, 1, KDF_MODEL_PVRTC, 4, 4, 8, 1, { { 0, 64, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtPVRTC1_RGBA, 1000054001u, 1000054005u, 1, KDF_MODEL_PVRTC, 4, 4, 8, 1, { { 0, 64, 0, 0, 0, 0xFFFFFFFF } } },
		{ cDDSFmtRGB32F,  106, 0, 4, KDF_MODEL_RGBSDA, 1, 1, 12, 3, { { 0, 32, 0, 0xC0, 0xBF800000, 0x3F800000 }, { 32, 32, 1, 0xC0, 0xBF800000, 0x3F800000 }, { 64, 32, 2, 0xC0, 0xBF800000, 0x3F800000 } } },
		// 16-bit packed, as-is: VK_FORMAT_B5G6R5_UNORM_PACK16 (5): R bits 0..4, G 5..10, B 11..15; VK_FORMAT_R4G4B4A4_UNORM_PACK16 (2): A bits 0..3,
		// B 4..7, G 8..11, R 12..15. Samples in bit-offset order, sampleUpper = 2^bits - 1 (UNORM), typeSize 2 (the packed word), as for R5G6B5 above.
		{ cDDSFmtB5G6R5,   5,   0,   2, KDF_MODEL_RGBSDA, 1, 1, 2,  3, { { 0, 5, 0, 0, 0, 31 }, { 5, 6, 1, 0, 0, 63 }, { 11, 5, 2, 0, 0, 31 } } },
		{ cDDSFmtR4G4B4A4, 2,   0,   2, KDF_MODEL_RGBSDA, 1, 1, 2,  4, { { 0, 4, 15, 0, 0, 15 }, { 4, 4, 2, 0, 0, 15 }, { 8, 4, 1, 0, 0, 15 }, { 12, 4, 0, 0, 0, 15 } } },
	};
	static_assert(std::size(g_ktx2_formats) == (size_t)cDDSFmtTotal - 2, "g_ktx2_formats out of sync with dds_output_format (all except A4R4G4B4 and RGB9E5)");

	static const ktx2_format_row* find_ktx2_format(dds_output_format fmt)
	{
		for (const ktx2_format_row& r : g_ktx2_formats)
			if (r.m_fmt == fmt)
				return &r;
		return nullptr;
	}

	bool ktx2_supports_format(dds_output_format fmt)
	{
		return find_ktx2_format(fmt) != nullptr;
	}

	static void append_u32_le(uint8_vec& v, uint32_t x)
	{
		for (uint32_t i = 0; i < 4; i++)
			v.push_back((uint8_t)(x >> (i * 8)));
	}

	static void append_u64_le(uint8_vec& v, uint64_t x)
	{
		for (uint32_t i = 0; i < 8; i++)
			v.push_back((uint8_t)(x >> (i * 8)));
	}

	static void put_u64_le(uint8_vec& v, size_t ofs, uint64_t x)
	{
		for (uint32_t i = 0; i < 8; i++)
			v[ofs + i] = (uint8_t)(x >> (i * 8));
	}

	static void build_ktx2_dfd(uint8_vec& dfd, const ktx2_format_row& f, bool srgb, bool rec2020, bool has_alpha)
	{
		// Known, deliberate deviation for ASTC LDR (DFD color model ASTC), matching basisu (basisu_comp.cpp, "Fix up the DFD channel(s)"):
		// the KTX2 spec requires channelId KHR_DF_CHANNEL_ASTC_DATA (0), but when any source image has alpha we write 3
		// (KTX2_DF_CHANNEL_UASTC_RGBA), because the transcoder reads this channel id to know the file has alpha (ASTC itself has no RGB/RGBA
		// distinction), so e.g. BC5/EAC RG11 transcodes default to R,A. Without alpha we write the standard 0. `ktx validate` rejects the
		// files with alpha (error-6028/6101); accepted. Owner decision 2026-11-30 ("no new keys, for now we just write the DFD like basisu
		// does"). ASTC HDR is never marked (HDR has no alpha).
		const bool astc_ldr_rgba = has_alpha && (f.m_model == KDF_MODEL_ASTC) && dds_output_format_is_astc(f.m_fmt) && !dds_output_format_is_astc_hdr(f.m_fmt);

		const uint32_t block_size = 24 + 16 * f.m_num_samples;
		append_u32_le(dfd, 4 + block_size);							// dfdTotalSize
		append_u32_le(dfd, 0);										// vendorId 0 (KHR), descriptorType 0 (basic)
		append_u32_le(dfd, 2 | (block_size << 16));					// versionNumber 2, descriptorBlockSize
		const uint32_t transfer = srgb ? 2 : 1;						// KHR_DF_TRANSFER_SRGB / LINEAR
		const uint32_t primaries = rec2020 ? 4 : 1;					// KHR_DF_PRIMARIES_BT2020 / BT709
		append_u32_le(dfd, f.m_model | (primaries << 8) | (transfer << 16));	// colorModel, colorPrimaries, transferFunction, flags 0
		append_u32_le(dfd, (f.m_block_w - 1) | ((f.m_block_h - 1) << 8));	// texelBlockDimension0..3
		append_u32_le(dfd, f.m_bytes_plane0);						// bytesPlane0..3
		append_u32_le(dfd, 0);										// bytesPlane4..7

		for (uint32_t i = 0; i < f.m_num_samples; i++)
		{
			const ktx2_dfd_sample& s = f.m_samples[i];
			uint32_t channel_and_qualifiers = s.m_channel | s.m_qualifiers;
			if (astc_ldr_rgba && (i == 0))
				channel_and_qualifiers = basist::KTX2_DF_CHANNEL_UASTC_RGBA | s.m_qualifiers;	// see above: 3 instead of 0
			if (srgb && (s.m_channel == 15))
				channel_and_qualifiers |= 0x10;						// KHR_DF_SAMPLE_DATATYPE_LINEAR: alpha isn't sRGB encoded
			append_u32_le(dfd, s.m_bit_offset | ((s.m_bit_length - 1) << 16) | (channel_and_qualifiers << 24));
			append_u32_le(dfd, 0);									// samplePosition0..3
			append_u32_le(dfd, s.m_lower);
			append_u32_le(dfd, s.m_upper);
		}
	}

	bool write_ktx2_from_packed(uint8_vec& ktx2_data, const packed_texture& tex, const ktx2_write_params& params, std::string& error_msg)
	{
		error_msg.clear();
		ktx2_data.resize(0);

		if (!validate_packed(tex, error_msg))
			return false;

		const ktx2_format_row* pRow = find_ktx2_format(tex.m_format);
		if (!pRow)
		{
			error_msg = string_format("format %s can't be written to KTX2 (use DDS or KTX1)", get_dds_output_format_string(tex.m_format));
			return false;
		}

#if !BASISD_SUPPORT_KTX2_ZSTD
		if (params.m_zstd)
		{
			error_msg = "this build has no Zstandard support (BASISD_SUPPORT_KTX2_ZSTD=0); use -ktx2_no_zstandard";
			return false;
		}
#endif
		if (params.m_zstd && ((params.m_zstd_level < 1) || (params.m_zstd_level > 22)))
		{
			error_msg = "Zstandard level must be 1-22";
			return false;
		}

		const bool srgb = tex.m_srgb && (pRow->m_vk_srgb != 0);

		// Level data: each level is its layers and faces in order, tightly packed.
		basisu::vector<uint8_vec> level_data(tex.m_levels);
		for (uint32_t level = 0; level < tex.m_levels; level++)
			for (uint32_t layer = 0; layer < tex.m_layers; layer++)
				for (uint32_t face = 0; face < tex.m_faces; face++)
					level_data[level].append(tex.m_subresources[tex.get_index(layer, face, level)]);

		basisu::vector<uint8_vec> stored_data(tex.m_levels);
		if (params.m_zstd)
		{
#if BASISD_SUPPORT_KTX2_ZSTD
			for (uint32_t level = 0; level < tex.m_levels; level++)
			{
				const uint8_vec& src = level_data[level];
				stored_data[level].resize(ZSTD_compressBound(src.size()));
				const size_t result = ZSTD_compress(stored_data[level].data(), stored_data[level].size(), src.data(), src.size(), params.m_zstd_level);
				if (ZSTD_isError(result))
				{
					error_msg = string_format("ZSTD_compress() failed: %s", ZSTD_getErrorName(result));
					return false;
				}
				stored_data[level].resize(result);
			}
#endif
		}
		else
		{
			stored_data = level_data;
		}

		// Key/value data, sorted by key (byte order), each entry padded to 4 bytes.
		struct kv { std::string m_key; uint8_vec m_value; };
		basisu::vector<kv> kvs;
		{
			kv w;
			w.m_key = "KTXwriter";
			w.m_value.append((const uint8_t*)params.m_writer.c_str(), params.m_writer.size() + 1);
			kvs.push_back(w);
		}
		if (params.m_y_flipped && !tex.is_cubemap())
		{
			kv o;
			o.m_key = "KTXorientation";
			o.m_value.append((const uint8_t*)"ru", 3);		// NUL terminated, as create_ktx2_file() writes it
			kvs.push_back(o);
		}
		if (tex.m_hdr)
		{
			kv m;
			m.m_key = "KTXmapRange";
			uint32_t scale_bits = 0;
			memcpy(&scale_bits, &tex.m_hdr_image_scale, sizeof(scale_bits));
			append_u32_le(m.m_value, scale_bits);
			append_u32_le(m.m_value, 0);			// offset 0.0f
			kvs.push_back(m);

			if (tex.m_upconverted_ldr)
			{
				const std::string mul = format_float_c_locale(tex.m_ldr_upconversion_nit_multiplier, false);	// "%f", always '.' (same bytes as basisu)
				kv u;
				u.m_key = "LDRUpconversionMultiplier";
				u.m_value.append((const uint8_t*)mul.c_str(), mul.size() + 1);
				kvs.push_back(u);
				if (tex.m_ldr_upconversion_srgb_to_linear)
				{
					kv s;
					s.m_key = "LDRUpconversionSRGBToLinear";
					s.m_value.append((const uint8_t*)"1", 2);
					kvs.push_back(s);
				}
			}
		}
		if (tex.m_deblock_filter_id.size())
		{
			kv k;
			k.m_key = BASISU_DEBLOCK_FILTER_ID_NAME;		// "DeblockFilterID", as basisu writes it
			k.m_value = tex.m_deblock_filter_id;
			kvs.push_back(k);
		}

		basisu::sort(kvs.begin(), kvs.end(), [](const kv& a, const kv& b) { return a.m_key < b.m_key; });

		uint8_vec kvd;
		for (const kv& e : kvs)
		{
			append_u32_le(kvd, (uint32_t)(e.m_key.size() + 1 + e.m_value.size()));
			kvd.append((const uint8_t*)e.m_key.c_str(), e.m_key.size() + 1);
			kvd.append(e.m_value);
			while (kvd.size() & 3)
				kvd.push_back(0);
		}

		uint8_vec dfd;
		build_ktx2_dfd(dfd, *pRow, srgb, tex.m_rec2020, tex.m_has_alpha);

		// Header.
		static const uint8_t s_ktx2_id[12] = { 0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A };
		ktx2_data.append(s_ktx2_id, sizeof(s_ktx2_id));
		append_u32_le(ktx2_data, srgb ? pRow->m_vk_srgb : pRow->m_vk_unorm);	// vkFormat
		append_u32_le(ktx2_data, pRow->m_type_size);							// typeSize
		append_u32_le(ktx2_data, tex.m_width);									// pixelWidth
		append_u32_le(ktx2_data, tex.m_height);									// pixelHeight
		append_u32_le(ktx2_data, 0);											// pixelDepth
		append_u32_le(ktx2_data, (tex.m_layers > 1) ? tex.m_layers : 0);		// layerCount (0: not an array)
		append_u32_le(ktx2_data, tex.m_faces);									// faceCount
		append_u32_le(ktx2_data, tex.m_levels);									// levelCount
		append_u32_le(ktx2_data, params.m_zstd ? 2 : 0);						// supercompressionScheme (2 = Zstandard)

		const uint32_t index_ofs = (uint32_t)ktx2_data.size();
		const uint32_t level_index_ofs = index_ofs + 32;
		const uint32_t dfd_ofs = level_index_ofs + 24 * tex.m_levels;
		const uint32_t kvd_ofs = dfd_ofs + dfd.size_u32();

		append_u32_le(ktx2_data, dfd_ofs);					// dfdByteOffset
		append_u32_le(ktx2_data, dfd.size_u32());			// dfdByteLength
		append_u32_le(ktx2_data, kvd.size() ? kvd_ofs : 0);	// kvdByteOffset
		append_u32_le(ktx2_data, kvd.size_u32());			// kvdByteLength
		append_u64_le(ktx2_data, 0);						// sgdByteOffset
		append_u64_le(ktx2_data, 0);						// sgdByteLength

		// Level index, filled in below.
		for (uint32_t i = 0; i < tex.m_levels * 3; i++)
			append_u64_le(ktx2_data, 0);

		assert(ktx2_data.size() == dfd_ofs);
		ktx2_data.append(dfd);
		ktx2_data.append(kvd);

		// Level images, smallest mip first. Without supercompression each level starts on lcm(block/texel bytes, 4) (mipPadding).
		uint32_t align = 1;
		if (!params.m_zstd)
		{
			const uint32_t b = pRow->m_bytes_plane0;
			uint32_t a = b, c = 4;
			while (c) { const uint32_t t = a % c; a = c; c = t; }
			align = (b / a) * 4;					// lcm(b, 4)
		}

		for (int level = (int)tex.m_levels - 1; level >= 0; level--)
		{
			while (ktx2_data.size() % align)
				ktx2_data.push_back(0);

			const uint64_t ofs = ktx2_data.size();
			ktx2_data.append(stored_data[level]);

			const size_t entry = level_index_ofs + (size_t)level * 24;
			put_u64_le(ktx2_data, entry + 0, ofs);
			put_u64_le(ktx2_data, entry + 8, stored_data[level].size());
			put_u64_le(ktx2_data, entry + 16, level_data[level].size());
		}

		return true;
	}

	//-----------------------------------------------------------------------------------
	// .astc (one file per 2D image)

	std::string astc_file_name(const std::string& base, const packed_texture& tex, uint32_t layer, uint32_t face, uint32_t level)
	{
		// basisu -unpack's naming, without its "_unpacked_<fmt>" part (plan section 3.3).
		const uint32_t n = tex.m_layers * tex.m_faces;
		if (tex.m_levels > 1)
			return string_format("%s_level_%u_face_%u_layer_%04u.astc", base.c_str(), level, face, layer);
		if (n > 1)
			return string_format("%s_face_%u_layer_%04u.astc", base.c_str(), face, layer);
		return base + ".astc";
	}

	bool write_astc_files_from_packed(const packed_texture& tex, const std::string& base_path, basisu::vector<std::string>& written_files,
		std::string& error_msg)
	{
		error_msg.clear();
		written_files.resize(0);

		if (!validate_packed(tex, error_msg))
			return false;
		if (!dds_output_format_is_astc(tex.m_format))
		{
			error_msg = string_format("format %s can't be written to .astc (ASTC formats only)", get_dds_output_format_string(tex.m_format));
			return false;
		}

		uint32_t bw = 0, bh = 0;
		dds_output_format_block_dims(tex.m_format, bw, bh);

		for (uint32_t layer = 0; layer < tex.m_layers; layer++)
			for (uint32_t face = 0; face < tex.m_faces; face++)
				for (uint32_t level = 0; level < tex.m_levels; level++)
				{
					const uint32_t lw = tex.get_level_width(level), lh = tex.get_level_height(level);
					if ((lw > 0xFFFFFF) || (lh > 0xFFFFFF))
					{
						error_msg = ".astc dimensions are limited to 24 bits";
						return false;
					}
					const uint8_vec& blocks = tex.m_subresources[tex.get_index(layer, face, level)];
					if (blocks.size() != (size_t)((lw + bw - 1) / bw) * ((lh + bh - 1) / bh) * 16)
					{
						error_msg = "subresource size mismatch (internal error)";
						return false;
					}

					const std::string fn(astc_file_name(base_path, tex, layer, face, level));
					if (!write_astc_file(fn.c_str(), blocks.data(), bw, bh, lw, lh))
					{
						error_msg = string_format("failed writing \"%s\"", fn.c_str());
						return false;
					}
					written_files.push_back(fn);
				}

		return true;
	}

} // namespace basisu
