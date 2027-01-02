// basisu_tex_unpack.cpp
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
// See basisu_tex_unpack.h for an overview. This file: the format and layout tables, the uncompressed row decoder, the block decode
// dispatch with its invalid-block policy, and the decoders basisu didn't have (BC4/BC5 SNORM, EAC 11-bit and SNORM, ETC2 RGB8A1, ATC
// explicit alpha), written from the specs (D3D11 functional spec for BC4/BC5, Khronos Data Format Specification sections 21-22 / GL ES 3.0
// Appendix C for ETC2/EAC).
#include "basisu_tex_unpack.h"

#include "basisu_gpu_texture.h"						// unpack_block(), unpack_block_hdr(), unpack_etc2_rgb(), unpack_atc(), gpu_image (PVRTC1)
#include "basisu_etc.h"								// g_etc2_eac_tables
#include "basisu_pvrtc1_4.h"							// pvrtc4_image (PVRTC1 4bpp), unpack_pvrtc1_2bpp()
#include "../transcoder/basisu_transcoder.h"		// bcu::*
#include "../transcoder/basisu_transcoder_internal.h"	// bc7u::unpack_bc7(), half_to_float()
#include "../transcoder/basisu_transcoder_uastc.h"	// unpack_uastc()
#include "../transcoder/basisu_astc_helpers.h"		// unpack_block(), decode_block(), unpack_rgb9e5()

namespace basisu
{
	// ---- Format table ------------------------------------------------------------------------------------------------------------------------

	// Shorthands for the table below.
#define UF_R channel_set::cR
#define UF_RG channel_set::cRG
#define UF_RGB channel_set::cRGB
#define UF_RGBA channel_set::cRGBA
#define UF_UN numeric_kind::cUNorm
#define UF_SN numeric_kind::cSNorm
#define UF_UFL numeric_kind::cUFloat
#define UF_SFL numeric_kind::cSFloat
#define UF_L8 unpacked_kind::cLDR8
#define UF_U16 unpacked_kind::cUNorm16
#define UF_F unpacked_kind::cFloat

	static const unpack_format_info g_unpack_format_info[] =
	{
		//  format                               name                    bw  bh  bytes min chans    kind    unpacked bits alpha  hdr    signed astc
		{ unpack_format::cInvalid,             "invalid",              0,  0,  0,   0,  UF_RGBA, UF_UN,  UF_L8,  0,   false, false, false, false },
		{ unpack_format::cBC1,                 "BC1",                  4,  4,  8,   1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, false },
		{ unpack_format::cBC1_RGB,             "BC1 RGB",              4,  4,  8,   1,  UF_RGB,  UF_UN,  UF_L8,  8,   false, false, false, false },
		{ unpack_format::cBC2,                 "BC2",                  4,  4,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, false },
		{ unpack_format::cBC3,                 "BC3",                  4,  4,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, false },
		{ unpack_format::cBC4,                 "BC4",                  4,  4,  8,   1,  UF_R,    UF_UN,  UF_L8,  8,   false, false, false, false },
		{ unpack_format::cBC4_SNORM,           "BC4 SNORM",            4,  4,  8,   1,  UF_R,    UF_SN,  UF_F,   8,   false, false, true,  false },
		{ unpack_format::cBC5,                 "BC5",                  4,  4,  16,  1,  UF_RG,   UF_UN,  UF_L8,  8,   false, false, false, false },
		{ unpack_format::cBC5_SNORM,           "BC5 SNORM",            4,  4,  16,  1,  UF_RG,   UF_SN,  UF_F,   8,   false, false, true,  false },
		{ unpack_format::cBC6H_UF16,           "BC6H UF16",            4,  4,  16,  1,  UF_RGB,  UF_UFL, UF_F,   16,  false, true,  false, false },
		{ unpack_format::cBC6H_SF16,           "BC6H SF16",            4,  4,  16,  1,  UF_RGB,  UF_SFL, UF_F,   16,  false, true,  true,  false },
		{ unpack_format::cBC7,                 "BC7",                  4,  4,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, false },
		{ unpack_format::cETC1,                "ETC1",                 4,  4,  8,   1,  UF_RGB,  UF_UN,  UF_L8,  8,   false, false, false, false },
		{ unpack_format::cETC2_RGB,            "ETC2 RGB",             4,  4,  8,   1,  UF_RGB,  UF_UN,  UF_L8,  8,   false, false, false, false },
		{ unpack_format::cETC2_RGB_A1,         "ETC2 RGB8A1",          4,  4,  8,   1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, false },
		{ unpack_format::cETC2_RGBA,           "ETC2 RGBA",            4,  4,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, false },
		{ unpack_format::cEAC_R11,             "EAC R11",              4,  4,  8,   1,  UF_R,    UF_UN,  UF_U16, 11,  false, false, false, false },
		{ unpack_format::cEAC_R11_SNORM,       "EAC R11 SNORM",        4,  4,  8,   1,  UF_R,    UF_SN,  UF_F,   11,  false, false, true,  false },
		{ unpack_format::cEAC_RG11,            "EAC RG11",             4,  4,  16,  1,  UF_RG,   UF_UN,  UF_U16, 11,  false, false, false, false },
		{ unpack_format::cEAC_RG11_SNORM,      "EAC RG11 SNORM",       4,  4,  16,  1,  UF_RG,   UF_SN,  UF_F,   11,  false, false, true,  false },
		{ unpack_format::cASTC_4x4,            "ASTC 4x4",             4,  4,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, true },
		{ unpack_format::cASTC_5x4,            "ASTC 5x4",             5,  4,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, true },
		{ unpack_format::cASTC_5x5,            "ASTC 5x5",             5,  5,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, true },
		{ unpack_format::cASTC_6x5,            "ASTC 6x5",             6,  5,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, true },
		{ unpack_format::cASTC_6x6,            "ASTC 6x6",             6,  6,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, true },
		{ unpack_format::cASTC_8x5,            "ASTC 8x5",             8,  5,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, true },
		{ unpack_format::cASTC_8x6,            "ASTC 8x6",             8,  6,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, true },
		{ unpack_format::cASTC_8x8,            "ASTC 8x8",             8,  8,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, true },
		{ unpack_format::cASTC_10x5,           "ASTC 10x5",            10, 5,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, true },
		{ unpack_format::cASTC_10x6,           "ASTC 10x6",            10, 6,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, true },
		{ unpack_format::cASTC_10x8,           "ASTC 10x8",            10, 8,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, true },
		{ unpack_format::cASTC_10x10,          "ASTC 10x10",           10, 10, 16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, true },
		{ unpack_format::cASTC_12x10,          "ASTC 12x10",           12, 10, 16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, true },
		{ unpack_format::cASTC_12x12,          "ASTC 12x12",           12, 12, 16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, true },
		{ unpack_format::cPVRTC1_4_RGB,        "PVRTC1 4bpp RGB",      4,  4,  8,   2,  UF_RGB,  UF_UN,  UF_L8,  8,   false, false, false, false },
		{ unpack_format::cPVRTC1_4_RGBA,       "PVRTC1 4bpp RGBA",     4,  4,  8,   2,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, false },
		{ unpack_format::cPVRTC1_2_RGB,        "PVRTC1 2bpp RGB",      8,  4,  8,   2,  UF_RGB,  UF_UN,  UF_L8,  8,   false, false, false, false },
		{ unpack_format::cPVRTC1_2_RGBA,       "PVRTC1 2bpp RGBA",     8,  4,  8,   2,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, false },
		{ unpack_format::cPVRTC2_4_RGBA,       "PVRTC2 4bpp",          4,  4,  8,   1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, false },
		{ unpack_format::cATC_RGB,             "ATC RGB",              4,  4,  8,   1,  UF_RGB,  UF_UN,  UF_L8,  8,   false, false, false, false },
		{ unpack_format::cATC_RGBA_EXPLICIT,   "ATC RGBA explicit",    4,  4,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, false },
		{ unpack_format::cATC_RGBA_INTERP,     "ATC RGBA interpolated",4,  4,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, false },
		{ unpack_format::cFXT1_RGB,            "FXT1 RGB",             8,  4,  16,  1,  UF_RGB,  UF_UN,  UF_L8,  8,   false, false, false, false },
		{ unpack_format::cUASTC_4x4,           "UASTC 4x4",            4,  4,  16,  1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, false },
		{ unpack_format::cUncompressed,        "uncompressed",         1,  1,  0,   1,  UF_RGBA, UF_UN,  UF_L8,  8,   true,  false, false, false }
	};
	static_assert(std::size(g_unpack_format_info) == (size_t)unpack_format::cTotal, "g_unpack_format_info out of sync with unpack_format");

#undef UF_R
#undef UF_RG
#undef UF_RGB
#undef UF_RGBA
#undef UF_UN
#undef UF_SN
#undef UF_UFL
#undef UF_SFL
#undef UF_L8
#undef UF_U16
#undef UF_F

	const unpack_format_info& get_unpack_format_info(unpack_format fmt)
	{
		if ((uint32_t)fmt >= (uint32_t)unpack_format::cTotal)
		{
			BASISU_ASSERT_CALLER_ERROR();
			return g_unpack_format_info[0];
		}
		BASISU_ASSERT(g_unpack_format_info[(uint32_t)fmt].m_format == fmt);
		return g_unpack_format_info[(uint32_t)fmt];
	}

