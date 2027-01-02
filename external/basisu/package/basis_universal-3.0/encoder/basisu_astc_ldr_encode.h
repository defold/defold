// File: basisu_astc_ldr_encode.cpp
#pragma once
#include "basisu_enc.h"
#include "../transcoder/basisu_astc_helpers.h"

// XUASTC LDR lossy RDO supercompressor ("LRDO", encoder/basisu_astc_ldr_lrdo.inl + basisu_astc_ldr_lrdo_zstd.inl, used when astc_ldr_encode_config::m_rdo_level > 0).
// 1 (default) = compiled in. 0 = compiled out: a nonzero RDO level is then ignored (basis_compressor prints a warning; direct astc_ldr::compress_image()
// callers get none), and the output is the same as with level 0.
// Override with -DBASISU_SUPPORT_XUASTC_LDR_LRDO=0 (CMake option BASISU_SUPPORT_XUASTC_LDR_LRDO). Nearly all of LRDO's code is inside
// #if BASISU_SUPPORT_XUASTC_LDR_LRDO blocks in basisu_astc_ldr_encode.cpp (thin hooks, plus the .inl files they include); outside them are only
// the row coders' selected-block pointer (pSel_blk_out, always null without LRDO), the name-based xuastc_ldr_rdo_tuning access and the
// is_xuastc_ldr_rdo_supported() query.
#ifndef BASISU_SUPPORT_XUASTC_LDR_LRDO
#define BASISU_SUPPORT_XUASTC_LDR_LRDO 1
#endif

// The default of xuastc_ldr_rdo_tuning::m_zero_alpha_rgb_discount (XUASTC LDR LRDO and plain ASTC LZ RDO): 0 = off (the default). Alpha may be
// arbitrary data, not coverage (opacity), so the RGB under transparent texels must be protected like any other RGB by default. The discount (RGB error
// weighted down to 25% as the source alpha falls to 0) is kept for builds and callers that know alpha is opacity: define this to 1, or set the
// runtime field / the "zero_alpha_rgb_discount" tuning value.
#ifndef BASISU_LRDO_ZERO_ALPHA_RGB_DISCOUNT
#define BASISU_LRDO_ZERO_ALPHA_RGB_DISCOUNT 0
#endif

namespace basisu {
namespace astc_ldr {

	void encoder_init();
	extern bool g_initialized;

	struct astc_block_grid_data
	{
#if BASISU_DEBUG_CHECKS
		uint32_t m_bw, m_bh, m_gw, m_gh;
#endif

		float m_weight_gamma;

		// An unfortunate difference of containers, but in memory these matrices are both addressed as [r][c].
		basisu::vector2D<float> m_upsample_matrix; // rows=output num_block_samples (texels), cols=input num_grid_samples

		basisu::vector<float> m_downsample_matrix; // rows=output num_grid_sampless, cols=input num_block_samples (texels)

		// For each grid entry: a list of texel indices that are impacted by that grid weight
		basisu::vector< basisu::uint16_vec > m_grid_to_texel_influence_list;

		basisu::vector<astc_helpers::weighted_sample> m_upsample_weights;

		// for gradient descent
		basisu::vector<float> m_unweighted_downsample_matrix, m_one_over_diag_AtA;

		astc_block_grid_data() {}
		astc_block_grid_data(float weight_gamma) : m_weight_gamma(weight_gamma) {}
	};

	struct astc_block_grid_data_hash_t
	{
		static constexpr uint32_t BWH_MIN = 4, BWH_MAX = 12;
		static constexpr uint32_t GWH_MIN = 2, GWH_MAX = 12;

		static constexpr uint32_t BWH_COUNT = 9;
		static constexpr uint32_t GWH_COUNT = 11;

		// 9801 entries
		static constexpr uint32_t LUT_SIZE = BWH_COUNT * BWH_COUNT * GWH_COUNT * GWH_COUNT;

		// [bw][bh][gw][gh]
		static constexpr uint32_t BW_MUL = BWH_COUNT * GWH_COUNT * GWH_COUNT;
		static constexpr uint32_t BH_MUL = GWH_COUNT * GWH_COUNT;
		static constexpr uint32_t GW_MUL = GWH_COUNT;

		static constexpr uint32_t INDEX_BIAS = (BW_MUL * 4) + (BH_MUL * 4) + (2 * GW_MUL) + 2;

