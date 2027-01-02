// File: basisu_image_transcoder.inl - optional JPEG / PNG / WebP / JPEG XL / QOI / TGA / BMP / GIF image input: image_transcoder and get_image_info() (declarations and docs: basisu_transcoder.h).
//
// Included at the END of basisu_transcoder.cpp (after basisu_rt_encode.inl), OUTSIDE the file's `namespace basist {` block: this .inl reopens namespace
// basist itself. Being in the same translation unit gives it the file-static helpers it reuses as they are: encode_pvrtc1_parallel(),
// pvrtc1_4_tile_small_level(), pvrtc1_4_blocks_written(), run_tasks(), run_tasks_with_inline_work(), rt_enc::init_src_desc()/fetch_block() and
// rt_enc::block_rows_per_band(). The imgxc helpers shared with hdr_image_transcoder (dims_ok(), use_job_pool_for(), the mip chain's sizing, destination
// checks and div4 fix-up) are in basisu_image_common.inl, included before this file.
//
// An adapter between the decoder libraries and the existing real-time encoders. No new encoder, packer or threading code:
//  - block formats: basisu_rt_encode_image() (opt-in threading via rt_encode_params::m_allow_job_pool), unmodified;
//  - RGBA32/RGB565/BGR565/RGBA4444: the DDS transcoder's per-block path (rt_enc::fetch_block() + transcode_4x4_block()), serial;
//  - PVRTC1: the whole image gathered into a vector2D<color32>, then encode_pvrtc1() or encode_pvrtc1_parallel() (XUBC7's pattern).
// Wuffs and libjxl decode the whole image (Wuffs has no row API; libjxl emits groups out of order), then encode it in one call. libjpeg/libjpeg-turbo
// stream, by libjpeg_decode_method:
//  - groups: rows are decoded into a buffer of up to BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES, and each full group is encoded (one basisu_rt_encode_image()
//    call per group) before the next is decoded;
//  - streaming: one step of block rows (BASISU_IMAGE_TRANSCODER_STREAM_MIN_BLOCKS_PER_STEP) at a time, decoded then encoded on the calling thread; or,
//    multithreaded (rt_encode block formats with the job pool opt-in), double buffered: job pool tasks encode one buffer of steps while the calling
//    thread decodes the next (run_tasks_with_inline_work());
//  - auto (the default): streaming, except groups for an image that fits one multithreaded streaming buffer and has fewer than twice as many steps as
//    groups' rt_encode bands.
// Every method writes the same bytes: rt_encode's output for a run of whole block rows doesn't depend on how the image is split into calls.
// The optional channel swizzle (decode -> RGBA expansion -> swizzle -> everything else) adds no image copy: block formats pass it to rt_encode
// (rt_encode_params::m_swizzle, composed with the BC5/RG11 packing and alpha-to-opaque), the uncompressed formats apply it in their per-block gather,
// PVRTC1 in one in-place pass over its whole-image buffer. The identity takes exactly the code path it took before the swizzle existed.
// The optional Y flip (y_flip: decode -> RGBA expansion -> swizzle -> flip -> everything else) never streams: every decoder produces one whole-image buffer
// whose rows are in flipped order (libjpeg decodes bottom-up into it, Wuffs reverses its rows in place after the decode), then makes the single whole-image
// consume_rows() call, so the block padding, clipping and PVRTC1 gather all see the flipped image unchanged. The image is completely decoded (and libjpeg
// finished) before the first output byte is written. Off: the code paths above, untouched.
// The file format is never parsed here: only the libraries' public APIs and documented public struct fields are used.
// Raw input (init_rgba32(), image_format::cRGBA32, m_decoder cNone): no decoder; the caller's rows are copied into the buffer a whole-image decoder
// would fill (whole_image_decode() / mip_decode()), and everything after that is the Wuffs/libjxl path, unchanged.

#if BASISD_SUPPORT_IMAGE_INPUT

// Optional SIMD paths of the mipmap chain's 2x2 box downsample (linear channels only) and cr4 filter use BASISD_TRANSCODER_SSE
// (SSE 4.1 / WASM SIMD, defined in transcoder/basisu.h from BASISD_SUPPORT_SSE) or BASISD_TRANSCODER_NEON
// (defined from BASISD_SUPPORT_NEON, AArch64 little-endian only, excluding ARM64EC/WASM), and honor g_transcoder_use_simd.

// Angle-bracket includes, so the single-file transcoder amalgamation (contrib/single_file_transcoder/combine.py) never inlines them.
#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS
	// Declarations only: the implementation is 3rdparty/wuffs/basisu_wuffs.cpp (the app compiles it and adds 3rdparty/wuffs to its include path).
	#include <basisu_wuffs_config.h>
	#include <wuffs-v0.4.c>
#endif

#if BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
	// The app's own libjxl (not part of this repo): only its public decoder API (jxl/decode.h and the headers it includes).
	#include <jxl/decode.h>
	#include <jxl/version.h>
	#if !defined(JPEGXL_NUMERIC_VERSION) || !defined(JPEGXL_COMPUTE_NUMERIC_VERSION) || (JPEGXL_NUMERIC_VERSION < JPEGXL_COMPUTE_NUMERIC_VERSION(0, 11, 0))
		#error "BASISD_SUPPORT_IMAGE_DECODER_LIBJXL needs libjxl 0.11.0 or later (jxl/version.h)"
	#endif
#endif

#if BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG
	// Last: jpeglib.h's jmorecfg.h defines generic macros (LOCAL, GLOBAL, ...), and nothing follows this file in the translation unit.
	#include <stdio.h>
	#include <setjmp.h>
	#include <jpeglib.h>
	#if !((JPEG_LIB_VERSION >= 80) || defined(MEM_SRCDST_SUPPORTED))
		#error "BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG needs a modern libjpeg with jpeg_mem_src() (IJG libjpeg 8+, or libjpeg-turbo)"
	#endif
	#if defined(BITS_IN_JSAMPLE) && (BITS_IN_JSAMPLE != 8)
		#error "BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG needs an 8-bit libjpeg build (BITS_IN_JSAMPLE == 8)"
	#endif
	// JCS_RGB output must be R,G,B bytes (jmorecfg.h's public RGB_* macros; some IJG builds change them).
	#if defined(RGB_RED) && ((RGB_RED != 0) || (RGB_GREEN != 1) || (RGB_BLUE != 2) || (RGB_PIXELSIZE != 3))
		#error "BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG needs a libjpeg build whose JCS_RGB output is R,G,B (RGB_RED 0, RGB_GREEN 1, RGB_BLUE 2, RGB_PIXELSIZE 3)"
	#endif
#endif

namespace basist
{
	static_assert((uint64_t)(BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES) >= 4096, "BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES must be >= 4096");
	static_assert((uint64_t)(BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES) <= 0x7FFFFFFFULL, "BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES must be < 2 GiB");

	void image_info::clear()
	{
		m_format = image_format::cInvalid;
		m_decoder = jpeg_decoder::cAuto;
		m_width = 0;
		m_height = 0;
		m_num_comps = 0;
		m_has_alpha = false;
		m_is_srgb = false;
		m_is_hdr = false;
		m_alpha_premultiplied = false;
	}

	namespace imgxc
	{
		// The Wuffs work buffer cap (the encoder's LDR loader uses the same): 1 GiB + 64 KiB. Bounds what a small corrupt file can make us allocate.
		const uint64_t MAX_WUFFS_WORKBUF_BYTES = (1ULL << 30) + 65536;

		// An out-of-range jpeg_decoder argument (cNone included) is a caller error (as an invalid libjpeg_decode_method is): Debug assert, false.
		static bool check_decoder_arg(jpeg_decoder dec)
		{
			if ((uint32_t)dec >= cImageJPEGDecoderArgTotal)
			{
				BASIST_ASSERT_CALLER_ERROR();
				BASISU_DEVEL_ERROR("image_transcoder: invalid jpeg_decoder value\n");
				return false;
			}
			return true;
		}

		// Picks the decoder for fmt/dec, or returns false if it isn't compiled in (or fmt is invalid).
		static bool resolve_decoder(image_format fmt, jpeg_decoder dec, jpeg_decoder& resolved)
		{
			resolved = jpeg_decoder::cAuto;

			if (!check_decoder_arg(dec))
				return false;

#if !BASISD_SUPPORT_IMAGE_DECODER_WUFFS && !BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG && !BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
			BASISU_DEVEL_ERROR("image_transcoder: no image decoder is compiled in (only init_rgba32() works)\n");
#endif

			switch (fmt)
			{
			case image_format::cJPEG:
			{
				// cLibJXL isn't a JPEG decoder.
				if (dec == jpeg_decoder::cLibJXL)
					return false;
				if ((dec == jpeg_decoder::cLibJPEG) || (dec == jpeg_decoder::cAuto))
				{
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG
					resolved = jpeg_decoder::cLibJPEG;
					return true;
#else
					if (dec == jpeg_decoder::cLibJPEG)
						return false;
#endif
				}
#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS
				resolved = jpeg_decoder::cWuffs;
				return true;
#else
				return false;
#endif
			}
			case image_format::cPNG:
			case image_format::cQOI:
			case image_format::cTGA:
			case image_format::cBMP:
			case image_format::cGIF:
#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS
				resolved = jpeg_decoder::cWuffs;
				return true;
#else
				return false;
#endif
			case image_format::cWebP:
#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS && BASISU_SUPPORT_WEBP
				resolved = jpeg_decoder::cWuffs;
				return true;
#else
				return false;
#endif
			case image_format::cJXL:
				// libjxl only: dec is ignored (any valid value).
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
				resolved = jpeg_decoder::cLibJXL;
				return true;
#else
				return false;
#endif
			default:
				break;
			}
			return false;
		}

		// The swizzle (image_transcoder::transcode_image_level()): resolves (swizzle_r, swizzle_g, swizzle_b, swizzle_a) into e[4]: source channels
		// 0-3, or 4/5 = the constants 0/255 (cImageSwizzleZero/cImageSwizzleOne; rt_encode_params::m_swizzle uses the same values), and
		// cImageSwizzleDefault -> the slot's own index. Returns false (no caller-error report: the callers do that) if any value is outside [-1, 5].
		static bool resolve_swizzle(int swizzle_r, int swizzle_g, int swizzle_b, int swizzle_a, uint8_t e[4])
		{
			const int s[4] = { swizzle_r, swizzle_g, swizzle_b, swizzle_a };
			for (uint32_t i = 0; i < 4; i++)
			{
				if ((s[i] < cImageSwizzleDefault) || (s[i] > cImageSwizzleOne))
					return false;
				e[i] = (uint8_t)((s[i] >= 0) ? s[i] : (int)i);
			}
			return true;
		}

		static bool is_identity_swizzle(const uint8_t e[4])
		{
			return (e[0] == 0) && (e[1] == 1) && (e[2] == 2) && (e[3] == 3);
		}

		// The one rule for "does the swizzled image have alpha": its alpha is A of a file with alpha, a color channel, or the constant 0 (all
		// transparent). The constant 255 is opaque.
		static bool swizzled_has_alpha(const uint8_t e[4], bool file_has_alpha)
		{
			if (e[3] == 3)
				return file_has_alpha;
			return e[3] != cImageSwizzleOne;
		}

		// ---------------------------------------------------------------------------------------------
		// The encode side: one transcode_image_level() call's validated parameters, fed groups of decoded rows.
		// ---------------------------------------------------------------------------------------------
		enum class out_kind { cRT, cUncompressed, cPVRTC1 };

		struct encode_ctx
		{
			out_kind m_kind;
			transcoder_texture_format m_fmt;		// the rt_encode format (cTFBC7_ALT mapped to cTFBC7_RGBA)
			block_format m_bf;						// uncompressed and PVRTC1
			uint8_t* m_pOut;
			uint32_t m_width, m_height, m_num_blocks_x, m_num_blocks_y;
			uint32_t m_bytes_per_block_or_pixel;
			uint32_t m_out_pitch;					// blocks (cRT), pixels (cUncompressed); PVRTC1: num_blocks_x
			uint32_t m_out_rows;					// cUncompressed: pixel rows written (min(image, dest))
			uint32_t m_out_cols = 0;				// cUncompressed: pixels written per row, at most m_out_pitch (0: m_out_pitch). The mip chain writes
													// only the level's width, leaving a wider pitch's padding untouched.

			rt_encode_params m_rt;

			// cUncompressed (transcode_4x4_block() ignores the encoder settings for these formats)
			pack_etc1_etc2_state m_etc_state;

			// cPVRTC1
			basisu::vector2D<color32> m_pvrtc_image;
			bool m_from_alpha;
		};

		// The cRT encode of decoded rows [y0, y0 + num_rows) (consume_rows()'s preconditions): one basisu_rt_encode_image() call, written at the rows' first
		// block row with the output pitch. The rows are whole block rows (and the image's last partial block row is padded by replicating its last row, as a
		// whole-image call would; the ETC1/ETC2 memo state is per call and a pure memo), so the output is byte-identical to encoding the whole image in one
		// call. const: it writes only the output block rows of [y0, y0 + num_rows), so calls for disjoint rows may run concurrently (with
		// ctx.m_rt.m_allow_job_pool false). Can't fail: everything was validated up front.
		static void rt_encode_rows(const encode_ctx& ctx, const uint8_t* pRows, uint32_t num_comps, uint32_t src_pitch, uint32_t y0, uint32_t num_rows)
		{
			BASIST_ASSERT(((y0 & 3) == 0) && (num_rows > 0) && ((y0 + num_rows) <= ctx.m_height) && (((num_rows & 3) == 0) || ((y0 + num_rows) == ctx.m_height)));
			BASIST_ASSERT(ctx.m_kind == out_kind::cRT);

			const uint32_t by0 = y0 >> 2;
			const uint32_t group_num_blocks_y = (num_rows + 3) >> 2;

			uint8_t* pDst = ctx.m_pOut + (size_t)by0 * ctx.m_out_pitch * ctx.m_bytes_per_block_or_pixel;
			const uint32_t dst_blocks = (group_num_blocks_y - 1) * ctx.m_out_pitch + ctx.m_num_blocks_x;

			const bool status = basisu_rt_encode_image(pRows, ctx.m_width, num_rows, num_comps, src_pitch, pDst, dst_blocks, ctx.m_fmt, ctx.m_rt, ctx.m_out_pitch);
			BASIST_ASSERT(status); // validated up front
			BASISU_NOTE_UNUSED(status);
		}

		// Consumes decoded rows [y0, y0 + num_rows) of the image: num_comps (1, 3 or 4) bytes per pixel, src_pitch bytes per row. y0 is a multiple of 4,
		// and num_rows is a multiple of 4 unless the group ends the image. Can't fail: everything was validated up front.
		static void consume_rows(encode_ctx& ctx, const uint8_t* pRows, uint32_t num_comps, uint32_t src_pitch, uint32_t y0, uint32_t num_rows)
		{
			BASIST_ASSERT(((y0 & 3) == 0) && (num_rows > 0) && ((y0 + num_rows) <= ctx.m_height) && (((num_rows & 3) == 0) || ((y0 + num_rows) == ctx.m_height)));

			const uint32_t by0 = y0 >> 2;
			const uint32_t group_num_blocks_y = (num_rows + 3) >> 2;

			switch (ctx.m_kind)
			{
			case out_kind::cRT:
			{
				rt_encode_rows(ctx, pRows, num_comps, src_pitch, y0, num_rows);
				break;
			}
			case out_kind::cUncompressed:
			{
				// As the DDS transcoder: rows at or past the dest's rows, and blocks at or past its pitch, are skipped (transcode_4x4_block()'s clip
				// bounds are unsigned). Block and pixel addresses are relative to this group's first row.
				if (y0 >= ctx.m_out_rows)
					break;

				// The gather expands to RGBA and applies the swizzle (ctx.m_rt.m_swizzle: only this gather reads it for this kind).
				rt_enc::src_desc s;
				rt_enc::init_src_desc(s, pRows, ctx.m_width, num_rows, num_comps, src_pitch, ctx.m_rt.m_swizzle);

				uint8_t* pGroup_out = ctx.m_pOut + (size_t)y0 * ctx.m_out_pitch * ctx.m_bytes_per_block_or_pixel;
				const uint32_t group_out_rows = ctx.m_out_rows - y0;
				const uint32_t out_cols = ctx.m_out_cols ? ctx.m_out_cols : ctx.m_out_pitch;
				BASIST_ASSERT(out_cols <= ctx.m_out_pitch);

				color32 texels[16];
				for (uint32_t gby = 0; gby < group_num_blocks_y; gby++)
				{
					if ((gby * 4) >= group_out_rows)
						break;

					for (uint32_t bx = 0; bx < ctx.m_num_blocks_x; bx++)
					{
						if ((bx * 4) >= out_cols)
							break;

						rt_enc::fetch_block(s, bx, gby, texels);

						if ((out_cols == ctx.m_out_pitch) || ((bx * 4 + 4) <= out_cols))
						{
							transcode_4x4_block(ctx.m_bf, bx, gby, pGroup_out, pGroup_out, texels,
								ctx.m_bytes_per_block_or_pixel, ctx.m_out_pitch, group_out_rows,
								-1, -1, false, false, true, 0, ctx.m_etc_state, -1);
						}
						else
						{
							// The last partial block column with a wider pitch: only the out_cols - bx * 4 valid pixels of each row are copied.
							uint8_t tmp[16 * sizeof(uint32_t)];
							transcode_4x4_block(ctx.m_bf, 0, 0, tmp, tmp, texels, ctx.m_bytes_per_block_or_pixel, 4, 4,
								-1, -1, false, false, true, 0, ctx.m_etc_state, -1);
							const uint32_t n_cols = out_cols - bx * 4, n_rows = basisu::minimum<uint32_t>(4, group_out_rows - gby * 4);
							for (uint32_t r = 0; r < n_rows; r++)
								memcpy(pGroup_out + ((size_t)(gby * 4 + r) * ctx.m_out_pitch + bx * 4) * ctx.m_bytes_per_block_or_pixel,
									tmp + (size_t)r * 4 * ctx.m_bytes_per_block_or_pixel, (size_t)n_cols * ctx.m_bytes_per_block_or_pixel);
						}
					}
				}
				break;
			}
			case out_kind::cPVRTC1:
			{
				// Gather (with the same edge replication) into the whole-image buffer; encoded once all rows are in. Always the identity here: the swizzle
				// is one in-place pass over the whole buffer before the encode (transcode_image_level()), for both of its fill paths.
				const uint8_t identity[4] = { 0, 1, 2, 3 };
				rt_enc::src_desc s;
				rt_enc::init_src_desc(s, pRows, ctx.m_width, num_rows, num_comps, src_pitch, identity);

				color32 texels[16];
				for (uint32_t gby = 0; gby < group_num_blocks_y; gby++)
				{
					for (uint32_t bx = 0; bx < ctx.m_num_blocks_x; bx++)
					{
						rt_enc::fetch_block(s, bx, gby, texels);
						for (uint32_t y = 0; y < 4; y++)
							memcpy(&ctx.m_pvrtc_image(bx * 4, (by0 + gby) * 4 + y), &texels[y * 4], 4 * sizeof(color32));
					}
				}
				break;
			}
			}
		}

		// ---------------------------------------------------------------------------------------------
		// Wuffs: JPEG, PNG, WebP, QOI, TGA, BMP, GIF. Each format's own functions are called (not Wuffs' wuffs_base__image_decoder interface, whose function pointer casts
		// clang's -fsanitize=function rejects), as the encoder's loader does.
		// ---------------------------------------------------------------------------------------------
#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS
		struct wuffs_dec
		{
			basisu::uint8_vec m_mem;
			image_format m_fmt = image_format::cInvalid;

			bool init(image_format fmt)
			{
				m_fmt = fmt;
				wuffs_base__status status = wuffs_base__make_status(nullptr);
				switch (fmt)
				{
				case image_format::cPNG:
					if (!m_mem.try_resize(sizeof__wuffs_png__decoder()))
						return false;
					status = wuffs_png__decoder__initialize((wuffs_png__decoder*)m_mem.data(), m_mem.size(), WUFFS_VERSION, 0);
					break;
				case image_format::cJPEG:
					if (!m_mem.try_resize(sizeof__wuffs_jpeg__decoder()))
						return false;
					status = wuffs_jpeg__decoder__initialize((wuffs_jpeg__decoder*)m_mem.data(), m_mem.size(), WUFFS_VERSION, 0);
					break;
				case image_format::cQOI:
					if (!m_mem.try_resize(sizeof__wuffs_qoi__decoder()))
						return false;
					status = wuffs_qoi__decoder__initialize((wuffs_qoi__decoder*)m_mem.data(), m_mem.size(), WUFFS_VERSION, 0);
					break;
				case image_format::cTGA:
					if (!m_mem.try_resize(sizeof__wuffs_targa__decoder()))
						return false;
					status = wuffs_targa__decoder__initialize((wuffs_targa__decoder*)m_mem.data(), m_mem.size(), WUFFS_VERSION, 0);
					break;
				case image_format::cBMP:
					if (!m_mem.try_resize(sizeof__wuffs_bmp__decoder()))
						return false;
					status = wuffs_bmp__decoder__initialize((wuffs_bmp__decoder*)m_mem.data(), m_mem.size(), WUFFS_VERSION, 0);
					break;
				case image_format::cGIF:
					if (!m_mem.try_resize(sizeof__wuffs_gif__decoder()))
						return false;
					status = wuffs_gif__decoder__initialize((wuffs_gif__decoder*)m_mem.data(), m_mem.size(), WUFFS_VERSION, 0);
					break;
#if BASISU_SUPPORT_WEBP
				case image_format::cWebP:
					if (!m_mem.try_resize(sizeof__wuffs_webp__decoder()))
						return false;
					status = wuffs_webp__decoder__initialize((wuffs_webp__decoder*)m_mem.data(), m_mem.size(), WUFFS_VERSION, 0);
					break;
#endif
				default:
					return false;
				}
				return wuffs_base__status__is_ok(&status);
			}