	unpack_format get_astc_unpack_format(uint32_t block_width, uint32_t block_height)
	{
		for (uint32_t i = (uint32_t)unpack_format::cASTC_4x4; i <= (uint32_t)unpack_format::cASTC_12x12; i++)
			if ((g_unpack_format_info[i].m_block_width == block_width) && (g_unpack_format_info[i].m_block_height == block_height))
				return (unpack_format)i;
		return unpack_format::cInvalid;
	}

	// ---- Uncompressed layout table -----------------------------------------------------------------------------------------------------------------

	// Field shorthands: channel, bit offset, bits.
#define UL_R(o, b) { layout_channel::cR, (uint8_t)(o), (uint8_t)(b) }
#define UL_G(o, b) { layout_channel::cG, (uint8_t)(o), (uint8_t)(b) }
#define UL_B(o, b) { layout_channel::cB, (uint8_t)(o), (uint8_t)(b) }
#define UL_A(o, b) { layout_channel::cA, (uint8_t)(o), (uint8_t)(b) }
#define UL_L(o, b) { layout_channel::cL, (uint8_t)(o), (uint8_t)(b) }
#define UL_X(o, b) { layout_channel::cX, (uint8_t)(o), (uint8_t)(b) }
#define UL_NONE { layout_channel::cX, 0, 0 }
#define UL_ROW(f, bpp, n, f0, f1, f2, f3, kind, packed) { uncompressed_format::f, &(#f)[1], bpp, n, { f0, f1, f2, f3 }, numeric_kind::kind, packed, 0 }

	static const uncompressed_layout g_uncompressed_layouts[] =
	{
		// 8-bit UNORM
		UL_ROW(cR8_UNORM,            1, 1, UL_R(0, 8),  UL_NONE,     UL_NONE,      UL_NONE,      cUNorm, false),
		UL_ROW(cR8G8_UNORM,          2, 2, UL_R(0, 8),  UL_G(8, 8),  UL_NONE,      UL_NONE,      cUNorm, false),
		UL_ROW(cR8G8B8_UNORM,        3, 3, UL_R(0, 8),  UL_G(8, 8),  UL_B(16, 8),  UL_NONE,      cUNorm, false),
		UL_ROW(cB8G8R8_UNORM,        3, 3, UL_B(0, 8),  UL_G(8, 8),  UL_R(16, 8),  UL_NONE,      cUNorm, false),
		UL_ROW(cR8G8B8A8_UNORM,      4, 4, UL_R(0, 8),  UL_G(8, 8),  UL_B(16, 8),  UL_A(24, 8),  cUNorm, false),
		UL_ROW(cB8G8R8A8_UNORM,      4, 4, UL_B(0, 8),  UL_G(8, 8),  UL_R(16, 8),  UL_A(24, 8),  cUNorm, false),
		UL_ROW(cR8G8B8X8_UNORM,      4, 4, UL_R(0, 8),  UL_G(8, 8),  UL_B(16, 8),  UL_X(24, 8),  cUNorm, false),
		UL_ROW(cB8G8R8X8_UNORM,      4, 4, UL_B(0, 8),  UL_G(8, 8),  UL_R(16, 8),  UL_X(24, 8),  cUNorm, false),
		UL_ROW(cA8_UNORM,            1, 1, UL_A(0, 8),  UL_NONE,     UL_NONE,      UL_NONE,      cUNorm, false),
		UL_ROW(cL8_UNORM,            1, 1, UL_L(0, 8),  UL_NONE,     UL_NONE,      UL_NONE,      cUNorm, false),
		UL_ROW(cL8A8_UNORM,          2, 2, UL_L(0, 8),  UL_A(8, 8),  UL_NONE,      UL_NONE,      cUNorm, false),
		// 8-bit SNORM
		UL_ROW(cR8_SNORM,            1, 1, UL_R(0, 8),  UL_NONE,     UL_NONE,      UL_NONE,      cSNorm, false),
		UL_ROW(cR8G8_SNORM,          2, 2, UL_R(0, 8),  UL_G(8, 8),  UL_NONE,      UL_NONE,      cSNorm, false),
		UL_ROW(cR8G8B8_SNORM,        3, 3, UL_R(0, 8),  UL_G(8, 8),  UL_B(16, 8),  UL_NONE,      cSNorm, false),
		UL_ROW(cB8G8R8_SNORM,        3, 3, UL_B(0, 8),  UL_G(8, 8),  UL_R(16, 8),  UL_NONE,      cSNorm, false),
		UL_ROW(cR8G8B8A8_SNORM,      4, 4, UL_R(0, 8),  UL_G(8, 8),  UL_B(16, 8),  UL_A(24, 8),  cSNorm, false),
		UL_ROW(cB8G8R8A8_SNORM,      4, 4, UL_B(0, 8),  UL_G(8, 8),  UL_R(16, 8),  UL_A(24, 8),  cSNorm, false),
		// 16-bit UNORM
		UL_ROW(cR16_UNORM,           2, 1, UL_R(0, 16), UL_NONE,     UL_NONE,      UL_NONE,      cUNorm, false),
		UL_ROW(cR16G16_UNORM,        4, 2, UL_R(0, 16), UL_G(16, 16),UL_NONE,      UL_NONE,      cUNorm, false),
		UL_ROW(cR16G16B16_UNORM,     6, 3, UL_R(0, 16), UL_G(16, 16),UL_B(32, 16), UL_NONE,      cUNorm, false),
		UL_ROW(cR16G16B16A16_UNORM,  8, 4, UL_R(0, 16), UL_G(16, 16),UL_B(32, 16), UL_A(48, 16), cUNorm, false),
		UL_ROW(cA16_UNORM,           2, 1, UL_A(0, 16), UL_NONE,     UL_NONE,      UL_NONE,      cUNorm, false),
		UL_ROW(cL16_UNORM,           2, 1, UL_L(0, 16), UL_NONE,     UL_NONE,      UL_NONE,      cUNorm, false),
		UL_ROW(cL16A16_UNORM,        4, 2, UL_L(0, 16), UL_A(16, 16),UL_NONE,      UL_NONE,      cUNorm, false),
		// 16-bit SNORM
		UL_ROW(cR16_SNORM,           2, 1, UL_R(0, 16), UL_NONE,     UL_NONE,      UL_NONE,      cSNorm, false),
		UL_ROW(cR16G16_SNORM,        4, 2, UL_R(0, 16), UL_G(16, 16),UL_NONE,      UL_NONE,      cSNorm, false),
		UL_ROW(cR16G16B16_SNORM,     6, 3, UL_R(0, 16), UL_G(16, 16),UL_B(32, 16), UL_NONE,      cSNorm, false),
		UL_ROW(cR16G16B16A16_SNORM,  8, 4, UL_R(0, 16), UL_G(16, 16),UL_B(32, 16), UL_A(48, 16), cSNorm, false),
		// Half
		UL_ROW(cR16_SFLOAT,          2, 1, UL_R(0, 16), UL_NONE,     UL_NONE,      UL_NONE,      cSFloat, false),
		UL_ROW(cR16G16_SFLOAT,       4, 2, UL_R(0, 16), UL_G(16, 16),UL_NONE,      UL_NONE,      cSFloat, false),
		UL_ROW(cR16G16B16_SFLOAT,    6, 3, UL_R(0, 16), UL_G(16, 16),UL_B(32, 16), UL_NONE,      cSFloat, false),
		UL_ROW(cR16G16B16A16_SFLOAT, 8, 4, UL_R(0, 16), UL_G(16, 16),UL_B(32, 16), UL_A(48, 16), cSFloat, false),
		// Float
		UL_ROW(cR32_SFLOAT,          4, 1, UL_R(0, 32), UL_NONE,     UL_NONE,      UL_NONE,      cSFloat, false),
		UL_ROW(cR32G32_SFLOAT,       8, 2, UL_R(0, 32), UL_G(32, 32),UL_NONE,      UL_NONE,      cSFloat, false),
		UL_ROW(cR32G32B32_SFLOAT,   12, 3, UL_R(0, 32), UL_G(32, 32),UL_B(64, 32), UL_NONE,      cSFloat, false),
		UL_ROW(cR32G32B32A32_SFLOAT,16, 4, UL_R(0, 32), UL_G(32, 32),UL_B(64, 32), UL_A(96, 32), cSFloat, false),
		// Packed 8-bit
		UL_ROW(cR3G3B2_PACK8,        1, 3, UL_R(5, 3),  UL_G(2, 3),  UL_B(0, 2),   UL_NONE,      cUNorm, true),
		UL_ROW(cB2G3R3_PACK8,        1, 3, UL_B(6, 2),  UL_G(3, 3),  UL_R(0, 3),   UL_NONE,      cUNorm, true),
		// Packed 16-bit
		UL_ROW(cR5G6B5_PACK16,       2, 3, UL_R(11, 5), UL_G(5, 6),  UL_B(0, 5),   UL_NONE,      cUNorm, true),
		UL_ROW(cB5G6R5_PACK16,       2, 3, UL_B(11, 5), UL_G(5, 6),  UL_R(0, 5),   UL_NONE,      cUNorm, true),
		UL_ROW(cR4G4B4A4_PACK16,     2, 4, UL_R(12, 4), UL_G(8, 4),  UL_B(4, 4),   UL_A(0, 4),   cUNorm, true),
		UL_ROW(cB4G4R4A4_PACK16,     2, 4, UL_B(12, 4), UL_G(8, 4),  UL_R(4, 4),   UL_A(0, 4),   cUNorm, true),
		UL_ROW(cA4B4G4R4_PACK16,     2, 4, UL_A(12, 4), UL_B(8, 4),  UL_G(4, 4),   UL_R(0, 4),   cUNorm, true),
		UL_ROW(cA4R4G4B4_PACK16,     2, 4, UL_A(12, 4), UL_R(8, 4),  UL_G(4, 4),   UL_B(0, 4),   cUNorm, true),
		UL_ROW(cX4R4G4B4_PACK16,     2, 4, UL_X(12, 4), UL_R(8, 4),  UL_G(4, 4),   UL_B(0, 4),   cUNorm, true),
		UL_ROW(cR5G5B5A1_PACK16,     2, 4, UL_R(11, 5), UL_G(6, 5),  UL_B(1, 5),   UL_A(0, 1),   cUNorm, true),
		UL_ROW(cB5G5R5A1_PACK16,     2, 4, UL_B(11, 5), UL_G(6, 5),  UL_R(1, 5),   UL_A(0, 1),   cUNorm, true),
		UL_ROW(cA1B5G5R5_PACK16,     2, 4, UL_A(15, 1), UL_B(10, 5), UL_G(5, 5),   UL_R(0, 5),   cUNorm, true),
		UL_ROW(cA1R5G5B5_PACK16,     2, 4, UL_A(15, 1), UL_R(10, 5), UL_G(5, 5),   UL_B(0, 5),   cUNorm, true),
		UL_ROW(cX1R5G5B5_PACK16,     2, 4, UL_X(15, 1), UL_R(10, 5), UL_G(5, 5),   UL_B(0, 5),   cUNorm, true),
		// Packed 32-bit
		UL_ROW(cR8G8B8A8_PACK32,     4, 4, UL_R(24, 8), UL_G(16, 8), UL_B(8, 8),   UL_A(0, 8),   cUNorm, true),
		UL_ROW(cB8G8R8A8_PACK32,     4, 4, UL_B(24, 8), UL_G(16, 8), UL_R(8, 8),   UL_A(0, 8),   cUNorm, true),
		UL_ROW(cA8B8G8R8_PACK32,     4, 4, UL_A(24, 8), UL_B(16, 8), UL_G(8, 8),   UL_R(0, 8),   cUNorm, true),
		UL_ROW(cA8R8G8B8_PACK32,     4, 4, UL_A(24, 8), UL_R(16, 8), UL_G(8, 8),   UL_B(0, 8),   cUNorm, true),
		UL_ROW(cA2B10G10R10_PACK32,  4, 4, UL_A(30, 2), UL_B(20, 10),UL_G(10, 10), UL_R(0, 10),  cUNorm, true),
		UL_ROW(cA2R10G10B10_PACK32,  4, 4, UL_A(30, 2), UL_R(20, 10),UL_G(10, 10), UL_B(0, 10),  cUNorm, true),
		UL_ROW(cR10G10B10A2_PACK32,  4, 4, UL_R(22, 10),UL_G(12, 10),UL_B(2, 10),  UL_A(0, 2),   cUNorm, true),
		UL_ROW(cB10G10R10A2_PACK32,  4, 4, UL_B(22, 10),UL_G(12, 10),UL_R(2, 10),  UL_A(0, 2),   cUNorm, true),
		UL_ROW(cB10G11R11_UFLOAT_PACK32, 4, 3, UL_B(22, 10), UL_G(11, 11), UL_R(0, 11), UL_NONE, cUFloat, true),
		UL_ROW(cE5B9G9R9_UFLOAT_PACK32,  4, 4, UL_X(27, 5),  UL_B(18, 9),  UL_G(9, 9),  UL_R(0, 9), cSharedExp, true),
		// Added in U2b (appended)
		UL_ROW(cB16G16R16_UNORM,     6, 3, UL_B(0, 16), UL_G(16, 16),UL_R(32, 16), UL_NONE,      cUNorm, false),
		UL_ROW(cB16G16R16A16_UNORM,  8, 4, UL_B(0, 16), UL_G(16, 16),UL_R(32, 16), UL_A(48, 16), cUNorm, false),
		UL_ROW(cB16G16R16_SNORM,     6, 3, UL_B(0, 16), UL_G(16, 16),UL_R(32, 16), UL_NONE,      cSNorm, false),
		UL_ROW(cB16G16R16A16_SNORM,  8, 4, UL_B(0, 16), UL_G(16, 16),UL_R(32, 16), UL_A(48, 16), cSNorm, false),
		UL_ROW(cB16G16R16_SFLOAT,    6, 3, UL_B(0, 16), UL_G(16, 16),UL_R(32, 16), UL_NONE,      cSFloat, false),
		UL_ROW(cB16G16R16A16_SFLOAT, 8, 4, UL_B(0, 16), UL_G(16, 16),UL_R(32, 16), UL_A(48, 16), cSFloat, false),
		UL_ROW(cB32G32R32_SFLOAT,   12, 3, UL_B(0, 32), UL_G(32, 32),UL_R(64, 32), UL_NONE,      cSFloat, false),
		UL_ROW(cB32G32R32A32_SFLOAT,16, 4, UL_B(0, 32), UL_G(32, 32),UL_R(64, 32), UL_A(96, 32), cSFloat, false),
		UL_ROW(cA16_SFLOAT,          2, 1, UL_A(0, 16), UL_NONE,     UL_NONE,      UL_NONE,      cSFloat, false),
		UL_ROW(cL16_SFLOAT,          2, 1, UL_L(0, 16), UL_NONE,     UL_NONE,      UL_NONE,      cSFloat, false),
		UL_ROW(cL16A16_SFLOAT,       4, 2, UL_L(0, 16), UL_A(16, 16),UL_NONE,      UL_NONE,      cSFloat, false),
		UL_ROW(cA32_SFLOAT,          4, 1, UL_A(0, 32), UL_NONE,     UL_NONE,      UL_NONE,      cSFloat, false),
		UL_ROW(cL32_SFLOAT,          4, 1, UL_L(0, 32), UL_NONE,     UL_NONE,      UL_NONE,      cSFloat, false),
		UL_ROW(cL32A32_SFLOAT,       8, 2, UL_L(0, 32), UL_A(32, 32),UL_NONE,      UL_NONE,      cSFloat, false),
		UL_ROW(cA8B8G8R8_BYTES,      4, 4, UL_A(0, 8),  UL_B(8, 8),  UL_G(16, 8),  UL_R(24, 8),  cUNorm, false),
		UL_ROW(cR11G11B10_UFLOAT_PACK32, 4, 3, UL_R(21, 11), UL_G(10, 11), UL_B(0, 10), UL_NONE, cUFloat, true)
	};
	static_assert(std::size(g_uncompressed_layouts) == (size_t)uncompressed_format::cTotal, "g_uncompressed_layouts out of sync with uncompressed_format");

#undef UL_R
#undef UL_G
#undef UL_B
#undef UL_A
#undef UL_L
#undef UL_X
#undef UL_NONE
#undef UL_ROW

