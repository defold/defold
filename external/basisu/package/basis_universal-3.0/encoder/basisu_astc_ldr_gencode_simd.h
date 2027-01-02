// File: basisu_astc_ldr_gencode_simd.h
// Copyright (C) 2019-2026 Binomial LLC. All Rights Reserved.
//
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
// Pure POD ABI & ISA-detection header shared between basisu_astc_ldr_gencode.cpp,
// basisu_astc_ldr_gencode_sse41_emu.cpp, and basisu_astc_ldr_gencode_avx2.cpp.
//
// IMPORTANT (ODR / COMDAT / LTCG safety):
// This header MUST NOT define any inline functions or templates with external linkage,
// so that basisu_astc_ldr_gencode_avx2.cpp (compiled with -mavx2 -mno-fma / /arch:AVX2)
// can never emit AVX2 COMDATs that leak into non-AVX2 callers on pre-AVX2 CPUs.
#pragma once

#include <stdint.h>
#include <stddef.h>

//----------------------------------------------------------------------------------------------------
// Compile-time ISA feature gates
//----------------------------------------------------------------------------------------------------

#if defined(BASISU_SUPPORT_SSE) && BASISU_SUPPORT_SSE && ( \
	((defined(__i386__) || defined(__x86_64__) || defined(_M_IX86) || defined(_M_X64)) && !defined(_M_ARM64EC) && !defined(__EMSCRIPTEN__) && !defined(__wasm__)) || \
	(defined(__EMSCRIPTEN__) && defined(__wasm_simd128__)))
	#define BASISU_ASTCG_HAS_SSE41 1
#else
	#define BASISU_ASTCG_HAS_SSE41 0
#endif

#if BASISU_ASTCG_HAS_SSE41 && defined(BASISU_SUPPORT_AVX2) && BASISU_SUPPORT_AVX2 && (defined(__x86_64__) || defined(_M_X64)) && !defined(_M_ARM64EC) && !defined(__EMSCRIPTEN__) && !defined(__wasm__)
	#define BASISU_ASTCG_HAS_AVX2 1
#else
	#define BASISU_ASTCG_HAS_AVX2 0
#endif

#ifndef BASISU_SUPPORT_NEON
	#ifdef BASISD_SUPPORT_NEON
		#define BASISU_SUPPORT_NEON BASISD_SUPPORT_NEON
	#else
		#define BASISU_SUPPORT_NEON 0
	#endif
#endif

#if BASISU_SUPPORT_NEON && ((defined(__aarch64__) && defined(__ARM_NEON)) || (defined(_M_ARM64) && !defined(__clang__))) && !defined(_M_ARM64EC) && !defined(__AARCH64EB__) && !defined(__EMSCRIPTEN__) && !defined(__wasm__)
	#define BASISU_ASTCG_HAS_NEON 1
#else
	#define BASISU_ASTCG_HAS_NEON 0
#endif

// Interleaved 2D upsample weights ([12][32] pairs of {w00,w01} and {w10,w11}) are ALWAYS populated
// in grid_geom_table for zero-unpack pmaddubsw upsampling (used by scalar_emu, SSE4.1, and AVX2).
// When BASISU_ASTCG_HAS_NEON is enabled, grid_geom_table additionally stores non-interleaved [12][16] rows
// for ARM64 NEON upsampling.

#if defined(_MSC_VER)
	#define ASTCG_SIMD_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
	#define ASTCG_SIMD_NOINLINE __attribute__((noinline))
#else
	#define ASTCG_SIMD_NOINLINE
#endif

namespace basisu
{
namespace astcg
{
namespace simd
{
	// Padded array dimensions (guaranteed >= max ASTC 12x12 = 144 pixels + 16-lane safety tail)
	static const uint32_t MAX_BLOCK_DIM        = 12u;
	static const uint32_t MAX_BLOCK_DIM_PAD    = 16u;
	static const uint32_t MAX_BLOCK_PIXELS     = 144u;
	static const uint32_t MAX_BLOCK_PIXELS_PAD = 160u;
	static const uint32_t MAX_GRID_WEIGHTS     = 64u;
	static const uint32_t MAX_GRID_WEIGHTS_PAD = 80u;
	static const uint32_t MAX_BLOCK_TRI        = 78u;
	static const uint32_t MAX_BLOCK_TRI_PAD    = 80u;

	// Shared zeroed partition map for 1-partition blocks and defensive nullptr normalization.
	// Internal linkage (static constexpr) per TU: zero COMDAT, zero AVX2 leakage across TUs,
	// 16-byte aligned with full MAX_BLOCK_PIXELS_PAD (160B) tail for safe SIMD / AVX-512 masked loads.
	[[maybe_unused]] alignas(16) static constexpr uint8_t s_zero_part_map[MAX_BLOCK_PIXELS_PAD] = {};

