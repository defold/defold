// basisu_tex_unpack.h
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
// basisu_unpack's library: decodes the texel data of standard GPU texture formats (block compressed and uncompressed) into memory,
// and writes decoded images as PNG (8 or 16 bit), EXR or QOI files. Nothing here knows about the command line, files on disk (other than the
// save helpers) or containers: a container reader (basisu_tex_unpack_readers.cpp) finds a subresource's bytes and its format, and
// unpack_image_data() decodes them.
//
// Conventions (the GPU/D3D ones, same as the transcoder): channels a format doesn't store decode to 0 and alpha to its maximum (255,
// 65535 or 1.0); luminance replicates to R, G and B; an alpha-only format decodes to (0, 0, 0, A). Signed (SNORM) data stays signed in
// memory, in [-1, 1]. Corrupt block data never asserts: invalid blocks decode to a defined color (see unpack_image_data()) and are
// counted.
#pragma once

#include <string>
#include <functional>
#include "basisu_enc.h"

namespace basisu
{
	// ---- Stored formats ---------------------------------------------------------------------------------------------------------------------------

	// Every stored texel format the library decodes. Container readers map their codes (DXGI, D3DFMT/FourCC, GL, vkFormat) to one of these;
	// cUncompressed is any uncompressed layout, described by an uncompressed_layout (below).
	enum class unpack_format : uint32_t
	{
		cInvalid,

		cBC1,				// BC1 with 3-color punch-through alpha: index 3 of a 3-color block is transparent black (DDS, KTX2 vk 133/134)
		cBC1_RGB,			// BC1 without alpha (KTX1 RGB enums, KTX2 vk 131/132): index 3 of a 3-color block is opaque black, as the transcoder decodes it
		cBC2,
		cBC3,
		cBC4,
		cBC4_SNORM,
		cBC5,
		cBC5_SNORM,
		cBC6H_UF16,
		cBC6H_SF16,
		cBC7,

		cETC1,				// decoded as ETC2 RGB (identical for every valid ETC1 block, and never fails)
		cETC2_RGB,
		cETC2_RGB_A1,		// RGB8_PUNCHTHROUGH_ALPHA1_ETC2
		cETC2_RGBA,
		cEAC_R11,			// unsigned, full 11-bit precision (cUNorm16)
		cEAC_R11_SNORM,
		cEAC_RG11,
		cEAC_RG11_SNORM,

		// ASTC, the 14 2D block sizes. Each is LDR or HDR depending on unpack_decode_options::m_astc_hdr.
		cASTC_4x4, cASTC_5x4, cASTC_5x5, cASTC_6x5, cASTC_6x6, cASTC_8x5, cASTC_8x6, cASTC_8x8,
		cASTC_10x5, cASTC_10x6, cASTC_10x8, cASTC_10x10, cASTC_12x10, cASTC_12x12,

		cPVRTC1_4_RGB,		// 4bpp; the block grid is at least 2x2 blocks and must be a power of 2 in each dimension
		cPVRTC1_4_RGBA,
		cPVRTC1_2_RGB,		// 2bpp: 8x4-texel words, the grid at least 2x2 words and a power of 2 in each dimension; RGB decodes alpha 255
		cPVRTC1_2_RGBA,
		cPVRTC2_4_RGBA,		// only the subset basisu's transcoder writes (other blocks are invalid)
		cATC_RGB,
		cATC_RGBA_EXPLICIT,	// 4-bit explicit alpha (as BC2) + ATC color
		cATC_RGBA_INTERP,	// BC4-style interpolated alpha + ATC color
		cFXT1_RGB,			// 8x4 blocks; only the subset basisu's transcoder writes (other blocks are invalid)
		cUASTC_4x4,			// basisu's UASTC LDR 4x4 blocks (KTX1 placeholder enum 0x94CC)

		cUncompressed,		// described by an uncompressed_layout

		cTotal
	};

	// What a format stores, which drives the output channels (gray, gray+alpha, RGB, RGBA).
	enum class channel_set : uint8_t { cR, cRG, cRGB, cRGBA, cA, cL, cLA };

	// How stored values map to numbers.
	enum class numeric_kind : uint8_t
	{
		cUNorm,			// v / (2^n - 1)
		cSNorm,			// max(-1, v / (2^(n-1) - 1)), two's complement v
		cUFloat,		// unsigned small floats: 11 and 10-bit (5-bit exponent, no sign), BC6H UF16
		cSFloat,		// IEEE half (16-bit) and float (32-bit)
		cSharedExp		// RGB9E5
	};

	// The precision of decoded data, and so which unpacked_image member holds it.
	enum class unpacked_kind : uint8_t
	{
		cLDR8,			// RGBA8: 8-bit UNORM sources and every LDR block format
		cUNorm16,		// RGBA16: UNORM sources with more than 8 bits per channel (16-bit, 10-bit, EAC 11-bit)
		cFloat			// RGBA float: half, float, small floats, RGB9E5, BC6H, ASTC HDR and every SNORM source
	};

	struct unpack_format_info
	{
		unpack_format m_format;
		const char* m_pName;			// e.g. "BC7", "EAC R11 SNORM", "ASTC 6x6"
		uint32_t m_block_width;			// 1x1 for cUncompressed
		uint32_t m_block_height;
		uint32_t m_bytes_per_block;		// 0 for cUncompressed (see uncompressed_layout::m_bytes_per_pixel)
		uint32_t m_min_blocks;			// minimum blocks per dimension: 2 for PVRTC1, else 1
		channel_set m_channels;
		numeric_kind m_kind;
		unpacked_kind m_unpacked_kind;	// ASTC: the LDR kind (an HDR decode gives cFloat)
		uint8_t m_channel_bits;			// precision of each stored channel: 8 for the LDR block formats, 11 for EAC, 16 for BC6H
		bool m_can_store_alpha;
		bool m_hdr;						// BC6H (ASTC: decided per decode)
		bool m_signed;					// may decode to negative values (SNORM, BC6H SF16)
		bool m_astc;
	};

	// Static info for fmt; fmt must be a valid enum value below cTotal (cInvalid returns a zeroed "invalid" row).
	const unpack_format_info& get_unpack_format_info(unpack_format fmt);
	inline const char* get_unpack_format_name(unpack_format fmt) { return get_unpack_format_info(fmt).m_pName; }

	// The ASTC format with this block size, or cInvalid.
	unpack_format get_astc_unpack_format(uint32_t block_width, uint32_t block_height);

	inline bool unpack_format_is_astc(unpack_format fmt) { return (fmt >= unpack_format::cASTC_4x4) && (fmt <= unpack_format::cASTC_12x12); }

	// ---- Uncompressed layouts -------------------------------------------------------------------------------------------------------------------

