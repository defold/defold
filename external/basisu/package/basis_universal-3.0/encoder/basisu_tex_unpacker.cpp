// basisu_tex_unpacker.cpp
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
// texture_unpacker (see basisu_tex_unpack.h): routes a file to
// basist::basisu_transcoder, basist::ktx2_transcoder, basist::dds_transcoder or texture_file_reader, decodes its images, and exposes the
// structure, raw data, key/values and metadata the same way for every route. Only the transcoders' public API is used.
#include "basisu_tex_unpack.h"
#include "basisu_format_names.h"
#include "basisu_tex_pack.h"
#include "basisu_tex_pack_containers.h"			// write_ktx2_from_packed(): the ASTC LDR rewrap
#include "../transcoder/basisu_transcoder.h"
#include "../transcoder/basisu_file_headers.h"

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

#if !BASISD_SUPPORT_KTX2
#error BASISD_SUPPORT_KTX2 must be enabled when building the encoder library
#endif

namespace basisu
{
	// ktx2_transcoder's limits (plan section 11.4, the transcoder's own constants): textures beyond them decode per block instead of through the
	// ASTC LDR rewrap.
	static const uint32_t cRewrapMaxDim = basist::BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION, cRewrapMaxLevels = basist::KTX2_MAX_SUPPORTED_LEVEL_COUNT,
		cRewrapMaxLayers = basist::KTX2_MAX_SUPPORTED_LAYER_COUNT;
	static const uint32_t cDefaultMaxKeyValueBytes = 128 * 1024;
	static const uint32_t cMaxOwnWarnings = 64;

	const char* get_unpack_route_name(unpack_route r)
	{
		switch (r)
		{
		case unpack_route::cBasisTranscoder: return "basisu_transcoder";
		case unpack_route::cKTX2Transcoder: return "ktx2_transcoder";
		case unpack_route::cDDSTranscoder: return "dds_transcoder";
		case unpack_route::cASTCRewrap: return "ASTC LDR rewrap (in-memory KTX2, ktx2_transcoder)";
		case unpack_route::cReader: return "texture_file_reader";
		case unpack_route::cRawBlocks: return "per block (the transcoder's raw ASTC blocks)";
		default: break;
		}
		return "none";
	}

	// What a route means, for the -debug notes.
	static const char* get_unpack_route_desc(unpack_route r)
	{
		switch (r)
		{
		case unpack_route::cBasisTranscoder: return "basisu_transcoder decodes the .basis file";
		case unpack_route::cKTX2Transcoder: return "ktx2_transcoder decodes the KTX2 file";
		case unpack_route::cDDSTranscoder: return "dds_transcoder decodes the DDS file";
		case unpack_route::cASTCRewrap: return "the transcoder decodes the file's ASTC LDR blocks";
		case unpack_route::cReader: return "basisu_unpack's own reader and block decoders";
		case unpack_route::cRawBlocks: return "the ASTC blocks one by one (invalid blocks decode magenta)";
		default: break;
		}
		return "none";
	}

	// The unpack_format of a Basis tex format's stored data, when it has an equivalent (plan section 2.2).
	static unpack_format basis_tex_format_to_unpack_format(basist::basis_tex_format f)
	{
		using namespace basist;
		switch (f)
		{
		case basis_tex_format::cUASTC_LDR_4x4: return unpack_format::cUASTC_4x4;
		case basis_tex_format::cUASTC_HDR_4x4: return unpack_format::cASTC_4x4;
		case basis_tex_format::cASTC_HDR_4x4: return unpack_format::cASTC_4x4;		// standard ASTC HDR 4x4 KTX2 (KTX2-read-only)
		case basis_tex_format::cASTC_HDR_6x6: return unpack_format::cASTC_6x6;
		case basis_tex_format::cBC1: return unpack_format::cBC1;
		case basis_tex_format::cBC2: return unpack_format::cBC2;
		case basis_tex_format::cBC3: return unpack_format::cBC3;
		case basis_tex_format::cBC4: return unpack_format::cBC4;
		case basis_tex_format::cBC5: return unpack_format::cBC5;
		case basis_tex_format::cBC7: return unpack_format::cBC7;
		case basis_tex_format::cBC6H: return unpack_format::cBC6H_UF16;
		default: break;
		}
		// ASTC LDR 4x4-12x12, and standard ASTC HDR 5x4-12x12 KTX2 (KTX2-read-only; the same unpack formats as ASTC LDR: the HDR-ness is per block)
		if (basis_tex_format_is_astc_ldr(f) || basis_tex_format_is_std_astc_hdr(f))
			return get_astc_unpack_format(basis_tex_format_get_block_width(f), basis_tex_format_get_block_height(f));
		return unpack_format::cInvalid;
	}

	// Basis tex formats whose slices are plain blocks unpack_image_data() decodes (get_image_data()'s format for them): UASTC LDR/HDR 4x4, ASTC HDR 6x6,
	// ASTC LDR 4x4-12x12, and the KTX2-read-only BC1-5/BC7/BC6H and standard ASTC HDR (4x4, 5x4-12x12) formats.
	static bool basis_tex_format_is_plain_blocks(basist::basis_tex_format f)
	{
		return (f == basist::basis_tex_format::cUASTC_LDR_4x4) || (f == basist::basis_tex_format::cUASTC_HDR_4x4) || (f == basist::basis_tex_format::cASTC_HDR_6x6) ||
			basist::basis_tex_format_is_std_astc_hdr(f) || basist::basis_tex_format_is_astc_ldr(f) || basist::basis_tex_format_is_bc(f);
	}

	// A transcoder key/value's raw value size: both transcoders append a NUL to every value they store (.basis: to non-empty ones only).
	static uint32_t transcoder_kv_raw_size(const basist::key_value& kv)
	{
		const uint32_t n = kv.m_value.size_u32();
		return n ? (n - 1) : 0;
	}

	struct texture_unpacker::impl
	{
		unpack_params m_params;
		uint8_vec m_owned;
		const uint8_t* m_pData = nullptr;
		size_t m_data_size = 0;
		bool m_valid = false;

		texture_unpack_info m_info;

		texture_file_reader m_reader;
		bool m_reader_ok = false;

		// .basis
		basist::basisu_transcoder m_basis;
		basist::basisu_file_info m_bfi;
		basisu::vector<uint32_t> m_basis_image_first;		// [image]: index of the image's level 0 in m_basis_level_slice; [images] = total
		basisu::vector<uint32_t> m_basis_level_slice;		// RGB slice index of (image, level)
		basisu::vector<basist::basisu_transcoder_state> m_basis_states;

		// KTX2 (the file itself) and the ASTC LDR rewrap
		basist::ktx2_transcoder m_ktx2;
		bool m_ktx2_ok = false;
		basisu::vector<basist::ktx2_transcoder_state> m_ktx2_states;
		uint8_vec m_rewrap;
		basist::ktx2_transcoder m_rewrap_ktx2;
		basist::ktx2_transcoder_state m_rewrap_state;
		basisu::vector<uint8_vec> m_level_data;				// KTX2 Basis families with Zstd: decompressed levels (get_image_data())
		uint64_t m_level_data_bytes = 0;

		// DDS
		basist::dds_transcoder m_dds;
		bool m_dds_ok = false;

		// Video: per level, the next frame the state expects.
		basisu::vector<uint32_t> m_video_next;

		// Key/values parsed by a transcoder (.basis; KTX2 the reader can't read).
		basist::key_value_vec m_basis_kvs;
		const basist::key_value_vec* m_pTranscoder_kvs = nullptr;

		metadata_list m_metadata;
		basisu::vector<std::string> m_warnings, m_notes;
		basisu::vector<uint8_t> m_warning_is_workaround;		// parallel to m_warnings: the reader's workaround warnings (always shown)
		bool m_map_range_noted = false;
		bool m_astc_profile_applies = false, m_astc_hdr_applies = false;
		bool m_list_transcoder_kvs = true;			// KTX2 key/values over the limit: parsed by ktx2_transcoder, but not listed
		uint64_t m_reserved_bytes = 0;				// unpack_all(): the images decoded so far (taken from the budget)

		void clear()
		{
			m_params = unpack_params();
			m_owned.clear();
			m_pData = nullptr;
			m_data_size = 0;
			m_valid = false;
			m_info = texture_unpack_info();
			m_reader.clear();
			m_reader_ok = false;
			m_basis_image_first.clear();
			m_basis_level_slice.clear();
			m_basis_states.clear();
			m_bfi = basist::basisu_file_info();
			m_ktx2.clear();
			m_ktx2_ok = false;
			m_ktx2_states.clear();
			m_rewrap.clear();
			m_rewrap_ktx2.clear();
			m_rewrap_state.clear();
			m_level_data.clear();
			m_level_data_bytes = 0;
			m_dds.clear();
			m_dds_ok = false;
			m_video_next.clear();
			m_basis_kvs.clear();
			m_pTranscoder_kvs = nullptr;
			m_metadata.clear();
			m_warnings.clear();
			m_warning_is_workaround.clear();
			m_notes.clear();
			m_map_range_noted = false;
			m_astc_profile_applies = false;
			m_astc_hdr_applies = false;
			m_list_transcoder_kvs = true;
			m_reserved_bytes = 0;
		}

		void warn(const std::string& s)
		{
			if (m_warnings.size() < cMaxOwnWarnings)
			{
				m_warnings.push_back(s);
				m_warning_is_workaround.push_back(0);
			}
		}
		// The reader's warnings (all of them, or only the workaround ones: they're kept when the reader rejects the file).
		void add_reader_warnings(bool workarounds_only)
		{
			const basisu::vector<std::string>& w = m_reader.get_warnings();
			for (uint32_t i = 0; i < w.size(); i++)
			{
				const bool wa = m_reader.is_workaround_warning(i);
				if (wa || !workarounds_only)
				{
					m_warnings.push_back(w[i]);
					m_warning_is_workaround.push_back(wa ? 1 : 0);
				}
			}
		}
		void note(const std::string& s)
		{
			if (m_notes.size() < cMaxOwnWarnings)
				m_notes.push_back(s);
		}

		uint32_t kv_limit() const { return m_params.m_max_key_value_bytes ? m_params.m_max_key_value_bytes : cDefaultMaxKeyValueBytes; }

		// Memory held besides the file data; it's taken from the decode budget.
		uint64_t resident_bytes() const
		{
			uint64_t n = m_reader_ok ? m_reader.get_memory_used() : 0;
			n += m_rewrap.capacity() + m_level_data_bytes + (uint64_t)m_basis_level_slice.capacity() * 4 + (uint64_t)m_basis_image_first.capacity() * 4;
			for (const basist::key_value& kv : m_basis_kvs)
				n += kv.m_key.capacity() + kv.m_value.capacity();
			return n;
		}
		uint64_t budget_left() const
		{
			const uint64_t r = resident_bytes() + m_reserved_bytes;
			return (r >= m_params.m_max_decoded_bytes) ? 0 : (m_params.m_max_decoded_bytes - r);
		}

		// ---- Structure ----

		uint32_t get_num_levels(uint32_t layer) const
		{
			if (layer >= m_info.m_layers)
				return 0;
			if (m_info.m_route == unpack_route::cBasisTranscoder)
			{
				const uint32_t image = layer * m_info.m_faces;
				return m_basis_image_first[image + 1] - m_basis_image_first[image];
			}
			return m_info.m_levels;
		}

		// The coordinates are inside the parsed structure (also usable during init(), before m_valid is set).
		bool in_range(uint32_t layer, uint32_t face, uint32_t level) const
		{
			return (layer < m_info.m_layers) && (face < m_info.m_faces) && (level < get_num_levels(layer));
		}

		bool valid_coords(uint32_t layer, uint32_t face, uint32_t level) const
		{
			return m_valid && in_range(layer, face, level);
		}

		bool get_image_size(uint32_t layer, uint32_t face, uint32_t level, uint32_t& w, uint32_t& h) const
		{
			w = 0;
			h = 0;
			if (!m_valid)
				return false;
			return get_image_size_internal(layer, face, level, w, h);
		}