	//------------------------------------------------------------------------------------------------
	// Batch S1 kernel signatures (plain POD / pointer ABI, zero C++ container dependencies)
	//------------------------------------------------------------------------------------------------

	// S1.1A: Exact 2D ASTC weight upsampling (1 plane, Tier 1 bit-exact).
	// g_val: [MAX_GRID_WEIGHTS_PAD] dequantized [0..64] grid weights with zeroed tail.
	// out_up: [MAX_BLOCK_PIXELS_PAD] output full-res [0..64] weights.
	typedef void (*upsample_weights_1plane_fn)(
		uint32_t bw, uint32_t bh,
		uint32_t gw, uint32_t gh,
		const uint8_t* pG_val,
		const uint8_t* pYg0,
		const uint8_t* pYg1,
		const uint8_t* pXg_tbl,      // [32] interleaved {xg0,xg1} for scalar_emu/SSE4.1/AVX2, else [16] xg0 for NEON
		const uint8_t* pXg1_tbl,     // nullptr for scalar_emu/SSE4.1/AVX2, else [16] xg1 for NEON
		const uint8_t* pRow_wA,      // [12*32] m_row_w01 for scalar_emu/SSE4.1/AVX2, else [12*16] m_neon_row_w00 for NEON
		const uint8_t* pRow_wB,      // [12*32] m_row_w23 for scalar_emu/SSE4.1/AVX2, else [12*16] m_neon_row_w01 for NEON
		const uint8_t* pRow_wC,      // nullptr for scalar_emu/SSE4.1/AVX2, else [12*16] m_neon_row_w10 for NEON
		const uint8_t* pRow_wD,      // nullptr for scalar_emu/SSE4.1/AVX2, else [12*16] m_neon_row_w11 for NEON
		uint8_t* pOut_up);

	// S1.1B: Exact 16-bit algebraic block WSSE evaluation (1-4 subsets, SP+DP, SRGB8+LDR8, Tier 1 bit-exact).
	// pPart_map may be nullptr when num_parts == 1; unpadded [num_pixels] (n >= 16 allows overlapping in-bounds tail load).
	typedef uint64_t (*eval_wsse_with_weights_fn)(
		uint32_t num_pixels,
		uint32_t num_parts,
		const uint8_t* pPart_map,
		bool is_srgb,
		bool dual_plane,
		uint32_t ccs,
		const int ep8[4][4][2],
		const uint8_t* pW0,
		const uint8_t* pW1,
		const uint8_t src_u8[4][MAX_BLOCK_PIXELS_PAD],
		const uint32_t cw[4]);