		static inline uint32_t astc_cfg_index(uint32_t bw, uint32_t bh, uint32_t gw, uint32_t gh)
		{
			BASISU_ASSERT(astc_helpers::is_valid_block_size(bw, bh));
			BASISU_ASSERT((bw >= 4) && (bw <= 12));
			BASISU_ASSERT((bh >= 4) && (bh <= 12));
			BASISU_ASSERT((gw >= 2) && (gw <= bw));
			BASISU_ASSERT((gh >= 2) && (gh <= bh));
			BASISU_ASSERT((gw * gh) <= astc_helpers::MAX_GRID_WEIGHTS);

			int idx = bw * BW_MUL + bh * BH_MUL + gw * GW_MUL + gh;
			idx -= INDEX_BIAS;

			BASISU_ASSERT((uint32_t)idx == (gh - GWH_MIN) + (gw - GWH_MIN) * GWH_COUNT + (bh - BWH_MIN) * GWH_COUNT * GWH_COUNT + (bw - BWH_MIN) * GWH_COUNT * GWH_COUNT * BWH_COUNT);

			BASISU_ASSERT(idx < (int)LUT_SIZE);
			return idx;
		}

		static inline void astc_cfg_from_index(uint32_t idx, uint32_t& bw, uint32_t& bh, uint32_t& gw, uint32_t& gh)
		{
			BASISU_ASSERT(idx < LUT_SIZE);

			bw = (idx / BW_MUL) + BWH_MIN;
			idx %= BW_MUL;

			bh = (idx / BH_MUL) + BWH_MIN;
			idx %= BH_MUL;

			gw = (idx / GW_MUL) + GWH_MIN;
			gh = (idx % GW_MUL) + GWH_MIN;

			BASISU_ASSERT(astc_helpers::is_valid_block_size(bw, bh));
			BASISU_ASSERT((bw >= BWH_MIN) && (bw <= BWH_MAX));
			BASISU_ASSERT((bh >= BWH_MIN) && (bh <= BWH_MAX));
			BASISU_ASSERT((gw >= GWH_MIN) && (gw <= GWH_MAX));
			BASISU_ASSERT((gh >= GWH_MIN) && (gh <= GWH_MAX));
			BASISU_ASSERT((gw <= bw) && (gh <= bh) && (gw * gh <= astc_helpers::MAX_GRID_WEIGHTS));
		}

		uint16_t m_hash[LUT_SIZE] = { 0 };

		basisu::vector<astc_block_grid_data> m_grid_data;

		void insert(uint32_t block_width, uint32_t block_height, uint32_t grid_width, uint32_t grid_height, const astc_block_grid_data& data)
		{
			const uint32_t idx = astc_cfg_index(block_width, block_height, grid_width, grid_height);

#if BASISU_DEBUG_CHECKS
			{
				uint32_t rbw, rbh, rgw, rgh;
				astc_cfg_from_index(idx, rbw, rbh, rgw, rgh);
				BASISU_ASSERT((block_width == rbw) && (block_height == rbh) && (grid_width == rgw) && (grid_height == rgh));
			}
#endif

			BASISU_ASSERT(m_hash[idx] == 0);

			m_hash[idx] = basisu::safe_cast_uint16(m_grid_data.size_u32() + 1);
			m_grid_data.push_back(data);

#if BASISU_DEBUG_CHECKS
			m_grid_data.back().m_bw = block_width;
			m_grid_data.back().m_bh = block_height;
			m_grid_data.back().m_gw = grid_width;
			m_grid_data.back().m_gh = grid_height;
#endif
		}

		inline const astc_block_grid_data* find(uint32_t block_width, uint32_t block_height, uint32_t grid_width, uint32_t grid_height) const
		{
			const uint32_t hash_idx = astc_cfg_index(block_width, block_height, grid_width, grid_height);

			uint32_t grid_data_idx = m_hash[hash_idx];
			BASISU_ASSERT(grid_data_idx);

			const astc_block_grid_data* p = &m_grid_data[grid_data_idx - 1];

#if BASISU_DEBUG_CHECKS
			BASISU_ASSERT(p->m_bw == block_width);
			BASISU_ASSERT(p->m_bh == block_height);
			BASISU_ASSERT(p->m_gw == grid_width);
			BASISU_ASSERT(p->m_gh == grid_height);
#endif

			return p;
		}
	};

	extern astc_block_grid_data_hash_t g_astc_block_grid_data_hash;

	inline const astc_block_grid_data* find_astc_block_grid_data(uint32_t block_width, uint32_t block_height, uint32_t grid_width, uint32_t grid_height)
	{
		BASISU_ASSERT(g_initialized && (g_astc_block_grid_data_hash.m_grid_data.size() != 0));
		return g_astc_block_grid_data_hash.find(block_width, block_height, grid_width, grid_height);
	}

	void compute_adjoint_downsample_matrix(basisu::vector<float>& downsample_matrix, uint32_t block_width, uint32_t block_height, uint32_t grid_width, uint32_t grid_height);

	// Returns true if the XUASTC LDR lossy RDO supercompressor (LRDO: astc_ldr_encode_config::m_rdo_level, basis_compressor_params::m_lrdo_level)
	// was compiled into the encoder (BASISU_SUPPORT_XUASTC_LDR_LRDO=1).
	bool is_xuastc_ldr_rdo_supported();