	// Every uncompressed layout any reader accepts: one row each in a static table. Names follow memory order for byte-per-component
	// layouts (R8G8B8A8 = bytes R, G, B, A) and say "PACKnn" with the bit positions for packed words (high bits first, as Vulkan names
	// them). The GL packed types map to the matching PACK row (e.g. GL_RGB + GL_UNSIGNED_SHORT_5_6_5 = R5G6B5_PACK16).
	enum class uncompressed_format : uint32_t
	{
		// 8-bit UNORM, one byte per component
		cR8_UNORM, cR8G8_UNORM, cR8G8B8_UNORM, cB8G8R8_UNORM, cR8G8B8A8_UNORM, cB8G8R8A8_UNORM, cR8G8B8X8_UNORM, cB8G8R8X8_UNORM,
		cA8_UNORM, cL8_UNORM, cL8A8_UNORM,
		// 8-bit SNORM
		cR8_SNORM, cR8G8_SNORM, cR8G8B8_SNORM, cB8G8R8_SNORM, cR8G8B8A8_SNORM, cB8G8R8A8_SNORM,
		// 16-bit UNORM / SNORM
		cR16_UNORM, cR16G16_UNORM, cR16G16B16_UNORM, cR16G16B16A16_UNORM, cA16_UNORM, cL16_UNORM, cL16A16_UNORM,
		cR16_SNORM, cR16G16_SNORM, cR16G16B16_SNORM, cR16G16B16A16_SNORM,
		// IEEE half and float
		cR16_SFLOAT, cR16G16_SFLOAT, cR16G16B16_SFLOAT, cR16G16B16A16_SFLOAT,
		cR32_SFLOAT, cR32G32_SFLOAT, cR32G32B32_SFLOAT, cR32G32B32A32_SFLOAT,
		// Packed 8-bit
		cR3G3B2_PACK8,			// GL_UNSIGNED_BYTE_3_3_2: R 7..5, G 4..2, B 1..0
		cB2G3R3_PACK8,			// GL_UNSIGNED_BYTE_2_3_3_REV: B 7..6, G 5..3, R 2..0
		// Packed 16-bit
		cR5G6B5_PACK16,			// R 15..11, G 10..5, B 4..0: DXGI B5G6R5, D3DFMT R5G6B5, GL RGB 5_6_5, Vulkan R5G6B5
		cB5G6R5_PACK16,			// B 15..11, G 10..5, R 4..0: GL RGB 5_6_5_REV, Vulkan B5G6R5
		cR4G4B4A4_PACK16,		// GL RGBA 4_4_4_4, Vulkan R4G4B4A4
		cB4G4R4A4_PACK16,		// GL BGRA 4_4_4_4, Vulkan B4G4R4A4
		cA4B4G4R4_PACK16,		// A 15..12, B 11..8, G 7..4, R 3..0: GL RGBA 4_4_4_4_REV
		cA4R4G4B4_PACK16,		// A 15..12, R 11..8, G 7..4, B 3..0: DXGI B4G4R4A4, D3DFMT A4R4G4B4, GL BGRA 4_4_4_4_REV
		cX4R4G4B4_PACK16,		// D3DFMT X4R4G4B4 (bits 15..12 ignored)
		cR5G5B5A1_PACK16,		// R 15..11, G 10..6, B 5..1, A 0: GL RGBA 5_5_5_1, Vulkan R5G5B5A1
		cB5G5R5A1_PACK16,		// GL BGRA 5_5_5_1, Vulkan B5G5R5A1
		cA1B5G5R5_PACK16,		// A 15, B 14..10, G 9..5, R 4..0: GL RGBA 1_5_5_5_REV
		cA1R5G5B5_PACK16,		// A 15, R 14..10, G 9..5, B 4..0: DXGI B5G5R5A1, D3DFMT A1R5G5B5, GL BGRA 1_5_5_5_REV, Vulkan A1R5G5B5
		cX1R5G5B5_PACK16,		// D3DFMT X1R5G5B5 (bit 15 ignored)
		// Packed 32-bit
		cR8G8B8A8_PACK32,		// R 31..24 ... A 7..0: GL RGBA 8_8_8_8
		cB8G8R8A8_PACK32,		// GL BGRA 8_8_8_8
		cA8B8G8R8_PACK32,		// A 31..24, B, G, R 7..0: GL RGBA 8_8_8_8_REV (= bytes R,G,B,A in a little-endian word)
		cA8R8G8B8_PACK32,		// GL BGRA 8_8_8_8_REV (= bytes B,G,R,A in a little-endian word)
		cA2B10G10R10_PACK32,	// A 31..30, B 29..20, G 19..10, R 9..0: DXGI R10G10B10A2, D3DFMT A2B10G10R10, GL RGBA 2_10_10_10_REV, Vulkan A2B10G10R10
		cA2R10G10B10_PACK32,	// GL BGRA 2_10_10_10_REV, D3DFMT A2R10G10B10, Vulkan A2R10G10B10
		cR10G10B10A2_PACK32,	// R 31..22, G 21..12, B 11..2, A 1..0: GL RGBA 10_10_10_2
		cB10G10R10A2_PACK32,	// GL BGRA 10_10_10_2
		cB10G11R11_UFLOAT_PACK32,	// B 31..22, G 21..11, R 10..0: DXGI R11G11B10_FLOAT, GL R11F_G11F_B10F, Vulkan B10G11R11
		cE5B9G9R9_UFLOAT_PACK32,	// E 31..27, B 26..18, G 17..9, R 8..0: DXGI R9G9B9E5, GL RGB9_E5, Vulkan E5B9G9R9

		// Added in U2b (found in the owner's dds_files corpus: KTX1 GL_BGR(A) / GL_ALPHA / GL_LUMINANCE(_ALPHA) with 16-bit, half and float types,
		// and PVR v3 channel layouts of the same; appended so the earlier values stay stable)
		cB16G16R16_UNORM, cB16G16R16A16_UNORM, cB16G16R16_SNORM, cB16G16R16A16_SNORM, cB16G16R16_SFLOAT, cB16G16R16A16_SFLOAT,
		cB32G32R32_SFLOAT, cB32G32R32A32_SFLOAT,
		cA16_SFLOAT, cL16_SFLOAT, cL16A16_SFLOAT, cA32_SFLOAT, cL32_SFLOAT, cL32A32_SFLOAT,
		cA8B8G8R8_BYTES,			// bytes A, B, G, R (PVR "abgr" 8,8,8,8); not cA8B8G8R8_PACK32, which is a packed word (bytes R, G, B, A)
		cR11G11B10_UFLOAT_PACK32,	// R 31..21, G 20..10, B 9..0 (PVR "rgb" 11,11,10: the first channel in the high bits)

		cTotal
	};

	// A field's channel; cX is padding (ignored).
	enum class layout_channel : uint8_t { cR, cG, cB, cA, cL, cX };

	struct uncompressed_field
	{
		layout_channel m_channel;
		uint8_t m_bit_offset;			// packed: bit position in the word (LSB = 0); not packed: bit offset of the component in the pixel (a multiple of 8)
		uint8_t m_bits;					// not packed: 8, 16 or 32
	};

	struct uncompressed_layout
	{
		uncompressed_format m_format;
		const char* m_pName;
		uint32_t m_bytes_per_pixel;		// 1..16
		uint32_t m_num_fields;			// 1..4
		uncompressed_field m_fields[4];
		numeric_kind m_kind;			// one kind per layout
		bool m_packed;					// true: the fields are inside one little-endian word of m_bytes_per_pixel (<= 4) bytes;
										// false: one little-endian component per field, at m_bit_offset / 8
		uint32_t m_swap_size;			// big-endian data (KTX1 files with the opposite endianness): the byte swap unit, i.e. glTypeSize, or the
										// packed word size. 0 or 1 = no swap. The table rows have 0; a reader copies the row and sets it.
	};

	// The table row for fmt (which must be below cTotal).
	const uncompressed_layout& get_uncompressed_layout(uncompressed_format fmt);

	// Checks a layout's internal consistency (the table rows all pass; a reader's modified copy must too).
	bool is_valid_uncompressed_layout(const uncompressed_layout& layout);

	// What a layout decodes to: its channel set, whether it stores alpha, the unpacked kind and per-channel (R, G, B, A) precision.
	struct uncompressed_layout_props
	{
		channel_set m_channels;
		bool m_alpha;
		unpacked_kind m_kind;
		uint8_t m_channel_bits[4];
		bool m_float32;					// float32 or 16-bit SNORM data, which a half float can't hold exactly
		bool m_signed;					// SNORM or IEEE float
		bool m_hdr;						// float kinds (values may exceed 1)
	};
	uncompressed_layout_props get_uncompressed_layout_props(const uncompressed_layout& layout);

	// ---- Decoded images ----------------------------------------------------------------------------------------------------------------------------

	// One decoded image (a mip level of one face of one layer), its exact size (block padding cropped). Only the member matching m_kind is
	// allocated: m_ldr (RGBA8), m_u16 (RGBA16, 4 values per pixel, row-major, no padding) or m_float (RGBA float).
	struct unpacked_image
	{
		unpacked_kind m_kind = unpacked_kind::cLDR8;
		uint32_t m_width = 0, m_height = 0;

		image m_ldr;
		basisu::vector<uint16_t> m_u16;
		imagef m_float;

		channel_set m_channels = channel_set::cRGBA;	// what the source stores
		bool m_alpha_stored = false;			// the source format can store alpha (Basis families: the file's alpha flag; ASTC LDR and HDR: yes).
												// A label only: the decode keeps the decoder's alpha either way, and the default output writes it when
												// it isn't opaque
		bool m_snorm = false;					// SNORM source: values in [-1, 1] (output per unpack_save_options::m_signed_out)
		bool m_signed_hdr = false;				// BC6H SF16 source: signed by declaration, values may be outside [-1, 1] (plan section 34: output per
												// m_signed_out too; mapped to 8/16 bits after clamping to [-1, 1])
		bool m_hdr = false;						// HDR/float source: values may be outside [0, 1]
		bool m_float32 = false;					// EXR output should store float32 (float32 and 16-bit SNORM sources)
		uint8_t m_channel_bits[4] = { 8, 8, 8, 8 };	// source precision per channel (R, G, B, A): picks 8 or 16-bit PNG, and makes the 8-bit view of
													// cUNorm16 data exact for 10 and 11-bit sources (see unpack_save_options::m_png_bits)
		uint32_t m_num_invalid_blocks = 0;		// blocks decoded with the invalid-block policy (see unpack_image_data())

		void clear();

		// Allocates the member for kind, every pixel (0, 0, 0, max), after clearing the metadata. Returns false (image cleared) if the allocation
		// fails or the size doesn't fit in memory (size_t: matters on 32-bit builds).
		bool alloc(unpacked_kind kind, uint32_t width, uint32_t height);

