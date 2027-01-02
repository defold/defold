// basisu_tex_pack_containers.h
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
// Container writers for basisu_pack's packed textures (see packed_texture in basisu_tex_pack.h). DDS lives in
// basisu_tex_pack.cpp (write_dds_from_packed()); the other containers are here.
#pragma once

#include <string>
#include "basisu_tex_pack.h"

namespace basisu
{
	// Writes a KTX1 (.ktx) file from a packed texture, via create_ktx_texture_file_raw() (basisu_gpu_texture.h): GL enums as
	// GL/GLES define them, sRGB internal formats when tex.m_srgb, uncompressed rows padded to 4 bytes, no key/value data.
	// Every dds_output_format is supported. Returns false and sets error_msg on failure.
	bool write_ktx1_from_packed(uint8_vec& ktx_data, const packed_texture& tex, std::string& error_msg);

	// Test oracle: writes the same texture through basisu's original KTX1 writer, create_ktx_texture_file(), for the formats it
	// supports (bc1 bc3 bc4 bc5 bc6h bc7); returns false (with error_msg) for the others. The output must be byte-identical to
	// write_ktx1_from_packed()'s.
	bool write_ktx1_from_packed_legacy(uint8_vec& ktx_data, const packed_texture& tex, std::string& error_msg);

	// KTX2 writer options.
	struct ktx2_write_params
	{
		bool m_zstd = true;					// Zstandard supercompression (scheme 2), one frame per level; needs BASISD_SUPPORT_KTX2_ZSTD
		int m_zstd_level = 6;				// [1,22]
		std::string m_writer = "basisu_pack";	// KTXwriter value
		// The images were flipped vertically (bottom-left origin, e.g. basisu_pack -y_flip): write KTXorientation "ru" (KTX2 spec section 5.2),
		// as basis_compressor::create_ktx2_file() does. Cubemaps (m_faces == 6, cubemap arrays too) get no key, as KTX2 section 3.6 requires
		// their faces to be "rd"; the writer prints nothing, so the caller warns.
		bool m_y_flipped = false;
	};

	// True if the format can be written to KTX2 (every format but a4r4g4b4 and rgb9e5, which the owner left out of KTX2).
	bool ktx2_supports_format(dds_output_format fmt);

	// Writes a standard KTX2 (.ktx2) file from a packed texture: VkFormat + a DFD byte-identical to KTX-Software's for that
	// format (sRGB vkFormat, transferFunction and linear alpha sample when tex.m_srgb), keys (sorted by name) KTXwriter, KTXorientation "ru"
	// (params.m_y_flipped, not cubemaps), DeblockFilterID (tex.m_deblock_filter_id) and, for HDR data, KTXmapRange (scale =
	// tex.m_hdr_image_scale) plus the LDR upconversion keys when LDR inputs were upconverted (the same keys basisu writes);
	// level data smallest mip first, each level aligned to lcm(block or texel bytes, 4) when not supercompressed. No supercompression
	// global data. Returns false and sets error_msg on failure (unsupported format, Zstd unavailable or failing).
	bool write_ktx2_from_packed(uint8_vec& ktx2_data, const packed_texture& tex, const ktx2_write_params& params, std::string& error_msg);

	// Writes an ASTC texture (LDR or HDR) as .astc files (ARM's format: one 2D image per file, no sRGB field), one per (layer, face, level), via
	// write_astc_file(). Names, from base_path (the path without the .astc extension), as basisu -unpack names them:
	//   several levels:                <base>_level_<L>_face_<F>_layer_<NNNN>.astc
	//   one level, several images:     <base>_face_<F>_layer_<NNNN>.astc
	//   a single image:                <base>.astc
	// written_files gets the names in order (layer, face, level). Returns false and sets error_msg on failure.
	bool write_astc_files_from_packed(const packed_texture& tex, const std::string& base_path, basisu::vector<std::string>& written_files,
		std::string& error_msg);

	// The name write_astc_files_from_packed() gives the (layer, face, level) image; only tex's m_levels, m_layers and m_faces are used.
	std::string astc_file_name(const std::string& base, const packed_texture& tex, uint32_t layer, uint32_t face, uint32_t level);

} // namespace basisu