	const int EFFORT_LEVEL_MIN = 0, EFFORT_LEVEL_MAX = 10, EFFORT_LEVEL_DEF = 3;
	const int DCT_QUALITY_MIN = 1, DCT_QUALITY_MAX = 100;

	// The default max # of stripes per striped XUASTC LDR level (astc_ldr_encode_config::m_max_stripes), for every profile (full arith, hybrid and
	// full ZStd). The format allows up to 16.
	const uint32_t DEFAULT_MAX_STRIPES = 8;

	// Pre-compression linear-light luminance unsharp mask defaults and bounds.
	constexpr float SHARPEN_AMOUNT_MAX = 10.0f;
	constexpr float SHARPEN_AMOUNT_DEF = 1.5f;
	constexpr float SHARPEN_SIGMA_MIN = 0.1f;
	constexpr float SHARPEN_SIGMA_MAX = 16.0f;
	constexpr float SHARPEN_SIGMA_DEF = 1.5f;

	// Low-level tuning of the XUASTC LDR RDO level (LRDO, astc_ldr_encode_config::m_rdo_level > 0). The defaults are the measured/tuned values
	// (LRDO quality study). Always present (also basis_compressor_params::m_xuastc_ldr_rdo_tuning) and ignored when LRDO isn't
	// compiled in. Every value can also be read/written by name (the field name without "m_", e.g. "seam_weight"), see set_value()/get_value(): that's
	// how the WASM encoder (and KTX2 Studio's console) tunes it. Out of range values are clamped to each value's range by set_value() and when used.
	struct xuastc_ldr_rdo_tuning
	{
		// lambda (D units^2 per texel per bit, D unit ~ one 8-bit grey step) = m_lambda_scale * m_lambda_base * (level / 100) ^ m_lambda_gamma, then per block
		// times the block's texel count and its activity scale (masking). m_lambda_scale 0.5 (user calibration, 2026-10-04): level 50 is about the
		// prototype's level 35 (~-22% bytes at 12x12 Q70), so mid levels are a safe middle in the weighted RGB distortion space (calibrated before Oklab became
		// the default; the user tuned the masking / smooth cap defaults below in KTX2 Studio with both spaces).
		float m_lambda_scale = 0.5f;
		float m_lambda_base = 1.0f;
		float m_lambda_gamma = 2.0f;

		// SCD-style cross-block seam mismatch penalty weight (0 = off). What stops smooth regions from tiling; 1.0 is the conservative setting.
		// Plain ASTC LZ-RDO forces it to 0 (overriding this value) when there is no SCD and no deblocking filter (plain_astc_lz_rdo(); intended).
		float m_seam_weight = 0.5f;

		// Distortion space: 0 = the encoder's channel-weighted RGB(A), 1 = BT.601 YCbCr, 2 = Oklab (integer, the default: user decision 2026-10-04, visually
		// better in KTX2 Studio testing). Chroma weight: spaces 1/2 only. Spaces 1/2 assume sRGB input: linear input falls back to space 0 (with a warning).
		uint32_t m_color_space = 2;
		float m_chroma_weight = 0.5f;
		float m_alpha_weight = 1.5f;					// alpha error weight (RGBA inputs)

		// Activity measure: 0 = block sigma (lambda multiplier, below), the only measure. The field (range 0-0) is the extension point for other measures.
		// (A prototype measure 1, a multiscale saliency map, was retired 2026-11-07: never used.)
		uint32_t m_activity_measure = 0;

		// Measure 0: each block's lambda is multiplied by its activity scale: sigma = std dev of the original's luma over the block plus a 2 texel ring
		// (colour space 0, linear: of the weighted RGB average (w_R * R + w_G * G + w_B * B) / (w_R + w_G + w_B), -weights; alpha not included), in
		// 8-bit grey steps (floored at 0.25), scale = clamp((sigma / m_mask_sigma_ref) ^ (m_mask_exp * m_masking), m_mask_lo, m_mask_hi). Smooth blocks (skies,
		// gradients, skin) get a smaller lambda (more bits: errors are most visible there), busy blocks a larger one. Any m_mask_lo >= 0 works (0 = no rate
		// pressure on the flattest blocks); m_masking = 0 gives every block the same lambda.
		float m_masking = 1.0f;
		float m_mask_sigma_ref = 6.0f;
		// m_mask_exp 1.5 / m_mask_lo 0.05 (user decision 2026-10-04, KTX2 Studio, 12x12 Q80 RDO 50: smooth skin no longer blocky at ~-18% bytes;
		// the prototype's values were 0.6 / 0.35)
		float m_mask_exp = 1.5f;
		float m_mask_lo = 0.05f;
		float m_mask_hi = 3.0f;