		// get_image_size() without the "initialized" check (init()'s block scan).
		bool get_image_size_internal(uint32_t layer, uint32_t face, uint32_t level, uint32_t& w, uint32_t& h) const
		{
			w = 0;
			h = 0;
			if (!in_range(layer, face, level))
				return false;
			switch (m_info.m_route)
			{
			case unpack_route::cBasisTranscoder:
			{
				const uint32_t image = layer * m_info.m_faces + face;
				const basist::basisu_slice_info& s = m_bfi.m_slice_info[m_basis_level_slice[m_basis_image_first[image] + level]];
				w = s.m_orig_width;
				h = s.m_orig_height;
				return true;
			}
			case unpack_route::cKTX2Transcoder:
			case unpack_route::cRawBlocks:
				if (!m_reader_ok)
				{
					// A KTX2 only ktx2_transcoder reads.
					basist::ktx2_image_level_info li;
					if (!m_ktx2.get_image_level_info(li, level, layer, face))
						return false;
					w = li.m_orig_width;
					h = li.m_orig_height;
					return true;
				}
				break;
			default:
				break;
			}
			w = maximum<uint32_t>(m_info.m_width >> level, 1);
			h = maximum<uint32_t>(m_info.m_height >> level, 1);
			return true;
		}

		// ---- Key/values and color info from a transcoder's key/values ----

		void color_info_from_transcoder_kvs(texture_color_info& c, bool map_range_key)
		{
			if (!m_pTranscoder_kvs)
				return;
			const basist::key_value_vec& kvs = *m_pTranscoder_kvs;
			basisu::vector<std::string> kw;
			color_info_from_keys(c, [&kvs](const char* pKey, const uint8_t*& pValue, uint32_t& size) -> bool
			{
				for (const basist::key_value& kv : kvs)
					if (!strcmp((const char*)kv.m_key.data(), pKey))
					{
						pValue = kv.m_value.data();
						size = transcoder_kv_raw_size(kv);
						return true;
					}
				return false;
			}, map_range_key, get_texture_container_name(m_info.m_container), kw);
			for (const std::string& w : kw)
				warn(w);
		}

		// ---- init ----

		bool init_internal(std::string& err)
		{
			if (m_data_size > UINT32_MAX)
			{
				err = string_format("the file is %llu bytes: files over 4 GiB aren't supported", (unsigned long long)m_data_size);
				return false;
			}
			const texture_container c = detect_texture_container(m_pData, m_data_size);
			m_info.m_container = c;
			bool ok;
			switch (c)
			{
			case texture_container::cBasis: ok = init_basis(err); break;
			case texture_container::cKTX2: ok = init_ktx2(err); break;
			case texture_container::cDDS: ok = init_dds(err); break;
			case texture_container::cKTX1:
			case texture_container::cASTC:
			case texture_container::cPVR:
				ok = init_reader(err) && finish_reader_route(false, err);
				break;
			default:
				err = "not a .basis, KTX2, DDS, KTX1, .astc or PVR v3 file (unrecognized magic number)";
				ok = false;
				break;
			}
			if (!ok)
				return false;

			// Options that don't apply (plan sections 3.4, 11.9): the profile override only reaches ASTC LDR that texture_file_reader read (not .basis
			// or the Basis families, XUASTC included, whose profile is in the file); the LDR/HDR override only containers that don't say.
			if ((m_params.m_astc_srgb_profile >= 0) && !m_astc_profile_applies)
				warn((m_info.m_astc_hdr == 1) ? "the ASTC decode profile option (sRGB/linear) doesn't apply to ASTC HDR data" :
					"the ASTC decode profile option (sRGB/linear) doesn't apply to this file (only to ASTC LDR in KTX1, KTX2, .astc and PVR files; .basis and "
					"XUASTC files carry their own profile)");
			if ((m_params.m_astc_hdr >= 0) && !m_astc_hdr_applies)
				warn("the ASTC LDR/HDR option doesn't apply to this file (only to ASTC in KTX1, .astc and PVR files)");

			m_info.m_used_transcoder = (m_info.m_route != unpack_route::cReader) && (m_info.m_route != unpack_route::cRawBlocks);
			m_info.m_decode_flags = m_params.m_decode_flags;

			// .basis: the caller's flags go through unchanged, as basisu -unpack passes them. With neither deblocking flag, basisu_transcoder follows the
			// file's DeblockFilterID key exactly as ktx2_transcoder does (key: deblock XUASTC / ASTC LDR blocks; no key: don't).
			// (init_basis() rejected files with a malformed key/value section, so get_deblocking_filter_index() succeeds here.)
			uint32_t basis_deblock_index = 0;
			if ((m_info.m_route == unpack_route::cBasisTranscoder) &&
				(basist::basis_tex_format_is_xuastc_ldr(m_info.m_basis_tex_format) || basist::basis_tex_format_is_astc_ldr(m_info.m_basis_tex_format)) &&
				m_basis.get_deblocking_filter_index(m_pData, (uint32_t)m_data_size, basis_deblock_index))
				note(string_format(".basis: DeblockFilterID %s; with these flags the transcoder will: %s",
					basis_deblock_index ? "present" : "absent",
					m_basis.will_deblock(m_pData, (uint32_t)m_data_size, basist::transcoder_texture_format::cTFRGBA32, m_info.m_decode_flags) ? "deblock" : "not deblock"));
			if (m_info.m_used_transcoder)
			{
				note(string_format("decode flags passed to the transcoder: %s", get_decode_flags_desc(m_info.m_decode_flags).c_str()));
				// Then each set flag and what it does, one note each.
				const std::string lines = get_decode_flags_lines(m_info.m_decode_flags, "  ");
				for (size_t pos = 0; pos < lines.size(); )
				{
					const size_t e = lines.find('\n', pos);
					note(lines.substr(pos, e - pos));
					pos = e + 1;
				}
			}

			if (m_info.m_is_video)
				m_video_next.resize(maximum<uint32_t>(m_info.m_levels, 1));
			note(string_format("route: %s (%s)", get_unpack_route_name(m_info.m_route), get_unpack_route_desc(m_info.m_route)));

			if (resident_bytes() > m_params.m_max_decoded_bytes)
			{
				err = string_format("the file's bookkeeping (%llu bytes) exceeds the %llu byte memory limit", (unsigned long long)resident_bytes(),
					(unsigned long long)m_params.m_max_decoded_bytes);
				return false;
			}
			return true;
		}

		// texture_file_reader; on success its description becomes the info.
		bool init_reader(std::string& err)
		{
			texture_file_params p;
			p.m_max_decoded_bytes = m_params.m_max_decoded_bytes;
			p.m_max_key_value_bytes = m_params.m_max_key_value_bytes;
			p.m_etcpak_dds_format = m_params.m_etcpak_dds_format;
			m_reader_ok = m_reader.init(m_pData, m_data_size, p, err);
			if (!m_reader_ok)
			{
				note(string_format("texture_file_reader rejected the file: %s", err.c_str()));
				add_reader_warnings(true);
				return false;
			}
			note("texture_file_reader accepted the file");
			const texture_file_info& ri = m_reader.get_info();
			m_info.m_format = ri.m_format;
			m_info.m_layout = ri.m_layout;
			m_info.m_format_name = ri.m_format_name;
			m_info.m_native_kind = ri.m_native_kind;
			m_info.m_native_code = ri.m_native_code;
			m_info.m_native_code2 = ri.m_native_code2;
			m_info.m_native_code3 = ri.m_native_code3;
			m_info.m_width = ri.m_width;
			m_info.m_height = ri.m_height;
			m_info.m_levels = ri.m_levels;
			m_info.m_layers = ri.m_layers;
			m_info.m_faces = ri.m_faces;
			m_info.m_is_array = ri.m_is_array;
			m_info.m_is_cubemap = ri.m_is_cubemap;
			m_info.m_srgb = ri.m_srgb;
			m_info.m_srgb_is_guess = ri.m_srgb_is_guess;
			m_info.m_premultiplied = ri.m_premultiplied;
			m_info.m_color = ri.m_color;
			if (ri.m_format == unpack_format::cUncompressed)
			{
				const uncompressed_layout_props props = get_uncompressed_layout_props(ri.m_layout);
				m_info.m_hdr = props.m_hdr && (ri.m_layout.m_kind != numeric_kind::cSNorm);
				m_info.m_alpha = props.m_alpha;
			}
			else
			{
				const unpack_format_info& fi = get_unpack_format_info(ri.m_format);
				m_info.m_hdr = fi.m_hdr;
				m_info.m_alpha = fi.m_can_store_alpha;
			}
			add_reader_warnings(false);
			return true;
		}

		// The reader read the file: ASTC picks its route (scan, rewrap); everything else decodes through the reader unless ktx2_ok (the KTX2
		// transcoder accepted the same file and is to be used).
		bool finish_reader_route(bool transcoder_ok, std::string& err)
		{
			// (Only ktx2_transcoder reads ASTC; dds_transcoder never accepts it.)
			if (unpack_format_is_astc(m_info.m_format))
				return route_astc(transcoder_ok && (m_info.m_container == texture_container::cKTX2), err);
			m_info.m_route = (transcoder_ok && m_params.m_use_transcoder) ? ((m_info.m_container == texture_container::cDDS) ? unpack_route::cDDSTranscoder :
				unpack_route::cKTX2Transcoder) : unpack_route::cReader;
			return true;
		}

		// Plan sections 2.6, 2.7 and 11.1-11.5: the profile, the block scan, and the route of an ASTC texture texture_file_reader read.
		bool route_astc(bool ktx2_ok, std::string& err)
		{
			const texture_file_info& ri = m_reader.get_info();
			const unpack_format_info& fi = get_unpack_format_info(ri.m_format);

			// Scan every block of every image: HDR blocks (the LDR/HDR decision where the container doesn't say) and invalid blocks.
			uint64_t total = 0, hdr_blocks = 0, invalid = 0;
			for (uint32_t i = 0; i < m_reader.get_num_images(); i++)
			{
				texture_image_data d;
				if (!m_reader.get_image_data(i, d, err))
					return false;
				const uint64_t bx = (d.m_width + fi.m_block_width - 1) / fi.m_block_width, by = (d.m_height + fi.m_block_height - 1) / fi.m_block_height;
				const uint64_t row = bx * 16;
				for (uint64_t y = 0; y < by; y++)
				{
					if ((y * d.m_row_pitch + row) > d.m_size)
					{
						err = "ASTC image data is truncated";
						return false;
					}
					astc_scan_result sr;
					scan_astc_blocks(d.m_pData + y * d.m_row_pitch, (size_t)bx, fi.m_block_width, fi.m_block_height, sr);
					total += sr.m_num_blocks;
					hdr_blocks += sr.m_num_hdr;
					invalid += sr.m_num_invalid;
				}
			}

			int hdr;
			if (ri.m_astc_hdr >= 0)
			{
				hdr = ri.m_astc_hdr;
				if ((m_params.m_astc_hdr >= 0) && (m_params.m_astc_hdr != hdr))
				{
					warn(string_format("the ASTC LDR/HDR option is ignored: the container says %s", hdr ? "HDR" : "LDR"));
					m_astc_hdr_applies = true;		// already reported: no second "doesn't apply" warning (U5 review C2)
				}
			}
			else if (m_params.m_astc_hdr >= 0)
			{
				hdr = m_params.m_astc_hdr ? 1 : 0;
				m_astc_hdr_applies = true;
				note(string_format("ASTC profile forced to %s", hdr ? "HDR" : "LDR"));
			}
			else
				hdr = hdr_blocks ? 1 : 0;
			note(string_format("ASTC block scan: %llu blocks, %llu HDR, %llu invalid: %s profile", (unsigned long long)total, (unsigned long long)hdr_blocks,
				(unsigned long long)invalid, hdr ? "HDR" : "LDR"));

			const bool srgb = (m_params.m_astc_srgb_profile >= 0) ? (m_params.m_astc_srgb_profile != 0) : ri.m_srgb;
			m_astc_profile_applies = !hdr;
			m_info.m_astc_hdr = hdr;
			m_info.m_astc_srgb = !hdr && srgb;
			m_info.m_hdr = (hdr != 0);
			// ASTC can store alpha in both profiles (LDR and HDR endpoint modes with alpha, void-extent blocks): -info says so, and this isn't a
			// Basis-family flag, so it never gates the flagged-opaque warning.
			m_info.m_alpha = true;
			// An HDR block (any HDR endpoint mode, or an HDR void-extent: get_astc_block_kind()) is invalid in the LDR profile: the decoder
			// fails it as a whole block (magenta), so this equals the blocks the per-block decode counts invalid.
			const uint64_t bad = invalid + (hdr ? 0 : hdr_blocks);
			m_info.m_astc_invalid_blocks = bad;

			if (bad)
			{
				warn(string_format("%llu of %llu ASTC blocks are invalid for the %s profile%s: decoded per block (invalid blocks are magenta), not through the "
					"transcoder, so no deblocking is applied", (unsigned long long)bad, (unsigned long long)total, hdr ? "HDR" : "LDR",
					(!hdr && hdr_blocks) ? string_format(" (%llu are HDR blocks, which the LDR profile rejects)", (unsigned long long)hdr_blocks).c_str() : ""));
				m_info.m_route = unpack_route::cReader;
				return true;
			}
			if (hdr || !m_params.m_use_transcoder)
				m_info.m_route = (ktx2_ok && m_params.m_use_transcoder) ? unpack_route::cKTX2Transcoder : unpack_route::cReader;
			else if (ktx2_ok && (srgb == ri.m_srgb))
				m_info.m_route = unpack_route::cKTX2Transcoder;
			else
			{
				// The rewrap, unless the texture is beyond ktx2_transcoder's limits (a documented per-block case, with a note). Any other
				// rewrap failure is an internal error (plan section 0.4: no silent fallback).
				const uint64_t payload = astc_payload_bytes();
				if ((ri.m_width > cRewrapMaxDim) || (ri.m_height > cRewrapMaxDim) || (ri.m_levels > cRewrapMaxLevels) || (ri.m_layers > cRewrapMaxLayers) ||
					(payload > (uint64_t)UINT32_MAX - 65536))
				{
					note(string_format("ASTC LDR %ux%u, %u levels, %u layers is beyond ktx2_transcoder's limits (%u pixels, %u levels, %u layers, 4 GiB): decoded "
						"per block, without deblocking", ri.m_width, ri.m_height, ri.m_levels, ri.m_layers, cRewrapMaxDim, cRewrapMaxLevels, cRewrapMaxLayers));
					m_info.m_route = unpack_route::cReader;
					return true;
				}
				if (!build_rewrap(srgb, payload, err))
				{
					err = "the ASTC LDR rewrap failed: " + err;
					return false;
				}
				m_info.m_route = unpack_route::cASTCRewrap;
			}
			// The scan may have decompressed every KTX2 Zstd/ZLIB level into the reader; a transcoder route doesn't need them (plan section 2.9).
			if (m_info.m_route != unpack_route::cReader)
				m_reader.release_decompressed_levels();
			return true;
		}

