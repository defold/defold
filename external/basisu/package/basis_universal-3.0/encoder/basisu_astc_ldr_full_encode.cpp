// File: basisu_astc_ldr_full_encode.cpp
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
#include "basisu_enc.h"
#include "basisu_astc_ldr_encode.h"
#include "basisu_astc_ldr_common.h"
#include "basisu_astc_ldr_fencode.h"
#include "basisu_astc_ldr_gencode.h"
#include "basisu_metrics_fast.h"

#include <atomic>
#include <cfloat>
#include <cmath>
#include <memory>
#include <new>

namespace basisu {
namespace astc_ldr {

namespace {

const uint32_t PLAIN_ASTC_FULL_MAX_WIDTH = 65535u;
const uint32_t PLAIN_ASTC_FULL_MAX_HEIGHT = 65535u;

static inline uint64_t weighted_color_error(const color_rgba& a, const color_rgba& b, const uint32_t cw[4])
{
	const int dr = (int)a.r - (int)b.r;
	const int dg = (int)a.g - (int)b.g;
	const int db = (int)a.b - (int)b.b;
	const int da = (int)a.a - (int)b.a;
	return (uint64_t)(dr * dr) * cw[0] +
		(uint64_t)(dg * dg) * cw[1] +
		(uint64_t)(db * db) * cw[2] +
		(uint64_t)(da * da) * cw[3];
}

// Keep in sync with init_astcf_enc_context() in encoder/basisu_astc_ldr_encode.cpp.
static bool init_astcf_watchdog_context(
	std::unique_ptr<astc_ldrf::subset_enc_context>& pAstcf_ctx,
	std::unique_ptr<astc_ldr::partitions_data>& pPart_data_p2,
	std::unique_ptr<astc_ldr::partitions_data>& pPart_data_p3,
	uint32_t block_width, uint32_t block_height,
	bool has_alpha,
	uint32_t effort,
	const astc_ldr_encode_config& global_cfg,
	bool& out_use_subsets)
{
	out_use_subsets = false;

	// Heap-allocate subset_enc_context (>20 KiB) to avoid MSVC /analyze C6262 and WASI stack pressure.
	pAstcf_ctx.reset(new (std::nothrow) astc_ldrf::subset_enc_context);
	if (!pAstcf_ctx)
	{
		fmt_error_printf("compress_image_plain_astc_full: out of memory allocating astcf watchdog context!\n");
		return false;
	}

	const uint32_t total_block_pixels = block_width * block_height;
	uint32_t max_subsets = 1u;
	bool use_subsets = false;
	const float var_thresh_2subsets = squaref(6.0f);
	const float var_thresh_3subsets = squaref(6.0f);
	uint32_t num_subset_carriers = 1u, num_subset_pats = 1u;
	uint32_t dot_thresh_fract_index_2subsets = 0u;

	const bool weight_polishing = (effort >= 2u);
	const float feffort_level = (float)effort * (1.0f / 10.0f);
	const uint32_t num_candidates = has_alpha
		? (uint32_t)clamp<int>((int)std::round(lerp(16.0f, 48.0f, feffort_level)), 1, 64)
		: (uint32_t)clamp<int>((int)std::round(lerp(1.0f, 48.0f, feffort_level)), 1, 64);

	if (effort > 0u)
	{
		if (total_block_pixels <= 25u)
		{
			num_subset_carriers = (uint32_t)clamp<int>((int)std::round(lerp(1.0f, 2.0f, feffort_level)), 1, 3);
			num_subset_pats = (uint32_t)clamp<int>((int)std::round(lerp(1.0f, 6.0f, feffort_level)), 1, 16);
		}
		else
		{
			num_subset_carriers = (uint32_t)clamp<int>((int)std::round(lerp(1.0f, 3.0f, feffort_level)), 1, 3);
			num_subset_pats = (uint32_t)clamp<int>((int)std::round(lerp(1.0f, 16.0f, feffort_level)), 1, 16);
		}

		if (effort == 8u)
			dot_thresh_fract_index_2subsets = 1u;
		else if (effort == 9u)
			dot_thresh_fract_index_2subsets = 2u;
		else if (effort >= 10u)
			dot_thresh_fract_index_2subsets = 3u;

		use_subsets = (num_subset_carriers > 0u) && (num_subset_pats > 0u);
		if (use_subsets)
			max_subsets = (effort > 1u) ? 3u : 2u;
	}

	if (global_cfg.m_force_disable_subsets)
		use_subsets = false;

	const astc_helpers::decode_mode dec_mode = global_cfg.m_astc_decode_mode_srgb
		? astc_helpers::cDecodeModeSRGB8
		: astc_helpers::cDecodeModeLDR8;

	bool status = astc_ldrf::init_single_subset_context(
		*pAstcf_ctx, block_width, block_height, dec_mode,
		global_cfg.m_comp_weights,
		num_candidates, 2u, global_cfg.m_force_disable_rgb_dual_plane, has_alpha, weight_polishing);

	if (effort <= 6u)
	{
		pAstcf_ctx->m_higher_effort_bc = false;
		pAstcf_ctx->m_try_base_ofs = false;
	}

	if (status && use_subsets)
	{
		// Heap-allocate partitions_data (~156 KiB each) to avoid stack overflow on WASM / C6262.
		pPart_data_p2.reset(new (std::nothrow) astc_ldr::partitions_data);
		pPart_data_p3.reset(new (std::nothrow) astc_ldr::partitions_data);
		if (!pPart_data_p2 || !pPart_data_p3)
		{
			fmt_error_printf("compress_image_plain_astc_full: out of memory allocating astcf watchdog partition tables!\n");
			return false;
		}

		// Matches BASISU_USE_LSH2 == 1 / BASISU_USE_LSH3 == 1 in basisu_astc_ldr_encode.cpp.
		pPart_data_p2->init(2u, block_width, block_height, false, true);
		pPart_data_p3->init(3u, block_width, block_height, false, true);

		status = astc_ldrf::init_multi_subset_context(
			*pAstcf_ctx, max_subsets, num_subset_carriers, num_subset_pats,
			var_thresh_2subsets, dot_thresh_fract_index_2subsets, var_thresh_3subsets,
			pPart_data_p2.get(), pPart_data_p3.get());

		if (effort <= 2u)
			pAstcf_ctx->m_use_method2 = false;
	}

	if (!status)
		return false;

	out_use_subsets = use_subsets;
	return true;
}

// Release-safe full 2D ASTC LDR validation for an astcg block:
// checks LDR/structural/BISE bounds before pack_astc_block(), verifies physical block match and canonical
// unpack->repack round-trip, and optionally verifies exact decode_block(unpacked) weighted SSE parity.
static bool is_valid_astcg_full_block(
	const astcg::block_encode_result& res,
	const color_rgba* pBlock_pixels,
	uint32_t block_width, uint32_t block_height, uint32_t total_block_pixels,
	const uint32_t comp_weights[4],
	astc_helpers::decode_mode decode_mode,
	double max_wsse_bound,
	bool check_decode_wsse,
	uint64_t& out_wsse)
{
	const astc_helpers::log_astc_block& log_blk = res.m_log_block;

	// 1. Pre-guards for LDR-only, non-rank, WSSE bounds, and pack_astc_block() Debug asserts.
	if (log_blk.m_error_flag || log_blk.m_solid_color_flag_hdr || (log_blk.m_user_mode != 0))
		return false;

	if (!std::isfinite(res.m_wsse) || (res.m_wsse < 0.0) || (res.m_wsse > max_wsse_bound))
		return false;

	if (log_blk.m_dual_plane)
	{
		if (log_blk.m_solid_color_flag_ldr || (log_blk.m_color_component_selector > 3u) || (log_blk.m_num_partitions > 3u))
			return false;
	}
	else if (log_blk.m_color_component_selector != 0u)
	{
		return false;
	}

	// 2. Structural & per-symbol BISE bounds before pack_astc_block() (prevents OOB reads in Release).
	if (log_blk.m_solid_color_flag_ldr)
	{
		if (log_blk.m_uses_suboptimal_cem_encoding)
			return false;
		for (uint32_t c = 0; c < 4u; c++)
		{
			if ((log_blk.m_solid_color[c] >> 8) != (log_blk.m_solid_color[c] & 0xFF))
				return false;
		}
	}
	else
	{
		const uint32_t num_parts = log_blk.m_num_partitions;
		const uint32_t gw = log_blk.m_grid_width;
		const uint32_t gh = log_blk.m_grid_height;

		if ((num_parts < 1u) || (num_parts > astc_helpers::MAX_PARTITIONS))
			return false;
		if ((gw < 2u) || (gw > block_width) || (gh < 2u) || (gh > block_height))
			return false;

		if (num_parts == 1u)
		{
			if ((log_blk.m_partition_id != 0u) || log_blk.m_uses_suboptimal_cem_encoding)
				return false;
		}
		else if (log_blk.m_partition_id >= astc_helpers::NUM_PARTITION_PATTERNS)
		{
			return false;
		}

		// ISE range bounds MUST precede get_ise_levels() (no XUASTC trial-mode lookup in full mode).
		if ((log_blk.m_endpoint_ise_range < astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE) ||
			(log_blk.m_endpoint_ise_range > astc_helpers::LAST_VALID_ENDPOINT_ISE_RANGE) ||
			(log_blk.m_weight_ise_range > astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE))
			return false;

		// Check is_cem_ldr() BEFORE get_num_cem_values() (is_cem_ldr safely rejects HDR and >15).
		uint32_t total_cem_vals = 0u;
		for (uint32_t p = 0; p < num_parts; p++)
		{
			const uint32_t cem = log_blk.m_color_endpoint_modes[p];
			if (!astc_helpers::is_cem_ldr(cem))
				return false;
			total_cem_vals += astc_helpers::get_num_cem_values(cem);
		}

		const uint32_t total_grid_weights = (log_blk.m_dual_plane ? 2u : 1u) * gw * gh;
		if ((total_cem_vals > astc_helpers::MAX_ENDPOINT_VALS) || (total_grid_weights > astc_helpers::MAX_GRID_WEIGHTS))
			return false;

		const uint32_t ep_levels = astc_helpers::get_ise_levels(log_blk.m_endpoint_ise_range);
		for (uint32_t i = 0; i < total_cem_vals; i++)
		{
			if (log_blk.m_endpoints[i] >= ep_levels)
				return false;
		}

		const uint32_t wt_levels = astc_helpers::get_ise_levels(log_blk.m_weight_ise_range);
		for (uint32_t i = 0; i < total_grid_weights; i++)
		{
			if (log_blk.m_weights[i] >= wt_levels)
				return false;
		}
	}

	// 3. Physical ASTC pack check (enforces full spec layout, CEM contiguity, weight/endpoint bit budgets).
	astc_helpers::astc_block packed_check;
	if (!astc_helpers::pack_astc_block(packed_check, log_blk))
		return false;

	if (memcmp(&packed_check, &res.m_phys_block, sizeof(packed_check)) != 0)
		return false;

	// 4. Canonical physical round-trip check (unpack -> repack identical, and no stale suboptimal-CEM flag).
	astc_helpers::log_astc_block unpacked;
	if (!astc_helpers::unpack_block(&packed_check, unpacked, block_width, block_height))
		return false;

	if (unpacked.m_uses_suboptimal_cem_encoding != log_blk.m_uses_suboptimal_cem_encoding)
		return false;

	astc_helpers::astc_block repacked;
	if (!astc_helpers::pack_astc_block(repacked, unpacked))
		return false;

	if (memcmp(&repacked, &packed_check, sizeof(repacked)) != 0)
		return false;

	// 5. Decode the unpacked physical bitstream and verify exact weighted SSE parity.
	const uint64_t wsse_u64 = (uint64_t)std::llround(res.m_wsse);
	if (check_decode_wsse)
	{
		color_rgba dec_block_pixels[astc_helpers::MAX_BLOCK_PIXELS];
		if (!astc_helpers::decode_block(unpacked, dec_block_pixels, block_width, block_height, decode_mode))
			return false;

		uint64_t check_err = 0ULL;
		for (uint32_t i = 0; i < total_block_pixels; i++)
			check_err += weighted_color_error(dec_block_pixels[i], pBlock_pixels[i], comp_weights);

		if (wsse_u64 != check_err)
			return false;

		out_wsse = check_err;
	}
	else
	{
		out_wsse = wsse_u64;
	}

	return true;
}

// Runs single-block astcf watchdog fallback/probe directly via public astc_ldrf APIs (pAll_candidates = nullptr).
static bool run_astcf_single_block(
	const astc_ldrf::subset_enc_context& astcf_ctx,
	astc_ldrf::subset_enc_thread_context& astcf_thread_ctx,
	bool astcf_use_subsets,
	const color_rgba* pBlock_pixels,
	uint32_t block_width, uint32_t block_height, uint32_t total_block_pixels,
	const uint32_t comp_weights[4],
	astc_helpers::decode_mode decode_mode,
	astc_helpers::log_astc_block& out_lblock,
	uint64_t& out_wsse)
{
	out_lblock.clear();

	// Passing pAll_candidates = nullptr avoids candidate-vector allocation and returns out_lblock already in ISE space
	// (m_user_mode == 0; verified at basisu_astc_ldr_fencode.cpp:4052, 4883, 5380 and solid/error returns 3942, 4008).
	const double astcf_err = astcf_use_subsets
		? astc_ldrf::compress_block_subsets(astcf_ctx, astcf_thread_ctx, (const uint8_t*)pBlock_pixels, out_lblock, nullptr)
		: astc_ldrf::compress_single_subset(astcf_ctx, (const uint8_t*)pBlock_pixels, out_lblock, nullptr, false);

	// Reject only non-finite or DBL_MAX failure sentinels. Do NOT reject astcf_err < 0:
	// compress_single_subset() returns -1.0 on valid success at effort 0 opaque (always_compute_error == false, 1 candidate).
	if (!std::isfinite(astcf_err) || (astcf_err >= DBL_MAX))
		return false;

	// Defense-in-depth LDR/ISE pre-check and physical ASTC pack verification before accepting the block.
	if (out_lblock.m_error_flag || out_lblock.m_solid_color_flag_hdr || (out_lblock.m_user_mode != 0))
		return false;

	astc_helpers::astc_block packed_check;
	if (!astc_helpers::pack_astc_block(packed_check, out_lblock))
		return false;

	color_rgba dec_block_pixels[astc_helpers::MAX_BLOCK_PIXELS];
	if (!astc_helpers::decode_block(out_lblock, dec_block_pixels, block_width, block_height, decode_mode))
		return false;

	uint64_t total_err = 0ULL;
	for (uint32_t i = 0; i < total_block_pixels; i++)
		total_err += weighted_color_error(dec_block_pixels[i], pBlock_pixels[i], comp_weights);

	out_wsse = total_err;
	return true;
}

static bool debug_check_plain_astc_full_blocks(
	const image& orig_img,
	const vector2D<astc_helpers::log_astc_block>& coded_blocks,
	const astc_ldr_encode_config& global_cfg,
	astc_helpers::decode_mode decode_mode)
{
	if (!global_cfg.m_debug_output && !global_cfg.m_debug_images)
		return true;

	const uint32_t width = orig_img.get_width();
	const uint32_t height = orig_img.get_height();
	const uint32_t block_width = global_cfg.m_astc_block_width;
	const uint32_t block_height = global_cfg.m_astc_block_height;
	const uint32_t num_blocks_x = coded_blocks.get_width();
	const uint32_t num_blocks_y = coded_blocks.get_height();

	image coded_img;
	if (!coded_img.try_alloc(width, height))
	{
		fmt_error_printf("compress_image_plain_astc_full: out of memory allocating debug coded_img ({}x{})!\n", width, height);
		return false;
	}

	// Heap-allocate astcg::encode_stats (~28 KiB) strictly under m_debug_output (avoids C6262 and WASI stack pressure).
	std::unique_ptr<astcg::encode_stats> pStats;
	if (global_cfg.m_debug_output)
	{
		pStats.reset(new (std::nothrow) astcg::encode_stats);
		if (!pStats)
		{
			fmt_error_printf("compress_image_plain_astc_full: out of memory allocating debug encode_stats!\n");
			return false;
		}
		pStats->clear();
	}

	uint64_t non_subset_blocks = 0ULL;

	for (uint32_t by = 0; by < num_blocks_y; by++)
	{
		for (uint32_t bx = 0; bx < num_blocks_x; bx++)
		{
			const astc_helpers::log_astc_block& log_blk = coded_blocks(bx, by);

			color_rgba block_pixels[astc_helpers::MAX_BLOCK_PIXELS];
			if (!astc_helpers::decode_block(log_blk, block_pixels, block_width, block_height, decode_mode))
			{
				fmt_error_printf("compress_image_plain_astc_full: astc_helpers::decode_block() failed at ({},{})!\n", bx, by);
				return false;
			}

			const bool in_xuastc_decode_subset = astc_helpers::is_block_xuastc_ldr(log_blk);
			if (in_xuastc_decode_subset)
			{
				color_rgba block_pixels_alt[astc_helpers::MAX_BLOCK_PIXELS];
				if (!astc_helpers::decode_block_xuastc_ldr(log_blk, block_pixels_alt, block_width, block_height, decode_mode))
				{
					fmt_error_printf("compress_image_plain_astc_full: astc_helpers::decode_block_xuastc_ldr() failed at ({},{})!\n", bx, by);
					return false;
				}
				if (memcmp(block_pixels, block_pixels_alt, sizeof(color_rgba) * block_width * block_height) != 0)
				{
					fmt_error_printf("compress_image_plain_astc_full: decode_block_xuastc_ldr() pixel mismatch at ({},{})!\n", bx, by);
					return false;
				}
			}

			if (!in_xuastc_decode_subset || log_blk.m_uses_suboptimal_cem_encoding)
				non_subset_blocks++;

			if (pStats)
				pStats->accumulate(log_blk, true);

			coded_img.set_block_clipped(block_pixels, bx * block_width, by * block_height, block_width, block_height);
		}
	}

	if (global_cfg.m_debug_images)
	{
		save_png(global_cfg.m_debug_file_prefix + "coded_img.png", coded_img);
		debug_printf("Wrote coded_img.png\n");
	}

	if (global_cfg.m_debug_output)
	{
		if (pStats)
		{
			const uint64_t mp_dp_blocks = pStats->m_dp_subset_hist[1] + pStats->m_dp_subset_hist[2];
			fmt_debug_printf(
				"Plain ASTC full features: total={}, non_subset={}, 4part={}, mixed_cem={}, mp_dp={}, cem1={}, cem5={}, suboptimal_cem={}\n",
				pStats->m_total_blocks, non_subset_blocks, pStats->m_subset_hist[3],
				pStats->m_total_mixed_cem_blocks, mp_dp_blocks,
				pStats->m_cem_block_hist[astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS],
				pStats->m_cem_block_hist[astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS],
				pStats->m_total_suboptimal_cem_blocks);
			pStats->print_compact("astcg-full: ");
		}

		if (global_cfg.m_debug_output_image_metrics)
		{
			debug_printf("Orig image vs. coded img:\n");
			if (!print_ldr_image_metrics_maybe_fast(orig_img, coded_img, global_cfg.m_use_fast_metrics, global_cfg.m_verify_fast_metrics) &&
				(global_cfg.m_verify_fast_metrics || basisu_get_verify_fast_metrics()))
				return false;

			debug_printf("display_astc_statistics:\n");
			display_astc_statistics(coded_blocks, block_width, block_height, width, height, false);
		}
	}

	return true;
}

} // anonymous namespace

// Errors of the full encoder: stderr normally; for LZ-RDO full candidates (whose failure is not fatal: the level gets no full candidates) stdout
// warnings, with the message's "...compress_image_plain_astc_full...: " prefix replaced by an LZ-RDO one.
template <typename... Args>
static void full_enc_error(bool for_lzrdo, const char* pFmt, Args&&... args)
{
	if (!for_lzrdo)
	{
		fmt_error_printf(pFmt, std::forward<Args>(args)...);
		return;
	}
	std::string f(pFmt);
	const size_t p = f.find("compress_image_plain_astc_full");
	const size_t c = (p != std::string::npos) ? f.find(": ", p) : std::string::npos;
	if (c != std::string::npos)
		f.erase(0, c + 2);
	f.insert(0, "ASTC LDR LZ-RDO full ASTC candidates: ");
	fmt_warning_printf(f.c_str(), std::forward<Args>(args)...);
}

bool compress_image_plain_astc_full_internal(
	const image& orig_img,
	vector2D<astc_helpers::log_astc_block>& coded_blocks,
	const astc_ldr_encode_config& global_cfg,
	job_pool& job_pool,
	bool for_lzrdo,
	full_cand_extras* pExtras,
	uint32_t max_cands)
{
	coded_blocks.clear();
	if (pExtras)
	{
		pExtras->m_stride = 0;
		pExtras->m_blocks.clear();
		pExtras->m_counts.clear();
	}

	if ((!g_initialized) || (!global_cfg.m_plain_astc_output) || ((!for_lzrdo) && (pExtras)))
	{
		BASISU_ASSERT_CALLER_ERROR();
		full_enc_error(for_lzrdo, "astc_ldr::compress_image_plain_astc_full_internal: encoder not initialized or invalid caller parameters!\n");
		return false;
	}

	const uint32_t width = orig_img.get_width();
	const uint32_t height = orig_img.get_height();
	if ((width < 1u) || (width > PLAIN_ASTC_FULL_MAX_WIDTH) || (height < 1u) || (height > PLAIN_ASTC_FULL_MAX_HEIGHT))
	{
		BASISU_ASSERT_CALLER_ERROR();
		full_enc_error(for_lzrdo, "astc_ldr::compress_image_plain_astc_full: invalid image dimensions {}x{}!\n", width, height);
		return false;
	}

	const uint32_t block_width = global_cfg.m_astc_block_width;
	const uint32_t block_height = global_cfg.m_astc_block_height;
	if (!astc_helpers::is_valid_block_size(block_width, block_height))
	{
		BASISU_ASSERT_CALLER_ERROR();
		full_enc_error(for_lzrdo, "astc_ldr::compress_image_plain_astc_full: invalid ASTC block size {}x{}!\n", block_width, block_height);
		return false;
	}

	uint32_t comp_weights[4];
	for (uint32_t i = 0; i < 4u; i++)
	{
		comp_weights[i] = global_cfg.m_comp_weights[i];
		if ((comp_weights[i] < 1u) || (comp_weights[i] > 256u))
		{
			BASISU_ASSERT_CALLER_ERROR();
			full_enc_error(for_lzrdo, "astc_ldr::compress_image_plain_astc_full: m_comp_weights[] are out of range!\n");
			return false;
		}
	}

	const uint32_t total_block_pixels = block_width * block_height;
	const uint32_t num_blocks_x = (width + block_width - 1u) / block_width;
	const uint32_t num_blocks_y = (height + block_height - 1u) / block_height;
	const bool has_alpha = orig_img.has_alpha();

	const uint32_t effort = minimum<uint32_t>(global_cfg.m_effort_level, astcg::MAX_EFFORT);
	const astc_helpers::decode_mode decode_mode = global_cfg.m_astc_decode_mode_srgb
		? astc_helpers::cDecodeModeSRGB8
		: astc_helpers::cDecodeModeLDR8;

	astcg::encode_params ep;
	ep.init(block_width, block_height, effort);
	ep.m_decode_mode = decode_mode;
	for (uint32_t c = 0; c < 4u; c++)
		ep.m_chan_weights[c] = comp_weights[c];
	ep.m_xuastc_ldr_subset_only = false;
	ep.m_xuastc_rate_friendly = false;
	ep.m_allow_multi_partition = !global_cfg.m_force_disable_subsets;
	ep.m_max_partitions = global_cfg.m_force_disable_subsets ? 1u : 4u;
	ep.m_allow_rgb_dual_plane = !global_cfg.m_force_disable_rgb_dual_plane;
	ep.m_allow_non_deterministic = global_cfg.m_allow_non_deterministic;

	// LZ-RDO top-K full candidates: K_eff = min(K, 1 + budget / (blocks * 100 bytes)) (depends only on the block count: deterministic);
	// K_eff == 1 -> no extras (ep stays exactly as the single-candidate encode)
	const uint64_t total_blocks_u64 = (uint64_t)num_blocks_x * num_blocks_y;
	uint32_t num_extra_slots = 0;
	if ((pExtras) && (max_cands > 1u))
	{
		const uint64_t budget = astcg::DEFAULT_MAX_IMAGE_CANDIDATES_BYTES / 2u;
		const uint64_t k_cap = 1u + budget / (total_blocks_u64 * sizeof(astc_helpers::log_astc_block));
		const uint32_t k_eff = (uint32_t)minimum<uint64_t>(minimum<uint32_t>(max_cands, astcg::MAX_BLOCK_CANDIDATES), k_cap);
		if (k_eff > 1u)
		{
			num_extra_slots = k_eff - 1u;
			ep.m_max_candidates = k_eff;
			ep.m_candidate_dedup_mode = astcg::cCandDedupMode;
		}
		else if (global_cfg.m_debug_output)
			fmt_debug_printf("astcg full ASTC LZ-RDO candidates: memory cap leaves 1 candidate per block (no extras)\n");
	}

	if (!ep.validate())
	{
		full_enc_error(for_lzrdo, "astc_ldr::compress_image_plain_astc_full: invalid astcg::encode_params!\n");
		return false;
	}

	astcg::global_init();

	const bool watchdog_enabled = global_cfg.m_astcg_astcf_watchdog;
	// Unlike the XUASTC adapter, plain full mode never merges astcf, so Tier 2 is always enabled whenever the watchdog is on.
	const bool tier2_enabled = watchdog_enabled;
	const bool tier2b_enabled = tier2_enabled && (effort > 0u) && !global_cfg.m_force_disable_subsets;

	std::unique_ptr<astc_ldrf::subset_enc_context> pAstcf_ctx;
	std::unique_ptr<astc_ldr::partitions_data> pPart_data_p2;
	std::unique_ptr<astc_ldr::partitions_data> pPart_data_p3;
	bool astcf_use_subsets = false;

	if (watchdog_enabled)
	{
		if (!init_astcf_watchdog_context(pAstcf_ctx, pPart_data_p2, pPart_data_p3,
			block_width, block_height, has_alpha, effort, global_cfg, astcf_use_subsets))
		{
			full_enc_error(for_lzrdo, "astc_ldr::compress_image_plain_astc_full: failed initializing astcf watchdog context!\n");
			return false;
		}
	}

	if (!coded_blocks.try_resize(num_blocks_x, num_blocks_y))
	{
		full_enc_error(for_lzrdo, "astc_ldr::compress_image_plain_astc_full: out of memory allocating coded_blocks ({}x{} blocks)!\n", num_blocks_x, num_blocks_y);
		return false;
	}

	if (num_extra_slots)
	{
		// (out of memory: no extras for this level, rank 0 is still offered; the encode itself stays the K_eff search, so rank 0 is the same block)
		if ((!pExtras->m_blocks.try_resize((size_t)total_blocks_u64 * num_extra_slots)) || (!pExtras->m_counts.try_resize((size_t)total_blocks_u64)))
		{
			fmt_warning_printf("ASTC LDR LZ-RDO full ASTC candidates: out of memory allocating the extra candidates; offering 1 per block\n");
			pExtras->m_blocks.clear();
			pExtras->m_counts.clear();
		}
		else
		{
			pExtras->m_stride = num_extra_slots;
			memset(pExtras->m_counts.data(), 0, pExtras->m_counts.size());
		}
	}
	full_cand_extras* pExtras_out = (pExtras && pExtras->m_stride) ? pExtras : nullptr;
	std::atomic<uint32_t> watchdog_extra_dropped(0u);

	// Keep watchdog thresholds in sync with ldr_astc_block_encode_image_astcg() in encoder/basisu_astc_ldr_encode.cpp.
	const uint64_t cw_rgb = (uint64_t)comp_weights[0] + comp_weights[1] + comp_weights[2];
	const uint64_t cw_all_sum = cw_rgb + (uint64_t)comp_weights[3];
	const double max_wsse_bound = (double)total_block_pixels * (double)cw_all_sum * 65025.0 * 1.01 + 1.0;

	auto make_wsse_thresh = [total_block_pixels](uint64_t min_wse, uint64_t cw) -> uint64_t
	{
		const uint64_t per_w = min_wse * (uint64_t)total_block_pixels;
		if ((cw == 0ULL) || (cw > (UINT64_MAX / per_w)))
			return UINT64_MAX;
		return per_w * cw;
	};

	const uint64_t tier2b_min_wse = (total_block_pixels <= 36u) ? 144ULL : 256ULL;
	const uint64_t tier2b_wsse_rgb = make_wsse_thresh(tier2b_min_wse, cw_rgb);
	const uint64_t tier2b_wsse_rgba = make_wsse_thresh(tier2b_min_wse, cw_all_sum);
	const double tier2b_alpha = (total_block_pixels <= 36u) ? 0.85 : 0.93;

	// Tier 2C: ~9.0 dB weighted PSNR absolute floor (255^2 / 10^0.9 = 8186.2 -> 8186 per active weighted channel-pixel).
	const uint64_t tier2c_min_wse = 8186ULL;
	const uint64_t tier2c_wsse_rgb = make_wsse_thresh(tier2c_min_wse, cw_rgb);
	const uint64_t tier2c_wsse_rgba = make_wsse_thresh(tier2c_min_wse, cw_all_sum);

	const uint32_t num_threads = maximum<uint32_t>(1u, (uint32_t)job_pool.get_total_threads());

	if (global_cfg.m_debug_output)
	{
		fmt_debug_printf("Encoding image dimensions {}x{} ({}x{} blocks), has alpha: {}\n",
			width, height, num_blocks_x, num_blocks_y, has_alpha);
		fmt_debug_printf(
			"Compressing with astcg full ASTC LDR mode{} ({}x{}, effort {}, decode_mode {}, weights [{} {} {} {}], max_parts {}, rgb_dp {}, SIMD ISA: {}, {} threads, watchdog: {})\n",
			for_lzrdo ? " (LZ-RDO full ASTC candidate pass)" : "", block_width, block_height, ep.m_effort,
			global_cfg.m_astc_decode_mode_srgb ? "sRGB8" : "LDR8",
			comp_weights[0], comp_weights[1], comp_weights[2], comp_weights[3],
			ep.m_max_partitions, ep.m_allow_rgb_dual_plane,
			astcg::get_simd_isa_name(astcg::resolve_simd_isa(ep.m_simd_isa, ep.m_allow_non_deterministic)),
			num_threads, watchdog_enabled);
	}

	interval_timer itm;
	itm.start();

	std::atomic<uint32_t> cur_row(0u);
	std::atomic<bool> encoder_failed_flag(false);

	std::atomic<uint32_t> watchdog_tier1_blocks(0u);
	std::atomic<uint32_t> watchdog_tier2_probes(0u);
	std::atomic<uint32_t> watchdog_tier2a_blocks(0u);
	std::atomic<uint32_t> watchdog_tier2c_blocks(0u);
	std::atomic<uint32_t> watchdog_tier2_wins(0u);
	std::atomic<uint64_t> watchdog_first_xy(UINT64_MAX);

	const astc_ldrf::subset_enc_context* pAstcf_ctx_raw = pAstcf_ctx.get();
	const uint32_t num_jobs = minimum<uint32_t>(num_threads, num_blocks_y);

	for (uint32_t job_index = 0; job_index < num_jobs; job_index++)
	{
		job_pool.add_job([num_blocks_x, num_blocks_y, block_width, block_height, total_block_pixels,
			decode_mode, watchdog_enabled, tier2_enabled, tier2b_enabled, astcf_use_subsets, max_wsse_bound,
			tier2b_wsse_rgb, tier2b_wsse_rgba, tier2b_alpha, tier2c_wsse_rgb, tier2c_wsse_rgba,
			pAstcf_ctx_raw, for_lzrdo, pExtras_out,
			&comp_weights, &ep, &orig_img, &coded_blocks,
			&cur_row, &encoder_failed_flag, &watchdog_extra_dropped,
			&watchdog_tier1_blocks, &watchdog_tier2_probes, &watchdog_tier2a_blocks, &watchdog_tier2c_blocks, &watchdog_tier2_wins, &watchdog_first_xy]
			{
				if (encoder_failed_flag.load(std::memory_order_relaxed))
					return;

				astcg::block_encode_scratch thread_scratch;
				basisu::vector<astcg::block_candidate> block_cands;
				if ((!thread_scratch.is_valid()) || ((ep.m_max_candidates > 1u) && (!block_cands.try_reserve(ep.m_max_candidates))))
				{
					full_enc_error(for_lzrdo, "compress_image_plain_astc_full: out of memory allocating worker scratch!\n");
					encoder_failed_flag.store(true);
					return;
				}

				astc_ldrf::subset_enc_thread_context astcf_thread_ctx;

				auto record_first_xy = [&watchdog_first_xy](uint32_t bx, uint32_t by)
				{
					const uint64_t key = ((uint64_t)by << 32) | (uint64_t)bx;
					uint64_t prev = watchdog_first_xy.load(std::memory_order_relaxed);
					while ((key < prev) && !watchdog_first_xy.compare_exchange_weak(prev, key, std::memory_order_relaxed))
						;
				};

				for (; ; )
				{
					if (encoder_failed_flag.load(std::memory_order_relaxed))
						return;

					const uint32_t by = cur_row.fetch_add(1u);
					if (by >= num_blocks_y)
						break;

					for (uint32_t bx = 0; bx < num_blocks_x; bx++)
					{
						if (encoder_failed_flag.load(std::memory_order_relaxed))
							return;

						color_rgba block_pixels[astc_helpers::MAX_BLOCK_PIXELS];
						orig_img.extract_block_clamped(block_pixels, bx * block_width, by * block_height, block_width, block_height);

						uint8_t min_a = 255u, max_a = 0u;
						uint64_t solid_err = 0ULL;
						if (watchdog_enabled)
						{
							uint32_t sum_r = 0u, sum_g = 0u, sum_b = 0u, sum_a = 0u;
							for (uint32_t i = 0; i < total_block_pixels; i++)
							{
								sum_r += block_pixels[i].r;
								sum_g += block_pixels[i].g;
								sum_b += block_pixels[i].b;
								sum_a += block_pixels[i].a;
								min_a = minimum(min_a, block_pixels[i].a);
								max_a = maximum(max_a, block_pixels[i].a);
							}
							const uint32_t half_px = total_block_pixels >> 1;
							const color_rgba solid_rgba(
								(uint8_t)((sum_r + half_px) / total_block_pixels),
								(uint8_t)((sum_g + half_px) / total_block_pixels),
								(uint8_t)((sum_b + half_px) / total_block_pixels),
								(uint8_t)((sum_a + half_px) / total_block_pixels));
							for (uint32_t i = 0; i < total_block_pixels; i++)
								solid_err += weighted_color_error(solid_rgba, block_pixels[i], comp_weights);
						}

						astcg::block_encode_result res;
						const bool want_cands = (ep.m_max_candidates > 1u);
						bool astcg_ok = astcg::compress_block(ep, block_pixels, res, want_cands ? &block_cands : nullptr, &thread_scratch);
						if (astcg_ok && want_cands && (block_cands.empty() || (block_cands.size() > ep.m_max_candidates)))
							astcg_ok = false;

						uint64_t astcg_wsse = UINT64_MAX;
						if (astcg_ok && watchdog_enabled)
						{
							if (!is_valid_astcg_full_block(res, block_pixels, block_width, block_height, total_block_pixels,
								comp_weights, decode_mode, max_wsse_bound, true, astcg_wsse))
							{
								astcg_ok = false;
							}
						}

						if (!astcg_ok && !watchdog_enabled)
						{
							full_enc_error(for_lzrdo, "compress_image_plain_astc_full: astcg::compress_block() failed at block {}x{}!\n", bx, by);
							encoder_failed_flag.store(true);
							return;
						}

						astc_helpers::log_astc_block winner_block;
						if (!astcg_ok)
						{
							// Tier 1 fallback: astcg failed or produced an invalid block -> assert in Debug and replace with astcf in Release.
							BASISU_ASSERT(0);
							watchdog_tier1_blocks.fetch_add(1u, std::memory_order_relaxed);
							record_first_xy(bx, by);

							uint64_t astcf_wsse = UINT64_MAX;
							if (!pAstcf_ctx_raw || !run_astcf_single_block(*pAstcf_ctx_raw, astcf_thread_ctx, astcf_use_subsets,
								block_pixels, block_width, block_height, total_block_pixels,
								comp_weights, decode_mode, winner_block, astcf_wsse))
							{
								full_enc_error(for_lzrdo, "compress_image_plain_astc_full: astcf Tier-1 fallback failed at block {}x{}!\n", bx, by);
								encoder_failed_flag.store(true);
								return;
							}
						}
						else
						{
#if BASISU_DEBUG_CHECKS
							if (!watchdog_enabled)
							{
								uint64_t dbg_wsse = 0ULL;
								const bool dbg_ok = is_valid_astcg_full_block(res, block_pixels, block_width, block_height, total_block_pixels,
									comp_weights, decode_mode, max_wsse_bound, true, dbg_wsse);
								BASISU_ASSERT(dbg_ok);
								BASISU_NOTE_UNUSED(dbg_ok);
								BASISU_NOTE_UNUSED(dbg_wsse);
							}
#endif
							winner_block = res.m_log_block;

							// Tier 2 soft quality watchdog: valid astcg block, check if suspiciously poor -> probe astcf and keep lower WSSE.
							if (tier2_enabled)
							{
								const bool trip_2a = (astcg_wsse > solid_err);
								bool trip_2b = false;
								bool trip_2c = false;
								if (!trip_2a && (astcg_wsse > 0ULL))
								{
									const bool vary_a = (min_a != max_a);
									if (astcg_wsse >= (vary_a ? tier2c_wsse_rgba : tier2c_wsse_rgb))
									{
										trip_2c = true;
									}
									else if (tier2b_enabled &&
										(astcg_wsse >= (vary_a ? tier2b_wsse_rgba : tier2b_wsse_rgb)) &&
										((double)astcg_wsse > tier2b_alpha * (double)solid_err))
									{
										trip_2b = true;
									}
								}

								if (trip_2a || trip_2b || trip_2c)
								{
									astc_helpers::log_astc_block astcf_block;
									uint64_t astcf_wsse = UINT64_MAX;
									if (pAstcf_ctx_raw && run_astcf_single_block(*pAstcf_ctx_raw, astcf_thread_ctx, astcf_use_subsets,
										block_pixels, block_width, block_height, total_block_pixels,
										comp_weights, decode_mode, astcf_block, astcf_wsse))
									{
										watchdog_tier2_probes.fetch_add(1u, std::memory_order_relaxed);
										if (trip_2a)
											watchdog_tier2a_blocks.fetch_add(1u, std::memory_order_relaxed);
										else if (trip_2c)
											watchdog_tier2c_blocks.fetch_add(1u, std::memory_order_relaxed);
										record_first_xy(bx, by);
										if (astcf_wsse < astcg_wsse)
										{
											winner_block = astcf_block;
											watchdog_tier2_wins.fetch_add(1u, std::memory_order_relaxed);
										}
									}
								}
							}
						}

						coded_blocks(bx, by) = winner_block;

						// LZ-RDO top-K: astcg candidates 1..n-1 (fixed slots; the watchdog judges rank 0 only: Tier 1 -> no extras; after a Tier 2 swap the
						// extras are kept, but astcg's own rank-0 block is then not offered: astcf's block replaces it as rank 0)
						if (pExtras_out)
						{
							const size_t bi = (size_t)bx + (size_t)by * num_blocks_x;
							uint32_t n = 0;
							if (astcg_ok)
							{
								astc_helpers::log_astc_block* pSlots = pExtras_out->m_blocks.data() + bi * pExtras_out->m_stride;
								for (uint32_t r = 1; (r < block_cands.size_u32()) && (n < pExtras_out->m_stride); r++)
								{
									const astcg::block_candidate& bcand = block_cands[r];
#if BASISU_DEBUG_CHECKS
									const bool need_check = true;
#else
									const bool need_check = watchdog_enabled;	// (watchdog off: Debug-only validation, as rank 0)
#endif
									if (need_check)
									{
										astcg::block_encode_result tmp;
										tmp.m_phys_block = bcand.m_phys_block;
										tmp.m_log_block = bcand.m_log_block;
										tmp.m_wsse = bcand.m_wsse;
										uint64_t extra_wsse = 0ULL;
										if (!is_valid_astcg_full_block(tmp, block_pixels, block_width, block_height, total_block_pixels,
											comp_weights, decode_mode, max_wsse_bound, true, extra_wsse))
										{
											BASISU_ASSERT(0);
											watchdog_extra_dropped.fetch_add(1u, std::memory_order_relaxed);
											continue;
										}
									}
									pSlots[n++] = bcand.m_log_block;
								}
							}
							pExtras_out->m_counts[bi] = (uint8_t)n;
						}
					} // bx
				} // for (;;)
			});
	} // job_index

	job_pool.wait_for_all();

	const uint32_t total_blks = num_blocks_x * num_blocks_y;
	const uint32_t num_t1 = watchdog_tier1_blocks.load();
	const uint32_t num_t2p = watchdog_tier2_probes.load();
	const uint32_t num_xd = watchdog_extra_dropped.load();
	if (num_t1 || num_xd || (num_t2p && global_cfg.m_status_output))
	{
		const uint32_t num_t2a = watchdog_tier2a_blocks.load();
		const uint32_t num_t2c = watchdog_tier2c_blocks.load();
		const uint32_t num_t2w = watchdog_tier2_wins.load();
		const uint64_t first_xy = watchdog_first_xy.load();
		const uint32_t fbx = (uint32_t)(first_xy & 0xFFFFFFFFULL);
		const uint32_t fby = (uint32_t)(first_xy >> 32);
		if (num_t1 || num_xd)
		{
			if (for_lzrdo)
			{
				fmt_warning_printf(
					"[astcg-watchdog] (full ASTC LZ-RDO) astcf invoked on {}/{} blocks ({}x{}, effort={}, dct=0): "
					"tier1_invalid={}, tier2_probes={} (worse_than_solid={}, low_psnr={}, astcf_wins={}), first=({},{}), extra_cands_dropped={}\n",
					num_t1 + num_t2p, total_blks, block_width, block_height, ep.m_effort,
					num_t1, num_t2p, num_t2a, num_t2c, num_t2w, fbx, fby, num_xd);
			}
			else
			{
				fmt_warning_printf(
					"[astcg-watchdog] (full ASTC) astcf invoked on {}/{} blocks ({}x{}, effort={}, dct=0): "
					"tier1_invalid={}, tier2_probes={} (worse_than_solid={}, low_psnr={}, astcf_wins={}), first=({},{})\n",
					num_t1 + num_t2p, total_blks, block_width, block_height, ep.m_effort,
					num_t1, num_t2p, num_t2a, num_t2c, num_t2w, fbx, fby);
			}
		}
		else
		{
			if (for_lzrdo)
			{
				fmt_printf(
					"Note: [astcg-watchdog] (full ASTC LZ-RDO) astcf invoked on {}/{} blocks ({}x{}, effort={}, dct=0): "
					"tier1_invalid={}, tier2_probes={} (worse_than_solid={}, low_psnr={}, astcf_wins={}), first=({},{}), extra_cands_dropped={}\n",
					num_t1 + num_t2p, total_blks, block_width, block_height, ep.m_effort,
					num_t1, num_t2p, num_t2a, num_t2c, num_t2w, fbx, fby, num_xd);
			}
			else
			{
				fmt_printf(
					"Note: [astcg-watchdog] (full ASTC) astcf invoked on {}/{} blocks ({}x{}, effort={}, dct=0): "
					"tier1_invalid={}, tier2_probes={} (worse_than_solid={}, low_psnr={}, astcf_wins={}), first=({},{})\n",
					num_t1 + num_t2p, total_blks, block_width, block_height, ep.m_effort,
					num_t1, num_t2p, num_t2a, num_t2c, num_t2w, fbx, fby);
			}
		}
	}
#if 0
	else if (!num_t2p && !for_lzrdo && !encoder_failed_flag.load() && watchdog_enabled && global_cfg.m_status_output)
	{
		fmt_printf(
			"[astcg-watchdog] (full ASTC) OK: 0/{} blocks tripped ({}x{}, effort={}, dct=0)\n",
			total_blks, block_width, block_height, ep.m_effort);
	}
#endif

	if (global_cfg.m_debug_output)
	{
		if (for_lzrdo)
			fmt_debug_printf("Total astcg full ASTC LZ-RDO candidate time: {} seconds ({} candidates/block max)\n", itm.get_elapsed_secs(), maximum<uint32_t>(1u, ep.m_max_candidates));
		else
			fmt_debug_printf("Total astcg full ASTC time: {} seconds\n", itm.get_elapsed_secs());
	}

	if (encoder_failed_flag.load())
	{
		coded_blocks.clear();
		if (pExtras)
		{
			pExtras->m_stride = 0;
			pExtras->m_blocks.clear();
			pExtras->m_counts.clear();
		}
		full_enc_error(for_lzrdo, "astc_ldr::compress_image_plain_astc_full: Main compressor block loop failed!\n");
		return false;
	}

	return true;
}

bool compress_image_plain_astc_full(
	const image& orig_img,
	vector2D<astc_helpers::log_astc_block>& coded_blocks,
	const astc_ldr_encode_config& global_cfg,
	job_pool& job_pool)
{
	if (global_cfg.m_debug_output)
	{
		fmt_debug_printf("\n------------------- astc_ldr::compress_image_plain_astc_full\n");
		fmt_debug_printf("\nglobal_cfg:\n");
		global_cfg.debug_print();
		fmt_debug_printf("\n");
	}

	coded_blocks.clear();

	if (!g_initialized)
	{
		BASISU_ASSERT_CALLER_ERROR();
		fmt_error_printf("astc_ldr::compress_image_plain_astc_full: encoder not initialized!\n");
		return false;
	}

	if (!global_cfg.m_plain_astc_output || (global_cfg.m_rdo_level != 0u) || global_cfg.m_scd_enabled)
	{
		BASISU_ASSERT_CALLER_ERROR();
		fmt_error_printf("astc_ldr::compress_image_plain_astc_full: caller contract requires m_plain_astc_output=true, m_rdo_level=0, and m_scd_enabled=false!\n");
		return false;
	}

	if (global_cfg.m_debug_output)
		fmt_debug_printf("Utilizing ASTC compressor: ASTCG standalone full 2D ASTC LDR encoder (compress_image_plain_astc_full, {}x{}, effort {}, watchdog: {})\n",
			global_cfg.m_astc_block_width, global_cfg.m_astc_block_height, global_cfg.m_effort_level,
			global_cfg.m_astcg_astcf_watchdog ? "on (Tier-1 + Tier-2)" : "off");

	if (!compress_image_plain_astc_full_internal(orig_img, coded_blocks, global_cfg, job_pool, false))
		return false;

	const astc_helpers::decode_mode decode_mode = global_cfg.m_astc_decode_mode_srgb ? astc_helpers::cDecodeModeSRGB8 : astc_helpers::cDecodeModeLDR8;
	if (!debug_check_plain_astc_full_blocks(orig_img, coded_blocks, global_cfg, decode_mode))
	{
		coded_blocks.clear();
		return false;
	}

	if (global_cfg.m_debug_output)
		fmt_debug_printf("astc_ldr::compress_image_plain_astc_full: OK\n");

	return true;
}

} // namespace astc_ldr
} // namespace basisu
