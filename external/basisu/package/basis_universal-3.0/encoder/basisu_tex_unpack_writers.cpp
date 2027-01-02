// basisu_tex_unpack_writers.cpp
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
// basisu_unpack's writers (see basisu_tex_unpack.h): a thin fpng2-backed PNG writer for 8 and 16-bit, 1-4 channel images (basisu's save_png()
// is 8-bit only), a QOI writer, and save_unpacked_image(), the output policy every PNG/EXR/QOI file goes through.
#include "basisu_tex_unpack.h"

#if BASISU_SUPPORT_FPNG
#include "fpng2.h"
#endif

// The in-repo QOI encoder (its implementation is compiled in basisu_enc.cpp): declarations only.
#define QOI_NO_STDIO	// only qoi_encode() is used here (qoi_read()/qoi_write() are compiled out, as in basisu_enc.cpp)
#include "3rdparty/qoi.h"

namespace basisu
{
	// ---- PNG writer -------------------------------------------------------------------------------------------------------------------------------

	bool write_png_to_memory(uint8_vec& png_data, const void* pSamples, uint32_t width, uint32_t height, uint32_t num_chans, uint32_t bit_depth,
		std::string& error_msg, bool srgb_chunk)
	{
		png_data.clear();
		error_msg.clear();

		if (!g_library_initialized)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_msg = "write_png_to_memory: basisu_encoder_init() must be called first";
			return false;
		}

		if (!pSamples || !width || !height || (num_chans < 1) || (num_chans > 4) || ((bit_depth != 8) && (bit_depth != 16)))
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_msg = "write_png_to_memory: invalid parameters";
			return false;
		}

#if !BASISU_SUPPORT_FPNG
		(void)srgb_chunk;
		error_msg = "write_png_to_memory: PNG writing requires BASISU_SUPPORT_FPNG=1";
		return false;
#else
		const uint32_t bytes_per_sample = bit_depth / 8;
		const uint32_t bytes_per_pixel = num_chans * bytes_per_sample;
		if ((width > (1u << 24)) || (height > (1u << 24)))
		{
			error_msg = "write_png_to_memory: image too large";
			return false;
		}
		const uint64_t row_bytes = (uint64_t)width * bytes_per_pixel;
		const uint64_t filtered_size = (row_bytes + 1) * height;
		if (filtered_size > 0x7FF00000ULL)
		{
			error_msg = "write_png_to_memory: image too large";
			return false;
		}

		fpng2::fpng_encode_params params;
		if (get_default_png_writer_mode() == png_writer_mode::cFPNG_Slower)
			params.m_flags = fpng2::FPNG_ENCODE_SLOWER;

		const uint8_t srgb_intent = 0;
		fpng2::fpng_png_chunk srgb_chunk_desc;
		if (srgb_chunk)
		{
			srgb_chunk_desc.m_type[0] = 's';
			srgb_chunk_desc.m_type[1] = 'R';
			srgb_chunk_desc.m_type[2] = 'G';
			srgb_chunk_desc.m_type[3] = 'B';
			srgb_chunk_desc.m_pData = &srgb_intent;
			srgb_chunk_desc.m_size = 1;
			srgb_chunk_desc.m_location = fpng2::FPNG_CHUNK_AFTER_IHDR;
			params.m_pChunks = &srgb_chunk_desc;
			params.m_num_chunks = 1;
		}

		std::vector<uint8_t> out_buf;
		if (!fpng2::fpng_encode_image_to_memory_ex(pSamples, width, height, num_chans, bit_depth, out_buf, params))
		{
			error_msg = "write_png_to_memory: fpng2 encode failed";
			return false;
		}

		if (!png_data.try_resize(out_buf.size()))
		{
			error_msg = "write_png_to_memory: out of memory";
			return false;
		}

		if (!out_buf.empty())
			memcpy(png_data.data(), out_buf.data(), out_buf.size());

		return true;
