// File: basisu_astc_ldr_lrdo.inl - XUASTC LDR lossy RDO supercompressor ("LRDO").
// Included by basisu_astc_ldr_encode.cpp (inside namespace basisu::astc_ldr, after the block encoders and before xuastc_ldr_code_block_rows()),
// only when BASISU_SUPPORT_XUASTC_LDR_LRDO is 1. Removing the feature: delete this file, the .inl file it includes (basisu_astc_ldr_lrdo_zstd.inl: the
// full ZStd profile's part) and the #if BASISU_SUPPORT_XUASTC_LDR_LRDO blocks.
//
// Used when astc_ldr_encode_config::m_rdo_level > 0 (basis_compressor_params::m_lrdo_level, -lrdo N), all profiles (full arith, hybrid, full ZStd); level 0
// leaves the encoder's output unchanged. For every block coded by a row coder it chooses among the ASTC encoders' candidates (unchanged generators)
// and candidates derived from them and from the already coded neighbours (config/endpoint copies with refitted weights, a solid block, the left block as a
// RUN, the upper block's config+endpoints), and RD-quantizes the weight DCT coefficients of the best ones, minimising J = D + lambda * R, where
//   R = the price in bits from the live adaptive arithmetic models (what the row coder would spend after the blocks already coded; hybrid: the weights,
//       which go to its Zstd side streams, are priced with per-stripe side stream rate models instead, see stream_model; full ZStd: every stream is
//       priced that way, and the uncompressed bits exactly, see basisu_astc_ldr_lrdo_zstd.inl), and
//   D = the squared error vs. the original of the (bw+2)x(bh+2) deblocked tile (the transcoder's own filter) when the file will be filtered, else of the
//       block, in a weighted RGB(A) space (integer, see color_xform), plus an SCD-style cross-block seam mismatch penalty;
//   lambda = f(level) * texels * an activity (masking) scale of the original around the block.
// The output is ordinary XUASTC LDR syntax (no format change): the selected block goes through the unchanged coding path, and the encoder's self
// validation decodes it with the transcoder as usual. Stripes are independent (coded in any order, or in parallel): each stripe keeps its own reconstruction (rows
// outside the stripe use the pre-pass decisions), so the result doesn't depend on the order or thread the stripes are coded on.

namespace lrdo
{
	// ------------------------------------------------------------------------------------------------------------------------
	// Tuning: the level plus astc_ldr_encode_config::m_rdo_tuning (xuastc_ldr_rdo_tuning, basisu_astc_ldr_encode.h: every value and its default is
	// documented there), sanitized (clamped to each value's range, non-finite values replaced by the defaults).
	struct tuning : public xuastc_ldr_rdo_tuning
	{
		uint32_t m_level = 0;				// [1,100]
		bool m_debug = false;

		void init(const astc_ldr_encode_config& cfg)
		{
			*static_cast<xuastc_ldr_rdo_tuning*>(this) = cfg.m_rdo_tuning;
			sanitize();
			m_mask_hi = basisu::maximum(m_mask_hi, m_mask_lo);

			m_level = basisu::minimum<uint32_t>(cfg.m_rdo_level, 100);
			m_debug = cfg.m_debug_output;
		}

		// lambda in D units (Q4 fixed point, see color_xform) per bit, per texel. The caller multiplies by the block's texel count and activity scale.
		float get_lambda_per_texel() const
		{
			return get_lambda_per_texel(m_level);
		}

		float get_lambda_per_texel(uint32_t level) const
		{
			const float f = (float)level / 100.0f;
			return m_lambda_scale * m_lambda_base * basisu::det_powf(f, m_lambda_gamma) * 16.0f; // 16 = Q2 units squared
		}

		// true if the smooth-block lambda cap changes anything at this level (m_smooth_cap_level in (0, 100) and below the level)
		bool smooth_cap_active() const
		{
			return (m_smooth_cap_level > 0) && (m_smooth_cap_level < 100) && (m_level > m_smooth_cap_level);
		}
	};

	// ------------------------------------------------------------------------------------------------------------------------
	// Colour transform for the distortion: 8-bit (s)RGB(A) -> 4 int16 samples in "units" (1 unit ~ one 8-bit grey step at mid grey), Q2 fixed point.
	// The distortion samples and squared errors are integer (LUTs + integer matrices; products in int64, samples clamped to int16, so any chroma/alpha
	// weight in the tuning ranges is safe). The decision itself also uses floats (prices, lambda, the seam term), so outputs at level > 0 can differ
	// between compilers (accepted, user decision 2026-10-04).
	struct color_xform
	{
		uint32_t m_space = 0;
		bool m_has_alpha = false;
		uint32_t m_comp_weights[4] = { 1, 1, 1, 1 };
		int32_t m_lin[256];			// sRGB8 -> linear, Q16 (space 2)
		int32_t m_cbrt[4098];		// cbrt(i/4096), Q14 (space 2)
		int32_t m_k_l = 0, m_k_ab = 0;	// Oklab L / a,b: Q14 value -> Q2 units: (v * k) >> 14
		int32_t m_k_y = 0, m_k_c = 0;	// YCbCr: Q8 coefficient products -> Q2 units
		int32_t m_k_alpha = 0;		// alpha: 8-bit -> Q2 units (x4 * weight)
		int32_t m_space0_scale = 1;	// the sum of the RGB weights. Space 0: the weighted SSE is divided by this via lambda; spaces 1/2: divides the seam term
		uint32_t m_alpha_w_q8 = 256;	// the user's alpha channel weight relative to the largest RGB weight, Q8 (256 = 1.0)
		uint32_t m_alpha_w0_q8 = 256;	// space 0: m_alpha_w_q8 * m_space0_scale (the RGB weight sum, folded into lambda), Q8

		static int32_t roundi(double v) { return (int32_t)floor(v + 0.5); }

		void init(uint32_t space, bool has_alpha, const uint32_t comp_weights[4], float chroma_weight, float alpha_weight)
		{
			m_space = space;
			m_has_alpha = has_alpha;
			for (uint32_t i = 0; i < 4; i++)
				m_comp_weights[i] = comp_weights[i];

			for (uint32_t i = 0; i < 256; i++)
			{
				const double s = (double)i / 255.0;
				const double l = (s <= 0.04045) ? (s / 12.92) : pow((s + 0.055) / 1.055, 2.4);
				m_lin[i] = roundi(l * 65536.0);
			}
			for (uint32_t i = 0; i < 4098; i++)
				m_cbrt[i] = roundi(pow((double)basisu::minimum<uint32_t>(i, 4096) / 4096.0, 1.0 / 3.0) * 16384.0);

			// Units: one unit = the mean Oklab L step per 8-bit grey level over grey 32..224 (so lambda means the same in every space).
			double L32 = oklab_L_exact(32), L224 = oklab_L_exact(224);
			const double units_per_L = 192.0 / basisu::maximum(1e-6, L224 - L32); // ~295
			m_k_l = roundi(units_per_L * 4.0);				// Q14 L (0..1) * k >> 14 -> Q2 units
			m_k_ab = roundi(units_per_L * 4.0 * chroma_weight);
			m_k_y = 4 * 256;								// Y in Q8 (0..255*256) * 1024 >> 16 -> Q2 units
			m_k_c = roundi(4.0 * 256.0 * chroma_weight);
			m_k_alpha = has_alpha ? roundi(4.0 * alpha_weight) : 0;
			m_space0_scale = basisu::maximum<int32_t>(1, (int32_t)(comp_weights[0] + comp_weights[1] + comp_weights[2]));

			// The user's alpha channel weight (comp_weights[3], -weights A), the same in every space: alpha errors are scaled by A / max(R,G,B) relative to
			// the existing balance (an alpha step scaled by m_alpha_weight costs what a grey step costs). basisu's sRGB defaults 9,11,1,11 and uniform weights
			// give exactly 1.0, i.e. unchanged output. Space 0 also multiplies by the RGB weight sum, since its whole SSE is divided by that via lambda.
			// Channel weights are 1..256 (0 isn't allowed; compress_image() rejects anything else), which keeps every product here far from overflow.
			BASISU_ASSERT((comp_weights[0] >= 1) && (comp_weights[0] <= 256) && (comp_weights[1] >= 1) && (comp_weights[1] <= 256) &&
				(comp_weights[2] >= 1) && (comp_weights[2] <= 256) && (comp_weights[3] >= 1) && (comp_weights[3] <= 256));
			const uint32_t max_rgb_w = basisu::maximum<uint32_t>(1, basisu::maximum(comp_weights[0], comp_weights[1], comp_weights[2]));
			m_alpha_w_q8 = (uint32_t)basisu::minimum<uint64_t>(((uint64_t)comp_weights[3] * 256 + max_rgb_w / 2) / max_rgb_w, 256u * 1024u);
			m_alpha_w0_q8 = m_alpha_w_q8 * (uint32_t)m_space0_scale;
		}

		static double oklab_L_exact(uint32_t g)
		{
			const double s = (double)g / 255.0;
			const double l = (s <= 0.04045) ? (s / 12.92) : pow((s + 0.055) / 1.055, 2.4);
			// grey: l = m = s = linear, L = cbrt(linear)
			return pow(l, 1.0 / 3.0);
		}

		inline int32_t cbrt_q16(int32_t v) const
		{
			v = basisu::clamp<int32_t>(v, 0, 65536);
			const int32_t i = v >> 4, f = v & 15;
			return (m_cbrt[i] * (16 - f) + m_cbrt[i + 1] * f) >> 4; // Q14
		}

		static inline int16_t clamp16(int64_t v)
		{
			return (int16_t)((v < -32768) ? -32768 : ((v > 32767) ? 32767 : v));
		}

		inline void xform(const color_rgba& c, int16_t out[4]) const
		{
			if (m_space == 2)
			{
				const int32_t lr = m_lin[c.r], lg = m_lin[c.g], lb = m_lin[c.b];
				// Oklab M1, Q14
				const int32_t l = (6754 * lr + 8787 * lg + 843 * lb + 8192) >> 14;
				const int32_t m = (3472 * lr + 11153 * lg + 1760 * lb + 8192) >> 14;
				const int32_t s = (1447 * lr + 4616 * lg + 10322 * lb + 8192) >> 14;
				const int32_t l_ = cbrt_q16(l), m_ = cbrt_q16(m), s_ = cbrt_q16(s); // Q14
				// Oklab M2, Q14
				const int32_t L = (3448 * l_ + 13003 * m_ - 67 * s_ + 8192) >> 14;
				const int32_t a = (32408 * l_ - 39790 * m_ + 7382 * s_ + 8192) >> 14;
				const int32_t b = (424 * l_ + 12825 * m_ - 13249 * s_ + 8192) >> 14;
				out[0] = clamp16(((int64_t)L * m_k_l + 8192) >> 14);
				out[1] = clamp16(((int64_t)a * m_k_ab + 8192) >> 14);
				out[2] = clamp16(((int64_t)b * m_k_ab + 8192) >> 14);
			}
			else if (m_space == 1)
			{
				// BT.601 YCbCr, Q8 coefficients
				const int32_t y = 77 * c.r + 150 * c.g + 29 * c.b;			// Q8
				const int32_t cb = -43 * c.r - 85 * c.g + 128 * c.b;			// Q8, +-128*255
				const int32_t cr = 128 * c.r - 107 * c.g - 21 * c.b;
				out[0] = clamp16(((int64_t)y * m_k_y + 32768) >> 16);
				out[1] = clamp16(((int64_t)cb * m_k_c + 32768) >> 16);
				out[2] = clamp16(((int64_t)cr * m_k_c + 32768) >> 16);
			}
			else
			{
				out[0] = (int16_t)(c.r * 4);
				out[1] = (int16_t)(c.g * 4);
				out[2] = (int16_t)(c.b * 4);
			}
			out[3] = clamp16((int64_t)c.a * m_k_alpha);	// m_k_alpha = 4 * alpha weight: Q2 units of (alpha * weight)
		}

		// Squared error between two transformed samples (Q4 units^2), with an RGB weight (0..256) for colour under transparent texels.
		inline uint64_t sq_err(const int16_t a[4], const int16_t b[4], uint32_t rgb_w256) const
		{
			// differences of int16 samples: |d| <= 65535, so the squares fit in uint64 (computed as int64)
			const int64_t d0 = (int64_t)a[0] - b[0], d1 = (int64_t)a[1] - b[1], d2 = (int64_t)a[2] - b[2], d3 = (int64_t)a[3] - b[3];
			if (m_space == 0)
			{
				// weighted RGB: the encoder's channel weights, applied exactly (their sum is folded into lambda: m_space0_scale); alpha: A / max(R,G,B) times
				// that sum (m_alpha_w0_q8), so its balance against a grey step is the same as in spaces 1/2
				const uint64_t rgb = (uint64_t)(d0 * d0) * m_comp_weights[0] + (uint64_t)(d1 * d1) * m_comp_weights[1] + (uint64_t)(d2 * d2) * m_comp_weights[2];
				return ((rgb * rgb_w256) >> 8) + (((uint64_t)(d3 * d3) * m_alpha_w0_q8) >> 8);
			}
			const uint64_t rgb = (uint64_t)(d0 * d0 + d1 * d1 + d2 * d2);
			return ((rgb * rgb_w256) >> 8) + (((uint64_t)(d3 * d3) * m_alpha_w_q8) >> 8);
		}
	};

	// ------------------------------------------------------------------------------------------------------------------------
	// Per-level data computed once in compress_image() (a full ZStd level: by zstd_new_level()) (read-only while coding, except the statistics)
	struct level_data
	{
		tuning m_t;
		color_xform m_xf;
		const image* m_pOrig_img = nullptr;			// the original image
		uint32_t m_width = 0, m_height = 0, m_block_width = 0, m_block_height = 0, m_num_blocks_x = 0, m_num_blocks_y = 0;
		bool m_has_alpha = false;
		bool m_deblock = false;						// the transcoder will run the deblocking filter on this file (evaluate on the filtered tile)
		basisu::vector<int16_t> m_orig_xf;			// width*height*4 transformed original samples
		basisu::vector<uint8_t> m_orig_rgb_w;		// width*height RGB error weights (0..255 scale of 256) from the original alpha (empty = all 256)
		basisu::vector<float> m_block_lambda;		// per block: lambda (Q4 units^2 per bit), texel count (and, measure 0, masking) included
		basisu::vector<float> m_block_dweight;		// per block: perceptual distortion weight (1 with activity measure 0, the only measure; the extension point for weighted measures)
		image m_prepass_recon;						// the decoded image of the pre-pass choices (SCD's or the best candidates)

		// Debug images (astc_ldr_encode_config::m_debug_images, native builds only; see write_debug_images()): per-block values recorded by init_level()
		// and select_block(). Empty unless m_dbg.
		bool m_dbg = false;
		mutable basisu::vector<float> m_dbg_sigma, m_dbg_mask, m_dbg_cap_t, m_dbg_lambda_mult, m_dbg_bits;
		mutable basisu::vector<uint8_t> m_dbg_kind;

		// Statistics (debug output)
		mutable std::atomic<uint32_t> m_stat_blocks{ 0 }, m_stat_changed{ 0 }, m_stat_neighbor{ 0 }, m_stat_solid{ 0 }, m_stat_run{ 0 }, m_stat_rdoq_blocks{ 0 }, m_stat_rdoq_coeffs{ 0 };
		mutable std::atomic<uint32_t> m_stat_snap_blocks{ 0 }, m_stat_dpcm_rd_blocks{ 0 };
		mutable std::atomic<uint64_t> m_stat_cands{ 0 }, m_stat_bits_base{ 0 }, m_stat_bits_sel{ 0 }; // candidates evaluated; priced bits (x1000) of the pre-pass choices vs. the selections

		// (per-texel indices in size_t: width * height * 4 can exceed 2^32 for the large images compress_image() accepts)
		inline const int16_t* orig(uint32_t x, uint32_t y) const { return &m_orig_xf[((size_t)y * m_width + x) * 4]; }
		inline uint32_t rgb_w(uint32_t x, uint32_t y) const { return m_orig_rgb_w.size() ? m_orig_rgb_w[(size_t)y * m_width + x] : 256; }

		void print_stats() const
		{
			const uint32_t nb = basisu::maximum<uint32_t>(1, m_stat_blocks.load());
			fmt_debug_printf("LRDO: level {}, blocks: {}, changed vs. pre-pass: {3.2}%, neighbour copies: {3.2}%, solid: {3.2}%, run: {3.2}%, RDOQ'd: {3.2}% ({} coeff changes), candidates/block: {3.1}\n",
				m_t.m_level, nb, m_stat_changed.load() * 100.0f / nb, m_stat_neighbor.load() * 100.0f / nb, m_stat_solid.load() * 100.0f / nb, m_stat_run.load() * 100.0f / nb,
				m_stat_rdoq_blocks.load() * 100.0f / nb, m_stat_rdoq_coeffs.load(), (double)m_stat_cands.load() / nb);
			fmt_debug_printf("LRDO: endpoints snapped: {3.2}%, DPCM weights RD'd: {3.2}%\n", m_stat_snap_blocks.load() * 100.0f / nb, m_stat_dpcm_rd_blocks.load() * 100.0f / nb);
			fmt_debug_printf("LRDO: priced bits of the pre-pass choices: {}, of the selections: {} ({3.2}%)\n",
				m_stat_bits_base.load() / 1000, m_stat_bits_sel.load() / 1000, m_stat_bits_base.load() ? (double)m_stat_bits_sel.load() * 100.0 / (double)m_stat_bits_base.load() : 0.0);
		}
	};

