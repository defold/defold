// basisu_tex_pack.cpp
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
// See basisu_tex_pack.h for an overview.
#include "basisu_tex_pack.h"

#include "basisu_comp.h"
#include "basisu_bc7e_scalar.h"
#include "../transcoder/basisu_transcoder_internal.h"
#include "../transcoder/basisu_transcoder_uastc.h"
#include "../transcoder/basisu_astc_hdr_core.h"		// astc_6x6_hdr::fast_encode_bc6h() (bc6h)
#include "../transcoder/basisu_transcoder.h"		// basisu_rt_encode_image() (ASTC 4x4 rt), ktx2 constants
#include "../transcoder/basisu_astc_hdr_4x4_rt_enc.h"	// astc_hdr_4x4_rt::encode_block() (ASTC HDR 4x4 rt)
#include "../transcoder/basisu_astc_helpers.h"		// astc_helpers::pack_rgb9e5(), unpack_rgb9e5()
#include "basisu_gpu_texture.h"						// gpu_image (unpack_packed_subresource())

#include <atomic>

namespace basisu
{
	// --- DXGI format codes (only the ones we emit). ---
	enum
	{
		DXGI_FORMAT_R8G8B8A8_UNORM = 28,
		DXGI_FORMAT_R8G8B8A8_UNORM_SRGB = 29,
		DXGI_FORMAT_R8G8_UNORM = 49,
		DXGI_FORMAT_R8_UNORM = 61,
		DXGI_FORMAT_BC1_UNORM = 71,
		DXGI_FORMAT_BC1_UNORM_SRGB = 72,
		DXGI_FORMAT_BC2_UNORM = 74,
		DXGI_FORMAT_BC2_UNORM_SRGB = 75,
		DXGI_FORMAT_BC3_UNORM = 77,
		DXGI_FORMAT_BC3_UNORM_SRGB = 78,
		DXGI_FORMAT_BC4_UNORM = 80,
		DXGI_FORMAT_BC5_UNORM = 83,
		DXGI_FORMAT_B5G6R5_UNORM = 85,
		DXGI_FORMAT_B5G5R5A1_UNORM = 86,
		DXGI_FORMAT_B8G8R8A8_UNORM = 87,
		DXGI_FORMAT_B8G8R8A8_UNORM_SRGB = 91,
		DXGI_FORMAT_BC6H_UF16 = 95,
		DXGI_FORMAT_R32G32B32A32_FLOAT = 2,
		DXGI_FORMAT_R32G32B32_FLOAT = 6,
		DXGI_FORMAT_R16G16B16A16_FLOAT = 10,
		DXGI_FORMAT_R9G9B9E5_SHAREDEXP = 67,
		DXGI_FORMAT_BC7_UNORM = 98,
		DXGI_FORMAT_BC7_UNORM_SRGB = 99,
		DXGI_FORMAT_B4G4R4A4_UNORM = 115
	};

	// --- DDS header flag/cap constants. ---
	enum
	{
		DDSD_CAPS = 0x1, DDSD_HEIGHT = 0x2, DDSD_WIDTH = 0x4, DDSD_PITCH = 0x8,
		DDSD_PIXELFORMAT = 0x1000, DDSD_MIPMAPCOUNT = 0x20000, DDSD_LINEARSIZE = 0x80000,

		DDPF_FOURCC = 0x4,

		DDSCAPS_COMPLEX = 0x8, DDSCAPS_TEXTURE = 0x1000, DDSCAPS_MIPMAP = 0x400000,

		DDSCAPS2_CUBEMAP = 0x200, DDSCAPS2_CUBEMAP_ALLFACES = 0xFC00,

		DDS_MAGIC = 0x20534444,				// "DDS "
		DDS_DX10_FOURCC = 0x30315844,		// "DX10"

		DDS_DIMENSION_TEXTURE2D = 3,
		DDS_RESOURCE_MISC_TEXTURECUBE = 0x4
	};

	// Per-format static info.
	struct dds_format_info
	{
		const char* m_pToken;
		bool m_block_compressed;
		uint32_t m_bytes;			// bytes per block (compressed) or bytes per pixel (uncompressed)
		uint32_t m_dxgi_unorm;		// 0: not a DDS format (ASTC)
		uint32_t m_dxgi_srgb;		// 0 if DDS has no sRGB variant
		uint32_t m_block_w, m_block_h;	// block dimensions (1x1 uncompressed)
		bool m_has_srgb;			// the format has an sRGB variant in some container (DDS, KTX1, KTX2)
	};

	static const dds_format_info g_dds_format_info[] =
	{
		// token          block  bytes  unorm                            srgb                               blk     srgb variant
		{ "bc1",           true,  8,     DXGI_FORMAT_BC1_UNORM,           DXGI_FORMAT_BC1_UNORM_SRGB,         4,  4, true },
		{ "bc2",           true,  16,    DXGI_FORMAT_BC2_UNORM,           DXGI_FORMAT_BC2_UNORM_SRGB,         4,  4, true },
		{ "bc3",           true,  16,    DXGI_FORMAT_BC3_UNORM,           DXGI_FORMAT_BC3_UNORM_SRGB,         4,  4, true },
		{ "bc4",           true,  8,     DXGI_FORMAT_BC4_UNORM,           0,                                  4,  4, false },
		{ "bc5",           true,  16,    DXGI_FORMAT_BC5_UNORM,           0,                                  4,  4, false },
		{ "bc7",           true,  16,    DXGI_FORMAT_BC7_UNORM,           DXGI_FORMAT_BC7_UNORM_SRGB,         4,  4, true },
		{ "a8r8g8b8",      false, 4,     DXGI_FORMAT_B8G8R8A8_UNORM,      DXGI_FORMAT_B8G8R8A8_UNORM_SRGB,    1,  1, true },
		{ "a8b8g8r8",      false, 4,     DXGI_FORMAT_R8G8B8A8_UNORM,      DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,    1,  1, true },
		{ "r8",            false, 1,     DXGI_FORMAT_R8_UNORM,            0,                                  1,  1, false },
		{ "r8g8",          false, 2,     DXGI_FORMAT_R8G8_UNORM,          0,                                  1,  1, false },
		{ "r5g6b5",        false, 2,     DXGI_FORMAT_B5G6R5_UNORM,        0,                                  1,  1, false },
		{ "a1r5g5b5",      false, 2,     DXGI_FORMAT_B5G5R5A1_UNORM,      0,                                  1,  1, false },
		{ "a4r4g4b4",      false, 2,     DXGI_FORMAT_B4G4R4A4_UNORM,      0,                                  1,  1, false },
		{ "bc6h",          true,  16,    DXGI_FORMAT_BC6H_UF16,           0,                                  4,  4, false },
		{ "astc_4x4",      true,  16,    0,                               0,                                  4,  4, true },
		{ "astc_5x4",      true,  16,    0,                               0,                                  5,  4, true },
		{ "astc_5x5",      true,  16,    0,                               0,                                  5,  5, true },
		{ "astc_6x5",      true,  16,    0,                               0,                                  6,  5, true },
		{ "astc_6x6",      true,  16,    0,                               0,                                  6,  6, true },
		{ "astc_8x5",      true,  16,    0,                               0,                                  8,  5, true },
		{ "astc_8x6",      true,  16,    0,                               0,                                  8,  6, true },
		{ "astc_8x8",      true,  16,    0,                               0,                                  8,  8, true },
		{ "astc_10x5",     true,  16,    0,                               0,                                 10,  5, true },
		{ "astc_10x6",     true,  16,    0,                               0,                                 10,  6, true },
		{ "astc_10x8",     true,  16,    0,                               0,                                 10,  8, true },
		{ "astc_10x10",    true,  16,    0,                               0,                                 10, 10, true },
		{ "astc_12x10",    true,  16,    0,                               0,                                 12, 10, true },
		{ "astc_12x12",    true,  16,    0,                               0,                                 12, 12, true },
		{ "etc1",          true,  8,     0,                               0,                                  4,  4, true },
		{ "etc2_rgb",      true,  8,     0,                               0,                                  4,  4, true },
		{ "etc2_rgba",     true,  16,    0,                               0,                                  4,  4, true },
		{ "eac_r11",       true,  8,     0,                               0,                                  4,  4, false },
		{ "eac_rg11",      true,  16,    0,                               0,                                  4,  4, false },
		{ "astc_hdr_4x4",  true,  16,    0,                               0,                                  4,  4, false },
		{ "astc_hdr_6x6",  true,  16,    0,                               0,                                  6,  6, false },
		{ "rgba16f",       false, 8,     DXGI_FORMAT_R16G16B16A16_FLOAT,  0,                                  1,  1, false },
		{ "rgb16f",        false, 6,     0,                               0,                                  1,  1, false },
		{ "rgba32f",       false, 16,    DXGI_FORMAT_R32G32B32A32_FLOAT,  0,                                  1,  1, false },
		{ "rgb32f",        false, 12,    DXGI_FORMAT_R32G32B32_FLOAT,     0,                                  1,  1, false },
		{ "rgb9e5",        false, 4,     DXGI_FORMAT_R9G9B9E5_SHAREDEXP,  0,                                  1,  1, false },
		{ "pvrtc1_rgb",    true,  8,     0,                               0,                                  4,  4, true },
		{ "pvrtc1_rgba",   true,  8,     0,                               0,                                  4,  4, true },
		// DDS stores these rearranged (rearrange_packed_uncompressed_for_container()): B5G6R5 as DXGI B5G6R5, R4G4B4A4 as DXGI B4G4R4A4.
		{ "b5g6r5",        false, 2,     DXGI_FORMAT_B5G6R5_UNORM,        0,                                  1,  1, false },
		{ "r4g4b4a4",      false, 2,     DXGI_FORMAT_B4G4R4A4_UNORM,      0,                                  1,  1, false }
	};
	static_assert(std::size(g_dds_format_info) == (size_t)cDDSFmtTotal, "g_dds_format_info out of sync with dds_output_format");

	bool parse_dds_output_format(const char* pToken, dds_output_format& fmt)
	{
		fmt = cDDSFmtInvalid;
		if (!pToken)
			return false;

		for (int i = 0; i < (int)cDDSFmtTotal; i++)
		{
			if (ascii_strcasecmp(pToken, g_dds_format_info[i].m_pToken) == 0)
			{
				fmt = (dds_output_format)i;
				return true;
			}
		}

		// Tolerate the (geometrically impossible) "a1r5g6b5" spelling as an alias for a1r5g5b5.
		if (ascii_strcasecmp(pToken, "a1r5g6b5") == 0)
		{
			fmt = cDDSFmtA1R5G5B5;
			return true;
		}

		// The transcoder's format names, so every tool accepts the same spellings (basisu_image prints these).
		static const struct { const char* m_pAlias; dds_output_format m_fmt; } s_aliases[] =
		{
			{ "rgba8", cDDSFmtA8B8G8R8 }, { "rgb565", cDDSFmtR5G6B5 }, { "bgr565", cDDSFmtB5G6R5 }, { "rgba4444", cDDSFmtR4G4B4A4 }
		};
		for (const auto& a : s_aliases)
		{
			if (ascii_strcasecmp(pToken, a.m_pAlias) == 0)
			{
				fmt = a.m_fmt;
				return true;
			}
		}

		return false;
	}

	const char* get_dds_output_format_string(dds_output_format fmt)
	{
		if ((fmt < 0) || (fmt >= cDDSFmtTotal))
			return "?";
		return g_dds_format_info[fmt].m_pToken;
	}

	bool dds_output_format_has_srgb_variant(dds_output_format fmt)
	{
		if ((fmt < 0) || (fmt >= cDDSFmtTotal))
			return false;
		return g_dds_format_info[fmt].m_dxgi_srgb != 0;
	}