#endif
	}

	bool write_png_file(const std::string& filename, const void* pSamples, uint32_t width, uint32_t height, uint32_t num_chans, uint32_t bit_depth,
		std::string& error_msg, bool srgb_chunk)
	{
		uint8_vec png_data;
		if (!write_png_to_memory(png_data, pSamples, width, height, num_chans, bit_depth, error_msg, srgb_chunk))
			return false;
		if (!write_vec_to_file(filename.c_str(), png_data))
		{
			error_msg = string_format("failed writing \"%s\"", filename.c_str());
			return false;
		}
		return true;
	}

	// ---- QOI writer -------------------------------------------------------------------------------------------------------------------------------

	bool write_qoi_to_memory(uint8_vec& qoi_data, const void* pSamples, uint32_t width, uint32_t height, uint32_t num_chans, uint32_t colorspace,
		std::string& error_msg)
	{
		qoi_data.clear();
		error_msg.clear();
		if (!pSamples || !width || !height || ((num_chans != 3) && (num_chans != 4)) || (colorspace > 1))
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_msg = "write_qoi_to_memory: invalid parameters";
			return false;
		}

		// qoi_encode() rejects 400 million pixels or more, and sizes its worst-case buffer (w * h * (channels + 1) + 22 bytes) in an int.
		const uint64_t worst = (uint64_t)width * height * (num_chans + 1) + 22;
		if (((uint64_t)width * height >= 400000000ull) || (worst > 0x7FFFFFFFull))
		{
			error_msg = string_format("%ux%u is too large for a QOI file", width, height);
			return false;
		}

		qoi_desc desc;
		memset(&desc, 0, sizeof(desc));
		desc.width = width;
		desc.height = height;
		desc.channels = (unsigned char)num_chans;
		desc.colorspace = (unsigned char)colorspace;
		int out_len = 0;
		void* pData = qoi_encode(pSamples, &desc, &out_len);
		if (!pData || (out_len <= 0))
		{
			if (pData)
				free(pData);
			error_msg = "write_qoi_to_memory: the QOI encoder failed";
			return false;
		}
		const bool ok = qoi_data.try_resize((size_t)out_len);
		if (ok)
			memcpy(qoi_data.data(), pData, (size_t)out_len);
		free(pData);		// qoi_encode() allocates with QOI_MALLOC, malloc() in basisu_enc.cpp's build
		if (!ok)
		{
			error_msg = "write_qoi_to_memory: out of memory";
			return false;
		}
		return true;
	}

	// ---- Output policy ----------------------------------------------------------------------------------------------------------------------------

	static bool is_valid_swizzle_letter(char c)
	{
		return (c == 'r') || (c == 'g') || (c == 'b') || (c == 'a') || (c == '0') || (c == '1');
	}

	// Source channel index for a swizzle letter, or -1 for '0' and -2 for '1'.
	static int swizzle_source(char c)
	{
		switch (c)
		{
		case 'r': return 0;
		case 'g': return 1;
		case 'b': return 2;
		case 'a': return 3;
		case '0': return -1;
		default: return -2;
		}
	}

	unpack_output_type resolve_unpack_output_type(const unpacked_image& img, const unpack_save_options& opts)
	{
		// Signed data (SNORM, BC6H SF16): only m_signed_out decides (plan sections 12 and 34).
		if (img.is_declared_signed())
		{
			if (opts.m_signed_out == unpack_signed_out::cEXR)
				return unpack_output_type::cEXR;
			return (opts.m_signed_out == unpack_signed_out::cQOI) ? unpack_output_type::cQOI : unpack_output_type::cPNG;
		}
		if (opts.m_type != unpack_output_type::cAuto)
			return opts.m_type;
		return (img.m_kind == unpacked_kind::cFloat) ? unpack_output_type::cEXR : unpack_output_type::cPNG;
	}

	// One source channel of pixel (x, y) as a PNG sample of out_bits bits (see unpack_save_options for the conversions). src_chan < 0: the
	// swizzle constants. Sets clamped when a non-SNORM float value was clamped to [0, 1].
	static uint32_t get_png_sample(const unpacked_image& img, uint32_t x, uint32_t y, int src_chan, uint32_t out_bits, unpack_signed_png signed_png, bool& clamped)
	{
		const uint32_t max_out = (out_bits == 16) ? 65535u : 255u;
		if (src_chan == -1)
			return 0;
		if (src_chan == -2)
			return max_out;

		switch (img.m_kind)
		{
		case unpacked_kind::cLDR8:
		{
			const uint32_t v = img.m_ldr(x, y)[src_chan];
			return (out_bits == 16) ? (v * 257) : v;
		}
		case unpacked_kind::cUNorm16:
		{
			const uint32_t v = img.get_u16_ptr(x, y)[src_chan];
			if (out_bits == 16)
				return v;
			// Back to the source's n-bit value first (exact: the 16-bit value is round(v_n * 65535 / (2^n - 1))), then round to 8 bits.
			const uint32_t n = img.m_channel_bits[src_chan];
			if ((n >= 1) && (n < 16))
			{
				const uint64_t max_n = (1u << n) - 1u;
				const uint64_t vn = ((uint64_t)v * max_n * 2 + 65535) / (65535 * 2);
				return (uint32_t)((vn * 255 * 2 + max_n) / (max_n * 2));
			}
			return (uint32_t)(((uint64_t)v * 255 * 2 + 65535) / (65535 * 2));
		}
		default:
		{
			// In double: x * 0.5 + 0.5 and the scale are then exact (a float has 24 bits), so the only rounding is the final one, half up.
			double f = img.m_float(x, y)[src_chan];
			if (img.is_declared_signed())
			{
				// BC6H SF16 can hold values outside [-1, 1]: clamped first (plan section 34; SNORM data is always inside).
				if (f < -1.0)
					f = -1.0;
				else if (f > 1.0)
					f = 1.0;
				if (signed_png == unpack_signed_png::cBias)
					f = f * 0.5 + 0.5;
			}
			else if (!(f >= 0.0) || (f > 1.0))
				clamped = true;

			// NaN -> 0.
			if (!(f >= 0.0))
				f = 0.0;
			else if (f > 1.0)
				f = 1.0;
			return minimum<uint32_t>((uint32_t)(f * (double)max_out + 0.5), max_out);
		}
		}
	}

	// One source channel of pixel (x, y) as a float for EXR.
	static float get_exr_sample(const unpacked_image& img, uint32_t x, uint32_t y, int src_chan)
	{
		if (src_chan == -1)
			return 0.0f;
		if (src_chan == -2)
			return 1.0f;
		return img.get_pixel_float(x, y)[src_chan];
	}

	// True if the source channel has a value other than its maximum (255, 65535 or 1.0) somewhere.
	static bool channel_has_non_max(const unpacked_image& img, int src_chan)
	{
		if (src_chan == -1)
			return true;
		if (src_chan == -2)
			return false;
		for (uint32_t y = 0; y < img.m_height; y++)
		{
			for (uint32_t x = 0; x < img.m_width; x++)
			{
				switch (img.m_kind)
				{
				case unpacked_kind::cLDR8:
					if (img.m_ldr(x, y)[src_chan] != 255)
						return true;
					break;
				case unpacked_kind::cUNorm16:
					if (img.get_u16_ptr(x, y)[src_chan] != 65535)
						return true;
					break;
				default:
					if (img.m_float(x, y)[src_chan] != 1.0f)
						return true;
					break;
				}
			}
		}
		return false;
	}

	// The alpha policy for one image (src: the swizzle sources). write_alpha: alpha goes in the output, when forced, or (by default) when the decoded
	// output alpha isn't the maximum (255, 65535 or exactly 1.0: HDR values above 1, negative or NaN count) somewhere, whatever the file or format
	// says about alpha: basisu_unpack writes what the decoder outputs. alpha_to_write: there is alpha to write at all (the split alpha output is
	// made): forced, the format can store alpha, or write_alpha. An alpha swizzled from a color channel or '0' counts as stored; '1' never does.
	// With m_alpha 0 both are false.
	static void get_alpha_policy(const unpacked_image& img, const unpack_save_options& opts, const int* src, bool& write_alpha, bool& alpha_to_write)
	{
		const bool alpha_stored = (src[3] == 3) ? img.m_alpha_stored : (src[3] != -2);
		if (opts.m_alpha == 0)
			write_alpha = false;
		else if (opts.m_alpha > 0)
			write_alpha = true;
		else
			write_alpha = channel_has_non_max(img, src[3]);
		alpha_to_write = (opts.m_alpha != 0) && ((opts.m_alpha > 0) || alpha_stored || write_alpha);
	}

	bool unpacked_image_has_alpha_to_write(const unpacked_image& img, const unpack_save_options& opts)
	{
		int src[4];
		for (uint32_t i = 0; i < 4; i++)
		{
			if (!is_valid_swizzle_letter(opts.m_swizzle[i]))
			{
				BASISU_ASSERT_CALLER_ERROR();
				return false;
			}
			src[i] = swizzle_source(opts.m_swizzle[i]);
		}
		bool write_alpha = false, alpha_to_write = false;
		get_alpha_policy(img, opts, src, write_alpha, alpha_to_write);
		return alpha_to_write;
	}

	// The number of texels whose source channel isn't its maximum (255, 65535 or exactly 1.0; NaN counts).
	static uint64_t count_non_max(const unpacked_image& img, int src_chan)
	{
		BASISU_ASSERT((src_chan >= 0) && (src_chan <= 3));
		uint64_t n = 0;
		for (uint32_t y = 0; y < img.m_height; y++)
		{
			for (uint32_t x = 0; x < img.m_width; x++)
			{
				switch (img.m_kind)
				{
				case unpacked_kind::cLDR8: n += (img.m_ldr(x, y)[src_chan] != 255); break;
				case unpacked_kind::cUNorm16: n += (img.get_u16_ptr(x, y)[src_chan] != 65535); break;
				default: n += !(img.m_float(x, y)[src_chan] == 1.0f); break;
				}
			}
		}
		return n;
	}

	// Fills interleaved 8 or 16-bit samples from the given source channels (swizzle source indices), honoring the flips. QOI expands one
	// channel (gray) to RGB, so pSrc_chans may list a channel more than once.
	static bool build_int_samples(uint8_vec& samples8, basisu::vector<uint16_t>& samples16, const unpacked_image& img, const int* pSrc_chans,
		uint32_t num_chans, uint32_t bits, const unpack_save_options& opts, bool& clamped, std::string& error_msg)
	{
		const uint32_t w = img.m_width, h = img.m_height;
		const uint64_t num_samples64 = (uint64_t)w * h * num_chans;
		if (num_samples64 * 2 > (uint64_t)SIZE_MAX)
		{
			error_msg = "image too large";
			return false;
		}
		const size_t num_samples = (size_t)num_samples64;
		if (!((bits == 8) ? samples8.try_resize(num_samples) : samples16.try_resize(num_samples)))
		{
			error_msg = "out of memory";
			return false;
		}

		for (uint32_t y = 0; y < h; y++)
		{
			const uint32_t sy = opts.m_y_flip ? (h - 1 - y) : y;
			for (uint32_t x = 0; x < w; x++)
			{
				const uint32_t sx = opts.m_x_flip ? (w - 1 - x) : x;
				const size_t ofs = ((size_t)y * w + x) * num_chans;
				for (uint32_t c = 0; c < num_chans; c++)
				{
					const uint32_t v = get_png_sample(img, sx, sy, pSrc_chans[c], bits, opts.m_signed_png, clamped);
					if (bits == 8)
						samples8[ofs + c] = (uint8_t)v;
					else
						samples16[ofs + c] = (uint16_t)v;
				}
			}
		}
		return true;
	}

	// Encodes one PNG with the given source channels (1-4 swizzle source indices).
	static bool build_png_output(uint8_vec& png, const unpacked_image& img, const int* pSrc_chans, uint32_t num_chans, uint32_t bits,
		const unpack_save_options& opts, bool srgb_chunk, bool& clamped, std::string& error_msg)
	{
		uint8_vec samples8;
		basisu::vector<uint16_t> samples16;
		if (!build_int_samples(samples8, samples16, img, pSrc_chans, num_chans, bits, opts, clamped, error_msg))
			return false;
		return write_png_to_memory(png, (bits == 8) ? (const void*)samples8.data() : (const void*)samples16.data(), img.m_width, img.m_height, num_chans,
			bits, error_msg, srgb_chunk);
	}

	// Encodes one QOI (3 or 4 channels) with the given source channels.
	static bool build_qoi_output(uint8_vec& qoi, const unpacked_image& img, const int* pSrc_chans, uint32_t num_chans, const unpack_save_options& opts,
		uint32_t colorspace, bool& clamped, std::string& error_msg)
	{
		uint8_vec samples8;
		basisu::vector<uint16_t> samples16;
		if (!build_int_samples(samples8, samples16, img, pSrc_chans, num_chans, 8, opts, clamped, error_msg))
			return false;
		return write_qoi_to_memory(qoi, samples8.data(), img.m_width, img.m_height, num_chans, colorspace, error_msg);
	}

	// Builds one EXR image with 1, 3 or 4 of the given source channels.
	static bool build_exr_output(imagef& out, const unpacked_image& img, const int* pSrc_chans, uint32_t num_chans, const unpack_save_options& opts,
		std::string& error_msg)
	{
		BASISU_ASSERT((num_chans == 1) || (num_chans == 3) || (num_chans == 4));
		const uint32_t w = img.m_width, h = img.m_height;

		if (!out.try_alloc(w, h))
		{
			error_msg = "out of memory";
			return false;
		}
		for (uint32_t y = 0; y < h; y++)
		{
			const uint32_t sy = opts.m_y_flip ? (h - 1 - y) : y;
			for (uint32_t x = 0; x < w; x++)
			{
				const uint32_t sx = opts.m_x_flip ? (w - 1 - x) : x;
				vec4F& p = out(x, y);
				p.set(0.0f, 0.0f, 0.0f, 1.0f);
				for (uint32_t c = 0; c < num_chans; c++)
					p[c] = get_exr_sample(img, sx, sy, pSrc_chans[c]);
			}
		}
		return true;
	}

	bool build_unpacked_outputs(const unpacked_image& img, const unpack_save_options& opts, basisu::vector<unpack_output>& outputs,
		unpack_save_result* pResult, std::string& error_msg)
	{
		error_msg.clear();
		outputs.clear();
		unpack_save_result res;

		// Caller errors.
		for (uint32_t i = 0; i < 4; i++)
		{
			if (!is_valid_swizzle_letter(opts.m_swizzle[i]))
			{
				BASISU_ASSERT_CALLER_ERROR();
				error_msg = "save_unpacked_image: invalid swizzle (use the letters r g b a 0 1)";
				return false;
			}
		}
		if ((opts.m_png_bits != 0) && (opts.m_png_bits != 8) && (opts.m_png_bits != 16))
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_msg = "save_unpacked_image: m_png_bits must be 0, 8 or 16";
			return false;
		}
		if ((opts.m_colorspace_hint < -1) || (opts.m_colorspace_hint > 1) || (opts.m_colorspace_override < -1) || (opts.m_colorspace_override > 1))
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_msg = "save_unpacked_image: m_colorspace_hint and m_colorspace_override must be -1, 0 or 1";
			return false;
		}
		const bool has_data = (img.m_kind == unpacked_kind::cLDR8) ? (img.m_ldr.get_width() == img.m_width) && (img.m_ldr.get_height() == img.m_height) :
			((img.m_kind == unpacked_kind::cUNorm16) ? (img.m_u16.size() == (size_t)img.m_width * img.m_height * 4) :
				((img.m_float.get_width() == img.m_width) && (img.m_float.get_height() == img.m_height)));
		if (!img.m_width || !img.m_height || !has_data)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_msg = "save_unpacked_image: empty image";
			return false;
		}

		int src[4];
		for (uint32_t i = 0; i < 4; i++)
			src[i] = swizzle_source(opts.m_swizzle[i]);

		bool write_alpha = false, alpha_to_write = false;
		get_alpha_policy(img, opts, src, write_alpha, alpha_to_write);

		// Gray: the three color letters are the same, or the source is luminance and they all read its (replicated) color channels.
		const bool lum = (img.m_channels == channel_set::cL) || (img.m_channels == channel_set::cLA);
		const bool rgb_from_color = (src[0] >= 0) && (src[0] <= 2) && (src[1] >= 0) && (src[1] <= 2) && (src[2] >= 0) && (src[2] <= 2);
		const bool gray = ((src[0] == src[1]) && (src[1] == src[2])) || (lum && rgb_from_color);

		const unpack_output_type type = resolve_unpack_output_type(img, opts);

		// The split alpha output is made whenever there is alpha to write at all (the format stores it, the decoded alpha isn't opaque, or it's
		// forced), or when the caller says another image of the same file has some (m_split_alpha_file: a texture with an alpha channel always
		// gives both, for every image). With m_alpha 0 there's never alpha, so no split (and no "_rgb" suffix).
		const bool split = opts.m_split_alpha && (opts.m_alpha != 0);
		const bool split_alpha_file = split && (alpha_to_write || opts.m_split_alpha_file);

		// The decoded alpha written (channel 3, in the main or the split output): how many texels aren't opaque. The caller warns when the file
		// says it has no alpha (a reliable flag only: the Basis families' alpha flag); never an error (e.g. BC7 mode 6 p-bits can decode an
		// opaque block's alpha as 254).
		if ((src[3] == 3) && (write_alpha || split_alpha_file))
			res.m_alpha_non_opaque_texels = count_non_max(img, 3);

		// Colorspace tag (plan section 24): the hint (or the override), unless the data is SNORM (written biased) or not color.
		const int colorspace = (opts.m_colorspace_override >= 0) ? opts.m_colorspace_override : opts.m_colorspace_hint;
		const bool is_signed = img.is_declared_signed();
		const bool taggable = opts.m_tag_colorspace && (colorspace >= 0) && !is_signed && !opts.m_non_color;

		unpack_output main_out, alpha_out;
		main_out.m_suffix = split ? "_rgb" : "";
		alpha_out.m_suffix = "_a";

		bool clamped = false;
		if ((type == unpack_output_type::cPNG) || (type == unpack_output_type::cQOI))
		{
			const bool qoi = (type == unpack_output_type::cQOI);

			// Bit depth: QOI is 8-bit; SNORM data from m_signed_out; otherwise forced, or 16 when any written source channel has more than 8 bits.
			uint32_t bits = opts.m_png_bits;
			bool wide = false;
			for (uint32_t i = 0; i < 4; i++)
				if ((src[i] >= 0) && (img.m_channel_bits[src[i]] > 8) && ((i < 3) || write_alpha || split_alpha_file))
					wide = true;
			if (qoi)
				bits = 8;
			else if (is_signed)
				bits = (opts.m_signed_out == unpack_signed_out::cPNG16) ? 16 : 8;
			else if (!bits)
				bits = wide ? 16 : 8;

			// Channels: gray (PNG only: QOI expands it to RGB), RGB, plus alpha unless it's split off.
			int chans[4];
			uint32_t n = 0;
			if (gray && !qoi)
				chans[n++] = src[0];
			else
			{
				chans[n++] = src[0];
				chans[n++] = gray ? src[0] : src[1];
				chans[n++] = gray ? src[0] : src[2];
			}
			if (write_alpha && !split)
				chans[n++] = src[3];

			const bool srgb_chunk = !qoi && taggable && (colorspace == 1);
			const uint32_t qoi_cs = (qoi && taggable && (colorspace == 0)) ? 1 : 0;

			main_out.m_qoi = qoi;
			if (!(qoi ? build_qoi_output(main_out.m_data, img, chans, n, opts, qoi_cs, clamped, error_msg) :
				build_png_output(main_out.m_data, img, chans, n, bits, opts, srgb_chunk, clamped, error_msg)))
				return false;
			res.m_num_chans = n;
			outputs.push_back(main_out);

			if (split_alpha_file)
			{
				// The alpha output: one gray channel (PNG), or the alpha replicated to RGB (QOI has no gray). Alpha isn't color: never tagged.
				const int a3[3] = { src[3], src[3], src[3] };
				alpha_out.m_qoi = qoi;
				if (!(qoi ? build_qoi_output(alpha_out.m_data, img, a3, 3, opts, 0, clamped, error_msg) :
					build_png_output(alpha_out.m_data, img, &src[3], 1, bits, opts, false, clamped, error_msg)))
					return false;
				outputs.push_back(alpha_out);
			}

			res.m_png_bits = bits;
			res.m_qoi = qoi;
			res.m_reduced_to_8bit = qoi && wide && (img.m_kind == unpacked_kind::cUNorm16);
			res.m_signed_mapped = is_signed && (img.m_kind == unpacked_kind::cFloat);
			if (img.m_signed_hdr && (img.m_kind == unpacked_kind::cFloat))
			{
				// Plan section 34: count the texels whose written channels were clamped to [-1, 1], and the range, for the caller's warning.
				bool first = true;
				for (uint32_t y = 0; y < img.m_height; y++)
					for (uint32_t x = 0; x < img.m_width; x++)
					{
						bool out_of_range = false;
						for (uint32_t c = 0; c < 4; c++)
						{
							const int sc = src[c];
							if ((sc < 0) || ((c == 3) && !write_alpha && !split_alpha_file) || ((c < 3) && gray && (c > 0)))
								continue;
							const float v = img.m_float(x, y)[sc];
							if (v != v)
								continue;
							if ((v < -1.0f) || (v > 1.0f))
								out_of_range = true;
							res.m_signed_min = first ? v : minimum(res.m_signed_min, v);
							res.m_signed_max = first ? v : maximum(res.m_signed_max, v);
							first = false;
						}
						if (out_of_range)
							res.m_signed_clamped_texels++;
					}
			}
			res.m_clamped = clamped;
			res.m_srgb_chunk = srgb_chunk;
			res.m_qoi_colorspace = qoi ? (int)qoi_cs : -1;
			res.m_tagged = taggable && (srgb_chunk || qoi);
		}
		else
		{
			const bool store_float32 = (opts.m_exr_float > 0) || ((opts.m_exr_float < 0) && img.m_float32);

			// EXR is RGB or RGBA (write_exr's 1-channel mode is "Y", used only for the split alpha output).
			const int chans[4] = { src[0], src[1], src[2], src[3] };
			const uint32_t n = (write_alpha && !split) ? 4 : 3;
			main_out.m_exr = true;
			main_out.m_exr_chans = n;
			main_out.m_exr_float32 = store_float32;
			if (!build_exr_output(main_out.m_exr_image, img, chans, n, opts, error_msg))
				return false;
			res.m_num_chans = n;
			outputs.push_back(main_out);

			if (split_alpha_file)
			{
				alpha_out.m_exr = true;
				alpha_out.m_exr_chans = 1;
				alpha_out.m_exr_float32 = store_float32;
				if (!build_exr_output(alpha_out.m_exr_image, img, &src[3], 1, opts, error_msg))
					return false;
				outputs.push_back(alpha_out);
			}

			res.m_exr = true;
			res.m_exr_float32 = store_float32;
		}

		res.m_wrote_alpha = (write_alpha && !split) || split_alpha_file;
		if (pResult)
			*pResult = res;
		return true;
	}

	bool save_unpacked_image(const std::string& base_path, const unpacked_image& img, const unpack_save_options& opts, unpack_save_result* pResult,
		std::string& error_msg)
	{
		error_msg.clear();
		if (base_path.empty())
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_msg = "save_unpacked_image: empty path";
			return false;
		}

		basisu::vector<unpack_output> outputs;
		unpack_save_result res;
		if (!build_unpacked_outputs(img, opts, outputs, &res, error_msg))
			return false;

		for (uint32_t i = 0; i < outputs.size(); i++)
		{
			const unpack_output& o = outputs[i];
			const std::string filename = base_path + o.m_suffix + get_unpack_output_ext(o);
			const bool ok = o.m_exr ? write_exr(filename.c_str(), o.m_exr_image, o.m_exr_chans, o.m_exr_float32 ? WRITE_EXR_STORE_FLOATS : 0) :
				write_vec_to_file(filename.c_str(), o.m_data);
			if (!ok)
			{
				error_msg = string_format("failed writing \"%s\"", filename.c_str());
				if (pResult)
					*pResult = res;
				return false;
			}
			res.m_files.push_back(filename);
		}

		if (pResult)
			*pResult = res;
		return true;
	}

} // namespace basisu