	const uncompressed_layout& get_uncompressed_layout(uncompressed_format fmt)
	{
		if ((uint32_t)fmt >= (uint32_t)uncompressed_format::cTotal)
		{
			BASISU_ASSERT_CALLER_ERROR();
			return g_uncompressed_layouts[0];
		}
		BASISU_ASSERT(g_uncompressed_layouts[(uint32_t)fmt].m_format == fmt);
		return g_uncompressed_layouts[(uint32_t)fmt];
	}

	bool is_valid_uncompressed_layout(const uncompressed_layout& layout)
	{
		if ((layout.m_bytes_per_pixel < 1) || (layout.m_bytes_per_pixel > 16) || (layout.m_num_fields < 1) || (layout.m_num_fields > 4))
			return false;
		// Swap unit: packed layouts swap the whole word; the others one component (glTypeSize), the size of every field.
		if ((layout.m_swap_size > 1) && ((layout.m_swap_size > 4) || (layout.m_bytes_per_pixel % layout.m_swap_size)))
			return false;
		if ((layout.m_swap_size > 1) && layout.m_packed && (layout.m_swap_size != layout.m_bytes_per_pixel))
			return false;
		if (layout.m_packed && (layout.m_bytes_per_pixel > 4))
			return false;
		if ((layout.m_kind == numeric_kind::cSharedExp) && (!layout.m_packed || (layout.m_bytes_per_pixel != 4)))
			return false;

		uint32_t channels_seen = 0;
		for (uint32_t i = 0; i < layout.m_num_fields; i++)
		{
			const uncompressed_field& f = layout.m_fields[i];
			if ((uint32_t)f.m_channel > (uint32_t)layout_channel::cX)
				return false;
			if ((f.m_bits < 1) || ((uint32_t)f.m_bit_offset + f.m_bits > layout.m_bytes_per_pixel * 8))
				return false;

			if (layout.m_packed)
			{
				// UNORM fields up to 16 bits (the decode math is 64-bit, but no packed format has wider ones); small floats 10 or 11 bits.
				if (f.m_bits > 16)
					return false;
				if ((layout.m_kind == numeric_kind::cUFloat) && (f.m_channel != layout_channel::cX) && (f.m_bits != 10) && (f.m_bits != 11))
					return false;
				if ((layout.m_kind == numeric_kind::cSNorm) || (layout.m_kind == numeric_kind::cSFloat))
					return false;
			}
			else
			{
				if ((f.m_bit_offset & 7) || ((f.m_bits != 8) && (f.m_bits != 16) && (f.m_bits != 32)))
					return false;
				if ((layout.m_swap_size > 1) && ((f.m_bits / 8u) != layout.m_swap_size))
					return false;
				if (((layout.m_kind == numeric_kind::cUNorm) || (layout.m_kind == numeric_kind::cSNorm)) && (f.m_bits == 32))
					return false;
				if ((layout.m_kind == numeric_kind::cSFloat) && (f.m_bits == 8))
					return false;
				if ((layout.m_kind == numeric_kind::cUFloat) || (layout.m_kind == numeric_kind::cSharedExp))
					return false;
			}

			// Each color channel at most once.
			if (f.m_channel != layout_channel::cX)
			{
				const uint32_t bit = 1u << (uint32_t)f.m_channel;
				if (channels_seen & bit)
					return false;
				channels_seen |= bit;
			}
		}

		// Luminance doesn't mix with R, G or B.
		const uint32_t rgb_bits = (1u << (uint32_t)layout_channel::cR) | (1u << (uint32_t)layout_channel::cG) | (1u << (uint32_t)layout_channel::cB);
		if ((channels_seen & (1u << (uint32_t)layout_channel::cL)) && (channels_seen & rgb_bits))
			return false;
		if (!channels_seen)
			return false;

		return true;
	}