			wuffs_base__status decode_image_config(wuffs_base__image_config* pIC, wuffs_base__io_buffer* pSrc)
			{
				switch (m_fmt)
				{
				case image_format::cPNG: return wuffs_png__decoder__decode_image_config((wuffs_png__decoder*)m_mem.data(), pIC, pSrc);
				case image_format::cJPEG: return wuffs_jpeg__decoder__decode_image_config((wuffs_jpeg__decoder*)m_mem.data(), pIC, pSrc);
				case image_format::cQOI: return wuffs_qoi__decoder__decode_image_config((wuffs_qoi__decoder*)m_mem.data(), pIC, pSrc);
				case image_format::cTGA: return wuffs_targa__decoder__decode_image_config((wuffs_targa__decoder*)m_mem.data(), pIC, pSrc);
				case image_format::cBMP: return wuffs_bmp__decoder__decode_image_config((wuffs_bmp__decoder*)m_mem.data(), pIC, pSrc);
				case image_format::cGIF: return wuffs_gif__decoder__decode_image_config((wuffs_gif__decoder*)m_mem.data(), pIC, pSrc);
#if BASISU_SUPPORT_WEBP
				case image_format::cWebP: return wuffs_webp__decoder__decode_image_config((wuffs_webp__decoder*)m_mem.data(), pIC, pSrc);
#endif
				default: break;
				}
				return wuffs_base__make_status(wuffs_base__error__bad_argument);
			}

			wuffs_base__status decode_frame_config(wuffs_base__frame_config* pFC, wuffs_base__io_buffer* pSrc)
			{
				switch (m_fmt)
				{
				case image_format::cPNG: return wuffs_png__decoder__decode_frame_config((wuffs_png__decoder*)m_mem.data(), pFC, pSrc);
				case image_format::cJPEG: return wuffs_jpeg__decoder__decode_frame_config((wuffs_jpeg__decoder*)m_mem.data(), pFC, pSrc);
				case image_format::cQOI: return wuffs_qoi__decoder__decode_frame_config((wuffs_qoi__decoder*)m_mem.data(), pFC, pSrc);
				case image_format::cTGA: return wuffs_targa__decoder__decode_frame_config((wuffs_targa__decoder*)m_mem.data(), pFC, pSrc);
				case image_format::cBMP: return wuffs_bmp__decoder__decode_frame_config((wuffs_bmp__decoder*)m_mem.data(), pFC, pSrc);
				case image_format::cGIF: return wuffs_gif__decoder__decode_frame_config((wuffs_gif__decoder*)m_mem.data(), pFC, pSrc);
#if BASISU_SUPPORT_WEBP
				case image_format::cWebP: return wuffs_webp__decoder__decode_frame_config((wuffs_webp__decoder*)m_mem.data(), pFC, pSrc);
#endif
				default: break;
				}
				return wuffs_base__make_status(wuffs_base__error__bad_argument);
			}

			uint64_t workbuf_len_max_incl()
			{
				switch (m_fmt)
				{
				case image_format::cPNG: return wuffs_png__decoder__workbuf_len((wuffs_png__decoder*)m_mem.data()).max_incl;
				case image_format::cJPEG: return wuffs_jpeg__decoder__workbuf_len((wuffs_jpeg__decoder*)m_mem.data()).max_incl;
				case image_format::cQOI: return wuffs_qoi__decoder__workbuf_len((wuffs_qoi__decoder*)m_mem.data()).max_incl;
				case image_format::cTGA: return wuffs_targa__decoder__workbuf_len((wuffs_targa__decoder*)m_mem.data()).max_incl;
				case image_format::cBMP: return wuffs_bmp__decoder__workbuf_len((wuffs_bmp__decoder*)m_mem.data()).max_incl;
				case image_format::cGIF: return wuffs_gif__decoder__workbuf_len((wuffs_gif__decoder*)m_mem.data()).max_incl;
#if BASISU_SUPPORT_WEBP
				case image_format::cWebP: return wuffs_webp__decoder__workbuf_len((wuffs_webp__decoder*)m_mem.data()).max_incl;
#endif
				default: break;
				}
				return UINT64_MAX;
			}

			wuffs_base__status decode_frame(wuffs_base__pixel_buffer* pDst, wuffs_base__io_buffer* pSrc, wuffs_base__slice_u8 workbuf)
			{
				switch (m_fmt)
				{
				case image_format::cPNG: return wuffs_png__decoder__decode_frame((wuffs_png__decoder*)m_mem.data(), pDst, pSrc, WUFFS_BASE__PIXEL_BLEND__SRC, workbuf, nullptr);
				case image_format::cJPEG: return wuffs_jpeg__decoder__decode_frame((wuffs_jpeg__decoder*)m_mem.data(), pDst, pSrc, WUFFS_BASE__PIXEL_BLEND__SRC, workbuf, nullptr);
				case image_format::cQOI: return wuffs_qoi__decoder__decode_frame((wuffs_qoi__decoder*)m_mem.data(), pDst, pSrc, WUFFS_BASE__PIXEL_BLEND__SRC, workbuf, nullptr);
				case image_format::cTGA: return wuffs_targa__decoder__decode_frame((wuffs_targa__decoder*)m_mem.data(), pDst, pSrc, WUFFS_BASE__PIXEL_BLEND__SRC, workbuf, nullptr);
				case image_format::cBMP: return wuffs_bmp__decoder__decode_frame((wuffs_bmp__decoder*)m_mem.data(), pDst, pSrc, WUFFS_BASE__PIXEL_BLEND__SRC, workbuf, nullptr);
				case image_format::cGIF: return wuffs_gif__decoder__decode_frame((wuffs_gif__decoder*)m_mem.data(), pDst, pSrc, WUFFS_BASE__PIXEL_BLEND__SRC, workbuf, nullptr);
#if BASISU_SUPPORT_WEBP
				case image_format::cWebP: return wuffs_webp__decoder__decode_frame((wuffs_webp__decoder*)m_mem.data(), pDst, pSrc, WUFFS_BASE__PIXEL_BLEND__SRC, workbuf, nullptr);
#endif
				default: break;
				}
				return wuffs_base__make_status(wuffs_base__error__bad_argument);
			}
		};

		// The headers: the image config (dimensions, the reported pixel format) and the first frame's config. dec and src stay ready for a decode_frame().
		// uncovered_fill: the pixels the first frame doesn't cover (a GIF or APNG frame smaller than the image) get the background color Wuffs reports for
		// that frame (GIF: transparent black; PNG: transparent black for a pixel format with alpha, palette or 16 bits, else opaque black), RGBA8.
		// has_uncovered: false when the frame covers the whole image.
		static bool wuffs_read_info(wuffs_dec& dec, wuffs_base__io_buffer& src, wuffs_base__image_config& ic, const uint8_t* pData, uint32_t data_size, image_format fmt, image_info& info,
			bool& has_uncovered, uint8_t uncovered_fill[4])
		{
			if (!dec.init(fmt))
				return false;

			// The whole file is in memory: a closed reader, so running out of data is an error, never a suspension.
			src = wuffs_base__ptr_u8__reader(const_cast<uint8_t*>(pData), data_size, true);
			memset(&ic, 0, sizeof(ic));
			wuffs_base__status status = dec.decode_image_config(&ic, &src);
			if (!wuffs_base__status__is_ok(&status))
			{
				BASISU_DEVEL_ERROR("image_transcoder: Wuffs: %s\n", wuffs_base__status__message(&status));
				return false;
			}

			const uint32_t width = wuffs_base__pixel_config__width(&ic.pixcfg);
			const uint32_t height = wuffs_base__pixel_config__height(&ic.pixcfg);
			if (!dims_ok(width, height))
			{
				BASISU_DEVEL_ERROR("image_transcoder: unsupported image dimensions %ux%u\n", width, height);
				return false;
			}

			// Components from what Wuffs reports: gray or color, and whether the first frame may have alpha.
			wuffs_base__pixel_format pixfmt = wuffs_base__pixel_config__pixel_format(&ic.pixcfg);
			bool opaque = wuffs_base__image_config__first_frame_is_opaque(&ic) ||
				(wuffs_base__pixel_format__transparency(&pixfmt) == WUFFS_BASE__PIXEL_ALPHA_TRANSPARENCY__OPAQUE);

			// The first frame's config (decode_frame() then decodes that frame): its bounds and background color.
			wuffs_base__frame_config fc;
			memset(&fc, 0, sizeof(fc));
			status = dec.decode_frame_config(&fc, &src);
			if (!wuffs_base__status__is_ok(&status))
			{
				BASISU_DEVEL_ERROR("image_transcoder: Wuffs: %s\n", wuffs_base__status__message(&status));
				return false;
			}
			const wuffs_base__rect_ie_u32 bounds = wuffs_base__frame_config__bounds(&fc);
			has_uncovered = (bounds.min_incl_x != 0) || (bounds.min_incl_y != 0) || (bounds.max_excl_x != width) || (bounds.max_excl_y != height);
			const wuffs_base__color_u32_argb_nonpremul bg = wuffs_base__color_u32_argb_premul__as__color_u32_argb_nonpremul(wuffs_base__frame_config__background_color(&fc));
			uncovered_fill[0] = (uint8_t)(bg >> 16);
			uncovered_fill[1] = (uint8_t)(bg >> 8);
			uncovered_fill[2] = (uint8_t)bg;
			uncovered_fill[3] = (uint8_t)(bg >> 24);
			// The alpha report agrees with the fill: a not fully opaque background outside the first frame means the image has alpha.
			if (has_uncovered && (uncovered_fill[3] != 255))
				opaque = false;
			const bool gray = (wuffs_base__pixel_format__coloration(&pixfmt) == WUFFS_BASE__PIXEL_COLORATION__GRAY);

			info.m_format = fmt;
			info.m_decoder = jpeg_decoder::cWuffs;
			info.m_width = width;
			info.m_height = height;
			info.m_num_comps = (gray ? 1 : 3) + (opaque ? 0 : 1);
			info.m_has_alpha = !opaque;
			info.m_is_srgb = true;
			return true;
		}

		// Decodes the whole image to 8-bit RGBA (straight alpha, as Wuffs decodes it) into pDst (expected_width * expected_height * 4 bytes, tightly packed).
		// expected_width/expected_height: the dimensions init() saw (the libjpeg path checks the same way).
		static bool wuffs_decode(const uint8_t* pData, uint32_t data_size, image_format fmt, uint32_t expected_width, uint32_t expected_height, uint8_t* pDst, size_t dst_size)
		{
			wuffs_dec dec;
			wuffs_base__io_buffer src;
			wuffs_base__image_config ic;
			image_info info;
			bool has_uncovered = false;
			uint8_t uncovered_fill[4];
			if (!wuffs_read_info(dec, src, ic, pData, data_size, fmt, info, has_uncovered, uncovered_fill))
				return false;

			const uint32_t width = info.m_width, height = info.m_height;
			if ((width != expected_width) || (height != expected_height) || (dst_size != (size_t)width * height * 4))
			{
				// The borrowed file data changed after init().
				BASIST_ASSERT_CALLER_ERROR();
				BASISU_DEVEL_ERROR("image_transcoder: the image's dimensions changed since init() (the data must stay unchanged)\n");
				return false;
			}

			uint64_t workbuf_len = dec.workbuf_len_max_incl();

			// Wuffs v0.4's WebP workbuf_len() leaves out the width*height alpha plane its VP8 decoder needs for a lossy image with alpha (found only in
			// decode_frame()); always add it, as the encoder's loader does. (Only within the cap, so the sum can't wrap.)
			if ((fmt == image_format::cWebP) && (workbuf_len <= MAX_WUFFS_WORKBUF_BYTES))
				workbuf_len += (uint64_t)width * height;

			if ((workbuf_len > MAX_WUFFS_WORKBUF_BYTES) || (workbuf_len > (uint64_t)SIZE_MAX))
			{
				BASISU_DEVEL_ERROR("image_transcoder: Wuffs work buffer too large\n");
				return false;
			}

			wuffs_base__pixel_config__set(&ic.pixcfg, WUFFS_BASE__PIXEL_FORMAT__RGBA_NONPREMUL, WUFFS_BASE__PIXEL_SUBSAMPLING__NONE, width, height);

			wuffs_base__pixel_buffer pb;
			memset(&pb, 0, sizeof(pb));
			wuffs_base__status status = wuffs_base__pixel_buffer__set_from_slice(&pb, &ic.pixcfg, wuffs_base__make_slice_u8(pDst, dst_size));
			if (!wuffs_base__status__is_ok(&status))
				return false;

			basisu::uint8_vec workbuf;
			if (!workbuf.try_resize((size_t)workbuf_len))
				return false;

			// The first frame (APNG, animated GIF; wuffs_read_info() read its config). Pixels outside it: the background color Wuffs reports.
			if (has_uncovered)
			{
				for (size_t i = 0; i < dst_size; i += 4)
					memcpy(pDst + i, uncovered_fill, 4);
			}

			status = dec.decode_frame(&pb, &src, wuffs_base__make_slice_u8(workbuf.data(), workbuf.size()));
			if (!wuffs_base__status__is_ok(&status))
			{
				BASISU_DEVEL_ERROR("image_transcoder: Wuffs: %s\n", wuffs_base__status__message(&status));
				return false;
			}
			return true;
		}

		static bool wuffs_info(const uint8_t* pData, uint32_t data_size, image_format fmt, image_info& info)
		{
			wuffs_dec dec;
			wuffs_base__io_buffer src;
			wuffs_base__image_config ic;
			bool has_uncovered = false;
			uint8_t uncovered_fill[4];
			return wuffs_read_info(dec, src, ic, pData, data_size, fmt, info, has_uncovered, uncovered_fill);
		}
#endif // BASISD_SUPPORT_IMAGE_DECODER_WUFFS

		// y_flip for the whole-image decoders (Wuffs, libjxl: they can't decode bottom-up) and raw input: reverses the order of num_rows rows of pitch bytes, in place
		// (no allocation, can't fail).
		static void flip_rows_in_place(uint8_t* pRows, size_t pitch, uint32_t num_rows)
		{
			for (uint32_t y = 0; y < num_rows / 2; y++)
			{
				uint8_t* pA = pRows + (size_t)y * pitch;
				std::swap_ranges(pA, pA + pitch, pRows + (size_t)(num_rows - 1 - y) * pitch);
			}
		}

		// ---------------------------------------------------------------------------------------------
		// libjxl (JPEG XL), LDR only. Only libjxl's public decoder API and its documented structs (JxlBasicInfo, JxlExtraChannelInfo,
		// JxlColorEncoding) are used: the file is never parsed here. A simple event loop over the whole in-memory file (closed input, so running out
		// of data is an error): BASIC_INFO -> COLOR_ENCODING (lossy/XYB: output sRGB) -> NEED_IMAGE_OUT_BUFFER (our RGBA8 buffer, alpha as stored) ->
		// FULL_IMAGE (the first frame, coalesced). Every other status is an error, libjxl's accept/reject is final, and anything after the first frame
		// (more frames, metadata boxes, trailing bytes) is never read. The decoded image then takes the Wuffs whole-image path unchanged.
		// libjxl manages its own memory (its default allocator), like libjpeg; JPEG XL images are limited to BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION
		// (default 8192) per side, and callers can read get_image_info() first and decide. With the job pool, libjxl's parallel work runs on it through
		// jxl_runner().
		// ---------------------------------------------------------------------------------------------
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
		// JxlParallelRunner adapter (jxl/parallel_runner.h) backed by transcoder_job_pool.
		// Installed only when cDecodeFlagsAllowJobPool is set, a global pool exists, and the image is large enough to benefit.
		// Per the JxlParallelRunner contract: invokes init(jpegxl_opaque, num_threads) once, then dispatches
		// func(jpegxl_opaque, value, thread_id) once for every value in [start_range, end_range) with thread_id in [0, num_threads),
		// waiting for all worker tasks to finish before returning.
		// Neither the runner nor its worker callback throws or allocates. A per-decoder atomic guard rejects any re-entrant call
		// with JXL_PARALLEL_RET_RUNNER_ERROR.
		struct jxl_runner_ctx
		{
			transcoder_job_pool* m_pPool;
			std::atomic<bool> m_active;
			explicit jxl_runner_ctx(transcoder_job_pool* pPool) : m_pPool(pPool), m_active(false) { }
		};

		struct jxl_run_state
		{
			void* m_pJpegxl_opaque;
			JxlParallelRunFunction m_func;
			std::atomic<uint64_t> m_next;	// 64-bit atomic counter so end_range near UINT32_MAX cannot wrap
			uint64_t m_end;
		};

		static void jxl_run_task(void* pData, uint32_t task_index)
		{
			jxl_run_state* pState = static_cast<jxl_run_state*>(pData);
			for (;;)
			{
				const uint64_t val = pState->m_next.fetch_add(1, std::memory_order_relaxed);
				if (val >= pState->m_end)
					break;
				pState->m_func(pState->m_pJpegxl_opaque, (uint32_t)val, task_index);
			}
		}

		static JxlParallelRetCode jxl_runner(void* pRunner_opaque, void* pJpegxl_opaque, JxlParallelRunInit init, JxlParallelRunFunction func, uint32_t start_range, uint32_t end_range)
		{
			if ((!pRunner_opaque) || (!init) || (!func))
				return JXL_PARALLEL_RET_RUNNER_ERROR;
			if (start_range > end_range)
				return JXL_PARALLEL_RET_RUNNER_ERROR;
			if (start_range == end_range)
				return JXL_PARALLEL_RET_SUCCESS;

			jxl_runner_ctx* pCtx = static_cast<jxl_runner_ctx*>(pRunner_opaque);
			if (!pCtx->m_pPool)
				return JXL_PARALLEL_RET_RUNNER_ERROR;

			if (pCtx->m_active.exchange(true))
				return JXL_PARALLEL_RET_RUNNER_ERROR;

			struct active_scope_guard
			{
				std::atomic<bool>& m_flag;
				~active_scope_guard() { m_flag.store(false); }
			} guard = { pCtx->m_active };

			transcoder_job_pool* pPool = pCtx->m_pPool;
			const uint32_t range_count = end_range - start_range;
			const uint32_t pool_threads = basisu::maximum<uint32_t>(pPool->get_total_threads(), 1);
			const uint32_t num_threads = basisu::minimum<uint32_t>(pool_threads, range_count);

			const JxlParallelRetCode init_rc = init(pJpegxl_opaque, num_threads);
			if (init_rc != JXL_PARALLEL_RET_SUCCESS)
				return init_rc;

			if (num_threads <= 1)
			{
				for (uint32_t v = start_range; v < end_range; v++)
					func(pJpegxl_opaque, v, 0);
				return JXL_PARALLEL_RET_SUCCESS;
			}

			jxl_run_state state;
			state.m_pJpegxl_opaque = pJpegxl_opaque;
			state.m_func = func;
			state.m_next.store(start_range, std::memory_order_relaxed);
			state.m_end = end_range;
			run_tasks(pPool, num_threads, jxl_run_task, &state);
			return JXL_PARALLEL_RET_SUCCESS;
		}

		// Owns one JxlDecoder (with its runner context) for one call: destroyed on every return path.
		struct jxl_decoder_owner
		{
			jxl_runner_ctx m_runner;
			JxlDecoder* m_pDec;

			jxl_decoder_owner() : m_runner(nullptr), m_pDec(nullptr)
			{
			}
			~jxl_decoder_owner()
			{
				if (m_pDec)
					JxlDecoderDestroy(m_pDec);
			}