		// The ASTC payload of every image (16 bytes per block).
		uint64_t astc_payload_bytes() const
		{
			const unpack_format_info& fi = get_unpack_format_info(m_reader.get_info().m_format);
			uint64_t payload = 0;
			for (uint32_t i = 0; i < m_reader.get_num_images(); i++)
			{
				const texture_file_image im = m_reader.get_image(i);
				payload += (uint64_t)((im.m_width + fi.m_block_width - 1) / fi.m_block_width) * ((im.m_height + fi.m_block_height - 1) / fi.m_block_height) * 16;
			}
			return payload;
		}

		// Plan section 2.7: the blocks in an in-memory KTX2 without supercompression. Returns false with err on any failure (all are errors).
		bool build_rewrap(bool srgb, uint64_t payload, std::string& err)
		{
			const texture_file_info& ri = m_reader.get_info();
			const unpack_format_info& fi = get_unpack_format_info(ri.m_format);

			packed_texture tex;
			tex.m_format = cDDSFmtInvalid;
			for (int f = cDDSFmtASTC_4x4; f <= cDDSFmtASTC_12x12; f++)
			{
				uint32_t bw = 0, bh = 0;
				if (dds_output_format_block_dims((dds_output_format)f, bw, bh) && (bw == fi.m_block_width) && (bh == fi.m_block_height))
					tex.m_format = (dds_output_format)f;
			}
			if ((tex.m_format == cDDSFmtInvalid) || m_params.m_test_fail_rewrap)
			{
				err = m_params.m_test_fail_rewrap ? "forced by unpack_params::m_test_fail_rewrap" : "no basisu_pack ASTC format for this block size";
				return false;
			}
			tex.m_width = ri.m_width;
			tex.m_height = ri.m_height;
			tex.m_levels = ri.m_levels;
			tex.m_layers = ri.m_layers;
			tex.m_faces = ri.m_faces;
			tex.m_srgb = srgb;
			// TODO: m_has_alpha left false: harmless while the rewrap only transcodes to RGBA32.
			const int dk = m_reader.find_key_value("DeblockFilterID");
			if (dk >= 0)
			{
				const texture_key_value kv = m_reader.get_key_value((uint32_t)dk);
				tex.m_deblock_filter_id.append(kv.m_pValue, kv.m_value_size);
			}

			// Memory: the copied blocks, write_ktx2_from_packed()'s two level copies and the file it builds (plan section 11.4).
			if ((payload * 4 + 65536) > budget_left())
			{
				err = string_format("it needs about %llu bytes, over the %llu byte memory limit", (unsigned long long)(payload * 4 + 65536),
					(unsigned long long)m_params.m_max_decoded_bytes);
				return false;
			}
			if (!tex.m_subresources.try_resize(m_reader.get_num_images()))
			{
				err = "out of memory";
				return false;
			}
			for (uint32_t layer = 0; layer < ri.m_layers; layer++)
				for (uint32_t face = 0; face < ri.m_faces; face++)
					for (uint32_t level = 0; level < ri.m_levels; level++)
					{
						texture_image_data d;
						if (!m_reader.get_image_data(layer, face, level, d, err))
							return false;
						const uint32_t bx = (d.m_width + fi.m_block_width - 1) / fi.m_block_width, by = (d.m_height + fi.m_block_height - 1) / fi.m_block_height;
						uint8_vec& dst = tex.m_subresources[tex.get_index(layer, face, level)];
						if (!dst.try_reserve((size_t)bx * by * 16))
						{
							err = "out of memory";
							return false;
						}
						for (uint32_t y = 0; y < by; y++)
							dst.append(d.m_pData + (size_t)y * d.m_row_pitch, (size_t)bx * 16);
					}

			ktx2_write_params kp;
			kp.m_zstd = false;		// explicitly: the rewrap is never supercompressed
			kp.m_writer = "basisu_unpack ASTC LDR rewrap";
			std::string e;
			if (!write_ktx2_from_packed(m_rewrap, tex, kp, e))
			{
				err = "write_ktx2_from_packed: " + e;
				return false;
			}
			tex = packed_texture();

			if (!m_rewrap_ktx2.init(m_rewrap.data(), m_rewrap.size_u32()) || !m_rewrap_ktx2.start_transcoding())
			{
				err = "ktx2_transcoder rejected the rewrapped file";
				return false;
			}
			if (!basist::basis_tex_format_is_astc_ldr(m_rewrap_ktx2.get_basis_tex_format()) || (m_rewrap_ktx2.get_block_width() != fi.m_block_width) ||
				(m_rewrap_ktx2.get_block_height() != fi.m_block_height) || (m_rewrap_ktx2.get_levels() != ri.m_levels) || (m_rewrap_ktx2.get_faces() != ri.m_faces) ||
				(maximum<uint32_t>(m_rewrap_ktx2.get_layers(), 1) != ri.m_layers) || (m_rewrap_ktx2.is_srgb() != srgb))
			{
				err = "ktx2_transcoder reads the rewrapped file differently";
				return false;
			}
			note(string_format("ASTC LDR rewrap: %u byte KTX2, vkFormat %s, DeblockFilterID %s", m_rewrap.size_u32(),
				value_and_name(m_rewrap_ktx2.get_vk_format(), get_vk_format_name(m_rewrap_ktx2.get_vk_format())).c_str(), (dk >= 0) ? "copied from the source" : "none"));
			return true;
		}