	uncompressed_layout_props get_uncompressed_layout_props(const uncompressed_layout& layout)
	{
		uncompressed_layout_props p;
		clear_obj(p);

		bool has[6] = { false, false, false, false, false, false };
		uint32_t bits[6] = { 0, 0, 0, 0, 0, 0 };
		uint32_t max_bits = 0;
		for (uint32_t i = 0; i < minimum<uint32_t>(layout.m_num_fields, 4); i++)
		{
			const uncompressed_field& f = layout.m_fields[i];
			const uint32_t c = minimum<uint32_t>((uint32_t)f.m_channel, 5);
			if (c == (uint32_t)layout_channel::cX)
				continue;
			has[c] = true;
			bits[c] = f.m_bits;
			max_bits = maximum(max_bits, (uint32_t)f.m_bits);
		}

		const bool r = has[0], g = has[1], b = has[2], a = has[3], l = has[4];
		if (l)
			p.m_channels = a ? channel_set::cLA : channel_set::cL;
		else if (r && g && b)
			p.m_channels = a ? channel_set::cRGBA : channel_set::cRGB;
		else if (r && g)
			p.m_channels = channel_set::cRG;
		else if (r)
			p.m_channels = channel_set::cR;
		else
			p.m_channels = channel_set::cA;	// alpha only (or a malformed layout, which is_valid_uncompressed_layout() rejects)
		p.m_alpha = a;

		switch (layout.m_kind)
		{
		case numeric_kind::cUNorm:
			p.m_kind = (max_bits <= 8) ? unpacked_kind::cLDR8 : unpacked_kind::cUNorm16;
			break;
		default:
			p.m_kind = unpacked_kind::cFloat;
			break;
		}

		// Precision per output channel. Luminance feeds R, G and B. Channels the layout doesn't store get the widest stored precision, so
		// they never lower the PNG bit depth choice (their fixed 0/max values convert exactly at any precision).
		const bool is_float = (layout.m_kind == numeric_kind::cSFloat) || (layout.m_kind == numeric_kind::cUFloat) || (layout.m_kind == numeric_kind::cSharedExp);
		for (uint32_t c = 0; c < 4; c++)
		{
			uint32_t cb = (c < 3) ? (l ? bits[4] : bits[c]) : bits[3];
			if (!cb)
				cb = max_bits;
			if (is_float)
				cb = 16;
			p.m_channel_bits[c] = (uint8_t)minimum<uint32_t>(cb, 16);
		}

		p.m_float32 = ((layout.m_kind == numeric_kind::cSFloat) && (max_bits == 32)) || ((layout.m_kind == numeric_kind::cSNorm) && (max_bits == 16));
		p.m_signed = (layout.m_kind == numeric_kind::cSNorm) || (layout.m_kind == numeric_kind::cSFloat);
		p.m_hdr = is_float;
		return p;
	}

	// ---- unpacked_image ---------------------------------------------------------------------------------------------------------------------------

	void unpacked_image::clear()
	{
		m_kind = unpacked_kind::cLDR8;
		m_width = 0;
		m_height = 0;
		m_ldr.clear();
		m_u16.clear();
		m_float.clear();
		m_channels = channel_set::cRGBA;
		m_alpha_stored = false;
		m_snorm = false;
		m_signed_hdr = false;
		m_hdr = false;
		m_float32 = false;
		for (uint32_t i = 0; i < 4; i++)
			m_channel_bits[i] = 8;
		m_num_invalid_blocks = 0;
	}

	bool unpacked_image::alloc(unpacked_kind kind, uint32_t width, uint32_t height)
	{
		clear();
		if (!width || !height || (((uint64_t)width * height) > UINT32_MAX))
			return false;

		bool ok = false;
		switch (kind)
		{
		case unpacked_kind::cLDR8:
			ok = m_ldr.try_alloc(width, height, color_rgba(0, 0, 0, 255));
			break;
		case unpacked_kind::cUNorm16:
		{
			// Element and byte counts in 64 bits: on 32-bit builds width*height*4 (and its byte size) can exceed size_t.
			const uint64_t n64 = (uint64_t)width * height * 4;
			if ((n64 * sizeof(uint16_t)) > (uint64_t)(SIZE_MAX / 2))
				break;
			const size_t n = (size_t)n64;
			ok = m_u16.try_resize(n);
			if (ok)
			{
				for (size_t i = 0; i < n; i += 4)
				{
					m_u16[i + 0] = 0;
					m_u16[i + 1] = 0;
					m_u16[i + 2] = 0;
					m_u16[i + 3] = 65535;
				}
			}
			break;
		}
		case unpacked_kind::cFloat:
			ok = m_float.try_alloc(width, height, vec4F(0.0f, 0.0f, 0.0f, 1.0f));
			break;
		default:
			BASISU_ASSERT_CALLER_ERROR();
			break;
		}

		if (!ok)
		{
			clear();
			return false;
		}

		m_kind = kind;
		m_width = width;
		m_height = height;
		return true;
	}

	vec4F unpacked_image::get_pixel_float(uint32_t x, uint32_t y) const
	{
		BASISU_ASSERT((x < m_width) && (y < m_height));
		switch (m_kind)
		{
		case unpacked_kind::cLDR8:
		{
			const color_rgba& c = m_ldr(x, y);
			return vec4F(c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f);
		}
		case unpacked_kind::cUNorm16:
		{
			const uint16_t* p = get_u16_ptr(x, y);
			return vec4F(p[0] / 65535.0f, p[1] / 65535.0f, p[2] / 65535.0f, p[3] / 65535.0f);
		}
		default:
			return m_float(x, y);
		}
	}

	// ---- Small helpers ----------------------------------------------------------------------------------------------------------------------------

	static inline uint32_t read_le(const uint8_t* p, uint32_t num_bytes)
	{
		uint32_t v = 0;
		for (uint32_t i = 0; i < num_bytes; i++)
			v |= (uint32_t)p[i] << (8 * i);
		return v;
	}

	// An n-bit (1..8) UNORM value as 8 bits by bit replication (5 bits: (v << 3) | (v >> 2)): what basisu's other decoders (basisu_pack's
	// -unpack_png, dds_transcoder, expand5/expand6) and GPUs do. It differs from round(v * 255 / (2^n - 1)) by 1 for some 5 and 6-bit values,
	// so the 565 / 1555 / 4444 layouts decode exactly as they do elsewhere in basisu.
	static inline uint8_t unorm_to_8(uint32_t v, uint32_t bits)
	{
		uint32_t r = 0, filled = 0;
		while (filled < 8)
		{
			r = (r << bits) | v;
			filled += bits;
		}
		return (uint8_t)(r >> (filled - 8));
	}

	// round(v * 65535 / max), rounding half up (exact integer math; max >= 1, v <= max <= 65535): wider UNORM sources (10, 11, 16-bit) as 16
	// bits, so the 8-bit view can recover the source value exactly (see unpack_save_options::m_png_bits).
	static inline uint16_t unorm_to_16(uint32_t v, uint32_t max_val) { return (uint16_t)(((uint64_t)v * 65535 * 2 + max_val) / ((uint64_t)max_val * 2)); }

	// SNORM n bits (two's complement v in the low n bits) -> max(-1, v / (2^(n-1) - 1)). A single correctly rounded division.
	static inline float snorm_to_float(uint32_t v, uint32_t bits)
	{
		const int32_t sv = (int32_t)(v << (32 - bits)) >> (32 - bits);
		const float f = (float)sv / (float)((1 << (bits - 1)) - 1);
		return (f < -1.0f) ? -1.0f : f;
	}

	// ---- Uncompressed row decoder -----------------------------------------------------------------------------------------------------------------