		// Smooth-block lambda cap (measure 0; user decision 2026-10-04): above m_smooth_cap_level, lambda stops growing with the level on smooth blocks, so
		// higher levels only squeeze mid/busy blocks. With sigma the block's activity sigma above (8-bit grey steps), L the level, C = m_smooth_cap_level,
		// S = m_smooth_cap_sigma, B = m_smooth_cap_blend and lt(L) = the lambda per texel of level L (lambda_scale * lambda_base * (L/100)^lambda_gamma):
		//   t = clamp((sigma - S) / (S * B - S), 0, 1)        (B <= 1: t = (sigma < S) ? 0 : 1, a hard threshold)
		//   lambda_per_texel = exp((1 - t) * log(lt(min(L, C))) + t * log(lt(L)))   (log-linear blend: no lambda step between neighbouring blocks)
		// then x texels x the activity scale as before. Nothing changes for L <= C, or with C = 0 or C >= 100 (off).
		uint32_t m_smooth_cap_level = 55;
		float m_smooth_cap_sigma = 4.0f;
		float m_smooth_cap_blend = 1.5f;

		uint32_t m_top_k = 2;							// candidates refined by RD quantization of the weight DCT (and m_endpoint_snap 2, m_dpcm_weight_rd) (0 = none)
		bool m_deblock_aware = true;					// measure candidates on the deblocked tile when the transcoder will filter the file
		bool m_neighbor_refits = true;					// coded-neighbour config (+endpoint) copies with refitted weights/endpoints as candidates
		bool m_dct_rdoq = true;							// RD quantization of the weight DCT coefficients
		bool m_solid_cand = true;						// a solid (block mean) candidate
		bool m_run_cands = true;						// the left (RUN) and upper (REUSE) coded blocks as candidates
		bool m_zero_alpha_rgb_discount = (BASISU_LRDO_ZERO_ALPHA_RGB_DISCOUNT != 0); // weight RGB error down under (partly) transparent original texels; off by default (see BASISU_LRDO_ZERO_ALPHA_RGB_DISCOUNT)

		// Endpoint and DPCM-weight RD (encoder only, no format change; each can be turned off on its own):
		// m_endpoint_snap: RD "snapping" of endpoint values toward the coder's DPCM prediction (one rank step at a time, the weights re-decoded from the
		// unchanged weight DCT symbols, accepted while J drops): 0 = off, 1 = on the 2 best final candidates, 2 = also on the top-k candidates before RDOQ.
		uint32_t m_endpoint_snap = 1;
		// m_exact_endpoint_ref: the endpoint DPCM reference (of the coder's 32 reuse positions) is chosen by the exact model price instead of the coder's
		// Gaussian estimate (the row coder follows at RDO levels > 0 only). Full arith and hybrid profiles; not used by the full ZStd profile, whose coder
		// keeps its own (Gaussian) choice.
		bool m_exact_endpoint_ref = true;
		// m_dpcm_weight_rd: for top-k candidates the coder would DPCM-code: an exact weight refit (no weight DCT round trip) and RD steps of each weight
		// toward its DPCM predecessor.
		bool m_dpcm_weight_rd = true;
		// m_endpoint_refit: before the final snapping, least-squares endpoints for the 2 best candidates' final (RD'd) weights (1 partition; DCT-coded
		// blocks: weights re-decoded from their unchanged symbols with the new endpoints; blocks the coder would DPCM-code: weights fixed); kept if J drops.
		bool m_endpoint_refit = true;
		// m_dc_rdoq: RD quantization of the weight DCT also steps the DC (mean) symbol by +-1 while J drops.
		bool m_dc_rdoq = true;
		// m_snap_dpcm: endpoint snapping of candidates the coder would DPCM-code keeps their weights exactly (drops the weight DCT symbols) instead of
		// re-decoding them through the DCT; also snaps the DPCM-weight-RD candidates. 0 = off, 1 = on, 2 = also re-runs the DPCM weight RD after a snap.
		// (It modifies snapping, so it has no effect with m_endpoint_snap 0.)
		uint32_t m_snap_dpcm = 2; // default 2 (user decision 2026-10-05, from the independent benchmark: about -0.4% / -0.6% size at equal HVS-M / deblocking-aware quality)

		void clear() { *this = xuastc_ldr_rdo_tuning(); }

		// Name-based access: returns false for an unknown name (or a non-finite value). set_value() clamps to the value's range.
		bool set_value(const char* pName, double v);
		bool get_value(const char* pName, double& v) const;
		static uint32_t get_num_values();
		static const char* get_value_name(uint32_t index); // nullptr if index >= get_num_values()

		// Clamps every value to its range; non-finite values are replaced by the defaults.
		void sanitize();

		// A JSON object of every value, e.g. {"lambda_scale":1,"seam_weight":0.5,...}
		std::string get_json() const;

		// Debug output, one value per line: <pPrefix><name>: <value> <changed from the default>
		void debug_print(const char* pPrefix) const;
	};

	struct astc_ldr_encode_config
	{
		astc_ldr_encode_config()
		{
		}

		void clear()
		{
			*this = astc_ldr_encode_config();
		}
				