		bool init_basis(std::string& err)
		{
			const uint32_t size = (uint32_t)m_data_size;
			if (!m_basis.validate_header(m_pData, size))
			{
				// validate_header() also rejects a present but malformed key/value (extended) section: the file is invalid either way.
				err = basis_file_has_malformed_key_values(m_pData, size) ? ".basis: the key/value (extended) section is malformed" : ".basis: invalid header";
				return false;
			}
			if (!m_basis.get_file_info(m_pData, size, m_bfi))
			{
				err = ".basis: corrupt file (header, slice descriptors or checksums)";
				return false;
			}
			const basist::basis_texture_type tt = m_bfi.m_tex_type;
			if (tt == basist::cBASISTexTypeVolume)
			{
				err = ".basis: volume textures aren't supported";
				return false;
			}
			if (tt >= basist::cBASISTexTypeTotal)
			{
				err = string_format(".basis: unknown texture type %u", (uint32_t)tt);
				return false;
			}
			if (!m_basis.start_transcoding(m_pData, size))
			{
				// An ETC1S file that uses global codebooks (kept outside the file) can't be transcoded without them, and they can't be supplied here.
				const basist::basis_file_header* pHdr = reinterpret_cast<const basist::basis_file_header*>(m_pData);
				if (m_bfi.m_etc1s && (((uint32_t)pHdr->m_flags & basist::cBASISHeaderFlagUsesGlobalCodebook) != 0))
					err = ".basis: the ETC1S file uses global codebooks (kept outside the file), which aren't supported";
				else
					err = ".basis: start_transcoding() failed (corrupt codebooks or tables)";
				return false;
			}
			note(string_format("basisu_transcoder accepted the file (%s)", basist::basis_get_tex_format_name(m_bfi.m_tex_format)));
			if (!m_params.m_use_transcoder)
				note("-no_transcoder: .basis files have no fallback reader; using basisu_transcoder");

			const basist::basis_tex_format f = m_bfi.m_tex_format;
			const uint32_t images = m_bfi.m_total_images;
			const uint32_t faces = (tt == basist::cBASISTexTypeCubemapArray) ? 6 : 1;
			if (!images || (images % faces))
			{
				err = string_format(".basis: %u images (a cubemap array needs a multiple of 6)", images);
				return false;
			}

			// (image, level) -> RGB slice, in one pass over the slice list (linear in the file size).
			// ETC1S with alpha: even slices RGB, odd slices alpha. (Other formats have one slice per image level, alpha included.)
			const bool alpha_slices = m_bfi.m_etc1s && m_bfi.m_has_alpha_slices;
			const uint32_t num_slices = m_bfi.m_slice_info.size_u32();
			if (images > num_slices)
			{
				err = ".basis: fewer slices than images";
				return false;
			}
			basisu::vector<uint32_t> counts;
			if (!counts.try_resize(images) || !m_basis_image_first.try_resize(images + 1))
			{
				err = "out of memory";
				return false;
			}
			for (uint32_t s = 0; s < num_slices; s++)
			{
				if (alpha_slices && (s & 1))
					continue;
				const basist::basisu_slice_info& si = m_bfi.m_slice_info[s];
				if (si.m_image_index >= images)
				{
					err = string_format(".basis: slice %u has image index %u (%u images)", s, si.m_image_index, images);
					return false;
				}
				counts[si.m_image_index]++;
			}
			uint32_t total = 0;
			for (uint32_t i = 0; i < images; i++)
			{
				if (!counts[i])
				{
					err = string_format(".basis: image %u has no slices", i);
					return false;
				}
				m_basis_image_first[i] = total;
				total += counts[i];
			}
			m_basis_image_first[images] = total;
			if (!m_basis_level_slice.try_resize(total))
			{
				err = "out of memory";
				return false;
			}
			for (uint32_t i = 0; i < total; i++)
				m_basis_level_slice[i] = UINT32_MAX;
			for (uint32_t s = 0; s < num_slices; s++)
			{
				if (alpha_slices && (s & 1))
					continue;
				const basist::basisu_slice_info& si = m_bfi.m_slice_info[s];
				const uint32_t first = m_basis_image_first[si.m_image_index];
				if ((si.m_level_index >= counts[si.m_image_index]) || (m_basis_level_slice[first + si.m_level_index] != UINT32_MAX) || !si.m_orig_width ||
					!si.m_orig_height)
				{
					err = string_format(".basis: slice %u (image %u, level %u) is a duplicate, out of order or empty", s, si.m_image_index, si.m_level_index);
					return false;
				}
				m_basis_level_slice[first + si.m_level_index] = s;
			}

			m_info.m_has_basis_tex_format = true;
			m_info.m_basis_tex_format = f;
			m_info.m_basis_family = true;
			m_info.m_format = basis_tex_format_to_unpack_format(f);
			m_info.m_format_name = string_format("%s (.basis, basis_tex_format %u)", basist::basis_get_tex_format_name(f), (uint32_t)f);
			m_info.m_native_kind = native_format_kind::cBasisTexFormat;
			m_info.m_native_code = (uint32_t)f;
			m_info.m_faces = faces;
			m_info.m_layers = images / faces;
			m_info.m_is_cubemap = (faces == 6);
			m_info.m_is_video = (tt == basist::cBASISTexTypeVideoFrames);
			m_info.m_is_array = (tt == basist::cBASISTexType2DArray) || (!m_info.m_is_video && (m_info.m_layers > 1));
			m_info.m_us_per_frame = m_bfi.m_us_per_frame;
			m_info.m_srgb = m_bfi.m_srgb;
			m_info.m_y_flipped = m_bfi.m_y_flipped;
			m_info.m_hdr = basist::basis_tex_format_is_hdr(f);
			m_info.m_alpha = m_bfi.m_has_alpha_slices;
			for (uint32_t s = 0; s < num_slices; s++)
				m_info.m_alpha = m_info.m_alpha || m_bfi.m_slice_info[s].m_alpha_flag;
			m_info.m_basis_alpha_flag = m_info.m_alpha;
			// The Basis HDR formats have no alpha by design (the format, not a flag, says so): alpha is reported as no for them.
			m_info.m_alpha = m_info.m_alpha && !m_info.m_hdr;
			if (unpack_format_is_astc(m_info.m_format))
			{
				m_info.m_astc_hdr = m_info.m_hdr ? 1 : 0;
				m_info.m_astc_srgb = !m_info.m_hdr && m_info.m_srgb;
			}

			// Per layer: the cube's faces must agree; m_uniform when every layer matches layer 0.
			m_info.m_levels = counts[0];
			{
				const basist::basisu_slice_info& s0 = m_bfi.m_slice_info[m_basis_level_slice[0]];
				m_info.m_width = s0.m_orig_width;
				m_info.m_height = s0.m_orig_height;
			}
			for (uint32_t i = 0; i < images; i++)
			{
				const uint32_t base = (i / faces) * faces;
				if (counts[i] != counts[base])
				{
					err = string_format(".basis: cubemap faces with different level counts (image %u)", i);
					return false;
				}
				const basist::basisu_slice_info& s = m_bfi.m_slice_info[m_basis_level_slice[m_basis_image_first[i]]];
				if ((counts[i] != m_info.m_levels) || (s.m_orig_width != m_info.m_width) || (s.m_orig_height != m_info.m_height))
					m_info.m_uniform = false;
			}
			if (m_info.m_is_video && (m_info.m_levels > basist::basisu_transcoder_state::cMaxPrevFrameLevels))
			{
				err = string_format(".basis: a video with %u mip levels (the transcoder supports %u)", m_info.m_levels, (uint32_t)basist::basisu_transcoder_state::cMaxPrevFrameLevels);
				return false;
			}
			if (!m_info.m_uniform && m_info.m_is_video)
			{
				err = ".basis: video frames of different sizes";
				return false;
			}
			m_basis_states.resize(m_info.m_is_video ? m_info.m_levels : 1);

			// Key/values (plan sections 17 and 28).
			const basist::basis_file_header* pHdr = reinterpret_cast<const basist::basis_file_header*>(m_pData);
			const uint32_t kv_size = pHdr->m_extended_file_size;
			if (kv_size > kv_limit())
				warn(string_format(".basis: the key/value data is %u bytes, over the %u byte limit: checked (it is well formed) but not read, so no KTXmapRange is applied (raise the "
					"limit with -max_kvd_bytes, or unpack_params::m_max_key_value_bytes)", kv_size, kv_limit()));
			else if (kv_size)
			{
				// validate_header() already checked the section, so this only fails on out of memory: still an error, never ignored.
				if (!m_basis.get_key_values(m_pData, size, m_basis_kvs))
				{
					m_basis_kvs.clear();
					err = ".basis: the key/value (extended) section is malformed";
					return false;
				}
			}
			m_pTranscoder_kvs = &m_basis_kvs;
			color_info_from_transcoder_kvs(m_info.m_color, true);

			// File metadata: basisu_file_info and the header's flags (plan section 16's scope: what the transcoder exposes).
			metadata_list& md = m_metadata;
			md.add_integer("basis.version", m_bfi.m_version, true);
			md.add_integer("basis.header.flags", (uint32_t)pHdr->m_flags, true);
			md.add_integer("basis.tex_type", (uint32_t)tt);
			md.add_string("basis.tex_type_name", basist::basis_get_texture_type_name(tt));
			md.add_integer("basis.us_per_frame", m_bfi.m_us_per_frame);
			md.add_integer("basis.userdata0", m_bfi.m_userdata0, true);
			md.add_integer("basis.userdata1", m_bfi.m_userdata1, true);
			md.add_integer("basis.total_images", m_bfi.m_total_images);
			md.add_integer("basis.total_slices", num_slices);
			md.add_integer("basis.total_header_size", m_bfi.m_total_header_size);
			md.add_integer("basis.block_width", m_bfi.m_block_width);
			md.add_integer("basis.block_height", m_bfi.m_block_height);
			md.add_integer("basis.has_alpha_slices", m_bfi.m_has_alpha_slices ? 1 : 0);
			md.add_integer("basis.uses_global_codebooks", ((uint32_t)pHdr->m_flags & basist::cBASISHeaderFlagUsesGlobalCodebook) ? 1 : 0);
			md.add_integer("basis.total_endpoints", m_bfi.m_total_endpoints);
			md.add_integer("basis.endpoint_codebook_ofs", m_bfi.m_endpoint_codebook_ofs);
			md.add_integer("basis.endpoint_codebook_size", m_bfi.m_endpoint_codebook_size);
			md.add_integer("basis.total_selectors", m_bfi.m_total_selectors);
			md.add_integer("basis.selector_codebook_ofs", m_bfi.m_selector_codebook_ofs);
			md.add_integer("basis.selector_codebook_size", m_bfi.m_selector_codebook_size);
			md.add_integer("basis.tables_ofs", m_bfi.m_tables_ofs);
			md.add_integer("basis.tables_size", m_bfi.m_tables_size);
			md.add_integer("basis.slices_size", m_bfi.m_slices_size);
			md.add_integer("basis.key_value_ofs", (uint32_t)pHdr->m_extended_file_ofs);
			md.add_integer("basis.key_value_size", kv_size);

			m_info.m_route = unpack_route::cBasisTranscoder;
			return true;
		}