			// Creates the decoder over the whole file (closed input) with the events subscribed. Optionally on the job pool.
			bool begin(const uint8_t* pData, uint32_t data_size, int events, transcoder_job_pool* pPool)
			{
				m_pDec = JxlDecoderCreate(nullptr);	// libjxl's default allocator
				if (!m_pDec)
					return false;
				m_runner.m_pPool = pPool;
				if (pPool && (JxlDecoderSetParallelRunner(m_pDec, jxl_runner, &m_runner) != JXL_DEC_SUCCESS))
					return false;
				if (JxlDecoderSubscribeEvents(m_pDec, events) != JXL_DEC_SUCCESS)
					return false;
				if (JxlDecoderSetInput(m_pDec, pData, data_size) != JXL_DEC_SUCCESS)
					return false;
				JxlDecoderCloseInput(m_pDec);
				return true;
			}
		};

		// Cap on extra channels accepted by this transcoder (alpha counts as one; ISO/IEC 18181-1 allows up to 4096 extra channels, each requiring its own decoded plane).
		enum { cJXLMaxExtraChannels = 8 };

		// Checked at BASIC_INFO, before libjxl goes further (jxl_info() and jxl_decode()). False: rejected (an image too large, too many extra
		// channels, CMYK). Only libjxl's documented structs (JxlBasicInfo, JxlExtraChannelInfo) are read.
		static bool jxl_check_basic_info(JxlDecoder* pDec, const JxlBasicInfo& bi)
		{
			// libjxl reports the upright size (width and height swapped for orientations 5-8), as it decodes.
			// The JPEG XL size limit (libjxl's working memory grows with the image), within the general one.
			if ((!dims_ok(bi.xsize, bi.ysize)) || (bi.xsize > (uint32_t)(BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION)) || (bi.ysize > (uint32_t)(BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION)))
			{
				BASISU_DEVEL_ERROR("image_transcoder: libjxl: unsupported image dimensions %ux%u (JPEG XL limit %u)\n", bi.xsize, bi.ysize, (uint32_t)(BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION));
				return false;
			}

			if (bi.num_extra_channels > (uint32_t)cJXLMaxExtraChannels)
			{
				BASISU_DEVEL_ERROR("image_transcoder: libjxl: too many extra channels (%u, limit %u)\n", bi.num_extra_channels, (uint32_t)cJXLMaxExtraChannels);
				return false;
			}

			// CMYK (a black extra channel) isn't supported.
			for (uint32_t i = 0; i < bi.num_extra_channels; i++)
			{
				JxlExtraChannelInfo eci;
				if (JxlDecoderGetExtraChannelInfo(pDec, i, &eci) != JXL_DEC_SUCCESS)
					return false;
				if (eci.type == JXL_CHANNEL_BLACK)
				{
					BASISU_DEVEL_ERROR("image_transcoder: libjxl: CMYK JPEG XL images aren't supported\n");
					return false;
				}
			}
			return true;
		}

		// Fills info from the basic info (already passed jxl_check_basic_info()) and the original color encoding (both libjxl's documented structs).
		// False: rejected (an HDR image whose color is only an ICC profile).
		static bool jxl_fill_info(JxlDecoder* pDec, const JxlBasicInfo& bi, image_info& info)
		{
			// The original color encoding, if it's an enum (else only an ICC profile).
			JxlColorEncoding ce;
			memset(&ce, 0, sizeof(ce));
			const bool has_enum = JxlDecoderGetColorAsEncodedProfile(pDec, JXL_COLOR_PROFILE_TARGET_ORIGINAL, &ce) == JXL_DEC_SUCCESS;

			// HDR: float samples, a PQ or HLG transfer function, or linear samples of more than 8 bits.
			const bool is_float = bi.exponent_bits_per_sample > 0;
			const bool is_hdr = is_float ||
				(has_enum && ((ce.transfer_function == JXL_TRANSFER_FUNCTION_PQ) || (ce.transfer_function == JXL_TRANSFER_FUNCTION_HLG) ||
					((ce.transfer_function == JXL_TRANSFER_FUNCTION_LINEAR) && (bi.bits_per_sample > 8))));
			if (is_float && !has_enum)
			{
				// Its transfer function and primaries are only in the ICC profile, which isn't parsed here.
				BASISU_DEVEL_ERROR("image_transcoder: libjxl: float JPEG XL images with only an ICC color profile aren't supported\n");
				return false;
			}

			info.m_format = image_format::cJXL;
			info.m_decoder = jpeg_decoder::cLibJXL;
			info.m_width = bi.xsize;
			info.m_height = bi.ysize;
			if (is_hdr)
			{
				// Not supported yet: described as RGB without alpha (the future HDR path's shape); every target is unsupported.
				info.m_num_comps = 3;
				info.m_has_alpha = false;
				info.m_is_srgb = false;
				info.m_is_hdr = true;
				return true;
			}
			const bool has_alpha = bi.alpha_bits > 0;
			info.m_num_comps = ((bi.num_color_channels == 1) ? 1 : 3) + (has_alpha ? 1 : 0);
			info.m_has_alpha = has_alpha;
			info.m_alpha_premultiplied = has_alpha && (bi.alpha_premultiplied != 0);
			// Lossy (XYB) images are decoded to sRGB; the others as stored: linear only if the original transfer function is linear.
			info.m_is_srgb = !(bi.uses_original_profile && has_enum && (ce.transfer_function == JXL_TRANSFER_FUNCTION_LINEAR));
			info.m_is_hdr = false;
			return true;
		}

		// Header only: the basic info and the color encoding (no pixel decode, no job pool).
		static bool jxl_info(const uint8_t* pData, uint32_t data_size, image_info& info)
		{
			jxl_decoder_owner d;
			if (!d.begin(pData, data_size, JXL_DEC_BASIC_INFO | JXL_DEC_COLOR_ENCODING, nullptr))
				return false;

			JxlBasicInfo bi;
			memset(&bi, 0, sizeof(bi));
			bool have_basic_info = false;
			for (;;)
			{
				const JxlDecoderStatus status = JxlDecoderProcessInput(d.m_pDec);
				if ((status == JXL_DEC_BASIC_INFO) && (!have_basic_info))
				{
					if ((JxlDecoderGetBasicInfo(d.m_pDec, &bi) != JXL_DEC_SUCCESS) || (!jxl_check_basic_info(d.m_pDec, bi)))
						return false;
					have_basic_info = true;
				}
				else if ((status == JXL_DEC_COLOR_ENCODING) && have_basic_info)
					return jxl_fill_info(d.m_pDec, bi, info);
				else
				{
					BASISU_DEVEL_ERROR("image_transcoder: libjxl: status %i (1: error: a corrupt or unsupported file, or out of memory; 2: truncated)\n", (int)status);
					return false;
				}
			}
		}

		// Decodes the whole (LDR) image to 8-bit RGBA (straight alpha) into pDst (expected_width * expected_height * 4 bytes, tightly packed). Callers
		// decode into their own scratch buffer, so a failure leaves the output untouched. Gray images (num_color_channels == 1) are decoded by libjxl
		// as gray (1 channel, or 2 with alpha) into the front of pDst, then expanded in place to RGBA (gray copied to R, G and B), so R == G == B.
		// pPool: run libjxl's parallel work on this job pool (nullptr: the calling thread only).
		static bool jxl_decode(const uint8_t* pData, uint32_t data_size, uint32_t expected_width, uint32_t expected_height, uint8_t* pDst, size_t dst_size, transcoder_job_pool* pPool)
		{
			jxl_decoder_owner d;
			if (!d.begin(pData, data_size, JXL_DEC_BASIC_INFO | JXL_DEC_COLOR_ENCODING | JXL_DEC_FULL_IMAGE, pPool))
				return false;

			// Alpha is passed through as stored: premultiplied files stay premultiplied (image_info::m_alpha_premultiplied).
			JxlPixelFormat pixel_format = { 4, JXL_TYPE_UINT8, JXL_NATIVE_ENDIAN, 0 };
			JxlBasicInfo bi;
			memset(&bi, 0, sizeof(bi));
			bool have_basic_info = false, have_color = false, have_buffer = false;
			for (;;)
			{
				const JxlDecoderStatus status = JxlDecoderProcessInput(d.m_pDec);
				if ((status == JXL_DEC_BASIC_INFO) && (!have_basic_info))
				{
					if ((JxlDecoderGetBasicInfo(d.m_pDec, &bi) != JXL_DEC_SUCCESS) || (!jxl_check_basic_info(d.m_pDec, bi)))
						return false;
					have_basic_info = true;

					// HDR images never get here (transcode_image_level() / the mip chain refuse them first).
					if ((bi.xsize != expected_width) || (bi.ysize != expected_height) || (dst_size != (size_t)expected_width * expected_height * 4))
					{
						// The borrowed file data changed after init().
						BASIST_ASSERT_CALLER_ERROR();
						BASISU_DEVEL_ERROR("image_transcoder: the image's dimensions changed since init() (the data must stay unchanged)\n");
						return false;
					}

					// Gray: ask libjxl for its own gray output (plus alpha if present); expanded to RGBA below.
					if (bi.num_color_channels == 1)
						pixel_format.num_channels = (bi.alpha_bits > 0) ? 2 : 1;
				}
				else if ((status == JXL_DEC_COLOR_ENCODING) && have_basic_info && (!have_color))
				{
					have_color = true;

					// Lossy (XYB) images: libjxl converts to sRGB itself (no CMS needed); the read-back must confirm it (gray: primaries don't apply).
					// Lossless images: as stored.
					if (!bi.uses_original_profile)
					{
						JxlColorEncoding srgb;
						memset(&srgb, 0, sizeof(srgb));
						srgb.color_space = (bi.num_color_channels == 1) ? JXL_COLOR_SPACE_GRAY : JXL_COLOR_SPACE_RGB;
						srgb.white_point = JXL_WHITE_POINT_D65;
						srgb.primaries = JXL_PRIMARIES_SRGB;
						srgb.transfer_function = JXL_TRANSFER_FUNCTION_SRGB;
						srgb.rendering_intent = JXL_RENDERING_INTENT_RELATIVE;
						if (JxlDecoderSetOutputColorProfile(d.m_pDec, &srgb, nullptr, 0) != JXL_DEC_SUCCESS)
						{
							BASISU_DEVEL_ERROR("image_transcoder: libjxl: can't decode this lossy image to sRGB\n");
							return false;
						}

						JxlColorEncoding out;
						memset(&out, 0, sizeof(out));
						if ((JxlDecoderGetColorAsEncodedProfile(d.m_pDec, JXL_COLOR_PROFILE_TARGET_DATA, &out) != JXL_DEC_SUCCESS) ||
							(out.transfer_function != JXL_TRANSFER_FUNCTION_SRGB) || (out.white_point != JXL_WHITE_POINT_D65) ||
							((bi.num_color_channels != 1) && (out.primaries != JXL_PRIMARIES_SRGB)))
						{
							BASISU_DEVEL_ERROR("image_transcoder: libjxl: this lossy image's output isn't sRGB\n");
							return false;
						}
					}
				}
				else if ((status == JXL_DEC_NEED_IMAGE_OUT_BUFFER) && have_color && (!have_buffer))
				{
					// dst_size == width * height * 4 (checked above): out_size <= dst_size, no overflow.
					const size_t out_size = (dst_size / 4) * pixel_format.num_channels;
					size_t size = 0;
					if ((JxlDecoderImageOutBufferSize(d.m_pDec, &pixel_format, &size) != JXL_DEC_SUCCESS) || (size != out_size))
					{
						BASISU_DEVEL_ERROR("image_transcoder: libjxl: unexpected output buffer size\n");
						return false;
					}
					if (JxlDecoderSetImageOutBuffer(d.m_pDec, &pixel_format, pDst, out_size) != JXL_DEC_SUCCESS)
						return false;
					have_buffer = true;
				}
				else if ((status == JXL_DEC_FULL_IMAGE) && have_buffer)
				{
					// The first frame is complete: done (later frames and boxes are never read).
					// Gray: expand in place from the end backwards (pixel i's gray bytes are at or before its RGBA bytes, so none is overwritten
					// before it's read).
					const size_t num_pixels = dst_size / 4;
					if (pixel_format.num_channels == 1)
					{
						for (size_t i = num_pixels; i-- > 0; )
						{
							const uint8_t g = pDst[i];
							uint8_t* pOut = pDst + i * 4;
							pOut[0] = g; pOut[1] = g; pOut[2] = g; pOut[3] = 255;
						}
					}
					else if (pixel_format.num_channels == 2)
					{
						for (size_t i = num_pixels; i-- > 0; )
						{
							const uint8_t g = pDst[i * 2], a = pDst[i * 2 + 1];
							uint8_t* pOut = pDst + i * 4;
							pOut[0] = g; pOut[1] = g; pOut[2] = g; pOut[3] = a;
						}
					}
					else
					{
						BASIST_ASSERT(pixel_format.num_channels == 4);
					}
					return true;
				}
				else
				{
					BASISU_DEVEL_ERROR("image_transcoder: libjxl: status %i (1: error: a corrupt or unsupported file, or out of memory; 2: truncated)\n", (int)status);
					return false;
				}
			}
		}
#endif // BASISD_SUPPORT_IMAGE_DECODER_LIBJXL

		// Raw cRGBA32 input: copies width x height RGBA8 pixels, rows pitch pixels apart in pSrc, tightly packed into pDst.
		static void raw_rgba32_copy(const uint8_t* pSrc, uint32_t width, uint32_t height, uint32_t pitch, uint8_t* pDst)
		{
			const size_t row_bytes = (size_t)width * 4, src_stride = (size_t)pitch * 4;
			if (src_stride == row_bytes)
			{
				memcpy(pDst, pSrc, row_bytes * height);
				return;
			}
			for (uint32_t y = 0; y < height; y++)
				memcpy(pDst + row_bytes * y, pSrc + src_stride * y, row_bytes);
		}

		// Raw cRGBA32 input is copied (raw_pitch: its row pitch in pixels; ignored otherwise).
		// The whole-image decoders (Wuffs, libjxl): decodes info's image to 8-bit RGBA into pDst (width * height * 4 bytes, tightly packed; pixels a
		// decoder doesn't write keep their contents). use_job_pool: libjxl's parallel work may run on the global job pool.
		static bool whole_image_decode(const uint8_t* pData, uint32_t data_size, const image_info& info, uint32_t raw_pitch, uint8_t* pDst, size_t dst_size, bool use_job_pool)
		{
			if (info.m_format == image_format::cRGBA32)
			{
				if (dst_size < (size_t)info.m_width * info.m_height * 4)
					return false;
				raw_rgba32_copy(pData, info.m_width, info.m_height, raw_pitch, pDst);
				return true;
			}
			BASISU_NOTE_UNUSED(raw_pitch);
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
			if (info.m_decoder == jpeg_decoder::cLibJXL)
				return jxl_decode(pData, data_size, info.m_width, info.m_height, pDst, dst_size, use_job_pool ? basisu_transcoder_get_job_pool() : nullptr);
#endif
#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS
			if (info.m_decoder == jpeg_decoder::cWuffs)
				return wuffs_decode(pData, data_size, info.m_format, info.m_width, info.m_height, pDst, dst_size);
#endif
			BASISU_NOTE_UNUSED(pData);
			BASISU_NOTE_UNUSED(data_size);
			BASISU_NOTE_UNUSED(info);
			BASISU_NOTE_UNUSED(pDst);
			BASISU_NOTE_UNUSED(dst_size);
			BASISU_NOTE_UNUSED(use_job_pool);
			return false;
		}

		// ---------------------------------------------------------------------------------------------
		// libjpeg / libjpeg-turbo (the same jpeglib.h decode API). Errors and warnings longjmp() back to the libjpeg-calling function that armed the
		// jmp_buf (each one arms it before its first libjpeg call). Every value that must survive a longjmp lives in a jpeg_stream owned by the caller
		// (not an automatic of the setjmp function), and nothing with a destructor is created between setjmp() and the libjpeg calls. libjpeg is
		// only called on the transcoding thread; the streaming MT path calls it while encode tasks run, only through run_tasks_with_inline_work(),
		// whose wait_group() always follows (a longjmp never leaves the jpeg_* helper that armed it, so it never skips a wait).
		// ---------------------------------------------------------------------------------------------
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG
#if defined(_MSC_VER)
	// C4611: setjmp/longjmp and C++ object destruction. Each setjmp function below holds no objects with destructors (see above).
	// C4324: jpeg_err_mgr (and jpeg_stream, which embeds it) is padded because jmp_buf is 16-byte aligned on x64 (informational).
	#pragma warning(push)
	#pragma warning(disable: 4611 4324)
#endif
		struct jpeg_err_mgr
		{
			struct jpeg_error_mgr m_pub;	// first: libjpeg passes &m_pub as cinfo->err
			jmp_buf m_jmp;
		};

		static void jpeg_err_exit(j_common_ptr cinfo)
		{
			longjmp(reinterpret_cast<jpeg_err_mgr*>(cinfo->err)->m_jmp, 1);
		}

		// Warnings (msg_level -1: e.g. truncated or corrupt data, which libjpeg would otherwise decode as gray) are errors. Trace messages are ignored.
		static void jpeg_emit_message(j_common_ptr cinfo, int msg_level)
		{
			if (msg_level < 0)
				longjmp(reinterpret_cast<jpeg_err_mgr*>(cinfo->err)->m_jmp, 1);
		}

		// Never print anything.
		static void jpeg_output_message(j_common_ptr cinfo)
		{
			(void)cinfo;
		}

		// The most scans a JPEG may have (a many-scan progressive file costs a full coefficient pass per scan: a CPU DoS). As libjpeg-turbo's
		// djpeg -maxscans / TJPARAM_SCANLIMIT; valid files have far fewer (a typical progressive JPEG has about 10).
		enum { cJPEGMaxScans = 256 };

		// libjpeg's progress hook, used only for the scan cap: past it, an error through error_exit (the same longjmp as every other error).
		static void jpeg_progress(j_common_ptr cinfo)
		{
			if (cinfo->is_decompressor && (reinterpret_cast<j_decompress_ptr>(cinfo)->input_scan_number > (int)cJPEGMaxScans))
				(*cinfo->err->error_exit)(cinfo);
		}

		struct jpeg_stream
		{
			struct jpeg_decompress_struct m_cinfo;
			struct jpeg_progress_mgr m_progress;
			jpeg_err_mgr m_err;
			bool m_created;
			uint32_t m_num_comps;

			jpeg_stream() : m_created(false), m_num_comps(0)
			{
				memset(&m_cinfo, 0, sizeof(m_cinfo));
				memset(&m_progress, 0, sizeof(m_progress));
				memset(&m_err, 0, sizeof(m_err));
			}

			~jpeg_stream();
		};

		// jpeg_destroy_decompress() with the jmp_buf armed in this frame (libjpeg's own destroy never errors today, but an error_exit
		// must never jump into a frame that has returned).
		static void jpeg_destroy(jpeg_stream& js)
		{
			if (!js.m_created)
				return;
			js.m_created = false;
			if (setjmp(js.m_err.m_jmp))
				return;
			jpeg_destroy_decompress(&js.m_cinfo);
		}

		jpeg_stream::~jpeg_stream()
		{
			jpeg_destroy(*this);
		}

		// Creates the decompressor and reads the header. On success, m_num_comps is 1 (gray) or 3 (RGB) and the output colorspace is set.
		static bool jpeg_begin(jpeg_stream& js, const uint8_t* pData, uint32_t data_size)
		{
			js.m_cinfo.err = jpeg_std_error(&js.m_err.m_pub);
			js.m_err.m_pub.error_exit = jpeg_err_exit;
			js.m_err.m_pub.emit_message = jpeg_emit_message;
			js.m_err.m_pub.output_message = jpeg_output_message;

			if (setjmp(js.m_err.m_jmp))
				return false;

			// Marked created first: if jpeg_create_decompress() itself fails partway (out of memory), jpeg_destroy_decompress() still frees what
			// it allocated. That's safe on a partly built object (cinfo is zeroed, and libjpeg's destroy skips a null memory manager).
			js.m_created = true;
			jpeg_create_decompress(&js.m_cinfo);
			js.m_progress.progress_monitor = jpeg_progress;
			js.m_cinfo.progress = &js.m_progress;

			// The library only reads the source (const_cast: older headers declare the pointer non-const).
			jpeg_mem_src(&js.m_cinfo, const_cast<unsigned char*>(pData), (unsigned long)data_size);

			if (jpeg_read_header(&js.m_cinfo, TRUE) != JPEG_HEADER_OK)
				return false;

			// 8-bit samples only (rejects 12/16-bit and 2-7 bit lossless).
			if (js.m_cinfo.data_precision != 8)
			{
				BASISU_DEVEL_ERROR("image_transcoder: libjpeg: unsupported sample precision %i\n", js.m_cinfo.data_precision);
				return false;
			}

			switch (js.m_cinfo.jpeg_color_space)
			{
			case JCS_GRAYSCALE:
				js.m_num_comps = 1;
				js.m_cinfo.out_color_space = JCS_GRAYSCALE;
				break;
			case JCS_YCbCr:
			case JCS_RGB:
				js.m_num_comps = 3;
				js.m_cinfo.out_color_space = JCS_RGB;
				break;
			default:
				// CMYK, YCCK, unknown, and IJG libjpeg 9's BG_RGB/BG_YCC.
				BASISU_DEVEL_ERROR("image_transcoder: libjpeg: unsupported color space %i\n", (int)js.m_cinfo.jpeg_color_space);
				return false;
			}

			if (!dims_ok(js.m_cinfo.image_width, js.m_cinfo.image_height))
			{
				BASISU_DEVEL_ERROR("image_transcoder: unsupported image dimensions %ux%u\n", (uint32_t)js.m_cinfo.image_width, (uint32_t)js.m_cinfo.image_height);
				return false;
			}

			return true;
		}