		// Bytes per pixel in memory for a kind (4, 8 or 16).
		static uint32_t get_bytes_per_pixel(unpacked_kind kind) { return (kind == unpacked_kind::cLDR8) ? 4 : ((kind == unpacked_kind::cUNorm16) ? 8 : 16); }

		uint16_t* get_u16_ptr(uint32_t x, uint32_t y) { return &m_u16[((size_t)y * m_width + x) * 4]; }
		const uint16_t* get_u16_ptr(uint32_t x, uint32_t y) const { return &m_u16[((size_t)y * m_width + x) * 4]; }

		// The pixel as float: cLDR8 v/255, cUNorm16 v/65535, cFloat as stored.
		vec4F get_pixel_float(uint32_t x, uint32_t y) const;

		// Signed by declaration (plan sections 12 and 34): SNORM formats and BC6H SF16. unpack_save_options::m_signed_out decides their output.
		bool is_declared_signed() const { return m_snorm || m_signed_hdr; }
	};

	// ---- Decoding ---------------------------------------------------------------------------------------------------------------------------------

	struct unpack_decode_options
	{
		bool m_astc_srgb = false;			// ASTC LDR decode profile: true = sRGB8 (decode_unorm8 sRGB), false = linear (LDR8). Ignored for HDR
		int m_astc_hdr = -1;				// ASTC: 1 = HDR profile (cFloat, RGB: HDR has no alpha by design), 0 = LDR profile (cLDR8; HDR blocks
											// are invalid), -1 = HDR when any block of this image is an HDR block. -1 is for single-image callers: a
											// texture's mips/faces must agree, so a texture reader scans every image (scan_astc_blocks()) and passes 0 or 1
		uint64_t m_max_decoded_bytes = 4ull << 30;	// fail cleanly before allocating a decoded image larger than this
	};

	// Decodes one image of width x height pixels of format fmt from pData/data_size into img.
	//  pLayout: the layout for cUncompressed (ignored otherwise). UNORM fields of up to 8 bits expand to 8 bits by bit replication (5 bits:
	//  (v << 3) | (v >> 2)), exactly as basisu's other decoders (dds_transcoder, basisu_pack's -unpack_png) do; wider ones (10, 11, 16-bit)
	//  are stored as round(v * 65535 / (2^n - 1)) in cUNorm16. SNORM is max(-1, v / (2^(n-1) - 1)), one correctly rounded division.
	//  row_pitch: bytes from one row of pixels (uncompressed) or of blocks (block formats) to the next; 0 = tight. PVRTC1 must be tight.
	//  data_size: may be larger than needed (the rest is ignored: trailing data is the caller's business); smaller fails.
	// Invalid-block policy (decode, count in img.m_num_invalid_blocks, succeed): BC7 reserved mode -> transparent black and BC6H reserved
	// mode -> 0, as D3D and the transcoder decode them; an ASTC block the decoder fails (invalid, or in the LDR profile an HDR block: any HDR
	// endpoint mode or an HDR void-extent) -> the ASTC error color, magenta, for the whole block; PVRTC2 / FXT1 / UASTC blocks the existing decoders don't support
	// -> magenta. Each ASTC block is decoded exactly once, by unpack_block() / unpack_block_hdr() (basisu_gpu_texture.h: one decoder, chosen by
	// BASISU_USE_GOOGLE_ASTC_DECODER), and its false return is what counts it invalid.
	// Returns false with error_msg on: too little data, a size the decoder can't handle, a decoded image over m_max_decoded_bytes or an
	// allocation failure. Caller errors (an invalid fmt, cUncompressed without a valid layout, null pData) also assert: validate a format or
	// layout that comes from file data with validate_unpack_input() first.
	bool unpack_image_data(unpack_format fmt, const uncompressed_layout* pLayout, const void* pData, size_t data_size,
		uint32_t width, uint32_t height, uint32_t row_pitch, const unpack_decode_options& opts, unpacked_image& img, std::string& error_msg);

	// Bytes a tightly packed image needs (block formats: whole blocks, PVRTC1 at least 2x2 blocks). 0 for invalid input. 64-bit: no overflow.
	uint64_t get_unpack_image_size(unpack_format fmt, const uncompressed_layout* pLayout, uint32_t width, uint32_t height);

	// Scans ASTC blocks (16 bytes each): counts the valid HDR blocks (an HDR endpoint mode or an HDR void-extent) and the invalid ones, as
	// classified by get_astc_block_kind() (basisu_gpu_texture.h: the same decoder unpack_block() / unpack_block_hdr() use). For the LDR-vs-HDR
	// decision on containers that don't record it (KTX1, .astc) and the route choice (texture_unpacker); never produces texels. An invalid block
	// size asserts (check a file's with is_valid_astc_block_size() from basisu.h first).
	struct astc_scan_result
	{
		uint64_t m_num_blocks = 0;
		uint64_t m_num_hdr = 0;
		uint64_t m_num_invalid = 0;
	};
	void scan_astc_blocks(const void* pBlocks, size_t num_blocks, uint32_t block_width, uint32_t block_height, astc_scan_result& result);

	// ---- Validating file-derived input --------------------------------------------------------------------------------------------------------------

	// unpack_image_data() and scan_astc_blocks() treat an invalid format, layout or ASTC block size as a caller error (they assert). A reader
	// whose format, layout (e.g. a KTX1 glTypeSize as m_swap_size) or block size comes from file data checks it first with these, which never
	// assert. True when width x height of fmt (with pLayout for cUncompressed) can be passed to unpack_image_data(); else false with a message.
	bool validate_unpack_input(unpack_format fmt, const uncompressed_layout* pLayout, uint32_t width, uint32_t height, std::string& error_msg);

	// ASTC block sizes from a file: basisu::is_valid_astc_block_size() (transcoder/basisu.h) is true for exactly the 14 2D sizes that
	// scan_astc_blocks() and get_astc_unpack_format() accept.

	// ---- Writers (basisu_tex_unpack_writers.cpp) --------------------------------------------------------------------------------------------------

	// Writes a PNG file image to png_data via fpng2: 8 or 16 bits per sample; 1 (gray), 2 (gray + alpha), 3 (RGB) or 4 (RGBA) channels. pSamples
	// holds width * height * num_chans interleaved samples, row-major with no padding: uint8_t for 8 bits, native uint16_t for 16 bits. Never a
	// gAMA chunk. srgb_chunk: an sRGB chunk (rendering intent 0, perceptual) right after IHDR, for sRGB-labeled data (plan sections 22 and 24).
	// Requires basisu_encoder_init() and BASISU_SUPPORT_FPNG=1. Returns false with error_msg on bad parameters or uninitialized encoder (which also
	// assert), oversized dimensions, or an encode failure.
	bool write_png_to_memory(uint8_vec& png_data, const void* pSamples, uint32_t width, uint32_t height, uint32_t num_chans, uint32_t bit_depth,
		std::string& error_msg, bool srgb_chunk = false);
	bool write_png_file(const std::string& filename, const void* pSamples, uint32_t width, uint32_t height, uint32_t num_chans, uint32_t bit_depth,
		std::string& error_msg, bool srgb_chunk = false);

	// Writes a QOI file image to qoi_data with the in-repo QOI encoder (qoi_encode()): 3 (RGB) or 4 (RGBA) channels of 8-bit samples, width *
	// height * num_chans interleaved, no padding. colorspace: the header byte (0 = QOI_SRGB, 1 = QOI_LINEAR). Returns false with error_msg on bad
	// parameters (which also assert), an image too large for QOI (the encoder's 400 million pixel limit, or an encoded size that doesn't fit an
	// int) or an encoder failure.
	bool write_qoi_to_memory(uint8_vec& qoi_data, const void* pSamples, uint32_t width, uint32_t height, uint32_t num_chans, uint32_t colorspace,
		std::string& error_msg);

	// Output type for unsigned data (UNORM, float, HDR).
	enum class unpack_output_type { cAuto, cPNG, cEXR, cQOI };

	// Output for data signed by declaration (SNORM formats and BC6H SF16; plan sections 12 and 34, the CLI's -signed_out), chosen independently of
	// m_type, which never applies to it.
	enum class unpack_signed_out
	{
		cEXR,		// the true signed values (float32 for 16-bit SNORM, else half, unless m_exr_float says otherwise)
		cPNG8,		// 8-bit PNG mapped with m_signed_png
		cPNG16,		// 16-bit PNG mapped with m_signed_png
		cQOI		// 8-bit QOI (RGB or RGBA) mapped with m_signed_png
	};

	// How signed (SNORM) data is mapped to PNG samples (computed in double, rounding half up; max = 255 or 65535).
	enum class unpack_signed_png
	{
		cBias,		// round(clamp(x * 0.5 + 0.5, 0, 1) * max): the CLI's mapping (BC6H SF16 values are clamped to [-1, 1] first)
		cClamp		// round(clamp(x, 0, 1) * max): negatives to 0 (API only)
	};