		bool init_ktx2(std::string& err)
		{
			const uint32_t size = (uint32_t)m_data_size;
			if (!m_ktx2.init(m_pData, size))
				note("ktx2_transcoder::init() rejected the file");
			else if (!m_ktx2.start_transcoding())
			{
				note("ktx2_transcoder::start_transcoding() rejected the file");
				m_ktx2.clear();
			}
			else
			{
				m_ktx2_ok = true;
				note(string_format("ktx2_transcoder accepted the file (%s)", basist::basis_get_tex_format_name(m_ktx2.get_basis_tex_format())));
			}

			std::string reader_err;
			init_reader(reader_err);

			if (m_ktx2_ok)
			{
				m_info.m_has_basis_tex_format = true;
				m_info.m_basis_tex_format = m_ktx2.get_basis_tex_format();
			}

			if (m_reader_ok)
			{
				if (m_ktx2_ok)
				{
					// Both read it: they must agree on the structure (else the reader's view wins, with a warning).
					const texture_file_info& ri = m_reader.get_info();
					if ((m_ktx2.get_width() != ri.m_width) || (m_ktx2.get_height() != ri.m_height) || (maximum<uint32_t>(m_ktx2.get_levels(), 1) != ri.m_levels) ||
						(maximum<uint32_t>(m_ktx2.get_layers(), 1) != ri.m_layers) || (m_ktx2.get_faces() != ri.m_faces))
					{
						warn("KTX2: ktx2_transcoder and texture_file_reader disagree on the structure: using texture_file_reader");
						m_ktx2_ok = false;
						m_ktx2.clear();
					}
				}
				if (m_ktx2_ok)
					m_ktx2_states.resize(1);
				if (!finish_reader_route(m_ktx2_ok, err))
					return false;

				// Key/value data over the limit (U5 review C3): texture_file_reader checked it for errors but didn't keep its entries, so this file's
				// info has no keys (no KTXmapRange, orientation or swizzle), but when ktx2_transcoder decodes the file it still reads the file's own keys (DeblockFilterID). Say so.
				if (m_ktx2_ok && (m_info.m_route == unpack_route::cKTX2Transcoder))
				{
					const uint32_t kvd_len = m_ktx2.get_header().m_kvd_byte_length;
					if (kvd_len > kv_limit())
					{
						const std::string prefix("KTX2: the key/value data is ");
						const std::string msg = string_format("KTX2: the key/value data is %u bytes, over the %u byte limit: checked for errors, but not kept or listed (so no "
							"KTXmapRange, orientation or swizzle from it), though ktx2_transcoder still reads it when decoding (e.g. DeblockFilterID). Raise the "
							"limit with -max_kvd_bytes, or unpack_params::m_max_key_value_bytes", kvd_len, kv_limit());
						bool replaced = false;
						for (uint32_t i = 0; (i < m_warnings.size()) && !replaced; i++)
						{
							if (!m_warning_is_workaround[i] && (m_warnings[i].compare(0, prefix.size(), prefix) == 0))
							{
								m_warnings[i] = msg;
								replaced = true;
							}
						}
						if (!replaced)
							warn(msg);
					}
				}
				return true;
			}

			if (!m_ktx2_ok)
			{
				err = reader_err;
				return false;
			}
			if (!m_params.m_use_transcoder)
				note("-no_transcoder: texture_file_reader can't read this file; using ktx2_transcoder");

			// A file only the transcoder reads (the Basis families, or a standard format the reader rejects).
			const basist::basis_tex_format f = m_ktx2.get_basis_tex_format();
			m_info.m_basis_family = !basist::basis_tex_format_is_bc(f) && !basist::basis_tex_format_is_astc_ldr(f) && !basist::basis_tex_format_is_std_astc_hdr(f);
			m_info.m_format = basis_tex_format_to_unpack_format(f);
			if ((m_info.m_format == unpack_format::cBC1) && ((m_ktx2.get_vk_format() == 131) || (m_ktx2.get_vk_format() == 132)))
				m_info.m_format = unpack_format::cBC1_RGB;		// VK_FORMAT_BC1_RGB_*: index 3 of a 3-color block is opaque black (plan section 2.8)
			m_info.m_format_name = string_format("%s (KTX2, vkFormat %s, supercompressionScheme %s)", basist::basis_get_tex_format_name(f),
				value_and_name(m_ktx2.get_vk_format(), get_vk_format_name(m_ktx2.get_vk_format())).c_str(),
				value_and_name((uint32_t)m_ktx2.get_header().m_supercompression_scheme,
					get_ktx2_supercompression_name((uint32_t)m_ktx2.get_header().m_supercompression_scheme)).c_str());
			m_info.m_native_kind = native_format_kind::cBasisTexFormat;
			m_info.m_native_code = (uint32_t)f;
			m_info.m_native_code2 = m_ktx2.get_vk_format();
			m_info.m_width = m_ktx2.get_width();
			m_info.m_height = m_ktx2.get_height();
			m_info.m_levels = maximum<uint32_t>(m_ktx2.get_levels(), 1);
			m_info.m_layers = maximum<uint32_t>(m_ktx2.get_layers(), 1);
			m_info.m_faces = m_ktx2.get_faces();
			m_info.m_is_array = (m_ktx2.get_layers() != 0);
			m_info.m_is_cubemap = (m_info.m_faces == 6);
			m_info.m_is_video = m_ktx2.is_video();
			m_info.m_srgb = m_ktx2.is_srgb();
			m_info.m_premultiplied = (m_ktx2.get_dfd_flags() & 1) != 0;
			m_info.m_hdr = m_ktx2.is_hdr();
			m_info.m_basis_alpha_flag = (m_ktx2.get_has_alpha() != 0);
			// HDR: no alpha because of the format (basisu's HDR formats have none by design), not because the file's alpha flag says so.
			m_info.m_alpha = m_info.m_basis_alpha_flag && !m_info.m_hdr;
			if (unpack_format_is_astc(m_info.m_format))
			{
				m_info.m_astc_hdr = m_info.m_hdr ? 1 : 0;
				m_info.m_astc_srgb = !m_info.m_hdr && m_info.m_srgb;
			}

			texture_color_info& c = m_info.m_color;
			c.m_has_dfd = true;
			// The DFD basic block's word 3 fields (ktx2_df_color_primaries has a fixed uint32_t underlying type since a44d8713, so any stored byte is
			// a valid value).
			c.m_dfd_color_model = m_ktx2.get_dfd_color_model();
			c.m_dfd_color_primaries = (uint32_t)m_ktx2.get_dfd_color_primaries();
			c.m_dfd_transfer_function = m_ktx2.get_dfd_transfer_func();
			c.m_dfd_flags = m_ktx2.get_dfd_flags();

			// ktx2_transcoder::init() parsed every key/value, whatever their size, and its decode follows DeblockFilterID: the color info (map range,
			// deblocking) comes from them in every case, so decode and info agree; over the limit only the list is withheld (plan section 28).
			m_pTranscoder_kvs = &m_ktx2.get_key_values();
			color_info_from_transcoder_kvs(c, true);
			const uint32_t kvd_len = m_ktx2.get_header().m_kvd_byte_length;
			m_list_transcoder_kvs = (kvd_len <= kv_limit());
			if (!m_list_transcoder_kvs)
				warn(string_format("KTX2: the key/value data is %u bytes, over the %u byte limit: not listed (ktx2_transcoder read it; map range and deblocking "
					"still follow it). Raise the limit with -max_kvd_bytes, or unpack_params::m_max_key_value_bytes", kvd_len, kv_limit()));

			m_ktx2_states.resize(m_info.m_is_video ? m_info.m_levels : 1);

			// File metadata: the header and DFD fields ktx2_transcoder exposes (plan section 16's scope).
			const basist::ktx2_header& h = m_ktx2.get_header();
			metadata_list& md = m_metadata;
			md.add_integer("ktx2.typeSize", (uint32_t)h.m_type_size);
			md.add_integer("ktx2.layerCount", (uint32_t)h.m_layer_count);
			md.add_integer("ktx2.levelCount", (uint32_t)h.m_level_count);
			md.add_integer("ktx2.supercompressionScheme", (uint32_t)h.m_supercompression_scheme);
			md.add_integer("ktx2.dfdByteOffset", (uint32_t)h.m_dfd_byte_offset);
			md.add_integer("ktx2.dfdByteLength", (uint32_t)h.m_dfd_byte_length);
			md.add_integer("ktx2.kvdByteOffset", (uint32_t)h.m_kvd_byte_offset);
			md.add_integer("ktx2.kvdByteLength", (uint32_t)h.m_kvd_byte_length);
			md.add_integer("ktx2.sgdByteOffset", (int64_t)h.m_sgd_byte_offset.get_uint64());
			md.add_integer("ktx2.sgdByteLength", (int64_t)h.m_sgd_byte_length.get_uint64());
			md.add_integer("ktx2.dfd.numSamples", m_ktx2.get_dfd_total_samples());
			// Sample channel IDs as the file stores them, from the DFD bytes (get_dfd_channel_id0/1() are set only for the Basis families: other
			// formats keep a default). Sample n's first word is DFD word 7 + 4 * n.
			md.add_integer("ktx2.dfd.channelId0", (dfd_word(7) >> 24) & 0xF);
			if (m_ktx2.get_dfd_total_samples() > 1)
				md.add_integer("ktx2.dfd.channelId1", (dfd_word(11) >> 24) & 0xF);
			if (m_ktx2.is_etc1s())
			{
				const basist::ktx2_etc1s_global_data_header& g = m_ktx2.get_etc1s_header();
				md.add_integer("ktx2.etc1s.endpointCount", (uint32_t)g.m_endpoint_count);
				md.add_integer("ktx2.etc1s.selectorCount", (uint32_t)g.m_selector_count);
				md.add_integer("ktx2.etc1s.endpointsByteLength", (uint32_t)g.m_endpoints_byte_length);
				md.add_integer("ktx2.etc1s.selectorsByteLength", (uint32_t)g.m_selectors_byte_length);
				md.add_integer("ktx2.etc1s.tablesByteLength", (uint32_t)g.m_tables_byte_length);
				md.add_integer("ktx2.etc1s.extendedByteLength", (uint32_t)g.m_extended_byte_length);
			}
			if (m_ktx2.get_ldr_hdr_upconversion_nit_multiplier() != 0.0f)
				md.add_float("ktx2.ldr_hdr_upconversion_nit_multiplier", m_ktx2.get_ldr_hdr_upconversion_nit_multiplier());

			m_info.m_route = unpack_route::cKTX2Transcoder;
			return scan_transcoder_astc(err);
		}

		// Plan section 11.1 for ASTC that only ktx2_transcoder reads (e.g. a KTX2 with a UASTC HDR 4x4 DFD): scan its raw blocks; any invalid block
		// (or an HDR block in the LDR profile) sends the texture to the per-block route (cRawBlocks), magenta blocks counted, as for every other
		// container, instead of failing the transcode.
		bool scan_transcoder_astc(std::string& err)
		{
			if (!unpack_format_is_astc(m_info.m_format))
				return true;
			const unpack_format_info& fi = get_unpack_format_info(m_info.m_format);
			uint64_t total = 0, hdr_blocks = 0, invalid = 0;
			for (uint32_t layer = 0; layer < m_info.m_layers; layer++)
				for (uint32_t face = 0; face < m_info.m_faces; face++)
					for (uint32_t level = 0; level < m_info.m_levels; level++)
					{
						texture_image_data d;
						if (!get_image_data_internal(layer, face, level, d, err))
							return false;
						if (d.m_format != m_info.m_format)
							return true;		// not plain blocks: leave it to the transcoder
						astc_scan_result sr;
						scan_astc_blocks(d.m_pData, d.m_size / 16, fi.m_block_width, fi.m_block_height, sr);
						total += sr.m_num_blocks;
						hdr_blocks += sr.m_num_hdr;
						invalid += sr.m_num_invalid;
					}
			// An HDR block is invalid in the LDR profile (whole block magenta), as in route_astc().
			const uint64_t bad = invalid + (m_info.m_hdr ? 0 : hdr_blocks);
			m_info.m_astc_invalid_blocks = bad;
			note(string_format("ASTC block scan: %llu blocks, %llu HDR, %llu invalid", (unsigned long long)total, (unsigned long long)hdr_blocks,
				(unsigned long long)invalid));
			if (bad)
			{
				warn(string_format("%llu of %llu ASTC blocks are invalid for the %s profile: decoded per block (invalid blocks are magenta), not through the "
					"transcoder, so no deblocking is applied", (unsigned long long)bad, (unsigned long long)total, m_info.m_hdr ? "HDR" : "LDR"));
				m_info.m_route = unpack_route::cRawBlocks;
			}
			// The decompressed Zstd levels of the scan aren't needed by the transcoder route.
			if (m_info.m_container == texture_container::cKTX2)
			{
				m_level_data.clear();
				m_level_data_bytes = 0;
			}
			return true;
		}

		// Word i (little-endian) of the file's DFD (including its dfdTotalSize word 0), or 0 past its end.
		uint32_t dfd_word(uint32_t i) const
		{
			const basisu::uint8_vec& d = m_ktx2.get_dfd();
			if (((uint64_t)i * 4 + 4) > d.size())
				return 0;
			const uint8_t* p = &d[i * 4];
			return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
		}

		bool init_dds(std::string& err)
		{
			const uint32_t size = (uint32_t)m_data_size;
			if (!m_dds.init(m_pData, size) || !m_dds.start_transcoding())
			{
				note("dds_transcoder::init() rejected the file");
				m_dds.clear();
			}
			else
			{
				m_dds_ok = true;
				note(string_format("dds_transcoder accepted the file (%s)", basist::basis_get_format_name(m_dds.get_format())));
			}

			std::string reader_err;
			init_reader(reader_err);
			if (m_reader_ok)
			{
				if (m_dds_ok)
				{
					const texture_file_info& ri = m_reader.get_info();
					if ((m_dds.get_width() != ri.m_width) || (m_dds.get_height() != ri.m_height) || (m_dds.get_levels() != ri.m_levels) ||
						(maximum<uint32_t>(m_dds.get_layers(), 1) != ri.m_layers) || (m_dds.get_faces() != ri.m_faces))
					{
						warn("DDS: dds_transcoder and texture_file_reader disagree on the structure: using texture_file_reader");
						m_dds_ok = false;
						m_dds.clear();
					}
				}
				return finish_reader_route(m_dds_ok, err);
			}
			// The reader's leniency matches dds_transcoder's, so a file only dds_transcoder reads would be a reader bug: fail with the reader's error.
			if (m_dds_ok)
				note("dds_transcoder accepted a file texture_file_reader rejected");
			err = reader_err;
			return false;
		}

		// ---- Decoding ----

		// Sets an image's description after a transcoder decoded it (what unpack_image_data() would set for the same format). Labels only:
		// the transcoder's alpha stays in the image (HDR included), and the writer outputs it when it isn't opaque.
		void set_transcoded_props(unpacked_image& img, bool hdr) const
		{
			const unpack_format fmt = m_info.m_format;
			if (hdr)
			{
				// Standard ASTC HDR can store alpha (as unpack_image_data() labels it); the Basis HDR formats (UASTC HDR 4x4, ASTC HDR 6x6/6x6i) and
				// the rest (BC6H, float) have none here.
				img.m_channels = channel_set::cRGB;
				img.m_alpha_stored = unpack_format_is_astc(fmt) && !m_info.m_basis_family;
				img.m_hdr = true;
				for (uint32_t i = 0; i < 4; i++)
					img.m_channel_bits[i] = 16;
				return;
			}
			if ((fmt == unpack_format::cInvalid) || (fmt == unpack_format::cUASTC_4x4) || unpack_format_is_astc(fmt))
			{
				// The Basis families and ASTC LDR: RGB or RGBA by the file's alpha.
				img.m_channels = (m_info.m_alpha || unpack_format_is_astc(fmt)) ? channel_set::cRGBA : channel_set::cRGB;
				img.m_alpha_stored = m_info.m_alpha || unpack_format_is_astc(fmt);
				return;
			}
			if (fmt == unpack_format::cUncompressed)
			{
				const uncompressed_layout_props props = get_uncompressed_layout_props(m_info.m_layout);
				img.m_channels = props.m_channels;
				img.m_alpha_stored = props.m_alpha;
				for (uint32_t i = 0; i < 4; i++)
					img.m_channel_bits[i] = props.m_channel_bits[i];
				return;
			}
			const unpack_format_info& fi = get_unpack_format_info(fmt);
			img.m_channels = fi.m_channels;
			img.m_alpha_stored = fi.m_can_store_alpha;
		}