		static bool jpeg_start(jpeg_stream& js)
		{
			if (setjmp(js.m_err.m_jmp))
				return false;

			if (!jpeg_start_decompress(&js.m_cinfo))
				return false;

			if ((js.m_cinfo.output_width != js.m_cinfo.image_width) || (js.m_cinfo.output_height != js.m_cinfo.image_height) ||
				((uint32_t)js.m_cinfo.output_components != js.m_num_comps))
			{
				// E.g. a libjpeg build whose RGB output isn't 3 bytes per pixel (RGB_PIXELSIZE).
				BASISU_DEVEL_ERROR("image_transcoder: libjpeg: unexpected output layout\n");
				return false;
			}
			return true;
		}

		// Reads the next num_rows rows into pDst (pitch bytes apart), 4 rows per call.
		// bottom_up: the rows are stored last to first, so pDst then holds them in flipped order.
		static bool jpeg_read_rows(jpeg_stream& js, uint8_t* pDst, uint32_t pitch, uint32_t num_rows, bool bottom_up = false)
		{
			if (setjmp(js.m_err.m_jmp))
				return false;

			uint32_t done = 0;
			while (done < num_rows)
			{
				JSAMPROW rows[4];
				const uint32_t n = basisu::minimum<uint32_t>(4, num_rows - done);
				for (uint32_t i = 0; i < n; i++)
					rows[i] = pDst + (size_t)(bottom_up ? (num_rows - 1 - (done + i)) : (done + i)) * pitch;

				const JDIMENSION got = jpeg_read_scanlines(&js.m_cinfo, rows, n);
				if (!got)
					return false; // a suspension: can't happen with an in-memory source
				done += got;
			}
			return true;
		}

		static bool jpeg_finish(jpeg_stream& js)
		{
			if (setjmp(js.m_err.m_jmp))
				return false;

			// Warnings already longjmp (jpeg_emit_message()).
			return jpeg_finish_decompress(&js.m_cinfo) != 0;
		}

		static bool libjpeg_info(const uint8_t* pData, uint32_t data_size, image_info& info)
		{
			jpeg_stream js;
			if (!jpeg_begin(js, pData, data_size))
				return false;

			info.m_format = image_format::cJPEG;
			info.m_decoder = jpeg_decoder::cLibJPEG;
			info.m_width = js.m_cinfo.image_width;
			info.m_height = js.m_cinfo.image_height;
			info.m_num_comps = js.m_num_comps;
			info.m_has_alpha = false;
			info.m_is_srgb = true;
			return true;
		}

		// A buffer of decoded rows. NOT zero-filled: jpeg_read_rows() writes every row before consume_rows()/rt_encode_rows() reads it. (A
		// basisu::uint8_vec's try_resize() memsets the whole buffer, up to BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES per transcode call: a full extra
		// write pass over memory that is overwritten right away. gcc used to fold that malloc + memset into calloc(), which is free for a fresh mmap,
		// but only while the allocation was inlined into its caller.)
		class row_buffer
		{
		public:
			row_buffer() : m_p(nullptr) { }
			~row_buffer() { free(m_p); }

			bool try_alloc(size_t size)
			{
				BASIST_ASSERT((!m_p) && (size > 0));
				m_p = static_cast<uint8_t*>(malloc(size));
				return m_p != nullptr;
			}

			uint8_t* data() const { return m_p; }

		private:
			uint8_t* m_p;

			row_buffer(const row_buffer&);
			row_buffer& operator=(const row_buffer&);
		};

		// Starts the decompressor and streams the whole image through consume_rows() in chunks of rows_per_chunk rows (a nonzero multiple of 4; the last
		// chunk may be shorter), one chunk buffer, decoding and encoding alternately on the calling thread. The caller calls jpeg_finish().
		static bool libjpeg_run_chunks(jpeg_stream& js, encode_ctx& ctx, uint32_t rows_per_chunk)
		{
			BASIST_ASSERT((rows_per_chunk > 0) && ((rows_per_chunk & 3) == 0));

			const uint32_t height = ctx.m_height;
			const uint32_t num_comps = js.m_num_comps;
			const uint32_t pitch = ctx.m_width * num_comps;

			row_buffer rows;
			if (!rows.try_alloc((size_t)rows_per_chunk * pitch))
				return false;

			if (!jpeg_start(js))
				return false;

			for (uint32_t y0 = 0; y0 < height; y0 += rows_per_chunk)
			{
				const uint32_t n = basisu::minimum<uint32_t>(rows_per_chunk, height - y0);
				if (!jpeg_read_rows(js, rows.data(), pitch, n))
					return false;

				consume_rows(ctx, rows.data(), num_comps, pitch, y0, n);
			}

			return true;
		}

		// y_flip: decodes the whole image into one buffer, last row first (so the buffer holds the flipped image), finishes the decoder, and only then encodes
		// the buffer with one consume_rows() call, as the Wuffs path does: a failed decode never touches the output. Calls jpeg_finish() itself (the caller
		// must not). The row pointers handed to libjpeg run backwards through the buffer: every one is inside it (row index num_rows - 1 - (done + i),
		// 0 <= index < height), and libjpeg writes exactly output_width * components bytes per row, as it does for the forward order.
		static bool libjpeg_run_whole_flipped(jpeg_stream& js, encode_ctx& ctx)
		{
			const uint32_t pitch = ctx.m_width * js.m_num_comps;

			basisu::uint8_vec rows;
			if (!rows.try_resize((size_t)ctx.m_height * pitch))	// dims_ok(): width * height * 4 fits size_t
			{
				BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: out of memory (y_flip decodes the whole image)\n");
				return false;
			}

			if (!jpeg_start(js) || !jpeg_read_rows(js, rows.data(), pitch, ctx.m_height, true) || !jpeg_finish(js))
				return false;

			consume_rows(ctx, rows.data(), js.m_num_comps, pitch, 0, ctx.m_height);
			return true;
		}

		// ---- libjpeg_decode_method::cStreaming, multithreaded (double buffered).
		// The shared state of one transcode, on libjpeg_run_stream_mt()'s stack (every group is waited on before it continues or returns).
		struct stream_mt
		{
			const encode_ctx* m_pCtx;					// read-only in the tasks
			uint32_t m_num_comps, m_pitch, m_step_rows;
			const uint8_t* m_pEnc_rows;					// the buffer the tasks encode: image rows [m_enc_y0, m_enc_y0 + m_enc_num_rows); written only between groups
			uint32_t m_enc_y0, m_enc_num_rows;
			jpeg_stream* m_pJS;							// the next buffer's decode: calling thread only
			uint8_t* m_pDec_rows;
			uint32_t m_dec_num_rows;
			bool m_dec_ok;
		};

		// Task i: encodes step i of the buffer being encoded (its rows and its output block rows are its own).
		static void stream_task(void* pData, uint32_t task_index)
		{
			const stream_mt& s = *static_cast<const stream_mt*>(pData);
			BASIST_ASSERT(!s.m_pCtx->m_rt.m_allow_job_pool);	// a task never opens a group of its own
			const uint32_t r0 = task_index * s.m_step_rows;
			BASIST_ASSERT(r0 < s.m_enc_num_rows);
			const uint32_t rn = basisu::minimum<uint32_t>(s.m_step_rows, s.m_enc_num_rows - r0);
			rt_encode_rows(*s.m_pCtx, s.m_pEnc_rows + (size_t)r0 * s.m_pitch, s.m_num_comps, s.m_pitch, s.m_enc_y0 + r0, rn);
		}

		// The calling thread's work while the tasks run: decodes the next buffer. A libjpeg error longjmps back into jpeg_read_rows() (which armed it), so
		// it returns false here; the failure is recorded and this returns normally, so run_tasks_with_inline_work() always waits.
		static void stream_inline_decode(void* pData)
		{
			stream_mt& s = *static_cast<stream_mt*>(pData);
			s.m_dec_ok = jpeg_read_rows(*s.m_pJS, s.m_pDec_rows, s.m_pitch, s.m_dec_num_rows);
		}

		// Starts the decompressor and streams the image in buffers of buf_rows rows (a multiple of step_rows of at least 2 steps, or the whole image rounded up
		// to a multiple of 4). The first buffer is decoded with no tasks in existence. Then per buffer, one group: its steps are queued as tasks, the calling
		// thread decodes the next buffer into the other one, then waits (run_tasks_with_inline_work()); the last buffer is encoded with run_tasks(). Tasks of
		// buffer g read only buffer g & 1; the decode during group g writes only buffer (g + 1) & 1, whose readers (group g - 1) completed at that group's
		// wait. The caller calls jpeg_finish() (no task exists then).
		static bool libjpeg_run_stream_mt(jpeg_stream& js, const encode_ctx& ctx, uint32_t step_rows, uint32_t buf_rows, transcoder_job_pool* pPool)
		{
			BASIST_ASSERT((step_rows > 0) && ((step_rows & 3) == 0) && (buf_rows >= step_rows) && ((buf_rows & 3) == 0));
			BASIST_ASSERT(!ctx.m_rt.m_allow_job_pool);
			BASIST_ASSERT(pPool && (pPool->get_total_threads() >= 2));

			const uint32_t height = ctx.m_height;
			const uint32_t pitch = ctx.m_width * js.m_num_comps;

			// The second buffer only holds what's left after the first (not allocated if nothing is).
			const uint32_t n0 = basisu::minimum<uint32_t>(buf_rows, height);
			const uint32_t n1 = basisu::minimum<uint32_t>(buf_rows, height - n0);

			row_buffer bufs[2];
			if (!bufs[0].try_alloc((size_t)n0 * pitch))
				return false;
			if ((n1) && (!bufs[1].try_alloc((size_t)n1 * pitch)))
				return false;

			if (!jpeg_start(js))
				return false;

			if (!jpeg_read_rows(js, bufs[0].data(), pitch, n0))
				return false;

			stream_mt s;
			s.m_pCtx = &ctx;
			s.m_num_comps = js.m_num_comps;
			s.m_pitch = pitch;
			s.m_step_rows = step_rows;
			s.m_pJS = &js;

			uint32_t y0 = 0, n = n0, cur = 0;
			for (;;)
			{
				s.m_pEnc_rows = bufs[cur].data();
				s.m_enc_y0 = y0;
				s.m_enc_num_rows = n;

				const uint32_t next_y0 = y0 + n;
				s.m_dec_num_rows = basisu::minimum<uint32_t>(buf_rows, height - next_y0);
				const uint32_t num_tasks = (n + step_rows - 1) / step_rows;

				if (!s.m_dec_num_rows)
				{
					// The last buffer: nothing left to decode.
					run_tasks(pPool, num_tasks, stream_task, &s);
					break;
				}

				// A full buffer (>= 2 steps): never a lone task beside the inline work.
				BASIST_ASSERT(num_tasks >= 2);
				s.m_pDec_rows = bufs[cur ^ 1].data();
				s.m_dec_ok = true;
				run_tasks_with_inline_work(pPool, num_tasks, stream_task, stream_inline_decode, &s);

				// Checked only after the wait: this buffer's tasks have all completed.
				if (!s.m_dec_ok)
					return false;

				y0 = next_y0;
				n = s.m_dec_num_rows;
				cur ^= 1;
			}

			return true;
		}

		// Decodes and encodes the image (the caller validated everything else) with the given method; with y_flip, whole and flipped (the method isn't honored).
		static bool libjpeg_transcode(const uint8_t* pData, uint32_t data_size, encode_ctx& ctx, libjpeg_decode_method method, bool y_flip)
		{
			jpeg_stream js;
			if (!jpeg_begin(js, pData, data_size))
				return false;

			if ((js.m_cinfo.image_width != ctx.m_width) || (js.m_cinfo.image_height != ctx.m_height))
			{
				// The borrowed file data changed after init().
				BASIST_ASSERT_CALLER_ERROR();
				BASISU_DEVEL_ERROR("image_transcoder: the image's dimensions changed since init() (the data must stay unchanged)\n");
				return false;
			}

			// Returns its result directly: it calls jpeg_finish() itself (a second jpeg_finish_decompress() would be a libjpeg state error).
			if (y_flip)
				return libjpeg_run_whole_flipped(js, ctx);

			const uint32_t height = ctx.m_height;
			const uint32_t pitch = ctx.m_width * js.m_num_comps;
			const uint32_t height4 = (height + 3) & ~3U;

			// The streaming plan. The step: at least BASISU_IMAGE_TRANSCODER_STREAM_MIN_BLOCKS_PER_STEP blocks and at least one block row, at most the image.
			uint64_t step_block_rows = ((uint64_t)(BASISU_IMAGE_TRANSCODER_STREAM_MIN_BLOCKS_PER_STEP) + ctx.m_num_blocks_x - 1) / ctx.m_num_blocks_x;
			step_block_rows = basisu::minimum<uint64_t>(basisu::maximum<uint64_t>(step_block_rows, 1), ctx.m_num_blocks_y);
			const uint32_t step_rows = (uint32_t)step_block_rows * 4;

			// Multithreaded: an rt_encode block format with the opt-in (ctx.m_rt.m_allow_job_pool: cDecodeFlagsAllowJobPool, a global job pool and more than
			// BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS blocks), a pool with at least one helper thread, at least 2 steps, and room for at least 2 steps
			// per buffer in BASISU_IMAGE_TRANSCODER_MAX_STREAM_BYTES. Otherwise every step is decoded then encoded on the calling thread (uncompressed and
			// PVRTC1 always: their gather is serial).
			// A buffer holds T x BASISU_IMAGE_TRANSCODER_STREAM_STEPS_PER_THREAD steps (T = the pool's threads, incl. the calling thread), within the byte
			// budget; with 4+ threads also at most max(2T, ceil(total steps / 4)): about 4 buffers per image (so the decode overlaps the encode); the cap is
			// never below 2T. (2-3 threads: unchanged; smaller buffers measured slower there.)
			transcoder_job_pool* pPool = nullptr;
			uint32_t total_threads = 0;
			uint64_t total_steps = 0;	// set (>= 2) only when the multithreaded plan is considered
			uint64_t buf_rows = 0;
			if ((ctx.m_kind == out_kind::cRT) && (ctx.m_rt.m_allow_job_pool))
			{
				pPool = basisu_transcoder_get_job_pool();
				total_threads = pPool ? pPool->get_total_threads() : 0;
				if ((total_threads >= 2) && (height > step_rows))
				{
					total_steps = (ctx.m_num_blocks_y + step_block_rows - 1) / step_block_rows;
					const uint64_t step_bytes = (uint64_t)step_rows * pitch;
					uint64_t buf_steps = basisu::minimum<uint64_t>((uint64_t)total_threads * (uint64_t)(BASISU_IMAGE_TRANSCODER_STREAM_STEPS_PER_THREAD),
						((uint64_t)(BASISU_IMAGE_TRANSCODER_MAX_STREAM_BYTES) / 2) / step_bytes);
					if (total_threads >= 4)
						buf_steps = basisu::minimum<uint64_t>(buf_steps, basisu::maximum<uint64_t>((uint64_t)total_threads * 2, (total_steps + 3) / 4));
					if (buf_steps >= 2)
						buf_rows = basisu::minimum<uint64_t>(buf_steps * step_rows, (uint64_t)height4);
				}
			}

			// cAuto streams (less memory; single threaded within ~1% of groups or faster), except an rt_encode block format with the job pool (2+ threads)
			// whose image fits one streaming buffer (or one step): then nothing would overlap the decode, and streaming's one task per step would be coarser
			// than groups' banded encode of the same rows (the same memory: both hold the whole image). It then takes the groups path, unless the image has
			// at least twice as many steps as groups' rt_encode bands (rt_enc::block_rows_per_band() of the whole image, 1 if serial; a one-buffer image is
			// one group at the default byte budgets): then the steps are the finer split, and it streams.
			if (method == libjpeg_decode_method::cAuto)
			{
				bool one_buffer = (ctx.m_kind == out_kind::cRT) && (ctx.m_rt.m_allow_job_pool) && (total_threads >= 2) &&
					((height <= step_rows) || (buf_rows >= height4));
				if ((one_buffer) && (total_steps >= 2))
				{
					transcoder_job_pool* pBand_pool = nullptr;
					const uint32_t rows_per_band = rt_enc::block_rows_per_band(ctx.m_num_blocks_x, ctx.m_num_blocks_y, true, pBand_pool);
					const uint64_t group_bands = rows_per_band ? (((uint64_t)ctx.m_num_blocks_y + rows_per_band - 1) / rows_per_band) : 1;
					if (total_steps >= 2 * group_bands)
						one_buffer = false;
				}
				method = one_buffer ? libjpeg_decode_method::cGroups : libjpeg_decode_method::cStreaming;
			}

			bool status;
			if (method == libjpeg_decode_method::cGroups)
			{
				// Rows per group: as many whole block rows as fit in the byte budget (at least 1 block row), at most the whole image.
				uint64_t group_rows = ((uint64_t)(BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES) / pitch) & ~3ULL;
				group_rows = basisu::maximum<uint64_t>(group_rows, 4);
				group_rows = basisu::minimum<uint64_t>(group_rows, (uint64_t)height4);

				status = libjpeg_run_chunks(js, ctx, (uint32_t)group_rows);
			}
			else
			{
				// Each step is one basisu_rt_encode_image() call (on the calling thread, or one task): never banded inside, and a task never opens a group.
				// (PVRTC1's encode after the gather threads on its own: it doesn't read this.)
				ctx.m_rt.m_allow_job_pool = false;

				if (buf_rows)
					status = libjpeg_run_stream_mt(js, ctx, step_rows, (uint32_t)buf_rows, pPool);
				else
					status = libjpeg_run_chunks(js, ctx, step_rows);
			}

			if (!status)
				return false;

			return jpeg_finish(js);
		}

		// The mip chain's whole-image decode: every row expanded to RGBA (g,g,g,255 / r,g,b,255) into pDst (width x height), through a small chunk
		// buffer; jpeg_finish() before returning, so true = the file decoded cleanly.
		static bool libjpeg_decode_rgba(const uint8_t* pData, uint32_t data_size, uint32_t width, uint32_t height, color32* pDst)
		{
			jpeg_stream js;
			if (!jpeg_begin(js, pData, data_size))
				return false;

			if ((js.m_cinfo.image_width != width) || (js.m_cinfo.image_height != height))
			{
				// The borrowed file data changed after init().
				BASIST_ASSERT_CALLER_ERROR();
				BASISU_DEVEL_ERROR("image_transcoder: the image's dimensions changed since init() (the data must stay unchanged)\n");
				return false;
			}

			const uint32_t num_comps = js.m_num_comps;
			const uint32_t pitch = width * num_comps;
			const uint32_t chunk_rows = basisu::minimum<uint32_t>(64, height);

			basisu::uint8_vec rows;
			if (!rows.try_resize((size_t)chunk_rows * pitch))
				return false;

			if (!jpeg_start(js))
				return false;

			for (uint32_t y0 = 0; y0 < height; y0 += chunk_rows)
			{
				const uint32_t n = basisu::minimum<uint32_t>(chunk_rows, height - y0);
				if (!jpeg_read_rows(js, rows.data(), pitch, n))
					return false;

				for (uint32_t r = 0; r < n; r++)
				{
					const uint8_t* pS = rows.data() + (size_t)r * pitch;
					color32* pD = pDst + (size_t)(y0 + r) * width;
					if (num_comps == 1)
					{
						for (uint32_t x = 0; x < width; x++)
							pD[x].set(pS[x], pS[x], pS[x], 255);
					}
					else
					{
						for (uint32_t x = 0; x < width; x++)
							pD[x].set(pS[x * 3 + 0], pS[x * 3 + 1], pS[x * 3 + 2], 255);
					}
				}
			}

			return jpeg_finish(js);
		}
#if defined(_MSC_VER)
	#pragma warning(pop)
#endif
#endif // BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG

		static bool read_info(const uint8_t* pData, uint32_t data_size, image_format fmt, jpeg_decoder dec, image_info& info)
		{
			info.clear();

			// Raw pixels carry no size: image_transcoder::init_rgba32() is their only entry.
			if (fmt == image_format::cRGBA32)
			{
				BASIST_ASSERT_CALLER_ERROR();
				BASISU_DEVEL_ERROR("image_transcoder: image_format::cRGBA32 isn't a file format (use image_transcoder::init_rgba32())\n");
				return false;
			}

			if ((!pData) || (!data_size))
				return false;

			jpeg_decoder resolved;
			if (!resolve_decoder(fmt, dec, resolved))
				return false;

			bool status = false;
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG
			if (resolved == jpeg_decoder::cLibJPEG)
				status = libjpeg_info(pData, data_size, info);
#endif
#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS
			if (resolved == jpeg_decoder::cWuffs)
				status = wuffs_info(pData, data_size, fmt, info);
#endif
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
			if (resolved == jpeg_decoder::cLibJXL)
				status = jxl_info(pData, data_size, info);
#endif
			if (!status)
				info.clear();
			return status;
		}

		static bool is_uncompressed(transcoder_texture_format fmt, block_format& bf)
		{
			switch (fmt)
			{
			case transcoder_texture_format::cTFRGBA32: bf = block_format::cRGBA32; return true;
			case transcoder_texture_format::cTFRGB565: bf = block_format::cRGB565; return true;
			case transcoder_texture_format::cTFBGR565: bf = block_format::cBGR565; return true;
			case transcoder_texture_format::cTFRGBA4444: bf = block_format::cRGBA4444; return true;
			default: break;
			}
			return false;
		}

		static bool is_pvrtc1(transcoder_texture_format fmt, block_format& bf)
		{
			switch (fmt)
			{
			case transcoder_texture_format::cTFPVRTC1_4_RGB: bf = block_format::cPVRTC1_4_RGB; return true;
			case transcoder_texture_format::cTFPVRTC1_4_RGBA: bf = block_format::cPVRTC1_4_RGBA; return true;
			default: break;
			}
			return false;
		}

		static transcoder_texture_format rt_format(transcoder_texture_format fmt)
		{
			return (fmt == transcoder_texture_format::cTFBC7_ALT) ? transcoder_texture_format::cTFBC7_RGBA : fmt;
		}

		// The rt_encode settings of an rt block format (rt_fmt = rt_format()): the encoder flags, and rt_encode's own swizzle = the image swizzle swz
		// composed with the format's channel picks (each one a pick of the swizzled image V, so this is exactly "swizzle first"). rt_encode packs
		// out[0] for BC4/R11, and out[0], out[1] for BC5/RG11: BC5/RG11 store V.r, V.g. Shared by transcode_image_level() and the mip chain (which
		// passes the identity: its image is already swizzled).
		static void set_rt_params(rt_encode_params& p, transcoder_texture_format rt_fmt, uint32_t decode_flags, const uint8_t swz[4], bool from_alpha_flag)
		{
			p.set_high_quality((decode_flags & cDecodeFlagsHighQuality) != 0);
			p.m_full_etc2 = (decode_flags & cDecodeFlagsNoFullETC2Encoder) == 0;
			p.m_bc7_exact_opaque_alpha = (decode_flags & cDecodeFlagsBC7ExactOpaqueAlpha) != 0;

			if (from_alpha_flag && ((rt_fmt == transcoder_texture_format::cTFETC1_RGB) || (rt_fmt == transcoder_texture_format::cTFETC2_RGB)))
			{
				// cDecodeFlagsTranscodeAlphaDataToOpaqueFormats: encode V.a as gray (ETC1: byte-identical to transcode_4x4_block()'s from_alpha path).
				p.m_swizzle[0] = swz[3]; p.m_swizzle[1] = swz[3]; p.m_swizzle[2] = swz[3]; p.m_swizzle[3] = swz[3];
			}
			else
			{
				// Every other format, BC4/EAC R11 (out[0] = V.r) and BC5/EAC RG11 (out[0], out[1] = V.r, V.g) included.
				memcpy(p.m_swizzle, swz, 4);
			}
		}

		// ---------------------------------------------------------------------------------------------
		// The mipmap chain (image_transcoder::get_mip_chain_info() / transcode_mip_chain()).
		// ---------------------------------------------------------------------------------------------

		// round(65535 * srgb_to_linear(v / 255)), v = 0..255
		static const uint16_t g_mip_srgb8_to_linear16[256] =
		{
			0,20,40,60,80,99,119,139,159,179,199,219,241,264,288,313,
			340,367,396,427,458,491,526,562,599,637,677,718,761,805,851,898,
			947,997,1048,1101,1156,1212,1270,1330,1391,1453,1517,1583,1651,1720,1790,1863,
			1937,2013,2090,2170,2250,2333,2418,2504,2592,2681,2773,2866,2961,3058,3157,3258,
			3360,3464,3570,3678,3788,3900,4014,4129,4247,4366,4488,4611,4736,4864,4993,5124,
			5257,5392,5530,5669,5810,5953,6099,6246,6395,6547,6700,6856,7014,7174,7335,7500,
			7666,7834,8004,8177,8352,8528,8708,8889,9072,9258,9445,9635,9828,10022,10219,10417,
			10619,10822,11028,11235,11446,11658,11873,12090,12309,12530,12754,12980,13209,13440,13673,13909,
			14146,14387,14629,14874,15122,15371,15623,15878,16135,16394,16656,16920,17187,17456,17727,18001,
			18277,18556,18837,19121,19407,19696,19987,20281,20577,20876,21177,21481,21787,22096,22407,22721,
			23038,23357,23678,24002,24329,24658,24990,25325,25662,26001,26344,26688,27036,27386,27739,28094,
			28452,28813,29176,29542,29911,30282,30656,31033,31412,31794,32179,32567,32957,33350,33745,34143,
			34544,34948,35355,35764,36176,36591,37008,37429,37852,38278,38706,39138,39572,40009,40449,40891,
			41337,41785,42236,42690,43147,43606,44069,44534,45002,45473,45947,46423,46903,47385,47871,48359,
			48850,49344,49841,50341,50844,51349,51858,52369,52884,53401,53921,54445,54971,55500,56032,56567,
			57105,57646,58190,58737,59287,59840,60396,60955,61517,62082,62650,63221,63795,64372,64952,65535,
		};

		// ceil(65535 * srgb_to_linear((i + 0.5) / 255)), i = 0..254: the smallest 16-bit linear value that rounds to sRGB code i + 1 (strictly increasing)
		static const uint16_t g_mip_linear16_to_srgb8_thresh[255] =
		{
			10,30,50,70,90,110,130,150,170,189,209,230,253,276,301,327,
			354,382,412,443,475,509,544,580,618,657,698,740,783,828,875,923,
			972,1023,1075,1129,1185,1242,1300,1360,1422,1486,1551,1617,1685,1755,1827,1900,
			1975,2052,2130,2210,2292,2376,2461,2548,2637,2727,2820,2914,3010,3108,3208,3309,
			3412,3518,3625,3734,3844,3957,4072,4188,4307,4427,4550,4674,4800,4928,5059,5191,
			5325,5461,5599,5740,5882,6026,6173,6321,6471,6624,6778,6935,7094,7255,7418,7583,
			7750,7919,8091,8265,8440,8618,8798,8981,9165,9352,9541,9732,9925,10121,10318,10518,
			10720,10925,11132,11341,11552,11765,11981,12199,12420,12643,12868,13095,13325,13557,13791,14028,
			14267,14508,14752,14998,15247,15498,15751,16007,16265,16525,16788,17054,17321,17592,17864,18139,
			18417,18697,18980,19264,19552,19842,20134,20429,20727,21027,21329,21634,21942,22252,22564,22880,
			23197,23518,23840,24166,24494,24824,25158,25493,25832,26173,26516,26862,27211,27563,27917,28273,
			28633,28995,29359,29727,30097,30469,30845,31223,31603,31987,32373,32762,33153,33547,33944,34344,
			34747,35152,35560,35970,36384,36800,37219,37640,38065,38492,38922,39355,39790,40229,40670,41114,
			41561,42011,42463,42918,43377,43838,44301,44768,45238,45710,46185,46663,47144,47628,48115,48605,
			49097,49593,50091,50592,51096,51604,52114,52627,53142,53661,54183,54708,55235,55766,56300,56836,
			57376,57918,58464,59012,59564,60118,60675,61236,61799,62366,62935,63508,64083,64662,65244,
		};

		// round(32768 / sqrt((i + 0.5) / 128)), i = 32..127 (cNormalizeXYZ's reciprocal square root seed)
		static const uint16_t g_mip_rsqrt_tab[96] =
		{
			65030,64052,63117,62222,61363,60540,59748,58987,58254,57548,56867,56210,55574,54960,54366,53791,
			53233,52693,52169,51660,51165,50685,50218,49763,49321,48890,48470,48061,47663,47273,46894,46523,
			46161,45807,45462,45124,44793,44470,44153,43843,43540,43243,42951,42666,42386,42112,41843,41579,
			41320,41065,40816,40571,40330,40093,39861,39632,39408,39187,38970,38756,38546,38340,38136,37936,
			37739,37545,37354,37166,36980,36798,36618,36441,36266,36093,35924,35756,35591,35428,35267,35109,
			34953,34798,34646,34496,34347,34201,34056,33913,33772,33633,33496,33360,33225,33093,32962,32832,
		};

		// The bucket table of mip_linear16_to_srgb8(): min(254, the number of thresholds <= 16 * b), b = 0..4095. Built once from the threshold table by
		// mip_init_tables(), called by basisu_transcoder_init() (which transcode_mip_chain() requires), so it's only read after that: zero-initialized
		// storage instead of 4 KB of constant data in the binary, and one source of truth.
		static uint8_t g_mip_linear16_to_srgb8_bucket[4096];

		// Both SSE 4.1 / WASM SIMD and NEON mip filters honor g_transcoder_use_simd.

		static void mip_init_tables()
		{
			// The bucket inverse needs every threshold gap >= 16 (at most one threshold per 16-wide bucket). sRGB's linear toe guarantees it at 8-bit
			// sRGB / 16-bit linear: the gaps start at ~19.9 per code (65535 / (12.92 * 255)) and only grow.
			for (uint32_t i = 1; i < 255; i++)
				BASIST_ASSERT((uint32_t)g_mip_linear16_to_srgb8_thresh[i] >= (uint32_t)g_mip_linear16_to_srgb8_thresh[i - 1] + 16);

			uint32_t s = 0;
			for (uint32_t b = 0; b < 4096; b++)
			{
				while ((s < 255) && (g_mip_linear16_to_srgb8_thresh[s] <= 16 * b))
					s++;
				g_mip_linear16_to_srgb8_bucket[b] = (uint8_t)basisu::minimum<uint32_t>(s, 254);
			}
		}

		// 16-bit linear -> 8-bit sRGB, exactly rounded: the number of thresholds <= x. The thresholds are at least 19 apart, so the 16 values x >> 4
		// covers hold at most one: the bucket's count (that of 16 * (x >> 4)) plus one compare with the next threshold. (The count is capped at 254 so
		// that threshold exists: a capped bucket is past the last threshold, 65244, and the compare adds the 255th.)
		static inline uint32_t mip_linear16_to_srgb8(uint32_t x)
		{
			BASIST_ASSERT(x <= 65535);
			const uint32_t s = g_mip_linear16_to_srgb8_bucket[x >> 4];
			return s + (uint32_t)(x >= g_mip_linear16_to_srgb8_thresh[s]);
		}

		// (sum + n / 2) / n: n is 1, 2, 3, 4, 6 or 9 (n == 4, the plain 2x2 box, is the common case).
		static inline uint32_t mip_avg(uint32_t sum, uint32_t n)
		{
			return (n == 4) ? ((sum + 2) >> 2) : ((sum + (n >> 1)) / n);
		}

		// One output texel: the box average of the tx x ty texels at p (pitch in texels); mip_downsample() uses it for every box except the plain 2x2
		// ones (mip_row_2x2()). Every source texel is read before the caller writes the result (the downsample works in place for levels below 1).
		// Shortcuts (exact: avg(n * v) == v, and to8(to16(v)) == v for every v): all texels equal -> that texel; a channel's values all equal -> that value.
		static inline color32 mip_box_texel(const color32* p, uint32_t pitch, uint32_t tx, uint32_t ty, uint32_t srgb_mask)
		{
			BASIST_ASSERT((tx >= 1) && (tx <= 3) && (ty >= 1) && (ty <= 3));
			color32 t[9];
			t[0] = p[0];	// the loops below rewrite it; makes "t[0] is set" visible to static analysis (MSVC C6001)
			uint32_t n = 0;
			for (uint32_t y = 0; y < ty; y++)
				for (uint32_t x = 0; x < tx; x++)
					t[n++] = p[x + (size_t)y * pitch];

			uint32_t i = 1;
			while ((i < n) && (t[i].m == t[0].m))
				i++;
			if (i == n)
				return t[0];

			color32 r;
			for (uint32_t c = 0; c < 4; c++)
			{
				const uint32_t v0 = t[0].c[c];
				bool all_equal = true;
				for (i = 1; i < n; i++)
					all_equal = all_equal && (t[i].c[c] == v0);
				if (all_equal)
				{
					r.c[c] = (uint8_t)v0;
					continue;
				}

				uint32_t sum = 0;
				if (srgb_mask & (1U << c))
				{
					for (i = 0; i < n; i++)
						sum += g_mip_srgb8_to_linear16[t[i].c[c]];
					r.c[c] = (uint8_t)mip_linear16_to_srgb8(mip_avg(sum, n));
				}
				else
				{
					for (i = 0; i < n; i++)
						sum += t[i].c[c];
					r.c[c] = (uint8_t)mip_avg(sum, n);
				}
			}
			return r;
		}

		// Channel c of one sRGB 2x2 box (texels p[0], p[1] above q[0], q[1]).
		static inline uint8_t mip_srgb_2x2(const color32* p, const color32* q, uint32_t c)
		{
			const uint16_t* T = g_mip_srgb8_to_linear16;
			return (uint8_t)mip_linear16_to_srgb8(((uint32_t)T[p[0].c[c]] + T[p[1].c[c]] + T[q[0].c[c]] + T[q[1].c[c]] + 2) >> 2);
		}

		// Optional SIMD: 4 outputs of the linear 2x2 box, (sum + 2) >> 2 per channel, from texels a[0..7] above b[0..7] (exact: the same bytes as the
		// scalar code). Every source is read before pOut is written. SSE 4.1 (and WASM SIMD: Emscripten compiles it with -msimd128 -msse4.1) when
		// BASISD_SUPPORT_SSE=1 and the caller allows it (basisu_transcoder_init(true)); NEON with BASISD_SUPPORT_NEON=1 on AArch64.
#if BASISD_TRANSCODER_SSE
		static inline void mip_linear_2x2_x4(const color32* a, const color32* b, color32* pOut)
		{
			BASIST_MIP_SIMD_DISPATCH_HOOK(basist::cMipSimd_Box2x2x4);
			const __m128i z = _mm_setzero_si128(), two = _mm_set1_epi16(2);
			const __m128i a0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(a)), a1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(a + 4));
			const __m128i b0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(b)), b1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + 4));
			// 16-bit column sums (a + b): l = texels 0, 1 and h = texels 2, 3 of each load; then texels 0 + 1 and 2 + 3 (unpack lo/hi 64).
			const __m128i l0 = _mm_add_epi16(_mm_unpacklo_epi8(a0, z), _mm_unpacklo_epi8(b0, z)), h0 = _mm_add_epi16(_mm_unpackhi_epi8(a0, z), _mm_unpackhi_epi8(b0, z));
			const __m128i l1 = _mm_add_epi16(_mm_unpacklo_epi8(a1, z), _mm_unpacklo_epi8(b1, z)), h1 = _mm_add_epi16(_mm_unpackhi_epi8(a1, z), _mm_unpackhi_epi8(b1, z));
			const __m128i s0 = _mm_add_epi16(_mm_add_epi16(_mm_unpacklo_epi64(l0, h0), _mm_unpackhi_epi64(l0, h0)), two);
			const __m128i s1 = _mm_add_epi16(_mm_add_epi16(_mm_unpacklo_epi64(l1, h1), _mm_unpackhi_epi64(l1, h1)), two);
			_mm_storeu_si128(reinterpret_cast<__m128i*>(pOut), _mm_packus_epi16(_mm_srli_epi16(s0, 2), _mm_srli_epi16(s1, 2)));
		}
#elif BASISD_TRANSCODER_NEON
		static inline void mip_linear_2x2_x4(const color32* a, const color32* b, color32* pOut)
		{
			BASIST_MIP_SIMD_DISPATCH_HOOK(basist::cMipSimd_Box2x2x4);
			// val[0] = the even texels, val[1] = the odd ones; widening adds, then the rounding narrow shift ((sum + 2) >> 2).
			const uint32x4x2_t va = vld2q_u32(reinterpret_cast<const uint32_t*>(a)), vb = vld2q_u32(reinterpret_cast<const uint32_t*>(b));
			const uint8x16_t ae = vreinterpretq_u8_u32(va.val[0]), ao = vreinterpretq_u8_u32(va.val[1]);
			const uint8x16_t be = vreinterpretq_u8_u32(vb.val[0]), bo = vreinterpretq_u8_u32(vb.val[1]);
			const uint16x8_t lo = vaddw_u8(vaddw_u8(vaddl_u8(vget_low_u8(ae), vget_low_u8(ao)), vget_low_u8(be)), vget_low_u8(bo));
			const uint16x8_t hi = vaddw_high_u8(vaddw_high_u8(vaddl_high_u8(ae, ao), be), bo);
			vst1q_u8(reinterpret_cast<uint8_t*>(pOut), vcombine_u8(vrshrn_n_u16(lo, 2), vrshrn_n_u16(hi, 2)));
		}