	struct unpack_save_options
	{
		unpack_output_type m_type = unpack_output_type::cAuto;		// unsigned data; auto: PNG for cLDR8 and cUNorm16, EXR for cFloat
		unpack_signed_out m_signed_out = unpack_signed_out::cEXR;	// SNORM data (unpacked_image::m_snorm)
		int m_alpha = -1;					// -1: write alpha when some decoded alpha isn't the maximum (255, 65535 or exactly 1.0), whatever the
											// format or file says about alpha; 0: never; 1: always (the decoded alpha, HDR too)
		bool m_split_alpha = false;			// write color and alpha as two outputs, "_rgb" and "_a" (the "_a" one only when there is alpha to write:
											// the format stores it, the decoded alpha isn't opaque, or m_alpha is 1). With m_alpha 0 there is no
											// alpha output and no "_rgb" suffix.
		bool m_split_alpha_file = false;	// with m_split_alpha (and m_alpha not 0): make the "_a" output even when this image has no alpha to write,
											// because another image of the same file has (unpacked_image_has_alpha_to_write()). Callers writing a
											// whole file set it on every image when any image has alpha to write, so every image gives both or none.
		uint32_t m_png_bits = 0;			// unsigned data: 0 = 16-bit for sources with more than 8 bits per channel, else 8; 8 or 16 to force. 16-bit
											// data to 8 bits: a channel with n < 16 source bits goes back to its n-bit value v first, then
											// round(v * 255 / (2^n - 1)) (for EAC 11-bit that's basisu's (v * 255 + 1023) / 2047 exactly); 16-bit
											// channels round(v * 255 / 65535). SNORM data takes its bits from m_signed_out.
		unpack_signed_png m_signed_png = unpack_signed_png::cBias;
		int m_exr_float = -1;				// -1: float32 when the source needs it (unpacked_image::m_float32), else half; 0: half; 1: float32
		char m_swizzle[4] = { 'r', 'g', 'b', 'a' };	// output channel i = source channel m_swizzle[i]: one of r g b a 0 1
		bool m_y_flip = false;				// flip the output vertically
		bool m_x_flip = false;				// flip the output horizontally

		// Colorspace tagging (plan sections 22-24). m_colorspace_hint is the file's label (-1 unknown, 0 linear, 1 sRGB); m_colorspace_override
		// (-1 none, 0 linear, 1 sRGB) replaces it. With m_tag_colorspace: PNG gets an sRGB chunk for sRGB data (nothing for linear: never gAMA);
		// QOI's colorspace byte is QOI_SRGB (0) for sRGB and QOI_LINEAR (1) for linear data; EXR is linear by definition (nothing). Not tagged
		// even then: an unknown hint, SNORM data (written biased) and m_non_color data. Untagged QOI gets 0 (QOI's default, as save_qoi() writes).
		bool m_tag_colorspace = false;
		int m_colorspace_hint = -1;
		int m_colorspace_override = -1;
		bool m_non_color = false;
	};

	// What save_unpacked_image() / build_unpacked_outputs() did, for the caller's messages.
	struct unpack_save_result
	{
		basisu::vector<std::string> m_files;	// written files, in order (save_unpacked_image() only)
		bool m_exr = false;
		bool m_exr_float32 = false;
		uint32_t m_png_bits = 0;
		uint32_t m_num_chans = 0;				// channels of the main output (1-4)
		bool m_wrote_alpha = false;
		uint64_t m_alpha_non_opaque_texels = 0;	// the decoded alpha (channel 3) was written, main or split output: its texels that aren't the maximum
											// (255, 65535 or exactly 1.0). 0 when no alpha is written or it comes from another channel or a constant.
		bool m_signed_mapped = false;			// signed data (SNORM, BC6H SF16) written to PNG or QOI with m_signed_png
		uint64_t m_signed_clamped_texels = 0;	// BC6H SF16 to PNG/QOI: texels with a written channel outside [-1, 1] (clamped before mapping)
		float m_signed_min = 0.0f, m_signed_max = 0.0f;	// BC6H SF16 to PNG/QOI: the smallest and largest written channel values (NaN ignored)
		bool m_clamped = false;					// float (non-SNORM) data written to PNG or QOI: clamped to [0, 1]
		bool m_qoi = false;						// QOI output (8-bit)
		bool m_reduced_to_8bit = false;			// QOI: source channels with more than 8 bits were reduced to 8 (as m_png_bits 8 does)
		bool m_srgb_chunk = false;				// PNG: an sRGB chunk was written
		int m_qoi_colorspace = -1;				// QOI: the header's colorspace byte (0 or 1); -1 for other outputs
		bool m_tagged = false;					// m_tag_colorspace recorded a colorspace (an sRGB chunk, or a QOI byte from the hint)
	};

	// One output of build_unpacked_outputs(), in memory. PNG and QOI: the encoded file. EXR: the image write_exr() would write (write_exr() is
	// file-only), its channel count (1, 3 or 4) and sample type.
	struct unpack_output
	{
		std::string m_suffix;		// "", "_rgb" or "_a"
		bool m_exr = false;			// the file extension is ".exr" if true, ".qoi" if m_qoi, else ".png"
		bool m_qoi = false;
		uint8_vec m_data;			// PNG or QOI file bytes
		imagef m_exr_image;			// EXR: channels 0..m_exr_chans-1 hold the output channels (1 channel: channel 0)
		uint32_t m_exr_chans = 0;
		bool m_exr_float32 = false;
	};

	// The file extension of an output: ".png", ".exr" or ".qoi".
	inline const char* get_unpack_output_ext(const unpack_output& o) { return o.m_exr ? ".exr" : (o.m_qoi ? ".qoi" : ".png"); }

	// The output type the policy picks for img (cPNG, cEXR or cQOI; SNORM data follows m_signed_out).
	unpack_output_type resolve_unpack_output_type(const unpacked_image& img, const unpack_save_options& opts);

	// The output policy without disk I/O: builds the one or two outputs (main, or "_rgb" + "_a" with m_split_alpha) save_unpacked_image()
	// writes. Output channels: gray when the (swizzled) source is luminance or its RGB swizzle letters are all the same, gray + alpha, RGB or
	// RGBA; alpha per m_alpha. EXR is RGB or RGBA (R and RG data keep the GPU convention: the missing channels are 0) and the alpha output of
	// a split EXR is single channel. QOI is RGB or RGBA (gray expands to RGB; a split "_a" output is the alpha replicated to RGB), 8-bit: 16-bit
	// sources are reduced exactly as m_png_bits 8 does, float data is clamped to [0, 1]. cLDR8 data written as EXR is v/255 and cUNorm16 v/65535
	// (no transfer conversion). Returns false with
	// error_msg on failure; invalid options (a bad swizzle letter, m_png_bits not 0/8/16) and an empty image are caller errors and also assert.
	bool build_unpacked_outputs(const unpacked_image& img, const unpack_save_options& opts, basisu::vector<unpack_output>& outputs,
		unpack_save_result* pResult, std::string& error_msg);

	// True if img has alpha to write under opts' alpha policy (m_alpha, m_swizzle): with m_split_alpha it gets the "_a" output. m_alpha 1 always;
	// m_alpha 0 never; by default when the format can store alpha or the decoded output alpha isn't opaque somewhere. For deciding
	// m_split_alpha_file across a file's images. An invalid swizzle is a caller error (asserts, returns false).
	bool unpacked_image_has_alpha_to_write(const unpacked_image& img, const unpack_save_options& opts);

	// build_unpacked_outputs(), then writes "<base_path><suffix>.png", ".exr" or ".qoi" for each output (base_path has no extension).
	bool save_unpacked_image(const std::string& base_path, const unpacked_image& img, const unpack_save_options& opts, unpack_save_result* pResult,
		std::string& error_msg);

	// One metadata item (plan section 15): a stable dotted ASCII name, a type and a value.
	enum class metadata_type : uint8_t { cString, cFloat, cInteger };

	class metadata_list
	{
	public:
		void clear() { m_items.clear(); }
		void add_string(const char* pName, const std::string& value);
		void add_float(const char* pName, double value);
		void add_integer(const char* pName, int64_t value, bool hex = false);	// hex: printed in hex by format_value() (flags, codes, FourCCs)

		uint32_t get_count() const { return m_items.size_u32(); }
		const char* get_name(uint32_t index) const;				// nullptr (and a caller-error assert) for a bad index
		metadata_type get_type(uint32_t index) const;
		// The type must match get_type(index); a mismatch or a bad index is a caller error: BASISU_ASSERT_CALLER_ERROR, then false.
		bool get_string(uint32_t index, std::string& value) const;
		bool get_float(uint32_t index, double& value) const;
		bool get_integer(uint32_t index, int64_t& value) const;
		int find(const char* pName) const;						// index, or -1
		std::string format_value(uint32_t index) const;			// any item as printable text
		size_t get_memory_used() const;							// heap bytes held (approximate)