		// One transcoder call into img: RGBA32 (LDR) or RGBA_HALF (HDR), width x height pixels.
		template<typename F>
		bool transcode_into(F&& fn, uint32_t w, uint32_t h, bool hdr, unpacked_image& img, std::string& err, const char* pWhat, uint64_t extra_bytes = 0)
		{
			img.clear();
			if (!w || !h || (((uint64_t)w * h) > UINT32_MAX))
			{
				err = string_format("%s: invalid image size %ux%u", pWhat, w, h);
				return false;
			}
			const uint64_t pixels = (uint64_t)w * h;
			const uint64_t bytes = pixels * (hdr ? (16 + 8) : 4) + extra_bytes;
			if (bytes > budget_left())
			{
				err = string_format("decoding the %ux%u image needs %llu bytes, over the %llu byte memory limit", w, h, (unsigned long long)bytes,
					(unsigned long long)m_params.m_max_decoded_bytes);
				return false;
			}
			if (!img.alloc(hdr ? unpacked_kind::cFloat : unpacked_kind::cLDR8, w, h))
			{
				err = string_format("out of memory allocating a %ux%u image", w, h);
				return false;
			}
			if (!hdr)
			{
				if (!fn(img.m_ldr.get_ptr(), (uint32_t)pixels, basist::transcoder_texture_format::cTFRGBA32))
				{
					img.clear();
					err = string_format("%s failed transcoding to RGBA32 (corrupt or unsupported data)", pWhat);
					return false;
				}
			}
			else
			{
				basisu::vector<basist::half_float> halfs;
				if (((pixels * 4 * sizeof(basist::half_float)) > (uint64_t)(SIZE_MAX / 2)) || !halfs.try_resize((size_t)pixels * 4))
				{
					img.clear();
					err = string_format("out of memory allocating a %ux%u image", w, h);
					return false;
				}
				if (!fn(halfs.data(), (uint32_t)pixels, basist::transcoder_texture_format::cTFRGBA_HALF))
				{
					img.clear();
					err = string_format("%s failed transcoding to RGBA_HALF (corrupt or unsupported data)", pWhat);
					return false;
				}
				vec4F* pDst = img.m_float.get_ptr();
				for (size_t i = 0; i < (size_t)pixels; i++)
					for (uint32_t c = 0; c < 4; c++)
						pDst[i][c] = basist::half_to_float(halfs[i * 4 + c]);
			}
			set_transcoded_props(img, hdr);
			return true;
		}

		// Video: frames of a level decode in order through that level's state (plan section 11.8).
		template<typename F>
		bool decode_video(uint32_t frame, uint32_t level, F&& decode_frame, unpacked_image& img, std::string& err)
		{
			uint32_t& next = m_video_next[level];
			auto reset = [&]()
			{
				next = 0;
				if (m_info.m_route == unpack_route::cBasisTranscoder)
					m_basis_states[level].clear();
				else
					m_ktx2_states[level].clear();
			};
			if (frame < next)
				reset();
			while (next < frame)
			{
				unpacked_image tmp;
				if (!decode_frame(next, tmp, err))
				{
					reset();
					return false;
				}
				next++;
			}
			if (!decode_frame(frame, img, err))
			{
				reset();
				return false;
			}
			next = frame + 1;
			return true;
		}

		void apply_map_range(unpacked_image& img)
		{
			const texture_color_info& c = m_info.m_color;
			if (!m_params.m_apply_map_range || !c.m_has_map_range || (img.m_kind != unpacked_kind::cFloat) || !img.m_hdr || img.m_snorm)
				return;
			const float s = c.m_map_range_scale, o = c.m_map_range_offset;
			if (!m_map_range_noted)
			{
				note(string_format("KTXmapRange applied to RGB: scale %.9g, offset %.9g", s, o));
				m_map_range_noted = true;
			}
			if ((s == 1.0f) && (o == 0.0f))
				return;
			vec4F* p = img.m_float.get_ptr();
			const size_t n = (size_t)img.m_width * img.m_height;
			for (size_t i = 0; i < n; i++)
				for (uint32_t ch = 0; ch < 3; ch++)
					p[i][ch] = p[i][ch] * s + o;
		}

		unpack_decode_options reader_decode_options() const
		{
			unpack_decode_options o;
			o.m_astc_hdr = unpack_format_is_astc(m_info.m_format) ? m_info.m_astc_hdr : -1;
			o.m_astc_srgb = m_info.m_astc_srgb;
			o.m_max_decoded_bytes = budget_left();
			return o;
		}

		bool unpack(uint32_t layer, uint32_t face, uint32_t level, unpacked_image& img, std::string& err)
		{
			err.clear();
			img.clear();
			if (!valid_coords(layer, face, level))
			{
				BASISU_ASSERT_CALLER_ERROR();
				err = "texture_unpacker::unpack: image out of range (or no file)";
				return false;
			}
			uint32_t w = 0, h = 0;
			if (!get_image_size(layer, face, level, w, h))
			{
				err = "texture_unpacker::unpack: can't get the image's size";
				return false;
			}
			const bool hdr = m_info.m_hdr;
			bool ok = false;
			switch (m_info.m_route)
			{
			case unpack_route::cReader:
			case unpack_route::cRawBlocks:
			{
				texture_image_data d;
				if (!(m_reader_ok ? m_reader.get_image_data(layer, face, level, d, err) : get_image_data(layer, face, level, d, err)))
					return false;
				ok = unpack_image_data(d.m_format, (d.m_format == unpack_format::cUncompressed) ? &d.m_layout : nullptr, d.m_pData, d.m_size, d.m_width, d.m_height,
					d.m_row_pitch, reader_decode_options(), img, err);
				break;
			}
			case unpack_route::cBasisTranscoder:
			{
				auto frame_fn = [&](uint32_t frame, unpacked_image& out, std::string& e) -> bool
				{
					const uint32_t image = frame * m_info.m_faces + face;
					basist::basisu_transcoder_state& st = m_basis_states[m_info.m_is_video ? level : 0];
					uint32_t fw = 0, fh = 0;
					get_image_size(frame, face, level, fw, fh);
					return transcode_into([&](void* pOut, uint32_t n, basist::transcoder_texture_format tf)
						{ return m_basis.transcode_image_level(m_pData, (uint32_t)m_data_size, image, level, pOut, n, tf, m_info.m_decode_flags, 0, &st, 0,
							m_params.m_transcode_channel0, m_params.m_transcode_channel1); },
						fw, fh, hdr, out, e, "basisu_transcoder");
				};
				ok = m_info.m_is_video ? decode_video(layer, level, frame_fn, img, err) : frame_fn(layer, img, err);
				break;
			}
			case unpack_route::cKTX2Transcoder:
			{
				auto frame_fn = [&](uint32_t frame, unpacked_image& out, std::string& e) -> bool
				{
					basist::ktx2_transcoder_state& st = m_ktx2_states[m_info.m_is_video ? level : 0];
					return transcode_into([&](void* pOut, uint32_t n, basist::transcoder_texture_format tf)
						{ return m_ktx2.transcode_image_level(level, frame, face, pOut, n, tf, m_info.m_decode_flags, 0, 0,
							m_params.m_transcode_channel0, m_params.m_transcode_channel1, &st); },
						w, h, hdr, out, e, "ktx2_transcoder", ktx2_level_cache_bytes(level));
				};
				ok = m_info.m_is_video ? decode_video(layer, level, frame_fn, img, err) : frame_fn(layer, img, err);
				break;
			}
			case unpack_route::cASTCRewrap:
				ok = transcode_into([&](void* pOut, uint32_t n, basist::transcoder_texture_format tf)
					{ return m_rewrap_ktx2.transcode_image_level(level, layer, face, pOut, n, tf, m_info.m_decode_flags, 0, 0,
						m_params.m_transcode_channel0, m_params.m_transcode_channel1, &m_rewrap_state); },
					w, h, false, img, err, "ktx2_transcoder (ASTC LDR rewrap)");
				break;
			case unpack_route::cDDSTranscoder:
				ok = transcode_into([&](void* pOut, uint32_t n, basist::transcoder_texture_format tf)
					{ return m_dds.transcode_image_level(level, m_dds.get_layers() ? layer : 0, face, pOut, n, tf, m_info.m_decode_flags, 0, 0,
						m_params.m_transcode_channel0, m_params.m_transcode_channel1); },
					w, h, hdr, img, err, "dds_transcoder");
				break;
			default:
				err = "texture_unpacker: no route";
				break;
			}
			if (!ok)
			{
				if (err.empty())
					err = "decode failed";
				err = string_format("layer %u face %u level %u: %s", layer, face, level, err.c_str());
				return false;
			}
			apply_map_range(img);
			return true;
		}

		// ktx2_transcoder's per-image tables (ETC1S image descs, slice offset/length descs): level-major, then layer, then face.
		uint32_t ktx2_image_index(uint32_t layer, uint32_t face, uint32_t level) const
		{
			return (level * m_info.m_layers + layer) * m_info.m_faces + face;
		}

		// A Zstd KTX2 level the transcoder state caches whole while decoding it (counted with the image).
		uint64_t ktx2_level_cache_bytes(uint32_t level) const
		{
			if ((uint32_t)m_ktx2.get_header().m_supercompression_scheme != basist::KTX2_SS_ZSTANDARD)
				return 0;
			return m_ktx2.get_level_index()[level].m_uncompressed_byte_length.get_uint64();
		}

		// The decoded size of one image (for unpack_all()'s budget check).
		uint64_t decoded_size(uint32_t w, uint32_t h) const
		{
			unpacked_kind k = unpacked_kind::cLDR8;
			if ((m_info.m_route == unpack_route::cReader) || (m_info.m_route == unpack_route::cRawBlocks))
			{
				if (m_info.m_format == unpack_format::cUncompressed)
					k = get_uncompressed_layout_props(m_info.m_layout).m_kind;
				else
					k = (m_info.m_astc_hdr == 1) ? unpacked_kind::cFloat : get_unpack_format_info(m_info.m_format).m_unpacked_kind;
			}
			else if (m_info.m_hdr)
				k = unpacked_kind::cFloat;
			return (uint64_t)w * h * unpacked_image::get_bytes_per_pixel(k);
		}

		uint32_t get_num_images() const
		{
			if (!m_valid)
				return 0;
			if (m_info.m_route == unpack_route::cBasisTranscoder)
				return m_basis_image_first.back();
			return m_info.m_layers * m_info.m_faces * m_info.m_levels;
		}

		bool get_image_coords(uint32_t index, uint32_t& layer, uint32_t& face, uint32_t& level) const
		{
			layer = face = level = 0;
			if (index >= get_num_images())
				return false;
			if (m_info.m_route == unpack_route::cBasisTranscoder)
			{
				// image = layer * faces + face; m_basis_image_first is sorted: binary search.
				uint32_t lo = 0, hi = m_basis_image_first.size_u32() - 1;
				while (hi - lo > 1)
				{
					const uint32_t mid = (lo + hi) / 2;
					if (m_basis_image_first[mid] <= index)
						lo = mid;
					else
						hi = mid;
				}
				layer = lo / m_info.m_faces;
				face = lo % m_info.m_faces;
				level = index - m_basis_image_first[lo];
				return true;
			}
			level = index % m_info.m_levels;
			face = (index / m_info.m_levels) % m_info.m_faces;
			layer = index / (m_info.m_levels * m_info.m_faces);
			return true;
		}