#endif

		// n plain 2x2 boxes of one output row, from source rows a and b (output x: texels 2x, 2x + 1 of each). No equal-texel shortcut here: it never
		// changes the output (see mip_box_texel()) and it costs time on photos.
		static void mip_row_2x2(const color32* a, const color32* b, color32* pDst, uint32_t n, uint32_t srgb_mask)
		{
			uint32_t x = 0;
#if BASISD_TRANSCODER_SIMD
			// SIMD with at most one sRGB channel: the linear result, then that channel in scalar code. With two or more the scalar loop below is faster
			// (measured on x86 SSE 4.1 and WASM SIMD). In place, the 4 outputs land below every source still to be read.
			if (g_transcoder_use_simd && !(srgb_mask & (srgb_mask - 1)))
			{
				for (; x + 4 <= n; x += 4)
				{
					color32 t[4];
					mip_linear_2x2_x4(a + 2 * x, b + 2 * x, srgb_mask ? t : (pDst + x));
					if (srgb_mask)
					{
						for (uint32_t i = 0; i < 4; i++)
							for (uint32_t c = 0; c < 4; c++)
								if (srgb_mask & (1U << c))
									t[i].c[c] = mip_srgb_2x2(a + 2 * (x + i), b + 2 * (x + i), c);
						memcpy(pDst + x, t, sizeof(t));
					}
				}
			}
#endif
			for (; x < n; x++)
			{
				const color32* p = a + 2 * x;
				const color32* q = b + 2 * x;
				color32 r;
				for (uint32_t c = 0; c < 4; c++)
					r.c[c] = (srgb_mask & (1U << c)) ? mip_srgb_2x2(p, q, c) : (uint8_t)((p[0].c[c] + p[1].c[c] + q[0].c[c] + q[1].c[c] + 2) >> 2);
				pDst[x] = r;
			}
		}

		// Box downsample of a src_w x src_h level into the max(1, src_w / 2) x max(1, src_h / 2) level at pDst. The last output column (row) of an odd
		// width (height) also takes the leftover source column (row): 3 taps. Two-row bands go through mip_row_2x2() up to the last plain 2x2 box, the
		// rest (fold-in column/row, 1-wide or 1-high levels) through mip_box_texel(). pDst may equal pSrc: output texel i is written after reading its
		// sources, and every source texel a later output reads is at an index >= i (mip_row_2x2()'s SIMD writes 4 outputs after reading their 16 sources).
		static void mip_downsample(const color32* pSrc, uint32_t src_w, uint32_t src_h, color32* pDst, uint32_t srgb_mask)
		{
			const uint32_t dst_w = basisu::maximum<uint32_t>(1, src_w >> 1), dst_h = basisu::maximum<uint32_t>(1, src_h >> 1);
			const uint32_t last_tx = src_w - 2 * (dst_w - 1);					// 1 (width 1), 2, or 3 (odd width >= 3)
			const uint32_t num_2x2 = (last_tx == 2) ? dst_w : (dst_w - 1);		// plain 2x2 boxes per two-row band
			for (uint32_t y = 0; y < dst_h; y++)
			{
				const uint32_t ty = (y == (dst_h - 1)) ? (src_h - 2 * (dst_h - 1)) : 2;
				const color32* pSrc_row = pSrc + (size_t)(2 * y) * src_w;
				color32* pDst_row = pDst + (size_t)y * dst_w;
				uint32_t x = 0;
				if (ty == 2)
				{
					mip_row_2x2(pSrc_row, pSrc_row + src_w, pDst_row, num_2x2, srgb_mask);
					x = num_2x2;
				}
				for (; x < dst_w; x++)
				{
					const uint32_t tx = (x == (dst_w - 1)) ? last_tx : 2;
					pDst_row[x] = mip_box_texel(pSrc_row + 2 * x, src_w, tx, ty, srgb_mask);
				}
			}
		}

		// Clamp-to-edge: i clamped to [0, size - 1].
		static inline uint32_t mip_clamp_index(int i, uint32_t size)
		{
			return (i <= 0) ? 0 : basisu::minimum<uint32_t>((uint32_t)i, size - 1);
		}

		// ---- cr4 (image_mip_filter::cCR4, [-1 9 9 -1] / 16): a src_w x src_h level into the max(1, src_w / 2) x max(1, src_h / 2) level at pDst (the
		// box's sizes). Output x is centered at source 2x + 0.5, taps 2x - 1 .. 2x + 2 with clamp-to-edge addressing: an odd size's leftover column
		// (row) is only reached by the last output's outer tap (weight -1/16; the box folds it in instead), and a 1-wide (1-high) source axis is the
		// identity (the weights sum to one). Per channel, sRGB ones (srgb_mask) in 16-bit linear (the box's table), the others as stored: the exact 2D
		// integer sum, one rounding (sum + 128) >> 8, clamped (the negative lobes overshoot), sRGB converted back exactly rounded. The vertical pass first, per output row y:
		// V = 9 * (row 2y + row 2y + 1) - (row 2y - 1 + row 2y + 2) (rows clamped) over the whole source row, into a buffer padded with clamp texels
		// (texel j at (j + 1) * 4: V[-1] = V[0], V[src_w] = V[src_w + 1] = V[src_w - 1]); then the horizontal pass from it, 9 * (V[2x] + V[2x + 1]) -
		// (V[2x - 1] + V[2x + 2]) + 128, >> 8, clamped. Nothing is rounded in between and nothing overflows, so this is the exact 2D integer sum
		// (the order of the passes can't change a byte). Two versions:
		//  - every channel linear (srgb_mask 0): from the 8-bit rows straight into int16 V, V in [-510, 4590]; the 2D sum is in [-18360, 83640].
		//  - any sRGB channel: each source row once to 16 bits (sRGB channels through the table, the others as stored) into a ring of 4 rows (row r
		//    in slot r & 3), V in int32, in [-131070, 1179630]; the 2D sum is in [-4718520, 21495480].
		// Optional SIMD (the same bytes): SSE 4.1 / WASM SIMD (BASISD_SUPPORT_SSE, and the caller allows it: basisu_transcoder_init(true)), NEON on
		// AArch64 (BASISD_TRANSCODER_NEON); each kernel does whole groups (vertical: 16 values linear, 8 sRGB; horizontal: 4 outputs), scalar code the rest. sRGB channels go back to 8 bits
		// in scalar code (the table inverse). Scratch (sized for the widest source row w): pV16 (srgb_mask 0) or pV32 (any sRGB) (w + 3) * 4 values,
		// pRing (any sRGB) 4 * w * 4. pDst may equal pSrc: output row y is written after its source rows (<= 2y + 2) are read (srgb_mask 0) or
		// converted, and every later source read starts at row 2y + 1 >= y + 1, past output row y's texels (dst_w <= src_w).
		enum { cMipCR4PadTexels = 3 };

		// Pads the V row at pVp (V[-1] first, src_w texels after it): V[-1] = V[0], V[src_w] = V[src_w + 1] = V[src_w - 1].
		template<typename T> static inline void mip_cr4_pad(T* pVp, uint32_t src_w)
		{
			memcpy(pVp, pVp + 4, 4 * sizeof(T));
			memcpy(pVp + (size_t)(src_w + 1) * 4, pVp + (size_t)src_w * 4, 4 * sizeof(T));
			memcpy(pVp + (size_t)(src_w + 2) * 4, pVp + (size_t)src_w * 4, 4 * sizeof(T));
		}

		// One linear 8-bit result from s = 2D sum + 128: (s <= 0) ? 0 : min(s >> 8, 255).
		static inline uint8_t mip_cr4_final8(int32_t s)
		{
			BASIST_ASSERT((s >= -18360 + 128) && (s <= 83640 + 128));
			return (uint8_t)((s <= 0) ? 0 : basisu::minimum<int32_t>(s >> 8, 255));
		}

#if BASISD_TRANSCODER_SIMD
		// The SIMD 16-bit path's last step for 4 outputs: t holds the linear channels' bytes (the sRGB lanes are junk), l every channel's clamped
		// 16-bit value; the sRGB channels go back to 8 bits through the table inverse.
		static inline void mip_cr4_store16(color32* t, const uint16_t* l, uint32_t srgb_mask, color32* pDst)
		{
			for (uint32_t k = 0; k < 4; k++)
				for (uint32_t c = 0; c < 4; c++)
					if (srgb_mask & (1U << c))
						t[k].c[c] = (uint8_t)mip_linear16_to_srgb8(l[k * 4 + c]);
			memcpy(pDst, t, 4 * sizeof(color32));
		}
#endif

#if BASISD_TRANSCODER_SSE
		// int16 V for values [0, n & ~15) of the 8-bit rows p0..p3, 16 (4 texels) per step: 9 * a - b wraps in 16 bits to the exact value (it fits).
		static inline size_t mip_cr4_vert8_simd(const uint8_t* p0, const uint8_t* p1, const uint8_t* p2, const uint8_t* p3, int16_t* pV, size_t n)
		{
			if (n >= 16)
				BASIST_MIP_SIMD_DISPATCH_HOOK(basist::cMipSimd_CR4Vert8);
			const __m128i z = _mm_setzero_si128(), nine = _mm_set1_epi16(9);
			size_t i = 0;
			for (; i + 16 <= n; i += 16)
			{
				const __m128i r0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p0 + i)), r1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p1 + i));
				const __m128i r2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p2 + i)), r3 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p3 + i));
				const __m128i a_lo = _mm_add_epi16(_mm_unpacklo_epi8(r1, z), _mm_unpacklo_epi8(r2, z)), a_hi = _mm_add_epi16(_mm_unpackhi_epi8(r1, z), _mm_unpackhi_epi8(r2, z));
				const __m128i b_lo = _mm_add_epi16(_mm_unpacklo_epi8(r0, z), _mm_unpacklo_epi8(r3, z)), b_hi = _mm_add_epi16(_mm_unpackhi_epi8(r0, z), _mm_unpackhi_epi8(r3, z));
				_mm_storeu_si128(reinterpret_cast<__m128i*>(pV + i), _mm_sub_epi16(_mm_mullo_epi16(a_lo, nine), b_lo));
				_mm_storeu_si128(reinterpret_cast<__m128i*>(pV + i + 8), _mm_sub_epi16(_mm_mullo_epi16(a_hi, nine), b_hi));
			}
			return i;
		}

		// One output's 4 int32 results ((2D sum + 128) >> 8) from u = V[2x - 1], V[2x] and un = V[2x + 1], V[2x + 2] (int16): t = the outer sums
		// (low half) and the inner sums (high half), each in [-1020, 9180]; interleaved (inner, outer) per channel and dotted with (9, -1).
		static inline __m128i mip_cr4_h8(__m128i u, __m128i un, __m128i w, __m128i half)
		{
			const __m128i t = _mm_add_epi16(u, _mm_shuffle_epi32(un, _MM_SHUFFLE(1, 0, 3, 2)));
			return _mm_srai_epi32(_mm_add_epi32(_mm_madd_epi16(_mm_unpacklo_epi16(_mm_srli_si128(t, 8), t), w), half), 8);
		}

		// Outputs [0, dst_w & ~3) of one row from the padded int16 V row pVp, 4 per step: the two saturating packs clamp to [0, 255].
		static inline uint32_t mip_cr4_horiz8_simd(const int16_t* pVp, color32* pDst, uint32_t dst_w)
		{
			if (dst_w >= 4)
				BASIST_MIP_SIMD_DISPATCH_HOOK(basist::cMipSimd_CR4Horiz8);
			const __m128i w = _mm_setr_epi16(9, -1, 9, -1, 9, -1, 9, -1), half = _mm_set1_epi32(128);
			uint32_t x = 0;
			for (; x + 4 <= dst_w; x += 4)
			{
				const int16_t* v = pVp + (size_t)x * 8;
				const __m128i u0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(v)), u1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(v + 8));
				const __m128i u2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(v + 16)), u3 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(v + 24));
				const __m128i u4 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(v + 32));
				const __m128i s01 = _mm_packs_epi32(mip_cr4_h8(u0, u1, w, half), mip_cr4_h8(u1, u2, w, half));
				const __m128i s23 = _mm_packs_epi32(mip_cr4_h8(u2, u3, w, half), mip_cr4_h8(u3, u4, w, half));
				_mm_storeu_si128(reinterpret_cast<__m128i*>(pDst + x), _mm_packus_epi16(s01, s23));
			}
			return x;
		}

		// int32 V for values [0, n & ~7) of the 16-bit rows p0..p3, 8 (2 texels) per step.
		static inline size_t mip_cr4_vert16_simd(const uint16_t* p0, const uint16_t* p1, const uint16_t* p2, const uint16_t* p3, int32_t* pV, size_t n)
		{
			if (n >= 8)
				BASIST_MIP_SIMD_DISPATCH_HOOK(basist::cMipSimd_CR4Vert16);
			const __m128i z = _mm_setzero_si128();
			size_t i = 0;
			for (; i + 8 <= n; i += 8)
			{
				const __m128i r0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p0 + i)), r1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p1 + i));
				const __m128i r2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p2 + i)), r3 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p3 + i));
				const __m128i a_lo = _mm_add_epi32(_mm_unpacklo_epi16(r1, z), _mm_unpacklo_epi16(r2, z)), a_hi = _mm_add_epi32(_mm_unpackhi_epi16(r1, z), _mm_unpackhi_epi16(r2, z));
				const __m128i b_lo = _mm_add_epi32(_mm_unpacklo_epi16(r0, z), _mm_unpacklo_epi16(r3, z)), b_hi = _mm_add_epi32(_mm_unpackhi_epi16(r0, z), _mm_unpackhi_epi16(r3, z));
				_mm_storeu_si128(reinterpret_cast<__m128i*>(pV + i), _mm_sub_epi32(_mm_add_epi32(_mm_slli_epi32(a_lo, 3), a_lo), b_lo));
				_mm_storeu_si128(reinterpret_cast<__m128i*>(pV + i + 4), _mm_sub_epi32(_mm_add_epi32(_mm_slli_epi32(a_hi, 3), a_hi), b_hi));
			}
			return i;
		}

		// Outputs [0, dst_w & ~3) of one row from the padded int32 V row pVp, 4 per step: each lane clamped to [0, 255] (linear) or [0, 65535] (sRGB).
		static inline uint32_t mip_cr4_horiz16_simd(const int32_t* pVp, color32* pDst, uint32_t dst_w, uint32_t srgb_mask)
		{
			if (dst_w >= 4)
				BASIST_MIP_SIMD_DISPATCH_HOOK(basist::cMipSimd_CR4Horiz16);
			const __m128i z = _mm_setzero_si128(), half = _mm_set1_epi32(128);
			const __m128i maxv = _mm_setr_epi32((srgb_mask & 1) ? 65535 : 255, (srgb_mask & 2) ? 65535 : 255, (srgb_mask & 4) ? 65535 : 255, (srgb_mask & 8) ? 65535 : 255);
			uint32_t x = 0;
			for (; x + 4 <= dst_w; x += 4)
			{
				__m128i r[4];
				for (uint32_t k = 0; k < 4; k++)
				{
					const int32_t* v = pVp + (size_t)(x + k) * 8;
					const __m128i s = _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(v + 4)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(v + 8)));
					const __m128i o = _mm_add_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(v)), _mm_loadu_si128(reinterpret_cast<const __m128i*>(v + 12)));
					const __m128i t = _mm_srai_epi32(_mm_add_epi32(_mm_sub_epi32(_mm_add_epi32(_mm_slli_epi32(s, 3), s), o), half), 8);
					r[k] = _mm_min_epi32(_mm_max_epi32(t, z), maxv);
				}
				const __m128i w01 = _mm_packus_epi32(r[0], r[1]), w23 = _mm_packus_epi32(r[2], r[3]);
				color32 t[4];
				uint16_t l[16];
				_mm_storeu_si128(reinterpret_cast<__m128i*>(t), _mm_packus_epi16(w01, w23));
				_mm_storeu_si128(reinterpret_cast<__m128i*>(l), w01);
				_mm_storeu_si128(reinterpret_cast<__m128i*>(l + 8), w23);
				mip_cr4_store16(t, l, srgb_mask, pDst + x);
			}
			return x;
		}
#elif BASISD_TRANSCODER_NEON
		static inline size_t mip_cr4_vert8_simd(const uint8_t* p0, const uint8_t* p1, const uint8_t* p2, const uint8_t* p3, int16_t* pV, size_t n)
		{
			if (n >= 16)
				BASIST_MIP_SIMD_DISPATCH_HOOK(basist::cMipSimd_CR4Vert8);
			size_t i = 0;
			for (; i + 16 <= n; i += 16)
			{
				const uint8x16_t r0 = vld1q_u8(p0 + i), r1 = vld1q_u8(p1 + i), r2 = vld1q_u8(p2 + i), r3 = vld1q_u8(p3 + i);
				const uint16x8_t a_lo = vaddl_u8(vget_low_u8(r1), vget_low_u8(r2)), a_hi = vaddl_high_u8(r1, r2);
				const uint16x8_t b_lo = vaddl_u8(vget_low_u8(r0), vget_low_u8(r3)), b_hi = vaddl_high_u8(r0, r3);
				vst1q_s16(pV + i, vreinterpretq_s16_u16(vsubq_u16(vmulq_n_u16(a_lo, 9), b_lo)));
				vst1q_s16(pV + i + 8, vreinterpretq_s16_u16(vsubq_u16(vmulq_n_u16(a_hi, 9), b_hi)));
			}
			return i;
		}

		// As the SSE version: t = (outer sums | inner sums), then 9 * inner - outer widened to int32 and the rounding shift ((s + 128) >> 8).
		static inline int32x4_t mip_cr4_h8(int16x8_t u, int16x8_t un)
		{
			const int16x8_t t = vaddq_s16(u, vextq_s16(un, un, 4));
			return vrshrq_n_s32(vsubw_s16(vmull_n_s16(vget_high_s16(t), 9), vget_low_s16(t)), 8);
		}

		static inline uint32_t mip_cr4_horiz8_simd(const int16_t* pVp, color32* pDst, uint32_t dst_w)
		{
			if (dst_w >= 4)
				BASIST_MIP_SIMD_DISPATCH_HOOK(basist::cMipSimd_CR4Horiz8);
			uint32_t x = 0;
			for (; x + 4 <= dst_w; x += 4)
			{
				const int16_t* v = pVp + (size_t)x * 8;
				const int16x8_t u0 = vld1q_s16(v), u1 = vld1q_s16(v + 8), u2 = vld1q_s16(v + 16), u3 = vld1q_s16(v + 24), u4 = vld1q_s16(v + 32);
				const int16x8_t s01 = vcombine_s16(vqmovn_s32(mip_cr4_h8(u0, u1)), vqmovn_s32(mip_cr4_h8(u1, u2)));
				const int16x8_t s23 = vcombine_s16(vqmovn_s32(mip_cr4_h8(u2, u3)), vqmovn_s32(mip_cr4_h8(u3, u4)));
				vst1q_u8(reinterpret_cast<uint8_t*>(pDst + x), vcombine_u8(vqmovun_s16(s01), vqmovun_s16(s23)));
			}
			return x;
		}

		static inline size_t mip_cr4_vert16_simd(const uint16_t* p0, const uint16_t* p1, const uint16_t* p2, const uint16_t* p3, int32_t* pV, size_t n)
		{
			if (n >= 8)
				BASIST_MIP_SIMD_DISPATCH_HOOK(basist::cMipSimd_CR4Vert16);
			size_t i = 0;
			for (; i + 8 <= n; i += 8)
			{
				const uint16x8_t r0 = vld1q_u16(p0 + i), r1 = vld1q_u16(p1 + i), r2 = vld1q_u16(p2 + i), r3 = vld1q_u16(p3 + i);
				const uint32x4_t a_lo = vaddl_u16(vget_low_u16(r1), vget_low_u16(r2)), a_hi = vaddl_high_u16(r1, r2);
				const uint32x4_t b_lo = vaddl_u16(vget_low_u16(r0), vget_low_u16(r3)), b_hi = vaddl_high_u16(r0, r3);
				vst1q_s32(pV + i, vreinterpretq_s32_u32(vsubq_u32(vmulq_n_u32(a_lo, 9), b_lo)));
				vst1q_s32(pV + i + 4, vreinterpretq_s32_u32(vsubq_u32(vmulq_n_u32(a_hi, 9), b_hi)));
			}
			return i;
		}

		static inline uint32_t mip_cr4_horiz16_simd(const int32_t* pVp, color32* pDst, uint32_t dst_w, uint32_t srgb_mask)
		{
			if (dst_w >= 4)
				BASIST_MIP_SIMD_DISPATCH_HOOK(basist::cMipSimd_CR4Horiz16);
			const int32_t m[4] = { (srgb_mask & 1) ? 65535 : 255, (srgb_mask & 2) ? 65535 : 255, (srgb_mask & 4) ? 65535 : 255, (srgb_mask & 8) ? 65535 : 255 };
			const int32x4_t maxv = vld1q_s32(m), z = vdupq_n_s32(0);
			uint32_t x = 0;
			for (; x + 4 <= dst_w; x += 4)
			{
				uint16x4_t r[4];
				for (uint32_t k = 0; k < 4; k++)
				{
					const int32_t* v = pVp + (size_t)(x + k) * 8;
					const int32x4_t s = vaddq_s32(vld1q_s32(v + 4), vld1q_s32(v + 8)), o = vaddq_s32(vld1q_s32(v), vld1q_s32(v + 12));
					const int32x4_t t = vrshrq_n_s32(vmlaq_n_s32(vnegq_s32(o), s, 9), 8);
					r[k] = vqmovun_s32(vminq_s32(vmaxq_s32(t, z), maxv));
				}
				const uint16x8_t w01 = vcombine_u16(r[0], r[1]), w23 = vcombine_u16(r[2], r[3]);
				color32 t[4];
				uint16_t l[16];
				vst1q_u8(reinterpret_cast<uint8_t*>(t), vcombine_u8(vqmovn_u16(w01), vqmovn_u16(w23)));
				vst1q_u16(l, w01);
				vst1q_u16(l + 8, w23);
				mip_cr4_store16(t, l, srgb_mask, pDst + x);
			}
			return x;
		}