	// Decodes num_pixels pixels of one row (pSrc: the row's first byte) into row y of img, which was allocated for the layout's kind.
	static void decode_uncompressed_row(const uncompressed_layout& layout, const uint8_t* pSrc, uint32_t num_pixels, unpacked_image& img, uint32_t y)
	{
		const uint32_t bpp = layout.m_bytes_per_pixel;
		const uint32_t swap = (layout.m_swap_size > 1) ? layout.m_swap_size : 0;

		for (uint32_t x = 0; x < num_pixels; x++)
		{
			// Gather the pixel's bytes, byte swapped (in units of m_swap_size) if the data is big-endian, so it reads as little-endian below.
			uint8_t px[16];
			const uint8_t* pPix = pSrc + (size_t)x * bpp;
			if (swap)
			{
				for (uint32_t i = 0; i < bpp; i += swap)
					for (uint32_t j = 0; j < swap; j++)
						px[i + j] = pPix[i + swap - 1 - j];
			}
			else
			{
				memcpy(px, pPix, bpp);
			}

			const uint32_t word = layout.m_packed ? read_le(px, bpp) : 0;

			// Each field's raw value, by channel (R, G, B, A, L); X fields are skipped.
			uint32_t raw[5] = { 0, 0, 0, 0, 0 };
			uint32_t bits[5] = { 0, 0, 0, 0, 0 };
			bool has[5] = { false, false, false, false, false };
			for (uint32_t i = 0; i < layout.m_num_fields; i++)
			{
				const uncompressed_field& f = layout.m_fields[i];
				if (f.m_channel == layout_channel::cX)
					continue;
				const uint32_t c = (uint32_t)f.m_channel;
				if (layout.m_packed)
					raw[c] = (word >> f.m_bit_offset) & ((1u << f.m_bits) - 1u);
				else
					raw[c] = read_le(px + f.m_bit_offset / 8, f.m_bits / 8);
				bits[c] = f.m_bits;
				has[c] = true;
			}

			// Luminance replicates to RGB.
			if (has[4])
			{
				for (uint32_t c = 0; c < 3; c++)
				{
					raw[c] = raw[4];
					bits[c] = bits[4];
					has[c] = true;
				}
			}

			switch (img.m_kind)
			{
			case unpacked_kind::cLDR8:
			{
				// UNORM, every field <= 8 bits.
				color_rgba& c = img.m_ldr(x, y);
				for (uint32_t i = 0; i < 4; i++)
					if (has[i])
						c.m_comps[i] = unorm_to_8(raw[i], bits[i]);
				break;
			}
			case unpacked_kind::cUNorm16:
			{
				uint16_t* pDst = img.get_u16_ptr(x, y);
				for (uint32_t i = 0; i < 4; i++)
					if (has[i])
						pDst[i] = unorm_to_16(raw[i], (1u << bits[i]) - 1u);
				break;
			}
			default:
			{
				vec4F& c = img.m_float(x, y);
				if (layout.m_kind == numeric_kind::cSharedExp)
				{
					astc_helpers::unpack_rgb9e5(word, c[0], c[1], c[2]);
					break;
				}

				for (uint32_t i = 0; i < 4; i++)
				{
					if (!has[i])
						continue;
					switch (layout.m_kind)
					{
					case numeric_kind::cUNorm:
						c[i] = (float)raw[i] / (float)((1u << bits[i]) - 1u);
						break;
					case numeric_kind::cSNorm:
						c[i] = snorm_to_float(raw[i], bits[i]);
						break;
					case numeric_kind::cSFloat:
						if (bits[i] == 16)
							c[i] = basist::half_to_float((basist::half_float)raw[i]);
						else
							memcpy(&c[i], &raw[i], sizeof(float));
						break;
					case numeric_kind::cUFloat:
						// 11-bit (5-bit exponent, 6-bit mantissa) and 10-bit (5-bit exponent, 5-bit mantissa) unsigned floats have a half's exponent
						// bias and layout without its sign bit and low mantissa bits, so a shift makes them exact halfs.
						c[i] = basist::half_to_float((basist::half_float)(raw[i] << (15 - bits[i])));
						break;
					default:
						break;
					}
				}
				break;
			}
			}
		}
	}

	// ---- New block decoders -----------------------------------------------------------------------------------------------------------------------

	// BC4 SNORM (D3D11 functional spec 19.5.3, "BC4_SNORM"): two int8 endpoints (-128 reads as -127) and 16 3-bit indices, LSB first, row-major.
	// The endpoints are compared as stored: red_0 > red_1 selects 6 interpolated values, else 4 plus -1.0 and +1.0. Each value is one
	// correctly rounded division of the exact integer interpolation, e.g. ((7 - k) * r0 + k * r1) / (7 * 127).
	static void decode_bc4_snorm(const uint8_t* pBlock, float* pDst, uint32_t dst_stride)
	{
		const int s0 = (int8_t)pBlock[0], s1 = (int8_t)pBlock[1];
		const int r0 = (s0 == -128) ? -127 : s0, r1 = (s1 == -128) ? -127 : s1;

		float vals[8];
		vals[0] = (float)r0 / 127.0f;
		vals[1] = (float)r1 / 127.0f;
		if (s0 > s1)
		{
			for (int k = 1; k <= 6; k++)
				vals[k + 1] = (float)((7 - k) * r0 + k * r1) / (7.0f * 127.0f);
		}
		else
		{
			for (int k = 1; k <= 4; k++)
				vals[k + 1] = (float)((5 - k) * r0 + k * r1) / (5.0f * 127.0f);
			vals[6] = -1.0f;
			vals[7] = 1.0f;
		}

		uint64_t idx_bits = 0;
		for (uint32_t i = 0; i < 6; i++)
			idx_bits |= (uint64_t)pBlock[2 + i] << (8 * i);

		for (uint32_t i = 0; i < 16; i++)
			pDst[i * dst_stride] = vals[(idx_bits >> (3 * i)) & 7];
	}

	// EAC R11 (Khronos Data Format Spec 21.3 / GL ES 3.0 C.1.5-6): byte 0 base codeword, byte 1 multiplier (high nibble) and modifier table
	// (low nibble), then 16 3-bit selectors as a big-endian 48-bit number, texel (x, y) at bits 47 - 3 * (x * 4 + y). Unsigned: base * 8 + 4 +
	// modifier * multiplier * 8 (multiplier 0: + modifier), clamped to [0, 2047]. Signed: the base is int8 (-128 reads as -127), no +4,
	// clamped to [-1023, 1023]. pVals gets the 16 values row-major.
	static void decode_eac11(const uint8_t* pBlock, bool is_signed, int* pVals)
	{
		const int mul = pBlock[1] >> 4;
		const int8_t* pTable = g_etc2_eac_tables[pBlock[1] & 15];

		uint64_t sels = 0;
		for (uint32_t i = 0; i < 6; i++)
			sels = (sels << 8) | pBlock[2 + i];

		int base;
		if (is_signed)
		{
			const int b = (int8_t)pBlock[0];
			base = ((b == -128) ? -127 : b) * 8;
		}
		else
			base = pBlock[0] * 8 + 4;

		for (uint32_t y = 0; y < 4; y++)
		{
			for (uint32_t x = 0; x < 4; x++)
			{
				const int m = pTable[(sels >> (45 - 3 * (x * 4 + y))) & 7];
				const int v = base + (mul ? (m * mul * 8) : m);
				pVals[x + y * 4] = is_signed ? clamp<int>(v, -1023, 1023) : clamp<int>(v, 0, 2047);
			}
		}
	}

	// ETC2 RGB8A1, punch-through alpha (Khronos Data Format Spec 22.2 / GL ES 3.0 C.1.3). The bit that is ETC2 RGB's "diff" bit is the "opaque"
	// flag, and there's no individual mode: the block always decodes as differential / T / H / planar, chosen exactly as in ETC2 RGB. Opaque
	// blocks decode as ETC2 RGB. In non-opaque blocks (except planar, which is always opaque) a texel whose index is 2 (MSB 1, LSB 0) is
	// transparent black (0, 0, 0, 0), and in differential mode index 0 has modifier 0, i.e. it is its subblock's base color.
	static void decode_etc2_rgb_a1(const uint8_t* pBlock, color_rgba* pPixels)
	{
		uint8_t blk[8];
		memcpy(blk, pBlock, 8);
		blk[3] |= 2;	// diff bit set: unpack_etc2_rgb() and get_etc2_rgb_block_mode() then pick differential / T / H / planar

		unpack_etc2_rgb(blk, pPixels);

		const bool opaque = (pBlock[3] & 2) != 0;
		if (opaque)
			return;

		const etc2_rgb_block_mode mode = get_etc2_rgb_block_mode(blk);
		if (mode == etc2_rgb_block_mode::cPlanar)
			return;

		// Pixel index bits: bytes 4..7 as a big-endian word, texel i = x * 4 + y has its MSB at bit 16 + i and its LSB at bit i.
		const uint32_t idx_bits = ((uint32_t)pBlock[4] << 24) | ((uint32_t)pBlock[5] << 16) | ((uint32_t)pBlock[6] << 8) | pBlock[7];
		const bool flip = (pBlock[3] & 1) != 0;

		for (uint32_t y = 0; y < 4; y++)
		{
			for (uint32_t x = 0; x < 4; x++)
			{
				const uint32_t i = x * 4 + y;
				const uint32_t idx = (((idx_bits >> (16 + i)) & 1) << 1) | ((idx_bits >> i) & 1);
				color_rgba& c = pPixels[x + y * 4];

				if (idx == 2)
				{
					c.set(0, 0, 0, 0);
				}
				else if ((idx == 0) && (mode == etc2_rgb_block_mode::cDifferential))
				{
					// The subblock's base color: 5-bit base, plus the 3-bit signed delta for the second subblock (no overflow: this is
					// differential mode), expanded to 8 bits by bit replication. Subblocks are 2x4 (flip 0, side by side) or 4x2 (flip 1).
					const bool second = flip ? (y >= 2) : (x >= 2);
					for (uint32_t ch = 0; ch < 3; ch++)
					{
						int v = pBlock[ch] >> 3;
						if (second)
							v += (int)((pBlock[ch] & 7) ^ 4) - 4;
						c.m_comps[ch] = (uint8_t)((v << 3) | (v >> 2));
					}
				}
			}
		}
	}

