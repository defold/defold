// basisu_tex_unpack_readers.cpp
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
//
// basisu_unpack's container readers (see basisu_tex_unpack.h, texture_file_reader): DDS (DX9 and DX10), KTX1 (both byte orders), KTX2
// without Basis supercompression (none / Zstd / ZLIB), .astc and PVR v3, written from the containers' specifications (Microsoft's DDS
// documentation, the Khronos KTX 1 and KTX 2 specifications and Data Format Specification, ARM's .astc header description, Imagination's
// PVR v3 specification). Hardening rules: every header field is read byte by byte (never by struct cast), every size and offset is checked
// with 64-bit math against the file before use, nothing allocates from a header field alone, and corrupt data never asserts.
#include "basisu_tex_unpack.h"
#include "basisu_format_names.h"
#include "basisu_pvrtc1_4.h"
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

#ifndef MINIZ_HEADER_FILE_ONLY
#define MINIZ_HEADER_FILE_ONLY
#endif
#ifndef MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#endif
#include "basisu_miniz.h"

#include <stdlib.h>

namespace basisu
{
	// ---- Small helpers ---------------------------------------------------------------------------------------------------------------------------

	static inline uint32_t rd_le16(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
	static inline uint32_t rd_le24(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16); }
	static inline uint32_t rd_le32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
	static inline uint64_t rd_le64(const uint8_t* p) { return (uint64_t)rd_le32(p) | ((uint64_t)rd_le32(p + 4) << 32); }
	static inline uint32_t bswap32(uint32_t v) { return (v >> 24) | ((v >> 8) & 0xFF00) | ((v << 8) & 0xFF0000) | (v << 24); }
	// A 32-bit field in either byte order.
	static inline uint32_t rd32(const uint8_t* p, bool swap) { const uint32_t v = rd_le32(p); return swap ? bswap32(v) : v; }

	static inline float u32_to_float(uint32_t v) { float f; memcpy(&f, &v, sizeof(f)); return f; }

	static std::string fourcc_to_string(uint32_t v)
	{
		std::string s;
		for (uint32_t i = 0; i < 4; i++)
		{
			const char c = (char)((v >> (8 * i)) & 0xFF);
			if ((c < 32) || (c > 126))
				return std::string();
			s.push_back(c);
		}
		return s;
	}

	// Bytes per pixel / per block of an unpack format (plus layout).
	static uint32_t get_format_bytes(unpack_format fmt, const uncompressed_layout& layout)
	{
		return (fmt == unpack_format::cUncompressed) ? layout.m_bytes_per_pixel : get_unpack_format_info(fmt).m_bytes_per_block;
	}

	// One image's stored size: whole blocks (with the format's minimum grid), or uncompressed rows aligned to row_align bytes (1 = tight;
	// KTX1: 4). Fails when the pitch doesn't fit in 32 bits.
	static bool calc_image_size(unpack_format fmt, const uncompressed_layout& layout, uint32_t w, uint32_t h, uint32_t row_align, uint64_t& size, uint32_t& pitch)
	{
		const unpack_format_info& info = get_unpack_format_info(fmt);
		uint64_t row, rows;
		if (fmt == unpack_format::cUncompressed)
		{
			row = (uint64_t)w * layout.m_bytes_per_pixel;
			row = (row + row_align - 1) / row_align * row_align;
			rows = h;
		}
		else
		{
			const uint64_t bx = maximum<uint64_t>(((uint64_t)w + info.m_block_width - 1) / info.m_block_width, info.m_min_blocks);
			rows = maximum<uint64_t>(((uint64_t)h + info.m_block_height - 1) / info.m_block_height, info.m_min_blocks);
			row = bx * info.m_bytes_per_block;
		}
		if (row > UINT32_MAX)
			return false;
		pitch = (uint32_t)row;
		size = row * rows;
		return true;
	}

	// Full mip chain length (the bit length of the largest dimension): the same helper as ktx2_transcoder::init()'s KTX2 3.7 levelCount check.
	static uint32_t num_mips_for(uint32_t w, uint32_t h)
	{
		return get_max_mip_levels(w, h);
	}

	const char* get_texture_container_name(texture_container c)
	{
		switch (c)
		{
		case texture_container::cDDS: return "DDS";
		case texture_container::cKTX1: return "KTX1";
		case texture_container::cKTX2: return "KTX2";
		case texture_container::cASTC: return ".astc";
		case texture_container::cPVR: return "PVR";
		case texture_container::cBasis: return ".basis";
		default: break;
		}
		return "unknown";
	}

	static const uint8_t g_ktx1_id[12] = { 0xAB, 0x4B, 0x54, 0x58, 0x20, 0x31, 0x31, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A };
	static const uint8_t g_ktx2_id[12] = { 0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A };

	texture_container detect_texture_container(const void* pData, size_t data_size)
	{
		const uint8_t* p = static_cast<const uint8_t*>(pData);
		if (!p)
			return texture_container::cUnknown;
		if ((data_size >= 12) && !memcmp(p, g_ktx1_id, 12))
			return texture_container::cKTX1;
		if ((data_size >= 12) && !memcmp(p, g_ktx2_id, 12))
			return texture_container::cKTX2;
		if (data_size >= 4)
		{
			const uint32_t m = rd_le32(p);
			if (m == 0x20534444)							// "DDS "
				return texture_container::cDDS;
			if (m == 0x5CA1AB13)							// .astc
				return texture_container::cASTC;
			if ((m == 0x03525650) || (m == 0x50565203))		// PVR v3, either byte order
				return texture_container::cPVR;
		}
		// PVR v1/v2 ("PVR!" at offset 44 of their 52-byte header): reported as PVR so the reader can name it.
		if ((data_size >= 52) && (rd_le32(p + 44) == 0x21525650))
			return texture_container::cPVR;
		// .basis: signature 0x4273 ("sB") at offset 0, as basisu_file_header::m_sig.
		if ((data_size >= 2) && (rd_le16(p) == 0x4273))
			return texture_container::cBasis;
		return texture_container::cUnknown;
	}

	// ---- Format tables -----------------------------------------------------------------------------------------------------------------------------

	// A container code's meaning: a block format, or an uncompressed layout. srgb: the code is an sRGB variant. hint_srgb (DX9 DDS, which
	// can't say): the guess for color formats.
	struct format_map
	{
		uint32_t m_code;
		unpack_format m_fmt;
		uncompressed_format m_ufmt;		// cUncompressed only
		bool m_srgb;
		const char* m_pName;
	};

#define FM_B(code, fmt, srgb, name) { code, unpack_format::fmt, uncompressed_format::cTotal, srgb, name }
#define FM_U(code, ufmt, srgb, name) { code, unpack_format::cUncompressed, uncompressed_format::ufmt, srgb, name }

	// DXGI_FORMAT (DDS DX10). Typeless, integer, depth, video and the other formats aren't listed: they're rejected by name.
	static const format_map g_dxgi_formats[] =
	{
		FM_U(2,  cR32G32B32A32_SFLOAT, false, "R32G32B32A32_FLOAT"), FM_U(6,  cR32G32B32_SFLOAT, false, "R32G32B32_FLOAT"),
		FM_U(10, cR16G16B16A16_SFLOAT, false, "R16G16B16A16_FLOAT"), FM_U(11, cR16G16B16A16_UNORM, false, "R16G16B16A16_UNORM"),
		FM_U(13, cR16G16B16A16_SNORM, false, "R16G16B16A16_SNORM"), FM_U(16, cR32G32_SFLOAT, false, "R32G32_FLOAT"),
		FM_U(24, cA2B10G10R10_PACK32, false, "R10G10B10A2_UNORM"), FM_U(26, cB10G11R11_UFLOAT_PACK32, false, "R11G11B10_FLOAT"),
		FM_U(28, cR8G8B8A8_UNORM, false, "R8G8B8A8_UNORM"), FM_U(29, cR8G8B8A8_UNORM, true, "R8G8B8A8_UNORM_SRGB"),
		FM_U(31, cR8G8B8A8_SNORM, false, "R8G8B8A8_SNORM"), FM_U(34, cR16G16_SFLOAT, false, "R16G16_FLOAT"),
		FM_U(35, cR16G16_UNORM, false, "R16G16_UNORM"), FM_U(37, cR16G16_SNORM, false, "R16G16_SNORM"),
		FM_U(41, cR32_SFLOAT, false, "R32_FLOAT"), FM_U(49, cR8G8_UNORM, false, "R8G8_UNORM"), FM_U(51, cR8G8_SNORM, false, "R8G8_SNORM"),
		FM_U(54, cR16_SFLOAT, false, "R16_FLOAT"), FM_U(56, cR16_UNORM, false, "R16_UNORM"), FM_U(58, cR16_SNORM, false, "R16_SNORM"),
		FM_U(61, cR8_UNORM, false, "R8_UNORM"), FM_U(63, cR8_SNORM, false, "R8_SNORM"), FM_U(65, cA8_UNORM, false, "A8_UNORM"),
		FM_U(67, cE5B9G9R9_UFLOAT_PACK32, false, "R9G9B9E5_SHAREDEXP"),
		FM_B(71, cBC1, false, "BC1_UNORM"), FM_B(72, cBC1, true, "BC1_UNORM_SRGB"), FM_B(74, cBC2, false, "BC2_UNORM"), FM_B(75, cBC2, true, "BC2_UNORM_SRGB"),
		FM_B(77, cBC3, false, "BC3_UNORM"), FM_B(78, cBC3, true, "BC3_UNORM_SRGB"), FM_B(80, cBC4, false, "BC4_UNORM"), FM_B(81, cBC4_SNORM, false, "BC4_SNORM"),
		FM_B(83, cBC5, false, "BC5_UNORM"), FM_B(84, cBC5_SNORM, false, "BC5_SNORM"),
		FM_U(85, cR5G6B5_PACK16, false, "B5G6R5_UNORM"), FM_U(86, cA1R5G5B5_PACK16, false, "B5G5R5A1_UNORM"),
		FM_U(87, cB8G8R8A8_UNORM, false, "B8G8R8A8_UNORM"), FM_U(88, cB8G8R8X8_UNORM, false, "B8G8R8X8_UNORM"),
		FM_U(91, cB8G8R8A8_UNORM, true, "B8G8R8A8_UNORM_SRGB"), FM_U(93, cB8G8R8X8_UNORM, true, "B8G8R8X8_UNORM_SRGB"),
		FM_B(95, cBC6H_UF16, false, "BC6H_UF16"), FM_B(96, cBC6H_SF16, false, "BC6H_SF16"), FM_B(98, cBC7, false, "BC7_UNORM"), FM_B(99, cBC7, true, "BC7_UNORM_SRGB"),
		FM_U(115, cA4R4G4B4_PACK16, false, "B4G4R4A4_UNORM")
	};

	// DDS DX9 FourCCs, including the numeric D3DFMT codes stored as the FourCC.
	static const format_map g_dds_fourccs[] =
	{
		FM_B(0x31545844, cBC1, false, "DXT1"), FM_B(0x32545844, cBC2, false, "DXT2"), FM_B(0x33545844, cBC2, false, "DXT3"),
		FM_B(0x34545844, cBC3, false, "DXT4"), FM_B(0x35545844, cBC3, false, "DXT5"), FM_B(0x31495441, cBC4, false, "ATI1"),
		FM_B(0x55344342, cBC4, false, "BC4U"), FM_B(0x53344342, cBC4_SNORM, false, "BC4S"), FM_B(0x32495441, cBC5, false, "ATI2"),
		FM_B(0x55354342, cBC5, false, "BC5U"), FM_B(0x53354342, cBC5_SNORM, false, "BC5S"),
		FM_U(36, cR16G16B16A16_UNORM, false, "D3DFMT_A16B16G16R16"), FM_U(110, cR16G16B16A16_SNORM, false, "D3DFMT_Q16W16V16U16"),
		FM_U(111, cR16_SFLOAT, false, "D3DFMT_R16F"), FM_U(112, cR16G16_SFLOAT, false, "D3DFMT_G16R16F"),
		FM_U(113, cR16G16B16A16_SFLOAT, false, "D3DFMT_A16B16G16R16F"), FM_U(114, cR32_SFLOAT, false, "D3DFMT_R32F"),
		FM_U(115, cR32G32_SFLOAT, false, "D3DFMT_G32R32F"), FM_U(116, cR32G32B32A32_SFLOAT, false, "D3DFMT_A32B32G32R32F")
	};

	// DDS DX9 bit-mask layouts (DDPF_RGB / DDPF_LUMINANCE / DDPF_ALPHA). The alpha mask counts only with DDPF_ALPHAPIXELS (or DDPF_ALPHA).
	struct dds_mask_layout
	{
		uint32_t m_flags_kind;	// 0 RGB, 1 luminance, 2 alpha
		uint32_t m_bits, m_r, m_g, m_b, m_a;
		uncompressed_format m_ufmt;
		const char* m_pName;
		bool m_d3dx_reversed;	// read the opposite way to the masks (below)
	};

	static const dds_mask_layout g_dds_masks[] =
	{
		{ 0, 16, 0xF800, 0x07E0, 0x001F, 0, uncompressed_format::cR5G6B5_PACK16, "D3DFMT_R5G6B5", false },
		{ 0, 16, 0x7C00, 0x03E0, 0x001F, 0x8000, uncompressed_format::cA1R5G5B5_PACK16, "D3DFMT_A1R5G5B5", false },
		{ 0, 16, 0x7C00, 0x03E0, 0x001F, 0, uncompressed_format::cX1R5G5B5_PACK16, "D3DFMT_X1R5G5B5", false },
		{ 0, 16, 0x0F00, 0x00F0, 0x000F, 0xF000, uncompressed_format::cA4R4G4B4_PACK16, "D3DFMT_A4R4G4B4", false },
		{ 0, 16, 0x0F00, 0x00F0, 0x000F, 0, uncompressed_format::cX4R4G4B4_PACK16, "D3DFMT_X4R4G4B4", false },
		{ 0, 8, 0xE0, 0x1C, 0x03, 0, uncompressed_format::cR3G3B2_PACK8, "D3DFMT_R3G3B2", false },
		{ 0, 24, 0xFF0000, 0xFF00, 0xFF, 0, uncompressed_format::cB8G8R8_UNORM, "D3DFMT_R8G8B8", false },
		{ 0, 24, 0xFF, 0xFF00, 0xFF0000, 0, uncompressed_format::cR8G8B8_UNORM, "B8G8R8", false },
		{ 0, 32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000, uncompressed_format::cB8G8R8A8_UNORM, "D3DFMT_A8R8G8B8", false },
		{ 0, 32, 0xFF0000, 0xFF00, 0xFF, 0, uncompressed_format::cB8G8R8X8_UNORM, "D3DFMT_X8R8G8B8", false },
		{ 0, 32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000, uncompressed_format::cR8G8B8A8_UNORM, "D3DFMT_A8B8G8R8", false },
		{ 0, 32, 0xFF, 0xFF00, 0xFF0000, 0, uncompressed_format::cR8G8B8X8_UNORM, "D3DFMT_X8B8G8R8", false },
		// Workaround for legacy DX9-era files (owner decision, plan section 27): D3DX wrote the two 10:10:10:2 layouts with the R and B masks
		// swapped, and DirectXTex (texconv) still writes and reads both of them that way, so files in the wild mean the opposite of their
		// masks. These two mask sets are decoded as D3DX/DirectXTex intend (R from the field the B mask names), with a warning; every other mask
		// set is read literally. Prefer DX10 headers (DXGI_FORMAT_R10G10B10A2_UNORM), which are unambiguous.
		{ 0, 32, 0x3FF, 0xFFC00, 0x3FF00000, 0xC0000000, uncompressed_format::cA2R10G10B10_PACK32, "D3DFMT_A2B10G10R10 masks, D3DX reversed", true },
		{ 0, 32, 0x3FF00000, 0xFFC00, 0x3FF, 0xC0000000, uncompressed_format::cA2B10G10R10_PACK32, "D3DFMT_A2R10G10B10 masks, D3DX reversed", true },
		{ 0, 32, 0xFFFF, 0xFFFF0000, 0, 0, uncompressed_format::cR16G16_UNORM, "D3DFMT_G16R16", false },
		{ 1, 8, 0xFF, 0, 0, 0, uncompressed_format::cL8_UNORM, "D3DFMT_L8", false },
		{ 1, 16, 0xFF, 0, 0, 0xFF00, uncompressed_format::cL8A8_UNORM, "D3DFMT_A8L8", false },
		{ 1, 16, 0xFFFF, 0, 0, 0, uncompressed_format::cL16_UNORM, "D3DFMT_L16", false },
		{ 2, 8, 0, 0, 0, 0xFF, uncompressed_format::cA8_UNORM, "D3DFMT_A8", false }
	};

	// KTX1 compressed glInternalFormats.
	static const format_map g_gl_compressed[] =
	{
		FM_B(0x83F0, cBC1_RGB, false, "COMPRESSED_RGB_S3TC_DXT1"), FM_B(0x8C4C, cBC1_RGB, true, "COMPRESSED_SRGB_S3TC_DXT1"),
		FM_B(0x83F1, cBC1, false, "COMPRESSED_RGBA_S3TC_DXT1"), FM_B(0x8C4D, cBC1, true, "COMPRESSED_SRGB_ALPHA_S3TC_DXT1"),
		FM_B(0x83F2, cBC2, false, "COMPRESSED_RGBA_S3TC_DXT3"), FM_B(0x8C4E, cBC2, true, "COMPRESSED_SRGB_ALPHA_S3TC_DXT3"),
		FM_B(0x83F3, cBC3, false, "COMPRESSED_RGBA_S3TC_DXT5"), FM_B(0x8C4F, cBC3, true, "COMPRESSED_SRGB_ALPHA_S3TC_DXT5"),
		FM_B(0x8DBB, cBC4, false, "COMPRESSED_RED_RGTC1"), FM_B(0x8DBC, cBC4_SNORM, false, "COMPRESSED_SIGNED_RED_RGTC1"),
		FM_B(0x8DBD, cBC5, false, "COMPRESSED_RG_RGTC2"), FM_B(0x8DBE, cBC5_SNORM, false, "COMPRESSED_SIGNED_RG_RGTC2"),
		FM_B(0x8E8C, cBC7, false, "COMPRESSED_RGBA_BPTC_UNORM"), FM_B(0x8E8D, cBC7, true, "COMPRESSED_SRGB_ALPHA_BPTC_UNORM"),
		FM_B(0x8E8E, cBC6H_SF16, false, "COMPRESSED_RGB_BPTC_SIGNED_FLOAT"), FM_B(0x8E8F, cBC6H_UF16, false, "COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT"),
		FM_B(0x8D64, cETC1, false, "ETC1_RGB8_OES"), FM_B(0x9274, cETC2_RGB, false, "COMPRESSED_RGB8_ETC2"), FM_B(0x9275, cETC2_RGB, true, "COMPRESSED_SRGB8_ETC2"),
		FM_B(0x9276, cETC2_RGB_A1, false, "COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2"), FM_B(0x9277, cETC2_RGB_A1, true, "COMPRESSED_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2"),
		FM_B(0x9278, cETC2_RGBA, false, "COMPRESSED_RGBA8_ETC2_EAC"), FM_B(0x9279, cETC2_RGBA, true, "COMPRESSED_SRGB8_ALPHA8_ETC2_EAC"),
		FM_B(0x9270, cEAC_R11, false, "COMPRESSED_R11_EAC"), FM_B(0x9271, cEAC_R11_SNORM, false, "COMPRESSED_SIGNED_R11_EAC"),
		FM_B(0x9272, cEAC_RG11, false, "COMPRESSED_RG11_EAC"), FM_B(0x9273, cEAC_RG11_SNORM, false, "COMPRESSED_SIGNED_RG11_EAC"),
		FM_B(0x8C00, cPVRTC1_4_RGB, false, "COMPRESSED_RGB_PVRTC_4BPPV1_IMG"), FM_B(0x8C02, cPVRTC1_4_RGBA, false, "COMPRESSED_RGBA_PVRTC_4BPPV1_IMG"),
		FM_B(0x8A55, cPVRTC1_4_RGB, true, "COMPRESSED_SRGB_PVRTC_4BPPV1_EXT"), FM_B(0x8A57, cPVRTC1_4_RGBA, true, "COMPRESSED_SRGB_ALPHA_PVRTC_4BPPV1_EXT"),
		FM_B(0x8C01, cPVRTC1_2_RGB, false, "COMPRESSED_RGB_PVRTC_2BPPV1_IMG"), FM_B(0x8C03, cPVRTC1_2_RGBA, false, "COMPRESSED_RGBA_PVRTC_2BPPV1_IMG"),
		FM_B(0x8A54, cPVRTC1_2_RGB, true, "COMPRESSED_SRGB_PVRTC_2BPPV1_EXT"), FM_B(0x8A56, cPVRTC1_2_RGBA, true, "COMPRESSED_SRGB_ALPHA_PVRTC_2BPPV1_EXT"),
		FM_B(0x9138, cPVRTC2_4_RGBA, false, "COMPRESSED_RGBA_PVRTC_4BPPV2_IMG"), FM_B(0x93F1, cPVRTC2_4_RGBA, true, "COMPRESSED_SRGB_ALPHA_PVRTC_4BPPV2_IMG"),
		FM_B(0x8C92, cATC_RGB, false, "ATC_RGB_AMD"), FM_B(0x8C93, cATC_RGBA_EXPLICIT, false, "ATC_RGBA_EXPLICIT_ALPHA_AMD"),
		FM_B(0x87EE, cATC_RGBA_INTERP, false, "ATC_RGBA_INTERPOLATED_ALPHA_AMD"),
		FM_B(0x86B0, cFXT1_RGB, false, "COMPRESSED_RGB_FXT1_3DFX"), FM_B(0x86B1, cFXT1_RGB, false, "COMPRESSED_RGBA_FXT1_3DFX"),
		FM_B(0x94CC, cUASTC_4x4, false, "UASTC 4x4 (basisu placeholder)")
	};