	bool pack_format_has_srgb_variant(dds_output_format fmt)
	{
		if ((fmt < 0) || (fmt >= cDDSFmtTotal))
			return false;
		return g_dds_format_info[fmt].m_has_srgb;
	}

	bool dds_output_format_is_astc(dds_output_format fmt)
	{
		return ((fmt >= cDDSFmtASTC_4x4) && (fmt <= cDDSFmtASTC_12x12)) || dds_output_format_is_astc_hdr(fmt);
	}

	bool dds_output_format_is_astc_hdr(dds_output_format fmt)
	{
		return (fmt == cDDSFmtASTC_HDR_4x4) || (fmt == cDDSFmtASTC_HDR_6x6);
	}

	bool dds_output_format_is_etc(dds_output_format fmt)
	{
		return (fmt >= cDDSFmtETC1) && (fmt <= cDDSFmtEAC_RG11);
	}

	bool dds_output_format_is_pvrtc1(dds_output_format fmt)
	{
		return (fmt == cDDSFmtPVRTC1_RGB) || (fmt == cDDSFmtPVRTC1_RGBA);
	}

	bool dds_output_format_is_dds_writable(dds_output_format fmt)
	{
		if ((fmt < 0) || (fmt >= cDDSFmtTotal))
			return false;
		return g_dds_format_info[fmt].m_dxgi_unorm != 0;
	}

	bool dds_output_format_block_dims(dds_output_format fmt, uint32_t& block_width, uint32_t& block_height)
	{
		if ((fmt < 0) || (fmt >= cDDSFmtTotal))
			return false;
		block_width = g_dds_format_info[fmt].m_block_w;
		block_height = g_dds_format_info[fmt].m_block_h;
		return true;
	}

	int dds_output_format_to_astc_ldr_mode(dds_output_format fmt)
	{
		switch (fmt)
		{
		case cDDSFmtASTC_4x4: return (int)basist::basis_tex_format::cASTC_LDR_4x4;
		case cDDSFmtASTC_5x4: return (int)basist::basis_tex_format::cASTC_LDR_5x4;
		case cDDSFmtASTC_5x5: return (int)basist::basis_tex_format::cASTC_LDR_5x5;
		case cDDSFmtASTC_6x5: return (int)basist::basis_tex_format::cASTC_LDR_6x5;
		case cDDSFmtASTC_6x6: return (int)basist::basis_tex_format::cASTC_LDR_6x6;
		case cDDSFmtASTC_8x5: return (int)basist::basis_tex_format::cASTC_LDR_8x5;
		case cDDSFmtASTC_8x6: return (int)basist::basis_tex_format::cASTC_LDR_8x6;
		case cDDSFmtASTC_8x8: return (int)basist::basis_tex_format::cASTC_LDR_8x8;
		case cDDSFmtASTC_10x5: return (int)basist::basis_tex_format::cASTC_LDR_10x5;
		case cDDSFmtASTC_10x6: return (int)basist::basis_tex_format::cASTC_LDR_10x6;
		case cDDSFmtASTC_10x8: return (int)basist::basis_tex_format::cASTC_LDR_10x8;
		case cDDSFmtASTC_10x10: return (int)basist::basis_tex_format::cASTC_LDR_10x10;
		case cDDSFmtASTC_12x10: return (int)basist::basis_tex_format::cASTC_LDR_12x10;
		case cDDSFmtASTC_12x12: return (int)basist::basis_tex_format::cASTC_LDR_12x12;
		case cDDSFmtASTC_HDR_4x4: return (int)basist::basis_tex_format::cUASTC_HDR_4x4;
		case cDDSFmtASTC_HDR_6x6: return (int)basist::basis_tex_format::cASTC_HDR_6x6;
		default: break;
		}
		return -1;
	}

	bool dds_output_format_is_hdr(dds_output_format fmt)
	{
		return (fmt == cDDSFmtBC6H) || ((fmt >= cDDSFmtASTC_HDR_4x4) && (fmt <= cDDSFmtRGB9E5));
	}

	// --- Little-endian append helpers. ---
	static inline void append_u16(uint8_vec& v, uint32_t x)
	{
		v.push_back((uint8_t)(x & 0xFF));
		v.push_back((uint8_t)((x >> 8) & 0xFF));
	}
	static inline void append_u32(uint8_vec& v, uint32_t x)
	{
		v.push_back((uint8_t)(x & 0xFF));
		v.push_back((uint8_t)((x >> 8) & 0xFF));
		v.push_back((uint8_t)((x >> 16) & 0xFF));
		v.push_back((uint8_t)((x >> 24) & 0xFF));
	}

	// Exact nearest-round 8-bit UNORM -> N-bit UNORM: round(v * max_n / 255.0) for all v in 0..255
	// (matches basist::mul_8(v, max_n) and (v * max_n + 127) / 255 for max_n in {15, 31, 63}; exact inverse of expand4/5/6).
	static inline uint32_t quant_8_to_n(uint32_t v, uint32_t max_n)
	{
		const uint32_t t = v * max_n + 128u;
		return (t + (t >> 8)) >> 8;
	}

	// Packs a single RGBA8 texel into the uncompressed output bytes for fmt, using exact nearest-rounding
	// (matching basist::mul_8() and the exact inverse of the reader's bit-replication expansion). Channel byte orders match the DXGI formats.
	static void pack_uncompressed_pixel(uint8_vec& out, const color_rgba& c, dds_output_format fmt)
	{
		switch (fmt)
		{
		case cDDSFmtA8R8G8B8:		// DXGI B8G8R8A8 -> memory order B,G,R,A
			out.push_back(c.b); out.push_back(c.g); out.push_back(c.r); out.push_back(c.a);
			break;
		case cDDSFmtA8B8G8R8:		// DXGI R8G8B8A8 -> memory order R,G,B,A
			out.push_back(c.r); out.push_back(c.g); out.push_back(c.b); out.push_back(c.a);
			break;
		case cDDSFmtR8:				// DXGI R8 -> just R
			out.push_back(c.r);
			break;
		case cDDSFmtR8G8:			// DXGI R8G8 -> source R into R, source G into G (matches BC5; swizzle input for other mappings)
			out.push_back(c.r); out.push_back(c.g);
			break;
		case cDDSFmtR5G6B5:
			append_u16(out, (quant_8_to_n(c.r, 31u) << 11) | (quant_8_to_n(c.g, 63u) << 5) | quant_8_to_n(c.b, 31u));
			break;
		case cDDSFmtA1R5G5B5:
			append_u16(out, (c.a >= 128 ? 0x8000u : 0u) | (quant_8_to_n(c.r, 31u) << 10) | (quant_8_to_n(c.g, 31u) << 5) | quant_8_to_n(c.b, 31u));
			break;
		case cDDSFmtA4R4G4B4:
			append_u16(out, (quant_8_to_n(c.a, 15u) << 12) | (quant_8_to_n(c.r, 15u) << 8) | (quant_8_to_n(c.g, 15u) << 4) | quant_8_to_n(c.b, 15u));
			break;
		case cDDSFmtB5G6R5:
			append_u16(out, (quant_8_to_n(c.b, 31u) << 11) | (quant_8_to_n(c.g, 63u) << 5) | quant_8_to_n(c.r, 31u));
			break;
		case cDDSFmtR4G4B4A4:
			append_u16(out, (quant_8_to_n(c.r, 15u) << 12) | (quant_8_to_n(c.g, 15u) << 8) | (quant_8_to_n(c.b, 15u) << 4) | quant_8_to_n(c.a, 15u));
			break;
		default:
			assert(0);
			break;
		}
	}

	bool packed_format_needs_rearrange(dds_output_format fmt, packed_container container)
	{
		return ((fmt == cDDSFmtB5G6R5) && ((container == cPackedContainerDDS) || (container == cPackedContainerKTX1))) ||
			((fmt == cDDSFmtR4G4B4A4) && (container == cPackedContainerDDS));
	}

	bool rearrange_packed_uncompressed_for_container(dds_output_format fmt, packed_container container, uint8_t* pData, size_t size)
	{
		if (!packed_format_needs_rearrange(fmt, container))
			return false;
		if (size & 1)
		{
			// Whole 16-bit words only: an odd size is the caller's error (the writers' payloads are always whole words).
			BASISU_ASSERT_CALLER_ERROR();
			return false;
		}

		const bool swap_rb = (fmt == cDDSFmtB5G6R5);
		for (size_t i = 0; i + 1 < size; i += 2)
		{
			const uint32_t v = (uint32_t)pData[i] | ((uint32_t)pData[i + 1] << 8);
			const uint32_t r = swap_rb ? (((v & 0x001F) << 11) | (v & 0x07E0) | (v >> 11)) : ((v >> 4) | ((v & 0x000F) << 12));
			pData[i] = (uint8_t)(r & 0xFF);
			pData[i + 1] = (uint8_t)(r >> 8);
		}
		return true;
	}

	// Prebuilt BC7 packing context (built once per build_dds, shared read-only across slices).
	struct bc7_pack_context
	{
		dds_bc7_encoder m_encoder;
		uint32_t m_bc7f_flags;									// bc7f packer flags (when m_encoder == bc7f)
		uint32_t m_bc1_flags;									// encode_bc1() flags (bc1, and bc2/bc3's color half)
		bc7e_scalar::bc7e_compress_block_params m_bc7e_params;	// initialized only when m_encoder == bc7e_scalar
	};

	// Splits [0, blocks_y) into coarse horizontal bands of whole block rows and runs
	// fn(by_begin, by_end) across pJob_pool (or inline on the calling thread when serial
	// or when the slice is too small to justify job-pool overhead).
	// Never exits early between add_job() and wait_for_all() (see job_pool contract).
	template <typename Fn>
	static void parallel_for_block_row_bands(
		job_pool* pJob_pool,
		uint32_t blocks_x,
		uint32_t blocks_y,
		uint32_t min_blocks_per_job,
		Fn&& fn)
	{
		if (!blocks_x || !blocks_y)
			return;

		const uint64_t total_blocks = (uint64_t)blocks_x * (uint64_t)blocks_y;
		const uint32_t num_threads = (pJob_pool != nullptr) ? (uint32_t)pJob_pool->get_total_threads() : 1u;

		if ((num_threads <= 1u) || (blocks_y <= 1u) || (total_blocks < (uint64_t)min_blocks_per_job * 2u))
		{
			fn(0u, blocks_y);
			return;
		}

		const uint32_t max_jobs_by_work = (uint32_t)minimum<uint64_t>((uint64_t)blocks_y, total_blocks / maximum<uint32_t>(1u, min_blocks_per_job));
		const uint32_t max_jobs_by_threads = (uint32_t)minimum<uint64_t>((uint64_t)blocks_y, (uint64_t)num_threads * 4u);
		const uint32_t target_jobs = minimum<uint32_t>(blocks_y, minimum<uint32_t>(max_jobs_by_work, max_jobs_by_threads));

		if (target_jobs <= 1u)
		{
			fn(0u, blocks_y);
			return;
		}

		// Guarantee wait_for_all() runs even if add_job() throws std::bad_alloc partway through
		// (queued lambdas reference caller stack locals).
		struct pool_wait_guard
		{
			job_pool* m_p;
			~pool_wait_guard() { m_p->wait_for_all(); }
		} wait_guard{ pJob_pool };

		const uint32_t rows_per_job = (uint32_t)(((uint64_t)blocks_y + target_jobs - 1u) / target_jobs);
		for (uint32_t by0 = 0; by0 < blocks_y; by0 += rows_per_job)
		{
			const uint32_t by1 = minimum<uint32_t>(blocks_y, by0 + rows_per_job);
			pJob_pool->add_job([by0, by1, &fn]()
			{
				fn(by0, by1);
			});
		}
	}