	// ATC RGBA explicit alpha (GL_ATC_RGBA_EXPLICIT_ALPHA_AMD): 8 bytes of 4-bit alphas (a little-endian 64-bit number, texel i = x + y * 4 at
	// bits 4i..4i+3, as BC2), then an ATC color block.
	static void decode_atc_explicit(const uint8_t* pBlock, color_rgba* pPixels)
	{
		unpack_atc(pBlock + 8, pPixels);
		for (uint32_t i = 0; i < 16; i++)
		{
			const uint32_t a = (pBlock[i >> 1] >> ((i & 1) * 4)) & 15;
			pPixels[i].a = (uint8_t)(a * 17);
		}
	}

	// ---- ASTC block validation --------------------------------------------------------------------------------------------------------------------

	// Block classification goes through get_astc_block_kind() (basisu_gpu_texture.h): the same decoder unpack_block() / unpack_block_hdr() use,
	// so this file never picks an ASTC decoder itself. It only classifies (the LDR/HDR profile choice when the container doesn't say, and the
	// scan stats that pick the route); texels always come from one decode per block by unpack_block() / unpack_block_hdr().

	void scan_astc_blocks(const void* pBlocks, size_t num_blocks, uint32_t block_width, uint32_t block_height, astc_scan_result& result)
	{
		result = astc_scan_result();
		if (!astc_helpers::is_valid_block_size(block_width, block_height) || (num_blocks && !pBlocks))
		{
			BASISU_ASSERT_CALLER_ERROR();
			return;
		}
		result.m_num_blocks = num_blocks;
		const uint8_t* p = static_cast<const uint8_t*>(pBlocks);
		for (size_t i = 0; i < num_blocks; i++)
		{
			const astc_block_kind c = get_astc_block_kind(p + i * 16, block_width, block_height);
			if (c == astc_block_kind::cInvalid)
				result.m_num_invalid++;
			else if (c == astc_block_kind::cHDR)
				result.m_num_hdr++;
		}
	}

	// ---- Block decode dispatch --------------------------------------------------------------------------------------------------------------------

	static const color_rgba g_astc_ldr_error_color(255, 0, 255, 255);	// the ASTC spec's error color (magenta), also used for other unsupported blocks

	// Returns the ASTC HDR texture_format for a block size, for unpack_block_hdr(), or cInvalidTextureFormat for a size ASTC doesn't define.
	// Every ASTC HDR size goes through unpack_block_hdr(), so they all use the same decoder as gpu_image::unpack_hdr() (Google's by default:
	// a third-party decoder that validates our ASTC blocks; the -test agreement check compares it with astc_helpers at every size).
	static texture_format get_astc_hdr_texture_format(uint32_t bw, uint32_t bh)
	{
		static const struct { uint8_t m_w, m_h; texture_format m_fmt; } s_formats[] =
		{
			{ 4, 4, texture_format::cASTC_HDR_4x4 }, { 5, 4, texture_format::cASTC_HDR_5x4 }, { 5, 5, texture_format::cASTC_HDR_5x5 },
			{ 6, 5, texture_format::cASTC_HDR_6x5 }, { 6, 6, texture_format::cASTC_HDR_6x6 }, { 8, 5, texture_format::cASTC_HDR_8x5 },
			{ 8, 6, texture_format::cASTC_HDR_8x6 }, { 10, 5, texture_format::cASTC_HDR_10x5 }, { 10, 6, texture_format::cASTC_HDR_10x6 },
			{ 8, 8, texture_format::cASTC_HDR_8x8 }, { 10, 8, texture_format::cASTC_HDR_10x8 }, { 10, 10, texture_format::cASTC_HDR_10x10 },
			{ 12, 10, texture_format::cASTC_HDR_12x10 }, { 12, 12, texture_format::cASTC_HDR_12x12 }
		};
		for (const auto& f : s_formats)
			if ((f.m_w == bw) && (f.m_h == bh))
				return f.m_fmt;
		return texture_format::cInvalidTextureFormat;
	}

	// LDR block formats -> RGBA8. pPixels holds block_width * block_height pixels, row-major. Returns false for an invalid block, whose
	// pixels are then the policy color.
	static bool decode_block_ldr(unpack_format fmt, const uint8_t* pBlock, uint32_t bw, uint32_t bh, bool astc_srgb, color_rgba* pPixels)
	{
		// Channels a format doesn't write stay (0, 0, 0, 255).
		for (uint32_t i = 0; i < bw * bh; i++)
			pPixels[i].set(0, 0, 0, 255);

		switch (fmt)
		{
		case unpack_format::cBC1:
			return unpack_block(texture_format::cBC1, pBlock, pPixels, false);
		case unpack_format::cBC1_RGB:
			// As ktx2_transcoder decodes KTX2 BC1_RGB: without punch-through alpha, so index 3 of a 3-color block is opaque black.
			basist::bcu::unpack_bc1(pBlock, reinterpret_cast<basist::color_rgba*>(pPixels), false);
			return true;
		case unpack_format::cBC2:
			basist::bcu::unpack_bc2(pBlock, reinterpret_cast<basist::color_rgba*>(pPixels));
			return true;
		case unpack_format::cBC3:
			return unpack_block(texture_format::cBC3, pBlock, pPixels, false);
		case unpack_format::cBC4:
			return unpack_block(texture_format::cBC4, pBlock, pPixels, false);
		case unpack_format::cBC5:
			return unpack_block(texture_format::cBC5, pBlock, pPixels, false);
		case unpack_format::cBC7:
			if (!basist::bc7u::unpack_bc7(pBlock, reinterpret_cast<basist::color_rgba*>(pPixels)))
			{
				// Reserved mode (first byte 0): transparent black, as D3D11 and both transcoders decode it.
				for (uint32_t i = 0; i < 16; i++)
					pPixels[i].set(0, 0, 0, 0);
				return false;
			}
			return true;
		case unpack_format::cETC1:
		case unpack_format::cETC2_RGB:
			// ETC1 too: the ETC2 decoder is identical on every valid ETC1 block, and defines the blocks ETC1 leaves undefined.
			return unpack_etc2_rgb(pBlock, pPixels);
		case unpack_format::cETC2_RGB_A1:
			decode_etc2_rgb_a1(pBlock, pPixels);
			return true;
		case unpack_format::cETC2_RGBA:
			return unpack_block(texture_format::cETC2_RGBA, pBlock, pPixels, false);
		case unpack_format::cATC_RGB:
			// ATC RGB is opaque. unpack_atc() sets alpha 255 for every color (since its interpolated-mode fix); forcing it again here is a cheap defense.
			unpack_atc(pBlock, pPixels);
			for (uint32_t i = 0; i < 16; i++)
				pPixels[i].a = 255;
			return true;
		case unpack_format::cATC_RGBA_EXPLICIT:
			decode_atc_explicit(pBlock, pPixels);
			return true;
		case unpack_format::cATC_RGBA_INTERP:
			return unpack_block(texture_format::cATC_RGBA_INTERPOLATED_ALPHA, pBlock, pPixels, false);
		case unpack_format::cPVRTC2_4_RGBA:
			if (!unpack_pvrtc2(pBlock, pPixels))
			{
				for (uint32_t i = 0; i < 16; i++)
					pPixels[i] = g_astc_ldr_error_color;
				return false;
			}
			return true;
		case unpack_format::cFXT1_RGB:
			if (!unpack_fxt1(pBlock, pPixels))
			{
				for (uint32_t i = 0; i < 32; i++)
					pPixels[i] = g_astc_ldr_error_color;
				return false;
			}
			return true;
		case unpack_format::cUASTC_4x4:
		{
			basist::uastc_block ublk;
			memcpy(&ublk, pBlock, sizeof(ublk));
			if (!basist::unpack_uastc(ublk, reinterpret_cast<basist::color32*>(pPixels), false))
			{
				for (uint32_t i = 0; i < 16; i++)
					pPixels[i] = g_astc_ldr_error_color;
				return false;
			}
			return true;
		}
		default:
			break;
		}

		if (unpack_format_is_astc(fmt))
		{
			// LDR profile: each block is decoded exactly once, by unpack_block() (one decoder, see basisu_gpu_texture.h). On failure (an invalid
			// block, or an HDR block: any HDR endpoint mode or an HDR void-extent) it returns false with the whole block already the error color.
			const texture_format tf = get_astc_ldr_texture_format(bw, bh);
			BASISU_ASSERT(tf != texture_format::cInvalidTextureFormat);
			return unpack_block(tf, pBlock, pPixels, astc_srgb);
		}

		BASISU_ASSERT(0);
		return false;
	}