	private:
		struct item
		{
			std::string m_name;
			metadata_type m_type = metadata_type::cInteger;
			std::string m_string;
			double m_float = 0.0;
			int64_t m_integer = 0;
			bool m_hex = false;
		};
		basisu::vector<item> m_items;
		bool check_index(uint32_t index, metadata_type type) const;
	};

	// ---- Container readers (basisu_tex_unpack_readers.cpp) ---------------------------------------------------------------------------------------
	//
	// Fresh readers for the containers the transcoder doesn't read (or doesn't fully read): DDS (DX9 and DX10), KTX1 (both byte orders),
	// KTX2 without Basis supercompression (none, Zstd, ZLIB), .astc and PVR v3. texture_file_reader parses one file into a container-neutral
	// description: the stored format (unpack_format + uncompressed_layout), the structure, every image's bytes, the hints (sRGB, premultiplied,
	// color info), the key/values, two metadata lists (file and per image, plan sections 15 and 16) and the raw structure (offsets, header fields,
	// padding; plan section 25). Nothing is decoded: unpack_image_data() decodes an image's bytes. Corrupt files never assert: every size and
	// offset is checked with 64-bit math against the file size before use, and init() fails with a message naming the problem.

	enum class texture_container : uint8_t { cUnknown, cDDS, cKTX1, cKTX2, cASTC, cPVR, cBasis };
	const char* get_texture_container_name(texture_container c);

	// The container from the first bytes of a file (magic numbers only; the extension isn't used). cUnknown if none match.
	texture_container detect_texture_container(const void* pData, size_t data_size);

	// Where the container's own format code comes from.
	enum class native_format_kind : uint8_t
	{
		cNone,
		cDXGI,				// DDS DX10: DXGI_FORMAT
		cD3DFMT,			// DDS DX9: a FourCC, or a numeric D3DFMT stored as the FourCC
		cDDSMasks,			// DDS DX9: DDS_PIXELFORMAT bit masks (m_native_code = dwRGBBitCount, the masks in the file metadata)
		cGL,				// KTX1: glInternalFormat (m_native_code), glFormat (m_native_code2), glType (m_native_code3)
		cVkFormat,			// KTX2: vkFormat
		cASTCFile,			// .astc: block dimensions (m_native_code = x, m_native_code2 = y)
		cPVRPixelFormat,	// PVR v3: pixelFormat low 32 bits (m_native_code), high 32 bits (m_native_code2), channelType (m_native_code3)
		cBasisTexFormat		// .basis / KTX2 Basis families (the transcoder path, U2b)
	};

	// A KTX1 / KTX2 key/value pair: a view into the file data (valid while the reader is, and for init(pData, ...) while the caller's buffer
	// is). The key is NUL-terminated; the value is the raw bytes as stored (no byte swapping, even in a big-endian KTX1).
	struct texture_key_value
	{
		const char* m_pKey = nullptr;
		const uint8_t* m_pValue = nullptr;
		uint32_t m_value_size = 0;
	};

	// Colorspace and related hints (plan section 13 get_color_info()). Fields a container doesn't have keep their defaults.
	struct texture_color_info
	{
		bool m_has_dfd = false;					// KTX2: the DFD basic block fields below
		uint32_t m_dfd_color_model = 0, m_dfd_color_primaries = 0, m_dfd_transfer_function = 0, m_dfd_flags = 0;
		int m_dds_alpha_mode = -1;				// DDS DX10 miscFlags2 & 7 (0 unknown, 1 straight, 2 premultiplied, 3 opaque, 4 custom); -1 = none
		uint32_t m_pvr_color_space = 0;			// PVR v3 colorSpace (0 linear, 1 sRGB)
		bool m_has_map_range = false;			// KTX2 KTXmapRange key: original = decoded * scale + offset (RGB)
		float m_map_range_scale = 1.0f, m_map_range_offset = 0.0f;
		bool m_has_ldr_upconversion = false;	// KTX2 LDRUpconversionMultiplier / LDRUpconversionSRGBToLinear keys
		float m_ldr_upconversion_multiplier = 1.0f;
		bool m_ldr_upconversion_srgb_to_linear = false;
		bool m_has_deblock_filter_id = false;	// KTX2 DeblockFilterID key present
		std::string m_orientation;				// KTX2 KTXorientation letters, e.g. "rd" or "rdi": KTX1's "S=r,T=d" and PVR's orientation metadata are
												// converted to the same form (the raw text stays in the key/values)
		std::string m_swizzle;					// KTXswizzle (KTX2)
	};

	// One image (a 2D mip level of one face of one array layer) of a texture_file_reader, computed on request (the reader stores per-level
	// data only, so a header can't make it allocate per-image bookkeeping).
	struct texture_file_image
	{
		uint32_t m_layer = 0, m_face = 0, m_level = 0;
		uint32_t m_width = 0, m_height = 0;		// pixels
		uint64_t m_offset = 0;					// byte offset: in the file, or (KTX2 supercompressed) in the level's decompressed data
		uint64_t m_size = 0;					// bytes, padding rows included
		uint32_t m_row_pitch = 0;				// bytes from one pixel row (uncompressed) or block row (block formats) to the next
		bool m_in_level_buffer = false;			// KTX2 Zstd/ZLIB: m_offset is into level m_level's decompressed data
	};

	// The raw structure of a file (plan section 25), for -debug: where every header/table/record is and what padding there is.
	struct texture_file_struct_note
	{
		std::string m_what;			// e.g. "DDS_HEADER", "KTX2 level index[3]", "KTX1 imageSize (level 2)", "PVR metadata record"
		uint64_t m_offset = 0;
		uint64_t m_size = 0;
		std::string m_detail;		// field values, as text
	};

	// The stored bytes of one image (plan section 13): a view into the file (or into a decompressed KTX2 level) plus how to interpret them.
	// Pass m_pData, m_size, m_width, m_height, m_row_pitch, m_format and &m_layout (cUncompressed) to unpack_image_data().
	struct texture_image_data
	{
		const uint8_t* m_pData = nullptr;
		size_t m_size = 0;
		uint32_t m_width = 0, m_height = 0;
		uint32_t m_row_pitch = 0;
		unpack_format m_format = unpack_format::cInvalid;
		uncompressed_layout m_layout = {};
	};

	// The container-neutral description of a file.
	struct texture_file_info
	{
		texture_container m_container = texture_container::cUnknown;

		unpack_format m_format = unpack_format::cInvalid;	// the stored format
		uncompressed_layout m_layout = {};					// m_format == cUncompressed (m_swap_size set for big-endian KTX1/PVR data)
		std::string m_format_name;							// readable, with the native code, e.g. "BC7 (DXGI 98)", "R16G16B16A16_SNORM (vkFormat 92)"
		native_format_kind m_native_kind = native_format_kind::cNone;
		uint32_t m_native_code = 0, m_native_code2 = 0, m_native_code3 = 0;

		uint32_t m_width = 0, m_height = 0;		// level 0
		uint32_t m_levels = 0;					// mip levels (>= 1)
		uint32_t m_layers = 0;					// array layers (>= 1; cubemap arrays: cubes)
		uint32_t m_faces = 0;					// 1, or 6 for cubemaps
		bool m_is_array = false;				// the file says it's an array (an array of 1 layer is still an array)
		bool m_is_cubemap = false;

		bool m_srgb = false;					// the header's sRGB label (decoded values aren't changed by it)
		bool m_srgb_is_guess = false;			// the container can't say (DX9 DDS); m_srgb is then a guess
		bool m_premultiplied = false;			// DX10 alpha mode 2, DXT2/DXT4, KTX2 DFD flag, PVR flag 0x02
		int m_astc_hdr = -1;					// ASTC: 1 the container says HDR (KTX2 SFLOAT vkFormat, PVR float channel type), 0 says LDR
												// (an sRGB enum), -1 can't say (KTX1 linear enums, .astc, PVR): scan the blocks (scan_astc_blocks())
		bool m_big_endian = false;				// KTX1 / PVR data stored in the opposite byte order (uncompressed data: m_layout.m_swap_size)
		uint32_t m_supercompression = 0;		// KTX2 supercompressionScheme (0 none, 2 Zstd, 3 ZLIB)

		texture_color_info m_color;
	};