	// The activity (masking) map: the extension point for other activity measures (xuastc_ldr_rdo_tuning::m_activity_measure).
	// In: ld's tuning, dimensions and m_orig_xf (the transformed original, ld.orig()); ld.m_pOrig_img is the original image itself.
	// Out: scales[num_blocks_x * num_blocks_y], each block's lambda multiplier. Any finite value >= 0 is fine (no range is assumed downstream:
	// init_level() clamps lambda to [0, 1e30]); smaller = more bits for the block. Returns false if out of memory.
	static bool compute_activity_scales(const level_data& ld, basisu::vector<float>& scales, basisu::vector<float>* pSigmas = nullptr)
	{
		const tuning& t = ld.m_t;
		const uint32_t width = ld.m_width, height = ld.m_height, block_width = ld.m_block_width, block_height = ld.m_block_height;
		const uint32_t num_blocks_x = ld.m_num_blocks_x, num_blocks_y = ld.m_num_blocks_y;

		if (!scales.try_resize((size_t)num_blocks_x * num_blocks_y))
			return false;
		if ((pSigmas) && (!pSigmas->try_resize((size_t)num_blocks_x * num_blocks_y)))
			return false;

		switch (t.m_activity_measure)
		{
		case 0:
		default:
		{
			// Std dev (sigma) of the original over the block plus a 2 texel ring, in units (8-bit grey steps). scale = clamp((sigma / ref) ^ exp, lo, hi) with
			// exp = m_mask_exp * m_masking (0: every block 1). Smooth blocks (gradients, skies, skin) get a smaller lambda (more bits), busy ones a larger one.
			// One combined channel, then its sigma: opposite channel ramps (a hue/saturation gradient) largely cancel as in luma, so smooth colour gradients stay smooth.
			// Perceptual spaces (Oklab, YCbCr): the luma (the distortion space's L / Y). Linear mode (space 0, weighted RGB): the weighted RGB average
			// (w_R * R + w_G * G + w_B * B) / (w_R + w_G + w_B) with the encoder's channel weights (-weights); alpha is not included. (A max of per-channel sigmas
			// read smooth colour gradients as busy: blocky photo/albedo backgrounds in linear mode at high levels, 2026-11-23.)
			const float mexp = t.m_mask_exp * t.m_masking;
			const uint64_t w0 = ld.m_xf.m_comp_weights[0], w1 = ld.m_xf.m_comp_weights[1], w2 = ld.m_xf.m_comp_weights[2];
			const double inv_wsum = 1.0 / (double)basisu::maximum<uint64_t>(1, w0 + w1 + w2);
			for (uint32_t by = 0; by < num_blocks_y; by++)
			{
				for (uint32_t bx = 0; bx < num_blocks_x; bx++)
				{
					const int x0 = (int)(bx * block_width) - 2, y0 = (int)(by * block_height) - 2;
					float sigma = 0.0f;
					if (t.m_color_space == 0)
					{
						// exact integer sums of l = w_R * R + w_G * G + w_B * B (weights <= 256, so l < 2^18; n <= 16 * 16 texels: n * sum2 < 2^52)
						uint64_t sum = 0, sum2 = 0; uint32_t n = 0;
						for (int y = y0; y < y0 + (int)block_height + 4; y++)
						{
							if ((y < 0) || (y >= (int)height)) continue;
							for (int x = x0; x < x0 + (int)block_width + 4; x++)
							{
								if ((x < 0) || (x >= (int)width)) continue;
								const color_rgba& c = (*ld.m_pOrig_img)(x, y);
								const uint64_t l = w0 * c.r + w1 * c.g + w2 * c.b;
								sum += l; sum2 += l * l; n++;
							}
						}
						if (n)
						{
							// n * sum2 - sum^2 = n^2 * variance >= 0 (exact); divide by n and by the weight sum for 8-bit units
							const uint64_t nvar = (uint64_t)n * sum2 - sum * sum;
							sigma = (float)(sqrt((double)nvar) / (double)n * inv_wsum);
						}
					}
					else
					{
						double sum = 0, sum2 = 0; uint32_t n = 0;
						for (int y = y0; y < y0 + (int)block_height + 4; y++)
						{
							if ((y < 0) || (y >= (int)height)) continue;
							for (int x = x0; x < x0 + (int)block_width + 4; x++)
							{
								if ((x < 0) || (x >= (int)width)) continue;
								const float v = (float)ld.orig(x, y)[0] * .25f; // luma, units
								sum += v; sum2 += v * v; n++;
							}
						}
						if (n)
						{
							const double mean = sum / n;
							sigma = (float)sqrt(basisu::maximum(0.0, sum2 / n - mean * mean));
						}
					}
					float scale = 1.0f;
					if (mexp > 0.0f)
						scale = basisu::clamp(basisu::det_powf(basisu::maximum(sigma, .25f) / t.m_mask_sigma_ref, mexp), t.m_mask_lo, t.m_mask_hi);
					scales[bx + by * num_blocks_x] = scale;
					if (pSigmas)
						(*pSigmas)[bx + by * num_blocks_x] = sigma;
				}
			}
			break;
		}
		}
		return true;
	}

	// ------------------------------------------------------------------------------------------------------------------------
	// Debug images (astc_ldr_encode_config::m_debug_images / basisu -debug_images, native builds only; nothing is recorded or written otherwise).
	// Written by compress_image() after the level is coded, as <m_debug_file_prefix>lrdo_*.png (the prefix is per slice, e.g. "slice_3_", so every mip /
	// array layer / face has its own files). One flat value per block. Fixed scales, so images are comparable between images and runs:
	//   lrdo_sigma.png      activity sigma (measure 0): grey = 255 * sigma / 32 (8-bit grey steps; 32+ = white)
	//   lrdo_mask.png       masking multiplier (measure 0), lrdo_lambda.png the final lambda multiplier (block lambda / the level's base lambda):
	//                       log scale, grey = 255 * (log10(m) + 2) / 3 (0.01 = black = most protected, 1 = 170, 10 = white)
	//   lrdo_cap.png        smooth-block cap blend t: black = fully capped (lambda of the cap level), white = uncapped (also: cap inactive at this level)
	//   lrdo_decision.png   the selected candidate kind (colour key printed to the debug output)
	//   lrdo_bits.png       priced bits of the selected block: grey = 255 * log2(1 + bits) / 10 (1023+ bits = white)
	//   lrdo_sheet.png      original | lrdo_lambda | lrdo_decision | lrdo_bits side by side
	enum
	{
		cDbgKindKept = 0, cDbgKindOtherEncoderCand, cDbgKindNeighborCopy, cDbgKindConfigReuse, cDbgKindSolid, cDbgKindRun, cDbgKindReuseUp, cDbgKindRDOQ,
		cDbgKindEndpointSnap, cDbgKindDpcmWeightRD, cDbgKindTotal
	};

	static const color_rgba g_dbg_kind_colors[cDbgKindTotal] =
	{
		color_rgba(96, 96, 96, 255),	// pre-pass (encoder's) choice kept: dark grey
		color_rgba(80, 140, 255, 255),	// a different encoder candidate: blue
		color_rgba(0, 200, 200, 255),	// coded-neighbour config + endpoints copy (REUSE): cyan
		color_rgba(0, 190, 0, 255),		// coded-neighbour config copy (config reuse): green
		color_rgba(255, 255, 0, 255),	// solid block: yellow
		color_rgba(255, 0, 255, 255),	// left block (RUN): magenta
		color_rgba(255, 140, 0, 255),	// upper block (REUSE up): orange
		color_rgba(255, 40, 40, 255),	// RD-quantized weight DCT: red
		color_rgba(255, 255, 255, 255),	// endpoints snapped toward the DPCM prediction (possibly also RDOQ'd): white
		color_rgba(140, 70, 0, 255)		// RD'd DPCM weights: brown
	};

	static const char* g_dbg_kind_names[cDbgKindTotal] =
	{
		"pre-pass choice kept (dark grey)", "other encoder candidate (blue)", "neighbour cfg+endpoints copy (cyan)", "neighbour config copy (green)",
		"solid (yellow)", "RUN, left block (magenta)", "REUSE up (orange)", "RDOQ'd (red)", "endpoints snapped (white)", "DPCM weights RD'd (brown)"
	};

	static inline uint8_t dbg_log_mult(float m)
	{
		if (!(m > 0.0f))
			return 0;
		return (uint8_t)basisu::clamp<int>((int)floorf(255.0f * (log10f(m) + 2.0f) / 3.0f + .5f), 0, 255);
	}

	static void dbg_print_range(const char* pName, const basisu::vector<float>& v)
	{
		if (!v.size())
			return;
		float lo = v[0], hi = v[0];
		for (uint32_t i = 1; i < v.size(); i++)
		{
			lo = basisu::minimum(lo, v[i]);
			hi = basisu::maximum(hi, v[i]);
		}
		fmt_debug_printf("LRDO debug image {}: min {}, max {}\n", pName, lo, hi);
	}

	static void write_debug_images(const level_data& ld, const std::string& prefix)
	{
#if defined(__EMSCRIPTEN__)
		BASISU_NOTE_UNUSED(ld);
		BASISU_NOTE_UNUSED(prefix);
#else
		if (!ld.m_dbg)
			return;

		const uint32_t W = ld.m_width, H = ld.m_height, bw = ld.m_block_width, bh = ld.m_block_height, nbx = ld.m_num_blocks_x;

		auto block_image = [&](const char* pName, const std::function<color_rgba(uint32_t)>& f, image& img)
		{
			img.resize(W, H);
			for (uint32_t y = 0; y < H; y++)
				for (uint32_t x = 0; x < W; x++)
					img(x, y) = f((x / bw) + (y / bh) * nbx);
			save_png(prefix + pName, img);
		};
		auto grey = [](uint8_t v) { return color_rgba(v, v, v, 255); };

		image img_sigma, img_mask, img_cap, img_lambda, img_decision, img_bits;
		block_image("lrdo_sigma.png", [&](uint32_t i) { return grey((uint8_t)basisu::clamp<int>((int)floorf(ld.m_dbg_sigma[i] * 255.0f / 32.0f + .5f), 0, 255)); }, img_sigma);
		block_image("lrdo_mask.png", [&](uint32_t i) { return grey(dbg_log_mult(ld.m_dbg_mask[i])); }, img_mask);
		block_image("lrdo_cap.png", [&](uint32_t i) { return grey((uint8_t)basisu::clamp<int>((int)floorf(ld.m_dbg_cap_t[i] * 255.0f + .5f), 0, 255)); }, img_cap);
		block_image("lrdo_lambda.png", [&](uint32_t i) { return grey(dbg_log_mult(ld.m_dbg_lambda_mult[i])); }, img_lambda);
		block_image("lrdo_decision.png", [&](uint32_t i) { return g_dbg_kind_colors[basisu::minimum<uint32_t>(ld.m_dbg_kind[i], cDbgKindTotal - 1)]; }, img_decision);
		block_image("lrdo_bits.png", [&](uint32_t i) { return grey((uint8_t)basisu::clamp<int>((int)floorf(255.0f * log2f(1.0f + basisu::maximum(ld.m_dbg_bits[i], 0.0f)) / 10.0f + .5f), 0, 255)); }, img_bits);

		image sheet(W * 4, H);
		for (uint32_t y = 0; y < H; y++)
		{
			for (uint32_t x = 0; x < W; x++)
			{
				color_rgba o = (*ld.m_pOrig_img)(x, y);
				o.a = 255;
				sheet(x, y) = o;
				sheet(W + x, y) = img_lambda(x, y);
				sheet(W * 2 + x, y) = img_decision(x, y);
				sheet(W * 3 + x, y) = img_bits(x, y);
			}
		}
		save_png(prefix + "lrdo_sheet.png", sheet);

		uint32_t hist[cDbgKindTotal] = { };
		for (uint32_t i = 0; i < ld.m_dbg_kind.size(); i++)
			hist[basisu::minimum<uint32_t>(ld.m_dbg_kind[i], cDbgKindTotal - 1)]++;

		fmt_debug_printf("LRDO debug images written: {}lrdo_ sigma/mask/cap/lambda/decision/bits/sheet .png\n", prefix);
		fmt_debug_printf("LRDO debug image scales: sigma grey = 255 * sigma / 32 (8-bit grey steps); mask, lambda: grey = 255 * (log10(m) + 2) / 3 (0.01 black, 1 = 170, 10 white);\n");
		fmt_debug_printf("  cap: black = fully capped, white = uncapped; bits: grey = 255 * log2(1 + bits) / 10; sheet = original | lambda | decision | bits\n");
		for (uint32_t k = 0; k < cDbgKindTotal; k++)
			fmt_debug_printf("LRDO decision key: {}: {} blocks\n", g_dbg_kind_names[k], hist[k]);
		dbg_print_range("sigma", ld.m_dbg_sigma);
		dbg_print_range("mask", ld.m_dbg_mask);
		dbg_print_range("cap t", ld.m_dbg_cap_t);
		dbg_print_range("lambda multiplier", ld.m_dbg_lambda_mult);
		dbg_print_range("bits", ld.m_dbg_bits);
		fmt_debug_printf("LRDO RDOQ: {} DCT coefficients changed\n", ld.m_stat_rdoq_coeffs.load());
#endif
	}

	// Builds the per-level data: transforms the original, decodes the pre-pass choices into m_prepass_recon, computes the activity map and per-block lambdas.
	static bool init_level(level_data& ld, const image& orig_img, const astc_ldr_encode_config& cfg, const ldr_astc_block_encode_image_high_level_config& enc_cfg,
		const ldr_astc_block_encode_image_output& enc_out, uint32_t block_width, uint32_t block_height, uint32_t num_blocks_x, uint32_t num_blocks_y, bool has_alpha, bool will_deblock,
		job_pool& jp)
	{
		ld.m_t.init(cfg);
		ld.m_pOrig_img = &orig_img;
		ld.m_width = orig_img.get_width();
		ld.m_height = orig_img.get_height();
		ld.m_block_width = block_width;
		ld.m_block_height = block_height;
		ld.m_num_blocks_x = num_blocks_x;
		ld.m_num_blocks_y = num_blocks_y;
		ld.m_has_alpha = has_alpha;
		ld.m_deblock = will_deblock && ld.m_t.m_deblock_aware;

		// The YCbCr and Oklab spaces assume sRGB colour input (Oklab linearizes through the sRGB EOTF); linear input uses weighted RGB.
		// (basis_compressor warns about this; direct compress_image() callers get the same fallback.)
		if ((ld.m_t.m_color_space != 0) && (!enc_cfg.m_cem_enc_params.m_decode_mode_srgb))
		{
			fmt_debug_printf("LRDO: color space {} assumes sRGB input, the input is linear: using color space 0\n", ld.m_t.m_color_space);
			ld.m_t.m_color_space = 0;
		}

		ld.m_xf.init(ld.m_t.m_color_space, has_alpha, enc_cfg.m_cem_enc_params.m_comp_weights, ld.m_t.m_chroma_weight, ld.m_t.m_alpha_weight);

		const uint32_t width = ld.m_width, height = ld.m_height;

		// (allocation failures return false: compress_image() then fails cleanly instead of aborting)
		if (!ld.m_orig_xf.try_resize((size_t)width * height * 4))
			return false;
		if ((has_alpha && ld.m_t.m_zero_alpha_rgb_discount) && (!ld.m_orig_rgb_w.try_resize((size_t)width * height)))
			return false;

		for (uint32_t y = 0; y < height; y++)
		{
			for (uint32_t x = 0; x < width; x++)
			{
				const color_rgba& c = orig_img(x, y);
				ld.m_xf.xform(c, &ld.m_orig_xf[((size_t)y * width + x) * 4]);
				if (ld.m_orig_rgb_w.size())
					ld.m_orig_rgb_w[(size_t)y * width + x] = (uint8_t)(64 + ((192 * c.a) >> 8)); // 25% weight under alpha 0, 255/256 at alpha 255 (bilinear fringes still matter)
			}
		}

		// Pre-pass reconstruction (the choices SCD / the candidate generators made)
		if (!ld.m_prepass_recon.try_alloc(width, height))
			return false;
		const astc_helpers::decode_mode dec_mode = enc_cfg.m_cem_enc_params.m_decode_mode_srgb ? astc_helpers::cDecodeModeSRGB8 : astc_helpers::cDecodeModeLDR8;
		for (uint32_t by = 0; by < num_blocks_y; by++)
		{
			for (uint32_t bx = 0; bx < num_blocks_x; bx++)
			{
				const auto& bi = enc_out.m_image_block_info(bx, by);
				if (bi.m_packed_out_block_index >= bi.m_out_blocks.size())
					return false;
				color_rgba pixels[astc_helpers::MAX_BLOCK_PIXELS];
				if (!astc_helpers::decode_block_xuastc_ldr(bi.m_out_blocks[bi.m_packed_out_block_index].m_log_blk, pixels, block_width, block_height, dec_mode))
					return false;
				ld.m_prepass_recon.set_block_clipped(pixels, bx * block_width, by * block_height, block_width, block_height);
			}
		}

		// Per-block lambdas and perceptual distortion weights (J = weight * D + lambda * R). Activity measure 0 (the only one): lambda per texel (smooth-block
		// cap included) x texels x the block's activity scale (masking), weight 1. The per-block weights stay as the extension point for other measures.
		basisu::vector<float> act_scales, sigmas;
		// The cap only applies with the weight DCT on (it was tuned with the DCT). Without it (-quality 100 / no -quality) smooth blocks are DPCM-coded and
		// expensive: the cap would push all the savings above m_smooth_cap_level into the textured blocks while the gradient blocks keep their bits.
		const bool smooth_cap = ld.m_t.smooth_cap_active() && enc_cfg.m_use_dct;

#if !defined(__EMSCRIPTEN__)
		ld.m_dbg = cfg.m_debug_images;
#endif
		if (ld.m_dbg)
		{
			const uint32_t nb = num_blocks_x * num_blocks_y;
			if ((!ld.m_dbg_sigma.try_resize(nb)) || (!ld.m_dbg_mask.try_resize(nb)) || (!ld.m_dbg_cap_t.try_resize(nb)) || (!ld.m_dbg_lambda_mult.try_resize(nb)) ||
				(!ld.m_dbg_bits.try_resize(nb)) || (!ld.m_dbg_kind.try_resize(nb)))
				return false;
			for (uint32_t i = 0; i < nb; i++)
			{
				ld.m_dbg_mask[i] = 1.0f;
				ld.m_dbg_cap_t[i] = 1.0f;
			}
		}
		BASISU_NOTE_UNUSED(jp);
		{
			if (!compute_activity_scales(ld, act_scales, (smooth_cap || ld.m_dbg) ? &sigmas : nullptr))
				return false;
			if (!ld.m_block_dweight.try_resize(num_blocks_x * num_blocks_y))
				return false;
			for (uint32_t i = 0; i < num_blocks_x * num_blocks_y; i++)
				ld.m_block_dweight[i] = 1.0f;
		}

		if (!ld.m_block_lambda.try_resize(num_blocks_x * num_blocks_y))
			return false;
		const float lambda_tex = ld.m_t.get_lambda_per_texel();
		const uint32_t total_block_pixels = block_width * block_height;

		// Smooth-block lambda cap (see xuastc_ldr_rdo_tuning::m_smooth_cap_level): log-linear blend between the capped and the full lambda per texel
		const float lambda_tex_capped = smooth_cap ? ld.m_t.get_lambda_per_texel(ld.m_t.m_smooth_cap_level) : lambda_tex;
		uint32_t num_capped_blocks = 0;

		for (uint32_t i = 0; i < num_blocks_x * num_blocks_y; i++)
		{
			float block_lambda_tex = lambda_tex;
			float t = 1.0f;
			if (smooth_cap)
			{
				const float s0 = ld.m_t.m_smooth_cap_sigma, s1 = ld.m_t.m_smooth_cap_sigma * ld.m_t.m_smooth_cap_blend;
				if (s1 > s0)
					t = basisu::clamp((sigmas[i] - s0) / (s1 - s0), 0.0f, 1.0f);
				else
					t = (sigmas[i] < s0) ? 0.0f : 1.0f;
				if (t < 1.0f)
				{
					num_capped_blocks++;
					if ((lambda_tex_capped > 0.0f) && (lambda_tex > 0.0f))
						block_lambda_tex = basisu::det_expf((1.0f - t) * basisu::det_logf(lambda_tex_capped) + t * basisu::det_logf(lambda_tex));
					else
						block_lambda_tex = (t > 0.0f) ? lambda_tex : lambda_tex_capped;
				}
			}

			float lam = block_lambda_tex * (float)total_block_pixels * act_scales[i];
			if (ld.m_t.m_color_space == 0)
				lam *= (float)ld.m_xf.m_space0_scale;
			// any activity scale >= 0 is fine: lambda only multiplies bits in J (double), 0 = pure distortion
			if (!(lam >= 0.0f) || (lam > 1e+30f))
				lam = (lam > 1e+30f) ? 1e+30f : 0.0f;
			ld.m_block_lambda[i] = lam;

			if (ld.m_dbg)
			{
				ld.m_dbg_sigma[i] = (i < sigmas.size()) ? sigmas[i] : 0.0f;
				ld.m_dbg_mask[i] = act_scales[i];
				ld.m_dbg_cap_t[i] = t;
				const float base = lambda_tex * (float)total_block_pixels * ((ld.m_t.m_color_space == 0) ? (float)ld.m_xf.m_space0_scale : 1.0f);
				ld.m_dbg_lambda_mult[i] = (base > 0.0f) ? (lam / base) / basisu::maximum(ld.m_block_dweight[i], 1e-9f) : 0.0f;
			}
		}

		if (ld.m_t.m_debug)
		{
			fmt_debug_printf("LRDO: level {}, lambda/texel {}, deblock-aware {}, tuning: {}\n", ld.m_t.m_level, lambda_tex, ld.m_deblock, ld.m_t.get_json());
			if (smooth_cap)
				fmt_debug_printf("LRDO: smooth-block lambda cap at level {}: {} of {} blocks capped (fully or partly), capped lambda/texel {}\n",
					ld.m_t.m_smooth_cap_level, num_capped_blocks, num_blocks_x * num_blocks_y, lambda_tex_capped);
		}

		return true;
	}