	// Packs one prepared slice image into the bytes for fmt, using logical dims (orig_width/orig_height).
	// For block formats this iterates whole 4x4 blocks (the slice image is already block-padded); for
	// uncompressed it emits tight rows of exactly orig_width*orig_height pixels.
	static void pack_slice(uint8_vec& out, const image& img, uint32_t orig_width, uint32_t orig_height, dds_output_format fmt, const bc7_pack_context& bc7ctx, job_pool* pJob_pool)
	{
		const dds_format_info& info = g_dds_format_info[fmt];

		if (info.m_block_compressed)
		{
			const uint32_t blocks_x = (orig_width + 3) / 4;
			const uint32_t blocks_y = (orig_height + 3) / 4;
			const size_t ofs = out.size();
			out.resize(ofs + (size_t)blocks_x * (size_t)blocks_y * info.m_bytes);
			uint8_t* const pDst_base = out.data() + ofs;

			const uint32_t min_blocks_per_job = ((fmt == cDDSFmtBC7) && (bc7ctx.m_encoder == cDDSBC7Encoder_BC7E_Scalar)) ? 64u : 256u;

			parallel_for_block_row_bands(pJob_pool, blocks_x, blocks_y, min_blocks_per_job,
				[&img, blocks_x, fmt, &bc7ctx, &info, pDst_base](uint32_t by0, uint32_t by1)
			{
				for (uint32_t by = by0; by < by1; by++)
				{
					uint8_t* const pRow_dst = pDst_base + (size_t)by * blocks_x * info.m_bytes;
					for (uint32_t bx = 0; bx < blocks_x; bx++)
					{
						color_rgba blk[16];
						img.extract_block_clamped(blk, bx * 4, by * 4, 4, 4);

						uint8_t* const dst = pRow_dst + (size_t)bx * info.m_bytes;
						switch (fmt)
						{
						case cDDSFmtBC1:
							basist::encode_bc1(dst, (const uint8_t*)blk, bc7ctx.m_bc1_flags);
							break;
						case cDDSFmtBC2:
							// 8 bytes explicit 4-bit alpha (one LE 16-bit word per row, texel x at nibble x; exact
							// nearest-round to q*17 for all a in 0..255: ((a * 15 + 135) >> 8) == round(a / 17.0)),
							// then a BC1 color block (encode_bc1 emits 4-color blocks, which BC2's always-4-color decode needs).
							for (uint32_t ry = 0; ry < 4; ry++)
							{
								uint32_t row = 0;
								for (uint32_t rx = 0; rx < 4; rx++)
									row |= (((uint32_t)blk[ry * 4 + rx].a * 15u + 135u) >> 8) << (rx * 4);
								dst[ry * 2] = (uint8_t)(row & 0xFF);
								dst[ry * 2 + 1] = (uint8_t)(row >> 8);
							}
							basist::encode_bc1(dst + 8, (const uint8_t*)blk, bc7ctx.m_bc1_flags);
							break;
						case cDDSFmtBC3:
							basist::encode_bc4(dst, &blk[0].a, sizeof(color_rgba));
							basist::encode_bc1(dst + 8, (const uint8_t*)blk, bc7ctx.m_bc1_flags);
							break;
						case cDDSFmtBC4:
							basist::encode_bc4(dst, &blk[0].r, sizeof(color_rgba));
							break;
						case cDDSFmtBC5:
							basist::encode_bc4(dst, &blk[0].r, sizeof(color_rgba));
							basist::encode_bc4(dst + 8, &blk[0].g, sizeof(color_rgba));
							break;
						case cDDSFmtBC7:
							// basist::color_rgba and basisu::color_rgba have identical layout (r,g,b,a uint8_t).
							if (bc7ctx.m_encoder == cDDSBC7Encoder_BC7E_Scalar)
							{
								uint64_t blk64[2];
								bc7e_scalar::bc7e_compress_blocks(1, blk64, reinterpret_cast<const uint32_t*>(blk), &bc7ctx.m_bc7e_params, nullptr);
								memcpy(dst, blk64, 16);
							}
							else
							{
								basist::bc7f::fast_pack_bc7_auto_rgba(dst, reinterpret_cast<const basist::color_rgba*>(blk), bc7ctx.m_bc7f_flags);
							}
							break;
						default:
							assert(0);
							break;
						}
					}
				}
			});
		}
		else
		{
			out.reserve(out.size() + (size_t)orig_width * (size_t)orig_height * info.m_bytes);
			for (uint32_t y = 0; y < orig_height; y++)
				for (uint32_t x = 0; x < orig_width; x++)
					pack_uncompressed_pixel(out, img(x, y), fmt);
		}
	}

	// Packs one prepared LDR slice to ASTC 4x4 with the transcoder's real-time encoder (bc7f -> ASTC). The slice image may be wider than
	// orig_width (block padding); only the logical area is encoded.
	static bool pack_slice_astc_rt(uint8_vec& out, const image& img, uint32_t orig_width, uint32_t orig_height, uint32_t astc_bc7f_flags, job_pool* pJob_pool)
	{
		if (!basist::basisu_rt_encode_is_format_supported(basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA))
			return false;
		assert((img.get_width() >= orig_width) && (img.get_height() >= orig_height) && (img.get_pitch() >= orig_width));

		const uint64_t src_pitch_bytes64 = (uint64_t)img.get_pitch() * sizeof(color_rgba);
		if (src_pitch_bytes64 > UINT32_MAX)
			return false;
		const uint32_t src_pitch_bytes = (uint32_t)src_pitch_bytes64;

		const uint32_t blocks_x = (orig_width + 3) / 4, blocks_y = (orig_height + 3) / 4;
		const size_t ofs = out.size();
		out.resize(ofs + (size_t)blocks_x * (size_t)blocks_y * 16);
		uint8_t* const pDst_base = out.data() + ofs;

		basist::rt_encode_params rp;
		rp.m_astc_bc7f_flags = astc_bc7f_flags;
		rp.m_allow_job_pool = false;

		std::atomic<bool> failed(false);
		parallel_for_block_row_bands(pJob_pool, blocks_x, blocks_y, 256u,
			[&img, orig_width, orig_height, blocks_x, src_pitch_bytes, pDst_base, &rp, &failed](uint32_t by0, uint32_t by1)
		{
			const uint32_t y0 = by0 * 4;
			const uint32_t band_rows = by1 - by0;
			const uint32_t band_h = minimum<uint32_t>(orig_height - y0, band_rows * 4);
			const color_rgba* pBand_src = img.get_ptr() + (size_t)y0 * img.get_pitch();
			uint8_t* pBand_dst = pDst_base + (size_t)by0 * blocks_x * 16;
			if (!basist::basisu_rt_encode_image(pBand_src, orig_width, band_h, 4, src_pitch_bytes,
				pBand_dst, blocks_x * band_rows, basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, rp))
			{
				failed.store(true, std::memory_order_relaxed);
			}
		});
		return !failed.load(std::memory_order_relaxed);
	}

	// Packs one prepared LDR slice to ETC1/ETC2/EAC with the transcoder's real-time encoders.
	static bool pack_slice_etc_rt(uint8_vec& out, const image& img, uint32_t orig_width, uint32_t orig_height, dds_output_format fmt, const dds_export_params& params, job_pool* pJob_pool)
	{
		basist::transcoder_texture_format tf;
		switch (fmt)
		{
		case cDDSFmtETC1: tf = basist::transcoder_texture_format::cTFETC1_RGB; break;
		case cDDSFmtETC2_RGB: tf = basist::transcoder_texture_format::cTFETC2_RGB; break;
		case cDDSFmtETC2_RGBA: tf = basist::transcoder_texture_format::cTFETC2_RGBA; break;
		case cDDSFmtEAC_R11: tf = basist::transcoder_texture_format::cTFETC2_EAC_R11; break;
		case cDDSFmtEAC_RG11: tf = basist::transcoder_texture_format::cTFETC2_EAC_RG11; break;
		default: assert(0); return false;
		}

		if (!basist::basisu_rt_encode_is_format_supported(tf))
			return false;
		assert((img.get_width() >= orig_width) && (img.get_height() >= orig_height) && (img.get_pitch() >= orig_width));

		const uint64_t src_pitch_bytes64 = (uint64_t)img.get_pitch() * sizeof(color_rgba);
		if (src_pitch_bytes64 > UINT32_MAX)
			return false;
		const uint32_t src_pitch_bytes = (uint32_t)src_pitch_bytes64;

		const uint32_t blocks_x = (orig_width + 3) / 4, blocks_y = (orig_height + 3) / 4;
		const uint32_t bytes_per_block = g_dds_format_info[fmt].m_bytes;
		const size_t ofs = out.size();
		out.resize(ofs + (size_t)blocks_x * (size_t)blocks_y * bytes_per_block);
		uint8_t* const pDst_base = out.data() + ofs;

		basist::rt_encode_params rp;
		rp.m_etc2_high_quality = params.m_etc2_high_quality;
		rp.m_eac_high_quality = params.m_eac_high_quality;
		rp.m_full_etc2 = params.m_full_etc2;
		rp.m_allow_job_pool = false;

		std::atomic<bool> failed(false);
		parallel_for_block_row_bands(pJob_pool, blocks_x, blocks_y, 256u,
			[&img, orig_width, orig_height, blocks_x, bytes_per_block, src_pitch_bytes, pDst_base, tf, &rp, &failed](uint32_t by0, uint32_t by1)
		{
			const uint32_t y0 = by0 * 4;
			const uint32_t band_rows = by1 - by0;
			const uint32_t band_h = minimum<uint32_t>(orig_height - y0, band_rows * 4);
			const color_rgba* pBand_src = img.get_ptr() + (size_t)y0 * img.get_pitch();
			uint8_t* pBand_dst = pDst_base + (size_t)by0 * blocks_x * bytes_per_block;
			if (!basist::basisu_rt_encode_image(pBand_src, orig_width, band_h, 4, src_pitch_bytes,
				pBand_dst, blocks_x * band_rows, tf, rp))
			{
				failed.store(true, std::memory_order_relaxed);
			}
		});
		return !failed.load(std::memory_order_relaxed);
	}

	// Packs one prepared HDR slice to an uncompressed HDR format (tight rows). The HDR prep already cleaned NaN/Inf/negatives and
	// rescaled to <= 65216; alpha is 1.0 (prep limits). Halves via basist::float_to_half(), 9E5 via astc_helpers::pack_rgb9e5().
	static void pack_slice_hdr_uncompressed(uint8_vec& out, const imagef& img, uint32_t orig_width, uint32_t orig_height, dds_output_format fmt)
	{
		out.reserve(out.size() + (size_t)orig_width * (size_t)orig_height * g_dds_format_info[fmt].m_bytes);
		for (uint32_t y = 0; y < orig_height; y++)
		{
			for (uint32_t x = 0; x < orig_width; x++)
			{
				const vec4F& c = img(x, y);
				switch (fmt)
				{
				case cDDSFmtRGBA16F:
				case cDDSFmtRGB16F:
				{
					const uint32_t n = (fmt == cDDSFmtRGBA16F) ? 4 : 3;
					for (uint32_t i = 0; i < n; i++)
						append_u16(out, basist::float_to_half(c[i]));
					break;
				}
				case cDDSFmtRGBA32F:
				case cDDSFmtRGB32F:
				{
					const uint32_t n = (fmt == cDDSFmtRGBA32F) ? 4 : 3;
					for (uint32_t i = 0; i < n; i++)
					{
						uint32_t bits;
						const float f = c[i];
						memcpy(&bits, &f, sizeof(bits));
						append_u32(out, bits);
					}
					break;
				}
				case cDDSFmtRGB9E5:
					append_u32(out, astc_helpers::pack_rgb9e5(c[0], c[1], c[2]));
					break;
				default:
					assert(0);
					break;
				}
			}
		}
	}

