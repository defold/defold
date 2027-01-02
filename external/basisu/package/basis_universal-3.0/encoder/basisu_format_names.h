// basisu_format_names.h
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
// Names for the numeric codes texture file headers store (KTX2 DFD fields, vkFormat, KTX2 supercompression, DXGI_FORMAT, D3DFORMAT,
// KTX1 glInternalFormat/glFormat/glType, PVR v3 pixelFormat/channelType/colourSpace, DDS alpha mode) and for basist::basisu_decode_flags,
// for the -info and -debug output of basisu and basisu_unpack. Encoder side only (the transcoder doesn't need them).
// The values come from the specifications' own headers: Khronos khr_df.h (Data Format), Vulkan's vulkan_core.h, the Windows SDK's
// dxgiformat.h and d3d9types.h, OpenGL's glcorearb.h/glext.h and Imagination's PVR File Format Specification (PVR v3); the basisu-specific DFD color models
// and KTX2 supercompression schemes are basisu_transcoder.h's.
#pragma once
#include <stdint.h>
#include <string>

namespace basisu
{
	// Each get_*_name() returns the name (the enum's name without its common prefix, e.g. vkFormat 146 -> "BC7_SRGB_BLOCK"), or nullptr for a
	// value it doesn't know.
	const char* get_ktx2_dfd_color_model_name(uint32_t model);		// KHR_DF_MODEL_*: 166 -> "UASTC"; basisu's own models (167-170) too
	const char* get_ktx2_dfd_primaries_name(uint32_t primaries);	// KHR_DF_PRIMARIES_*: 1 -> "BT709/SRGB"
	const char* get_ktx2_dfd_transfer_name(uint32_t transfer);		// KHR_DF_TRANSFER_*: 1 -> "LINEAR", 2 -> "SRGB"
	const char* get_ktx2_supercompression_name(uint32_t scheme);	// 0 -> "NONE", 1 -> "BASISLZ", 2 -> "ZSTANDARD", ... (basisu's 4-6 too)
	const char* get_vk_format_name(uint32_t vk_format);				// VK_FORMAT_*: 0 -> "UNDEFINED"
	const char* get_dxgi_format_name(uint32_t dxgi_format);			// DXGI_FORMAT_*: 98 -> "BC7_UNORM"
	const char* get_d3dfmt_name(uint32_t d3dfmt);					// numeric D3DFORMAT codes: 113 -> "D3DFMT_A16B16G16R16F" (not FourCCs)
	const char* get_gl_internal_format_name(uint32_t gl);			// glInternalFormat: 0x8E8C -> "COMPRESSED_RGBA_BPTC_UNORM" (also basisu's 0x94CC)
	const char* get_gl_format_name(uint32_t gl);					// glFormat: 0x1908 -> "RGBA"
	const char* get_gl_type_name(uint32_t gl);						// glType: 0x1401 -> "UNSIGNED_BYTE"
	const char* get_pvr_pixel_format_name(uint32_t pf_low);			// PVR v3 compressed pixelFormat (high 32 bits 0): 7 -> "DXT1"
	const char* get_pvr_channel_type_name(uint32_t channel_type);	// PVR v3 channelType: 0 -> "UnsignedByteNorm"
	const char* get_pvr_color_space_name(uint32_t color_space);		// PVR v3 colourSpace: 0 -> "Linear", 1 -> "sRGB"
	const char* get_dds_alpha_mode_name(uint32_t alpha_mode);		// DDS DX10 miscFlags2 & 7: 0 -> "UNKNOWN", 2 -> "PREMULTIPLIED"

	// The KTX2 DFD flags: "ALPHA_STRAIGHT" (0) or "ALPHA_PREMULTIPLIED" (KHR_DF_FLAG_ALPHA_*), plus "unknown bit 0x.." for each other set bit.
	std::string get_ktx2_dfd_flags_desc(uint32_t flags);

	// A PVR v3 pixelFormat: the compressed format's name (high 32 bits 0), else the channel layout the two halves spell, e.g. "rgba 8,8,8,8 bits".
	std::string get_pvr_pixel_format_desc(uint32_t pf_low, uint32_t pf_high);

	// A DDS FourCC as its 4 characters in quotes ("\"DXT1\""), or "" if any byte isn't printable.
	std::string get_fourcc_text(uint32_t fourcc);

	// "N (NAME)" or "N (unknown)": a code with its name, for one-line output.
	std::string value_and_name(uint32_t value, const char* pName);

	// basist::basisu_decode_flags. For one flag bit: its enum name ("cDecodeFlagsHighQuality") and a short meaning, or nullptr for a bit the enum
	// doesn't define.
	const char* get_decode_flag_name(uint32_t bit);
	const char* get_decode_flag_meaning(uint32_t bit);

	// A decode flags value on one line: "0x0 (none)" or "0x820 = cDecodeFlagsHighQuality | cDecodeFlagsAllowJobPool" (unknown bits as
	// "unknown bit 0x100").
	std::string get_decode_flags_desc(uint32_t flags);

	// One line per set bit, each pIndent + "cDecodeFlagsHighQuality (0x20): slower, higher quality decoding" + "\n", for multi-line output;
	// empty for 0.
	std::string get_decode_flags_lines(uint32_t flags, const char* pIndent);

} // namespace basisu