	// ------------------------------------------------------------------------------------------------------------------------
	// A candidate under evaluation
	struct cand
	{
		encode_block_output m_out;
		uint32_t m_kind = 0;		// 0 = encoder candidate, 1 = neighbour cfg+endpoints copy, 2 = neighbour cfg copy, 3 = solid, 4 = left (RUN) / upper copy, 5 = RDOQ variant,
									// 6 = endpoints snapped (snap_endpoints()), 7 = DPCM weights RD'd (rd_dpcm_weights())
		float m_bits = 0.0f;
		uint64_t m_dist = 0;
		double m_j = 0.0;
		bool m_valid = true;
		bool m_run = false;			// equal to the left coded block (coded as a RUN)
	};

	// ------------------------------------------------------------------------------------------------------------------------
	// Hybrid profile (cHybridArithZStd): the weight symbols aren't arith coded, they go to the Zstd-compressed side streams (xuastc_ldr_hybrid_side_stream).
	// Full ZStd profile (cFullZStd): nothing is arith coded, every stream but raw_bits and the sign bits (both stored raw) is a Zstd-compressed stream (xuastc_ldr_full_zstd_side_stream, see
	// basisu_astc_ldr_lrdo_zstd.inl).
	// Their rate model: per stream an adaptive order-0 model over the stream's native symbols (bytes, or the 1/2/4-bit codes the bit streams pack, LSB
	// first) with a raw floor (once the stream's running mean model price reaches 95% of the symbol width, every symbol is priced at the width: Zstd stores
	// incompressible data raw). Encoder only. The coder feeds the models once per block from its own stream buffers (sync()), so they see exactly what was
	// coded; one set per xuastc_ldr_code_block_rows() / xuastc_ldr_code_zstd_rows() call (per stripe), starting cold (full ZStd: from the level's RDO-0 prior, see zstd_level), so the output doesn't depend on the order or thread the stripes are
	// coded on. The model state is integer (counts and the raw floor's fixed point price sum: identical on every compiler / FP mode); the prices are floats,
	// like all LRDO prices. Measured vs. the real Zstd-compressed sizes (approximate, a few images): the prices of the weight DCT streams (means, runs,
	// coefficient magnitudes) sum to roughly 0.9x the real size (scaling the magnitudes' price by 1.15 made no measurable RD difference, so it isn't), those
	// of the DPCM weight streams to roughly 1.0-1.2x (highest: the 2-bit stream at 4x4); the priced total of the selected blocks is roughly 0.92-1.0x the real file
	// size on photos and up to ~1.14x on repetitive content (an order-0 model can't see Zstd's matches): measured on c5320703 (T2-7 review, -debug, file
	// size incl. the container), 4x4 / 8x6 / 12x12, -quality 30 or none, -lrdo 20 and 100: full ZStd 0.92-0.99 (kodim23, xmen) and 1.11-1.14 (wikipedia
	// 4x4 without -quality); hybrid 0.93-1.00 and 1.12-1.13. Small files read low (fixed container and Zstd frame overhead: bicycle_alpha 12x12, ZStd 0.83).

	// log2(x) * 65536 for x >= 1, integer only: floor(), or 1 unit below it (repeated truncation; deterministic)
	static inline uint32_t log2_q16(uint32_t x)
	{
		const uint32_t n = floor_log2i(x);
		uint64_t m = (uint64_t)x << (31 - n); // x / 2^n in [1, 2), 1.31 fixed point
		uint32_t frac = 0;
		for (uint32_t i = 0; i < 16; i++)
		{
			m = (m * m) >> 31; // [1, 4)
			if (m >= (1ull << 32))
			{
				frac |= 1u << (15 - i);
				m >>= 1;
			}
		}
		return (n << 16) | frac;
	}

	struct stream_model
	{
		enum { cInc = 32, cHalveTotal = 1 << 16, cRawFloorMinSyms = 256 };

		uint32_t m_cnt[256];				// symbol counts (>= 1), [1 << m_sym_bits] used
		uint32_t m_total = 0;				// their sum
		uint32_t m_sym_bits = 8;			// 1, 2, 4 or 8
		bool m_always_raw = false;			// a stream stored raw (the sign bits): every symbol costs m_sym_bits bits
		bool m_raw = false;					// the raw floor is active
		uint64_t m_num_coded = 0;			// symbols fed
		uint64_t m_price_sum_q16 = 0;		// their model prices (16.16 fixed point, log2_q16()) when they were fed
		size_t m_sync_ofs = 0;				// the stream bytes fed so far
#if BASISU_DEBUG_CHECKS
		// Debug self-check of the full ZStd pricing (zstd_check_coded(), which empties it): the symbols price() was asked for while m_rec_on, oldest first
		enum { cRecMax = 128 };
		static_assert(cRecMax >= astc_helpers::MAX_GRID_WEIGHTS + 8, "a block's symbols in one stream (at most its weights), plus < 8 waiting for their byte");
		mutable uint8_t m_rec[cRecMax];
		mutable uint32_t m_rec_n = 0;
		mutable bool m_rec_on = false;
#endif

		void init(uint32_t sym_bits, bool always_raw)
		{
			assert((sym_bits == 1) || (sym_bits == 2) || (sym_bits == 4) || (sym_bits == 8));
			for (uint32_t i = 0; i < 256; i++)
				m_cnt[i] = 1;
			m_total = 1u << sym_bits;
			m_sym_bits = sym_bits;
			m_always_raw = always_raw;
			m_raw = always_raw;
			m_num_coded = 0;
			m_price_sum_q16 = 0;
			m_sync_ofs = 0;
		}

		// bits
		float price(uint32_t s) const
		{
			assert(s < (1u << m_sym_bits));
#if BASISU_DEBUG_CHECKS
			assert((!m_rec_on) || (m_rec_n < cRecMax)); // full: zstd_check_coded() isn't called any more?
			if ((m_rec_on) && (m_rec_n < cRecMax))
				m_rec[m_rec_n++] = (uint8_t)s;
#endif
			if ((m_raw) || (s >= (1u << m_sym_bits)))
				return (float)m_sym_bits;
			const float bits = basist::arith_fastbits_f32::bits_from_prob_linear((float)m_cnt[s] / (float)m_total);
			return basisu::minimum<float>(bits, (float)(m_sym_bits + 4));
		}

		void update(uint32_t s)
		{
			assert(s < (1u << m_sym_bits));
			m_price_sum_q16 += log2_q16(m_total) - log2_q16(m_cnt[s]);
			m_num_coded++;
			// raw floor: mean price >= 0.95 x width (19/20)
			m_raw = (m_num_coded >= cRawFloorMinSyms) && ((m_price_sum_q16 * 20) >= ((((uint64_t)19 * m_sym_bits) * m_num_coded) << 16));

			m_cnt[s] += cInc;
			m_total += cInc;
			if (m_total >= cHalveTotal)
			{
				m_total = 0;
				for (uint32_t i = 0; i < (1u << m_sym_bits); i++)
				{
					m_cnt[i] = (m_cnt[i] + 1) >> 1;
					m_total += m_cnt[i];
				}
			}
		}

		// Feeds the symbols in stream[m_sync_ofs, stream.size()) (each byte's symbols LSB first, like bitwise_coder::put_bits())
		void sync(const uint8_vec& stream)
		{
			const size_t n = stream.size();
			if (m_always_raw)
			{
				m_sync_ofs = n;
				return;
			}
			const uint32_t syms_per_byte = 8 / m_sym_bits, mask = (1u << m_sym_bits) - 1;
			for ( ; m_sync_ofs < n; m_sync_ofs++)
			{
				const uint32_t b = stream[m_sync_ofs];
				for (uint32_t i = 0; i < syms_per_byte; i++)
					update((b >> (i * m_sym_bits)) & mask);
			}
		}
	};

	// The hybrid side stream models, indexed by xuastc_ldr_hybrid_side_stream, cold (the start of a xuastc_ldr_code_block_rows() call)
	static void init_hybrid_side_models(stream_model (&models)[cXUASTC_LDR_HYBRID_NUM_SIDE_STREAMS])
	{
		models[cXUASTC_LDR_HYBRID_SIDE_MEAN0].init(4, false);
		models[cXUASTC_LDR_HYBRID_SIDE_MEAN1].init(8, false);
		models[cXUASTC_LDR_HYBRID_SIDE_RUN].init(8, false);
		models[cXUASTC_LDR_HYBRID_SIDE_COEFF].init(8, false);
		models[cXUASTC_LDR_HYBRID_SIDE_SIGN].init(1, true); // stored raw
		models[cXUASTC_LDR_HYBRID_SIDE_WEIGHT2].init(2, false);
		models[cXUASTC_LDR_HYBRID_SIDE_WEIGHT3].init(4, false);
		models[cXUASTC_LDR_HYBRID_SIDE_WEIGHT4].init(4, false);
		models[cXUASTC_LDR_HYBRID_SIDE_WEIGHT8].init(8, false);
	}

	struct zstd_stripe; // full ZStd profile: its per-stripe state (basisu_astc_ldr_lrdo_zstd.inl)

	// Everything the per-block selection needs from the row coder (its models and tables). Set up once per xuastc_ldr_code_block_rows() call (full ZStd
	// profile: once per xuastc_ldr_code_zstd_rows() call, by zstd_new_stripe()).
	struct row_coder_refs
	{
		const stream_model* m_pHybrid_side = nullptr;	// hybrid and full ZStd: the weight side stream rate models ([cXUASTC_LDR_HYBRID_NUM_SIDE_STREAMS]); nullptr = full arith
		const zstd_stripe* m_pZstd = nullptr;			// full ZStd only: the stripe state (its stream models and the coder's tables); every pointer below is then nullptr
		basist::arith::arith_data_model* m_pMode_model = nullptr;
		basist::arith::arith_data_model* m_pSolid_dpcm = nullptr;			// [4]
		basist::arith::arith_data_model* m_pRaw_endpoint_models = nullptr;	// [TOTAL_ENDPOINT_ISE_RANGES]
		basist::arith::arith_data_model* m_pDpcm_endpoint_models = nullptr;	// [TOTAL_ENDPOINT_ISE_RANGES]
		basist::arith::arith_data_model* m_pRaw_weight_models = nullptr;		// [TOTAL_WEIGHT_ISE_RANGES]
		basist::arith::arith_bit_model* m_pIs_base_ofs = nullptr;
		basist::arith::arith_bit_model* m_pUse_dct = nullptr;				// [4]
		basist::arith::arith_bit_model* m_pUse_dpcm_endpoints = nullptr;
		basist::arith::arith_data_model* m_pCem_index = nullptr;				// [8]
		basist::arith::arith_data_model* m_pSubset_index = nullptr;			// [OTM_NUM_SUBSETS]
		basist::arith::arith_data_model* m_pCcs_index = nullptr;				// [OTM_NUM_CCS]
		basist::arith::arith_data_model* m_pGrid_size = nullptr;				// [OTM_NUM_GRID_SIZES]
		basist::arith::arith_data_model* m_pGrid_aniso = nullptr;			// [OTM_NUM_GRID_ANISOS]
		basist::arith::arith_data_model* m_pDct_run_len = nullptr;
		basist::arith::arith_data_model* m_pDct_coeff_mag = nullptr;
		basist::arith::arith_data_model (*m_pSubmode_models)[basist::astc_ldr_t::OTM_NUM_SUBSETS][basist::astc_ldr_t::OTM_NUM_CCS][basist::astc_ldr_t::OTM_NUM_GRID_SIZES][basist::astc_ldr_t::OTM_NUM_GRID_ANISOS] = nullptr;
		basist::arith::arith_bit_model* m_pEndpoints_use_bc = nullptr;		// [4]
		basist::arith::arith_data_model* m_pEndpoint_reuse_delta = nullptr;
		basist::arith::arith_data_model* m_pWeight_mean = nullptr;			// [2]
		basist::arith::arith_data_model* m_pConfig_reuse = nullptr;			// [4]
		basist::arith::arith_bit_model* m_pUse_part_hash = nullptr;			// [4]
		basist::arith::arith_data_model* m_pPart2_hash_index = nullptr;
		basist::arith::arith_data_model* m_pPart3_hash_index = nullptr;
		const int* m_pPart2_hash = nullptr;
		const int* m_pPart3_hash = nullptr;
		const uint32_t* m_pNum_dct_coded_blocks = nullptr;
	};

	// Per-stripe state (one per xuastc_ldr_code_block_rows() call; full ZStd profile: one per xuastc_ldr_code_zstd_rows() call, in its zstd_stripe)
	struct stripe_state
	{
		row_coder_refs m_refs;
		image m_recon;				// this stripe's reconstruction: the pre-pass image, overwritten block by block with the coded blocks. Only the rows
									// the evaluation touches: the stripe's block rows +/- 1 block row (clamped to the image), starting at image row m_recon_y0
		uint32_t m_recon_y0 = 0;
		image m_staging;			// 3bw x 3bh
		image m_orig_staging;		// 3bw x 3bh: the original around the current block (seam term)
		image m_tile;				// (bw+2) x (bh+2)
		basist::astc_ldr_t::grid_weight_dct m_grid_dct;
		basist::astc_ldr_t::fvec m_dct_work;
		astc_ldr::pixel_stats_t m_pixel_stats;	// the current block's
		bool m_has_pending = false;	// the last selected block (m_pending_bx, m_pending_by) was coded but isn't in m_recon yet
		uint32_t m_pending_bx = 0, m_pending_by = 0;

		// Returns false if out of memory.
		bool init(const level_data& ld, uint32_t stripe_first_row, uint32_t stripe_end_row)
		{
			// The evaluation's 3x3 block staging window reads at most one block row above / below the current block (clamped to the image), so the
			// stripe's block rows plus a one block row apron give the same texels as the full image would.
			m_recon_y0 = stripe_first_row ? ((stripe_first_row - 1) * ld.m_block_height) : 0;
			const uint32_t recon_y1 = basisu::minimum<uint32_t>(ld.m_height, (stripe_end_row + 1) * ld.m_block_height);
			if ((recon_y1 <= m_recon_y0) || (!m_recon.try_alloc(ld.m_width, recon_y1 - m_recon_y0)))
				return false;
			for (uint32_t y = 0; y < m_recon.get_height(); y++)
				memcpy(&m_recon(0, y), &ld.m_prepass_recon(0, m_recon_y0 + y), ld.m_width * sizeof(color_rgba));
			if ((!m_staging.try_alloc(ld.m_block_width * 3, ld.m_block_height * 3)) || (!m_orig_staging.try_alloc(ld.m_block_width * 3, ld.m_block_height * 3)) ||
				(!m_tile.try_alloc(ld.m_block_width + 2, ld.m_block_height + 2)))
				return false;
			m_grid_dct.init(ld.m_block_width, ld.m_block_height);
			m_has_pending = false;
			return true;
		}
	};

	// The selection state for one block
	struct block_ctx
	{
		const xuastc_ldr_level_ctx* m_pCtx = nullptr;
		const level_data* m_pLd = nullptr;
		stripe_state* m_pSt = nullptr;
		uint32_t m_bx = 0, m_by = 0, m_stripe_first_row = 0;
		const basist::astc_ldr_t::prev_block_state* m_pLeft_state = nullptr;
		const basist::astc_ldr_t::prev_block_state* m_pUpper_state = nullptr;
		const astc_helpers::log_astc_block* m_pNeighbor_blk[3] = { }; // coded left / up / diag (nullptr if outside the stripe)
		const basist::astc_ldr_t::prev_block_state* m_pNeighbor_state[3] = { };
		uint32_t m_cur_run_len = 0;
		float m_lambda = 0.0f;
		double m_dweight = 1.0;		// the block's perceptual distortion weight: J = m_dweight * D + m_lambda * R (1 for activity measure 0)
		astc_helpers::decode_mode m_dec_mode = astc_helpers::cDecodeModeSRGB8;
	};