	// KTX2 vkFormats (ASTC and the unlisted ranges are handled in code).
	static const format_map g_vk_formats[] =
	{
		FM_U(2, cR4G4B4A4_PACK16, false, "R4G4B4A4_UNORM_PACK16"), FM_U(3, cB4G4R4A4_PACK16, false, "B4G4R4A4_UNORM_PACK16"),
		FM_U(4, cR5G6B5_PACK16, false, "R5G6B5_UNORM_PACK16"), FM_U(5, cB5G6R5_PACK16, false, "B5G6R5_UNORM_PACK16"),
		FM_U(6, cR5G5B5A1_PACK16, false, "R5G5B5A1_UNORM_PACK16"), FM_U(7, cB5G5R5A1_PACK16, false, "B5G5R5A1_UNORM_PACK16"),
		FM_U(8, cA1R5G5B5_PACK16, false, "A1R5G5B5_UNORM_PACK16"),
		FM_U(9, cR8_UNORM, false, "R8_UNORM"), FM_U(10, cR8_SNORM, false, "R8_SNORM"), FM_U(15, cR8_UNORM, true, "R8_SRGB"),
		FM_U(16, cR8G8_UNORM, false, "R8G8_UNORM"), FM_U(17, cR8G8_SNORM, false, "R8G8_SNORM"), FM_U(22, cR8G8_UNORM, true, "R8G8_SRGB"),
		FM_U(23, cR8G8B8_UNORM, false, "R8G8B8_UNORM"), FM_U(24, cR8G8B8_SNORM, false, "R8G8B8_SNORM"), FM_U(29, cR8G8B8_UNORM, true, "R8G8B8_SRGB"),
		FM_U(30, cB8G8R8_UNORM, false, "B8G8R8_UNORM"), FM_U(31, cB8G8R8_SNORM, false, "B8G8R8_SNORM"), FM_U(36, cB8G8R8_UNORM, true, "B8G8R8_SRGB"),
		FM_U(37, cR8G8B8A8_UNORM, false, "R8G8B8A8_UNORM"), FM_U(38, cR8G8B8A8_SNORM, false, "R8G8B8A8_SNORM"), FM_U(43, cR8G8B8A8_UNORM, true, "R8G8B8A8_SRGB"),
		FM_U(44, cB8G8R8A8_UNORM, false, "B8G8R8A8_UNORM"), FM_U(45, cB8G8R8A8_SNORM, false, "B8G8R8A8_SNORM"), FM_U(50, cB8G8R8A8_UNORM, true, "B8G8R8A8_SRGB"),
		FM_U(51, cA8B8G8R8_PACK32, false, "A8B8G8R8_UNORM_PACK32"), FM_U(57, cA8B8G8R8_PACK32, true, "A8B8G8R8_SRGB_PACK32"),
		FM_U(58, cA2R10G10B10_PACK32, false, "A2R10G10B10_UNORM_PACK32"), FM_U(64, cA2B10G10R10_PACK32, false, "A2B10G10R10_UNORM_PACK32"),
		FM_U(70, cR16_UNORM, false, "R16_UNORM"), FM_U(71, cR16_SNORM, false, "R16_SNORM"), FM_U(76, cR16_SFLOAT, false, "R16_SFLOAT"),
		FM_U(77, cR16G16_UNORM, false, "R16G16_UNORM"), FM_U(78, cR16G16_SNORM, false, "R16G16_SNORM"), FM_U(83, cR16G16_SFLOAT, false, "R16G16_SFLOAT"),
		FM_U(84, cR16G16B16_UNORM, false, "R16G16B16_UNORM"), FM_U(85, cR16G16B16_SNORM, false, "R16G16B16_SNORM"), FM_U(90, cR16G16B16_SFLOAT, false, "R16G16B16_SFLOAT"),
		FM_U(91, cR16G16B16A16_UNORM, false, "R16G16B16A16_UNORM"), FM_U(92, cR16G16B16A16_SNORM, false, "R16G16B16A16_SNORM"),
		FM_U(97, cR16G16B16A16_SFLOAT, false, "R16G16B16A16_SFLOAT"),
		FM_U(100, cR32_SFLOAT, false, "R32_SFLOAT"), FM_U(103, cR32G32_SFLOAT, false, "R32G32_SFLOAT"), FM_U(106, cR32G32B32_SFLOAT, false, "R32G32B32_SFLOAT"),
		FM_U(109, cR32G32B32A32_SFLOAT, false, "R32G32B32A32_SFLOAT"),
		FM_U(122, cB10G11R11_UFLOAT_PACK32, false, "B10G11R11_UFLOAT_PACK32"), FM_U(123, cE5B9G9R9_UFLOAT_PACK32, false, "E5B9G9R9_UFLOAT_PACK32"),
		FM_B(131, cBC1_RGB, false, "BC1_RGB_UNORM_BLOCK"), FM_B(132, cBC1_RGB, true, "BC1_RGB_SRGB_BLOCK"),
		FM_B(133, cBC1, false, "BC1_RGBA_UNORM_BLOCK"), FM_B(134, cBC1, true, "BC1_RGBA_SRGB_BLOCK"),
		FM_B(135, cBC2, false, "BC2_UNORM_BLOCK"), FM_B(136, cBC2, true, "BC2_SRGB_BLOCK"), FM_B(137, cBC3, false, "BC3_UNORM_BLOCK"), FM_B(138, cBC3, true, "BC3_SRGB_BLOCK"),
		FM_B(139, cBC4, false, "BC4_UNORM_BLOCK"), FM_B(140, cBC4_SNORM, false, "BC4_SNORM_BLOCK"),
		FM_B(141, cBC5, false, "BC5_UNORM_BLOCK"), FM_B(142, cBC5_SNORM, false, "BC5_SNORM_BLOCK"),
		FM_B(143, cBC6H_UF16, false, "BC6H_UFLOAT_BLOCK"), FM_B(144, cBC6H_SF16, false, "BC6H_SFLOAT_BLOCK"),
		FM_B(145, cBC7, false, "BC7_UNORM_BLOCK"), FM_B(146, cBC7, true, "BC7_SRGB_BLOCK"),
		FM_B(147, cETC2_RGB, false, "ETC2_R8G8B8_UNORM_BLOCK"), FM_B(148, cETC2_RGB, true, "ETC2_R8G8B8_SRGB_BLOCK"),
		FM_B(149, cETC2_RGB_A1, false, "ETC2_R8G8B8A1_UNORM_BLOCK"), FM_B(150, cETC2_RGB_A1, true, "ETC2_R8G8B8A1_SRGB_BLOCK"),
		FM_B(151, cETC2_RGBA, false, "ETC2_R8G8B8A8_UNORM_BLOCK"), FM_B(152, cETC2_RGBA, true, "ETC2_R8G8B8A8_SRGB_BLOCK"),
		FM_B(153, cEAC_R11, false, "EAC_R11_UNORM_BLOCK"), FM_B(154, cEAC_R11_SNORM, false, "EAC_R11_SNORM_BLOCK"),
		FM_B(155, cEAC_RG11, false, "EAC_R11G11_UNORM_BLOCK"), FM_B(156, cEAC_RG11_SNORM, false, "EAC_R11G11_SNORM_BLOCK"),
		FM_B(1000054000, cPVRTC1_2_RGBA, false, "PVRTC1_2BPP_UNORM_BLOCK_IMG"), FM_B(1000054001, cPVRTC1_4_RGBA, false, "PVRTC1_4BPP_UNORM_BLOCK_IMG"),
		FM_B(1000054004, cPVRTC1_2_RGBA, true, "PVRTC1_2BPP_SRGB_BLOCK_IMG"), FM_B(1000054005, cPVRTC1_4_RGBA, true, "PVRTC1_4BPP_SRGB_BLOCK_IMG"),
		FM_B(1000054003, cPVRTC2_4_RGBA, false, "PVRTC2_4BPP_UNORM_BLOCK_IMG"), FM_B(1000054007, cPVRTC2_4_RGBA, true, "PVRTC2_4BPP_SRGB_BLOCK_IMG"),
		FM_U(1000340000, cA4R4G4B4_PACK16, false, "A4R4G4B4_UNORM_PACK16"), FM_U(1000340001, cA4B4G4R4_PACK16, false, "A4B4G4R4_UNORM_PACK16")
	};

#undef FM_B
#undef FM_U

	template<size_t N> static const format_map* find_format(const format_map (&table)[N], uint32_t code)
	{
		for (size_t i = 0; i < N; i++)
			if (table[i].m_code == code)
				return &table[i];
		return nullptr;
	}

	// The 14 ASTC block sizes in GL / Vulkan enum order.
	static const uint8_t g_astc_sizes[][2] = { { 4, 4 }, { 5, 4 }, { 5, 5 }, { 6, 5 }, { 6, 6 }, { 8, 5 }, { 8, 6 }, { 8, 8 }, { 10, 5 }, { 10, 6 }, { 10, 8 },
		{ 10, 10 }, { 12, 10 }, { 12, 12 } };
	static constexpr uint32_t cNumASTCSizes = (uint32_t)std::size(g_astc_sizes);
	static_assert(cNumASTCSizes == ((uint32_t)unpack_format::cASTC_12x12 - (uint32_t)unpack_format::cASTC_4x4 + 1u), "g_astc_sizes out of sync with unpack_format ASTC range");

	// ---- texture_file_reader: common parts -----------------------------------------------------------------------------------------------------

	// Caps on what a file can make the reader store (B1/S1 of the U2a review: parsing must stay linear and memory bounded by the file size).
	// Structure notes and warnings beyond these are counted, and one closing line says how many were dropped.
	static const uint32_t cMaxStructNotes = 512, cMaxWarnings = 64;
	static const uint32_t cMaxKVNotes = 32;				// per-entry structure notes for key/value entries and PVR metadata records
	static const uint32_t cMaxKVEntries = 65536;		// KTX1: more key/value entries than this: the key/value data is skipped (KTX2: see parse_kvd())
	static const uint32_t cMaxPVRRecordItems = 32;		// PVR metadata records listed in the file metadata (all are parsed)
	static const uint32_t cDefaultMaxKeyValueBytes = 128 * 1024;

	// ---- Helpers shared with texture_unpacker (declared in basisu_tex_unpack.h) ----------------------------------------------------------------------

	void color_info_from_keys(texture_color_info& c, const std::function<bool(const char*, const uint8_t*&, uint32_t&)>& find_key, bool map_range_key,
		const char* pContainer, basisu::vector<std::string>& warnings)
	{
		// A value is text with a terminating NUL (KTX spec), but tolerate a missing one.
		auto text_of = [&find_key](const char* pKey, std::string& text) -> bool
		{
			const uint8_t* pV = nullptr;
			uint32_t n = 0;
			if (!find_key(pKey, pV, n))
				return false;
			text.assign((const char*)pV, n);
			while (text.size() && !text.back())
				text.pop_back();
			return true;
		};
		std::string raw;
		if (text_of("KTXorientation", raw))
		{
			// KTX2: letters ("rd", "rdi"); KTX1: "S=r,T=d[,R=i]". Stored as the letters.
			std::string letters;
			if (raw.find('=') != std::string::npos)
			{
				for (size_t k = 0; k + 1 < raw.size(); k++)
					if (raw[k] == '=')
						letters.push_back(raw[k + 1]);
			}
			else
				letters = raw;
			const bool valid = ((letters.size() == 2) || (letters.size() == 3)) && ((letters[0] == 'r') || (letters[0] == 'l')) &&
				((letters[1] == 'd') || (letters[1] == 'u')) && ((letters.size() == 2) || (letters[2] == 'i') || (letters[2] == 'o'));
			if (valid)
				c.m_orientation = letters;
			else
			{
				std::string pk;
				for (size_t k = 0; (k < raw.size()) && (k < 64); k++)
					pk.push_back(((raw[k] >= 32) && (raw[k] < 127)) ? raw[k] : '?');
				warnings.push_back(string_format("%s: KTXorientation \"%s\" isn't valid (ignored)", pContainer, pk.c_str()));
			}
		}
		if (text_of("KTXswizzle", raw))
			c.m_swizzle = raw;
		const uint8_t* pV = nullptr;
		uint32_t n = 0;
		if (map_range_key && find_key("KTXmapRange", pV, n))
		{
			if (n >= 8)
			{
				c.m_has_map_range = true;
				c.m_map_range_scale = u32_to_float(rd_le32(pV));
				c.m_map_range_offset = u32_to_float(rd_le32(pV + 4));
			}
			else
				warnings.push_back(string_format("%s: KTXmapRange is shorter than 8 bytes (ignored)", pContainer));
		}
		if (text_of("LDRUpconversionMultiplier", raw))
		{
			c.m_has_ldr_upconversion = true;
			// Locale independent, same rules as the transcoder (atof() read "2.5" as 2.0 under a comma decimal C locale).
			if (!basist::parse_decimal_float(raw.data(), raw.size(), c.m_ldr_upconversion_multiplier))
			{
				warnings.push_back(string_format("%s: LDRUpconversionMultiplier is not a decimal number (read as 0)", pContainer));
				c.m_ldr_upconversion_multiplier = 0.0f;
			}
		}
		if (text_of("LDRUpconversionSRGBToLinear", raw))
		{
			c.m_has_ldr_upconversion = true;
			c.m_ldr_upconversion_srgb_to_linear = (raw == "1");
		}
		c.m_has_deblock_filter_id = find_key("DeblockFilterID", pV, n);
	}

	bool decompress_ktx2_level(uint32_t scheme, const uint8_t* pSrc, size_t src_size, uint8_t* pDst, size_t dst_size, std::string& error_msg)
	{
		if (scheme == 2)
		{
#if BASISD_SUPPORT_KTX2_ZSTD
			const size_t res = ZSTD_decompress(pDst, dst_size, pSrc, src_size);
			if (ZSTD_isError(res) || (res != dst_size))
			{
				error_msg = string_format("Zstandard decompression failed (%s)", ZSTD_isError(res) ? ZSTD_getErrorName(res) : "wrong decompressed size");
				return false;
			}
			return true;
#else
			(void)pSrc; (void)src_size; (void)pDst; (void)dst_size;
			error_msg = "this build has no Zstandard support";
			return false;
#endif
		}
		if (scheme == 3)
		{
			const size_t res = buminiz::tinfl_decompress_mem_to_mem(pDst, dst_size, pSrc, src_size, buminiz::TINFL_FLAG_PARSE_ZLIB_HEADER | buminiz::TINFL_FLAG_COMPUTE_ADLER32);
			if ((res == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) || (res != dst_size))
			{
				error_msg = "ZLIB decompression failed (corrupt data or wrong uncompressedByteLength)";
				return false;
			}
			return true;
		}
		BASISU_ASSERT_CALLER_ERROR();
		error_msg = string_format("supercompression scheme %u isn't Zstandard or ZLIB", scheme);
		return false;
	}

	// The readers, with access to texture_file_reader's internals.
	struct texture_reader_internal
	{
		static bool read_dds(texture_file_reader& r, std::string& err);
		static int recognize_nonstandard_dds(texture_file_reader& r, int& srgb, std::string& err);
		static bool read_ktx1(texture_file_reader& r, std::string& err);
		static bool read_ktx2(texture_file_reader& r, std::string& err);
		static bool read_astc(texture_file_reader& r, std::string& err);
		static bool read_pvr(texture_file_reader& r, std::string& err);

		static void note(texture_file_reader& r, const char* pWhat, uint64_t ofs, uint64_t size, const std::string& detail)
		{
			if (r.m_structure.size() >= cMaxStructNotes)
			{
				r.m_dropped_notes++;
				return;
			}
			texture_file_struct_note n;
			n.m_what = pWhat;
			n.m_offset = ofs;
			n.m_size = size;
			n.m_detail = detail;
			r.m_structure.push_back(n);
		}
		static void warn(texture_file_reader& r, const std::string& msg)
		{
			if (r.m_warnings.size() >= cMaxWarnings)
				r.m_dropped_warnings++;
			else
			{
				r.m_warnings.push_back(msg);
				r.m_warning_is_workaround.push_back(0);
			}
		}
		// A workaround warning (plan sections 27/30): always kept (at most one per file), and always shown by the tools.
		static void warn_workaround(texture_file_reader& r, const std::string& msg)
		{
			r.m_warnings.push_back(msg);
			r.m_warning_is_workaround.push_back(1);
		}

		static void set_block_format(texture_file_info& info, unpack_format fmt)
		{
			info.m_format = fmt;
			info.m_layout = uncompressed_layout();
		}
		static void set_layout(texture_file_info& info, uncompressed_format ufmt)
		{
			info.m_format = unpack_format::cUncompressed;
			info.m_layout = get_uncompressed_layout(ufmt);
		}

		// A GL enum for a format name: "0x8058 (RGBA8)", or "0x8058 (unknown)".
		static std::string gl_hex_name(uint32_t v, const char* pName)
		{
			return string_format("0x%X (%s)", v, pName ? pName : "unknown");
		}

		// The readable format name: the unpack format (or layout) plus the container's own name and code.
		static void set_format_name(texture_file_info& info, const char* pNative, const char* pCodeKind, uint32_t code)
		{
			const char* pName = (info.m_format == unpack_format::cUncompressed) ? info.m_layout.m_pName : get_unpack_format_name(info.m_format);
			// FourCCs and GL enums read better in hex (the FourCC's characters, or the GL name, are pNative).
			const bool hex = !strcmp(pCodeKind, "FourCC") || !strcmp(pCodeKind, "GL");
			info.m_format_name = string_format(hex ? "%s (%s%s%s 0x%X)" : "%s (%s%s%s %u)", pName, pNative ? pNative : "", pNative ? ", " : "", pCodeKind, code);
		}

		// A table row's format: layout or block format, sRGB label, native code and name.
		static void apply_format(texture_file_info& info, const format_map& f, native_format_kind kind, const char* pCodeKind, uint32_t code)
		{
			if (f.m_fmt == unpack_format::cUncompressed)
				set_layout(info, f.m_ufmt);
			else
				set_block_format(info, f.m_fmt);
			info.m_srgb = f.m_srgb;
			info.m_native_kind = kind;
			info.m_native_code = code;
			set_format_name(info, f.m_pName, pCodeKind, code);
		}

		// Sets up m_levels (each level's dimensions, image size and pitch; the readers fill in offsets and strides). The image count is
		// capped (every image takes at least 1 byte, and indices are ints). row_align: KTX1 uncompressed rows (4).
		static bool setup_levels(texture_file_reader& r, uint32_t row_align, std::string& err)
		{
			texture_file_info& info = r.m_info;
			const uint64_t total = (uint64_t)info.m_layers * info.m_faces * info.m_levels;
			if (!total || (total > r.m_data_size) || (total > (1u << 24)))
			{
				err = string_format("%s: %llu images (%u layers x %u faces x %u levels) can't fit in a %llu byte file", get_texture_container_name(info.m_container),
					(unsigned long long)total, info.m_layers, info.m_faces, info.m_levels, (unsigned long long)r.m_data_size);
				return false;
			}
			// m_levels <= 25 (check_dims()).
			r.m_levels.resize(info.m_levels);
			r.m_num_images = (uint32_t)total;
			for (uint32_t level = 0; level < info.m_levels; level++)
			{
				texture_file_reader::level_desc& lv = r.m_levels[level];
				lv.m_width = maximum<uint32_t>(info.m_width >> level, 1);
				lv.m_height = maximum<uint32_t>(info.m_height >> level, 1);
				if (!calc_image_size(info.m_format, info.m_layout, lv.m_width, lv.m_height, row_align, lv.m_size, lv.m_row_pitch))
				{
					err = "image row pitch too large";
					return false;
				}
				lv.m_stride = lv.m_size;
			}
			return true;
		}

		// Checks the structure fields every container shares.
		static bool check_dims(texture_file_reader& r, std::string& err)
		{
			texture_file_info& info = r.m_info;
			const char* pC = get_texture_container_name(info.m_container);
			if (!info.m_width || !info.m_height)
			{
				err = string_format("%s: zero width or height (%ux%u)", pC, info.m_width, info.m_height);
				return false;
			}
			if ((info.m_width > (1u << 24)) || (info.m_height > (1u << 24)) || (((uint64_t)info.m_width * info.m_height) > UINT32_MAX))
			{
				err = string_format("%s: image too large (%ux%u)", pC, info.m_width, info.m_height);
				return false;
			}
			if ((info.m_faces != 1) && (info.m_faces != 6))
			{
				err = string_format("%s: %u faces (only 1 or 6, a full cubemap, are supported)", pC, info.m_faces);
				return false;
			}
			if (!info.m_layers || !info.m_levels)
			{
				err = string_format("%s: zero layers or levels", pC);
				return false;
			}
			if (info.m_levels > num_mips_for(info.m_width, info.m_height))
			{
				err = string_format("%s: %u mip levels, more than the full chain (%u) for %ux%u", pC, info.m_levels, num_mips_for(info.m_width, info.m_height),
					info.m_width, info.m_height);
				return false;
			}
			info.m_is_cubemap = (info.m_faces == 6);
			if (info.m_is_cubemap && (info.m_width != info.m_height))
				warn(r, string_format("%s: cubemap faces aren't square (%ux%u)", pC, info.m_width, info.m_height));
			return true;
		}

		// Plan section 28: a key/value region over the limit is skipped, not parsed (the images still decode). checked: KTX2, whose key/value
		// data is still checked for errors (parse_kvd()), only its entries aren't kept.
		static bool kv_region_over_limit(texture_file_reader& r, uint64_t len, const char* pWhat, bool checked = false)
		{
			const uint32_t limit = r.m_params.m_max_key_value_bytes ? r.m_params.m_max_key_value_bytes : cDefaultMaxKeyValueBytes;
			if (len <= limit)
				return false;
			warn(r, string_format("%s: %s is %llu bytes, over the %u byte limit: %s (raise the limit with -max_kvd_bytes, or "
				"texture_file_params::m_max_key_value_bytes)", get_texture_container_name(r.m_info.m_container), pWhat, (unsigned long long)len, limit,
				checked ? "checked for errors, but not kept or listed" : "skipped, not parsed"));
			return true;
		}