	// Float block formats (BC4/BC5 SNORM, BC6H, EAC SNORM, ASTC HDR) -> RGBA float. Returns false for an invalid block (pixels then hold the
	// policy color).
	static bool decode_block_float(unpack_format fmt, const uint8_t* pBlock, uint32_t bw, uint32_t bh, vec4F* pPixels)
	{
		for (uint32_t i = 0; i < bw * bh; i++)
			pPixels[i].set(0.0f, 0.0f, 0.0f, 1.0f);

		switch (fmt)
		{
		case unpack_format::cBC4_SNORM:
			decode_bc4_snorm(pBlock, &pPixels[0][0], 4);
			return true;
		case unpack_format::cBC5_SNORM:
			decode_bc4_snorm(pBlock, &pPixels[0][0], 4);
			decode_bc4_snorm(pBlock + 8, &pPixels[0][1], 4);
			return true;
		case unpack_format::cEAC_R11_SNORM:
		case unpack_format::cEAC_RG11_SNORM:
		{
			const uint32_t num_chans = (fmt == unpack_format::cEAC_RG11_SNORM) ? 2 : 1;
			for (uint32_t c = 0; c < num_chans; c++)
			{
				int vals[16];
				decode_eac11(pBlock + c * 8, true, vals);
				for (uint32_t i = 0; i < 16; i++)
					pPixels[i][c] = (float)vals[i] / 1023.0f;
			}
			return true;
		}
		case unpack_format::cBC6H_UF16:
		case unpack_format::cBC6H_SF16:
		{
			// The same decoder unpack_block_hdr() calls, here so a reserved mode block (decoded to 0, as D3D does) can be counted.
			basist::half_float half_block[16][3];
			const bool ok = basist::bcu::unpack_bc6h(pBlock, half_block, fmt == unpack_format::cBC6H_SF16);
			for (uint32_t i = 0; i < 16; i++)
				pPixels[i].set(basist::half_to_float(half_block[i][0]), basist::half_to_float(half_block[i][1]), basist::half_to_float(half_block[i][2]), 1.0f);
			return ok;
		}
		default:
			break;
		}

		if (unpack_format_is_astc(fmt))
		{
			// HDR profile: every valid block (LDR or HDR) decodes, through unpack_block_hdr() at every block size (the same decoder as
			// gpu_image::unpack_hdr() and basisu_pack's -unpack_png).
			const texture_format tf = get_astc_hdr_texture_format(bw, bh);
			BASISU_ASSERT(tf != texture_format::cInvalidTextureFormat);
			// Not an ASTC block size (a caller error, asserted above): the error color, without decoding.
			if (tf == texture_format::cInvalidTextureFormat)
			{
				for (uint32_t i = 0; i < bw * bh; i++)
					pPixels[i].set(1.0f, 0.0f, 1.0f, 1.0f);
				return false;
			}

			// Each block is decoded exactly once, by unpack_block_hdr(): on failure it returns false with the whole block already the error color.
			return unpack_block_hdr(tf, pBlock, pPixels);
		}

		BASISU_ASSERT(0);
		return false;
	}

	// ---- unpack_image_data() ----------------------------------------------------------------------------------------------------------------------

	uint64_t get_unpack_image_size(unpack_format fmt, const uncompressed_layout* pLayout, uint32_t width, uint32_t height)
	{
		if ((uint32_t)fmt >= (uint32_t)unpack_format::cTotal || (fmt == unpack_format::cInvalid))
			return 0;
		if (fmt == unpack_format::cUncompressed)
		{
			if (!pLayout || !is_valid_uncompressed_layout(*pLayout))
				return 0;
			return (uint64_t)width * height * pLayout->m_bytes_per_pixel;
		}
		const unpack_format_info& info = get_unpack_format_info(fmt);
		const uint64_t bx = maximum<uint64_t>(((uint64_t)width + info.m_block_width - 1) / info.m_block_width, info.m_min_blocks);
		const uint64_t by = maximum<uint64_t>(((uint64_t)height + info.m_block_height - 1) / info.m_block_height, info.m_min_blocks);
		return bx * by * info.m_bytes_per_block;
	}

	bool validate_unpack_input(unpack_format fmt, const uncompressed_layout* pLayout, uint32_t width, uint32_t height, std::string& error_msg)
	{
		error_msg.clear();
		if (((uint32_t)fmt >= (uint32_t)unpack_format::cTotal) || (fmt == unpack_format::cInvalid))
		{
			error_msg = "invalid format";
			return false;
		}
		if ((fmt == unpack_format::cUncompressed) && (!pLayout || !is_valid_uncompressed_layout(*pLayout)))
		{
			error_msg = "invalid uncompressed layout";
			return false;
		}
		if (!width || !height || (((uint64_t)width * height) > UINT32_MAX))
		{
			error_msg = string_format("invalid image size %ux%u", width, height);
			return false;
		}
		return true;
	}