	// Packs one prepared HDR slice to ASTC HDR 4x4 with the transcoder's real-time encoder (RGB half floats, clamped to its maximum).
	static bool pack_slice_astc_hdr_4x4_rt(uint8_vec& out, const imagef& img, uint32_t orig_width, uint32_t orig_height, const dds_export_params& params, job_pool* pJob_pool)
	{
#if (!defined(BASISD_SUPPORT_UASTC_HDR) || BASISD_SUPPORT_UASTC_HDR) && (!defined(BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC) || BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC)
		basist::astc_hdr_4x4_rt::encoder_params ep;
		ep.m_num_ls_passes = params.m_astc_hdr_rt_ls_passes;
		ep.m_msle_log_bias = params.m_astc_hdr_rt_log_bias;
		for (uint32_t i = 0; i < 3; i++)
			ep.m_msle_channel_weights[i] = params.m_astc_hdr_rt_weights[i];
		ep.m_refine_weights = params.m_astc_hdr_rt_refine_weights;
		ep.m_full_submode_search = params.m_astc_hdr_rt_full_submode_search;

		const uint32_t blocks_x = (orig_width + 3) / 4, blocks_y = (orig_height + 3) / 4;
		const size_t ofs = out.size();
		out.resize(ofs + (size_t)blocks_x * (size_t)blocks_y * 16);
		uint8_t* const pDst_base = out.data() + ofs;

		std::atomic<bool> failed(false);
		parallel_for_block_row_bands(pJob_pool, blocks_x, blocks_y, 64u,
			[&img, blocks_x, &ep, pDst_base, &failed](uint32_t by0, uint32_t by1)
		{
			for (uint32_t by = by0; by < by1; by++)
			{
				uint8_t* const pRow_dst = pDst_base + (size_t)by * blocks_x * 16;
				for (uint32_t bx = 0; bx < blocks_x; bx++)
				{
					vec4F blk[16];
					img.extract_block_clamped(blk, bx * 4, by * 4, 4, 4);

					basist::half_float half_pixels[16 * 3];
					for (uint32_t i = 0; i < 16; i++)
						for (uint32_t c = 0; c < 3; c++)
						{
							float v = blk[i][c];
							if (!(v > 0.0f))
								v = 0.0f;
							else if (v > basist::astc_hdr_4x4_rt::MAX_ENCODABLE_VALUE)
								v = basist::astc_hdr_4x4_rt::MAX_ENCODABLE_VALUE;
							half_pixels[i * 3 + c] = basist::float_to_half(v);
						}

					astc_helpers::astc_block phys;
					if (!basist::astc_hdr_4x4_rt::encode_block(half_pixels, phys, ep))
					{
						failed.store(true, std::memory_order_relaxed);
						return;
					}
					static_assert(sizeof(phys) == 16, "astc_block must be 16 bytes");
					memcpy(pRow_dst + (size_t)bx * 16, &phys, sizeof(phys));
				}
			}
		});
		return !failed.load(std::memory_order_relaxed);
#else
		(void)out; (void)img; (void)orig_width; (void)orig_height; (void)params; (void)pJob_pool;
		return false;
#endif
	}

	// Packs one prepared LDR slice (power-of-2 dims) to PVRTC1 4bpp with the transcoder's real-time encoder. A PVRTC1 image is at least
	// 2x2 blocks (8x8 texels), and decoders read a smaller level as that grid with wrapping, so smaller levels are encoded from the level's
	// texels tiled to 8x8: the stored 2x2 blocks then decode to exactly the level's texels.
	static void pack_slice_pvrtc1(uint8_vec& out, const image& img, uint32_t orig_width, uint32_t orig_height, dds_output_format fmt)
	{
		const uint32_t w = maximum<uint32_t>(orig_width, 8), h = maximum<uint32_t>(orig_height, 8);
		basisu::vector2D<basist::color32> tmp(w, h);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
			{
				const color_rgba& c = img(x % orig_width, y % orig_height);
				tmp(x, y).set(c.r, c.g, c.b, c.a);
			}

		const uint32_t blocks_x = w / 4, blocks_y = h / 4;
		const size_t ofs = out.size();
		out.resize(ofs + (size_t)blocks_x * blocks_y * 8);
		basist::encode_pvrtc1((fmt == cDDSFmtPVRTC1_RGBA) ? basist::block_format::cPVRTC1_4_RGBA : basist::block_format::cPVRTC1_4_RGB,
			out.data() + ofs, tmp, blocks_x, blocks_y, false);
	}

	// Packs one prepared HDR slice image to BC6H (unsigned) with the real-time BC6H encoder, using logical dims
	// (orig_width/orig_height). The slice image is already block-padded; RGB only (BC6H has no alpha).
	static void pack_slice_bc6h(uint8_vec& out, const imagef& img, uint32_t orig_width, uint32_t orig_height, const basist::astc_6x6_hdr::fast_bc6h_params& bc6h_params, job_pool* pJob_pool)
	{
		const uint32_t blocks_x = (orig_width + 3) / 4;
		const uint32_t blocks_y = (orig_height + 3) / 4;
		const size_t ofs = out.size();
		out.resize(ofs + (size_t)blocks_x * (size_t)blocks_y * 16);
		uint8_t* const pDst_base = out.data() + ofs;

		parallel_for_block_row_bands(pJob_pool, blocks_x, blocks_y, 64u,
			[&img, blocks_x, &bc6h_params, pDst_base](uint32_t by0, uint32_t by1)
		{
			for (uint32_t by = by0; by < by1; by++)
			{
				uint8_t* const pRow_dst = pDst_base + (size_t)by * blocks_x * 16;
				for (uint32_t bx = 0; bx < blocks_x; bx++)
				{
					vec4F blk[16];
					img.extract_block_clamped(blk, bx * 4, by * 4, 4, 4);

					// BC6H UF16 holds [0, MAX_HALF_FLOAT]: the HDR prep path already scrubs NaN/Inf, but clamp here too so
					// any value (negative, NaN, too large) is valid input for the encoder.
					basist::half_float half_pixels[16 * 3];
					for (uint32_t i = 0; i < 16; i++)
					{
						for (uint32_t c = 0; c < 3; c++)
						{
							float v = blk[i][c];
							if (!(v > 0.0f))		// also catches NaN
								v = 0.0f;
							else if (v > (float)basist::MAX_HALF_FLOAT)
								v = (float)basist::MAX_HALF_FLOAT;
							half_pixels[i * 3 + c] = basist::float_to_half(v);
						}
					}

					basist::bc6h_block bc6h_blk;
					basist::astc_6x6_hdr::fast_encode_bc6h(half_pixels, &bc6h_blk, bc6h_params);

					static_assert(sizeof(bc6h_blk) == 16, "bc6h_block must be 16 bytes");
					memcpy(pRow_dst + (size_t)bx * 16, &bc6h_blk, sizeof(bc6h_blk));
				}
			}
		});
	}

	// Builds the DDS magic + DDS_HEADER + DDS_HEADER_DXT10 (148 bytes total).
	static void build_dx10_header(uint8_vec& out, uint32_t width, uint32_t height, uint32_t mip_count,
		uint32_t array_size, bool is_cubemap, uint32_t dxgi_format, const dds_format_info& info)
	{
		// dwPitchOrLinearSize (informational; readers generally recompute).
		uint32_t pitch_or_linear_size;
		uint32_t flags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
		if (info.m_block_compressed)
		{
			pitch_or_linear_size = ((width + 3) / 4) * ((height + 3) / 4) * info.m_bytes;
			flags |= DDSD_LINEARSIZE;
		}
		else
		{
			pitch_or_linear_size = width * info.m_bytes;
			flags |= DDSD_PITCH;
		}
		if (mip_count > 1)
			flags |= DDSD_MIPMAPCOUNT;

		uint32_t caps = DDSCAPS_TEXTURE;
		if ((mip_count > 1) || is_cubemap || (array_size > 1))
			caps |= DDSCAPS_COMPLEX;
		if (mip_count > 1)
			caps |= DDSCAPS_MIPMAP;

		const uint32_t caps2 = is_cubemap ? (DDSCAPS2_CUBEMAP | DDSCAPS2_CUBEMAP_ALLFACES) : 0;

		append_u32(out, DDS_MAGIC);

		// DDS_HEADER (124 bytes).
		append_u32(out, 124);				// dwSize
		append_u32(out, flags);				// dwFlags
		append_u32(out, height);			// dwHeight
		append_u32(out, width);				// dwWidth
		append_u32(out, pitch_or_linear_size);
		append_u32(out, 0);					// dwDepth
		append_u32(out, mip_count);			// dwMipMapCount
		for (uint32_t i = 0; i < 11; i++)	// dwReserved1[11]
			append_u32(out, 0);

		// DDS_PIXELFORMAT (32 bytes) - DX10 indirection.
		append_u32(out, 32);				// ddspf.dwSize
		append_u32(out, DDPF_FOURCC);		// ddspf.dwFlags
		append_u32(out, DDS_DX10_FOURCC);	// ddspf.dwFourCC = "DX10"
		append_u32(out, 0);					// dwRGBBitCount
		append_u32(out, 0);					// dwRBitMask
		append_u32(out, 0);					// dwGBitMask
		append_u32(out, 0);					// dwBBitMask
		append_u32(out, 0);					// dwABitMask

		append_u32(out, caps);				// dwCaps
		append_u32(out, caps2);				// dwCaps2
		append_u32(out, 0);					// dwCaps3
		append_u32(out, 0);					// dwCaps4
		append_u32(out, 0);					// dwReserved2

		// DDS_HEADER_DXT10 (20 bytes).
		append_u32(out, dxgi_format);		// dxgiFormat
		append_u32(out, DDS_DIMENSION_TEXTURE2D);
		append_u32(out, is_cubemap ? DDS_RESOURCE_MISC_TEXTURECUBE : 0);	// miscFlag
		append_u32(out, array_size);		// arraySize (number of array elements; cubes for a cubemap)
		append_u32(out, 0);					// miscFlags2
	}

	// bc7f flag rules (same checks as the rt encoder's bc7f_flags_valid()): only known bits, and the "needs" pairs.
	static bool dds_bc7f_flags_valid(uint32_t flags)
	{
		if (flags & ~(uint32_t)((basist::bc7f::cPackBC7FlagExactOpaqueAlpha << 1) - 1))
			return false;
		if ((flags & basist::bc7f::cPackBC7FlagUse3SubsetsRGB) && (!(flags & basist::bc7f::cPackBC7FlagUse2SubsetsRGB)))
			return false;
		if ((flags & basist::bc7f::cPackBC7FlagNonAnalyticalRGB) && (!(flags & basist::bc7f::cPackBC7FlagPartiallyAnalyticalRGB)))
			return false;
		if ((flags & basist::bc7f::cPackBC7FlagNonAnalyticalRGBA) && (!(flags & basist::bc7f::cPackBC7FlagPartiallyAnalyticalRGBA)))
			return false;
		return true;
	}