		bool unpack_all(basisu::vector<unpacked_subresource>& out, std::string& err)
		{
			out.clear();
			err.clear();
			if (!m_valid)
			{
				BASISU_ASSERT_CALLER_ERROR();
				err = "texture_unpacker::unpack_all: no file";
				return false;
			}
			const uint32_t n = get_num_images();
			uint64_t total = 0;
			for (uint32_t i = 0; i < n; i++)
			{
				uint32_t layer, face, level, w, h;
				get_image_coords(i, layer, face, level);
				get_image_size(layer, face, level, w, h);
				total += decoded_size(w, h);
			}
			if (total > budget_left())
			{
				err = string_format("decoding all %u images needs %llu bytes, over the %llu byte memory limit", n, (unsigned long long)total,
					(unsigned long long)m_params.m_max_decoded_bytes);
				return false;
			}
			if (!out.try_resize(n))
			{
				err = "out of memory";
				return false;
			}
			for (uint32_t i = 0; i < n; i++)
				get_image_coords(i, out[i].m_layer, out[i].m_face, out[i].m_level);

			uint32_t threads = minimum<uint32_t>(m_params.m_max_threads, n);
#if defined(__wasi__) && !BASISU_WASI_THREADS
			// Single threaded WASI build: job_pool can't create threads.
			threads = 1;
#endif
			if ((m_info.m_route == unpack_route::cReader) && (threads > 1))
			{
				// Parallel, with the library's own job_pool (never the transcoder's). The reader isn't thread safe: every image's data (and so
				// every decompressed level) is fetched first, then only unpack_image_data(), which is, runs in the tasks.
				basisu::vector<texture_image_data> views(n);
				for (uint32_t i = 0; i < n; i++)
					if (!m_reader.get_image_data(out[i].m_layer, out[i].m_face, out[i].m_level, views[i], err))
					{
						out.clear();
						return false;
					}
				const unpack_decode_options opts = reader_decode_options();
				basisu::vector<std::string> errs(n);
				basisu::vector<uint8_t> oks(n);
				{
					job_pool pool(threads);
					for (uint32_t i = 0; i < n; i++)
					{
						pool.add_job([&, i]()
						{
							const texture_image_data& d = views[i];
							oks[i] = unpack_image_data(d.m_format, (d.m_format == unpack_format::cUncompressed) ? &d.m_layout : nullptr, d.m_pData, d.m_size,
								d.m_width, d.m_height, d.m_row_pitch, opts, out[i].m_image, errs[i]) ? 1 : 0;
						});
					}
					pool.wait_for_all();
				}
				for (uint32_t i = 0; i < n; i++)
				{
					if (!oks[i])
					{
						err = string_format("layer %u face %u level %u: %s", out[i].m_layer, out[i].m_face, out[i].m_level, errs[i].c_str());
						out.clear();
						return false;
					}
					apply_map_range(out[i].m_image);
				}
				return true;
			}

			// Sequential (the transcoder paths always: one transcoder, one state; video frames in order). The images already decoded are taken
			// from the budget each further unpack() checks.
			m_reserved_bytes = 0;
			for (uint32_t i = 0; i < n; i++)
			{
				const bool ok = unpack(out[i].m_layer, out[i].m_face, out[i].m_level, out[i].m_image, err);
				m_reserved_bytes += decoded_size(out[i].m_image.m_width, out[i].m_image.m_height);
				if (!ok)
				{
					m_reserved_bytes = 0;
					out.clear();
					return false;
				}
			}
			m_reserved_bytes = 0;
			return true;
		}

		// ---- Raw data and per-image metadata ----

		// KTX2 Basis family with Zstd: a level's decompressed data, cached (counted in the budget).
		bool get_ktx2_level_data(uint32_t level, const uint8_t*& pData, uint64_t& size, std::string& err)
		{
			const basist::ktx2_level_index& li = m_ktx2.get_level_index()[level];
			const uint64_t ofs = li.m_byte_offset.get_uint64(), len = li.m_byte_length.get_uint64();
			if ((ofs > m_data_size) || (len > m_data_size - ofs))
			{
				err = "KTX2: level data out of range";
				return false;
			}
			if ((uint32_t)m_ktx2.get_header().m_supercompression_scheme != basist::KTX2_SS_ZSTANDARD)
			{
				pData = m_pData + ofs;
				size = len;
				return true;
			}
			if (m_level_data.size() != m_info.m_levels)
				m_level_data.resize(m_info.m_levels);
			uint8_vec& buf = m_level_data[level];
			const uint64_t ulen = li.m_uncompressed_byte_length.get_uint64();
			if (buf.size() != ulen)
			{
				if (!ulen || (ulen > budget_left()) || (ulen > (uint64_t)SIZE_MAX / 2) || !buf.try_resize((size_t)ulen))
				{
					err = string_format("KTX2: decompressing level %u (%llu bytes): over the memory limit or out of memory", level, (unsigned long long)ulen);
					buf.clear();
					return false;
				}
				std::string e;
				if (!decompress_ktx2_level(basist::KTX2_SS_ZSTANDARD, m_pData + ofs, (size_t)len, buf.data(), buf.size(), e))
				{
					err = string_format("KTX2: level %u: %s", level, e.c_str());
					buf.clear();
					return false;
				}
				m_level_data_bytes += buf.size();
			}
			pData = buf.data();
			size = buf.size();
			return true;
		}

		bool get_image_data(uint32_t layer, uint32_t face, uint32_t level, texture_image_data& d, std::string& err)
		{
			d = texture_image_data();
			err.clear();
			if (!valid_coords(layer, face, level))
			{
				BASISU_ASSERT_CALLER_ERROR();
				err = "texture_unpacker::get_image_data: image out of range (or no file)";
				return false;
			}
			return get_image_data_internal(layer, face, level, d, err);
		}

		// get_image_data() without the "initialized" check: init()'s block scan uses it on the structure it has just parsed.
		bool get_image_data_internal(uint32_t layer, uint32_t face, uint32_t level, texture_image_data& d, std::string& err)
		{
			d = texture_image_data();
			err.clear();
			if (!in_range(layer, face, level))
			{
				err = "texture_unpacker: image out of range";
				return false;
			}
			if (m_reader_ok)
				return m_reader.get_image_data(layer, face, level, d, err);

			uint32_t w = 0, h = 0;
			get_image_size_internal(layer, face, level, w, h);
			d.m_width = w;
			d.m_height = h;
			const basist::basis_tex_format f = m_info.m_basis_tex_format;
			const uint32_t bw = basist::basis_tex_format_get_block_width(f), bh = basist::basis_tex_format_get_block_height(f);

			if (m_info.m_route == unpack_route::cBasisTranscoder)
			{
				const uint32_t image = layer * m_info.m_faces + face;
				basist::basisu_image_level_info li;
				if (!m_basis.get_image_level_info(m_pData, (uint32_t)m_data_size, li, image, level))
				{
					err = ".basis: get_image_level_info() failed";
					return false;
				}
				uint64_t start = li.m_rgb_file_ofs, end = (uint64_t)li.m_rgb_file_ofs + li.m_rgb_file_len;
				if (li.m_alpha_file_len)
				{
					start = minimum<uint64_t>(start, li.m_alpha_file_ofs);
					end = maximum<uint64_t>(end, (uint64_t)li.m_alpha_file_ofs + li.m_alpha_file_len);
				}
				if ((start > end) || (end > m_data_size))
				{
					err = ".basis: slice data out of range";
					return false;
				}
				d.m_pData = m_pData + start;
				d.m_size = (size_t)(end - start);
				const uint32_t bpb = (m_info.m_format != unpack_format::cInvalid) ? get_unpack_format_info(m_info.m_format).m_bytes_per_block : 0;
				if (basis_tex_format_is_plain_blocks(f) && bpb && !li.m_alpha_file_len && ((uint64_t)li.m_num_blocks_x * li.m_num_blocks_y * bpb == d.m_size))
				{
					d.m_format = m_info.m_format;
					d.m_row_pitch = li.m_num_blocks_x * bpb;
				}
				return true;
			}

			if (m_info.m_container == texture_container::cKTX2)
			{
				const uint32_t faces = m_info.m_faces;
				const uint32_t index = ktx2_image_index(layer, face, level);
				const basist::ktx2_level_index& lvi = m_ktx2.get_level_index()[level];
				const uint64_t lofs = lvi.m_byte_offset.get_uint64(), llen = lvi.m_byte_length.get_uint64();
				uint64_t ofs = 0, len = 0;
				if (m_ktx2.is_etc1s())
				{
					if (index >= m_ktx2.get_etc1s_image_descs().size())
					{
						err = "KTX2: no ETC1S image descriptor for this image";
						return false;
					}
					const basist::ktx2_etc1s_image_desc& id = m_ktx2.get_etc1s_image_descs()[index];
					uint64_t s = id.m_rgb_slice_byte_offset, e = s + (uint32_t)id.m_rgb_slice_byte_length;
					if ((uint32_t)id.m_alpha_slice_byte_length)
					{
						s = minimum<uint64_t>(s, (uint32_t)id.m_alpha_slice_byte_offset);
						e = maximum<uint64_t>(e, (uint64_t)(uint32_t)id.m_alpha_slice_byte_offset + (uint32_t)id.m_alpha_slice_byte_length);
					}
					ofs = lofs + s;
					len = e - s;
					if ((e > llen) || (ofs > m_data_size) || (len > m_data_size - ofs))
					{
						err = "KTX2: ETC1S slice out of range";
						return false;
					}
					d.m_pData = m_pData + ofs;
					d.m_size = (size_t)len;
					return true;
				}
				if (index < m_ktx2.get_slice_offset_len_descs().size())
				{
					// XUASTC LDR, XUBC7, UASTC HDR 6x6 intermediate: per-image slices within the level.
					const basist::ktx2_slice_offset_len_desc_orig& sd = m_ktx2.get_slice_offset_len_descs()[index];
					ofs = lofs + (uint32_t)sd.m_slice_byte_offset;
					len = (uint32_t)sd.m_slice_byte_length;
					if (((uint64_t)(uint32_t)sd.m_slice_byte_offset + len > llen) || (ofs > m_data_size) || (len > m_data_size - ofs))
					{
						err = "KTX2: slice out of range";
						return false;
					}
					d.m_pData = m_pData + ofs;
					d.m_size = (size_t)len;
					return true;
				}
				// Plain blocks (UASTC LDR/HDR 4x4, ASTC HDR 6x6, standard ASTC HDR 4x4/5x4-12x12), possibly Zstd supercompressed.
				uint64_t image_size = 0, level_size = 0;
				if (!m_ktx2.get_level_raw_block_data_size(level, image_size, level_size))
				{
					err = "KTX2: this format's raw data isn't available";
					return false;
				}
				const uint8_t* pLevel = nullptr;
				uint64_t lsize = 0;
				if (!get_ktx2_level_data(level, pLevel, lsize, err))
					return false;
				const uint64_t iofs = ((uint64_t)layer * faces + face) * image_size;
				if ((lsize < level_size) || (iofs + image_size > lsize))
				{
					err = "KTX2: level data too small";
					return false;
				}
				d.m_pData = pLevel + iofs;
				d.m_size = (size_t)image_size;
				if (basis_tex_format_is_plain_blocks(f) && bw && bh && (m_info.m_format != unpack_format::cInvalid))
				{
					d.m_format = m_info.m_format;
					d.m_row_pitch = ((w + bw - 1) / bw) * get_unpack_format_info(m_info.m_format).m_bytes_per_block;
				}
				return true;
			}

			err = "texture_unpacker::get_image_data: no data";
			return false;
		}