		// Key text for messages: at most 64 characters, non-printable bytes as '?'.
		static std::string printable_key(const char* pKey)
		{
			std::string s;
			for (uint32_t i = 0; pKey[i] && (i < 64); i++)
				s.push_back(((pKey[i] >= 32) && (pKey[i] < 127)) ? pKey[i] : '?');
			if (strlen(pKey) > 64)
				s += "...";
			return s;
		}

		// Parses KTX1 / KTX2 key/value data (keyAndValueByteSize, key, NUL, value, padding to 4 bytes) in one pass, storing only each entry's
		// offset (4 bytes per entry of at least 8 bytes, so the index is at most half the region). Duplicate keys are found by sorting the
		// entries by key (O(n log n)). KTX1: stray bytes at the end, a missing final padding and duplicate keys are warnings (the first entry
		// wins). KTX2: they are errors (a malformed file), like ktx2_transcoder::read_key_values(), and so is a 1-byte entry (an empty key with
		// no value). KTX 2.0 sources: section 3.11 (kvdByteLength covers the entries and their padding exactly; "Keys must not appear more than
		// once"), 3.11.1 (keyAndValueByteLength is at least 2), 3.11.3 (valuePadding to a file offset that's a multiple of 4). Then reads the
		// keys the color info reports.
		// KTX1 over the -max_kvd_bytes limit or cMaxKVEntries entries: its key/value data is skipped. KTX2 over the -max_kvd_bytes limit: still
		// checked in full, like the transcoder (which reads every key/value whatever their size), with a temporary entry index freed on return;
		// only the entries aren't kept (not listed, no color info keys from them). KTX2 with more than basist::BASISU_MAX_KEY_VALUE_ENTRIES
		// entries is an error (a malformed file), so cMaxKVEntries only applies to KTX1.
		static bool parse_kvd(texture_file_reader& r, uint64_t ofs, uint64_t len, bool swap, bool ktx2, std::string& err)
		{
			const char* pC = ktx2 ? "KTX2" : "KTX1";
			if (!len)
				return true;
			bool keep = true;		// false: check the entries, then drop them (KTX2 over the -max_kvd_bytes limit)
			if (kv_region_over_limit(r, len, "the key/value data", ktx2))
			{
				if (!ktx2)
					return true;
				keep = false;
			}

			const uint8_t* p = r.m_pData + ofs;		// ofs + len <= file size (checked by the callers)
			basisu::vector<uint32_t> entries;		// each entry's offset in the region
			// Where this region's per-entry notes start: the entry cap removes them again (its warning says the entries aren't listed).
			const uint32_t first_note = r.m_structure.size_u32(), dropped_notes = r.m_dropped_notes;
			// KTX2 section 3.11's length formula: the sum of 4 + keyAndValueByteLength rounded up to a multiple of 4 over the entries must equal
			// kvdByteLength (checked after the loop).
			uint64_t formula_total = 0;
			uint64_t pos = 0;
			while (pos < len)
			{
				// KTX2: 1-4 bytes left (stray bytes, or a lone 4-byte length with no entry after it) are malformed, as in
				// ktx2_transcoder::read_key_values() (kvdByteLength must cover the entries and their padding exactly). KTX1: 1-3 bytes are a warning
				// (a lone length is read as an entry, and fails below).
				if ((len - pos < 4) || (ktx2 && (len - pos == 4)))
				{
					const std::string msg = string_format("%s: %llu stray byte%s at the end of the key/value data", pC, (unsigned long long)(len - pos),
						(len - pos == 1) ? "" : "s");
					if (ktx2)
					{
						err = msg;
						return false;
					}
					warn(r, msg);
					break;
				}
				const uint32_t kv_size = rd32(p + pos, swap);
				if ((uint64_t)kv_size > len - pos - 4)
				{
					err = string_format("%s: a key/value entry at offset %llu (%u bytes) runs past the key/value data", pC, (unsigned long long)(ofs + pos), kv_size);
					return false;
				}
				const char* pKey = (const char*)p + pos + 4;
				if (!kv_size || !memchr(pKey, 0, kv_size))
				{
					err = string_format("%s: the key/value entry at offset %llu has no NUL after its key", pC, (unsigned long long)(ofs + pos));
					return false;
				}
				// KTX2: keyAndValueByteLength 1 (only the NUL: an empty key and no value) is malformed, as in ktx2_transcoder::read_key_values().
				if (ktx2 && (kv_size < 2))
				{
					err = string_format("%s: the key/value entry at offset %llu is 1 byte (an empty key and no value)", pC, (unsigned long long)(ofs + pos));
					return false;
				}
				// KTX2: an empty key (its NUL first) is malformed whatever follows it (section 3.11.1: at least "a 1 byte key plus its NUL terminator"),
				// as in ktx2_transcoder::read_key_values(). KTX1: accepted.
				if (ktx2 && !pKey[0])
				{
					err = string_format("%s: the key/value entry at offset %llu has an empty key", pC, (unsigned long long)(ofs + pos));
					return false;
				}
				formula_total += 4 + (((uint64_t)kv_size + 3) & ~3ull);
				// KTX2: more than basist::BASISU_MAX_KEY_VALUE_ENTRIES entries is malformed, as in ktx2_transcoder::read_key_values() (owner's cap).
				// KTX1 (no such cap) keeps the cMaxKVEntries skip below.
				if (ktx2 && (entries.size() >= basist::BASISU_MAX_KEY_VALUE_ENTRIES))
				{
					err = string_format("%s: more than %u key/value entries", pC, basist::BASISU_MAX_KEY_VALUE_ENTRIES);
					return false;
				}
				if (!ktx2 && (entries.size() >= cMaxKVEntries))
				{
					warn(r, string_format("%s: more than %u key/value entries: the key/value data is skipped", pC, cMaxKVEntries));
					// The first cMaxKVNotes entries were already listed: drop those notes, so the structure listing matches the warning.
					r.m_structure.resize(first_note);
					r.m_dropped_notes = dropped_notes;
					return true;
				}
				if (!entries.try_push_back((uint32_t)pos))
				{
					err = "out of memory";
					return false;
				}

				// valuePadding: 0-3 bytes so the byte after it is at a FILE offset that's a multiple of 4 (KTX 2.0 section 3.11.3; section 3.9.3 states
				// no alignment for kvdByteOffset, so none is required), as in ktx2_transcoder::read_key_values() and xuastc-dec. KTX1's key/value data
				// always starts at file offset 64, so for KTX1 this is the same as padding from the start of the key/value data.
				const uint64_t entry_end = ofs + pos + 4 + kv_size;		// file offset after the value
				const uint32_t pad = (uint32_t)((4 - (entry_end & 3)) & 3);
				const uint64_t padded = (uint64_t)kv_size + pad;
				if (keep && (entries.size() <= cMaxKVNotes))
					note(r, string_format("%s key/value \"%s\"", pC, printable_key(pKey).c_str()).c_str(), ofs + pos, 4 + padded,
						string_format("keyAndValueByteSize %u, padding %u", kv_size, pad));
				pos += 4 + padded;
				if (pos > len)
				{
					// KTX2: malformed, as in ktx2_transcoder::read_key_values(). KTX1: the last entry's padding may be missing; that's harmless.
					if (ktx2)
					{
						err = string_format("%s: the last key/value entry isn't padded to a 4-byte file offset", pC);
						return false;
					}
					warn(r, string_format("%s: the last key/value entry isn't padded to 4 bytes", pC));
					break;
				}
				// KTX2: valuePadding "Contains between 0 and 3 bytes of value 0x00" (section 3.11.3); a non-zero padding byte is malformed, as in
				// ktx2_transcoder::read_key_values() and xuastc-dec. KTX1: not checked.
				if (ktx2)
				{
					for (uint32_t i = 0; i < pad; i++)
					{
						if (p[pos - pad + i])
						{
							err = string_format("%s: the key/value entry at offset %llu has a non-zero padding byte (0x%02X at offset %llu)", pC,
								(unsigned long long)(ofs + pos - 4 - padded), p[pos - pad + i], (unsigned long long)(ofs + pos - pad + i));
							return false;
						}
					}
				}
			}
			if (keep && (entries.size() > cMaxKVNotes))
				note(r, string_format("%s key/value entries %u-%u", pC, cMaxKVNotes, entries.size_u32() - 1).c_str(), ofs, len, "not listed one by one");

			// KTX2: the entries were padded to file offsets that are multiples of 4 (section 3.11.3) and covered kvdByteLength exactly; section 3.11's
			// length formula ("Any file that does not meet the above condition is invalid") must hold too, as in ktx2_transcoder::read_key_values().
			// Both only hold when every entry starts at a file offset that's a multiple of 4 (section 3.10.5: DFD blocks are multiples of 4 bytes, which
			// "guarantees that the following keyAndValueByteLength will be aligned"), so this fails for key/value data at an unaligned offset.
			if (ktx2 && (formula_total != len))
			{
				err = string_format("%s: kvdByteLength %llu doesn't match its entries (%llu bytes by KTX2 section 3.11)%s", pC, (unsigned long long)len,
					(unsigned long long)formula_total, (ofs & 3) ? string_format(": the key/value data starts at offset %llu, not a multiple of 4",
					(unsigned long long)ofs).c_str() : "");
				return false;
			}

			// Duplicates: sort the entry offsets by (key, offset), then report each run of equal keys once. Each key has a NUL (checked above).
			// Kept entries stay in file order, so a copy is sorted (at most cMaxKVEntries for KTX1, basist::BASISU_MAX_KEY_VALUE_ENTRIES for
			// KTX2); entries that are dropped anyway (!keep: KTX2 over the -max_kvd_bytes limit) are sorted in place, so no second array is needed.
			const uint32_t n = entries.size_u32();
			const auto key_at = [p](uint32_t entry_ofs) { return (const char*)p + entry_ofs + 4; };
			if (n > 1)
			{
				basisu::vector<uint32_t> sorted_copy;
				if (keep && !sorted_copy.try_resize(n))
				{
					err = "out of memory";
					return false;
				}
				basisu::vector<uint32_t>& order = keep ? sorted_copy : entries;
				if (keep)
					memcpy(order.data(), entries.data(), n * sizeof(uint32_t));
				basisu::sort(order.begin(), order.end(), [&key_at](uint32_t a, uint32_t b)
				{
					const int c = strcmp(key_at(a), key_at(b));
					return (c < 0) || (!c && (a < b));
				});
				for (uint32_t i = 0; i < n; )
				{
					const char* pKey = key_at(order[i]);
					uint32_t j = i + 1;
					while ((j < n) && !strcmp(pKey, key_at(order[j])))
						j++;
					if (j - i > 1)
					{
						// KTX2: a duplicate key is malformed, as in ktx2_transcoder::read_key_values(). KTX1: a warning, the first entry is used.
						if (ktx2)
						{
							err = string_format("%s: key \"%s\" appears %u times", pC, printable_key(pKey).c_str(), j - i);
							return false;
						}
						warn(r, string_format("%s: key \"%s\" appears %u times (the first is used)", pC, printable_key(pKey).c_str(), j - i));
					}
					i = j;
				}
			}
			if (!keep)
				return true;		// skipped (a warning said so): no entries kept, no color info keys from them

			r.m_kvd_start = ofs;
			r.m_kvd_swap = swap;
			r.m_kv_entries.swap(entries);

			// Keys the color info reports (the first entry of each): the shared helper also used by texture_unpacker for transcoder key/values.
			basisu::vector<std::string> kw;
			color_info_from_keys(r.m_info.m_color, [&r](const char* pKey, const uint8_t*& pValue, uint32_t& size) -> bool
			{
				const int i = r.find_key_value(pKey);
				if (i < 0)
					return false;
				const texture_key_value kv = r.get_key_value((uint32_t)i);
				pValue = kv.m_pValue;
				size = kv.m_value_size;
				return true;
			}, ktx2, pC, kw);
			for (const std::string& w : kw)
				warn(r, w);
			return true;
		}

		// The data region after the last image: trailing bytes are a warning, not an error (plan section 1.1).
		static void check_trailing(texture_file_reader& r, uint64_t end)
		{
			if (end < r.m_data_size)
			{
				warn(r, string_format("%s: %llu trailing bytes after the image data", get_texture_container_name(r.m_info.m_container),
					(unsigned long long)(r.m_data_size - end)));
				note(r, "trailing bytes", end, r.m_data_size - end, "");
			}
		}

		// Images stored back to back in level-major order (PVR: mip -> surface -> face): each level's images are tight, levels follow each other.
		static bool layout_level_major(texture_file_reader& r, uint64_t start, std::string& err)
		{
			const uint64_t n = (uint64_t)r.m_info.m_layers * r.m_info.m_faces;
			uint64_t ofs = start;
			for (uint32_t level = 0; level < r.m_info.m_levels; level++)
			{
				texture_file_reader::level_desc& lv = r.m_levels[level];
				lv.m_offset = ofs;
				if ((ofs > r.m_data_size) || (lv.m_size > (r.m_data_size - ofs) / n))
				{
					err = string_format("%s: file truncated: level %u needs %llu images of %llu bytes at offset %llu, the file is %llu bytes",
						get_texture_container_name(r.m_info.m_container), level, (unsigned long long)n, (unsigned long long)lv.m_size, (unsigned long long)ofs,
						(unsigned long long)r.m_data_size);
					return false;
				}
				ofs += lv.m_size * n;
			}
			note(r, "image data", start, ofs - start, string_format("%u images", r.m_num_images));
			check_trailing(r, ofs);
			return true;
		}
	};

	void texture_file_reader::clear()
	{
		m_valid = false;
		m_owned.clear();
		m_pData = nullptr;
		m_data_size = 0;
		m_params = texture_file_params();
		m_info = texture_file_info();
		m_num_images = 0;
		m_levels.clear();
		for (uint32_t i = 0; i < 6; i++)
			m_face_map[i] = (uint8_t)i;
		m_kvd_start = 0;
		m_kvd_swap = false;
		m_kv_entries.clear();
		m_metadata.clear();
		m_structure.clear();
		m_warnings.clear();
		m_warning_is_workaround.clear();
		m_dropped_notes = 0;
		m_dropped_warnings = 0;
		m_astc_profile = -1;
		m_ktx2_levels.clear();
		m_level_data.clear();
		m_decompressed_bytes = 0;
		m_ktx1_levels.clear();
	}