	// ------------------------------------------------------------------------------------------------------------------------
	// Distortion of a decoded candidate block: the deblocked (bw+2)x(bh+2) tile (filter identical to the transcoder's) or the block itself,
	// vs. the original, plus the seam term. Q4 units^2.
	// stop_err: returns early (a partial sum, >= stop_err) once the running error reaches stop_err, checked once per row (the seam term is then skipped;
	// it only adds). The default never stops early, so the result is the full distortion.
	static uint64_t eval_distortion(block_ctx& bc, const color_rgba* pBlock_pixels, uint64_t stop_err = UINT64_MAX)
	{
		const level_data& ld = *bc.m_pLd;
		stripe_state& st = *bc.m_pSt;
		const uint32_t bw = ld.m_block_width, bh = ld.m_block_height;
		const int base_x = (int)(bc.m_bx * bw), base_y = (int)(bc.m_by * bh);
		uint64_t err = 0;
		int16_t s[4];

		if (ld.m_deblock)
		{
			st.m_staging.blit_clamped(st.m_recon, base_x - (int)bw, base_y - (int)bh - (int)st.m_recon_y0, bw * 3, bh * 3, 0, 0);
			st.m_staging.set_block_clipped(pBlock_pixels, bw, bh, bw, bh);
			deblock_block_region((int)bw, (int)bh, st.m_staging, (int)bw, (int)bh, st.m_tile);

			for (int ty = 0; ty < (int)bh + 2; ty++)
			{
				const int y = base_y - 1 + ty;
				if ((y < 0) || (y >= (int)ld.m_height)) continue;
				for (int tx = 0; tx < (int)bw + 2; tx++)
				{
					const int x = base_x - 1 + tx;
					if ((x < 0) || (x >= (int)ld.m_width)) continue;
					ld.m_xf.xform(st.m_tile(tx, ty), s);
					err += ld.m_xf.sq_err(ld.orig(x, y), s, ld.rgb_w(x, y));
				}
				if (err >= stop_err)
					return err;
			}
		}
		else
		{
			for (uint32_t ty = 0; ty < bh; ty++)
			{
				const int y = base_y + (int)ty;
				if (y >= (int)ld.m_height) break;
				for (uint32_t tx = 0; tx < bw; tx++)
				{
					const int x = base_x + (int)tx;
					if (x >= (int)ld.m_width) break;
					ld.m_xf.xform(pBlock_pixels[tx + ty * bw], s);
					err += ld.m_xf.sq_err(ld.orig(x, y), s, ld.rgb_w(x, y));
				}
				if (err >= stop_err)
					return err;
			}
		}

		if (ld.m_t.m_seam_weight > 0.0f)
		{
			// SCD-style cross-block boundary delta mismatch (weighted RGB) of the candidate inside the current reconstruction vs. the original (st.m_orig_staging,
			// set up by select_block()), scaled into units. XUASTC LRDO: applied with and without the deblocking filter: it stops flat / wrong-mean blocks from tiling smooth regions.
			// (Plain ASTC LZ-RDO forces the seam weight to 0 when there is no SCD and no deblocking filter: plain_astc_lz_rdo(), basisu_astc_ldr_lzrdo.inl.)
			// Scale: the mismatch is 2.5 (the cross-block penalty weight) * sum_c w_c * m_c^2 over R,G,B,A (8-bit steps, the encoder's channel weights). With
			// S = w_R + w_G + w_B, a one-step grey mismatch gives 2.5 * S, while one grey step of D costs 16 (Q4 units^2) in spaces 1/2 and 16 * S in space 0 (its
			// weighted SSE isn't divided by S; lambda is multiplied by S instead). So spaces 1/2 divide by S (seam per grey step: 40 * seam_weight, vs. 16 for D)
			// and space 0 doesn't (40 * S * seam_weight vs. 16 * S): the seam has the same strength relative to D and R in every space. The alpha part (w_A * m_A^2) follows the same scaling, so its balance
			// against the alpha distortion (m_alpha_w_q8 / m_alpha_w0_q8) is also the same in every space.
			if (!ld.m_deblock)
			{
				st.m_staging.blit_clamped(st.m_recon, base_x - (int)bw, base_y - (int)bh - (int)st.m_recon_y0, bw * 3, bh * 3, 0, 0);
				st.m_staging.set_block_clipped(pBlock_pixels, bw, bh, bw, bh);
			}
			const uint64_t seam = calc_cross_block_boundary_delta_mismatch(st.m_orig_staging, st.m_staging, bw, bh, 1, 1, bc.m_pCtx->m_enc_cfg.m_cem_enc_params);
			const double seam_div = (ld.m_xf.m_space == 0) ? 1.0 : (double)ld.m_xf.m_space0_scale;
			err += (uint64_t)((double)seam * (double)ld.m_t.m_seam_weight * 16.0 / seam_div);
		}
		return err;
	}

	static bool decode_cand(const block_ctx& bc, const astc_helpers::log_astc_block& blk, color_rgba* pPixels)
	{
		return astc_helpers::decode_block_xuastc_ldr(blk, pPixels, bc.m_pLd->m_block_width, bc.m_pLd->m_block_height, bc.m_dec_mode);
	}

	// ------------------------------------------------------------------------------------------------------------------------
	// Rate: the bits the full arith row coder would spend on this candidate, from the live models (mirrors xuastc_ldr_code_block_rows()).

	// Hybrid and full ZStd profiles (row_coder_refs::m_pHybrid_side): the weight bits as their row coders code them (DCT symbols or DPCM residuals in the
	// side streams, priced with the side stream models; hybrid: the use-DCT flag in the arith section, priced with its live model), with the coders' fixed DCT/DPCM rule
	// (FT-HYBRID-LRDO-RULE-1 [todo: a better or priced hybrid DCT/DPCM rule]): DCT unless DCT is off, or a plane has no DCT symbols, a coefficient magnitude
	// > DCT_MAX_ARITH_COEFF_MAG or more than xuastc_ldr_hybrid_max_dct_coeff_entries() coefficient entries.
	static float hybrid_weight_price(const block_ctx& bc, const encode_block_output& o, bool& use_dct_out)
	{
		const xuastc_ldr_level_ctx& ctx = *bc.m_pCtx;
		const row_coder_refs& r = bc.m_pSt->m_refs;
		const stream_model* pSide = r.m_pHybrid_side;
		const astc_helpers::log_astc_block& blk = o.m_log_blk;
		const uint32_t total_planes = blk.m_dual_plane ? 2 : 1;
		const uint32_t total_weights = blk.m_grid_width * blk.m_grid_height;
		const bool use_dct_enabled = ctx.m_enc_cfg.m_use_dct;

		bool use_dct = use_dct_enabled;
		if (use_dct)
		{
			const uint32_t max_entries = xuastc_ldr_hybrid_max_dct_coeff_entries(blk.m_grid_width, blk.m_grid_height);
			for (uint32_t p = 0; p < total_planes; p++)
			{
				const basist::astc_ldr_t::dct_syms& syms = o.m_packed_dct_plane_data[p];
				if ((!syms.m_coeffs.size()) || (syms.m_max_coeff_mag > (int)basist::astc_ldr_t::DCT_MAX_ARITH_COEFF_MAG) || (syms.m_coeffs.size() > max_entries))
				{
					use_dct = false;
					break;
				}
			}
		}
		use_dct_out = use_dct;

		float bits = 0.0f;
		if ((use_dct_enabled) && (r.m_pUse_dct)) // (full ZStd: no arith flag model, the flag is a mode byte bit, priced by zstd_price_block())
		{
			uint32_t use_dct_model_index = bc.m_pLeft_state ? (bc.m_pLeft_state->m_used_weight_dct ? 1 : 0) : 1;
			if (bc.m_pUpper_state) use_dct_model_index |= bc.m_pUpper_state->m_used_weight_dct ? 2 : 0; else use_dct_model_index |= 2;
			bits += r.m_pUse_dct[use_dct_model_index].get_price(use_dct);
		}

		if (use_dct)
		{
			const stream_model& run_model = pSide[cXUASTC_LDR_HYBRID_SIDE_RUN];
			const stream_model& coeff_model = pSide[cXUASTC_LDR_HYBRID_SIDE_COEFF];
			const stream_model& sign_model = pSide[cXUASTC_LDR_HYBRID_SIDE_SIGN];
			for (uint32_t p = 0; p < total_planes; p++)
			{
				const basist::astc_ldr_t::dct_syms& syms = o.m_packed_dct_plane_data[p];
				const bool mean1 = (syms.m_num_dc_levels == basist::astc_ldr_t::DCT_MEAN_LEVELS1);
				bits += pSide[mean1 ? cXUASTC_LDR_HYBRID_SIDE_MEAN1 : cXUASTC_LDR_HYBRID_SIDE_MEAN0].price(syms.m_dc_sym);
				for (uint32_t i = 0; i < syms.m_coeffs.size(); i++)
				{
					if (syms.m_coeffs[i].m_coeff == INT16_MAX)
						bits += run_model.price(basist::astc_ldr_t::DCT_RUN_LEN_EOB_SYM_INDEX);
					else
					{
						bits += run_model.price(syms.m_coeffs[i].m_num_zeros);
						bits += sign_model.price(syms.m_coeffs[i].m_coeff < 0);
						bits += coeff_model.price(iabs(syms.m_coeffs[i].m_coeff) - 1);
					}
				}
			}
		}
		else
		{
			const int num_weight_levels = astc_helpers::get_ise_levels(blk.m_weight_ise_range);
			const auto& weight_ise_to_rank = astc_helpers::g_dequant_tables.get_weight_tab(blk.m_weight_ise_range).m_ISE_to_rank;
			const stream_model& model = pSide[(num_weight_levels <= 4) ? cXUASTC_LDR_HYBRID_SIDE_WEIGHT2 : (num_weight_levels <= 8) ? cXUASTC_LDR_HYBRID_SIDE_WEIGHT3 :
				(num_weight_levels <= 16) ? cXUASTC_LDR_HYBRID_SIDE_WEIGHT4 : cXUASTC_LDR_HYBRID_SIDE_WEIGHT8];
			for (uint32_t p = 0; p < total_planes; p++)
			{
				int prev_w = num_weight_levels / 2;
				for (uint32_t i = 0; i < total_weights; i++)
				{
					const int w = weight_ise_to_rank[blk.m_weights[p + i * total_planes]];
					bits += model.price(imod(w - prev_w, num_weight_levels));
					prev_w = w;
				}
			}
		}

		return bits;
	}

	// Weight bits, with the coder's DCT-vs-DPCM decision (use_dct_out: the coder would use the weight DCT).
	static float price_weights(const block_ctx& bc, const encode_block_output& o, bool& use_dct_out)
	{
		const xuastc_ldr_level_ctx& ctx = *bc.m_pCtx;
		const row_coder_refs& r = bc.m_pSt->m_refs;
		if (r.m_pHybrid_side)
			return hybrid_weight_price(bc, o, use_dct_out);

		const astc_helpers::log_astc_block& blk = o.m_log_blk;
		const uint32_t total_planes = blk.m_dual_plane ? 2 : 1;
		const uint32_t total_weights = blk.m_grid_width * blk.m_grid_height;
		const int num_weight_levels = astc_helpers::get_ise_levels(blk.m_weight_ise_range);
		const auto& weight_ise_to_rank = astc_helpers::g_dequant_tables.get_weight_tab(blk.m_weight_ise_range).m_ISE_to_rank;
		const bool use_dct_enabled = ctx.m_enc_cfg.m_use_dct;

		uint32_t use_dct_model_index = 0;
		if (use_dct_enabled)
		{
			use_dct_model_index = bc.m_pLeft_state ? (bc.m_pLeft_state->m_used_weight_dct ? 1 : 0) : 1;
			if (bc.m_pUpper_state) use_dct_model_index |= bc.m_pUpper_state->m_used_weight_dct ? 2 : 0; else use_dct_model_index |= 2;
		}

		float dpcm_bits = 0.0f;
		{
			const auto& model = r.m_pRaw_weight_models[blk.m_weight_ise_range - astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE];
			for (uint32_t p = 0; p < total_planes; p++)
			{
				int prev_w = num_weight_levels / 2;
				for (uint32_t i = 0; i < total_weights; i++)
				{
					const int w = weight_ise_to_rank[blk.m_weights[p + i * total_planes]];
					dpcm_bits += model.get_price(imod(w - prev_w, num_weight_levels));
					prev_w = w;
				}
			}
		}

		use_dct_out = false;
		if (!use_dct_enabled)
			return dpcm_bits;

		bool dct_allowed = true;
		for (uint32_t p = 0; p < total_planes; p++)
		{
			const basist::astc_ldr_t::dct_syms& syms = o.m_packed_dct_plane_data[p];
			if ((!syms.m_coeffs.size()) || (syms.m_max_coeff_mag > (int)basist::astc_ldr_t::DCT_MAX_ARITH_COEFF_MAG))
			{
				dct_allowed = false;
				break;
			}
		}

		float dct_bits = 0.0f;
		if (dct_allowed)
		{
			for (uint32_t p = 0; p < total_planes; p++)
			{
				const basist::astc_ldr_t::dct_syms& syms = o.m_packed_dct_plane_data[p];
				dct_bits += r.m_pWeight_mean[(syms.m_num_dc_levels == basist::astc_ldr_t::DCT_MEAN_LEVELS1) ? 1 : 0].get_price(syms.m_dc_sym);
				for (uint32_t i = 0; i < syms.m_coeffs.size(); i++)
				{
					if (syms.m_coeffs[i].m_coeff == INT16_MAX)
						dct_bits += r.m_pDct_run_len->get_price(basist::astc_ldr_t::DCT_RUN_LEN_EOB_SYM_INDEX);
					else
					{
						dct_bits += r.m_pDct_run_len->get_price(syms.m_coeffs[i].m_num_zeros) + 1.0f;
						dct_bits += r.m_pDct_coeff_mag->get_price(iabs(syms.m_coeffs[i].m_coeff) - 1);
					}
				}
			}
		}

		// The coder's DCT-vs-DPCM decision, including its cold-start discount for unprimed models
		float dct_decision_bits = dct_bits;
		const float DCT_WARMUP_DISCOUNT = 0.3f;
		const uint32_t DCT_WARMUP_BLOCKS = 256;
		const uint32_t num_dct_coded_blocks = *r.m_pNum_dct_coded_blocks;
		if ((!ctx.m_primed_models) && (num_dct_coded_blocks < DCT_WARMUP_BLOCKS))
			dct_decision_bits *= 1.0f - DCT_WARMUP_DISCOUNT * (float)(DCT_WARMUP_BLOCKS - num_dct_coded_blocks) / (float)DCT_WARMUP_BLOCKS;

		const float p1 = r.m_pUse_dct[use_dct_model_index].get_price(1), p0 = r.m_pUse_dct[use_dct_model_index].get_price(0);
		if ((dct_allowed) && ((dct_decision_bits + p1) <= (dpcm_bits + p0)))
		{
			use_dct_out = true;
			return dct_bits + p1;
		}
		return dpcm_bits + p0;
	}

	// xuastc_ldr_rdo_tuning::m_exact_endpoint_ref: the endpoint DPCM reference (one of the coder's 32 reuse positions) with the lowest exact model price
	// (reuse index + DPCM residuals). Used by price_endpoints() and by the row coder at RDO levels > 0, so both make the same choice. Returns the reuse
	// index, or -1 if no position can predict the block (exactly when the coder's own search finds none). Ties: the lowest index.
	template<typename VIEW>
	static int exact_endpoint_ref_search(const VIEW& coded_blocks, uint32_t bx, uint32_t by, uint32_t stripe_first_row, uint32_t num_blocks_x, uint32_t num_blocks_y,
		const astc_helpers::log_astc_block& blk, uint32_t num_parts, const bool* pEndpoints_use_bc,
		const basist::arith::arith_data_model& reuse_model, const basist::arith::arith_data_model& dpcm_model)
	{
		const uint32_t cur_actual_cem = blk.m_color_endpoint_modes[0];
		const uint32_t total_endpoint_vals = astc_helpers::get_num_cem_values(cur_actual_cem);
		const int num_endpoint_levels = astc_helpers::get_ise_levels(blk.m_endpoint_ise_range);
		const auto& endpoint_ise_to_rank = astc_helpers::g_dequant_tables.get_endpoint_tab(blk.m_endpoint_ise_range).m_ISE_to_rank;
		int best = -1;
		float best_bits = BIG_FLOAT_VAL;
		for (uint32_t reuse_index = 0; reuse_index < basist::astc_6x6_hdr::NUM_REUSE_XY_DELTAS; reuse_index++)
		{
			const int rx = (int)bx + basist::astc_6x6_hdr::g_reuse_xy_deltas[reuse_index].m_x;
			const int ry = (int)by + basist::astc_6x6_hdr::g_reuse_xy_deltas[reuse_index].m_y;
			if ((rx < 0) || (ry < (int)stripe_first_row) || (rx >= (int)num_blocks_x) || (ry >= (int)num_blocks_y))
				continue;
			const astc_helpers::log_astc_block* pTrial = &coded_blocks(rx, ry);
			if (pTrial->m_solid_color_flag_ldr)
				continue;
			uint8_t pred[astc_helpers::MAX_PARTITIONS][astc_helpers::MAX_CEM_ENDPOINT_VALS] = { };
			uint32_t p;
			for (p = 0; p < num_parts; p++)
			{
				bool bc_clamped = false, try_direct = false;
				if (!basist::astc_ldr_t::convert_endpoints_across_cems(pTrial->m_color_endpoint_modes[0], pTrial->m_endpoint_ise_range, pTrial->m_endpoints,
					cur_actual_cem, blk.m_endpoint_ise_range, pred[p], false, pEndpoints_use_bc[p], false, bc_clamped, try_direct))
					break;
			}
			if (p < num_parts)
				continue;
			float bits = reuse_model.get_price(reuse_index);
			for (p = 0; p < num_parts; p++)
				for (uint32_t v = 0; v < total_endpoint_vals; v++)
					bits += dpcm_model.get_price(imod(endpoint_ise_to_rank[blk.m_endpoints[p * total_endpoint_vals + v]] - endpoint_ise_to_rank[pred[p][v]], num_endpoint_levels));
			if (bits < best_bits)
			{
				best_bits = bits;
				best = (int)reuse_index;
			}
		}
		return best;
	}

#if BASISD_SUPPORT_KTX2_ZSTD
	// Full ZStd profile (row_coder_refs::m_pZstd): price_endpoints() and price_block() for xuastc_ldr_code_zstd_rows(), see basisu_astc_ldr_lrdo_zstd.inl
	static float zstd_price_endpoints(const block_ctx& bc, const astc_helpers::log_astc_block& blk, const basist::astc_ldr_t::trial_mode& tm,
		uint8_t (*pPred_out)[astc_helpers::MAX_CEM_ENDPOINT_VALS], bool* pHave_pred);
	static float zstd_price_block(const block_ctx& bc, const encode_block_output& o, bool* pUse_dct, float* pWeight_bits);
#endif