		metadata_list get_image_metadata(uint32_t layer, uint32_t face, uint32_t level) const
		{
			metadata_list list;
			if (!valid_coords(layer, face, level))
			{
				BASISU_ASSERT_CALLER_ERROR();
				return list;
			}
			if (m_reader_ok)
				return m_reader.get_image_metadata(layer, face, level);

			if (m_info.m_route == unpack_route::cBasisTranscoder)
			{
				const uint32_t image = layer * m_info.m_faces + face;
				basist::basisu_image_level_info li;
				if (!m_basis.get_image_level_info(m_pData, (uint32_t)m_data_size, li, image, level))
					return list;
				list.add_integer("basis.image.image_index", li.m_image_index);
				list.add_integer("basis.image.padded_width", li.m_width);
				list.add_integer("basis.image.padded_height", li.m_height);
				list.add_integer("basis.image.num_blocks_x", li.m_num_blocks_x);
				list.add_integer("basis.image.num_blocks_y", li.m_num_blocks_y);
				list.add_integer("basis.image.total_blocks", li.m_total_blocks);
				list.add_integer("basis.image.first_slice_index", li.m_first_slice_index);
				list.add_integer("basis.image.rgb_file_ofs", li.m_rgb_file_ofs);
				list.add_integer("basis.image.rgb_file_len", li.m_rgb_file_len);
				if (li.m_alpha_file_len)
				{
					list.add_integer("basis.image.alpha_file_ofs", li.m_alpha_file_ofs);
					list.add_integer("basis.image.alpha_file_len", li.m_alpha_file_len);
				}
				list.add_integer("basis.image.alpha_flag", li.m_alpha_flag ? 1 : 0);
				list.add_integer("basis.image.iframe_flag", li.m_iframe_flag ? 1 : 0);
				const uint32_t slice = m_basis_level_slice[m_basis_image_first[image] + level];
				list.add_integer("basis.image.unpacked_slice_crc16", m_bfi.m_slice_info[slice].m_unpacked_slice_crc16, true);
				return list;
			}

			if ((m_info.m_route == unpack_route::cKTX2Transcoder) || (m_info.m_route == unpack_route::cRawBlocks))
			{
				const basist::ktx2_level_index& lvi = m_ktx2.get_level_index()[level];
				list.add_integer("ktx2.image.level_byte_offset", (int64_t)lvi.m_byte_offset.get_uint64());
				list.add_integer("ktx2.image.level_byte_length", (int64_t)lvi.m_byte_length.get_uint64());
				list.add_integer("ktx2.image.level_uncompressed_byte_length", (int64_t)lvi.m_uncompressed_byte_length.get_uint64());
				basist::ktx2_image_level_info li;
				if (m_ktx2.get_image_level_info(li, level, layer, face))
				{
					list.add_integer("ktx2.image.padded_width", li.m_width);
					list.add_integer("ktx2.image.padded_height", li.m_height);
					list.add_integer("ktx2.image.num_blocks_x", li.m_num_blocks_x);
					list.add_integer("ktx2.image.num_blocks_y", li.m_num_blocks_y);
					list.add_integer("ktx2.image.total_blocks", li.m_total_blocks);
					list.add_integer("ktx2.image.alpha_flag", li.m_alpha_flag ? 1 : 0);
					list.add_integer("ktx2.image.iframe_flag", li.m_iframe_flag ? 1 : 0);
				}
				const uint32_t index = ktx2_image_index(layer, face, level);
				if (m_ktx2.is_etc1s() && (index < m_ktx2.get_etc1s_image_descs().size()))
				{
					const basist::ktx2_etc1s_image_desc& id = m_ktx2.get_etc1s_image_descs()[index];
					list.add_integer("ktx2.image.etc1s.image_flags", (uint32_t)id.m_image_flags, true);
					list.add_integer("ktx2.image.etc1s.rgb_slice_byte_offset", (uint32_t)id.m_rgb_slice_byte_offset);
					list.add_integer("ktx2.image.etc1s.rgb_slice_byte_length", (uint32_t)id.m_rgb_slice_byte_length);
					list.add_integer("ktx2.image.etc1s.alpha_slice_byte_offset", (uint32_t)id.m_alpha_slice_byte_offset);
					list.add_integer("ktx2.image.etc1s.alpha_slice_byte_length", (uint32_t)id.m_alpha_slice_byte_length);
				}
				else if (index < m_ktx2.get_slice_offset_len_descs().size())
				{
					const basist::ktx2_slice_offset_len_desc_orig& sd = m_ktx2.get_slice_offset_len_descs()[index];
					list.add_integer("ktx2.image.slice_byte_offset", (uint32_t)sd.m_slice_byte_offset);
					list.add_integer("ktx2.image.slice_byte_length", (uint32_t)sd.m_slice_byte_length);
				}
				if (m_ktx2.is_xuastc_ldr() || m_ktx2.is_xubc7())
				{
					bool primed = false, valid = false, priming_applies = false;
					const uint32_t stripes = m_ktx2.get_image_level_num_stripes(level, layer, face, &primed, &valid, &priming_applies);
					list.add_integer("ktx2.image.num_stripes", stripes);
					list.add_integer("ktx2.image.stripes_valid", valid ? 1 : 0);
					if (priming_applies)
						list.add_integer("ktx2.image.primed_models", primed ? 1 : 0);
				}
				return list;
			}

			return list;
		}
	};

	// ---- texture_unpacker ----------------------------------------------------------------------------------------------------------------------

	texture_unpacker::texture_unpacker() : m_pImpl(new impl)
	{
	}

	texture_unpacker::~texture_unpacker()
	{
		delete m_pImpl;
	}

	texture_unpacker::texture_unpacker(texture_unpacker&& other) : m_pImpl(other.m_pImpl)
	{
		other.m_pImpl = new impl;
	}

	texture_unpacker& texture_unpacker::operator=(texture_unpacker&& other) noexcept
	{
		if (this != &other)
			std::swap(m_pImpl, other.m_pImpl);
		return *this;
	}

	void texture_unpacker::clear()
	{
		m_pImpl->clear();
	}

	bool texture_unpacker::init(const void* pData, size_t data_size, const unpack_params& params, std::string& error_msg)
	{
		clear();
		error_msg.clear();
		if (!pData && data_size)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_msg = "texture_unpacker::init: null data";
			return false;
		}
		m_pImpl->m_pData = static_cast<const uint8_t*>(pData);
		m_pImpl->m_data_size = data_size;
		return init_common(params, error_msg);
	}

	bool texture_unpacker::init(uint8_vec&& data, const unpack_params& params, std::string& error_msg)
	{
		clear();
		error_msg.clear();
		m_pImpl->m_owned.swap(data);
		m_pImpl->m_pData = m_pImpl->m_owned.data();
		m_pImpl->m_data_size = m_pImpl->m_owned.size();
		return init_common(params, error_msg);
	}

	bool texture_unpacker::init_common(const unpack_params& params, std::string& error_msg)
	{
		m_pImpl->m_params = params;
		m_pImpl->m_valid = m_pImpl->init_internal(error_msg);
		if (!m_pImpl->m_valid)
		{
			// Keep the container, the notes and the warnings (for -debug); drop everything else, the file data included.
			basisu::vector<std::string> notes, warnings;
			basisu::vector<uint8_t> workaround;
			notes.swap(m_pImpl->m_notes);
			warnings.swap(m_pImpl->m_warnings);
			workaround.swap(m_pImpl->m_warning_is_workaround);
			const texture_container c = m_pImpl->m_info.m_container;
			clear();
			m_pImpl->m_notes.swap(notes);
			m_pImpl->m_warnings.swap(warnings);
			m_pImpl->m_warning_is_workaround.swap(workaround);
			m_pImpl->m_info.m_container = c;
		}
		return m_pImpl->m_valid;
	}

	bool texture_unpacker::is_valid() const { return m_pImpl->m_valid; }
	const texture_unpack_info& texture_unpacker::get_info() const { return m_pImpl->m_info; }
	const unpack_params& texture_unpacker::get_params() const { return m_pImpl->m_params; }

	uint32_t texture_unpacker::get_num_layers() const { return m_pImpl->m_valid ? m_pImpl->m_info.m_layers : 0; }
	uint32_t texture_unpacker::get_num_faces() const { return m_pImpl->m_valid ? m_pImpl->m_info.m_faces : 0; }

	uint32_t texture_unpacker::get_num_levels(uint32_t layer) const
	{
		if (!m_pImpl->m_valid || (layer >= m_pImpl->m_info.m_layers))
		{
			BASISU_ASSERT_CALLER_ERROR();
			return 0;
		}
		return m_pImpl->get_num_levels(layer);
	}

	bool texture_unpacker::is_cubemap() const { return m_pImpl->m_info.m_is_cubemap; }
	bool texture_unpacker::is_array() const { return m_pImpl->m_info.m_is_array; }
	bool texture_unpacker::is_video() const { return m_pImpl->m_info.m_is_video; }

	bool texture_unpacker::get_image_size(uint32_t layer, uint32_t level, uint32_t& width, uint32_t& height) const
	{
		if (!m_pImpl->get_image_size(layer, 0, level, width, height))
		{
			BASISU_ASSERT_CALLER_ERROR();
			return false;
		}
		return true;
	}

	uint32_t texture_unpacker::get_num_images() const { return m_pImpl->get_num_images(); }

	bool texture_unpacker::get_image_coords(uint32_t index, uint32_t& layer, uint32_t& face, uint32_t& level) const
	{
		if (!m_pImpl->get_image_coords(index, layer, face, level))
		{
			BASISU_ASSERT_CALLER_ERROR();
			return false;
		}
		return true;
	}

	bool texture_unpacker::get_srgb_hint() const { return m_pImpl->m_info.m_srgb; }
	bool texture_unpacker::srgb_is_guess() const { return m_pImpl->m_info.m_srgb_is_guess; }
	unpack_format texture_unpacker::get_format() const { return m_pImpl->m_info.m_format; }
	const uncompressed_layout& texture_unpacker::get_layout() const { return m_pImpl->m_info.m_layout; }
	const std::string& texture_unpacker::get_format_name() const { return m_pImpl->m_info.m_format_name; }
	native_format_kind texture_unpacker::get_native_format_kind() const { return m_pImpl->m_info.m_native_kind; }

	void texture_unpacker::get_native_format_code(uint32_t& code, uint32_t& code2, uint32_t& code3) const
	{
		code = m_pImpl->m_info.m_native_code;
		code2 = m_pImpl->m_info.m_native_code2;
		code3 = m_pImpl->m_info.m_native_code3;
	}

	const texture_color_info& texture_unpacker::get_color_info() const { return m_pImpl->m_info.m_color; }

	uint32_t texture_unpacker::get_num_key_values() const
	{
		if (m_pImpl->m_reader_ok)
			return m_pImpl->m_reader.get_num_key_values();
		return (m_pImpl->m_pTranscoder_kvs && m_pImpl->m_list_transcoder_kvs) ? m_pImpl->m_pTranscoder_kvs->size_u32() : 0;
	}

	texture_key_value texture_unpacker::get_key_value(uint32_t index) const
	{
		if (m_pImpl->m_reader_ok)
			return m_pImpl->m_reader.get_key_value(index);
		texture_key_value kv;
		if (!m_pImpl->m_pTranscoder_kvs || !m_pImpl->m_list_transcoder_kvs || (index >= m_pImpl->m_pTranscoder_kvs->size()))
		{
			BASISU_ASSERT_CALLER_ERROR();
			return kv;
		}
		const basist::key_value& t = (*m_pImpl->m_pTranscoder_kvs)[index];
		kv.m_pKey = (const char*)t.m_key.data();
		kv.m_pValue = t.m_value.data();
		kv.m_value_size = transcoder_kv_raw_size(t);
		return kv;
	}

	int texture_unpacker::find_key_value(const char* pKey) const
	{
		if (!pKey)
		{
			BASISU_ASSERT_CALLER_ERROR();
			return -1;
		}
		if (m_pImpl->m_reader_ok)
			return m_pImpl->m_reader.find_key_value(pKey);
		if (m_pImpl->m_pTranscoder_kvs && m_pImpl->m_list_transcoder_kvs)
			for (uint32_t i = 0; i < m_pImpl->m_pTranscoder_kvs->size(); i++)
				if (!strcmp((const char*)(*m_pImpl->m_pTranscoder_kvs)[i].m_key.data(), pKey))
					return (int)i;
		return -1;
	}

	const metadata_list& texture_unpacker::get_metadata() const
	{
		return m_pImpl->m_reader_ok ? m_pImpl->m_reader.get_metadata() : m_pImpl->m_metadata;
	}

	metadata_list texture_unpacker::get_image_metadata(uint32_t layer, uint32_t face, uint32_t level) const
	{
		return m_pImpl->get_image_metadata(layer, face, level);
	}

	bool texture_unpacker::get_image_data(uint32_t layer, uint32_t face, uint32_t level, texture_image_data& data, std::string& error_msg)
	{
		return m_pImpl->get_image_data(layer, face, level, data, error_msg);
	}

	bool texture_unpacker::unpack(uint32_t layer, uint32_t face, uint32_t level, unpacked_image& img, std::string& error_msg)
	{
		return m_pImpl->unpack(layer, face, level, img, error_msg);
	}

	bool texture_unpacker::unpack_all(basisu::vector<unpacked_subresource>& out, std::string& error_msg)
	{
		return m_pImpl->unpack_all(out, error_msg);
	}

	const basisu::vector<std::string>& texture_unpacker::get_warnings() const { return m_pImpl->m_warnings; }
	const basisu::vector<std::string>& texture_unpacker::get_notes() const { return m_pImpl->m_notes; }
	bool texture_unpacker::is_workaround_warning(uint32_t index) const
	{
		return (index < m_pImpl->m_warning_is_workaround.size()) && (m_pImpl->m_warning_is_workaround[index] != 0);
	}
	const texture_file_reader* texture_unpacker::get_reader() const { return m_pImpl->m_reader_ok ? &m_pImpl->m_reader : nullptr; }

	size_t texture_unpacker::get_memory_used() const
	{
		size_t n = (size_t)m_pImpl->resident_bytes() + m_pImpl->m_metadata.get_memory_used();
		for (const std::string& s : m_pImpl->m_warnings)
			n += s.capacity();
		for (const std::string& s : m_pImpl->m_notes)
			n += s.capacity();
		return n;
	}

} // namespace basisu