	struct texture_file_params
	{
		uint64_t m_max_decoded_bytes = 4ull << 30;	// budget for the reader's own memory (bookkeeping + decompressed KTX2 levels; checked by callers
													// for decoded images)
		uint32_t m_max_key_value_bytes = 128 * 1024;	// plan section 28: a key/value region (KTX1/KTX2 key/value data, PVR metadata) larger than
													// this isn't kept (a warning says so); the images still decode. KTX1 key/value
													// data and PVR metadata are skipped (not parsed); KTX2 key/value data is still
													// checked for errors (a malformed one fails the file), only its entries aren't
													// kept or listed. 0 = the default
		unpack_format m_etcpak_dds_format = unpack_format::cInvalid;	// plan section 30: etcpak's ETC DDS files don't record which ETC codec
													// they hold, only 8 or 16 bytes per block. cInvalid = the default (8: cETC2_RGB, which decodes etcpak's
													// etc1 files identically; 16: cETC2_RGBA); cEAC_R11 or cEAC_RG11 (or cETC1/cETC2_RGB/cETC2_RGBA) to say
													// which. A format of the other block size fails the file. Other files ignore it
	};

	// Plan section 30: the non-standard ETC/EAC/ATC DDS conventions the DDS reader recognizes (exact patterns only; a warning names them).
	//  - Compressonator (CLI 4.6 writes the first 7; ETCS/ETCT/ETCU are its sRGB ETC2 codes, in its FourCC tables but not reachable from the CLI):
	//    DDPF_FOURCC alone with FourCC "ETC " (ETC1), "ETC2" (ETC2 RGB), "ETCA" (ETC2 RGBA), "ETCP" (ETC2 RGB A1), "ATC " (ATC RGB), "ATCA" (ATC
	//    explicit alpha), "ATCI" (ATC interpolated alpha), "ETCS" / "ETCT" / "ETCU" (ETC2 RGB / RGBA / RGB A1, sRGB).
	//  - etcpak (3d716e15): its ETC codecs leave the FourCC 0, and its header writer then shifts the rest of the header by one DWORD. Recognized
	//    only as exactly that header (see read_dds()); the codec isn't recorded (texture_file_params::m_etcpak_dds_format).

	class texture_file_reader
	{
	public:
		texture_file_reader() { }
		// Not copyable or movable: the parsed views point into the owned file data and the decompressed levels.
		texture_file_reader(const texture_file_reader&) = delete;
		texture_file_reader& operator=(const texture_file_reader&) = delete;

		void clear();

		// Parses a file. The caller keeps pData alive (and unchanged) while this reader is used; the uint8_vec&& overload takes ownership.
		// Detects the container from the magic number. Returns false with error_msg for a corrupt, truncated or unsupported file (unsupported:
		// a 1D/3D/volume texture, depth/stencil, UINT/SINT integer data, a typeless DXGI format, Basis supercompression (.basis files and KTX2
		// with vkFormat 0 or BasisLZ / UASTC / XUASTC schemes: the transcoder reads those), Zstd in a build without it, PVR v1/v2...).
		// Parsing is linear in the file size and the reader's memory (get_memory_used()) is bounded by a small multiple of it.
		bool init(const void* pData, size_t data_size, const texture_file_params& params, std::string& error_msg);
		bool init(uint8_vec&& data, const texture_file_params& params, std::string& error_msg);

		bool is_valid() const { return m_valid; }
		const texture_file_info& get_info() const { return m_info; }

		uint32_t get_num_images() const { return m_num_images; }
		// Index of image (layer, face, level), or -1 when out of range. Images are ordered (layer * faces + face) * levels + level.
		int get_image_index(uint32_t layer, uint32_t face, uint32_t level) const;
		// An image's coordinates, size and location. A bad index is a caller error (asserts) and returns an empty image.
		texture_file_image get_image(uint32_t index) const;

		// The image's stored bytes (plan section 13). KTX2 Zstd/ZLIB: the level is decompressed on the first request (checked against
		// m_max_decoded_bytes, then cached), so this isn't const. Returns false with error_msg on a decompression failure or a bad index.
		bool get_image_data(uint32_t index, texture_image_data& data, std::string& error_msg);
		bool get_image_data(uint32_t layer, uint32_t face, uint32_t level, texture_image_data& data, std::string& error_msg);

		// The texture-wide ASTC profile (plan section 2.6): the container's label (m_astc_hdr), else 1 when any block of any image is an HDR
		// block, else 0; 0 for other formats. Scans on the first call (may decompress KTX2 levels), then cached. False on a data error.
		bool get_astc_profile(int& astc_hdr, std::string& error_msg);

		// Key/values (KTX1/KTX2), in file order. KTX1: duplicates are kept (a warning names them) and find_key_value() returns the first; KTX2: a duplicate key is a malformed file (init() fails).
		uint32_t get_num_key_values() const { return m_kv_entries.size_u32(); }
		texture_key_value get_key_value(uint32_t index) const;		// a bad index: caller error, an empty view
		int find_key_value(const char* pKey) const;					// index of the first entry with this key, or -1

		// Format-specific data that no getter above returns (plan sections 15/16), built by init(), in a fixed order.
		const metadata_list& get_metadata() const { return m_metadata; }
		// One image's list, built on request (an empty list for a bad index: caller error).
		metadata_list get_image_metadata(uint32_t layer, uint32_t face, uint32_t level) const;

		const basisu::vector<texture_file_struct_note>& get_structure() const { return m_structure; }
		const basisu::vector<std::string>& get_warnings() const { return m_warnings; }
		// True for a warning that says the file was read with a workaround for another tool's non-standard or malformed output (plan sections 27
		// and 30: D3DX's reversed 10:10:10:2 DDS masks, PVRTexTool's packed KTX1 glType, Compressonator's ETC/ATC DDS FourCCs, etcpak's ETC DDS
		// header). Owner rule: these are always shown, even when status output is off. They're never dropped by the warning cap, and they're kept
		// when init() fails after the workaround matched.
		bool is_workaround_warning(uint32_t index) const { return (index < m_warning_is_workaround.size()) && (m_warning_is_workaround[index] != 0); }

		const uint8_t* get_file_data() const { return m_pData; }
		size_t get_file_size() const { return m_data_size; }

		// Heap bytes the reader holds besides the file data (bookkeeping, key/value index, metadata, notes, warnings, decompressed levels).
		size_t get_memory_used() const;

		// Frees the decompressed KTX2 Zstd/ZLIB levels (they're decompressed again on the next request). Views from get_image_data() of those
		// levels become invalid.
		void release_decompressed_levels();

	private:
		bool m_valid = false;
		uint8_vec m_owned;
		const uint8_t* m_pData = nullptr;
		size_t m_data_size = 0;
		texture_file_params m_params;

		texture_file_info m_info;
		uint32_t m_num_images = 0;

		// Every container's images form a regular grid per level: image (layer, face, level) is at
		// m_offset + (layer * faces + m_face_map[face]) * m_stride (in the file, or in the decompressed level for KTX2 Zstd/ZLIB).
		struct level_desc
		{
			uint64_t m_offset = 0, m_stride = 0, m_size = 0;
			uint32_t m_width = 0, m_height = 0, m_row_pitch = 0;
		};
		basisu::vector<level_desc> m_levels;
		uint8_t m_face_map[6] = { 0, 1, 2, 3, 4, 5 };		// PVR cube face order metadata

		// Key/value entries: the offset of each entry's keyAndValueByteSize word in the key/value region (4 bytes per entry, at most half the
		// region; everything else is read from the file on request).
		uint64_t m_kvd_start = 0;
		bool m_kvd_swap = false;
		basisu::vector<uint32_t> m_kv_entries;

		metadata_list m_metadata;
		basisu::vector<texture_file_struct_note> m_structure;
		basisu::vector<std::string> m_warnings;
		basisu::vector<uint8_t> m_warning_is_workaround;	// parallel to m_warnings
		uint32_t m_dropped_notes = 0, m_dropped_warnings = 0;
		int m_astc_profile = -1;							// get_astc_profile() cache

		// KTX2: per level index entry; supercompressed levels decompress into m_level_data on demand.
		struct ktx2_level { uint64_t m_byte_offset = 0, m_byte_length = 0, m_uncompressed_length = 0; };
		basisu::vector<ktx2_level> m_ktx2_levels;
		basisu::vector<uint8_vec> m_level_data;
		uint64_t m_decompressed_bytes = 0;

		// KTX1: per level imageSize word, its offset and the padding after it.
		struct ktx1_level { uint32_t m_image_size = 0; uint64_t m_size_word_ofs = 0; uint32_t m_cube_padding = 0, m_mip_padding = 0; };
		basisu::vector<ktx1_level> m_ktx1_levels;

		friend struct texture_reader_internal;
		bool init_internal(std::string& error_msg);
		bool init_checked(std::string& error_msg);		// init_internal(); on failure clears everything but the diagnostics
		bool finish_images(std::string& error_msg);
	};