	// pPred_out (optional): receives the predicted endpoints when the coder would DPCM-code them (*pHave_pred = true)
	static float price_endpoints(const block_ctx& bc, const astc_helpers::log_astc_block& blk, const basist::astc_ldr_t::trial_mode& tm,
		uint8_t (*pPred_out)[astc_helpers::MAX_CEM_ENDPOINT_VALS] = nullptr, bool* pHave_pred = nullptr)
	{
		if (pHave_pred)
			*pHave_pred = false;
#if BASISD_SUPPORT_KTX2_ZSTD
		if (bc.m_pSt->m_refs.m_pZstd)
			return zstd_price_endpoints(bc, blk, tm, pPred_out, pHave_pred);
#endif
		const xuastc_ldr_level_ctx& ctx = *bc.m_pCtx;
		const row_coder_refs& r = bc.m_pSt->m_refs;
		const uint32_t cur_actual_cem = blk.m_color_endpoint_modes[0];
		const uint32_t total_endpoint_vals = astc_helpers::get_num_cem_values(cur_actual_cem);
		const int num_endpoint_levels = astc_helpers::get_ise_levels(blk.m_endpoint_ise_range);
		const auto& endpoint_ise_to_rank = astc_helpers::g_dequant_tables.get_endpoint_tab(blk.m_endpoint_ise_range).m_ISE_to_rank;
		const const_stripe_rows_view<astc_helpers::log_astc_block> coded_blocks = { ctx.m_coded_blocks, bc.m_stripe_first_row, UINT32_MAX };

		uint32_t bc_model_index = bc.m_pLeft_state ? (bc.m_pLeft_state->m_first_endpoint_uses_bc ? 1 : 0) : 1;
		if (bc.m_pUpper_state) bc_model_index |= bc.m_pUpper_state->m_first_endpoint_uses_bc ? 2 : 0; else bc_model_index |= 2;

		bool endpoints_use_bc[astc_helpers::MAX_PARTITIONS] = { false };
		const bool supports_bc = astc_helpers::cem_supports_bc(cur_actual_cem);
		if (supports_bc)
			for (uint32_t p = 0; p < tm.m_num_parts; p++)
				endpoints_use_bc[p] = astc_helpers::used_blue_contraction(cur_actual_cem, blk.m_endpoints + p * total_endpoint_vals, blk.m_endpoint_ise_range);

		// Reference selection, exactly as the coder does it (Gaussian entropy estimate + reuse index price); with m_exact_endpoint_ref the exact search
		// below replaces it (both find a reference exactly when one exists)
		int best_rx = -1, best_ry = -1;
		uint32_t best_reuse_index = 0;
		if (!bc.m_pLd->m_t.m_exact_endpoint_ref)
		{
			float best_trial_bits = BIG_FLOAT_VAL;
			for (uint32_t reuse_index = 0; reuse_index < basist::astc_6x6_hdr::NUM_REUSE_XY_DELTAS; reuse_index++)
			{
				const int rx = (int)bc.m_bx + basist::astc_6x6_hdr::g_reuse_xy_deltas[reuse_index].m_x;
				const int ry = (int)bc.m_by + basist::astc_6x6_hdr::g_reuse_xy_deltas[reuse_index].m_y;
				if ((rx < 0) || (ry < (int)bc.m_stripe_first_row) || (rx >= (int)ctx.m_num_blocks_x) || (ry >= (int)ctx.m_num_blocks_y))
					continue;
				const astc_helpers::log_astc_block* pTrial = &coded_blocks(rx, ry);
				if (pTrial->m_solid_color_flag_ldr)
					continue;
				uint8_t pred[astc_helpers::MAX_PARTITIONS][astc_helpers::MAX_CEM_ENDPOINT_VALS] = { };
				uint32_t p;
				for (p = 0; p < tm.m_num_parts; p++)
				{
					bool bc_clamped = false, try_direct = false;
					if (!basist::astc_ldr_t::convert_endpoints_across_cems(pTrial->m_color_endpoint_modes[0], pTrial->m_endpoint_ise_range, pTrial->m_endpoints,
						cur_actual_cem, blk.m_endpoint_ise_range, pred[p], false, endpoints_use_bc[p], false, bc_clamped, try_direct))
						break;
				}
				if (p < tm.m_num_parts)
					continue;
				int64_t delta2 = 0;
				for (p = 0; p < tm.m_num_parts; p++)
					for (uint32_t v = 0; v < total_endpoint_vals; v++)
					{
						const int d = endpoint_ise_to_rank[blk.m_endpoints[p * total_endpoint_vals + v]] - endpoint_ise_to_rank[pred[p][v]];
						delta2 += d * d;
					}
				const float N = (float)(total_endpoint_vals * tm.m_num_parts);
				const float mse = (float)delta2 / N;
				float bits_per_sym = 0.5f * basisu::det_log2f(basisu::maximum(mse, 1e-9f)) + 2.0470956f;
				bits_per_sym = clamp(bits_per_sym, 0.05f, 8.0f);
				const float total_est_bits = bits_per_sym * N + r.m_pEndpoint_reuse_delta->get_price(reuse_index);
				if (total_est_bits < best_trial_bits)
				{
					best_trial_bits = total_est_bits;
					best_rx = rx; best_ry = ry; best_reuse_index = reuse_index;
					if (!delta2)
						break;
				}
			}
		}

		if (bc.m_pLd->m_t.m_exact_endpoint_ref)
		{
			const int ri = exact_endpoint_ref_search(coded_blocks, bc.m_bx, bc.m_by, bc.m_stripe_first_row, ctx.m_num_blocks_x, ctx.m_num_blocks_y, blk, tm.m_num_parts, endpoints_use_bc,
				*r.m_pEndpoint_reuse_delta, r.m_pDpcm_endpoint_models[blk.m_endpoint_ise_range - astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE]);
			if (ri >= 0)
			{
				best_reuse_index = (uint32_t)ri;
				best_rx = (int)bc.m_bx + basist::astc_6x6_hdr::g_reuse_xy_deltas[ri].m_x;
				best_ry = (int)bc.m_by + basist::astc_6x6_hdr::g_reuse_xy_deltas[ri].m_y;
			}
		}

		float bits = 0.0f;
		if (best_rx >= 0)
		{
			const astc_helpers::log_astc_block* pPred = &coded_blocks(best_rx, best_ry);
			uint8_t pred[astc_helpers::MAX_PARTITIONS][astc_helpers::MAX_CEM_ENDPOINT_VALS] = { };
			bool ok = true;
			for (uint32_t p = 0; p < tm.m_num_parts; p++)
			{
				bool bc_clamped = false, try_direct = false;
				if (!basist::astc_ldr_t::convert_endpoints_across_cems(pPred->m_color_endpoint_modes[0], pPred->m_endpoint_ise_range, pPred->m_endpoints,
					cur_actual_cem, blk.m_endpoint_ise_range, pred[p], false, endpoints_use_bc[p], false, bc_clamped, try_direct))
				{
					ok = false;
					break;
				}
			}
			if (ok)
			{
				if (pPred_out)
				{
					memcpy(pPred_out, pred, sizeof(pred));
					*pHave_pred = true;
				}
				bits += r.m_pUse_dpcm_endpoints->get_price(1);
				bits += r.m_pEndpoint_reuse_delta->get_price(best_reuse_index);
				if (supports_bc)
					for (uint32_t p = 0; p < tm.m_num_parts; p++)
						bits += r.m_pEndpoints_use_bc[bc_model_index].get_price(endpoints_use_bc[p]);
				const auto& dpcm_model = r.m_pDpcm_endpoint_models[blk.m_endpoint_ise_range - astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE];
				for (uint32_t p = 0; p < tm.m_num_parts; p++)
					for (uint32_t v = 0; v < total_endpoint_vals; v++)
						bits += dpcm_model.get_price(imod(endpoint_ise_to_rank[blk.m_endpoints[p * total_endpoint_vals + v]] - endpoint_ise_to_rank[pred[p][v]], num_endpoint_levels));
				return bits;
			}
		}

		bits += r.m_pUse_dpcm_endpoints->get_price(0);
		const auto& raw_model = r.m_pRaw_endpoint_models[blk.m_endpoint_ise_range - astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE];
		for (uint32_t p = 0; p < tm.m_num_parts; p++)
			for (uint32_t v = 0; v < total_endpoint_vals; v++)
				bits += raw_model.get_price(blk.m_endpoints[p * total_endpoint_vals + v]);
		return bits;
	}

	// Total price of a candidate (mode + config + partition + endpoints + weights), as the coder would code it after the already coded neighbours.
	static float price_block(const block_ctx& bc, const encode_block_output& o, bool* pUse_dct = nullptr, float* pWeight_bits = nullptr)
	{
		const xuastc_ldr_level_ctx& ctx = *bc.m_pCtx;
		const row_coder_refs& r = bc.m_pSt->m_refs;
		const astc_helpers::log_astc_block& blk = o.m_log_blk;

#if BASISD_SUPPORT_KTX2_ZSTD
		if (r.m_pZstd)
			return zstd_price_block(bc, o, pUse_dct, pWeight_bits);
#endif

		if (pUse_dct) *pUse_dct = false;
		if (pWeight_bits) *pWeight_bits = 0.0f;

		// RUN (identical to the left block, or to the upper block in the first column)
		{
			const astc_helpers::log_astc_block* pPrev = bc.m_bx ? bc.m_pNeighbor_blk[0] : bc.m_pNeighbor_blk[1];
			if (pPrev && compare_log_blocks_for_equality(blk, *pPrev))
			{
				if (bc.m_cur_run_len)
					return 0.5f; // extending a run: the gamma code grows by < 1 bit on average
				return r.m_pMode_model->get_price((uint32_t)basist::astc_ldr_t::xuastc_mode::cMODE_RUN) + 1.0f; // new run: mode + gamma(1)
			}
		}

		if (o.m_trial_mode_index < 0)
		{
			// solid
			float bits = r.m_pMode_model->get_price((uint32_t)basist::astc_ldr_t::xuastc_mode::cMODE_SOLID);
			const uint32_t num_comps = ctx.m_has_alpha ? 4 : 3;
			uint32_t prev_solid_color[4] = { 0 };
			const astc_helpers::log_astc_block* pPrev = bc.m_bx ? bc.m_pNeighbor_blk[0] : bc.m_pNeighbor_blk[1];
			if (pPrev)
			{
				if (pPrev->m_solid_color_flag_ldr)
					for (uint32_t i = 0; i < 4; i++) prev_solid_color[i] = pPrev->m_solid_color[i] >> 8;
				else
				{
					color_rgba l, h;
					decode_endpoints(pPrev->m_color_endpoint_modes[0], pPrev->m_endpoints, pPrev->m_endpoint_ise_range, l, h);
					for (uint32_t i = 0; i < 4; i++) prev_solid_color[i] = (l[i] + h[i] + 1) >> 1;
				}
			}
			for (uint32_t i = 0; i < num_comps; i++)
				bits += r.m_pSolid_dpcm[i].get_price(((blk.m_solid_color[i] >> 8) - prev_solid_color[i]) & 0xFF);
			return bits;
		}

		// Full config + endpoint reuse from an immediate neighbour
		for (uint32_t i = 0; i < basist::astc_ldr_t::cMaxConfigReuseNeighbors; i++)
		{
			if (bc.m_pNeighbor_blk[i] && !bc.m_pNeighbor_blk[i]->m_solid_color_flag_ldr && compare_log_block_configs_and_endpoints(blk, *bc.m_pNeighbor_blk[i]))
			{
				bool use_dct = false;
				const float wbits = price_weights(bc, o, use_dct);
				if (pUse_dct) *pUse_dct = use_dct;
				if (pWeight_bits) *pWeight_bits = wbits;
				return r.m_pMode_model->get_price((uint32_t)basist::astc_ldr_t::xuastc_mode::cMODE_REUSE_CFG_ENDPOINTS_LEFT + i) + wbits;
			}
		}

		float bits = r.m_pMode_model->get_price((uint32_t)basist::astc_ldr_t::xuastc_mode::cMODE_RAW);
		const basist::astc_ldr_t::trial_mode& tm = ctx.m_enc_out.m_encoder_trial_modes[o.m_trial_mode_index];

		int neighbor_cfg_match_index = -1;
		for (uint32_t i = 0; i < basist::astc_ldr_t::cMaxConfigReuseNeighbors; i++)
		{
			const basist::astc_ldr_t::prev_block_state* pS = bc.m_pNeighbor_state[i];
			if (!pS || !bc.m_pNeighbor_blk[i]) continue;
			if (pS->m_tm_index != o.m_trial_mode_index) continue;
			if (bc.m_pNeighbor_blk[i]->m_color_endpoint_modes[0] != blk.m_color_endpoint_modes[0]) continue;
			if (bc.m_pNeighbor_blk[i]->m_partition_id != blk.m_partition_id) continue;
			neighbor_cfg_match_index = i;
			break;
		}

		uint32_t reuse_full_cfg_model_index = bc.m_pLeft_state ? (bc.m_pLeft_state->m_reused_full_cfg ? 1 : 0) : 1;
		if (bc.m_pUpper_state) reuse_full_cfg_model_index |= bc.m_pUpper_state->m_reused_full_cfg ? 2 : 0; else reuse_full_cfg_model_index |= 2;

		if (neighbor_cfg_match_index >= 0)
		{
			bits += r.m_pConfig_reuse[reuse_full_cfg_model_index].get_price(neighbor_cfg_match_index);
		}
		else
		{
			bits += r.m_pConfig_reuse[reuse_full_cfg_model_index].get_price(basist::astc_ldr_t::cMaxConfigReuseNeighbors);

			uint32_t cem_index, subset_index, ccs_index, grid_size, grid_aniso;
			const uint_vec& submodes = separate_tm_index(ctx.m_block_width, ctx.m_block_height, ctx.m_enc_out.m_grouped_encoder_trial_modes, tm, cem_index, subset_index, ccs_index, grid_size, grid_aniso);
			uint32_t submode_index;
			for (submode_index = 0; submode_index < submodes.size(); submode_index++)
				if (submodes[submode_index] == (uint32_t)o.m_trial_mode_index)
					break;

			const basist::astc_ldr_t::prev_block_state* pPred = bc.m_pLeft_state ? bc.m_pLeft_state : bc.m_pUpper_state;
			uint32_t prev_cem_index = astc_helpers::CEM_LDR_RGB_DIRECT, prev_subset_index = 0, prev_ccs_index = 0, prev_grid_size = 0, prev_grid_aniso = 0;
			if (pPred)
			{
				prev_cem_index = pPred->m_base_cem_index; prev_subset_index = pPred->m_subset_index; prev_ccs_index = pPred->m_ccs_index;
				prev_grid_size = pPred->m_grid_size; prev_grid_aniso = pPred->m_grid_aniso;
			}
			bits += r.m_pCem_index[basist::astc_ldr_t::cem_to_ldrcem_index(prev_cem_index)].get_price(cem_index);
			bits += r.m_pSubset_index[prev_subset_index].get_price(subset_index);
			bits += r.m_pCcs_index[prev_ccs_index].get_price(ccs_index);
			bits += r.m_pGrid_size[prev_grid_size].get_price(grid_size);
			bits += r.m_pGrid_aniso[prev_grid_aniso].get_price(grid_aniso);
			if (submodes.size() > 1)
			{
				const basist::arith::arith_data_model& sm = r.m_pSubmode_models[cem_index][subset_index][ccs_index][grid_size][grid_aniso];
				if (sm.get_num_data_syms() && (submode_index < submodes.size()))
					bits += sm.get_price(submode_index);
				else
					bits += basisu::det_log2f((float)submodes.size()); // the coder initialises this model lazily on first use: before that, price a flat model (approximation)
			}
			if ((tm.m_cem == astc_helpers::CEM_LDR_RGB_DIRECT) || (tm.m_cem == astc_helpers::CEM_LDR_RGBA_DIRECT))
			{
				const bool is_base_ofs = (blk.m_color_endpoint_modes[0] == astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET) || (blk.m_color_endpoint_modes[0] == astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET);
				bits += r.m_pIs_base_ofs->get_price(is_base_ofs);
			}
			if (tm.m_num_parts > 1)
			{
				const astc_ldr::partitions_data* pPart_data = (tm.m_num_parts == 2) ? &ctx.m_enc_out.m_part_data_p2 : &ctx.m_enc_out.m_part_data_p3;
				const uint32_t unique_pat_index = pPart_data->m_part_seed_to_unique_index[blk.m_partition_id];
				const uint32_t total_unique_indices = pPart_data->m_total_unique_patterns;
				uint32_t use_part_model_index = bc.m_pLeft_state ? (bc.m_pLeft_state->m_used_part_hash ? 1 : 0) : 1;
				if (bc.m_pUpper_state) use_part_model_index |= bc.m_pUpper_state->m_used_part_hash ? 2 : 0; else use_part_model_index |= 2;
				const int* pPart_hash = (tm.m_num_parts == 2) ? r.m_pPart2_hash : r.m_pPart3_hash;
				const uint32_t h = basist::astc_ldr_t::part_hash_index(unique_pat_index);
				if (pPart_hash[h] != (int)unique_pat_index)
				{
					bits += r.m_pUse_part_hash[use_part_model_index].get_price(0);
					// truncated binary code length
					const uint32_t k = floor_log2i(total_unique_indices);
					const uint32_t u = (1u << (k + 1)) - total_unique_indices;
					bits += (float)((unique_pat_index < u) ? k : (k + 1));
				}
				else
				{
					bits += r.m_pUse_part_hash[use_part_model_index].get_price(1);
					bits += ((tm.m_num_parts == 2) ? r.m_pPart2_hash_index : r.m_pPart3_hash_index)->get_price(h);
				}
			}
		}

		bits += price_endpoints(bc, blk, tm);

		bool use_dct = false;
		const float wbits = price_weights(bc, o, use_dct);
		if (pUse_dct) *pUse_dct = use_dct;
		if (pWeight_bits) *pWeight_bits = wbits;
		return bits + wbits;
	}