		// ASTC LDR block dimensions. Must be a valid ASTC block dimension. Any supported from 4x4-12x12, including unequal dimensions.
		uint32_t m_astc_block_width = 6;
		uint32_t m_astc_block_height = 6;

		// If true, the encoder assumes all ASTC blocks will be decompressed using sRGB vs. LDR8 mode. This corresponds to astcenc's -cs vs. cl color profiles.
		// This should match how the texture is later decoded by the GPU for maximum quality. This bit is stored into the output file.
		// Also selects sRGB <-> linear transfer vs. direct linear-space processing for pre-compression sharpening (m_sharpen_flag).
		bool m_astc_decode_mode_srgb = true;

		// If true, trade off some compression (3-10%) for faster decompression.
		// If false, favor highest compression, but slower decompression.
		//bool m_use_faster_format = true;
		
		basist::astc_ldr_t::xuastc_ldr_syntax m_compressed_syntax = basist::astc_ldr_t::xuastc_ldr_syntax::cFullArith;

		// Encoder CPU effort vs. quality. [0,10], higher=better.
		// 0=extremely fast (legacy cBasisU has no subsets except 4x4 bc7f->ASTC; default cAuto/cASTCG encodes natively)
		// 1=first 2 subset effort level
		// 10=extremely high CPU requirements. 
		uint32_t m_effort_level = 3;

		// Weight grid DCT quality [1,100] - higher=better quality (JPEG-style).
		float m_dct_quality = 85;
		
		// true=use weight grid DCT, false=always use DPCM
		bool m_use_dct = false;

		// Channel weights used to compute RGBA colorspace L2 errors. Must be >= 1.
		uint32_t m_comp_weights[4] = { 1, 1, 1, 1 };

		// If true, try encoding blurred blocks, in addition to unblurred, for superpass 1 and 2. 
		// Higher quality, but massively slower and not yet tuned/refined.
		bool m_block_blurring_p1 = false, m_block_blurring_p2 = false;
				
		// If true, no matter what effort level subset usage will be disabled.
		bool m_force_disable_subsets = false;
		
		// If true, no matter what effort level RGB dual plane usage will be disabled.
		bool m_force_disable_rgb_dual_plane = false;

		bool m_use_astcg = false;
		bool m_use_astcf = false;
		bool m_merge_basisu_into_output = false;
		bool m_astcg_astcf_watchdog = true;
		// Permit faster non-4-wide astcg ISA backends (8-wide AVX2 on AVX2 CPUs, or legacy 1-wide scalar
		// cSimdISAScalar1x in scalar/-no_simd mode) (default: false).
		// NOTE: Enabling this permits outputs that are NOT bit-exact (NOT cross-ISA deterministic) versus the default
		// internal 4-way deterministic paths (SSE4.1 / NEON / WASM SIMD128 / 4-wide SSE4.1 scalar emulation).
		bool m_allow_non_deterministic = false;
				
		// If true, the encoder's deblocking passes (SCD - stochastic coordinate descent) are enabled.
		bool m_scd_enabled = false;
		// When m_scd_enabled is true: whether or not a CPU/GPU postfilter will be applied to the output.
		bool m_scd_will_postfilter = true; 
		bool m_scd_preserve_chroma = true; // if true, the SCD passes will add in chroma (CbCr) error into the composite metric
		uint32_t m_num_scd_passes = 12; // [4,256] (clamped automatically), higher=better quality, but slower.
				
		bool m_sharpen_flag = false;
		float m_sharpen_amount = SHARPEN_AMOUNT_DEF;
		float m_sharpen_sigma = SHARPEN_SIGMA_DEF;
				
		bool m_try_simplified_latent_configs = false;

		// If true (the default, like XUBC7's pack_options::m_self_validate), after coding each level the encoder decodes the data it just produced (through the
		// transcoder's XUASTC LDR row-range decoder) and verifies the level header round-trips and every decoded block packs to the same physical ASTC block as
		// the coded block; any mismatch fails the encode. Cheap (~0.25-1.3% of encode time; about twice that for striped levels, which are validated per stripe and end to end). Never changes the output.
		bool m_self_validate = true;

		// All three profiles, weight grid DCT on (quality < 100), no RDO level: DPCM-coded weights are refit to the block's endpoints (polished from
		// the weight DCT round-trip weights, kept only if the block's error drops), since the DCT isn't sent for these blocks. Hybrid and full ZStd:
		// the blocks their fixed DCT/DPCM rule sends to DPCM. Arith: every weight-coded block is refit before the DPCM option is priced; the
		// unchanged DCT price is compared with that DPCM price, and a block that is DCT coded keeps its round-trip weights. Encoder only (the
		// decoder reads the DPCM weights as before). false = the earlier output. (LRDO, m_rdo_level > 0, does its own weight refits and is unaffected.)
		bool m_dpcm_weight_refit = true;