	bool texture_file_reader::init(const void* pData, size_t data_size, const texture_file_params& params, std::string& error_msg)
	{
		clear();
		error_msg.clear();
		if (!pData && data_size)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_msg = "texture_file_reader::init: null data";
			return false;
		}
		m_pData = static_cast<const uint8_t*>(pData);
		m_data_size = data_size;
		m_params = params;
		return init_checked(error_msg);
	}

	bool texture_file_reader::init(uint8_vec&& data, const texture_file_params& params, std::string& error_msg)
	{
		clear();
		error_msg.clear();
		m_owned.swap(data);
		m_pData = m_owned.data();
		m_data_size = m_owned.size();
		m_params = params;
		return init_checked(error_msg);
	}

	// A failed init() leaves nothing of the file behind (as ktx2_transcoder::init() and texture_unpacker::init() do): no file data, sizes, levels
	// or key/value entries, only the diagnostics (the container, the structure notes and the warnings, for -debug and the unpacker's notes).
	bool texture_file_reader::init_checked(std::string& error_msg)
	{
		if (init_internal(error_msg))
			return true;

		const texture_container container = m_info.m_container;
		basisu::vector<texture_file_struct_note> structure;
		basisu::vector<std::string> warnings;
		basisu::vector<uint8_t> workaround;
		structure.swap(m_structure);
		warnings.swap(m_warnings);
		workaround.swap(m_warning_is_workaround);
		const uint32_t dropped_notes = m_dropped_notes, dropped_warnings = m_dropped_warnings;

		clear();

		m_info.m_container = container;
		m_structure.swap(structure);
		m_warnings.swap(warnings);
		m_warning_is_workaround.swap(workaround);
		m_dropped_notes = dropped_notes;
		m_dropped_warnings = dropped_warnings;
		return false;
	}

	bool texture_file_reader::init_internal(std::string& error_msg)
	{
		const texture_container c = detect_texture_container(m_pData, m_data_size);
		m_info.m_container = c;
		bool ok = false;
		switch (c)
		{
		case texture_container::cDDS: ok = texture_reader_internal::read_dds(*this, error_msg); break;
		case texture_container::cKTX1: ok = texture_reader_internal::read_ktx1(*this, error_msg); break;
		case texture_container::cKTX2: ok = texture_reader_internal::read_ktx2(*this, error_msg); break;
		case texture_container::cASTC: ok = texture_reader_internal::read_astc(*this, error_msg); break;
		case texture_container::cPVR: ok = texture_reader_internal::read_pvr(*this, error_msg); break;
		case texture_container::cBasis:
			error_msg = ".basis files are read by the transcoder (basist::basisu_transcoder), not by texture_file_reader";
			break;
		default:
			error_msg = "not a DDS, KTX1, KTX2, .astc or PVR v3 file (unrecognized magic number)";
			break;
		}
		if (ok)
			ok = finish_images(error_msg);
		if (ok)
		{
			if (m_dropped_notes)
			{
				texture_file_struct_note n;
				n.m_what = string_format("(%u more structure entries not listed)", m_dropped_notes);
				m_structure.push_back(n);
			}
			if (m_dropped_warnings)
			{
				m_warnings.push_back(string_format("(%u more warnings not listed)", m_dropped_warnings));
				m_warning_is_workaround.push_back(0);
			}
			// The reader's own memory counts against the budget too (it's bounded by a small multiple of the file size anyway).
			if (get_memory_used() > m_params.m_max_decoded_bytes)
			{
				error_msg = string_format("%s: the reader's bookkeeping (%llu bytes) exceeds the %llu byte memory limit", get_texture_container_name(c),
					(unsigned long long)get_memory_used(), (unsigned long long)m_params.m_max_decoded_bytes);
				ok = false;
			}
		}

		if (!ok)
		{
			// Keep the container (for messages) and the workaround warnings (always shown), drop everything else.
			uint8_vec owned;
			owned.swap(m_owned);
			const size_t sz = m_data_size;
			const uint8_t* pD = m_pData;
			basisu::vector<std::string> workarounds;
			for (uint32_t i = 0; i < m_warnings.size(); i++)
				if (m_warning_is_workaround[i])
					workarounds.push_back(m_warnings[i]);
			clear();
			m_owned.swap(owned);
			m_pData = pD;
			m_data_size = sz;
			m_info.m_container = c;
			for (const std::string& w : workarounds)
				texture_reader_internal::warn_workaround(*this, w);
			return false;
		}
		m_valid = true;
		return true;
	}

	// The checks every container shares, once its levels are laid out: the format/size is decodable and every image lies inside its data
	// (per level: the last image of the regular grid).
	bool texture_file_reader::finish_images(std::string& error_msg)
	{
		const char* pC = get_texture_container_name(m_info.m_container);
		if (!validate_unpack_input(m_info.m_format, (m_info.m_format == unpack_format::cUncompressed) ? &m_info.m_layout : nullptr, m_info.m_width,
			m_info.m_height, error_msg))
		{
			error_msg = string_format("%s: %s", pC, error_msg.c_str());
			return false;
		}
		if ((m_levels.size() != m_info.m_levels) || (m_num_images != m_info.m_layers * m_info.m_faces * m_info.m_levels))
		{
			error_msg = string_format("%s: internal error (image count)", pC);
			return false;
		}
		const uint64_t n = (uint64_t)m_info.m_layers * m_info.m_faces;
		for (uint32_t level = 0; level < m_info.m_levels; level++)
		{
			const level_desc& lv = m_levels[level];
			const bool in_buf = (m_info.m_container == texture_container::cKTX2) && m_info.m_supercompression;
			const uint64_t limit = in_buf ? m_ktx2_levels[level].m_uncompressed_length : (uint64_t)m_data_size;
			if ((lv.m_offset > limit) || (lv.m_size > limit - lv.m_offset) || ((n > 1) && (lv.m_stride > (limit - lv.m_offset - lv.m_size) / (n - 1))))
			{
				error_msg = string_format("%s: level %u (%llu images of %llu bytes at offset %llu, stride %llu) runs past the end of its data (%llu bytes)", pC,
					level, (unsigned long long)n, (unsigned long long)lv.m_size, (unsigned long long)lv.m_offset, (unsigned long long)lv.m_stride,
					(unsigned long long)limit);
				return false;
			}
		}
		return true;
	}

	int texture_file_reader::get_image_index(uint32_t layer, uint32_t face, uint32_t level) const
	{
		if (!m_valid || (layer >= m_info.m_layers) || (face >= m_info.m_faces) || (level >= m_info.m_levels))
			return -1;
		return (int)(((size_t)layer * m_info.m_faces + face) * m_info.m_levels + level);
	}

	texture_file_image texture_file_reader::get_image(uint32_t index) const
	{
		texture_file_image im;
		if (!m_valid || (index >= m_num_images))
		{
			BASISU_ASSERT_CALLER_ERROR();
			return im;
		}
		im.m_level = index % m_info.m_levels;
		im.m_face = (index / m_info.m_levels) % m_info.m_faces;
		im.m_layer = index / (m_info.m_levels * m_info.m_faces);
		const level_desc& lv = m_levels[im.m_level];
		im.m_width = lv.m_width;
		im.m_height = lv.m_height;
		im.m_offset = lv.m_offset + ((uint64_t)im.m_layer * m_info.m_faces + m_face_map[im.m_face]) * lv.m_stride;
		im.m_size = lv.m_size;
		im.m_row_pitch = lv.m_row_pitch;
		im.m_in_level_buffer = (m_info.m_container == texture_container::cKTX2) && m_info.m_supercompression;
		return im;
	}

	texture_key_value texture_file_reader::get_key_value(uint32_t index) const
	{
		texture_key_value kv;
		if (index >= m_kv_entries.size())
		{
			BASISU_ASSERT_CALLER_ERROR();
			return kv;
		}
		// Validated by parse_kvd(): the entry lies in the region and its key has a NUL within keyAndValueByteSize.
		const uint8_t* pEntry = m_pData + m_kvd_start + m_kv_entries[index];
		const uint32_t kv_size = rd32(pEntry, m_kvd_swap);
		kv.m_pKey = (const char*)pEntry + 4;
		const uint32_t key_len = (uint32_t)strlen(kv.m_pKey);
		kv.m_pValue = pEntry + 4 + key_len + 1;
		kv.m_value_size = kv_size - key_len - 1;
		return kv;
	}

	int texture_file_reader::find_key_value(const char* pKey) const
	{
		if (!pKey)
		{
			BASISU_ASSERT_CALLER_ERROR();
			return -1;
		}
		for (uint32_t i = 0; i < m_kv_entries.size(); i++)
			if (!strcmp(get_key_value(i).m_pKey, pKey))
				return (int)i;
		return -1;
	}

	bool texture_file_reader::get_image_data(uint32_t layer, uint32_t face, uint32_t level, texture_image_data& data, std::string& error_msg)
	{
		const int index = get_image_index(layer, face, level);
		if (index < 0)
		{
			data = texture_image_data();
			BASISU_ASSERT_CALLER_ERROR();
			error_msg = "texture_file_reader::get_image_data: image out of range (or no file)";
			return false;
		}
		return get_image_data((uint32_t)index, data, error_msg);
	}

	bool texture_file_reader::get_image_data(uint32_t index, texture_image_data& data, std::string& error_msg)
	{
		error_msg.clear();
		data = texture_image_data();
		if (!m_valid || (index >= m_num_images))
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_msg = "texture_file_reader::get_image_data: image out of range (or no file)";
			return false;
		}
		const texture_file_image im = get_image(index);
		const uint32_t level = im.m_level;

		const uint8_t* pBase = m_pData;
		if (im.m_in_level_buffer)
		{
			// KTX2 Zstd / ZLIB: decompress the level once, into exactly its uncompressedByteLength.
			uint8_vec& buf = m_level_data[level];
			const ktx2_level& lv = m_ktx2_levels[level];
			if (buf.size() != lv.m_uncompressed_length)
			{
				if ((m_decompressed_bytes + lv.m_uncompressed_length) > m_params.m_max_decoded_bytes)
				{
					error_msg = string_format("KTX2: decompressing level %u (%llu bytes) would exceed the %llu byte memory limit", level,
						(unsigned long long)lv.m_uncompressed_length, (unsigned long long)m_params.m_max_decoded_bytes);
					return false;
				}
				if ((lv.m_uncompressed_length > (uint64_t)SIZE_MAX) || !buf.try_resize((size_t)lv.m_uncompressed_length))
				{
					error_msg = "KTX2: out of memory decompressing a level";
					return false;
				}
				std::string e;
				const bool ok = decompress_ktx2_level(m_info.m_supercompression, m_pData + lv.m_byte_offset, (size_t)lv.m_byte_length, buf.data(), buf.size(), e);
				if (!ok)
					error_msg = string_format("KTX2: level %u: %s", level, e.c_str());
				if (!ok)
				{
					buf.clear();
					return false;
				}
				m_decompressed_bytes += buf.size();
			}
			pBase = buf.data();
		}

		data.m_pData = pBase + im.m_offset;
		data.m_size = (size_t)im.m_size;
		data.m_width = im.m_width;
		data.m_height = im.m_height;
		data.m_row_pitch = im.m_row_pitch;
		data.m_format = m_info.m_format;
		data.m_layout = m_info.m_layout;
		return true;
	}

	bool texture_file_reader::get_astc_profile(int& astc_hdr, std::string& error_msg)
	{
		error_msg.clear();
		astc_hdr = 0;
		if (!m_valid)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_msg = "texture_file_reader::get_astc_profile: no file";
			return false;
		}
		if (!unpack_format_is_astc(m_info.m_format))
			return true;
		if (m_info.m_astc_hdr >= 0)
		{
			astc_hdr = m_info.m_astc_hdr;
			return true;
		}
		if (m_astc_profile < 0)
		{
			const unpack_format_info& fi = get_unpack_format_info(m_info.m_format);
			int hdr = 0;
			for (uint32_t i = 0; (i < m_num_images) && !hdr; i++)
			{
				texture_image_data d;
				if (!get_image_data(i, d, error_msg))
					return false;
				astc_scan_result sr;
				scan_astc_blocks(d.m_pData, d.m_size / 16, fi.m_block_width, fi.m_block_height, sr);
				hdr = sr.m_num_hdr ? 1 : 0;
			}
			m_astc_profile = hdr;
		}
		astc_hdr = m_astc_profile;
		return true;
	}

	bool unpack_file_image(texture_file_reader& reader, uint32_t index, const unpack_decode_options& opts, unpacked_image& img, std::string& error_msg)
	{
		texture_image_data d;
		if (!reader.get_image_data(index, d, error_msg))
			return false;
		unpack_decode_options o = opts;
		if ((o.m_astc_hdr < 0) && !reader.get_astc_profile(o.m_astc_hdr, error_msg))
			return false;
		return unpack_image_data(d.m_format, (d.m_format == unpack_format::cUncompressed) ? &d.m_layout : nullptr, d.m_pData, d.m_size, d.m_width, d.m_height,
			d.m_row_pitch, o, img, error_msg);
	}

	size_t texture_file_reader::get_memory_used() const
	{
		size_t n = m_levels.capacity() * sizeof(level_desc) + m_kv_entries.capacity() * sizeof(uint32_t) + m_metadata.get_memory_used() +
			m_structure.capacity() * sizeof(texture_file_struct_note) + m_warnings.capacity() * sizeof(std::string) + m_info.m_format_name.capacity() +
			m_info.m_color.m_orientation.capacity() + m_info.m_color.m_swizzle.capacity() + m_ktx2_levels.capacity() * sizeof(ktx2_level) +
			m_level_data.capacity() * sizeof(uint8_vec) + m_ktx1_levels.capacity() * sizeof(ktx1_level);
		for (const texture_file_struct_note& s : m_structure)
			n += s.m_what.capacity() + s.m_detail.capacity();
		for (const std::string& w : m_warnings)
			n += w.capacity();
		for (const uint8_vec& v : m_level_data)
			n += v.capacity();
		return n;
	}

	void texture_file_reader::release_decompressed_levels()
	{
		for (uint8_vec& v : m_level_data)
			uint8_vec().swap(v);
		m_decompressed_bytes = 0;
	}

	metadata_list texture_file_reader::get_image_metadata(uint32_t layer, uint32_t face, uint32_t level) const
	{
		metadata_list list;
		const int index = get_image_index(layer, face, level);
		if (index < 0)
		{
			BASISU_ASSERT_CALLER_ERROR();
			return list;
		}
		const texture_file_image im = get_image((uint32_t)index);
		switch (m_info.m_container)
		{
		case texture_container::cDDS:
			list.add_integer("dds.image.offset", (int64_t)im.m_offset);
			list.add_integer("dds.image.size", (int64_t)im.m_size);
			list.add_integer("dds.image.row_pitch", im.m_row_pitch);
			break;
		case texture_container::cKTX1:
		{
			const ktx1_level& lv = m_ktx1_levels[im.m_level];
			list.add_integer("ktx1.image.offset", (int64_t)im.m_offset);
			list.add_integer("ktx1.image.size", (int64_t)im.m_size);
			list.add_integer("ktx1.image.row_pitch", im.m_row_pitch);
			list.add_integer("ktx1.image.level_imageSize", lv.m_image_size);
			list.add_integer("ktx1.image.level_imageSize_offset", (int64_t)lv.m_size_word_ofs);
			list.add_integer("ktx1.image.cube_padding", lv.m_cube_padding);
			list.add_integer("ktx1.image.mip_padding", lv.m_mip_padding);
			break;
		}
		case texture_container::cKTX2:
		{
			const ktx2_level& lv = m_ktx2_levels[im.m_level];
			list.add_integer("ktx2.image.level_byte_offset", (int64_t)lv.m_byte_offset);
			list.add_integer("ktx2.image.level_byte_length", (int64_t)lv.m_byte_length);
			list.add_integer("ktx2.image.level_uncompressed_byte_length", (int64_t)lv.m_uncompressed_length);
			list.add_integer(im.m_in_level_buffer ? "ktx2.image.offset_in_level" : "ktx2.image.offset", (int64_t)im.m_offset);
			list.add_integer("ktx2.image.size", (int64_t)im.m_size);
			list.add_integer("ktx2.image.row_pitch", im.m_row_pitch);
			break;
		}
		case texture_container::cASTC:
		{
			const unpack_format_info& fi = get_unpack_format_info(m_info.m_format);
			list.add_integer("astc.image.blocks_x", (im.m_width + fi.m_block_width - 1) / fi.m_block_width);
			list.add_integer("astc.image.blocks_y", (im.m_height + fi.m_block_height - 1) / fi.m_block_height);
			list.add_integer("astc.image.offset", (int64_t)im.m_offset);
			break;
		}
		case texture_container::cPVR:
			list.add_integer("pvr.image.offset", (int64_t)im.m_offset);
			list.add_integer("pvr.image.size", (int64_t)im.m_size);
			list.add_integer("pvr.image.row_pitch", im.m_row_pitch);
			break;
		default:
			break;
		}
		return list;
	}

	// ---- DDS -----------------------------------------------------------------------------------------------------------------------------------
	// "DDS " + DDS_HEADER (124 bytes) [+ DDS_HEADER_DXT10 (20 bytes) when ddspf.dwFourCC is "DX10"], then every image: array element -> face ->
	// mip, no padding between images. Leniency as dds_transcoder (so a file never opens on one path and fails on the other): DX10 arraySize
	// 0 = 1, dwMipMapCount 0 = 1, uncompressed rows tight unless DDSD_PITCH declares exactly the DWORD-aligned pitch.

	// ---- Non-standard ETC/EAC/ATC DDS (plan section 30) --------------------------------------------------------------------------------------------
	// DDS defines no ETC, EAC or ATC formats, but two tools write them anyway. Only these exact patterns are recognized (every other unknown FourCC
	// stays an error), each with a warning that names the convention. Returns 1 (recognized: format, name, metadata and warning set; srgb set when
	// the FourCC says), 0 (not one of them) or -1 (err set: e.g. an etcpak file whose codec override has the wrong block size).
	int texture_reader_internal::recognize_nonstandard_dds(texture_file_reader& r, int& srgb, std::string& err)
	{
		const uint8_t* p = r.m_pData;		// r.m_data_size >= 128 (checked by read_dds())
		texture_file_info& info = r.m_info;
		const uint32_t fourcc = rd_le32(p + 84);

		// Compressonator (FourCC codes; its CLI 4.6 writes "ETC ", "ETC2", "ETCA", "ETCP", "ATC ", "ATCA", "ATCI"; "ETCS"/"ETCT"/"ETCU" are its sRGB
		// ETC2 RGB / RGBA / RGB A1 codes, in the CLI binary's FourCC write table next to ETC2 / ETCA / ETCP but not reachable from the CLI; kept by
		// owner decision, 2026-11-09). Its code table says the colorspace, so every code sets the label (sRGB for ETCS/T/U, linear for the rest, ATC
		// included, which has no sRGB variant), not a DX9 guess. The caller checked DDPF_FOURCC is the only pixel format flag.
		struct cmp_code { uint32_t m_fourcc; unpack_format m_fmt; int m_srgb; const char* m_pName; };
		static const cmp_code s_cmp[] =
		{
			{ 0x20435445, unpack_format::cETC1, 0, "ETC1" }, { 0x32435445, unpack_format::cETC2_RGB, 0, "ETC2 RGB" },
			{ 0x41435445, unpack_format::cETC2_RGBA, 0, "ETC2 RGBA" }, { 0x50435445, unpack_format::cETC2_RGB_A1, 0, "ETC2 RGB A1 (punch-through)" },
			{ 0x53435445, unpack_format::cETC2_RGB, 1, "ETC2 RGB sRGB" }, { 0x54435445, unpack_format::cETC2_RGBA, 1, "ETC2 RGBA sRGB" },
			{ 0x55435445, unpack_format::cETC2_RGB_A1, 1, "ETC2 RGB A1 sRGB" },
			{ 0x20435441, unpack_format::cATC_RGB, 0, "ATC RGB" }, { 0x41435441, unpack_format::cATC_RGBA_EXPLICIT, 0, "ATC RGBA explicit alpha" },
			{ 0x49435441, unpack_format::cATC_RGBA_INTERP, 0, "ATC RGBA interpolated alpha" }
		};
		for (const cmp_code& c : s_cmp)
		{
			if (c.m_fourcc != fourcc)
				continue;
			set_block_format(info, c.m_fmt);
			info.m_native_kind = native_format_kind::cD3DFMT;
			info.m_native_code = fourcc;
			const std::string cc = fourcc_to_string(fourcc);
			info.m_format_name = string_format("%s (Compressonator FourCC \"%s\", non-standard)", get_unpack_format_name(c.m_fmt), cc.c_str());
			srgb = c.m_srgb;
			r.m_metadata.add_string("dds.nonstandard", string_format("Compressonator FourCC \"%s\"", cc.c_str()));
			warn_workaround(r, string_format("non-standard DDS: %s stored with Compressonator's '%s' FourCC (DDS has no standard %s format); decoding it anyway", c.m_pName,
				cc.c_str(), (c.m_fmt >= unpack_format::cATC_RGB) ? "ATC" : "ETC"));
			return 1;
		}

		// etcpak (3d716e15, BlockData.cpp WriteDdsHeader()): for its ETC codecs it writes no FourCC (0) and, missing one pointer increment, the
		// rest of the header one DWORD early: the caps land in the A mask, dwCaps..dwCaps4 are 0 and dwReserved2 is 3 (the DX10 header's
		// resourceDimension). Everything else is fixed: dwFlags 0x1007 (0x21007 with mips), the linear size w*h/2 (doubled for its 16-byte codecs),
		// depth 0, zero reserved words, no other pixel format fields. Recognized only when every field matches.
		if (fourcc != 0)
			return 0;
		const uint32_t dw_flags = rd_le32(p + 8), height = rd_le32(p + 12), width = rd_le32(p + 16), linear = rd_le32(p + 20), depth = rd_le32(p + 24);
		const uint32_t mips = rd_le32(p + 28);
		bool match = (rd_le32(p + 4) == 124) && (depth == 0) && (mips >= 1) && (dw_flags == ((mips == 1) ? 0x1007u : 0x21007u)) && (rd_le32(p + 76) == 32) &&
			(rd_le32(p + 80) == 4) && (rd_le32(p + 104) == ((mips == 1) ? 0x1000u : 0x401008u)) && (rd_le32(p + 124) == 3);
		for (uint32_t ofs = 32; match && (ofs < 76); ofs += 4)
			match = !rd_le32(p + ofs);
		for (uint32_t ofs = 88; match && (ofs < 104); ofs += 4)
			match = !rd_le32(p + ofs);
		for (uint32_t ofs = 108; match && (ofs < 124); ofs += 4)
			match = !rd_le32(p + ofs);
		// The linear size, as etcpak computes it (32-bit: dimensions whose product doesn't fit aren't etcpak's).
		const uint64_t half = ((uint64_t)width * height) / 2;
		uint32_t block_bytes = 0;
		if (match && width && height && (((uint64_t)width * height) <= 0x7FFFFFFFull))
		{
			if (linear == half)
				block_bytes = 8;
			else if (linear == half * 2)
				block_bytes = 16;
		}
		if (!block_bytes)
			return 0;

		unpack_format fmt = r.m_params.m_etcpak_dds_format;
		const bool overridden = (fmt != unpack_format::cInvalid);
		if (!overridden)
			fmt = (block_bytes == 8) ? unpack_format::cETC2_RGB : unpack_format::cETC2_RGBA;
		else
		{
			const bool ok8 = (fmt == unpack_format::cETC1) || (fmt == unpack_format::cETC2_RGB) || (fmt == unpack_format::cEAC_R11);
			const bool ok16 = (fmt == unpack_format::cETC2_RGBA) || (fmt == unpack_format::cEAC_RG11);
			if ((block_bytes == 8) ? !ok8 : !ok16)
			{
				// The non-standard-file warning is always printed (on stdout, like every warning, even with -quiet), also when the file then fails (U5 review C4).
				warn_workaround(r, string_format("non-standard DDS (malformed, from etcpak): ETC data with FourCC 0 and the header shifted one DWORD, "
					"recording no codec, only %u bytes per block: the %u-byte etcpak codecs are %s", block_bytes, block_bytes,
					(block_bytes == 8) ? "etc1, etc2_rgb, etc2_r" : "etc2_rgba, etc2_rg"));
				err = string_format("DDS: etcpak's non-standard ETC DDS header says %u bytes per block; the requested codec %s isn't one of etcpak's %u-byte codecs (%s)",
					block_bytes, get_unpack_format_name(fmt), block_bytes, (block_bytes == 8) ? "ETC1, ETC2 RGB, EAC R11" : "ETC2 RGBA, EAC RG11");
				return -1;
			}
		}
		set_block_format(info, fmt);
		info.m_native_kind = native_format_kind::cD3DFMT;
		info.m_native_code = 0;
		info.m_format_name = string_format("%s (etcpak ETC DDS, FourCC 0, non-standard)", get_unpack_format_name(fmt));
		r.m_metadata.add_string("dds.nonstandard", "etcpak ETC header (FourCC 0)");
		r.m_metadata.add_integer("dds.nonstandard.bytes_per_block", block_bytes);
		// The warning (always printed, on stdout) says the file is malformed (etcpak's DDS writer has assert(false) for its ETC codecs,
		// so only Release builds of etcpak write these, and the header records no codec) and names the option, with the value to try.
		static const struct { unpack_format m_fmt; const char* m_pName; } s_etcpak_names[] = { { unpack_format::cETC1, "etc1" },
			{ unpack_format::cETC2_RGB, "etc2_rgb" }, { unpack_format::cEAC_R11, "etc2_r" }, { unpack_format::cETC2_RGBA, "etc2_rgba" },
			{ unpack_format::cEAC_RG11, "etc2_rg" } };
		const char* pOpt = "?";
		for (const auto& n : s_etcpak_names)
			if (n.m_fmt == fmt)
				pOpt = n.m_pName;
		std::string what;
		if (overridden)
			what = string_format("decoded as %s, as requested with -etcpak_dds_format %s", get_unpack_format_name(fmt), pOpt);
		else if (block_bytes == 8)
			what = string_format("decoded as %s (etcpak's etc1 and etc2_rgb codecs). If it's EAC R11 (etcpak's etc2_r), use -etcpak_dds_format etc2_r",
				get_unpack_format_name(fmt));
		else
			what = string_format("decoded as %s (etcpak's etc2_rgba codec). If it's EAC RG11 (etcpak's etc2_rg), use -etcpak_dds_format etc2_rg",
				get_unpack_format_name(fmt));
		warn_workaround(r, string_format("non-standard DDS (malformed, from etcpak): ETC data with FourCC 0 and the header shifted one DWORD. DDS has no "
			"standard ETC format, etcpak's own DDS writer has assert(false) for its ETC codecs (only Release builds of etcpak write these files), and the "
			"header records no codec, only %u bytes per block: %s (the choices: -etcpak_dds_format <etc1|etc2_rgb|etc2_r|etc2_rgba|etc2_rg>)", block_bytes, what.c_str()));
		return 1;
	}

	bool texture_reader_internal::read_dds(texture_file_reader& r, std::string& err)
	{
		const uint8_t* p = r.m_pData;
		texture_file_info& info = r.m_info;
		if (r.m_data_size < 128)
		{
			err = "DDS: file too small for the header (128 bytes)";
			return false;
		}
		const uint8_t* h = p + 4;
		const uint32_t dw_size = rd_le32(h + 0), dw_flags = rd_le32(h + 4), height = rd_le32(h + 8), width = rd_le32(h + 12);
		const uint32_t pitch_or_linear = rd_le32(h + 16), depth = rd_le32(h + 20), mip_count = rd_le32(h + 24);
		const uint8_t* pf = h + 72;
		const uint32_t pf_size = rd_le32(pf), pf_flags = rd_le32(pf + 4), fourcc = rd_le32(pf + 8), rgb_bits = rd_le32(pf + 12);
		const uint32_t rmask = rd_le32(pf + 16), gmask = rd_le32(pf + 20), bmask = rd_le32(pf + 24), amask = rd_le32(pf + 28);
		const uint32_t caps = rd_le32(h + 104), caps2 = rd_le32(h + 108), caps3 = rd_le32(h + 112), caps4 = rd_le32(h + 116);

		// Structure notes give what/where; the field values are in the file metadata.
		note(r, "DDS magic", 0, 4, "");
		note(r, "DDS_HEADER", 4, 124, string_format("dwSize %u", dw_size));
		note(r, "DDS_PIXELFORMAT", 76, 32, string_format("dwSize %u", pf_size));

		if (dw_size != 124)
		{
			err = string_format("DDS: DDS_HEADER.dwSize is %u (must be 124)", dw_size);
			return false;
		}
		if (pf_size != 32)
		{
			err = string_format("DDS: DDS_PIXELFORMAT.dwSize is %u (must be 32)", pf_size);
			return false;
		}
		// dwDepth counts only for volumes (DDSD_DEPTH or DDSCAPS2_VOLUME), as DirectXTex reads it: 2D files may hold garbage there.
		if ((caps2 & 0x200000) || ((dw_flags & 0x800000) && (depth > 1)))
		{
			err = "DDS: volume (3D) textures aren't supported";
			return false;
		}

		r.m_metadata.add_integer("dds.dwFlags", dw_flags, true);
		r.m_metadata.add_integer("dds.dwPitchOrLinearSize", pitch_or_linear);
		r.m_metadata.add_integer("dds.dwDepth", depth);
		r.m_metadata.add_integer("dds.dwMipMapCount", mip_count);
		r.m_metadata.add_integer("dds.ddspf.dwFlags", pf_flags, true);
		r.m_metadata.add_integer("dds.ddspf.dwFourCC", fourcc, true);
		if (fourcc_to_string(fourcc).size())
			r.m_metadata.add_string("dds.ddspf.dwFourCC.text", fourcc_to_string(fourcc));
		r.m_metadata.add_integer("dds.ddspf.dwRGBBitCount", rgb_bits);
		r.m_metadata.add_integer("dds.ddspf.dwRBitMask", rmask, true);
		r.m_metadata.add_integer("dds.ddspf.dwGBitMask", gmask, true);
		r.m_metadata.add_integer("dds.ddspf.dwBBitMask", bmask, true);
		r.m_metadata.add_integer("dds.ddspf.dwABitMask", amask, true);
		r.m_metadata.add_integer("dds.dwCaps", caps, true);
		r.m_metadata.add_integer("dds.dwCaps2", caps2, true);
		r.m_metadata.add_integer("dds.dwCaps3", caps3, true);
		r.m_metadata.add_integer("dds.dwCaps4", caps4, true);

		info.m_width = width;
		info.m_height = height;
		info.m_levels = mip_count ? mip_count : 1;
		info.m_layers = 1;
		info.m_faces = 1;

		uint64_t data_start = 128;
		int nonstd_srgb = -1;		// a non-standard FourCC that says sRGB (1) or linear (0); -1: none
		const bool dx10 = (pf_flags & 4) && (fourcc == 0x30315844);
		if (dx10)
		{
			if (r.m_data_size < 148)
			{
				err = "DDS: file too small for the DX10 header";
				return false;
			}
			const uint8_t* x = p + 128;
			const uint32_t dxgi = rd_le32(x), dim = rd_le32(x + 4), misc = rd_le32(x + 8), array_size = rd_le32(x + 12), misc2 = rd_le32(x + 16);
			note(r, "DDS_HEADER_DXT10", 128, 20, "");
			data_start = 148;
			r.m_metadata.add_integer("dds.dx10.resourceDimension", dim);
			r.m_metadata.add_integer("dds.dx10.miscFlag", misc, true);
			r.m_metadata.add_integer("dds.dx10.arraySize", array_size);
			r.m_metadata.add_integer("dds.dx10.miscFlags2", misc2, true);

			if (dim != 3)
			{
				err = string_format("DDS: DX10 resourceDimension %u (%s) isn't supported (only 2D textures, 3)", dim,
					(dim == 2) ? "1D" : ((dim == 4) ? "3D" : ((dim == 1) ? "buffer" : "unknown")));
				return false;
			}
			if (!array_size)
				warn(r, "DDS: DX10 arraySize is 0 (read as 1)");
			info.m_layers = array_size ? array_size : 1;
			info.m_is_array = (array_size > 1);
			info.m_faces = (misc & 4) ? 6 : 1;

			const format_map* pF = find_format(g_dxgi_formats, dxgi);
			if (!pF)
			{
				err = string_format("DDS: DXGI format %u isn't supported (typeless, integer, depth, video and the other non-color formats aren't)", dxgi);
				return false;
			}
			apply_format(info, *pF, native_format_kind::cDXGI, "DXGI", dxgi);
			info.m_color.m_dds_alpha_mode = (int)(misc2 & 7);
			info.m_premultiplied = ((misc2 & 7) == 2);
		}
		else
		{
			if (caps2 & 0x200)
			{
				if ((caps2 & 0xFC00) != 0xFC00)
				{
					err = string_format("DDS: partial cubemap (dwCaps2 0x%X: not all six faces) isn't supported", caps2);
					return false;
				}
				info.m_faces = 6;
			}

			// DX9 has no sRGB signal: the guess is sRGB for color formats, linear for 1-2 channel, float and signed data.
			info.m_srgb_is_guess = true;
			if (pf_flags & 4)
			{
				const format_map* pF = find_format(g_dds_fourccs, fourcc);
				if (pF)
				{
					apply_format(info, *pF, native_format_kind::cD3DFMT, "FourCC", fourcc);		// m_srgb: the DX9 guess below
					info.m_premultiplied = (fourcc == 0x32545844) || (fourcc == 0x34545844);	// DXT2, DXT4
				}
				else
				{
					// Plan section 30: the non-standard ETC/EAC/ATC conventions of Compressonator and etcpak (exact patterns only), else unsupported.
					const int ns = (pf_flags == 4) ? recognize_nonstandard_dds(r, nonstd_srgb, err) : 0;
					if (ns < 0)
						return false;
					if (!ns)
					{
						const std::string s = fourcc_to_string(fourcc);
						err = s.size() ? string_format("DDS: FourCC \"%s\" isn't supported", s.c_str()) : string_format("DDS: FourCC / D3DFMT %u isn't supported", fourcc);
						return false;
					}
				}
			}
			else
			{
				uint32_t kind;
				if (pf_flags & 0x40)
					kind = 0;			// DDPF_RGB
				else if (pf_flags & 0x20000)
					kind = 1;			// DDPF_LUMINANCE
				else if (pf_flags & 0x2)
					kind = 2;			// DDPF_ALPHA
				else
				{
					err = string_format("DDS: DDS_PIXELFORMAT.dwFlags 0x%X (YUV, bump map or unknown) isn't supported", pf_flags);
					return false;
				}
				const uint32_t eff_a = ((pf_flags & 1) || (kind == 2)) ? amask : 0;		// DDPF_ALPHAPIXELS
				if (amask && !eff_a)
					warn(r, string_format("DDS: alpha mask 0x%X without DDPF_ALPHAPIXELS (ignored, as the DDS spec says; some loaders read it)", amask));
				const dds_mask_layout* pM = nullptr;
				for (const dds_mask_layout& m : g_dds_masks)
					if ((m.m_flags_kind == kind) && (m.m_bits == rgb_bits) && (m.m_r == ((kind == 2) ? 0 : rmask)) && (m.m_g == ((kind == 0) ? gmask : 0)) &&
						(m.m_b == ((kind == 0) ? bmask : 0)) && (m.m_a == eff_a))
					{
						pM = &m;
						break;
					}
				if (!pM)
				{
					err = string_format("DDS: the %u-bit pixel layout (masks R 0x%X G 0x%X B 0x%X A 0x%X) isn't supported", rgb_bits, rmask, gmask, bmask, eff_a);
					return false;
				}
				set_layout(info, pM->m_ufmt);
				if (pM->m_d3dx_reversed)
					warn_workaround(r, string_format("DDS: 10:10:10:2 masks R 0x%X B 0x%X: decoded as D3DX/DirectXTex write and read them (R and B the other way round to "
						"the masks; a workaround for legacy DX9-era files)", rmask, bmask));
				info.m_native_kind = native_format_kind::cDDSMasks;
				info.m_native_code = rgb_bits;
				set_format_name(info, pM->m_pName, "masks, bits", rgb_bits);
			}

			const unpack_format_info& fi = get_unpack_format_info(info.m_format);
			bool color8 = (info.m_format != unpack_format::cUncompressed) ? (!fi.m_signed && !fi.m_hdr && (fi.m_channels != channel_set::cR) && (fi.m_channels != channel_set::cRG)) : false;
			if (info.m_format == unpack_format::cUncompressed)
			{
				const uncompressed_layout_props props = get_uncompressed_layout_props(info.m_layout);
				color8 = (props.m_kind == unpacked_kind::cLDR8) && (props.m_channels != channel_set::cR) && (props.m_channels != channel_set::cRG) &&
					(props.m_channels != channel_set::cA);
			}
			info.m_srgb = color8;
			if (nonstd_srgb >= 0)
			{
				// Compressonator's sRGB ETC2 FourCCs say it.
				info.m_srgb = (nonstd_srgb != 0);
				info.m_srgb_is_guess = false;
			}
		}

		if (!check_dims(r, err))
			return false;

		// Uncompressed rows: tight, unless DDSD_PITCH declares exactly the DWORD-aligned pitch of level 0 (legacy D3DX), then every level's rows are
		// DWORD aligned. Any other declared pitch is ignored (as dds_transcoder and DirectXTex do).
		uint32_t row_align = 1;
		if ((info.m_format == unpack_format::cUncompressed) && (dw_flags & 0x8))
		{
			const uint64_t tight = (uint64_t)width * info.m_layout.m_bytes_per_pixel, aligned = (tight + 3) & ~3ull;
			if ((pitch_or_linear == aligned) && (aligned != tight))
				row_align = 4;
			else if (pitch_or_linear != tight)
				warn(r, string_format("DDS: DDSD_PITCH declares a pitch of %u bytes for a %llu byte row (ignored: rows are read tight)", pitch_or_linear,
					(unsigned long long)tight));
		}

		if (!setup_levels(r, row_align, err))
			return false;

		// Images: array element -> face -> mip, tight. Each (element, face) holds a whole mip chain, so level L of image i is at
		// data_start + i * chain + (the sizes of levels 0..L-1).
		uint64_t chain = 0;
		for (uint32_t level = 0; level < info.m_levels; level++)
		{
			r.m_levels[level].m_offset = data_start + chain;
			chain += r.m_levels[level].m_size;
		}
		for (uint32_t level = 0; level < info.m_levels; level++)
			r.m_levels[level].m_stride = chain;
		const uint64_t n = (uint64_t)info.m_layers * info.m_faces, avail = r.m_data_size - data_start;
		if ((chain > avail) || (n > avail / chain))
		{
			err = string_format("DDS: file truncated: %llu mip chains of %llu bytes don't fit in the %llu bytes after the header", (unsigned long long)n,
				(unsigned long long)chain, (unsigned long long)avail);
			return false;
		}
		note(r, "DDS image data", data_start, n * chain, string_format("%u images, rows %s", r.m_num_images, (row_align == 4) ? "DWORD aligned" : "tight"));
		check_trailing(r, data_start + n * chain);
		return true;
	}

	// ---- KTX1 ----------------------------------------------------------------------------------------------------------------------------------
	// 64-byte header (either byte order, by the endianness word), key/value data, then per mip level: imageSize (u32), the level's images
	// (array element -> face), each level padded to 4 bytes. A non-array cubemap's imageSize is one face, and each face is padded to 4 bytes
	// (cubePadding). Uncompressed rows are padded to 4 bytes (GL_UNPACK_ALIGNMENT 4).

	// GL enums used below.
	enum
	{
		GLR_RED = 0x1903, GLR_RG = 0x8227, GLR_RGB = 0x1907, GLR_RGBA = 0x1908, GLR_BGR = 0x80E0, GLR_BGRA = 0x80E1, GLR_ALPHA = 0x1906, GLR_LUMINANCE = 0x1909,
		GLR_LUMINANCE_ALPHA = 0x190A,
		GLR_BYTE = 0x1400, GLR_UNSIGNED_BYTE = 0x1401, GLR_SHORT = 0x1402, GLR_UNSIGNED_SHORT = 0x1403, GLR_INT = 0x1404, GLR_UNSIGNED_INT = 0x1405,
		GLR_FLOAT = 0x1406, GLR_HALF_FLOAT = 0x140B, GLR_HALF_FLOAT_OES = 0x8D61
	};

	// KTX1 uncompressed data (map_gl_uncompressed()): packed glTypes, then one component per type unit (the channel order from glFormat, the
	// numeric kind from glType). find_unnamed_reader_format_codes() walks these too.
	struct gl_packed_row { uint32_t m_type, m_format; uncompressed_format m_ufmt; };
	static const gl_packed_row g_gl_packed[] =
	{
		{ 0x8032, GLR_RGB, uncompressed_format::cR3G3B2_PACK8 }, { 0x8362, GLR_RGB, uncompressed_format::cB2G3R3_PACK8 },
		{ 0x8363, GLR_RGB, uncompressed_format::cR5G6B5_PACK16 }, { 0x8363, GLR_BGR, uncompressed_format::cB5G6R5_PACK16 },
		{ 0x8364, GLR_RGB, uncompressed_format::cB5G6R5_PACK16 }, { 0x8364, GLR_BGR, uncompressed_format::cR5G6B5_PACK16 },
		{ 0x8033, GLR_RGBA, uncompressed_format::cR4G4B4A4_PACK16 }, { 0x8033, GLR_BGRA, uncompressed_format::cB4G4R4A4_PACK16 },
		{ 0x8365, GLR_RGBA, uncompressed_format::cA4B4G4R4_PACK16 }, { 0x8365, GLR_BGRA, uncompressed_format::cA4R4G4B4_PACK16 },
		{ 0x8034, GLR_RGBA, uncompressed_format::cR5G5B5A1_PACK16 }, { 0x8034, GLR_BGRA, uncompressed_format::cB5G5R5A1_PACK16 },
		{ 0x8366, GLR_RGBA, uncompressed_format::cA1B5G5R5_PACK16 }, { 0x8366, GLR_BGRA, uncompressed_format::cA1R5G5B5_PACK16 },
		{ 0x8035, GLR_RGBA, uncompressed_format::cR8G8B8A8_PACK32 }, { 0x8035, GLR_BGRA, uncompressed_format::cB8G8R8A8_PACK32 },
		{ 0x8367, GLR_RGBA, uncompressed_format::cA8B8G8R8_PACK32 }, { 0x8367, GLR_BGRA, uncompressed_format::cA8R8G8B8_PACK32 },
		{ 0x8036, GLR_RGBA, uncompressed_format::cR10G10B10A2_PACK32 }, { 0x8036, GLR_BGRA, uncompressed_format::cB10G10R10A2_PACK32 },
		{ 0x8368, GLR_RGBA, uncompressed_format::cA2B10G10R10_PACK32 }, { 0x8368, GLR_BGRA, uncompressed_format::cA2R10G10B10_PACK32 },
		{ 0x8C3B, GLR_RGB, uncompressed_format::cB10G11R11_UFLOAT_PACK32 }, { 0x8C3E, GLR_RGB, uncompressed_format::cE5B9G9R9_UFLOAT_PACK32 }
	};
	static const uint32_t g_gl_formats[] = { GLR_RED, GLR_RG, GLR_RGB, GLR_BGR, GLR_RGBA, GLR_BGRA, GLR_LUMINANCE, GLR_ALPHA, GLR_LUMINANCE_ALPHA };
	static constexpr uint32_t cNumGLFormats = (uint32_t)std::size(g_gl_formats);
	struct gl_type_row { uint32_t m_type; uncompressed_format m_rows[cNumGLFormats]; };
	static const gl_type_row g_gl_types[] =
	{
		{ GLR_UNSIGNED_BYTE, { uncompressed_format::cR8_UNORM, uncompressed_format::cR8G8_UNORM, uncompressed_format::cR8G8B8_UNORM, uncompressed_format::cB8G8R8_UNORM,
			uncompressed_format::cR8G8B8A8_UNORM, uncompressed_format::cB8G8R8A8_UNORM, uncompressed_format::cL8_UNORM, uncompressed_format::cA8_UNORM, uncompressed_format::cL8A8_UNORM } },
		{ GLR_BYTE, { uncompressed_format::cR8_SNORM, uncompressed_format::cR8G8_SNORM, uncompressed_format::cR8G8B8_SNORM, uncompressed_format::cB8G8R8_SNORM,
			uncompressed_format::cR8G8B8A8_SNORM, uncompressed_format::cB8G8R8A8_SNORM, uncompressed_format::cTotal, uncompressed_format::cTotal, uncompressed_format::cTotal } },
		{ GLR_UNSIGNED_SHORT, { uncompressed_format::cR16_UNORM, uncompressed_format::cR16G16_UNORM, uncompressed_format::cR16G16B16_UNORM, uncompressed_format::cB16G16R16_UNORM,
			uncompressed_format::cR16G16B16A16_UNORM, uncompressed_format::cB16G16R16A16_UNORM, uncompressed_format::cL16_UNORM, uncompressed_format::cA16_UNORM, uncompressed_format::cL16A16_UNORM } },
		{ GLR_SHORT, { uncompressed_format::cR16_SNORM, uncompressed_format::cR16G16_SNORM, uncompressed_format::cR16G16B16_SNORM, uncompressed_format::cB16G16R16_SNORM,
			uncompressed_format::cR16G16B16A16_SNORM, uncompressed_format::cB16G16R16A16_SNORM, uncompressed_format::cTotal, uncompressed_format::cTotal, uncompressed_format::cTotal } },
		{ GLR_HALF_FLOAT, { uncompressed_format::cR16_SFLOAT, uncompressed_format::cR16G16_SFLOAT, uncompressed_format::cR16G16B16_SFLOAT, uncompressed_format::cB16G16R16_SFLOAT,
			uncompressed_format::cR16G16B16A16_SFLOAT, uncompressed_format::cB16G16R16A16_SFLOAT, uncompressed_format::cL16_SFLOAT, uncompressed_format::cA16_SFLOAT,
			uncompressed_format::cL16A16_SFLOAT } },
		{ GLR_HALF_FLOAT_OES, { uncompressed_format::cR16_SFLOAT, uncompressed_format::cR16G16_SFLOAT, uncompressed_format::cR16G16B16_SFLOAT, uncompressed_format::cB16G16R16_SFLOAT,
			uncompressed_format::cR16G16B16A16_SFLOAT, uncompressed_format::cB16G16R16A16_SFLOAT, uncompressed_format::cL16_SFLOAT, uncompressed_format::cA16_SFLOAT,
			uncompressed_format::cL16A16_SFLOAT } },
		{ GLR_FLOAT, { uncompressed_format::cR32_SFLOAT, uncompressed_format::cR32G32_SFLOAT, uncompressed_format::cR32G32B32_SFLOAT, uncompressed_format::cB32G32R32_SFLOAT,
			uncompressed_format::cR32G32B32A32_SFLOAT, uncompressed_format::cB32G32R32A32_SFLOAT, uncompressed_format::cL32_SFLOAT, uncompressed_format::cA32_SFLOAT,
			uncompressed_format::cL32A32_SFLOAT } }
	};

	// KTX1 packed internal formats written with glType UNSIGNED_BYTE by PVRTexTool (read_ktx1()).
	struct gl_packed_internal_row { uint32_t m_internal, m_format, m_type; uncompressed_format m_ufmt; };
	static const gl_packed_internal_row g_gl_packed_internal[] =
	{
		{ 0x8056, GLR_RGBA, 0x8033, uncompressed_format::cR4G4B4A4_PACK16 },	// GL_RGBA4: UNSIGNED_SHORT_4_4_4_4
		{ 0x8057, GLR_RGBA, 0x8034, uncompressed_format::cR5G5B5A1_PACK16 },	// GL_RGB5_A1: UNSIGNED_SHORT_5_5_5_1
		{ 0x8D62, GLR_RGB, 0x8363, uncompressed_format::cR5G6B5_PACK16 }		// GL_RGB565: UNSIGNED_SHORT_5_6_5
	};

	// Maps (glFormat, glType) to a layout. Returns false (err set) for unsupported combinations.
	static bool map_gl_uncompressed(uint32_t gl_format, uint32_t gl_type, uncompressed_format& ufmt, std::string& err)
	{
		for (const gl_packed_row& pr : g_gl_packed)
			if ((pr.m_type == gl_type) && (pr.m_format == gl_format))
			{
				ufmt = pr.m_ufmt;
				return true;
			}

		// Integer formats (glFormat *_INTEGER) and integer types without a normalized meaning.
		if (((gl_format >= 0x8D94) && (gl_format <= 0x8D9D)) || (gl_format == 0x8228) || (gl_type == GLR_INT) || (gl_type == GLR_UNSIGNED_INT))
		{
			err = string_format("KTX1: integer data (glFormat 0x%X, glType 0x%X) isn't supported", gl_format, gl_type);
			return false;
		}

		// One component per type unit: the channel order from glFormat, the numeric kind from glType.
		for (const gl_type_row& tr : g_gl_types)
		{
			if (tr.m_type != gl_type)
				continue;
			for (uint32_t i = 0; i < cNumGLFormats; i++)
				if ((g_gl_formats[i] == gl_format) && (tr.m_rows[i] != uncompressed_format::cTotal))
				{
					ufmt = tr.m_rows[i];
					return true;
				}
		}
		err = string_format("KTX1: uncompressed glFormat 0x%X with glType 0x%X isn't supported", gl_format, gl_type);
		return false;
	}

	bool texture_reader_internal::read_ktx1(texture_file_reader& r, std::string& err)
	{
		const uint8_t* p = r.m_pData;
		texture_file_info& info = r.m_info;
		if (r.m_data_size < 64)
		{
			err = "KTX1: file too small for the header (64 bytes)";
			return false;
		}
		const uint32_t endian = rd_le32(p + 12);
		bool swap;
		if (endian == 0x04030201)
			swap = false;
		else if (endian == 0x01020304)
			swap = true;
		else
		{
			err = string_format("KTX1: bad endianness word 0x%08X", endian);
			return false;
		}
		info.m_big_endian = swap;

		const uint32_t gl_type = rd32(p + 16, swap), gl_type_size = rd32(p + 20, swap), gl_format = rd32(p + 24, swap), gl_internal = rd32(p + 28, swap);
		const uint32_t gl_base = rd32(p + 32, swap), width = rd32(p + 36, swap), height = rd32(p + 40, swap), depth = rd32(p + 44, swap);
		const uint32_t num_array = rd32(p + 48, swap), num_faces = rd32(p + 52, swap), num_mips = rd32(p + 56, swap), kvd_bytes = rd32(p + 60, swap);

		note(r, "KTX1 header", 0, 64, string_format("endianness 0x%08X", endian));

		r.m_metadata.add_integer("ktx1.glTypeSize", gl_type_size);
		r.m_metadata.add_integer("ktx1.glBaseInternalFormat", gl_base, true);
		r.m_metadata.add_integer("ktx1.pixelDepth", depth);
		r.m_metadata.add_integer("ktx1.numberOfArrayElements", num_array);
		r.m_metadata.add_integer("ktx1.numberOfMipmapLevels", num_mips);
		r.m_metadata.add_integer("ktx1.bytesOfKeyValueData", kvd_bytes);

		if (!height)
		{
			err = "KTX1: 1D textures (pixelHeight 0) aren't supported";
			return false;
		}
		if (depth > 1)
		{
			err = string_format("KTX1: 3D textures (pixelDepth %u) aren't supported", depth);
			return false;
		}
		if (depth == 1)
			warn(r, "KTX1: pixelDepth is 1 (read as a 2D texture; 2D textures use 0)");

		info.m_width = width;
		info.m_height = height;
		info.m_layers = num_array ? num_array : 1;
		info.m_is_array = (num_array != 0);
		info.m_faces = num_faces;
		info.m_levels = num_mips ? num_mips : 1;
		if (!num_mips)
			warn(r, "KTX1: numberOfMipmapLevels is 0 (generate mips at load time): reading the one stored level");

		// Format.
		info.m_native_kind = native_format_kind::cGL;
		info.m_native_code = gl_internal;
		info.m_native_code2 = gl_format;
		info.m_native_code3 = gl_type;
		if (!gl_type)
		{
			// Compressed: glType and glFormat are 0.
			if (gl_format)
				warn(r, string_format("KTX1: compressed data with glFormat 0x%X (should be 0)", gl_format));
			const format_map* pF = find_format(g_gl_compressed, gl_internal);
			const uint32_t astc = gl_internal - ((gl_internal >= 0x93D0) ? 0x93D0 : 0x93B0);
			if (pF)
				apply_format(info, *pF, native_format_kind::cGL, "GL", gl_internal);
			else if ((gl_internal >= 0x93B0) && (astc < cNumASTCSizes))
			{
				set_block_format(info, get_astc_unpack_format(g_astc_sizes[astc][0], g_astc_sizes[astc][1]));
				info.m_srgb = (gl_internal >= 0x93D0);
				info.m_astc_hdr = info.m_srgb ? 0 : -1;	// GL has no HDR enums: the linear ones carry LDR or HDR blocks
				info.m_format_name = string_format("%s (GL %s 0x%X)", get_unpack_format_name(info.m_format),
					info.m_srgb ? "COMPRESSED_SRGB8_ALPHA8_ASTC" : "COMPRESSED_RGBA_ASTC", gl_internal);
			}
			else
			{
				err = string_format("KTX1: compressed glInternalFormat 0x%X isn't supported", gl_internal);
				return false;
			}
		}
		else
		{
			uncompressed_format uf = uncompressed_format::cTotal;
			if (!map_gl_uncompressed(gl_format, gl_type, uf, err))
				return false;
			set_layout(info, uf);
			// sRGB: the sized SRGB8 / SRGB8_ALPHA8 internal formats or the unsized SRGB / SRGB_ALPHA ones.
			info.m_srgb = (gl_internal == 0x8C41) || (gl_internal == 0x8C43) || (gl_internal == 0x8C40) || (gl_internal == 0x8C42);
			info.m_format_name = string_format("%s (GL internalFormat %s, format %s, type %s)", info.m_layout.m_pName, gl_hex_name(gl_internal,
				get_gl_internal_format_name(gl_internal)).c_str(), gl_hex_name(gl_format, get_gl_format_name(gl_format)).c_str(),
				gl_hex_name(gl_type, get_gl_type_name(gl_type)).c_str());

			// Big-endian data: swap each component (glTypeSize) or each packed word.
			if (swap)
			{
				const uint32_t unit = info.m_layout.m_packed ? info.m_layout.m_bytes_per_pixel : (info.m_layout.m_fields[0].m_bits / 8u);
				if (gl_type_size != unit)
					warn(r, string_format("KTX1: glTypeSize is %u, expected %u for this type (swapping by %u)", gl_type_size, unit, unit));
				info.m_layout.m_swap_size = (unit > 1) ? unit : 0;
			}
		}

		if (!check_dims(r, err))
			return false;
		if ((uint64_t)kvd_bytes > r.m_data_size - 64)
		{
			err = string_format("KTX1: bytesOfKeyValueData (%u) runs past the end of the file", kvd_bytes);
			return false;
		}

		// Workaround (owner decision, plan section 27): PVRTexTool writes its packed 16-bit formats to KTX1 with glType UNSIGNED_BYTE (the KTX
		// 1.1 spec says glType is the data type, e.g. UNSIGNED_SHORT_4_4_4_4), so imageSize is half what glType/glFormat describe. Only when
		// the sized glInternalFormat is a packed one, level 0's imageSize is too small for the file as written (the spec reading fails) and it
		// matches the packed size exactly, read the data as GL's packed type for that internal format, with a warning. A spec-valid file
		// always takes the literal path (e.g. 1 pixel wide: the 4-byte-aligned row is the same size either way). Only GL_RGBA4 is confirmed
		// from a real PVRTexTool file; GL_RGB5_A1 and GL_RGB565 are by analogy. (GL_RGB10_A2 can't be told apart: its size equals RGBA8's.)
		if ((gl_type == GLR_UNSIGNED_BYTE) && ((uint64_t)kvd_bytes + 68 <= r.m_data_size))
		{
			for (const gl_packed_internal_row& pi : g_gl_packed_internal)
			{
				if ((pi.m_internal != gl_internal) || (pi.m_format != gl_format))
					continue;
				// Level 0's expected imageSize with a layout (UINT64_MAX when the row pitch doesn't fit).
				auto level0_size = [&](const uncompressed_layout& l) -> uint64_t
				{
					uint64_t face_size = 0;
					uint32_t pitch = 0;
					if (!calc_image_size(unpack_format::cUncompressed, l, info.m_width, info.m_height, 4, face_size, pitch))
						return UINT64_MAX;
					if (info.m_is_cubemap && !info.m_is_array)
						return face_size;
					const uint64_t n = (uint64_t)info.m_layers * info.m_faces;
					return (face_size > (UINT64_MAX / n)) ? UINT64_MAX : (face_size * n);
				};
				const uint32_t image_size = rd32(p + 64 + kvd_bytes, swap);
				if ((image_size < level0_size(info.m_layout)) && (image_size == level0_size(get_uncompressed_layout(pi.m_ufmt))))
				{
					set_layout(info, pi.m_ufmt);
					warn_workaround(r, string_format("KTX1: glType UNSIGNED_BYTE with packed glInternalFormat 0x%X and a packed-size imageSize: read as glType 0x%X "
						"(a workaround for a PVRTexTool KTX1 bug, confirmed for GL_RGBA4)", gl_internal, pi.m_type));
					info.m_format_name = string_format("%s (GL internalFormat %s, format %s, type %s read as %s)", info.m_layout.m_pName,
						gl_hex_name(gl_internal, get_gl_internal_format_name(gl_internal)).c_str(), gl_hex_name(gl_format, get_gl_format_name(gl_format)).c_str(),
						gl_hex_name(gl_type, get_gl_type_name(gl_type)).c_str(), gl_hex_name(pi.m_type, get_gl_type_name(pi.m_type)).c_str());
					if (swap)
						info.m_layout.m_swap_size = 2;
				}
				break;
			}
		}

		// Key/value data.
		if (kvd_bytes)
			note(r, "KTX1 key/value data", 64, kvd_bytes, "");
		if (!parse_kvd(r, 64, kvd_bytes, swap, false, err))
			return false;

		if (!setup_levels(r, 4, err))
			return false;
		if (!r.m_ktx1_levels.try_resize(info.m_levels))
		{
			err = "out of memory";
			return false;
		}

		const bool cube_non_array = info.m_is_cubemap && !info.m_is_array;
		uint64_t ofs = 64ull + kvd_bytes;
		for (uint32_t level = 0; level < info.m_levels; level++)
		{
			if (r.m_data_size - minimum<uint64_t>(ofs, r.m_data_size) < 4)
			{
				err = string_format("KTX1: file truncated before the imageSize of level %u", level);
				return false;
			}
			const uint32_t image_size = rd32(p + ofs, swap);
			texture_file_reader::ktx1_level& lv = r.m_ktx1_levels[level];
			lv.m_image_size = image_size;
			lv.m_size_word_ofs = ofs;
			ofs += 4;

			texture_file_reader::level_desc& ld = r.m_levels[level];
			const uint64_t face_size = ld.m_size;
			const uint64_t expected = cube_non_array ? face_size : face_size * info.m_layers * info.m_faces;
			if (image_size < expected)
			{
				err = string_format("KTX1: level %u imageSize is %u bytes, the level needs %llu", level, image_size, (unsigned long long)expected);
				return false;
			}
			if (image_size > expected)
				warn(r, string_format("KTX1: level %u imageSize is %u bytes, %llu more than the level needs (skipped)", level, image_size,
					(unsigned long long)(image_size - expected)));

			const uint64_t level_start = ofs;
			ld.m_offset = ofs;
			if (cube_non_array)
			{
				// imageSize is one face; each face is followed by cubePadding to 4 bytes.
				lv.m_cube_padding = (4 - (image_size & 3)) & 3;
				ld.m_stride = (uint64_t)image_size + lv.m_cube_padding;
				ofs += 6 * ld.m_stride;
			}
			else
			{
				ld.m_stride = face_size;
				ofs += image_size;
			}
			// mipPadding: the level data padded to 4 bytes.
			lv.m_mip_padding = (uint32_t)((4 - ((ofs - level_start) & 3)) & 3);
			ofs += lv.m_mip_padding;
			note(r, string_format("KTX1 level %u (imageSize at %llu)", level, (unsigned long long)lv.m_size_word_ofs).c_str(), lv.m_size_word_ofs,
				ofs - lv.m_size_word_ofs, string_format("imageSize %u, cubePadding %u, mipPadding %u", image_size, lv.m_cube_padding, lv.m_mip_padding));
			if (ofs > r.m_data_size)
			{
				// The last level's padding may be missing; the images themselves are checked by finish_images().
				if ((level + 1 == info.m_levels) && (ofs - lv.m_mip_padding - (cube_non_array ? lv.m_cube_padding : 0) <= r.m_data_size))
				{
					warn(r, "KTX1: the file ends before the last level's padding");
					ofs = r.m_data_size;
				}
				else
				{
					err = string_format("KTX1: file truncated in level %u", level);
					return false;
				}
			}
		}
		check_trailing(r, ofs);
		return true;
	}

	// ---- KTX2 ----------------------------------------------------------------------------------------------------------------------------------
	// 80-byte header, the level index (24 bytes per level, entry 0 = mip 0), DFD, key/value data, optional supercompression global data, then
	// the levels (stored smallest first; their offsets come from the index). A level is its layers -> faces, tight. Supercompression: none,
	// Zstandard (2) or ZLIB (3), one stream per level, decompressed on demand (get_image_data()). Basis Universal files (vkFormat 0, BasisLZ and
	// the other Basis schemes) are the transcoder's.

	// The DFD color model a vkFormat must declare, and its texel block.
	static uint32_t ktx2_expected_model(unpack_format fmt)
	{
		switch (fmt)
		{
		case unpack_format::cBC1: case unpack_format::cBC1_RGB: return 128;
		case unpack_format::cBC2: return 129;
		case unpack_format::cBC3: return 130;
		case unpack_format::cBC4: case unpack_format::cBC4_SNORM: return 131;
		case unpack_format::cBC5: case unpack_format::cBC5_SNORM: return 132;
		case unpack_format::cBC6H_UF16: case unpack_format::cBC6H_SF16: return 133;
		case unpack_format::cBC7: return 134;
		case unpack_format::cETC2_RGB: case unpack_format::cETC2_RGB_A1: case unpack_format::cETC2_RGBA: case unpack_format::cEAC_R11: case unpack_format::cEAC_R11_SNORM:
		case unpack_format::cEAC_RG11: case unpack_format::cEAC_RG11_SNORM: return 161;
		case unpack_format::cPVRTC1_4_RGBA: case unpack_format::cPVRTC1_2_RGBA: return 164;
		case unpack_format::cPVRTC2_4_RGBA: return 165;
		case unpack_format::cUncompressed: return 1;
		default: break;
		}
		return unpack_format_is_astc(fmt) ? 162 : 0;
	}

	bool texture_reader_internal::read_ktx2(texture_file_reader& r, std::string& err)
	{
		const uint8_t* p = r.m_pData;
		texture_file_info& info = r.m_info;
		if (r.m_data_size < 80)
		{
			err = "KTX2: file too small for the header (80 bytes)";
			return false;
		}
		const uint32_t vk = rd_le32(p + 12), type_size = rd_le32(p + 16), width = rd_le32(p + 20), height = rd_le32(p + 24), depth = rd_le32(p + 28);
		const uint32_t layer_count = rd_le32(p + 32), face_count = rd_le32(p + 36), level_count = rd_le32(p + 40), scheme = rd_le32(p + 44);
		const uint32_t dfd_ofs = rd_le32(p + 48), dfd_len = rd_le32(p + 52), kvd_ofs = rd_le32(p + 56), kvd_len = rd_le32(p + 60);
		const uint64_t sgd_ofs = rd_le64(p + 64), sgd_len = rd_le64(p + 72);

		note(r, "KTX2 header", 0, 80, "");

		r.m_metadata.add_integer("ktx2.typeSize", type_size);
		r.m_metadata.add_integer("ktx2.pixelDepth", depth);
		r.m_metadata.add_integer("ktx2.layerCount", layer_count);
		r.m_metadata.add_integer("ktx2.levelCount", level_count);
		r.m_metadata.add_integer("ktx2.dfdByteOffset", dfd_ofs);
		r.m_metadata.add_integer("ktx2.dfdByteLength", dfd_len);
		r.m_metadata.add_integer("ktx2.kvdByteOffset", kvd_ofs);
		r.m_metadata.add_integer("ktx2.kvdByteLength", kvd_len);
		r.m_metadata.add_integer("ktx2.sgdByteOffset", (int64_t)sgd_ofs);
		r.m_metadata.add_integer("ktx2.sgdByteLength", (int64_t)sgd_len);

		// 1D and 3D textures aren't supported (any format).
		const auto check_2d = [&]() -> bool
		{
			if (!height)
			{
				err = "KTX2: 1D textures (pixelHeight 0) aren't supported";
				return false;
			}
			if (depth)
			{
				err = string_format("KTX2: 3D textures (pixelDepth %u) aren't supported", depth);
				return false;
			}
			return true;
		};

		// The DFD's size rules, the same checks as ktx2_transcoder::init() (shared by the Basis Universal route and the others): the DFD lies in the
		// file and holds at least its dfdTotalSize word; KTX 2.0 sections 3.9.2 and 3.10.4: "dfdByteLength must equal dfdTotalSize"; section
		// 3.10.4: "If dfdTotalSize != kvdByteOffset - dfdByteOffset the file is invalid", checked only when there's key/value data
		// (kvdByteOffset is 0 without it, section 3.9.3), with the same 32-bit wrapping subtraction as the transcoder and xuastc-dec
		// (DfdTotalSizeMismatch, DfdKvdGap).
		const auto check_dfd_sizes = [&]() -> bool
		{
			if (!dfd_len || (dfd_ofs > r.m_data_size) || (dfd_len > r.m_data_size - dfd_ofs) || (dfd_len < 4))
			{
				err = string_format("KTX2: missing or truncated DFD (offset %u, %u bytes)", dfd_ofs, dfd_len);
				return false;
			}
			const uint32_t total = rd_le32(p + dfd_ofs);
			if (total != dfd_len)
			{
				err = string_format("KTX2: dfdTotalSize is %u, but dfdByteLength is %u (KTX2 sections 3.9.2 and 3.10.4: they must be equal)", total, dfd_len);
				return false;
			}
			if (kvd_len && (total != (uint32_t)(kvd_ofs - dfd_ofs)))
			{
				err = string_format("KTX2: dfdTotalSize is %u, but kvdByteOffset - dfdByteOffset is %u (KTX2 section 3.10.4: they must be equal)", total,
					(uint32_t)(kvd_ofs - dfd_ofs));
				return false;
			}
			return true;
		};

		// Key/value data: KTX2 3.11's structure (bounds, entries, padding, unique keys), like ktx2_transcoder::read_key_values().
		const auto read_kvd = [&]() -> bool
		{
			// The same offset checks as ktx2_transcoder::read_key_values(): kvdByteOffset must be 0 when kvdByteLength is 0 (KTX 2.0 section
			// 3.9.3), and key/value data can't start inside the 80 byte header (it would overlap the header's fields).
			if (!kvd_len)
			{
				if (kvd_ofs)
				{
					err = string_format("KTX2: kvdByteOffset is %u but kvdByteLength is 0 (the offset must be 0 when there's no key/value data)", kvd_ofs);
					return false;
				}
				return true;
			}
			if (kvd_ofs < 80)
			{
				err = string_format("KTX2: kvdByteOffset %u (%u bytes) is inside the 80 byte header", kvd_ofs, kvd_len);
				return false;
			}
			if ((kvd_ofs > r.m_data_size) || (kvd_len > r.m_data_size - kvd_ofs))
			{
				err = string_format("KTX2: key/value data (offset %u, %u bytes) runs past the end of the file", kvd_ofs, kvd_len);
				return false;
			}
			note(r, "KTX2 key/value data", kvd_ofs, kvd_len, "");
			return parse_kvd(r, kvd_ofs, kvd_len, false, true, err);
		};

		if (!vk || (scheme == 1) || (scheme >= 4))
		{
			// A Basis Universal texture is always the transcoder's, but a malformed header or key/value data gets its specific error first (the same structure
			// checks as every other file, incl. KTX2 3.7's full mip chain, plus a Basis texture's square cubemap faces and typeSize 1), so a
			// caller that falls back to this error says why the file is bad, not just "read it with the transcoder".
			if (!check_2d())
				return false;
			if ((face_count == 6) && width && height && (width != height))
			{
				err = string_format("KTX2: cubemap faces aren't square (%ux%u)", width, height);
				return false;
			}
			if (type_size != 1)
			{
				err = string_format("KTX2: typeSize is %u, a Basis Universal texture's must be 1", type_size);
				return false;
			}
			info.m_width = width;
			info.m_height = height;
			info.m_layers = layer_count ? layer_count : 1;
			info.m_faces = face_count;
			info.m_levels = level_count ? level_count : 1;
			if (!check_dims(r, err))
				return false;
			// A malformed DFD size or key/value data gets its specific error too (ktx2_transcoder::init() rejects them as well, the DFD first).
			if (!check_dfd_sizes() || !read_kvd())
				return false;
			err = string_format("KTX2: a Basis Universal texture (vkFormat %s, supercompressionScheme %s): read it with the transcoder",
				value_and_name(vk, get_vk_format_name(vk)).c_str(), value_and_name(scheme, get_ktx2_supercompression_name(scheme)).c_str());
			return false;
		}
		if ((scheme != 0) && (scheme != 2) && (scheme != 3))
		{
			err = string_format("KTX2: supercompressionScheme %s isn't supported", value_and_name(scheme, get_ktx2_supercompression_name(scheme)).c_str());
			return false;
		}
#if !BASISD_SUPPORT_KTX2_ZSTD
		if (scheme == 2)
		{
			err = "KTX2: Zstandard supercompression, but this build has no Zstandard support (BASISD_SUPPORT_KTX2_ZSTD=0)";
			return false;
		}
#endif
		info.m_supercompression = scheme;
		if (!check_2d())
			return false;
		// KTX 2.0 section 3.9.6: sgdByteLength "must be 0" for the schemes with no Global Data Format (none, Zstandard, ZLIB); section 3.9.5:
		// sgdByteOffset "must be 0 when sgdByteLength = 0".
		if (sgd_len)
		{
			err = string_format("KTX2: %llu bytes of supercompression global data with supercompressionScheme %u, which has none (KTX 2.0 section 3.9.6: sgdByteLength must be 0)",
				(unsigned long long)sgd_len, scheme);
			return false;
		}
		if (sgd_ofs)
		{
			err = string_format("KTX2: sgdByteOffset is %llu but sgdByteLength is 0 (KTX 2.0 section 3.9.5: the offset must be 0)", (unsigned long long)sgd_ofs);
			return false;
		}

		// Format.
		const format_map* pF = find_format(g_vk_formats, vk);
		info.m_native_kind = native_format_kind::cVkFormat;
		info.m_native_code = vk;
		if (pF)
			apply_format(info, *pF, native_format_kind::cVkFormat, "vkFormat", vk);
		else if ((vk >= 157) && (vk < (157 + 2 * cNumASTCSizes)))
		{
			const uint32_t i = (vk - 157) / 2;
			set_block_format(info, get_astc_unpack_format(g_astc_sizes[i][0], g_astc_sizes[i][1]));
			info.m_srgb = ((vk - 157) & 1) != 0;
			info.m_astc_hdr = 0;
			info.m_format_name = string_format("%s LDR (vkFormat %s)", get_unpack_format_name(info.m_format), value_and_name(vk, get_vk_format_name(vk)).c_str());
		}
		else if ((vk >= 1000066000) && (vk < (1000066000 + cNumASTCSizes)))
		{
			const uint32_t i = vk - 1000066000;
			set_block_format(info, get_astc_unpack_format(g_astc_sizes[i][0], g_astc_sizes[i][1]));
			info.m_astc_hdr = 1;
			info.m_format_name = string_format("%s HDR (vkFormat %s)", get_unpack_format_name(info.m_format), value_and_name(vk, get_vk_format_name(vk)).c_str());
		}
		else
		{
			err = string_format("KTX2: vkFormat %u isn't supported (integer, depth/stencil, 3D ASTC and other non-color formats aren't)", vk);
			return false;
		}

		info.m_width = width;
		info.m_height = height;
		info.m_layers = layer_count ? layer_count : 1;
		info.m_is_array = (layer_count != 0);
		info.m_faces = face_count;
		info.m_levels = level_count ? level_count : 1;
		if (!level_count)
		{
			// KTX 2.0 section 3.7: "levelCount = 0 is allowed, except for block-compressed formats".
			if (info.m_format != unpack_format::cUncompressed)
			{
				err = "KTX2: levelCount is 0 with a block-compressed format (KTX 2.0 section 3.7: not allowed)";
				return false;
			}
			warn(r, "KTX2: levelCount is 0 (generate mips at load time): reading the one stored level");
		}
		// KTX 2.0 section 3.4: "If faceCount is equal to 6, pixelHeight must be equal to pixelWidth" (check_dims() only warns, for the other containers).
		if ((face_count == 6) && (width != height))
		{
			err = string_format("KTX2: cubemap faces aren't square (%ux%u; KTX 2.0 section 3.4)", width, height);
			return false;
		}
		if (!check_dims(r, err))
			return false;

		const uint32_t bytes = get_format_bytes(info.m_format, info.m_layout);
		// KTX 2.0 section 3.3: typeSize is 1 for _BLOCK formats, xx / 8 for _PACKxx formats, and the size of one component for the other (unpacked)
		// formats (the supported uncompressed formats all have components of one size).
		{
			uint32_t want_type_size = 1;
			if (info.m_format == unpack_format::cUncompressed)
				want_type_size = info.m_layout.m_packed ? bytes : (info.m_layout.m_fields[0].m_bits / 8u);
			if (type_size != want_type_size)
			{
				err = string_format("KTX2: typeSize is %u, vkFormat %s needs %u (KTX 2.0 section 3.3)", type_size, value_and_name(vk, get_vk_format_name(vk)).c_str(),
					want_type_size);
				return false;
			}
		}

		// Level index.
		const uint64_t index_end = 80ull + (uint64_t)info.m_levels * 24;
		if (index_end > r.m_data_size)
		{
			err = "KTX2: file truncated in the level index";
			return false;
		}
		note(r, "KTX2 level index", 80, index_end - 80, string_format("%u entries", info.m_levels));
		if (!r.m_ktx2_levels.try_resize(info.m_levels) || !r.m_level_data.try_resize(info.m_levels))
		{
			err = "out of memory";
			return false;
		}
		for (uint32_t level = 0; level < info.m_levels; level++)
		{
			texture_file_reader::ktx2_level& lv = r.m_ktx2_levels[level];
			lv.m_byte_offset = rd_le64(p + 80 + level * 24);
			lv.m_byte_length = rd_le64(p + 88 + level * 24);
			lv.m_uncompressed_length = rd_le64(p + 96 + level * 24);
			note(r, string_format("KTX2 level index[%u]", level).c_str(), 80 + level * 24, 24, string_format("byteOffset %llu byteLength %llu uncompressedByteLength %llu",
				(unsigned long long)lv.m_byte_offset, (unsigned long long)lv.m_byte_length, (unsigned long long)lv.m_uncompressed_length));
			if ((lv.m_byte_offset > r.m_data_size) || (lv.m_byte_length > r.m_data_size - lv.m_byte_offset))
			{
				err = string_format("KTX2: level %u (offset %llu, %llu bytes) runs past the end of the file", level, (unsigned long long)lv.m_byte_offset,
					(unsigned long long)lv.m_byte_length);
				return false;
			}
		}

		// DFD: the basic descriptor block (Khronos Data Format Specification section 5).
		if (!check_dfd_sizes())
			return false;
		if (dfd_len < 4 + 24)
		{
			err = string_format("KTX2: missing or truncated DFD (offset %u, %u bytes)", dfd_ofs, dfd_len);
			return false;
		}
		{
			const uint8_t* d = p + dfd_ofs;
			const uint32_t total = rd_le32(d), w1 = rd_le32(d + 4), w2 = rd_le32(d + 8), w3 = rd_le32(d + 12), w4 = rd_le32(d + 16);
			const uint32_t bytes_plane0 = rd_le32(d + 20) & 0xFF;
			const uint32_t vendor = w1 & 0x1FFFF, desc_type = w1 >> 17, version = w2 & 0xFFFF, block_size = w2 >> 16;
			note(r, "KTX2 DFD", dfd_ofs, dfd_len, string_format("dfdTotalSize %u vendorId %u descriptorType %u", total, vendor, desc_type));
			// (dfdTotalSize == dfdByteLength and the DFD/key/value data gap: check_dfd_sizes() above.)
			if (vendor || desc_type || (version != 2) || (block_size < 24) || ((block_size - 24) % 16) || ((uint64_t)block_size > (uint64_t)dfd_len - 4))
			{
				err = string_format("KTX2: the DFD's first block isn't a valid Khronos basic descriptor block (vendor %u, type %u, version %u, size %u; KTX 2.0 section 3.10.5)",
					vendor, desc_type, version, block_size);
				return false;
			}
			// KTX 2.0 sections 3.10 and 3.10.5: the DFD is dfdTotalSize followed by whole descriptor blocks, each with its descriptor_block_size (a
			// multiple of 4, at least its 8-byte header) in the high 16 bits of its second word, "until dfdTotalSize read".
			for (uint64_t ofs = 4 + (uint64_t)block_size; ofs != dfd_len; )
			{
				const uint32_t size = ((uint64_t)dfd_len - ofs >= 8) ? (rd_le32(d + ofs + 4) >> 16) : 0;
				if ((size < 8) || (size % 4) || ((uint64_t)size > (uint64_t)dfd_len - ofs))
				{
					err = string_format("KTX2: the DFD's descriptor blocks don't fill dfdTotalSize (%u bytes) exactly (KTX 2.0 sections 3.10, 3.10.5)", dfd_len);
					return false;
				}
				ofs += size;
			}
			texture_color_info& c = info.m_color;
			c.m_has_dfd = true;
			c.m_dfd_color_model = w3 & 0xFF;
			c.m_dfd_color_primaries = (w3 >> 8) & 0xFF;
			c.m_dfd_transfer_function = (w3 >> 16) & 0xFF;
			c.m_dfd_flags = w3 >> 24;
			info.m_premultiplied = (c.m_dfd_flags & 1) != 0;
			r.m_metadata.add_integer("ktx2.dfd.versionNumber", version);
			r.m_metadata.add_integer("ktx2.dfd.descriptorBlockSize", block_size);
			r.m_metadata.add_integer("ktx2.dfd.texelBlockDimension0", (w4 & 0xFF) + 1);
			r.m_metadata.add_integer("ktx2.dfd.texelBlockDimension1", ((w4 >> 8) & 0xFF) + 1);
			r.m_metadata.add_integer("ktx2.dfd.bytesPlane0", bytes_plane0);
			r.m_metadata.add_integer("ktx2.dfd.numSamples", (block_size - 24) / 16);

			const uint32_t want_model = ktx2_expected_model(info.m_format);
			if (c.m_dfd_color_model != want_model)
			{
				err = string_format("KTX2: the DFD color model is %s, vkFormat %s needs %s", value_and_name(c.m_dfd_color_model,
					get_ktx2_dfd_color_model_name(c.m_dfd_color_model)).c_str(), value_and_name(vk, get_vk_format_name(vk)).c_str(),
					value_and_name(want_model, get_ktx2_dfd_color_model_name(want_model)).c_str());
				return false;
			}
			const unpack_format_info& fi = get_unpack_format_info(info.m_format);
			if ((info.m_format != unpack_format::cUncompressed) && ((((w4 & 0xFF) + 1) != fi.m_block_width) || ((((w4 >> 8) & 0xFF) + 1) != fi.m_block_height)))
			{
				err = string_format("KTX2: the DFD texel block is %ux%u, the format's is %ux%u", (w4 & 0xFF) + 1, ((w4 >> 8) & 0xFF) + 1, fi.m_block_width, fi.m_block_height);
				return false;
			}
			// bytesPlane0: the block/texel size, or 0 (allowed for supercompressed data).
			if (bytes_plane0 && (bytes_plane0 != bytes))
			{
				err = string_format("KTX2: the DFD's bytesPlane0 is %u, the format's block/texel size is %u", bytes_plane0, bytes);
				return false;
			}
			// KTX 2.0 section 3.10.1: with a vkFormat the DFD's bytesPlane fields "must match the format's definition". 0 is only allowed in
			// supercompressed files (section 3.10.3.1: older writers set bytesPlane[0-7] to 0 there and readers must accept it).
			if (!bytes_plane0 && !scheme)
			{
				err = "KTX2: the DFD's bytesPlane0 is 0 in a file without supercompression (KTX 2.0 section 3.10.1: it must match the vkFormat)";
				return false;
			}

			// Transfer function vs the vkFormat's sRGB-ness. Section 3.10.1: "If vkFormat is one of the *_SRGB{,_*} formats, transferFunction must be
			// KHR_DF_TRANSFER_SRGB"; for the others it "should not be" (a warning).
			if (info.m_srgb && (c.m_dfd_transfer_function != 2))
			{
				err = string_format("KTX2: sRGB vkFormat %u with DFD transferFunction %u (KTX 2.0 section 3.10.1: it must be 2, sRGB)", vk, c.m_dfd_transfer_function);
				return false;
			}
			else if (!info.m_srgb && (c.m_dfd_transfer_function == 2))
			{
				const bool color_unorm = !fi.m_signed && !fi.m_hdr && (info.m_astc_hdr != 1) && ((info.m_format != unpack_format::cUncompressed) ||
					(info.m_layout.m_kind == numeric_kind::cUNorm));
				if (color_unorm)
				{
					warn(r, string_format("KTX2: UNORM vkFormat %u with DFD transferFunction 2 (sRGB): treated as an sRGB label", vk));
					info.m_srgb = true;
				}
				else
					warn(r, string_format("KTX2: signed/float vkFormat %u with DFD transferFunction 2 (sRGB) (ignored)", vk));
			}
		}

		// Key/value data.
		if (!read_kvd())
			return false;

		// Images.
		if (!setup_levels(r, 1, err))
			return false;
		// KTX 2.0 section 3.13.2: with supercompressionScheme 0 each level starts on a multiple of lcm(texel block size, 4). The texel block size is the
		// vkFormat's block/texel size (the depth/stencil exceptions aren't supported formats).
		const uint32_t align = scheme ? 1 : ((bytes % 4 == 0) ? bytes : ((bytes % 2 == 0) ? bytes * 2 : bytes * 4));		// lcm(bytes, 4)
		const unpack_format_info& fmt_info = get_unpack_format_info(info.m_format);
		const bool block_fmt = (info.m_format != unpack_format::cUncompressed);
		for (uint32_t level = 0; level < info.m_levels; level++)
		{
			texture_file_reader::ktx2_level& lv = r.m_ktx2_levels[level];
			texture_file_reader::level_desc& ld = r.m_levels[level];
			// The level's exact size (KTX 2.0 section 3.9.7: all layers, faces, rows of blocks and blocks; rows tightly packed), from the helper
			// ktx2_transcoder::init() uses too. It must agree with the decoder's image size (setup_levels()).
			uint64_t image_size = 0, expected = 0;
			if (!basist::ktx2_get_level_data_size(width, height, layer_count, face_count, level, block_fmt ? fmt_info.m_block_width : 1,
					block_fmt ? fmt_info.m_block_height : 1, bytes, block_fmt ? fmt_info.m_min_blocks : 1, image_size, expected) || (image_size != ld.m_size))
			{
				err = string_format("KTX2: can't compute level %u's size", level);
				return false;
			}
			if (!scheme)
			{
				// Section 3.9.7: byteLength is the level's exact data size, and "When supercompressionScheme == 0, levels[p].byteLength must have the same
				// value as" uncompressedByteLength.
				if (lv.m_byte_length != expected)
				{
					err = string_format("KTX2: level %u is %llu bytes, it must be exactly %llu (KTX 2.0 section 3.9.7)", level, (unsigned long long)lv.m_byte_length,
						(unsigned long long)expected);
					return false;
				}
				if (lv.m_uncompressed_length != lv.m_byte_length)
				{
					err = string_format("KTX2: level %u uncompressedByteLength %llu differs from byteLength %llu without supercompression (KTX 2.0 section 3.9.7)", level,
						(unsigned long long)lv.m_uncompressed_length, (unsigned long long)lv.m_byte_length);
					return false;
				}
			}
			else if (lv.m_uncompressed_length != expected)
			{
				err = string_format("KTX2: level %u uncompressedByteLength is %llu, the level needs exactly %llu (KTX 2.0 section 3.9.7)", level,
					(unsigned long long)lv.m_uncompressed_length, (unsigned long long)expected);
				return false;
			}
			ld.m_offset = scheme ? 0 : lv.m_byte_offset;		// supercompressed: in the decompressed level
		}

		// The file layout after the level index (KTX 2.0 sections 2, 3.12.1, 3.13, 3.13.2 and 3.9.7; the same rules as ktx2_transcoder::init()): the DFD
		// directly follows the level index (dfdByteOffset == 80 + 24 * max(1, levelCount)); the key/value data follows the DFD (check_dfd_sizes()); with
		// no supercompression global data here (section 3.9.6, above), the levels follow, smallest level first (section 3.13), each after mipPadding:
		// "between 0 and lcm(texel_block_size, 4) - 1 bytes of value 0x00" with supercompressionScheme 0, none with any other scheme (section 2: "Mip
		// levels are supercompressed independently so do not contain mipPadding"), so nothing else lies between the levels (section 3.9.7). Every region
		// is inside the file (checked above).
		if ((uint64_t)dfd_ofs != index_end)
		{
			err = string_format("KTX2: the DFD (offset %u) doesn't directly follow the level index, which ends at %llu (KTX 2.0 section 2: dfdByteOffset must be "
				"80 + 24 * max(1, levelCount))", dfd_ofs, (unsigned long long)index_end);
			return false;
		}
		uint64_t prev_end = kvd_len ? ((uint64_t)kvd_ofs + kvd_len) : ((uint64_t)dfd_ofs + dfd_len);
		for (int level = (int)info.m_levels - 1; level >= 0; level--)
		{
			const texture_file_reader::ktx2_level& lv = r.m_ktx2_levels[level];
			const uint64_t expected_ofs = (prev_end + align - 1) / align * align;		// prev_end <= the file size: no overflow
			if (lv.m_byte_offset != expected_ofs)
			{
				if (lv.m_byte_offset < prev_end)
					err = string_format("KTX2: level %d (offset %llu) overlaps the DFD, key/value data or a smaller level, or the levels aren't stored smallest first "
						"(KTX 2.0 sections 2, 3.13)", level, (unsigned long long)lv.m_byte_offset);
				else if (lv.m_byte_offset % align)
					err = string_format("KTX2: level %d offset %llu isn't a multiple of %u, lcm(texel block size, 4) (KTX 2.0 section 3.13.2)", level,
						(unsigned long long)lv.m_byte_offset, align);
				else
					err = string_format("KTX2: %llu unexpected bytes before level %d (only mipPadding may come before a level, KTX 2.0 sections 2, 3.13.2)",
						(unsigned long long)(lv.m_byte_offset - prev_end), level);
				return false;
			}
			for (uint64_t i = prev_end; i < lv.m_byte_offset; i++)
			{
				if (p[i])
				{
					err = string_format("KTX2: level %d's mipPadding isn't 0-filled (KTX 2.0 section 3.13.2)", level);
					return false;
				}
			}
			prev_end = lv.m_byte_offset + lv.m_byte_length;
		}
		// Bytes after level 0 (the last level) are accepted (owner 2026-11-26: Khronos' ktx validate accepts them) and ignored, with the usual
		// trailing-bytes warning.
		check_trailing(r, prev_end);
		return true;
	}

	// ---- .astc ---------------------------------------------------------------------------------------------------------------------------------
	// 16-byte header: magic 0x5CA1AB13, block x/y/z (1 byte each), size x/y/z (24 bits each), then the blocks of one 2D image in raster order.

	bool texture_reader_internal::read_astc(texture_file_reader& r, std::string& err)
	{
		const uint8_t* p = r.m_pData;
		texture_file_info& info = r.m_info;
		if (r.m_data_size < 16)
		{
			err = ".astc: file too small for the header (16 bytes)";
			return false;
		}
		const uint32_t bx = p[4], by = p[5], bz = p[6], sx = rd_le24(p + 7), sy = rd_le24(p + 10), sz = rd_le24(p + 13);
		note(r, ".astc header", 0, 16, string_format("block %ux%ux%u size %ux%ux%u", bx, by, bz, sx, sy, sz));
		r.m_metadata.add_integer("astc.block_dim_z", bz);
		r.m_metadata.add_integer("astc.zsize", sz);
		if ((bz != 1) || (sz > 1))
		{
			err = string_format(".astc: 3D textures (block %ux%ux%u, depth %u) aren't supported", bx, by, bz, sz);
			return false;
		}
		if (!sz)
			warn(r, ".astc: zsize is 0 (read as 1)");
		const unpack_format fmt = get_astc_unpack_format(bx, by);
		if (fmt == unpack_format::cInvalid)
		{
			err = string_format(".astc: invalid 2D block size %ux%u", bx, by);
			return false;
		}
		set_block_format(info, fmt);
		info.m_native_kind = native_format_kind::cASTCFile;
		info.m_native_code = bx;
		info.m_native_code2 = by;
		info.m_format_name = string_format("%s (.astc, no LDR/HDR or sRGB label)", get_unpack_format_name(fmt));
		info.m_width = sx;
		info.m_height = sy;
		info.m_layers = 1;
		info.m_faces = 1;
		info.m_levels = 1;
		info.m_srgb = false;
		info.m_srgb_is_guess = true;		// .astc has no colorspace field
		info.m_astc_hdr = -1;
		return check_dims(r, err) && setup_levels(r, 1, err) && layout_level_major(r, 16, err);
	}

	// ---- PVR v3 --------------------------------------------------------------------------------------------------------------------------------
	// 52-byte header (version 0x03525650; read in reversed byte order the whole header is big-endian), metaDataSize bytes of metadata records
	// (FourCC, key, size, data), then the images: mip -> surface (array layer) -> face (-> depth slice), no padding.

	// Maps a PVR channel descriptor (channel letters + bits per channel, high word of pixelFormat != 0) and channelType to a layout.
	static bool map_pvr_uncompressed(uint32_t lo, uint32_t hi, uint32_t channel_type, uncompressed_format& ufmt, std::string& desc)
	{
		char names[5] = { 0, 0, 0, 0, 0 };
		uint32_t bits[4] = { 0, 0, 0, 0 }, n = 0;
		bool bad = false, ended = false;
		for (uint32_t i = 0; i < 4; i++)
		{
			const char c = (char)((lo >> (8 * i)) & 0xFF);
			const uint32_t b = (hi >> (8 * i)) & 0xFF;
			if (!c && !b)
			{
				ended = true;
				continue;
			}
			if (ended || !c || !b)
				bad = true;
			names[n] = (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : (c ? c : '?');
			bits[n++] = b;
		}
		desc = names;
		for (uint32_t i = 0; i < n; i++)
			desc += string_format("%s%u", i ? "," : ":", bits[i]);
		if (!n || bad)
			return false;
		const std::string s(names);

		// Byte-per-component formats: every channel the same size (8, 16 or 32 bits).
		bool same = true;
		for (uint32_t i = 1; i < n; i++)
			same = same && (bits[i] == bits[0]);
		struct row { const char* m_names; uint32_t m_bits; uint32_t m_type_kind; uncompressed_format m_ufmt; };
		// type_kind: 0 UNORM (channelType 0 UBYTE_NORM / 4 USHORT_NORM), 1 SNORM (1 / 5), 2 float (12 SFLOAT)
		static const row s_rows[] =
		{
			{ "r", 8, 0, uncompressed_format::cR8_UNORM }, { "rg", 8, 0, uncompressed_format::cR8G8_UNORM }, { "rgb", 8, 0, uncompressed_format::cR8G8B8_UNORM },
			{ "bgr", 8, 0, uncompressed_format::cB8G8R8_UNORM }, { "rgba", 8, 0, uncompressed_format::cR8G8B8A8_UNORM }, { "bgra", 8, 0, uncompressed_format::cB8G8R8A8_UNORM },
			{ "rgbx", 8, 0, uncompressed_format::cR8G8B8X8_UNORM }, { "bgrx", 8, 0, uncompressed_format::cB8G8R8X8_UNORM },
			{ "l", 8, 0, uncompressed_format::cL8_UNORM }, { "a", 8, 0, uncompressed_format::cA8_UNORM }, { "la", 8, 0, uncompressed_format::cL8A8_UNORM },
			{ "r", 8, 1, uncompressed_format::cR8_SNORM }, { "rg", 8, 1, uncompressed_format::cR8G8_SNORM }, { "rgb", 8, 1, uncompressed_format::cR8G8B8_SNORM },
			{ "bgr", 8, 1, uncompressed_format::cB8G8R8_SNORM }, { "rgba", 8, 1, uncompressed_format::cR8G8B8A8_SNORM }, { "bgra", 8, 1, uncompressed_format::cB8G8R8A8_SNORM },
			{ "r", 16, 0, uncompressed_format::cR16_UNORM }, { "rg", 16, 0, uncompressed_format::cR16G16_UNORM }, { "rgb", 16, 0, uncompressed_format::cR16G16B16_UNORM },
			{ "rgba", 16, 0, uncompressed_format::cR16G16B16A16_UNORM }, { "l", 16, 0, uncompressed_format::cL16_UNORM }, { "a", 16, 0, uncompressed_format::cA16_UNORM },
			{ "la", 16, 0, uncompressed_format::cL16A16_UNORM },
			{ "r", 16, 1, uncompressed_format::cR16_SNORM }, { "rg", 16, 1, uncompressed_format::cR16G16_SNORM }, { "rgb", 16, 1, uncompressed_format::cR16G16B16_SNORM },
			{ "rgba", 16, 1, uncompressed_format::cR16G16B16A16_SNORM },
			{ "r", 16, 2, uncompressed_format::cR16_SFLOAT }, { "rg", 16, 2, uncompressed_format::cR16G16_SFLOAT }, { "rgb", 16, 2, uncompressed_format::cR16G16B16_SFLOAT },
			{ "rgba", 16, 2, uncompressed_format::cR16G16B16A16_SFLOAT },
			{ "r", 32, 2, uncompressed_format::cR32_SFLOAT }, { "rg", 32, 2, uncompressed_format::cR32G32_SFLOAT }, { "rgb", 32, 2, uncompressed_format::cR32G32B32_SFLOAT },
			{ "rgba", 32, 2, uncompressed_format::cR32G32B32A32_SFLOAT },
			// (U2b: layouts found in the owner's corpus)
			{ "abgr", 8, 0, uncompressed_format::cA8B8G8R8_BYTES },
			{ "bgr", 16, 0, uncompressed_format::cB16G16R16_UNORM }, { "bgra", 16, 0, uncompressed_format::cB16G16R16A16_UNORM },
			{ "bgr", 16, 1, uncompressed_format::cB16G16R16_SNORM }, { "bgra", 16, 1, uncompressed_format::cB16G16R16A16_SNORM },
			{ "bgr", 16, 2, uncompressed_format::cB16G16R16_SFLOAT }, { "bgra", 16, 2, uncompressed_format::cB16G16R16A16_SFLOAT },
			{ "bgr", 32, 2, uncompressed_format::cB32G32R32_SFLOAT }, { "bgra", 32, 2, uncompressed_format::cB32G32R32A32_SFLOAT },
			{ "a", 16, 2, uncompressed_format::cA16_SFLOAT }, { "l", 16, 2, uncompressed_format::cL16_SFLOAT }, { "la", 16, 2, uncompressed_format::cL16A16_SFLOAT },
			{ "a", 32, 2, uncompressed_format::cA32_SFLOAT }, { "l", 32, 2, uncompressed_format::cL32_SFLOAT }, { "la", 32, 2, uncompressed_format::cL32A32_SFLOAT }
		};
		uint32_t type_kind = 3;
		if ((channel_type == 0) || (channel_type == 4) || (channel_type == 8) || (channel_type == 2) || (channel_type == 6))
			type_kind = 0;		// UNORM (the unsigned integer types are read as normalized, as PVRTexTool writes them for 8/16-bit data)
		else if ((channel_type == 1) || (channel_type == 5) || (channel_type == 9))
			type_kind = 1;
		else if ((channel_type == 12) || (channel_type == 13))
			type_kind = 2;
		if (same)
		{
			for (const row& rw : s_rows)
				if ((s == rw.m_names) && (bits[0] == rw.m_bits) && (type_kind == rw.m_type_kind))
				{
					ufmt = rw.m_ufmt;
					return true;
				}
		}

		// Packed UNORM formats: the first channel is in the word's most significant bits (as GL's non-REV packed types).
		struct prow { const char* m_names; uint8_t m_bits[4]; uncompressed_format m_ufmt; };
		static const prow s_packed[] =
		{
			{ "rgb", { 5, 6, 5, 0 }, uncompressed_format::cR5G6B5_PACK16 }, { "bgr", { 5, 6, 5, 0 }, uncompressed_format::cB5G6R5_PACK16 },
			{ "rgba", { 4, 4, 4, 4 }, uncompressed_format::cR4G4B4A4_PACK16 }, { "bgra", { 4, 4, 4, 4 }, uncompressed_format::cB4G4R4A4_PACK16 },
			{ "argb", { 4, 4, 4, 4 }, uncompressed_format::cA4R4G4B4_PACK16 }, { "abgr", { 4, 4, 4, 4 }, uncompressed_format::cA4B4G4R4_PACK16 },
			{ "rgba", { 5, 5, 5, 1 }, uncompressed_format::cR5G5B5A1_PACK16 }, { "bgra", { 5, 5, 5, 1 }, uncompressed_format::cB5G5R5A1_PACK16 },
			{ "argb", { 1, 5, 5, 5 }, uncompressed_format::cA1R5G5B5_PACK16 }, { "abgr", { 1, 5, 5, 5 }, uncompressed_format::cA1B5G5R5_PACK16 },
			{ "rgba", { 10, 10, 10, 2 }, uncompressed_format::cR10G10B10A2_PACK32 }, { "bgra", { 10, 10, 10, 2 }, uncompressed_format::cB10G10R10A2_PACK32 },
			{ "argb", { 2, 10, 10, 10 }, uncompressed_format::cA2R10G10B10_PACK32 }, { "abgr", { 2, 10, 10, 10 }, uncompressed_format::cA2B10G10R10_PACK32 },
			{ "rgb", { 3, 3, 2, 0 }, uncompressed_format::cR3G3B2_PACK8 }, { "bgr", { 2, 3, 3, 0 }, uncompressed_format::cB2G3R3_PACK8 }
		};
		if (type_kind == 0)
		{
			for (const prow& pr : s_packed)
			{
				if (s != pr.m_names)
					continue;
				bool match = true;
				for (uint32_t i = 0; i < n; i++)
					match = match && (bits[i] == pr.m_bits[i]);
				if (match)
				{
					ufmt = pr.m_ufmt;
					return true;
				}
			}
		}
		// B10G11R11 unsigned float: listed as "bgr" 10,11,11 (first channel in the high bits).
		if ((type_kind == 2) && (n == 3) && (s == "bgr") && (bits[0] == 10) && (bits[1] == 11) && (bits[2] == 11))
		{
			ufmt = uncompressed_format::cB10G11R11_UFLOAT_PACK32;
			return true;
		}
		// The same with the first channel R: "rgb" 11,11,10 (R in the high bits).
		if ((type_kind == 2) && (n == 3) && (s == "rgb") && (bits[0] == 11) && (bits[1] == 11) && (bits[2] == 10))
		{
			ufmt = uncompressed_format::cR11G11B10_UFLOAT_PACK32;
			return true;
		}
		return false;
	}

	bool texture_reader_internal::read_pvr(texture_file_reader& r, std::string& err)
	{
		const uint8_t* p = r.m_pData;
		texture_file_info& info = r.m_info;
		if ((r.m_data_size >= 52) && (rd_le32(p + 44) == 0x21525650) && (rd_le32(p) != 0x03525650) && (rd_le32(p) != 0x50565203))
		{
			err = "PVR: legacy PVR v1/v2 isn't supported (only PVR v3)";
			return false;
		}
		if (r.m_data_size < 52)
		{
			err = "PVR: file too small for the header (52 bytes)";
			return false;
		}
		const bool swap = (rd_le32(p) == 0x50565203);
		info.m_big_endian = swap;
		const uint32_t flags = rd32(p + 4, swap), pf_lo = rd32(p + (swap ? 12 : 8), swap), pf_hi = rd32(p + (swap ? 8 : 12), swap);
		const uint32_t color_space = rd32(p + 16, swap), channel_type = rd32(p + 20, swap), height = rd32(p + 24, swap), width = rd32(p + 28, swap);
		const uint32_t depth = rd32(p + 32, swap), num_surfaces = rd32(p + 36, swap), num_faces = rd32(p + 40, swap), mip_count = rd32(p + 44, swap);
		const uint32_t meta_size = rd32(p + 48, swap);

		note(r, "PVR v3 header", 0, 52, string_format("version 0x%08X", rd_le32(p)));
		r.m_metadata.add_integer("pvr.flags", flags, true);
		r.m_metadata.add_integer("pvr.depth", depth);
		r.m_metadata.add_integer("pvr.numSurfaces", num_surfaces);
		r.m_metadata.add_integer("pvr.metaDataSize", meta_size);
		info.m_color.m_pvr_color_space = color_space;

		if (flags & 1)
		{
			err = "PVR: flag 0x01 (file-level compression) isn't supported";
			return false;
		}
		if (flags & ~3u)
		{
			err = string_format("PVR: unknown flags 0x%X", flags);
			return false;
		}
		if (depth > 1)
		{
			err = string_format("PVR: volume textures (depth %u) aren't supported", depth);
			return false;
		}
		if (!depth)
			warn(r, "PVR: depth is 0 (read as 1)");

		// Format.
		info.m_native_kind = native_format_kind::cPVRPixelFormat;
		info.m_native_code = pf_lo;
		info.m_native_code2 = pf_hi;
		info.m_native_code3 = channel_type;
		const bool snorm = (channel_type == 1) || (channel_type == 5) || (channel_type == 9);
		const bool sfloat = (channel_type == 12);
		if (!pf_hi)
		{
			unpack_format fmt = unpack_format::cInvalid;
			uncompressed_format uf = uncompressed_format::cTotal;
			switch (pf_lo)
			{
			case 0: fmt = unpack_format::cPVRTC1_2_RGB; break;
			case 1: fmt = unpack_format::cPVRTC1_2_RGBA; break;
			case 2: fmt = unpack_format::cPVRTC1_4_RGB; break;
			case 3: fmt = unpack_format::cPVRTC1_4_RGBA; break;
			case 5: fmt = unpack_format::cPVRTC2_4_RGBA; break;
			case 6: fmt = unpack_format::cETC1; break;
			case 7: fmt = unpack_format::cBC1; break;
			case 8: case 9: fmt = unpack_format::cBC2; break;
			case 10: case 11: fmt = unpack_format::cBC3; break;
			case 12: fmt = snorm ? unpack_format::cBC4_SNORM : unpack_format::cBC4; break;
			case 13: fmt = snorm ? unpack_format::cBC5_SNORM : unpack_format::cBC5; break;
			case 14: fmt = sfloat ? unpack_format::cBC6H_SF16 : unpack_format::cBC6H_UF16; break;
			case 15: fmt = unpack_format::cBC7; break;
			case 19: uf = uncompressed_format::cE5B9G9R9_UFLOAT_PACK32; break;
			case 22: fmt = unpack_format::cETC2_RGB; break;
			case 23: fmt = unpack_format::cETC2_RGBA; break;
			case 24: fmt = unpack_format::cETC2_RGB_A1; break;
			case 25: fmt = snorm ? unpack_format::cEAC_R11_SNORM : unpack_format::cEAC_R11; break;
			case 26: fmt = snorm ? unpack_format::cEAC_RG11_SNORM : unpack_format::cEAC_RG11; break;
			default:
				if ((pf_lo >= 27) && (pf_lo < (27 + cNumASTCSizes)))
					fmt = get_astc_unpack_format(g_astc_sizes[pf_lo - 27][0], g_astc_sizes[pf_lo - 27][1]);
				break;
			}
			if ((fmt == unpack_format::cInvalid) && (uf == uncompressed_format::cTotal))
			{
				err = string_format("PVR: pixel format %u isn't supported (PVRTC-II 2bpp, 3D ASTC, Basis Universal, RGBM/RGBD, PVRTC HDR, YUV and 1bpp "
					"formats aren't)", pf_lo);
				return false;
			}
			if (fmt != unpack_format::cInvalid)
			{
				set_block_format(info, fmt);
				if (unpack_format_is_astc(fmt))
					info.m_astc_hdr = ((channel_type == 12) || (channel_type == 13)) ? 1 : -1;
				info.m_format_name = string_format("%s (PVR pixel format %s, channel type %s)", get_unpack_format_name(fmt),
					value_and_name(pf_lo, get_pvr_pixel_format_name(pf_lo)).c_str(), value_and_name(channel_type, get_pvr_channel_type_name(channel_type)).c_str());
			}
			else
			{
				set_layout(info, uf);
				info.m_format_name = string_format("%s (PVR pixel format %s)", info.m_layout.m_pName, value_and_name(pf_lo, get_pvr_pixel_format_name(pf_lo)).c_str());
			}
			info.m_premultiplied = (pf_lo == 8) || (pf_lo == 10);
		}
		else
		{
			uncompressed_format uf = uncompressed_format::cTotal;
			std::string desc;
			if (!map_pvr_uncompressed(pf_lo, pf_hi, channel_type, uf, desc))
			{
				err = string_format("PVR: uncompressed channel layout \"%s\" with channel type %u isn't supported", desc.c_str(), channel_type);
				return false;
			}
			set_layout(info, uf);
			info.m_format_name = string_format("%s (PVR channels %s, channel type %s)", info.m_layout.m_pName, desc.c_str(),
				value_and_name(channel_type, get_pvr_channel_type_name(channel_type)).c_str());
		}
		if (swap && (info.m_format == unpack_format::cUncompressed))
			info.m_layout.m_swap_size = info.m_layout.m_packed ? ((info.m_layout.m_bytes_per_pixel > 1) ? info.m_layout.m_bytes_per_pixel : 0) :
				((info.m_layout.m_fields[0].m_bits > 8) ? info.m_layout.m_fields[0].m_bits / 8u : 0);
		info.m_srgb = (color_space == 1);
		info.m_premultiplied = info.m_premultiplied || ((flags & 2) != 0);

		info.m_width = width;
		info.m_height = height;
		info.m_layers = num_surfaces ? num_surfaces : 1;
		info.m_is_array = (num_surfaces > 1);
		info.m_faces = num_faces;
		info.m_levels = mip_count ? mip_count : 1;
		if (!num_surfaces)
			warn(r, "PVR: numSurfaces is 0 (read as 1)");
		if (!mip_count)
			warn(r, "PVR: mipMapCount is 0 (read as 1)");
		if (!check_dims(r, err))
			return false;

		// Metadata records (FourCC, key, size, data), parsed in one pass. Only the first cMaxPVRRecordItems are listed in the metadata.
		if ((uint64_t)meta_size > r.m_data_size - 52)
		{
			err = string_format("PVR: metaDataSize (%u) runs past the end of the file", meta_size);
			return false;
		}
		const uint64_t meta_end = 52ull + meta_size;
		if (meta_size && !kv_region_over_limit(r, meta_size, "the metadata (metaDataSize)"))
		{
			uint64_t ofs = 52;
			uint32_t num_records = 0;
			bool warned_border = false;
			while (ofs < meta_end)
			{
				if (meta_end - ofs < 12)
				{
					warn(r, string_format("PVR: %llu stray bytes at the end of the metadata", (unsigned long long)(meta_end - ofs)));
					break;
				}
				const uint32_t fourcc = rd32(p + ofs, swap), key = rd32(p + ofs + 4, swap), size = rd32(p + ofs + 8, swap);
				if ((uint64_t)size > meta_end - ofs - 12)
				{
					err = string_format("PVR: metadata record at offset %llu (%u bytes) runs past the metadata", (unsigned long long)ofs, size);
					return false;
				}
				const uint8_t* d = p + ofs + 12;
				if (num_records < cMaxPVRRecordItems)
				{
					const std::string prefix = string_format("pvr.meta[%u]", num_records);
					r.m_metadata.add_integer((prefix + ".fourcc").c_str(), fourcc, true);
					r.m_metadata.add_integer((prefix + ".key").c_str(), key);
					r.m_metadata.add_integer((prefix + ".size").c_str(), size);
				}
				std::string detail = string_format("FourCC 0x%08X key %u size %u", fourcc, key, size);
				if (fourcc == 0x03525650)
				{
					// Imagination's own keys.
					if ((key == 2) && (info.m_faces == 6))
					{
						// Cube face order: six letters, capital = positive ("XxYyZz" is the default). File face i holds the face named by letter i.
						static const char s_faces[7] = "XxYyZz";
						uint32_t seen = 0;
						for (uint32_t i = 0; (i < 6) && (size >= 6); i++)
						{
							const char* pF = (const char*)memchr(s_faces, d[i], 6);
							if (pF && d[i])
							{
								seen |= 1u << (pF - s_faces);
								r.m_face_map[pF - s_faces] = (uint8_t)i;
							}
						}
						const std::string order = printable_key(std::string((const char*)d, minimum<uint32_t>(size, 6)).c_str());
						if (seen != 63)
						{
							err = string_format("PVR: invalid cube face order \"%s\" (metadata key 2: a permutation of XxYyZz)", order.c_str());
							return false;
						}
						r.m_metadata.add_string("pvr.cube_face_order", order);
						detail += ", cube face order " + order;
						if (memcmp(d, s_faces, 6))
							warn(r, string_format("PVR: cube faces stored in the order \"%s\" (metadata key 2): read as +X -X +Y -Y +Z -Z", order.c_str()));
					}
					else if ((key == 3) && (size >= 3))
					{
						// Orientation: x 0 = right / 1 = left, y 0 = down / 1 = up (as KTXorientation's letters).
						info.m_color.m_orientation = std::string(d[0] ? "l" : "r") + (d[1] ? "u" : "d");
						detail += ", orientation " + info.m_color.m_orientation;
					}
					else if ((key == 4) && (size >= 12) && !warned_border)
					{
						r.m_metadata.add_integer("pvr.border.x", rd32(d, swap));
						r.m_metadata.add_integer("pvr.border.y", rd32(d + 4, swap));
						r.m_metadata.add_integer("pvr.border.z", rd32(d + 8, swap));
						warn(r, string_format("PVR: the texture has a border (%u, %u, %u pixels, metadata key 4): decoded at the header's size, as stored "
							"(not cropped)", rd32(d, swap), rd32(d + 4, swap), rd32(d + 8, swap)));
						warned_border = true;
					}
					else if (key == 5)
						detail += ", padding";
					else if ((key == 6) && (size >= 4))
					{
						// Per-channel types (one 32-bit channel type per channel): mixed types aren't supported (plan section 18).
						const uint32_t n = minimum<uint32_t>(size / 4, 4), t0 = rd32(d, swap);
						for (uint32_t i = 1; i < n; i++)
						{
							if (rd32(d + 4 * i, swap) != t0)
							{
								err = string_format("PVR: mixed per-channel types (metadata key 6: channel 0 type %u, channel %u type %u) aren't supported", t0, i,
									rd32(d + 4 * i, swap));
								return false;
							}
						}
						if (t0 != channel_type)
							warn(r, string_format("PVR: per-channel type %u (metadata key 6) differs from the header's channelType %u (the header's is used)", t0,
								channel_type));
					}
				}
				if (num_records < cMaxKVNotes)
					note(r, "PVR metadata record", ofs, 12ull + size, detail);
				ofs += 12ull + size;
				num_records++;
			}
			if (num_records > cMaxKVNotes)
				note(r, string_format("PVR metadata records %u-%u", cMaxKVNotes, num_records - 1).c_str(), 52, meta_size, "not listed one by one");
			r.m_metadata.add_integer("pvr.numMetaData", num_records);
		}

		// Images: mip -> surface -> face, tight.
		return setup_levels(r, 1, err) && layout_level_major(r, meta_end, err);
	}

	// ---- Format code names (the self test) -----------------------------------------------------------------------------------------------------

	uint32_t find_unnamed_reader_format_codes(std::string& missing)
	{
		missing.clear();
		uint32_t n = 0;
		auto need = [&](const char* pName, const char* pKind, uint32_t code)
		{
			if (pName)
				return;
			missing += string_format("%s%s 0x%X", missing.size() ? ", " : "", pKind, code);
			n++;
		};
		// DDS: DXGI_FORMAT, and DX9 FourCCs (printable: shown as text) or numeric D3DFORMATs.
		for (const format_map& f : g_dxgi_formats)
			need(get_dxgi_format_name(f.m_code), "DXGI_FORMAT", f.m_code);
		for (const format_map& f : g_dds_fourccs)
			need(get_fourcc_text(f.m_code).size() ? "" : get_d3dfmt_name(f.m_code), "D3DFORMAT", f.m_code);
		// KTX1: compressed glInternalFormats (the table and the ASTC ranges), the unsized ones and glFormats, glTypes, the packed internals.
		for (const format_map& f : g_gl_compressed)
			need(get_gl_internal_format_name(f.m_code), "glInternalFormat", f.m_code);
		for (uint32_t i = 0; i < cNumASTCSizes; i++)
		{
			need(get_gl_internal_format_name(0x93B0 + i), "glInternalFormat", 0x93B0 + i);
			need(get_gl_internal_format_name(0x93D0 + i), "glInternalFormat", 0x93D0 + i);
		}
		for (uint32_t f : g_gl_formats)
		{
			need(get_gl_format_name(f), "glFormat", f);
			need(get_gl_internal_format_name(f), "glInternalFormat", f);
		}
		static const uint32_t s_srgb_internal[4] = { 0x8C40, 0x8C41, 0x8C42, 0x8C43 };		// the sRGB internal formats read_ktx1() tests
		for (uint32_t f : s_srgb_internal)
			need(get_gl_internal_format_name(f), "glInternalFormat", f);
		for (const gl_packed_row& pr : g_gl_packed)
		{
			need(get_gl_type_name(pr.m_type), "glType", pr.m_type);
			need(get_gl_format_name(pr.m_format), "glFormat", pr.m_format);
		}
		for (const gl_type_row& tr : g_gl_types)
			need(get_gl_type_name(tr.m_type), "glType", tr.m_type);
		for (const gl_packed_internal_row& pi : g_gl_packed_internal)
		{
			need(get_gl_internal_format_name(pi.m_internal), "glInternalFormat", pi.m_internal);
			need(get_gl_type_name(pi.m_type), "glType", pi.m_type);
		}
		// KTX2: the vkFormat table and the ASTC ranges.
		for (const format_map& f : g_vk_formats)
			need(get_vk_format_name(f.m_code), "vkFormat", f.m_code);
		for (uint32_t i = 0; i < 2 * cNumASTCSizes; i++)
			need(get_vk_format_name(157 + i), "vkFormat", 157 + i);
		for (uint32_t i = 0; i < cNumASTCSizes; i++)
			need(get_vk_format_name(1000066000 + i), "vkFormat", 1000066000 + i);
		// PVR v3: the compressed pixelFormats read_pvr() decodes, every channelType, colourSpace 0 and 1.
		static const uint32_t s_pvr_formats[] = { 0, 1, 2, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 19, 22, 23, 24, 25, 26 };
		for (uint32_t f : s_pvr_formats)
			need(get_pvr_pixel_format_name(f), "PVR pixelFormat", f);
		for (uint32_t f = 27; f < (27 + cNumASTCSizes); f++)
			need(get_pvr_pixel_format_name(f), "PVR pixelFormat", f);
		for (uint32_t t = 0; t <= 13; t++)
			need(get_pvr_channel_type_name(t), "PVR channelType", t);
		for (uint32_t c = 0; c <= 1; c++)
			need(get_pvr_color_space_name(c), "PVR colourSpace", c);
		return n;
	}

} // namespace basisu