	bool unpack_image_data(unpack_format fmt, const uncompressed_layout* pLayout, const void* pData, size_t data_size,
		uint32_t width, uint32_t height, uint32_t row_pitch, const unpack_decode_options& opts, unpacked_image& img, std::string& error_msg)
	{
		error_msg.clear();
		img.clear();

		// Caller errors.
		if (((uint32_t)fmt >= (uint32_t)unpack_format::cTotal) || (fmt == unpack_format::cInvalid))
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_msg = "unpack_image_data: invalid format";
			return false;
		}
		if ((fmt == unpack_format::cUncompressed) && (!pLayout || !is_valid_uncompressed_layout(*pLayout)))
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_msg = "unpack_image_data: an uncompressed format needs a valid layout";
			return false;
		}
		if (!pData && data_size)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_msg = "unpack_image_data: null data";
			return false;
		}

		const unpack_format_info& info = get_unpack_format_info(fmt);

		// Sizes come from file headers: invalid ones are errors, not asserts.
		if (!width || !height)
		{
			error_msg = string_format("%s image has zero width or height", info.m_pName);
			return false;
		}
		if (((uint64_t)width * height) > UINT32_MAX)
		{
			error_msg = string_format("%s image is too large (%ux%u)", info.m_pName, width, height);
			return false;
		}

		// What the decode produces.
		unpacked_kind kind = info.m_unpacked_kind;
		channel_set channels = info.m_channels;
		bool alpha_stored = info.m_can_store_alpha, snorm = (info.m_kind == numeric_kind::cSNorm), hdr = info.m_hdr, float32 = false;
		uint8_t channel_bits[4] = { info.m_channel_bits, info.m_channel_bits, info.m_channel_bits, info.m_channel_bits };
		bool astc_hdr = false;

		if (fmt == unpack_format::cUncompressed)
		{
			const uncompressed_layout_props props = get_uncompressed_layout_props(*pLayout);
			kind = props.m_kind;
			channels = props.m_channels;
			alpha_stored = props.m_alpha;
			snorm = (pLayout->m_kind == numeric_kind::cSNorm);
			hdr = props.m_hdr;
			float32 = props.m_float32;
			for (uint32_t i = 0; i < 4; i++)
				channel_bits[i] = props.m_channel_bits[i];
		}

		// Data size, row by row: tight rows, or row_pitch apart.
		const uint32_t bw = info.m_block_width, bh = info.m_block_height;
		const uint64_t blocks_x = maximum<uint64_t>(((uint64_t)width + bw - 1) / bw, info.m_min_blocks);
		const uint64_t blocks_y = maximum<uint64_t>(((uint64_t)height + bh - 1) / bh, info.m_min_blocks);
		const uint64_t tight_row = (fmt == unpack_format::cUncompressed) ? ((uint64_t)width * pLayout->m_bytes_per_pixel) : (blocks_x * info.m_bytes_per_block);
		const uint64_t pitch = row_pitch ? row_pitch : tight_row;
		if (pitch < tight_row)
		{
			error_msg = string_format("%s row pitch %u is smaller than a row (%llu bytes)", info.m_pName, row_pitch, (unsigned long long)tight_row);
			return false;
		}
		const bool pvrtc1_4 = (fmt == unpack_format::cPVRTC1_4_RGB) || (fmt == unpack_format::cPVRTC1_4_RGBA);
		const bool pvrtc1_2 = (fmt == unpack_format::cPVRTC1_2_RGB) || (fmt == unpack_format::cPVRTC1_2_RGBA);
		const bool pvrtc1 = pvrtc1_4 || pvrtc1_2;
		if (pvrtc1 && (pitch != tight_row))
		{
			error_msg = "PVRTC1 data must be tightly packed (its blocks are in Morton order)";
			return false;
		}
		const uint64_t needed = (blocks_y - 1) * pitch + tight_row;
		if (needed > data_size)
		{
			error_msg = string_format("%s %ux%u image needs %llu bytes, only %llu available", info.m_pName, width, height,
				(unsigned long long)needed, (unsigned long long)data_size);
			return false;
		}

		const uint8_t* pSrc = static_cast<const uint8_t*>(pData);

		// ASTC: LDR or HDR profile.
		if (info.m_astc)
		{
			if (opts.m_astc_hdr < 0)
			{
				// HDR when any block of this image is HDR.
				for (uint64_t by = 0; (by < blocks_y) && !astc_hdr; by++)
					for (uint64_t bx = 0; bx < blocks_x; bx++)
						if (get_astc_block_kind(pSrc + by * pitch + bx * 16, bw, bh) == astc_block_kind::cHDR)
						{
							astc_hdr = true;
							break;
						}
			}
			else
				astc_hdr = (opts.m_astc_hdr > 0);

			if (astc_hdr)
			{
				// HDR: float RGB, and ASTC can store alpha in either profile (endpoint modes 4, 5, 10, 12, 13, 14 and 15; LDR and HDR void-extent
				// blocks): the decoded alpha stays in the image, and the writer outputs it when it isn't 1.0 (or with -force_alpha).
				kind = unpacked_kind::cFloat;
				channels = channel_set::cRGB;
				alpha_stored = true;
				hdr = true;
				for (uint32_t i = 0; i < 4; i++)
					channel_bits[i] = 16;
			}
		}

		if (pvrtc1 && (!is_pow2(blocks_x) || !is_pow2(blocks_y)))
		{
			// pvrtc4_image's Morton order needs a power-of-2 block grid (pvrtc4_swizzle_uv() asserts); a file can claim any size.
			error_msg = string_format("PVRTC1 image %ux%u: the block grid (%llux%llu) isn't a power of 2 in each dimension", width, height,
				(unsigned long long)blocks_x, (unsigned long long)blocks_y);
			return false;
		}

		// Memory budget (everything this call allocates: the image, plus PVRTC1's block grid), then allocate.
		const uint64_t decoded_bytes = (uint64_t)width * height * unpacked_image::get_bytes_per_pixel(kind);
		// PVRTC1 working memory: 4bpp pvrtc4_image's block grid; 2bpp the decoder's per-word arrays (mod, col, two 5554 colors: 16 bytes).
		const uint64_t pvrtc_grid_bytes = pvrtc1_4 ? (blocks_x * blocks_y * sizeof(pvrtc4_block)) : (pvrtc1_2 ? (blocks_x * blocks_y * 16) : 0);
		if ((decoded_bytes + pvrtc_grid_bytes) > opts.m_max_decoded_bytes)
		{
			error_msg = string_format("decoding the %ux%u %s image needs %llu bytes, over the %llu byte limit", width, height, info.m_pName,
				(unsigned long long)(decoded_bytes + pvrtc_grid_bytes), (unsigned long long)opts.m_max_decoded_bytes);
			return false;
		}
		if (!img.alloc(kind, width, height))
		{
			error_msg = string_format("out of memory allocating a %ux%u image", width, height);
			return false;
		}
		img.m_channels = channels;
		img.m_alpha_stored = alpha_stored;
		img.m_snorm = snorm;
		img.m_signed_hdr = (fmt == unpack_format::cBC6H_SF16);
		img.m_hdr = hdr;
		img.m_float32 = float32;
		for (uint32_t i = 0; i < 4; i++)
			img.m_channel_bits[i] = channel_bits[i];

		// Uncompressed: row by row.
		if (fmt == unpack_format::cUncompressed)
		{
			for (uint32_t y = 0; y < height; y++)
				decode_uncompressed_row(*pLayout, pSrc + (uint64_t)y * pitch, width, img, y);
			return true;
		}

		// PVRTC1: whole image (its blocks interpolate across block boundaries), with pvrtc4_image, the decoder gpu_image::unpack() (and so
		// -unpack_png) uses. Its block grid is filled directly in deswizzled order (no extra copy) and it unpacks straight into img, which
		// already has the right size (so image::crop() doesn't reallocate): the grid is the only other allocation. pvrtc4_image allocates it
		// with an aborting resize, so a try_resize() probe of the same size first makes an out-of-memory fail cleanly here instead.
		if (pvrtc1_2)
		{
			// PVRTC1 2bpp (unpack_pvrtc1_2bpp(), basisu_pvrtc1_4.cpp): img is already width x height, so the decoder doesn't reallocate it.
			if (!unpack_pvrtc1_2bpp(pSrc, (size_t)(tight_row * blocks_y), width, height, fmt == unpack_format::cPVRTC1_2_RGB, img.m_ldr, error_msg))
			{
				img.clear();
				return false;
			}
			return true;
		}
		if (pvrtc1_4)
		{
			BASISU_ASSERT(tight_row * blocks_y == pvrtc_grid_bytes);
			{
				uint8_vec probe;
				if (!probe.try_resize((size_t)pvrtc_grid_bytes))
				{
					img.clear();
					error_msg = string_format("out of memory decoding a %ux%u PVRTC1 image", width, height);
					return false;
				}
			}

			pvrtc4_image pi(width, height);
			BASISU_ASSERT((pi.get_block_width() == blocks_x) && (pi.get_block_height() == blocks_y));
			for (uint32_t y = 0; y < (uint32_t)blocks_y; y++)
			{
				for (uint32_t x = 0; x < (uint32_t)blocks_x; x++)
				{
					const uint32_t src_index = pvrtc4_swizzle_uv((uint32_t)blocks_x, (uint32_t)blocks_y, x, y);
					memcpy((void*)&pi.get_blocks()(x, y), pSrc + (size_t)src_index * 8, 8);
				}
			}
			pi.unpack_all_pixels(img.m_ldr);

			// The RGB variant is opaque: alpha 255 whatever the endpoints say (as PVRTexLib and the 2bpp decoder; basisu's RGB encoder only writes
			// opaque endpoints, so its files decode the same either way).
			if (fmt == unpack_format::cPVRTC1_4_RGB)
				for (uint32_t y = 0; y < height; y++)
					for (uint32_t x = 0; x < width; x++)
						img.m_ldr(x, y).a = 255;
			return true;
		}

		// Block formats: one block at a time, copied to an aligned buffer first (the decoders may read whole words).
		BASISU_ASSERT((bw <= 12) && (bh <= 12) && (info.m_bytes_per_block <= 16));
		uint64_t blk_buf[2];
		uint8_t* pBlk = reinterpret_cast<uint8_t*>(blk_buf);

		color_rgba ldr_pixels[12 * 12];
		vec4F float_pixels[12 * 12];

		for (uint64_t by = 0; by < blocks_y; by++)
		{
			for (uint64_t bx = 0; bx < blocks_x; bx++)
			{
				memset(blk_buf, 0, sizeof(blk_buf));
				memcpy(pBlk, pSrc + by * pitch + bx * info.m_bytes_per_block, info.m_bytes_per_block);

				const uint32_t x0 = (uint32_t)(bx * bw), y0 = (uint32_t)(by * bh);

				switch (kind)
				{
				case unpacked_kind::cLDR8:
				{
					if (!decode_block_ldr(fmt, pBlk, bw, bh, opts.m_astc_srgb, ldr_pixels))
						img.m_num_invalid_blocks++;
					img.m_ldr.set_block_clipped(ldr_pixels, x0, y0, bw, bh);
					break;
				}
				case unpacked_kind::cUNorm16:
				{
					// EAC R11 / RG11 unsigned at full precision: round(v * 65535 / 2047).
					BASISU_ASSERT((fmt == unpack_format::cEAC_R11) || (fmt == unpack_format::cEAC_RG11));
					const uint32_t num_chans = (fmt == unpack_format::cEAC_RG11) ? 2 : 1;
					for (uint32_t c = 0; c < num_chans; c++)
					{
						int vals[16];
						decode_eac11(pBlk + c * 8, false, vals);
						for (uint32_t i = 0; i < 16; i++)
						{
							const uint32_t x = x0 + (i & 3), y = y0 + (i >> 2);
							if ((x < width) && (y < height))
								img.get_u16_ptr(x, y)[c] = unorm_to_16((uint32_t)vals[i], 2047);
						}
					}
					break;
				}
				default:
				{
					if (!decode_block_float(fmt, pBlk, bw, bh, float_pixels))
						img.m_num_invalid_blocks++;
					img.m_float.set_block_clipped(float_pixels, x0, y0, bw, bh);
					break;
				}
				}
			}
		}

		return true;
	}

	// ---- metadata_list -----------------------------------------------------------------------------------------------------------------------------

	void metadata_list::add_string(const char* pName, const std::string& value)
	{
		item it;
		it.m_name = pName;
		it.m_type = metadata_type::cString;
		it.m_string = value;
		m_items.push_back(it);
	}

	void metadata_list::add_float(const char* pName, double value)
	{
		item it;
		it.m_name = pName;
		it.m_type = metadata_type::cFloat;
		it.m_float = value;
		m_items.push_back(it);
	}

	void metadata_list::add_integer(const char* pName, int64_t value, bool hex)
	{
		item it;
		it.m_name = pName;
		it.m_type = metadata_type::cInteger;
		it.m_integer = value;
		it.m_hex = hex;
		m_items.push_back(it);
	}

	bool metadata_list::check_index(uint32_t index, metadata_type type) const
	{
		if ((index >= m_items.size()) || (m_items[index].m_type != type))
		{
			BASISU_ASSERT_CALLER_ERROR();
			return false;
		}
		return true;
	}

	const char* metadata_list::get_name(uint32_t index) const
	{
		if (index >= m_items.size())
		{
			BASISU_ASSERT_CALLER_ERROR();
			return nullptr;
		}
		return m_items[index].m_name.c_str();
	}

	metadata_type metadata_list::get_type(uint32_t index) const
	{
		if (index >= m_items.size())
		{
			BASISU_ASSERT_CALLER_ERROR();
			return metadata_type::cInteger;
		}
		return m_items[index].m_type;
	}

	bool metadata_list::get_string(uint32_t index, std::string& value) const
	{
		if (!check_index(index, metadata_type::cString))
			return false;
		value = m_items[index].m_string;
		return true;
	}

	bool metadata_list::get_float(uint32_t index, double& value) const
	{
		if (!check_index(index, metadata_type::cFloat))
			return false;
		value = m_items[index].m_float;
		return true;
	}

	bool metadata_list::get_integer(uint32_t index, int64_t& value) const
	{
		if (!check_index(index, metadata_type::cInteger))
			return false;
		value = m_items[index].m_integer;
		return true;
	}

	int metadata_list::find(const char* pName) const
	{
		if (!pName)
			return -1;
		for (uint32_t i = 0; i < m_items.size(); i++)
			if (m_items[i].m_name == pName)
				return (int)i;
		return -1;
	}

	std::string metadata_list::format_value(uint32_t index) const
	{
		if (index >= m_items.size())
		{
			BASISU_ASSERT_CALLER_ERROR();
			return std::string();
		}
		const item& it = m_items[index];
		switch (it.m_type)
		{
		case metadata_type::cString:
			return "\"" + it.m_string + "\"";
		case metadata_type::cFloat:
			return format_float_c_locale((double)it.m_float, true, 9);
		default:
			break;
		}
		if (it.m_hex)
			return string_format("0x%llX", (unsigned long long)it.m_integer);
		return string_format("%lld", (long long)it.m_integer);
	}

	size_t metadata_list::get_memory_used() const
	{
		size_t n = m_items.capacity() * sizeof(item);
		for (const item& it : m_items)
			n += it.m_name.capacity() + it.m_string.capacity();
		return n;
	}

} // namespace basisu