		// Striped levels (on by default, all three profiles). If m_max_stripes >= 2, each level that is large enough (see xuastc_ldr_calc_num_stripes()
		// in basisu_astc_ldr_encode.cpp) is split into up to m_max_stripes [2,16] horizontal stripes of block rows that can be decoded independently.
		// Small levels are never split automatically (and levels with <= 64 blocks never are, not even with m_force_stripes). 0 or 1 disables striping (m_force_stripes is then ignored).
		// A level that isn't split is a legacy blob, or with m_model_priming a 1-stripe container (unless it has fewer than 3 blocks).
		// Striped: the levels of every profile (m_compressed_syntax: full arith, hybrid and full ZStd; a full ZStd level that isn't split is a legacy blob, it's
		// never primed). The small levels hybrid/full ZStd switch to full arith (<= 64 blocks) never are. 0 or 1 makes full ZStd output exactly as before
		// stripes existed (older transcoders can decode it).
		uint32_t m_max_stripes = DEFAULT_MAX_STRIPES;

		// If non-zero (a standard user override, default 0), every level m_max_stripes applies to (see above) uses exactly this many stripes (clamped to 16
		// and to the level's block rows, and to what the stripe seam rule allows), overriding the automatic count from m_max_stripes, but ignored if m_max_stripes < 2 (striping disabled).
		// 1 = never split. Levels with <= 64 blocks are never split.
		uint32_t m_force_stripes = 0;

		// If true (the default), the stripes of a striped level (all three profiles) are coded in parallel on the job pool passed to compress_image() (when it
		// has more than one thread), and so are the full ZStd profile's per-level Zstd frames (one job per stream; the hybrid profile's side-stream frames are
		// always compressed one after another). false codes / compresses them one after another on the calling thread (a development/debugging option). The
		// output is identical either way.
		bool m_parallel_stripes = true;

		// Arith model priming (on by default): every level of full arith and hybrid files (hybrid files' small levels coded as full arith too). Every such
		// level is written as a striped
		// container with primed models (basist::astc_ldr_t::XUASTC_LDR_STRIPES_FLAG_PRIMED_MODELS): each stripe's arith models start from a built-in prior
		// instead of from flat counts, which makes the level smaller (most of all striped and small levels). Priming can change the encoder's DCT-vs-DPCM and
		// reuse choices (they're priced with the models), but the decoded image is the same, up to the known SIMD vs. scalar IDCT rounding difference (exact
		// on the SIMD transcoder paths, which basisu -unpack and the encoder's self-validation use). A level that
		// isn't split is a 1-stripe container, except tiny levels (fewer than 3 blocks, see XUASTC_LDR_MIN_PRIMED_LEVEL_BLOCKS in basisu_astc_ldr_encode.cpp),
		// which stay legacy (unprimed) blobs. false: unprimed models: legacy blobs, and unprimed containers for levels split into stripes (m_max_stripes < 2
		// too gives files that released transcoders can decode). Full ZStd files never use it.
		bool m_model_priming = true;

		// Tuned Zstd compression (on by default): the Zstd streams of hybrid levels (side streams) and full ZStd levels are compressed with a minimum
		// match length of 6 (ZSTD_c_minMatch, at the usual Zstd level), which makes them smaller (about 1.4% of the hybrid side streams' Zstd bytes and 2.2% of
		// the full ZStd profile's at level 9, 0.45% at level 19) and compresses faster. The frames are standard Zstd frames: the decoder (any version) and
		// the decoded image are unchanged; only the Zstd bytes differ. false: zstd's default settings for the level (the output of earlier encoders).
		// Full arith levels have no Zstd streams and are unaffected.
		bool m_tuned_zstd = true;

		// XUASTC LDR RDO level (the lossy RDO supercompressor, "LRDO", basisu_astc_ldr_lrdo.inl): 0 = off (the default: output unchanged), 1-100 = strength
		// (higher = smaller files, more distortion). Used by all profiles (cFullArith, cHybridArithZStd, cFullZStd; the small levels of hybrid and full ZStd
		// files that are coded as full arith, <= 64 blocks, use it as full arith levels do). Ignored when LRDO isn't compiled in (see
		// is_xuastc_ldr_rdo_supported()): silently here, basis_compressor prints the warning. When used it runs after SCD. Its low-level tuning:
		// m_rdo_tuning.
		uint32_t m_rdo_level = 0;
		xuastc_ldr_rdo_tuning m_rdo_tuning;

		// Plain ASTC LDR output: the caller only wants the ASTC blocks (compress_image()'s coded_blocks), not a
		// XUASTC LDR file. compress_image() then stops after the encode + SCD stage (no XUASTC supercompressor runs; comp_data is left empty) and returns
		// each block's chosen candidate, after the ASTC LZ-RDO stage when m_rdo_level > 0 (basisu_astc_ldr_lzrdo.inl). When m_rdo_level == 0, SCD is off,
		// and m_use_astcg is set, basis_compressor dispatches to compress_image_plain_astc_full() instead (full 2D ASTC LDR mode). false (the default) = unchanged.
		bool m_plain_astc_output = false;