	// ------------------------------------------------------------------------------------------------------------------------
	// Candidate construction helpers

	static const astc_ldr::partition_pattern_vec* get_pat(const block_ctx& bc, const astc_helpers::log_astc_block& blk)
	{
		if (blk.m_num_partitions <= 1)
			return nullptr;
		const astc_ldr::partitions_data* pPart_data = (blk.m_num_partitions == 2) ? &bc.m_pCtx->m_enc_out.m_part_data_p2 : &bc.m_pCtx->m_enc_out.m_part_data_p3;
		const uint32_t part_unique_index = pPart_data->m_part_seed_to_unique_index[blk.m_partition_id];
		return &pPart_data->m_partition_pats[part_unique_index];
	}

	// Finishes a candidate from a logical block: weight DCT (if enabled; the decoded weights replace the fitted ones, as the encoders do), SSE.
	static bool finish_cand(block_ctx& bc, const astc_ldr::pixel_stats_t& pixel_stats, encode_block_output& o)
	{
		const xuastc_ldr_level_ctx& ctx = *bc.m_pCtx;
		o.m_blur_id = (uint16_t)BLUR_ID_EXP;
		if (o.m_trial_mode_index < 0)
		{
			o.m_sse = eval_error(ctx.m_block_width, ctx.m_block_height, o.m_log_blk, pixel_stats, ctx.m_enc_cfg.m_cem_enc_params);
			return true;
		}
		if (ctx.m_enc_cfg.m_use_dct)
		{
			if (!apply_weight_grid_dct(ctx.m_block_width, ctx.m_block_height, bc.m_pSt->m_grid_dct, o, pixel_stats, true, ctx.m_enc_cfg, nullptr, nullptr, false))
				return false;
		}
		else
			o.m_sse = eval_error(ctx.m_block_width, ctx.m_block_height, o.m_log_blk, pixel_stats, ctx.m_enc_cfg.m_cem_enc_params);
		return true;
	}

	// Polishes the weights of a block whose config+endpoints are fixed (weights start from zero)
	static bool refit_weights(block_ctx& bc, const astc_ldr::pixel_stats_t& pixel_stats, astc_helpers::log_astc_block& blk)
	{
		const xuastc_ldr_level_ctx& ctx = *bc.m_pCtx;
		clear_obj(blk.m_weights);
		bool improved = false;
		return polish_block_weights(ctx.m_block_width, ctx.m_block_height, pixel_stats, blk, ctx.m_enc_cfg.m_cem_enc_params, get_pat(bc, blk), improved,
			ctx.m_enc_cfg.m_gradient_descent_flag, ctx.m_enc_cfg.m_polish_weights_flag, ctx.m_enc_cfg.m_qcd_enabled_flag);
	}

	// Re-encodes this block with a neighbour's full config (tm, CEM, partition) and new endpoints+weights (as the basisu encoder's 3rd superpass does)
	static bool refit_config(block_ctx& bc, const astc_ldr::pixel_stats_t& pixel_stats, const astc_helpers::log_astc_block& nb, astc_helpers::log_astc_block& out)
	{
		const xuastc_ldr_level_ctx& ctx = *bc.m_pCtx;
		const auto& enc_cfg = ctx.m_enc_cfg;
		out.clear();
		if (nb.m_num_partitions > 1)
		{
			return encode_trial_subsets(ctx.m_block_width, ctx.m_block_height, pixel_stats, nb.m_color_endpoint_modes[0], nb.m_num_partitions, nb.m_partition_id, get_pat(bc, nb),
				nb.m_endpoint_ise_range, nb.m_weight_ise_range, nb.m_grid_width, nb.m_grid_height, enc_cfg.m_encode_trial_subsets_early_out_thresh, out, enc_cfg.m_cem_enc_params,
				false, enc_cfg.m_gradient_descent_flag, enc_cfg.m_polish_weights_flag, enc_cfg.m_qcd_enabled_flag, enc_cfg.m_use_blue_contraction);
		}
		return encode_trial(ctx.m_block_width, ctx.m_block_height, pixel_stats, nb.m_color_endpoint_modes[0], nb.m_dual_plane, nb.m_dual_plane ? nb.m_color_component_selector : -1,
			nb.m_endpoint_ise_range, nb.m_weight_ise_range, nb.m_grid_width, nb.m_grid_height, enc_cfg.m_encode_trial_early_out_thresh, out, enc_cfg.m_cem_enc_params,
			enc_cfg.m_gradient_descent_flag, enc_cfg.m_polish_weights_flag, enc_cfg.m_qcd_enabled_flag, enc_cfg.m_use_blue_contraction);
	}

	// Evaluates a candidate: decode, distortion, price, J
	// pDup_of: an already evaluated candidate with an identical ASTC block (or nullptr). The distortion is a function of the block alone, so it's copied
	// instead of decoding/filtering again; the price is still computed (identical blocks may carry different DCT symbol sets or trial mode indices).
	static bool eval_cand(block_ctx& bc, cand& c, const cand* pDup_of = nullptr)
	{
		if (pDup_of)
		{
			c.m_dist = pDup_of->m_dist;
		}
		else
		{
			color_rgba pixels[astc_helpers::MAX_BLOCK_PIXELS];
			if (!decode_cand(bc, c.m_out.m_log_blk, pixels))
				return false;
			c.m_dist = eval_distortion(bc, pixels);
		}
		c.m_bits = price_block(bc, c.m_out);
		c.m_j = bc.m_dweight * (double)c.m_dist + (double)bc.m_lambda * (double)c.m_bits;
		const astc_helpers::log_astc_block* pPrev = bc.m_bx ? bc.m_pNeighbor_blk[0] : bc.m_pNeighbor_blk[1];
		c.m_run = pPrev && compare_log_blocks_for_equality(c.m_out.m_log_blk, *pPrev);
		return true;
	}

	// ------------------------------------------------------------------------------------------------------------------------
	// Greedy RD quantisation of a candidate's weight DCT coefficients (per plane): trailing-coefficient truncation and magnitude steps toward
	// zero, each accepted when it lowers J = D + lambda * R (R from the live DCT models). The decoder is unchanged: it just sees fewer/smaller
	// coefficients at the same Q. Returns true if the candidate changed.
	static bool rdoq_cand(block_ctx& bc, const astc_ldr::pixel_stats_t& pixel_stats, cand& c, uint32_t& num_coeff_changes)
	{
		const xuastc_ldr_level_ctx& ctx = *bc.m_pCtx;
		num_coeff_changes = 0;
		if ((c.m_out.m_trial_mode_index < 0) || (!ctx.m_enc_cfg.m_use_dct))
			return false;

		bool use_dct = false;
		float wbits = 0.0f;
		float base_bits = price_block(bc, c.m_out, &use_dct, &wbits);
		if (!use_dct)
			return false; // the coder would use DPCM for this block: RDOQ of the DCT symbols can't change anything

		astc_helpers::log_astc_block& blk = c.m_out.m_log_blk;
		const uint32_t num_planes = blk.m_dual_plane ? 2 : 1;
		const uint32_t total_grid = blk.m_grid_width * blk.m_grid_height;
		if ((total_grid < 1) || (total_grid > astc_helpers::MAX_GRID_WEIGHTS))
			return false;
		const float q = ctx.m_enc_cfg.m_base_q;
		bool changed_any = false;

		double cur_j = bc.m_dweight * (double)c.m_dist + (double)bc.m_lambda * (double)base_bits;
		const float non_weight_bits = base_bits - wbits;

		for (uint32_t plane = 0; plane < num_planes; plane++)
		{
			basist::astc_ldr_t::dct_syms& syms = c.m_out.m_packed_dct_plane_data[plane];

			// dense zig-zag coefficient array
			int dense[astc_helpers::MAX_GRID_WEIGHTS];
			memset(dense, 0, sizeof(dense));
			{
				uint32_t zig = 1;
				for (uint32_t i = 0; i < syms.m_coeffs.size(); i++)
				{
					if (syms.m_coeffs[i].m_coeff == INT16_MAX) break;
					zig += syms.m_coeffs[i].m_num_zeros;
					if (zig >= total_grid) break;
					dense[zig] = syms.m_coeffs[i].m_coeff;
					zig++;
				}
			}

			auto repack = [&](basist::astc_ldr_t::dct_syms& s)
			{
				s.m_coeffs.resize(0);
				s.m_max_coeff_mag = 0;
				s.m_max_zigzag_index = 0;
				int zeros = 0;
				for (uint32_t i = 1; i < total_grid; i++)
				{
					if (!dense[i]) { zeros++; continue; }
					basist::astc_ldr_t::dct_syms::coeff cf;
					cf.m_num_zeros = (uint16_t)zeros;
					cf.m_coeff = (int16_t)dense[i];
					s.m_coeffs.push_back(cf);
					s.m_max_coeff_mag = basisu::maximum(s.m_max_coeff_mag, iabs(dense[i]));
					s.m_max_zigzag_index = basisu::maximum<uint32_t>(s.m_max_zigzag_index, i);
					zeros = 0;
				}
				if (zeros)
				{
					basist::astc_ldr_t::dct_syms::coeff cf;
					cf.m_num_zeros = (uint16_t)zeros;
					cf.m_coeff = INT16_MAX;
					s.m_coeffs.push_back(cf);
				}
			};

			// Try one modification: returns true if accepted (state updated)
			auto try_mod = [&](uint32_t idx, int new_val) -> bool
			{
				const int old_val = dense[idx];
				dense[idx] = new_val;
				basist::astc_ldr_t::dct_syms trial_syms(syms);
				repack(trial_syms);

				astc_helpers::log_astc_block trial_blk(blk);
				if (!bc.m_pSt->m_grid_dct.decode_block_weights(q, plane, trial_blk, bc.m_pSt->m_dct_work, trial_syms))
				{
					dense[idx] = old_val;
					return false;
				}
				encode_block_output trial_out;
				trial_out.clear();
				trial_out.m_trial_mode_index = c.m_out.m_trial_mode_index;
				trial_out.m_blur_id = c.m_out.m_blur_id;
				trial_out.m_log_blk = trial_blk;
				trial_out.m_packed_dct_plane_data[plane] = trial_syms;
				if (num_planes > 1)
					trial_out.m_packed_dct_plane_data[plane ^ 1] = c.m_out.m_packed_dct_plane_data[plane ^ 1];

				color_rgba pixels[astc_helpers::MAX_BLOCK_PIXELS];
				if (!decode_cand(bc, trial_blk, pixels))
				{
					dense[idx] = old_val;
					return false;
				}
				const uint64_t d = eval_distortion(bc, pixels);
				bool t_use_dct = false;
				const float t_wbits = price_weights(bc, trial_out, t_use_dct);
				const double j = bc.m_dweight * (double)d + (double)bc.m_lambda * (double)(non_weight_bits + t_wbits);
				if (j < cur_j)
				{
					cur_j = j;
					syms = trial_syms;
					memcpy(blk.m_weights, trial_blk.m_weights, sizeof(blk.m_weights));
					c.m_dist = d;
					c.m_bits = non_weight_bits + t_wbits;
					num_coeff_changes++;
					return true;
				}
				dense[idx] = old_val;
				return false;
			};

			for (uint32_t pass = 0; pass < 3; pass++)
			{
				bool changed = false;

				// 1. trailing truncation: drop the last nonzero coefficient(s) (EOB moves earlier)
				for (;;)
				{
					int last = -1;
					for (int i = (int)total_grid - 1; i >= 1; i--)
						if (dense[i]) { last = i; break; }
					if (last < 0) break;
					if (!try_mod((uint32_t)last, 0)) break;
					changed = true;
				}

				// 2. magnitude steps toward zero, high frequencies first
				for (int i = (int)total_grid - 1; i >= 1; i--)
				{
					const int v = dense[i];
					if (!v) continue;
					const int nv = (v > 0) ? (v - 1) : (v + 1);
					if (try_mod((uint32_t)i, nv))
					{
						changed = true;
						// keep going toward zero while it pays. Explicit step bound: |dense[i]| <= DCT_MAX_ARITH_COEFF_MAG on entry (the DCT gate)
						// and each accepted step lowers it by exactly 1, so this bound never binds today; it keeps the walk bounded if that changes.
						for (uint32_t walk_step = 0; (walk_step < basist::astc_ldr_t::DCT_MAX_ARITH_COEFF_MAG) && dense[i] && try_mod((uint32_t)i, (dense[i] > 0) ? (dense[i] - 1) : (dense[i] + 1)); walk_step++) {}
					}
				}

				if (!changed) break;
				changed_any = true;
			}

			// xuastc_ldr_rdo_tuning::m_dc_rdoq: DC (mean) symbol steps of +-1, kept while J drops
			if (bc.m_pLd->m_t.m_dc_rdoq)
			{
				for (int dir = -1; dir <= 1; dir += 2)
				{
					for ( ; ; )
					{
						const int nd = (int)syms.m_dc_sym + dir;
						if ((nd < 0) || (nd >= (int)syms.m_num_dc_levels))
							break;
						const auto old_dc = syms.m_dc_sym;
						syms.m_dc_sym = (decltype(syms.m_dc_sym))nd;
						if (!try_mod(0, 0))
						{
							syms.m_dc_sym = old_dc;
							break;
						}
						changed_any = true;
					}
				}
			}
		}

		if (changed_any)
		{
			c.m_out.m_sse = eval_error(ctx.m_block_width, ctx.m_block_height, blk, pixel_stats, ctx.m_enc_cfg.m_cem_enc_params);
			// re-evaluate fully (the DPCM/DCT decision could flip)
			c.m_bits = price_block(bc, c.m_out);
			c.m_j = bc.m_dweight * (double)c.m_dist + (double)bc.m_lambda * (double)c.m_bits;
			c.m_kind = 5;
		}
		return changed_any;
	}

	// ------------------------------------------------------------------------------------------------------------------------
	static bool rd_dpcm_weights(block_ctx& bc, const astc_ldr::pixel_stats_t& pixel_stats, cand& c);

	// Endpoint RD "snapping" (xuastc_ldr_rdo_tuning::m_endpoint_snap): greedy one-rank steps of each endpoint value toward the coder's DPCM prediction,
	// each accepted while it lowers J (exact re-price: the DPCM reference, the BC flags and REUSE / RUN detection all follow the new endpoints). The weight
	// DCT symbols stay; the weights are re-decoded from them after every step because the DCT's dequantisation depends on the endpoint span
	// (grid_weight_dct::get_max_span_len()), exactly as the decoder will. With m_snap_dpcm, a candidate the coder would DPCM-code keeps its weights exactly
	// instead (its symbols are dropped). Returns true if the candidate changed.
	static bool snap_endpoints(block_ctx& bc, const astc_ldr::pixel_stats_t& pixel_stats, cand& c)
	{
		const xuastc_ldr_level_ctx& ctx = *bc.m_pCtx;
		if ((c.m_out.m_trial_mode_index < 0) || c.m_run || c.m_out.m_log_blk.m_solid_color_flag_ldr)
			return false;
		astc_helpers::log_astc_block& blk = c.m_out.m_log_blk;
		for (uint32_t i = 0; i < basist::astc_ldr_t::cMaxConfigReuseNeighbors; i++)
			if (bc.m_pNeighbor_blk[i] && !bc.m_pNeighbor_blk[i]->m_solid_color_flag_ldr && compare_log_block_configs_and_endpoints(blk, *bc.m_pNeighbor_blk[i]))
				return false; // coded as a REUSE: no endpoint bits to save

		const basist::astc_ldr_t::trial_mode& tm = ctx.m_enc_out.m_encoder_trial_modes[c.m_out.m_trial_mode_index];
		const uint32_t total_endpoint_vals = astc_helpers::get_num_cem_values(blk.m_color_endpoint_modes[0]);
		const auto& endpoint_tab = astc_helpers::g_dequant_tables.get_endpoint_tab(blk.m_endpoint_ise_range);
		const uint32_t num_parts = blk.m_num_partitions;
		if ((num_parts < 1) || (num_parts > astc_helpers::MAX_PARTITIONS) || ((num_parts * total_endpoint_vals) > astc_helpers::MAX_ENDPOINT_VALS))
			return false;
		const uint32_t num_planes = blk.m_dual_plane ? 2 : 1;
		const bool use_dct = ctx.m_enc_cfg.m_use_dct;
		const tuning& t = bc.m_pLd->m_t;
		// fixed_weights: the weights don't depend on the endpoints (DCT off, or (snap_dpcm) a block the coder would DPCM-code: its symbols are dropped)
		bool fixed_weights = !use_dct;
		bool dpcm_snapped = false;
		if (use_dct)
		{
			bool have_syms = true;
			for (uint32_t plane = 0; plane < num_planes; plane++)
				if (!c.m_out.m_packed_dct_plane_data[plane].m_coeffs.size())
					have_syms = false;

			bool cand_use_dct = false;
			if (t.m_snap_dpcm)
				price_block(bc, c.m_out, &cand_use_dct);

			if ((t.m_snap_dpcm) && (!cand_use_dct))
			{
				// the coder would DPCM-code it (or it has no symbols: kind 7): keep the weights exactly, drop the symbols (no symbols = DPCM in the row coders, all profiles)
				c.m_out.m_packed_dct_plane_data[0].clear();
				c.m_out.m_packed_dct_plane_data[1].clear();
				fixed_weights = true;
				dpcm_snapped = true;
			}
			else if (!have_syms)
				return false; // no weight DCT symbols to re-decode the weights from
		}

		uint8_t ep_saved[astc_helpers::MAX_ENDPOINT_VALS];
		uint8_t saved_weights[astc_helpers::MAX_GRID_WEIGHTS];

		// Tries the current (already modified) endpoints: accepted if J drops, else endpoints and weights restored from ep_saved / saved_weights.
		auto try_cur = [&]() -> bool
		{
			bool ok = true;
			if (!fixed_weights)
			{
				for (uint32_t plane = 0; plane < num_planes; plane++)
					if (!bc.m_pSt->m_grid_dct.decode_block_weights(ctx.m_enc_cfg.m_base_q, plane, blk, bc.m_pSt->m_dct_work, c.m_out.m_packed_dct_plane_data[plane]))
						ok = false;
			}
			color_rgba pixels[astc_helpers::MAX_BLOCK_PIXELS];
			if (ok)
				ok = decode_cand(bc, blk, pixels);
			if (ok)
			{
				const uint64_t d = eval_distortion(bc, pixels);
				const float bits = price_block(bc, c.m_out);
				const double j = bc.m_dweight * (double)d + (double)bc.m_lambda * (double)bits;
				if (j < c.m_j)
				{
					c.m_j = j;
					c.m_dist = d;
					c.m_bits = bits;
					return true;
				}
			}
			memcpy(blk.m_endpoints, ep_saved, sizeof(ep_saved));
			memcpy(blk.m_weights, saved_weights, sizeof(saved_weights));
			return false;
		};
		auto save = [&]()
		{
			memcpy(ep_saved, blk.m_endpoints, sizeof(ep_saved));
			memcpy(saved_weights, blk.m_weights, sizeof(saved_weights));
		};

		bool changed_any = false;
		for (uint32_t pass = 0; pass < 2; pass++)
		{
			uint8_t pred[astc_helpers::MAX_PARTITIONS][astc_helpers::MAX_CEM_ENDPOINT_VALS] = { };
			bool have_pred = false;
			price_endpoints(bc, blk, tm, pred, &have_pred);
			if (!have_pred)
				break; // raw endpoints: nothing to snap toward

			bool changed = false;

			for (uint32_t p = 0; p < num_parts; p++)
			{
				for (uint32_t v = 0; v < total_endpoint_vals; v++)
				{
					const uint32_t idx = p * total_endpoint_vals + v;
					const int target = endpoint_tab.m_ISE_to_rank[pred[p][v]];
					for ( ; ; )
					{
						const int cur = endpoint_tab.m_ISE_to_rank[blk.m_endpoints[idx]];
						if (cur == target)
							break;
						save();
						blk.m_endpoints[idx] = endpoint_tab.m_rank_to_ISE[cur + ((target > cur) ? 1 : -1)];
						if (!try_cur())
							break;
						changed = true;
					}
				}
			}
			if (!changed)
				break;
			changed_any = true;
		}

		if ((changed_any) && (dpcm_snapped) && (t.m_snap_dpcm >= 2))
		{
			// the snapped DPCM block's weights: RD toward their DPCM predecessors again (the endpoints moved)
			cand w(c);
			if (rd_dpcm_weights(bc, pixel_stats, w))
				c = w;
		}

		if (changed_any)
		{
			c.m_out.m_sse = eval_error(ctx.m_block_width, ctx.m_block_height, blk, pixel_stats, ctx.m_enc_cfg.m_cem_enc_params);
			const astc_helpers::log_astc_block* pPrev = bc.m_bx ? bc.m_pNeighbor_blk[0] : bc.m_pNeighbor_blk[1];
			c.m_run = pPrev && compare_log_blocks_for_equality(blk, *pPrev);
			c.m_kind = 6;
		}
		return changed_any;
	}

