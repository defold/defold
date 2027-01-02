// File: basisu_astc_hdr_4x4_rt_enc.h
// Real-time ASTC HDR 4x4 block encoder (single subset, CEM 11 "HDR RGB direct", 12-level weights, 256-level endpoints, full 4x4 weight grid).
// Implementation: basisu_astc_hdr_4x4_rt_enc.inl, compiled into basisu_transcoder.cpp.
//
// Compiled in when BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC is 1 (the default if undefined) AND BASISD_SUPPORT_UASTC_HDR is 1 (it reuses the
// transcoder's ASTC HDR code). Otherwise these functions aren't defined (calling them is a link error).
//
// Like astc_6x6_hdr::fast_encode_bc6h(), this is a small real-time encoder: it lives in the transcoder, has no global state and uses no heap.
// Much of its endpoint handling (PCA, initial endpoints, CEM 11 submode packing/selection, least squares) is ported from the offline encoder
// (encoder/basisu_astc_hdr_common.cpp). Weight selection is modeled on fast_encode_bc6h(). Error metric: the offline ASTC HDR encoder's
// approximate MSLE (log2(x + bias), per-channel weights).
//
// Bit budget (4x4, 1 subset, 1 plane): 17 header bits (11 block mode, 2 partition count, 4 CEM) leave 111 bits. 12-level weights (58 bits)
// leave 53 bits, enough for 256-level endpoints (48 bits). 256 levels matter for CEM 11: its 6 values are bitfields, and at 256 levels the
// ISE symbol is the raw byte, so no endpoint requantization is needed. (16-level weights only leave room for 192-level endpoints.)
//
// Usage:
//   basist::basisu_transcoder_init(true);
//   basist::half_float pixels[4][4][3];  // [y][x][c], RGB FP16
//   astc_helpers::astc_block blk;
//   basist::astc_hdr_4x4_rt::encode_block(&pixels[0][0][0], blk, basist::astc_hdr_4x4_rt::encoder_params());
#pragma once

#include "basisu_transcoder_internal.h"

namespace basist
{
	namespace astc_hdr_4x4_rt
	{
		// MAXIMUM ENCODABLE VALUE: 65216.0 (half 0x7BF6). This is ASTC HDR's maximum (ASTC_HDR_MAX_VAL in
		// basisu_astc_hdr_core.h, the largest CEM 11 endpoint value that doesn't decode to Inf), and it's LOWER than the
		// largest finite half (65504.0, 0x7BFF). Input texels above it aren't an error, but they can't be represented: the
		// endpoints clamp to 65216.0. (Only an HDR void extent -- exact solid or near-solid mean fallback, which stores the half directly -- can
		// keep values up to 65504.0.) Other formats can exceed it (BC6H decodes up to 65504.0), so when re-encoding
		// their texels, clamp them to MAX_ENCODABLE_HALF first (as dds_transcoder does for BC6H -> ASTC HDR 4x4).
		// Note it's an upper bound, not always reached: in a non-solid block a texel at the max decodes back to exactly
		// 65216.0 only if the block's endpoints fit a precise CEM 11 submode. High-contrast blocks (e.g. 0 next to the
		// max) use a lower precision mode and top out lower, down to 60416.0 (55296.0 for blue).
		const float MAX_ENCODABLE_VALUE = 65216.0f;
		const half_float MAX_ENCODABLE_HALF = 0x7BF6; // MAX_ENCODABLE_VALUE as a half float

		struct encoder_params
		{
			// Least squares endpoint refinement passes after the initial fit (each pass is kept only if it lowers the block error). 0 disables.
			uint32_t m_num_ls_passes;

			// Approximate MSLE: err = sum over texels, channels: w[c] * (log2(dec + bias) - log2(src + bias))^2.
			// Bias must be in (0, 1e+30f), weights in [0, 1e+30f) (finite).
			// Defaults match the offline UASTC HDR 4x4 encoder (bias 1.0 = Q_LOG_BIAS_6x6, RGB weights 2/3/1). Its original bias was .125.
			float m_msle_log_bias;
			float m_msle_channel_weights[3];

			// After the projection picks a weight level, also try the neighboring levels with the true metric.
			bool m_refine_weights;

			// CEM 11 submode selection, from submode 7 (most precise) down to direct mode: submodes that clamp by more than 32 are skipped, and the
			// candidate whose decoded endpoints are closest wins (as in the offline encoder).
			// false: stop at the first submode that doesn't clamp (= the offline m_take_first_non_clamping_mode11_submode). Later, lower precision
			// candidates rarely decode closer (the equal-endpoint nudge, double rounding qlog16 -> qlogN, or an earlier slightly clamped winner):
			// ~0.07% of random endpoint pairs, no measurable quality difference on real images.
			// true: evaluate every submode + direct mode (slower, for testing).
			bool m_full_submode_search;

			encoder_params()
			{
				clear();
			}

			void clear()
			{
				m_num_ls_passes = 2;
				m_msle_log_bias = 1.0f;
				m_msle_channel_weights[0] = 2.0f;
				m_msle_channel_weights[1] = 3.0f;
				m_msle_channel_weights[2] = 1.0f;
				m_refine_weights = true;
				m_full_submode_search = false;
			}

			// Quality preset (mirrors cDecodeFlagsHighQuality in the transcoders). Only mutates m_num_ls_passes and m_refine_weights,
			// preserving any custom m_msle_log_bias, m_msle_channel_weights, and m_full_submode_search.
			// hq == true (also clear()'s default): 2 LS passes + weight refinement.
			// hq == false (Normal real-time mode): 1 LS pass, no weight refinement.
			void set_high_quality(bool hq)
			{
				m_num_ls_passes = hq ? 2 : 1;
				m_refine_weights = hq;
			}
		};

		// Optional per-block info, for testing/tuning.
		struct encoder_block_info
		{
			double m_error;				// final block error (sum over the 16 texels, in m_msle_* units); 0 for exact-solid void extent, constant-mean error for near-solid void-extent fallback
			int m_submode;				// CEM 11 submode used: 0-7, -1 = direct mode, -2 = HDR void extent (exact solid or near-solid fallback)
			uint32_t m_ls_passes_kept;	// number of least squares passes that lowered the error
			bool m_solid;				// true when an HDR void extent block was emitted (exact solid or near-solid fallback)
		};

		// Encodes 16 RGB half-float texels (raster order, 48 halfs) to a logical ASTC HDR 4x4 block. basisu_transcoder_init() must have been called.
		// Input sanitization: negative values (incl. -0) -> 0, NaN -> 0, +Inf -> 65504.0 (max finite half). Values above
		// MAX_ENCODABLE_VALUE (65216.0, see above) are allowed and clamped by endpoint quantization, so clamping them
		// first isn't required -- but it's recommended, since the fit is then made against the values that can
		// actually be decoded.
		// Solid blocks (all texels identical after sanitization) become HDR void extent blocks (lossless), alpha 1.0; near-solid blocks also fall back
		// to a constant-mean HDR void extent whenever that yields strictly lower error than CEM 11. CEM 11 always decodes alpha 1.0.
		// Thread safe. Returns false only on internal failure (shouldn't happen).
		bool encode_block(const half_float* pPixels, astc_helpers::log_astc_block& log_blk, const encoder_params& params, encoder_block_info* pInfo = nullptr);

		// Same, but packs to a physical 128-bit ASTC block.
		bool encode_block(const half_float* pPixels, astc_helpers::astc_block& phys_blk, const encoder_params& params, encoder_block_info* pInfo = nullptr);

	} // namespace astc_hdr_4x4_rt

} // namespace basist