		// Plain ASTC LZ-RDO (m_plain_astc_output, m_rdo_level > 0): the Zstd level its rate model assumes (that level's min match and window, from Zstd's
		// parameter tables). basis_compressor passes basis_compressor_params::m_lz_rdo_zstd_level when it's >= 0 (a caller that applies its own Zstd,
		// e.g. basisu_pack), else the KTX2 Zstd supercompression level (m_ktx2_zstd_supercompression_level) for Zstd-supercompressed KTX2 output, else 6
		// (no Zstd in the file: the stage still runs and models Zstd's level 6, as the user may compress the output later with Zstd or Deflate). Same
		// meaning as ZSTD_compress()'s level (0 = 3, < 0 fast, > 22 = 22). Unused by XUASTC LDR output.
		int m_lz_rdo_zstd_level = 6;

		// Plain ASTC LDR LZ-RDO (m_rdo_level > 0) with astcg selected (m_use_astcg): also offer the full 2D ASTC LDR (astcg) encoder's blocks as
		// whole-block candidates (up to lzrdo::cFullCandsK per block, compile time), not only XUASTC LDR subset blocks. Ignored otherwise.
		bool m_lz_rdo_full_cands = true;

		int m_debug_block_x = -1, m_debug_block_y = -1;
				
		bool m_debug_images = false;
		bool m_debug_output = false;
		bool m_status_output = false;
		bool m_debug_output_image_metrics = true;
		int m_use_fast_metrics = -1;
		bool m_verify_fast_metrics = false;

		std::string m_debug_file_prefix;

		void debug_print() const
		{
			fmt_debug_printf("ASTC block dimensions: {}x{}\n", m_astc_block_width, m_astc_block_height);
			fmt_debug_printf("ASTC decode profile mode sRGB: {}\n", m_astc_decode_mode_srgb);
			const char* pSyntax_name = "Unknown";
			switch (m_compressed_syntax)
			{
			case basist::astc_ldr_t::xuastc_ldr_syntax::cFullArith: pSyntax_name = "Arithmetic"; break;
			case basist::astc_ldr_t::xuastc_ldr_syntax::cHybridArithZStd: pSyntax_name = "Hybrid"; break;
			case basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd: pSyntax_name = "Zstd"; break;
			default: break;
			}
			fmt_debug_printf("Syntax: {} ({})\n", pSyntax_name, (uint32_t)m_compressed_syntax);
			fmt_debug_printf("Effort level: {}\n", m_effort_level);
			fmt_debug_printf("Use DCT: {}\n", m_use_dct);
			fmt_debug_printf("DCT quality level (1-100): {}\n", m_dct_quality);
			fmt_debug_printf("Comp weights: {} {} {} {}\n", m_comp_weights[0], m_comp_weights[1], m_comp_weights[2], m_comp_weights[3]);
			fmt_debug_printf("Block blurring: {} {}\n", m_block_blurring_p1, m_block_blurring_p2);
			fmt_debug_printf("Force disable subsets: {}\n", m_force_disable_subsets);
			fmt_debug_printf("Force disable RGB dual plane: {}\n", m_force_disable_rgb_dual_plane);

			fmt_debug_printf("\nRDO level (LRDO): {}\n", m_rdo_level);
			fmt_debug_printf("Plain ASTC output: {}\n", m_plain_astc_output);
			fmt_debug_printf("Plain ASTC LZ-RDO Zstd level: {}\n", m_lz_rdo_zstd_level);
			// Plain ASTC LZ-RDO full-spec ASTC candidates only apply when writing plain ASTC with RDO > 0 and astcg enabled
			// (astcf/basisu only emit blocks inside the XUASTC LDR subset).
			const char* pFull_cands_status = "disabled (XUASTC-subset candidates only)";
			if (!m_plain_astc_output)
				pFull_cands_status = "n/a (XUASTC mode, not plain ASTC)";
			else if (m_rdo_level == 0)
				pFull_cands_status = "n/a (RDO level is 0)";
			else if (BASISU_SUPPORT_XUASTC_LDR_LRDO == 0)
				pFull_cands_status = "n/a (LRDO compiled out)";
			else if (!m_lz_rdo_full_cands)
				pFull_cands_status = "disabled (XUASTC-subset candidates only)";
			else if (!m_use_astcg)
				pFull_cands_status = "inactive (requires astcg encoder)";
			else
				pFull_cands_status = "active (using full ASTC spec candidates for LZ-RDO)";
			fmt_debug_printf("Plain ASTC LZ-RDO full-spec candidates (m_lz_rdo_full_cands={}): {}\n",
				m_lz_rdo_full_cands, pFull_cands_status);

			fmt_debug_printf("m_use_astcg: {}\n", m_use_astcg);
			fmt_debug_printf("m_use_astcf: {}\n", m_use_astcf);
			fmt_debug_printf("m_merge_basisu_into_output: {}\n", m_merge_basisu_into_output);
			fmt_debug_printf("m_astcg_astcf_watchdog: {}\n", m_astcg_astcf_watchdog);
			fmt_debug_printf("m_allow_non_deterministic: {}\n", m_allow_non_deterministic);

			fmt_debug_printf("m_scd_enabled: {}\n", m_scd_enabled);
			fmt_debug_printf("m_scd_will_postfilter: {}\n", m_scd_will_postfilter);
			fmt_debug_printf("m_num_scd_passes: {}\n", m_num_scd_passes);
			fmt_debug_printf("m_scd_preserve_chroma: {}\n", m_scd_preserve_chroma);
			
			fmt_debug_printf("m_sharpen_flag: {}\n", m_sharpen_flag);
			fmt_debug_printf("m_sharpen_amount: {}\n", m_sharpen_amount);
			fmt_debug_printf("m_sharpen_sigma: {}\n", m_sharpen_sigma);
									
			fmt_debug_printf("m_try_simplified_latent_configs: {}\n", m_try_simplified_latent_configs);
			fmt_debug_printf("m_self_validate: {}\n", m_self_validate);
			fmt_debug_printf("m_dpcm_weight_refit: {}\n", m_dpcm_weight_refit);
			fmt_debug_printf("m_max_stripes: {}, m_force_stripes: {}, m_model_priming: {}\n", m_max_stripes, m_force_stripes, m_model_priming);
			fmt_debug_printf("m_parallel_stripes: {}\n", m_parallel_stripes);
			fmt_debug_printf("m_tuned_zstd: {}\n", m_tuned_zstd);

			fmt_debug_printf("m_debug_block_x/m_debug_block_y: {}x{}\n", m_debug_block_x, m_debug_block_y);

			fmt_debug_printf("m_debug_images: {}\n", m_debug_images);
		}
	};