	// Shared by texture_file_reader and texture_unpacker (internal helpers, public for reuse):
	// The color info the KTX1 / KTX2 / .basis keys report (KTXorientation, KTXswizzle, KTXmapRange when map_range_key, the LDR upconversion
	// keys, DeblockFilterID's presence). find_key returns the first entry of a key (its raw value bytes); problems go to warnings.
	void color_info_from_keys(texture_color_info& c, const std::function<bool(const char*, const uint8_t*&, uint32_t&)>& find_key, bool map_range_key,
		const char* pContainer, basisu::vector<std::string>& warnings);
	// Decompresses a KTX2 Zstd (scheme 2) or ZLIB (scheme 3) level into exactly dst_size bytes. False with error_msg on any failure.
	bool decompress_ktx2_level(uint32_t scheme, const uint8_t* pSrc, size_t src_size, uint8_t* pDst, size_t dst_size, std::string& error_msg);

	// Decodes image index of a reader with unpack_image_data(). opts.m_astc_hdr -1 means the texture-wide profile (get_astc_profile()), so a
	// texture's images agree; opts.m_astc_srgb is used as given (callers normally pass get_info().m_srgb).
	bool unpack_file_image(texture_file_reader& reader, uint32_t index, const unpack_decode_options& opts, unpacked_image& img, std::string& error_msg);

	// ---- texture_unpacker (basisu_tex_unpacker.cpp) ---------------------------------------------------------------------------------------------
	//
	// The front end (plan sections 2.5, 2.7, 11, 13, 15-17): reads any supported file (.basis, KTX2, DDS, KTX1, .astc, PVR v3), routes it to the
	// right decoder and decodes its images into memory. Routing (the transcoder first, texture_file_reader as the fallback):
	//   .basis                -> basist::basisu_transcoder (always: nothing else reads .basis)
	//   KTX2                  -> basist::ktx2_transcoder when init() and start_transcoding() accept the file, else texture_file_reader
	//   DDS                   -> basist::dds_transcoder when init() accepts the file, else texture_file_reader
	//   KTX1, .astc, PVR      -> texture_file_reader
	//   ASTC LDR (any container but .basis and the Basis families): one path, the "rewrap": the blocks are written into an in-memory KTX2 without
	//                            supercompression (write_ktx2_from_packed(): vkFormat sRGB/UNORM = the chosen decode profile, DeblockFilterID only if
	//                            the source had it) and decoded by ktx2_transcoder with the caller's decode flags. A KTX2 the transcoder accepts is
	//                            decoded directly unless the profile is overridden. Per block (unpack_image_data(), never deblocked) instead when
	//                            the block scan finds invalid blocks (decoded magenta, with a warning), beyond the transcoder's limits (16384 pixels
	//                            per side, 16 levels, 65535 layers; a note), or with m_use_transcoder false.
	// The transcoders decode to RGBA32 (cLDR8) or RGBA_HALF (cFloat). A transcode that fails after the transcoder accepted the file is an error
	// naming the cause: there's no silent fallback. m_use_transcoder false (the CLI's devel -no_transcoder) forces texture_file_reader for every
	// file it can read (.basis and the Basis families still go through the transcoder, with a note).
	//
	// The transcoders need basisu_transcoder_init() (or basisu_encoder_init()) to have been called once.
	//
	// Threading: the library never installs the transcoder's global job pool (that's the application's job, e.g. the CLI's
	// transcoder_job_pool_scope). cDecodeFlagsAllowJobPool reaches the transcoder only when the caller puts it in m_decode_flags. The transcoder
	// paths are sequential across images (one transcoder and one transcoder state per instance, per mip level for video); m_max_threads > 1 lets
	// unpack_all() decode texture_file_reader images in parallel with a job_pool of its own (never the transcoder's). An instance isn't thread
	// safe: unpack() isn't const (video state, cached decompressed levels). Use one instance per thread.

	struct unpack_params
	{
		bool m_use_transcoder = true;			// false: texture_file_reader wherever it can read the file (devel/testing: -no_transcoder)
		int m_astc_srgb_profile = -1;			// ASTC LDR decode profile (KTX1, KTX2, .astc, PVR): -1 = the header's label, 0 = linear, 1 = sRGB. Doesn't apply
												// to .basis or XUASTC (their profile is in the file): a warning says so
		int m_astc_hdr = -1;					// ASTC in a container that doesn't say LDR or HDR (KTX1 linear enums, .astc, PVR): -1 = block scan, 0 = LDR,
												// 1 = HDR. Ignored (with a warning) when the container says
		uint32_t m_decode_flags = 0;			// basist::basisu_decode_flags for the transcoders: cDecodeFlagsNoDeblockFiltering /
												// cDecodeFlagsForceDeblockFiltering (neither: .basis and KTX2 alike, the file's DeblockFilterID key
												// decides, as basisu_transcoder / ktx2_transcoder and basisu -unpack do),
												// cDecodeFlagsHighQuality, cDecodeFlagsAllowJobPool (only if the caller installed a global transcoder job pool)
		int m_transcode_channel0 = -1;			// channel0/channel1 for every transcoder call (.basis, KTX2, the KTX2 rewrap, DDS). Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G, or R,A if a .ktx2/.basis written by basisu has alpha.
		int m_transcode_channel1 = -1;			// No effect today: texture_unpacker only transcodes to RGBA32/RGBA_HALF.
		bool m_apply_map_range = true;			// HDR float results: RGB = RGB * KTXmapRange scale + offset (KTX2 and .basis keys); alpha never
		uint32_t m_max_threads = 1;				// > 1: unpack_all() decodes texture_file_reader images with this many threads (the transcoder paths stay sequential)
		uint64_t m_max_decoded_bytes = 4ull << 30;	// memory budget: decoded images (unpack_all(): all of them), decompressed levels, the rewrap
		uint32_t m_max_key_value_bytes = 0;		// plan section 28: key/value data larger than this isn't kept or listed (0 = 128 KB). KTX1 and PVR:
												// not parsed. KTX2: still checked for errors (a malformed one fails the file). KTX2 read by
												// ktx2_transcoder: its init() parses them anyway (memory linear in the file size), so they still set the
												// color info (map range etc.) and deblocking; only the key/value list is withheld. .basis: not parsed
												// at all (no map range then, with a warning)
		bool m_test_fail_rewrap = false;		// testing only: make the ASTC LDR rewrap fail (an error, never a silent per-block fallback)
		unpack_format m_etcpak_dds_format = unpack_format::cInvalid;	// plan section 30: see texture_file_params::m_etcpak_dds_format
	};

	// Which decoder handles a texture's images.
	enum class unpack_route : uint8_t
	{
		cNone,
		cBasisTranscoder,		// .basis: basist::basisu_transcoder
		cKTX2Transcoder,		// KTX2: basist::ktx2_transcoder on the file itself
		cDDSTranscoder,			// DDS: basist::dds_transcoder
		cASTCRewrap,			// ASTC LDR: an in-memory KTX2 decoded by basist::ktx2_transcoder
		cReader,				// texture_file_reader + unpack_image_data()
		cRawBlocks				// a KTX2 only ktx2_transcoder reads, whose ASTC blocks the scan found invalid: its raw blocks (get_image_data())
								// through unpack_image_data(), invalid blocks magenta (plan section 11.1)
	};
	const char* get_unpack_route_name(unpack_route r);

	// The self test: every format code the readers decode (DDS DXGI/D3DFORMAT, KTX1 GL enums, KTX2 vkFormat, PVR v3) must have a name in
	// basisu_format_names.h. Returns how many don't, listed in missing.
	uint32_t find_unnamed_reader_format_codes(std::string& missing);

	// The description of a file (texture_unpacker::get_info()). Sizes and level counts are layer 0's: a .basis texture array can have a size and level
	// count per layer (get_num_levels(), get_image_size()).
	struct texture_unpack_info
	{
		texture_container m_container = texture_container::cUnknown;
		unpack_route m_route = unpack_route::cNone;
		bool m_used_transcoder = false;				// a transcoder decodes the images (every route but cReader)

		unpack_format m_format = unpack_format::cInvalid;	// the stored format; on the transcoder paths too when the data has an equivalent (BC*, ASTC*,
															// UASTC LDR 4x4; UASTC HDR 4x4 and ASTC HDR 6x6 are ASTC 4x4 / 6x6 blocks). cInvalid for ETC1S, XUASTC,
															// XUBC7 and UASTC HDR 6x6 intermediate
		uncompressed_layout m_layout = {};					// m_format == cUncompressed
		std::string m_format_name;
		native_format_kind m_native_kind = native_format_kind::cNone;
		uint32_t m_native_code = 0, m_native_code2 = 0, m_native_code3 = 0;
		bool m_has_basis_tex_format = false;				// a Basis transcoder parsed the file (.basis, KTX2 accepted by ktx2_transcoder)
		basist::basis_tex_format m_basis_tex_format = basist::basis_tex_format::cETC1S;
		bool m_basis_family = false;						// ETC1S, UASTC, XUASTC, XUBC7, ASTC HDR 6x6 (incl. intermediate): only the transcoder reads it (not standard ASTC HDR 4x4/5x4-12x12 KTX2: the plain-block readers also read it)