	// RD of DPCM-coded weights (xuastc_ldr_rdo_tuning::m_dpcm_weight_rd), for a candidate the coder would DPCM-code (or any candidate with the weight DCT
	// off): greedy one-rank steps of each weight toward its DPCM predecessor (the previous weight of the plane in grid order; the first one's is the
	// middle level), accepted while J drops. The weight DCT symbols are dropped (they no longer describe the weights), which keeps the coder on its DPCM
	// path: it never DCT-codes a block without DCT coefficients. Returns true if the candidate changed (else it is left exactly as it was).
	static bool rd_dpcm_weights(block_ctx& bc, const astc_ldr::pixel_stats_t& pixel_stats, cand& c)
	{
		const xuastc_ldr_level_ctx& ctx = *bc.m_pCtx;
		if ((c.m_out.m_trial_mode_index < 0) || c.m_run || c.m_out.m_log_blk.m_solid_color_flag_ldr)
			return false;
		bool use_dct = false;
		price_block(bc, c.m_out, &use_dct);
		if (use_dct)
			return false;

		astc_helpers::log_astc_block& blk = c.m_out.m_log_blk;
		const uint32_t num_planes = blk.m_dual_plane ? 2 : 1;
		const uint32_t total_weights = blk.m_grid_width * blk.m_grid_height;
		if ((total_weights * num_planes) > astc_helpers::MAX_GRID_WEIGHTS)
			return false;
		const int num_weight_levels = astc_helpers::get_ise_levels(blk.m_weight_ise_range);
		const auto& weight_tab = astc_helpers::g_dequant_tables.get_weight_tab(blk.m_weight_ise_range);

		const cand saved(c);
		c.m_out.m_packed_dct_plane_data[0].clear();
		c.m_out.m_packed_dct_plane_data[1].clear();
		c.m_bits = price_block(bc, c.m_out); // (the DPCM price: unchanged, the coder already chose DPCM)
		c.m_j = bc.m_dweight * (double)c.m_dist + (double)bc.m_lambda * (double)c.m_bits;

		bool changed_any = false;
		for (uint32_t pass = 0; pass < 2; pass++)
		{
			bool changed = false;
			for (uint32_t plane = 0; plane < num_planes; plane++)
			{
				for (uint32_t i = 0; i < total_weights; i++)
				{
					uint8_t& w = blk.m_weights[plane + i * num_planes];
					const int target = i ? (int)weight_tab.m_ISE_to_rank[blk.m_weights[plane + (i - 1) * num_planes]] : (num_weight_levels / 2);
					for ( ; ; )
					{
						const uint8_t old_w = w;
						const int cur = weight_tab.m_ISE_to_rank[old_w];
						if (cur == target)
							break;
						w = weight_tab.m_rank_to_ISE[cur + ((target > cur) ? 1 : -1)];
						color_rgba pixels[astc_helpers::MAX_BLOCK_PIXELS];
						if (decode_cand(bc, blk, pixels))
						{
							const uint64_t d = eval_distortion(bc, pixels);
							const float bits = price_block(bc, c.m_out);
							const double j = bc.m_dweight * (double)d + (double)bc.m_lambda * (double)bits;
							if (j < c.m_j)
							{
								c.m_j = j;
								c.m_dist = d;
								c.m_bits = bits;
								changed = true;
								continue;
							}
						}
						w = old_w;
						break;
					}
				}
			}
			if (!changed)
				break;
			changed_any = true;
		}

		if (!changed_any)
		{
			c = saved;
			return false;
		}
		c.m_out.m_sse = eval_error(ctx.m_block_width, ctx.m_block_height, blk, pixel_stats, ctx.m_enc_cfg.m_cem_enc_params);
		const astc_helpers::log_astc_block* pPrev = bc.m_bx ? bc.m_pNeighbor_blk[0] : bc.m_pNeighbor_blk[1];
		c.m_run = pPrev && compare_log_blocks_for_equality(blk, *pPrev);
		c.m_kind = 7;
		return true;
	}

	// The DPCM weight variants of a candidate the coder would DPCM-code: the candidate's weights RD'd, and an exact weight refit (the candidates' weights
	// went through the weight DCT round trip, a pure loss when they are DPCM-coded) plus its RD'd version. Appended to cands. Returns false only if cands can't grow (out of memory).
	static bool add_dpcm_weight_variants(block_ctx& bc, const astc_ldr::pixel_stats_t& pixel_stats, const cand src, basisu::vector<cand>& cands) // (src by value: it may be an element of cands)
	{
		const xuastc_ldr_level_ctx& ctx = *bc.m_pCtx;
		if ((src.m_out.m_trial_mode_index < 0) || src.m_run || src.m_out.m_log_blk.m_solid_color_flag_ldr)
			return true;

		cand c(src);
		if (rd_dpcm_weights(bc, pixel_stats, c))
		{
			if (!cands.try_push_back(c))
				return false;
		}

		cand r(src);
		bool use_dct = false;
		price_block(bc, r.m_out, &use_dct);
		if (use_dct)
			return true;
		r.m_out.m_packed_dct_plane_data[0].clear();
		r.m_out.m_packed_dct_plane_data[1].clear();
		if ((!refit_weights(bc, pixel_stats, r.m_out.m_log_blk)) || (!eval_cand(bc, r)))
			return true;
		r.m_kind = 7;
		r.m_out.m_sse = eval_error(ctx.m_block_width, ctx.m_block_height, r.m_out.m_log_blk, pixel_stats, ctx.m_enc_cfg.m_cem_enc_params);
		if (!cands.try_push_back(r))
			return false;
		if (rd_dpcm_weights(bc, pixel_stats, r))
		{
			if (!cands.try_push_back(r))
				return false;
		}
		return true;
	}

	// xuastc_ldr_rdo_tuning::m_endpoint_refit: least-squares endpoints for the candidate's current (final, possibly RD'd) weights, 1 partition only.
	// DCT-coded blocks: the weights are re-decoded from the unchanged symbols with the new endpoints (the dequantisation depends on the endpoint span), and the
	// fit is repeated once; blocks the coder would DPCM-code: weights fixed, symbols dropped. Accepted only if J drops (else c is left unchanged).
	static bool refit_endpoints(block_ctx& bc, const astc_ldr::pixel_stats_t& pixel_stats, cand& c)
	{
		const xuastc_ldr_level_ctx& ctx = *bc.m_pCtx;
		astc_helpers::log_astc_block& blk = c.m_out.m_log_blk;
		if ((c.m_out.m_trial_mode_index < 0) || c.m_run || blk.m_solid_color_flag_ldr || (blk.m_num_partitions != 1))
			return false;
		for (uint32_t i = 0; i < basist::astc_ldr_t::cMaxConfigReuseNeighbors; i++)
			if (bc.m_pNeighbor_blk[i] && !bc.m_pNeighbor_blk[i]->m_solid_color_flag_ldr && compare_log_block_configs_and_endpoints(blk, *bc.m_pNeighbor_blk[i]))
				return false; // a REUSE: its endpoints are free
		const uint32_t bw = ctx.m_block_width, bh = ctx.m_block_height, gw = blk.m_grid_width, gh = blk.m_grid_height;
		const uint32_t num_planes = blk.m_dual_plane ? 2 : 1;
		if (((gw * gh * num_planes) > astc_helpers::MAX_GRID_WEIGHTS) || ((bw * bh) > astc_helpers::MAX_BLOCK_PIXELS))
			return false;

		bool use_dct = false;
		price_block(bc, c.m_out, &use_dct);
		const bool fixed_weights = !use_dct;
		const cand saved(c);
		if (fixed_weights)
		{
			c.m_out.m_packed_dct_plane_data[0].clear();
			c.m_out.m_packed_dct_plane_data[1].clear();
		}

		const auto& dequant_tab = astc_helpers::g_dequant_tables.get_weight_tab(blk.m_weight_ise_range).m_ISE_to_val;
		const uint32_t cem = blk.m_color_endpoint_modes[0];
		const uint32_t nv = astc_helpers::get_num_cem_values(cem);
		const int ccs = blk.m_dual_plane ? (int)blk.m_color_component_selector : -1;
		bool any = false;
		for (uint32_t iter = 0; iter < (fixed_weights ? 1u : 2u); iter++)
		{
			uint8_t g0[astc_helpers::MAX_GRID_WEIGHTS] = { }, g1[astc_helpers::MAX_GRID_WEIGHTS] = { };
			uint8_t up0[astc_helpers::MAX_BLOCK_PIXELS] = { }, up1[astc_helpers::MAX_BLOCK_PIXELS] = { };
			for (uint32_t i = 0; i < gw * gh; i++)
			{
				g0[i] = (uint8_t)dequant_tab[blk.m_weights[i * num_planes]];
				if (num_planes > 1)
					g1[i] = (uint8_t)dequant_tab[blk.m_weights[i * 2 + 1]];
			}
			astc_helpers::upsample_weight_grid(bw, bh, gw, gh, g0, up0);
			if (num_planes > 1)
				astc_helpers::upsample_weight_grid(bw, bh, gw, gh, g1, up1);

			astc_ldr::cem_encode_params p(ctx.m_enc_cfg.m_cem_enc_params);
			p.m_pForced_weight_vals0 = up0;
			if (num_planes > 1)
				p.m_pForced_weight_vals1 = up1;
			uint8_t ep[astc_helpers::MAX_CEM_ENDPOINT_VALS] = { };
			uint8_t w0[astc_helpers::MAX_BLOCK_PIXELS], w1[astc_helpers::MAX_BLOCK_PIXELS];
			bool try_direct = false;
			if (astc_ldr::cem_encode_pixels(cem, ccs, pixel_stats, p, blk.m_endpoint_ise_range, astc_helpers::BISE_64_LEVELS, ep, w0, w1, UINT64_MAX,
				ctx.m_enc_cfg.m_use_blue_contraction, &try_direct) == UINT64_MAX)
				break;
			if (!memcmp(ep, blk.m_endpoints, nv))
				break;
			memcpy(blk.m_endpoints, ep, nv);
			any = true;
			if (!fixed_weights)
			{
				for (uint32_t plane = 0; plane < num_planes; plane++)
				{
					if (!bc.m_pSt->m_grid_dct.decode_block_weights(ctx.m_enc_cfg.m_base_q, plane, blk, bc.m_pSt->m_dct_work, c.m_out.m_packed_dct_plane_data[plane]))
					{
						c = saved;
						return false;
					}
				}
			}
		}
		if (!any)
		{
			c = saved;
			return false;
		}

		color_rgba pixels[astc_helpers::MAX_BLOCK_PIXELS];
		if (!decode_cand(bc, blk, pixels))
		{
			c = saved;
			return false;
		}
		const uint64_t d = eval_distortion(bc, pixels);
		const float bits = price_block(bc, c.m_out);
		const double j = bc.m_dweight * (double)d + (double)bc.m_lambda * (double)bits;
		if (!(j < saved.m_j))
		{
			c = saved;
			return false;
		}
		c.m_dist = d;
		c.m_bits = bits;
		c.m_j = j;
		c.m_out.m_sse = eval_error(ctx.m_block_width, ctx.m_block_height, blk, pixel_stats, ctx.m_enc_cfg.m_cem_enc_params);
		const astc_helpers::log_astc_block* pPrev = bc.m_bx ? bc.m_pNeighbor_blk[0] : bc.m_pNeighbor_blk[1];
		c.m_run = pPrev && compare_log_blocks_for_equality(blk, *pPrev);
		c.m_kind = 6;
		return true;
	}

	// ------------------------------------------------------------------------------------------------------------------------
	// Gradient guard (weight DCT off only, see select_block()): true if the ORIGINAL block's luma is a ramp, i.e. the rise across the block of its
	// least-squares plane fit, |gx| * (bw - 1) + |gy| * (bh - 1), exceeds cGradientGuardRamp units (8-bit grey steps), or (RGBA input, ld.m_has_alpha)
	// its alpha is a ramp by the same test (8-bit alpha steps): smooth alpha fades over constant RGB (soft shadows, vignettes, fade-outs) would
	// otherwise be flattened or banded by solid / RUN candidates. The luma test reads every texel whatever its alpha (alpha may be any data, not
	// coverage), so RGB-only output doesn't change.
	// Linear mode (space 0): BT.601 luma here (the activity map, compute_activity_scales(), uses the -weights weighted RGB average); an "any channel is a ramp" guard
	// protected many more normal-map blocks and was worse at equal file size (A/B 2026-11-23, XUASTC LDR LRDO, -normal_map).
	static const double cGradientGuardRamp = 1.5;
	static bool is_gradient_block(const level_data& ld, uint32_t bx, uint32_t by)
	{
		const uint32_t bw = ld.m_block_width, bh = ld.m_block_height;
		int64_t n = 0, sx = 0, sy = 0, sxx = 0, syy = 0, sl = 0, sxl = 0, syl = 0; // exact integer sums
		int64_t sa = 0, sxa = 0, sya = 0; // alpha (8-bit units x 4, the luma's Q2 scale), RGBA input only
		for (uint32_t y = 0; y < bh; y++)
		{
			const uint32_t py = basisu::minimum(by * bh + y, ld.m_height - 1);
			for (uint32_t x = 0; x < bw; x++)
			{
				const uint32_t px = basisu::minimum(bx * bw + x, ld.m_width - 1);
				int64_t l; // luma in Q2 units: the distortion space's L / Y, BT.601 Y in space 0
				if (ld.m_t.m_color_space == 0)
				{
					const color_rgba& c = (*ld.m_pOrig_img)(px, py);
					l = ((77 * c.r + 150 * c.g + 29 * c.b) * 1024 + 32768) >> 16;
				}
				else
					l = ld.orig(px, py)[0];
				n++; sx += x; sy += y; sxx += x * x; syy += y * y; sl += l; sxl += x * l; syl += y * l;
				if (ld.m_has_alpha)
				{
					const int64_t a = (int64_t)(*ld.m_pOrig_img)(px, py).a * 4;
					sa += a; sxa += x * a; sya += y * a;
				}
			}
		}
		// slope = (n * sxl - sx * sl) / (n * sxx - sx * sx); the denominators are > 0 (ASTC blocks are >= 4 texels wide and high)
		const double dx = (double)(n * sxx - sx * sx), dy = (double)(n * syy - sy * sy);
		const double gx = (double)(n * sxl - sx * sl) / dx;
		const double gy = (double)(n * syl - sy * sl) / dy;
		if ((fabs(gx) * (bw - 1) + fabs(gy) * (bh - 1)) * .25 > cGradientGuardRamp)
			return true;
		if (!ld.m_has_alpha)
			return false;
		const double ax = (double)(n * sxa - sx * sa) / dx;
		const double ay = (double)(n * sya - sy * sa) / dy;
		return (fabs(ax) * (bw - 1) + fabs(ay) * (bh - 1)) * .25 > cGradientGuardRamp;
	}