	bool compress_image(
		const image& orig_img, uint8_vec &comp_data, vector2D<astc_helpers::log_astc_block>& coded_blocks,
		const astc_ldr_encode_config& global_cfg,
		job_pool& job_pool);

	// Vanilla plain ASTC LDR encoding (4x4-12x12) using astcg in full 2D ASTC LDR mode
	// (up to 4 partitions, mixed CEMs, multi-partition dual plane, CEM 1/5, suboptimal CEMs).
	// Caller-guaranteed plain ASTC with LRDO == 0 and SCD off; no XUASTC data, no LZ-RDO/SCD/DCT/sharpening/merging.
	// Watchdog (astcg -> astcf) follows global_cfg.m_astcg_astcf_watchdog (default true; disableable by caller).
	bool compress_image_plain_astc_full(
		const image& orig_img,
		vector2D<astc_helpers::log_astc_block>& coded_blocks,
		const astc_ldr_encode_config& global_cfg,
		job_pool& job_pool);

	// INTERNAL ONLY (not part of the public API; may change without notice). Extra full ASTC candidates per block (astcg ranks 1..K-1; rank 0 is
	// the block in coded_blocks): block bi's m_counts[bi] candidates start at m_blocks[bi * m_stride].
	struct full_cand_extras
	{
		uint32_t m_stride = 0;
		basisu::vector<astc_helpers::log_astc_block> m_blocks;
		basisu::vector<uint8_t> m_counts;

		const astc_helpers::log_astc_block* get(uint32_t bi, uint32_t& n) const { n = m_counts[bi]; return m_blocks.data() + (size_t)bi * m_stride; }
	};

	// INTERNAL ONLY (not part of the public API; may change without notice). Produces full 2D ASTC LDR blocks without the LRDO==0 / SCD==false
	// public contract. Used by compress_image_plain_astc_full() (for_lzrdo=false) and plain-ASTC LZ-RDO full candidates (for_lzrdo=true).
	// pExtras (for_lzrdo only, may be nullptr): when max_cands > 1, receives up to max_cands - 1 extra astcg candidates per block (capped by memory).
	// Caller MUST NOT invoke from inside a job_pool worker (no nested job_pool).
	bool compress_image_plain_astc_full_internal(
		const image& orig_img,
		vector2D<astc_helpers::log_astc_block>& coded_blocks,
		const astc_ldr_encode_config& global_cfg,
		job_pool& job_pool,
		bool for_lzrdo,
		full_cand_extras* pExtras = nullptr,
		uint32_t max_cands = 1);

	void downsample_weight_residual_grid(
		const float* pMatrix_weights,
		uint32_t bx, uint32_t by,		// source/from dimension (block size)
		uint32_t wx, uint32_t wy,		// dest/to dimension (grid size)
		const int* pSrc_weights,	// these are dequantized weights, NOT ISE symbols, [by][bx]
		float* pDst_weights);			// [wy][wx]

} // namespace astc_ldr
} // namespace basisu