	bool validate_dds_export_params(const dds_export_params& params, std::string& error_msg)
	{
		if ((params.m_bc7f_level < cDDSBC7FLevel_Analytical) || (params.m_bc7f_level > cDDSBC7FLevel_NonAnalytical))
		{
			error_msg = "bc7f level must be 0-2";
			return false;
		}
		if ((params.m_bc7e_scalar_level < 0) || (params.m_bc7e_scalar_level > 6))
		{
			error_msg = "bc7e_scalar level must be 0-6";
			return false;
		}
		if ((params.m_bc7f_flags >= 0) && ((params.m_bc7f_flags > 0xFFFFFFFF) || !dds_bc7f_flags_valid((uint32_t)params.m_bc7f_flags)))
		{
			error_msg = "invalid bc7f flags (unknown bits, 3-subset without 2-subset, or non-analytical without partially analytical)";
			return false;
		}
		if (!dds_bc7f_flags_valid(params.m_astc_rt_bc7f_flags))
		{
			error_msg = "invalid ASTC rt bc7f flags (unknown bits, 3-subset without 2-subset, or non-analytical without partially analytical)";
			return false;
		}
		if ((params.m_astc_hdr_rt_ls_passes > 16) ||
			!(params.m_astc_hdr_rt_log_bias > 0.0f) || !(params.m_astc_hdr_rt_log_bias < 1e+30f) ||
			!(params.m_astc_hdr_rt_weights[0] >= 0.0f) || !(params.m_astc_hdr_rt_weights[0] < 1e+30f) ||
			!(params.m_astc_hdr_rt_weights[1] >= 0.0f) || !(params.m_astc_hdr_rt_weights[1] < 1e+30f) ||
			!(params.m_astc_hdr_rt_weights[2] >= 0.0f) || !(params.m_astc_hdr_rt_weights[2] < 1e+30f))
		{
			error_msg = "invalid ASTC HDR rt encoder params (ls passes 0-16, log bias in (0, 1e+30), weights in [0, 1e+30))";
			return false;
		}
		if (params.m_bc1_flags > basist::cEncodeBC1HigherQuality)
		{
			error_msg = "bc1 quality must be 0-2";
			return false;
		}
		if (params.m_bc6h_num_diff_endpoint_modes > basist::astc_6x6_hdr::BC6H_NUM_DIFF_ENDPOINT_MODES_TO_TRY_9)
		{
			error_msg = "bc6h diff endpoint modes must be 0-9";
			return false;
		}
		if (params.m_bc6h_max_2subset_pats > 32)
		{
			error_msg = "bc6h 2-subset patterns must be 0-32";
			return false;
		}
		if ((params.m_srgb_hint < cDDSSRGBHint_FollowComp) || (params.m_srgb_hint > cDDSSRGBHint_SRGB))
		{
			error_msg = "invalid sRGB hint";
			return false;
		}
		return true;
	}

	bool dds_export_resolve_srgb(const basis_compressor& comp, const dds_export_params& params)
	{
		if ((params.m_format < 0) || (params.m_format >= cDDSFmtTotal) || dds_output_format_is_hdr(params.m_format) || !dds_output_format_has_srgb_variant(params.m_format))
			return false;
		if (params.m_srgb_hint == cDDSSRGBHint_FollowComp)
			return comp.get_params().m_ktx2_and_basis_srgb_transfer_function;
		return params.m_srgb_hint == cDDSSRGBHint_SRGB;
	}

	bool dds_output_format_is_block_compressed(dds_output_format fmt)
	{
		if ((fmt < 0) || (fmt >= cDDSFmtTotal))
			return false;
		return g_dds_format_info[fmt].m_block_compressed;
	}

	uint32_t dds_output_format_bytes(dds_output_format fmt)
	{
		if ((fmt < 0) || (fmt >= cDDSFmtTotal))
			return 0;
		return g_dds_format_info[fmt].m_bytes;
	}

	// Maps each (layer, face, level) subresource to its prepared slice index (the same decomposition as create_ktx2_file()). Fails if a
	// descriptor is out of range, two slices map to one subresource, or a subresource has no slice.
	static bool build_slice_map(const basisu_backend_slice_desc_vec& descs, bool is_cubemap, uint32_t total_layers, uint32_t total_faces,
		uint32_t total_levels, basisu::vector<int>& slice_map, std::string& error_msg)
	{
		const uint32_t total_subresources = total_layers * total_faces * total_levels;
		slice_map.resize(total_subresources);
		for (uint32_t i = 0; i < total_subresources; i++)
			slice_map[i] = -1;

		for (uint32_t i = 0; i < descs.size(); i++)
		{
			// Note: descs[i].m_alpha just flags alpha; in the m_uastc paths (UASTC LDR/HDR 4x4, XUASTC/ASTC LDR, XUBC7) each slice holds full RGBA
			// and the flag is the file-level has-alpha (every slice, since basisu v3.0), so it is NOT a separate alpha-only slice (only ETC1S has those).

			const uint32_t level_index = descs[i].m_mip_index;
			uint32_t layer_index = descs[i].m_source_file_index;
			uint32_t face_index = 0;
			if (is_cubemap)
			{
				face_index = layer_index % 6;
				layer_index /= 6;
			}

			if ((layer_index >= total_layers) || (face_index >= total_faces) || (level_index >= total_levels))
			{
				error_msg = "slice descriptor out of range (internal error)";
				return false;
			}

			const uint32_t map_index = (layer_index * total_faces + face_index) * total_levels + level_index;

			// Two slices mapping to the same subresource would indicate RGB/alpha slice splitting (ETC1S), which
			// we don't expect here since we force the XUBC7 or UASTC HDR 4x4 path (neither splits RGB/alpha).
			if (slice_map[map_index] >= 0)
			{
				error_msg = "multiple slices map to the same (layer, face, level) - RGB/alpha slice splitting is not supported";
				return false;
			}

			slice_map[map_index] = (int)i;
		}

		for (uint32_t i = 0; i < total_subresources; i++)
		{
			if (slice_map[i] < 0)
			{
				error_msg = "missing slice for a (layer, face, level) - source images are not all the same size / mip count";
				return false;
			}
		}
		return true;
	}

	bool get_packed_slice_map(const packed_texture& tex, const basis_compressor& comp, basisu::vector<int>& slice_map, std::string& error_msg)
	{
		error_msg.clear();
		const bool is_cubemap = (comp.get_params().m_tex_type == basist::cBASISTexTypeCubemapArray);
		if ((is_cubemap ? 6u : 1u) != tex.m_faces)
		{
			error_msg = "the packed texture's face count doesn't match the compressor's texture type";
			return false;
		}
		if (!build_slice_map(comp.get_slice_descs(), is_cubemap, tex.m_layers, tex.m_faces, tex.m_levels, slice_map, error_msg))
			return false;

		const basisu_backend_slice_desc_vec& descs = comp.get_slice_descs();
		for (uint32_t layer = 0; layer < tex.m_layers; layer++)
			for (uint32_t face = 0; face < tex.m_faces; face++)
				for (uint32_t level = 0; level < tex.m_levels; level++)
				{
					const basisu_backend_slice_desc& d = descs[slice_map[tex.get_index(layer, face, level)]];
					if ((d.m_orig_width != tex.get_level_width(level)) || (d.m_orig_height != tex.get_level_height(level)))
					{
						error_msg = "a prepared slice's size doesn't match the packed texture (internal error)";
						return false;
					}
				}
		return true;
	}

	// Maps a block format to the encoder library's texture_format for gpu_image's decoders (cInvalidTextureFormat if there's none).
	static texture_format get_unpack_texture_format(dds_output_format fmt)
	{
		switch (fmt)
		{
		case cDDSFmtBC1: return texture_format::cBC1;
		case cDDSFmtBC3: return texture_format::cBC3;
		case cDDSFmtBC4: return texture_format::cBC4;
		case cDDSFmtBC5: return texture_format::cBC5;
		case cDDSFmtBC7: return texture_format::cBC7;
		case cDDSFmtBC6H: return texture_format::cBC6HUnsigned;
		case cDDSFmtETC1: return texture_format::cETC1;
		case cDDSFmtETC2_RGB: return texture_format::cETC2_RGB;
		case cDDSFmtETC2_RGBA: return texture_format::cETC2_RGBA;
		case cDDSFmtEAC_R11: return texture_format::cETC2_R11_EAC;
		case cDDSFmtEAC_RG11: return texture_format::cETC2_RG11_EAC;
		case cDDSFmtASTC_HDR_4x4: return texture_format::cASTC_HDR_4x4;
		case cDDSFmtASTC_HDR_6x6: return texture_format::cASTC_HDR_6x6;
		case cDDSFmtPVRTC1_RGB: return texture_format::cPVRTC1_4_RGB;
		case cDDSFmtPVRTC1_RGBA: return texture_format::cPVRTC1_4_RGBA;
		default: break;
		}

		if (dds_output_format_is_astc(fmt) && !dds_output_format_is_astc_hdr(fmt))
		{
			// texture_format's ASTC LDR order differs from ours (Vulkan order), so match by block size.
			uint32_t bw = 0, bh = 0;
			dds_output_format_block_dims(fmt, bw, bh);
			static const texture_format s_astc[] = { texture_format::cASTC_LDR_4x4, texture_format::cASTC_LDR_5x4, texture_format::cASTC_LDR_5x5,
				texture_format::cASTC_LDR_6x5, texture_format::cASTC_LDR_6x6, texture_format::cASTC_LDR_8x5, texture_format::cASTC_LDR_8x6,
				texture_format::cASTC_LDR_10x5, texture_format::cASTC_LDR_10x6, texture_format::cASTC_LDR_8x8, texture_format::cASTC_LDR_10x8,
				texture_format::cASTC_LDR_10x10, texture_format::cASTC_LDR_12x10, texture_format::cASTC_LDR_12x12 };
			for (uint32_t i = 0; i < BASISU_ARRAY_SIZE(s_astc); i++)
				if ((get_block_width(s_astc[i]) == bw) && (get_block_height(s_astc[i]) == bh))
					return s_astc[i];
		}
		return texture_format::cInvalidTextureFormat;
	}