	// S1.2: Multi-partition weight-field metric sweep across all active (gw, gh) grids (Tier 2).
	// All row buffers have stride 16 floats with trailing [bw..15] strictly zeroed.
	typedef void (*mp_weight_field_sweep_fn)(
		uint32_t bw, uint32_t bh,
		uint32_t max_wbits,
		float inv_base_span,
		const uint16_t* pActive_mask,    // [11] or nullptr
		const uint16_t valid_mask[11],   // bit (gw-2) set iff (gw,gh) is valid
		const float t_field_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float t_true_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float px_w_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float pinv1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const uint8_t up1d_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
		const uint8_t up1d_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
		const float up1d_w0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
		const float up1d_w1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
		const uint8_t up1d_shuf4_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][3][16],
		const uint8_t up1d_shuf4_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][3][16],
		const uint32_t up1d_perm8_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][8],
		const uint32_t up1d_perm8_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][8],
		float out_ds_unit[11][11]);

	// S1.3A: Separable bilinear downsample Gram + projection sweep across all active separable grids (Tier 2).
	// xc_row[c][y][0..bw-1] has zero-padded tail [bw..15].
	typedef void (*bilinear_ds_sep_sweep_fn)(
		uint32_t bw, uint32_t bh,
		uint32_t nch,
		const float cw_f[4],
		const float xc_row[4][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const uint16_t sep_gh_mask[11],
		const float orth1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float proj1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_TRI_PAD],
		double out_kept_wsse[11][11]);

	// S1.3B: Non-separable banded Cholesky projection for one (gw, gh) grid (Tier 2).
	// xc_aos[ti][0..3] has channel 3 == 0.0f when nch == 3.
	typedef double (*bilinear_ds_nonsep_chol_fn)(
		uint32_t ng,
		uint32_t cbw,
		uint32_t nch,
		const float cw_f[4],
		const float xc_aos[MAX_BLOCK_PIXELS][4],
		const uint16_t* pInf_ofs,
		const uint8_t* pInf_texel,
		const float* pInf_wf,
		const float* pChol);

	// S1.3C: Separable Moore-Penrose pseudoinverse downsample for 3 or 4 channels (Tier 2).
	typedef void (*pinv_downsample_rgba_fn)(
		uint32_t bw, uint32_t bh,
		uint32_t gw, uint32_t gh,
		uint32_t nch,
		const float src_ch[4][MAX_BLOCK_PIXELS_PAD],
		float dst_ch[4][MAX_GRID_WEIGHTS],
		const float px[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float py[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD]);

	// S1.4: Continuous ideal full-res [0, 64] weights (Tier 1 bit-exact elementwise).
	// pPart_map may be nullptr when num_parts == 1; out_w1 may be nullptr when !dual_plane.
	typedef void (*compute_ideal_fullres_weights_fn)(
		uint32_t num_pixels,
		uint32_t num_parts,
		const uint8_t* pPart_map,
		bool dual_plane,
		uint32_t ccs,
		const float ep0_f[4][4],
		const float dir0[4][4],
		const float inv_len2_0[4],
		const float inv_d1[4],
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		float out_w0[MAX_BLOCK_PIXELS],
		float out_w1[MAX_BLOCK_PIXELS]);

	//------------------------------------------------------------------------------------------------
	// Batch S2 kernel signatures (plain POD / pointer ABI)
	//------------------------------------------------------------------------------------------------

	// S2.1A: Exact full-grid (!m_is_upsampling) incremental weight polish (Tier 1 bit-exact).
	// pPart_map may be nullptr when num_parts == 1.
	// pSrc_rgba: [num_pixels * 4] interleaved RGBA8 bytes (color_rgba layout).
	// pWeights: log_blk.m_weights [num_pixels * num_planes], modified in-place.
	typedef bool (*polish_weights_fullgrid_fn)(
		uint32_t num_pixels,
		uint32_t num_parts,
		const uint8_t* pPart_map,
		bool is_srgb,
		bool dual_plane,
		uint32_t ccs,
		int num_levels,
		const uint8_t* pISE_to_val,
		const uint8_t* pISE_to_rank,
		const uint8_t* pRank_to_ISE,
		const uint8_t* pVal_to_ise,
		const int ep8[4][4][2],
		const uint8_t* pSrc_rgba,
		const uint32_t cw[4],
		uint32_t max_passes,
		int search_radius,
		uint8_t* pWeights,
		uint64_t& out_total_u64);

	// S2.1B: Exact upsampled (m_is_upsampling) incremental weight polish (Tier 1 bit-exact).
	// pPart_map may be nullptr when num_parts == 1.
	// pSrc_rgba: [num_pixels * 4] interleaved RGBA8 bytes (color_rgba layout).
	// pWeights: log_blk.m_weights [num_grid * num_planes], modified in-place.
	typedef bool (*polish_weights_upsampled_fn)(
		uint32_t num_pixels,
		uint32_t num_grid,
		uint32_t num_parts,
		const uint8_t* pPart_map,
		bool is_srgb,
		bool dual_plane,
		uint32_t ccs,
		int num_levels,
		const uint8_t* pISE_to_val,
		const uint8_t* pISE_to_rank,
		const uint8_t* pRank_to_ISE,
		const int ep8[4][4][2],
		const uint8_t* pSrc_rgba,
		const uint32_t cw[4],
		const uint16_t* pInf_ofs,
		const uint8_t* pInf_texel,
		const uint8_t* pInf_w16,
		const uint64_t* pGrid_nbr_mask,
		uint32_t max_passes,
		int search_radius,
		uint8_t* pWeights,
		uint64_t& out_total_u64);

	// S2.2A: Exact Stage-1 2-subset Hamming distance scan (Tier 1 bit-exact).
	// pM0_w0/w1/w2 are padded with +8 trailing zero uint64_t entries; pOut_dists is padded +32 bytes.
	typedef void (*p2_hamming_scan_fn)(
		uint32_t num_pats,
		uint32_t num_pixels,
		uint64_t des_w0,
		uint64_t des_w1,
		uint64_t des_w2,
		const uint64_t* pM0_w0,
		const uint64_t* pM0_w1,
		const uint64_t* pM0_w2,
		uint8_t* pOut_dists);

	// S2.2B: Exact O(N) bucket selection of top out_k pattern indices ordered by (dist, pi) (Tier 1 bit-exact).
	// Safe on unpadded pDists (SIMD loops strictly while pi + W <= num_pats).
	typedef void (*select_top_k_u8_fn)(
		const uint8_t* pDists,
		uint32_t num_pats,
		uint32_t max_dist,
		uint32_t out_k,
		uint16_t* pOut_top);

	// S2.3A: Contiguous (!pIndices) anchor-shifted double moments for solve_1d_ls_endpoints (Tier 2).
	// Safe on unpadded pY/pT (SIMD loops strictly while k + W <= count).
	typedef void (*solve_1d_ls_moments_fn)(
		const float* pY,
		const float* pT,
		uint32_t count,
		double& out_M_t,
		double& out_M_y,
		double& out_M_tt,
		double& out_M_ty,
		double& out_t_min,
		double& out_t_max);

	// S2.3B: RGB Base+Scale weighted LS solver with vectorized 1D profile minimization (Tier 2).
	// Safe on unpadded pT0/pT1 (SIMD loops strictly while k + W <= count).
	typedef void (*solve_rgb_base_scale_ls_fn)(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		const float* pT0,
		const float* pT1,
		bool dual_plane,
		uint32_t ccs,
		uint32_t count,
		const uint8_t* pIndices,
		const float cw_f[4],
		float out_lo[4],
		float out_hi[4]);

	// S2.3C: Grid-resolution floating-point WSSE evaluation (Tier 2).
	// Safe on unpadded pT0/pT1 (SIMD loops strictly while i + W <= num_grid).
	typedef float (*eval_grid_wsse_fn)(
		uint32_t num_grid,
		const float grid_ch_full[4][MAX_BLOCK_PIXELS_PAD],
		const float* pT0,
		const float* pT1,
		bool dual_plane,
		uint32_t ccs,
		bool flip_t0,
		const float e0[4],
		const float ed[4],
		const float cw_f[4]);

	//------------------------------------------------------------------------------------------------
	// Batch S3 kernel signatures (plain POD / pointer ABI)
	//------------------------------------------------------------------------------------------------

	// S3.1: 4x4 symmetric principal eigenvector solver (Tier 2 fast Laguerre+adjugate when !pOut_eig2,
	// with Tier 1 exact SIMD-vectorized Jacobi fallback on degeneracy or when pOut_eig2 != nullptr).
	typedef void (*sym4x4_principal_eig_fn)(
		const double mat[4][4],
		double out_eig[4],
		double* pOut_eig2);

	// S3.2: 4-way batched float32 closed-form largest eigenvalue of 3x3 symmetric matrices (Tier 2).
	typedef void (*sym3x3_max_eig_f_x4_fn)(
		const float c00[4], const float c01[4], const float c02[4],
		const float c11[4], const float c12[4], const float c22[4],
		float out_lam[4]);

	// S3.3A: Fused block pixel AoS->SoA conversion + exact integer moments + min/max/luma/alpha flags (Tier 1 bit-exact).
	// pSrc_rgba: [num_pixels * 4] tightly packed RGBA8 bytes (safe on unpadded buffer).
	// out_ch & out_src_u8 have zeroed tails [num_pixels .. MAX_BLOCK_PIXELS_PAD).
	typedef void (*analyze_block_pixels_fn)(
		uint32_t num_pixels,
		const uint8_t* pSrc_rgba,
		float out_ch[4][MAX_BLOCK_PIXELS_PAD],
		uint8_t out_src_u8[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t out_m1[4],
		uint32_t out_m2[4][4],
		uint8_t out_mn[4],
		uint8_t out_mx[4],
		bool& out_luma_only,
		bool& out_has_alpha);

	// S3.3B: Contiguous (!pIndices) anchor-shifted double moments for shared_cov4::build (Tier 2).
	// Safe on unpadded ch_buf (SIMD loops strictly while k + W <= count).
	typedef void (*shared_cov4_moments_fn)(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t count,
		const double anchor[4],
		double out_M1[4],
		double out_M2[4][4]);

	// S3.3C: Contiguous (!pIndices) float dot-product projection min/max over num_act in {2,3,4} channels (Tier 2).
	// Safe on unpadded ch_buf (SIMD loops strictly while k + W <= count).
	typedef void (*pca_project_minmax_fn)(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t count,
		uint32_t num_act,
		const uint32_t act[4],
		const float we[4],
		float& out_p_min,
		float& out_p_max);

	struct dispatch_table
	{
		uint8_t m_isa; // matches astcg::simd_isa

		// Batch S1
		upsample_weights_1plane_fn       m_upsample_weights_1plane;
		eval_wsse_with_weights_fn        m_eval_wsse_with_weights;
		mp_weight_field_sweep_fn         m_mp_weight_field_sweep;
		bilinear_ds_sep_sweep_fn         m_bilinear_ds_sep_sweep;
		bilinear_ds_nonsep_chol_fn       m_bilinear_ds_nonsep_chol;
		pinv_downsample_rgba_fn          m_pinv_downsample_rgba;
		compute_ideal_fullres_weights_fn m_compute_ideal_fullres_weights;

		// Batch S2
		polish_weights_fullgrid_fn       m_polish_weights_fullgrid;
		polish_weights_upsampled_fn      m_polish_weights_upsampled;
		p2_hamming_scan_fn               m_p2_hamming_scan;
		select_top_k_u8_fn               m_select_top_k_u8;
		solve_1d_ls_moments_fn           m_solve_1d_ls_moments;
		solve_rgb_base_scale_ls_fn       m_solve_rgb_base_scale_ls;
		eval_grid_wsse_fn                m_eval_grid_wsse;

		// Batch S3
		sym4x4_principal_eig_fn          m_sym4x4_principal_eig;
		sym3x3_max_eig_f_x4_fn           m_sym3x3_max_eig_f_x4;
		analyze_block_pixels_fn          m_analyze_block_pixels;
		shared_cov4_moments_fn           m_shared_cov4_moments;
		pca_project_minmax_fn            m_pca_project_minmax;
	};

	// Always-compiled portable scalar-emulated SSE4.1 kernels (basisu_astc_ldr_gencode_sse41_emu.cpp).
	// Guarantees 0-ULP / 0-byte identity with hardware SSE4.1 / WASM SIMD128 on all targets.
	ASTCG_SIMD_NOINLINE void scalar_emu_upsample_weights_1plane(
		uint32_t bw, uint32_t bh,
		uint32_t gw, uint32_t gh,
		const uint8_t* pG_val,
		const uint8_t* pYg0,
		const uint8_t* pYg1,
		const uint8_t* pXg_tbl,
		const uint8_t* pXg1_tbl,
		const uint8_t* pRow_wA,
		const uint8_t* pRow_wB,
		const uint8_t* pRow_wC,
		const uint8_t* pRow_wD,
		uint8_t* pOut_up);

	ASTCG_SIMD_NOINLINE uint64_t scalar_emu_eval_wsse_with_weights(
		uint32_t num_pixels,
		uint32_t num_parts,
		const uint8_t* pPart_map,
		bool is_srgb,
		bool dual_plane,
		uint32_t ccs,
		const int ep8[4][4][2],
		const uint8_t* pW0,
		const uint8_t* pW1,
		const uint8_t src_u8[4][MAX_BLOCK_PIXELS_PAD],
		const uint32_t cw[4]);

	ASTCG_SIMD_NOINLINE void scalar_emu_mp_weight_field_sweep(
		uint32_t bw, uint32_t bh,
		uint32_t max_wbits,
		float inv_base_span,
		const uint16_t* pActive_mask,
		const uint16_t valid_mask[11],
		const float t_field_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float t_true_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float px_w_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float pinv1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const uint8_t up1d_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
		const uint8_t up1d_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
		const float up1d_w0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
		const float up1d_w1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
		const uint8_t up1d_shuf4_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][3][16],
		const uint8_t up1d_shuf4_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][3][16],
		const uint32_t up1d_perm8_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][8],
		const uint32_t up1d_perm8_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][8],
		float out_ds_unit[11][11]);

	ASTCG_SIMD_NOINLINE void scalar_emu_bilinear_ds_sep_sweep(
		uint32_t bw, uint32_t bh,
		uint32_t nch,
		const float cw_f[4],
		const float xc_row[4][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const uint16_t sep_gh_mask[11],
		const float orth1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float proj1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_TRI_PAD],
		double out_kept_wsse[11][11]);

	ASTCG_SIMD_NOINLINE double scalar_emu_bilinear_ds_nonsep_chol(
		uint32_t ng,
		uint32_t cbw,
		uint32_t nch,
		const float cw_f[4],
		const float xc_aos[MAX_BLOCK_PIXELS][4],
		const uint16_t* pInf_ofs,
		const uint8_t* pInf_texel,
		const float* pInf_wf,
		const float* pChol);

	ASTCG_SIMD_NOINLINE void scalar_emu_pinv_downsample_rgba(
		uint32_t bw, uint32_t bh,
		uint32_t gw, uint32_t gh,
		uint32_t nch,
		const float src_ch[4][MAX_BLOCK_PIXELS_PAD],
		float dst_ch[4][MAX_GRID_WEIGHTS],
		const float px[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float py[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD]);

	ASTCG_SIMD_NOINLINE void scalar_emu_compute_ideal_fullres_weights(
		uint32_t num_pixels,
		uint32_t num_parts,
		const uint8_t* pPart_map,
		bool dual_plane,
		uint32_t ccs,
		const float ep0_f[4][4],
		const float dir0[4][4],
		const float inv_len2_0[4],
		const float inv_d1[4],
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		float out_w0[MAX_BLOCK_PIXELS],
		float out_w1[MAX_BLOCK_PIXELS]);

	ASTCG_SIMD_NOINLINE bool scalar_emu_polish_weights_fullgrid(
		uint32_t num_pixels,
		uint32_t num_parts,
		const uint8_t* pPart_map,
		bool is_srgb,
		bool dual_plane,
		uint32_t ccs,
		int num_levels,
		const uint8_t* pISE_to_val,
		const uint8_t* pISE_to_rank,
		const uint8_t* pRank_to_ISE,
		const uint8_t* pVal_to_ise,
		const int ep8[4][4][2],
		const uint8_t* pSrc_rgba,
		const uint32_t cw[4],
		uint32_t max_passes,
		int search_radius,
		uint8_t* pWeights,
		uint64_t& out_total_u64);

	ASTCG_SIMD_NOINLINE bool scalar_emu_polish_weights_upsampled(
		uint32_t num_pixels,
		uint32_t num_grid,
		uint32_t num_parts,
		const uint8_t* pPart_map,
		bool is_srgb,
		bool dual_plane,
		uint32_t ccs,
		int num_levels,
		const uint8_t* pISE_to_val,
		const uint8_t* pISE_to_rank,
		const uint8_t* pRank_to_ISE,
		const int ep8[4][4][2],
		const uint8_t* pSrc_rgba,
		const uint32_t cw[4],
		const uint16_t* pInf_ofs,
		const uint8_t* pInf_texel,
		const uint8_t* pInf_w16,
		const uint64_t* pGrid_nbr_mask,
		uint32_t max_passes,
		int search_radius,
		uint8_t* pWeights,
		uint64_t& out_total_u64);

	ASTCG_SIMD_NOINLINE void scalar_emu_p2_hamming_scan(
		uint32_t num_pats,
		uint32_t num_pixels,
		uint64_t des_w0,
		uint64_t des_w1,
		uint64_t des_w2,
		const uint64_t* pM0_w0,
		const uint64_t* pM0_w1,
		const uint64_t* pM0_w2,
		uint8_t* pOut_dists);

	ASTCG_SIMD_NOINLINE void scalar_emu_select_top_k_u8(
		const uint8_t* pDists,
		uint32_t num_pats,
		uint32_t max_dist,
		uint32_t out_k,
		uint16_t* pOut_top);

	ASTCG_SIMD_NOINLINE void scalar_emu_solve_1d_ls_moments(
		const float* pY,
		const float* pT,
		uint32_t count,
		double& out_M_t,
		double& out_M_y,
		double& out_M_tt,
		double& out_M_ty,
		double& out_t_min,
		double& out_t_max);

	ASTCG_SIMD_NOINLINE void scalar_emu_solve_rgb_base_scale_ls(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		const float* pT0,
		const float* pT1,
		bool dual_plane,
		uint32_t ccs,
		uint32_t count,
		const uint8_t* pIndices,
		const float cw_f[4],
		float out_lo[4],
		float out_hi[4]);

	ASTCG_SIMD_NOINLINE float scalar_emu_eval_grid_wsse(
		uint32_t num_grid,
		const float grid_ch_full[4][MAX_BLOCK_PIXELS_PAD],
		const float* pT0,
		const float* pT1,
		bool dual_plane,
		uint32_t ccs,
		bool flip_t0,
		const float e0[4],
		const float ed[4],
		const float cw_f[4]);

	ASTCG_SIMD_NOINLINE void scalar_emu_sym4x4_principal_eig(
		const double mat[4][4],
		double out_eig[4],
		double* pOut_eig2);

	ASTCG_SIMD_NOINLINE void scalar_emu_sym3x3_max_eig_f_x4(
		const float c00[4], const float c01[4], const float c02[4],
		const float c11[4], const float c12[4], const float c22[4],
		float out_lam[4]);

	ASTCG_SIMD_NOINLINE void scalar_emu_analyze_block_pixels(
		uint32_t num_pixels,
		const uint8_t* pSrc_rgba,
		float out_ch[4][MAX_BLOCK_PIXELS_PAD],
		uint8_t out_src_u8[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t out_m1[4],
		uint32_t out_m2[4][4],
		uint8_t out_mn[4],
		uint8_t out_mx[4],
		bool& out_luma_only,
		bool& out_has_alpha);

	ASTCG_SIMD_NOINLINE void scalar_emu_shared_cov4_moments(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t count,
		const double anchor[4],
		double out_M1[4],
		double out_M2[4][4]);

	ASTCG_SIMD_NOINLINE void scalar_emu_pca_project_minmax(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t count,
		uint32_t num_act,
		const uint32_t act[4],
		const float we[4],
		float& out_p_min,
		float& out_p_max);

#if BASISU_ASTCG_HAS_AVX2
	// Exported AVX2 kernels implemented in basisu_astc_ldr_gencode_avx2.cpp (compiled with -mavx2 -mno-fma / /arch:AVX2).
	ASTCG_SIMD_NOINLINE void avx2_upsample_weights_1plane(
		uint32_t bw, uint32_t bh,
		uint32_t gw, uint32_t gh,
		const uint8_t* pG_val,
		const uint8_t* pYg0,
		const uint8_t* pYg1,
		const uint8_t* pXg_tbl,
		const uint8_t* pXg1_tbl,
		const uint8_t* pRow_wA,
		const uint8_t* pRow_wB,
		const uint8_t* pRow_wC,
		const uint8_t* pRow_wD,
		uint8_t* pOut_up);

	ASTCG_SIMD_NOINLINE uint64_t avx2_eval_wsse_with_weights(
		uint32_t num_pixels,
		uint32_t num_parts,
		const uint8_t* pPart_map,
		bool is_srgb,
		bool dual_plane,
		uint32_t ccs,
		const int ep8[4][4][2],
		const uint8_t* pW0,
		const uint8_t* pW1,
		const uint8_t src_u8[4][MAX_BLOCK_PIXELS_PAD],
		const uint32_t cw[4]);

	ASTCG_SIMD_NOINLINE void avx2_mp_weight_field_sweep(
		uint32_t bw, uint32_t bh,
		uint32_t max_wbits,
		float inv_base_span,
		const uint16_t* pActive_mask,
		const uint16_t valid_mask[11],
		const float t_field_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float t_true_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float px_w_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float pinv1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const uint8_t up1d_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
		const uint8_t up1d_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
		const float up1d_w0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
		const float up1d_w1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD],
		const uint8_t up1d_shuf4_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][3][16],
		const uint8_t up1d_shuf4_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][3][16],
		const uint32_t up1d_perm8_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][8],
		const uint32_t up1d_perm8_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][8],
		float out_ds_unit[11][11]);

	ASTCG_SIMD_NOINLINE void avx2_bilinear_ds_sep_sweep(
		uint32_t bw, uint32_t bh,
		uint32_t nch,
		const float cw_f[4],
		const float xc_row[4][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const uint16_t sep_gh_mask[11],
		const float orth1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float proj1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_TRI_PAD],
		double out_kept_wsse[11][11]);

	ASTCG_SIMD_NOINLINE double avx2_bilinear_ds_nonsep_chol(
		uint32_t ng,
		uint32_t cbw,
		uint32_t nch,
		const float cw_f[4],
		const float xc_aos[MAX_BLOCK_PIXELS][4],
		const uint16_t* pInf_ofs,
		const uint8_t* pInf_texel,
		const float* pInf_wf,
		const float* pChol);

	ASTCG_SIMD_NOINLINE void avx2_pinv_downsample_rgba(
		uint32_t bw, uint32_t bh,
		uint32_t gw, uint32_t gh,
		uint32_t nch,
		const float src_ch[4][MAX_BLOCK_PIXELS_PAD],
		float dst_ch[4][MAX_GRID_WEIGHTS],
		const float px[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float py[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD]);

	ASTCG_SIMD_NOINLINE void avx2_compute_ideal_fullres_weights(
		uint32_t num_pixels,
		uint32_t num_parts,
		const uint8_t* pPart_map,
		bool dual_plane,
		uint32_t ccs,
		const float ep0_f[4][4],
		const float dir0[4][4],
		const float inv_len2_0[4],
		const float inv_d1[4],
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		float out_w0[MAX_BLOCK_PIXELS],
		float out_w1[MAX_BLOCK_PIXELS]);

	// Batch S2 AVX2 exports
	ASTCG_SIMD_NOINLINE bool avx2_polish_weights_fullgrid(
		uint32_t num_pixels,
		uint32_t num_parts,
		const uint8_t* pPart_map,
		bool is_srgb,
		bool dual_plane,
		uint32_t ccs,
		int num_levels,
		const uint8_t* pISE_to_val,
		const uint8_t* pISE_to_rank,
		const uint8_t* pRank_to_ISE,
		const uint8_t* pVal_to_ise,
		const int ep8[4][4][2],
		const uint8_t* pSrc_rgba,
		const uint32_t cw[4],
		uint32_t max_passes,
		int search_radius,
		uint8_t* pWeights,
		uint64_t& out_total_u64);

	ASTCG_SIMD_NOINLINE bool avx2_polish_weights_upsampled(
		uint32_t num_pixels,
		uint32_t num_grid,
		uint32_t num_parts,
		const uint8_t* pPart_map,
		bool is_srgb,
		bool dual_plane,
		uint32_t ccs,
		int num_levels,
		const uint8_t* pISE_to_val,
		const uint8_t* pISE_to_rank,
		const uint8_t* pRank_to_ISE,
		const int ep8[4][4][2],
		const uint8_t* pSrc_rgba,
		const uint32_t cw[4],
		const uint16_t* pInf_ofs,
		const uint8_t* pInf_texel,
		const uint8_t* pInf_w16,
		const uint64_t* pGrid_nbr_mask,
		uint32_t max_passes,
		int search_radius,
		uint8_t* pWeights,
		uint64_t& out_total_u64);

	ASTCG_SIMD_NOINLINE void avx2_p2_hamming_scan(
		uint32_t num_pats,
		uint32_t num_pixels,
		uint64_t des_w0,
		uint64_t des_w1,
		uint64_t des_w2,
		const uint64_t* pM0_w0,
		const uint64_t* pM0_w1,
		const uint64_t* pM0_w2,
		uint8_t* pOut_dists);

	ASTCG_SIMD_NOINLINE void avx2_select_top_k_u8(
		const uint8_t* pDists,
		uint32_t num_pats,
		uint32_t max_dist,
		uint32_t out_k,
		uint16_t* pOut_top);

	ASTCG_SIMD_NOINLINE void avx2_solve_1d_ls_moments(
		const float* pY,
		const float* pT,
		uint32_t count,
		double& out_M_t,
		double& out_M_y,
		double& out_M_tt,
		double& out_M_ty,
		double& out_t_min,
		double& out_t_max);

	ASTCG_SIMD_NOINLINE void avx2_solve_rgb_base_scale_ls(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		const float* pT0,
		const float* pT1,
		bool dual_plane,
		uint32_t ccs,
		uint32_t count,
		const uint8_t* pIndices,
		const float cw_f[4],
		float out_lo[4],
		float out_hi[4]);

	ASTCG_SIMD_NOINLINE float avx2_eval_grid_wsse(
		uint32_t num_grid,
		const float grid_ch_full[4][MAX_BLOCK_PIXELS_PAD],
		const float* pT0,
		const float* pT1,
		bool dual_plane,
		uint32_t ccs,
		bool flip_t0,
		const float e0[4],
		const float ed[4],
		const float cw_f[4]);

	// Batch S3 AVX2 exports
	ASTCG_SIMD_NOINLINE void avx2_sym4x4_principal_eig(
		const double mat[4][4],
		double out_eig[4],
		double* pOut_eig2);

	ASTCG_SIMD_NOINLINE void avx2_sym3x3_max_eig_f_x4(
		const float c00[4], const float c01[4], const float c02[4],
		const float c11[4], const float c12[4], const float c22[4],
		float out_lam[4]);

	ASTCG_SIMD_NOINLINE void avx2_analyze_block_pixels(
		uint32_t num_pixels,
		const uint8_t* pSrc_rgba,
		float out_ch[4][MAX_BLOCK_PIXELS_PAD],
		uint8_t out_src_u8[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t out_m1[4],
		uint32_t out_m2[4][4],
		uint8_t out_mn[4],
		uint8_t out_mx[4],
		bool& out_luma_only,
		bool& out_has_alpha);

	ASTCG_SIMD_NOINLINE void avx2_shared_cov4_moments(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t count,
		const double anchor[4],
		double out_M1[4],
		double out_M2[4][4]);

	ASTCG_SIMD_NOINLINE void avx2_pca_project_minmax(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t count,
		uint32_t num_act,
		const uint32_t act[4],
		const float we[4],
		float& out_p_min,
		float& out_p_max);
#endif // BASISU_ASTCG_HAS_AVX2

} // namespace simd
} // namespace astcg
} // namespace basisu