#endif

		static void mip_downsample_cr4(const color32* pSrc, uint32_t src_w, uint32_t src_h, color32* pDst, uint32_t srgb_mask,
			int16_t* pV16, int32_t* pV32, uint16_t* pRing)
		{
			BASIST_ASSERT((src_w >= 1) && (src_h >= 1) && (srgb_mask <= 15));
			const uint32_t dst_w = basisu::maximum<uint32_t>(1, src_w >> 1), dst_h = basisu::maximum<uint32_t>(1, src_h >> 1);
			const size_t n = (size_t)src_w * 4;		// values per source row
#if BASISD_TRANSCODER_SIMD
			const bool simd = g_transcoder_use_simd;
#endif
			uint32_t next_row = 0;		// any sRGB: the next source row to convert into the ring
			for (uint32_t y = 0; y < dst_h; y++)
			{
				uint32_t r[4];
				for (uint32_t t = 0; t < 4; t++)
					r[t] = mip_clamp_index((int)(2 * y) - 1 + (int)t, src_h);
				color32* pDst_row = pDst + (size_t)y * dst_w;
				uint32_t x = 0;

				if (!srgb_mask)
				{
					const uint8_t* p[4];
					for (uint32_t t = 0; t < 4; t++)
						p[t] = reinterpret_cast<const uint8_t*>(pSrc + (size_t)r[t] * src_w);
					int16_t* pV = pV16 + 4;
					size_t i = 0;
#if BASISD_TRANSCODER_SIMD
					if (simd)
						i = mip_cr4_vert8_simd(p[0], p[1], p[2], p[3], pV, n);
#endif
					for (; i < n; i++)
						pV[i] = (int16_t)(9 * (p[1][i] + p[2][i]) - (p[0][i] + p[3][i]));
					mip_cr4_pad(pV16, src_w);

#if BASISD_TRANSCODER_SIMD
					if (simd)
						x = mip_cr4_horiz8_simd(pV16, pDst_row, dst_w);
#endif
					for (; x < dst_w; x++)
					{
						const int16_t* v = pV16 + (size_t)x * 8;
						color32 o;
						for (uint32_t c = 0; c < 4; c++)
							o.c[c] = mip_cr4_final8(9 * (v[4 + c] + v[8 + c]) - (v[c] + v[12 + c]) + 128);
						pDst_row[x] = o;
					}
					continue;
				}

				// Rows r[0..3] are the last 4 converted (r[3] - 3 <= r[0]), so in distinct slots. (Per-channel tables, an identity table for the
				// linear channels, instead of the select: measured slower in WASM.)
				for (; next_row <= r[3]; next_row++)
				{
					const color32* pRow = pSrc + (size_t)next_row * src_w;
					uint16_t* pL = pRing + (size_t)(next_row & 3) * n;
					for (uint32_t i = 0; i < src_w; i++)
						for (uint32_t c = 0; c < 4; c++)
							pL[i * 4 + c] = (srgb_mask & (1U << c)) ? g_mip_srgb8_to_linear16[pRow[i].c[c]] : pRow[i].c[c];
				}

				const uint16_t* p[4];
				for (uint32_t t = 0; t < 4; t++)
					p[t] = pRing + (size_t)(r[t] & 3) * n;
				int32_t* pV = pV32 + 4;
				size_t i = 0;
#if BASISD_TRANSCODER_SIMD
				if (simd)
					i = mip_cr4_vert16_simd(p[0], p[1], p[2], p[3], pV, n);
#endif
				for (; i < n; i++)
					pV[i] = 9 * ((int32_t)p[1][i] + p[2][i]) - ((int32_t)p[0][i] + p[3][i]);
				mip_cr4_pad(pV32, src_w);

#if BASISD_TRANSCODER_SIMD
				if (simd)
					x = mip_cr4_horiz16_simd(pV32, pDst_row, dst_w, srgb_mask);
#endif
				for (; x < dst_w; x++)
				{
					const int32_t* v = pV32 + (size_t)x * 8;
					color32 o;
					for (uint32_t c = 0; c < 4; c++)
					{
						const int32_t s = 9 * (v[4 + c] + v[8 + c]) - (v[c] + v[12 + c]) + 128;
						BASIST_ASSERT((s >= -4718520 + 128) && (s <= 21495480 + 128));
						const bool srgb = (srgb_mask & (1U << c)) != 0;
						const uint32_t u = (s <= 0) ? 0 : basisu::minimum<uint32_t>((uint32_t)s >> 8, srgb ? 65535 : 255);
						o.c[c] = (uint8_t)(srgb ? mip_linear16_to_srgb8(u) : u);
					}
					pDst_row[x] = o;
				}
			}
		}

		// cNormalizeXYZ: pDst = pSrc with R,G,B renormalized (A copied). Integer only (the same bytes on every platform): s_c = 2 * x_c - 65535 for the
		// 16-bit linear value x_c of each channel (sRGB channels through the table, linear ones v * 257), 1 / |s| from a 96-entry table + one Newton
		// step, then x'_c = round(65535 * (1 + s_c / |s|) / 2), converted back to 8 bits as the channel's kind. |s| < 1/16 of full scale: copied as is.
		static void mip_normalize(const color32* pSrc, color32* pDst, size_t num_texels, uint32_t srgb_mask)
		{
			for (size_t i = 0; i < num_texels; i++)
			{
				const color32 t = pSrc[i];
				color32 r = t;

				int64_t s[3];
				uint64_t n = 0;
				for (uint32_t c = 0; c < 3; c++)
				{
					const int64_t x = (srgb_mask & (1U << c)) ? (int64_t)g_mip_srgb8_to_linear16[t.c[c]] : (int64_t)t.c[c] * 257;
					s[c] = 2 * x - 65535;
					n += (uint64_t)(s[c] * s[c]);
				}

				if (n >= (1ULL << 24))
				{
					const int lz = fixed_detail::clz64(n) & ~1;			// even shift: m / 2^64 in [0.25, 1)
					const uint64_t m = n << lz;
					const uint64_t r0 = g_mip_rsqrt_tab[(uint32_t)(m >> 57) - 32];	// ~ 2^15 / sqrt(m / 2^64)
					const uint64_t f = (3ULL << 30) - (((m >> 32) * (r0 * r0)) >> 32);
					const int64_t r1 = (int64_t)((r0 * f) >> 31);		// Newton: r0 * (3 - f * r0^2) / 2
					const int sh = 47 - (lz >> 1);						// 1 / sqrt(n) = r1 * 2^-sh
					for (uint32_t c = 0; c < 3; c++)
					{
						int64_t v = 65535 * (((int64_t)1 << sh) + s[c] * r1) + ((int64_t)1 << sh);
						v = basisu::maximum<int64_t>(v, 0) >> (sh + 1);
						const uint32_t x16 = (uint32_t)basisu::minimum<int64_t>(v, 65535);
						r.c[c] = (uint8_t)((srgb_mask & (1U << c)) ? mip_linear16_to_srgb8(x16) : ((x16 + 128) / 257));
					}
				}
				pDst[i] = r;
			}
		}

		// Decodes the whole image to RGBA8 into pDst (width x height, tightly packed; the caller pre-filled it opaque black; Wuffs fills a smaller first frame's surroundings itself). use_job_pool: libjxl's
		// parallel decode work may run on the job pool.
		static bool mip_decode(const uint8_t* pData, uint32_t data_size, const image_info& info, uint32_t raw_pitch, color32* pDst, bool use_job_pool)
		{
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG
			if (info.m_decoder == jpeg_decoder::cLibJPEG)
				return libjpeg_decode_rgba(pData, data_size, info.m_width, info.m_height, pDst);
#endif
			return whole_image_decode(pData, data_size, info, raw_pitch, reinterpret_cast<uint8_t*>(pDst), (size_t)info.m_width * info.m_height * 4, use_job_pool);
		}
	} // namespace imgxc

	bool is_image_input_supported(image_format fmt, jpeg_decoder dec)
	{
		// dec is checked first, for every fmt (an out-of-range value is a caller error).
		if (!imgxc::check_decoder_arg(dec))
			return false;

		// Raw pixels need no decoder: always supported (dec otherwise unused, as for cJXL).
		if (fmt == image_format::cRGBA32)
			return true;

		jpeg_decoder resolved;
		return imgxc::resolve_decoder(fmt, dec, resolved);
	}

	bool get_image_info(const void* pData, uint32_t data_size, image_format fmt, image_info& info, jpeg_decoder dec)
	{
		return imgxc::read_info(static_cast<const uint8_t*>(pData), data_size, fmt, dec, info);
	}

	image_transcoder::image_transcoder()
	{
		clear();
	}

	void image_transcoder::clear()
	{
		m_pData = nullptr;
		m_data_size = 0;
		m_raw_pitch = 0;
		m_info.clear();
		m_init_succeeded = false;
	}

	bool image_transcoder::init(const void* pData, uint32_t data_size, image_format fmt, jpeg_decoder dec)
	{
		clear();

		if (!imgxc::read_info(static_cast<const uint8_t*>(pData), data_size, fmt, dec, m_info))
			return false;

		m_pData = static_cast<const uint8_t*>(pData);
		m_data_size = data_size;
		m_init_succeeded = true;
		return true;
	}

	bool image_transcoder::init_rgba32(const void* pPixels, uint32_t width, uint32_t height, uint32_t row_pitch_in_pixels, bool srgb)
	{
		clear();

		if ((!pPixels) || (!width) || (!height))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::init_rgba32: null pixels or a zero width/height\n");
			return false;
		}

		// The same size rule as the decoders' (the whole RGBA image must be addressable).
		if (!imgxc::dims_ok(width, height))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::init_rgba32: width or height above BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION\n");
			return false;
		}

		const uint32_t pitch = row_pitch_in_pixels ? row_pitch_in_pixels : width;
		if (pitch < width)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::init_rgba32: row_pitch_in_pixels is below width\n");
			return false;
		}

		// The pixels' extent in bytes, in 64 bits (the pitch can be up to 2^32 - 1): it must be addressable (32-bit builds).
		const uint64_t extent = ((uint64_t)(height - 1) * pitch + width) * 4;
		if (extent > (uint64_t)SIZE_MAX)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::init_rgba32: the pixels' extent doesn't fit size_t\n");
			return false;
		}

		// has_alpha is exact: any A != 255.
		const uint8_t* pSrc = static_cast<const uint8_t*>(pPixels);
		bool has_alpha = false;
		for (uint32_t y = 0; (y < height) && !has_alpha; y++)
		{
			const uint8_t* pRow = pSrc + (size_t)pitch * 4 * y;
			for (uint32_t x = 0; x < width; x++)
			{
				if (pRow[(size_t)x * 4 + 3] != 255)
				{
					has_alpha = true;
					break;
				}
			}
		}

		m_info.m_format = image_format::cRGBA32;
		m_info.m_decoder = jpeg_decoder::cNone;
		m_info.m_width = width;
		m_info.m_height = height;
		m_info.m_num_comps = 4;
		m_info.m_has_alpha = has_alpha;
		m_info.m_is_srgb = srgb;
		m_info.m_is_hdr = false;

		m_pData = pSrc;
		m_data_size = 0;
		m_raw_pitch = pitch;
		m_init_succeeded = true;
		return true;
	}

	bool image_transcoder::start_transcoding()
	{
		return m_init_succeeded;
	}

	bool image_transcoder::is_transcode_format_supported(transcoder_texture_format fmt) const
	{
		if (!m_init_succeeded)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::is_transcode_format_supported: init() wasn't called or failed\n");
			return false;
		}

		// HDR JPEG XL: no target yet.
		if (m_info.m_is_hdr)
			return false;

		block_format bf;
		return basisu_rt_encode_is_format_supported(imgxc::rt_format(fmt)) || imgxc::is_uncompressed(fmt, bf) || imgxc::is_pvrtc1(fmt, bf);
	}

	bool image_transcoder::get_swizzled_has_alpha(int swizzle_r, int swizzle_g, int swizzle_b, int swizzle_a) const
	{
		if (!m_init_succeeded)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::get_swizzled_has_alpha: init() wasn't called or failed\n");
			return false;
		}

		uint8_t swz[4];
		if (!imgxc::resolve_swizzle(swizzle_r, swizzle_g, swizzle_b, swizzle_a, swz))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::get_swizzled_has_alpha: a swizzle value is outside [-1, 5]\n");
			return false;
		}

		return imgxc::swizzled_has_alpha(swz, m_info.m_has_alpha);
	}

	bool image_transcoder::transcode_image_level(
		void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
		transcoder_texture_format fmt,
		uint32_t decode_flags,
		uint32_t output_row_pitch_in_blocks_or_pixels,
		uint32_t output_rows_in_pixels,
		int swizzle_r, int swizzle_g, int swizzle_b, int swizzle_a,
		libjpeg_decode_method libjpeg_method,
		bool y_flip) const
	{
		if (!m_init_succeeded)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: init() wasn't called or failed\n");
			return false;
		}

		if (!g_transcoder_initialized)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: basisu_transcoder_init() wasn't called\n");
			return false;
		}

		if ((!pOutput_blocks) || (!output_blocks_buf_size_in_blocks_or_pixels))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: no output buffer\n");
			return false;
		}

		if (m_info.m_is_hdr)
		{
			// The file's content, not a caller error (as PVRTC1 non-power-of-2): a quiet false.
			BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: HDR JPEG XL isn't supported yet (check is_hdr() first)\n");
			return false;
		}

		if (!is_transcode_format_supported(fmt))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: unsupported format\n");
			return false;
		}

		// Checked for every decoder (Wuffs then ignores it). An enum class can hold any value of its underlying type, so this check is the only guard.
		if ((uint32_t)libjpeg_method > (uint32_t)libjpeg_decode_method::cGroups)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: invalid libjpeg_method\n");
			return false;
		}

		// The swizzle: checked for every format and every slot (slots a format doesn't store are ignored only after this check). Constants (4, 5) go
		// through every path unchanged: rt_encode's swizzle, the uncompressed gather (init_src_desc()) and the PVRTC1 pass all accept them.
		uint8_t swz[4];
		if (!imgxc::resolve_swizzle(swizzle_r, swizzle_g, swizzle_b, swizzle_a, swz))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: a swizzle value is outside [-1, 5]\n");
			return false;
		}
		const bool identity_swizzle = imgxc::is_identity_swizzle(swz);

		imgxc::encode_ctx ctx;
		ctx.m_fmt = imgxc::rt_format(fmt);
		ctx.m_bf = block_format::cRGBA32;
		ctx.m_pOut = static_cast<uint8_t*>(pOutput_blocks);
		ctx.m_width = m_info.m_width;
		ctx.m_height = m_info.m_height;
		ctx.m_num_blocks_x = (ctx.m_width + 3) >> 2;
		ctx.m_num_blocks_y = (ctx.m_height + 3) >> 2;
		ctx.m_bytes_per_block_or_pixel = basis_get_bytes_per_block_or_pixel(fmt);
		ctx.m_out_pitch = 0;
		ctx.m_out_rows = 0;
		ctx.m_from_alpha = false;

		// The whole buffer must be addressable (32-bit builds).
		if (((uint64_t)output_blocks_buf_size_in_blocks_or_pixels * ctx.m_bytes_per_block_or_pixel) > (uint64_t)SIZE_MAX)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: output buffer size doesn't fit size_t\n");
			return false;
		}

		// Alpha-to-opaque reads the swizzled image's alpha: the same rule as get_swizzled_has_alpha().
		const bool from_alpha_flag = imgxc::swizzled_has_alpha(swz, m_info.m_has_alpha) && ((decode_flags & cDecodeFlagsTranscodeAlphaDataToOpaqueFormats) != 0);

		if (imgxc::is_uncompressed(fmt, ctx.m_bf))
		{
			// As dds_transcoder: the dest may be smaller (clipped) or larger than the image; the buffer is checked against the extent written.
			ctx.m_kind = imgxc::out_kind::cUncompressed;
			ctx.m_out_pitch = output_row_pitch_in_blocks_or_pixels ? output_row_pitch_in_blocks_or_pixels : ctx.m_width;
			const uint32_t dst_rows = output_rows_in_pixels ? output_rows_in_pixels : ctx.m_height;
			ctx.m_out_rows = basisu::minimum(ctx.m_height, dst_rows);
			// transcode_4x4_block() clips with int math: keep the pitch and rows in int range.
			if ((ctx.m_out_pitch > (uint32_t)INT32_MAX) || (dst_rows > (uint32_t)INT32_MAX))
			{
				BASIST_ASSERT_CALLER_ERROR();
				BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: output_row_pitch_in_blocks_or_pixels/output_rows_in_pixels too large\n");
				return false;
			}
			const uint64_t max_index = (uint64_t)(ctx.m_out_rows - 1) * ctx.m_out_pitch + (ctx.m_out_pitch - 1);
			if ((uint64_t)output_blocks_buf_size_in_blocks_or_pixels <= max_index)
			{
				BASIST_ASSERT_CALLER_ERROR();
				BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: output buffer is too small\n");
				return false;
			}

			// The per-block gather applies the swizzle (consume_rows()).
			memcpy(ctx.m_rt.m_swizzle, swz, 4);
		}
		else if (imgxc::is_pvrtc1(fmt, ctx.m_bf))
		{
			ctx.m_kind = imgxc::out_kind::cPVRTC1;
			if (!basisu::is_pow2(ctx.m_width) || !basisu::is_pow2(ctx.m_height))
			{
				BASISU_PVRTC1_NPOT_CALLER_ERROR();
				BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: PVRTC1 only supports power of 2 dimensions\n");
				return false;
			}
			if (output_row_pitch_in_blocks_or_pixels && (output_row_pitch_in_blocks_or_pixels != ctx.m_num_blocks_x))
			{
				BASIST_ASSERT_CALLER_ERROR();
				BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: PVRTC1 needs a tight output_row_pitch_in_blocks_or_pixels (0 or num_blocks_x)\n");
				return false;
			}
			if ((uint64_t)output_blocks_buf_size_in_blocks_or_pixels < ((uint64_t)ctx.m_num_blocks_x * ctx.m_num_blocks_y))
			{
				BASIST_ASSERT_CALLER_ERROR();
				BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: output buffer is too small\n");
				return false;
			}
			ctx.m_out_pitch = ctx.m_num_blocks_x;
			ctx.m_from_alpha = from_alpha_flag;
		}
		else
		{
			ctx.m_kind = imgxc::out_kind::cRT;
			ctx.m_out_pitch = output_row_pitch_in_blocks_or_pixels ? output_row_pitch_in_blocks_or_pixels : ctx.m_num_blocks_x;
			if (ctx.m_out_pitch < ctx.m_num_blocks_x)
			{
				BASIST_ASSERT_CALLER_ERROR();
				BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: output_row_pitch_in_blocks_or_pixels is below the blocks per row\n");
				return false;
			}
			const uint64_t max_index = (uint64_t)(ctx.m_num_blocks_y - 1) * ctx.m_out_pitch + (ctx.m_num_blocks_x - 1);
			if ((uint64_t)output_blocks_buf_size_in_blocks_or_pixels <= max_index)
			{
				BASIST_ASSERT_CALLER_ERROR();
				BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: output buffer is too small\n");
				return false;
			}

			// rt_encode's own swizzle does the image swizzle, composed with the format's channel picks.
			imgxc::set_rt_params(ctx.m_rt, ctx.m_fmt, decode_flags, swz, from_alpha_flag);
		}

		// Opt-in threading: needs a global job pool, and isn't used for tiny images (as XUBC7).
		const bool use_job_pool = imgxc::use_job_pool_for(decode_flags, ctx.m_num_blocks_x, ctx.m_num_blocks_y, "image_transcoder::transcode_image_level");
		ctx.m_rt.m_allow_job_pool = use_job_pool;

		if (ctx.m_kind == imgxc::out_kind::cPVRTC1)
		{
			if (!ctx.m_pvrtc_image.try_resize(ctx.m_num_blocks_x * 4, ctx.m_num_blocks_y * 4))
			{
				BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: out of memory\n");
				return false;
			}
			// Defined contents everywhere (opaque black): nothing uninitialized is ever reachable. (Wuffs writes every pixel: around a smaller first frame, the background color it reports.)
			ctx.m_pvrtc_image.set_all(color32(0, 0, 0, 255));
		}

		// Decode and encode.
		bool status = false;
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG
		if (m_info.m_decoder == jpeg_decoder::cLibJPEG)
			status = imgxc::libjpeg_transcode(m_pData, m_data_size, ctx, libjpeg_method, y_flip);