	// ------------------------------------------------------------------------------------------------------------------------
	// The per-block selection: on success sel holds the chosen candidate (a copy), which the caller codes through the unchanged coding path.
	// Every block selected here must be coded (RUN or normal path) before the next call for the same stripe: its reconstruction is written into
	// the stripe's m_recon at the start of the next call (from the coded block array).
	static bool select_block(block_ctx& bc, const ldr_astc_block_encode_image_output::block_info& blk_info, encode_block_output& sel)
	{
		const xuastc_ldr_level_ctx& ctx = *bc.m_pCtx;
		const level_data& ld = *bc.m_pLd;
		stripe_state& st = *bc.m_pSt;
		const tuning& t = ld.m_t;
		const uint32_t bw = ld.m_block_width, bh = ld.m_block_height;

		// The block's pixel statistics, from the image the encoders fitted (ld.m_pOrig_img), computed as the basisu encoder does. (blk_info.m_pixel_stats can't
		// be used: only some of the encoders fill it, e.g. not ASTCF, and merged outputs keep the primary encoder's.)
		{
			color_rgba block_pixels[astc_ldr::ASTC_LDR_MAX_BLOCK_PIXELS];
			ld.m_pOrig_img->extract_block_clamped(block_pixels, bc.m_bx * bw, bc.m_by * bh, bw, bh);
			st.m_pixel_stats.clear();
			st.m_pixel_stats.init(bw * bh, block_pixels);
		}
		const astc_ldr::pixel_stats_t& pixel_stats = st.m_pixel_stats;

		// The previously selected block has been coded: put its decoded texels into the reconstruction.
		if (st.m_has_pending)
		{
			color_rgba pixels[astc_helpers::MAX_BLOCK_PIXELS];
			if (!decode_cand(bc, ctx.m_coded_blocks(st.m_pending_bx, st.m_pending_by), pixels))
				return false;
			st.m_recon.set_block_clipped(pixels, st.m_pending_bx * bw, st.m_pending_by * bh - st.m_recon_y0, bw, bh);
		}
		st.m_has_pending = true;
		st.m_pending_bx = bc.m_bx;
		st.m_pending_by = bc.m_by;

		const uint32_t prepass_index = blk_info.m_packed_out_block_index;
		if (prepass_index >= blk_info.m_out_blocks.size())
			return false;

		// The original around the block (seam term)
		if (t.m_seam_weight > 0.0f)
			st.m_orig_staging.blit_clamped(*ld.m_pOrig_img, (int)(bc.m_bx * bw) - (int)bw, (int)(bc.m_by * bh) - (int)bh, bw * 3, bh * 3, 0, 0);

		// (enough for the defaults' worst case, about 24 added candidates: 5 neighbour copies, 1 solid, 2 RUN / REUSE_UP, m_top_k 2 x up to 6 RDOQ /
		// snap / DPCM variants, 4 endpoint refits / snaps; every push is a try_push_back(), so more fails the block cleanly instead of aborting)
		basisu::vector<cand> cands;
		if (!cands.try_reserve(blk_info.m_out_blocks.size() + 32))
			return false;

		// Gradient guard, weight DCT off only: there the smooth-block lambda cap is off (init_level()), and at high levels solid blocks and RUNs would
		// otherwise replace gradient blocks with flat tiles (blocky across skies, skin) that SSE-type distortion barely sees. On a gradient block: no solid
		// candidate, and pick_best() ignores solid and RUN candidates other than the pre-pass choice, except a RUN that dominates its pick (see pick_best()).
		const bool gradient_block = (!ctx.m_enc_cfg.m_use_dct) && is_gradient_block(ld, bc.m_bx, bc.m_by);

		// 1. the encoder's candidates (unchanged generators)
		for (uint32_t i = 0; i < blk_info.m_out_blocks.size(); i++)
		{
			cand& c = *cands.enlarge(1);
			c.m_out = blk_info.m_out_blocks[i];
			c.m_kind = 0;
		}

		// 2. coded-neighbour copies: config+endpoints (weights refit) -> REUSE; config only (endpoints+weights refit) -> config reuse
		if (t.m_neighbor_refits)
		{
			for (uint32_t n = 0; n < 3; n++)
			{
				const astc_helpers::log_astc_block* pNb = bc.m_pNeighbor_blk[n];
				const basist::astc_ldr_t::prev_block_state* pNs = bc.m_pNeighbor_state[n];
				if (!pNb || !pNs || pNb->m_solid_color_flag_ldr || (pNs->m_tm_index < 0))
					continue;

				// skip if an encoder candidate already equals this neighbour's config+endpoints
				bool have_same = false;
				for (uint32_t i = 0; i < blk_info.m_out_blocks.size(); i++)
					if (!blk_info.m_out_blocks[i].m_log_blk.m_solid_color_flag_ldr && compare_log_block_configs_and_endpoints(blk_info.m_out_blocks[i].m_log_blk, *pNb)) { have_same = true; break; }

				if (!have_same)
				{
					cand c;
					c.m_kind = 1;
					c.m_out.clear();
					c.m_out.m_trial_mode_index = (int16_t)pNs->m_tm_index;
					c.m_out.m_log_blk = *pNb;
					// the DCT path may change the weights; the endpoints/config stay the neighbour's, so this stays a REUSE candidate
					if (refit_weights(bc, pixel_stats, c.m_out.m_log_blk) && finish_cand(bc, pixel_stats, c.m_out))
					{
						if (!cands.try_push_back(c))
							return false;
					}
				}

				if (n < 2)
				{
					cand c;
					c.m_kind = 2;
					c.m_out.clear();
					c.m_out.m_trial_mode_index = (int16_t)pNs->m_tm_index;
					if (refit_config(bc, pixel_stats, *pNb, c.m_out.m_log_blk) && (c.m_out.m_log_blk.m_num_partitions == pNb->m_num_partitions) && finish_cand(bc, pixel_stats, c.m_out))
					{
						if (!cands.try_push_back(c))
							return false;
					}
				}
			}
		}

		// 3. solid (block mean) candidate
		if ((t.m_solid_cand) && (!gradient_block))
		{
			bool have_solid = false;
			for (uint32_t i = 0; i < blk_info.m_out_blocks.size(); i++)
				if (blk_info.m_out_blocks[i].m_log_blk.m_solid_color_flag_ldr) { have_solid = true; break; }
			if (!have_solid)
			{
				cand c;
				c.m_kind = 3;
				c.m_out.clear();
				c.m_out.m_trial_mode_index = -1;
				c.m_out.m_log_blk.clear();
				c.m_out.m_log_blk.m_solid_color_flag_ldr = true;
				// 8-bit block mean expanded to 16 bits, as the encoders' solid candidates (the coder sends the top 8 bits)
				for (uint32_t i = 0; i < 4; i++)
				{
					const uint32_t v = (!ctx.m_has_alpha && (i == 3)) ? 255 : (uint32_t)clamp((int)std::round(pixel_stats.m_mean_f[i] * 255.0f), 0, 255);
					c.m_out.m_log_blk.m_solid_color[i] = (uint16_t)(v | (v << 8));
				}
				if (finish_cand(bc, pixel_stats, c.m_out))
				{
					if (!cands.try_push_back(c))
						return false;
				}
			}
		}

		// 4. the left coded block (a RUN), or the upper block (REUSE_UP)
		if (t.m_run_cands)
		{
			for (uint32_t n = 0; n < 2; n++)
			{
				const astc_helpers::log_astc_block* pNb = bc.m_pNeighbor_blk[n];
				const basist::astc_ldr_t::prev_block_state* pNs = bc.m_pNeighbor_state[n];
				if (!pNb || !pNs) continue;
				if ((n == 0) && (bc.m_bx == 0)) continue;
				cand c;
				c.m_kind = 4;
				c.m_out.clear();
				c.m_out.m_log_blk = *pNb;
				c.m_out.m_trial_mode_index = (int16_t)pNs->m_tm_index;
				if (pNb->m_solid_color_flag_ldr)
					c.m_out.m_trial_mode_index = -1;
				if (n == 0)
				{
					// identical to the left block: coded as a RUN, no weights coded; only the SSE is needed
					c.m_out.m_sse = eval_error(ctx.m_block_width, ctx.m_block_height, c.m_out.m_log_blk, pixel_stats, ctx.m_enc_cfg.m_cem_enc_params);
					c.m_out.m_blur_id = (uint16_t)BLUR_ID_EXP;
					if (!cands.try_push_back(c))
						return false;
				}
				else if (!pNb->m_solid_color_flag_ldr)
				{
					// the upper block's config+endpoints with its weights (re-DCT'd): a REUSE_UP candidate with likely cheap weights
					if (finish_cand(bc, pixel_stats, c.m_out))
					{
						if (!cands.try_push_back(c))
							return false;
					}
				}
			}
		}

		// Evaluate everything. The set often holds identical blocks (e.g. an encoder candidate that's also a neighbour copy): those reuse the first
		// copy's distortion (the expensive part: decode, deblocking filter, perceptual transform).
		for (uint32_t i = 0; i < cands.size(); i++)
		{
			const cand* pDup_of = nullptr;
			for (uint32_t j = 0; j < i; j++)
			{
				if ((cands[j].m_valid) && (compare_log_blocks_for_equality(cands[i].m_out.m_log_blk, cands[j].m_out.m_log_blk)))
				{
					pDup_of = &cands[j];
					break;
				}
			}

			if (!eval_cand(bc, cands[i], pDup_of))
				cands[i].m_valid = false;
		}

		const float prepass_bits = cands[prepass_index].m_bits;

		// Gradient block, RUN exception: a RUN (a copy of the previous coded block, never of a solid one: that decodes flat) replaces the guarded pick
		// only if it dominates it: lower J AND no higher D (the same distortion: deblocked tile, seam term, channel weights). The guard stops RD trades
		// of quality for bits on ramps; a dominating copy makes no such trade at selection time: by the encoder's own D it is no worse than the block
		// the guard picks, and it is cheaper. (D also covers right/down neighbours not coded yet, so the realised error can still end up higher.) This
		// admits the exact copies the guard used to forbid (a vertical fade's left copy, a horizontal ramp's column-0 upper copy) and keeps out copies
		// that flatten or offset (staircase) a ramp, unless they are no worse than the guarded pick itself.
		const astc_helpers::log_astc_block* pRun_ref = bc.m_bx ? bc.m_pNeighbor_blk[0] : bc.m_pNeighbor_blk[1];
		const bool run_exception = (gradient_block) && (pRun_ref) && (!pRun_ref->m_solid_color_flag_ldr);

		auto pick_best = [&](int& best_i)
		{
			best_i = -1;
			double best_j = 1e300;
			for (uint32_t i = 0; i < cands.size(); i++)
			{
				if (!cands[i].m_valid) continue;
				if ((gradient_block) && (i != prepass_index) && ((cands[i].m_run) || (cands[i].m_out.m_log_blk.m_solid_color_flag_ldr))) continue;
				if (cands[i].m_j < best_j) { best_j = cands[i].m_j; best_i = (int)i; }
			}
			if ((run_exception) && (best_i >= 0))
			{
				// (every RUN candidate is the same block; take the lowest J, ties: the lowest index)
				int run_i = -1;
				for (uint32_t i = 0; i < cands.size(); i++)
					if ((cands[i].m_valid) && (i != prepass_index) && (cands[i].m_run) && ((run_i < 0) || (cands[i].m_j < cands[run_i].m_j))) run_i = (int)i;
				if ((run_i >= 0) && (cands[run_i].m_j < best_j) && (cands[run_i].m_dist <= cands[best_i].m_dist))
					best_i = run_i;
			}
		};

		int best_i = -1;
		pick_best(best_i);
		if (best_i < 0)
			best_i = (int)prepass_index;

		// 5. RD quantization of the weight DCT of the top-k non-solid, non-run candidates (the RDOQ'd variants join the set), plus (each under its own
		// switch) the snapping before RDOQ and the DPCM weight variants of the same top-k
		if ((t.m_top_k) && ((t.m_dct_rdoq) || (t.m_endpoint_snap >= 2) || (t.m_dpcm_weight_rd)))
		{
			basisu::vector<uint32_t> order;
			for (uint32_t i = 0; i < cands.size(); i++)
				if (cands[i].m_valid && (cands[i].m_out.m_trial_mode_index >= 0) && !cands[i].m_run)
				{
					if (!order.try_push_back(i))
						return false;
				}
			// (ties broken by the candidate index: the order, and so the output, doesn't depend on the STL's sort)
			basisu::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return (cands[a].m_j < cands[b].m_j) || ((cands[a].m_j == cands[b].m_j) && (a < b)); });

			// Keep the top-k DISTINCT blocks: the candidate set often holds identical blocks (e.g. an encoder candidate also produced by a neighbour copy),
			// and RDO quantizing the same block twice would waste a top-k slot.
			uint32_t num_kept = 0;
			for (uint32_t oi = 0; (oi < order.size()) && (num_kept < t.m_top_k); oi++)
			{
				bool dup = false;
				for (uint32_t ki = 0; ki < num_kept; ki++)
				{
					if (compare_log_blocks_for_equality(cands[order[oi]].m_out.m_log_blk, cands[order[ki]].m_out.m_log_blk))
					{
						dup = true;
						break;
					}
				}
				if (!dup)
					order[num_kept++] = order[oi];
			}
			order.resize(num_kept);

			for (uint32_t oi = 0; oi < order.size(); oi++)
			{
				cand c = cands[order[oi]];
				uint32_t nchg = 0;
				if ((t.m_dct_rdoq) && (rdoq_cand(bc, pixel_stats, c, nchg)))
				{
					c.m_run = false;
					if (!cands.try_push_back(c))
						return false;
					ld.m_stat_rdoq_coeffs += nchg;
				}

				// endpoint snapping before RDOQ (m_endpoint_snap 2): the snapped candidate, then its RD quantised version
				if (t.m_endpoint_snap >= 2)
				{
					cand s = cands[order[oi]];
					if (snap_endpoints(bc, pixel_stats, s))
					{
						if (!cands.try_push_back(s))
							return false;
						if ((t.m_dct_rdoq) && (rdoq_cand(bc, pixel_stats, s, nchg)))
						{
							s.m_run = false;
							if (!cands.try_push_back(s))
								return false;
							ld.m_stat_rdoq_coeffs += nchg;
						}
					}
				}

				// candidates the coder would DPCM-code: RD of their weights, exact weight refit
				if ((t.m_dpcm_weight_rd) && (!add_dpcm_weight_variants(bc, pixel_stats, cands[order[oi]], cands)))
					return false;
			}

			pick_best(best_i);
			if (best_i < 0)
				best_i = (int)prepass_index;
		}

		// Endpoint refit (m_endpoint_refit) and snapping (m_endpoint_snap 1 and 2) of the 2 best distinct non-solid, non-RUN candidates (each switch works
		// on its own)
		if ((t.m_endpoint_snap) || (t.m_endpoint_refit))
		{
			basisu::vector<uint32_t> order;
			for (uint32_t i = 0; i < cands.size(); i++)
				if (cands[i].m_valid && (cands[i].m_out.m_trial_mode_index >= 0) && !cands[i].m_run)
				{
					if (!order.try_push_back(i))
						return false;
				}
			basisu::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return (cands[a].m_j < cands[b].m_j) || ((cands[a].m_j == cands[b].m_j) && (a < b)); });
			const uint32_t NUM_SNAP_CANDS = 2;
			uint32_t num_kept = 0;
			for (uint32_t oi = 0; (oi < order.size()) && (num_kept < NUM_SNAP_CANDS); oi++)
			{
				bool dup = false;
				for (uint32_t ki = 0; ki < num_kept; ki++)
				{
					if (compare_log_blocks_for_equality(cands[order[oi]].m_out.m_log_blk, cands[order[ki]].m_out.m_log_blk))
					{
						dup = true;
						break;
					}
				}
				if (!dup)
					order[num_kept++] = order[oi];
			}
			order.resize(num_kept);

			for (uint32_t oi = 0; oi < order.size(); oi++)
			{
				cand c = cands[order[oi]];
				if (t.m_endpoint_refit)
				{
					cand r = c;
					if (refit_endpoints(bc, pixel_stats, r))
					{
						if (!cands.try_push_back(r))
							return false;
						c = r; // snap the refit instead of the original
					}
				}
				if ((t.m_endpoint_snap) && (snap_endpoints(bc, pixel_stats, c)))
				{
					if (!cands.try_push_back(c))
						return false;
				}
			}

			pick_best(best_i);
			if (best_i < 0)
				best_i = (int)prepass_index;
		}

		sel = cands[best_i].m_out;

		if (ld.m_dbg)
		{
			uint8_t k;
			switch (cands[best_i].m_kind)
			{
			case 0: k = ((uint32_t)best_i == prepass_index) ? (uint8_t)cDbgKindKept : (uint8_t)cDbgKindOtherEncoderCand; break;
			case 1: k = cDbgKindNeighborCopy; break;
			case 2: k = cDbgKindConfigReuse; break;
			case 3: k = cDbgKindSolid; break;
			case 4: k = cands[best_i].m_run ? (uint8_t)cDbgKindRun : (uint8_t)cDbgKindReuseUp; break;
			case 6: k = cDbgKindEndpointSnap; break;
			case 7: k = cDbgKindDpcmWeightRD; break;
			default: k = cDbgKindRDOQ; break;
			}
			const uint32_t bi = bc.m_bx + bc.m_by * ld.m_num_blocks_x;
			ld.m_dbg_kind[bi] = k;
			ld.m_dbg_bits[bi] = cands[best_i].m_bits;
		}

		// statistics
		ld.m_stat_blocks++;
		ld.m_stat_cands += cands.size();
		if ((uint32_t)best_i != prepass_index) ld.m_stat_changed++;
		switch (cands[best_i].m_kind)
		{
		case 1: case 2: ld.m_stat_neighbor++; break;
		case 3: ld.m_stat_solid++; break;
		case 4: ld.m_stat_run++; break;
		case 5: ld.m_stat_rdoq_blocks++; break;
		case 6: ld.m_stat_snap_blocks++; break;
		case 7: ld.m_stat_dpcm_rd_blocks++; break;
		default: break;
		}
		ld.m_stat_bits_base += (uint64_t)(prepass_bits * 1000.0f);
		ld.m_stat_bits_sel += (uint64_t)(cands[best_i].m_bits * 1000.0f);

		return true;
	}

#if BASISD_SUPPORT_KTX2_ZSTD
	// The full ZStd profile's part of LRDO (xuastc_ldr_code_zstd_rows() / compress_image_full_zstd())
#include "basisu_astc_ldr_lrdo_zstd.inl"
#endif

} // namespace lrdo