		uint32_t m_width = 0, m_height = 0, m_levels = 0;	// layer 0
		bool m_uniform = true;								// every layer has layer 0's size and level count (false only for some .basis files)
		uint32_t m_layers = 0;								// >= 1 (cubemap arrays: cubes; .basis 2D/video: images)
		uint32_t m_faces = 0;								// 1 or 6
		bool m_is_array = false, m_is_cubemap = false, m_is_video = false;
		uint32_t m_us_per_frame = 0;						// .basis video

		bool m_srgb = false, m_srgb_is_guess = false, m_premultiplied = false;
		bool m_hdr = false;									// the images decode to HDR float data
		bool m_alpha = false;								// The source depends on the path. m_native_kind cBasisTexFormat (a .basis file, or a KTX2 file
															// only ktx2_transcoder reads, texture_file_reader having rejected it): the .basis alpha slices and
															// flags / ktx2_transcoder::get_has_alpha(), false for HDR. That's the file's own flag for the
															// Basis families, the DFD's channel id for standard ASTC LDR, a fixed per-vkFormat value (the
															// format's capability) for standard BC, and always false (only a hint, though the format can
															// store alpha) for plain ASTC HDR. Every other file: whether the format can store alpha (the
															// format table; ASTC is always true), not whether the file's pixels use it
		bool m_basis_alpha_flag = false;					// Meaningful only when m_basis_family: the file's own alpha flag (.basis: the header's
															// has-alpha-slices or any slice's alpha flag, as stored, HDR included; KTX2:
															// ktx2_transcoder::get_has_alpha(), always false for the Basis HDR formats: UASTC HDR 4x4,
															// ASTC HDR 6x6, UASTC HDR 6x6i). The reliable "no alpha" indicator
		int m_astc_hdr = -1;								// ASTC: the profile used (0 LDR, 1 HDR); -1 = not ASTC
		bool m_astc_srgb = false;							// ASTC LDR: the decode profile used (true sRGB8, false linear)
		uint64_t m_astc_invalid_blocks = 0;					// ASTC: blocks the scan found invalid for the profile (they decode magenta)
		bool m_y_flipped = false;							// .basis header flag (reported, not applied)
		uint32_t m_decode_flags = 0;						// the flags the transcoder gets (.basis: DeblockFilterID resolved into them)
		texture_color_info m_color;							// colorspace, map range, LDR upconversion, DeblockFilterID, orientation, swizzle
	};

	// One decoded image of unpack_all().
	struct unpacked_subresource
	{
		uint32_t m_layer = 0, m_face = 0, m_level = 0;
		unpacked_image m_image;
	};

	class texture_unpacker
	{
	public:
		texture_unpacker();
		~texture_unpacker();
		texture_unpacker(const texture_unpacker&) = delete;
		texture_unpacker& operator=(const texture_unpacker&) = delete;
		texture_unpacker(texture_unpacker&& other);		// other is left empty (cleared)
		texture_unpacker& operator=(texture_unpacker&& other) noexcept;	// swaps: other gets this instance's old state

		void clear();

		// Parses a file and picks its route. The caller keeps pData alive (and unchanged) until the unpacker is destroyed, cleared or re-initialized;
		// the uint8_vec&& overload takes ownership. Returns false with error_msg for a corrupt or unsupported file (and for files over 4 GiB, which
		// the transcoders can't take).
		bool init(const void* pData, size_t data_size, const unpack_params& params, std::string& error_msg);
		bool init(uint8_vec&& data, const unpack_params& params, std::string& error_msg);	// on failure the buffer is freed too

		bool is_valid() const;
		const texture_unpack_info& get_info() const;
		const unpack_params& get_params() const;

		// Structure (plan sections 13 and 17). layer = array index, face = cubemap face (0-5: +X -X +Y -Y +Z -Z), level = mip level.
		uint32_t get_num_layers() const;
		uint32_t get_num_faces() const;
		uint32_t get_num_levels(uint32_t layer) const;				// per layer (a .basis array's layers can differ); 0 for a bad layer (caller error)
		bool is_cubemap() const;
		bool is_array() const;										// the file says it's an array (an array of 1 layer is still one)
		bool is_video() const;
		bool get_image_size(uint32_t layer, uint32_t level, uint32_t& width, uint32_t& height) const;	// false (caller error) when out of range

		// Every image, enumerated in (layer, face, level) order: index -> coordinates. get_num_images() counts them (non-uniform .basis included).
		uint32_t get_num_images() const;
		bool get_image_coords(uint32_t index, uint32_t& layer, uint32_t& face, uint32_t& level) const;

		// Hints and format (plan section 13).
		bool get_srgb_hint() const;
		bool srgb_is_guess() const;
		unpack_format get_format() const;
		const uncompressed_layout& get_layout() const;
		const std::string& get_format_name() const;
		native_format_kind get_native_format_kind() const;
		void get_native_format_code(uint32_t& code, uint32_t& code2, uint32_t& code3) const;
		const texture_color_info& get_color_info() const;

		// Key/values (KTX1 and KTX2 key/value data, .basis key/values; PVR metadata records are in the metadata list), in file order, raw value bytes
		// (no byte swapping). A region over m_max_key_value_bytes isn't kept, with a warning (plan section 28; KTX2 key/value data is still checked
		// for errors, the others are skipped unparsed). Views valid until clear()/init().
		uint32_t get_num_key_values() const;
		texture_key_value get_key_value(uint32_t index) const;		// a bad index: caller error, an empty view
		int find_key_value(const char* pKey) const;					// the first entry with this key, or -1

		// Format-specific metadata (plan sections 15/16): the file list, and an image's list (built on request; empty for a bad image: caller
		// error). The transcoder paths list what the transcoders expose publicly (plan section 16's scope limit).
		const metadata_list& get_metadata() const;
		metadata_list get_image_metadata(uint32_t layer, uint32_t face, uint32_t level) const;

		// An image's stored bytes (plan section 13): a view (no copy) into the file, or into a decompressed KTX2 Zstd/ZLIB level. Basis families: the
		// stored slice bytes with m_format cInvalid (ETC1S: from the RGB slice to the end of the alpha slice), except when the slice is plain blocks of
		// a format unpack_image_data() decodes (UASTC LDR 4x4: cUASTC_4x4; UASTC HDR 4x4 and ASTC HDR 6x6: cASTC_4x4 / cASTC_6x6; .basis ASTC LDR;
		// KTX2 BC the reader rejected). ASTC data doesn't say LDR or HDR: decode it with get_info().m_astc_hdr (UASTC HDR 4x4 and ASTC HDR 6x6 are
		// HDR blocks). Valid until clear()/init(). Not const: may decompress a level (counted in the budget).
		bool get_image_data(uint32_t layer, uint32_t face, uint32_t level, texture_image_data& data, std::string& error_msg);

		// Decodes one image. Not const, not thread safe: video frames are decoded in order internally (asking for frame 5 of a level first decodes
		// 0-4 of that level; asking for an earlier frame than the last one restarts that level from frame 0).
		// Corrupt blocks: decoded with the invalid-block policy where the route decodes per block or scans first (the readers, ASTC in KTX1/KTX2/
		// .astc/PVR). A corrupt .basis UASTC HDR 4x4 or ASTC HDR 6x6 block has no per-block route: the transcode fails and unpack() returns
		// false with the transcoder's error.
		bool unpack(uint32_t layer, uint32_t face, uint32_t level, unpacked_image& img, std::string& error_msg);

		// Every image, in (layer, face, level) order, as a list (a .basis array's layers needn't share a level count). The total decoded size is
		// checked against m_max_decoded_bytes first.
		bool unpack_all(basisu::vector<unpacked_subresource>& out, std::string& error_msg);

		// Non-fatal problems (the reader's, the scan's, invalid blocks, options that don't apply), and routing notes for -debug (plan section 25:
		// which transcoder accepted or rejected the file and why, the route, the ASTC scan, the rewrap, the decode flags, map range).
		const basisu::vector<std::string>& get_warnings() const;
		const basisu::vector<std::string>& get_notes() const;
		// True for the reader's workaround warnings (texture_file_reader::is_workaround_warning()): always shown, even when status output is off.
		// Kept when init() fails.
		bool is_workaround_warning(uint32_t index) const;

		// The texture_file_reader when it parsed the file (its raw structure notes are for -debug), else nullptr.
		const texture_file_reader* get_reader() const;

		// Heap bytes held besides the file data (reader, rewrap, decompressed levels, .basis key/values), the part counted against the budget. The
		// transcoders' own heap (their parsed headers, KTX2 key/values, ETC1S codebooks, transcoder states with their Zstd level caches) isn't
		// included: their public API doesn't measure it.
		size_t get_memory_used() const;

		struct impl;
	private:
		impl* m_pImpl;
		bool init_common(const unpack_params& params, std::string& error_msg);
	};

} // namespace basisu