#endif
		// The whole-image decoders (Wuffs, libjxl) and raw cRGBA32 input (copied, no decoder: in every build): the whole image is decoded (copied) into a
		// scratch buffer, then encoded in one call.
		if ((m_info.m_decoder == jpeg_decoder::cWuffs) || (m_info.m_decoder == jpeg_decoder::cLibJXL) || (m_info.m_decoder == jpeg_decoder::cNone))
		{
			const uint32_t width = ctx.m_width, height = ctx.m_height;

			// PVRTC1 with dimensions that are multiples of 4: decode straight into the PVRTC1 image (color32 is RGBA in memory), no second copy.
			if ((ctx.m_kind == imgxc::out_kind::cPVRTC1) && (ctx.m_pvrtc_image.get_width() == width) && (ctx.m_pvrtc_image.get_height() == height))
			{
				status = imgxc::whole_image_decode(m_pData, m_data_size, m_info, m_raw_pitch, reinterpret_cast<uint8_t*>(ctx.m_pvrtc_image.get_ptr()), (size_t)width * height * sizeof(color32), use_job_pool);
				if (status && y_flip)
					imgxc::flip_rows_in_place(reinterpret_cast<uint8_t*>(ctx.m_pvrtc_image.get_ptr()), (size_t)width * sizeof(color32), height);
			}
			else
			{
				basisu::uint8_vec pixels;
				if (!pixels.try_resize((size_t)width * height * 4))
				{
					BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: out of memory\n");
					return false;
				}

				// Opaque black where the decoder writes nothing (e.g. pixels an RLE BMP skips; Wuffs fills outside a smaller first frame itself), as the PVRTC1 path and the encoder's loader.
				for (size_t i = 3; i < pixels.size(); i += 4)
					pixels[i] = 255;

				status = imgxc::whole_image_decode(m_pData, m_data_size, m_info, m_raw_pitch, pixels.data(), pixels.size(), use_job_pool);
				if (status)
				{
					if (y_flip)
						imgxc::flip_rows_in_place(pixels.data(), (size_t)width * 4, height);
					imgxc::consume_rows(ctx, pixels.data(), 4, width * 4, 0, height);
				}
			}
		}
		if (!status)
		{
			BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: decoding the image failed\n");
			return false;
		}

		if (ctx.m_kind == imgxc::out_kind::cPVRTC1)
		{
			// The swizzle: one in-place pass over the whole (already RGBA-expanded, edge-replicated) image, for both fill paths. A per-texel channel map
			// commutes with the edge replication, so this is exactly "swizzle first". The identity skips it.
			if (!identity_swizzle)
			{
				color32* pTexels = ctx.m_pvrtc_image.get_ptr();
				const size_t total_texels = ctx.m_pvrtc_image.size();
				for (size_t i = 0; i < total_texels; i++)
				{
					// Source channels 0-3, then the constants 0 and 255 (swizzle values 4 and 5).
					const uint8_t v[6] = { pTexels[i].c[0], pTexels[i].c[1], pTexels[i].c[2], pTexels[i].c[3], 0, 255 };
					pTexels[i].set(v[swz[0]], v[swz[1]], v[swz[2]], v[swz[3]]);
				}
			}

			// As XUBC7: encode_pvrtc1_parallel() with the job pool (byte-identical, serial when the pool has 1 thread or there are < 2 bands), else serial.
			// encode_pvrtc1_parallel() fails only on out of memory, before it writes anything: then false, nothing written. (No serial fallback: the
			// serial encoder allocates the same endpoint array with the aborting resize, so it would turn a clean false into an abort.)
			if (use_job_pool)
			{
				if (!encode_pvrtc1_parallel(ctx.m_bf, pOutput_blocks, ctx.m_pvrtc_image, ctx.m_num_blocks_x, ctx.m_num_blocks_y, ctx.m_from_alpha, basisu_transcoder_get_job_pool()))
				{
					BASISU_DEVEL_ERROR("image_transcoder::transcode_image_level: out of memory\n");
					return false;
				}
			}
			else
				encode_pvrtc1(ctx.m_bf, pOutput_blocks, ctx.m_pvrtc_image, ctx.m_num_blocks_x, ctx.m_num_blocks_y, ctx.m_from_alpha);

			// Levels smaller than 8x8 texels: the 2x2 block minimum (see pvrtc1_4_tile_small_level()); then zero the rest of a larger buffer (as DDS).
			pvrtc1_4_tile_small_level(pOutput_blocks, output_blocks_buf_size_in_blocks_or_pixels, ctx.m_num_blocks_x, ctx.m_num_blocks_y);

			const uint32_t total_pvrtc1_blocks = pvrtc1_4_blocks_written(output_blocks_buf_size_in_blocks_or_pixels, ctx.m_num_blocks_x, ctx.m_num_blocks_y);
			if (output_blocks_buf_size_in_blocks_or_pixels > total_pvrtc1_blocks)
				memset(static_cast<uint8_t*>(pOutput_blocks) + (size_t)total_pvrtc1_blocks * 8, 0, (size_t)(output_blocks_buf_size_in_blocks_or_pixels - total_pvrtc1_blocks) * 8);
		}

		return true;
	}

	// ---------------------------------------------------------------------------------------------
	// The mipmap chain ("3D API"): a separate pipeline (docs: basisu_transcoder.h). decode whole -> RGBA -> swizzle -> Y flip -> div4 fix-up = level 0;
	// level k + 1 = box (or m_filter's cr4) filter of level k (8-bit; the steps making level 2 and below work in place) -> optional fix-up. Each level is encoded as transcode_image_level() would encode
	// an image with its texels (consume_rows() / PVRTC1 encoder), with the identity swizzle (the image is already swizzled).
	// ---------------------------------------------------------------------------------------------
	void image_mip_params::clear()
	{
		m_fmt = transcoder_texture_format::cTFRGBA32;
		m_decode_flags = 0;
		for (uint32_t i = 0; i < 4; i++)
			m_swizzle[i] = cImageSwizzleDefault;
		m_y_flip = false;
		m_div4_mode = image_mip0_div4_mode::cNone;
		m_smallest_dimension = 1;
		m_max_levels = 0;
		m_srgb_mask = cImageMipSRGBMaskRGB;
		m_fixup = image_mip_fixup::cNone;
		m_filter = image_mip_filter::cBox;
	}

	bool image_transcoder::get_mip_chain_info(const image_mip_params& params, image_mip_chain_info& info) const
	{
		info.clear();

		if (!m_init_succeeded)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::get_mip_chain_info: init() wasn't called or failed\n");
			return false;
		}

		if (m_info.m_is_hdr)
		{
			// The file's content, not a caller error (as PVRTC1 non-power-of-2): a quiet false.
			BASISU_DEVEL_ERROR("image_transcoder::get_mip_chain_info: HDR JPEG XL isn't supported yet (check is_hdr() first)\n");
			return false;
		}

		if (!is_transcode_format_supported(params.m_fmt))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::get_mip_chain_info: unsupported format\n");
			return false;
		}

		uint8_t swz[4];
		if (!imgxc::resolve_swizzle(params.m_swizzle[0], params.m_swizzle[1], params.m_swizzle[2], params.m_swizzle[3], swz))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::get_mip_chain_info: a swizzle value is outside [-1, 5]\n");
			return false;
		}

		// Enum classes can hold any value of their underlying type: these checks are the only guard.
		if (((uint32_t)params.m_div4_mode > (uint32_t)image_mip0_div4_mode::cPointResample) || ((uint32_t)params.m_fixup > (uint32_t)image_mip_fixup::cNormalizeXYZ) ||
			(params.m_srgb_mask > (uint32_t)cImageMipSRGBMaskRGBA) || (!params.m_smallest_dimension) || ((uint32_t)params.m_filter > (uint32_t)image_mip_filter::cCR4))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::get_mip_chain_info: invalid m_div4_mode, m_fixup, m_srgb_mask, m_smallest_dimension or m_filter\n");
			return false;
		}

		uint32_t w, h;
		imgxc::div4_padded_dims(m_info.m_width, m_info.m_height, params.m_div4_mode != image_mip0_div4_mode::cNone, w, h);

		block_format bf;
		const bool uncompressed = imgxc::is_uncompressed(params.m_fmt, bf);
		const bool pvrtc1 = imgxc::is_pvrtc1(params.m_fmt, bf);
		if (pvrtc1 && (!basisu::is_pow2(w) || !basisu::is_pow2(h)))
		{
			BASISU_PVRTC1_NPOT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::get_mip_chain_info: PVRTC1 only supports power of 2 dimensions\n");
			return false;
		}

		return imgxc::fill_mip_chain_info(params.m_fmt, w, h, params.m_smallest_dimension, params.m_max_levels, uncompressed, pvrtc1, info,
			"image_transcoder::get_mip_chain_info");
	}

	bool image_transcoder::transcode_mip_chain(const image_mip_params& params, const image_mip_level_dst* pLevels, uint32_t num_levels) const
	{
		// ---- 1. Validate everything (nothing allocated, nothing written).
		image_mip_chain_info info;
		if (!get_mip_chain_info(params, info))
			return false;

		if (!g_transcoder_initialized)
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::transcode_mip_chain: basisu_transcoder_init() wasn't called\n");
			return false;
		}

		if ((!pLevels) || (num_levels != info.m_total_levels))
		{
			BASIST_ASSERT_CALLER_ERROR();
			BASISU_DEVEL_ERROR("image_transcoder::transcode_mip_chain: no level array, or num_levels isn't get_mip_chain_info()'s m_total_levels\n");
			return false;
		}

		block_format pitch_bf = block_format::cRGBA32;
		const bool pitch_uncompressed = imgxc::is_uncompressed(params.m_fmt, pitch_bf), pitch_pvrtc1 = imgxc::is_pvrtc1(params.m_fmt, pitch_bf);
		const uint32_t bytes_per_block_or_pixel = basis_get_bytes_per_block_or_pixel(params.m_fmt);
		if (!imgxc::check_level_dsts(info, pLevels, num_levels, pitch_uncompressed, pitch_pvrtc1, bytes_per_block_or_pixel, "image_transcoder::transcode_mip_chain"))
		{
			BASIST_ASSERT_CALLER_ERROR();
			return false;
		}

		uint8_t swz[4];
		imgxc::resolve_swizzle(params.m_swizzle[0], params.m_swizzle[1], params.m_swizzle[2], params.m_swizzle[3], swz); // validated above

		const transcoder_texture_format fmt = params.m_fmt;
		block_format bf = block_format::cRGBA32;
		const bool uncompressed = imgxc::is_uncompressed(fmt, bf);
		const bool pvrtc1 = imgxc::is_pvrtc1(fmt, bf);
		const uint32_t total_levels = info.m_total_levels;
		const uint32_t width = m_info.m_width, height = m_info.m_height;
		const uint32_t w0 = info.m_levels[0].m_width, h0 = info.m_levels[0].m_height;

		// ---- 2. Decode the whole image, swizzle, flip, div4 fix-up: level 0 (false = nothing written).
		basisu::vector2D<color32> img;
		if (!img.try_resize(width, height))
		{
			BASISU_DEVEL_ERROR("image_transcoder::transcode_mip_chain: out of memory\n");
			return false;
		}
		// Opaque black where the decoder writes nothing (e.g. pixels an RLE BMP skips; Wuffs fills outside a smaller first frame itself), as transcode_image_level().
		img.set_all(color32(0, 0, 0, 255));

		// libjxl's decode may use the job pool (opt-in, as the levels' encodes; quiet: the level 0 encode prints the devel message).
		const bool decode_job_pool = imgxc::use_job_pool_for(params.m_decode_flags, (width + 3) >> 2, (height + 3) >> 2, nullptr);
		if (!imgxc::mip_decode(m_pData, m_data_size, m_info, m_raw_pitch, img.get_ptr(), decode_job_pool))
		{
			BASISU_DEVEL_ERROR("image_transcoder::transcode_mip_chain: decoding the image failed\n");
			return false;
		}

		if (!imgxc::is_identity_swizzle(swz))
		{
			color32* pTexels = img.get_ptr();
			const size_t total_texels = img.size();
			for (size_t i = 0; i < total_texels; i++)
			{
				// Source channels 0-3, then the constants 0 and 255 (swizzle values 4 and 5).
				const uint8_t v[6] = { pTexels[i].c[0], pTexels[i].c[1], pTexels[i].c[2], pTexels[i].c[3], 0, 255 };
				pTexels[i].set(v[swz[0]], v[swz[1]], v[swz[2]], v[swz[3]]);
			}
		}

		if (params.m_y_flip)
		{
			for (uint32_t y = 0; y < height / 2; y++)
			{
				color32* pA = &img(0, y);
				color32* pB = &img(0, height - 1 - y);
				for (uint32_t x = 0; x < width; x++)
					std::swap(pA[x], pB[x]);
			}
		}

		if ((w0 != width) || (h0 != height))
		{
			// A new image, then the old one is freed. The source texel: imgxc::div4_src_index().
			basisu::vector2D<color32> m0;
			if (!m0.try_resize(w0, h0))
			{
				BASISU_DEVEL_ERROR("image_transcoder::transcode_mip_chain: out of memory\n");
				return false;
			}
			const bool replicate = (params.m_div4_mode == image_mip0_div4_mode::cReplicate);
			for (uint32_t y = 0; y < h0; y++)
			{
				const uint32_t sy = imgxc::div4_src_index(y, height, h0, replicate);
				for (uint32_t x = 0; x < w0; x++)
				{
					const uint32_t sx = imgxc::div4_src_index(x, width, w0, replicate);
					m0(x, y) = img(sx, sy);
				}
			}
			img = std::move(m0);
		}

		// ---- 3. Allocate everything else (false = nothing written).
		basisu::vector<color32> level_buf, fixup_buf;
		// cr4's scratch (mip_downsample_cr4()), sized for the widest step (level 0 -> 1): cr4_v16 (srgb_mask 0), or cr4_v32 (its int32 V row) and
		// cr4_ring (its ring of 4 rows).
		const bool cr4 = (params.m_filter == image_mip_filter::cCR4);
		const size_t cr4_v_size = ((size_t)w0 + imgxc::cMipCR4PadTexels) * 4;
		basisu::vector<int32_t> cr4_v32;
		basisu::vector<uint16_t> cr4_ring;
		basisu::vector<int16_t> cr4_v16;
		if (total_levels > 1)
		{
			const size_t n1 = (size_t)info.m_levels[1].m_width * info.m_levels[1].m_height;
			bool scratch_ok = true;
			if (cr4)
				scratch_ok = params.m_srgb_mask ? (cr4_v32.try_resize(cr4_v_size) && cr4_ring.try_resize((size_t)w0 * 4 * 4)) : cr4_v16.try_resize(cr4_v_size);
			if ((!level_buf.try_resize(n1)) || ((params.m_fixup != image_mip_fixup::cNone) && (!fixup_buf.try_resize(n1))) || (!scratch_ok))
			{
				BASISU_DEVEL_ERROR("image_transcoder::transcode_mip_chain: out of memory\n");
				return false;
			}
		}

		// PVRTC1 encodes from a vector2D of whole blocks: one per level, allocated now (a level 0 of whole blocks is encoded from img itself).
		basisu::vector2D<color32> pvrtc1_images[cImageMaxMipLevels];
		if (pvrtc1)
		{
			for (uint32_t k = 0; k < total_levels; k++)
			{
				const image_mip_level_info& l = info.m_levels[k];
				if ((k == 0) && ((l.m_width & 3) == 0) && ((l.m_height & 3) == 0))
					continue;
				if (!pvrtc1_images[k].try_resize(l.m_num_blocks_x * 4, l.m_num_blocks_y * 4))
				{
					BASISU_DEVEL_ERROR("image_transcoder::transcode_mip_chain: out of memory\n");
					return false;
				}
			}
		}

		// ---- 4. Encode the levels. Nothing below can fail, except level 0's parallel PVRTC1 encode (out of memory, before anything is written).
		const bool from_alpha_flag = imgxc::swizzled_has_alpha(swz, m_info.m_has_alpha) && ((params.m_decode_flags & cDecodeFlagsTranscodeAlphaDataToOpaqueFormats) != 0);
		const uint8_t identity[4] = { 0, 1, 2, 3 };

		const color32* pLevel = img.get_ptr();
		for (uint32_t k = 0; k < total_levels; k++)
		{
			const image_mip_level_info& l = info.m_levels[k];

			if (k)
			{
				// Level k from level k - 1: level 1 from img into level_buf, then in place.
				const image_mip_level_info& prev = info.m_levels[k - 1];
				const color32* pPrev = (k == 1) ? img.get_ptr() : level_buf.data();
				if (cr4)
					imgxc::mip_downsample_cr4(pPrev, prev.m_width, prev.m_height, level_buf.data(), params.m_srgb_mask, cr4_v16.data(), cr4_v32.data(), cr4_ring.data());
				else
					imgxc::mip_downsample(pPrev, prev.m_width, prev.m_height, level_buf.data(), params.m_srgb_mask);
				if (k == 1)
					img.clear();

				pLevel = level_buf.data();
				if (params.m_fixup == image_mip_fixup::cNormalizeXYZ)
				{
					imgxc::mip_normalize(level_buf.data(), fixup_buf.data(), (size_t)l.m_width * l.m_height, params.m_srgb_mask);
					pLevel = fixup_buf.data();
				}
			}

			void* pDst = pLevels[k].m_pData;
			const bool use_job_pool = imgxc::use_job_pool_for(params.m_decode_flags, l.m_num_blocks_x, l.m_num_blocks_y, k ? nullptr : "image_transcoder::transcode_mip_chain");

			if (pvrtc1)
			{
				const basisu::vector2D<color32>* pImage = &img;
				if (pvrtc1_images[k].size())
				{
					// Gather with edge replication (as consume_rows()' PVRTC1 gather).
					basisu::vector2D<color32>& pi = pvrtc1_images[k];
					for (uint32_t y = 0; y < pi.get_height(); y++)
						for (uint32_t x = 0; x < pi.get_width(); x++)
							pi(x, y) = pLevel[basisu::minimum(x, l.m_width - 1) + (size_t)basisu::minimum(y, l.m_height - 1) * l.m_width];
					pImage = &pi;
				}
				BASIST_ASSERT((pImage->get_width() == l.m_num_blocks_x * 4) && (pImage->get_height() == l.m_num_blocks_y * 4));

				// encode_pvrtc1_parallel() is byte-identical to the serial encoder and fails only on out of memory, before it writes anything. At level 0
				// nothing is written yet: return false. Below level 0 earlier levels are already written: fall back to the serial encoder.
				bool done = false;
				if (use_job_pool)
				{
					done = encode_pvrtc1_parallel(bf, pDst, *pImage, l.m_num_blocks_x, l.m_num_blocks_y, from_alpha_flag, basisu_transcoder_get_job_pool());
					if ((!done) && (k == 0))
					{
						BASISU_DEVEL_ERROR("image_transcoder::transcode_mip_chain: out of memory\n");
						return false;
					}
				}
				if (!done)
					encode_pvrtc1(bf, pDst, *pImage, l.m_num_blocks_x, l.m_num_blocks_y, from_alpha_flag);

				// Levels smaller than 8x8 texels: the 2x2 block minimum (the level's size is exactly that).
				pvrtc1_4_tile_small_level(pDst, l.m_size_in_blocks_or_pixels, l.m_num_blocks_x, l.m_num_blocks_y);
				continue;
			}

			imgxc::encode_ctx ctx;
			ctx.m_kind = uncompressed ? imgxc::out_kind::cUncompressed : imgxc::out_kind::cRT;
			ctx.m_fmt = imgxc::rt_format(fmt);
			ctx.m_bf = bf;
			ctx.m_pOut = static_cast<uint8_t*>(pDst);
			ctx.m_width = l.m_width;
			ctx.m_height = l.m_height;
			ctx.m_num_blocks_x = l.m_num_blocks_x;
			ctx.m_num_blocks_y = l.m_num_blocks_y;
			ctx.m_bytes_per_block_or_pixel = basis_get_bytes_per_block_or_pixel(fmt);
			ctx.m_out_pitch = pLevels[k].m_row_pitch_in_blocks_or_pixels ? pLevels[k].m_row_pitch_in_blocks_or_pixels : (uncompressed ? l.m_width : l.m_num_blocks_x);
			ctx.m_out_rows = l.m_height;
			ctx.m_out_cols = l.m_width;	// uncompressed: a wider pitch's padding stays untouched
			ctx.m_from_alpha = false;
			if (!uncompressed)
				imgxc::set_rt_params(ctx.m_rt, ctx.m_fmt, params.m_decode_flags, identity, from_alpha_flag);
			else
				memcpy(ctx.m_rt.m_swizzle, identity, 4);
			ctx.m_rt.m_allow_job_pool = use_job_pool;

			imgxc::consume_rows(ctx, reinterpret_cast<const uint8_t*>(pLevel), 4, l.m_width * 4, 0, l.m_height);
		}

		return true;
	}
} // namespace basist

#endif // BASISD_SUPPORT_IMAGE_INPUT

// Compiled in every build (declared outside the image API block in basisu_transcoder.h).
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG
	// jconfig.h's LIBJPEG_TURBO_VERSION is a bare token (e.g. 3.2.1): stringified here.
	#define BASISU_IMGXC_STR2(x) #x
	#define BASISU_IMGXC_STR(x) BASISU_IMGXC_STR2(x)
	#if defined(LIBJPEG_TURBO_VERSION)
		#define BASISU_IMGXC_LIBJPEG_VERSION_STRING "libjpeg-turbo " BASISU_IMGXC_STR(LIBJPEG_TURBO_VERSION)
	#elif defined(JPEG_LIB_VERSION_MAJOR) && defined(JPEG_LIB_VERSION_MINOR)
		#define BASISU_IMGXC_LIBJPEG_VERSION_STRING "libjpeg " BASISU_IMGXC_STR(JPEG_LIB_VERSION_MAJOR) "." BASISU_IMGXC_STR(JPEG_LIB_VERSION_MINOR)
	#else
		#define BASISU_IMGXC_LIBJPEG_VERSION_STRING "libjpeg " BASISU_IMGXC_STR(JPEG_LIB_VERSION)
	#endif
#endif

#if BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
	// jxl/version.h's numbers are bare tokens: stringified here.
	#define BASISU_IMGXC_JXL_STR2(x) #x
	#define BASISU_IMGXC_JXL_STR(x) BASISU_IMGXC_JXL_STR2(x)
	#define BASISU_IMGXC_LIBJXL_VERSION_STRING "libjxl " BASISU_IMGXC_JXL_STR(JPEGXL_MAJOR_VERSION) "." BASISU_IMGXC_JXL_STR(JPEGXL_MINOR_VERSION) "." BASISU_IMGXC_JXL_STR(JPEGXL_PATCH_VERSION)
#endif

namespace basist
{
	const char* get_image_libjpeg_version()
	{
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG
		return BASISU_IMGXC_LIBJPEG_VERSION_STRING;
#else
		return "";
#endif
	}

	const char* get_image_libjxl_version()
	{
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
		return BASISU_IMGXC_LIBJXL_VERSION_STRING;
#else
		return "";
#endif
	}
} // namespace basist