	static inline uint32_t get_u16_le(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
	static inline uint32_t get_u32_le(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
	static inline uint8_t expand5(uint32_t v) { return (uint8_t)((v << 3) | (v >> 2)); }
	static inline uint8_t expand6(uint32_t v) { return (uint8_t)((v << 2) | (v >> 4)); }
	static inline uint8_t expand4(uint32_t v) { return (uint8_t)((v << 4) | v); }

	bool unpack_packed_subresource(const packed_texture& tex, uint32_t layer, uint32_t face, uint32_t level, bool astc_srgb_profile,
		image& ldr_img, imagef& hdr_img, std::string& error_msg)
	{
		error_msg.clear();
		if ((layer >= tex.m_layers) || (face >= tex.m_faces) || (level >= tex.m_levels) || (tex.m_subresources.size() != (size_t)tex.m_layers * tex.m_faces * tex.m_levels))
		{
			error_msg = "subresource out of range";
			return false;
		}

		const dds_output_format fmt = tex.m_format;
		const uint8_vec& data = tex.m_subresources[tex.get_index(layer, face, level)];
		const uint32_t w = tex.get_level_width(level), h = tex.get_level_height(level);
		const bool hdr = dds_output_format_is_hdr(fmt);

		// BC2: the transcoder's plain BC2 unpacker (gpu_image has no BC2 format).
		if (fmt == cDDSFmtBC2)
		{
			const uint32_t bx_total = (w + 3) / 4, by_total = (h + 3) / 4;
			if (data.size() != (size_t)bx_total * by_total * 16)
			{
				error_msg = "BC2 subresource has the wrong size";
				return false;
			}
			ldr_img.resize(w, h);
			color_rgba pixels[16];
			for (uint32_t by = 0; by < by_total; by++)
				for (uint32_t bx = 0; bx < bx_total; bx++)
				{
					basist::bcu::unpack_bc2(&data[((size_t)by * bx_total + bx) * 16], reinterpret_cast<basist::color_rgba*>(pixels));
					ldr_img.set_block_clipped(pixels, bx * 4, by * 4, 4, 4);
				}
			return true;
		}

		const texture_format tf = get_unpack_texture_format(fmt);
		if (tf != texture_format::cInvalidTextureFormat)
		{
			// Block formats: gpu_image's decoders (PVRTC1: its grid is at least 2x2 blocks, as packed).
			gpu_image gi;
			gi.init(tf, w, h);
			if (data.size() != gi.get_size_in_bytes())
			{
				error_msg = string_format("%s subresource is %zu bytes, expected %u", get_dds_output_format_string(fmt), data.size(), gi.get_size_in_bytes());
				return false;
			}
			memcpy((void*)gi.get_ptr(), data.data(), data.size());
			const bool ok = hdr ? gi.unpack_hdr(hdr_img) : gi.unpack(ldr_img, astc_srgb_profile);
			if (!ok)
			{
				error_msg = string_format("decoding a %s subresource failed (invalid or reserved blocks)", get_dds_output_format_string(fmt));
				return false;
			}
			return true;
		}

		// Uncompressed: tight rows, the layouts pack_uncompressed_pixel() / pack_slice_hdr_uncompressed() write.
		const uint32_t bpp = dds_output_format_bytes(fmt);
		if (data.size() != (size_t)w * h * bpp)
		{
			error_msg = string_format("%s subresource is %zu bytes, expected %u", get_dds_output_format_string(fmt), data.size(), w * h * bpp);
			return false;
		}

		if (hdr)
		{
			hdr_img.resize(w, h);
			for (uint32_t y = 0; y < h; y++)
				for (uint32_t x = 0; x < w; x++)
				{
					const uint8_t* p = &data[((size_t)y * w + x) * bpp];
					vec4F& c = hdr_img(x, y);
					c.set(0.0f, 0.0f, 0.0f, 1.0f);
					switch (fmt)
					{
					case cDDSFmtRGBA16F:
					case cDDSFmtRGB16F:
						for (uint32_t i = 0; i < ((fmt == cDDSFmtRGBA16F) ? 4u : 3u); i++)
							c[i] = basist::half_to_float((basist::half_float)get_u16_le(p + i * 2));
						break;
					case cDDSFmtRGBA32F:
					case cDDSFmtRGB32F:
						for (uint32_t i = 0; i < ((fmt == cDDSFmtRGBA32F) ? 4u : 3u); i++)
						{
							const uint32_t bits = get_u32_le(p + i * 4);
							memcpy(&c[i], &bits, sizeof(float));
						}
						break;
					case cDDSFmtRGB9E5:
						astc_helpers::unpack_rgb9e5(get_u32_le(p), c[0], c[1], c[2]);
						break;
					default:
						error_msg = "unsupported HDR format";
						return false;
					}
				}
			return true;
		}

		ldr_img.resize(w, h);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
			{
				const uint8_t* p = &data[((size_t)y * w + x) * bpp];
				color_rgba& c = ldr_img(x, y);
				c.set(0, 0, 0, 255);
				switch (fmt)
				{
				case cDDSFmtA8R8G8B8: c.set(p[2], p[1], p[0], p[3]); break;		// memory B,G,R,A
				case cDDSFmtA8B8G8R8: c.set(p[0], p[1], p[2], p[3]); break;		// memory R,G,B,A
				case cDDSFmtR8: c.r = p[0]; break;
				case cDDSFmtR8G8: c.r = p[0]; c.g = p[1]; break;
				case cDDSFmtR5G6B5:
				{
					const uint32_t v = get_u16_le(p);
					c.set(expand5((v >> 11) & 31), expand6((v >> 5) & 63), expand5(v & 31), 255);
					break;
				}
				case cDDSFmtA1R5G5B5:
				{
					const uint32_t v = get_u16_le(p);
					c.set(expand5((v >> 10) & 31), expand5((v >> 5) & 31), expand5(v & 31), (v & 0x8000) ? 255 : 0);
					break;
				}
				case cDDSFmtA4R4G4B4:
				{
					const uint32_t v = get_u16_le(p);
					c.set(expand4((v >> 8) & 15), expand4((v >> 4) & 15), expand4(v & 15), expand4((v >> 12) & 15));
					break;
				}
				case cDDSFmtB5G6R5:
				{
					const uint32_t v = get_u16_le(p);
					c.set(expand5(v & 31), expand6((v >> 5) & 63), expand5((v >> 11) & 31), 255);
					break;
				}
				case cDDSFmtR4G4B4A4:
				{
					const uint32_t v = get_u16_le(p);
					c.set(expand4((v >> 12) & 15), expand4((v >> 8) & 15), expand4((v >> 4) & 15), expand4(v & 15));
					break;
				}
				default:
					error_msg = string_format("can't decode format %s", get_dds_output_format_string(fmt));
					return false;
				}
			}
		return true;
	}

	bool pack_texture(packed_texture& tex, const basis_compressor& comp, const dds_export_params& params, std::string& error_msg,
		const char* pContainer_name)
	{
		error_msg.clear();
		tex = packed_texture();
		if (!pContainer_name)
			pContainer_name = "?";

		const dds_output_format fmt = params.m_format;

		if ((fmt < 0) || (fmt >= cDDSFmtTotal))
		{
			error_msg = "invalid output format";
			return false;
		}

		const dds_format_info& info = g_dds_format_info[fmt];

		// ASTC comes from basis_compressor's encoders (pack_texture_from_comp_ktx2()); only the real-time paths pack here: ASTC LDR 4x4
		// (m_astc_rt) and ASTC HDR 4x4 (m_astc_hdr_4x4_rt).
		const bool is_astc_hdr_rt = (fmt == cDDSFmtASTC_HDR_4x4) && params.m_astc_hdr_4x4_rt;
		const bool is_astc_rt = dds_output_format_is_astc(fmt) && !dds_output_format_is_astc_hdr(fmt) && params.m_astc_rt;
		if (dds_output_format_is_astc(fmt) && !is_astc_rt && !is_astc_hdr_rt)
		{
			error_msg = "ASTC formats are packed from basis_compressor's output (pack_texture_from_comp_ktx2()), or with the real-time encoders for 4x4";
			return false;
		}
		if (is_astc_rt && (fmt != cDDSFmtASTC_4x4))
		{
			error_msg = "the real-time ASTC encoder (-astc_rt) only does ASTC 4x4";
			return false;
		}

		// LDR formats pack the LDR slices, HDR formats (bc6h) the HDR slices: the compressor only prepares the kind
		// matching the mode it was run in, so a format/mode mismatch shows up as the wrong kind being empty.
		const bool is_hdr_fmt = dds_output_format_is_hdr(fmt);
		const basisu::vector<image>& slices = comp.get_slice_images();
		const basisu::vector<imagef>& slices_hdr = comp.get_slice_images_hdr();
		const basisu_backend_slice_desc_vec& descs = comp.get_slice_descs();

		const size_t num_slices = is_hdr_fmt ? slices_hdr.size() : slices.size();
		if (!num_slices || (num_slices != descs.size()))
		{
			if (is_hdr_fmt && slices.size())
				error_msg = std::string("HDR format ") + info.m_pToken + " needs HDR source slices, but the source images were prepared as LDR (use an HDR mode)";
			else if (!is_hdr_fmt && slices_hdr.size())
				error_msg = "an LDR format needs LDR source slices, but the source images were prepared as HDR (use an HDR format for HDR sources)";
			else
				error_msg = "no prepared slices (was process_source_images() run successfully?)";
			return false;
		}

		const bool is_cubemap = (comp.get_params().m_tex_type == basist::cBASISTexTypeCubemapArray);

		// Determine base dims, layer count, mip level count, and face count - mirrors create_ktx2_file().
		uint32_t base_width = 0, base_height = 0, total_layers = 0, total_levels = 0, total_faces = 1;
		for (uint32_t i = 0; i < descs.size(); i++)
		{
			if ((descs[i].m_mip_index == 0) && (!base_width))
			{
				base_width = descs[i].m_orig_width;
				base_height = descs[i].m_orig_height;
			}

			total_layers = maximum<uint32_t>(total_layers, descs[i].m_source_file_index + 1);

			if (!descs[i].m_source_file_index)
				total_levels = maximum<uint32_t>(total_levels, descs[i].m_mip_index + 1);
		}

		if (is_cubemap)
		{
			if ((total_layers % 6) != 0)
			{
				error_msg = "cubemap source image count is not a multiple of 6";
				return false;
			}
			total_layers /= 6;
			total_faces = 6;
		}

		if (!base_width || !base_height || !total_layers || !total_levels)
		{
			error_msg = "could not determine texture dimensions from the prepared slices";
			return false;
		}

		if (dds_output_format_is_pvrtc1(fmt) && (!is_pow2(base_width) || !is_pow2(base_height)))
		{
			error_msg = string_format("PVRTC1 needs power-of-2 dimensions (the texture is %ux%u; use -resample <w> <h>)", base_width, base_height);
			return false;
		}
		if (dds_output_format_is_pvrtc1(fmt) && (base_width != base_height))
			warning_printf("%ux%u PVRTC1 texture isn't square; some PVRTC1 implementations (including Apple Metal / ANGLE WebGL) only accept square textures\n", base_width, base_height);

		// Build a (layer, face, level) -> slice index map using the same decomposition as create_ktx2_file().
		const uint32_t total_subresources = total_layers * total_faces * total_levels;
		basisu::vector<int> slice_map;
		if (!build_slice_map(descs, is_cubemap, total_layers, total_faces, total_levels, slice_map, error_msg))
			return false;

		// Select the DXGI variant (UNORM vs sRGB).
		// (HDR data is always linear, so the sRGB flag doesn't apply to bc6h and gets no note.)
		std::string params_err;
		if (!validate_dds_export_params(params, params_err))
		{
			error_msg = params_err;
			return false;
		}
		if ((params.m_srgb_hint == cDDSSRGBHint_SRGB) && (is_hdr_fmt || !info.m_has_srgb))
		{
			error_msg = std::string("format ") + info.m_pToken + " has no sRGB variant, so the sRGB header hint can't be applied";
			return false;
		}

		const bool want_srgb = ((params.m_srgb_hint == cDDSSRGBHint_FollowComp) ? (bool)comp.get_params().m_ktx2_and_basis_srgb_transfer_function : (params.m_srgb_hint == cDDSSRGBHint_SRGB)) && !is_hdr_fmt;
		const bool srgb_label = want_srgb && info.m_has_srgb;
		if (want_srgb && !info.m_has_srgb && (params.m_srgb_hint == cDDSSRGBHint_FollowComp))
			warning_printf("format %s has no sRGB variant; writing UNORM (texel data is unchanged regardless).\n", info.m_pToken);

		// Build the BC7 packing context once (only relevant for the bc7 format).
		bc7_pack_context bc7ctx;
		memset(&bc7ctx, 0, sizeof(bc7ctx));
		bc7ctx.m_encoder = params.m_bc7_encoder;
		switch (clamp<int>(params.m_bc7f_level, cDDSBC7FLevel_Analytical, cDDSBC7FLevel_NonAnalytical))
		{
		case cDDSBC7FLevel_Analytical:    bc7ctx.m_bc7f_flags = basist::bc7f::cPackBC7FlagDefault; break;
		case cDDSBC7FLevel_NonAnalytical: bc7ctx.m_bc7f_flags = basist::bc7f::cPackBC7FlagDefaultNonAnalytical; break;
		default:                          bc7ctx.m_bc7f_flags = basist::bc7f::cPackBC7FlagDefaultPartiallyAnalytical; break;
		}
		if (params.m_bc7f_flags >= 0)
			bc7ctx.m_bc7f_flags = (uint32_t)params.m_bc7f_flags;
		if (params.m_bc7_exact_opaque_alpha)
			bc7ctx.m_bc7f_flags |= basist::bc7f::cPackBC7FlagExactOpaqueAlpha;
		bc7ctx.m_bc1_flags = params.m_bc1_flags;
		if ((fmt == cDDSFmtBC7) && (params.m_bc7_encoder == cDDSBC7Encoder_BC7E_Scalar))
		{
			bc7e_scalar::bc7e_compress_block_init();

			typedef void (*bc7e_init_func)(bc7e_scalar::bc7e_compress_block_params*, bool);
			static const bc7e_init_func s_bc7e_level_init[7] =
			{
				&bc7e_scalar::bc7e_compress_block_params_init_ultrafast,	// 0
				&bc7e_scalar::bc7e_compress_block_params_init_veryfast,	// 1
				&bc7e_scalar::bc7e_compress_block_params_init_fast,		// 2
				&bc7e_scalar::bc7e_compress_block_params_init_basic,		// 3
				&bc7e_scalar::bc7e_compress_block_params_init_slow,		// 4
				&bc7e_scalar::bc7e_compress_block_params_init_veryslow,	// 5
				&bc7e_scalar::bc7e_compress_block_params_init_slowest,	// 6
			};
			const int lvl = clamp<int>(params.m_bc7e_scalar_level, 0, 6);

			// Mirrors the XUBC7 path: for perceptual (sRGB) sources run bc7e in its built-in perceptual error
			// mode (it ignores m_weights then); for linear sources run linear and hand it the same RGBA channel
			// weights XUASTC LDR / XUBC7 use.
			const bool perceptual = comp.get_params().m_perceptual;
			s_bc7e_level_init[lvl](&bc7ctx.m_bc7e_params, perceptual);

			if (!perceptual)
			{
				for (uint32_t i = 0; i < 4; i++)
					bc7ctx.m_bc7e_params.m_weights[i] = comp.get_params().m_ldr_channel_weights[i];
			}

			// Exact opaque alpha (-bc7_exact_opaque_alpha): every opaque block (all 16 alphas 255) decodes alpha 255 exactly.
			bc7ctx.m_bc7e_params.m_opaque_settings.m_exact_opaque_alpha = params.m_bc7_exact_opaque_alpha;
		}

		// BC6H encoder settings (bc6h only): the real-time encoder's defaults, the same high-quality setting the
		// transcoder uses for its BC6H outputs.
		basist::astc_6x6_hdr::fast_bc6h_params bc6h_params;
		bc6h_params.m_num_diff_endpoint_modes_to_try = params.m_bc6h_num_diff_endpoint_modes;
		bc6h_params.m_max_2subset_pats_to_try = params.m_bc6h_max_2subset_pats;
		bc6h_params.m_hq_ls = params.m_bc6h_hq_ls;
		bc6h_params.m_brute_force_weight4_assignment = params.m_bc6h_brute_force_weight4;

		// Optional debug logging (gated by the compressor's m_debug param, same flag -debug/-verbose set).
		const bool debug = comp.get_params().m_debug;
		job_pool* const pJob_pool = comp.get_params().m_multithreading ? comp.get_params().m_pJob_pool : nullptr;

		if (debug)
		{
			const bool fmt_can_mt = info.m_block_compressed && !dds_output_format_is_pvrtc1(fmt);
			const uint32_t pack_threads = (fmt_can_mt && (pJob_pool != nullptr)) ? (uint32_t)pJob_pool->get_total_threads() : 1u;
			debug_printf("%s pack: format \"%s\" (%s), %ux%u, %u level(s), %u layer(s), %u face(s) (%s), %u subresource(s), %u thread(s)\n",
				pContainer_name, info.m_pToken, is_hdr_fmt ? "UF16" : (srgb_label ? "sRGB" : "UNORM"), base_width, base_height,
				total_levels, total_layers, total_faces, is_cubemap ? "cubemap" : "2D", total_subresources, pack_threads);
			debug_printf("pack: %s, %u byte(s) per %s\n",
				info.m_block_compressed ? "block-compressed" : "uncompressed", info.m_bytes,
				info.m_block_compressed ? "block" : "pixel");

			if ((fmt == cDDSFmtBC1) || (fmt == cDDSFmtBC2) || (fmt == cDDSFmtBC3))
				debug_printf("pack: BC1 encode flags=%u\n", bc7ctx.m_bc1_flags);
			if (fmt == cDDSFmtBC6H)
				debug_printf("pack: BC6H rt encoder: diff endpoint modes=%u, max 2-subset patterns=%u, hq_ls=%u, brute force weight4=%u\n",
					bc6h_params.m_num_diff_endpoint_modes_to_try, bc6h_params.m_max_2subset_pats_to_try, (uint32_t)bc6h_params.m_hq_ls, (uint32_t)bc6h_params.m_brute_force_weight4_assignment);

			if (fmt == cDDSFmtBC7)
			{
				// Print the FULL BC7 configuration (both encoders' settings) regardless of which encoder
				// is active, so the actual values used can be verified at a glance. The "encoder=" line
				// states which one is in effect; the line for the other encoder is informational.
				const bool using_bc7e = (params.m_bc7_encoder == cDDSBC7Encoder_BC7E_Scalar);

				const int bc7f_lvl = clamp<int>(params.m_bc7f_level, cDDSBC7FLevel_Analytical, cDDSBC7FLevel_NonAnalytical);
				const char* pBc7fLvl = (bc7f_lvl == cDDSBC7FLevel_Analytical) ? "analytical" :
					(bc7f_lvl == cDDSBC7FLevel_NonAnalytical) ? "non-analytical" : "partially-analytical";

				const int bc7e_lvl = clamp<int>(params.m_bc7e_scalar_level, 0, 6);
				const bool perceptual = comp.get_params().m_perceptual;
				const uint32_t* pW = comp.get_params().m_ldr_channel_weights;

				debug_printf("pack: BC7 encoder=%s, exact opaque alpha=%s\n", using_bc7e ? "bc7e_scalar" : "bc7f", params.m_bc7_exact_opaque_alpha ? "on" : "off");
				debug_printf("pack:   bc7f level=%d (%s), pack flags=0x%X%s, exact opaque alpha (cPackBC7FlagExactOpaqueAlpha)=%u%s\n",
					bc7f_lvl, pBc7fLvl, bc7ctx.m_bc7f_flags, (params.m_bc7f_flags >= 0) ? " (explicit flags)" : "",
					(bc7ctx.m_bc7f_flags & basist::bc7f::cPackBC7FlagExactOpaqueAlpha) ? 1u : 0u, using_bc7e ? " (inactive)" : " (active)");
				debug_printf("pack:   bc7e_scalar level=%d, perceptual=%u, weights=[%u %u %u %u]%s, m_opaque_settings.m_exact_opaque_alpha=%u%s\n",
					bc7e_lvl, (uint32_t)perceptual, pW[0], pW[1], pW[2], pW[3],
					perceptual ? " (weights ignored in perceptual mode)" : "",
					(uint32_t)bc7ctx.m_bc7e_params.m_opaque_settings.m_exact_opaque_alpha,
					using_bc7e ? " (active)" : " (inactive)");
			}
		}

		tex.m_format = fmt;
		tex.m_width = base_width;
		tex.m_height = base_height;
		tex.m_levels = total_levels;
		tex.m_layers = total_layers;
		tex.m_faces = total_faces;
		tex.m_srgb = srgb_label;
		tex.m_has_alpha = comp.get_any_source_image_has_alpha();
		tex.m_subresources.resize(total_subresources);

		tex.m_hdr = is_hdr_fmt;
		if (is_hdr_fmt)
		{
			tex.m_hdr_image_scale = comp.get_hdr_image_scale();
			tex.m_upconverted_ldr = comp.get_upconverted_any_ldr_images();
			tex.m_ldr_upconversion_nit_multiplier = comp.get_ldr_to_hdr_upconversion_nit_multiplier();
			tex.m_ldr_upconversion_srgb_to_linear = comp.get_params().m_ldr_hdr_upconversion_srgb_to_linear;
		}

		if (comp.get_params().m_status_output)
			printf("Writing %s (format \"%s\", %ux%u): %u subresource(s) [%u level(s), %u layer(s), %u face(s)]\n",
				pContainer_name, info.m_pToken, base_width, base_height, total_subresources, total_levels, total_layers, total_faces);

		for (uint32_t layer = 0; layer < total_layers; layer++)
		{
			for (uint32_t face = 0; face < total_faces; face++)
			{
				for (uint32_t level = 0; level < total_levels; level++)
				{
					const uint32_t map_index = (layer * total_faces + face) * total_levels + level;
					const int slice_index = slice_map[map_index];

					const basisu_backend_slice_desc& desc = descs[slice_index];

					if (comp.get_params().m_status_output)
						printf("%s: packing subresource %u/%u (layer %u, face %u, level %u): %ux%u\n",
							pContainer_name, map_index + 1, total_subresources, layer, face, level, desc.m_orig_width, desc.m_orig_height);

					// The containers derive each level's size from the base dimensions, so the slice must match exactly.
					if ((desc.m_orig_width != tex.get_level_width(level)) || (desc.m_orig_height != tex.get_level_height(level)))
					{
						error_msg = string_format("subresource (layer %u, face %u, level %u) is %ux%u, expected %ux%u (internal error)",
							layer, face, level, desc.m_orig_width, desc.m_orig_height, tex.get_level_width(level), tex.get_level_height(level));
						return false;
					}

					uint8_vec& out = tex.m_subresources[map_index];
					if (fmt == cDDSFmtBC6H)
						pack_slice_bc6h(out, slices_hdr[slice_index], desc.m_orig_width, desc.m_orig_height, bc6h_params, pJob_pool);
					else if (is_astc_hdr_rt)
					{
						if (!pack_slice_astc_hdr_4x4_rt(out, slices_hdr[slice_index], desc.m_orig_width, desc.m_orig_height, params, pJob_pool))
						{
							error_msg = "the real-time ASTC HDR 4x4 encoder failed (is it compiled in? BASISD_SUPPORT_UASTC_HDR and BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC)";
							return false;
						}
					}
					else if (is_hdr_fmt)
						pack_slice_hdr_uncompressed(out, slices_hdr[slice_index], desc.m_orig_width, desc.m_orig_height, fmt);
					else if (dds_output_format_is_pvrtc1(fmt))
						pack_slice_pvrtc1(out, slices[slice_index], desc.m_orig_width, desc.m_orig_height, fmt);
					else if (dds_output_format_is_etc(fmt))
					{
						if (!pack_slice_etc_rt(out, slices[slice_index], desc.m_orig_width, desc.m_orig_height, fmt, params, pJob_pool))
						{
							error_msg = "basisu_rt_encode_image(ETC/EAC) failed (is the real-time encoder compiled in? BASISD_SUPPORT_XUASTC)";
							return false;
						}
					}
					else if (is_astc_rt)
					{
						if (!pack_slice_astc_rt(out, slices[slice_index], desc.m_orig_width, desc.m_orig_height, params.m_astc_rt_bc7f_flags, pJob_pool))
						{
							error_msg = "basisu_rt_encode_image(ASTC 4x4) failed (invalid -astc_rt_bc7f_flags?)";
							return false;
						}
					}
					else
						pack_slice(out, slices[slice_index], desc.m_orig_width, desc.m_orig_height, fmt, bc7ctx, pJob_pool);

					if (debug)
						debug_printf("  subresource [layer %u, face %u, level %u]: %ux%u -> %u byte(s)\n",
							layer, face, level, desc.m_orig_width, desc.m_orig_height, out.size_u32());
				}
			}
		}

		return true;
	}

	bool write_dds_from_packed(uint8_vec& dds_data, const packed_texture& tex, std::string& error_msg)
	{
		error_msg.clear();
		dds_data.resize(0);

		if ((tex.m_format < 0) || (tex.m_format >= cDDSFmtTotal) || !tex.m_width || !tex.m_height || !tex.m_levels || !tex.m_layers ||
			((tex.m_faces != 1) && (tex.m_faces != 6)) || (tex.m_subresources.size() != (size_t)tex.m_layers * tex.m_faces * tex.m_levels))
		{
			error_msg = "invalid packed texture";
			return false;
		}

		const dds_format_info& info = g_dds_format_info[tex.m_format];
		if (!info.m_dxgi_unorm)
		{
			error_msg = std::string("format ") + info.m_pToken + " can't be written to DDS (use KTX1, KTX2 or .astc)";
			return false;
		}
		const uint32_t dxgi_format = (tex.m_srgb && info.m_dxgi_srgb) ? info.m_dxgi_srgb : info.m_dxgi_unorm;

		// The rearranged formats are whole 16-bit words per pixel.
		if (packed_format_needs_rearrange(tex.m_format, cPackedContainerDDS))
		{
			for (uint32_t i = 0; i < tex.m_subresources.size(); i++)
			{
				if (tex.m_subresources[i].size() & 1)
				{
					error_msg = string_format("%s subresource %u has an odd size (%zu bytes)", info.m_pToken, i, tex.m_subresources[i].size());
					return false;
				}
			}
		}

		// Header, then the subresources in DDS order (layer, face, mip) - the packed texture's own order.
		build_dx10_header(dds_data, tex.m_width, tex.m_height, tex.m_levels, tex.m_layers, tex.is_cubemap(), dxgi_format, info);

		// The payload, rearranged where DDS has no format for its layout (B5G6R5, R4G4B4A4; see rearrange_packed_uncompressed_for_container()).
		for (uint32_t i = 0; i < tex.m_subresources.size(); i++)
		{
			const size_t ofs = dds_data.size();
			dds_data.append(tex.m_subresources[i]);
			rearrange_packed_uncompressed_for_container(tex.m_format, cPackedContainerDDS, dds_data.data() + ofs, dds_data.size() - ofs);
		}

		return true;
	}

	static uint32_t read_le32(const uint8_vec& d, size_t ofs)
	{
		return (uint32_t)d[ofs] | ((uint32_t)d[ofs + 1] << 8) | ((uint32_t)d[ofs + 2] << 16) | ((uint32_t)d[ofs + 3] << 24);
	}

	static uint64_t read_le64(const uint8_vec& d, size_t ofs)
	{
		return (uint64_t)read_le32(d, ofs) | ((uint64_t)read_le32(d, ofs + 4) << 32);
	}

	bool pack_texture_from_comp_ktx2(packed_texture& tex, const basis_compressor& comp, const dds_export_params& params, std::string& error_msg)
	{
		error_msg.clear();
		tex = packed_texture();

		const dds_output_format fmt = params.m_format;
		if (!dds_output_format_is_astc(fmt))
		{
			error_msg = "pack_texture_from_comp_ktx2(): not an ASTC format";
			return false;
		}
		if ((int)comp.get_fmt_mode() != dds_output_format_to_astc_ldr_mode(fmt))
		{
			error_msg = string_format("the compressor ran in format mode %u, not the mode for %s (was the source %s?)", (uint32_t)comp.get_fmt_mode(), g_dds_format_info[fmt].m_pToken,
				dds_output_format_is_astc_hdr(fmt) ? "LDR-only" : "HDR");
			return false;
		}

		std::string params_err;
		if (!validate_dds_export_params(params, params_err))
		{
			error_msg = params_err;
			return false;
		}

		const uint8_vec& d = comp.get_output_ktx2_file();
		static const uint8_t s_ktx2_id[12] = { 0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A };
		if ((d.size() < 80) || (memcmp(d.data(), s_ktx2_id, sizeof(s_ktx2_id)) != 0))
		{
			error_msg = "the compressor produced no KTX2 data (m_create_ktx2_file must be set and process() must succeed)";
			return false;
		}

		const uint32_t vk = read_le32(d, 12), width = read_le32(d, 20), height = read_le32(d, 24), depth = read_le32(d, 28);
		const uint32_t layer_count = read_le32(d, 32), faces = read_le32(d, 36), levels = read_le32(d, 40), scheme = read_le32(d, 44);

		// Our ASTC LDR formats are in Vulkan order: VK_FORMAT_ASTC_<WxH>_UNORM_BLOCK = 157 + 2 * index, SRGB = UNORM + 1. ASTC HDR:
		// VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK 1000066000, VK_FORMAT_ASTC_6x6_SFLOAT_BLOCK 1000066004.
		const bool hdr = dds_output_format_is_astc_hdr(fmt);
		const uint32_t vk_unorm = hdr ? ((fmt == cDDSFmtASTC_HDR_4x4) ? 1000066000u : 1000066004u) : (157 + 2 * (uint32_t)(fmt - cDDSFmtASTC_4x4));
		const bool vk_ok = hdr ? (vk == vk_unorm) : ((vk == vk_unorm) || (vk == vk_unorm + 1));
		if (!vk_ok || depth || scheme || !width || !height || !levels || ((faces != 1) && (faces != 6)) ||
			(d.size() < 80 + (size_t)levels * 24))
		{
			error_msg = string_format("unexpected compressor KTX2 output (vkFormat %u, scheme %u, %ux%u, %u level(s), %u face(s)); expected uncompressed ASTC %s",
				vk, scheme, width, height, levels, faces, g_dds_format_info[fmt].m_pToken);
			return false;
		}

		const uint32_t layers = maximum<uint32_t>(1, layer_count);
		const dds_format_info& info = g_dds_format_info[fmt];

		// Keep the compressor's DeblockFilterID key (written when its ASTC LDR encoder encoded for a deblocking filter), raw value bytes.
		tex.m_deblock_filter_id.clear();
		{
			const uint32_t kvd_ofs = read_le32(d, 56), kvd_len = read_le32(d, 60);
			if (kvd_len && ((uint64_t)kvd_ofs + kvd_len <= d.size()))
			{
				uint32_t pos = kvd_ofs;
				while (pos + 4 <= kvd_ofs + kvd_len)
				{
					const uint32_t n = read_le32(d, pos);
					if ((uint64_t)pos + 4 + n > (uint64_t)kvd_ofs + kvd_len)
						break;
					const char* pKey = (const char*)&d[pos + 4];
					const size_t key_len = strnlen(pKey, n);
					if ((key_len < n) && (strcmp(pKey, BASISU_DEBLOCK_FILTER_ID_NAME) == 0))
						tex.m_deblock_filter_id.append(&d[pos + 4 + key_len + 1], n - (uint32_t)key_len - 1);
					pos += 4 + n;
					pos = (pos + 3) & ~3u;
				}
			}
		}

		tex.m_format = fmt;
		tex.m_width = width;
		tex.m_height = height;
		tex.m_levels = levels;
		tex.m_layers = layers;
		tex.m_faces = faces;
		tex.m_has_alpha = comp.get_any_source_image_has_alpha();
		tex.m_subresources.resize((size_t)layers * faces * levels);

		for (uint32_t level = 0; level < levels; level++)
		{
			const uint64_t ofs = read_le64(d, 80 + level * 24), len = read_le64(d, 80 + level * 24 + 8);
			const uint32_t lw = tex.get_level_width(level), lh = tex.get_level_height(level);
			const uint64_t image_size = (uint64_t)((lw + info.m_block_w - 1) / info.m_block_w) * ((lh + info.m_block_h - 1) / info.m_block_h) * 16;
			if ((ofs + len > d.size()) || (len != image_size * layers * faces))
			{
				error_msg = string_format("compressor KTX2 level %u has %llu bytes, expected %llu", level, (unsigned long long)len, (unsigned long long)(image_size * layers * faces));
				return false;
			}

			// Each level holds its layers, then faces, in order.
			for (uint32_t layer = 0; layer < layers; layer++)
				for (uint32_t face = 0; face < faces; face++)
				{
					const size_t src = (size_t)ofs + (size_t)(layer * faces + face) * (size_t)image_size;
					tex.m_subresources[tex.get_index(layer, face, level)].append(d.data() + src, (size_t)image_size);
				}
		}

		// Header label: the compressor encoded with the decode profile of the source-data setting (m_ktx2_and_basis_srgb_transfer_function);
		// the hint can relabel it (the caller warns about a mismatch).
		const bool comp_srgb = comp.get_params().m_ktx2_and_basis_srgb_transfer_function;
		tex.m_srgb = (params.m_srgb_hint == cDDSSRGBHint_FollowComp) ? comp_srgb : (params.m_srgb_hint == cDDSSRGBHint_SRGB);
		if (hdr)
		{
			// HDR data is always linear; record the compressor's HDR metadata for containers that can store it.
			tex.m_srgb = false;
			tex.m_hdr = true;
			tex.m_hdr_image_scale = comp.get_hdr_image_scale();
			tex.m_upconverted_ldr = comp.get_upconverted_any_ldr_images();
			tex.m_ldr_upconversion_nit_multiplier = comp.get_ldr_to_hdr_upconversion_nit_multiplier();
			tex.m_ldr_upconversion_srgb_to_linear = comp.get_params().m_ldr_hdr_upconversion_srgb_to_linear;
			tex.m_rec2020 = (fmt == cDDSFmtASTC_HDR_6x6) && comp.get_params().m_astc_hdr_6x6_options.m_rec2020_bt2100_color_gamut;
		}

		if (comp.get_params().m_debug)
			debug_printf("pack: %s from the compressor's KTX2 (vkFormat %u%s): %ux%u, %u level(s), %u layer(s), %u face(s); label %s\n",
				info.m_pToken, vk, hdr ? "" : ((vk & 1) ? ", UNORM decode profile" : ", sRGB decode profile"), width, height, levels, layers, faces,
				hdr ? "linear (HDR)" : (tex.m_srgb ? "sRGB" : "UNORM"));

		return true;
	}

	bool build_dds(uint8_vec& dds_data, const basis_compressor& comp, const dds_export_params& params,
		std::string& error_msg,
		uint32_t* pOut_width, uint32_t* pOut_height,
		uint32_t* pOut_levels, uint32_t* pOut_layers, uint32_t* pOut_faces)
	{
		dds_data.resize(0);

		// Reject the non-DDS formats (ASTC, ETC/EAC) before any packing work.
		if (!dds_output_format_is_dds_writable(params.m_format))
		{
			error_msg = std::string("format ") + get_dds_output_format_string(params.m_format) + " can't be written to DDS (use basisu_pack: KTX1, KTX2 or .astc)";
			return false;
		}

		packed_texture tex;
		if (!pack_texture(tex, comp, params, error_msg, "DDS"))
			return false;

		if (!write_dds_from_packed(dds_data, tex, error_msg))
			return false;

		if (pOut_width) *pOut_width = tex.m_width;
		if (pOut_height) *pOut_height = tex.m_height;
		if (pOut_levels) *pOut_levels = tex.m_levels;
		if (pOut_layers) *pOut_layers = tex.m_layers;
		if (pOut_faces) *pOut_faces = tex.m_faces;

		return true;
	}

} // namespace basisu
