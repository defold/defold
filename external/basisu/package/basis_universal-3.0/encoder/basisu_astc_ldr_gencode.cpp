// File: basisu_astc_ldr_gencode.cpp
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
// "astcg" (Gemini Neon): Full 2D ASTC LDR encoder (superset of XUASTC LDR).
// Self-contained implementation using Basis Universal helpers and basisu_astc_helpers.h.
//
// Design Lineage (Prior Basis Universal ASTC LDR Encoders):
//   Built cleanly on top of transcoder/basisu_astc_helpers.h (BISE tables, upsample weights,
//   endpoint decode/pack/unpack, XUASTC LDR validation), combining and extending key techniques
//   from Basis Universal's two prior ASTC LDR encoders by Richard Geldreich:
//   - basisu_astc_ldr_encode.cpp (namespace basisu::astc_ldr):
//     * Analytical R-D mode shortlisting combining slam-to-line PCA error, 2D DCT Parseval
//       spatial downsample loss, and endpoint/weight quantization variance (including the
//       low-level 2-3 weight-level endpoint-adjustment compensation).
//     * Canonicalized, deduplicated ASTC partition tables with multi-stage partition screening
//       and PCA / K-means clustering seeds.
//     * Alternating least-squares endpoint/weight refinement, Base+Offset CEM upgrades with
//       optional blue-contraction control, and incremental local weight/endpoint polishing.
//   - basisu_astc_ldr_fencode.cpp (namespace basisu::astc_ldrf / "ASTCF"):
//     * Separable 1D Moore-Penrose pseudoinverse (T^+) grid downsampling for ASTC bilinear infill.
//     * Grid-space candidate fitting before full-resolution upsampled refinement, direct logical
//       block evaluation without bitstream repacking in inner loops, and compact bitmask/popcount
//       partition screening.
//   - Extended in basisu_astc_ldr_gencode.cpp (namespace basisu::astcg) to full 2D ASTC LDR:
//     all 10 LDR CEMs (including CEM 0/1/4/5/9/13), 1-4 subsets, mixed per-subset CEMs,
//     2/3-subset dual-plane, suboptimal CEM probing, sparse reverse-influence incremental polish,
//     and circular-mean (angular-sum) weight alignment.
//
// Mathematical & Specification References:
//   ASTC Format:
//   - J. Nystad, A. Lassen, A. Pomianowski, S. Ellis, & T. Olson, "Adaptive Scalable Texture Compression",
//     ACM High Performance Graphics (HPG), 2012.
//   - Khronos Data Format Specification v1.4, Sections 23.15-23.18 (ASTC weight/endpoint quantization and infill).
//
//   Numerical Linear Algebra, Eigensolvers, PCA, DCT & Quantization:
//   - G. H. Golub & C. F. Van Loan, "Matrix Computations", 4th ed., Johns Hopkins University Press, 2013
//     (ISBN 978-1-4214-0794-4). (Banded Cholesky factorization U^T U = L L^T, 2-pass Modified Gram-Schmidt
//     orthonormalization, cyclic Jacobi symmetric eigensolver, and weighted linear least squares.)
//   - O. K. Smith, "Eigenvalues of a Symmetric 3x3 Matrix", Communications of the ACM, Vol. 4, No. 4,
//     p. 168, April 1961 (doi:10.1145/355578.366316). (Closed-form trigonometric 3x3 symmetric eigensolver.)
//   - H. Wolkowicz & G. P. H. Styan, "Bounds for Eigenvalues Using Traces", Linear Algebra and its Applications,
//     Vol. 29, pp. 471-506, Feb. 1980 (doi:10.1016/0024-3795(80)90258-X). (Theorem 2.1: traceless symmetric
//     eigenvalue upper bound sqrt((n-1)/n) * ||B||_F used to seed 4x4 Laguerre iteration.)
//   - B. N. Parlett, "Laguerre's Method Applied to the Matrix Eigenvalue Problem", Mathematics of Computation,
//     Vol. 18, No. 87, pp. 464-485, July 1964 (doi:10.1090/S0025-5718-1964-0165668-2).
//     (Monotonic convergence of Laguerre's method from above on real-rooted characteristic polynomials.)
//   - K. Pearson, "On Lines and Planes of Closest Fit to Systems of Points in Space", Philosophical Magazine,
//     Series 6, Vol. 2, No. 11, pp. 559-572, Nov. 1901 (doi:10.1080/14786440109462720).
//     (Principal Component Analysis / orthogonal slam-to-line error in weighted RGB/RGBA color space.)
//   - N. Ahmed, T. Natarajan, & K. R. Rao, "Discrete Cosine Transform", IEEE Transactions on Computers,
//     Vol. C-23, No. 1, pp. 90-93, Jan. 1974 (doi:10.1109/T-C.1974.223784).
//     (2D DCT-II basis and Parseval energy ranking for analytical weight-grid downsampling error.)
//   - S. P. Lloyd, "Least Squares Quantization in PCM", IEEE Transactions on Information Theory,
//     Vol. IT-28, No. 2, pp. 129-137, March 1982 (doi:10.1109/TIT.1982.1056489); and Y. Linde, A. Buzo, &
//     R. M. Gray, "An Algorithm for Vector Quantizer Design", IEEE Transactions on Communications,
//     Vol. COM-28, No. 1, pp. 84-95, Jan. 1980 (doi:10.1109/TCOM.1980.1094577).
//     (K-means partition seeding, alternating least-squares endpoint/weight refinement, and Voronoi refinement.)
//
//   Angular-Sum / Circular-Mean Weight-Lattice Alignment:
//   - K. V. Mardia & P. E. Jupp, "Directional Statistics", Wiley, 2000.
//     (Circular mean direction, mean resultant length R-bar, and circular variance 1 - R-bar minimizing
//     weighted squared chord distance on S^1.)
//   - N. I. Fisher, "Statistical Analysis of Circular Data", Cambridge University Press, 1993.
//   - R. G. McKilliam, B. G. Quinn, & I. V. L. Clarkson, "Direction Estimation by Minimum Squared Arc Length",
//     IEEE Transactions on Signal Processing, Vol. 60, No. 5, pp. 2115-2123, May 2012.
//     Paper source code: https://github.com/robbymckilliam/direction_estimation_by_minimum_squared_arc_length
//   - B. G. Quinn, I. V. L. Clarkson, & R. G. McKilliam, "On the Periodogram Estimator of Period from Sparse,
//     Noisy Timing Data", 2013; and R. G. McKilliam, "Lattice Theory, Circular Statistics and Polynomial
//     Phase Signals", PhD thesis, University of Queensland, 2010.
//     (Fitting a shifted 1D lattice b + j*s to noisy scalar samples via the weighted periodogram Z(s).)
//   - Implementation note: As analyzed by McKilliam, Quinn, & Clarkson (2012), the circular mean minimizes
//     squared chord distance (2 - 2*cos(dtheta)) rather than exact wrapped squared quantization error
//     (squared arc length, dtheta^2), and ASTC weight tables are finite and occasionally nonuniform.
//     Accordingly, this encoder uses the circular mean to propose candidate lattice phases, then applies
//     a 1-step closed-form Voronoi L' refinement and scores candidates against the exact legal ASTC
//     dequantization table (and full decoded WSSE) before accepting any change.

#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

#include "basisu_astc_ldr_gencode.h"
#include "basisu_astc_ldr_gencode_cpuid.h"
#include "basisu_astc_ldr_gencode_simd.h"
#include "../transcoder/basisu_transcoder.h"

// Keep SIMD intrinsic headers strictly at global/file scope (NEVER inside namespace basisu::astcg!)
#if BASISU_ASTCG_HAS_SSE41
#include <smmintrin.h>
#endif
#if BASISU_ASTCG_HAS_NEON
#if defined(_MSC_VER) && defined(_M_ARM64) && !defined(__clang__)
#include <arm64_neon.h>
#else
#include <arm_neon.h>
#endif
#endif

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>

// Zero-cost compile-time SIMD dispatch verification hook (no-op in production; enabled in self-test builds).
#ifndef BASISU_ASTCG_SIMD_DISPATCH_HOOK
	#if BASISU_ASTCG_ENABLE_SELF_TESTS
		#define BASISU_ASTCG_SIMD_DISPATCH_HOOK(isa) (::basisu::astcg::s_astcg_simd_dispatch_calls[(uint32_t)(isa)].fetch_add(1, std::memory_order_relaxed))
	#else
		#define BASISU_ASTCG_SIMD_DISPATCH_HOOK(isa) ((void)(isa))
	#endif
#endif

// Avoid std::call_once / std::once_flag (which can pull in exception-handling ABI under -fno-exceptions on WASI/Emscripten).
// Single-threaded WASI and Emscripten builds skip <mutex> entirely; threaded builds use double-checked atomic + std::mutex.
#ifndef ASTCG_SINGLE_THREADED_INIT
#if (defined(__wasi__) && !(defined(_REENTRANT) && BASISU_WASI_THREADS)) || \
    (defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__) && !defined(__EMSCRIPTEN_WASM_WORKERS__) && !defined(_REENTRANT))
#define ASTCG_SINGLE_THREADED_INIT 1
#else
#define ASTCG_SINGLE_THREADED_INIT 0
#endif
#endif

#if !ASTCG_SINGLE_THREADED_INIT
#include <mutex>
#endif

#if defined(_MSC_VER)
#include <intrin.h>
#define ASTCG_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define ASTCG_NOINLINE __attribute__((noinline))
#else
#define ASTCG_NOINLINE
#endif

namespace basisu
{
namespace astcg
{
	using astc_helpers::MAX_BLOCK_DIM;
	using astc_helpers::MAX_BLOCK_PIXELS;
	using astc_helpers::MAX_GRID_WEIGHTS;
	using astc_helpers::MAX_PARTITIONS;
	using astc_helpers::MAX_ENDPOINT_VALS;
	using astc_helpers::NUM_ASTC_BLOCK_SIZES;
	using astc_helpers::NUM_PARTITION_PATTERNS;

	using simd::MAX_BLOCK_DIM_PAD;
	using simd::MAX_BLOCK_PIXELS_PAD;
	using simd::MAX_GRID_WEIGHTS_PAD;
	using simd::MAX_BLOCK_TRI;
	using simd::MAX_BLOCK_TRI_PAD;

#include "basisu_astc_ldr_gencode_simd_kernels.inl"

#if BASISU_ASTCG_ENABLE_SELF_TESTS
	static std::atomic<uint64_t> s_astcg_simd_dispatch_calls[cSimdISACount];

	uint64_t get_simd_dispatch_count(simd_isa isa)
	{
		const uint32_t idx = static_cast<uint32_t>(isa);
		return (idx < static_cast<uint32_t>(cSimdISACount))
			? s_astcg_simd_dispatch_calls[idx].load(std::memory_order_relaxed)
			: 0ULL;
	}

	void reset_simd_dispatch_counts()
	{
		for (uint32_t i = 0; i < static_cast<uint32_t>(cSimdISACount); i++)
			s_astcg_simd_dispatch_calls[i].store(0ULL, std::memory_order_relaxed);
	}
#endif

	static const float EPS_TINY = 1e-12f;
	static const float EPS_SMALL = 1e-6f;
	static const float PI_F = 3.14159265358979323846f;
	static const double PI_D = 3.14159265358979323846;

	//----------------------------------------------------------------------------------------------------
	// Basic math, NaN/Inf safety, and bitmask helpers
	//----------------------------------------------------------------------------------------------------

	static inline float safe_sqrtf(float x)
	{
		return (x > 0.0f) ? sqrtf(x) : 0.0f;
	}

	static inline float clampf(float v, float lo, float hi)
	{
		if (!(v >= lo))
			return lo;
		if (v > hi)
			return hi;
		return v;
	}

	static inline double safe_clamp_d(double v, double lo, double hi)
	{
		if (!(v >= lo))
			return lo;
		if (v > hi)
			return hi;
		return v;
	}

	static inline int round_clamp_i(float v, int lo, int hi)
	{
		if (!(v >= (float)lo))
			return lo;
		if (v >= (float)hi)
			return hi;
		// When lo >= 0 (37/38 call sites), v >= 0 so v + 0.5f >= 0.5f > 0 and truncation matches floorf() bit-exactly
		// while eliminating out-of-line libm floorf@PLT calls on baseline SSE2 x86-64.
		if (lo >= 0)
			return (int)(v + 0.5f);
		const int iv = (v >= 0.0f) ? (int)(v + 0.5f) : (int)floorf(v + 0.5f);
		return clamp(iv, lo, hi);
	}

	static cpu_caps s_cpu_caps;

	[[maybe_unused]] static inline uint32_t popcnt64_portable(uint64_t x)
	{
		return basist::popcount64_swar(x);
	}

	static inline uint32_t popcnt64(uint64_t x)
	{
		const uint32_t res = basist::popcount64(x);
#if BASISU_DEBUG_CHECKS
		{
			uint32_t ref = 0;
			for (uint64_t t = x; t != 0; t &= (t - 1u))
				ref++;
			assert(res == ref);
			assert(popcnt64_portable(x) == ref);
			BASISU_NOTE_UNUSED(ref);
		}
#endif
		return res;
	}

	struct bitmask192
	{
		uint64_t m[3];

		inline void clear() { m[0] = 0; m[1] = 0; m[2] = 0; }
		inline void set_bit(uint32_t idx)
		{
			assert(idx < 192);
			m[idx >> 6] |= (1ULL << (idx & 63));
		}
		inline uint32_t xor_popcount(const bitmask192& o) const
		{
			return popcnt64(m[0] ^ o.m[0]) + popcnt64(m[1] ^ o.m[1]) + popcnt64(m[2] ^ o.m[2]);
		}
		inline uint32_t and_popcount(const bitmask192& o) const
		{
			return popcnt64(m[0] & o.m[0]) + popcnt64(m[1] & o.m[1]) + popcnt64(m[2] & o.m[2]);
		}
	};

	static inline uint32_t get_header_bits(uint32_t num_parts, bool dual_plane, bool mixed_cem)
	{
		uint32_t bits = (num_parts == 1) ? 17u : 29u;
		if ((num_parts > 1) && mixed_cem)
			bits += 3u * num_parts - 4u;
		if (dual_plane)
			bits += 2u;
		return bits;
	}

	static inline bool cem_has_alpha(uint32_t cem)
	{
		return (cem == astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT) ||
			(cem == astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS) ||
			(cem == astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A) ||
			(cem == astc_helpers::CEM_LDR_RGBA_DIRECT) ||
			(cem == astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET);
	}

	static inline bool cem_is_lum(uint32_t cem)
	{
		return (cem == astc_helpers::CEM_LDR_LUM_DIRECT) ||
			(cem == astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS) ||
			(cem == astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT) ||
			(cem == astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS);
	}

	static inline bool cem_is_base_scale(uint32_t cem)
	{
		return (cem == astc_helpers::CEM_LDR_RGB_BASE_SCALE) ||
			(cem == astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A);
	}

	[[maybe_unused]] static inline bool cem_is_valid_ldr(uint32_t cem)
	{
		switch (cem)
		{
		case astc_helpers::CEM_LDR_LUM_DIRECT:
		case astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS:
		case astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT:
		case astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS:
		case astc_helpers::CEM_LDR_RGB_BASE_SCALE:
		case astc_helpers::CEM_LDR_RGB_DIRECT:
		case astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET:
		case astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A:
		case astc_helpers::CEM_LDR_RGBA_DIRECT:
		case astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET:
			return true;
		default:
			return false;
		}
	}

	static inline bool are_cems_packable_together(uint32_t num_parts, const uint8_t* pCems, bool& out_mixed, uint32_t& out_total_vals)
	{
		assert((num_parts >= 1) && (num_parts <= MAX_PARTITIONS));
		if ((num_parts < 1) || (num_parts > MAX_PARTITIONS))
			return false;
		uint32_t lo = 255, hi = 0;
		uint32_t total_vals = 0;
		for (uint32_t i = 0; i < num_parts; i++)
		{
			const uint32_t c = pCems[i];
			assert(cem_is_valid_ldr(c));
			if (c < lo) lo = c;
			if (c > hi) hi = c;
			total_vals += astc_helpers::get_num_cem_values(c);
		}
		out_total_vals = total_vals;
		out_mixed = (num_parts > 1) && (lo != hi);
		if (total_vals > MAX_ENDPOINT_VALS)
			return false;
		if ((num_parts > 1) && ((hi >> 2) > (1u + (lo >> 2))))
			return false;
		return true;
	}

	//----------------------------------------------------------------------------------------------------
	// Global precomputed tables (shared + lazily initialized per block size)
	//----------------------------------------------------------------------------------------------------

	// Endpoint ISE range [4..20] or -1 for (total_cem_vals in 0..18, remaining_bits in 0..128)
	static int8_t s_ep_range_for_bits[MAX_ENDPOINT_VALS + 1][129];

	// 1D orthonormal DCT-II basis for block dims B in [4..12]: s_dct_cos[B][k][n]
	static float s_dct_cos[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM][MAX_BLOCK_DIM];

	// Separable 1D Moore-Penrose pseudoinverse T^+ = (T^T T)^-1 T^T of ASTC 1D bilinear upsample matrix
	// Indexed as s_pinv1d[B][G][g][x] for B in [4..12], G in [2..B], zero-padded to MAX_BLOCK_DIM_PAD (16)
	static float s_pinv1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];

	// Orthonormal basis Q (G x B rows) spanning col(T) of ASTC 1D bilinear upsample matrix (zero-padded to 16)
	static float s_orth1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];

	// Packed upper-triangular 1D projection matrices P = Q^T Q (off-diagonals pre-doubled by 2.0f), zero-padded to 80
	static float s_proj1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_TRI_PAD];

	// Separable 1D ASTC bilinear upsample tables for register-resident 2-pass & monotonic-window SIMD upsampling
	static uint8_t  s_up1d_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD];
	static uint8_t  s_up1d_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD];
	static float    s_up1d_w0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD];
	static float    s_up1d_w1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM_PAD];
	static uint8_t  s_up1d_xg01[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][32];
	static uint8_t  s_up1d_shuf4_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][3][16];
	static uint8_t  s_up1d_shuf4_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][3][16];
	static uint32_t s_up1d_perm8_g0[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][8];
	static uint32_t s_up1d_perm8_g1[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][8];

	// Precomputed exact legal ASTC weight tables & linearly interpolated trig LUT for angular-sum weight alignment (~12.5 KB)
	static const uint32_t ANG_TRIG_LUT_SIZE = 1024u;
	struct angular_weight_table
	{
		uint32_t m_num_levels;
		float m_a[astc_helpers::MAX_WEIGHTS];          // exact u_k / 64.0f
		float m_mid[astc_helpers::MAX_WEIGHTS];        // exact (u_k + u_{k+1}) / 128.0f, m_mid[K-1] = 2.0f
		uint8_t m_u[astc_helpers::MAX_WEIGHTS];        // integer dequantized weight u_k in [0, 64]
		uint8_t m_rank_to_ise[astc_helpers::MAX_WEIGHTS];
		uint8_t m_floor_rank[65];                      // largest rank k with u_k <= v
	};
	static angular_weight_table s_ang_wtab[astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE - astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE + 1];
	static float s_weight_ise_to_t[astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE + 1][32];
	static float s_ang_cos[ANG_TRIG_LUT_SIZE + 1];
	static float s_ang_sin[ANG_TRIG_LUT_SIZE + 1];

#include "basisu_astc_ldr_gencode_centiles.inl"

	// Valid weight grid config for a block size
	struct grid_mode_entry
	{
		uint8_t m_gw;
		uint8_t m_gh;
		uint8_t m_w_ise;
		uint8_t m_weight_bits;
		// Minimum effort tier [0..8] at which this mode is enabled for [profile 0..3][p_idx = P-1 in 0..3] (8 = unpruned e=8..10 only)
		uint8_t m_centile_tier[4][4];
	};

	// Precomputed geometry & sparse upsample influence lists for a (bw, bh) x (gw, gh) pair
	struct grid_geom_table
	{
		bool m_valid = false;
		bool m_has_mode = false;       // true if at least one legal SP or DP ASTC mode uses this (gw, gh)
		bool m_nonsep_infill = false;  // true if ASTC's rounded 2D infill (fX*fY+8)>>4 differs from separable Kronecker product
		uint8_t m_chol_bw = 0;         // lower bandwidth (gw + 1) of banded Cholesky L of U^T U
		uint32_t m_chol_ofs = 0;       // offset into block_size_tables::m_chol_pool (stride = m_chol_bw + 1 floats/row)
		float m_weight_gamma = 1.0f;   // mean_ti(sum_k a_{ti,k}^2): bilinear variance attenuation of grid weight quant noise

		// Row-oriented exact 2D ASTC upsample weights (fX*fY+8)>>4 for gather-free SIMD / scalar_emu upsampling
		uint8_t m_row_w01[MAX_BLOCK_DIM][32]; // interleaved {w00[y][x], w01[y][x]}, trailing [2*bw..31] == 0
		uint8_t m_row_w23[MAX_BLOCK_DIM][32]; // interleaved {w10[y][x], w11[y][x]}, trailing [2*bw..31] == 0
#if BASISU_ASTCG_HAS_NEON
		// Planar non-interleaved rows for ARM64 NEON upsampling
		uint8_t m_neon_row_w00[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
		uint8_t m_neon_row_w01[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
		uint8_t m_neon_row_w10[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
		uint8_t m_neon_row_w11[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
#endif

		// Sparse columns of upsample matrix U: for grid point g in [0, gw*gh),
		// entries [m_inf_ofs[g] .. m_inf_ofs[g+1]) give affected texel index and weight in [1..16].
		uint16_t m_inf_ofs[MAX_GRID_WEIGHTS + 1];
		uint8_t m_inf_texel[MAX_BLOCK_PIXELS * 4];
		uint8_t m_inf_w16[MAX_BLOCK_PIXELS * 4];
		float m_inf_wf[MAX_BLOCK_PIXELS * 4];
		float m_inv_diag_AtA[MAX_GRID_WEIGHTS];
		// Exact neighbor overlap bitmask for incremental weight polish dirty-grid tracking (E4):
		// bit g2 is set in m_grid_nbr_mask[g1] iff grid points g1 and g2 share at least one influenced texel.
		uint64_t m_grid_nbr_mask[MAX_GRID_WEIGHTS];
	};
	static_assert(MAX_GRID_WEIGHTS <= 64, "m_grid_nbr_mask assumes MAX_GRID_WEIGHTS <= 64");

	struct unique_partition
	{
		uint16_t m_seed;
		uint8_t m_part[MAX_BLOCK_PIXELS];
		uint8_t m_subset_ofs[MAX_PARTITIONS + 1];
		uint8_t m_subset_texels[MAX_BLOCK_PIXELS];
		bitmask192 m_mask[MAX_PARTITIONS];
	};

	struct block_size_tables
	{
		uint32_t m_bs_idx = 0;
		uint32_t m_bw = 0;
		uint32_t m_bh = 0;
		uint32_t m_num_pixels = 0;

		basisu::vector<grid_mode_entry> m_sp_modes; // single-plane modes
		basisu::vector<grid_mode_entry> m_dp_modes; // dual-plane modes

		// Compact pre-filtered Stage-A (P=1) active mode index lists per [prof][eff] (B6)
		basisu::vector<uint16_t> m_centile_sp_modes[4][8];
		basisu::vector<uint16_t> m_centile_dp_modes[4][8];
		// Compact pre-filtered Stage-B/C/D (P=2..4 -> p_idx-1 in 0..2) active mode index lists per [prof][p_idx-1][eff]
		basisu::vector<uint16_t> m_centile_mp_sp_modes[4][3][8];
		basisu::vector<uint16_t> m_centile_mp_dp_modes[4][3][8];
		// True iff m_centile_sp_modes[prof][eff] contains any mode with w_ise <= 2 (gates compute_sp_w_qerr)
		bool m_centile_sp_has_low_wise[4][8];

		// Active (gw, gh) grid bitmasks derived from centile mode tiers:
		// bit (gw - 2) is set in [prof][p_idx][eff][gh - 2] iff any mode active at <= eff uses (gw, gh).
		uint16_t m_active_grid_mask[4][4][8][11];

		// Compact lazy pool of valid (gw, gh) geometry tables (cuts static BSS from ~8.9 MB to ~120 KB!)
		int8_t m_geom_idx[11][11];
		uint16_t m_valid_grid_mask[11];
		basisu::vector<grid_geom_table> m_geom_pool;

		inline const grid_geom_table* get_geom(uint32_t gw, uint32_t gh) const
		{
			assert((gw >= 2u) && (gw <= MAX_BLOCK_DIM) && (gh >= 2u) && (gh <= MAX_BLOCK_DIM));
			const int8_t idx = m_geom_idx[gh - 2u][gw - 2u];
			return (idx >= 0) ? &m_geom_pool[(size_t)idx] : nullptr;
		}

		// Compact lazily-allocated pool of float32 banded Cholesky factors L (U^T U = L L^T, computed in double)
		// for non-separable rounded-infill grids. Row i stores [1/L[i][i], L[i][i-1], ..., L[i][i-bw]].
		basisu::vector<float> m_chol_pool;

		// Unique partition tables for subsets = 2, 3, 4 (indexed by num_subsets - 2)
		basisu::vector<unique_partition> m_parts[3];

		// Compact L1D-resident SoA partition bitmasks for fast Stage-1 screening (B5)
		struct part_soa64
		{
			uint64_t m[4];
			uint8_t cnt[4];
		};
		basisu::vector<uint64_t> m_p2_mask0_lo;   // padded +8 trailing zeros for SIMD Hamming scan
		basisu::vector<bitmask192> m_p2_mask0;
		basisu::vector<uint64_t> m_p2_mask0_w0;   // SoA words for n > 64, padded +8 trailing zeros
		basisu::vector<uint64_t> m_p2_mask0_w1;
		basisu::vector<uint64_t> m_p2_mask0_w2;
		basisu::vector<part_soa64> m_p34_soa64[2]; // [0]=P3, [1]=P4 (populated when m_num_pixels <= 64)

		// Direct ASTC seed -> unique index (-1 if degenerate/duplicate) for fast lookup
		int16_t m_seed_to_unique[3][NUM_PARTITION_PATTERNS];
	};

#if ASTCG_SINGLE_THREADED_INIT
	static bool s_shared_inited = false;
	static bool s_bs_inited[NUM_ASTC_BLOCK_SIZES] = {};
#else
	struct init_flag_u8
	{
		std::atomic<uint8_t> v{ 0 };
	};
	static std::atomic<uint8_t> s_shared_init_state{ 0 };
	static init_flag_u8 s_bs_init_state[NUM_ASTC_BLOCK_SIZES];
	static std::mutex s_init_mutex;
#endif
	static block_size_tables s_bs_tables[NUM_ASTC_BLOCK_SIZES];

	// Invert small symmetric positive-definite matrix (n <= 12) in double via Gauss-Jordan with partial pivoting
	static bool invert_matrix_double(const double* pSrc, double* pDst, uint32_t n)
	{
		assert((n >= 2) && (n <= MAX_BLOCK_DIM));
		double aug[MAX_BLOCK_DIM][MAX_BLOCK_DIM * 2];
		for (uint32_t r = 0; r < n; r++)
		{
			for (uint32_t c = 0; c < n; c++)
			{
				aug[r][c] = pSrc[r * n + c];
				aug[r][n + c] = (r == c) ? 1.0 : 0.0;
			}
		}

		for (uint32_t col = 0; col < n; col++)
		{
			uint32_t pivot = col;
			double max_abs = fabs(aug[col][col]);
			for (uint32_t r = col + 1; r < n; r++)
			{
				double a = fabs(aug[r][col]);
				if (a > max_abs)
				{
					max_abs = a;
					pivot = r;
				}
			}
			if (max_abs < 1e-12)
				return false;

			if (pivot != col)
			{
				for (uint32_t c = 0; c < 2 * n; c++)
					std::swap(aug[col][c], aug[pivot][c]);
			}

			const double inv_piv = 1.0 / aug[col][col];
			for (uint32_t c = 0; c < 2 * n; c++)
				aug[col][c] *= inv_piv;

			for (uint32_t r = 0; r < n; r++)
			{
				if (r == col)
					continue;
				const double factor = aug[r][col];
				if (factor != 0.0)
				{
					for (uint32_t c = 0; c < 2 * n; c++)
						aug[r][c] -= factor * aug[col][c];
				}
			}
		}

		for (uint32_t r = 0; r < n; r++)
		{
			for (uint32_t c = 0; c < n; c++)
			{
				pDst[r * n + c] = aug[r][n + c];
				assert(std::isfinite(pDst[r * n + c]));
			}
		}
		return true;
	}

	static void init_shared_tables_once()
	{
		// Note: invoked by basisu_encoder_init() (before g_library_initialized flips true) or lazily on first use.
		astc_helpers::init_tables();

		// 1. Exact endpoint ISE range lookup table
		for (uint32_t vals = 0; vals <= MAX_ENDPOINT_VALS; vals++)
		{
			for (uint32_t bits = 0; bits <= 128; bits++)
			{
				int8_t best = -1;
				if (vals >= 2)
				{
					for (int k = (int)astc_helpers::LAST_VALID_ENDPOINT_ISE_RANGE; k >= (int)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE; k--)
					{
						if (astc_helpers::get_ise_sequence_bits((int)vals, k) <= (int)bits)
						{
							best = (int8_t)k;
							break;
						}
					}
				}
				s_ep_range_for_bits[vals][bits] = best;
			}
		}

		// 1b. Precomputed float weight LUT: s_weight_ise_to_t[w_ise][ise] = (float)m_ISE_to_val[ise] / 64.0f
		memset(s_weight_ise_to_t, 0, sizeof(s_weight_ise_to_t));
		for (uint32_t w_ise = astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE; w_ise <= astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE; w_ise++)
		{
			const auto& wt = astc_helpers::g_dequant_tables.get_weight_tab(w_ise);
			const uint32_t lv = astc_helpers::get_ise_levels(w_ise);
			for (uint32_t k = 0; k < lv; k++)
				s_weight_ise_to_t[w_ise][k] = (float)wt.m_ISE_to_val[k] * (1.0f / 64.0f);
		}

		// 2. Orthonormal 1D DCT-II basis for B in [4..12]
		memset(s_dct_cos, 0, sizeof(s_dct_cos));
		for (uint32_t B = 4; B <= MAX_BLOCK_DIM; B++)
		{
			const double s0 = sqrt(1.0 / (double)B);
			const double sk = sqrt(2.0 / (double)B);
			for (uint32_t k = 0; k < B; k++)
			{
				const double scale = (k == 0) ? s0 : sk;
				for (uint32_t n = 0; n < B; n++)
				{
					const double angle = (PI_D * ((double)n + 0.5) * (double)k) / (double)B;
					s_dct_cos[B][k][n] = basisu::det_narrow_f32(scale * std::cos(angle));
				}
			}
		}

		// 3. Exact 1D ASTC bilinear upsample matrix T, its Moore-Penrose pseudoinverse T^+ = (T^T T)^-1 T^T,
		//    an orthonormal basis Q (G x B) for col(T) via 2-pass Modified Gram-Schmidt, packed projection P = Q^T Q, and 1D upsample LUTs.
		memset(s_pinv1d, 0, sizeof(s_pinv1d));
		memset(s_orth1d, 0, sizeof(s_orth1d));
		memset(s_proj1d, 0, sizeof(s_proj1d));
		memset(s_up1d_g0, 0, sizeof(s_up1d_g0));
		memset(s_up1d_g1, 0, sizeof(s_up1d_g1));
		memset(s_up1d_w0, 0, sizeof(s_up1d_w0));
		memset(s_up1d_w1, 0, sizeof(s_up1d_w1));
		memset(s_up1d_xg01, 0x80, sizeof(s_up1d_xg01));
		memset(s_up1d_shuf4_g0, 0, sizeof(s_up1d_shuf4_g0));
		memset(s_up1d_shuf4_g1, 0, sizeof(s_up1d_shuf4_g1));
		memset(s_up1d_perm8_g0, 0, sizeof(s_up1d_perm8_g0));
		memset(s_up1d_perm8_g1, 0, sizeof(s_up1d_perm8_g1));
		for (uint32_t B = 4; B <= MAX_BLOCK_DIM; B++)
		{
			const uint32_t scale = (1024u + B / 2u) / (B - 1u);
			for (uint32_t G = 2; G <= B; G++)
			{
				if (G == B)
				{
					uint32_t pk = 0;
					for (uint32_t i = 0; i < B; i++)
					{
						s_pinv1d[B][G][i][i] = 1.0f;
						s_orth1d[B][G][i][i] = 1.0f;
						s_up1d_g0[B][G][i] = (uint8_t)i;
						s_up1d_g1[B][G][i] = (uint8_t)i;
						s_up1d_w0[B][G][i] = 1.0f;
						s_up1d_w1[B][G][i] = 0.0f;
						for (uint32_t j = i; j < B; j++)
							s_proj1d[B][G][pk++] = (i == j) ? 1.0f : 0.0f;
					}
				}
				else
				{
					double T[MAX_BLOCK_DIM][MAX_BLOCK_DIM];
					memset(T, 0, sizeof(T));
					for (uint32_t x = 0; x < B; x++)
					{
						const uint32_t gCoord = (scale * x * (G - 1u) + 32u) >> 6;
						const uint32_t j = gCoord >> 4;
						const uint32_t f = gCoord & 0xFu;
						assert(j < G);
						s_up1d_g0[B][G][x] = (uint8_t)j;
						s_up1d_g1[B][G][x] = (uint8_t)((f > 0u) ? (j + 1u) : j);
						s_up1d_w0[B][G][x] = (float)(16u - f) * (1.0f / 16.0f);
						s_up1d_w1[B][G][x] = (float)f * (1.0f / 16.0f);
						T[x][j] += (double)(16u - f) / 16.0;
						if (f > 0)
						{
							assert(j + 1u < G);
							T[x][j + 1u] += (double)f / 16.0;
						}
					}

					double AtA[MAX_BLOCK_DIM * MAX_BLOCK_DIM];
					for (uint32_t r = 0; r < G; r++)
					{
						for (uint32_t c = 0; c < G; c++)
						{
							double s = 0.0;
							for (uint32_t x = 0; x < B; x++)
								s += T[x][r] * T[x][c];
							AtA[r * G + c] = s;
						}
					}

					double invAtA[MAX_BLOCK_DIM * MAX_BLOCK_DIM];
					bool ok = invert_matrix_double(AtA, invAtA, G);
					assert(ok);
					if (ok)
					{
						for (uint32_t g = 0; g < G; g++)
						{
							for (uint32_t x = 0; x < B; x++)
							{
								double s = 0.0;
								for (uint32_t k = 0; k < G; k++)
									s += invAtA[g * G + k] * T[x][k];
								s_pinv1d[B][G][g][x] = (float)s;
								assert(std::isfinite(s_pinv1d[B][G][g][x]));
							}
						}
					}
					else
					{
						memset(s_pinv1d[B][G], 0, sizeof(s_pinv1d[B][G]));
					}

					// 2-pass Modified Gram-Schmidt on the G columns of T -> orthonormal rows Q[g][x]
					double Q[MAX_BLOCK_DIM][MAX_BLOCK_DIM];
					memset(Q, 0, sizeof(Q));
					for (uint32_t g = 0; g < G; g++)
					{
						for (uint32_t x = 0; x < B; x++)
							Q[g][x] = T[x][g];
						for (uint32_t pass = 0; pass < 2; pass++)
						{
							for (uint32_t prev = 0; prev < g; prev++)
							{
								double dot = 0.0;
								for (uint32_t x = 0; x < B; x++)
									dot += Q[g][x] * Q[prev][x];
								for (uint32_t x = 0; x < B; x++)
									Q[g][x] -= dot * Q[prev][x];
							}
						}
						double norm2 = 0.0;
						for (uint32_t x = 0; x < B; x++)
							norm2 += Q[g][x] * Q[g][x];
						assert(norm2 > 1e-12);
						const double inv_norm = (norm2 > 1e-12) ? (1.0 / sqrt(norm2)) : 0.0;
						for (uint32_t x = 0; x < B; x++)
						{
							Q[g][x] *= inv_norm;
							s_orth1d[B][G][g][x] = (float)Q[g][x];
							assert(std::isfinite(s_orth1d[B][G][g][x]));
						}
					}

					// Packed upper-triangular projection matrix P = Q^T Q (off-diagonals pre-doubled by 2.0 for trace dot product)
					uint32_t pk = 0;
					for (uint32_t y1 = 0; y1 < B; y1++)
					{
						for (uint32_t y2 = y1; y2 < B; y2++)
						{
							double s = 0.0;
							for (uint32_t g = 0; g < G; g++)
								s += Q[g][y1] * Q[g][y2];
							s_proj1d[B][G][pk++] = (float)((y1 == y2) ? s : (2.0 * s));
						}
					}
				}

				// Pad s_up1d_g0/g1 tail [B..15] with g[B-1] (preserves monotonic-window invariant max-min < W!),
				// and build interleaved xg01, 4-wide byte shuffle masks, and 8-wide AVX2 permute indices.
				for (uint32_t x = B; x < MAX_BLOCK_DIM_PAD; x++)
				{
					s_up1d_g0[B][G][x] = s_up1d_g0[B][G][B - 1u];
					s_up1d_g1[B][G][x] = s_up1d_g1[B][G][B - 1u];
					s_up1d_w0[B][G][x] = 0.0f;
					s_up1d_w1[B][G][x] = 0.0f;
				}
				for (uint32_t x = 0; x < B; x++)
				{
					s_up1d_xg01[B][G][x * 2u]      = s_up1d_g0[B][G][x];
					s_up1d_xg01[B][G][x * 2u + 1u] = s_up1d_g1[B][G][x];
				}
				for (uint32_t ch = 0; ch < 3u; ch++)
				{
					const uint32_t c0 = ch * 4u;
					const uint32_t base0 = s_up1d_g0[B][G][c0];
					const uint32_t base1 = s_up1d_g1[B][G][c0];
					for (uint32_t k = 0; k < 4u; k++)
					{
						const uint32_t d0 = (uint32_t)s_up1d_g0[B][G][c0 + k] - base0;
						const uint32_t d1 = (uint32_t)s_up1d_g1[B][G][c0 + k] - base1;
						assert((d0 < 4u) && (d1 < 4u));
						for (uint32_t b = 0; b < 4u; b++)
						{
							s_up1d_shuf4_g0[B][G][ch][k * 4u + b] = (uint8_t)(d0 * 4u + b);
							s_up1d_shuf4_g1[B][G][ch][k * 4u + b] = (uint8_t)(d1 * 4u + b);
						}
					}
				}
				{
					const uint32_t base0 = s_up1d_g0[B][G][0];
					const uint32_t base1 = s_up1d_g1[B][G][0];
					for (uint32_t k = 0; k < 8u; k++)
					{
						const uint32_t d0 = (uint32_t)s_up1d_g0[B][G][k] - base0;
						const uint32_t d1 = (uint32_t)s_up1d_g1[B][G][k] - base1;
						assert((d0 < 8u) && (d1 < 8u));
						s_up1d_perm8_g0[B][G][k] = d0;
						s_up1d_perm8_g1[B][G][k] = d1;
					}
				}
			}
		}

		// 4. Exact legal ASTC weight tables & linearly interpolated trig LUT for angular-sum weight alignment
		memset(s_ang_wtab, 0, sizeof(s_ang_wtab));
		for (uint32_t r_w = astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE; r_w <= astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE; r_w++)
		{
			angular_weight_table& wt = s_ang_wtab[r_w - astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE];
			const auto& tab = astc_helpers::g_dequant_tables.get_weight_tab(r_w);
			const uint32_t K = (uint32_t)astc_helpers::get_ise_levels(r_w);
			assert((K >= 2u) && (K <= 32u));
			if ((K < 2u) || (K > 32u))
				continue;
			wt.m_num_levels = K;
			for (uint32_t k = 0; k < K; k++)
			{
				const uint8_t ise = tab.m_rank_to_ISE[k];
				const uint8_t u = tab.m_ISE_to_val[ise];
				wt.m_rank_to_ise[k] = ise;
				wt.m_u[k] = u;
				wt.m_a[k] = (float)u * (1.0f / 64.0f);
			}
			for (uint32_t k = 0; k + 1u < K; k++)
			{
				assert(wt.m_u[k + 1u] >= wt.m_u[k] + 2u);
				wt.m_mid[k] = (float)((uint32_t)wt.m_u[k] + (uint32_t)wt.m_u[k + 1u]) * (1.0f / 128.0f);
			}
			wt.m_mid[K - 1u] = 2.0f;
			uint32_t cur = 0;
			for (uint32_t v = 0; v <= 64u; v++)
			{
				while ((cur + 1u < K) && (wt.m_u[cur + 1u] <= v))
					cur++;
				wt.m_floor_rank[v] = (uint8_t)cur;
			}
		}
		for (uint32_t i = 0; i <= ANG_TRIG_LUT_SIZE; i++)
		{
			const double angle = (2.0 * PI_D * (double)i) / (double)ANG_TRIG_LUT_SIZE;
			s_ang_cos[i] = (i == ANG_TRIG_LUT_SIZE) ? 1.0f : basisu::det_narrow_f32(std::cos(angle));
			s_ang_sin[i] = (i == ANG_TRIG_LUT_SIZE) ? 0.0f : basisu::det_narrow_f32(std::sin(angle));
		}
		// Isolated runtime CPU capability detection (lives in basisu_astc_ldr_gencode_cpuid.cpp)
		detect_cpu_caps(s_cpu_caps);
	}

	static void init_block_size_tables_once(uint32_t bs_idx)
	{
#if ASTCG_SINGLE_THREADED_INIT
		assert(s_shared_inited);
#else
		assert(s_shared_init_state.load(std::memory_order_relaxed) != 0);
#endif

		assert(bs_idx < NUM_ASTC_BLOCK_SIZES);
		block_size_tables& tbl = s_bs_tables[bs_idx];
		tbl.m_bs_idx = bs_idx;
		astc_helpers::get_astc_block_size_by_index(bs_idx, tbl.m_bw, tbl.m_bh);
		tbl.m_num_pixels = tbl.m_bw * tbl.m_bh;
		const bool small_block = astc_helpers::is_small_block(tbl.m_bw, tbl.m_bh);

		// 1. Enumerate all valid ASTC 2D weight-grid modes for this block size
		tbl.m_sp_modes.clear();
		tbl.m_dp_modes.clear();
		bool has_mode_grid[11][11];
		memset(has_mode_grid, 0, sizeof(has_mode_grid));

		for (uint32_t dp = 0; dp <= 1; dp++)
		{
			// Order finest grids first so analytical raw_ds early-outs prune coarse grids immediately!
			for (uint32_t gh = tbl.m_bh; gh >= 2; gh--)
			{
				for (uint32_t gw = tbl.m_bw; gw >= 2; gw--)
				{
					const uint32_t num_weights = (dp ? 2u : 1u) * gw * gh;
					if (num_weights > MAX_GRID_WEIGHTS)
						continue;

					for (uint32_t w_ise = astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE; w_ise <= astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE; w_ise++)
					{
						const int wbits = astc_helpers::get_ise_sequence_bits((int)num_weights, (int)w_ise);
						if ((wbits < 24) || (wbits > 96))
							continue;

						// Verify block mode config bits via basisu_astc_helpers::pack_astc_block
						astc_helpers::log_astc_block probe;
						probe.clear();
						probe.m_grid_width = (uint8_t)gw;
						probe.m_grid_height = (uint8_t)gh;
						probe.m_weight_ise_range = (uint8_t)w_ise;
						probe.m_endpoint_ise_range = (uint8_t)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE;
						probe.m_dual_plane = (dp != 0);
						probe.m_color_component_selector = 0;
						probe.m_num_partitions = 1;
						probe.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_LUM_DIRECT;

						astc_helpers::astc_block dummy_phys;
						if (!astc_helpers::pack_astc_block(dummy_phys, probe, nullptr, nullptr, astc_helpers::cValidateEarlyOutAtEndpointISEChecks))
							continue;

						// Ensure at least the smallest 2-val single-subset CEM fits (4-level minimum endpoint ISE)
						const uint32_t hdr = get_header_bits(1, dp != 0, false);
						if ((int)hdr + wbits > 128)
							continue;
						if (s_ep_range_for_bits[2][128u - hdr - (uint32_t)wbits] < (int8_t)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE)
							continue;

						grid_mode_entry e;
						e.m_gw = (uint8_t)gw;
						e.m_gh = (uint8_t)gh;
						e.m_w_ise = (uint8_t)w_ise;
						e.m_weight_bits = (uint8_t)wbits;
						memset(e.m_centile_tier, 8, sizeof(e.m_centile_tier));

						if (dp)
							tbl.m_dp_modes.push_back(e);
						else
							tbl.m_sp_modes.push_back(e);
						has_mode_grid[gh - 2][gw - 2] = true;
					}
				}
			}
		}

		// 1b. Populate per-mode centile effort tiers and active (gw, gh) grid bitmasks from static Step-2 oracle tables
		memset(tbl.m_active_grid_mask, 0, sizeof(tbl.m_active_grid_mask));
		const uint32_t mode_pool_size = (uint32_t)(sizeof(s_centile_mode_pool) / sizeof(s_centile_mode_pool[0]));
		BASISU_NOTE_UNUSED(mode_pool_size);
		for (uint32_t prof = 0; prof < 4u; prof++)
		{
			const centile_profile_desc& cd = s_centile_profiles[bs_idx][prof];
			for (uint32_t p_idx = 0; p_idx < 4u; p_idx++)
			{
				const uint32_t ofs = cd.m_mode_ofs[p_idx];
				uint32_t prev_cnt = 0;
				for (uint32_t tier = 0; tier < 8u; tier++)
				{
					uint32_t cur_cnt = cd.m_mode_tier_cnt[p_idx][tier];
					if (cur_cnt == 0u)
					{
						if ((p_idx == 1u) && (tier == 0u))
							cur_cnt = minimum<uint32_t>(24u, cd.m_mode_tier_cnt[1][1]);
						else if ((p_idx == 2u) && ((tier == 1u) || (tier == 2u)))
							cur_cnt = minimum<uint32_t>((tier == 1u) ? 14u : 19u, cd.m_mode_tier_cnt[2][3]);
						else if ((p_idx == 3u) && (tier == 3u))
							cur_cnt = minimum<uint32_t>(18u, cd.m_mode_tier_cnt[3][5]);
					}
					if (cur_cnt < prev_cnt)
						cur_cnt = prev_cnt;
					assert(cur_cnt >= prev_cnt);
					assert((cur_cnt == 0u) || ((ofs + cur_cnt) <= mode_pool_size));
					for (uint32_t i = prev_cnt; i < cur_cnt; i++)
					{
						const uint16_t sk = s_centile_mode_pool[ofs + i];
						const uint8_t dp = (uint8_t)((sk >> 12) & 1u);
						const uint8_t gw = (uint8_t)(((sk >> 8) & 15u) + 2u);
						const uint8_t gh = (uint8_t)(((sk >> 4) & 15u) + 2u);
						const uint8_t wi = (uint8_t)(sk & 15u);
						auto& mvec = dp ? tbl.m_dp_modes : tbl.m_sp_modes;
						for (uint32_t mi = 0; mi < mvec.size(); mi++)
						{
							if ((mvec[mi].m_gw == gw) && (mvec[mi].m_gh == gh) && (mvec[mi].m_w_ise == wi))
							{
								if (tier < mvec[mi].m_centile_tier[prof][p_idx])
									mvec[mi].m_centile_tier[prof][p_idx] = (uint8_t)tier;
								break;
							}
						}
					}
					prev_cnt = cur_cnt;
				}
			}

			// Always preserve 1:1 full-res (bw x bh) weight modes (zero downsample cost; critical for sharp edges, sprites & binary masks on <=64px sizes!)
			for (uint32_t mi = 0; mi < tbl.m_sp_modes.size(); mi++)
			{
				grid_mode_entry& m = tbl.m_sp_modes[mi];
				if ((m.m_gw == tbl.m_bw) && (m.m_gh == tbl.m_bh))
				{
					m.m_centile_tier[prof][0] = 0u;
					m.m_centile_tier[prof][1] = 0u;
				}
			}
			for (uint32_t mi = 0; mi < tbl.m_dp_modes.size(); mi++)
			{
				grid_mode_entry& m = tbl.m_dp_modes[mi];
				if ((m.m_gw == tbl.m_bw) && (m.m_gh == tbl.m_bh))
				{
					m.m_centile_tier[prof][0] = 0u;
					if (prof < 2u)
						m.m_centile_tier[prof][1] = 0u;
				}
			}

			for (uint32_t eff = 0; eff < 8u; eff++)
			{
				tbl.m_centile_sp_modes[prof][eff].clear();
				tbl.m_centile_dp_modes[prof][eff].clear();
				tbl.m_centile_sp_has_low_wise[prof][eff] = false;
				for (uint32_t mp = 0; mp < 3u; mp++)
				{
					tbl.m_centile_mp_sp_modes[prof][mp][eff].clear();
					tbl.m_centile_mp_dp_modes[prof][mp][eff].clear();
				}
				for (uint32_t p_idx = 0; p_idx < 4u; p_idx++)
				{
					for (uint32_t mi = 0; mi < tbl.m_sp_modes.size(); mi++)
					{
						const grid_mode_entry& m = tbl.m_sp_modes[mi];
						if (m.m_centile_tier[prof][p_idx] <= eff)
						{
							tbl.m_active_grid_mask[prof][p_idx][eff][m.m_gh - 2u] |= (uint16_t)(1u << (m.m_gw - 2u));
							if (p_idx == 0u)
							{
								tbl.m_centile_sp_modes[prof][eff].push_back((uint16_t)mi);
								if (m.m_w_ise <= 2u)
									tbl.m_centile_sp_has_low_wise[prof][eff] = true;
							}
							else
							{
								tbl.m_centile_mp_sp_modes[prof][p_idx - 1u][eff].push_back((uint16_t)mi);
							}
						}
					}
					for (uint32_t mi = 0; mi < tbl.m_dp_modes.size(); mi++)
					{
						const grid_mode_entry& m = tbl.m_dp_modes[mi];
						if (m.m_centile_tier[prof][p_idx] <= eff)
						{
							tbl.m_active_grid_mask[prof][p_idx][eff][m.m_gh - 2u] |= (uint16_t)(1u << (m.m_gw - 2u));
							if (p_idx == 0u)
								tbl.m_centile_dp_modes[prof][eff].push_back((uint16_t)mi);
							else
								tbl.m_centile_mp_dp_modes[prof][p_idx - 1u][eff].push_back((uint16_t)mi);
						}
					}
				}
			}
		}

		// 2. Precompute upsample geometry, sparse influence lists, and banded Cholesky factors for non-separable 2D infill
		tbl.m_chol_pool.clear();
		tbl.m_geom_pool.clear();
		memset(tbl.m_geom_idx, -1, sizeof(tbl.m_geom_idx));
		memset(tbl.m_valid_grid_mask, 0, sizeof(tbl.m_valid_grid_mask));
		astc_helpers::weighted_sample upsample[MAX_BLOCK_PIXELS];
		for (uint32_t gh = 2; gh <= tbl.m_bh; gh++)
		{
			for (uint32_t gw = 2; gw <= tbl.m_bw; gw++)
			{
				const uint32_t num_grid = gw * gh;
				if (num_grid > MAX_GRID_WEIGHTS)
					continue;

				const int8_t pool_idx = (int8_t)tbl.m_geom_pool.size();
				tbl.m_geom_pool.push_back(grid_geom_table());
				tbl.m_geom_idx[gh - 2][gw - 2] = pool_idx;
				tbl.m_valid_grid_mask[gh - 2] |= (uint16_t)(1u << (gw - 2u));

				grid_geom_table& g = tbl.m_geom_pool[(size_t)pool_idx];
				g.m_valid = true;
				g.m_has_mode = has_mode_grid[gh - 2][gw - 2];
				g.m_nonsep_infill = false;
				g.m_chol_bw = 0;
				g.m_chol_ofs = 0;
				memset(g.m_row_w01, 0, sizeof(g.m_row_w01));
				memset(g.m_row_w23, 0, sizeof(g.m_row_w23));
#if BASISU_ASTCG_HAS_NEON
				memset(g.m_neon_row_w00, 0, sizeof(g.m_neon_row_w00));
				memset(g.m_neon_row_w01, 0, sizeof(g.m_neon_row_w01));
				memset(g.m_neon_row_w10, 0, sizeof(g.m_neon_row_w10));
				memset(g.m_neon_row_w11, 0, sizeof(g.m_neon_row_w11));
#endif

				astc_helpers::compute_upsample_weights((int)tbl.m_bw, (int)tbl.m_bh, (int)gw, (int)gh, upsample);

				// Count influenced texels per grid point and detect exact 2D rounded infill mismatch vs separable Kronecker product
				uint16_t counts[MAX_GRID_WEIGHTS];
				memset(counts, 0, sizeof(counts));
				double diag_AtA[MAX_GRID_WEIGHTS];
				memset(diag_AtA, 0, sizeof(diag_AtA));
				double sum_a2 = 0.0;
				bool nonsep = false;

				for (uint32_t ti = 0; ti < tbl.m_num_pixels; ti++)
				{
					const astc_helpers::weighted_sample& s = upsample[ti];
					const uint32_t w01 = s.m_weights[0][1];
					const uint32_t w10 = s.m_weights[1][0];
					const uint32_t w11 = s.m_weights[1][1];
					if (16u * w11 != (w01 + w11) * (w10 + w11))
						nonsep = true;
					for (uint32_t dy = 0; dy < 2; dy++)
					{
						for (uint32_t dx = 0; dx < 2; dx++)
						{
							const uint32_t w = s.m_weights[dy][dx];
							if (w > 0)
							{
								const uint32_t gx = s.m_src_x + dx;
								const uint32_t gy = s.m_src_y + dy;
								assert((gx < gw) && (gy < gh));
								const uint32_t gi = gx + gy * gw;
								counts[gi]++;
								const double wf = (double)w / 16.0;
								diag_AtA[gi] += wf * wf;
								sum_a2 += wf * wf;
							}
						}
					}
				}
				g.m_weight_gamma = (float)(sum_a2 / (double)tbl.m_num_pixels);

				uint16_t cur_ofs = 0;
				uint16_t write_pos[MAX_GRID_WEIGHTS];
				for (uint32_t gi = 0; gi < num_grid; gi++)
				{
					g.m_inf_ofs[gi] = cur_ofs;
					write_pos[gi] = cur_ofs;
					cur_ofs = (uint16_t)(cur_ofs + counts[gi]);
					g.m_inv_diag_AtA[gi] = (diag_AtA[gi] > 1e-12) ? (float)(1.0 / diag_AtA[gi]) : 0.0f;
				}
				g.m_inf_ofs[num_grid] = cur_ofs;
				assert(cur_ofs <= MAX_BLOCK_PIXELS * 4);

				memset(g.m_grid_nbr_mask, 0, sizeof(g.m_grid_nbr_mask));
				for (uint32_t ti = 0; ti < tbl.m_num_pixels; ti++)
				{
					const astc_helpers::weighted_sample& s = upsample[ti];
					const uint32_t w00 = s.m_weights[0][0];
					const uint32_t w01 = s.m_weights[0][1];
					const uint32_t w10 = s.m_weights[1][0];
					const uint32_t w11 = s.m_weights[1][1];
					const uint32_t g00 = s.m_src_x + s.m_src_y * gw;
					const uint32_t g01 = (w01 > 0u) ? (g00 + 1u) : g00;
					const uint32_t g10 = (w10 > 0u) ? (g00 + gw) : g00;
					const uint32_t g11 = (w11 > 0u) ? (g00 + gw + 1u) : g00;
					const uint32_t tx = ti % tbl.m_bw;
					const uint32_t ty = ti / tbl.m_bw;
					assert(s.m_src_x == s_up1d_g0[tbl.m_bw][gw][tx]);
					assert(s.m_src_y == s_up1d_g0[tbl.m_bh][gh][ty]);
					assert((w01 == 0u) || (s_up1d_g1[tbl.m_bw][gw][tx] == s.m_src_x + 1u));
					assert((w10 == 0u) || (s_up1d_g1[tbl.m_bh][gh][ty] == s.m_src_y + 1u));
					assert((w11 == 0u) || ((s_up1d_g1[tbl.m_bw][gw][tx] == s.m_src_x + 1u) && (s_up1d_g1[tbl.m_bh][gh][ty] == s.m_src_y + 1u)));
					g.m_row_w01[ty][tx * 2u]      = (uint8_t)w00;
					g.m_row_w01[ty][tx * 2u + 1u] = (uint8_t)w01;
					g.m_row_w23[ty][tx * 2u]      = (uint8_t)w10;
					g.m_row_w23[ty][tx * 2u + 1u] = (uint8_t)w11;
#if BASISU_ASTCG_HAS_NEON
					g.m_neon_row_w00[ty][tx] = (uint8_t)w00;
					g.m_neon_row_w01[ty][tx] = (uint8_t)w01;
					g.m_neon_row_w10[ty][tx] = (uint8_t)w10;
					g.m_neon_row_w11[ty][tx] = (uint8_t)w11;
#endif

					uint64_t tmask = 0;
					if (w00 > 0u) tmask |= (uint64_t)1u << g00;
					if (w01 > 0u) tmask |= (uint64_t)1u << g01;
					if (w10 > 0u) tmask |= (uint64_t)1u << g10;
					if (w11 > 0u) tmask |= (uint64_t)1u << g11;
					if (w00 > 0u) g.m_grid_nbr_mask[g00] |= tmask;
					if (w01 > 0u) g.m_grid_nbr_mask[g01] |= tmask;
					if (w10 > 0u) g.m_grid_nbr_mask[g10] |= tmask;
					if (w11 > 0u) g.m_grid_nbr_mask[g11] |= tmask;

					for (uint32_t dy = 0; dy < 2; dy++)
					{
						for (uint32_t dx = 0; dx < 2; dx++)
						{
							const uint32_t w = s.m_weights[dy][dx];
							if (w > 0)
							{
								const uint32_t gi = (s.m_src_x + dx) + (s.m_src_y + dy) * gw;
								assert(gi < num_grid);
								if (gi < num_grid)
								{
									const uint16_t pos = write_pos[gi]++;
									assert(pos < MAX_BLOCK_PIXELS * 4);
									if (pos < MAX_BLOCK_PIXELS * 4)
									{
										g.m_inf_texel[pos] = (uint8_t)ti;
										g.m_inf_w16[pos] = (uint8_t)w;
										g.m_inf_wf[pos] = (float)w * (1.0f / 16.0f);
									}
								}
							}
						}
					}
				}

				// Precompute double-precision banded Cholesky factor L of U^T U = L L^T (lower bandwidth = gw + 1)
				// for non-separable grids that have a valid ASTC mode.
				// Use heap vectors (one-time init) so lazy per-block-size init stays safe on small 32-64 KB worker pthread stacks!
				if (nonsep && g.m_has_mode)
				{
					const uint32_t cbw = gw + 1u;
					basisu::vector<double> AtA((size_t)num_grid * (size_t)num_grid, 0.0);
					basisu::vector<double> L((size_t)num_grid * (size_t)num_grid, 0.0);

					for (uint32_t ti = 0; ti < tbl.m_num_pixels; ti++)
					{
						const astc_helpers::weighted_sample& s = upsample[ti];
						uint32_t gidx[4];
						double gwts[4];
						uint32_t cnt = 0;
						for (uint32_t dy = 0; dy < 2; dy++)
						{
							for (uint32_t dx = 0; dx < 2; dx++)
							{
								const uint32_t w = s.m_weights[dy][dx];
								if (w > 0)
								{
									gidx[cnt] = (s.m_src_x + dx) + (s.m_src_y + dy) * gw;
									gwts[cnt] = (double)w * (1.0 / 16.0);
									cnt++;
								}
							}
						}
						for (uint32_t a = 0; a < cnt; a++)
						{
							for (uint32_t b = 0; b <= a; b++)
							{
								const uint32_t r = (gidx[a] >= gidx[b]) ? gidx[a] : gidx[b];
								const uint32_t c = (gidx[a] >= gidx[b]) ? gidx[b] : gidx[a];
								assert((r - c) <= cbw);
								AtA[(size_t)r * num_grid + c] += gwts[a] * gwts[b];
							}
						}
					}

					bool chol_ok = true;
					for (uint32_t i = 0; i < num_grid; i++)
					{
						const uint32_t j_start = (i > cbw) ? (i - cbw) : 0u;
						for (uint32_t j = j_start; j <= i; j++)
						{
							double sum = AtA[(size_t)i * num_grid + j];
							for (uint32_t k = j_start; k < j; k++)
								sum -= L[(size_t)i * num_grid + k] * L[(size_t)j * num_grid + k];
							if (i == j)
							{
								if (!(sum > 1e-12))
								{
									chol_ok = false;
									break;
								}
								L[(size_t)i * num_grid + i] = sqrt(sum);
							}
							else
							{
								L[(size_t)i * num_grid + j] = sum / L[(size_t)j * num_grid + j];
							}
						}
						if (!chol_ok)
							break;
					}

					assert(chol_ok);
					if (chol_ok)
					{
						const uint32_t stride = cbw + 1u;
						const uint32_t ofs = (uint32_t)tbl.m_chol_pool.size();
						tbl.m_chol_pool.resize(ofs + num_grid * stride);
						for (uint32_t i = 0; i < num_grid; i++)
						{
							float* pRow = &tbl.m_chol_pool[ofs + i * stride];
							pRow[0] = (float)(1.0 / L[(size_t)i * num_grid + i]);
							const uint32_t max_d = (i < cbw) ? i : cbw;
							for (uint32_t d = 1; d <= max_d; d++)
								pRow[d] = (float)L[(size_t)i * num_grid + (i - d)];
							for (uint32_t d = max_d + 1u; d <= cbw; d++)
								pRow[d] = 0.0f;
						}
						g.m_nonsep_infill = true;
						g.m_chol_bw = (uint8_t)cbw;
						g.m_chol_ofs = ofs;
					}
				}
			}
		}

		// 3. Precompute deduplicated canonicalized 2-, 3-, and 4-subset partition tables
		for (uint32_t p_idx = 0; p_idx < 3; p_idx++)
		{
			const uint32_t num_parts = p_idx + 2;
			tbl.m_parts[p_idx].clear();
			for (uint32_t s = 0; s < NUM_PARTITION_PATTERNS; s++)
				tbl.m_seed_to_unique[p_idx][s] = -1;

			// Use a simple deterministic hash table over canonicalized pattern bytes to deduplicate
			struct canon_entry
			{
				uint8_t m_canon[MAX_BLOCK_PIXELS];
				uint32_t m_hash;
			};
			basisu::vector<canon_entry> seen;
			seen.reserve(NUM_PARTITION_PATTERNS);

			for (uint32_t seed = 0; seed < NUM_PARTITION_PATTERNS; seed++)
			{
				uint8_t raw[MAX_BLOCK_PIXELS];
				uint8_t sub_cnt[MAX_PARTITIONS] = { 0, 0, 0, 0 };

				for (uint32_t y = 0; y < tbl.m_bh; y++)
				{
					for (uint32_t x = 0; x < tbl.m_bw; x++)
					{
						const int p = astc_helpers::compute_texel_partition(seed, x, y, 0, (int)num_parts, small_block);
						assert((p >= 0) && (p < (int)num_parts));
						raw[x + y * tbl.m_bw] = (uint8_t)p;
						sub_cnt[p]++;
					}
				}

				// Reject degenerate patterns that don't actually contain all num_parts subsets
				bool degenerate = false;
				for (uint32_t s = 0; s < num_parts; s++)
				{
					if (sub_cnt[s] == 0)
					{
						degenerate = true;
						break;
					}
				}
				if (degenerate)
					continue;

				// Canonicalize subset labels in order of first appearance
				int8_t remap[MAX_PARTITIONS] = { -1, -1, -1, -1 };
				uint8_t next_id = 0;
				uint8_t canon[MAX_BLOCK_PIXELS];
				uint32_t h = 2166136261u;
				for (uint32_t i = 0; i < tbl.m_num_pixels; i++)
				{
					const uint8_t r = raw[i];
					if (remap[r] < 0)
						remap[r] = (int8_t)(next_id++);
					canon[i] = (uint8_t)remap[r];
					h = (h ^ canon[i]) * 16777619u;
				}

				bool dup = false;
				for (uint32_t k = 0; k < seen.size(); k++)
				{
					if ((seen[k].m_hash == h) && (memcmp(seen[k].m_canon, canon, tbl.m_num_pixels) == 0))
					{
						dup = true;
						break;
					}
				}
				if (dup)
					continue;

				const uint16_t u_idx = (uint16_t)tbl.m_parts[p_idx].size();
				tbl.m_seed_to_unique[p_idx][seed] = (int16_t)u_idx;

				canon_entry ce;
				memcpy(ce.m_canon, canon, tbl.m_num_pixels);
				ce.m_hash = h;
				seen.push_back(ce);

				unique_partition up;
				memset(&up, 0, sizeof(up));
				up.m_seed = (uint16_t)seed;
				memcpy(up.m_part, raw, tbl.m_num_pixels);

				uint8_t ofs = 0;
				uint8_t wpos[MAX_PARTITIONS];
				for (uint32_t s = 0; s < num_parts; s++)
				{
					up.m_subset_ofs[s] = ofs;
					wpos[s] = ofs;
					ofs = (uint8_t)(ofs + sub_cnt[s]);
					up.m_mask[s].clear();
				}
				up.m_subset_ofs[num_parts] = ofs;
				assert(ofs == tbl.m_num_pixels);

				for (uint32_t i = 0; i < tbl.m_num_pixels; i++)
				{
					const uint8_t s = raw[i];
					up.m_subset_texels[wpos[s]++] = (uint8_t)i;
					up.m_mask[s].set_bit(i);
				}

				tbl.m_parts[p_idx].push_back(up);
			}
		}

		// Populate compact L1D-resident SoA bitmasks for Stage-1 partition screening (B5 + S2.2)
		{
			const uint32_t np2 = (uint32_t)tbl.m_parts[0].size();
			tbl.m_p2_mask0_lo.assign(np2 + 8u, 0ULL);
			tbl.m_p2_mask0.resize(np2);
			for (uint32_t pi = 0; pi < np2; pi++)
			{
				tbl.m_p2_mask0_lo[pi] = tbl.m_parts[0][pi].m_mask[0].m[0];
				tbl.m_p2_mask0[pi] = tbl.m_parts[0][pi].m_mask[0];
			}
			tbl.m_p2_mask0_w0.clear();
			tbl.m_p2_mask0_w1.clear();
			tbl.m_p2_mask0_w2.clear();
			if (tbl.m_num_pixels > 64u)
			{
				tbl.m_p2_mask0_w0.assign(np2 + 8u, 0ULL);
				tbl.m_p2_mask0_w1.assign(np2 + 8u, 0ULL);
				if (tbl.m_num_pixels > 128u)
					tbl.m_p2_mask0_w2.assign(np2 + 8u, 0ULL);
				for (uint32_t pi = 0; pi < np2; pi++)
				{
					const bitmask192& m0 = tbl.m_parts[0][pi].m_mask[0];
					tbl.m_p2_mask0_w0[pi] = m0.m[0];
					tbl.m_p2_mask0_w1[pi] = m0.m[1];
					if (tbl.m_num_pixels > 128u)
						tbl.m_p2_mask0_w2[pi] = m0.m[2];
				}
			}
			for (uint32_t s = 0; s < 2u; s++)
			{
				tbl.m_p34_soa64[s].clear();
				if (tbl.m_num_pixels <= 64u)
				{
					const uint32_t np = (uint32_t)tbl.m_parts[s + 1u].size();
					tbl.m_p34_soa64[s].resize(np);
					for (uint32_t pi = 0; pi < np; pi++)
					{
						const unique_partition& up = tbl.m_parts[s + 1u][pi];
						block_size_tables::part_soa64& dst = tbl.m_p34_soa64[s][pi];
						for (uint32_t k = 0; k < 4u; k++)
						{
							dst.m[k] = up.m_mask[k].m[0];
							dst.cnt[k] = (k < (s + 3u)) ? (uint8_t)(up.m_subset_ofs[k + 1u] - up.m_subset_ofs[k]) : 0u;
						}
					}
				}
			}
		}
	}

	void global_init()
	{
#if ASTCG_SINGLE_THREADED_INIT
		if (!s_shared_inited)
		{
			init_shared_tables_once();
			s_shared_inited = true;
		}
#else
		if (s_shared_init_state.load(std::memory_order_acquire) != 0)
			return;
		std::lock_guard<std::mutex> lock(s_init_mutex);
		if (s_shared_init_state.load(std::memory_order_relaxed) == 0)
		{
			init_shared_tables_once();
			s_shared_init_state.store(1, std::memory_order_release);
		}
#endif
	}

	bool is_simd_isa_supported(simd_isa isa)
	{
		global_init();
		switch (isa)
		{
		case cSimdISAAuto:
		case cSimdISAScalarEmu:
		case cSimdISAScalar1x:
			return true;
		case cSimdISASSE41:
#if BASISU_ASTCG_HAS_SSE41
			return s_cpu_caps.m_has_sse41;
#else
			return false;
#endif
		case cSimdISAAVX2:
#if BASISU_ASTCG_HAS_AVX2
			return s_cpu_caps.m_has_avx2;
#else
			return false;
#endif
		case cSimdISANEON:
#if BASISU_ASTCG_HAS_NEON
			return s_cpu_caps.m_has_neon;
#else
			return false;
#endif
		default:
			return false;
		}
	}

	simd_isa resolve_simd_isa(simd_isa requested, bool allow_non_deterministic)
	{
		global_init();
		const simd_isa scalar_isa = allow_non_deterministic ? cSimdISAScalar1x : cSimdISAScalarEmu;

		if (requested == cSimdISAScalar1x)
			return cSimdISAScalar1x;

		if (requested == cSimdISAScalarEmu)
			return cSimdISAScalarEmu;

		if (requested == cSimdISAAuto)
		{
			// Obey basisu_encoder_init(..., use_simd_if_available=false), -no_sse, and legacy g_cpu_supports_sse41=false overrides
			if (!g_library_initialized || !g_use_simd_if_available)
				return scalar_isa;
#if BASISU_ASTCG_HAS_SSE41
			const bool allow_x86_simd = g_cpu_supports_sse41;
	#if BASISU_ASTCG_HAS_AVX2
			if (allow_non_deterministic && allow_x86_simd && g_cpu_supports_avx2 && s_cpu_caps.m_has_avx2)
				return cSimdISAAVX2;
	#endif
			if (allow_x86_simd && s_cpu_caps.m_has_sse41)
				return cSimdISASSE41;
#endif
#if BASISU_ASTCG_HAS_NEON
			if (s_cpu_caps.m_has_neon)
				return cSimdISANEON;
#endif
			return scalar_isa;
		}

		if (requested == cSimdISAAVX2)
		{
#if BASISU_ASTCG_HAS_AVX2
			if (s_cpu_caps.m_has_avx2)
				return cSimdISAAVX2;
#endif
#if BASISU_ASTCG_HAS_SSE41
			if (s_cpu_caps.m_has_sse41)
				return cSimdISASSE41;
#endif
			return scalar_isa;
		}

		if (requested == cSimdISASSE41)
		{
#if BASISU_ASTCG_HAS_SSE41
			if (s_cpu_caps.m_has_sse41)
				return cSimdISASSE41;
#endif
			return scalar_isa;
		}

		if (requested == cSimdISANEON)
		{
#if BASISU_ASTCG_HAS_NEON
			if (s_cpu_caps.m_has_neon)
				return cSimdISANEON;
#endif
			return scalar_isa;
		}

		return scalar_isa;
	}

	const char* get_simd_isa_name(simd_isa isa)
	{
		switch (isa)
		{
		case cSimdISAAuto:       return "auto";
		case cSimdISAScalarEmu:     return "scalar_emu";
		case cSimdISASSE41:      return "sse4.1";
		case cSimdISAAVX2:       return "avx2";
		case cSimdISANEON:       return "neon";
		case cSimdISAScalar1x: return "scalar_1x";
		default:                 return "unknown";
		}
	}

	static inline const simd::dispatch_table* get_dispatch_table(simd_isa requested, bool allow_non_deterministic = false)
	{
		const simd_isa resolved = resolve_simd_isa(requested, allow_non_deterministic);
		switch (resolved)
		{
#if BASISU_ASTCG_HAS_AVX2
		case cSimdISAAVX2:       return &simd::s_dispatch_avx2;
#endif
#if BASISU_ASTCG_HAS_SSE41
		case cSimdISASSE41:      return &simd::s_dispatch_sse41;
#endif
#if BASISU_ASTCG_HAS_NEON
		case cSimdISANEON:       return &simd::s_dispatch_neon;
#endif
		case cSimdISAScalar1x: return &simd::s_dispatch_fast_scalar;
		case cSimdISAScalarEmu:
		default:                 return &simd::s_dispatch_scalar;
		}
	}

	static inline const block_size_tables& get_block_size_tables(uint32_t bs_idx)
	{
		assert(bs_idx < NUM_ASTC_BLOCK_SIZES);
#if ASTCG_SINGLE_THREADED_INIT
		if (!s_bs_inited[bs_idx])
		{
			global_init();
			init_block_size_tables_once(bs_idx);
			s_bs_inited[bs_idx] = true;
		}
#else
		if (s_bs_init_state[bs_idx].v.load(std::memory_order_acquire) == 0)
		{
			// Ensure shared tables are initialized before acquiring the non-recursive s_init_mutex.
			global_init();
			std::lock_guard<std::mutex> lock(s_init_mutex);
			if (s_bs_init_state[bs_idx].v.load(std::memory_order_relaxed) == 0)
			{
				init_block_size_tables_once(bs_idx);
				s_bs_init_state[bs_idx].v.store(1, std::memory_order_release);
			}
		}
#endif
		return s_bs_tables[bs_idx];
	}

	int find_xuastc_trial_mode_index(uint32_t block_width, uint32_t block_height, const astc_helpers::log_astc_block& log_blk)
	{
#if !BASISD_SUPPORT_XUASTC
		BASISU_NOTE_UNUSED(block_width);
		BASISU_NOTE_UNUSED(block_height);
		BASISU_NOTE_UNUSED(log_blk);
		return -2;
#else
		const int block_size_index = astc_helpers::find_astc_block_size_index(block_width, block_height);
		if (block_size_index < 0)
			return -2;

		const auto& enc_tms = basist::astc_ldr_t::g_encoder_trial_modes[block_size_index];
		if (enc_tms.empty())
			return -2;

		if (log_blk.m_error_flag || log_blk.m_solid_color_flag_hdr)
			return -2;

		if (!astc_helpers::is_block_xuastc_ldr(log_blk))
			return -2;

		if (log_blk.m_uses_suboptimal_cem_encoding)
			return -2;

		if (log_blk.m_solid_color_flag_ldr)
			return -1;

		if ((log_blk.m_num_partitions < 1u) || (log_blk.m_num_partitions > 3u))
			return -2;

		const uint32_t num_planes = log_blk.m_dual_plane ? 2u : 1u;
		if ((log_blk.m_grid_width < 2u) || (log_blk.m_grid_width > block_width) ||
			(log_blk.m_grid_height < 2u) || (log_blk.m_grid_height > block_height) ||
			(((uint32_t)log_blk.m_grid_width * (uint32_t)log_blk.m_grid_height * num_planes) > MAX_GRID_WEIGHTS))
			return -2;

		if (log_blk.m_dual_plane)
		{
			if ((log_blk.m_num_partitions != 1u) || (log_blk.m_color_component_selector >= 4u))
				return -2;
		}
		else if (log_blk.m_color_component_selector != 0u)
		{
			return -2;
		}

		if (log_blk.m_num_partitions == 1u)
		{
			if (log_blk.m_partition_id != 0u)
				return -2;
		}
		else
		{
			const uint32_t num_unique = basist::astc_ldr_t::get_total_unique_patterns((uint32_t)block_size_index, log_blk.m_num_partitions);
			const uint16_t* pSeeds = basist::astc_ldr_t::g_unique_index_to_astc_part_seed[log_blk.m_num_partitions - 2u][block_size_index];
			if ((!pSeeds) || (num_unique == 0u) || (!std::binary_search(pSeeds, pSeeds + num_unique, log_blk.m_partition_id)))
				return -2;
		}

		uint32_t cem_to_find = log_blk.m_color_endpoint_modes[0];
		if (cem_to_find == astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET)
			cem_to_find = astc_helpers::CEM_LDR_RGB_DIRECT;
		else if (cem_to_find == astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET)
			cem_to_find = astc_helpers::CEM_LDR_RGBA_DIRECT;

		if (cem_to_find >= basist::astc_ldr_t::OTM_NUM_CEMS)
			return -2;

		const int ccs_to_find = log_blk.m_dual_plane ? (int)log_blk.m_color_component_selector : -1;
		const uint32_t ccs_bucket = log_blk.m_dual_plane ? ((uint32_t)log_blk.m_color_component_selector + 1u) : 0u;

		const basisu::uint_vec& tms = basist::astc_ldr_t::get_tm_candidates(
			basist::astc_ldr_t::g_grouped_encoder_trial_modes[block_size_index],
			cem_to_find,
			log_blk.m_num_partitions - 1u,
			ccs_bucket,
			basist::astc_ldr_t::calc_grid_size_val(log_blk.m_grid_width, log_blk.m_grid_height, block_width, block_height),
			basist::astc_ldr_t::calc_grid_aniso_val(log_blk.m_grid_width, log_blk.m_grid_height, block_width, block_height));

		for (uint32_t tms_index = 0; tms_index < tms.size(); tms_index++)
		{
			const uint32_t tm_index = tms[tms_index];
			assert(tm_index < enc_tms.size());
			const auto& tm = enc_tms[tm_index];
			if ((tm.m_cem == cem_to_find) &&
				(tm.m_num_parts == log_blk.m_num_partitions) &&
				(tm.m_ccs_index == ccs_to_find) &&
				(tm.m_endpoint_ise_range == log_blk.m_endpoint_ise_range) &&
				(tm.m_weight_ise_range == log_blk.m_weight_ise_range) &&
				(tm.m_grid_width == log_blk.m_grid_width) &&
				(tm.m_grid_height == log_blk.m_grid_height))
			{
				const uint32_t total_ep_vals = log_blk.m_num_partitions * astc_helpers::get_num_cem_values(log_blk.m_color_endpoint_modes[0]);
				if (total_ep_vals > astc_helpers::MAX_ENDPOINT_VALS)
					return -2;
				const uint32_t num_ep_levels = astc_helpers::get_ise_levels(log_blk.m_endpoint_ise_range);
				for (uint32_t i = 0; i < total_ep_vals; i++)
				{
					if (log_blk.m_endpoints[i] >= num_ep_levels)
						return -2;
				}
				const uint32_t total_weight_vals = (uint32_t)log_blk.m_grid_width * (uint32_t)log_blk.m_grid_height * num_planes;
				const uint32_t num_w_levels = astc_helpers::get_ise_levels(log_blk.m_weight_ise_range);
				for (uint32_t i = 0; i < total_weight_vals; i++)
				{
					if (log_blk.m_weights[i] >= num_w_levels)
						return -2;
				}
				return (int)tm_index;
			}
		}

		return -2;
#endif
	}

	//----------------------------------------------------------------------------------------------------
	// Separable 1D Moore-Penrose pseudoinverse downsampling (4-channel and 1-channel)
	//----------------------------------------------------------------------------------------------------

	static void pseudoinverse_downsample_rgba(
		uint32_t bw, uint32_t bh,
		uint32_t gw, uint32_t gh,
		const float src_ch[4][MAX_BLOCK_PIXELS_PAD],
		float dst_ch[4][MAX_GRID_WEIGHTS],
		uint32_t nch = 4u,
		const simd::dispatch_table* pSimd = &simd::s_dispatch_scalar)
	{
		assert((gw >= 2) && (gw <= bw) && (gh >= 2) && (gh <= bh));
		assert(gw * gh <= MAX_GRID_WEIGHTS);
		assert((nch == 3u) || (nch == 4u));
		const simd::dispatch_table* pD = pSimd ? pSimd : &simd::s_dispatch_scalar;
		pD->m_pinv_downsample_rgba(bw, bh, gw, gh, nch, src_ch, dst_ch, s_pinv1d[bw][gw], s_pinv1d[bh][gh]);
	}

	static void pseudoinverse_downsample_1ch(
		uint32_t bw, uint32_t bh,
		uint32_t gw, uint32_t gh,
		const float* pSrc,
		float* pDst)
	{
		assert((gw >= 2) && (gw <= bw) && (gh >= 2) && (gh <= bh));
		assert(gw * gh <= MAX_GRID_WEIGHTS);

		if ((gw == bw) && (gh == bh))
		{
			memcpy(pDst, pSrc, bw * bh * sizeof(float));
			return;
		}

		const auto& px = s_pinv1d[bw][gw];
		const auto& py = s_pinv1d[bh][gh];

		float tmp[MAX_BLOCK_DIM * MAX_BLOCK_DIM];
		if (gw == bw)
		{
			memcpy(tmp, pSrc, bw * bh * sizeof(float));
		}
		else
		{
			for (uint32_t y = 0; y < bh; y++)
			{
				const float* pRow = pSrc + y * bw;
				float* pTmpRow = tmp + y * gw;
				for (uint32_t gx = 0; gx < gw; gx++)
				{
					float s = 0.0f;
					const float* pCoeff = px[gx];
					for (uint32_t x = 0; x < bw; x++)
						s += pCoeff[x] * pRow[x];
					pTmpRow[gx] = s;
				}
			}
		}

		if (gh == bh)
		{
			memcpy(pDst, tmp, gw * gh * sizeof(float));
		}
		else
		{
			for (uint32_t gy = 0; gy < gh; gy++)
			{
				const float* pCoeff = py[gy];
				float* pDstRow = pDst + gy * gw;
				for (uint32_t gx = 0; gx < gw; gx++)
				{
					float s = 0.0f;
					for (uint32_t y = 0; y < bh; y++)
						s += pCoeff[y] * tmp[y * gw + gx];
					pDstRow[gx] = s;
				}
			}
		}
	}

	//----------------------------------------------------------------------------------------------------
	// Fast Full-ASTC LDR Block Decoder (1-4 subsets, mixed CEMs, 1-3 subset dual-plane, LDR8 & SRGB8)
	//----------------------------------------------------------------------------------------------------

	struct full_astc_block_decoder
	{
		uint32_t m_bw = 0, m_bh = 0;
		uint32_t m_num_pixels = 0;
		uint32_t m_gw = 0, m_gh = 0;
		bool m_is_srgb = true;
		bool m_dual_plane = false;
		uint32_t m_ccs = 0;
		uint32_t m_num_parts = 1;
		bool m_is_upsampling = false;

		const grid_geom_table* m_pGeom = nullptr;
		const uint8_t* m_pPart_map = simd::s_zero_part_map;
		const uint8_t* m_pWeight_dequant = nullptr;
		const astc_helpers::log_astc_block* m_pLog_blk = nullptr;
		const simd::dispatch_table* m_pSimd = &simd::s_dispatch_scalar;
		const uint8_t (*m_pSrc_u8)[MAX_BLOCK_PIXELS_PAD] = nullptr;

		// Decoded 8-bit endpoints [subset][chan][0=lo, 1=hi] and pre-scaled 16-bit [subset][chan][0..1]
		int m_ep8[MAX_PARTITIONS][4][2];
		int m_ep16[MAX_PARTITIONS][4][2];

		void init(
			const astc_helpers::log_astc_block& log_blk,
			const block_size_tables& bs_tbl,
			bool is_srgb,
			const unique_partition* pUp = nullptr,
			const simd::dispatch_table* pSimd = nullptr,
			const uint8_t (*pSrc_u8)[MAX_BLOCK_PIXELS_PAD] = nullptr)
		{
			assert(!log_blk.m_solid_color_flag_ldr && !log_blk.m_solid_color_flag_hdr);
			m_pLog_blk = &log_blk;
			m_bw = bs_tbl.m_bw;
			m_bh = bs_tbl.m_bh;
			m_num_pixels = bs_tbl.m_num_pixels;
			m_gw = log_blk.m_grid_width;
			m_gh = log_blk.m_grid_height;
			m_is_srgb = is_srgb;
			m_dual_plane = log_blk.m_dual_plane;
			m_ccs = log_blk.m_color_component_selector;
			m_num_parts = log_blk.m_num_partitions;
			assert((m_num_parts >= 1u) && (m_num_parts <= MAX_PARTITIONS));
			m_is_upsampling = (m_gw != bs_tbl.m_bw) || (m_gh != bs_tbl.m_bh);
			m_pSimd = pSimd ? pSimd : &simd::s_dispatch_scalar;
			m_pSrc_u8 = pSrc_u8;

			m_pGeom = bs_tbl.get_geom(m_gw, m_gh);
			assert(m_pGeom && m_pGeom->m_valid);

			m_pWeight_dequant = astc_helpers::g_dequant_tables.get_weight_tab(log_blk.m_weight_ise_range).m_ISE_to_val.data();

			if (m_num_parts > 1)
			{
				if (pUp)
				{
					assert(pUp->m_seed == log_blk.m_partition_id);
					m_pPart_map = pUp->m_part;
				}
				else
				{
					const int16_t u_idx = bs_tbl.m_seed_to_unique[m_num_parts - 2][log_blk.m_partition_id];
					assert(u_idx >= 0);
					m_pPart_map = bs_tbl.m_parts[m_num_parts - 2][u_idx].m_part;
				}
			}
			else
			{
				// Point at a valid zeroed partition map instead of nullptr so AVX-512 masked loads
				// emitted by Clang 19/20 -march=native for `(P > 1) ? m_pPart_map[ti] : 0u` cannot fault on NULL.
				m_pPart_map = simd::s_zero_part_map;
			}

			update_endpoints();
		}

		void update_endpoints()
		{
			const uint8_t* pEp_dequant = astc_helpers::g_dequant_tables.get_endpoint_tab(m_pLog_blk->m_endpoint_ise_range).m_ISE_to_val.data();
			uint32_t ofs = 0;
			for (uint32_t p = 0; p < m_num_parts; p++)
			{
				const uint32_t cem = m_pLog_blk->m_color_endpoint_modes[p];
				const uint32_t nvals = astc_helpers::get_num_cem_values(cem);
				uint8_t deq[8];
				for (uint32_t i = 0; i < nvals; i++)
					deq[i] = pEp_dequant[m_pLog_blk->m_endpoints[ofs + i]];
				ofs += nvals;

				astc_helpers::decode_endpoint(cem, m_ep8[p], deq);
				for (uint32_t c = 0; c < 4; c++)
				{
					const int l = m_ep8[p][c][0];
					const int h = m_ep8[p][c][1];
					if (m_is_srgb)
					{
						m_ep16[p][c][0] = (l << 8) | 0x80;
						m_ep16[p][c][1] = (h << 8) | 0x80;
					}
					else
					{
						m_ep16[p][c][0] = (l << 8) | l;
						m_ep16[p][c][1] = (h << 8) | h;
					}
				}
			}
		}

		// Upsample grid weights to block resolution [0..64] (Tier 1 bit-exact via active SIMD dispatch)
		void upsample_weights(uint8_t out_w0[MAX_BLOCK_PIXELS_PAD], uint8_t out_w1[MAX_BLOCK_PIXELS_PAD]) const
		{
			const uint8_t* pW = m_pLog_blk->m_weights;
			const uint8_t* pDq = m_pWeight_dequant;

			if (!m_is_upsampling)
			{
				if (!m_dual_plane)
				{
					for (uint32_t i = 0; i < m_num_pixels; i++)
						out_w0[i] = pDq[pW[i]];
					memset(out_w0 + m_num_pixels, 0, MAX_BLOCK_PIXELS_PAD - m_num_pixels);
				}
				else
				{
					for (uint32_t i = 0; i < m_num_pixels; i++)
					{
						out_w0[i] = pDq[pW[i * 2u]];
						out_w1[i] = pDq[pW[i * 2u + 1u]];
					}
					memset(out_w0 + m_num_pixels, 0, MAX_BLOCK_PIXELS_PAD - m_num_pixels);
					memset(out_w1 + m_num_pixels, 0, MAX_BLOCK_PIXELS_PAD - m_num_pixels);
				}
				return;
			}

			const uint32_t ng = m_gw * m_gh;
			const grid_geom_table& g = *m_pGeom;
			const uint8_t* pYg0 = s_up1d_g0[m_bh][m_gh];
			const uint8_t* pYg1 = s_up1d_g1[m_bh][m_gh];
			const uint8_t* pXgA = s_up1d_xg01[m_bw][m_gw];
			const uint8_t* pXgB = nullptr;
			const uint8_t* pRwA = &g.m_row_w01[0][0];
			const uint8_t* pRwB = &g.m_row_w23[0][0];
			const uint8_t* pRwC = nullptr;
			const uint8_t* pRwD = nullptr;
#if BASISU_ASTCG_HAS_NEON
			if (m_pSimd->m_isa == (uint8_t)cSimdISANEON)
			{
				pXgA = s_up1d_g0[m_bw][m_gw];
				pXgB = s_up1d_g1[m_bw][m_gw];
				pRwA = &g.m_neon_row_w00[0][0];
				pRwB = &g.m_neon_row_w01[0][0];
				pRwC = &g.m_neon_row_w10[0][0];
				pRwD = &g.m_neon_row_w11[0][0];
			}
#endif
			if (!m_dual_plane)
			{
				uint8_t dq0[MAX_GRID_WEIGHTS_PAD];
				for (uint32_t gi = 0; gi < ng; gi++)
					dq0[gi] = pDq[pW[gi]];
				memset(dq0 + ng, 0, MAX_GRID_WEIGHTS_PAD - ng);
				m_pSimd->m_upsample_weights_1plane(m_bw, m_bh, m_gw, m_gh, dq0, pYg0, pYg1, pXgA, pXgB, pRwA, pRwB, pRwC, pRwD, out_w0);
			}
			else
			{
				uint8_t dq0[MAX_GRID_WEIGHTS_PAD], dq1[MAX_GRID_WEIGHTS_PAD];
				for (uint32_t gi = 0; gi < ng; gi++)
				{
					dq0[gi] = pDq[pW[gi * 2u]];
					dq1[gi] = pDq[pW[gi * 2u + 1u]];
				}
				memset(dq0 + ng, 0, MAX_GRID_WEIGHTS_PAD - ng);
				memset(dq1 + ng, 0, MAX_GRID_WEIGHTS_PAD - ng);
				m_pSimd->m_upsample_weights_1plane(m_bw, m_bh, m_gw, m_gh, dq0, pYg0, pYg1, pXgA, pXgB, pRwA, pRwB, pRwC, pRwD, out_w0);
				m_pSimd->m_upsample_weights_1plane(m_bw, m_bh, m_gw, m_gh, dq1, pYg0, pYg1, pXgA, pXgB, pRwA, pRwB, pRwC, pRwD, out_w1);
			}
		}

		double eval_wsse_with_weights(
			const uint8_t w0[MAX_BLOCK_PIXELS_PAD],
			const uint8_t w1[MAX_BLOCK_PIXELS_PAD],
			const color_rgba* pSrc_pixels,
			const uint32_t cw[4]) const
		{
			if (m_pSrc_u8 != nullptr)
			{
				return (double)m_pSimd->m_eval_wsse_with_weights(
					m_num_pixels, m_num_parts, m_pPart_map,
					m_is_srgb, m_dual_plane, m_ccs, m_ep8,
					w0, m_dual_plane ? w1 : nullptr, m_pSrc_u8, cw);
			}

			// Safe fallback for cold callers/self-tests that did not run analyze_block() to populate ctx.m_src_u8
			uint8_t local_u8[4][MAX_BLOCK_PIXELS_PAD];
			for (uint32_t i = 0; i < m_num_pixels; i++)
			{
				const color_rgba& p = pSrc_pixels[i];
				local_u8[0][i] = p.r;
				local_u8[1][i] = p.g;
				local_u8[2][i] = p.b;
				local_u8[3][i] = p.a;
			}
			for (uint32_t c = 0; c < 4u; c++)
				memset(local_u8[c] + m_num_pixels, 0, MAX_BLOCK_PIXELS_PAD - m_num_pixels);
			return (double)m_pSimd->m_eval_wsse_with_weights(
				m_num_pixels, m_num_parts, m_pPart_map,
				m_is_srgb, m_dual_plane, m_ccs, m_ep8,
				w0, m_dual_plane ? w1 : nullptr, local_u8, cw);
		}

		double eval_block_wsse(
			const color_rgba* pSrc_pixels,
			const uint32_t cw[4]) const
		{
			uint8_t w0[MAX_BLOCK_PIXELS_PAD], w1[MAX_BLOCK_PIXELS_PAD];
			upsample_weights(w0, w1);
			return eval_wsse_with_weights(w0, m_dual_plane ? w1 : nullptr, pSrc_pixels, cw);
		}
	};

	//----------------------------------------------------------------------------------------------------
	// All 10 LDR CEM Endpoint Encoders (outputs ASTC ISE symbols directly)
	//----------------------------------------------------------------------------------------------------

	static inline uint8_t quant_ep_u8(float v, const astc_helpers::dequant_table& ep_tab)
	{
		return ep_tab.m_val_to_ise[round_clamp_i(v, 0, 255)];
	}

	static inline float weighted_endpoint_pair_dist(
		const int dec_ep[4][2],
		const float tgt_lo[4], const float tgt_hi[4],
		const float cw_f[4],
		uint32_t num_chans)
	{
		float err = 0.0f;
		for (uint32_t c = 0; c < num_chans; c++)
		{
			const float d0 = (float)dec_ep[c][0] - tgt_lo[c];
			const float d1 = (float)dec_ep[c][1] - tgt_hi[c];
			err += cw_f[c] * (d0 * d0 + d1 * d1);
		}
		return err;
	}

	// Encode CEM 1 (CEM_LDR_LUM_BASE_PLUS_OFS): l0 = (v0>>2)|(v1&0xc0), l1 = min(255, l0 + (v1&0x3f))
	// Returns true if delta fits reasonably and encoding succeeded.
	static bool encode_cem1_lum_base_ofs(
		float target_l0, float target_l1,
		uint32_t ep_ise_range,
		uint8_t out_ise[2])
	{
		const auto& tab = astc_helpers::g_dequant_tables.get_endpoint_tab(ep_ise_range);
		const int num_levels = (int)astc_helpers::get_ise_levels(ep_ise_range);

		const int il0 = round_clamp_i(target_l0, 0, 255);
		const int il1 = round_clamp_i(target_l1, 0, 255);
		if ((il1 < il0) || ((il1 - il0) > 63))
			return false;

		const int v0_ideal = ((il0 & 0x3F) << 2) + 1; // +1 targets middle of 2 don't-care LSBs
		const int v1_ideal = (il0 & 0xC0) | (il1 - il0);

		const int r0_base = (int)tab.m_ISE_to_rank[tab.m_val_to_ise[clamp(v0_ideal, 0, 255)]];
		const int r1_base = (int)tab.m_ISE_to_rank[tab.m_val_to_ise[clamp(v1_ideal, 0, 255)]];

		float best_err = 1e30f;
		uint8_t best_ise0 = tab.m_rank_to_ISE[r0_base];
		uint8_t best_ise1 = tab.m_rank_to_ISE[r1_base];

		auto eval_pair = [&](int r0, int r1)
		{
			const uint8_t ise0 = tab.m_rank_to_ISE[clamp(r0, 0, num_levels - 1)];
			const uint8_t ise1 = tab.m_rank_to_ISE[clamp(r1, 0, num_levels - 1)];
			const int v0 = tab.m_ISE_to_val[ise0];
			const int v1 = tab.m_ISE_to_val[ise1];
			const int dl0 = (v0 >> 2) | (v1 & 0xC0);
			const int dl1 = minimum(255, dl0 + (v1 & 0x3F));
			const float e0 = (float)dl0 - target_l0;
			const float e1 = (float)dl1 - target_l1;
			const float err = e0 * e0 + e1 * e1;
			if (err < best_err)
			{
				best_err = err;
				best_ise0 = ise0;
				best_ise1 = ise1;
			}
		};

		const int rad = (num_levels >= 64) ? 2 : 1;
		for (int d0 = -rad; d0 <= rad; d0++)
			for (int d1 = -rad; d1 <= rad; d1++)
				eval_pair(r0_base + d0, r1_base + d1);

		// Also probe 64-block wraparound boundary (il0 near 64, 128, 192 where v0 wraps 255 <-> 0)
		const int low6 = il0 & 0x3F;
		if ((low6 <= 4) && (il0 >= 64))
		{
			const int v1_alt = ((il0 - 64) & 0xC0) | minimum(63, il1 - ((il0 & 0xC0) - 1));
			const int r1_alt = (int)tab.m_ISE_to_rank[tab.m_val_to_ise[clamp(v1_alt, 0, 255)]];
			for (int d1 = -1; d1 <= 1; d1++)
				eval_pair(num_levels - 1, r1_alt + d1);
		}
		else if ((low6 >= 59) && (il0 < 192))
		{
			const int v1_alt = ((il0 + 64) & 0xC0) | maximum(0, il1 - ((il0 & 0xC0) + 64));
			const int r1_alt = (int)tab.m_ISE_to_rank[tab.m_val_to_ise[clamp(v1_alt, 0, 255)]];
			for (int d1 = -1; d1 <= 1; d1++)
				eval_pair(0, r1_alt + d1);
		}

		out_ise[0] = best_ise0;
		out_ise[1] = best_ise1;
		return true;
	}

	// Encode a single (base, hi) pair via bit_transfer_signed_enc into 2 BISE values (v0, v1).
	// Returns false if hi - base is outside [-32, 31].
	static bool encode_bit_transfer_pair(
		float target_e0, float target_e1,
		const astc_helpers::dequant_table& tab,
		int num_levels,
		uint8_t& out_ise0, uint8_t& out_ise1,
		int* pOut_signed_delta = nullptr)
	{
		const int ie0 = round_clamp_i(target_e0, 0, 255);
		const int ie1 = round_clamp_i(target_e1, 0, 255);
		const int delta = ie1 - ie0;
		if ((delta < -32) || (delta > 31))
			return false;

		int a = delta;
		int b = ie0;
		astc_helpers::bit_transfer_signed_enc(a, b);
		// Both a and b have bit 0 ignored on decode; search nearest ranks around (b, a) plus wraparound boundaries
		const int rb_base = (int)tab.m_ISE_to_rank[tab.m_val_to_ise[clamp(b, 0, 255)]];
		const int ra_base = (int)tab.m_ISE_to_rank[tab.m_val_to_ise[clamp(a, 0, 255)]];

		float best_err = 1e30f;
		uint8_t best_v0 = tab.m_rank_to_ISE[rb_base];
		uint8_t best_v1 = tab.m_rank_to_ISE[ra_base];
		int best_d = delta;

		auto eval_ranks = [&](int rb, int ra)
		{
			const uint8_t ise0 = tab.m_rank_to_ISE[clamp(rb, 0, num_levels - 1)];
			const uint8_t ise1 = tab.m_rank_to_ISE[clamp(ra, 0, num_levels - 1)];
			const int qv0 = tab.m_ISE_to_val[ise0];
			const int qv1 = tab.m_ISE_to_val[ise1];

			int td = qv1, tb = qv0;
			astc_helpers::bit_transfer_signed_dec(td, tb);
			const int dec0 = clamp(tb, 0, 255);
			const int dec1 = clamp(tb + td, 0, 255);
			const float e0 = (float)dec0 - target_e0;
			const float e1 = (float)dec1 - target_e1;
			const float err = e0 * e0 + e1 * e1;
			if (err < best_err)
			{
				best_err = err;
				best_v0 = ise0;
				best_v1 = ise1;
				best_d = td;
			}
		};

		const float exact_int_err =
			((float)ie0 - target_e0) * ((float)ie0 - target_e0) +
			((float)ie1 - target_e1) * ((float)ie1 - target_e1) + 1e-6f;

		const int rad = ((num_levels >= 64) && (num_levels < 256)) ? 2 : 1;
		eval_ranks(rb_base, ra_base);
		if (best_err > exact_int_err)
		{
			const int max_r = num_levels - 1;
			const int span = 2 * rad + 1;
			uint8_t ise0_a[5], ise1_a[5];
			int blo_a[5], bhi_a[5], td_a[5];
			for (int k = 0; k < span; k++)
			{
				const uint8_t i0 = tab.m_rank_to_ISE[clamp(rb_base - rad + k, 0, max_r)];
				const uint8_t i1 = tab.m_rank_to_ISE[clamp(ra_base - rad + k, 0, max_r)];
				const int qv0 = tab.m_ISE_to_val[i0];
				const int qv1 = tab.m_ISE_to_val[i1];
				ise0_a[k] = i0;
				ise1_a[k] = i1;
				blo_a[k] = qv0 >> 1;
				bhi_a[k] = qv1 & 0x80;
				int td = (qv1 >> 1) & 0x3F;
				if (td & 0x20) td -= 0x40;
				td_a[k] = td;
			}
			for (int ib = 0; ib < span; ib++)
			{
				const int blo = blo_a[ib];
				const uint8_t ise0 = ise0_a[ib];
				for (int ia = 0; ia < span; ia++)
				{
					if ((ib == rad) && (ia == rad))
						continue;
					const int td = td_a[ia];
					const int tb = blo | bhi_a[ia];
					const int dec1 = clamp(tb + td, 0, 255);
					const float e0 = (float)tb - target_e0;
					const float e1 = (float)dec1 - target_e1;
					const float err = e0 * e0 + e1 * e1;
					if (err < best_err)
					{
						best_err = err;
						best_v0 = ise0;
						best_v1 = ise1_a[ia];
						best_d = td;
						if (best_err <= exact_int_err)
							goto done_btp;
					}
				}
			}
		}

		// Probe wraparound across delta = 0 <-> -1 (bit 6 sign flip in a) when |delta| is small
		if ((best_err > exact_int_err) && (delta >= -6) && (delta <= 6))
		{
			int a0 = (delta >= 0) ? -1 : 0, b0 = ie0;
			astc_helpers::bit_transfer_signed_enc(a0, b0);
			const int ra0 = (int)tab.m_ISE_to_rank[tab.m_val_to_ise[clamp(a0, 0, 255)]];
			for (int db = -1; db <= 1; db++)
				for (int da = -1; da <= 1; da++)
					eval_ranks(rb_base + db, ra0 + da);
		}

		// Probe base wraparound across ie0 = 127 <-> 128 (bit 7 of a flips, b wraps 254 <-> 0)
		if ((best_err > exact_int_err) && (ie0 >= 120) && (ie0 <= 135))
		{
			const int alt_ie0 = (ie0 < 128) ? 128 : 127;
			const int alt_d = clamp(ie1 - alt_ie0, -32, 31);
			int aa = alt_d, ab = alt_ie0;
			astc_helpers::bit_transfer_signed_enc(aa, ab);
			const int rba = (int)tab.m_ISE_to_rank[tab.m_val_to_ise[clamp(ab, 0, 255)]];
			const int raa = (int)tab.m_ISE_to_rank[tab.m_val_to_ise[clamp(aa, 0, 255)]];
			for (int db = -1; db <= 1; db++)
				for (int da = -1; da <= 1; da++)
					eval_ranks(rba + db, raa + da);
		}

	done_btp:
		out_ise0 = best_v0;
		out_ise1 = best_v1;
		if (pOut_signed_delta)
			*pOut_signed_delta = best_d;
		return true;
	}

	// Encode CEM 8/12 (RGB/RGBA Direct) with optional blue contraction, minimizing channel-weighted endpoint distance.
	static void encode_cem8_12_direct(
		uint32_t cem,
		const float tgt_lo[4], const float tgt_hi[4],
		uint32_t ep_ise_range,
		const float cw_f[4],
		bool allow_bc,
		uint8_t out_ise[8])
	{
		assert((cem == astc_helpers::CEM_LDR_RGB_DIRECT) || (cem == astc_helpers::CEM_LDR_RGBA_DIRECT));
		const bool has_a = (cem == astc_helpers::CEM_LDR_RGBA_DIRECT);
		const uint32_t nch = has_a ? 4u : 3u;
		const auto& tab = astc_helpers::g_dequant_tables.get_endpoint_tab(ep_ise_range);
		const int num_levels = (int)astc_helpers::get_ise_levels(ep_ise_range);

		// 1. Plain (non-blue-contracted) encoding: requires (v1+v3+v5) >= (v0+v2+v4)
		uint8_t plain_ise[8] = { 0 };
		uint8_t plain_deq[8] = { 0 };
		for (uint32_t c = 0; c < nch; c++)
		{
			plain_ise[c * 2 + 0] = quant_ep_u8(tgt_lo[c], tab);
			plain_ise[c * 2 + 1] = quant_ep_u8(tgt_hi[c], tab);
			plain_deq[c * 2 + 0] = tab.m_ISE_to_val[plain_ise[c * 2 + 0]];
			plain_deq[c * 2 + 1] = tab.m_ISE_to_val[plain_ise[c * 2 + 1]];
		}

		const int sum_lo = (int)plain_deq[0] + (int)plain_deq[2] + (int)plain_deq[4];
		const int sum_hi = (int)plain_deq[1] + (int)plain_deq[3] + (int)plain_deq[5];

		float best_err = 1e30f;
		memcpy(out_ise, plain_ise, nch * 2u);
		if ((sum_hi >= sum_lo) || allow_bc)
		{
			int plain_dec[4][2];
			astc_helpers::decode_endpoint(cem, plain_dec, plain_deq);
			best_err = weighted_endpoint_pair_dist(plain_dec, tgt_lo, tgt_hi, cw_f, nch);
		}

		// If plain sum was inverted (sum_hi < sum_lo), compute exact box-constrained weighted-L2 projection
		// onto sum_hi >= sum_lo and guarantee non-BC ranks (especially when !allow_bc!).
		if (sum_hi < sum_lo)
		{
			float plo[4] = {}, phi[4] = {};
			for (uint32_t c = 0; c < nch; c++)
			{
				plo[c] = clampf(tgt_lo[c], 0.0f, 255.0f);
				phi[c] = clampf(tgt_hi[c], 0.0f, 255.0f);
			}
			for (uint32_t piter = 0; piter < 6; piter++)
			{
				const float diff = (plo[0] + plo[1] + plo[2]) - (phi[0] + phi[1] + phi[2]);
				if (diff <= 0.0f)
					break;
				float active_iw = 0.0f;
				for (uint32_t c = 0; c < 3; c++)
				{
					if (plo[c] > 0.0f) active_iw += 1.0f / cw_f[c];
					if (phi[c] < 255.0f) active_iw += 1.0f / cw_f[c];
				}
				if (active_iw <= EPS_TINY)
					break;
				const float lam = diff / active_iw;
				for (uint32_t c = 0; c < 3; c++)
				{
					const float step = lam / cw_f[c];
					plo[c] = clampf(plo[c] - step, 0.0f, 255.0f);
					phi[c] = clampf(phi[c] + step, 0.0f, 255.0f);
				}
			}

			uint8_t fix_ise[8] = { 0 };
			for (uint32_t c = 0; c < nch; c++)
			{
				fix_ise[c * 2 + 0] = quant_ep_u8(plo[c], tab);
				fix_ise[c * 2 + 1] = quant_ep_u8(phi[c], tab);
			}
			// Guarantee s1 >= s0 (stepping lowest-weight movable endpoint first; worst-case 3*255 = 765 rank steps at BISE_256)
			for (uint32_t iter = 0; iter < 768; iter++)
			{
				const int s0 = (int)tab.m_ISE_to_val[fix_ise[0]] + (int)tab.m_ISE_to_val[fix_ise[2]] + (int)tab.m_ISE_to_val[fix_ise[4]];
				const int s1 = (int)tab.m_ISE_to_val[fix_ise[1]] + (int)tab.m_ISE_to_val[fix_ise[3]] + (int)tab.m_ISE_to_val[fix_ise[5]];
				if (s1 >= s0)
					break;
				int best_c = -1, best_dir = 0;
				float best_cost = 1e30f;
				for (uint32_t c = 0; c < 3; c++)
				{
					const int r1 = (int)tab.m_ISE_to_rank[fix_ise[c * 2 + 1]];
					if (r1 + 1 < num_levels)
					{
						if (cw_f[c] < best_cost) { best_cost = cw_f[c]; best_c = (int)c; best_dir = 1; }
					}
					const int r0 = (int)tab.m_ISE_to_rank[fix_ise[c * 2 + 0]];
					if (r0 > 0)
					{
						if (cw_f[c] < best_cost) { best_cost = cw_f[c]; best_c = (int)c; best_dir = -1; }
					}
				}
				if (best_c < 0)
					break;
				if (best_dir > 0)
				{
					const int r1 = (int)tab.m_ISE_to_rank[fix_ise[best_c * 2 + 1]];
					fix_ise[best_c * 2 + 1] = tab.m_rank_to_ISE[r1 + 1];
				}
				else
				{
					const int r0 = (int)tab.m_ISE_to_rank[fix_ise[best_c * 2 + 0]];
					fix_ise[best_c * 2 + 0] = tab.m_rank_to_ISE[r0 - 1];
				}
			}
			uint8_t fix_deq[8] = { 0 };
			for (uint32_t i = 0; i < nch * 2u; i++)
				fix_deq[i] = tab.m_ISE_to_val[fix_ise[i]];
			{
				const int s0 = (int)fix_deq[0] + (int)fix_deq[2] + (int)fix_deq[4];
				const int s1 = (int)fix_deq[1] + (int)fix_deq[3] + (int)fix_deq[5];
				assert(allow_bc || (s1 >= s0));
				BASISU_NOTE_UNUSED(s0);
				BASISU_NOTE_UNUSED(s1);
			}
			int fix_dec[4][2];
			astc_helpers::decode_endpoint(cem, fix_dec, fix_deq);
			const float err = weighted_endpoint_pair_dist(fix_dec, tgt_lo, tgt_hi, cw_f, nch);
			if ((!allow_bc) || (err < best_err))
			{
				best_err = err;
				memcpy(out_ise, fix_ise, nch * 2u);
			}
		}

		// 2. Blue-contracted encoding: quantize blue FIRST, then invert (r+qb)>>1 => r' = 2*r - qb + 0.5f, and swap e0 <-> e1.
		// Also test at BISE_256_LEVELS when sum_hi < sum_lo (where plain encoding must project and loses precision!).
		if (allow_bc && ((ep_ise_range < astc_helpers::BISE_256_LEVELS) || (sum_hi < sum_lo)))
		{
			const uint8_t b1_ise = quant_ep_u8(tgt_hi[2], tab);
			const uint8_t b0_ise = quant_ep_u8(tgt_lo[2], tab);
			const float qb1 = (float)tab.m_ISE_to_val[b1_ise];
			const float qb0 = (float)tab.m_ISE_to_val[b0_ise];

			const float bc_r0 = 2.0f * tgt_lo[0] - qb0 + 0.5f;
			const float bc_g0 = 2.0f * tgt_lo[1] - qb0 + 0.5f;
			const float bc_r1 = 2.0f * tgt_hi[0] - qb1 + 0.5f;
			const float bc_g1 = 2.0f * tgt_hi[1] - qb1 + 0.5f;

			if ((bc_r0 >= -32.0f) && (bc_r0 <= 287.0f) && (bc_g0 >= -32.0f) && (bc_g0 <= 287.0f) &&
				(bc_r1 >= -32.0f) && (bc_r1 <= 287.0f) && (bc_g1 >= -32.0f) && (bc_g1 <= 287.0f))
			{
				uint8_t bc_ise[8] = { 0 };
				// Notice swap: v0/v2/v4/v6 store e1', v1/v3/v5/v7 store e0'
				bc_ise[0] = quant_ep_u8(bc_r1, tab);
				bc_ise[1] = quant_ep_u8(bc_r0, tab);
				bc_ise[2] = quant_ep_u8(bc_g1, tab);
				bc_ise[3] = quant_ep_u8(bc_g0, tab);
				bc_ise[4] = b1_ise;
				bc_ise[5] = b0_ise;
				if (has_a)
				{
					bc_ise[6] = quant_ep_u8(tgt_hi[3], tab);
					bc_ise[7] = quant_ep_u8(tgt_lo[3], tab);
				}

				uint8_t bc_deq[8];
				for (uint32_t i = 0; i < nch * 2u; i++)
					bc_deq[i] = tab.m_ISE_to_val[bc_ise[i]];

				const int s0 = (int)bc_deq[0] + (int)bc_deq[2] + (int)bc_deq[4];
				const int s1 = (int)bc_deq[1] + (int)bc_deq[3] + (int)bc_deq[5];
				if (s1 < s0)
				{
					int bc_dec[4][2];
					astc_helpers::decode_endpoint(cem, bc_dec, bc_deq);
					const float err = weighted_endpoint_pair_dist(bc_dec, tgt_lo, tgt_hi, cw_f, nch);
					if (err < best_err)
						memcpy(out_ise, bc_ise, nch * 2u);
				}
			}
		}
	}

	// Encode CEM 9/13 (RGB/RGBA Base+Offset) with optional blue contraction.
	// Returns true if base+offset fit without clamping.
	static bool encode_cem9_13_base_ofs(
		uint32_t cem,
		const float tgt_lo[4], const float tgt_hi[4],
		uint32_t ep_ise_range,
		const float cw_f[4],
		bool allow_bc,
		uint8_t out_ise[8])
	{
		assert((cem == astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET) || (cem == astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET));
		const bool has_a = (cem == astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET);
		const uint32_t nch = has_a ? 4u : 3u;
		const auto& tab = astc_helpers::g_dequant_tables.get_endpoint_tab(ep_ise_range);
		const int num_levels = (int)astc_helpers::get_ise_levels(ep_ise_range);

		bool any_valid = false;
		float best_err = 1e30f;

		// 1. Plain (non-BC): requires d0+d1+d2 >= 0
		{
			uint8_t ise[8] = { 0 };
			int d[4] = { 0, 0, 0, 0 };
			bool ok = true;
			for (uint32_t c = 0; c < nch; c++)
			{
				if (!encode_bit_transfer_pair(tgt_lo[c], tgt_hi[c], tab, num_levels, ise[c * 2], ise[c * 2 + 1], &d[c]))
				{
					ok = false;
					break;
				}
			}
			// If BISE quantization pushed sum(d[0..2]) < 0 (e.g. bright flat block at low BISE or opposing channels),
			// run a guaranteed discrete non-BC repair loop: pick the lowest-error quantized v1 rank that strictly increases td.
			if (ok && ((d[0] + d[1] + d[2]) < 0))
			{
				for (uint32_t step = 0; (step < 8) && ((d[0] + d[1] + d[2]) < 0); step++)
				{
					int best_c = -1;
					uint8_t best_i0 = 0, best_i1 = 0;
					int best_td = 0;
					float best_delta_err = 1e30f;

					for (uint32_t c = 0; c < 3; c++)
					{
						const int cur_v0 = tab.m_ISE_to_val[ise[c * 2]];
						const int cur_v1 = tab.m_ISE_to_val[ise[c * 2 + 1]];
						int cur_td = cur_v1, cur_tb = cur_v0;
						astc_helpers::bit_transfer_signed_dec(cur_td, cur_tb);
						const float ce0 = (float)clamp(cur_tb, 0, 255) - tgt_lo[c];
						const float ce1 = (float)clamp(cur_tb + cur_td, 0, 255) - tgt_hi[c];
						const float cur_err = cw_f[c] * (ce0 * ce0 + ce1 * ce1);

						const int tgt_b = round_clamp_i(tgt_lo[c], 0, 255);
						const int desired_v0 = ((tgt_b & 0x7F) << 1);
						const int r0_near = (int)tab.m_ISE_to_rank[tab.m_val_to_ise[clamp(desired_v0, 0, 255)]];
						const uint8_t v0_cands[3] = {
							ise[c * 2],
							tab.m_rank_to_ISE[r0_near],
							tab.m_rank_to_ISE[clamp(r0_near + ((r0_near + 1 < num_levels) ? 1 : -1), 0, num_levels - 1)]
						};

						for (int r1 = 0; r1 < num_levels; r1++)
						{
							const uint8_t cand_i1 = tab.m_rank_to_ISE[r1];
							const int qv1 = tab.m_ISE_to_val[cand_i1];
							for (uint32_t vi = 0; vi < 3; vi++)
							{
								const int qv0 = tab.m_ISE_to_val[v0_cands[vi]];
								int td = qv1, tb = qv0;
								astc_helpers::bit_transfer_signed_dec(td, tb);
								if (td <= d[c])
									continue;
								const float e0 = (float)clamp(tb, 0, 255) - tgt_lo[c];
								const float e1 = (float)clamp(tb + td, 0, 255) - tgt_hi[c];
								const float derr = cw_f[c] * (e0 * e0 + e1 * e1) - cur_err;
								if (derr < best_delta_err)
								{
									best_delta_err = derr;
									best_c = (int)c;
									best_i0 = v0_cands[vi];
									best_i1 = cand_i1;
									best_td = td;
								}
							}
						}
					}
					if (best_c < 0)
						break;
					ise[best_c * 2] = best_i0;
					ise[best_c * 2 + 1] = best_i1;
					d[best_c] = best_td;
				}
			}
			if (ok && ((d[0] + d[1] + d[2]) >= 0))
			{
				uint8_t deq[8];
				for (uint32_t i = 0; i < nch * 2u; i++)
					deq[i] = tab.m_ISE_to_val[ise[i]];
				int dec[4][2];
				astc_helpers::decode_endpoint(cem, dec, deq);
				const float err = weighted_endpoint_pair_dist(dec, tgt_lo, tgt_hi, cw_f, nch);
				best_err = err;
				memcpy(out_ise, ise, nch * 2u);
				any_valid = true;
			}
		}

		// 2. Blue-contracted: encode blue first so R/G invert against quantized blue + 0.5f truncation compensation!
		if (allow_bc)
		{
			uint8_t ise[8] = { 0 };
			int d[4] = { 0, 0, 0, 0 };
			if (encode_bit_transfer_pair(tgt_hi[2], tgt_lo[2], tab, num_levels, ise[4], ise[5], &d[2]))
			{
				int bd = tab.m_ISE_to_val[ise[5]], bb = tab.m_ISE_to_val[ise[4]];
				astc_helpers::bit_transfer_signed_dec(bd, bb);
				const float qb1 = (float)clamp(bb, 0, 255);
				const float qb0 = (float)clamp(bb + bd, 0, 255);

				const float bc_e0[4] = { 2.0f * tgt_lo[0] - qb0 + 0.5f, 2.0f * tgt_lo[1] - qb0 + 0.5f, qb0, tgt_lo[3] };
				const float bc_e1[4] = { 2.0f * tgt_hi[0] - qb1 + 0.5f, 2.0f * tgt_hi[1] - qb1 + 0.5f, qb1, tgt_hi[3] };

				if ((bc_e0[0] >= -4.0f) && (bc_e0[0] <= 259.0f) && (bc_e0[1] >= -4.0f) && (bc_e0[1] <= 259.0f) &&
					(bc_e1[0] >= -4.0f) && (bc_e1[0] <= 259.0f) && (bc_e1[1] >= -4.0f) && (bc_e1[1] <= 259.0f))
				{
					bool ok = encode_bit_transfer_pair(bc_e1[0], bc_e0[0], tab, num_levels, ise[0], ise[1], &d[0]) &&
						encode_bit_transfer_pair(bc_e1[1], bc_e0[1], tab, num_levels, ise[2], ise[3], &d[1]);
					if (ok && has_a)
						ok = encode_bit_transfer_pair(bc_e1[3], bc_e0[3], tab, num_levels, ise[6], ise[7], &d[3]);

					if (ok && ((d[0] + d[1] + d[2]) < 0))
					{
						uint8_t deq[8];
						for (uint32_t i = 0; i < nch * 2u; i++)
							deq[i] = tab.m_ISE_to_val[ise[i]];
						int dec[4][2];
						astc_helpers::decode_endpoint(cem, dec, deq);
						const float err = weighted_endpoint_pair_dist(dec, tgt_lo, tgt_hi, cw_f, nch);
						if ((!any_valid) || (err < best_err))
						{
							memcpy(out_ise, ise, nch * 2u);
							any_valid = true;
						}
					}
				}
			}
		}

		return any_valid;
	}

	// Unified endpoint encoder for all 10 LDR CEMs.
	// Returns false only for base+offset CEMs (1, 5, 9, 13) when targets exceed delta range.
	static bool encode_cem_endpoints(
		uint32_t cem,
		const float tgt_lo[4], const float tgt_hi[4],
		uint32_t ep_ise_range,
		const float cw_f[4],
		bool allow_bc,
		uint8_t out_ise[8])
	{
		const auto& tab = astc_helpers::g_dequant_tables.get_endpoint_tab(ep_ise_range);
		const int num_levels = (int)astc_helpers::get_ise_levels(ep_ise_range);

		switch (cem)
		{
		case astc_helpers::CEM_LDR_LUM_DIRECT:
		{
			const float wsum = cw_f[0] + cw_f[1] + cw_f[2];
			const float l0 = (tgt_lo[0] * cw_f[0] + tgt_lo[1] * cw_f[1] + tgt_lo[2] * cw_f[2]) / wsum;
			const float l1 = (tgt_hi[0] * cw_f[0] + tgt_hi[1] * cw_f[1] + tgt_hi[2] * cw_f[2]) / wsum;
			out_ise[0] = quant_ep_u8(l0, tab);
			out_ise[1] = quant_ep_u8(l1, tab);
			return true;
		}
		case astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS:
		{
			const float wsum = cw_f[0] + cw_f[1] + cw_f[2];
			const float l0 = (tgt_lo[0] * cw_f[0] + tgt_lo[1] * cw_f[1] + tgt_lo[2] * cw_f[2]) / wsum;
			const float l1 = (tgt_hi[0] * cw_f[0] + tgt_hi[1] * cw_f[1] + tgt_hi[2] * cw_f[2]) / wsum;
			return encode_cem1_lum_base_ofs(l0, l1, ep_ise_range, out_ise);
		}
		case astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT:
		{
			const float wsum = cw_f[0] + cw_f[1] + cw_f[2];
			const float l0 = (tgt_lo[0] * cw_f[0] + tgt_lo[1] * cw_f[1] + tgt_lo[2] * cw_f[2]) / wsum;
			const float l1 = (tgt_hi[0] * cw_f[0] + tgt_hi[1] * cw_f[1] + tgt_hi[2] * cw_f[2]) / wsum;
			out_ise[0] = quant_ep_u8(l0, tab);
			out_ise[1] = quant_ep_u8(l1, tab);
			out_ise[2] = quant_ep_u8(tgt_lo[3], tab);
			out_ise[3] = quant_ep_u8(tgt_hi[3], tab);
			return true;
		}
		case astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS:
		{
			const float wsum = cw_f[0] + cw_f[1] + cw_f[2];
			const float l0 = (tgt_lo[0] * cw_f[0] + tgt_lo[1] * cw_f[1] + tgt_lo[2] * cw_f[2]) / wsum;
			const float l1 = (tgt_hi[0] * cw_f[0] + tgt_hi[1] * cw_f[1] + tgt_hi[2] * cw_f[2]) / wsum;
			uint8_t tmp[4];
			if (!encode_bit_transfer_pair(l0, l1, tab, num_levels, tmp[0], tmp[1]))
				return false;
			if (!encode_bit_transfer_pair(tgt_lo[3], tgt_hi[3], tab, num_levels, tmp[2], tmp[3]))
				return false;
			memcpy(out_ise, tmp, 4);
			return true;
		}
		case astc_helpers::CEM_LDR_RGB_BASE_SCALE:
		case astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A:
		{
			// Ensure hi is the brighter endpoint along the ray from origin; e0 = (e1 * scale) >> 8
			out_ise[0] = quant_ep_u8(tgt_hi[0], tab);
			out_ise[1] = quant_ep_u8(tgt_hi[1], tab);
			out_ise[2] = quant_ep_u8(tgt_hi[2], tab);

			const float qh0 = (float)tab.m_ISE_to_val[out_ise[0]];
			const float qh1 = (float)tab.m_ISE_to_val[out_ise[1]];
			const float qh2 = (float)tab.m_ISE_to_val[out_ise[2]];

			// On constant/near-constant RGB subsets at sub-8-bit BISE ranges (e.g. BISE_128 where even values
			// round to odd), setting scale=255 gives e0 = (e1 * 255) >> 8 = e1 - 1, which can hit even RGB
			// targets with 0 LSB error at w=0 instead of 1 LSB error at w=64!
			bool used_const_e0 = false;
			if ((ep_ise_range >= astc_helpers::BISE_64_LEVELS) && (ep_ise_range < astc_helpers::BISE_256_LEVELS) &&
				(fabsf(tgt_hi[0] - tgt_lo[0]) <= 1.0f) &&
				(fabsf(tgt_hi[1] - tgt_lo[1]) <= 1.0f) &&
				(fabsf(tgt_hi[2] - tgt_lo[2]) <= 1.0f))
			{
				const float t0 = 0.5f * (tgt_lo[0] + tgt_hi[0]);
				const float t1 = 0.5f * (tgt_lo[1] + tgt_hi[1]);
				const float t2 = 0.5f * (tgt_lo[2] + tgt_hi[2]);
				const float err_w64 = cw_f[0] * (qh0 - t0) * (qh0 - t0) +
					cw_f[1] * (qh1 - t1) * (qh1 - t1) +
					cw_f[2] * (qh2 - t2) * (qh2 - t2);
				const uint8_t s255_ise = tab.m_rank_to_ISE[num_levels - 1];
				const int sv255 = tab.m_ISE_to_val[s255_ise];
				uint8_t cand_ise[3];
				float err_w0 = 0.0f;
				const float tc[3] = { t0, t1, t2 };
				for (uint32_t c = 0; c < 3u; c++)
				{
					const int r0 = (int)tab.m_ISE_to_rank[out_ise[c]];
					uint8_t best_c = out_ise[c];
					float best_ce = 1e30f;
					for (int dr = -1; dr <= 1; dr++)
					{
						const int r = clamp(r0 + dr, 0, num_levels - 1);
						const uint8_t c_ise = tab.m_rank_to_ISE[r];
						const int e0v = ((int)tab.m_ISE_to_val[c_ise] * sv255) >> 8;
						const float d = (float)e0v - tc[c];
						const float ce = d * d;
						if (ce < best_ce)
						{
							best_ce = ce;
							best_c = c_ise;
						}
					}
					cand_ise[c] = best_c;
					err_w0 += cw_f[c] * best_ce;
				}
				if (err_w0 + 1e-4f < err_w64)
				{
					out_ise[0] = cand_ise[0];
					out_ise[1] = cand_ise[1];
					out_ise[2] = cand_ise[2];
					out_ise[3] = s255_ise;
					used_const_e0 = true;
				}
			}

			if (!used_const_e0)
			{
				const float denom = cw_f[0] * qh0 * qh0 + cw_f[1] * qh1 * qh1 + cw_f[2] * qh2 * qh2;
				float scale_f = 0.0f;
				if (denom > EPS_SMALL)
				{
					// Compensate for >>8 floor truncation bias on dark bases by adding +0.5f to positive targets
					const float t0 = (tgt_lo[0] > 0.0f) ? (tgt_lo[0] + 0.5f) : 0.0f;
					const float t1 = (tgt_lo[1] > 0.0f) ? (tgt_lo[1] + 0.5f) : 0.0f;
					const float t2 = (tgt_lo[2] > 0.0f) ? (tgt_lo[2] + 0.5f) : 0.0f;
					const float numer = cw_f[0] * t0 * qh0 + cw_f[1] * t1 * qh1 + cw_f[2] * t2 * qh2;
					scale_f = clampf((numer / denom) * 256.0f, 0.0f, 255.0f);
				}

				// Search +/-2 ranks around scale_f to minimize exact >>8 truncation error
				const int rs_base = (int)tab.m_ISE_to_rank[tab.m_val_to_ise[round_clamp_i(scale_f, 0, 255)]];
				uint8_t best_s_ise = tab.m_rank_to_ISE[rs_base];
				float best_err = 1e30f;
				const int iq0 = (int)qh0, iq1 = (int)qh1, iq2 = (int)qh2;
				for (int ds = -2; ds <= 2; ds++)
				{
					const int rs = clamp(rs_base + ds, 0, num_levels - 1);
					const uint8_t s_ise = tab.m_rank_to_ISE[rs];
					const int sv = tab.m_ISE_to_val[s_ise];
					const float e0 = (float)((iq0 * sv) >> 8) - tgt_lo[0];
					const float e1 = (float)((iq1 * sv) >> 8) - tgt_lo[1];
					const float e2 = (float)((iq2 * sv) >> 8) - tgt_lo[2];
					const float err = cw_f[0] * e0 * e0 + cw_f[1] * e1 * e1 + cw_f[2] * e2 * e2;
					if (err < best_err)
					{
						best_err = err;
						best_s_ise = s_ise;
					}
				}
				out_ise[3] = best_s_ise;
			}

			if (cem == astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A)
			{
				out_ise[4] = quant_ep_u8(tgt_lo[3], tab);
				out_ise[5] = quant_ep_u8(tgt_hi[3], tab);
			}
			return true;
		}
		case astc_helpers::CEM_LDR_RGB_DIRECT:
		case astc_helpers::CEM_LDR_RGBA_DIRECT:
		{
			encode_cem8_12_direct(cem, tgt_lo, tgt_hi, ep_ise_range, cw_f, allow_bc, out_ise);
			return true;
		}
		case astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET:
		case astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET:
		{
			return encode_cem9_13_base_ofs(cem, tgt_lo, tgt_hi, ep_ise_range, cw_f, allow_bc, out_ise);
		}
		default:
			assert(0);
			return false;
		}
	}

	// Initial-fit wrapper around encode_cem_endpoints(): if a base+offset CEM (1, 5, 9, 13) rejects
	// an initial target whose span exceeds its legal delta range (63 or [-32, 31]), constructs a legal
	// midpoint-centered reduced-span seed along the same color direction and encodes it instead of leaving
	// out_ise zeroed/uninitialized. Returns false only if encoding still fails.
	static bool encode_cem_endpoints_or_reduced_seed(
		uint32_t cem,
		float tgt_lo[4], float tgt_hi[4],
		uint32_t ep_ise_range,
		const float cw_f[4],
		bool allow_bc,
		uint8_t out_ise[8])
	{
		if (encode_cem_endpoints(cem, tgt_lo, tgt_hi, ep_ise_range, cw_f, allow_bc, out_ise))
			return true;

		float slo[4], shi[4];
		memcpy(slo, tgt_lo, sizeof(slo));
		memcpy(shi, tgt_hi, sizeof(shi));

		auto clamp_signed_delta_pair = [](float x0, float x1, float& out0, float& out1)
		{
			const int i0 = round_clamp_i(x0, 0, 255);
			const int i1 = round_clamp_i(x1, 0, 255);
			const int d = clamp(i1 - i0, -32, 31);
			const float mid = clampf(0.5f * (x0 + x1), 0.0f, 255.0f);
			int b = round_clamp_i(mid - 0.5f * (float)d, 0, 255);
			if (b + d < 0) b = -d;
			if (b + d > 255) b = 255 - d;
			out0 = (float)b;
			out1 = (float)(b + d);
		};

		if (cem == astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS)
		{
			const float wsum = cw_f[0] + cw_f[1] + cw_f[2];
			float l0 = (slo[0] * cw_f[0] + slo[1] * cw_f[1] + slo[2] * cw_f[2]) / wsum;
			float l1 = (shi[0] * cw_f[0] + shi[1] * cw_f[1] + shi[2] * cw_f[2]) / wsum;
			if (l1 < l0) std::swap(l0, l1);
			const int il0 = round_clamp_i(l0, 0, 255);
			const int il1 = round_clamp_i(l1, 0, 255);
			const int d = minimum(63, maximum(0, il1 - il0));
			const float mid = clampf(0.5f * (l0 + l1), 0.0f, 255.0f);
			int b = clamp(round_clamp_i(mid - 0.5f * (float)d, 0, 255), 0, 255 - d);
			slo[0] = slo[1] = slo[2] = (float)b;
			shi[0] = shi[1] = shi[2] = (float)(b + d);
		}
		else if (cem == astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS)
		{
			const float wsum = cw_f[0] + cw_f[1] + cw_f[2];
			const float l0 = (slo[0] * cw_f[0] + slo[1] * cw_f[1] + slo[2] * cw_f[2]) / wsum;
			const float l1 = (shi[0] * cw_f[0] + shi[1] * cw_f[1] + shi[2] * cw_f[2]) / wsum;
			float nl0, nl1, na0, na1;
			clamp_signed_delta_pair(l0, l1, nl0, nl1);
			clamp_signed_delta_pair(slo[3], shi[3], na0, na1);
			slo[0] = slo[1] = slo[2] = nl0;
			shi[0] = shi[1] = shi[2] = nl1;
			slo[3] = na0;
			shi[3] = na1;
		}
		else if ((cem == astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET) || (cem == astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET))
		{
			const uint32_t nch = (cem == astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET) ? 4u : 3u;
			if ((shi[0] + shi[1] + shi[2]) < (slo[0] + slo[1] + slo[2]))
			{
				for (uint32_t c = 0; c < nch; c++)
					std::swap(slo[c], shi[c]);
			}
			float max_abs = 0.0f;
			for (uint32_t c = 0; c < nch; c++)
				max_abs = maximum(max_abs, fabsf(shi[c] - slo[c]));
			const float scale = (max_abs > 31.0f) ? (31.0f / max_abs) : 1.0f;
			int d[4] = { 0, 0, 0, 0 };
			float mid[4] = { 0, 0, 0, 255.0f };
			for (uint32_t c = 0; c < nch; c++)
			{
				mid[c] = clampf(0.5f * (slo[c] + shi[c]), 0.0f, 255.0f);
				d[c] = round_clamp_i((shi[c] - slo[c]) * scale, -31, 31);
			}
			// Guarantee d0 + d1 + d2 >= 0 so plain (non-BC) CEM 9/13 always succeeds even when !allow_bc.
			while ((d[0] + d[1] + d[2]) < 0)
			{
				uint32_t best_c = 0;
				for (uint32_t c = 1; c < 3; c++)
					if (d[c] < d[best_c]) best_c = c;
				if (d[best_c] >= 31) break;
				d[best_c]++;
			}
			for (uint32_t c = 0; c < nch; c++)
			{
				int b = round_clamp_i(mid[c] - 0.5f * (float)d[c], 0, 255);
				if (b + d[c] < 0) b = -d[c];
				if (b + d[c] > 255) b = 255 - d[c];
				slo[c] = (float)b;
				shi[c] = (float)(b + d[c]);
			}
		}
		else
		{
			return false;
		}

		if (!encode_cem_endpoints(cem, slo, shi, ep_ise_range, cw_f, allow_bc, out_ise))
			return false;

		memcpy(tgt_lo, slo, sizeof(slo));
		memcpy(tgt_hi, shi, sizeof(shi));
		return true;
	}

	//----------------------------------------------------------------------------------------------------
	// Weighted PCA, Weighted LS Endpoint Refit, and Weight Projection
	//----------------------------------------------------------------------------------------------------

	struct pca_fit_result
	{
		float m_lo[4];
		float m_hi[4];
		float m_axis[4];  // primary eigenvector in original color space (not scaled)
		float m_axis2[4]; // secondary eigenvector in original color space (not scaled, 0 if 2nd eigenvalue is negligible)
		float m_mean[4];
		float m_slam_wsse; // weighted slam-to-line SSE across active channels
		float m_span[4];   // hi - lo
	};

	// Exact closed-form largest eigenvalue of a 3x3 real symmetric matrix (Smith/Viete formula in double precision).
	// Uses a pinned u=sqrt(0.5*(1+r)) degree-4 polynomial + 1 Newton step on 4x^3 - 3x - r = 0 (< 1.3e-10 max error, zero libm acos/cos).
	static inline double sym3x3_max_eig(double c00, double c01, double c02, double c11, double c12, double c22)
	{
		const double p1 = c01 * c01 + c02 * c02 + c12 * c12;
		if (p1 <= 0.0)
			return maximum(c00, maximum(c11, c22));
		const double q = (c00 + c11 + c22) * (1.0 / 3.0);
		const double b00 = c00 - q, b11 = c11 - q, b22 = c22 - q;
		const double p2 = b00 * b00 + b11 * b11 + b22 * b22 + 2.0 * p1;
		const double p = sqrt(p2 * (1.0 / 6.0));
		if (p <= 0.0)
			return q;
		const double inv_p = 1.0 / p;
		const double m00 = b00 * inv_p, m11 = b11 * inv_p, m22 = b22 * inv_p;
		const double m01 = c01 * inv_p, m02 = c02 * inv_p, m12 = c12 * inv_p;
		const double detB =
			m00 * (m11 * m22 - m12 * m12) -
			m01 * (m01 * m22 - m12 * m02) +
			m02 * (m01 * m12 - m11 * m02);
		const double r = safe_clamp_d(detB * 0.5, -1.0, 1.0);
		const double u = sqrt(maximum(0.0, 0.5 * (1.0 + r)));
		const double p4 = (((0.005475627906381922 * u - 0.02225915665863611) * u + 0.050142540544506085) * u - 0.11068630683942465) * u + 0.577337082782064;
		double x = 0.5 + u * p4;
		const double df = 12.0 * x * x - 3.0;
		if (df > 1e-12)
		{
			// Cancellation-free cubic evaluation in t = x - 0.5: 4x^3 - 3x - r = t^2*(6 + 4*t) - (1 + r)
			const double t = x - 0.5;
			x -= (t * t * (6.0 + 4.0 * t) - (1.0 + r)) / df;
		}
		return q + 2.0 * p * x;
	}

	// Fast float32 closed-form largest eigenvalue of a 3x3 real symmetric matrix (for Stage-2 partition ranking).
	static inline float sym3x3_max_eig_f(float c00, float c01, float c02, float c11, float c12, float c22)
	{
		const float p1 = c01 * c01 + c02 * c02 + c12 * c12;
		if (p1 <= 0.0f)
			return maximum(c00, maximum(c11, c22));
		const float q = (c00 + c11 + c22) * (1.0f / 3.0f);
		const float b00 = c00 - q, b11 = c11 - q, b22 = c22 - q;
		const float p2 = b00 * b00 + b11 * b11 + b22 * b22 + 2.0f * p1;
		const float p = sqrtf(p2 * (1.0f / 6.0f));
		if (p <= 0.0f)
			return q;
		const float inv_p = 1.0f / p;
		const float m00 = b00 * inv_p, m11 = b11 * inv_p, m22 = b22 * inv_p;
		const float m01 = c01 * inv_p, m02 = c02 * inv_p, m12 = c12 * inv_p;
		const float detB =
			m00 * (m11 * m22 - m12 * m12) -
			m01 * (m01 * m22 - m12 * m02) +
			m02 * (m01 * m12 - m11 * m02);
		const float r = clampf(detB * 0.5f, -1.0f, 1.0f);
		const float u = sqrtf(maximum(0.0f, 0.5f * (1.0f + r)));
		const float p4 = (((0.005475628f * u - 0.022259157f) * u + 0.05014254f) * u - 0.11068631f) * u + 0.5773371f;
		float x = 0.5f + u * p4;
		const float df = 12.0f * x * x - 3.0f;
		if (df > 1e-6f)
		{
			const float t = x - 0.5f;
			x -= (t * t * (6.0f + 4.0f * t) - (1.0f + r)) / df;
		}
		return q + 2.0f * p * x;
	}

	// Fast exact-upper-bound largest eigenvalue of a symmetric PSD 4x4 covariance matrix via traceless shift
	// B = A - (tr/4)*I + exact 2x2 Laplace minors + Laguerre's method from sqrt(0.75)*||B||_F.
	// Guaranteed monotonic convergence from above (max under <= 1e-14, B&B-safe, ~3 sqrt+div vs ~36 sqrt+54 div for Jacobi).
	static inline float sym4x4_max_eig_fast(
		float f00, float f01, float f02, float f03,
		float f11, float f12, float f13,
		float f22, float f23, float f33, float ftr)
	{
		const double q = 0.25 * (double)ftr;
		const double a00 = (double)f00 - q, a11 = (double)f11 - q, a22 = (double)f22 - q, a33 = (double)f33 - q;
		const double a01 = (double)f01, a02 = (double)f02, a03 = (double)f03;
		const double a12 = (double)f12, a13 = (double)f13, a23 = (double)f23;
		const double frob2 = a00 * a00 + a11 * a11 + a22 * a22 + a33 * a33 +
			2.0 * (a01 * a01 + a02 * a02 + a03 * a03 + a12 * a12 + a13 * a13 + a23 * a23);
		if (frob2 <= 1e-18 * (double)ftr * (double)ftr)
			return (float)q;

		const double s01 = a00 * a11 - a01 * a01;
		const double s02 = a00 * a12 - a01 * a02;
		const double s03 = a00 * a13 - a01 * a03;
		const double s12 = a01 * a12 - a02 * a11;
		const double s13 = a01 * a13 - a03 * a11;
		const double s23 = a02 * a13 - a03 * a12;
		const double t23 = a22 * a33 - a23 * a23;
		const double t13 = a12 * a33 - a13 * a23;
		const double t12 = a12 * a23 - a13 * a22;
		const double t03 = a02 * a33 - a03 * a23;
		const double t02 = a02 * a23 - a03 * a22;

		const double c0 = s01 * t23 - s02 * t13 + s03 * t12 + s12 * t03 - s13 * t02 + s23 * s23;
		const double c1 = (a11 * t23 - a12 * t13 + a13 * t12) +
			(a00 * t23 - a02 * t03 + a03 * t02) +
			(a33 * s01 - a13 * s03 + a03 * s13) +
			(a22 * s01 - a12 * s02 + a02 * s12);
		const double c2 = -0.5 * frob2;

		double y = sqrt(0.75 * frob2);
		for (uint32_t it = 0; it < 5u; it++)
		{
			const double y2 = y * y;
			const double p = (y2 + c2) * y2 - c1 * y + c0;
			if (p <= 0.0)
				break;
			const double dp = (4.0 * y2 + 2.0 * c2) * y - c1;
			const double ddp = 12.0 * y2 + 2.0 * c2;
			const double disc = 3.0 * (3.0 * dp * dp - 4.0 * p * ddp);
			const double denom = dp + ((disc > 0.0) ? sqrt(disc) : 0.0);
			if (denom <= 0.0)
				break;
			const double dx = (4.0 * p) / denom;
			y -= dx;
			if (dx <= 1e-5 * y)
				break;
		}
		return (float)(q + y);
	}

	// Deterministic double-precision principal eigenvector solver for symmetric 4x4 submatrices
	// restricted to channels in chan_mask (matrix entries assumed pre-scaled to O(1)).
	static void sym_jacobi_principal_eig(const double mat[4][4], uint32_t chan_mask, double out_eig[4], double* pOut_eig2 = nullptr, const simd::dispatch_table* pSimd = nullptr)
	{
		out_eig[0] = out_eig[1] = out_eig[2] = out_eig[3] = 0.0;
		if (pOut_eig2)
			pOut_eig2[0] = pOut_eig2[1] = pOut_eig2[2] = pOut_eig2[3] = 0.0;

		if (chan_mask == 0xFu)
		{
			const simd::dispatch_table* pD = pSimd ? pSimd : &simd::s_dispatch_scalar;
			pD->m_sym4x4_principal_eig(mat, out_eig, pOut_eig2);
			return;
		}

		uint32_t idx[4];
		uint32_t m = 0;
		for (uint32_t c = 0; c < 4; c++)
			if (chan_mask & (1u << c))
				idx[m++] = c;

		if (m == 0)
			return;
		if (m == 1)
		{
			out_eig[idx[0]] = 1.0;
			return;
		}

		// Fast analytical closed-form path for m == 3 when only the principal eigenvector is needed
		if ((m == 3u) && (!pOut_eig2))
		{
			const uint32_t i0 = idx[0], i1 = idx[1], i2 = idx[2];
			const double a00 = mat[i0][i0], a01 = mat[i0][i1], a02 = mat[i0][i2];
			const double a11 = mat[i1][i1], a12 = mat[i1][i2], a22 = mat[i2][i2];
			const double lam = sym3x3_max_eig(a00, a01, a02, a11, a12, a22);
			const double r0x = a00 - lam, r0y = a01,       r0z = a02;
			const double r1x = a01,       r1y = a11 - lam, r1z = a12;
			const double r2x = a02,       r2y = a12,       r2z = a22 - lam;

			const double c0x = r0y * r1z - r0z * r1y;
			const double c0y = r0z * r1x - r0x * r1z;
			const double c0z = r0x * r1y - r0y * r1x;
			const double n0 = c0x * c0x + c0y * c0y + c0z * c0z;

			const double c1x = r0y * r2z - r0z * r2y;
			const double c1y = r0z * r2x - r0x * r2z;
			const double c1z = r0x * r2y - r0y * r2x;
			const double n1 = c1x * c1x + c1y * c1y + c1z * c1z;

			const double c2x = r1y * r2z - r1z * r2y;
			const double c2y = r1z * r2x - r1x * r2z;
			const double c2z = r1x * r2y - r1y * r2x;
			const double n2 = c2x * c2x + c2y * c2y + c2z * c2z;

			double vx = c0x, vy = c0y, vz = c0z, best_n = n0;
			if (n1 > best_n) { vx = c1x; vy = c1y; vz = c1z; best_n = n1; }
			if (n2 > best_n) { vx = c2x; vy = c2y; vz = c2z; best_n = n2; }

			const double tr = fabs(a00) + fabs(a11) + fabs(a22) + 1e-12;
			if (best_n > 1e-10 * tr * tr * tr * tr)
			{
				const double inv_len = 1.0 / sqrt(best_n);
				out_eig[i0] = vx * inv_len;
				out_eig[i1] = vy * inv_len;
				out_eig[i2] = vz * inv_len;
				return;
			}
		}

		double A[4][4] = {};
		double V[4][4] = {};
		for (uint32_t r = 0; r < m; r++)
		{
			V[r][r] = 1.0;
			for (uint32_t c = 0; c < m; c++)
				A[r][c] = mat[idx[r]][idx[c]];
		}

		for (uint32_t sweep = 0; sweep < 6u; sweep++)
		{
			double max_off = 0.0;
			for (uint32_t p = 0; p < m; p++)
			{
				for (uint32_t q = p + 1u; q < m; q++)
				{
					const double apq = A[p][q];
					const double abs_apq = fabs(apq);
					if (abs_apq > max_off)
						max_off = abs_apq;
					if (abs_apq <= 1e-9)
						continue;

					const double tau = (A[q][q] - A[p][p]) / (2.0 * apq);
					const double t = (tau >= 0.0)
						? (1.0 / (tau + sqrt(1.0 + tau * tau)))
						: (-1.0 / (-tau + sqrt(1.0 + tau * tau)));
					const double c = 1.0 / sqrt(1.0 + t * t);
					const double s = t * c;

					A[p][p] -= t * apq;
					A[q][q] += t * apq;
					A[p][q] = A[q][p] = 0.0;

					for (uint32_t k = 0; k < m; k++)
					{
						if ((k == p) || (k == q))
							continue;
						const double akp = A[k][p];
						const double akq = A[k][q];
						const double nkp = c * akp - s * akq;
						const double nkq = s * akp + c * akq;
						A[k][p] = A[p][k] = nkp;
						A[k][q] = A[q][k] = nkq;
					}
					for (uint32_t k = 0; k < m; k++)
					{
						const double vkp = V[k][p];
						const double vkq = V[k][q];
						V[k][p] = c * vkp - s * vkq;
						V[k][q] = s * vkp + c * vkq;
					}
				}
			}
			if (max_off <= 1e-8)
				break;
		}

		uint32_t best_k = 0;
		for (uint32_t k = 1; k < m; k++)
			if (A[k][k] > A[best_k][best_k])
				best_k = k;

		for (uint32_t k = 0; k < m; k++)
			out_eig[idx[k]] = V[k][best_k];

		if (pOut_eig2 && (m >= 2))
		{
			uint32_t second_k = (best_k == 0) ? 1u : 0u;
			for (uint32_t k = 0; k < m; k++)
				if ((k != best_k) && (A[k][k] > A[second_k][second_k]))
					second_k = k;
			// Only emit secondary eigenvector when 2nd eigenvalue is non-negligible (ncov is normalized so A[best_k][best_k] >= 1.0)
			if (A[second_k][second_k] > 1e-6)
			{
				for (uint32_t k = 0; k < m; k++)
					pOut_eig2[idx[k]] = V[k][second_k];
			}
		}
	}

	// Channel-weighted PCA fit over a subset of pixels (or full block if pIndices == nullptr).
	// chan_mask: bitmask of channels included in the line fit (e.g., 0x7 for RGB, 0xF for RGBA, 0x7 & ~(1<<ccs) for dual-plane).
	// zero_centered: true for RGB Base+Scale (line forced through origin in RGB).
	static void weighted_pca_fit(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t count,
		const uint8_t* pIndices, // optional; if null, uses 0..count-1
		const float cw_sqrt[4],
		uint32_t chan_mask,
		bool zero_centered,
		pca_fit_result& out,
		const simd::dispatch_table* pSimd = nullptr)
	{
		memset(&out, 0, sizeof(out));
		if ((count == 0u) || (chan_mask == 0u))
			return;

		const uint32_t ref_idx = pIndices ? (uint32_t)pIndices[0] : 0u;
		double anchor[4] = { 0.0, 0.0, 0.0, 0.0 };
		double dbar[4] = { 0.0, 0.0, 0.0, 0.0 };
		double mean_d[4] = { 0.0, 0.0, 0.0, 0.0 };
		double cov[4][4];
		memset(cov, 0, sizeof(cov));

		if (!zero_centered)
		{
			for (uint32_t c = 0; c < 4; c++)
				if (chan_mask & (1u << c))
					anchor[c] = (double)ch_buf[c][ref_idx];

			const double count_d = (double)count;
			double M1[4] = { 0.0, 0.0, 0.0, 0.0 };
			double M2[4][4];
			memset(M2, 0, sizeof(M2));

			for (uint32_t k = 0; k < count; k++)
			{
				const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
				double d[4];
				for (uint32_t c = 0; c < 4; c++)
					d[c] = (chan_mask & (1u << c)) ? ((double)ch_buf[c][idx] - anchor[c]) : 0.0;
				for (uint32_t r = 0; r < 4; r++)
				{
					if (!(chan_mask & (1u << r)))
						continue;
					const double dr = d[r];
					M1[r] += dr;
					for (uint32_t c = r; c < 4; c++)
						if (chan_mask & (1u << c))
							M2[r][c] += dr * d[c];
				}
			}

			const double inv_n = 1.0 / count_d;
			for (uint32_t c = 0; c < 4; c++)
			{
				if (chan_mask & (1u << c))
				{
					dbar[c] = M1[c] * inv_n;
					mean_d[c] = anchor[c] + dbar[c];
				}
			}
			for (uint32_t r = 0; r < 4; r++)
			{
				if (!(chan_mask & (1u << r)))
					continue;
				for (uint32_t c = r; c < 4; c++)
				{
					if (!(chan_mask & (1u << c)))
						continue;
					double centered = M2[r][c] - M1[r] * dbar[c];
					if ((r == c) && (centered < 0.0))
						centered = 0.0;
					cov[r][c] = centered * (double)cw_sqrt[r] * (double)cw_sqrt[c];
				}
			}
		}
		else
		{
			for (uint32_t k = 0; k < count; k++)
			{
				const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
				double v[4];
				for (uint32_t c = 0; c < 4; c++)
					v[c] = (chan_mask & (1u << c)) ? ((double)ch_buf[c][idx] * (double)cw_sqrt[c]) : 0.0;

				for (uint32_t r = 0; r < 4; r++)
				{
					if (!(chan_mask & (1u << r)))
						continue;
					const double vr = v[r];
					for (uint32_t c = r; c < 4; c++)
						if (chan_mask & (1u << c))
							cov[r][c] += vr * v[c];
				}
			}
		}

		float mean[4];
		for (uint32_t c = 0; c < 4; c++)
		{
			mean[c] = (float)mean_d[c];
			out.m_mean[c] = mean[c];
		}

		for (uint32_t r = 0; r < 4; r++)
			for (uint32_t c = 0; c < r; c++)
				cov[r][c] = cov[c][r];

		// Solve dominant eigenvector via deterministic double-precision cyclic Jacobi on active channels
		uint32_t act[4];
		uint32_t num_act = 0;
		uint32_t best_c = 0;
		double best_diag = -1.0;
		for (uint32_t c = 0; c < 4; c++)
		{
			if (chan_mask & (1u << c))
			{
				act[num_act++] = c;
				if (cov[c][c] > best_diag)
				{
					best_diag = cov[c][c];
					best_c = c;
				}
			}
		}

		double eig_d[4] = { 0.0, 0.0, 0.0, 0.0 };
		float eig[4] = { 0, 0, 0, 0 };
		if (best_diag > 0.0)
		{
			// Normalize covariance matrix by best_diag to prevent overflow/underflow across any weight ratio
			const double inv_scale = 1.0 / best_diag;
			double ncov[4][4];
			for (uint32_t r = 0; r < 4; r++)
				for (uint32_t c = 0; c < 4; c++)
					ncov[r][c] = cov[r][c] * inv_scale;

			sym_jacobi_principal_eig(ncov, chan_mask, eig_d, nullptr, pSimd);
			for (uint32_t c = 0; c < 4; c++)
				eig[c] = (float)eig_d[c];
		}
		else
		{
			eig_d[best_c] = 1.0;
			eig[best_c] = 1.0f;
		}

		// Canonicalize sign using unscaled RGB sum (dir[0]+dir[1]+dir[2] >= 0) so ASTC CEM 8/9/12/13
		// endpoints satisfy sum(hi.rgb) >= sum(lo.rgb) and never trigger unintended blue-contraction swaps!
		float sign_dot = 0.0f;
		if (chan_mask & 0x7u)
		{
			for (uint32_t c = 0; c < 3; c++)
				if (chan_mask & (1u << c))
					sign_dot += eig[c] / cw_sqrt[c];
		}
		if (fabsf(sign_dot) < EPS_TINY)
			sign_dot = eig[0] + eig[1] + eig[2] + eig[3];
		if (sign_dot < 0.0f)
		{
			for (uint32_t c = 0; c < 4; c++)
			{
				eig[c] = -eig[c];
				eig_d[c] = -eig_d[c];
			}
		}

		// Normalize eig in scaled space (double for O(1) slam_wsse, float for projection)
		{
			const double len2_d = eig_d[0] * eig_d[0] + eig_d[1] * eig_d[1] + eig_d[2] * eig_d[2] + eig_d[3] * eig_d[3];
			if (len2_d > 1e-24)
			{
				const double inv_len_d = 1.0 / sqrt(len2_d);
				for (uint32_t c = 0; c < 4; c++)
				{
					eig_d[c] *= inv_len_d;
					eig[c] = (float)eig_d[c];
				}
			}
			else
			{
				eig_d[0] = eig_d[1] = eig_d[2] = eig_d[3] = 0.0;
				eig[0] = eig[1] = eig[2] = eig[3] = 0.0f;
				eig_d[best_c] = 1.0;
				eig[best_c] = 1.0f;
			}
		}

		// O(1) exact double slam-to-line WSSE = tr(cov) - eig^T cov eig
		double trace_d = 0.0, ray_d = 0.0;
		for (uint32_t i = 0; i < num_act; i++)
		{
			const uint32_t r = act[i];
			trace_d += cov[r][r];
			for (uint32_t j = 0; j < num_act; j++)
			{
				const uint32_t c = act[j];
				ray_d += eig_d[r] * cov[r][c] * eig_d[c];
			}
		}
		const double slam_wsse = (trace_d > ray_d) ? (trace_d - ray_d) : 0.0;

		// Fast float projection pass for [t_min, t_max]
		float we[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		float m_dot = 0.0f;
		for (uint32_t i = 0; i < num_act; i++)
		{
			const uint32_t c = act[i];
			we[c] = eig[c] * cw_sqrt[c];
			m_dot += we[c] * mean[c];
		}

		float p_min = 1e30f, p_max = -1e30f;
		if (num_act == 1u)
		{
			const uint32_t c0 = act[0];
			const float w0 = we[c0];
			const float* p0 = ch_buf[c0];
			for (uint32_t k = 0; k < count; k++)
			{
				const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
				const float proj = w0 * p0[idx];
				if (proj < p_min) p_min = proj;
				if (proj > p_max) p_max = proj;
			}
		}
		else if (num_act == 2u)
		{
			const uint32_t c0 = act[0], c1 = act[1];
			const float w0 = we[c0], w1 = we[c1];
			const float* p0 = ch_buf[c0];
			const float* p1 = ch_buf[c1];
			for (uint32_t k = 0; k < count; k++)
			{
				const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
				const float proj = w0 * p0[idx] + w1 * p1[idx];
				if (proj < p_min) p_min = proj;
				if (proj > p_max) p_max = proj;
			}
		}
		else if (num_act == 3u)
		{
			const uint32_t c0 = act[0], c1 = act[1], c2 = act[2];
			const float w0 = we[c0], w1 = we[c1], w2 = we[c2];
			const float* p0 = ch_buf[c0];
			const float* p1 = ch_buf[c1];
			const float* p2 = ch_buf[c2];
			for (uint32_t k = 0; k < count; k++)
			{
				const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
				const float proj = w0 * p0[idx] + w1 * p1[idx] + w2 * p2[idx];
				if (proj < p_min) p_min = proj;
				if (proj > p_max) p_max = proj;
			}
		}
		else
		{
			const float w0 = we[0], w1 = we[1], w2 = we[2], w3 = we[3];
			const float* p0 = ch_buf[0];
			const float* p1 = ch_buf[1];
			const float* p2 = ch_buf[2];
			const float* p3 = ch_buf[3];
			for (uint32_t k = 0; k < count; k++)
			{
				const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
				const float proj = w0 * p0[idx] + w1 * p1[idx] + w2 * p2[idx] + w3 * p3[idx];
				if (proj < p_min) p_min = proj;
				if (proj > p_max) p_max = proj;
			}
		}

		float t_min = p_min - m_dot;
		float t_max = p_max - m_dot;
		if (zero_centered)
		{
			if (t_min < 0.0f) t_min = 0.0f;
			if (t_max < t_min) t_max = t_min;
		}

		for (uint32_t c = 0; c < 4; c++)
		{
			if (chan_mask & (1u << c))
			{
				const float inv_s = 1.0f / cw_sqrt[c];
				const float dir_c = eig[c] * inv_s;
				out.m_axis[c] = dir_c;
				out.m_axis2[c] = 0.0f;
				out.m_lo[c] = clampf(mean[c] + dir_c * t_min, 0.0f, 255.0f);
				out.m_hi[c] = clampf(mean[c] + dir_c * t_max, 0.0f, 255.0f);
				out.m_span[c] = out.m_hi[c] - out.m_lo[c];
			}
			else
			{
				out.m_axis[c] = 0.0f;
				out.m_axis2[c] = 0.0f;
				out.m_lo[c] = (c == 3) ? 255.0f : 0.0f;
				out.m_hi[c] = (c == 3) ? 255.0f : 0.0f;
				out.m_span[c] = 0.0f;
			}
		}

		out.m_slam_wsse = (float)slam_wsse;
		assert(std::isfinite(out.m_slam_wsse));
	}

	// Single-pass shared 4x4 covariance moments for exact multi-family / multi-plane PCA reuse (E2).
	// Replaces 8-14 repeated covariance pixel loops in compute_sp_pca_metrics() and compute_subset_cem_metrics()
	// with one integer/anchored pass over the active pixels, supporting both mean-centered and zero-centered
	// (Base+Scale) submatrices as well as exact 2D (L, A) projections.
	struct shared_cov4
	{
		bool m_valid;
		uint32_t m_count;
		double m_mean_d[4];
		double m_M2_c[4][4];  // unscaled centered sum_k (x_r - mean_r) * (x_c - mean_c)
		double m_cov_c[4][4]; // cw_sqrt-scaled centered covariance
		double m_cov_z[3][3]; // cw_sqrt-scaled zero-centered RGB second moment

		void clear()
		{
			m_valid = false;
			m_count = 0u;
			memset(m_mean_d, 0, sizeof(m_mean_d));
			memset(m_M2_c, 0, sizeof(m_M2_c));
			memset(m_cov_c, 0, sizeof(m_cov_c));
			memset(m_cov_z, 0, sizeof(m_cov_z));
		}

		// O(1) exact cancellation-free build from integer 8-bit pixel moments m1[c]=sum(x_c), m2[r][c]=sum(x_r*x_c).
		// Exact for count <= MAX_BLOCK_PIXELS (144): count*m2 <= 1.348e9 < INT32_MAX.
		void build_from_int_moments(
			uint32_t count,
			const uint32_t m1[4],
			const uint32_t m2[4][4],
			const float cw_sqrt[4])
		{
			if (count == 0u)
			{
				clear();
				return;
			}
			assert(count <= MAX_BLOCK_PIXELS);
			m_valid = true;
			m_count = count;
			const double inv_n = 1.0 / (double)count;
			for (uint32_t c = 0; c < 4u; c++)
				m_mean_d[c] = (double)m1[c] * inv_n;
			for (uint32_t r = 0; r < 4u; r++)
			{
				for (uint32_t c = r; c < 4u; c++)
				{
					const double mc = (r == c)
						? ((double)(count * m2[r][r] - m1[r] * m1[r]) * inv_n)
						: ((double)((int32_t)(count * m2[r][c]) - (int32_t)(m1[r] * m1[c])) * inv_n);
					m_M2_c[r][c] = mc;
					m_M2_c[c][r] = mc;
					const double sc = mc * (double)cw_sqrt[r] * (double)cw_sqrt[c];
					m_cov_c[r][c] = sc;
					m_cov_c[c][r] = sc;
				}
			}
			for (uint32_t r = 0; r < 3u; r++)
			{
				for (uint32_t c = r; c < 3u; c++)
				{
					const double sz = (double)m2[r][c] * (double)cw_sqrt[r] * (double)cw_sqrt[c];
					m_cov_z[r][c] = sz;
					m_cov_z[c][r] = sz;
				}
			}
		}

		// Finalize centered and zero-centered covariances from anchored raw moments (count, anchor, M1, M2 upper-tri).
		void finalize_from_moments(
			uint32_t count,
			const double anchor[4],
			const double M1[4],
			const double M2[4][4],
			const float cw_sqrt[4])
		{
			if (count == 0u)
			{
				clear();
				return;
			}
			m_valid = true;
			m_count = count;
			const double count_d = (double)count;
			const double inv_n = 1.0 / count_d;
			double dbar[4];
			for (uint32_t c = 0; c < 4u; c++)
			{
				dbar[c] = M1[c] * inv_n;
				m_mean_d[c] = anchor[c] + dbar[c];
			}
			for (uint32_t r = 0; r < 4u; r++)
			{
				for (uint32_t c = r; c < 4u; c++)
				{
					double mc = M2[r][c] - M1[r] * dbar[c];
					if ((r == c) && (mc < 0.0))
						mc = 0.0;
					m_M2_c[r][c] = mc;
					m_M2_c[c][r] = mc;
					const double sc = mc * (double)cw_sqrt[r] * (double)cw_sqrt[c];
					m_cov_c[r][c] = sc;
					m_cov_c[c][r] = sc;
				}
			}
			for (uint32_t r = 0; r < 3u; r++)
			{
				for (uint32_t c = r; c < 3u; c++)
				{
					// Parallel-axis identity: sum x_r * x_c = M2_c[r][c] + count * mean_r * mean_c (PSD, cancellation-free)
					double z = m_M2_c[r][c] + count_d * m_mean_d[r] * m_mean_d[c];
					if ((r == c) && (z < 0.0))
						z = 0.0;
					const double sz = z * (double)cw_sqrt[r] * (double)cw_sqrt[c];
					m_cov_z[r][c] = sz;
					m_cov_z[c][r] = sz;
				}
			}
		}

		void build(
			const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
			uint32_t count,
			const uint8_t* pIndices,
			const float cw_sqrt[4],
			const simd::dispatch_table* pSimd = nullptr)
		{
			if (count == 0u)
			{
				clear();
				return;
			}
			const uint32_t ref_idx = pIndices ? (uint32_t)pIndices[0] : 0u;
			const double anchor[4] = {
				(double)ch_buf[0][ref_idx], (double)ch_buf[1][ref_idx],
				(double)ch_buf[2][ref_idx], (double)ch_buf[3][ref_idx]
			};
			double M1[4] = { 0.0, 0.0, 0.0, 0.0 };
			double M2[4][4] = {};

			if ((!pIndices) && (count >= 8u) && pSimd)
			{
				pSimd->m_shared_cov4_moments(ch_buf, count, anchor, M1, M2);
			}
			else
			{
				for (uint32_t k = 0; k < count; k++)
				{
					const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
					const double d0 = (double)ch_buf[0][idx] - anchor[0];
					const double d1 = (double)ch_buf[1][idx] - anchor[1];
					const double d2 = (double)ch_buf[2][idx] - anchor[2];
					const double d3 = (double)ch_buf[3][idx] - anchor[3];
					M1[0] += d0; M1[1] += d1; M1[2] += d2; M1[3] += d3;
					M2[0][0] += d0 * d0; M2[0][1] += d0 * d1; M2[0][2] += d0 * d2; M2[0][3] += d0 * d3;
					M2[1][1] += d1 * d1; M2[1][2] += d1 * d2; M2[1][3] += d1 * d3;
					M2[2][2] += d2 * d2; M2[2][3] += d2 * d3;
					M2[3][3] += d3 * d3;
				}
			}
			finalize_from_moments(count, anchor, M1, M2, cw_sqrt);
		}
	};

	// Map (is_base_scale, chan_mask) -> compact cache slot [0..11], or -1 if uncached.
	static inline int get_pca_cache_slot(bool is_bs, uint32_t chan_mask)
	{
		if (!is_bs)
		{
			switch (chan_mask)
			{
				case 0x7u: return 0;
				case 0xFu: return 1;
				case 0x6u: return 2;
				case 0x5u: return 3;
				case 0x3u: return 4;
				case 0xEu: return 5;
				case 0xDu: return 6;
				case 0xBu: return 7;
				default:   return -1;
			}
		}
		else
		{
			switch (chan_mask)
			{
				case 0x7u: return 8;
				case 0x6u: return 9;
				case 0x5u: return 10;
				case 0x3u: return 11;
				default:   return -1;
			}
		}
	}

	// Exact PCA fit from a precomputed shared_cov4 (zero covariance pixel loop, closed-form 2x2 solver, O(1) slam WSSE,
	// fast float projection pass for endpoint gamut clamping).
	static void fit_pca_from_shared_cov(
		const shared_cov4& sc,
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t count,
		const uint8_t* pIndices,
		const float cw_sqrt[4],
		uint32_t chan_mask,
		bool zero_centered,
		pca_fit_result& out,
		bool need_eig2 = false,
		const simd::dispatch_table* pSimd = nullptr)
	{
		memset(&out, 0, sizeof(out));
		if ((!sc.m_valid) || (count == 0u) || (chan_mask == 0u))
			return;
		assert((!zero_centered) || ((chan_mask & 8u) == 0u));

		uint32_t act[4];
		uint32_t num_act = 0;
		uint32_t best_c = 0;
		double best_diag = -1.0;
		double trace = 0.0;
		float mean[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		for (uint32_t c = 0; c < 4u; c++)
		{
			if (chan_mask & (1u << c))
			{
				act[num_act++] = c;
				if (!zero_centered)
				{
					mean[c] = (float)sc.m_mean_d[c];
					out.m_mean[c] = mean[c];
				}
				const double diag = zero_centered ? sc.m_cov_z[c][c] : sc.m_cov_c[c][c];
				trace += diag;
				if (diag > best_diag)
				{
					best_diag = diag;
					best_c = c;
				}
			}
		}

		double eig_d[4] = { 0.0, 0.0, 0.0, 0.0 };
		double eig2_d[4] = { 0.0, 0.0, 0.0, 0.0 };
		double slam_d = 0.0;

		if (best_diag > 0.0)
		{
			if (num_act == 2u)
			{
				// Exact normalized closed-form 2x2 symmetric eigensolver (cancellation-free nlmin = det / nlmax)
				const uint32_t c0 = act[0], c1 = act[1];
				const double inv_scale = 1.0 / best_diag;
				const double na = (zero_centered ? sc.m_cov_z[c0][c0] : sc.m_cov_c[c0][c0]) * inv_scale;
				const double nb = (zero_centered ? sc.m_cov_z[c0][c1] : sc.m_cov_c[c0][c1]) * inv_scale;
				const double nd = (zero_centered ? sc.m_cov_z[c1][c1] : sc.m_cov_c[c1][c1]) * inv_scale;
				const double diff = na - nd;
				const double disc = sqrt(diff * diff + 4.0 * nb * nb);
				const double nlmax = 0.5 * (na + nd + disc);
				double e0, e1;
				if (fabs(nb) <= 1e-15)
				{
					if (na >= nd) { e0 = 1.0; e1 = 0.0; }
					else          { e0 = 0.0; e1 = 1.0; }
				}
				else if (na >= nd)
				{
					e0 = nlmax - nd;
					e1 = nb;
				}
				else
				{
					e0 = nb;
					e1 = nlmax - na;
				}
				const double nrm = sqrt(e0 * e0 + e1 * e1);
				if (nrm > 0.0) { e0 /= nrm; e1 /= nrm; }
				eig_d[c0] = e0;
				eig_d[c1] = e1;
				const double det = na * nd - nb * nb;
				const double nlmin = ((det > 0.0) && (nlmax > 0.0)) ? (det / nlmax) : 0.0;
				if (nlmin > 1e-6)
				{
					eig2_d[c0] = -e1;
					eig2_d[c1] = e0;
				}
				slam_d = nlmin * best_diag;
			}
			else if (num_act == 1u)
			{
				eig_d[best_c] = 1.0;
				slam_d = 0.0;
			}
			else
			{
				const double inv_scale = 1.0 / best_diag;
				double ncov[4][4] = {};
				for (uint32_t ai = 0; ai < num_act; ai++)
				{
					const uint32_t r = act[ai];
					for (uint32_t aj = 0; aj < num_act; aj++)
					{
						const uint32_t c = act[aj];
						ncov[r][c] = (zero_centered ? sc.m_cov_z[r][c] : sc.m_cov_c[r][c]) * inv_scale;
					}
				}
				sym_jacobi_principal_eig(ncov, chan_mask, eig_d, need_eig2 ? eig2_d : nullptr, pSimd);
				// Exact O(1) slam-to-line WSSE: tr(C) - eig^T C eig
				double quad = 0.0;
				for (uint32_t ai = 0; ai < num_act; ai++)
				{
					const uint32_t r = act[ai];
					double row_dot = 0.0;
					for (uint32_t aj = 0; aj < num_act; aj++)
					{
						const uint32_t c = act[aj];
						row_dot += (zero_centered ? sc.m_cov_z[r][c] : sc.m_cov_c[r][c]) * eig_d[c];
					}
					quad += eig_d[r] * row_dot;
				}
				const double res = trace - quad;
				slam_d = (res > 0.0) ? res : 0.0;
			}
		}
		else
		{
			eig_d[best_c] = 1.0;
			slam_d = 0.0;
		}

		float eig[4] = { (float)eig_d[0], (float)eig_d[1], (float)eig_d[2], (float)eig_d[3] };
		float eig2[4] = { (float)eig2_d[0], (float)eig2_d[1], (float)eig2_d[2], (float)eig2_d[3] };

		// Canonicalize sign using unscaled RGB sum (dir[0]+dir[1]+dir[2] >= 0) so ASTC endpoints avoid unintended BC swaps
		float sign_dot = 0.0f;
		if (chan_mask & 0x7u)
		{
			for (uint32_t c = 0; c < 3u; c++)
				if (chan_mask & (1u << c))
					sign_dot += eig[c] / cw_sqrt[c];
		}
		if (fabsf(sign_dot) < EPS_TINY)
			sign_dot = eig[0] + eig[1] + eig[2] + eig[3];
		if (sign_dot < 0.0f)
		{
			for (uint32_t c = 0; c < 4u; c++)
				eig[c] = -eig[c];
		}

		{
			const float len2 = eig[0] * eig[0] + eig[1] * eig[1] + eig[2] * eig[2] + eig[3] * eig[3];
			if (len2 > EPS_TINY)
			{
				const float inv_len = 1.0f / safe_sqrtf(len2);
				for (uint32_t c = 0; c < 4u; c++)
					eig[c] *= inv_len;
			}
			else
			{
				eig[best_c] = 1.0f;
			}
		}

		// Fast float projection pass for [t_min, t_max] (no per-pixel subtraction or ortho residual needed!)
		float we[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		float m_dot = 0.0f;
		for (uint32_t c = 0; c < 4u; c++)
		{
			if (chan_mask & (1u << c))
			{
				we[c] = eig[c] * cw_sqrt[c];
				m_dot += we[c] * mean[c];
			}
		}

		float p_min = 1e30f, p_max = -1e30f;
		if ((!pIndices) && (count >= 8u) && (num_act >= 2u) && pSimd)
		{
			pSimd->m_pca_project_minmax(ch_buf, count, num_act, act, we, p_min, p_max);
		}
		else if (num_act == 2u)
		{
			const uint32_t c0 = act[0], c1 = act[1];
			const float w0 = we[c0], w1 = we[c1];
			const float* p0 = ch_buf[c0];
			const float* p1 = ch_buf[c1];
			for (uint32_t k = 0; k < count; k++)
			{
				const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
				const float proj = w0 * p0[idx] + w1 * p1[idx];
				if (proj < p_min) p_min = proj;
				if (proj > p_max) p_max = proj;
			}
		}
		else if (num_act == 3u)
		{
			const uint32_t c0 = act[0], c1 = act[1], c2 = act[2];
			const float w0 = we[c0], w1 = we[c1], w2 = we[c2];
			const float* p0 = ch_buf[c0];
			const float* p1 = ch_buf[c1];
			const float* p2 = ch_buf[c2];
			for (uint32_t k = 0; k < count; k++)
			{
				const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
				const float proj = w0 * p0[idx] + w1 * p1[idx] + w2 * p2[idx];
				if (proj < p_min) p_min = proj;
				if (proj > p_max) p_max = proj;
			}
		}
		else
		{
			const float w0 = we[0], w1 = we[1], w2 = we[2], w3 = we[3];
			const float* p0 = ch_buf[0];
			const float* p1 = ch_buf[1];
			const float* p2 = ch_buf[2];
			const float* p3 = ch_buf[3];
			for (uint32_t k = 0; k < count; k++)
			{
				const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
				const float proj = w0 * p0[idx] + w1 * p1[idx] + w2 * p2[idx] + w3 * p3[idx];
				if (proj < p_min) p_min = proj;
				if (proj > p_max) p_max = proj;
			}
		}

		float t_min = p_min - m_dot;
		float t_max = p_max - m_dot;
		if (zero_centered)
		{
			if (t_min < 0.0f) t_min = 0.0f;
			if (t_max < t_min) t_max = t_min;
		}

		for (uint32_t c = 0; c < 4u; c++)
		{
			if (chan_mask & (1u << c))
			{
				const float inv_s = 1.0f / cw_sqrt[c];
				const float dir_c = eig[c] * inv_s;
				out.m_axis[c] = dir_c;
				out.m_axis2[c] = eig2[c] * inv_s;
				out.m_lo[c] = clampf(mean[c] + dir_c * t_min, 0.0f, 255.0f);
				out.m_hi[c] = clampf(mean[c] + dir_c * t_max, 0.0f, 255.0f);
				out.m_span[c] = out.m_hi[c] - out.m_lo[c];
			}
			else
			{
				out.m_axis[c] = 0.0f;
				out.m_axis2[c] = 0.0f;
				out.m_lo[c] = (c == 3u) ? 255.0f : 0.0f;
				out.m_hi[c] = (c == 3u) ? 255.0f : 0.0f;
				out.m_span[c] = 0.0f;
			}
		}

		out.m_slam_wsse = (float)slam_d;
		assert(std::isfinite(out.m_slam_wsse));
	}

	// Lazily compute secondary PCA eigenvector (m_axis2) directly from shared_cov4 only when Stage B/C actually runs (eff >= 2).
	static void ensure_block_pca_eig2_from_shared_cov(
		const shared_cov4& sc,
		const float cw_sqrt[4],
		uint32_t chan_mask,
		pca_fit_result& io_pca,
		const simd::dispatch_table* pSimd)
	{
		for (uint32_t c = 0; c < 4u; c++)
			io_pca.m_axis2[c] = 0.0f;
		if (!sc.m_valid)
			return;

		uint32_t act[4];
		uint32_t num_act = 0;
		double best_diag = -1.0;
		for (uint32_t c = 0; c < 4u; c++)
		{
			if (chan_mask & (1u << c))
			{
				act[num_act++] = c;
				const double d = sc.m_cov_c[c][c];
				if (d > best_diag)
					best_diag = d;
			}
		}
		if ((num_act < 2u) || (best_diag <= 1e-12))
			return;

		double eig_d[4] = { 0.0, 0.0, 0.0, 0.0 };
		double eig2_d[4] = { 0.0, 0.0, 0.0, 0.0 };
		if (num_act == 2u)
		{
			const uint32_t c0 = act[0], c1 = act[1];
			const double inv_scale = 1.0 / best_diag;
			const double na = sc.m_cov_c[c0][c0] * inv_scale;
			const double nb = sc.m_cov_c[c0][c1] * inv_scale;
			const double nd = sc.m_cov_c[c1][c1] * inv_scale;
			const double diff = na - nd;
			const double disc = sqrt(diff * diff + 4.0 * nb * nb);
			const double nlmax = 0.5 * (na + nd + disc);
			double e0, e1;
			if (fabs(nb) <= 1e-15)
			{
				if (na >= nd) { e0 = 1.0; e1 = 0.0; }
				else          { e0 = 0.0; e1 = 1.0; }
			}
			else if (na >= nd)
			{
				e0 = nlmax - nd;
				e1 = nb;
			}
			else
			{
				e0 = nb;
				e1 = nlmax - na;
			}
			const double nrm = sqrt(e0 * e0 + e1 * e1);
			if (nrm > 0.0) { e0 /= nrm; e1 /= nrm; }
			const double det = na * nd - nb * nb;
			const double nlmin = ((det > 0.0) && (nlmax > 0.0)) ? (det / nlmax) : 0.0;
			if (nlmin > 1e-6)
			{
				eig2_d[c0] = -e1;
				eig2_d[c1] = e0;
			}
		}
		else
		{
			const double inv_scale = 1.0 / best_diag;
			double ncov[4][4] = {};
			for (uint32_t ai = 0; ai < num_act; ai++)
			{
				const uint32_t r = act[ai];
				for (uint32_t aj = 0; aj < num_act; aj++)
				{
					const uint32_t c = act[aj];
					ncov[r][c] = sc.m_cov_c[r][c] * inv_scale;
				}
			}
			sym_jacobi_principal_eig(ncov, chan_mask, eig_d, eig2_d, pSimd);
		}

		for (uint32_t c = 0; c < 4u; c++)
		{
			if (chan_mask & (1u << c))
				io_pca.m_axis2[c] = (float)eig2_d[c] / cw_sqrt[c];
		}
	}

	// Exact 2D (L, A) PCA directly from shared_cov4 (zero lum_buf[4][144] copy, closed-form 2x2 eigensolver).
	static void fit_la_pca_from_shared_cov(
		const shared_cov4& sc,
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t count,
		const uint8_t* pIndices,
		const float cw_f[4],
		const float cw_sqrt[4],
		float cw_sum_rgb,
		float& out_l_lo,
		float& out_l_hi,
		float& out_a_lo,
		float& out_a_hi,
		float& out_la_slam)
	{
		out_l_lo = out_l_hi = out_a_lo = out_a_hi = 0.0f;
		out_la_slam = 0.0f;
		if ((!sc.m_valid) || (count == 0u))
			return;

		const double inv_wrgb = 1.0 / (double)cw_sum_rgb;
		const double alpha[3] = { (double)cw_f[0] * inv_wrgb, (double)cw_f[1] * inv_wrgb, (double)cw_f[2] * inv_wrgb };
		const double sqrt_wrgb = sqrt((double)cw_sum_rgb);
		const double sqrt_wa = (double)cw_sqrt[3];

		double m_ll = 0.0, m_la = 0.0;
		for (uint32_t r = 0; r < 3u; r++)
		{
			m_la += alpha[r] * sc.m_M2_c[r][3];
			for (uint32_t c = 0; c < 3u; c++)
				m_ll += alpha[r] * alpha[c] * sc.m_M2_c[r][c];
		}
		if (m_ll < 0.0) m_ll = 0.0;
		const double a = (double)cw_sum_rgb * m_ll;
		const double b = sqrt_wrgb * sqrt_wa * m_la;
		const double d = (double)cw_f[3] * sc.m_M2_c[3][3];
		const double best_diag = maximum(a, d);

		double eL = 1.0, eA = 0.0;
		double slam_d = 0.0;
		if (best_diag > 0.0)
		{
			const double inv_scale = 1.0 / best_diag;
			const double na = a * inv_scale;
			const double nb = b * inv_scale;
			const double nd = d * inv_scale;
			const double diff = na - nd;
			const double disc = sqrt(diff * diff + 4.0 * nb * nb);
			const double nlmax = 0.5 * (na + nd + disc);
			if (fabs(nb) <= 1e-15)
			{
				if (na >= nd) { eL = 1.0; eA = 0.0; }
				else          { eL = 0.0; eA = 1.0; }
			}
			else if (na >= nd)
			{
				eL = nlmax - nd;
				eA = nb;
			}
			else
			{
				eL = nb;
				eA = nlmax - na;
			}
			const double nrm = sqrt(eL * eL + eA * eA);
			if (nrm > 0.0) { eL /= nrm; eA /= nrm; }
			const double det = na * nd - nb * nb;
			const double nlmin = ((det > 0.0) && (nlmax > 0.0)) ? (det / nlmax) : 0.0;
			slam_d = nlmin * best_diag;
		}
		else
		{
			eL = (a >= d) ? 1.0 : 0.0;
			eA = 1.0 - eL;
		}

		// Canonicalize sign matching weighted_pca_fit on (0, 3)
		float sign_dot = (float)(eL / sqrt_wrgb);
		if (fabsf(sign_dot) < EPS_TINY)
			sign_dot = (float)(eL + eA);
		if (sign_dot < 0.0f) { eL = -eL; eA = -eA; }

		const float mean_l = (float)(alpha[0] * sc.m_mean_d[0] + alpha[1] * sc.m_mean_d[1] + alpha[2] * sc.m_mean_d[2]);
		const float mean_a = (float)sc.m_mean_d[3];
		const float dir_l = (float)(eL / sqrt_wrgb);
		const float dir_a = (float)(eA / sqrt_wa);

		// Project pixels directly from RGB+A without building lum_buf!
		const float wl_scale = (float)(eL * sqrt_wrgb);
		const float w0 = wl_scale * (float)alpha[0];
		const float w1 = wl_scale * (float)alpha[1];
		const float w2 = wl_scale * (float)alpha[2];
		const float w3 = (float)(eA * sqrt_wa);
		const float m_dot = wl_scale * mean_l + w3 * mean_a;

		float p_min = 1e30f, p_max = -1e30f;
		for (uint32_t k = 0; k < count; k++)
		{
			const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
			const float proj = w0 * ch_buf[0][idx] + w1 * ch_buf[1][idx] + w2 * ch_buf[2][idx] + w3 * ch_buf[3][idx];
			if (proj < p_min) p_min = proj;
			if (proj > p_max) p_max = proj;
		}

		const float t_min = p_min - m_dot;
		const float t_max = p_max - m_dot;
		out_l_lo = clampf(mean_l + dir_l * t_min, 0.0f, 255.0f);
		out_l_hi = clampf(mean_l + dir_l * t_max, 0.0f, 255.0f);
		out_a_lo = clampf(mean_a + dir_a * t_min, 0.0f, 255.0f);
		out_a_hi = clampf(mean_a + dir_a * t_max, 0.0f, 255.0f);
		out_la_slam = (float)slam_d;
		assert(std::isfinite(out_la_slam));
	}

	// Exact box-constrained 1D linear least squares: minimize sum_k w_k * ((1 - t_k)*lo + t_k*hi - y_k)^2
	// subject to lo, hi in [0, 255] (re-solves the free variable when one endpoint hits a box boundary).
	// Uses 2-pass centered moments (W, t_bar, y_bar, S_tt, S_ty) to preserve exact slope without normal-equation cancellation.
	static void solve_1d_ls_endpoints_from_moments(
		double W, double t_bar, double y_bar, double S_tt, double S_ty, bool has_distinct_t,
		float& out_lo, float& out_hi)
	{
		if (!(W > 0.0) || (!std::isfinite(W)) || (!std::isfinite(y_bar)))
		{
			out_lo = 0.0f;
			out_hi = 0.0f;
			return;
		}

		if (has_distinct_t && (S_tt > 0.0))
		{
			const double d = S_ty / S_tt;
			const double u0 = y_bar - t_bar * d;
			const double u1 = u0 + d;

			if (std::isfinite(d) && std::isfinite(u0) && std::isfinite(u1) &&
				(u0 >= 0.0) && (u0 <= 255.0) && (u1 >= 0.0) && (u1 <= 255.0))
			{
				out_lo = (float)u0;
				out_hi = (float)u1;
				return;
			}

			// Centered objective up to constant S_yy:
			// Q_diff(x0, x1) = W * ((1 - t_bar)*x0 + t_bar*x1 - y_bar)^2 + (x1 - x0) * (S_tt*(x1 - x0) - 2*S_ty)
			const double omt_bar = 1.0 - t_bar;
			auto eval_q = [&](double x0, double x1) -> double
			{
				const double mu_err = omt_bar * x0 + t_bar * x1 - y_bar;
				const double diff = x1 - x0;
				return W * mu_err * mu_err + diff * (S_tt * diff - 2.0 * S_ty);
			};

			double best_lo = std::isfinite(u0) ? clamp<double>(u0, 0.0, 255.0) : clamp<double>(y_bar, 0.0, 255.0);
			double best_hi = std::isfinite(u1) ? clamp<double>(u1, 0.0, 255.0) : clamp<double>(y_bar, 0.0, 255.0);
			double best_q = eval_q(best_lo, best_hi);

			auto try_pt = [&](double x0, double x1)
			{
				const double q = eval_q(x0, x1);
				if (q < best_q)
				{
					best_q = q;
					best_lo = x0;
					best_hi = x1;
				}
			};

			// Evaluate all 4 active box-boundary faces using exact centered normal equations
			const double a11 = W * t_bar * t_bar + S_tt;
			if (a11 > 0.0)
			{
				const double inv_a11 = 1.0 / a11;
				try_pt(0.0, clamp<double>((W * t_bar * y_bar + S_ty) * inv_a11, 0.0, 255.0));
				try_pt(255.0, clamp<double>((W * t_bar * (y_bar - omt_bar * 255.0) + S_tt * 255.0 + S_ty) * inv_a11, 0.0, 255.0));
			}
			const double a00 = W * omt_bar * omt_bar + S_tt;
			if (a00 > 0.0)
			{
				const double inv_a00 = 1.0 / a00;
				try_pt(clamp<double>((W * omt_bar * y_bar - S_ty) * inv_a00, 0.0, 255.0), 0.0);
				try_pt(clamp<double>((W * omt_bar * (y_bar - t_bar * 255.0) + S_tt * 255.0 - S_ty) * inv_a00, 0.0, 255.0), 255.0);
			}
			out_lo = (float)best_lo;
			out_hi = (float)best_hi;
		}
		else
		{
			// Degenerate weights (all equal interpolation factors or rank-1)
			out_lo = clampf((float)y_bar, 0.0f, 255.0f);
			out_hi = out_lo;
		}
	}

	static void solve_1d_ls_endpoints(
		const float* pY,
		const float* pT, // normalized weights in [0, 1]
		uint32_t count,
		const uint8_t* pIndices,
		float& out_lo, float& out_hi,
		const simd::dispatch_table* pSimd = &simd::s_dispatch_scalar)
	{
		if (count == 0u)
		{
			out_lo = 0.0f;
			out_hi = 0.0f;
			return;
		}

		// Fast 1-pass anchor-shifted moments (anchor = first sample; exact zero offset & 1 pass)
		double t_ref, y_ref, t_min, t_max;
		double M_t = 0.0, M_y = 0.0, M_tt = 0.0, M_ty = 0.0;
		if (!pIndices)
		{
			t_ref = (double)pT[0];
			y_ref = (double)pY[0];
			if ((count >= 8u) && pSimd)
			{
				pSimd->m_solve_1d_ls_moments(pY, pT, count, M_t, M_y, M_tt, M_ty, t_min, t_max);
			}
			else
			{
				t_min = t_ref; t_max = t_ref;
				for (uint32_t k = 1; k < count; k++)
				{
					const double t = (double)pT[k];
					const double dt = t - t_ref;
					const double dy = (double)pY[k] - y_ref;
					M_t += dt;
					M_y += dy;
					M_tt += dt * dt;
					M_ty += dt * dy;
					if (t < t_min) t_min = t;
					if (t > t_max) t_max = t;
				}
			}
		}
		else
		{
			const uint32_t idx0 = (uint32_t)pIndices[0];
			t_ref = (double)pT[idx0];
			y_ref = (double)pY[idx0];
			t_min = t_ref; t_max = t_ref;
			for (uint32_t k = 1; k < count; k++)
			{
				const uint32_t idx = (uint32_t)pIndices[k];
				const double t = (double)pT[idx];
				const double dt = t - t_ref;
				const double dy = (double)pY[idx] - y_ref;
				M_t += dt;
				M_y += dy;
				M_tt += dt * dt;
				M_ty += dt * dy;
				if (t < t_min) t_min = t;
				if (t > t_max) t_max = t;
			}
		}
		const double W_n = (double)count;
		const double inv_W = 1.0 / W_n;
		const double dt_bar = M_t * inv_W;
		const double dy_bar = M_y * inv_W;
		const bool has_distinct_t = (t_max > t_min);
		const double S_tt = has_distinct_t ? maximum(0.0, M_tt - M_t * dt_bar) : 0.0;
		const double S_ty = has_distinct_t ? (M_ty - M_t * dy_bar) : 0.0;
		solve_1d_ls_endpoints_from_moments(W_n, t_ref + dt_bar, y_ref + dy_bar, S_tt, S_ty, has_distinct_t, out_lo, out_hi);
	}

	// Solve RGB Base+Scale weighted LS given weights t_r, t_g, t_b in [0, 1] (dispatched via Batch S2 SIMD table).
	static void solve_rgb_base_scale_ls(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		const float* pT0,
		const float* pT1, // non-null if dual-plane
		bool dual_plane,
		uint32_t ccs,
		uint32_t count,
		const uint8_t* pIndices,
		const float cw_f[4],
		float out_lo[4], float out_hi[4],
		const simd::dispatch_table* pSimd = &simd::s_dispatch_scalar)
	{
		const simd::dispatch_table* pD = pSimd ? pSimd : &simd::s_dispatch_scalar;
		pD->m_solve_rgb_base_scale_ls(ch_buf, pT0, pT1, dual_plane, ccs, count, pIndices, cw_f, out_lo, out_hi);
	}

	// Solve optimal continuous endpoints for a subset given normalized weights t0 (and t1 if dual-plane),
	// respecting the subset's CEM and channel weights.
	static void refine_subset_endpoints_ls(
		uint32_t cem,
		bool dual_plane,
		uint32_t ccs,
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		const float* pT0,
		const float* pT1,
		uint32_t count,
		const uint8_t* pIndices,
		const float cw_f[4],
		float out_lo[4], float out_hi[4],
		const simd::dispatch_table* pSimd = &simd::s_dispatch_scalar)
	{
		if (cem_is_lum(cem))
		{
			float l0 = 0.0f, l1 = 0.0f;
			if (dual_plane && (ccs < 3) && pT1)
			{
				// Mixed-CEM dual-plane with ccs in {0,1,2}: channel ccs uses plane 1, other RGB channels use plane 0
				if (count > 0u)
				{
					uint32_t best_c = 0u;
					double max_w = (double)cw_f[0];
					if ((double)cw_f[1] > max_w) { max_w = (double)cw_f[1]; best_c = 1u; }
					if ((double)cw_f[2] > max_w) { max_w = (double)cw_f[2]; best_c = 2u; }
					if (max_w > 0.0)
					{
						const double inv_max_w = 1.0 / max_w;
						const double wn[3] = { (double)cw_f[0] * inv_max_w, (double)cw_f[1] * inv_max_w, (double)cw_f[2] * inv_max_w };
						const uint32_t idx0 = pIndices ? (uint32_t)pIndices[0] : 0u;
						const double t_ref = (double)((best_c == ccs) ? pT1[idx0] : pT0[idx0]);
						const double y_ref = (double)ch_buf[best_c][idx0];
						double t_min = 1e30, t_max = -1e30;
						double M_t = 0.0, M_y = 0.0, M_tt = 0.0, M_ty = 0.0;
						for (uint32_t k = 0; k < count; k++)
						{
							const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
							for (uint32_t c = 0; c < 3; c++)
							{
								const double t = (double)((c == ccs) ? pT1[idx] : pT0[idx]);
								if (t < t_min) t_min = t;
								if (t > t_max) t_max = t;
								const double dt = t - t_ref;
								const double dy = (double)ch_buf[c][idx] - y_ref;
								const double wnc = wn[c];
								M_t += wnc * dt;
								M_y += wnc * dy;
								M_tt += wnc * dt * dt;
								M_ty += wnc * dt * dy;
							}
						}
						const double W_n = (double)count * (wn[0] + wn[1] + wn[2]);
						const double inv_W = 1.0 / W_n;
						const double dt_bar = M_t * inv_W;
						const double dy_bar = M_y * inv_W;
						const double t_bar = t_ref + dt_bar;
						const double y_bar = y_ref + dy_bar;
						const bool has_distinct_t = (t_max > t_min);
						const double S_tt = has_distinct_t ? maximum(0.0, M_tt - M_t * dt_bar) : 0.0;
						const double S_ty = has_distinct_t ? (M_ty - M_t * dy_bar) : 0.0;
						solve_1d_ls_endpoints_from_moments(W_n, t_bar, y_bar, S_tt, S_ty, has_distinct_t, l0, l1);
					}
				}
			}
			else
			{
				float lum_buf[MAX_BLOCK_PIXELS];
				const float inv_wsum = 1.0f / (cw_f[0] + cw_f[1] + cw_f[2]);
				for (uint32_t k = 0; k < count; k++)
				{
					const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
					lum_buf[idx] = (ch_buf[0][idx] * cw_f[0] + ch_buf[1][idx] * cw_f[1] + ch_buf[2][idx] * cw_f[2]) * inv_wsum;
				}
				solve_1d_ls_endpoints(lum_buf, pT0, count, pIndices, l0, l1, pSimd);
			}
			out_lo[0] = out_lo[1] = out_lo[2] = l0;
			out_hi[0] = out_hi[1] = out_hi[2] = l1;

			if (cem_has_alpha(cem))
			{
				const float* pTa = (dual_plane && (ccs == 3) && pT1) ? pT1 : pT0;
				solve_1d_ls_endpoints(ch_buf[3], pTa, count, pIndices, out_lo[3], out_hi[3], pSimd);
			}
			else
			{
				out_lo[3] = 255.0f;
				out_hi[3] = 255.0f;
			}
		}
		else if (cem_is_base_scale(cem))
		{
			solve_rgb_base_scale_ls(ch_buf, pT0, pT1, dual_plane, ccs, count, pIndices, cw_f, out_lo, out_hi, pSimd);
			if (cem == astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A)
			{
				const float* pTa = (dual_plane && (ccs == 3) && pT1) ? pT1 : pT0;
				solve_1d_ls_endpoints(ch_buf[3], pTa, count, pIndices, out_lo[3], out_hi[3], pSimd);
			}
		}
		else
		{
			// Direct / Base+Offset RGB or RGBA
			const uint32_t nch = cem_has_alpha(cem) ? 4u : 3u;
			for (uint32_t c = 0; c < nch; c++)
			{
				const float* pTc = (dual_plane && (c == ccs) && pT1) ? pT1 : pT0;
				solve_1d_ls_endpoints(ch_buf[c], pTc, count, pIndices, out_lo[c], out_hi[c], pSimd);
			}
			if (nch == 3)
			{
				out_lo[3] = 255.0f;
				out_hi[3] = 255.0f;
			}
		}
	}

	// Compute continuous ideal [0, 64] full-res weights for plane 0 (and plane 1 if dual_plane)
	// given decoded endpoints m_ep8[subset][c][0..1].
	static void compute_ideal_fullres_weights(
		uint32_t num_pixels,
		uint32_t num_parts,
		const uint8_t* pPart_map,
		bool dual_plane,
		uint32_t ccs,
		const int ep8[MAX_PARTITIONS][4][2],
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		const float cw_f[4],
		float out_w0[MAX_BLOCK_PIXELS],
		float out_w1[MAX_BLOCK_PIXELS],
		const simd::dispatch_table* pSimd = &simd::s_dispatch_scalar)
	{
		if ((num_parts <= 1u) || !pPart_map)
			pPart_map = simd::s_zero_part_map;

		float dir0[MAX_PARTITIONS][4] = {};
		float inv_len2_0[MAX_PARTITIONS] = {};
		float ep0_f[MAX_PARTITIONS][4] = {};
		float inv_d1[MAX_PARTITIONS] = {};

		for (uint32_t p = 0; p < num_parts; p++)
		{
			float l2 = 0.0f;
			for (uint32_t c = 0; c < 4; c++)
			{
				ep0_f[p][c] = (float)ep8[p][c][0];
				const float d = (float)(ep8[p][c][1] - ep8[p][c][0]);
				if ((!dual_plane) || (c != ccs))
				{
					dir0[p][c] = d * cw_f[c];
					l2 += d * d * cw_f[c];
				}
				else
				{
					dir0[p][c] = 0.0f;
				}
			}
			inv_len2_0[p] = (l2 > EPS_SMALL) ? (64.0f / l2) : 0.0f;

			if (dual_plane)
			{
				const float d1 = (float)(ep8[p][ccs][1] - ep8[p][ccs][0]);
				inv_d1[p] = (fabsf(d1) > EPS_SMALL) ? (64.0f / d1) : 0.0f;
			}
			else
			{
				inv_d1[p] = 0.0f;
			}
		}

		const simd::dispatch_table* pD = pSimd ? pSimd : &simd::s_dispatch_scalar;
		pD->m_compute_ideal_fullres_weights(
			num_pixels, num_parts, pPart_map, dual_plane, ccs,
			ep0_f, dir0, inv_len2_0, inv_d1, ch_buf, out_w0, out_w1);
	}

	//----------------------------------------------------------------------------------------------------
	// 3-Stage Weight Optimization (Residual GD, Sparse QCD, Exact 2-Plane Incremental Polish)
	// + Discrete Endpoint Polish
	//----------------------------------------------------------------------------------------------------

	// Compute normalized per-texel weight sensitivity alpha[ti] = sum_{c on plane} cw[c] * (e1[c] - e0[c])^2.
	// Exact weight of weight-interpolation error in true color WSSE! Flat subsets get alpha == 0.
	static bool build_plane_texel_sensitivity(
		const full_astc_block_decoder& dec,
		uint32_t plane,
		const uint32_t cw[4],
		float out_alpha[MAX_BLOCK_PIXELS])
	{
		uint32_t sub_sens[MAX_PARTITIONS];
		uint32_t max_s = 0u;
		for (uint32_t p = 0; p < dec.m_num_parts; p++)
		{
			uint32_t s = 0u;
			if (dec.m_dual_plane && (plane == 1))
			{
				const int d = dec.m_ep8[p][dec.m_ccs][1] - dec.m_ep8[p][dec.m_ccs][0];
				s = cw[dec.m_ccs] * (uint32_t)(d * d);
			}
			else
			{
				for (uint32_t c = 0; c < 4; c++)
				{
					if (dec.m_dual_plane && (c == dec.m_ccs))
						continue;
					const int d = dec.m_ep8[p][c][1] - dec.m_ep8[p][c][0];
					s += cw[c] * (uint32_t)(d * d);
				}
			}
			sub_sens[p] = s;
			if (s > max_s) max_s = s;
		}
		if (max_s == 0u)
			return false; // all subsets completely flat on this plane

		const float inv_max = 1.0f / (float)max_s;
		float sub_alpha[MAX_PARTITIONS];
		for (uint32_t p = 0; p < dec.m_num_parts; p++)
			sub_alpha[p] = (float)sub_sens[p] * inv_max;
		const uint8_t* pPart_map = ((dec.m_num_parts <= 1u) || !dec.m_pPart_map) ? simd::s_zero_part_map : dec.m_pPart_map;
		for (uint32_t ti = 0; ti < dec.m_num_pixels; ti++)
		{
			const uint32_t p = (dec.m_num_parts > 1u) ? (uint32_t)pPart_map[ti] : 0u;
			out_alpha[ti] = sub_alpha[p];
		}
		return true;
	}

	// Stage 1: Sensitivity-weighted residual gradient descent on grid weights (independently per plane!)
	static void refine_weights_gd(
		astc_helpers::log_astc_block& log_blk,
		const full_astc_block_decoder& dec,
		const color_rgba* pSrc_pixels,
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		const uint32_t cw[4],
		const float cw_f[4],
		double& cur_wsse,
		const float* pPre_ideal_w0 = nullptr,
		const float* pPre_ideal_w1 = nullptr)
	{
		if (!dec.m_is_upsampling)
			return;

		const uint32_t num_grid = dec.m_gw * dec.m_gh;
		const auto& wtab = astc_helpers::g_dequant_tables.get_weight_tab(log_blk.m_weight_ise_range);
		const grid_geom_table& geom = *dec.m_pGeom;

		float ideal_w0[MAX_BLOCK_PIXELS], ideal_w1[MAX_BLOCK_PIXELS];
		const float* pW0 = pPre_ideal_w0;
		const float* pW1 = pPre_ideal_w1;
		assert((!pPre_ideal_w0) || (!dec.m_dual_plane) || (pPre_ideal_w1 != nullptr));
		if (!pW0)
		{
			compute_ideal_fullres_weights(
				dec.m_num_pixels, dec.m_num_parts, dec.m_pPart_map,
				dec.m_dual_plane, dec.m_ccs, dec.m_ep8, ch_buf, cw_f,
				ideal_w0, ideal_w1, dec.m_pSimd);
			pW0 = ideal_w0;
			pW1 = ideal_w1;
		}

		uint8_t cur_up0[MAX_BLOCK_PIXELS_PAD], cur_up1[MAX_BLOCK_PIXELS_PAD];
		dec.upsample_weights(cur_up0, cur_up1);

		const bool use_sens = (dec.m_num_parts > 1);
		const uint32_t num_planes = dec.m_dual_plane ? 2u : 1u;
		for (uint32_t plane = 0; plane < num_planes; plane++)
		{
			const float* pIdeal = (plane == 0) ? pW0 : pW1;
			const uint8_t* pCur_up = (plane == 0) ? cur_up0 : cur_up1;

			float alpha[MAX_BLOCK_PIXELS];
			if (use_sens && !build_plane_texel_sensitivity(dec, plane, cw, alpha))
				continue;

			uint8_t saved_ise[MAX_GRID_WEIGHTS];
			bool changed = false;

			for (uint32_t g = 0; g < num_grid; g++)
			{
				const uint8_t orig_ise = astc_helpers::get_weight(log_blk, plane, g);
				saved_ise[g] = orig_ise;

				const uint16_t start = geom.m_inf_ofs[g];
				const uint16_t end = geom.m_inf_ofs[g + 1];
				float step = 0.0f;

				if (!use_sens)
				{
					float acc = 0.0f;
					for (uint16_t e = start; e < end; e++)
					{
						const uint32_t ti = geom.m_inf_texel[e];
						const float a = geom.m_inf_wf[e];
						acc += a * (pIdeal[ti] - (float)pCur_up[ti]);
					}
					step = acc * geom.m_inv_diag_AtA[g];
				}
				else
				{
					float acc = 0.0f, diag = 0.0f;
					for (uint16_t e = start; e < end; e++)
					{
						const uint32_t ti = geom.m_inf_texel[e];
						const float wt = alpha[ti];
						if (wt > 0.0f)
						{
							const float a = geom.m_inf_wf[e];
							const float wa = wt * a;
							acc += wa * (pIdeal[ti] - (float)pCur_up[ti]);
							diag += wa * a;
						}
					}
					if (!(diag > 0.0f))
						continue;
					step = acc / diag;
					if (!std::isfinite(step))
						continue;
				}

				const int nv = round_clamp_i((float)wtab.m_ISE_to_val[orig_ise] + step, 0, 64);
				const uint8_t new_ise = wtab.m_val_to_ise[nv];
				if (new_ise != orig_ise)
				{
					astc_helpers::get_weight(log_blk, plane, g) = new_ise;
					changed = true;
				}
			}

			if (changed)
			{
				const double err = dec.eval_block_wsse(pSrc_pixels, cw);
				if (err < cur_wsse)
				{
					cur_wsse = err;
				}
				else
				{
					for (uint32_t g = 0; g < num_grid; g++)
						astc_helpers::get_weight(log_blk, plane, g) = saved_ise[g];
				}
			}
		}
	}

	// Stage 2: Sensitivity-weighted Sparse Quantized Coordinate Descent (QCD) solving min sum_i alpha_i*((U*g)_i - w*_i)^2.
	// Exact color-WSSE weighting: flat subsets have alpha_i == 0 and never pull border grid weights!
	static void refine_weights_qcd(
		astc_helpers::log_astc_block& log_blk,
		const full_astc_block_decoder& dec,
		const color_rgba* pSrc_pixels,
		const uint32_t cw[4],
		uint32_t max_sweeps,
		double& cur_wsse,
		const float* pPre_ideal_w0,
		const float* pPre_ideal_w1)
	{
		if (!dec.m_is_upsampling)
			return;

		const uint32_t num_grid = dec.m_gw * dec.m_gh;
		const auto& wtab = astc_helpers::g_dequant_tables.get_weight_tab(log_blk.m_weight_ise_range);
		const grid_geom_table& geom = *dec.m_pGeom;

		assert(pPre_ideal_w0 != nullptr);
		assert((!dec.m_dual_plane) || (pPre_ideal_w1 != nullptr));

		const bool use_sens = (dec.m_num_parts > 1);
		const uint32_t num_planes = dec.m_dual_plane ? 2u : 1u;
		for (uint32_t plane = 0; plane < num_planes; plane++)
		{
			const float* pIdeal = (plane == 0) ? pPre_ideal_w0 : pPre_ideal_w1;

			float alpha[MAX_BLOCK_PIXELS];
			float w_diag[MAX_GRID_WEIGHTS];
			if (use_sens)
			{
				if (!build_plane_texel_sensitivity(dec, plane, cw, alpha))
					continue;
				for (uint32_t g = 0; g < num_grid; g++)
				{
					float d = 0.0f;
					const uint16_t start = geom.m_inf_ofs[g];
					const uint16_t end = geom.m_inf_ofs[g + 1];
					for (uint16_t e = start; e < end; e++)
					{
						const float a = geom.m_inf_wf[e];
						d += alpha[geom.m_inf_texel[e]] * a * a;
					}
					w_diag[g] = d;
				}
			}

			uint8_t orig_ise[MAX_GRID_WEIGHTS];
			int cur_val[MAX_GRID_WEIGHTS];
			for (uint32_t g = 0; g < num_grid; g++)
			{
				orig_ise[g] = astc_helpers::get_weight(log_blk, plane, g);
				cur_val[g] = (int)wtab.m_ISE_to_val[orig_ise[g]];
			}

			// Build continuous residual r[ti] = (U*g)[ti] - ideal[ti]
			float resid[MAX_BLOCK_PIXELS] = {};
			for (uint32_t ti = 0; ti < dec.m_num_pixels; ti++)
				resid[ti] = -pIdeal[ti];

			for (uint32_t g = 0; g < num_grid; g++)
			{
				const float vg = (float)cur_val[g];
				const uint16_t start = geom.m_inf_ofs[g];
				const uint16_t end = geom.m_inf_ofs[g + 1];
				for (uint16_t e = start; e < end; e++)
				{
					const uint32_t ti = geom.m_inf_texel[e];
					resid[ti] += (geom.m_inf_wf[e]) * vg;
				}
			}

			bool any_moved = false;
			for (uint32_t sweep = 0; sweep < max_sweeps; sweep++)
			{
				bool moved = false;
				for (uint32_t g = 0; g < num_grid; g++)
				{
					const uint16_t start = geom.m_inf_ofs[g];
					const uint16_t end = geom.m_inf_ofs[g + 1];
					float dot_ar = 0.0f;
					float step = 0.0f;

					if (!use_sens)
					{
						const float inv_diag = geom.m_inv_diag_AtA[g];
						if (inv_diag == 0.0f)
							continue;
						for (uint16_t e = start; e < end; e++)
						{
							const uint32_t ti = geom.m_inf_texel[e];
							dot_ar += (geom.m_inf_wf[e]) * resid[ti];
						}
						step = dot_ar * inv_diag;
					}
					else
					{
						const float diag_g = w_diag[g];
						if (!(diag_g > 0.0f))
							continue;
						for (uint16_t e = start; e < end; e++)
						{
							const uint32_t ti = geom.m_inf_texel[e];
							const float wt = alpha[ti];
							if (wt > 0.0f)
								dot_ar += wt * (geom.m_inf_wf[e]) * resid[ti];
						}
						step = dot_ar / diag_g;
					}
					if (!std::isfinite(step))
						continue;

					// Optimal continuous step delta = -step (scale-invariant objective check avoids 1/diag_g overflow!)
					const float ideal_vg = clampf((float)cur_val[g] - step, 0.0f, 64.0f);
					const uint8_t cand_ise = wtab.m_val_to_ise[round_clamp_i(ideal_vg, 0, 64)];
					const int cand_val = (int)wtab.m_ISE_to_val[cand_ise];

					if (cand_val != cur_val[g])
					{
						const float delta = (float)(cand_val - cur_val[g]);
						const float norm_obj_delta = delta * (2.0f * step + delta);
						if (norm_obj_delta < -1e-6f * (delta * delta))
						{
							for (uint16_t e = start; e < end; e++)
							{
								const uint32_t ti = geom.m_inf_texel[e];
								resid[ti] += (geom.m_inf_wf[e]) * delta;
							}
							cur_val[g] = cand_val;
							astc_helpers::get_weight(log_blk, plane, g) = cand_ise;
							moved = true;
							any_moved = true;
						}
					}
				}
				if (!moved)
					break;
			}

			if (any_moved)
			{
				const double err = dec.eval_block_wsse(pSrc_pixels, cw);
				if (err < cur_wsse)
				{
					cur_wsse = err;
				}
				else
				{
					for (uint32_t g = 0; g < num_grid; g++)
						astc_helpers::get_weight(log_blk, plane, g) = orig_ise[g];
				}
			}
		}
	}

	// Stage 3: Fast exact incremental local coordinate descent weight polish on BOTH planes (0 and 1!).
	// Dispatches via Batch S2 SIMD table (100% Tier-1 bit-exact across Scalar/SSE4.1/AVX2/NEON).
	static bool polish_weights_incremental(
		astc_helpers::log_astc_block& log_blk,
		full_astc_block_decoder& dec,
		const color_rgba* pSrc_pixels,
		const uint32_t cw[4],
		uint32_t max_passes,
		int search_radius, // 1 for +-1 rank, 2 for +-2 rank
		double& cur_wsse)
	{
		if ((max_passes == 0) || (dec.m_num_parts == 0u) || (dec.m_num_parts > MAX_PARTITIONS))
			return false;

		static_assert(sizeof(color_rgba) == 4u, "color_rgba must be tightly packed RGBA8");
		const uint32_t num_grid = dec.m_gw * dec.m_gh;
		const uint32_t num_pixels = dec.m_num_pixels;
		const auto& wtab = astc_helpers::g_dequant_tables.get_weight_tab(log_blk.m_weight_ise_range);
		const int num_levels = (int)astc_helpers::get_ise_levels(log_blk.m_weight_ise_range);
		assert(num_levels <= 32);
		const grid_geom_table& geom = *dec.m_pGeom;
		const simd::dispatch_table* pD = dec.m_pSimd ? dec.m_pSimd : &simd::s_dispatch_scalar;
		const uint8_t* pSrc_rgba = &pSrc_pixels[0].r;

		uint64_t total_u64 = 0;
		bool any_changed = false;
		if (!dec.m_is_upsampling)
		{
			any_changed = pD->m_polish_weights_fullgrid(
				num_pixels, dec.m_num_parts, dec.m_pPart_map,
				dec.m_is_srgb, dec.m_dual_plane, dec.m_ccs, num_levels,
				wtab.m_ISE_to_val.data(), wtab.m_ISE_to_rank.data(), wtab.m_rank_to_ISE.data(), wtab.m_val_to_ise.data(),
				dec.m_ep8, pSrc_rgba, cw, max_passes, search_radius, log_blk.m_weights, total_u64);
		}
		else
		{
			any_changed = pD->m_polish_weights_upsampled(
				num_pixels, num_grid, dec.m_num_parts, dec.m_pPart_map,
				dec.m_is_srgb, dec.m_dual_plane, dec.m_ccs, num_levels,
				wtab.m_ISE_to_val.data(), wtab.m_ISE_to_rank.data(), wtab.m_rank_to_ISE.data(),
				dec.m_ep8, pSrc_rgba, cw,
				geom.m_inf_ofs, geom.m_inf_texel, geom.m_inf_w16, geom.m_grid_nbr_mask,
				max_passes, search_radius, log_blk.m_weights, total_u64);
		}

		if (any_changed)
			cur_wsse = (double)total_u64;
		return any_changed;
	}

	// Fast discrete +-1 BISE endpoint rank polish on the winning block:
	// Upsamples weights once and evaluates ONLY the texels belonging to the perturbed subset!
	static bool polish_endpoints_incremental(
		astc_helpers::log_astc_block& log_blk,
		full_astc_block_decoder& dec,
		const unique_partition* pUp,
		const color_rgba* pSrc_pixels,
		const uint32_t cw[4],
		bool allow_bc,
		uint32_t max_passes,
		double& cur_wsse)
	{
		const auto& ep_tab = astc_helpers::g_dequant_tables.get_endpoint_tab(log_blk.m_endpoint_ise_range);
		const int num_levels = (int)astc_helpers::get_ise_levels(log_blk.m_endpoint_ise_range);
		const uint32_t P = log_blk.m_num_partitions;
		assert((P == 1) || (pUp != nullptr));
		const uint32_t wr = cw[0], wg = cw[1], wb = cw[2], wa = cw[3];
		const bool dp = log_blk.m_dual_plane;
		const uint32_t ccs = log_blk.m_color_component_selector;

		uint8_t w0[MAX_BLOCK_PIXELS_PAD], w1[MAX_BLOCK_PIXELS_PAD];
		dec.upsample_weights(w0, w1);

		auto eval_subset_err = [&](uint32_t p, const int ep16[4][2]) -> uint64_t
		{
			const uint32_t cnt = (P > 1) ? (uint32_t)(pUp->m_subset_ofs[p + 1] - pUp->m_subset_ofs[p]) : dec.m_num_pixels;
			const uint8_t* pIdx = (P > 1) ? (pUp->m_subset_texels + pUp->m_subset_ofs[p]) : nullptr;
			uint64_t err = 0;
			for (uint32_t k = 0; k < cnt; k++)
			{
				const uint32_t ti = pIdx ? (uint32_t)pIdx[k] : k;
				const color_rgba& px = pSrc_pixels[ti];
				const uint32_t ww0 = w0[ti], iw0 = 64u - ww0;
				if (!dp)
				{
					const int dr = (int)(((uint32_t)ep16[0][0] * iw0 + (uint32_t)ep16[0][1] * ww0 + 32u) >> 14) - (int)px.r;
					const int dg = (int)(((uint32_t)ep16[1][0] * iw0 + (uint32_t)ep16[1][1] * ww0 + 32u) >> 14) - (int)px.g;
					const int db = (int)(((uint32_t)ep16[2][0] * iw0 + (uint32_t)ep16[2][1] * ww0 + 32u) >> 14) - (int)px.b;
					const int da = (int)(((uint32_t)ep16[3][0] * iw0 + (uint32_t)ep16[3][1] * ww0 + 32u) >> 14) - (int)px.a;
					err += (uint64_t)(dr * dr) * wr + (uint64_t)(dg * dg) * wg +
						(uint64_t)(db * db) * wb + (uint64_t)(da * da) * wa;
				}
				else
				{
					const uint32_t ww1 = w1[ti], iw1 = 64u - ww1;
					const uint32_t r_w = (ccs == 0) ? ww1 : ww0, r_iw = (ccs == 0) ? iw1 : iw0;
					const uint32_t g_w = (ccs == 1) ? ww1 : ww0, g_iw = (ccs == 1) ? iw1 : iw0;
					const uint32_t b_w = (ccs == 2) ? ww1 : ww0, b_iw = (ccs == 2) ? iw1 : iw0;
					const uint32_t a_w = (ccs == 3) ? ww1 : ww0, a_iw = (ccs == 3) ? iw1 : iw0;
					const int dr = (int)(((uint32_t)ep16[0][0] * r_iw + (uint32_t)ep16[0][1] * r_w + 32u) >> 14) - (int)px.r;
					const int dg = (int)(((uint32_t)ep16[1][0] * g_iw + (uint32_t)ep16[1][1] * g_w + 32u) >> 14) - (int)px.g;
					const int db = (int)(((uint32_t)ep16[2][0] * b_iw + (uint32_t)ep16[2][1] * b_w + 32u) >> 14) - (int)px.b;
					const int da = (int)(((uint32_t)ep16[3][0] * a_iw + (uint32_t)ep16[3][1] * a_w + 32u) >> 14) - (int)px.a;
					err += (uint64_t)(dr * dr) * wr + (uint64_t)(dg * dg) * wg +
						(uint64_t)(db * db) * wb + (uint64_t)(da * da) * wa;
				}
			}
			return err;
		};

		bool any_changed = false;
		for (uint32_t pass = 0; pass < max_passes; pass++)
		{
			bool pass_changed = false;
			uint32_t ofs = 0;
			for (uint32_t p = 0; p < P; p++)
			{
				const uint32_t cem = log_blk.m_color_endpoint_modes[p];
				const uint32_t nvals = astc_helpers::get_num_cem_values(cem);
				uint64_t best_sub_err = eval_subset_err(p, dec.m_ep16[p]);

				for (uint32_t vi = 0; vi < nvals; vi++)
				{
					const uint8_t orig_ise = log_blk.m_endpoints[ofs + vi];
					const int cur_rank = (int)ep_tab.m_ISE_to_rank[orig_ise];
					const int orig_val = (int)ep_tab.m_ISE_to_val[orig_ise];
					uint8_t best_ise = orig_ise;

					// Don't-care LSB shift for CEM 1 (v0 ignores low 2 bits) and CEM 5/9/13 (all vals ignore bit 0)
					const uint32_t lsb_shift =
						((cem == astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS) && (vi == 0)) ? 2u :
						((cem == astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS) ||
						 (cem == astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET) ||
						 (cem == astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET)) ? 1u : 0u;
					const int orig_eff = orig_val >> lsb_shift;

					for (int dir = -1; dir <= 1; dir += 2)
					{
						int nr = cur_rank + dir;
						while ((nr >= 0) && (nr < num_levels) && (lsb_shift > 0))
						{
							const int tv = (int)ep_tab.m_ISE_to_val[ep_tab.m_rank_to_ISE[nr]];
							if ((tv >> lsb_shift) != orig_eff)
								break;
							nr += dir;
						}
						if ((nr < 0) || (nr >= num_levels))
							continue;

						const uint8_t trial_ise = ep_tab.m_rank_to_ISE[nr];
						log_blk.m_endpoints[ofs + vi] = trial_ise;

						if ((!allow_bc) && astc_helpers::used_blue_contraction(cem, log_blk.m_endpoints + ofs, log_blk.m_endpoint_ise_range))
							continue;

						uint8_t deq[8];
						for (uint32_t j = 0; j < nvals; j++)
							deq[j] = ep_tab.m_ISE_to_val[log_blk.m_endpoints[ofs + j]];
						int ep8[4][2], ep16[4][2];
						astc_helpers::decode_endpoint(cem, ep8, deq);
						for (uint32_t c = 0; c < 4; c++)
						{
							ep16[c][0] = dec.m_is_srgb ? ((ep8[c][0] << 8) | 0x80) : ((ep8[c][0] << 8) | ep8[c][0]);
							ep16[c][1] = dec.m_is_srgb ? ((ep8[c][1] << 8) | 0x80) : ((ep8[c][1] << 8) | ep8[c][1]);
						}

						const uint64_t err = eval_subset_err(p, ep16);
						if (err < best_sub_err)
						{
							best_sub_err = err;
							best_ise = trial_ise;
							pass_changed = true;
							any_changed = true;
						}
					}

					log_blk.m_endpoints[ofs + vi] = best_ise;
				}
				ofs += nvals;
			}

			if (pass_changed)
				dec.update_endpoints();
			else
				break;
		}

		if (any_changed)
			cur_wsse = dec.eval_block_wsse(pSrc_pixels, cw);
		return any_changed;
	}

	//----------------------------------------------------------------------------------------------------
	// Effort Configuration Table (Effort 0..10)
	//----------------------------------------------------------------------------------------------------

	struct effort_config
	{
		uint32_t m_sp_max_candidates;      // 1-subset shortlisted configs to encode
		uint32_t m_sp_polish_top_k;        // top 1-subset candidates to run full-res alt-refit + polish on
		uint32_t m_ls_iters_grid;          // LS endpoint/weight iterations in grid space
		uint32_t m_alt_refine_passes;      // full-res alternating upsampled endpoint refit + GD/QCD passes
		bool m_use_qcd;
		uint32_t m_qcd_sweeps;
		bool m_use_weight_polish;
		uint32_t m_weight_polish_passes;
		int m_weight_polish_radius;
		bool m_use_base_ofs;               // try CEM 1/5/9/13 upgrades
		bool m_use_endpoint_polish;        // discrete +-1 endpoint polish on final winner
		uint32_t m_endpoint_polish_passes;

		// Multi-partition settings
		uint32_t m_max_subsets;            // 1..4
		uint32_t m_p2_pca_thresholds;      // 1..9 cutpoints along 1st PCA axis
		uint32_t m_p2_stage1_top;          // top bitmask patterns before Stage-2 line-fit rerank
		uint32_t m_p2_stage2_top;          // top patterns to actually encode
		uint32_t m_p2_configs_per_pat;     // grid+CEM configs encoded per 2-subset pattern
		bool m_p2_dual_plane;

		uint32_t m_p3_kmeans_restarts;     // 1..3
		uint32_t m_p3_stage1_top;
		uint32_t m_p3_stage2_top;
		uint32_t m_p3_configs_per_pat;
		bool m_p3_dual_plane;

		uint32_t m_p4_stage1_top;
		uint32_t m_p4_stage2_top;
		uint32_t m_p4_configs_per_pat;

		bool m_try_mixed_cems;
		float m_subset_skip_mse_thresh;    // skip higher partition counts if weighted MSE per pixel < thresh

		// Optional angular-sum weight alignment budget (unused when params.m_angular_align_mode == cAngularAlignDisabled)
		uint32_t m_ang_max_w_ise;          // max weight ISE range to run alignment on
		uint32_t m_ang_num_spans;          // max trial spans per plane (0 = off)
		uint32_t m_ang_decode_top_k;       // shortlisted proposals evaluated via full endpoint re-encode + decoded WSSE
		uint32_t m_ang_refine_passes;      // refine_block_fullres passes per decoded trial
		uint32_t m_ang_shortlist_k;        // high-effort shortlist candidates aligned in Stage A / MP pool
		bool m_ang_allow_multi_part;
		bool m_ang_allow_dual_plane;
	};

	static const effort_config g_effort_configs[MAX_EFFORT + 1] =
	{
		// 0: ultra-fast (1-subset + 1 high-error 2-subset fallback on sharp edges/RGBA cutouts, no polish)
		{  3, 0, 1, 0, false, 0, false, 0, 1, false, false, 0,   2,  1,  4,  1, 1, false,  0,  0,  0, 0, false,   0,  0, 0,  false, 16.0f,  astc_helpers::BISE_2_LEVELS,  0, 0, 0, 0, false, false },
		// 1: very fast (1-subset + minimal 2-subset + mixed CEMs)
		{  5, 1, 2, 0, false, 0, true,  1, 1, false, false, 0,   2,  1,  8,  2, 1, false,  0,  0,  0, 0, false,   0,  0, 0,  true,  4.0f,   astc_helpers::BISE_6_LEVELS,  4, 1, 1, 0, false, false },
		// 2: fast (1-subset + fast 2-subset + base+ofs; p2 DP deferred to e4 for high ROI)
		{  7, 1, 2, 1, false, 0, true,  1, 1, true,  false, 0,   2,  3, 12,  3, 1, false,  0,  0,  0, 0, false,   0,  0, 0,  true,  2.0f,   astc_helpers::BISE_6_LEVELS,  4, 1, 1, 0, false, false },
		// 3: fast-medium (1-3 subsets + mixed CEMs + gated DP angular align; p2 DP deferred to e4)
		{ 10, 2, 2, 1, false, 0, true,  1, 1, true,  false, 0,   3,  3, 16,  4, 2, false,  1, 12,  2, 1, false,   0,  0, 0,  true,  1.0f,   astc_helpers::BISE_8_LEVELS,  5, 2, 1, 0, false, true  },
		// 4: medium-low (1-3 subsets + 2-subset dual-plane + QCD + DP angular align)
		{ 14, 2, 2, 1, true,  2, true,  1, 1, true,  false, 0,   3,  5, 24,  5, 2, true,   1, 16,  3, 1, false,   0,  0, 0,  true,  0.5f,   astc_helpers::BISE_8_LEVELS,  6, 2, 1, 0, true,  true  },
		// 5: medium (default — unlocks 4-subset + wider 2/3-subset search + QCD)
		{ 18, 3, 2, 2, true,  3, true,  1, 1, true,  false, 0,   4,  5, 48,  6, 2, true,   3, 28,  4, 2, false,  16,  2, 1,  true,  0.2f,   astc_helpers::BISE_10_LEVELS, 7, 2, 1, 0, true,  true  },
		// 6: medium-high (adds 1-pass endpoint polish on winning block)
		{ 24, 4, 2, 2, true,  3, true,  2, 1, true,  true,  1,   4,  7, 80,  8, 4, true,   3, 48,  5, 3, false,  32,  3, 2,  true,  0.05f,  astc_helpers::BISE_12_LEVELS, 8, 2, 1, 0, true,  true  },
		// 7: thorough (unlocks 3-subset dual-plane + deeper search)
		{ 32, 5, 3, 2, true,  4, true,  2, 1, true,  true,  1,   4,  7, 96, 12, 4, true,   4, 64,  8, 3, true,   48,  4, 3,  true,  0.02f,  astc_helpers::BISE_12_LEVELS, 9, 3, 2, 0, true,  true  },
		// 8: very thorough
		{ 44, 6, 3, 3, true,  4, true,  2, 1, true,  true,  2,   4,  9, 128, 16, 5, true,  4, 88, 12, 4, true,   64,  6, 3,  true,  0.0f,   astc_helpers::BISE_16_LEVELS, 10, 3, 2, 2, true, true  },
		// 9: ultra thorough
		{ 60, 8, 3, 3, true,  5, true,  3, 2, true,  true,  2,   4,  9, 160, 24, 7, true,  4, 128, 16, 5, true,  96, 10, 4,  true,  0.0f,   astc_helpers::BISE_20_LEVELS, 11, 3, 2, 3, true, true  },
		// 10: exhaustive
		{ 80, 10, 3, 4, true, 5, true,  3, 2, true,  true,  3,   4,  9, 256, 36, 9, true,  4, 192, 24, 6, true, 128, 16, 5,  true,  0.0f,   astc_helpers::BISE_32_LEVELS, 12, 4, 2, 4, true, true  }
	};

	//----------------------------------------------------------------------------------------------------
	// Per-Block Context & Analysis (DCT Parseval table, weighted stats, single-subset PCA metrics)
	//----------------------------------------------------------------------------------------------------

	struct block_context
	{
		const encode_params* m_pParams = nullptr;
		const block_size_tables* m_pBs = nullptr;
		const simd::dispatch_table* m_pSimd = &simd::s_dispatch_scalar;
		effort_config m_ecfg;

		uint32_t m_bw = 0, m_bh = 0, m_num_pixels = 0;
		bool m_is_srgb = true;

		uint32_t m_cw[4];
		float m_cw_f[4];
		float m_cw_sqrt[4];
		float m_cw_sum_rgb = 3.0f;
		float m_cw_sum_rgba = 4.0f;

		// Strictly deterministic per-block work-unit hang guard (counts candidate encodes, not wall-clock time)
		uint32_t m_work_units = 0;
		uint32_t m_max_work_units = 0;
		bool m_has_work_cap = false;
		bool work_budget_exceeded() const { return m_has_work_cap && (m_work_units >= m_max_work_units); }

		const color_rgba* m_pSrc_pixels = nullptr;
		float m_ch[4][MAX_BLOCK_PIXELS_PAD];    // SOA float pixels in [0, 255] (zero-padded tail)
		uint8_t m_src_u8[4][MAX_BLOCK_PIXELS_PAD]; // SOA uint8 pixels populated by analyze_block() (zero-padded tail)
		bool m_has_src_u8 = false;
		inline const uint8_t (*src_u8() const)[MAX_BLOCK_PIXELS_PAD] { return m_has_src_u8 ? m_src_u8 : nullptr; }

		bool m_is_luma_only = false;
		bool m_has_alpha = false;
		bool m_enable_dual_plane = false;
		bool m_use_centiles = false;
		uint32_t m_centile_prof = 0;
		uint32_t m_centile_sp_prof = 0;
		bool m_allow_mixed_cems = true;
		bool m_allow_mp_dual_plane = true;
		bool m_allow_suboptimal_cem = true;
		uint32_t m_max_partitions = 4;
		uint32_t m_allowed_cem_mask = 0xFFFFFFFFu;

		float m_chan_min[4];
		float m_chan_max[4];
		float m_chan_mean[4];
		float m_chan_var[4];       // variance per channel (unscaled by cw)
		float m_total_wvar = 0.0f; // total weighted SSE from constant mean
		float m_a_255_wsse = 0.0f; // weighted SSE from alpha == 255
		float m_sp_direct_slam = 1e30f; // single-plane direct CEM slam-to-line WSSE (NEVER dual-plane!)

		// Exact bilinear downsample WSSE [gh - 2][gw - 2]
		float m_downsample_wsse[11][11];

		// Single-subset PCA metrics for CEM families:
		// 0: Lum (0/1), 1: LA (4/5), 2: RGB Base+Scale (6), 3: RGB Direct (8/9), 4: RGB BS+2A (10), 5: RGBA Direct (12/13)
		float m_sp_slam_wsse[6];
		float m_sp_span_wsq[6];  // sum_c cw[c] * span[c]^2
		float m_sp_w_qerr_wsse[6][4]; // Measured low-level weight quant WSSE for w_ise = 0, 1, 2, 3 (2, 3, 4, 5 levels)
		bool m_sp_has_w_qerr[6];
		float m_dp_slam_wsse[6][4];
		float m_dp_span_wsq0[6][4];
		float m_dp_span_wsq1[6][4];
		float m_sp_p6_rgb_slam = 0.0f; // Exact RGB-only Base+Scale slam (airtight lower bound for CEM 10)

		// Shared full-res 4x4 covariance & cached Stage-A initial (lo, hi, slam) endpoints (E2)
		shared_cov4 m_fullres_sc;
		uint32_t m_fullres_pca_mask = 0;
		float m_fullres_pca_lo[12][4];
		float m_fullres_pca_hi[12][4];
		float m_fullres_pca_slam[12];

		// Exact integer block totals for 1-pass Stage-2 complement partition scoring (B5 / E5)
		uint32_t m_int_m1[4];
		uint32_t m_int_m2[4][4];

		// Primary 3D/4D PCA axis (for 2-subset partition seeding; m_axis2 is computed lazily in Stage B/C for eff >= 2)
		pca_fit_result m_block_pca;
		bool m_block_pca_has_eig2 = false;
		bool m_has_downsample_wsse = false;

		// Best block found so far (plus preserved unaligned finalist for strict post-Stage-E monotonicity)
		astc_helpers::log_astc_block m_best_log;
		astc_helpers::log_astc_block m_best_unaligned_log;
		double m_best_wsse = 1e30;
		double m_best_unaligned_wsse = 1e30;
		bool m_has_best = false;
		bool m_has_best_unaligned = false;
		bool m_best_angular_accepted = false;
		bool m_any_angular_align_tried = false;
		uint32_t m_angular_align_tried_wise_mask = 0;

		// Optional bounded top-K candidate collector (inactive with zero overhead when m_cand_cap == 0)
		struct raw_candidate
		{
			astc_helpers::log_astc_block m_log;
			double m_wsse = 0.0;
			uint64_t m_key = 0;
			uint32_t m_seq = 0;
		};
		uint32_t m_cand_cap = 0;
		candidate_dedup_mode m_cand_dedup = cCandDedupMode;
		uint32_t m_cand_count = 0;
		uint32_t m_cand_worst_idx = 0;
		uint32_t m_cand_seq = 0;
		double m_cand_worst_wsse = 0.0;
		raw_candidate m_cands[MAX_BLOCK_CANDIDATES];

		static uint64_t compute_candidate_mode_key(const astc_helpers::log_astc_block& blk)
		{
			if (blk.m_solid_color_flag_ldr)
				return 1ULL;
			uint64_t k = 0ULL;
			const uint32_t np = minimum<uint32_t>((uint32_t)blk.m_num_partitions, astc_helpers::MAX_PARTITIONS);
			k |= ((uint64_t)(np & 7u)) << 1;
			k |= ((uint64_t)(blk.m_dual_plane ? 1u : 0u)) << 4;
			k |= ((uint64_t)(blk.m_dual_plane ? (blk.m_color_component_selector & 3u) : 0u)) << 5;
			k |= ((uint64_t)(blk.m_grid_width & 15u)) << 7;
			k |= ((uint64_t)(blk.m_grid_height & 15u)) << 11;
			k |= ((uint64_t)(blk.m_weight_ise_range & 15u)) << 15;
			k |= ((uint64_t)(blk.m_uses_suboptimal_cem_encoding ? 1u : 0u)) << 19;
			for (uint32_t p = 0; p < np; p++)
				k |= ((uint64_t)(blk.m_color_endpoint_modes[p] & 15u)) << (20u + p * 4u);
			return k;
		}

		static uint32_t get_active_endpoint_val_count(const astc_helpers::log_astc_block& blk)
		{
			const uint32_t np = minimum<uint32_t>((uint32_t)blk.m_num_partitions, astc_helpers::MAX_PARTITIONS);
			uint32_t total = 0;
			for (uint32_t p = 0; p < np; p++)
				total += (((uint32_t)blk.m_color_endpoint_modes[p] >> 2) + 1u) * 2u;
			return minimum<uint32_t>(total, astc_helpers::MAX_ENDPOINT_VALS);
		}

		static uint64_t compute_candidate_exact_hash(const astc_helpers::log_astc_block& blk)
		{
			uint64_t h = 14695981039346656037ULL;
			auto mix_u8 = [&](uint8_t v) { h ^= (uint64_t)v; h *= 1099511628211ULL; };
			if (blk.m_solid_color_flag_ldr)
			{
				mix_u8(1u);
				for (uint32_t c = 0; c < 4u; c++)
				{
					mix_u8((uint8_t)(blk.m_solid_color[c] & 0xFFu));
					mix_u8((uint8_t)(blk.m_solid_color[c] >> 8));
				}
				return h;
			}
			mix_u8(0u);
			mix_u8(blk.m_grid_width);
			mix_u8(blk.m_grid_height);
			mix_u8(blk.m_dual_plane ? 1u : 0u);
			mix_u8(blk.m_dual_plane ? blk.m_color_component_selector : 0u);
			mix_u8(blk.m_num_partitions);
			mix_u8(blk.m_weight_ise_range);
			mix_u8(blk.m_endpoint_ise_range);
			mix_u8(blk.m_uses_suboptimal_cem_encoding ? 1u : 0u);
			if (blk.m_num_partitions > 1u)
			{
				mix_u8((uint8_t)(blk.m_partition_id & 0xFFu));
				mix_u8((uint8_t)(blk.m_partition_id >> 8));
			}
			const uint32_t np = minimum<uint32_t>((uint32_t)blk.m_num_partitions, astc_helpers::MAX_PARTITIONS);
			for (uint32_t p = 0; p < np; p++)
				mix_u8(blk.m_color_endpoint_modes[p]);
			const uint32_t nw = minimum<uint32_t>(
				(uint32_t)blk.m_grid_width * (uint32_t)blk.m_grid_height * (blk.m_dual_plane ? 2u : 1u),
				astc_helpers::MAX_GRID_WEIGHTS);
			for (uint32_t i = 0; i < nw; i++)
				mix_u8(blk.m_weights[i]);
			const uint32_t ne = get_active_endpoint_val_count(blk);
			for (uint32_t i = 0; i < ne; i++)
				mix_u8(blk.m_endpoints[i]);
			return h;
		}

		static bool log_blocks_canonical_equal(const astc_helpers::log_astc_block& a, const astc_helpers::log_astc_block& b)
		{
			if (a.m_solid_color_flag_ldr != b.m_solid_color_flag_ldr)
				return false;
			if (a.m_solid_color_flag_ldr)
				return memcmp(a.m_solid_color, b.m_solid_color, sizeof(a.m_solid_color)) == 0;
			if ((a.m_grid_width != b.m_grid_width) || (a.m_grid_height != b.m_grid_height) ||
				(a.m_dual_plane != b.m_dual_plane) || (a.m_num_partitions != b.m_num_partitions) ||
				(a.m_weight_ise_range != b.m_weight_ise_range) || (a.m_endpoint_ise_range != b.m_endpoint_ise_range) ||
				(a.m_uses_suboptimal_cem_encoding != b.m_uses_suboptimal_cem_encoding))
				return false;
			if (a.m_dual_plane && (a.m_color_component_selector != b.m_color_component_selector))
				return false;
			if ((a.m_num_partitions > 1u) && (a.m_partition_id != b.m_partition_id))
				return false;
			const uint32_t np = minimum<uint32_t>((uint32_t)a.m_num_partitions, astc_helpers::MAX_PARTITIONS);
			for (uint32_t p = 0; p < np; p++)
			{
				if (a.m_color_endpoint_modes[p] != b.m_color_endpoint_modes[p])
					return false;
			}
			const uint32_t nw = minimum<uint32_t>(
				(uint32_t)a.m_grid_width * (uint32_t)a.m_grid_height * (a.m_dual_plane ? 2u : 1u),
				astc_helpers::MAX_GRID_WEIGHTS);
			if (memcmp(a.m_weights, b.m_weights, nw) != 0)
				return false;
			const uint32_t ne = get_active_endpoint_val_count(a);
			if (memcmp(a.m_endpoints, b.m_endpoints, ne) != 0)
				return false;
			return true;
		}

		void recompute_cand_worst()
		{
			if (m_cand_count == 0u)
			{
				m_cand_worst_idx = 0u;
				m_cand_worst_wsse = 0.0;
				return;
			}
			uint32_t wi = 0u;
			double ww = m_cands[0].m_wsse;
			uint32_t ws = m_cands[0].m_seq;
			for (uint32_t i = 1u; i < m_cand_count; i++)
			{
				if ((m_cands[i].m_wsse > ww) || ((m_cands[i].m_wsse == ww) && (m_cands[i].m_seq > ws)))
				{
					wi = i;
					ww = m_cands[i].m_wsse;
					ws = m_cands[i].m_seq;
				}
			}
			m_cand_worst_idx = wi;
			m_cand_worst_wsse = ww;
		}

		void record_topk_candidate(const astc_helpers::log_astc_block& cand, double wsse)
		{
			if (m_cand_dedup == cCandDedupMode)
			{
				const uint64_t key = compute_candidate_mode_key(cand);
				for (uint32_t i = 0u; i < m_cand_count; i++)
				{
					if (m_cands[i].m_key == key)
					{
						if (wsse < m_cands[i].m_wsse)
						{
							m_cands[i].m_log = cand;
							m_cands[i].m_wsse = wsse;
							m_cands[i].m_seq = m_cand_seq++;
							recompute_cand_worst();
						}
						return;
					}
				}
				if (m_cand_count < m_cand_cap)
				{
					raw_candidate& dst = m_cands[m_cand_count++];
					dst.m_log = cand;
					dst.m_wsse = wsse;
					dst.m_key = key;
					dst.m_seq = m_cand_seq++;
					recompute_cand_worst();
				}
				else if (wsse < m_cand_worst_wsse)
				{
					raw_candidate& dst = m_cands[m_cand_worst_idx];
					dst.m_log = cand;
					dst.m_wsse = wsse;
					dst.m_key = key;
					dst.m_seq = m_cand_seq++;
					recompute_cand_worst();
				}
			}
			else
			{
				if ((m_cand_count == m_cand_cap) && (wsse >= m_cand_worst_wsse))
					return;
				const uint64_t key = compute_candidate_exact_hash(cand);
				for (uint32_t i = 0u; i < m_cand_count; i++)
				{
					if ((m_cands[i].m_key == key) && log_blocks_canonical_equal(m_cands[i].m_log, cand))
					{
						if (wsse < m_cands[i].m_wsse)
						{
							m_cands[i].m_wsse = wsse;
							recompute_cand_worst();
						}
						return;
					}
				}
				if (m_cand_count < m_cand_cap)
				{
					raw_candidate& dst = m_cands[m_cand_count++];
					dst.m_log = cand;
					dst.m_wsse = wsse;
					dst.m_key = key;
					dst.m_seq = m_cand_seq++;
					recompute_cand_worst();
				}
				else if (wsse < m_cand_worst_wsse)
				{
					raw_candidate& dst = m_cands[m_cand_worst_idx];
					dst.m_log = cand;
					dst.m_wsse = wsse;
					dst.m_key = key;
					dst.m_seq = m_cand_seq++;
					recompute_cand_worst();
				}
			}
		}

		void reset_for_block()
		{
			m_pParams = nullptr;
			m_pBs = nullptr;
			m_pSimd = &simd::s_dispatch_scalar;
			m_bw = m_bh = m_num_pixels = 0;
			m_is_srgb = true;
			m_cw_sum_rgb = 3.0f;
			m_cw_sum_rgba = 4.0f;
			m_work_units = 0;
			m_max_work_units = 0;
			m_has_work_cap = false;
			m_pSrc_pixels = nullptr;
			m_has_src_u8 = false;
			m_is_luma_only = false;
			m_has_alpha = false;
			m_enable_dual_plane = false;
			m_use_centiles = false;
			m_centile_prof = 0;
			m_centile_sp_prof = 0;
			m_allow_mixed_cems = true;
			m_allow_mp_dual_plane = true;
			m_allow_suboptimal_cem = true;
			m_max_partitions = 4;
			m_allowed_cem_mask = 0xFFFFFFFFu;
			m_total_wvar = 0.0f;
			m_a_255_wsse = 0.0f;
			m_sp_direct_slam = 1e30f;
			m_sp_p6_rgb_slam = 0.0f;
			m_fullres_sc.clear();
			m_fullres_pca_mask = 0;
			m_block_pca_has_eig2 = false;
			m_has_downsample_wsse = false;
			m_best_wsse = 1e30;
			m_best_unaligned_wsse = 1e30;
			m_has_best = false;
			m_has_best_unaligned = false;
			m_best_angular_accepted = false;
			m_any_angular_align_tried = false;
			m_angular_align_tried_wise_mask = 0;
			m_cand_cap = 0;
			m_cand_dedup = cCandDedupMode;
			m_cand_count = 0;
			m_cand_worst_idx = 0;
			m_cand_seq = 0;
			m_cand_worst_wsse = 0.0;
		}

		void consider_candidate(const astc_helpers::log_astc_block& cand, double wsse, bool is_angular_accepted = false)
		{
			assert(std::isfinite(wsse) && (wsse >= 0.0));
			if ((!std::isfinite(wsse)) || (wsse < 0.0))
				return;
			if (m_cand_cap > 0u)
				record_topk_candidate(cand, wsse);
			if ((!is_angular_accepted) && ((!m_has_best_unaligned) || (wsse < m_best_unaligned_wsse)))
			{
				m_best_unaligned_log = cand;
				m_best_unaligned_wsse = wsse;
				m_has_best_unaligned = true;
			}
			if ((!m_has_best) || (wsse < m_best_wsse))
			{
				m_best_log = cand;
				m_best_wsse = wsse;
				m_has_best = true;
				m_best_angular_accepted = is_angular_accepted;
			}
		}

		// Mathematically airtight discrete branch-and-bound lower bound threshold (E3).
		// Any configuration whose global-min continuous slam-to-line WSSE S >= threshold has
		// decoded integer WSSE >= (max(0, sqrt(S) - R))^2 >= cutoff and CANNOT beat the current best
		// (note: pruning dead entries can free finite Stage-2/shortlist slots for other surviving candidates,
		// so outputs are not necessarily bit-identical to unpruned runs, though typically equal or better).
		// Base+Scale CEMs (CEM 6 / CEM 10) floor e0_c = (v_c * s) >> 8 off the origin ray by up to 255/256
		// per channel before weight interpolation (exact max |dec - ray|: 1.4611 SRGB8, 1.9611 LDR8),
		// so is_base_scale adds +1.0 to eps to remain 100% mathematically airtight across all 256*256*65 triples.
		inline double get_bnb_slam_prune_thresh(bool alpha_varies, bool is_base_scale = false) const
		{
			if (!m_has_best)
				return 1e30;
			double cutoff = m_has_best_unaligned ? maximum(m_best_wsse, m_best_unaligned_wsse) : m_best_wsse;
			if (m_cand_cap > 1u)
			{
				if (m_cand_count < m_cand_cap)
					return 1e30;
				cutoff = maximum(cutoff, m_cand_worst_wsse);
			}
			const double eps = (m_is_srgb ? 0.502 : 1.002) + (is_base_scale ? 1.0 : 0.0);
			const double cw_sum = (alpha_varies && m_has_alpha) ? (double)m_cw_sum_rgba : (double)m_cw_sum_rgb;
			const double R = eps * sqrt((double)m_num_pixels * cw_sum);
			const double s = sqrt(cutoff) + R;
			return s * s * 1.00001;
		}
	};

	// Exact ASTC 2D bilinear projection downsample WSSE: ||X_ac||_F^2 - ||P_U X_ac||_F^2
	// Uses fast separable Gram-trace (s_orth1d + packed s_proj1d) on separable grids (and all grids when fast_separable=true
	// for Stage-A mode ranking at e<=7), and precomputed float32 banded Cholesky L on non-separable rounded-infill grids when exact.
	static ASTCG_NOINLINE void compute_bilinear_downsample_wsse(const block_context& ctx, float out_ds[11][11], const uint16_t* pGrid_mask = nullptr, bool fast_separable = false)
	{
		const uint32_t bw = ctx.m_bw, bh = ctx.m_bh, n = ctx.m_num_pixels;
		if ((bw < 4u) || (bh < 4u) || (bw > MAX_BLOCK_DIM) || (bh > MAX_BLOCK_DIM) || (n != bw * bh))
		{
			memset(out_ds, 0, sizeof(float) * 11u * 11u);
			return;
		}
		const uint32_t nch = (ctx.m_has_alpha && (ctx.m_chan_var[3] > 0.0f)) ? 4u : 3u;
		const double inv_n_d = 1.0 / (double)n;
		const block_size_tables* pBs = ctx.m_pBs;
		if (!pBs)
		{
			const int bs_idx = astc_helpers::find_astc_block_size_index(bw, bh);
			if (bs_idx < 0)
			{
				memset(out_ds, 0, sizeof(float) * 11u * 11u);
				return;
			}
			pBs = &get_block_size_tables((uint32_t)bs_idx);
		}
		const block_size_tables& bs = *pBs;
		auto grid_active = [&](uint32_t gw, uint32_t gh) -> bool
		{
			return (!pGrid_mask) || ((pGrid_mask[gh - 2u] & (1u << (gw - 2u))) != 0u);
		};

		double total_ac_wsse = 0.0;
		double kept_wsse[11][11];
		memset(kept_wsse, 0, sizeof(kept_wsse));

		float xc_row[4][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
		for (uint32_t c = 0; c < nch; c++)
		{
			const float mean_c = ctx.m_chan_mean[c];
			const uint64_t sc = (uint64_t)ctx.m_int_m1[c];
			const uint64_t sse_num = (uint64_t)n * (uint64_t)ctx.m_int_m2[c][c] - sc * sc;
			total_ac_wsse += (double)ctx.m_cw_f[c] * ((double)sse_num * inv_n_d);

			const float* pSrc = ctx.m_ch[c];
			for (uint32_t y = 0; y < bh; y++)
			{
				const uint32_t row_ofs = y * bw;
				float* pRow = xc_row[c][y];
				for (uint32_t x = 0; x < bw; x++)
					pRow[x] = pSrc[row_ofs + x] - mean_c;
				for (uint32_t x = bw; x < MAX_BLOCK_DIM_PAD; x++)
					pRow[x] = 0.0f;
			}
		}

		// 1. Separable grids (or ALL active grids when fast_separable=true)
		uint16_t sep_gh_mask[11] = {};
		bool any_nonsep = false;
		for (uint32_t gh = 2; gh <= bh; gh++)
		{
			for (uint32_t gw = 2; gw <= bw; gw++)
			{
				if ((gw == bw) && (gh == bh))
					continue;
				if (!grid_active(gw, gh))
					continue;
				const grid_geom_table* pG = bs.get_geom(gw, gh);
				if ((!pG) || (!pG->m_valid) || (!pG->m_has_mode))
					continue;
				if (fast_separable || (!pG->m_nonsep_infill))
					sep_gh_mask[gw - 2] |= (uint16_t)(1u << (gh - 2u));
				else
					any_nonsep = true;
			}
		}

		const simd::dispatch_table* pSimd = ctx.m_pSimd ? ctx.m_pSimd : &simd::s_dispatch_scalar;
		pSimd->m_bilinear_ds_sep_sweep(bw, bh, nch, ctx.m_cw_f, xc_row, sep_gh_mask, s_orth1d, s_proj1d, kept_wsse);

		// 2. Non-separable rounded-2D-infill grids (only when !fast_separable): exact ||L^-1 U^T X_ac||_F^2 in float32
		if (any_nonsep)
		{
			float xc_aos[MAX_BLOCK_PIXELS][4];
			if (nch == 3u)
			{
				for (uint32_t y = 0; y < bh; y++)
				{
					const uint32_t row_ofs = y * bw;
					for (uint32_t x = 0; x < bw; x++)
					{
						const uint32_t ti = row_ofs + x;
						xc_aos[ti][0] = xc_row[0][y][x];
						xc_aos[ti][1] = xc_row[1][y][x];
						xc_aos[ti][2] = xc_row[2][y][x];
						xc_aos[ti][3] = 0.0f;
					}
				}
			}
			else
			{
				for (uint32_t y = 0; y < bh; y++)
				{
					const uint32_t row_ofs = y * bw;
					for (uint32_t x = 0; x < bw; x++)
					{
						const uint32_t ti = row_ofs + x;
						xc_aos[ti][0] = xc_row[0][y][x];
						xc_aos[ti][1] = xc_row[1][y][x];
						xc_aos[ti][2] = xc_row[2][y][x];
						xc_aos[ti][3] = xc_row[3][y][x];
					}
				}
			}

			for (uint32_t gh = 2; gh <= bh; gh++)
			{
				for (uint32_t gw = 2; gw <= bw; gw++)
				{
					if (!grid_active(gw, gh))
						continue;
					const grid_geom_table* pG = bs.get_geom(gw, gh);
					if ((!pG) || (!pG->m_valid) || (!pG->m_has_mode) || (!pG->m_nonsep_infill))
						continue;
					kept_wsse[gh - 2][gw - 2] = pSimd->m_bilinear_ds_nonsep_chol(
						gw * gh, pG->m_chol_bw, nch, ctx.m_cw_f, xc_aos,
						pG->m_inf_ofs, pG->m_inf_texel, pG->m_inf_wf, &bs.m_chol_pool[pG->m_chol_ofs]);
				}
			}
		}

		const double eps_lost = total_ac_wsse * 1e-5;
		for (uint32_t gh = 2; gh <= bh; gh++)
		{
			for (uint32_t gw = 2; gw <= bw; gw++)
			{
				const grid_geom_table* pG = bs.get_geom(gw, gh);
				if (((gw == bw) && (gh == bh)) || (!pG) || (!pG->m_valid) || (!pG->m_has_mode) || (!grid_active(gw, gh)))
				{
					out_ds[gh - 2][gw - 2] = 0.0f;
				}
				else
				{
					const double raw_lost = total_ac_wsse - kept_wsse[gh - 2][gw - 2];
					out_ds[gh - 2][gw - 2] = (raw_lost > eps_lost) ? (float)raw_lost : 0.0f;
				}
			}
		}
	}

	static void compute_sp_pca_metrics(block_context& ctx)
	{
		const uint32_t n = ctx.m_num_pixels;
		const float nf = (float)n;
		const bool has_alpha = ctx.m_has_alpha;
		const float total_wvar = ctx.m_total_wvar;

		for (uint32_t f = 0; f < 6; f++)
		{
			ctx.m_sp_slam_wsse[f] = 1e30f;
			ctx.m_sp_span_wsq[f] = 0.0f;
			ctx.m_sp_has_w_qerr[f] = false;
			ctx.m_sp_w_qerr_wsse[f][0] = ctx.m_sp_w_qerr_wsse[f][1] = ctx.m_sp_w_qerr_wsse[f][2] = ctx.m_sp_w_qerr_wsse[f][3] = 0.0f;
			for (uint32_t ccs = 0; ccs < 4; ccs++)
			{
				ctx.m_dp_slam_wsse[f][ccs] = 1e30f;
				ctx.m_dp_span_wsq0[f][ccs] = 0.0f;
				ctx.m_dp_span_wsq1[f][ccs] = 0.0f;
			}
		}
		ctx.m_a_255_wsse = 0.0f;
		ctx.m_sp_p6_rgb_slam = 0.0f;
		ctx.m_fullres_pca_mask = 0u;

		// O(1) exact shared 4x4 covariance directly from ctx.m_int_m1 / ctx.m_int_m2 already accumulated in analyze_block()!
		ctx.m_fullres_sc.build_from_int_moments(n, ctx.m_int_m1, ctx.m_int_m2, ctx.m_cw_sqrt);
		const shared_cov4& sc = ctx.m_fullres_sc;

		auto cache_pca_endpoints = [&](bool is_bs, uint32_t mask, const pca_fit_result& fit)
		{
			const int slot = get_pca_cache_slot(is_bs, mask);
			if (slot >= 0)
			{
				memcpy(ctx.m_fullres_pca_lo[slot], fit.m_lo, sizeof(float) * 4u);
				memcpy(ctx.m_fullres_pca_hi[slot], fit.m_hi, sizeof(float) * 4u);
				ctx.m_fullres_pca_slam[slot] = fit.m_slam_wsse;
				ctx.m_fullres_pca_mask |= (1u << (uint32_t)slot);
			}
		};

		// Measure empirical low-level weight quantization WSSE (w_ise = 0, 1, 2 -> 2, 3, 4 levels)
		// along a 1D color line segment (lo, hi) over active channels in chan_mask.
		// Only needed when at least one active Stage-A single-plane mode uses w_ise <= 2!
		const bool want_sp_w_qerr = (!ctx.m_use_centiles) ||
			ctx.m_pBs->m_centile_sp_has_low_wise[ctx.m_centile_sp_prof][ctx.m_pParams->m_effort];
		auto compute_sp_w_qerr = [&](uint32_t fam, const float lo[4], const float hi[4], uint32_t chan_mask)
		{
			if (!want_sp_w_qerr)
				return;
			float dir[4] = { 0, 0, 0, 0 };
			float dlen2 = 0.0f;
			for (uint32_t c = 0; c < 4; c++)
			{
				if (chan_mask & (1u << c))
				{
					dir[c] = hi[c] - lo[c];
					dlen2 += ctx.m_cw_f[c] * dir[c] * dir[c];
				}
			}
			if (dlen2 <= EPS_SMALL)
			{
				ctx.m_sp_w_qerr_wsse[fam][0] = ctx.m_sp_w_qerr_wsse[fam][1] = ctx.m_sp_w_qerr_wsse[fam][2] = ctx.m_sp_w_qerr_wsse[fam][3] = 0.0f;
				ctx.m_sp_has_w_qerr[fam] = true;
				return;
			}
			const float inv_d = 1.0f / dlen2;
			const float wd[4] = {
				(chan_mask & 1u) ? (ctx.m_cw_f[0] * dir[0] * inv_d) : 0.0f,
				(chan_mask & 2u) ? (ctx.m_cw_f[1] * dir[1] * inv_d) : 0.0f,
				(chan_mask & 4u) ? (ctx.m_cw_f[2] * dir[2] * inv_d) : 0.0f,
				(chan_mask & 8u) ? (ctx.m_cw_f[3] * dir[3] * inv_d) : 0.0f
			};
			const float base_dot = wd[0] * lo[0] + wd[1] * lo[1] + wd[2] * lo[2] + wd[3] * lo[3];
			float e2 = 0.0f, e3 = 0.0f, e4 = 0.0f, e5 = 0.0f;
			for (uint32_t i = 0; i < n; i++)
			{
				const float raw_t = wd[0] * ctx.m_ch[0][i] + wd[1] * ctx.m_ch[1][i] + wd[2] * ctx.m_ch[2][i] + wd[3] * ctx.m_ch[3][i] - base_dot;
				const float t = clampf(raw_t, 0.0f, 1.0f);
				const float d2 = t - ((t >= 0.5f) ? 1.0f : 0.0f);
				const float q3 = (float)(int)(t * 2.0f + 0.5f) * 0.5f;
				const float d3 = t - q3;
				const float q4 = (float)(int)(t * 3.0f + 0.5f) * (1.0f / 3.0f);
				const float d4 = t - q4;
				const float q5 = (float)(int)(t * 4.0f + 0.5f) * 0.25f;
				const float d5 = t - q5;
				e2 += d2 * d2;
				e3 += d3 * d3;
				e4 += d4 * d4;
				e5 += d5 * d5;
			}
			ctx.m_sp_w_qerr_wsse[fam][0] = e2 * dlen2;
			ctx.m_sp_w_qerr_wsse[fam][1] = e3 * dlen2;
			ctx.m_sp_w_qerr_wsse[fam][2] = e4 * dlen2;
			ctx.m_sp_w_qerr_wsse[fam][3] = e5 * dlen2;
			ctx.m_sp_has_w_qerr[fam] = true;
		};

		auto compute_sp_w_qerr_from_t = [&](uint32_t fam, const float t_vals[MAX_BLOCK_PIXELS], float span_wsq)
		{
			if (!want_sp_w_qerr)
				return;
			if (span_wsq <= EPS_SMALL)
			{
				ctx.m_sp_w_qerr_wsse[fam][0] = ctx.m_sp_w_qerr_wsse[fam][1] = ctx.m_sp_w_qerr_wsse[fam][2] = ctx.m_sp_w_qerr_wsse[fam][3] = 0.0f;
				ctx.m_sp_has_w_qerr[fam] = true;
				return;
			}
			float e2 = 0.0f, e3 = 0.0f, e4 = 0.0f, e5 = 0.0f;
			for (uint32_t i = 0; i < n; i++)
			{
				const float t = clampf(t_vals[i], 0.0f, 1.0f);
				const float d2 = t - ((t >= 0.5f) ? 1.0f : 0.0f);
				const float q3 = (float)(int)(t * 2.0f + 0.5f) * 0.5f;
				const float d3 = t - q3;
				const float q4 = (float)(int)(t * 3.0f + 0.5f) * (1.0f / 3.0f);
				const float d4 = t - q4;
				const float q5 = (float)(int)(t * 4.0f + 0.5f) * 0.25f;
				const float d5 = t - q5;
				e2 += d2 * d2;
				e3 += d3 * d3;
				e4 += d4 * d4;
				e5 += d5 * d5;
			}
			ctx.m_sp_w_qerr_wsse[fam][0] = e2 * span_wsq;
			ctx.m_sp_w_qerr_wsse[fam][1] = e3 * span_wsq;
			ctx.m_sp_w_qerr_wsse[fam][2] = e4 * span_wsq;
			ctx.m_sp_w_qerr_wsse[fam][3] = e5 * span_wsq;
			ctx.m_sp_has_w_qerr[fam] = true;
		};

		// Exact O(1) chroma_wsse and a_255_wsse directly from shared_cov4!
		const float inv_wrgb = 1.0f / ctx.m_cw_sum_rgb;
		double chroma_wsse_d = 0.0;
		double a_255_wsse_d = 0.0;
		if (sc.m_valid)
		{
			if (!ctx.m_is_luma_only)
			{
				const double alpha[3] = {
					(double)ctx.m_cw_f[0] / (double)ctx.m_cw_sum_rgb,
					(double)ctx.m_cw_f[1] / (double)ctx.m_cw_sum_rgb,
					(double)ctx.m_cw_f[2] / (double)ctx.m_cw_sum_rgb
				};
				double m_ll = 0.0, rgb_m2 = 0.0;
				for (uint32_t r = 0; r < 3u; r++)
				{
					rgb_m2 += (double)ctx.m_cw_f[r] * sc.m_M2_c[r][r];
					for (uint32_t c = 0; c < 3u; c++)
						m_ll += alpha[r] * alpha[c] * sc.m_M2_c[r][c];
				}
				const double mean_l = alpha[0] * sc.m_mean_d[0] + alpha[1] * sc.m_mean_d[1] + alpha[2] * sc.m_mean_d[2];
				double mean_chroma = 0.0;
				for (uint32_t c = 0; c < 3u; c++)
				{
					const double dm = sc.m_mean_d[c] - mean_l;
					mean_chroma += (double)ctx.m_cw_f[c] * dm * dm;
				}
				double c_var = rgb_m2 - (double)ctx.m_cw_sum_rgb * m_ll;
				if (c_var < 0.0) c_var = 0.0;
				chroma_wsse_d = c_var + (double)sc.m_count * mean_chroma;
			}

			if (has_alpha)
			{
				const double da = sc.m_mean_d[3] - 255.0;
				a_255_wsse_d = (double)ctx.m_cw_f[3] * (sc.m_M2_c[3][3] + (double)sc.m_count * da * da);
			}
		}
		const float chroma_wsse = (float)chroma_wsse_d;
		const float a_255_wsse = (float)a_255_wsse_d;
		const float a_span = ctx.m_chan_max[3] - ctx.m_chan_min[3];
		ctx.m_a_255_wsse = a_255_wsse;

		// Determine exact family eligibility matching run_single_subset_search() so dead families are skipped with 0.000 dB loss.
		const uint32_t allowed = ctx.m_allowed_cem_mask;
		const uint32_t lum_mask = (1u << astc_helpers::CEM_LDR_LUM_DIRECT) | (1u << astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS);
		const uint32_t la_mask = (1u << astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT) | (1u << astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS);
		const uint32_t rgb_mask = (1u << astc_helpers::CEM_LDR_RGB_BASE_SCALE) |
			(1u << astc_helpers::CEM_LDR_RGB_DIRECT) | (1u << astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET);
		const uint32_t rgba_mask = (1u << astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A) |
			(1u << astc_helpers::CEM_LDR_RGBA_DIRECT) | (1u << astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET);

		const bool pref_lum_ok = ctx.m_is_luma_only &&
			(((!has_alpha) && ((allowed & lum_mask) != 0u)) || (has_alpha && ((allowed & la_mask) != 0u)));
		const bool pref_rgb_ok = (!ctx.m_is_luma_only) && (!has_alpha) && ((allowed & rgb_mask) != 0u);
		const bool pref_rgba_ok = (!ctx.m_is_luma_only) && has_alpha && ((allowed & rgba_mask) != 0u);
		const bool restrictive_fallback = (!pref_lum_ok) && (!pref_rgb_ok) && (!pref_rgba_ok);

		const bool need_fam0 = restrictive_fallback ||
			(ctx.m_is_luma_only && ((!has_alpha) || (a_255_wsse < total_wvar * 0.25f))) ||
			((!ctx.m_is_luma_only) && (!has_alpha) && ((chroma_wsse + a_255_wsse) < total_wvar * 0.25f));
		const bool need_fam1 = has_alpha && (restrictive_fallback || ctx.m_is_luma_only || (chroma_wsse < total_wvar * 0.25f));
		const bool need_opaque_rgb_fams = (!has_alpha) || restrictive_fallback || (a_255_wsse < total_wvar * 0.25f);

		// Compute lum_min/lum_max only when Family 0 or Family 1 is actually eligible!
		float lum_min = 0.0f, lum_max = 0.0f, lum_span = 0.0f;
		if (need_fam0 || need_fam1)
		{
			lum_min = 255.0f;
			lum_max = 0.0f;
			const float l0 = ctx.m_cw_f[0] * inv_wrgb, l1 = ctx.m_cw_f[1] * inv_wrgb, l2 = ctx.m_cw_f[2] * inv_wrgb;
			for (uint32_t i = 0; i < n; i++)
			{
				const float l = ctx.m_ch[0][i] * l0 + ctx.m_ch[1][i] * l1 + ctx.m_ch[2][i] * l2;
				if (l < lum_min) lum_min = l;
				if (l > lum_max) lum_max = l;
			}
			lum_span = (lum_max >= lum_min) ? (lum_max - lum_min) : 0.0f;
		}

		// Family 0: Lum (CEM 0/1)
		ctx.m_sp_slam_wsse[0] = chroma_wsse + a_255_wsse;
		ctx.m_sp_span_wsq[0] = ctx.m_cw_sum_rgb * lum_span * lum_span;
		if (need_fam0)
		{
			const float lum_lo4[4] = { lum_min, lum_min, lum_min, 255.0f };
			const float lum_hi4[4] = { lum_max, lum_max, lum_max, 255.0f };
			compute_sp_w_qerr(0, lum_lo4, lum_hi4, 0x7u);
		}

		// Family 1: Lum+Alpha (CEM 4/5)
		if (need_fam1)
		{
			float la_l_lo, la_l_hi, la_a_lo, la_a_hi, la_slam;
			fit_la_pca_from_shared_cov(sc, ctx.m_ch, n, nullptr, ctx.m_cw_f, ctx.m_cw_sqrt, ctx.m_cw_sum_rgb,
				la_l_lo, la_l_hi, la_a_lo, la_a_hi, la_slam);
			ctx.m_sp_slam_wsse[1] = chroma_wsse + la_slam;
			const float l_sp = la_l_hi - la_l_lo;
			const float a_sp = la_a_hi - la_a_lo;
			ctx.m_sp_span_wsq[1] = ctx.m_cw_sum_rgb * l_sp * l_sp + ctx.m_cw_f[3] * a_sp * a_sp;
			const float la_lo4[4] = { la_l_lo, la_l_lo, la_l_lo, la_a_lo };
			const float la_hi4[4] = { la_l_hi, la_l_hi, la_l_hi, la_a_hi };
			compute_sp_w_qerr(1, la_lo4, la_hi4, 0xFu);

			// Dual-plane LA (ccs = 3): L on plane 0, A on plane 1 -> zero ortho error beyond chroma!
			ctx.m_dp_slam_wsse[1][3] = chroma_wsse;
			ctx.m_dp_span_wsq0[1][3] = ctx.m_cw_sum_rgb * lum_span * lum_span;
			ctx.m_dp_span_wsq1[1][3] = ctx.m_cw_f[3] * a_span * a_span;
		}
		else if (has_alpha)
		{
			// Exact lower bound when skipped (chroma_wsse >= total_wvar * 0.25f) so run_single_subset_search sees >= 0.25*wvar
			ctx.m_sp_slam_wsse[1] = chroma_wsse;
		}

		// Exact O(1) RGB dual-plane (ccs in {0, 1, 2}) metrics for LUM (CEM 0/1) & LUM_ALPHA (CEM 4/5) in standalone ASTC.
		// XUASTC trial-mode table only includes ccs=3 for CEM 4 and no dual-plane for CEM 0, so keep gated off for XUASTC.
		if ((!ctx.m_pParams->m_xuastc_ldr_subset_only) && (!ctx.m_is_luma_only) &&
			ctx.m_enable_dual_plane && ctx.m_pParams->m_allow_rgb_dual_plane && sc.m_valid)
		{
			const float rgb_min_all = minimum(ctx.m_chan_min[0], minimum(ctx.m_chan_min[1], ctx.m_chan_min[2]));
			const float rgb_max_all = maximum(ctx.m_chan_max[0], maximum(ctx.m_chan_max[1], ctx.m_chan_max[2]));
			const float rgb_all_span = maximum(0.0f, rgb_max_all - rgb_min_all);
			const float rgb_all_span_sq = rgb_all_span * rgb_all_span;
			const double w3 = (double)ctx.m_cw_f[3];
			for (uint32_t ccs = 0; ccs < 3u; ccs++)
			{
				const uint32_t ca = (ccs == 0u) ? 1u : 0u;
				const uint32_t cb = (ccs == 2u) ? 1u : 2u;
				const double wa = (double)ctx.m_cw_f[ca];
				const double wb = (double)ctx.m_cw_f[cb];
				const double wab = wa + wb;
				const double wc = (double)ctx.m_cw_f[ccs];
				const double dm_ab = sc.m_mean_d[ca] - sc.m_mean_d[cb];
				double diff2_sum = (sc.m_M2_c[ca][ca] + sc.m_M2_c[cb][cb] - 2.0 * sc.m_M2_c[ca][cb]) +
					(double)sc.m_count * dm_ab * dm_ab;
				if (diff2_sum < 0.0) diff2_sum = 0.0;
				const double pair_wsse = (wab > 0.0) ? ((wa * wb / wab) * diff2_sum) : 0.0;

				ctx.m_dp_slam_wsse[0][ccs] = (float)pair_wsse + a_255_wsse;
				ctx.m_dp_span_wsq0[0][ccs] = (float)wab * rgb_all_span_sq;
				ctx.m_dp_span_wsq1[0][ccs] = (float)wc * rgb_all_span_sq;

				if (has_alpha)
				{
					double la_ab_slam = 0.0;
					if ((wab > 0.0) && (w3 > 0.0))
					{
						const double aa = wa / wab;
						const double ab = wb / wab;
						double cov_ll = wab * (aa * aa * sc.m_M2_c[ca][ca] + 2.0 * aa * ab * sc.m_M2_c[ca][cb] + ab * ab * sc.m_M2_c[cb][cb]);
						if (cov_ll < 0.0) cov_ll = 0.0;
						const double cov_aa = maximum(0.0, w3 * sc.m_M2_c[3][3]);
						const double cov_la = sqrt(wab * w3) * (aa * sc.m_M2_c[ca][3] + ab * sc.m_M2_c[cb][3]);
						const double tr = cov_ll + cov_aa;
						const double diff = cov_ll - cov_aa;
						const double disc = sqrt(diff * diff + 4.0 * cov_la * cov_la);
						la_ab_slam = 0.5 * (tr - disc);
						if (la_ab_slam < 0.0) la_ab_slam = 0.0;
					}
					ctx.m_dp_slam_wsse[1][ccs] = (float)(pair_wsse + la_ab_slam);
					ctx.m_dp_span_wsq0[1][ccs] = (float)wab * rgb_all_span_sq + ctx.m_cw_f[3] * a_span * a_span;
					ctx.m_dp_span_wsq1[1][ccs] = (float)wc * rgb_all_span_sq;
				}
			}
		}

		// Exact early exit for pure grayscale blocks when Lum/LA CEMs are enabled (skips Families 2..5 & all RGB/RGBA DP PCAs!)
		if (pref_lum_ok)
		{
			if (!has_alpha)
			{
				memset(&ctx.m_block_pca, 0, sizeof(ctx.m_block_pca));
				const float inv_s = 1.0f / safe_sqrtf(ctx.m_cw_sum_rgb);
				for (uint32_t c = 0; c < 3u; c++)
				{
					ctx.m_block_pca.m_mean[c] = ctx.m_chan_mean[c];
					ctx.m_block_pca.m_axis[c] = inv_s;
					ctx.m_block_pca.m_lo[c] = ctx.m_chan_min[c];
					ctx.m_block_pca.m_hi[c] = ctx.m_chan_max[c];
					ctx.m_block_pca.m_span[c] = ctx.m_chan_max[c] - ctx.m_chan_min[c];
				}
				ctx.m_block_pca.m_mean[3] = ctx.m_chan_mean[3];
				ctx.m_block_pca.m_lo[3] = ctx.m_block_pca.m_hi[3] = 255.0f;
				ctx.m_block_pca_has_eig2 = true; // 1D luminance has identically zero secondary eigenvector
			}
			else
			{
				fit_pca_from_shared_cov(sc, ctx.m_ch, n, nullptr, ctx.m_cw_sqrt, 0xFu, false, ctx.m_block_pca, false, ctx.m_pSimd);
			}
			return;
		}

		// Smart effort-aware pruning flags (STRICTLY effort <= 7 with default CEM mask; e=8..10 stays 100% unpruned!)
		const uint32_t eff = ctx.m_pParams->m_effort;
		const bool smart_prune = (eff <= 7u) && (ctx.m_pParams->m_allowed_cem_mask == 0xFFFFFFFFu);

		// Compute Direct single-plane PCA (Family 3 for RGB / Family 5 for RGBA) FIRST so smart DP/BS gates have sp_dir_slam!
		// Secondary eigenvector (m_axis2) is deferred lazily to Stage B/C (only read when eff >= 2 and multi-subset runs).
		pca_fit_result p8;
		memset(&p8, 0, sizeof(p8));
		if (need_opaque_rgb_fams)
		{
			fit_pca_from_shared_cov(sc, ctx.m_ch, n, nullptr, ctx.m_cw_sqrt, 0x7u, false, p8, false, ctx.m_pSimd);
			cache_pca_endpoints(false, 0x7u, p8);
			ctx.m_sp_slam_wsse[3] = p8.m_slam_wsse + a_255_wsse;
			ctx.m_sp_span_wsq[3] = ctx.m_cw_f[0] * p8.m_span[0] * p8.m_span[0] +
				ctx.m_cw_f[1] * p8.m_span[1] * p8.m_span[1] +
				ctx.m_cw_f[2] * p8.m_span[2] * p8.m_span[2];
			compute_sp_w_qerr(3, p8.m_lo, p8.m_hi, 0x7u);
			if (!has_alpha)
				ctx.m_block_pca = p8;
		}

		const bool const_alpha = has_alpha && (a_span == 0.0f);
		pca_fit_result p12;
		memset(&p12, 0, sizeof(p12));
		if (has_alpha)
		{
			if (const_alpha)
			{
				if (need_opaque_rgb_fams)
					p12 = p8;
				else
					fit_pca_from_shared_cov(sc, ctx.m_ch, n, nullptr, ctx.m_cw_sqrt, 0x7u, false, p12, false, ctx.m_pSimd);
				p12.m_mean[3] = ctx.m_chan_mean[3];
				p12.m_lo[3] = ctx.m_chan_mean[3];
				p12.m_hi[3] = ctx.m_chan_mean[3];
				p12.m_span[3] = 0.0f;
				p12.m_axis[3] = 0.0f;
				cache_pca_endpoints(false, 0xFu, p12);
				ctx.m_sp_slam_wsse[5] = p12.m_slam_wsse;
				ctx.m_sp_span_wsq[5] = ctx.m_cw_f[0] * p12.m_span[0] * p12.m_span[0] +
					ctx.m_cw_f[1] * p12.m_span[1] * p12.m_span[1] +
					ctx.m_cw_f[2] * p12.m_span[2] * p12.m_span[2];
				if (need_opaque_rgb_fams && ctx.m_sp_has_w_qerr[3])
				{
					memcpy(ctx.m_sp_w_qerr_wsse[5], ctx.m_sp_w_qerr_wsse[3], sizeof(ctx.m_sp_w_qerr_wsse[3]));
					ctx.m_sp_has_w_qerr[5] = true;
				}
				else
				{
					compute_sp_w_qerr(5, p12.m_lo, p12.m_hi, 0x7u);
				}
			}
			else
			{
				fit_pca_from_shared_cov(sc, ctx.m_ch, n, nullptr, ctx.m_cw_sqrt, 0xFu, false, p12, false, ctx.m_pSimd);
				cache_pca_endpoints(false, 0xFu, p12);
				ctx.m_sp_slam_wsse[5] = p12.m_slam_wsse;
				ctx.m_sp_span_wsq[5] = ctx.m_cw_f[0] * p12.m_span[0] * p12.m_span[0] +
					ctx.m_cw_f[1] * p12.m_span[1] * p12.m_span[1] +
					ctx.m_cw_f[2] * p12.m_span[2] * p12.m_span[2] +
					ctx.m_cw_f[3] * p12.m_span[3] * p12.m_span[3];
				compute_sp_w_qerr(5, p12.m_lo, p12.m_hi, 0xFu);
			}
			ctx.m_block_pca = p12;
		}

		const float sp_dir_slam = has_alpha ? p12.m_slam_wsse : p8.m_slam_wsse;
		const float cw_act = has_alpha ? ctx.m_cw_sum_rgba : ctx.m_cw_sum_rgb;

		// Family 2 (RGB Base+Scale = CEM 6) and Family 4 (RGB Base+Scale+2A = CEM 10)
		pca_fit_result p6;
		memset(&p6, 0, sizeof(p6));
		{
			fit_pca_from_shared_cov(sc, ctx.m_ch, n, nullptr, ctx.m_cw_sqrt, 0x7u, true, p6, false, ctx.m_pSimd);
			cache_pca_endpoints(true, 0x7u, p6);
			ctx.m_sp_p6_rgb_slam = p6.m_slam_wsse;
			ctx.m_sp_slam_wsse[2] = p6.m_slam_wsse + a_255_wsse;
			ctx.m_sp_span_wsq[2] = ctx.m_cw_f[0] * p6.m_span[0] * p6.m_span[0] +
				ctx.m_cw_f[1] * p6.m_span[1] * p6.m_span[1] +
				ctx.m_cw_f[2] * p6.m_span[2] * p6.m_span[2];

			const bool p6_off_origin = smart_prune && (p6.m_slam_wsse > sp_dir_slam * 2.0f + 4.0f * nf * ctx.m_cw_sum_rgb);
			if (need_opaque_rgb_fams && ((!smart_prune) || (eff >= 3u) || (!p6_off_origin)))
				compute_sp_w_qerr(2, p6.m_lo, p6.m_hi, 0x7u);

			if (const_alpha)
			{
				ctx.m_sp_slam_wsse[4] = p6.m_slam_wsse;
				ctx.m_sp_span_wsq[4] = ctx.m_sp_span_wsq[2];
				if (ctx.m_sp_has_w_qerr[2])
				{
					memcpy(ctx.m_sp_w_qerr_wsse[4], ctx.m_sp_w_qerr_wsse[2], sizeof(ctx.m_sp_w_qerr_wsse[2]));
					ctx.m_sp_has_w_qerr[4] = true;
				}
				else if ((!smart_prune) || (eff >= 3u) || (!p6_off_origin))
				{
					compute_sp_w_qerr(4, p6.m_lo, p6.m_hi, 0x7u);
				}
				ctx.m_dp_slam_wsse[4][3] = 1e30f;
				ctx.m_dp_span_wsq0[4][3] = 0.0f;
				ctx.m_dp_span_wsq1[4][3] = 0.0f;
			}
			else if (has_alpha)
			{
				// Single-plane CEM 10: test RGB-driven t AND (when RGB is nearly constant) alpha-driven t!
				const float dlen2 = ctx.m_sp_span_wsq[2];
				float best_c10_slam = 1e30f;
				float best_c10_span = ctx.m_sp_span_wsq[2];
				bool c10_used_rgb_t = false;
				bool c10_used_alpha_t = false;

				if (dlen2 > EPS_SMALL)
				{
					float t_rgb[MAX_BLOCK_PIXELS] = {};
					const float inv_d = 1.0f / dlen2;
					const float wd0 = ctx.m_cw_f[0] * p6.m_span[0] * inv_d;
					const float wd1 = ctx.m_cw_f[1] * p6.m_span[1] * inv_d;
					const float wd2 = ctx.m_cw_f[2] * p6.m_span[2] * inv_d;
					const float base_dot = wd0 * p6.m_lo[0] + wd1 * p6.m_lo[1] + wd2 * p6.m_lo[2];
					for (uint32_t i = 0; i < n; i++)
						t_rgb[i] = clampf(wd0 * ctx.m_ch[0][i] + wd1 * ctx.m_ch[1][i] + wd2 * ctx.m_ch[2][i] - base_dot, 0.0f, 1.0f);
					float a0 = 0.0f, a1 = 255.0f;
					solve_1d_ls_endpoints(ctx.m_ch[3], t_rgb, n, nullptr, a0, a1, ctx.m_pSimd);
					const float da_span = a1 - a0;
					float a_err = 0.0f;
					for (uint32_t i = 0; i < n; i++)
					{
						const float d = (a0 + da_span * t_rgb[i]) - ctx.m_ch[3][i];
						a_err += d * d;
					}
					best_c10_slam = p6.m_slam_wsse + ctx.m_cw_f[3] * a_err;
					best_c10_span = ctx.m_sp_span_wsq[2] + ctx.m_cw_f[3] * da_span * da_span;
					if ((!smart_prune) || (eff >= 3u) || (!p6_off_origin))
						compute_sp_w_qerr_from_t(4, t_rgb, best_c10_span);
					c10_used_rgb_t = true;
				}

				// Also check alpha-driven weights (handles solid-RGB / constant-color sprites with varying alpha!)
				if ((a_span > 0.5f) && ((dlen2 <= EPS_SMALL) || (ctx.m_cw_f[3] * ctx.m_chan_var[3] > (total_wvar / nf) * 0.4f)))
				{
					float rgb_sse_from_mean = 0.0f;
					for (uint32_t c = 0; c < 3; c++)
						rgb_sse_from_mean += ctx.m_cw_f[c] * ctx.m_chan_var[c] * nf;
					const float alt_slam = rgb_sse_from_mean;
					if (alt_slam < best_c10_slam)
					{
						best_c10_slam = alt_slam;
						best_c10_span = ctx.m_cw_f[3] * a_span * a_span;
						c10_used_rgb_t = false;
						c10_used_alpha_t = true;
					}
				}
				if (best_c10_slam >= 1e29f)
				{
					best_c10_slam = p6.m_slam_wsse;
					best_c10_span = ctx.m_sp_span_wsq[2];
				}
				ctx.m_sp_slam_wsse[4] = best_c10_slam;
				ctx.m_sp_span_wsq[4] = best_c10_span;
				if (c10_used_alpha_t)
				{
					float t_a[MAX_BLOCK_PIXELS];
					const float inv_a = 1.0f / a_span;
					for (uint32_t i = 0; i < n; i++)
						t_a[i] = clampf((ctx.m_ch[3][i] - ctx.m_chan_min[3]) * inv_a, 0.0f, 1.0f);
					compute_sp_w_qerr_from_t(4, t_a, best_c10_span);
				}
				else if (!c10_used_rgb_t)
				{
					if (ctx.m_sp_has_w_qerr[2])
					{
						memcpy(ctx.m_sp_w_qerr_wsse[4], ctx.m_sp_w_qerr_wsse[2], sizeof(ctx.m_sp_w_qerr_wsse[2]));
						ctx.m_sp_has_w_qerr[4] = true;
					}
					else if (!smart_prune)
					{
						compute_sp_w_qerr(4, p6.m_lo, p6.m_hi, 0x7u);
					}
				}

				// Dual-plane CEM 10 with ccs = 3: RGB BS on plane 0, A on plane 1! (O(1) free!)
				ctx.m_dp_slam_wsse[4][3] = p6.m_slam_wsse;
				ctx.m_dp_span_wsq0[4][3] = ctx.m_sp_span_wsq[2];
				ctx.m_dp_span_wsq1[4][3] = ctx.m_cw_f[3] * a_span * a_span;
			}
		}

		// Dual-plane PCA metrics (gated at e<=7 ONLY when single-plane direct slam is BOTH low-MSE AND genuinely 1D-collinear,
		// so smooth low-amplitude 2D normal/PBR maps never lose dual-plane!)
		bool do_dp = ctx.m_enable_dual_plane;
		if (do_dp && smart_prune)
		{
			const float dp_skip_mse = (eff == 0u) ? 2.0f : (eff == 1u) ? 0.90f : (eff == 2u) ? 0.45f : (eff == 3u) ? 0.25f : 0.15f;
			const float dp_skip_frac = (eff <= 2u) ? 0.05f : (eff == 3u) ? 0.03f : 0.02f;
			if ((sp_dir_slam <= dp_skip_mse * nf * cw_act) && (sp_dir_slam <= dp_skip_frac * total_wvar))
				do_dp = false;
		}
		const bool do_dp_bs = do_dp && ((!smart_prune) ||
			((!(has_alpha && (eff == 0u))) && (p6.m_slam_wsse <= sp_dir_slam * 2.0f + 4.0f * nf * ctx.m_cw_sum_rgb)));

		if (do_dp)
		{
			float dp6_rgb_slam[3] = { 1e30f, 1e30f, 1e30f };
			float dp6_a_res[3] = { 0.0f, 0.0f, 0.0f };

			if (ctx.m_pParams->m_allow_rgb_dual_plane && (need_opaque_rgb_fams || (has_alpha && do_dp_bs)))
			{
				for (uint32_t ccs = 0; ccs < 3; ccs++)
				{
					const uint32_t mask0 = 0x7u & ~(1u << ccs);
					const float sp1 = ctx.m_chan_max[ccs] - ctx.m_chan_min[ccs];

					if (need_opaque_rgb_fams)
					{
						pca_fit_result pdp;
						fit_pca_from_shared_cov(sc, ctx.m_ch, n, nullptr, ctx.m_cw_sqrt, mask0, false, pdp, false, ctx.m_pSimd);
						cache_pca_endpoints(false, mask0, pdp);
						ctx.m_dp_slam_wsse[3][ccs] = pdp.m_slam_wsse + a_255_wsse;
						float sw0 = 0.0f;
						for (uint32_t c = 0; c < 3; c++)
							if (c != ccs)
								sw0 += ctx.m_cw_f[c] * pdp.m_span[c] * pdp.m_span[c];
						ctx.m_dp_span_wsq0[3][ccs] = sw0;
						ctx.m_dp_span_wsq1[3][ccs] = ctx.m_cw_f[ccs] * sp1 * sp1;
					}

					if (do_dp_bs)
					{
						pca_fit_result pdp6;
						fit_pca_from_shared_cov(sc, ctx.m_ch, n, nullptr, ctx.m_cw_sqrt, mask0, true, pdp6, false, ctx.m_pSimd);
						cache_pca_endpoints(true, mask0, pdp6);
						dp6_rgb_slam[ccs] = pdp6.m_slam_wsse;
						ctx.m_dp_slam_wsse[2][ccs] = pdp6.m_slam_wsse + a_255_wsse;
						float sw0_6 = 0.0f;
						for (uint32_t c = 0; c < 3; c++)
							if (c != ccs)
								sw0_6 += ctx.m_cw_f[c] * pdp6.m_span[c] * pdp6.m_span[c];
						ctx.m_dp_span_wsq0[2][ccs] = sw0_6;
						ctx.m_dp_span_wsq1[2][ccs] = ctx.m_cw_f[ccs] * sp1 * sp1;

						if (has_alpha && (!const_alpha))
						{
							float a_err = 0.0f;
							if (sw0_6 > EPS_SMALL)
							{
								float t0_rgb[MAX_BLOCK_PIXELS];
								const float inv_d = 1.0f / sw0_6;
								const float wd0 = (ccs != 0u) ? (ctx.m_cw_f[0] * pdp6.m_span[0] * inv_d) : 0.0f;
								const float wd1 = (ccs != 1u) ? (ctx.m_cw_f[1] * pdp6.m_span[1] * inv_d) : 0.0f;
								const float wd2 = (ccs != 2u) ? (ctx.m_cw_f[2] * pdp6.m_span[2] * inv_d) : 0.0f;
								const float base_dot = wd0 * pdp6.m_lo[0] + wd1 * pdp6.m_lo[1] + wd2 * pdp6.m_lo[2];
								for (uint32_t i = 0; i < n; i++)
									t0_rgb[i] = clampf(wd0 * ctx.m_ch[0][i] + wd1 * ctx.m_ch[1][i] + wd2 * ctx.m_ch[2][i] - base_dot, 0.0f, 1.0f);
								float a0 = 0.0f, a1 = 255.0f;
								solve_1d_ls_endpoints(ctx.m_ch[3], t0_rgb, n, nullptr, a0, a1, ctx.m_pSimd);
								const float da_span = a1 - a0;
								for (uint32_t i = 0; i < n; i++)
								{
									const float d = (a0 + da_span * t0_rgb[i]) - ctx.m_ch[3][i];
									a_err += d * d;
								}
								a_err *= ctx.m_cw_f[3];
							}
							dp6_a_res[ccs] = a_err;
						}
					}
				}
			}

			if (has_alpha)
			{
				const uint32_t ccs_start = ctx.m_pParams->m_allow_rgb_dual_plane ? 0u : 3u;
				const uint32_t ccs_end = const_alpha ? 3u : 4u;
				if (const_alpha)
				{
					ctx.m_dp_slam_wsse[5][3] = 1e30f;
					ctx.m_dp_span_wsq0[5][3] = 0.0f;
					ctx.m_dp_span_wsq1[5][3] = 0.0f;
				}
				for (uint32_t ccs = ccs_start; ccs < ccs_end; ccs++)
				{
					const uint32_t mask0 = 0xFu & ~(1u << ccs);
					pca_fit_result pdp;
					// For ccs == 3, mask0 == 0x7u — reuse p8 if already computed!
					if ((ccs == 3u) && need_opaque_rgb_fams)
					{
						pdp = p8;
					}
					else if (const_alpha)
					{
						const uint32_t mask0_3d = 0x7u & ~(1u << ccs);
						fit_pca_from_shared_cov(sc, ctx.m_ch, n, nullptr, ctx.m_cw_sqrt, mask0_3d, false, pdp, false, ctx.m_pSimd);
						pdp.m_mean[3] = ctx.m_chan_mean[3];
						pdp.m_lo[3] = ctx.m_chan_mean[3];
						pdp.m_hi[3] = ctx.m_chan_mean[3];
						pdp.m_span[3] = 0.0f;
						pdp.m_axis[3] = 0.0f;
						cache_pca_endpoints(false, mask0, pdp);
					}
					else
					{
						fit_pca_from_shared_cov(sc, ctx.m_ch, n, nullptr, ctx.m_cw_sqrt, mask0, false, pdp, false, ctx.m_pSimd);
						cache_pca_endpoints(false, mask0, pdp);
					}
					ctx.m_dp_slam_wsse[5][ccs] = pdp.m_slam_wsse;
					float sw0 = 0.0f;
					for (uint32_t c = 0; c < (const_alpha ? 3u : 4u); c++)
						if (c != ccs)
							sw0 += ctx.m_cw_f[c] * pdp.m_span[c] * pdp.m_span[c];
					ctx.m_dp_span_wsq0[5][ccs] = sw0;
					const float sp1 = ctx.m_chan_max[ccs] - ctx.m_chan_min[ccs];
					ctx.m_dp_span_wsq1[5][ccs] = ctx.m_cw_f[ccs] * sp1 * sp1;

					if ((ccs < 3) && do_dp_bs)
					{
						ctx.m_dp_slam_wsse[4][ccs] = dp6_rgb_slam[ccs] + dp6_a_res[ccs];
						ctx.m_dp_span_wsq0[4][ccs] = ctx.m_dp_span_wsq0[2][ccs] + ctx.m_cw_f[3] * a_span * a_span;
						ctx.m_dp_span_wsq1[4][ccs] = ctx.m_dp_span_wsq1[2][ccs];
					}
				}
			}
		}

		if (!has_alpha)
		{
			// Mirror opaque family metrics into alpha families so alpha-only m_allowed_cem_mask locks still rank cleanly.
			ctx.m_sp_slam_wsse[1] = ctx.m_sp_slam_wsse[0];
			ctx.m_sp_span_wsq[1] = ctx.m_sp_span_wsq[0];
			memcpy(ctx.m_sp_w_qerr_wsse[1], ctx.m_sp_w_qerr_wsse[0], sizeof(ctx.m_sp_w_qerr_wsse[0]));
			ctx.m_sp_has_w_qerr[1] = ctx.m_sp_has_w_qerr[0];
			ctx.m_sp_slam_wsse[4] = ctx.m_sp_slam_wsse[2];
			ctx.m_sp_span_wsq[4] = ctx.m_sp_span_wsq[2];
			memcpy(ctx.m_sp_w_qerr_wsse[4], ctx.m_sp_w_qerr_wsse[2], sizeof(ctx.m_sp_w_qerr_wsse[2]));
			ctx.m_sp_has_w_qerr[4] = ctx.m_sp_has_w_qerr[2];
			ctx.m_sp_slam_wsse[5] = ctx.m_sp_slam_wsse[3];
			ctx.m_sp_span_wsq[5] = ctx.m_sp_span_wsq[3];
			memcpy(ctx.m_sp_w_qerr_wsse[5], ctx.m_sp_w_qerr_wsse[3], sizeof(ctx.m_sp_w_qerr_wsse[3]));
			ctx.m_sp_has_w_qerr[5] = ctx.m_sp_has_w_qerr[3];
			for (uint32_t ccs = 0; ccs < 3; ccs++)
			{
				ctx.m_dp_slam_wsse[4][ccs] = ctx.m_dp_slam_wsse[2][ccs];
				ctx.m_dp_span_wsq0[4][ccs] = ctx.m_dp_span_wsq0[2][ccs];
				ctx.m_dp_span_wsq1[4][ccs] = ctx.m_dp_span_wsq1[2][ccs];
				ctx.m_dp_slam_wsse[5][ccs] = ctx.m_dp_slam_wsse[3][ccs];
				ctx.m_dp_span_wsq0[5][ccs] = ctx.m_dp_span_wsq0[3][ccs];
				ctx.m_dp_span_wsq1[5][ccs] = ctx.m_dp_span_wsq1[3][ccs];
			}
			ctx.m_dp_slam_wsse[1][3] = ctx.m_sp_slam_wsse[0];
			ctx.m_dp_span_wsq0[1][3] = ctx.m_sp_span_wsq[0];
			ctx.m_dp_slam_wsse[4][3] = ctx.m_sp_slam_wsse[2];
			ctx.m_dp_span_wsq0[4][3] = ctx.m_sp_span_wsq[2];
			ctx.m_dp_slam_wsse[5][3] = ctx.m_sp_slam_wsse[3];
			ctx.m_dp_span_wsq0[5][3] = ctx.m_sp_span_wsq[3];
		}
	}

	static ASTCG_NOINLINE void analyze_block(block_context& ctx)
	{
		const uint32_t n = ctx.m_num_pixels;
		bool luma_only = true;
		bool has_alpha = false;
		uint8_t mn_u8[4] = { 255u, 255u, 255u, 255u };
		uint8_t mx_u8[4] = { 0u, 0u, 0u, 0u };

		ctx.m_pSimd->m_analyze_block_pixels(
			n,
			&ctx.m_pSrc_pixels[0].r,
			ctx.m_ch,
			ctx.m_src_u8,
			ctx.m_int_m1,
			ctx.m_int_m2,
			mn_u8,
			mx_u8,
			luma_only,
			has_alpha);
		ctx.m_has_src_u8 = true;

		for (uint32_t c = 0; c < 4u; c++)
		{
			ctx.m_chan_min[c] = (float)mn_u8[c];
			ctx.m_chan_max[c] = (float)mx_u8[c];
		}

		const float inv_n = 1.0f / (float)n;
		float total_wvar = 0.0f;
		uint32_t active_var_chans = 0;
		for (uint32_t c = 0; c < 4; c++)
		{
			const uint32_t sc = ctx.m_int_m1[c];
			ctx.m_chan_mean[c] = (float)sc * inv_n;
			// Exact cancellation-free integer numerator: n * sum(x^2) - sum(x)^2 <= 1.348e9 < INT32_MAX.
			const uint32_t sse_num = n * ctx.m_int_m2[c][c] - sc * sc;
			const float sse = (float)sse_num * inv_n;
			ctx.m_chan_var[c] = sse * inv_n;
			total_wvar += ctx.m_cw_f[c] * sse;
			if ((c < (has_alpha ? 4u : 3u)) && (sse_num > 0u))
				active_var_chans++;
		}

		ctx.m_is_luma_only = luma_only;
		ctx.m_has_alpha = has_alpha;
		ctx.m_total_wvar = total_wvar;
		const encode_params& ep = *ctx.m_pParams;
		ctx.m_enable_dual_plane = ep.m_allow_dual_plane && (active_var_chans >= 2) && (ep.m_allow_rgb_dual_plane || has_alpha);

		const bool use_rgba_centiles = has_alpha;
		ctx.m_centile_prof = (ep.m_xuastc_ldr_subset_only ? 2u : 0u) + (use_rgba_centiles ? 1u : 0u);
		// Stage-A-only centile profile: constant-alpha blocks (varA == 0) cannot use alpha dual-plane, so using RGB
		// Stage-A centiles avoids RGBA's alpha-DP mode allocation starving high-weight-level SP modes on >4x4 / luma blocks,
		// while keeping m_centile_prof = RGBA preserves RGBA MP packability and RGBA stage early-out thresholds (and keeps
		// 4x4 colored constant-alpha on RGBA's 8-val endpoint mode budget).
		const bool use_rgba_sp_centiles = has_alpha && ((ctx.m_chan_var[3] > 0.0f) || ((ctx.m_num_pixels <= 16u) && (!luma_only)));
		ctx.m_centile_sp_prof = (ep.m_xuastc_ldr_subset_only ? 2u : 0u) + (use_rgba_sp_centiles ? 1u : 0u);
		// RGB-trained block-mode centiles assume 6 endpoint values/subset; on small opaque grayscale blocks
		// (2 endpoint values/subset, <=25 px), unpruned mode selection unlocks high-weight-ISE 2/3/4-subset
		// CEM 0/1 configs that retain BISE_128..256 endpoints at negligible cost (1 CEM family, no DP).
		const bool luma_opaque_small = luma_only && (!has_alpha) && (ctx.m_num_pixels <= 25u);
		ctx.m_use_centiles = ep.m_use_centile_pruning &&
			(!luma_opaque_small) &&
			(ep.m_effort <= 7u) &&
			(ep.m_allowed_cem_mask == 0xFFFFFFFFu) &&
			ep.m_allow_dual_plane &&
			ep.m_allow_rgb_dual_plane &&
			ep.m_allow_rgb_base_ofs &&
			(ep.m_xuastc_ldr_subset_only || (ep.m_allow_mixed_cems && ep.m_allow_multi_part_dual_plane));

		// Compute exact bilinear downsample WSSE table (skip on 4x4 opaque luminance e0..e5 where Stage A uses full-res 4x4 only)
		const bool skip_ds_luma4x4 = luma_only && (!has_alpha) && (ctx.m_bw == 4u) && (ctx.m_bh == 4u) && (ep.m_effort <= 5u) &&
			((ctx.m_allowed_cem_mask & ((1u << astc_helpers::CEM_LDR_LUM_DIRECT) | (1u << astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS))) != 0u);
		if (skip_ds_luma4x4)
		{
			memset(ctx.m_downsample_wsse, 0, sizeof(ctx.m_downsample_wsse));
			ctx.m_has_downsample_wsse = false;
		}
		else
		{
			const uint16_t* pGrid_mask = ctx.m_use_centiles ? ctx.m_pBs->m_active_grid_mask[ctx.m_centile_sp_prof][0][ep.m_effort] : nullptr;
			compute_bilinear_downsample_wsse(ctx, ctx.m_downsample_wsse, pGrid_mask, ep.m_effort <= 7u);
			ctx.m_has_downsample_wsse = true;
		}

		// Compute single-subset PCA slam-to-line WSSE & spans for all CEM families directly into ctx
		compute_sp_pca_metrics(ctx);
	}

	//----------------------------------------------------------------------------------------------------
	// Analytical SSE Estimator (for fast config shortlisting across 1..4 subsets)
	//----------------------------------------------------------------------------------------------------

	// Precomputed LUTs for analytical_quant_wsse() (eliminates runtime float divisions in hot mode-ranking loops).
	struct analytical_quant_luts
	{
		float m_ep_step_sq_div12[21];
		float m_ep_step_sq_div12_bo[21];
		float m_ep_scale[12];
		float m_ep_scale_bs[12];
		float m_w_factor_base[12];
		float m_w_monotone_cap_scale[12];

		analytical_quant_luts()
		{
			for (uint32_t r = 0; r < 21u; r++)
			{
				const float ep_levels = (float)astc_helpers::get_ise_levels(r);
				if (r >= astc_helpers::BISE_256_LEVELS)
				{
					m_ep_step_sq_div12[r] = 0.0f;
					m_ep_step_sq_div12_bo[r] = 0.0f;
				}
				else
				{
					const float ep_step = 255.0f / (ep_levels - 1.0f);
					m_ep_step_sq_div12[r] = ep_step * ep_step * (1.0f / 12.0f);
					if (ep_levels >= 128.0f)
					{
						m_ep_step_sq_div12_bo[r] = 0.0f;
					}
					else
					{
						const float eff_bo = minimum(256.0f, ep_levels * 2.0f);
						const float bo_step = 255.0f / (eff_bo - 1.0f);
						m_ep_step_sq_div12_bo[r] = bo_step * bo_step * (1.0f / 12.0f);
					}
				}
			}
			for (uint32_t w = 0; w < 12u; w++)
			{
				const float w_levels = (float)astc_helpers::get_ise_levels(w);
				const float exact_ab_sum = (2.0f * w_levels - 1.0f) / (3.0f * (w_levels - 1.0f));
				const float base_ep_scale = exact_ab_sum * 0.80f;
				m_ep_scale[w] = base_ep_scale;
				m_ep_scale_bs[w] = base_ep_scale * 1.15f;
				const float eff_wl = (w_levels <= 3.0f) ? (w_levels + 0.5f) : w_levels;
				const float inv_wl = 1.0f / eff_wl;
				m_w_factor_base[w] = (inv_wl * inv_wl) * (0.90f / 12.0f);
			}
			for (uint32_t w = 0; w < 12u; w++)
			{
				const float ratio = m_w_factor_base[w] / m_w_factor_base[2];
				// Strictly decreasing cap factor in (0.85, 1.0] for w > 2: prevents upward cliffs on binary/sparse
				// subsets (while keeping finer w strictly preferred over w=2) without distorting smooth blocks where
				// unif_w_wsse is already below 0.85 * measured_w2.
				m_w_monotone_cap_scale[w] = (w <= 2u) ? 1.0f : (0.85f + 0.15f * ratio);
			}
		}
	};
	static const analytical_quant_luts s_aq_luts;

	static inline float analytical_quant_wsse(
		float slam_wsse,
		float downsample_wsse,
		float span_wsq0,
		float span_wsq1,
		uint32_t ep_ise_range,
		uint32_t w_ise_range,
		float num_pixels,
		float active_cw_sum,
		bool is_dual_plane,
		bool is_base_scale,
		const float* pMeasured_w0_qerr = nullptr,
		float ds_weight = 0.92f,
		float weight_gamma = 1.0f,
		bool bo_narrow_discount = false)
	{
		assert((ep_ise_range < 21u) && (w_ise_range < 12u));

		// Endpoint quantization variance: 0.0 when exact 8-bit (BISE_256_LEVELS) or narrow Base+Offset >= 128 levels.
		float ep_wsse = 0.0f;
		if (ep_ise_range < astc_helpers::BISE_256_LEVELS)
		{
			const float step_var = (bo_narrow_discount && (!is_base_scale))
				? s_aq_luts.m_ep_step_sq_div12_bo[ep_ise_range]
				: s_aq_luts.m_ep_step_sq_div12[ep_ise_range];
			if (step_var > 0.0f)
			{
				const float ep_scale = is_base_scale ? s_aq_luts.m_ep_scale_bs[w_ise_range] : s_aq_luts.m_ep_scale[w_ise_range];
				ep_wsse = num_pixels * active_cw_sum * step_var * ep_scale;
			}
		}

		// Weight quantization variance attenuated by exact bilinear upsampling variance factor weight_gamma = mean_ti(sum a_k^2).
		// For w_ise > 2, monotonically cap the uncalibrated uniform estimate at the measured 4-level error so finer
		// weight ranges (5..32 levels) can never estimate worse than 4 levels on sparse/binary-heavy subsets,
		// while leaving smooth blocks (where unif_w_wsse <= measured 4-level error) completely unchanged.
		const float w_factor = s_aq_luts.m_w_factor_base[w_ise_range] * num_pixels * weight_gamma;
		const float unif_w_wsse = w_factor * span_wsq0;
		float w_wsse = unif_w_wsse;
		if (pMeasured_w0_qerr)
		{
			const float meas_w_wsse = (w_ise_range <= 3u)
				? (pMeasured_w0_qerr[w_ise_range] * weight_gamma)
				: (minimum(pMeasured_w0_qerr[2], pMeasured_w0_qerr[3]) * weight_gamma * s_aq_luts.m_w_monotone_cap_scale[w_ise_range]);
			w_wsse = minimum(meas_w_wsse, unif_w_wsse);
		}
		if (is_dual_plane)
			w_wsse += w_factor * span_wsq1;

		return slam_wsse + ep_wsse + w_wsse + downsample_wsse * ds_weight;
	}

	//----------------------------------------------------------------------------------------------------
	// Unified Full-Resolution Refinement Helper (Works for 1..4 subsets, single & dual plane, mixed CEMs)
	//----------------------------------------------------------------------------------------------------

	static inline uint32_t get_base_ofs_cem(const block_context& ctx, uint32_t orig_cem)
	{
		if ((orig_cem == astc_helpers::CEM_LDR_LUM_DIRECT) && (ctx.m_allowed_cem_mask & (1u << astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS)))
			return astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS;
		if ((orig_cem == astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT) && (ctx.m_allowed_cem_mask & (1u << astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS)))
			return astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS;
		if ((orig_cem == astc_helpers::CEM_LDR_RGB_DIRECT) && (ctx.m_allowed_cem_mask & (1u << astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET)))
			return astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET;
		if ((orig_cem == astc_helpers::CEM_LDR_RGBA_DIRECT) && (ctx.m_allowed_cem_mask & (1u << astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET)))
			return astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET;
		return orig_cem;
	}

	static inline bool cem_is_base_ofs(uint32_t cem)
	{
		return (cem == astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS) ||
			(cem == astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS) ||
			(cem == astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET) ||
			(cem == astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET);
	}

	static inline bool endpoints_fit_base_ofs_range(uint32_t orig_cem, const float lo[4], const float hi[4])
	{
		if (orig_cem == astc_helpers::CEM_LDR_LUM_DIRECT)
			return fabsf(hi[0] - lo[0]) <= 66.0f;
		if (orig_cem == astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT)
			return (fabsf(hi[0] - lo[0]) <= 34.0f) && (fabsf(hi[3] - lo[3]) <= 34.0f);
		if (orig_cem == astc_helpers::CEM_LDR_RGB_DIRECT)
			return (fabsf(hi[0] - lo[0]) <= 34.0f) && (fabsf(hi[1] - lo[1]) <= 34.0f) && (fabsf(hi[2] - lo[2]) <= 34.0f);
		if (orig_cem == astc_helpers::CEM_LDR_RGBA_DIRECT)
			return (fabsf(hi[0] - lo[0]) <= 34.0f) && (fabsf(hi[1] - lo[1]) <= 34.0f) && (fabsf(hi[2] - lo[2]) <= 34.0f) && (fabsf(hi[3] - lo[3]) <= 34.0f);
		return false;
	}

	static void upgrade_base_offset_cems(
		block_context& ctx,
		astc_helpers::log_astc_block& log_blk,
		full_astc_block_decoder& dec,
		const unique_partition* pUp,
		const float subset_lo[MAX_PARTITIONS][4],
		const float subset_hi[MAX_PARTITIONS][4],
		double& cur_wsse)
	{
		if (!ctx.m_ecfg.m_use_base_ofs)
			return;
		if (log_blk.m_endpoint_ise_range >= astc_helpers::BISE_256_LEVELS)
			return;

		const uint32_t P = log_blk.m_num_partitions;
		// Quick range pre-check: avoid copying log_astc_block when no subset can possibly fit base+offset deltas!
		bool any_possible = false;
		for (uint32_t p = 0; p < P; p++)
		{
			const uint32_t orig_cem = log_blk.m_color_endpoint_modes[p];
			if ((get_base_ofs_cem(ctx, orig_cem) != orig_cem) && endpoints_fit_base_ofs_range(orig_cem, subset_lo[p], subset_hi[p]))
			{
				any_possible = true;
				break;
			}
		}
		if (!any_possible)
			return;

		const auto& wtab = astc_helpers::g_dequant_tables.get_weight_tab(log_blk.m_weight_ise_range);
		auto eval_bo_cand = [&](astc_helpers::log_astc_block& cand_blk) -> double
		{
			full_astc_block_decoder tdec;
			tdec.init(cand_blk, *ctx.m_pBs, ctx.m_is_srgb, pUp, ctx.m_pSimd, ctx.src_u8());
			double err = tdec.eval_block_wsse(ctx.m_pSrc_pixels, ctx.m_cw);
			// Re-quantize full-res weights against the finer base+offset endpoints so stale direct-CEM weights don't reject the upgrade!
			if (!tdec.m_is_upsampling)
			{
				float gw0[MAX_BLOCK_PIXELS], gw1[MAX_BLOCK_PIXELS];
				compute_ideal_fullres_weights(ctx.m_num_pixels, P, pUp ? pUp->m_part : nullptr,
					cand_blk.m_dual_plane, cand_blk.m_color_component_selector, tdec.m_ep8, ctx.m_ch, ctx.m_cw_f, gw0, gw1, ctx.m_pSimd);
				astc_helpers::log_astc_block rq_blk(cand_blk);
				if (!cand_blk.m_dual_plane)
				{
					for (uint32_t i = 0; i < ctx.m_num_pixels; i++)
						rq_blk.m_weights[i] = wtab.m_val_to_ise[round_clamp_i(gw0[i], 0, 64)];
				}
				else
				{
					for (uint32_t i = 0; i < ctx.m_num_pixels; i++)
					{
						rq_blk.m_weights[i * 2u] = wtab.m_val_to_ise[round_clamp_i(gw0[i], 0, 64)];
						rq_blk.m_weights[i * 2u + 1u] = wtab.m_val_to_ise[round_clamp_i(gw1[i], 0, 64)];
					}
				}
				full_astc_block_decoder rq_dec;
				rq_dec.init(rq_blk, *ctx.m_pBs, ctx.m_is_srgb, pUp, ctx.m_pSimd, ctx.src_u8());
				const double rq_err = rq_dec.eval_block_wsse(ctx.m_pSrc_pixels, ctx.m_cw);
				if (rq_err < err)
				{
					err = rq_err;
					cand_blk = rq_blk;
				}
			}
			return err;
		};

		astc_helpers::log_astc_block trial(log_blk);
		bool any_upgraded = false;

		uint32_t ofs = 0;
		for (uint32_t p = 0; p < P; p++)
		{
			const uint32_t orig_cem = log_blk.m_color_endpoint_modes[p];
			const uint32_t nvals = astc_helpers::get_num_cem_values(orig_cem);
			const uint32_t bo_cem = get_base_ofs_cem(ctx, orig_cem);

			if (bo_cem != orig_cem)
			{
				uint8_t cand_ise[8];
				if (encode_cem_endpoints(bo_cem, subset_lo[p], subset_hi[p], log_blk.m_endpoint_ise_range, ctx.m_cw_f, ctx.m_pParams->m_allow_blue_contraction, cand_ise))
				{
					// Note: switching CEM 0->1, 4->5, 8->9, or 12->13 preserves class (same nvals)
					// Check if mixing changes header bits (if P > 1 and all CEMs were equal before!)
					astc_helpers::log_astc_block test_blk(trial);
					test_blk.m_color_endpoint_modes[p] = (uint8_t)bo_cem;
					bool is_mixed = false;
					uint32_t total_vals = 0;
					if (are_cems_packable_together(P, test_blk.m_color_endpoint_modes, is_mixed, total_vals))
					{
						if (is_mixed && !ctx.m_allow_mixed_cems)
						{
							ofs += nvals;
							continue;
						}
						const uint32_t num_w = (test_blk.m_dual_plane ? 2u : 1u) * test_blk.m_grid_width * test_blk.m_grid_height;
						const uint32_t wbits = (uint32_t)astc_helpers::get_ise_sequence_bits((int)num_w, test_blk.m_weight_ise_range);
						const uint32_t hdr = get_header_bits(P, test_blk.m_dual_plane, is_mixed);
						if (hdr + wbits <= 128u)
						{
							const int8_t ep_rng = s_ep_range_for_bits[total_vals][128u - hdr - wbits];
							if (ep_rng == (int8_t)test_blk.m_endpoint_ise_range)
							{
								memcpy(test_blk.m_endpoints + ofs, cand_ise, nvals);
								const double err = eval_bo_cand(test_blk);
								if (err < cur_wsse)
								{
									cur_wsse = err;
									trial = test_blk;
									any_upgraded = true;
								}
							}
						}
					}
				}
			}
			ofs += nvals;
		}

		// Also try upgrading ALL partitions simultaneously (preserves uniform CEM = saves 2..8 header bits!)
		if ((P > 1) && (log_blk.m_color_endpoint_modes[0] == log_blk.m_color_endpoint_modes[1]))
		{
			bool all_same = true;
			for (uint32_t p = 1; p < P; p++)
				if (log_blk.m_color_endpoint_modes[p] != log_blk.m_color_endpoint_modes[0])
					all_same = false;

			if (all_same)
			{
				const uint32_t orig_cem = log_blk.m_color_endpoint_modes[0];
				const uint32_t bo_cem = get_base_ofs_cem(ctx, orig_cem);

				if (bo_cem != orig_cem)
				{
					astc_helpers::log_astc_block test_blk(log_blk);
					const uint32_t nvals = astc_helpers::get_num_cem_values(bo_cem);
					bool all_fit = true;
					for (uint32_t p = 0; p < P; p++)
					{
						test_blk.m_color_endpoint_modes[p] = (uint8_t)bo_cem;
						if (!encode_cem_endpoints(bo_cem, subset_lo[p], subset_hi[p], test_blk.m_endpoint_ise_range, ctx.m_cw_f, ctx.m_pParams->m_allow_blue_contraction, test_blk.m_endpoints + p * nvals))
						{
							all_fit = false;
							break;
						}
					}
					if (all_fit)
					{
						const double err = eval_bo_cand(test_blk);
						if (err < cur_wsse)
						{
							cur_wsse = err;
							trial = test_blk;
							any_upgraded = true;
						}
					}
				}
			}
		}

		if (any_upgraded)
		{
			log_blk = trial;
			dec.init(log_blk, *ctx.m_pBs, ctx.m_is_srgb, pUp, ctx.m_pSimd, ctx.src_u8());
		}
	}

	// Alternating full-resolution refinement: upsampled LS endpoint refit + GD + QCD + incremental 2-plane weight polish
	static void refine_block_fullres(
		block_context& ctx,
		astc_helpers::log_astc_block& log_blk,
		const unique_partition* pUp,
		uint32_t alt_passes,
		bool do_qcd,
		bool do_polish,
		double& cur_wsse,
		bool allow_base_ofs_upgrade = true,
		uint32_t max_polish_passes_override = 0)
	{
		full_astc_block_decoder dec;
		dec.init(log_blk, *ctx.m_pBs, ctx.m_is_srgb, pUp, ctx.m_pSimd, ctx.src_u8());

		const uint32_t P = log_blk.m_num_partitions;
		float subset_lo[MAX_PARTITIONS][4], subset_hi[MAX_PARTITIONS][4];
		memset(subset_lo, 0, sizeof(subset_lo));
		memset(subset_hi, 0, sizeof(subset_hi));
		bool have_subset_targets = false;

		for (uint32_t pass = 0; pass < alt_passes; pass++)
		{
			const double wsse_before = cur_wsse;

			// 1. Upsample current grid weights to full block resolution and re-solve endpoints per subset via exact weighted LS
			uint8_t w0_u8[MAX_BLOCK_PIXELS_PAD], w1_u8[MAX_BLOCK_PIXELS_PAD];
			dec.upsample_weights(w0_u8, w1_u8);

			float t0[MAX_BLOCK_PIXELS], t1[MAX_BLOCK_PIXELS];
			for (uint32_t i = 0; i < ctx.m_num_pixels; i++)
			{
				t0[i] = (float)w0_u8[i] * (1.0f / 64.0f);
				if (log_blk.m_dual_plane)
					t1[i] = (float)w1_u8[i] * (1.0f / 64.0f);
			}

			astc_helpers::log_astc_block ep_trial(log_blk);
			float trial_lo[MAX_PARTITIONS][4] = {}, trial_hi[MAX_PARTITIONS][4] = {};
			float unflipped_lo[MAX_PARTITIONS][4] = {}, unflipped_hi[MAX_PARTITIONS][4] = {};
			uint32_t ofs = 0;
			bool weights_flipped = false;
			for (uint32_t p = 0; p < P; p++)
			{
				const uint32_t cem = ep_trial.m_color_endpoint_modes[p];
				const uint32_t nvals = astc_helpers::get_num_cem_values(cem);
				const uint32_t cnt = (P > 1) ? (uint32_t)(pUp->m_subset_ofs[p + 1] - pUp->m_subset_ofs[p]) : ctx.m_num_pixels;
				const uint8_t* pIdx = (P > 1) ? (pUp->m_subset_texels + pUp->m_subset_ofs[p]) : nullptr;

				refine_subset_endpoints_ls(
					cem, ep_trial.m_dual_plane, ep_trial.m_color_component_selector,
					ctx.m_ch, t0, ep_trial.m_dual_plane ? t1 : nullptr,
					cnt, pIdx, ctx.m_cw_f,
					trial_lo[p], trial_hi[p], ctx.m_pSimd);
				memcpy(unflipped_lo[p], trial_lo[p], sizeof(trial_lo[p]));
				memcpy(unflipped_hi[p], trial_hi[p], sizeof(trial_hi[p]));

				// For 1-subset blocks, orient endpoints so sum(hi.rgb) >= sum(lo.rgb) (or hi_lum >= lo_lum for CEM 0/1)
				// by inverting the corresponding plane's grid weights when needed.
				if ((P == 1) && ((cem == astc_helpers::CEM_LDR_LUM_DIRECT) || (cem == astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS)) && (!ep_trial.m_dual_plane))
				{
					if (trial_hi[0][0] < trial_lo[0][0])
					{
						const auto& wtab = astc_helpers::g_dequant_tables.get_weight_tab(ep_trial.m_weight_ise_range);
						const uint32_t num_grid = (uint32_t)ep_trial.m_grid_width * (uint32_t)ep_trial.m_grid_height;
						for (uint32_t c = 0; c < 4; c++)
							std::swap(trial_lo[0][c], trial_hi[0][c]);
						for (uint32_t g = 0; g < num_grid; g++)
						{
							const uint32_t v = wtab.m_ISE_to_val[astc_helpers::get_weight(ep_trial, 0, g)];
							astc_helpers::get_weight(ep_trial, 0, g) = wtab.m_val_to_ise[64u - v];
						}
						weights_flipped = true;
					}
				}
				else if ((P == 1) && ((cem == astc_helpers::CEM_LDR_RGB_DIRECT) || (cem == astc_helpers::CEM_LDR_RGBA_DIRECT) ||
					(cem == astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET) || (cem == astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET)))
				{
					const auto& wtab = astc_helpers::g_dequant_tables.get_weight_tab(ep_trial.m_weight_ise_range);
					const uint32_t num_grid = (uint32_t)ep_trial.m_grid_width * (uint32_t)ep_trial.m_grid_height;
					if (!ep_trial.m_dual_plane)
					{
						if ((trial_hi[0][0] + trial_hi[0][1] + trial_hi[0][2]) < (trial_lo[0][0] + trial_lo[0][1] + trial_lo[0][2]))
						{
							for (uint32_t c = 0; c < 4; c++)
								std::swap(trial_lo[0][c], trial_hi[0][c]);
							for (uint32_t g = 0; g < num_grid; g++)
							{
								const uint32_t v = wtab.m_ISE_to_val[astc_helpers::get_weight(ep_trial, 0, g)];
								astc_helpers::get_weight(ep_trial, 0, g) = wtab.m_val_to_ise[64u - v];
							}
							weights_flipped = true;
						}
					}
					else
					{
						const uint32_t ccs = ep_trial.m_color_component_selector;
						float p0_diff = 0.0f;
						for (uint32_t c = 0; c < 3; c++)
							if (c != ccs)
								p0_diff += (trial_hi[0][c] - trial_lo[0][c]);
						if (p0_diff < 0.0f)
						{
							for (uint32_t c = 0; c < 4; c++)
								if (c != ccs)
									std::swap(trial_lo[0][c], trial_hi[0][c]);
							for (uint32_t g = 0; g < num_grid; g++)
							{
								const uint32_t v = wtab.m_ISE_to_val[astc_helpers::get_weight(ep_trial, 0, g)];
								astc_helpers::get_weight(ep_trial, 0, g) = wtab.m_val_to_ise[64u - v];
							}
							weights_flipped = true;
						}
						if ((ccs < 3) && (trial_hi[0][ccs] < trial_lo[0][ccs]))
						{
							std::swap(trial_lo[0][ccs], trial_hi[0][ccs]);
							for (uint32_t g = 0; g < num_grid; g++)
							{
								const uint32_t v = wtab.m_ISE_to_val[astc_helpers::get_weight(ep_trial, 1, g)];
								astc_helpers::get_weight(ep_trial, 1, g) = wtab.m_val_to_ise[64u - v];
							}
							weights_flipped = true;
						}
					}
				}

				if (!encode_cem_endpoints(cem, trial_lo[p], trial_hi[p], ep_trial.m_endpoint_ise_range, ctx.m_cw_f, ctx.m_pParams->m_allow_blue_contraction, ep_trial.m_endpoints + ofs))
				{
					// Base+ofs didn't fit for this subset; keep previous endpoints for this subset
					memcpy(ep_trial.m_endpoints + ofs, log_blk.m_endpoints + ofs, nvals);
				}
				ofs += nvals;
			}

			{
				full_astc_block_decoder tdec;
				tdec.init(ep_trial, *ctx.m_pBs, ctx.m_is_srgb, pUp, ctx.m_pSimd, ctx.src_u8());
				const double err = weights_flipped
					? tdec.eval_block_wsse(ctx.m_pSrc_pixels, ctx.m_cw)
					: tdec.eval_wsse_with_weights(w0_u8, w1_u8, ctx.m_pSrc_pixels, ctx.m_cw);
				if (err < cur_wsse)
				{
					cur_wsse = err;
					log_blk = ep_trial;
					dec.init(log_blk, *ctx.m_pBs, ctx.m_is_srgb, pUp, ctx.m_pSimd, ctx.src_u8());
					memcpy(subset_lo, trial_lo, sizeof(subset_lo));
					memcpy(subset_hi, trial_hi, sizeof(subset_hi));
					have_subset_targets = true;
				}
				else
				{
					// Rejected trial: keep un-flipped LS targets aligned with log_blk's actual weights!
					memcpy(subset_lo, unflipped_lo, sizeof(subset_lo));
					memcpy(subset_hi, unflipped_hi, sizeof(subset_hi));
					have_subset_targets = true;
				}
			}

			// 2. Weight optimization: if grid == block, direct exact re-projection; else GD + optional sparse QCD
			float ideal_w0[MAX_BLOCK_PIXELS], ideal_w1[MAX_BLOCK_PIXELS];
			compute_ideal_fullres_weights(
				ctx.m_num_pixels, P, dec.m_pPart_map,
				log_blk.m_dual_plane, log_blk.m_color_component_selector,
				dec.m_ep8, ctx.m_ch, ctx.m_cw_f, ideal_w0, ideal_w1, ctx.m_pSimd);

			if (!dec.m_is_upsampling)
			{
				const auto& wtab = astc_helpers::g_dequant_tables.get_weight_tab(log_blk.m_weight_ise_range);
				astc_helpers::log_astc_block wt_trial(log_blk);
				if (!log_blk.m_dual_plane)
				{
					for (uint32_t i = 0; i < ctx.m_num_pixels; i++)
						wt_trial.m_weights[i] = wtab.m_val_to_ise[round_clamp_i(ideal_w0[i], 0, 64)];
				}
				else
				{
					for (uint32_t i = 0; i < ctx.m_num_pixels; i++)
					{
						wt_trial.m_weights[i * 2u] = wtab.m_val_to_ise[round_clamp_i(ideal_w0[i], 0, 64)];
						wt_trial.m_weights[i * 2u + 1u] = wtab.m_val_to_ise[round_clamp_i(ideal_w1[i], 0, 64)];
					}
				}
				full_astc_block_decoder tdec;
				tdec.init(wt_trial, *ctx.m_pBs, ctx.m_is_srgb, pUp, ctx.m_pSimd, ctx.src_u8());
				const double err = tdec.eval_block_wsse(ctx.m_pSrc_pixels, ctx.m_cw);
				if (err < cur_wsse)
				{
					cur_wsse = err;
					log_blk = wt_trial;
					dec.init(log_blk, *ctx.m_pBs, ctx.m_is_srgb, pUp, ctx.m_pSimd, ctx.src_u8());
				}
			}
			else
			{
				refine_weights_gd(log_blk, dec, ctx.m_pSrc_pixels, ctx.m_ch, ctx.m_cw, ctx.m_cw_f, cur_wsse, ideal_w0, ideal_w1);
				if (do_qcd)
					refine_weights_qcd(log_blk, dec, ctx.m_pSrc_pixels, ctx.m_cw, ctx.m_ecfg.m_qcd_sweeps, cur_wsse, ideal_w0, ideal_w1);
			}

			ctx.m_work_units += 4u;
			if (!(cur_wsse < wsse_before))
				break;
		}

		// Try upgrading direct CEMs to Base+Offset CEMs (0->1, 4->5, 8->9, 12->13)
		if (have_subset_targets && allow_base_ofs_upgrade)
			upgrade_base_offset_cems(ctx, log_blk, dec, pUp, subset_lo, subset_hi, cur_wsse);

		// Final exact incremental 2-plane weight polish
		if (do_polish)
		{
			const uint32_t pol_passes = (max_polish_passes_override > 0)
				? minimum<uint32_t>(ctx.m_ecfg.m_weight_polish_passes, max_polish_passes_override)
				: ctx.m_ecfg.m_weight_polish_passes;
			polish_weights_incremental(
				log_blk, dec, ctx.m_pSrc_pixels, ctx.m_cw,
				pol_passes, ctx.m_ecfg.m_weight_polish_radius, cur_wsse);
		}
	}

	//----------------------------------------------------------------------------------------------------
	// Optional Angular-Sum (Circular-Mean) Weight Alignment
	//----------------------------------------------------------------------------------------------------

	static inline uint32_t ang_nearest_rank(const angular_weight_table& wt, float t)
	{
		const float tc = clampf(t, 0.0f, 1.0f);
		const uint32_t idx = (uint32_t)(tc * 64.0f);
		uint32_t r = wt.m_floor_rank[idx];
		if (tc > wt.m_mid[r])
			r++;
		return r;
	}

	static inline void ang_trig_lut(float u, float& out_c, float& out_s)
	{
		float uf = u - floorf(u);
		if (!(uf >= 0.0f) || (uf >= 1.0f))
			uf = 0.0f;
		const float pos = uf * (float)ANG_TRIG_LUT_SIZE;
		const uint32_t idx = minimum<uint32_t>((uint32_t)pos, ANG_TRIG_LUT_SIZE - 1u);
		const float frac = pos - (float)idx;
		out_c = s_ang_cos[idx] + frac * (s_ang_cos[idx + 1u] - s_ang_cos[idx]);
		out_s = s_ang_sin[idx] + frac * (s_ang_sin[idx + 1u] - s_ang_sin[idx]);
	}

	struct ang_proposal
	{
		float m_L;
		float m_S;
		float m_err;
	};

	struct ang_proposal_stats
	{
		uint32_t m_num_spans = 0;
		float m_spans[16] = { 0.0f };
		uint32_t m_eval_ls_calls = 0;
	};

	// Core 1D angular-sum + exact finite-table + 1-step Voronoi L' refinement proposal generator.
	// Returns number of shortlisted proposals (sorted ascending by exact finite-table objective E(L, S)).
	static uint32_t ang_generate_proposals(
		const float* pW,
		const float* pLam,
		uint32_t num_samples,
		uint32_t w_ise_range,
		float L_lo,
		float H_hi,
		float S_max,
		uint32_t max_spans,
		bool range_only,
		ang_proposal* pOut_props,
		uint32_t max_out,
		ang_proposal_stats* pOut_stats = nullptr)
	{
		if (pOut_stats)
			*pOut_stats = ang_proposal_stats();
		if ((!pW) || (!pLam) || (!pOut_props))
			return 0;
		if ((num_samples == 0) || (num_samples > MAX_BLOCK_PIXELS) || (max_out == 0) || (max_spans == 0))
			return 0;
		if ((!std::isfinite(L_lo)) || (!std::isfinite(H_hi)) || (!std::isfinite(S_max)) || (H_hi <= L_lo) || (S_max <= 0.0f))
			return 0;
		assert(num_samples <= MAX_BLOCK_PIXELS);
		if ((w_ise_range < astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE) || (w_ise_range > astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE))
			return 0;

		const angular_weight_table& wt = s_ang_wtab[w_ise_range - astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE];
		const uint32_t K = wt.m_num_levels;
		if (K < 2)
			return 0;

		// Collect active samples (lam > 0), compute total importance and weighted mean, sort deterministically by (w, i)
		struct sample_item { float w; float lam; uint32_t orig_idx; };
		sample_item items[MAX_BLOCK_PIXELS];
		uint32_t M = 0;
		float lam_tot = 0.0f;
		float w_sum = 0.0f;
		for (uint32_t i = 0; i < num_samples; i++)
		{
			const float l = pLam[i];
			if ((l > 0.0f) && std::isfinite(l) && std::isfinite(pW[i]))
			{
				items[M].w = pW[i];
				items[M].lam = l;
				items[M].orig_idx = i;
				M++;
				lam_tot += l;
				w_sum += l * pW[i];
			}
		}
		if ((M == 0) || (lam_tot <= EPS_TINY))
			return 0;

		basisu::sort(items, items + M, [](const sample_item& a, const sample_item& b)
		{
			if (a.w != b.w) return a.w < b.w;
			return a.orig_idx < b.orig_idx;
		});

		const float w_min = items[0].w;
		const float w_max = items[M - 1].w;
		const float S_obs = w_max - w_min;
		if (S_obs <= 1e-4f)
			return 0;

		const float inv_lam_tot = 1.0f / lam_tot;
		const float w_bar = w_sum * inv_lam_tot;
		const float eff_S_max = minimum(S_max, H_hi - L_lo);
		if (eff_S_max <= 1e-3f)
			return 0;

		auto get_quantile = [&](float p) -> float
		{
			if (M == 0)
				return 0.0f;
			const float target = p * lam_tot;
			float acc = 0.0f;
			for (uint32_t i = 0; i < M; i++)
			{
				acc += items[i].lam;
				if (acc >= target)
					return items[i].w;
			}
			return items[M - 1].w;
		};

		const float q05 = get_quantile(0.05f);
		const float q10 = get_quantile(0.10f);
		const float q15 = get_quantile(0.15f);
		const float q85 = get_quantile(0.85f);
		const float q90 = get_quantile(0.90f);
		const float q95 = get_quantile(0.95f);

		// Helper: evaluate exact finite-table objective E(L, S) + 1-step exact closed-form Voronoi L' refinement
		auto eval_LS_exact = [&](float L, float S, float& out_L_ref) -> float
		{
			if (pOut_stats)
				pOut_stats->m_eval_ls_calls++;
			const float inv_S = 1.0f / S;
			float err0 = 0.0f;
			float num_L = 0.0f;
			for (uint32_t i = 0; i < M; i++)
			{
				const float wi = items[i].w;
				const uint32_t r = ang_nearest_rank(wt, (wi - L) * inv_S);
				const float sa = S * wt.m_a[r];
				const float diff = wi - (L + sa);
				err0 += items[i].lam * diff * diff;
				num_L += items[i].lam * (wi - sa);
			}
			out_L_ref = L;
			// 1-step exact Voronoi cell quadratic minimizer (eliminates nonuniform table & circular phase bias!)
			const float L_hi_s = maximum(L_lo, H_hi - S);
			const float L_ref = clampf(num_L * inv_lam_tot, L_lo, L_hi_s);
			if (fabsf(L_ref - L) > 1e-5f)
			{
				float err1 = 0.0f;
				for (uint32_t i = 0; i < M; i++)
				{
					const float wi = items[i].w;
					const uint32_t r = ang_nearest_rank(wt, (wi - L_ref) * inv_S);
					const float diff = wi - (L_ref + S * wt.m_a[r]);
					err1 += items[i].lam * diff * diff;
				}
				if (err1 < err0)
				{
					out_L_ref = L_ref;
					return err1;
				}
			}
			return err0;
		};

		ang_proposal raw[96];
		uint32_t num_raw = 0;

		auto try_add_proposal = [&](float L_in, float S_in)
		{
			const float S = clampf(S_in, 1e-3f, eff_S_max);
			if (H_hi - S < L_lo - 1e-6f)
				return;
			const float L_hi_s = maximum(L_lo, H_hi - S);
			const float L = clampf(L_in, L_lo, L_hi_s);
			for (uint32_t i = 0; i < num_raw; i++)
			{
				if ((fabsf(raw[i].m_L - L) < 1e-3f) && (fabsf(raw[i].m_S - S) < 1e-3f))
					return;
			}
			float L_opt = L;
			const float err = eval_LS_exact(L, S, L_opt);
			if (!std::isfinite(err))
				return;
			// Re-check dedup after Voronoi L' snap
			for (uint32_t i = 0; i < num_raw; i++)
			{
				if ((fabsf(raw[i].m_L - L_opt) < 1e-3f) && (fabsf(raw[i].m_S - S) < 1e-3f))
				{
					if (err < raw[i].m_err) { raw[i].m_L = L_opt; raw[i].m_S = S; raw[i].m_err = err; }
					return;
				}
			}
			if (num_raw < 96u)
			{
				raw[num_raw].m_L = L_opt;
				raw[num_raw].m_S = S;
				raw[num_raw].m_err = err;
				num_raw++;
			}
		};

		// 1. Always include explicit range-fit proposals (observed + symmetric & key asymmetric quantiles)
		try_add_proposal(w_min, S_obs);
		if (q95 - q05 > 1e-3f) try_add_proposal(q05, q95 - q05);
		if (q90 - q10 > 1e-3f) try_add_proposal(q10, q90 - q10);
		if (q85 - q15 > 1e-3f) try_add_proposal(q15, q85 - q15);
		if (q95 - w_min > 1e-3f) try_add_proposal(w_min, q95 - w_min);
		if (w_max - q05 > 1e-3f) try_add_proposal(q05, w_max - q05);

		const float S_base = minimum(S_obs, eff_S_max);

		// 2. Build the exact same deduplicated trial span list for both Enabled and RangeOnly (capped at max_spans)
		float spans[16];
		uint32_t num_spans = 0;
		const uint32_t span_cap = minimum<uint32_t>(max_spans, 16u);
		auto add_span = [&](float S_in)
		{
			if (num_spans >= span_cap)
				return;
			const float S = clampf(S_in, 1e-3f, eff_S_max);
			for (uint32_t i = 0; i < num_spans; i++)
				if (fabsf(spans[i] - S) < 0.008f)
					return;
			spans[num_spans++] = S;
		};

		add_span(S_base);
		if (q95 - q05 > 1e-3f) add_span(q95 - q05);
		if (q90 - q10 > 1e-3f) add_span(q90 - q10);
		if (q85 - q15 > 1e-3f) add_span(q85 - q15);
		add_span(S_base * (float)(K - 1) / (float)K);
		if (K >= 3)
			add_span(minimum(eff_S_max, S_base * (float)(K - 1) / (float)(K - 2)));
		add_span(0.92f * S_base);
		add_span(0.84f * S_base);
		add_span(minimum(eff_S_max, 1.08f * S_base));
		if ((S_base > 0.90f) && (K <= 8u))
		{
			add_span(0.75f);
			add_span(0.65f);
			add_span(0.55f);
		}

		if (pOut_stats)
		{
			pOut_stats->m_num_spans = num_spans;
			for (uint32_t i = 0; i < num_spans; i++)
				pOut_stats->m_spans[i] = spans[i];
		}

		if (range_only)
		{
			// Matched-budget control: evaluate up to 5 non-circular anchor offsets per span on the exact same spans[] list
			for (uint32_t si = 0; si < num_spans; si++)
			{
				const float S = spans[si];
				try_add_proposal(w_min, S);
				try_add_proposal(w_max - S, S);
				try_add_proposal(w_bar - 0.5f * S, S);
				try_add_proposal(q05, S);
				try_add_proposal(q95 - S, S);
			}
		}
		else
		{
			// 3. Circular-mean (angular sum) phase extraction for each trial span
			const float inv_Km1 = 1.0f / (float)(K - 1u);
			const float inv_2pi = 1.0f / (2.0f * PI_F);
			for (uint32_t si = 0; si < num_spans; si++)
			{
				const float S = spans[si];
				const float s = S * inv_Km1;
				if (s <= 1e-5f)
					continue;
				const float inv_s = 1.0f / s;

				float X = 0.0f, Y = 0.0f;
				for (uint32_t i = 0; i < M; i++)
				{
					float c = 0.0f, sn = 0.0f;
					ang_trig_lut(items[i].w * inv_s, c, sn);
					X += items[i].lam * c;
					Y += items[i].lam * sn;
				}
				const float R = sqrtf(X * X + Y * Y) * inv_lam_tot;
				if (R < 1e-4f)
				{
					// Cancelling / undefined phase: evaluate mean-centered & boundary anchors for this span
					try_add_proposal(w_bar - 0.5f * S, S);
					continue;
				}

				float phi = basisu::det_atan2f(Y, X);
				if (phi < 0.0f)
					phi += 2.0f * PI_F;
				float b = phi * (s * inv_2pi);
				if (!(b >= 0.0f) || (b >= s))
					b = 0.0f;

				// Legal integer shift range with 1e-6f wraparound boundary tolerance (Fix C2 + NaN/UB-safe clamp)
				const float j_min_f = clampf(ceilf((L_lo - b) * inv_s - 1e-6f), -1e6f, 1e6f);
				const float j_max_f = clampf(floorf((H_hi - S - b) * inv_s + 1e-6f), -1e6f, 1e6f);
				const int j_min = (int)j_min_f;
				const int j_max = (int)j_max_f;
				if (j_min <= j_max)
				{
					// Center up-to-5-shift window around weighted mean (outlier-proof!)
					const float jc_f = clampf(roundf((w_bar - 0.5f * S - b) * inv_s), -1e6f, 1e6f);
					int j_center = clamp((int)jc_f, j_min, j_max);
					const int j_lo = maximum(j_min, j_center - 2);
					const int j_hi = minimum(j_max, j_center + 2);
					for (int j = j_lo; j <= j_hi; j++)
						try_add_proposal(b + (float)j * s, S);
				}
				else
				{
					// Boundary fallback when b > H_hi - S - L_lo
					try_add_proposal(L_lo, S);
					try_add_proposal(H_hi - S, S);
				}
			}
		}

		if (num_raw == 0)
			return 0;

		const uint32_t out_cnt = minimum<uint32_t>(num_raw, max_out);
		basisu::partial_sort(raw, raw + out_cnt, raw + num_raw,
			[](const ang_proposal& a, const ang_proposal& b)
			{
				if (a.m_err != b.m_err) return a.m_err < b.m_err;
				if (a.m_S != b.m_S) return a.m_S < b.m_S;
				return a.m_L < b.m_L;
			});
		for (uint32_t i = 0; i < out_cnt; i++)
			pOut_props[i] = raw[i];
		return out_cnt;
	}

	// Attempt angular-sum weight alignment on a candidate block (strictly monotone non-worsening: mutates log_blk & cur_wsse
	// ONLY when an aligned trial achieves strictly lower exact decoded WSSE).
	static bool try_angular_weight_align_block(
		block_context& ctx,
		astc_helpers::log_astc_block& log_blk,
		const unique_partition* pUp,
		double& cur_wsse,
		bool is_shortlist = false,
		bool* pOut_tried = nullptr)
	{
		if (pOut_tried)
			*pOut_tried = false;

		const angular_align_mode mode = ctx.m_pParams->m_angular_align_mode;
		if ((mode == cAngularAlignDisabled) || (ctx.m_ecfg.m_ang_num_spans == 0) || ctx.work_budget_exceeded())
			return false;
		if (log_blk.m_solid_color_flag_ldr || (cur_wsse <= 0.0))
			return false;
		static_assert(astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE == 0, "Expected FIRST_VALID_WEIGHT_ISE_RANGE == 0");
		if ((log_blk.m_weight_ise_range > astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE) ||
			(log_blk.m_weight_ise_range > ctx.m_ecfg.m_ang_max_w_ise))
			return false;

		const uint32_t P = log_blk.m_num_partitions;
		const bool dp = log_blk.m_dual_plane;
		const uint32_t ccs = log_blk.m_color_component_selector;

		if (mode == cAngularAlignWinnerBasic)
		{
			if ((P != 1) || dp || is_shortlist)
				return false;
			const uint32_t cem0 = log_blk.m_color_endpoint_modes[0];
			if ((cem0 != astc_helpers::CEM_LDR_RGB_DIRECT) && (cem0 != astc_helpers::CEM_LDR_RGBA_DIRECT))
				return false;
		}
		else
		{
			if ((P > 1) && (!ctx.m_ecfg.m_ang_allow_multi_part))
				return false;
			if (dp && (!ctx.m_ecfg.m_ang_allow_dual_plane))
				return false;
			if (ctx.m_pParams->m_effort <= 4u)
			{
				const double cw_s = (double)(ctx.m_has_alpha ? ctx.m_cw_sum_rgba : ctx.m_cw_sum_rgb);
				if (dp)
				{
					const double dp_ang_min_mse = (ctx.m_pParams->m_effort <= 3u) ? 10.0 : 4.0;
					if (cur_wsse < dp_ang_min_mse * (double)ctx.m_num_pixels * cw_s)
						return false;
				}
				else if (ctx.m_pParams->m_effort <= 2u)
				{
					const double sp_ang_min_mse = (ctx.m_pParams->m_effort <= 1u) ? 4.0 : 2.0;
					if (cur_wsse < sp_ang_min_mse * (double)ctx.m_num_pixels * cw_s)
						return false;
				}
			}
		}

		// Dual-plane CEM coupling guard (Fix C3): when dp && ccs < 3, CEMs 0/1/4/5/6/10 couple planes through shared lum/scale.
		if (dp && (ccs < 3))
		{
			for (uint32_t p = 0; p < P; p++)
			{
				const uint32_t c = log_blk.m_color_endpoint_modes[p];
				if ((c != astc_helpers::CEM_LDR_RGB_DIRECT) && (c != astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET) &&
					(c != astc_helpers::CEM_LDR_RGBA_DIRECT) && (c != astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET))
					return false;
			}
		}

		ctx.m_any_angular_align_tried = true;
		const uint32_t wi = log_blk.m_weight_ise_range - astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE;
		ctx.m_angular_align_tried_wise_mask |= (1u << wi);
		if (pOut_tried)
			*pOut_tried = true;

		const bool range_only = (mode == cAngularAlignRangeOnly);
		const bool allow_expand = (mode != cAngularAlignWinnerBasic);
		const bool allow_bo_upgrade = (mode != cAngularAlignWinnerBasic);
		const uint32_t max_spans = ctx.m_ecfg.m_ang_num_spans;
		const uint32_t decode_top_k = is_shortlist ? 1u : clamp<uint32_t>(ctx.m_ecfg.m_ang_decode_top_k, 1u, 8u);
		const uint32_t refine_passes = is_shortlist ? 1u : ctx.m_ecfg.m_ang_refine_passes;

		const angular_weight_table& wt = s_ang_wtab[wi];
		const uint32_t gw = log_blk.m_grid_width;
		const uint32_t gh = log_blk.m_grid_height;
		const uint32_t num_grid = gw * gh;
		const uint32_t num_pixels = ctx.m_num_pixels;
		const bool is_upsampling = (gw < ctx.m_bw) || (gh < ctx.m_bh);
		const grid_geom_table& geom = *ctx.m_pBs->get_geom(gw, gh);

		// Helper: compute gamut-safe affine bounds [L_lo, H_hi] and Base+Offset delta cap S_max for one plane
		auto compute_plane_bounds = [&](const full_astc_block_decoder& dec, uint32_t plane, float& out_L_lo, float& out_H_hi, float& out_S_max)
		{
			if (!allow_expand)
			{
				out_L_lo = 0.0f; out_H_hi = 1.0f; out_S_max = 1.0f;
				return;
			}
			float t_lo = -0.5f, t_hi = 1.5f;
			float bo_s_cap = 2.0f;
			for (uint32_t p = 0; p < P; p++)
			{
				const uint32_t cem = dec.m_pLog_blk->m_color_endpoint_modes[p];
				const bool has_a = cem_has_alpha(cem);
				const uint32_t nch = has_a ? 4u : 3u;
				for (uint32_t c = 0; c < nch; c++)
				{
					if (dp)
					{
						if ((plane == 1) && (c != ccs)) continue;
						if ((plane == 0) && (c == ccs)) continue;
					}
					const float e0 = (float)dec.m_ep8[p][c][0];
					const float d = (float)(dec.m_ep8[p][c][1] - dec.m_ep8[p][c][0]);
					if (fabsf(d) > 1e-4f)
					{
						float lo_c, hi_c;
						if (d > 0.0f) { lo_c = -e0 / d; hi_c = (255.0f - e0) / d; }
						else { lo_c = (255.0f - e0) / d; hi_c = -e0 / d; }
						if (lo_c > t_lo) t_lo = lo_c;
						if (hi_c < t_hi) t_hi = hi_c;

						if (cem == astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS)
							bo_s_cap = minimum(bo_s_cap, 63.0f / fabsf(d));
						else if ((cem == astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS) ||
							(cem == astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET) ||
							(cem == astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET))
							bo_s_cap = minimum(bo_s_cap, ((d > 0.0f) ? 31.0f : 32.0f) / fabsf(d));
					}
				}
			}
			out_L_lo = minimum(0.0f, t_lo);
			out_H_hi = maximum(1.0f, t_hi);
			out_S_max = maximum(1.0f, minimum(out_H_hi - out_L_lo, bo_s_cap));
		};

		// Helper: extract continuous (w_i, lam_i) for one plane and shortlist top decode_top_k proposals (with upsampled E_infill rerank!)
		auto shortlist_plane_proposals = [&](
			const full_astc_block_decoder& dec,
			uint32_t plane,
			ang_proposal out_top[8],
			float out_w_samples[MAX_BLOCK_PIXELS]) -> uint32_t
		{
			float alpha[MAX_BLOCK_PIXELS];
			if (!build_plane_texel_sensitivity(dec, plane, ctx.m_cw, alpha))
				return 0;

			float L_lo = 0.0f, H_hi = 1.0f, S_max = 1.0f;
			compute_plane_bounds(dec, plane, L_lo, H_hi, S_max);

			const uint8_t* pPart_map = ((P <= 1u) || !dec.m_pPart_map) ? simd::s_zero_part_map : dec.m_pPart_map;

			// Unclamped continuous ideal full-res projections in [L_lo, H_hi]
			float w_tex[MAX_BLOCK_PIXELS];
			for (uint32_t ti = 0; ti < num_pixels; ti++)
			{
				const uint32_t p = (P > 1u) ? (uint32_t)pPart_map[ti] : 0u;
				if (dp && (plane == 1))
				{
					const float e0 = (float)dec.m_ep8[p][ccs][0];
					const float d = (float)(dec.m_ep8[p][ccs][1] - dec.m_ep8[p][ccs][0]);
					w_tex[ti] = (fabsf(d) > EPS_SMALL) ? clampf((ctx.m_ch[ccs][ti] - e0) / d, L_lo, H_hi) : 0.0f;
				}
				else
				{
					float dot = 0.0f, l2 = 0.0f;
					for (uint32_t c = 0; c < 4; c++)
					{
						if (dp && (c == ccs)) continue;
						const float d = (float)(dec.m_ep8[p][c][1] - dec.m_ep8[p][c][0]);
						dot += (ctx.m_ch[c][ti] - (float)dec.m_ep8[p][c][0]) * d * ctx.m_cw_f[c];
						l2 += d * d * ctx.m_cw_f[c];
					}
					w_tex[ti] = (l2 > EPS_SMALL) ? clampf(dot / l2, L_lo, H_hi) : 0.0f;
				}
			}

			float lam_samples[MAX_BLOCK_PIXELS];
			uint32_t M = num_pixels;
			if (!is_upsampling)
			{
				memcpy(out_w_samples, w_tex, sizeof(float) * num_pixels);
				memcpy(lam_samples, alpha, sizeof(float) * num_pixels);
			}
			else
			{
				M = num_grid;
				const bool uniform_D = (P == 1);
				if (uniform_D)
				{
					for (uint32_t g = 0; g < num_grid; g++)
						lam_samples[g] = (geom.m_inv_diag_AtA[g] > 0.0f) ? (1.0f / geom.m_inv_diag_AtA[g]) : 0.0f;
					pseudoinverse_downsample_1ch(ctx.m_bw, ctx.m_bh, gw, gh, w_tex, out_w_samples);
					for (uint32_t g = 0; g < num_grid; g++)
						out_w_samples[g] = clampf(out_w_samples[g], L_lo, H_hi);
				}
				else
				{
					// Exact grid diagonal lambda_g = (A^T D A)_{g,g} + 3-sweep sensitivity-weighted Gauss-Seidel continuous fit
					float w_fill[MAX_BLOCK_PIXELS];
					float w_act_sum = 0.0f, a_act_sum = 0.0f;
					for (uint32_t ti = 0; ti < num_pixels; ti++)
					{
						if (alpha[ti] > 0.0f)
						{
							w_act_sum += alpha[ti] * w_tex[ti];
							a_act_sum += alpha[ti];
						}
					}
					if (!(a_act_sum > 0.0f))
						return 0;
					const float fill_val = w_act_sum / a_act_sum;
					for (uint32_t ti = 0; ti < num_pixels; ti++)
						w_fill[ti] = (alpha[ti] > 0.0f) ? w_tex[ti] : fill_val;

					pseudoinverse_downsample_1ch(ctx.m_bw, ctx.m_bh, gw, gh, w_fill, out_w_samples);
					for (uint32_t g = 0; g < num_grid; g++)
						out_w_samples[g] = clampf(out_w_samples[g], L_lo, H_hi);

					float resid[MAX_BLOCK_PIXELS];
					for (uint32_t ti = 0; ti < num_pixels; ti++)
						resid[ti] = -w_tex[ti];
					for (uint32_t g = 0; g < num_grid; g++)
					{
						const uint32_t s_e = geom.m_inf_ofs[g];
						const uint32_t e_e = geom.m_inf_ofs[g + 1u];
						float lg = 0.0f;
						const float wg = out_w_samples[g];
						for (uint32_t k = s_e; k < e_e; k++)
						{
							const uint32_t ti = geom.m_inf_texel[k];
							const float ae = geom.m_inf_wf[k];
							lg += alpha[ti] * ae * ae;
							resid[ti] += ae * wg;
						}
						lam_samples[g] = lg;
					}
					for (uint32_t sweep = 0; sweep < 3; sweep++)
					{
						for (uint32_t g = 0; g < num_grid; g++)
						{
							if (!(lam_samples[g] > 0.0f))
								continue;
							const uint32_t s_e = geom.m_inf_ofs[g];
							const uint32_t e_e = geom.m_inf_ofs[g + 1u];
							float grad = 0.0f;
							for (uint32_t k = s_e; k < e_e; k++)
							{
								const uint32_t ti = geom.m_inf_texel[k];
								const float ae = geom.m_inf_wf[k];
								grad += alpha[ti] * ae * resid[ti];
							}
							const float step = grad / lam_samples[g];
							if (!std::isfinite(step))
								continue;
							const float old_g = out_w_samples[g];
							const float new_g = clampf(old_g - step, L_lo, H_hi);
							const float dg = new_g - old_g;
							if (fabsf(dg) > 1e-6f)
							{
								out_w_samples[g] = new_g;
								for (uint32_t k = s_e; k < e_e; k++)
									resid[geom.m_inf_texel[k]] += (geom.m_inf_wf[k]) * dg;
							}
						}
					}
				}
			}

			const uint32_t screen_k = is_upsampling ? minimum<uint32_t>(8u, 2u * decode_top_k + 2u) : decode_top_k;
			ang_proposal screened[8];
			const uint32_t num_scr = ang_generate_proposals(
				out_w_samples, lam_samples, M, log_blk.m_weight_ise_range,
				L_lo, H_hi, S_max, max_spans, range_only, screened, screen_k);
			if (num_scr == 0)
				return 0;

			if (!is_upsampling)
			{
				const uint32_t out_n = minimum<uint32_t>(num_scr, decode_top_k);
				for (uint32_t i = 0; i < out_n; i++) out_top[i] = screened[i];
				return out_n;
			}

			// Upsampled full-res infill rerank: quantize grid weights, run exact integer ASTC bilinear upsampling, score against w_tex
			for (uint32_t i = 0; i < num_scr; i++)
			{
				const float L = screened[i].m_L;
				const float S = screened[i].m_S;
				const float inv_S = 1.0f / S;
				uint32_t acc[MAX_BLOCK_PIXELS];
				memset(acc, 0, sizeof(uint32_t) * num_pixels);
				for (uint32_t g = 0; g < num_grid; g++)
				{
					const uint32_t r = ang_nearest_rank(wt, (out_w_samples[g] - L) * inv_S);
					const uint32_t u = (uint32_t)wt.m_u[r];
					if (u == 0) continue;
					const uint32_t s_e = geom.m_inf_ofs[g];
					const uint32_t e_e = geom.m_inf_ofs[g + 1u];
					for (uint32_t k = s_e; k < e_e; k++)
						acc[geom.m_inf_texel[k]] += (uint32_t)geom.m_inf_w16[k] * u;
				}
				float inf_err = 0.0f;
				for (uint32_t ti = 0; ti < num_pixels; ti++)
				{
					if (alpha[ti] <= 0.0f) continue;
					const float up_w = (float)((acc[ti] + 8u) >> 4) * (1.0f / 64.0f);
					const float d = w_tex[ti] - (L + S * up_w);
					inf_err += alpha[ti] * d * d;
				}
				screened[i].m_err = std::isfinite(inf_err) ? inf_err : 1e30f;
			}
			const uint32_t out_n = minimum<uint32_t>(num_scr, decode_top_k);
			basisu::partial_sort(screened, screened + out_n, screened + num_scr,
				[](const ang_proposal& a, const ang_proposal& b)
				{
					if (a.m_err != b.m_err) return a.m_err < b.m_err;
					if (a.m_S != b.m_S) return a.m_S < b.m_S;
					return a.m_L < b.m_L;
				});
			for (uint32_t i = 0; i < out_n; i++) out_top[i] = screened[i];
			return out_n;
		};

		// Helper: evaluate one affine proposal (single plane or joint dual-plane) with full endpoint re-encode + refine_block_fullres
		auto eval_aligned_trial = [&](
			const astc_helpers::log_astc_block& base_blk,
			const full_astc_block_decoder& base_dec,
			bool do_p0, float L0, float S0, const float* pW0,
			bool do_p1, float L1, float S1, const float* pW1,
			astc_helpers::log_astc_block& best_blk,
			double& best_wsse) -> bool
		{
			astc_helpers::log_astc_block trial(base_blk);
			ctx.m_work_units += 4u;
			if (do_p0)
			{
				const float inv_S0 = 1.0f / S0;
				for (uint32_t g = 0; g < num_grid; g++)
					astc_helpers::get_weight(trial, 0, g) = wt.m_rank_to_ise[ang_nearest_rank(wt, (pW0[g] - L0) * inv_S0)];
			}
			if (do_p1)
			{
				const float inv_S1 = 1.0f / S1;
				for (uint32_t g = 0; g < num_grid; g++)
					astc_helpers::get_weight(trial, 1, g) = wt.m_rank_to_ise[ang_nearest_rank(wt, (pW1[g] - L1) * inv_S1)];
			}

			uint32_t ep_ofs = 0;
			const float H0 = L0 + S0, H1 = L1 + S1;
			for (uint32_t p = 0; p < P; p++)
			{
				const uint32_t cem = trial.m_color_endpoint_modes[p];
				const uint32_t nvals = astc_helpers::get_num_cem_values(cem);
				float lo[4], hi[4];
				// Explicitly initialize ALL 4 channels from base_dec so untouched dual-plane channels stay intact (Fix C3)
				for (uint32_t c = 0; c < 4; c++)
				{
					const float e0 = (float)base_dec.m_ep8[p][c][0];
					const float e1 = (float)base_dec.m_ep8[p][c][1];
					const float d = e1 - e0;
					const bool on_p1 = dp && (c == ccs);
					if (on_p1 && do_p1)
					{
						lo[c] = clampf(e0 + L1 * d, 0.0f, 255.0f);
						hi[c] = clampf(e0 + H1 * d, 0.0f, 255.0f);
					}
					else if ((!on_p1) && do_p0)
					{
						lo[c] = clampf(e0 + L0 * d, 0.0f, 255.0f);
						hi[c] = clampf(e0 + H0 * d, 0.0f, 255.0f);
					}
					else
					{
						lo[c] = e0;
						hi[c] = e1;
					}
				}
				if (!encode_cem_endpoints(cem, lo, hi, trial.m_endpoint_ise_range, ctx.m_cw_f, ctx.m_pParams->m_allow_blue_contraction, trial.m_endpoints + ep_ofs))
					return false;
				ep_ofs += nvals;
			}

			full_astc_block_decoder tdec;
			tdec.init(trial, *ctx.m_pBs, ctx.m_is_srgb, pUp, ctx.m_pSimd, ctx.src_u8());
			double trial_wsse = tdec.eval_block_wsse(ctx.m_pSrc_pixels, ctx.m_cw);
			if ((refine_passes > 0) || ctx.m_ecfg.m_use_qcd || ctx.m_ecfg.m_use_weight_polish)
			{
				refine_block_fullres(ctx, trial, pUp, refine_passes, ctx.m_ecfg.m_use_qcd, ctx.m_ecfg.m_use_weight_polish,
					trial_wsse, allow_bo_upgrade, 1u);
			}
			if (trial_wsse < best_wsse)
			{
				best_wsse = trial_wsse;
				best_blk = trial;
				return true;
			}
			return false;
		};

		astc_helpers::log_astc_block best_blk(log_blk);
		double best_wsse = cur_wsse;
		bool accepted = false;
		bool p0_accepted = false;

		// Bind base_dec to immutable baseline log_blk (never to mutable best_blk!)
		full_astc_block_decoder base_dec;
		base_dec.init(log_blk, *ctx.m_pBs, ctx.m_is_srgb, pUp, ctx.m_pSimd, ctx.src_u8());

		// Plane 0 alignment
		ang_proposal top0[8];
		float w0_samples[MAX_BLOCK_PIXELS];
		const uint32_t n0 = shortlist_plane_proposals(base_dec, 0, top0, w0_samples);
		for (uint32_t i = 0; i < n0; i++)
		{
			if (eval_aligned_trial(log_blk, base_dec, true, top0[i].m_L, top0[i].m_S, w0_samples,
				false, 0.0f, 1.0f, nullptr, best_blk, best_wsse))
			{
				accepted = true;
				p0_accepted = true;
			}
		}

		if (dp && (best_wsse > 0.0))
		{
			// Re-init decoder from current best after Plane 0 before aligning Plane 1 (Fix C3)
			astc_helpers::log_astc_block after_p0_blk(best_blk);
			full_astc_block_decoder p1_dec;
			p1_dec.init(after_p0_blk, *ctx.m_pBs, ctx.m_is_srgb, pUp, ctx.m_pSimd, ctx.src_u8());

			ang_proposal top1[8];
			float w1_samples[MAX_BLOCK_PIXELS];
			const uint32_t n1 = shortlist_plane_proposals(p1_dec, 1, top1, w1_samples);
			for (uint32_t i = 0; i < n1; i++)
			{
				if (eval_aligned_trial(after_p0_blk, p1_dec, false, 0.0f, 1.0f, nullptr,
					true, top1[i].m_L, top1[i].m_S, w1_samples, best_blk, best_wsse))
					accepted = true;
			}

			// Optional joint top-1 Plane 0 + top-1 Plane 1 trial from original baseline log_blk
			if ((n0 > 0) && (best_wsse > 0.0))
			{
				ang_proposal top1_orig[8];
				float w1_orig[MAX_BLOCK_PIXELS];
				const uint32_t n1o = p0_accepted ? shortlist_plane_proposals(base_dec, 1, top1_orig, w1_orig) : n1;
				const ang_proposal& j1 = p0_accepted ? top1_orig[0] : top1[0];
				const float* pW1_j = p0_accepted ? w1_orig : w1_samples;
				if (n1o > 0)
				{
					if (eval_aligned_trial(log_blk, base_dec, true, top0[0].m_L, top0[0].m_S, w0_samples,
						true, j1.m_L, j1.m_S, pW1_j, best_blk, best_wsse))
						accepted = true;
				}
			}
		}

		if (accepted)
		{
			log_blk = best_blk;
			cur_wsse = best_wsse;
		}
		return accepted;
	}

	//----------------------------------------------------------------------------------------------------
	// Stage A: Single-Subset Search (Analytical Shortlist + Pseudoinverse Grid-Space Fit)
	//----------------------------------------------------------------------------------------------------

	struct sp_candidate_cfg
	{
		uint8_t m_gw, m_gh;
		uint8_t m_w_ise, m_ep_ise;
		uint8_t m_cem;
		uint8_t m_dp;
		uint8_t m_ccs;
		float m_est_wsse;
		float m_airtight_slam;
	};

	struct sp_grid_cache
	{
		struct entry
		{
			uint8_t m_gw, m_gh;
			bool m_has_sc;
			uint32_t m_pca_mask;
			shared_cov4 m_sc;
			float m_pca_lo[12][4];
			float m_pca_hi[12][4];
			float m_pca_slam[12];
			float m_ch[4][MAX_BLOCK_PIXELS_PAD];
		};
		entry m_entries[16];
		uint32_t m_count;
		uint32_t m_next_evict;

		inline void reset()
		{
			m_count = 0;
			m_next_evict = 0;
		}

		entry* get_or_build_entry(const block_context& ctx, uint32_t gw, uint32_t gh)
		{
			if ((gw == ctx.m_bw) && (gh == ctx.m_bh))
				return nullptr;

			for (uint32_t i = 0; i < m_count; i++)
			{
				if ((m_entries[i].m_gw == gw) && (m_entries[i].m_gh == gh))
					return &m_entries[i];
			}

			uint32_t slot;
			if (m_count < 16u)
			{
				slot = m_count++;
			}
			else
			{
				slot = m_next_evict;
				m_next_evict = (m_next_evict + 1u) & 15u;
			}
			entry& e = m_entries[slot];
			e.m_gw = (uint8_t)gw;
			e.m_gh = (uint8_t)gh;
			e.m_has_sc = false;
			e.m_pca_mask = 0;

			float tmp[4][MAX_GRID_WEIGHTS];
			const uint32_t n = gw * gh;
			pseudoinverse_downsample_rgba(ctx.m_bw, ctx.m_bh, gw, gh, ctx.m_ch, tmp, ctx.m_has_alpha ? 4u : 3u, ctx.m_pSimd);
			// Clamp Gibbs ringing strictly to the legal LDR endpoint gamut [0, 255] (NOT chan_min/max +- 8:
			// interior bilinear grid points like 3->4 middle column are sampled at <= 11/16 and legitimately
			// overshoot pixel min/max by up to 31% of span!).
			for (uint32_t c = 0; c < 4; c++)
			{
				for (uint32_t i = 0; i < n; i++)
					e.m_ch[c][i] = clampf(tmp[c][i], 0.0f, 255.0f);
			}
			return &e;
		}
	};

	struct luma_score { float m_err; uint16_t m_idx; };
	struct s2_score { float m_wsse; uint16_t m_s1_rank; uint16_t m_idx; };

	// Reusable per-worker heap scratch (~64 KB total; keeps worst-case worker call stack ~34 KB total
	// while retaining all 16 sp_grid_cache slots with zero per-block heap allocations inside compress_image).
	struct block_scratch
	{
		block_context m_ctx;

		struct stage_a_bufs
		{
			sp_grid_cache m_grid_cache;
			sp_candidate_cfg m_shortlist[256];
			sp_candidate_cfg m_sp_list[128];
			sp_candidate_cfg m_dp_list[128];
			astc_helpers::log_astc_block m_top_blks[16];
		};
		struct part_bufs
		{
			uint16_t m_mask_top[24][256];
			s2_score m_s2[288];
			s2_score m_s2_dp[288];
			uint8_t m_dists[NUM_PARTITION_PATTERNS + 32u];
			uint8_t m_seen[NUM_PARTITION_PATTERNS];
			uint8_t m_picked[NUM_PARTITION_PATTERNS];
		};
		struct luma_bufs
		{
			luma_score m_s_var[NUM_PARTITION_PATTERNS];
			luma_score m_s_bi[NUM_PARTITION_PATTERNS];
			luma_score m_s_tri[NUM_PARTITION_PATTERNS];
			uint8_t m_picked[NUM_PARTITION_PATTERNS];
		};
		enum active_phase_t : uint8_t
		{
			cPhaseNone = 0,
			cPhaseStageA = 1,
			cPhasePart = 2,
			cPhaseLuma = 3
		};

		template <typename T, active_phase_t Phase>
		struct phase_scope
		{
			T* m_p;
#if BASISU_DEBUG_CHECKS
			block_scratch* m_pOwner;
			phase_scope(block_scratch* pOwner, T* p) : m_p(p), m_pOwner(pOwner) {}
			~phase_scope()
			{
				assert(m_pOwner->m_active_phase == Phase);
				m_pOwner->m_active_phase = cPhaseNone;
#if defined(BASISU_ASTCG_POISON_SCRATCH) && BASISU_ASTCG_POISON_SCRATCH
				memset(&m_pOwner->m_u, 0xFF, sizeof(m_pOwner->m_u));
#endif
			}
			T& get() const
			{
				assert(m_pOwner->m_active_phase == Phase);
				return *m_p;
			}
#else
			explicit phase_scope(T* p) : m_p(p) {}
			~phase_scope() = default;
			T& get() const { return *m_p; }
#endif
			phase_scope(const phase_scope&) = delete;
			phase_scope& operator=(const phase_scope&) = delete;
			phase_scope(phase_scope&&) = delete;
			phase_scope& operator=(phase_scope&&) = delete;
		};

		block_scratch() = default;
#if BASISU_DEBUG_CHECKS
		~block_scratch() { assert(m_active_phase == cPhaseNone); }
#else
		~block_scratch() = default;
#endif
		block_scratch(const block_scratch&) = delete;
		block_scratch& operator=(const block_scratch&) = delete;
		block_scratch(block_scratch&&) = delete;
		block_scratch& operator=(block_scratch&&) = delete;

		phase_scope<stage_a_bufs, cPhaseStageA> activate_stage_a()
		{
#if BASISU_DEBUG_CHECKS
			assert(m_active_phase == cPhaseNone);
			m_active_phase = cPhaseStageA;
#if defined(BASISU_ASTCG_POISON_SCRATCH) && BASISU_ASTCG_POISON_SCRATCH
			memset(&m_u, 0xFF, sizeof(m_u));
#endif
			return phase_scope<stage_a_bufs, cPhaseStageA>(this, ::new (static_cast<void*>(&m_u.m_stage_a)) stage_a_bufs);
#else
			return phase_scope<stage_a_bufs, cPhaseStageA>(::new (static_cast<void*>(&m_u.m_stage_a)) stage_a_bufs);
#endif
		}

		phase_scope<part_bufs, cPhasePart> activate_part()
		{
#if BASISU_DEBUG_CHECKS
			assert(m_active_phase == cPhaseNone);
			m_active_phase = cPhasePart;
#if defined(BASISU_ASTCG_POISON_SCRATCH) && BASISU_ASTCG_POISON_SCRATCH
			memset(&m_u, 0xFF, sizeof(m_u));
#endif
			return phase_scope<part_bufs, cPhasePart>(this, ::new (static_cast<void*>(&m_u.m_part)) part_bufs);
#else
			return phase_scope<part_bufs, cPhasePart>(::new (static_cast<void*>(&m_u.m_part)) part_bufs);
#endif
		}

		phase_scope<luma_bufs, cPhaseLuma> activate_luma()
		{
#if BASISU_DEBUG_CHECKS
			assert(m_active_phase == cPhaseNone);
			m_active_phase = cPhaseLuma;
#if defined(BASISU_ASTCG_POISON_SCRATCH) && BASISU_ASTCG_POISON_SCRATCH
			memset(&m_u, 0xFF, sizeof(m_u));
#endif
			return phase_scope<luma_bufs, cPhaseLuma>(this, ::new (static_cast<void*>(&m_u.m_luma)) luma_bufs);
#else
			return phase_scope<luma_bufs, cPhaseLuma>(::new (static_cast<void*>(&m_u.m_luma)) luma_bufs);
#endif
		}

	private:
#if BASISU_DEBUG_CHECKS
		active_phase_t m_active_phase = cPhaseNone;
#endif
		union phase_union
		{
			stage_a_bufs m_stage_a;
			part_bufs m_part;
			luma_bufs m_luma;
		} m_u;
	};
	static_assert(std::is_trivially_constructible<block_scratch::stage_a_bufs>::value && std::is_trivially_destructible<block_scratch::stage_a_bufs>::value, "stage_a_bufs must be trivial");
	static_assert(std::is_trivially_constructible<block_scratch::part_bufs>::value && std::is_trivially_destructible<block_scratch::part_bufs>::value, "part_bufs must be trivial");
	static_assert(std::is_trivially_constructible<block_scratch::luma_bufs>::value && std::is_trivially_destructible<block_scratch::luma_bufs>::value, "luma_bufs must be trivial");

	static bool encode_single_subset_config(
		block_context& ctx,
		sp_grid_cache& grid_cache,
		const sp_candidate_cfg& cfg,
		astc_helpers::log_astc_block& out_blk,
		double& out_wsse)
	{
		out_blk.clear();
		out_blk.m_grid_width = cfg.m_gw;
		out_blk.m_grid_height = cfg.m_gh;
		out_blk.m_weight_ise_range = cfg.m_w_ise;
		out_blk.m_endpoint_ise_range = cfg.m_ep_ise;
		out_blk.m_dual_plane = (cfg.m_dp != 0);
		out_blk.m_color_component_selector = cfg.m_dp ? cfg.m_ccs : 0u;
		out_blk.m_num_partitions = 1;
		out_blk.m_partition_id = 0;
		out_blk.m_color_endpoint_modes[0] = cfg.m_cem;

		const uint32_t num_grid = (uint32_t)cfg.m_gw * (uint32_t)cfg.m_gh;
		const bool dp = (cfg.m_dp != 0);
		const uint32_t ccs = cfg.m_ccs;
		const uint32_t cem = cfg.m_cem;

		// 1. Cached separable 1D Moore-Penrose pseudoinverse downsampling to weight grid
		sp_grid_cache::entry* pGrid_entry = grid_cache.get_or_build_entry(ctx, cfg.m_gw, cfg.m_gh);
		const float (*grid_ch_full)[MAX_BLOCK_PIXELS_PAD] = pGrid_entry ? pGrid_entry->m_ch : ctx.m_ch;
		auto get_grid_sc = [&]() -> const shared_cov4&
		{
			if (!pGrid_entry)
				return ctx.m_fullres_sc;
			if (!pGrid_entry->m_has_sc)
			{
				pGrid_entry->m_sc.build(pGrid_entry->m_ch, num_grid, nullptr, ctx.m_cw_sqrt, ctx.m_pSimd);
				pGrid_entry->m_has_sc = true;
			}
			return pGrid_entry->m_sc;
		};

		// 2. Compute initial endpoints in grid space (with exact alpha correlation polarity for CEM 4 / CEM 10!)
		float lo[4] = { 0, 0, 0, 255.0f }, hi[4] = { 0, 0, 0, 255.0f };
		const bool has_a = cem_has_alpha(cem);
		const uint32_t base_mask = has_a ? 0xFu : 0x7u;
		const uint32_t mask0 = dp ? (base_mask & ~(1u << ccs)) : base_mask;

		if (cem_is_lum(cem))
		{
			if (dp && (ccs < 3u))
			{
				// Dual-plane LUM / LUM_ALPHA with RGB ccs in {0, 1, 2}: coupled pair (ca, cb) + optional A on plane 0, ccs on plane 1.
				// Both planes share the same [L0, L1] endpoint interval, so initialize [L0, L1] to span both L_ab and ch[ccs].
				const uint32_t ca = (ccs == 0u) ? 1u : 0u;
				const uint32_t cb = (ccs == 2u) ? 1u : 2u;
				const float wa = ctx.m_cw_f[ca], wb = ctx.m_cw_f[cb];
				const float wab = wa + wb;
				const float inv_wab = (wab > 0.0f) ? (1.0f / wab) : 0.5f;
				float l_ab_buf[MAX_BLOCK_PIXELS];
				float lmin = 255.0f, lmax = 0.0f;
				for (uint32_t i = 0; i < num_grid; i++)
				{
					const float l_ab = clampf((wab > 0.0f) ? ((grid_ch_full[ca][i] * wa + grid_ch_full[cb][i] * wb) * inv_wab) : (0.5f * (grid_ch_full[ca][i] + grid_ch_full[cb][i])), 0.0f, 255.0f);
					const float v_ccs = clampf(grid_ch_full[ccs][i], 0.0f, 255.0f);
					l_ab_buf[i] = l_ab;
					if (l_ab < lmin) lmin = l_ab;
					if (l_ab > lmax) lmax = l_ab;
					if (v_ccs < lmin) lmin = v_ccs;
					if (v_ccs > lmax) lmax = v_ccs;
				}
				lo[0] = lo[1] = lo[2] = lmin;
				hi[0] = hi[1] = hi[2] = lmax;
				if (has_a)
				{
					const float lspan = lmax - lmin;
					if (lspan > EPS_SMALL)
					{
						float t_ab[MAX_BLOCK_PIXELS];
						const float inv_lspan = 1.0f / lspan;
						for (uint32_t i = 0; i < num_grid; i++)
							t_ab[i] = clampf((l_ab_buf[i] - lmin) * inv_lspan, 0.0f, 1.0f);
						solve_1d_ls_endpoints(grid_ch_full[3], t_ab, num_grid, nullptr, lo[3], hi[3], ctx.m_pSimd);
					}
					else
					{
						float amin = 255.0f, amax = 0.0f;
						for (uint32_t i = 0; i < num_grid; i++)
						{
							const float a = clampf(grid_ch_full[3][i], 0.0f, 255.0f);
							if (a < amin) amin = a;
							if (a > amax) amax = a;
						}
						lo[3] = amin;
						hi[3] = amax;
					}
				}
			}
			else
			{
				const float inv_wrgb = 1.0f / ctx.m_cw_sum_rgb;
				float lmin = 255.0f, lmax = 0.0f;
				for (uint32_t i = 0; i < num_grid; i++)
				{
					const float l = clampf((grid_ch_full[0][i] * ctx.m_cw_f[0] + grid_ch_full[1][i] * ctx.m_cw_f[1] + grid_ch_full[2][i] * ctx.m_cw_f[2]) * inv_wrgb, 0.0f, 255.0f);
					if (l < lmin) lmin = l;
					if (l > lmax) lmax = l;
				}
				lo[0] = lo[1] = lo[2] = lmin;
				hi[0] = hi[1] = hi[2] = lmax;
				if (has_a)
				{
					if (dp && (ccs == 3))
					{
						float amin = 255.0f, amax = 0.0f;
						for (uint32_t i = 0; i < num_grid; i++)
						{
							const float a = clampf(grid_ch_full[3][i], 0.0f, 255.0f);
							if (a < amin) amin = a;
							if (a > amax) amax = a;
						}
						lo[3] = amin;
						hi[3] = amax;
					}
					else
					{
						// Single-plane LA: exact 2D (L, A) PCA directly from shared_cov4 (no lum_buf copy!)
						float la_l0, la_l1, la_a0, la_a1, la_slam;
						fit_la_pca_from_shared_cov(get_grid_sc(), grid_ch_full, num_grid, nullptr, ctx.m_cw_f, ctx.m_cw_sqrt,
							ctx.m_cw_sum_rgb, la_l0, la_l1, la_a0, la_a1, la_slam);
						lo[0] = lo[1] = lo[2] = la_l0;
						hi[0] = hi[1] = hi[2] = la_l1;
						lo[3] = la_a0;
						hi[3] = la_a1;
					}
				}
			}
		}
		else
		{
			const bool is_bs = cem_is_base_scale(cem);
			const uint32_t fit_mask = is_bs ? (mask0 & 0x7u) : mask0;
			const int cache_slot = get_pca_cache_slot(is_bs, fit_mask);
			uint32_t& pca_mask_ref = pGrid_entry ? pGrid_entry->m_pca_mask : ctx.m_fullres_pca_mask;
			float (*pca_lo_arr)[4] = pGrid_entry ? pGrid_entry->m_pca_lo : ctx.m_fullres_pca_lo;
			float (*pca_hi_arr)[4] = pGrid_entry ? pGrid_entry->m_pca_hi : ctx.m_fullres_pca_hi;
			float* pca_slam_arr = pGrid_entry ? pGrid_entry->m_pca_slam : ctx.m_fullres_pca_slam;
			float pfit_slam = 0.0f;
			if ((cache_slot >= 0) && ((pca_mask_ref & (1u << (uint32_t)cache_slot)) != 0u))
			{
				memcpy(lo, pca_lo_arr[cache_slot], sizeof(float) * 4u);
				memcpy(hi, pca_hi_arr[cache_slot], sizeof(float) * 4u);
				pfit_slam = pca_slam_arr[cache_slot];
			}
			else
			{
				pca_fit_result pfit;
				fit_pca_from_shared_cov(get_grid_sc(), grid_ch_full, num_grid, nullptr, ctx.m_cw_sqrt,
					fit_mask, is_bs, pfit, false, ctx.m_pSimd);
				memcpy(lo, pfit.m_lo, sizeof(float) * 4u);
				memcpy(hi, pfit.m_hi, sizeof(float) * 4u);
				pfit_slam = pfit.m_slam_wsse;
				if (cache_slot >= 0)
				{
					memcpy(pca_lo_arr[cache_slot], lo, sizeof(float) * 4u);
					memcpy(pca_hi_arr[cache_slot], hi, sizeof(float) * 4u);
					pca_slam_arr[cache_slot] = pfit_slam;
					pca_mask_ref |= (1u << (uint32_t)cache_slot);
				}
			}
			if ((cem == astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A) && (!dp || (ccs != 3)))
			{
				// Fit alpha endpoints by 1D LS against RGB projection t, OR alpha-driven endpoints when alpha dominates variance!
				// Note: Base+Scale PCA ran zero_centered=true; compute actual RGB mean directly.
				float rgb_mean_sum[3] = { 0.0f, 0.0f, 0.0f };
				float amin = 255.0f, amax = 0.0f;
				for (uint32_t i = 0; i < num_grid; i++)
				{
					for (uint32_t c = 0; c < 3; c++)
						rgb_mean_sum[c] += grid_ch_full[c][i];
					const float a = clampf(grid_ch_full[3][i], 0.0f, 255.0f);
					if (a < amin) amin = a;
					if (a > amax) amax = a;
				}
				const float inv_ng = 1.0f / (float)num_grid;
				float rgb_mean[3];
				for (uint32_t c = 0; c < 3; c++)
					rgb_mean[c] = clampf(rgb_mean_sum[c] * inv_ng, 0.0f, 255.0f);

				const float pfit_span[3] = { hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2] };
				float dlen2 = 0.0f;
				for (uint32_t c = 0; c < 3; c++)
					if (!dp || (c != ccs))
						dlen2 += ctx.m_cw_f[c] * pfit_span[c] * pfit_span[c];

				bool use_alpha_seed = (dlen2 <= EPS_SMALL);
				float ls_a0 = amin, ls_a1 = amax;
				if (!use_alpha_seed)
				{
					float t_rgb[MAX_BLOCK_PIXELS];
					const float inv_d = 1.0f / dlen2;
					for (uint32_t i = 0; i < num_grid; i++)
					{
						float dot = 0.0f;
						for (uint32_t c = 0; c < 3; c++)
							if (!dp || (c != ccs))
								dot += ctx.m_cw_f[c] * (grid_ch_full[c][i] - lo[c]) * pfit_span[c];
						t_rgb[i] = clampf(dot * inv_d, 0.0f, 1.0f);
					}
					solve_1d_ls_endpoints(grid_ch_full[3], t_rgb, num_grid, nullptr, ls_a0, ls_a1, ctx.m_pSimd);
					if ((amax - amin > 0.5f) && (ctx.m_cw_f[3] * ctx.m_chan_var[3] > (ctx.m_total_wvar / (float)ctx.m_num_pixels) * 0.4f))
					{
						float a_err = 0.0f, rgb_mean_sse = 0.0f;
						const float da_span = ls_a1 - ls_a0;
						for (uint32_t i = 0; i < num_grid; i++)
						{
							const float da = (ls_a0 + da_span * t_rgb[i]) - grid_ch_full[3][i];
							a_err += ctx.m_cw_f[3] * da * da;
							for (uint32_t c = 0; c < 3; c++)
							{
								if (dp && (c == ccs)) continue;
								const float dr = grid_ch_full[c][i] - rgb_mean[c];
								rgb_mean_sse += ctx.m_cw_f[c] * dr * dr;
							}
						}
						if (rgb_mean_sse < pfit_slam + a_err)
							use_alpha_seed = true;
					}
				}
				if (use_alpha_seed)
				{
					for (uint32_t c = 0; c < 3; c++)
						if (!dp || (c != ccs))
							lo[c] = hi[c] = rgb_mean[c];
					lo[3] = amin;
					hi[3] = amax;
				}
				else
				{
					lo[3] = ls_a0;
					hi[3] = ls_a1;
				}
			}
			if (dp)
			{
				float cmin = 255.0f, cmax = 0.0f;
				for (uint32_t i = 0; i < num_grid; i++)
				{
					const float v = clampf(grid_ch_full[ccs][i], 0.0f, 255.0f);
					if (v < cmin) cmin = v;
					if (v > cmax) cmax = v;
				}
				lo[ccs] = cmin;
				hi[ccs] = cmax;
			}
			// Guarantee non-inverted RGB sum for direct CEMs (weighted_pca_fit already ensures plane-0 RGB sum >= 0)
			if (!cem_is_base_scale(cem) && ((hi[0] + hi[1] + hi[2]) < (lo[0] + lo[1] + lo[2])))
			{
				for (uint32_t c = 0; c < 4; c++)
					if (!dp || (c != ccs))
						std::swap(lo[c], hi[c]);
			}
		}

		// 3. Encode initial endpoints + alternate LS endpoint/weight refinement in grid space
		const auto& wtab = astc_helpers::g_dequant_tables.get_weight_tab(cfg.m_w_ise);
		const auto& ep_tab = astc_helpers::g_dequant_tables.get_endpoint_tab(cfg.m_ep_ise);
		const uint32_t nvals = astc_helpers::get_num_cem_values(cem);
		const uint32_t num_iters = ctx.m_ecfg.m_ls_iters_grid;

		float init_lo[4], init_hi[4];
		memcpy(init_lo, lo, sizeof(lo));
		memcpy(init_hi, hi, sizeof(hi));

		auto run_grid_fit = [&](uint32_t fit_cem, const float start_lo[4], const float start_hi[4],
			astc_helpers::log_astc_block& fit_blk, double& fit_wsse, float out_lo[4], float out_hi[4]) -> bool
		{
			fit_blk.m_color_endpoint_modes[0] = (uint8_t)fit_cem;
			memcpy(out_lo, start_lo, sizeof(float) * 4u);
			memcpy(out_hi, start_hi, sizeof(float) * 4u);

			if (!encode_cem_endpoints_or_reduced_seed(fit_cem, out_lo, out_hi, cfg.m_ep_ise, ctx.m_cw_f, ctx.m_pParams->m_allow_blue_contraction, fit_blk.m_endpoints))
				return false;

			float gw0[MAX_BLOCK_PIXELS], gw1[MAX_BLOCK_PIXELS];
			float t0[MAX_BLOCK_PIXELS], t1[MAX_BLOCK_PIXELS];

			for (uint32_t iter = 0; iter <= num_iters; iter++)
			{
				uint8_t deq[8];
				for (uint32_t i = 0; i < nvals; i++)
					deq[i] = ep_tab.m_ISE_to_val[fit_blk.m_endpoints[i]];

				int ep8[MAX_PARTITIONS][4][2];
				astc_helpers::decode_endpoint(fit_cem, ep8[0], deq);

				compute_ideal_fullres_weights(num_grid, 1, nullptr, dp, ccs, ep8, grid_ch_full, ctx.m_cw_f, gw0, gw1, ctx.m_pSimd);

				const float* pIse_t = s_weight_ise_to_t[cfg.m_w_ise];
				if (!dp)
				{
					for (uint32_t i = 0; i < num_grid; i++)
					{
						const uint8_t ise0 = wtab.m_val_to_ise[round_clamp_i(gw0[i], 0, 64)];
						fit_blk.m_weights[i] = ise0;
						t0[i] = pIse_t[ise0];
					}
				}
				else
				{
					for (uint32_t i = 0; i < num_grid; i++)
					{
						const uint8_t ise0 = wtab.m_val_to_ise[round_clamp_i(gw0[i], 0, 64)];
						const uint8_t ise1 = wtab.m_val_to_ise[round_clamp_i(gw1[i], 0, 64)];
						fit_blk.m_weights[i * 2u] = ise0;
						fit_blk.m_weights[i * 2u + 1u] = ise1;
						t0[i] = pIse_t[ise0];
						t1[i] = pIse_t[ise1];
					}
				}

				if (iter < num_iters)
				{
					float nlo[4], nhi[4];
					refine_subset_endpoints_ls(
						fit_cem, dp, ccs, grid_ch_full, t0, dp ? t1 : nullptr,
						num_grid, nullptr, ctx.m_cw_f, nlo, nhi, ctx.m_pSimd);
					bool flipped = false;
					if ((!cem_is_base_scale(fit_cem)) && (!dp) &&
						((nhi[0] + nhi[1] + nhi[2]) < (nlo[0] + nlo[1] + nlo[2])))
					{
						for (uint32_t c = 0; c < 4; c++) std::swap(nlo[c], nhi[c]);
						flipped = true;
					}
					uint8_t cand_ep[8];
					if (!encode_cem_endpoints(fit_cem, nlo, nhi, cfg.m_ep_ise, ctx.m_cw_f, ctx.m_pParams->m_allow_blue_contraction, cand_ep))
						break;
					if ((!flipped) && (memcmp(fit_blk.m_endpoints, cand_ep, nvals) == 0))
					{
						memcpy(out_lo, nlo, sizeof(float) * 4u);
						memcpy(out_hi, nhi, sizeof(float) * 4u);
						break;
					}

					uint8_t cand_deq[8];
					for (uint32_t i = 0; i < nvals; i++)
						cand_deq[i] = ep_tab.m_ISE_to_val[cand_ep[i]];
					int cand_ep8[4][2];
					astc_helpers::decode_endpoint(fit_cem, cand_ep8, cand_deq);

					auto eval_grid_wsse = [&](const int dec_ep[4][2], bool flip_t0) -> float
					{
						const float e0[4] = { (float)dec_ep[0][0], (float)dec_ep[1][0], (float)dec_ep[2][0], (float)dec_ep[3][0] };
						const float ed[4] = {
							(float)(dec_ep[0][1] - dec_ep[0][0]),
							(float)(dec_ep[1][1] - dec_ep[1][0]),
							(float)(dec_ep[2][1] - dec_ep[2][0]),
							(float)(dec_ep[3][1] - dec_ep[3][0])
						};
						return ctx.m_pSimd->m_eval_grid_wsse(num_grid, grid_ch_full, t0, dp ? t1 : nullptr, dp, ccs, flip_t0, e0, ed, ctx.m_cw_f);
					};

					const float cur_err = eval_grid_wsse(ep8[0], false);
					const float cand_err = eval_grid_wsse(cand_ep8, flipped);
					if (cand_err <= cur_err)
					{
						memcpy(out_lo, nlo, sizeof(float) * 4u);
						memcpy(out_hi, nhi, sizeof(float) * 4u);
						memcpy(fit_blk.m_endpoints, cand_ep, nvals);
					}
					else
					{
						break;
					}
				}
			}

			// 4. Evaluate exact full-res block WSSE
			full_astc_block_decoder fdec;
			fdec.init(fit_blk, *ctx.m_pBs, ctx.m_is_srgb, nullptr, ctx.m_pSimd, ctx.src_u8());
			fit_wsse = fdec.eval_block_wsse(ctx.m_pSrc_pixels, ctx.m_cw);

			// For downsampled grids (gw < bw || gh < bh), run 1 fast full-res upsampled LS endpoint refit
			// to eliminate any pseudoinverse endpoint bias before ranking (skip on 4x4 e1 const-alpha/RGBA where full-res dominates).
			if (fdec.m_is_upsampling && ((ctx.m_pParams->m_effort >= 2) || ((ctx.m_pParams->m_effort >= 1) && ((!ctx.m_has_alpha) || (ctx.m_num_pixels > 16u)))))
			{
				uint8_t w0_u8[MAX_BLOCK_PIXELS_PAD], w1_u8[MAX_BLOCK_PIXELS_PAD];
				fdec.upsample_weights(w0_u8, w1_u8);
				float ft0[MAX_BLOCK_PIXELS], ft1[MAX_BLOCK_PIXELS];
				for (uint32_t i = 0; i < ctx.m_num_pixels; i++)
				{
					ft0[i] = (float)w0_u8[i] * (1.0f / 64.0f);
					if (dp) ft1[i] = (float)w1_u8[i] * (1.0f / 64.0f);
				}
				float nlo[4], nhi[4];
				refine_subset_endpoints_ls(fit_cem, dp, ccs, ctx.m_ch, ft0, dp ? ft1 : nullptr,
					ctx.m_num_pixels, nullptr, ctx.m_cw_f, nlo, nhi, ctx.m_pSimd);

				astc_helpers::log_astc_block ep_trial(fit_blk);
				bool flipped = false;
				if ((!cem_is_base_scale(fit_cem)) && (!dp) &&
					((nhi[0] + nhi[1] + nhi[2]) < (nlo[0] + nlo[1] + nlo[2])))
				{
					for (uint32_t c = 0; c < 4; c++) std::swap(nlo[c], nhi[c]);
					for (uint32_t g = 0; g < num_grid; g++)
					{
						const uint32_t v = wtab.m_ISE_to_val[astc_helpers::get_weight(ep_trial, 0, g)];
						astc_helpers::get_weight(ep_trial, 0, g) = wtab.m_val_to_ise[64u - v];
					}
					flipped = true;
				}
				if (encode_cem_endpoints(fit_cem, nlo, nhi, cfg.m_ep_ise, ctx.m_cw_f, ctx.m_pParams->m_allow_blue_contraction, ep_trial.m_endpoints))
				{
					full_astc_block_decoder tdec;
					tdec.init(ep_trial, *ctx.m_pBs, ctx.m_is_srgb, nullptr, ctx.m_pSimd, ctx.src_u8());
					const double err = flipped
						? tdec.eval_block_wsse(ctx.m_pSrc_pixels, ctx.m_cw)
						: tdec.eval_wsse_with_weights(w0_u8, w1_u8, ctx.m_pSrc_pixels, ctx.m_cw);
					if (err < fit_wsse)
					{
						fit_wsse = err;
						fit_blk = ep_trial;
						memcpy(out_lo, nlo, sizeof(float) * 4u);
						memcpy(out_hi, nhi, sizeof(float) * 4u);
					}
				}
			}
			return true;
		};

		// Direct Base+Offset fit on narrow-span sub-256-level blocks from uncorrupted PCA endpoints:
		// At e2..e4, run bo_cem directly as the single fit (avoids double run_grid_fit cost on every Stage-A candidate!);
		// at e5..e10, keep dual fit (direct + bo_cem) for bit-exact maximum quality.
		const uint32_t bo_cem = (ctx.m_ecfg.m_use_base_ofs && (cfg.m_ep_ise < astc_helpers::BISE_256_LEVELS))
			? get_base_ofs_cem(ctx, cem)
			: cem;
		const bool can_direct_bo = (bo_cem != cem) && endpoints_fit_base_ofs_range(cem, init_lo, init_hi);
		if (can_direct_bo && (ctx.m_pParams->m_effort <= 4u))
		{
			if (!run_grid_fit(bo_cem, init_lo, init_hi, out_blk, out_wsse, lo, hi))
			{
				if (!run_grid_fit(cem, init_lo, init_hi, out_blk, out_wsse, lo, hi))
					return false;
			}
			return true;
		}

		if (!run_grid_fit(cem, init_lo, init_hi, out_blk, out_wsse, lo, hi))
			return false;

		if ((out_wsse > 0.0) && ctx.m_ecfg.m_use_base_ofs && (cfg.m_ep_ise < astc_helpers::BISE_256_LEVELS))
		{
			if (can_direct_bo)
			{
				astc_helpers::log_astc_block bo_blk(out_blk);
				double bo_wsse = 1e30;
				float bo_lo[4], bo_hi[4];
				if (run_grid_fit(bo_cem, init_lo, init_hi, bo_blk, bo_wsse, bo_lo, bo_hi) && (bo_wsse < out_wsse))
				{
					out_blk = bo_blk;
					out_wsse = bo_wsse;
					memcpy(lo, bo_lo, sizeof(lo));
					memcpy(hi, bo_hi, sizeof(hi));
				}
			}
			// Fallback upgrade check if Direct CEM still won (e.g. LS shrunk span into base+offset range)
			if (out_blk.m_color_endpoint_modes[0] == cem)
			{
				full_astc_block_decoder dec;
				dec.init(out_blk, *ctx.m_pBs, ctx.m_is_srgb, nullptr, ctx.m_pSimd, ctx.src_u8());
				float slo[MAX_PARTITIONS][4], shi[MAX_PARTITIONS][4];
				memcpy(slo[0], lo, sizeof(lo));
				memcpy(shi[0], hi, sizeof(hi));
				upgrade_base_offset_cems(ctx, out_blk, dec, nullptr, slo, shi, out_wsse);
			}
		}
		return true;
	}

	static ASTCG_NOINLINE void run_single_subset_search(block_scratch& scratch)
	{
		block_context& ctx = scratch.m_ctx;
		if (ctx.m_allowed_cem_mask == 0)
			return;

		const block_size_tables& bs = *ctx.m_pBs;
		const uint32_t max_cands = ctx.m_ecfg.m_sp_max_candidates;

		auto sa_scope = scratch.activate_stage_a();
		auto& sa = sa_scope.get();
		sp_candidate_cfg* shortlist = sa.m_shortlist;
		uint32_t num_shortlist = 0;
		const uint32_t cap = minimum<uint32_t>(max_cands, 128u);

		auto insert_into_list = [](sp_candidate_cfg* pList, uint32_t& count, uint32_t list_cap, const sp_candidate_cfg& c)
		{
			if (!std::isfinite(c.m_est_wsse))
				return;
			if (count < list_cap)
			{
				uint32_t pos = count++;
				while ((pos > 0) && (c.m_est_wsse < pList[pos - 1].m_est_wsse))
				{
					pList[pos] = pList[pos - 1];
					pos--;
				}
				pList[pos] = c;
			}
			else if (c.m_est_wsse < pList[list_cap - 1].m_est_wsse)
			{
				uint32_t pos = list_cap - 1;
				while ((pos > 0) && (c.m_est_wsse < pList[pos - 1].m_est_wsse))
				{
					pList[pos] = pList[pos - 1];
					pos--;
				}
				pList[pos] = c;
			}
		};

		// Eligible CEMs (filtered by m_allowed_cem_mask; base+offset variants 1/5/9/13 are normally upgraded from 0/4/8/12,
		// or added directly if the caller masked out the corresponding direct CEM!)
		uint8_t cems[10];
		uint8_t fam_ids[10];
		uint32_t num_cems = 0;

		auto try_add_sp_cem = [&](uint32_t cem, uint32_t fam)
		{
			if (!(ctx.m_allowed_cem_mask & (1u << cem)))
				return;
			for (uint32_t i = 0; i < num_cems; i++)
				if (cems[i] == cem)
					return;
			if (num_cems < 10)
			{
				cems[num_cems] = (uint8_t)cem;
				fam_ids[num_cems++] = (uint8_t)fam;
			}
		};

		auto try_add_sp_direct_or_bo = [&](uint32_t dir_cem, uint32_t bo_cem, uint32_t fam)
		{
			if (ctx.m_allowed_cem_mask & (1u << dir_cem))
				try_add_sp_cem(dir_cem, fam);
			else if (ctx.m_allowed_cem_mask & (1u << bo_cem))
				try_add_sp_cem(bo_cem, fam);
		};

		if (ctx.m_is_luma_only)
		{
			if (!ctx.m_has_alpha)
			{
				try_add_sp_direct_or_bo(astc_helpers::CEM_LDR_LUM_DIRECT, astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS, 0);
			}
			else
			{
				try_add_sp_direct_or_bo(astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT, astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS, 1);
				if (ctx.m_a_255_wsse < ctx.m_total_wvar * 0.25f)
					try_add_sp_direct_or_bo(astc_helpers::CEM_LDR_LUM_DIRECT, astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS, 0);
			}
		}
		else if (!ctx.m_has_alpha)
		{
			try_add_sp_cem(astc_helpers::CEM_LDR_RGB_BASE_SCALE, 2);
			try_add_sp_direct_or_bo(astc_helpers::CEM_LDR_RGB_DIRECT, astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET, 3);
			const float min_dp_f0 = minimum(ctx.m_dp_slam_wsse[0][0], minimum(ctx.m_dp_slam_wsse[0][1], ctx.m_dp_slam_wsse[0][2]));
			if ((ctx.m_sp_slam_wsse[0] < ctx.m_total_wvar * 0.25f) || (min_dp_f0 < ctx.m_total_wvar * 0.25f))
				try_add_sp_direct_or_bo(astc_helpers::CEM_LDR_LUM_DIRECT, astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS, 0);
		}
		else
		{
			try_add_sp_cem(astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A, 4);
			try_add_sp_direct_or_bo(astc_helpers::CEM_LDR_RGBA_DIRECT, astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET, 5);
			const float min_dp_f1 = minimum(ctx.m_dp_slam_wsse[1][0], minimum(ctx.m_dp_slam_wsse[1][1], ctx.m_dp_slam_wsse[1][2]));
			if ((ctx.m_sp_slam_wsse[1] < ctx.m_total_wvar * 0.25f) || (min_dp_f1 < ctx.m_total_wvar * 0.25f))
				try_add_sp_direct_or_bo(astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT, astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS, 1);
			// Also include opaque RGB CEMs when alpha is nearly 255 or heavily down-weighted (e.g. cw={256,256,256,1})!
			if (ctx.m_a_255_wsse < ctx.m_total_wvar * 0.25f)
			{
				try_add_sp_cem(astc_helpers::CEM_LDR_RGB_BASE_SCALE, 2);
				try_add_sp_direct_or_bo(astc_helpers::CEM_LDR_RGB_DIRECT, astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET, 3);
			}
		}

		// If a restrictive m_allowed_cem_mask excluded all preferred CEMs, populate from whatever valid LDR CEMs are allowed!
		if (num_cems == 0)
		{
			static const uint8_t s_all_ldr[10][2] = {
				{ astc_helpers::CEM_LDR_LUM_DIRECT, 0 },
				{ astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS, 0 },
				{ astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT, 1 },
				{ astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS, 1 },
				{ astc_helpers::CEM_LDR_RGB_BASE_SCALE, 2 },
				{ astc_helpers::CEM_LDR_RGB_DIRECT, 3 },
				{ astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET, 3 },
				{ astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A, 4 },
				{ astc_helpers::CEM_LDR_RGBA_DIRECT, 5 },
				{ astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET, 5 }
			};
			for (uint32_t i = 0; i < 10; i++)
				try_add_sp_cem(s_all_ldr[i][0], s_all_ldr[i][1]);
		}

		// Record single-plane direct slam-to-line WSSE (NEVER dual-plane!) for conservative multi-subset gating
		if (ctx.m_is_luma_only)
			ctx.m_sp_direct_slam = ctx.m_has_alpha ? ctx.m_sp_slam_wsse[1] : ctx.m_sp_slam_wsse[0];
		else
			ctx.m_sp_direct_slam = ctx.m_has_alpha ? ctx.m_sp_slam_wsse[5] : ctx.m_sp_slam_wsse[3];

		// 2. Scan single-plane and dual-plane modes into shortlist (every term in analytical_quant_wsse is >= 0,
		//    so raw_ds pruning is algebraically identical to unpruned scans).
		{
			const float sp_ds_weight = 0.92f;
			const float num_pixels_f = (float)ctx.m_num_pixels;
			float max_rgb_span = 0.0f;
			for (uint32_t c = 0; c < 3u; c++)
				max_rgb_span = maximum(max_rgb_span, ctx.m_chan_max[c] - ctx.m_chan_min[c]);
			const float max_rgba_span = maximum(max_rgb_span, ctx.m_chan_max[3] - ctx.m_chan_min[3]);
			const bool can_bo = ctx.m_ecfg.m_use_base_ofs;

			sp_candidate_cfg* sp_list = sa.m_sp_list;
			uint32_t sp_num = 0;
			sp_candidate_cfg* dp_list = sa.m_dp_list;
			uint32_t dp_num = 0;
			sp_candidate_cfg dct_sp_list[8];
			uint32_t dct_sp_num = 0;
			const bool collect_dct_sp = ctx.m_pParams->m_xuastc_rate_friendly && (ctx.m_num_pixels > 25u);
			const uint32_t dct_sp_cap = 6u;
			const uint32_t c_prof = ctx.m_centile_sp_prof;
			const uint32_t c_eff = ctx.m_pParams->m_effort;
			// On 4x4 opaque luminance (2 endpoint vals/subset), full-res 4x4 already fits max BISE_256 endpoints +
			// max 32 weight levels (113 <= 128 bits), so downsampled grids are bit-budget-dominated at e0..e5.
			const bool luma4x4_fullres = ctx.m_is_luma_only && (!ctx.m_has_alpha) && (ctx.m_bw == 4u) && (ctx.m_bh == 4u) &&
				(c_eff <= 5u) && (num_cems == 1u) &&
				((cems[0] == astc_helpers::CEM_LDR_LUM_DIRECT) || (cems[0] == astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS));
			const uint32_t sp_cap = luma4x4_fullres
				? minimum<uint32_t>(cap, (c_eff <= 1u) ? 2u : (c_eff == 2u) ? 3u : (c_eff <= 4u) ? 5u : 6u)
				: cap;

			float fallback_ds[11][11];
			const float (*pActive_ds)[11] = ctx.m_downsample_wsse;
			for (uint32_t cent_pass = 0; cent_pass < 2u; cent_pass++)
			{
				const bool use_cent = ctx.m_use_centiles && (cent_pass == 0u);
				const bool skip_ds_grids = luma4x4_fullres && (cent_pass == 0u);
				if ((cent_pass == 1u) && (ctx.m_use_centiles || (!ctx.m_has_downsample_wsse)))
				{
					compute_bilinear_downsample_wsse(ctx, fallback_ds, nullptr);
					pActive_ds = fallback_ds;
				}
				sp_num = 0;
				dp_num = 0;
				dct_sp_num = 0;

				// 1. Scan single-plane modes into dedicated sp_list (using compact pre-filtered centile index list when active!)
				const uint32_t sp_loop_n = use_cent
					? (uint32_t)bs.m_centile_sp_modes[c_prof][c_eff].size()
					: (uint32_t)bs.m_sp_modes.size();
				const uint16_t* pSp_idx = use_cent ? bs.m_centile_sp_modes[c_prof][c_eff].data() : nullptr;
				for (uint32_t ii = 0; ii < sp_loop_n; ii++)
				{
					const grid_mode_entry& m = bs.m_sp_modes[pSp_idx ? (uint32_t)pSp_idx[ii] : ii];
					if (skip_ds_grids && ((m.m_gw != 4u) || (m.m_gh != 4u)))
						continue;
					const bool is_dct_friendly = collect_dct_sp &&
						(m.m_w_ise >= astc_helpers::BISE_4_LEVELS) &&
						(((uint32_t)m.m_gw * (uint32_t)m.m_gh) <= 36u);
					const float raw_ds = pActive_ds[m.m_gh - 2][m.m_gw - 2];
					const bool prune_main = (sp_num == sp_cap) && (raw_ds * sp_ds_weight >= sp_list[sp_cap - 1].m_est_wsse);
					const bool prune_dct = (!is_dct_friendly) || ((dct_sp_num == dct_sp_cap) && (raw_ds * sp_ds_weight >= dct_sp_list[dct_sp_cap - 1].m_est_wsse));
					if (prune_main && prune_dct)
						continue;
					const float w_gamma = bs.get_geom(m.m_gw, m.m_gh)->m_weight_gamma;
					const uint32_t rem_bits = 128u - 17u - m.m_weight_bits;

					for (uint32_t ci = 0; ci < num_cems; ci++)
					{
						const uint32_t cem = cems[ci];
						const uint32_t fam = fam_ids[ci];
						const uint32_t nvals = astc_helpers::get_num_cem_values(cem);
						const int8_t ep_ise = s_ep_range_for_bits[nvals][rem_bits];
						if (ep_ise < (int8_t)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE)
							continue;

						const bool has_a = cem_has_alpha(cem);
						const float cw_sum = has_a ? ctx.m_cw_sum_rgba : ctx.m_cw_sum_rgb;
						const bool bo_avail = cem_is_base_ofs(cem) || (can_bo && (get_base_ofs_cem(ctx, cem) != cem));
						const float bo_lim = (cem == astc_helpers::CEM_LDR_LUM_DIRECT || cem == astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS) ? 66.0f : 34.0f;
						const bool bo_narrow = bo_avail && (!cem_is_base_scale(cem)) && ((has_a ? max_rgba_span : max_rgb_span) <= bo_lim);
						const float est = analytical_quant_wsse(
							ctx.m_sp_slam_wsse[fam], raw_ds,
							ctx.m_sp_span_wsq[fam], 0.0f,
							(uint32_t)ep_ise, m.m_w_ise,
							num_pixels_f, cw_sum, false, cem_is_base_scale(cem),
							ctx.m_sp_has_w_qerr[fam] ? ctx.m_sp_w_qerr_wsse[fam] : nullptr,
							sp_ds_weight, w_gamma, bo_narrow);
						if (est >= 1e29f)
							continue;

						sp_candidate_cfg c;
						c.m_gw = m.m_gw; c.m_gh = m.m_gh;
						c.m_w_ise = m.m_w_ise; c.m_ep_ise = (uint8_t)ep_ise;
						c.m_cem = (uint8_t)cem; c.m_dp = 0; c.m_ccs = 0;
						c.m_est_wsse = est;
						// Exact airtight continuous slam lower bound for E3 B&B (CEM 10 uses max(p12_slam, p6_rgb_slam), never heuristic c10_slam!)
						c.m_airtight_slam = ((fam == 4u) && ctx.m_has_alpha)
							? maximum(ctx.m_sp_slam_wsse[5], ctx.m_sp_p6_rgb_slam)
							: ctx.m_sp_slam_wsse[fam];
						if (!prune_main)
							insert_into_list(sp_list, sp_num, sp_cap, c);
						if (is_dct_friendly)
							insert_into_list(dct_sp_list, dct_sp_num, dct_sp_cap, c);
					}
				}

				// 2. Scan dual-plane modes into dedicated dp_list (using compact pre-filtered centile index list when active!)
				if (ctx.m_enable_dual_plane)
				{
					const uint32_t dp_loop_n = use_cent
						? (uint32_t)bs.m_centile_dp_modes[c_prof][c_eff].size()
						: (uint32_t)bs.m_dp_modes.size();
					const uint16_t* pDp_idx = use_cent ? bs.m_centile_dp_modes[c_prof][c_eff].data() : nullptr;
					for (uint32_t ii = 0; ii < dp_loop_n; ii++)
					{
						const grid_mode_entry& m = bs.m_dp_modes[pDp_idx ? (uint32_t)pDp_idx[ii] : ii];
						const float raw_ds = pActive_ds[m.m_gh - 2][m.m_gw - 2];
						if ((dp_num == cap) && (raw_ds * sp_ds_weight >= dp_list[cap - 1].m_est_wsse))
							continue;
						const float w_gamma = bs.get_geom(m.m_gw, m.m_gh)->m_weight_gamma;
						const uint32_t rem_bits = 128u - 19u - m.m_weight_bits;

						const bool allow_lum_rgb_dp = (!ctx.m_pParams->m_xuastc_ldr_subset_only) && (!ctx.m_is_luma_only) && ctx.m_pParams->m_allow_rgb_dual_plane;
						for (uint32_t ci = 0; ci < num_cems; ci++)
						{
							const uint32_t cem = cems[ci];
							const uint32_t fam = fam_ids[ci];
							const bool is_pure_lum = (cem == astc_helpers::CEM_LDR_LUM_DIRECT) || (cem == astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS);
							if (is_pure_lum && (!allow_lum_rgb_dp))
								continue; // pure Lum dual-plane only helps non-luma blocks in standalone ASTC

							const uint32_t nvals = astc_helpers::get_num_cem_values(cem);
							const int8_t ep_ise = s_ep_range_for_bits[nvals][rem_bits];
							if (ep_ise < (int8_t)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE)
								continue;

							const bool has_a = cem_has_alpha(cem);
							const float cw_sum = has_a ? ctx.m_cw_sum_rgba : ctx.m_cw_sum_rgb;
							const bool bo_avail = cem_is_base_ofs(cem) || (can_bo && (get_base_ofs_cem(ctx, cem) != cem));
							const bool bo_narrow = bo_avail && (!cem_is_base_scale(cem)) && ((has_a ? max_rgba_span : max_rgb_span) <= 34.0f);
							const bool lum_alpha = (cem == astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT) || (cem == astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS);
							if ((!ctx.m_pParams->m_allow_rgb_dual_plane) && (!has_a))
								continue;
							const uint32_t ccs_lo = ((lum_alpha && (!allow_lum_rgb_dp)) || (!ctx.m_pParams->m_allow_rgb_dual_plane)) ? 3u : 0u;
							const uint32_t ccs_hi = (has_a && (ctx.m_chan_var[3] > 0.0f)) ? 3u : 2u;

							// Pick best CCS for this (mode, cem)
							uint32_t best_ccs = ccs_lo;
							float best_est = 1e30f;
							for (uint32_t ccs = ccs_lo; ccs <= ccs_hi; ccs++)
							{
								const float est = analytical_quant_wsse(
									ctx.m_dp_slam_wsse[fam][ccs], raw_ds,
									ctx.m_dp_span_wsq0[fam][ccs], ctx.m_dp_span_wsq1[fam][ccs],
									(uint32_t)ep_ise, m.m_w_ise,
									num_pixels_f, cw_sum, true, cem_is_base_scale(cem),
									nullptr, sp_ds_weight, w_gamma, bo_narrow);
								if (est < best_est)
								{
									best_est = est;
									best_ccs = ccs;
								}
							}
							if (best_est >= 1e29f)
								continue;

							sp_candidate_cfg c;
							c.m_gw = m.m_gw; c.m_gh = m.m_gh;
							c.m_w_ise = m.m_w_ise; c.m_ep_ise = (uint8_t)ep_ise;
							c.m_cem = (uint8_t)cem; c.m_dp = 1; c.m_ccs = (uint8_t)best_ccs;
							c.m_est_wsse = best_est;
							// For DP CEM 10 ccs < 3, dp_slam[4][ccs] includes heuristic A LS error; use airtight RGB-BS plane-0 slam or 0
							if ((fam == 4u) && ctx.m_has_alpha && (best_ccs < 3u))
								c.m_airtight_slam = 0.0f;
							else
								c.m_airtight_slam = ctx.m_dp_slam_wsse[fam][best_ccs];
							insert_into_list(dp_list, dp_num, cap, c);
						}
					}
				}

				if ((sp_num > 0u) || (dp_num > 0u) || ((!use_cent) && (!skip_ds_grids)))
					break;
			}

			// Cap low-effort Stage-A DP candidates on constant-alpha blocks (varA == 0, e.g. A==0 RGB bleed where
			// RGBA centiles otherwise flood shortlist with 3-6 slow DP candidates despite +0.4..+1.4 dB surplus!),
			// and on marginal non-strong-DP 4x4/6x6 RGBA blocks (preserving full DP recall for strong 2D/Normal/RGBA-DP).
			if ((dp_num > 0u) && (c_eff <= 3u) && ctx.m_has_alpha)
			{
				const bool is_const_a = (ctx.m_chan_var[3] == 0.0f);
				if (is_const_a)
				{
					const uint32_t dp_max = (c_eff <= 1u) ? 1u : (c_eff == 2u) ? 2u : 3u;
					if (dp_num > dp_max)
						dp_num = dp_max;
				}
				else if ((c_eff <= 2u) && (ctx.m_num_pixels <= 36u))
				{
					const bool strong_dp = (sp_num == 0u) || (dp_list[0].m_est_wsse < sp_list[0].m_est_wsse * 0.45f);
					if (!strong_dp)
					{
						const uint32_t dp_max = (c_eff <= 1u) ? 1u : 2u;
						if (dp_num > dp_max)
							dp_num = dp_max;
					}
				}
			}

			// 3. Merge SP and DP lists with bounded proportional quotas (SP >= min(8, cap/3), DP >= min(6, cap/4)).
			// At low effort (cap in [3..6]), reserve 1 DP slot whenever DP is competitive (within 1.35x of SP)
			// so smooth normal maps and RGBA blocks never starve dual-plane at e=0..1 without evicting strong SP grids!
			num_shortlist = 0;
			const bool reserve_low_dp = (dp_num > 0u) && (cap >= 3u) && (cap < 7u) &&
				((sp_num == 0u) || (dp_list[0].m_est_wsse <= sp_list[0].m_est_wsse * 1.35f));
			if ((dp_num == 0u) || ((cap < 7u) && (!reserve_low_dp)))
			{
				uint32_t si = 0, di = 0;
				while ((num_shortlist < cap) && ((si < sp_num) || (di < dp_num)))
				{
					if ((di >= dp_num) || ((si < sp_num) && (sp_list[si].m_est_wsse <= dp_list[di].m_est_wsse)))
						shortlist[num_shortlist++] = sp_list[si++];
					else
						shortlist[num_shortlist++] = dp_list[di++];
				}
			}
			else
			{
				const uint32_t sp_min = (cap < 7u)
					? minimum<uint32_t>(sp_num, 1u)
					: minimum<uint32_t>(sp_num, minimum<uint32_t>(8u, cap / 3u));
				const uint32_t dp_min = (cap < 7u)
					? minimum<uint32_t>(dp_num, 1u)
					: minimum<uint32_t>(dp_num, minimum<uint32_t>(6u, cap / 4u));
				uint32_t si = 0, di = 0;
				while ((num_shortlist < cap) && ((si < sp_num) || (di < dp_num)))
				{
					const uint32_t rem = cap - num_shortlist;
					const uint32_t need_sp = (si < sp_min) ? (sp_min - si) : 0u;
					const uint32_t need_dp = (di < dp_min) ? (dp_min - di) : 0u;
					bool pick_sp = false;
					if (si >= sp_num)
						pick_sp = false;
					else if (di >= dp_num)
						pick_sp = true;
					else if (rem <= need_sp)
						pick_sp = true;
					else if (rem <= need_dp)
						pick_sp = false;
					else
						pick_sp = (sp_list[si].m_est_wsse <= dp_list[di].m_est_wsse);

					shortlist[num_shortlist++] = pick_sp ? sp_list[si++] : dp_list[di++];
				}
			}

			// Append non-duplicate DCT-friendly 1-subset candidates (grids <= 6x6 with >= 4 weight levels)
			// when opt-in XUASTC rate-friendly mode is enabled.
			if (collect_dct_sp && (dct_sp_num > 0u))
			{
				for (uint32_t di = 0; (di < dct_sp_num) && (num_shortlist < 256u); di++)
				{
					const sp_candidate_cfg& dc = dct_sp_list[di];
					bool dup = false;
					for (uint32_t si = 0; si < num_shortlist; si++)
					{
						if ((shortlist[si].m_dp == 0) &&
							(shortlist[si].m_gw == dc.m_gw) && (shortlist[si].m_gh == dc.m_gh) &&
							(shortlist[si].m_w_ise == dc.m_w_ise) && (shortlist[si].m_cem == dc.m_cem))
						{
							dup = true;
							break;
						}
					}
					if (!dup)
						shortlist[num_shortlist++] = dc;
				}
			}
		}

		// 3. Encode all shortlisted candidates, keeping top K for full-res refinement + polish
		uint32_t top_k = ctx.m_ecfg.m_sp_polish_top_k;
		if (top_k < 1u) top_k = 1u;
		if (top_k > 16u) top_k = 16u;
		astc_helpers::log_astc_block* top_blks = sa.m_top_blks;
		double top_err[16] = {};
		uint32_t num_top = 0;
		sp_grid_cache& grid_cache = sa.m_grid_cache;
		grid_cache.reset();

		auto record_sp_top = [&](const astc_helpers::log_astc_block& blk, double wsse)
		{
			if (num_top < top_k)
			{
				uint32_t pos = num_top++;
				while ((pos > 0) && (wsse < top_err[pos - 1]))
				{
					top_err[pos] = top_err[pos - 1];
					top_blks[pos] = top_blks[pos - 1];
					pos--;
				}
				top_err[pos] = wsse;
				top_blks[pos] = blk;
			}
			else if ((top_k > 0u) && (wsse < top_err[top_k - 1u]))
			{
				uint32_t pos = top_k - 1u;
				while ((pos > 0) && (wsse < top_err[pos - 1]))
				{
					top_err[pos] = top_err[pos - 1];
					top_blks[pos] = top_blks[pos - 1];
					pos--;
				}
				top_err[pos] = wsse;
				top_blks[pos] = blk;
			}
		};

		const uint32_t sa_eff = ctx.m_pParams->m_effort;
		const bool sa_allow_eo = (sa_eff <= 3u) && (ctx.m_cand_cap <= 1u) && ctx.m_use_centiles;
		const bool sa_const_a = ctx.m_has_alpha && (ctx.m_chan_var[3] == 0.0f);
		const double sa_eo_scale = sa_const_a ? 2.0 : 1.0;
		const double sa_mse_den = (double)ctx.m_num_pixels * (double)(ctx.m_has_alpha ? ctx.m_cw_sum_rgba : ctx.m_cw_sum_rgb);
		const double sa_eo_fast = ((sa_eff == 0u) ? 1.50 : (sa_eff == 1u) ? 0.70 : (sa_eff == 2u) ? 0.45 : 0.25) * sa_eo_scale * sa_mse_den;
		const double sa_eo_mid  = ((sa_eff == 0u) ? 3.00 : (sa_eff == 1u) ? 1.40 : (sa_eff == 2u) ? 0.90 : 0.55) * sa_eo_scale * sa_mse_den;
		const uint32_t sa_eo_fast_i = (sa_eff <= 1u) ? 0u : 1u;
		const uint32_t sa_eo_mid_i  = (sa_eff <= 1u) ? 1u : (sa_eff == 2u) ? 2u : 3u;
		uint32_t eval_shortlist_cnt = 0u;
		for (uint32_t i = 0; i < num_shortlist; i++)
		{
			if (ctx.work_budget_exceeded())
				break;
			eval_shortlist_cnt = i + 1u;
			// Exact E3 branch-and-bound: skip shortlisted config if even its airtight continuous slam cannot beat current best
			if (ctx.m_has_best && (shortlist[i].m_airtight_slam < 1e29f))
			{
				const bool alpha_v = cem_has_alpha(shortlist[i].m_cem);
				const bool is_bs = cem_is_base_scale(shortlist[i].m_cem);
				if ((double)shortlist[i].m_airtight_slam >= ctx.get_bnb_slam_prune_thresh(alpha_v, is_bs))
					continue;
			}
			astc_helpers::log_astc_block blk;
			double wsse = 1e30;
			ctx.m_work_units++;
			if (!encode_single_subset_config(ctx, grid_cache, shortlist[i], blk, wsse))
				continue;
			if ((!std::isfinite(wsse)) || (wsse < 0.0))
				continue;
			ctx.consider_candidate(blk, wsse);
			record_sp_top(blk, wsse);

			if (wsse == 0.0)
				return;
			if (sa_allow_eo && (((i >= sa_eo_fast_i) && (ctx.m_best_wsse <= sa_eo_fast)) ||
				((i >= sa_eo_mid_i) && (ctx.m_best_wsse <= sa_eo_mid))))
				break;
		}

		// 3b. Adjacent weight-ISE neighbor probe (w_ise - 2, w_ise - 1, w_ise + 1) on top 1-2 winning Stage-A grids!
		// Reuses cached downsampled grid_cache entries (virtually free) and eliminates ep-vs-weight tradeoff misses.
		// At e1..e3, also run a single best_ep20_w probe on top_blks[0]'s cached grid when error is endpoint-quant-limited.
		const bool want_low_eff_ep20 = (sa_eff >= 1u) && (sa_eff <= 3u) && (num_top > 0u) && (ctx.m_best_wsse > 0.0) &&
			(!top_blks[0].m_dual_plane) && (!top_blks[0].m_solid_color_flag_ldr) &&
			(top_blks[0].m_endpoint_ise_range <= (uint8_t)astc_helpers::BISE_32_LEVELS) &&
			(top_blks[0].m_weight_ise_range >= 1u) &&
			(ctx.m_best_wsse >= 1.5 * sa_mse_den) &&
			(ctx.m_sp_direct_slam <= 0.05f * (float)ctx.m_best_wsse) &&
			(((top_blks[0].m_grid_width == ctx.m_bw) && (top_blks[0].m_grid_height == ctx.m_bh)) ||
			 (ctx.m_has_downsample_wsse && (top_blks[0].m_grid_width >= 2u) && (top_blks[0].m_grid_height >= 2u) &&
			  (ctx.m_downsample_wsse[top_blks[0].m_grid_height - 2u][top_blks[0].m_grid_width - 2u] <= 0.10f * (float)ctx.m_best_wsse)));
		if (((ctx.m_pParams->m_effort >= 4) && (num_top > 0u) && (ctx.m_best_wsse > 0.0)) || want_low_eff_ep20)
		{
			// Only deduplicate against shortlist configs actually reached before any Stage-A early-out break.
			num_shortlist = eval_shortlist_cnt;
			const bool low_eff_ep20_only = (ctx.m_pParams->m_effort < 4u);
			const uint32_t probe_winners = minimum<uint32_t>(num_top, (ctx.m_pParams->m_effort >= 6) ? 2u : 1u);
			// Snapshot top winning configs before probing so record_sp_top updates don't shift our probe seeds
			sp_candidate_cfg seed_cfgs[2] = {};
			for (uint32_t wi = 0; wi < probe_winners; wi++)
			{
				const astc_helpers::log_astc_block& wb = top_blks[wi];
				seed_cfgs[wi].m_gw = wb.m_grid_width;
				seed_cfgs[wi].m_gh = wb.m_grid_height;
				seed_cfgs[wi].m_w_ise = wb.m_weight_ise_range;
				seed_cfgs[wi].m_ep_ise = wb.m_endpoint_ise_range;
				seed_cfgs[wi].m_cem = wb.m_color_endpoint_modes[0];
				seed_cfgs[wi].m_dp = wb.m_dual_plane ? 1u : 0u;
				seed_cfgs[wi].m_ccs = wb.m_dual_plane ? wb.m_color_component_selector : 0u;
				seed_cfgs[wi].m_est_wsse = 0.0f;
				seed_cfgs[wi].m_airtight_slam = 0.0f;
			}
			static const int s_w_deltas[3] = { -1, -2, +1 };
			for (uint32_t wi = 0; wi < probe_winners; wi++)
			{
				if (ctx.work_budget_exceeded())
					break;
				const sp_candidate_cfg& sc = seed_cfgs[wi];
				if (!(ctx.m_allowed_cem_mask & (1u << sc.m_cem)))
					continue;
				const auto& modes = sc.m_dp ? bs.m_dp_modes : bs.m_sp_modes;
				const uint32_t hdr = sc.m_dp ? 19u : 17u;
				const uint32_t nvals = astc_helpers::get_num_cem_values(sc.m_cem);

				int probe_w[4];
				uint32_t num_probe_w = 0;
				if (!low_eff_ep20_only)
				{
					for (uint32_t di = 0; di < 3u; di++)
					{
						const int cw = (int)sc.m_w_ise + s_w_deltas[di];
						if ((cw >= (int)astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE) &&
							(cw <= (int)astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE))
							probe_w[num_probe_w++] = cw;
					}
				}
				// Also probe the highest w_ise achieving exact 8-bit endpoints (BISE_256_LEVELS) on the winning grid!
				if (sc.m_ep_ise < (uint8_t)astc_helpers::BISE_256_LEVELS)
				{
					int best_ep20_w = -1;
					for (uint32_t mi = 0; mi < modes.size(); mi++)
					{
						if ((modes[mi].m_gw == sc.m_gw) && (modes[mi].m_gh == sc.m_gh) && (hdr + modes[mi].m_weight_bits <= 128u))
						{
							const int8_t e_ise = s_ep_range_for_bits[nvals][128u - hdr - modes[mi].m_weight_bits];
							if ((e_ise >= (int8_t)astc_helpers::BISE_256_LEVELS) && ((int)modes[mi].m_w_ise > best_ep20_w))
								best_ep20_w = (int)modes[mi].m_w_ise;
						}
					}
					if (best_ep20_w >= 0)
					{
						bool dup_pw = false;
						for (uint32_t pi = 0; pi < num_probe_w; pi++)
							if (probe_w[pi] == best_ep20_w) { dup_pw = true; break; }
						if (!dup_pw)
							probe_w[num_probe_w++] = best_ep20_w;
					}
				}
				for (uint32_t di = 0; di < num_probe_w; di++)
				{
					if (ctx.work_budget_exceeded())
						break;
					const int cand_w = probe_w[di];
					// Find matching valid ASTC grid mode
					uint32_t wbits = 0;
					bool found_mode = false;
					for (uint32_t mi = 0; mi < modes.size(); mi++)
					{
						if ((modes[mi].m_gw == sc.m_gw) && (modes[mi].m_gh == sc.m_gh) && (modes[mi].m_w_ise == (uint8_t)cand_w))
						{
							wbits = modes[mi].m_weight_bits;
							found_mode = true;
							break;
						}
					}
					if ((!found_mode) || (hdr + wbits > 128u))
						continue;
					const int8_t ep_ise = s_ep_range_for_bits[nvals][128u - hdr - wbits];
					if (ep_ise < (int8_t)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE)
						continue;

					// Map Base+Offset CEM back to its Direct CEM when probing BISE_256 exact endpoints (avoids [-32,31] delta clamp & dup misses;
					// for < BISE_256, keeping Base+Offset preserves direct iterative Base+Offset weight fitting when PCA span > 31, e.g. normal maps).
					uint8_t probe_cem = sc.m_cem;
					if ((ep_ise >= (int8_t)astc_helpers::BISE_256_LEVELS) && cem_is_base_ofs(probe_cem) &&
						(probe_cem > 0u) && (ctx.m_allowed_cem_mask & (1u << (probe_cem - 1u))))
					{
						probe_cem = (uint8_t)(probe_cem - 1u);
					}
					// Check if already evaluated in shortlist (or previously probed)
					bool already = false;
					for (uint32_t si = 0; si < num_shortlist; si++)
					{
						const sp_candidate_cfg& ec = shortlist[si];
						if ((ec.m_gw == sc.m_gw) && (ec.m_gh == sc.m_gh) &&
							(ec.m_w_ise == (uint8_t)cand_w) && (ec.m_cem == probe_cem) &&
							(ec.m_dp == sc.m_dp) && (ec.m_ccs == sc.m_ccs))
						{
							already = true;
							break;
						}
					}
					if (already)
						continue;

					sp_candidate_cfg ncfg = sc;
					ncfg.m_cem = probe_cem;
					ncfg.m_w_ise = (uint8_t)cand_w;
					ncfg.m_ep_ise = (uint8_t)ep_ise;
					if (num_shortlist < 256u)
						shortlist[num_shortlist++] = ncfg;

					astc_helpers::log_astc_block blk;
					double wsse = 1e30;
					ctx.m_work_units++;
					if (!encode_single_subset_config(ctx, grid_cache, ncfg, blk, wsse))
						continue;
					if ((!std::isfinite(wsse)) || (wsse < 0.0))
						continue;
					ctx.consider_candidate(blk, wsse);
					record_sp_top(blk, wsse);
					if (wsse == 0.0)
						return;
				}
			}
		}

		// 4. Full-res refinement + QCD + 2-plane incremental polish on top K single-subset winners
		if ((ctx.m_ecfg.m_sp_polish_top_k > 0) && ((ctx.m_ecfg.m_alt_refine_passes > 0) || ctx.m_ecfg.m_use_weight_polish) &&
			(!(sa_allow_eo && (sa_eff <= 1u) && ctx.m_has_best && (ctx.m_best_wsse <= sa_eo_fast))))
		{
			const uint32_t polish_lim = (sa_allow_eo && (sa_eff <= 3u) && (num_top > 1u) && ctx.m_has_best && (ctx.m_best_wsse <= sa_eo_mid)) ? 1u : num_top;
			for (uint32_t i = 0; i < polish_lim; i++)
			{
				if (ctx.work_budget_exceeded())
					break;
				if ((i > 0u) && sa_allow_eo && (top_err[i] > ctx.m_best_wsse * 1.25))
					continue;
				double wsse = top_err[i];
				refine_block_fullres(ctx, top_blks[i], nullptr,
					ctx.m_ecfg.m_alt_refine_passes, ctx.m_ecfg.m_use_qcd, ctx.m_ecfg.m_use_weight_polish, wsse);
				top_err[i] = wsse;
				ctx.consider_candidate(top_blks[i], wsse);
				if (wsse == 0.0)
					return;
			}

			// Optional high-effort shortlist angular-sum alignment (efforts 8-10, sorted post-refinement, lightweight budget)
			if ((ctx.m_pParams->m_angular_align_mode >= cAngularAlignEnabled) && (ctx.m_ecfg.m_ang_shortlist_k > 0))
			{
				uint32_t order[16];
				for (uint32_t i = 0; i < num_top; i++) order[i] = i;
				basisu::sort(order, order + num_top, [&](uint32_t a, uint32_t b)
				{
					if (top_err[a] != top_err[b]) return top_err[a] < top_err[b];
					return a < b;
				});
				uint32_t aligned_cnt = 0;
				for (uint32_t oi = 0; (oi < num_top) && (aligned_cnt < ctx.m_ecfg.m_ang_shortlist_k); oi++)
				{
					if (ctx.work_budget_exceeded())
						break;
					const uint32_t idx = order[oi];
					if (top_blks[idx].m_weight_ise_range > ctx.m_ecfg.m_ang_max_w_ise)
						continue;
					if (top_err[idx] > ctx.m_best_wsse * 1.25)
						continue;
					double wsse = top_err[idx];
					bool tried = false;
					const bool acc = try_angular_weight_align_block(ctx, top_blks[idx], nullptr, wsse, true, &tried);
					if (tried)
					{
						aligned_cnt++;
						top_err[idx] = wsse;
						if (acc)
							ctx.consider_candidate(top_blks[idx], wsse, true);
						if (wsse == 0.0)
							return;
					}
				}
			}
		}
	}

	//----------------------------------------------------------------------------------------------------
	// Multi-Subset Partition Search (2, 3, and 4 Subsets) + Mixed-CEM Selection + Unified Multi-Subset Fit
	//----------------------------------------------------------------------------------------------------

	// Fast O(N) weighted within-subset variance score (exact cancellation-free integer numerators)
	static float score_partition_variance_wsse(const block_context& ctx, const unique_partition& up, uint32_t num_parts)
	{
		const bool has_alpha = ctx.m_has_alpha;
		const color_rgba* pPx = ctx.m_pSrc_pixels;
		const float cw0 = ctx.m_cw_f[0], cw1 = ctx.m_cw_f[1], cw2 = ctx.m_cw_f[2], cw3 = ctx.m_cw_f[3];
		float total_var = 0.0f;
		for (uint32_t p = 0; p < num_parts; p++)
		{
			const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
			if (cnt <= 1)
				continue;
			const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
			const float inv_c = 1.0f / (float)cnt;
			if (!has_alpha)
			{
				uint32_t sr = 0, sg = 0, sb = 0, rr = 0, gg = 0, bb = 0;
				for (uint32_t k = 0; k < cnt; k++)
				{
					const color_rgba& c = pPx[pIdx[k]];
					const uint32_t r = c.r, g = c.g, b = c.b;
					sr += r; sg += g; sb += b;
					rr += r * r; gg += g * g; bb += b * b;
				}
				total_var += ((float)(cnt * rr - sr * sr) * cw0 +
					(float)(cnt * gg - sg * sg) * cw1 +
					(float)(cnt * bb - sb * sb) * cw2) * inv_c;
			}
			else
			{
				uint32_t sr = 0, sg = 0, sb = 0, sa = 0, rr = 0, gg = 0, bb = 0, aa = 0;
				for (uint32_t k = 0; k < cnt; k++)
				{
					const color_rgba& c = pPx[pIdx[k]];
					const uint32_t r = c.r, g = c.g, b = c.b, a = c.a;
					sr += r; sg += g; sb += b; sa += a;
					rr += r * r; gg += g * g; bb += b * b; aa += a * a;
				}
				total_var += ((float)(cnt * rr - sr * sr) * cw0 +
					(float)(cnt * gg - sg * sg) * cw1 +
					(float)(cnt * bb - sb * sb) * cw2 +
					(float)(cnt * aa - sa * sa) * cw3) * inv_c;
			}
		}
		return total_var;
	}

	// Fused 1-pass Stage-2 partition scorer with exact integer complement trick (B5 / E5):
	// Computes within-subset variance, SP line-fit WSSE, and (optionally) DP line-fit WSSE in ONE pass,
	// skipping the largest subset p_max and deriving its exact integer moments via (block_total - sum_{p != p_max})!
	static void score_partition_stage2_fused(
		const block_context& ctx,
		const unique_partition& up,
		uint32_t num_parts,
		bool want_sp,
		bool want_dp,
		float& out_var,
		float& out_sp,
		float& out_dp)
	{
		const uint32_t alpha_cem_mask =
			(1u << astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT) | (1u << astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS) |
			(1u << astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A) |
			(1u << astc_helpers::CEM_LDR_RGBA_DIRECT) | (1u << astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET);
		const bool has_alpha = ctx.m_has_alpha;
		const uint32_t dp_nch = (has_alpha && ((ctx.m_allowed_cem_mask & alpha_cem_mask) != 0u)) ? 4u : 3u;
		const color_rgba* pPx = ctx.m_pSrc_pixels;
		const float cw0 = ctx.m_cw_f[0], cw1 = ctx.m_cw_f[1], cw2 = ctx.m_cw_f[2], cw3 = ctx.m_cw_f[3];
		const float cws01 = ctx.m_cw_sqrt[0] * ctx.m_cw_sqrt[1];
		const float cws02 = ctx.m_cw_sqrt[0] * ctx.m_cw_sqrt[2];
		const float cws03 = ctx.m_cw_sqrt[0] * ctx.m_cw_sqrt[3];
		const float cws12 = ctx.m_cw_sqrt[1] * ctx.m_cw_sqrt[2];
		const float cws13 = ctx.m_cw_sqrt[1] * ctx.m_cw_sqrt[3];
		const float cws23 = ctx.m_cw_sqrt[2] * ctx.m_cw_sqrt[3];

		// Pick largest subset p_max to derive by exact subtraction from block integer totals
		uint32_t p_max = 0, max_cnt = 0;
		uint32_t cnts[MAX_PARTITIONS] = {};
		for (uint32_t p = 0; p < num_parts; p++)
		{
			const uint32_t c = (uint32_t)(up.m_subset_ofs[p + 1u] - up.m_subset_ofs[p]);
			cnts[p] = c;
			if (c > max_cnt)
			{
				max_cnt = c;
				p_max = p;
			}
		}

		float total_var = 0.0f;
		float total_sp = 0.0f;
		float ccs_wsse[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

		if (!has_alpha)
		{
			uint32_t rem_sr = ctx.m_int_m1[0], rem_sg = ctx.m_int_m1[1], rem_sb = ctx.m_int_m1[2];
			uint32_t rem_rr = ctx.m_int_m2[0][0], rem_rg = ctx.m_int_m2[0][1], rem_rb = ctx.m_int_m2[0][2];
			uint32_t rem_gg = ctx.m_int_m2[1][1], rem_gb = ctx.m_int_m2[1][2], rem_bb = ctx.m_int_m2[2][2];

			auto eval_rgb_subset = [&](uint32_t cnt, uint32_t sr, uint32_t sg, uint32_t sb,
				uint32_t rr, uint32_t rg, uint32_t rb, uint32_t gg, uint32_t gb, uint32_t bb)
			{
				if (cnt <= 1u)
					return;
				// Exact cancellation-free integer numerators: cnt*m2 <= 1.348e9 < INT32_MAX (diag >= 0 by Cauchy-Schwarz)
				const float inv_c = 1.0f / (float)cnt;
				const float f00 = (float)(cnt * rr - sr * sr) * (inv_c * cw0);
				const float f11 = (float)(cnt * gg - sg * sg) * (inv_c * cw1);
				const float f22 = (float)(cnt * bb - sb * sb) * (inv_c * cw2);
				const float ftr = f00 + f11 + f22;
				total_var += ftr;
				if ((cnt <= 2u) || (ftr <= EPS_SMALL) || ((!want_sp) && (!want_dp)))
					return;

				const float f01 = (float)((int32_t)(cnt * rg) - (int32_t)(sr * sg)) * (inv_c * cws01);
				const float f02 = (float)((int32_t)(cnt * rb) - (int32_t)(sr * sb)) * (inv_c * cws02);
				const float f12 = (float)((int32_t)(cnt * gb) - (int32_t)(sg * sb)) * (inv_c * cws12);
				float sp_sl = 1.0f;
				if (want_sp)
				{
					sp_sl = ftr - sym3x3_max_eig_f(f00, f01, f02, f11, f12, f22);
					if (sp_sl > 0.0f)
						total_sp += sp_sl;
				}
				if (want_dp && (sp_sl > EPS_SMALL))
				{
					// CCS 0 -> (1,2), CCS 1 -> (0,2), CCS 2 -> (0,1)
					const float tr0 = f11 + f22;
					if (tr0 > EPS_SMALL)
					{
						const float df = f11 - f22;
						const float sl = 0.5f * (tr0 - sqrtf(df * df + 4.0f * f12 * f12));
						if (sl > 0.0f) ccs_wsse[0] += sl;
					}
					const float tr1 = f00 + f22;
					if (tr1 > EPS_SMALL)
					{
						const float df = f00 - f22;
						const float sl = 0.5f * (tr1 - sqrtf(df * df + 4.0f * f02 * f02));
						if (sl > 0.0f) ccs_wsse[1] += sl;
					}
					const float tr2 = f00 + f11;
					if (tr2 > EPS_SMALL)
					{
						const float df = f00 - f11;
						const float sl = 0.5f * (tr2 - sqrtf(df * df + 4.0f * f01 * f01));
						if (sl > 0.0f) ccs_wsse[2] += sl;
					}
				}
			};

			for (uint32_t p = 0; p < num_parts; p++)
			{
				if (p == p_max)
					continue;
				const uint32_t cnt = cnts[p];
				const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
				uint32_t sr = 0, sg = 0, sb = 0;
				uint32_t rr = 0, rg = 0, rb = 0, gg = 0, gb = 0, bb = 0;
				for (uint32_t k = 0; k < cnt; k++)
				{
					const color_rgba& c = pPx[pIdx[k]];
					const uint32_t r = c.r, g = c.g, b = c.b;
					sr += r; sg += g; sb += b;
					rr += r * r; rg += r * g; rb += r * b;
					gg += g * g; gb += g * b; bb += b * b;
				}
				rem_sr -= sr; rem_sg -= sg; rem_sb -= sb;
				rem_rr -= rr; rem_rg -= rg; rem_rb -= rb;
				rem_gg -= gg; rem_gb -= gb; rem_bb -= bb;
				eval_rgb_subset(cnt, sr, sg, sb, rr, rg, rb, gg, gb, bb);
			}
			eval_rgb_subset(cnts[p_max], rem_sr, rem_sg, rem_sb, rem_rr, rem_rg, rem_rb, rem_gg, rem_gb, rem_bb);
		}
		else
		{
			uint32_t rem_sr = ctx.m_int_m1[0], rem_sg = ctx.m_int_m1[1], rem_sb = ctx.m_int_m1[2], rem_sa = ctx.m_int_m1[3];
			uint32_t rem_rr = ctx.m_int_m2[0][0], rem_rg = ctx.m_int_m2[0][1], rem_rb = ctx.m_int_m2[0][2], rem_ra = ctx.m_int_m2[0][3];
			uint32_t rem_gg = ctx.m_int_m2[1][1], rem_gb = ctx.m_int_m2[1][2], rem_ga = ctx.m_int_m2[1][3];
			uint32_t rem_bb = ctx.m_int_m2[2][2], rem_ba = ctx.m_int_m2[2][3], rem_aa = ctx.m_int_m2[3][3];

			auto eval_rgba_subset = [&](uint32_t cnt, uint32_t sr, uint32_t sg, uint32_t sb, uint32_t sa,
				uint32_t rr, uint32_t rg, uint32_t rb, uint32_t ra,
				uint32_t gg, uint32_t gb, uint32_t ga,
				uint32_t bb, uint32_t ba, uint32_t aa)
			{
				if (cnt <= 1u)
					return;
				// Exact cancellation-free integer numerators: cnt*m2 <= 1.348e9 < INT32_MAX (diag >= 0 by Cauchy-Schwarz)
				const float inv_c = 1.0f / (float)cnt;
				const float f00 = (float)(cnt * rr - sr * sr) * (inv_c * cw0);
				const float f11 = (float)(cnt * gg - sg * sg) * (inv_c * cw1);
				const float f22 = (float)(cnt * bb - sb * sb) * (inv_c * cw2);
				const float f33 = (float)(cnt * aa - sa * sa) * (inv_c * cw3);
				const float ftr = f00 + f11 + f22 + f33;
				total_var += ftr;
				if ((ftr <= EPS_SMALL) || ((!want_sp) && (!want_dp)))
					return;

				// In ASTC, CEM 12/13 (class 3, 8 endpoint vals) cannot pack for num_parts >= 3 (8+6+6 = 20 > 18).
				// A non-opaque subset (sa < cnt*255) in a 3- or 4-subset RGBA block must use EITHER an origin-ray CEM
				// (CEM 10 / 4 / 5, error >= ray_sl) OR an opaque-alpha CEM (CEM 8/9/6/0/1, fixed A=255, error >= rgb_sl + a255_wsse).
				// Sound lower bound across all legal class 0..2 CEMs is min(ray_sl, rgb_sl + a255_wsse).
				float ray_sl = 0.0f;
				float a255_wsse = 0.0f;
				const bool check_p34_ray = (num_parts >= 3u) && want_sp && (sa < (cnt * 255u));
				if (check_p34_ray)
				{
					a255_wsse = (float)(cnt * 65025u + aa - 510u * sa) * cw3;
					const float m00 = (float)rr * cw0;
					const float m11 = (float)gg * cw1;
					const float m22 = (float)bb * cw2;
					const float mtr = m00 + m11 + m22;
					if (mtr > EPS_SMALL)
					{
						const float m01 = (float)rg * cws01;
						const float m02 = (float)rb * cws02;
						const float m12 = (float)gb * cws12;
						const float mlam = sym3x3_max_eig_f(m00, m01, m02, m11, m12, m22);
						if (mtr > mlam)
							ray_sl = mtr - mlam;
					}
				}
				if (cnt <= 2u)
				{
					if (check_p34_ray)
					{
						const float lb = minimum(ray_sl, a255_wsse);
						if (lb > 0.0f)
							total_sp += lb;
					}
					return;
				}

				const float f01 = (float)((int32_t)(cnt * rg) - (int32_t)(sr * sg)) * (inv_c * cws01);
				const float f02 = (float)((int32_t)(cnt * rb) - (int32_t)(sr * sb)) * (inv_c * cws02);
				const float f03 = (float)((int32_t)(cnt * ra) - (int32_t)(sr * sa)) * (inv_c * cws03);
				const float f12 = (float)((int32_t)(cnt * gb) - (int32_t)(sg * sb)) * (inv_c * cws12);
				const float f13 = (float)((int32_t)(cnt * ga) - (int32_t)(sg * sa)) * (inv_c * cws13);
				const float f23 = (float)((int32_t)(cnt * ba) - (int32_t)(sb * sa)) * (inv_c * cws23);

				const bool const_a = (f33 <= EPS_SMALL);
				float sp_sl = 1.0f;
				float rgb_lam = -1.0f;
				if (want_sp)
				{
					float lam;
					if (const_a)
					{
						rgb_lam = sym3x3_max_eig_f(f00, f01, f02, f11, f12, f22);
						lam = rgb_lam;
					}
					else
					{
						lam = sym4x4_max_eig_fast(f00, f01, f02, f03, f11, f12, f13, f22, f23, f33, ftr);
					}
					sp_sl = ftr - lam;
					if (check_p34_ray && (ray_sl > sp_sl))
					{
						if (ray_sl > a255_wsse)
						{
							float cem8_lb = a255_wsse;
							const float tr_rgb = f00 + f11 + f22;
							if (tr_rgb > EPS_SMALL)
							{
								if (rgb_lam < 0.0f)
									rgb_lam = sym3x3_max_eig_f(f00, f01, f02, f11, f12, f22);
								if (tr_rgb > rgb_lam)
									cem8_lb += (tr_rgb - rgb_lam);
							}
							if (cem8_lb < ray_sl)
								ray_sl = cem8_lb;
						}
						if (ray_sl > sp_sl)
							sp_sl = ray_sl;
					}
					if (sp_sl > 0.0f)
						total_sp += sp_sl;
				}
				if (want_dp && (sp_sl > EPS_SMALL))
				{
					if ((dp_nch == 4u) && (!const_a))
					{
						// Drop channel 0, 1, 2, 3 -> four float32 3x3 analytical eigensolves in 1 batched SIMD call
						const float t0 = f11 + f22 + f33;
						const float t1 = f00 + f22 + f33;
						const float t2 = f00 + f11 + f33;
						const float t3 = f00 + f11 + f22;
						const float c00_4[4] = { f11, f00, f00, f00 };
						const float c01_4[4] = { f12, f02, f01, f01 };
						const float c02_4[4] = { f13, f03, f03, f02 };
						const float c11_4[4] = { f22, f22, f11, f11 };
						const float c12_4[4] = { f23, f23, f13, f12 };
						const float c22_4[4] = { f33, f33, f33, f22 };
						float lam4[4];
						ctx.m_pSimd->m_sym3x3_max_eig_f_x4(c00_4, c01_4, c02_4, c11_4, c12_4, c22_4, lam4);
						if (t0 > EPS_SMALL) { const float sl = t0 - lam4[0]; if (sl > 0.0f) ccs_wsse[0] += sl; }
						if (t1 > EPS_SMALL) { const float sl = t1 - lam4[1]; if (sl > 0.0f) ccs_wsse[1] += sl; }
						if (t2 > EPS_SMALL) { const float sl = t2 - lam4[2]; if (sl > 0.0f) ccs_wsse[2] += sl; }
						if (t3 > EPS_SMALL) { const float sl = t3 - lam4[3]; if (sl > 0.0f) ccs_wsse[3] += sl; }
					}
					else
					{
						// Either dp_nch==3 OR const_a (c33==0): CCS 0..2 are closed-form 2x2; CCS 3 reuses rgb_lam!
						const float tr0 = f11 + f22;
						if (tr0 > EPS_SMALL)
						{
							const float df = f11 - f22;
							const float sl = 0.5f * (tr0 - sqrtf(df * df + 4.0f * f12 * f12));
							if (sl > 0.0f) ccs_wsse[0] += sl;
						}
						const float tr1 = f00 + f22;
						if (tr1 > EPS_SMALL)
						{
							const float df = f00 - f22;
							const float sl = 0.5f * (tr1 - sqrtf(df * df + 4.0f * f02 * f02));
							if (sl > 0.0f) ccs_wsse[1] += sl;
						}
						const float tr2 = f00 + f11;
						if (tr2 > EPS_SMALL)
						{
							const float df = f00 - f11;
							const float sl = 0.5f * (tr2 - sqrtf(df * df + 4.0f * f01 * f01));
							if (sl > 0.0f) ccs_wsse[2] += sl;
						}
						if (dp_nch == 4u)
						{
							const float t3 = f00 + f11 + f22;
							if (t3 > EPS_SMALL)
							{
								const float lam3 = (rgb_lam >= 0.0f) ? rgb_lam : sym3x3_max_eig_f(f00, f01, f02, f11, f12, f22);
								const float sl = t3 - lam3;
								if (sl > 0.0f) ccs_wsse[3] += sl;
							}
						}
					}
				}
			};

			for (uint32_t p = 0; p < num_parts; p++)
			{
				if (p == p_max)
					continue;
				const uint32_t cnt = cnts[p];
				const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
				uint32_t sr = 0, sg = 0, sb = 0, sa = 0;
				uint32_t rr = 0, rg = 0, rb = 0, ra = 0, gg = 0, gb = 0, ga = 0, bb = 0, ba = 0, aa = 0;
				for (uint32_t k = 0; k < cnt; k++)
				{
					const color_rgba& c = pPx[pIdx[k]];
					const uint32_t r = c.r, g = c.g, b = c.b, a = c.a;
					sr += r; sg += g; sb += b; sa += a;
					rr += r * r; rg += r * g; rb += r * b; ra += r * a;
					gg += g * g; gb += g * b; ga += g * a;
					bb += b * b; ba += b * a; aa += a * a;
				}
				rem_sr -= sr; rem_sg -= sg; rem_sb -= sb; rem_sa -= sa;
				rem_rr -= rr; rem_rg -= rg; rem_rb -= rb; rem_ra -= ra;
				rem_gg -= gg; rem_gb -= gb; rem_ga -= ga;
				rem_bb -= bb; rem_ba -= ba; rem_aa -= aa;
				eval_rgba_subset(cnt, sr, sg, sb, sa, rr, rg, rb, ra, gg, gb, ga, bb, ba, aa);
			}
			eval_rgba_subset(cnts[p_max], rem_sr, rem_sg, rem_sb, rem_sa, rem_rr, rem_rg, rem_rb, rem_ra, rem_gg, rem_gb, rem_ga, rem_bb, rem_ba, rem_aa);
		}

		out_var = total_var;
		out_sp = total_sp;
		if (want_dp)
		{
			float best_dp = ccs_wsse[0];
			for (uint32_t ccs = 1u; ccs < dp_nch; ccs++)
				if (ccs_wsse[ccs] < best_dp)
					best_dp = ccs_wsse[ccs];
			out_dp = best_dp;
		}
		else
		{
			out_dp = 0.0f;
		}
	}

	// Strictly nested prefix-ordered 2-subset PCA threshold fractions (1 subset 3 subset 5 subset 7 subset 9)
	static const float s_p2_pca_fracs[9] = { 0.50f, 0.30f, 0.70f, 0.18f, 0.82f, 0.40f, 0.60f, 0.10f, 0.90f };

	// O(num_pats) exact bucket selection of the top out_k pattern indices ordered by ascending (dist, pi).
	// Dispatched via Batch S2 SIMD table (100% Tier-1 bit-exact across Scalar/SSE4.1/AVX2/NEON).
	static void select_top_k_by_u8_dist(
		const uint8_t* pDists,
		uint32_t num_pats,
		uint32_t max_dist,
		uint32_t out_k,
		uint16_t* pOut_top,
		const simd::dispatch_table* pSimd = &simd::s_dispatch_scalar)
	{
		if (out_k == 0u)
			return;
		assert(max_dist <= 255u);
		assert(out_k <= num_pats);
		const simd::dispatch_table* pD = pSimd ? pSimd : &simd::s_dispatch_scalar;
		pD->m_select_top_k_u8(pDists, num_pats, max_dist, out_k, pOut_top);
	}

	static bool run_weighted_kmeans(
		const block_context& ctx,
		uint32_t K,
		uint32_t seed_variant,
		bitmask192 out_masks[MAX_PARTITIONS]);

	// Find top 2-subset unique partition indices: strictly nested 1st PCA thresholds + alpha cutout + 2nd PCA + K-means-2 + 2-line subspace masks,
	// per-mask round-robin deduplicated Stage-1 quotas, and single-plane + dual-plane Stage-2 reranking.
	// Constant-region "don't-care" shield partition proposals & proxy scorer for decimated blocks (bw*bh > 64).
	// On large blocks (>64 px), ASTC's <=64-weight grid is heavily decimated, but the partition map is full-res.
	// Assigning a constant-color strip or background to its own partition (e0 == e1) turns those pixels into exact
	// weight-grid "don't-care" shields that hide bilinear transitions and shrink the active spatial footprint.
	static inline bool want_const_shield_search(const block_context& ctx)
	{
		if ((ctx.m_num_pixels < 60u) || (ctx.m_pParams->m_effort < 3u) || (!ctx.m_has_best))
			return false;
		const double cw_sum = (double)(ctx.m_cw[0] + ctx.m_cw[1] + ctx.m_cw[2] + (ctx.m_has_alpha ? ctx.m_cw[3] : 0u));
		const double mse_denom = (double)ctx.m_num_pixels * cw_sum;
		const double cur_wsse = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse;
		const uint32_t eff = ctx.m_pParams->m_effort;
		const uint32_t sh_nch = ctx.m_has_alpha ? 4u : 3u;
		uint32_t sp_max_c = 0u;
		float sp_span = ctx.m_chan_max[0] - ctx.m_chan_min[0];
		for (uint32_t c = 1u; c < sh_nch; c++)
		{
			const float s = ctx.m_chan_max[c] - ctx.m_chan_min[c];
			if (s > sp_span) { sp_span = s; sp_max_c = c; }
		}
		const float sp_var = maximum(maximum(ctx.m_chan_var[0], ctx.m_chan_var[1]),
			maximum(ctx.m_chan_var[2], ctx.m_has_alpha ? ctx.m_chan_var[3] : 0.0f));
		const float sp_skew = minimum(ctx.m_chan_mean[sp_max_c] - ctx.m_chan_min[sp_max_c],
			ctx.m_chan_max[sp_max_c] - ctx.m_chan_mean[sp_max_c]);
		const bool ultra_spiky_rgba = ctx.m_has_alpha && (eff >= 6u) && (cur_wsse >= 4.2 * mse_denom) &&
			(sp_span >= 72.0f) && (sp_var > 0.0f) && (sp_var <= 0.035f * sp_span * sp_span) && (sp_skew <= 0.12f * sp_span);
		const bool ultra_spike_rgb = (!ctx.m_has_alpha) && (eff >= 6u) && (cur_wsse >= 6.0 * mse_denom) &&
			(sp_span >= 48.0f) && (sp_var > 0.0f) && (sp_var <= 0.012f * sp_span * sp_span) && (sp_skew <= 0.08f * sp_span);
		if (ctx.m_has_alpha && (ctx.m_num_pixels <= 64u))
		{
			if (ultra_spiky_rgba)
				return true;
			if ((eff < 5u) || (ctx.m_chan_var[3] > 16.0f) || (cur_wsse < 64.0 * mse_denom))
				return false;
		}
		// Trigger on genuinely hard decimated blocks (avg_mse >= 36.0), OR on kurtosis-spiky high-contrast blocks
		// where a small feature sits on a flat shield (<0.2% of normal photos).
		if (cur_wsse < 36.0 * mse_denom)
		{
			if (ultra_spiky_rgba || ultra_spike_rgb)
				return true;
			if (ctx.m_has_alpha || (eff < 5u) || (cur_wsse < 10.0 * mse_denom))
				return false;
			if ((sp_span < 120.0f) || (sp_var <= 0.0f) || (sp_var > 0.08f * sp_span * sp_span))
				return false;
		}
		if (!ctx.m_has_alpha)
			return ctx.m_is_luma_only || (ctx.m_sp_direct_slam <= 0.015f * ctx.m_total_wvar) ||
				((eff >= 6u) && (cur_wsse >= 220.0 * mse_denom));
		if (ctx.m_chan_var[3] > 16.0f)
			return (ctx.m_chan_min[3] <= 4.0f) || (ctx.m_chan_max[3] >= 251.0f) || (ctx.m_sp_direct_slam <= 0.15f * ctx.m_total_wvar);
		// Also unlock transparent-background RGB-bleed / soft-halo blocks (e.g. A=0..15, var_A <= 16)
		// when high-contrast RGB sits on a mostly transparent background (strictly gated on cur_wsse >= 64 MSE!).
		const float sp_rgb_span = maximum(ctx.m_chan_max[0] - ctx.m_chan_min[0],
			maximum(ctx.m_chan_max[1] - ctx.m_chan_min[1], ctx.m_chan_max[2] - ctx.m_chan_min[2]));
		return (cur_wsse >= 64.0 * mse_denom) && (ctx.m_chan_min[3] <= 4.0f) &&
			(sp_rgb_span >= 100.0f) && (ctx.m_sp_direct_slam <= 0.15f * ctx.m_total_wvar);
	}

	struct const_shield_info
	{
		bool m_has_col_mask;
		bool m_has_row_mask;
		bool m_has_bg_mask;
		bool m_has_dom_bg;
		bitmask192 m_col_mask;
		uint32_t m_col_cnt1;
		bitmask192 m_row_mask;
		uint32_t m_row_cnt1;
		bitmask192 m_bg_mask;
		uint32_t m_bg_cnt1;
		bitmask192 m_dom_bg_mask;
		bitmask192 m_dom_fg_mask;
		bitmask192 m_bg_adj_mask;
		uint32_t m_dom_bg_cnt;
		uint32_t m_dom_fg_cnt;
		uint32_t m_bg_adj_cnt;
		uint8_t m_const_cols[12];
		uint32_t m_num_const_cols;
		uint8_t m_const_rows[12];
		uint32_t m_num_const_rows;
		// Multi-cluster constant columns/rows (e.g. cols 0..2 white + cols 3..7 black + cols 8..11 active) for p3/p4
		uint8_t m_multi_ccol_id[12]; // 0..2 = cluster id, 0xFF = non-constant
		uint32_t m_num_multi_ccol_clusters;
		uint32_t m_num_multi_ccols;
		uint8_t m_multi_crow_id[12];
		uint32_t m_num_multi_crow_clusters;
		uint32_t m_num_multi_crows;
		uint32_t m_ax0, m_ax1, m_ay0, m_ay1;
	};

	static void compute_const_shield_info(const block_context& ctx, const_shield_info& out)
	{
		memset(&out, 0, sizeof(out));
		const uint32_t bw = ctx.m_bw, bh = ctx.m_bh, n = ctx.m_num_pixels;
		const uint32_t nch = ctx.m_has_alpha ? 4u : 3u;

		// 1. Detect constant columns (<=8 LSB range across all rows) and cluster by color (<=12 LSB)
		bool is_ccol[12] = {};
		float ccol_avg[12][4] = {};
		for (uint32_t x = 0; x < bw; x++)
		{
			float mn[4] = { 255.0f, 255.0f, 255.0f, 255.0f }, mx[4] = { 0, 0, 0, 0 }, sm[4] = {};
			for (uint32_t y = 0; y < bh; y++)
			{
				const uint32_t idx = y * bw + x;
				for (uint32_t c = 0; c < nch; c++)
				{
					const float v = ctx.m_ch[c][idx];
					if (v < mn[c]) mn[c] = v;
					if (v > mx[c]) mx[c] = v;
					sm[c] += v;
				}
			}
			float max_rng = 0.0f;
			for (uint32_t c = 0; c < nch; c++)
			{
				max_rng = maximum(max_rng, mx[c] - mn[c]);
				ccol_avg[x][c] = sm[c] / (float)bh;
			}
			is_ccol[x] = (max_rng <= 8.0f);
		}
		uint32_t best_cc_cnt = 0;
		float best_cc_col[4] = {};
		for (uint32_t x = 0; x < bw; x++)
		{
			if (!is_ccol[x]) continue;
			uint32_t cnt = 0;
			for (uint32_t x2 = 0; x2 < bw; x2++)
			{
				if (!is_ccol[x2]) continue;
				float d = 0.0f;
				for (uint32_t c = 0; c < nch; c++) d = maximum(d, fabsf(ccol_avg[x2][c] - ccol_avg[x][c]));
				if (d <= 12.0f) cnt++;
			}
			if (cnt > best_cc_cnt)
			{
				best_cc_cnt = cnt;
				for (uint32_t c = 0; c < nch; c++) best_cc_col[c] = ccol_avg[x][c];
			}
		}
		if ((best_cc_cnt >= 2u) && (best_cc_cnt <= bw - 2u))
		{
			out.m_has_col_mask = true;
			out.m_col_mask.clear();
			for (uint32_t x = 0; x < bw; x++)
			{
				if (!is_ccol[x]) continue;
				float d = 0.0f;
				for (uint32_t c = 0; c < nch; c++) d = maximum(d, fabsf(ccol_avg[x][c] - best_cc_col[c]));
				if (d <= 12.0f)
				{
					out.m_const_cols[out.m_num_const_cols++] = (uint8_t)x;
					for (uint32_t y = 0; y < bh; y++)
					{
						out.m_col_mask.set_bit(y * bw + x);
						out.m_col_cnt1++;
					}
				}
			}
		}
		// Multi-cluster constant columns (up to 3 color clusters, e.g. cols 0..2 white + cols 3..7 black + cols 8..11 active)
		memset(out.m_multi_ccol_id, 0xFF, sizeof(out.m_multi_ccol_id));
		{
			float cl_col[3][4] = {};
			uint32_t n_cl = 0u, tot_cc = 0u;
			for (uint32_t x = 0; x < bw; x++)
			{
				if (!is_ccol[x]) continue;
				uint32_t cid = 0xFFu;
				for (uint32_t k = 0; k < n_cl; k++)
				{
					float d = 0.0f;
					for (uint32_t c = 0; c < nch; c++) d = maximum(d, fabsf(ccol_avg[x][c] - cl_col[k][c]));
					if (d <= 12.0f) { cid = k; break; }
				}
				if ((cid == 0xFFu) && (n_cl < 3u))
				{
					cid = n_cl++;
					for (uint32_t c = 0; c < nch; c++) cl_col[cid][c] = ccol_avg[x][c];
				}
				if (cid < 3u)
				{
					out.m_multi_ccol_id[x] = (uint8_t)cid;
					tot_cc++;
				}
			}
			if ((n_cl >= 2u) && (tot_cc >= 2u) && (tot_cc <= bw - 2u))
			{
				out.m_num_multi_ccol_clusters = n_cl;
				out.m_num_multi_ccols = tot_cc;
			}
		}

		// 2. Detect constant rows (<=8 LSB range across all cols) and cluster by color (<=12 LSB)
		bool is_crow[12] = {};
		float crow_avg[12][4] = {};
		for (uint32_t y = 0; y < bh; y++)
		{
			float mn[4] = { 255.0f, 255.0f, 255.0f, 255.0f }, mx[4] = { 0, 0, 0, 0 }, sm[4] = {};
			for (uint32_t x = 0; x < bw; x++)
			{
				const uint32_t idx = y * bw + x;
				for (uint32_t c = 0; c < nch; c++)
				{
					const float v = ctx.m_ch[c][idx];
					if (v < mn[c]) mn[c] = v;
					if (v > mx[c]) mx[c] = v;
					sm[c] += v;
				}
			}
			float max_rng = 0.0f;
			for (uint32_t c = 0; c < nch; c++)
			{
				max_rng = maximum(max_rng, mx[c] - mn[c]);
				crow_avg[y][c] = sm[c] / (float)bw;
			}
			is_crow[y] = (max_rng <= 8.0f);
		}
		uint32_t best_cr_cnt = 0;
		float best_cr_col[4] = {};
		for (uint32_t y = 0; y < bh; y++)
		{
			if (!is_crow[y]) continue;
			uint32_t cnt = 0;
			for (uint32_t y2 = 0; y2 < bh; y2++)
			{
				if (!is_crow[y2]) continue;
				float d = 0.0f;
				for (uint32_t c = 0; c < nch; c++) d = maximum(d, fabsf(crow_avg[y2][c] - crow_avg[y][c]));
				if (d <= 12.0f) cnt++;
			}
			if (cnt > best_cr_cnt)
			{
				best_cr_cnt = cnt;
				for (uint32_t c = 0; c < nch; c++) best_cr_col[c] = crow_avg[y][c];
			}
		}
		if ((best_cr_cnt >= 2u) && (best_cr_cnt <= bh - 2u))
		{
			out.m_has_row_mask = true;
			out.m_row_mask.clear();
			for (uint32_t y = 0; y < bh; y++)
			{
				if (!is_crow[y]) continue;
				float d = 0.0f;
				for (uint32_t c = 0; c < nch; c++) d = maximum(d, fabsf(crow_avg[y][c] - best_cr_col[c]));
				if (d <= 12.0f)
				{
					out.m_const_rows[out.m_num_const_rows++] = (uint8_t)y;
					for (uint32_t x = 0; x < bw; x++)
					{
						out.m_row_mask.set_bit(y * bw + x);
						out.m_row_cnt1++;
					}
				}
			}
		}
		// Multi-cluster constant rows (up to 3 color clusters) for p3/p4
		memset(out.m_multi_crow_id, 0xFF, sizeof(out.m_multi_crow_id));
		{
			float cl_col[3][4] = {};
			uint32_t n_cl = 0u, tot_cr = 0u;
			for (uint32_t y = 0; y < bh; y++)
			{
				if (!is_crow[y]) continue;
				uint32_t cid = 0xFFu;
				for (uint32_t k = 0; k < n_cl; k++)
				{
					float d = 0.0f;
					for (uint32_t c = 0; c < nch; c++) d = maximum(d, fabsf(crow_avg[y][c] - cl_col[k][c]));
					if (d <= 12.0f) { cid = k; break; }
				}
				if ((cid == 0xFFu) && (n_cl < 3u))
				{
					cid = n_cl++;
					for (uint32_t c = 0; c < nch; c++) cl_col[cid][c] = crow_avg[y][c];
				}
				if (cid < 3u)
				{
					out.m_multi_crow_id[y] = (uint8_t)cid;
					tot_cr++;
				}
			}
			if ((n_cl >= 2u) && (tot_cr >= 2u) && (tot_cr <= bh - 2u))
			{
				out.m_num_multi_crow_clusters = n_cl;
				out.m_num_multi_crows = tot_cr;
			}
		}

		// 3. Detect dominant constant background vs tight active bounding box
		uint32_t probes[5] = { 0u, bw - 1u, (bh - 1u) * bw, bh * bw - 1u, (bh >> 1u) * bw + (bw >> 1u) };
		uint32_t best_bg_cnt = 0;
		float bg[4] = {};
		for (uint32_t pi = 0; pi < 5u; pi++)
		{
			const uint32_t pidx = probes[pi];
			uint32_t cnt = 0;
			for (uint32_t i = 0; i < n; i++)
			{
				float d = 0.0f;
				for (uint32_t c = 0; c < nch; c++) d = maximum(d, fabsf(ctx.m_ch[c][i] - ctx.m_ch[c][pidx]));
				if (d <= 10.0f) cnt++;
			}
			if (cnt > best_bg_cnt)
			{
				best_bg_cnt = cnt;
				for (uint32_t c = 0; c < nch; c++) bg[c] = ctx.m_ch[c][pidx];
			}
		}
		if (best_bg_cnt * 5u >= n * 2u) // >= 40% background
		{
			uint32_t ax0 = bw, ax1 = 0, ay0 = bh, ay1 = 0;
			uint32_t act_px = 0;
			uint8_t is_fg[MAX_BLOCK_PIXELS] = {};
			out.m_dom_bg_mask.clear();
			out.m_dom_fg_mask.clear();
			out.m_bg_adj_mask.clear();
			for (uint32_t y = 0; y < bh; y++)
			{
				for (uint32_t x = 0; x < bw; x++)
				{
					const uint32_t idx = y * bw + x;
					float d = 0.0f;
					for (uint32_t c = 0; c < nch; c++) d = maximum(d, fabsf(ctx.m_ch[c][idx] - bg[c]));
					if (d > 12.0f)
					{
						if (x < ax0) ax0 = x;
						if (x > ax1) ax1 = x;
						if (y < ay0) ay0 = y;
						if (y > ay1) ay1 = y;
						act_px++;
						is_fg[idx] = 1;
						out.m_dom_fg_mask.set_bit(idx);
						out.m_dom_fg_cnt++;
					}
					else
					{
						out.m_dom_bg_mask.set_bit(idx);
						out.m_dom_bg_cnt++;
					}
				}
			}
			if ((act_px >= 2u) || ((act_px == 1u) && (ctx.m_pParams->m_effort >= 6u)))
			{
				for (uint32_t y = 0; y < bh; y++)
				{
					for (uint32_t x = 0; x < bw; x++)
					{
						const uint32_t idx = y * bw + x;
						if (is_fg[idx]) continue;
						const bool adj =
							((x > 0u) && is_fg[idx - 1u]) ||
							((x + 1u < bw) && is_fg[idx + 1u]) ||
							((y > 0u) && is_fg[idx - bw]) ||
							((y + 1u < bh) && is_fg[idx + bw]);
						if (adj)
						{
							out.m_bg_adj_mask.set_bit(idx);
							out.m_bg_adj_cnt++;
						}
					}
				}
				out.m_has_dom_bg = (out.m_dom_bg_cnt * 5u >= n * 2u) &&
					(((out.m_dom_fg_cnt >= 2u) && (out.m_bg_adj_cnt > 0u)) ||
					 ((ctx.m_pParams->m_effort >= 6u) && (out.m_dom_fg_cnt == 1u) && (out.m_bg_adj_cnt >= 2u)));

				const uint32_t box_area = (ax1 - ax0 + 1u) * (ay1 - ay0 + 1u);
				if ((box_area >= 4u) && (box_area * 10u <= n * 7u)) // >= 30% pure background outside active bbox
				{
					out.m_has_bg_mask = true;
					out.m_ax0 = ax0; out.m_ax1 = ax1; out.m_ay0 = ay0; out.m_ay1 = ay1;
					out.m_bg_mask.clear();
					for (uint32_t y = 0; y < bh; y++)
					{
						for (uint32_t x = 0; x < bw; x++)
						{
							if ((x < ax0) || (x > ax1) || (y < ay0) || (y > ay1))
							{
								out.m_bg_mask.set_bit(y * bw + x);
								out.m_bg_cnt1++;
							}
						}
					}
				}
			}
		}
	}

	static void relax_inactive_scalar_field(
		uint32_t bw, uint32_t bh,
		const uint8_t active[MAX_BLOCK_PIXELS],
		uint32_t active_cnt,
		float field[MAX_BLOCK_PIXELS]);

	// Exact 1D active-masked weighted least-squares downsample (B texels -> G grid nodes, 2 <= G < B).
	// Because 1D ASTC bilinear upsampling only couples adjacent grid nodes (g0, g1 = g0 + 1), the normal
	// equations T^T W T are strictly symmetric tridiagonal SPD (with tiny prior weight on inactive texels)
	// and solve in O(G) via Thomas algorithm with zero pivoting.
	static inline void solve_1d_wls_tridiag(
		uint32_t B, uint32_t G,
		const float* pT,
		const float* pW,
		float* pOut_u,
		float* pOut_diag,
		bool do_clamp = false,
		float clamp_lo = 0.0f,
		float clamp_hi = 1.0f)
	{
		const uint8_t* pG0 = s_up1d_g0[B][G];
		const uint8_t* pG1 = s_up1d_g1[B][G];
		const float* pW0 = s_up1d_w0[B][G];
		const float* pW1 = s_up1d_w1[B][G];
		float diag[MAX_BLOCK_DIM] = {};
		float off[MAX_BLOCK_DIM] = {};
		float rhs[MAX_BLOCK_DIM] = {};
		for (uint32_t i = 0; i < B; i++)
		{
			const uint32_t g0 = pG0[i], g1 = pG1[i];
			assert((g1 == g0) || (g1 == g0 + 1u));
			const float w0 = pW0[i], w1 = pW1[i];
			const float wi = pW[i], ti = pT[i];
			if (g0 == g1)
			{
				const float wt = w0 + w1;
				diag[g0] += wi * wt * wt;
				rhs[g0]  += wi * wt * ti;
			}
			else
			{
				diag[g0] += wi * w0 * w0;
				diag[g1] += wi * w1 * w1;
				off[g0]  += wi * w0 * w1;
				rhs[g0]  += wi * w0 * ti;
				rhs[g1]  += wi * w1 * ti;
			}
		}
		if (pOut_diag)
			memcpy(pOut_diag, diag, sizeof(float) * G);
		for (uint32_t g = 0; g < G; g++)
			if (diag[g] < 1e-12f) diag[g] = 1e-12f;

		float c_prime[MAX_BLOCK_DIM];
		float d_prime[MAX_BLOCK_DIM];
		float inv_d = 1.0f / diag[0];
		c_prime[0] = off[0] * inv_d;
		d_prime[0] = rhs[0] * inv_d;
		for (uint32_t g = 1u; g < G; g++)
		{
			const float a = off[g - 1u];
			const float denom = diag[g] - a * c_prime[g - 1u];
			inv_d = (denom > 1e-12f) ? (1.0f / denom) : 0.0f;
			c_prime[g] = (g + 1u < G) ? (off[g] * inv_d) : 0.0f;
			d_prime[g] = (rhs[g] - a * d_prime[g - 1u]) * inv_d;
		}
		pOut_u[G - 1u] = d_prime[G - 1u];
		for (int g = (int)G - 2; g >= 0; g--)
			pOut_u[g] = d_prime[g] - c_prime[g] * pOut_u[g + 1];

		if (do_clamp && (G == 2u) &&
			((pOut_u[0] < clamp_lo) || (pOut_u[0] > clamp_hi) || (pOut_u[1] < clamp_lo) || (pOut_u[1] > clamp_hi)))
		{
			// Exact 2-node box-constrained WLS projection on [lo, hi] via the 4 boundary-edge KKT minimizers
			// evaluated against exact quadratic objective Q(u0, u1) = 0.5*(d0*u0^2 + d1*u1^2) + a01*u0*u1 - r0*u0 - r1*u1.
			const float d0 = diag[0], d1 = diag[1], a01 = off[0], r0 = rhs[0], r1 = rhs[1];
			const float cands[4][2] = {
				{ clamp_lo, clampf((r1 - a01 * clamp_lo) / d1, clamp_lo, clamp_hi) },
				{ clamp_hi, clampf((r1 - a01 * clamp_hi) / d1, clamp_lo, clamp_hi) },
				{ clampf((r0 - a01 * clamp_lo) / d0, clamp_lo, clamp_hi), clamp_lo },
				{ clampf((r0 - a01 * clamp_hi) / d0, clamp_lo, clamp_hi), clamp_hi }
			};
			uint32_t best_k = 0u;
			float best_q = 0.5f * (d0 * cands[0][0] * cands[0][0] + d1 * cands[0][1] * cands[0][1]) + a01 * cands[0][0] * cands[0][1] - r0 * cands[0][0] - r1 * cands[0][1];
			for (uint32_t k = 1u; k < 4u; k++)
			{
				const float u0 = cands[k][0], u1 = cands[k][1];
				const float q = 0.5f * (d0 * u0 * u0 + d1 * u1 * u1) + a01 * u0 * u1 - r0 * u0 - r1 * u1;
				if (q < best_q)
				{
					best_q = q;
					best_k = k;
				}
			}
			pOut_u[0] = cands[best_k][0];
			pOut_u[1] = cands[best_k][1];
		}
	}

	// Fast don't-care relaxed separable ASTC bilinear downsample score for a constant-shield partition candidate.
	// Returns 1e30f if the partition has no significant constant/near-constant shield subset.
	static float eval_const_shield_proxy(
		const block_context& ctx,
		const unique_partition& up,
		uint32_t num_parts,
		const float proj01[MAX_BLOCK_PIXELS],
		float span_wsq)
	{
		const uint32_t bw = ctx.m_bw, bh = ctx.m_bh, n = ctx.m_num_pixels;
		const uint32_t nch = ctx.m_has_alpha ? 4u : 3u;
		const float shield_var_thresh = maximum(0.002f * ctx.m_total_wvar, (float)n * 2.0f);

		bool is_shield[MAX_PARTITIONS] = {};
		uint32_t shield_px = 0;
		float shield_var_sum = 0.0f;
		float sub_vars[MAX_PARTITIONS] = {};
		uint32_t sub_cnts[MAX_PARTITIONS] = {};
		for (uint32_t p = 0; p < num_parts; p++)
		{
			const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
			sub_cnts[p] = cnt;
			if (cnt == 0u) continue;
			const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
			float sv = 0.0f;
			const float inv_c = 1.0f / (float)cnt;
			for (uint32_t c = 0; c < nch; c++)
			{
				float s = 0.0f, s2 = 0.0f;
				const float* pCh = ctx.m_ch[c];
				for (uint32_t k = 0; k < cnt; k++)
				{
					const float v = pCh[pIdx[k]];
					s += v;
					s2 += v * v;
				}
				const float v = s2 - s * s * inv_c;
				if (v > 0.0f) sv += ctx.m_cw_f[c] * v;
			}
			sub_vars[p] = sv;
			if (sv <= shield_var_thresh)
			{
				is_shield[p] = true;
				shield_px += cnt;
				shield_var_sum += sv;
			}
		}
		// Low-span shield fallback for 2-subset high-contrast blocks (e.g. dark-blue+black background vs bright white
		// corners): if one subset has <=2.5% of total block variance AND the active subset has >=20x more variance,
		// treat the low-span subset as a quasi-constant shield (its true variance is charged via shield_var_sum).
		if ((shield_px * 6u < n) && (num_parts == 2u) && (ctx.m_pParams->m_effort >= 5u))
		{
			const uint32_t lo_p = (sub_vars[0] <= sub_vars[1]) ? 0u : 1u;
			const uint32_t hi_p = 1u - lo_p;
			if ((sub_cnts[lo_p] * 6u >= n) && (sub_cnts[hi_p] > 0u) &&
				(sub_vars[lo_p] <= 0.025f * ctx.m_total_wvar) &&
				(sub_vars[hi_p] >= 20.0f * maximum(sub_vars[lo_p], 1.0f)))
			{
				is_shield[lo_p] = true;
				shield_px = sub_cnts[lo_p];
				shield_var_sum = sub_vars[lo_p];
			}
		}
		if ((shield_px * 6u < n) || (shield_px >= n))
			return 1e30f;

		float sub_mn[MAX_PARTITIONS], sub_inv_rng[MAX_PARTITIONS], sub_span2[MAX_PARTITIONS];
		for (uint32_t p = 0; p < num_parts; p++)
		{
			sub_mn[p] = 0.0f;
			sub_inv_rng[p] = 1.0f;
			sub_span2[p] = span_wsq;
			if (is_shield[p])
				continue;
			const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
			if (cnt == 0u)
				continue;
			const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
			float mn_p = 1e30f, mx_p = -1e30f;
			for (uint32_t k = 0; k < cnt; k++)
			{
				const float v = proj01[pIdx[k]];
				if (v < mn_p) mn_p = v;
				if (v > mx_p) mx_p = v;
			}
			const float rng_p = mx_p - mn_p;
			sub_mn[p] = mn_p;
			if (rng_p > 1e-4f)
			{
				sub_inv_rng[p] = 1.0f / rng_p;
				sub_span2[p] = rng_p * rng_p * span_wsq;
			}
			else
			{
				sub_inv_rng[p] = 0.0f;
				sub_span2[p] = 0.0f;
			}
		}

		float t_target[MAX_BLOCK_PIXELS];
		float t_field[MAX_BLOCK_PIXELS];
		uint8_t active[MAX_BLOCK_PIXELS];
		uint32_t active_cnt = 0;
		for (uint32_t i = 0; i < n; i++)
		{
			const uint32_t p = up.m_part[i];
			if (is_shield[p] || (sub_inv_rng[p] == 0.0f))
			{
				t_target[i] = 0.5f;
				t_field[i] = 0.5f;
				active[i] = 0;
			}
			else
			{
				const float tv = clampf((proj01[i] - sub_mn[p]) * sub_inv_rng[p], 0.0f, 1.0f);
				t_target[i] = tv;
				t_field[i] = tv;
				active[i] = 1;
				active_cnt++;
			}
		}
		if (active_cnt == 0u)
			return shield_var_sum;
		relax_inactive_scalar_field(bw, bh, active, active_cnt, t_field);

		uint32_t probes[4][2];
		uint32_t num_probes = 3u;
		if ((bw == 8u) && (bh == 8u))
		{
			probes[0][0] = 4u; probes[0][1] = 8u;
			probes[1][0] = 8u; probes[1][1] = 4u;
			probes[2][0] = 6u; probes[2][1] = 6u;
			probes[3][0] = 8u; probes[3][1] = 2u;
			num_probes = 4u;
		}
		else if ((bw == 10u) && (bh == 6u))
		{
			probes[0][0] = 5u;  probes[0][1] = 6u;
			probes[1][0] = 10u; probes[1][1] = 2u;
			probes[2][0] = 10u; probes[2][1] = 3u;
		}
		else
		{
			const uint32_t max_area = (num_parts == 2u) ? 60u : 48u;
			const uint32_t gw_v = clamp<uint32_t>(max_area / bh, 2u, bw);
			const uint32_t gh_h = clamp<uint32_t>(max_area / bw, 2u, bh);
			const uint32_t gw_b = clamp<uint32_t>((num_parts == 2u) ? 7u : (num_parts == 3u) ? 6u : 5u, 2u, bw);
			const uint32_t gh_b = clamp<uint32_t>(max_area / gw_b, 2u, bh);
			probes[0][0] = gw_v; probes[0][1] = bh;
			probes[1][0] = bw;   probes[1][1] = gh_h;
			probes[2][0] = gw_b; probes[2][1] = gh_b;
		}

		float w_eff[12][12];
		float t_eff[12][12];
		for (uint32_t y = 0; y < bh; y++)
		{
			for (uint32_t x = 0; x < bw; x++)
			{
				const uint32_t idx = y * bw + x;
				w_eff[y][x] = active[idx] ? 1.0f : 1e-5f;
				t_eff[y][x] = t_field[idx];
			}
		}

		float best_wsse = 1e30f;
		for (uint32_t pi = 0; pi < num_probes; pi++)
		{
			const uint32_t gw = probes[pi][0], gh = probes[pi][1];
			if ((gw * gh) > MAX_GRID_WEIGHTS) continue;
			float tmp[12][12];
			float tmp_w[12][12];
			// 1D active-masked WLS along Y: bh -> gh
			if (gh == bh)
			{
				for (uint32_t y = 0; y < bh; y++)
					for (uint32_t x = 0; x < bw; x++)
					{
						tmp[y][x] = t_eff[y][x];
						tmp_w[y][x] = w_eff[y][x];
					}
			}
			else
			{
				float col_t[MAX_BLOCK_DIM], col_w[MAX_BLOCK_DIM], col_u[MAX_BLOCK_DIM], col_d[MAX_BLOCK_DIM];
				for (uint32_t x = 0; x < bw; x++)
				{
					for (uint32_t y = 0; y < bh; y++)
					{
						col_t[y] = t_eff[y][x];
						col_w[y] = w_eff[y][x];
					}
					solve_1d_wls_tridiag(bh, gh, col_t, col_w, col_u, col_d);
					for (uint32_t gy = 0; gy < gh; gy++)
					{
						tmp[gy][x] = col_u[gy];
						tmp_w[gy][x] = col_d[gy];
					}
				}
			}
			// 1D active-masked WLS along X: bw -> gw, clamp [0,1]
			float g[12][12];
			if (gw == bw)
			{
				for (uint32_t gy = 0; gy < gh; gy++)
					for (uint32_t gx = 0; gx < gw; gx++)
						g[gy][gx] = clampf(tmp[gy][gx], 0.0f, 1.0f);
			}
			else
			{
				float row_u[MAX_BLOCK_DIM];
				for (uint32_t gy = 0; gy < gh; gy++)
				{
					solve_1d_wls_tridiag(bw, gw, tmp[gy], tmp_w[gy], row_u, nullptr);
					for (uint32_t gx = 0; gx < gw; gx++)
						g[gy][gx] = clampf(row_u[gx], 0.0f, 1.0f);
				}
			}
			// 1D upsample along X: gw -> bw
			float upx[12][12];
			for (uint32_t gy = 0; gy < gh; gy++)
			{
				for (uint32_t x = 0; x < bw; x++)
				{
					const uint32_t g0 = s_up1d_g0[bw][gw][x], g1 = s_up1d_g1[bw][gw][x];
					upx[gy][x] = g[gy][g0] * s_up1d_w0[bw][gw][x] + g[gy][g1] * s_up1d_w1[bw][gw][x];
				}
			}
			// 1D upsample along Y: gh -> bh, accumulate per-subset span-weighted active-pixel WSSE
			float err_wsse = 0.0f;
			for (uint32_t y = 0; y < bh; y++)
			{
				const uint32_t g0 = s_up1d_g0[bh][gh][y], g1 = s_up1d_g1[bh][gh][y];
				const float wy0 = s_up1d_w0[bh][gh][y], wy1 = s_up1d_w1[bh][gh][y];
				const uint32_t row_base = y * bw;
				for (uint32_t x = 0; x < bw; x++)
				{
					const uint32_t idx = row_base + x;
					if (active[idx])
					{
						const float u = upx[g0][x] * wy0 + upx[g1][x] * wy1;
						const float d = u - t_target[idx];
						err_wsse += d * d * sub_span2[up.m_part[idx]];
					}
				}
			}
			const float wsse = err_wsse + shield_var_sum;
			if (wsse < best_wsse) best_wsse = wsse;
		}
		return best_wsse;
	}

	// Specialized full-table partition search for pure opaque grayscale (luma_opaque) blocks.
	// On grayscale blocks, color-line slam is identically 0 for every partition, so 1D luminance K-means + variance
	// misses overlapping-range grayscale subsets (e.g. w=0/w=1 witnesses). Scanning all unique patterns with three
	// complementary 1D metrics (within-subset variance, exact 2-level bimodal error, and 3-level trimodal error)
	// nails flat, 1-bit, and smooth/3-level grayscale partitions at zero cost to color blocks.
	static inline bool is_luma_opaque_like(const block_context& ctx)
	{
		if (ctx.m_has_alpha)
			return false;
		if (ctx.m_is_luma_only)
			return true;
		// Only treat near-luma blocks (e.g. 1-2 LSB JPEG/subpixel chroma noise on grayscale text/UI)
		// as luma-like when the current best encoding is already a luminance CEM (CEM 0/1) and chroma
		// error is negligible (<0.5% of total block variance), so normal desaturated photo blocks pay 0 overhead.
		const bool has_win = ctx.m_has_best_unaligned || ctx.m_has_best;
		if (!has_win)
			return false;
		const astc_helpers::log_astc_block& win_blk = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_log : ctx.m_best_log;
		if (win_blk.m_solid_color_flag_ldr)
			return false;
		if (!((ctx.m_cw[0] == ctx.m_cw[1]) && (ctx.m_cw[1] == ctx.m_cw[2]) && (ctx.m_cw[0] > 0u)))
			return false;
		if (cem_is_lum(win_blk.m_color_endpoint_modes[0]))
			return (ctx.m_sp_slam_wsse[0] <= (float)ctx.m_num_pixels * ctx.m_cw_f[0] * 1.25f) &&
				(ctx.m_sp_slam_wsse[0] <= ctx.m_total_wvar * 0.005f);
		// Also unlock near-grayscale high-error blocks (e.g. R==G, B==R-2 -> <0.2% chroma energy, <=1 LSB chroma RMS) where Stage-A picked CEM 6/8.
		const double cur_wsse = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse;
		return (ctx.m_sp_slam_wsse[0] <= (float)ctx.m_num_pixels * ctx.m_cw_f[0] * 3.0f) &&
			(ctx.m_sp_slam_wsse[0] <= ctx.m_total_wvar * 0.002f) &&
			(cur_wsse >= 25.0 * (double)ctx.m_num_pixels * (double)ctx.m_cw_sum_rgb);
	}

	static ASTCG_NOINLINE uint32_t find_best_partitions_luma_opaque(
		block_scratch& scratch,
		uint32_t num_parts,
		uint16_t* pOut_unique_indices,
		uint32_t max_out,
		uint32_t max_buf = 0u)
	{
		const block_context& ctx = scratch.m_ctx;
		const auto& pats = ctx.m_pBs->m_parts[num_parts - 2];
		const uint32_t num_pats = (uint32_t)pats.size();
		const uint32_t out_cnt = minimum<uint32_t>(max_out, num_pats);
		const uint32_t buf_cap = minimum<uint32_t>((max_buf > max_out) ? max_buf : max_out, num_pats);
		if (out_cnt == 0)
			return 0;

		const color_rgba* pPx = ctx.m_pSrc_pixels;
		uint8_t luma[MAX_BLOCK_PIXELS];
		const uint32_t num_px = ctx.m_num_pixels;
		if (ctx.m_is_luma_only)
		{
			for (uint32_t i = 0; i < num_px; i++)
				luma[i] = pPx[i].r;
		}
		else
		{
			for (uint32_t i = 0; i < num_px; i++)
				luma[i] = (uint8_t)(((uint32_t)pPx[i].r + (uint32_t)pPx[i].g + (uint32_t)pPx[i].b + 1u) / 3u);
		}

		auto lb_scope = scratch.activate_luma();
		auto& lb = lb_scope.get();
		luma_score* s_var = lb.m_s_var;
		luma_score* s_bi = lb.m_s_bi;
		luma_score* s_tri = lb.m_s_tri;

		const bool do_shield = want_const_shield_search(ctx);
		const float luma_shield_var_thresh = do_shield
			? maximum(0.002f * (ctx.m_total_wvar / maximum(ctx.m_cw_sum_rgb, 1.0f)), (float)num_px * 2.0f)
			: 0.0f;
		uint8_t luma_edge_px[MAX_BLOCK_PIXELS] = {};
		if (do_shield)
		{
			const uint32_t bw = ctx.m_bw, bh = ctx.m_bh;
			for (uint32_t y = 0; y < bh; y++)
			{
				for (uint32_t x = 0; x < bw; x++)
				{
					const uint32_t idx = y * bw + x;
					const int v = (int)luma[idx];
					const bool e =
						((x > 0u) && (std::abs(v - (int)luma[idx - 1u]) > 24)) ||
						((x + 1u < bw) && (std::abs(v - (int)luma[idx + 1u]) > 24)) ||
						((y > 0u) && (std::abs(v - (int)luma[idx - bw]) > 24)) ||
						((y + 1u < bh) && (std::abs(v - (int)luma[idx + bw]) > 24));
					if (e) luma_edge_px[idx] = 1;
				}
			}
		}
		static const uint32_t MAX_LUMA_SHIELD_CANDS = 24u;
		uint16_t shield_cands[MAX_LUMA_SHIELD_CANDS] = {};
		uint32_t shield_cov[MAX_LUMA_SHIELD_CANDS] = {};
		uint32_t num_shield_cands = 0;
		uint16_t sep1d_pi[2] = { 0u, 0u };
		float sep1d_err[2] = { 1e30f, 1e30f };
		uint32_t num_sep1d = 0u;

		for (uint32_t pi = 0; pi < num_pats; pi++)
		{
			const unique_partition& up = pats[pi];
			uint32_t lmin[MAX_PARTITIONS], lmax[MAX_PARTITIONS];
			float var_sum = 0.0f;
			uint32_t flat_px = 0u;
			uint32_t flat_score = 0u;
			for (uint32_t p = 0; p < num_parts; p++)
			{
				const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
				if (cnt == 0u)
				{
					lmin[p] = lmax[p] = 0u;
					continue;
				}
				const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
				uint32_t mn = 255u, mx = 0u;
				uint32_t s1 = 0u, s2 = 0u;
				for (uint32_t k = 0; k < cnt; k++)
				{
					const uint32_t v = luma[pIdx[k]];
					if (v < mn) mn = v;
					if (v > mx) mx = v;
					s1 += v;
					s2 += v * v;
				}
				lmin[p] = mn;
				lmax[p] = mx;
				const uint32_t vnum = cnt * s2 - s1 * s1;
				const float sub_var = (vnum > 0u) ? ((float)vnum / (float)cnt) : 0.0f;
				if (vnum > 0u)
					var_sum += sub_var;
				if (do_shield && (((mx - mn) <= 8u) || (sub_var <= luma_shield_var_thresh)))
				{
					flat_px += cnt;
					uint32_t e_cnt = 0u;
					for (uint32_t k = 0; k < cnt; k++) e_cnt += luma_edge_px[pIdx[k]];
					flat_score += cnt + e_cnt * 12u;
				}
			}

			if (do_shield && (flat_px * 6u >= num_px) && (flat_px < num_px))
			{
				if (num_shield_cands < MAX_LUMA_SHIELD_CANDS)
				{
					uint32_t pos = num_shield_cands++;
					while ((pos > 0u) && (flat_score > shield_cov[pos - 1u]))
					{
						shield_cov[pos] = shield_cov[pos - 1u];
						shield_cands[pos] = shield_cands[pos - 1u];
						pos--;
					}
					shield_cov[pos] = flat_score;
					shield_cands[pos] = (uint16_t)pi;
				}
				else if (flat_score > shield_cov[MAX_LUMA_SHIELD_CANDS - 1u])
				{
					uint32_t pos = MAX_LUMA_SHIELD_CANDS - 1u;
					while ((pos > 0u) && (flat_score > shield_cov[pos - 1u]))
					{
						shield_cov[pos] = shield_cov[pos - 1u];
						shield_cands[pos] = shield_cands[pos - 1u];
						pos--;
					}
					shield_cov[pos] = flat_score;
					shield_cands[pos] = (uint16_t)pi;
				}
			}
			// Also track best 1D-separable (min within-row or within-col subset variance) shield partitions
			// for horizontal/vertical UI stripes (pure opaque luma only, 0% overhead on RGB/RGBA photos).
			if (do_shield && (flat_px > 0u) && (flat_px < num_px))
			{
				const uint32_t lbw = ctx.m_bw, lbh = ctx.m_bh;
				float rv = 0.0f, cv = 0.0f;
				for (uint32_t p = 0; p < num_parts; p++)
				{
					const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
					if (cnt <= 1u) continue;
					const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
					uint32_t rc[12] = {}, rs1[12] = {}, rs2[12] = {};
					uint32_t cc[12] = {}, cs1[12] = {}, cs2[12] = {};
					for (uint32_t k = 0; k < cnt; k++)
					{
						const uint32_t idx = pIdx[k];
						const uint32_t y = idx / lbw, x = idx - y * lbw;
						const uint32_t v = luma[idx];
						rc[y]++; rs1[y] += v; rs2[y] += v * v;
						cc[x]++; cs1[x] += v; cs2[x] += v * v;
					}
					for (uint32_t y = 0; y < lbh; y++)
						if (rc[y] > 1u) { const uint32_t vn = rc[y] * rs2[y] - rs1[y] * rs1[y]; if (vn > 0u) rv += (float)vn / (float)rc[y]; }
					for (uint32_t x = 0; x < lbw; x++)
						if (cc[x] > 1u) { const uint32_t vn = cc[x] * cs2[x] - cs1[x] * cs1[x]; if (vn > 0u) cv += (float)vn / (float)cc[x]; }
				}
				const float sep_s = minimum(rv, cv) + 1e-4f * var_sum;
				if (sep_s < sep1d_err[0])
				{
					sep1d_err[1] = sep1d_err[0]; sep1d_pi[1] = sep1d_pi[0];
					sep1d_err[0] = sep_s; sep1d_pi[0] = (uint16_t)pi;
					if (num_sep1d < 2u) num_sep1d++;
				}
				else if (sep_s < sep1d_err[1])
				{
					sep1d_err[1] = sep_s; sep1d_pi[1] = (uint16_t)pi;
					if (num_sep1d < 2u) num_sep1d++;
				}
			}

			uint32_t bi_sum = 0u, tri_sum4 = 0u;
			for (uint32_t p = 0; p < num_parts; p++)
			{
				const uint32_t mn = lmin[p], mx = lmax[p];
				if (mx <= mn)
					continue;
				const uint32_t md2 = mn + mx;
				const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
				const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
				for (uint32_t k = 0; k < cnt; k++)
				{
					const uint32_t v = luma[pIdx[k]];
					const uint32_t d0 = v - mn;
					const uint32_t d1 = mx - v;
					const uint32_t d_bi = (d0 < d1) ? d0 : d1;
					const uint32_t v2 = v << 1u;
					const uint32_t dm2 = (v2 >= md2) ? (v2 - md2) : (md2 - v2);
					const uint32_t d_bi2 = d_bi << 1u;
					const uint32_t d_tri2 = (dm2 < d_bi2) ? dm2 : d_bi2;
					bi_sum += d_bi * d_bi;
					tri_sum4 += d_tri2 * d_tri2;
				}
			}

			s_var[pi].m_err = var_sum;
			s_var[pi].m_idx = (uint16_t)pi;
			s_bi[pi].m_err = (float)bi_sum + 1e-4f * var_sum;
			s_bi[pi].m_idx = (uint16_t)pi;
			s_tri[pi].m_err = (float)tri_sum4 * 0.25f + 1e-4f * var_sum;
			s_tri[pi].m_idx = (uint16_t)pi;
		}

		auto cmp = [](const luma_score& a, const luma_score& b)
		{
			if (a.m_err != b.m_err) return a.m_err < b.m_err;
			return a.m_idx < b.m_idx;
		};

		const uint32_t top_k = minimum<uint32_t>(num_pats, out_cnt * 2u);
		basisu::partial_sort(s_var, s_var + top_k, s_var + num_pats, cmp);
		basisu::partial_sort(s_bi, s_bi + top_k, s_bi + num_pats, cmp);
		basisu::partial_sort(s_tri, s_tri + top_k, s_tri + num_pats, cmp);

		// Deduplicated round-robin union across {bimodal, variance, trimodal} (+ reserved constant-shield slots on decimated high-MSE blocks)
		const luma_score* lists[3] = { s_bi, s_var, s_tri };
		uint32_t cursor[3] = { 0, 0, 0 };
		uint8_t* picked = lb.m_picked;
		memset(picked, 0, num_pats);
		uint32_t written = 0;

		uint16_t best_shield_pi[2] = {};
		uint32_t num_best_shield = 0;
		if (do_shield && (num_shield_cands > 0u) && (out_cnt >= 2u))
		{
			uint32_t mn_l = 255u, mx_l = 0u;
			for (uint32_t i = 0; i < num_px; i++) { if (luma[i] < mn_l) mn_l = luma[i]; if (luma[i] > mx_l) mx_l = luma[i]; }
			if (mx_l > mn_l)
			{
				float proj01[MAX_BLOCK_PIXELS];
				const float inv_rng = 1.0f / (float)(mx_l - mn_l);
				for (uint32_t i = 0; i < num_px; i++)
					proj01[i] = (float)(luma[i] - mn_l) * inv_rng;
				const float span_wsq = (float)(mx_l - mn_l) * (float)(mx_l - mn_l) * ctx.m_cw_sum_rgb;
				float best_sc[2] = { 1e30f, 1e30f };
				auto probe_lsh = [&](uint16_t pi)
				{
					if ((pi == best_shield_pi[0]) && (best_sc[0] < 1e29f)) return;
					if ((pi == best_shield_pi[1]) && (best_sc[1] < 1e29f)) return;
					const float sc = eval_const_shield_proxy(ctx, pats[pi], num_parts, proj01, span_wsq);
					if (sc < best_sc[0])
					{
						best_sc[1] = best_sc[0]; best_shield_pi[1] = best_shield_pi[0];
						best_sc[0] = sc; best_shield_pi[0] = pi;
					}
					else if (sc < best_sc[1])
					{
						best_sc[1] = sc; best_shield_pi[1] = pi;
					}
				};
				for (uint32_t ci = 0; ci < num_shield_cands; ci++)
					probe_lsh(shield_cands[ci]);
				for (uint32_t si = 0; si < num_sep1d; si++)
					probe_lsh(sep1d_pi[si]);
				const float cur_best_f = (float)(ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse);
				const float luma_mse_denom = (float)num_px * ctx.m_cw_sum_rgb;
				const float accept_thresh = (cur_best_f >= 256.0f * luma_mse_denom) ? (cur_best_f * 0.95f) : (cur_best_f * 0.65f);
				const uint32_t max_sh = ((ctx.m_pParams->m_effort >= 5u) && (out_cnt >= 4u)) ? 2u : 1u;
				for (uint32_t k = 0; k < max_sh; k++)
					if (best_sc[k] < accept_thresh) num_best_shield++;
			}
		}

		const bool append_shield = (num_best_shield > 0u) && (buf_cap > out_cnt);
		const uint32_t main_limit = append_shield ? out_cnt : ((out_cnt > num_best_shield) ? (out_cnt - num_best_shield) : 1u);
		while (written < main_limit)
		{
			bool any = false;
			for (uint32_t li = 0; (li < 3u) && (written < main_limit); li++)
			{
				while (cursor[li] < top_k)
				{
					const uint16_t pi = lists[li][cursor[li]++].m_idx;
					if (!picked[pi])
					{
						picked[pi] = 1;
						pOut_unique_indices[written++] = pi;
						any = true;
						break;
					}
				}
			}
			if (!any)
				break;
		}
		const uint32_t sh_out_cap = append_shield ? minimum<uint32_t>(buf_cap, out_cnt + num_best_shield) : out_cnt;
		for (uint32_t k = 0; (k < num_best_shield) && (written < sh_out_cap); k++)
		{
			const uint16_t pi = best_shield_pi[k];
			if (!picked[pi])
			{
				picked[pi] = 1;
				pOut_unique_indices[written++] = pi;
			}
		}
		// On high-MSE luma blocks (eff >= 6), guarantee top s_var / s_tri patterns are covered non-evictingly
		// (prevents {s_bi, s_var, s_tri} round-robin from starving s_tri on p2/p4 or s_var on p3/p4!).
		if ((ctx.m_pParams->m_effort >= 6u) && (buf_cap > written) && ctx.m_has_best)
		{
			const double cur_w = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse;
			const double luma_mse_den = (double)num_px * (double)ctx.m_cw_sum_rgb;
			if ((num_px >= 100u) && (num_parts == 3u) && (cur_w >= 36.0 * luma_mse_den))
			{
				const uint32_t var_lim = minimum<uint32_t>(4u, top_k);
				for (uint32_t k = 0; (k < var_lim) && (written < buf_cap); k++)
				{
					const uint16_t pi = s_var[k].m_idx;
					if (!picked[pi]) { picked[pi] = 1; pOut_unique_indices[written++] = pi; }
				}
			}
			if (cur_w >= 100.0 * luma_mse_den)
			{
				const uint32_t tri_lim = minimum<uint32_t>((num_parts == 2u) ? 4u : 2u, top_k);
				for (uint32_t k = 0; (k < tri_lim) && (written < buf_cap); k++)
				{
					const uint16_t pi = s_tri[k].m_idx;
					if (!picked[pi]) { picked[pi] = 1; pOut_unique_indices[written++] = pi; }
				}
				if (num_parts >= 3u)
				{
					const uint32_t var_lim = minimum<uint32_t>((cur_w >= 160.0 * luma_mse_den) ? 6u : 4u, top_k);
					for (uint32_t k = 0; (k < var_lim) && (written < buf_cap); k++)
					{
						const uint16_t pi = s_var[k].m_idx;
						if (!picked[pi]) { picked[pi] = 1; pOut_unique_indices[written++] = pi; }
					}
				}
			}
		}
		while (written < out_cnt)
		{
			bool any = false;
			for (uint32_t li = 0; (li < 3u) && (written < out_cnt); li++)
			{
				while (cursor[li] < top_k)
				{
					const uint16_t pi = lists[li][cursor[li]++].m_idx;
					if (!picked[pi])
					{
						picked[pi] = 1;
						pOut_unique_indices[written++] = pi;
						any = true;
						break;
					}
				}
			}
			if (!any)
				break;
		}
		return written;
	}

	static ASTCG_NOINLINE uint32_t find_best_partitions_2(
		block_scratch& scratch,
		uint16_t* pOut_unique_indices,
		uint32_t max_out,
		uint32_t max_buf = 0u,
		int force_p2_dp = -1)
	{
		const block_context& ctx = scratch.m_ctx;
		const auto& pats = ctx.m_pBs->m_parts[0];
		const uint32_t num_pats = (uint32_t)pats.size();
		if (num_pats == 0)
			return 0;

		if (is_luma_opaque_like(ctx) && (ctx.m_pParams->m_effort >= ((ctx.m_num_pixels <= 25u) ? 6u : 4u)))
			return find_best_partitions_luma_opaque(scratch, 2u, pOut_unique_indices, max_out, max_buf);

		const uint32_t n = ctx.m_num_pixels;
		const uint32_t nch = ctx.m_has_alpha ? 4u : 3u;

		// Project every pixel onto the block's primary weighted PCA axis
		float proj[MAX_BLOCK_PIXELS];
		float pmin = 1e30f, pmax = -1e30f;
		for (uint32_t i = 0; i < n; i++)
		{
			float d = 0.0f;
			for (uint32_t c = 0; c < nch; c++)
				d += (ctx.m_ch[c][i] - ctx.m_block_pca.m_mean[c]) * ctx.m_block_pca.m_axis[c] * ctx.m_cw_f[c];
			proj[i] = d;
			if (d < pmin) pmin = d;
			if (d > pmax) pmax = d;
		}
		if ((pmin > pmax) || ((pmax - pmin) < EPS_SMALL))
			return 0;

		uint32_t num_fracs = ctx.m_ecfg.m_p2_pca_thresholds;
		if (num_fracs <= 1) num_fracs = 1;
		else if (num_fracs <= 3) num_fracs = 3;
		else if (num_fracs <= 5) num_fracs = 5;
		else if (num_fracs <= 7) num_fracs = 7;
		else num_fracs = 9;
		const float* pFracs = s_p2_pca_fracs;

		if (n < 2u)
			return 0;

		bitmask192 desired[24];
		uint16_t desired_cnt1[24] = {};
		bool is_primary[24] = {};
		uint32_t num_desired = 0;

		auto try_add_mask = [&](const bitmask192& bm, uint32_t cnt1, bool primary)
		{
			if ((cnt1 == 0) || (cnt1 == n) || (num_desired >= 24))
				return;
			// Canonicalize bit 0 to 0 so bitwise complements (representing the exact same 2-way partition) deduplicate.
			bitmask192 cbm = bm;
			uint32_t eff_cnt1 = cnt1;
			if (cbm.m[0] & 1ULL)
			{
				cbm.m[0] = ~cbm.m[0];
				cbm.m[1] = ~cbm.m[1];
				cbm.m[2] = ~cbm.m[2];
				if (n < 64u) { cbm.m[0] &= (1ULL << n) - 1ULL; cbm.m[1] = 0ULL; cbm.m[2] = 0ULL; }
				else if (n == 64u) { cbm.m[1] = 0ULL; cbm.m[2] = 0ULL; }
				else if (n < 128u) { cbm.m[1] &= (1ULL << (n - 64u)) - 1ULL; cbm.m[2] = 0ULL; }
				else if (n == 128u) { cbm.m[2] = 0ULL; }
				else if (n < 192u) { cbm.m[2] &= (1ULL << (n - 128u)) - 1ULL; }
				eff_cnt1 = n - cnt1;
			}
			for (uint32_t j = 0; j < num_desired; j++)
			{
				if ((cbm.m[0] == desired[j].m[0]) && (cbm.m[1] == desired[j].m[1]) && (cbm.m[2] == desired[j].m[2]))
				{
					if (primary) is_primary[j] = true;
					return;
				}
			}
			desired_cnt1[num_desired] = (uint16_t)eff_cnt1;
			is_primary[num_desired] = primary;
			desired[num_desired++] = cbm;
		};

		// Explicit mean-cut mask (proj[i] >= 0.0f) first: optimal balanced cut on skewed/noisy blocks!
		{
			bitmask192 bm;
			bm.clear();
			uint32_t cnt1 = 0;
			for (uint32_t i = 0; i < n; i++)
			{
				if (proj[i] >= 0.0f)
				{
					bm.set_bit(i);
					cnt1++;
				}
			}
			try_add_mask(bm, cnt1, true);
		}

		// On decimated block sizes (bw*bh > 64) with near-collinear colors (e.g. sharp 2-color rects/UI edges where
		// Stage-A error is purely 2D->1D weight-grid downsampling), add pure-column / pure-row mean-cut masks ONLY
		// when the resulting split is genuinely 1D-separable (low within-row / within-col variance), so diagonal or
		// checkerboard blocks never lose Stage-1 slots at low effort (e1).
		if ((n >= 60u) && (ctx.m_sp_direct_slam <= 1e-4f * ctx.m_total_wvar))
		{
			const uint32_t bw = ctx.m_bw, bh = ctx.m_bh;
			float col_m[12] = {}, row_m[12] = {};
			float sum_p2 = 0.0f;
			for (uint32_t y = 0; y < bh; y++)
			{
				for (uint32_t x = 0; x < bw; x++)
				{
					const float pv = proj[y * bw + x];
					col_m[x] += pv;
					row_m[y] += pv;
					sum_p2 += pv * pv;
				}
			}
			const float sep_thresh = 0.15f * sum_p2;
			float cmin = col_m[0], cmax = col_m[0];
			for (uint32_t x = 1; x < bw; x++) { cmin = minimum(cmin, col_m[x]); cmax = maximum(cmax, col_m[x]); }
			if ((cmax - cmin) > EPS_SMALL)
			{
				const float cmid = 0.5f * (cmin + cmax);
				// Verify within-row variance of this pure-column split is genuinely low before adding
				float rv = 0.0f;
				for (uint32_t y = 0; y < bh; y++)
				{
					uint32_t c0 = 0, c1 = 0;
					float s0 = 0.0f, s0_2 = 0.0f, s1 = 0.0f, s1_2 = 0.0f;
					for (uint32_t x = 0; x < bw; x++)
					{
						const float pv = proj[y * bw + x];
						if (col_m[x] >= cmid) { c1++; s1 += pv; s1_2 += pv * pv; }
						else { c0++; s0 += pv; s0_2 += pv * pv; }
					}
					if (c0 > 1u) { const float v = s0_2 - s0 * s0 / (float)c0; if (v > 0.0f) rv += v; }
					if (c1 > 1u) { const float v = s1_2 - s1 * s1 / (float)c1; if (v > 0.0f) rv += v; }
				}
				if (rv <= sep_thresh)
				{
					bitmask192 bm; bm.clear(); uint32_t cnt1 = 0;
					for (uint32_t y = 0; y < bh; y++)
						for (uint32_t x = 0; x < bw; x++)
							if (col_m[x] >= cmid) { bm.set_bit(y * bw + x); cnt1++; }
					try_add_mask(bm, cnt1, false);
				}
			}
			float rmin = row_m[0], rmax = row_m[0];
			for (uint32_t y = 1; y < bh; y++) { rmin = minimum(rmin, row_m[y]); rmax = maximum(rmax, row_m[y]); }
			if ((rmax - rmin) > EPS_SMALL)
			{
				const float rmid = 0.5f * (rmin + rmax);
				float cv = 0.0f;
				for (uint32_t x = 0; x < bw; x++)
				{
					uint32_t c0 = 0, c1 = 0;
					float s0 = 0.0f, s0_2 = 0.0f, s1 = 0.0f, s1_2 = 0.0f;
					for (uint32_t y = 0; y < bh; y++)
					{
						const float pv = proj[y * bw + x];
						if (row_m[y] >= rmid) { c1++; s1 += pv; s1_2 += pv * pv; }
						else { c0++; s0 += pv; s0_2 += pv * pv; }
					}
					if (c0 > 1u) { const float v = s0_2 - s0 * s0 / (float)c0; if (v > 0.0f) cv += v; }
					if (c1 > 1u) { const float v = s1_2 - s1 * s1 / (float)c1; if (v > 0.0f) cv += v; }
				}
				if (cv <= sep_thresh)
				{
					bitmask192 bm; bm.clear(); uint32_t cnt1 = 0;
					for (uint32_t y = 0; y < bh; y++)
						if (row_m[y] >= rmid)
							for (uint32_t x = 0; x < bw; x++) { bm.set_bit(y * bw + x); cnt1++; }
					try_add_mask(bm, cnt1, false);
				}
			}
		}

		// Constant-region "don't-care" shield masks for decimated high-MSE blocks (bw*bh > 64, opaque or RGBA)
		bool do_shield = false;
		const_shield_info sh_info = {};
		uint32_t shield_mask_first = num_desired;
		uint32_t shield_mask_end = num_desired;
		if (want_const_shield_search(ctx))
		{
			compute_const_shield_info(ctx, sh_info);
			if (sh_info.m_has_col_mask) try_add_mask(sh_info.m_col_mask, sh_info.m_col_cnt1, false);
			if (sh_info.m_has_row_mask) try_add_mask(sh_info.m_row_mask, sh_info.m_row_cnt1, false);
			if (sh_info.m_has_bg_mask)  try_add_mask(sh_info.m_bg_mask, sh_info.m_bg_cnt1, false);
			shield_mask_end = num_desired;
			do_shield = (shield_mask_end > shield_mask_first) || sh_info.m_has_dom_bg;
		}

		for (uint32_t f = 0; f < num_fracs; f++)
		{
			const float thresh = pmin + (pmax - pmin) * pFracs[f];
			bitmask192 bm;
			bm.clear();
			uint32_t cnt1 = 0;
			for (uint32_t i = 0; i < n; i++)
			{
				if (proj[i] >= thresh)
				{
					bm.set_bit(i);
					cnt1++;
				}
			}
			try_add_mask(bm, cnt1, (f == 0u));
		}

		// Alpha cutout masks when alpha has significant variance (midpoint + strict 0/255 cutout edges!)
		if (ctx.m_has_alpha && (ctx.m_chan_var[3] > 16.0f))
		{
			const float a_thresh[3] = {
				0.5f * (ctx.m_chan_min[3] + ctx.m_chan_max[3]),
				8.0f,
				248.0f
			};
			const uint32_t num_a = ((ctx.m_chan_min[3] < 4.0f) && (ctx.m_chan_max[3] > 251.0f)) ? 3u : 1u;
			for (uint32_t a = 0; a < num_a; a++)
			{
				bitmask192 bm;
				bm.clear();
				uint32_t cnt1 = 0;
				for (uint32_t i = 0; i < n; i++)
				{
					if (ctx.m_ch[3][i] >= a_thresh[a])
					{
						bm.set_bit(i);
						cnt1++;
					}
				}
				try_add_mask(bm, cnt1, (a == 0u));
			}
		}

		// Secondary PCA axis thresholds (separates parallel/crossed ramps whose 1st PCA axis aligns WITH subsets!)
		// Also enable a single PCA2 midpoint cut at eff==1 strictly on high-error non-collinear multi-color triads.
		const double p2_cw_sum = (double)(ctx.m_cw[0] + ctx.m_cw[1] + ctx.m_cw[2] + (ctx.m_has_alpha ? ctx.m_cw[3] : 0u));
		const double p2_cur_wsse = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse;
		const bool want_e1_pca2 = (ctx.m_pParams->m_effort == 1u) && (!ctx.m_is_luma_only) && ctx.m_has_best &&
			(ctx.m_sp_direct_slam > 0.15f * ctx.m_total_wvar) && (p2_cur_wsse >= 36.0 * (double)n * p2_cw_sum);
		bitmask192 pca2_mid_bm;
		pca2_mid_bm.clear();
		bool has_pca2_mid = false;
		if ((ctx.m_pParams->m_effort >= 2) || want_e1_pca2)
		{
			const float a2_len2 =
				ctx.m_block_pca.m_axis2[0] * ctx.m_block_pca.m_axis2[0] +
				ctx.m_block_pca.m_axis2[1] * ctx.m_block_pca.m_axis2[1] +
				ctx.m_block_pca.m_axis2[2] * ctx.m_block_pca.m_axis2[2] +
				(ctx.m_has_alpha ? (ctx.m_block_pca.m_axis2[3] * ctx.m_block_pca.m_axis2[3]) : 0.0f);
			if (a2_len2 > EPS_SMALL)
			{
				float proj2[MAX_BLOCK_PIXELS];
				float p2min = 1e30f, p2max = -1e30f;
				for (uint32_t i = 0; i < n; i++)
				{
					float d = 0.0f;
					for (uint32_t c = 0; c < nch; c++)
						d += (ctx.m_ch[c][i] - ctx.m_block_pca.m_mean[c]) * ctx.m_block_pca.m_axis2[c] * ctx.m_cw_f[c];
					proj2[i] = d;
					if (d < p2min) p2min = d;
					if (d > p2max) p2max = d;
				}
				if ((p2min < p2max) && ((p2max - p2min) > 0.25f))
				{
					static const float s_p2_fracs_3[3] = { 0.50f, 0.35f, 0.65f };
					const uint32_t nf2 = (ctx.m_pParams->m_effort >= 4) ? 3u : 1u;
					for (uint32_t f = 0; f < nf2; f++)
					{
						const float th = p2min + (p2max - p2min) * s_p2_fracs_3[f];
						bitmask192 bm;
						bm.clear();
						uint32_t cnt1 = 0;
						for (uint32_t i = 0; i < n; i++)
						{
							if (proj2[i] >= th)
							{
								bm.set_bit(i);
								cnt1++;
							}
						}
						if ((f == 0) && (cnt1 >= 2) && (n - cnt1 >= 2))
						{
							pca2_mid_bm = bm;
							has_pca2_mid = true;
						}
						try_add_mask(bm, cnt1, (f == 0u));
					}
				}
			}
		}

		// Full 3D/4D 2-cluster weighted K-means mask at effort >= 3 (nails multi-color solid patterns!)
		bitmask192 km2_bm;
		km2_bm.clear();
		bool has_km2 = false;
		if (ctx.m_pParams->m_effort >= 3)
		{
			bitmask192 km_masks[MAX_PARTITIONS];
			if (run_weighted_kmeans(ctx, 2, 0, km_masks))
			{
				uint32_t cnt1 = 0;
				for (uint32_t i = 0; i < n; i++)
				{
					if ((km_masks[1].m[i >> 6] >> (i & 63u)) & 1u)
						cnt1++;
				}
				if ((cnt1 >= 2) && (n - cnt1 >= 2))
				{
					km2_bm = km_masks[1];
					has_km2 = true;
				}
				try_add_mask(km_masks[1], cnt1, true);
			}
		}

		// At effort >= 6 on non-collinear multi-color blocks (e.g. 4 distinct colors forming a 3D/4D quad),
		// emit the 3 {2,2} cluster-pair unions of K=4 K-means as secondary Stage-1 masks so Stage 2 can pair
		// opposite color pairs onto exact 1D line segments. Also allow strongly correlated high-error quads
		// (slam > 4% total_wvar && cur_mse >= 20) while leaving normal low-error photo blocks untouched.
		const bool want_gapd_p2 = (ctx.m_pParams->m_effort >= 6u) && (!ctx.m_is_luma_only) &&
			((ctx.m_sp_direct_slam > 0.10f * ctx.m_total_wvar) ||
			 ((ctx.m_sp_direct_slam > 0.04f * ctx.m_total_wvar) && ctx.m_has_best && (p2_cur_wsse >= 20.0 * (double)n * p2_cw_sum)));
		if (want_gapd_p2)
		{
			bitmask192 km4[MAX_PARTITIONS];
			if (run_weighted_kmeans(ctx, 4u, 1u, km4))
			{
				for (uint32_t p = 1u; p <= 3u; p++)
				{
					bitmask192 u;
					u.m[0] = km4[0].m[0] | km4[p].m[0];
					u.m[1] = km4[0].m[1] | km4[p].m[1];
					u.m[2] = km4[0].m[2] | km4[p].m[2];
					const uint32_t cnt1 = popcnt64(u.m[0]) + popcnt64(u.m[1]) + popcnt64(u.m[2]);
					try_add_mask(u, cnt1, false);
				}
			}
		}

		// Subspace (2-line) iterative refinement masks at effort >= 4 (plus high-error small non-collinear quads at eff == 3):
		const bool want_e3_2line = (ctx.m_pParams->m_effort == 3u) && (n <= 36u) && (!ctx.m_is_luma_only) && ctx.m_has_best &&
			(ctx.m_sp_direct_slam > 0.15f * ctx.m_total_wvar) && (p2_cur_wsse >= 64.0 * (double)n * p2_cw_sum);
		if ((ctx.m_pParams->m_effort >= 4) || want_e3_2line)
		{
			auto line_dist2 = [&](uint32_t i, const pca_fit_result& l) -> float
			{
				float d[4], dir[4], l2 = 0.0f, dot = 0.0f;
				for (uint32_t c = 0; c < nch; c++)
				{
					d[c] = ctx.m_ch[c][i] - l.m_lo[c];
					dir[c] = l.m_hi[c] - l.m_lo[c];
					l2 += dir[c] * dir[c] * ctx.m_cw_f[c];
					dot += d[c] * dir[c] * ctx.m_cw_f[c];
				}
				const float t = (l2 > EPS_SMALL) ? clampf(dot / l2, 0.0f, 1.0f) : 0.0f;
				float e = 0.0f;
				for (uint32_t c = 0; c < nch; c++)
				{
					const float r = d[c] - dir[c] * t;
					e += r * r * ctx.m_cw_f[c];
				}
				return e;
			};

			auto refine_2line_mask = [&](const bitmask192& init_bm, uint32_t iters)
			{
				bitmask192 cur_bm = init_bm;
				const uint32_t cmask = ctx.m_has_alpha ? 0xFu : 0x7u;
				for (uint32_t it = 0; it < iters; it++)
				{
					uint8_t idx0[MAX_BLOCK_PIXELS], idx1[MAX_BLOCK_PIXELS];
					uint32_t c0 = 0, c1 = 0;
					for (uint32_t i = 0; i < n; i++)
					{
						if ((cur_bm.m[i >> 6] >> (i & 63u)) & 1u) idx1[c1++] = (uint8_t)i;
						else idx0[c0++] = (uint8_t)i;
					}
					if ((c0 < 2) || (c1 < 2))
						break;

					pca_fit_result l0, l1;
					weighted_pca_fit(ctx.m_ch, c0, idx0, ctx.m_cw_sqrt, cmask, false, l0, ctx.m_pSimd);
					weighted_pca_fit(ctx.m_ch, c1, idx1, ctx.m_cw_sqrt, cmask, false, l1, ctx.m_pSimd);

					bitmask192 next_bm;
					next_bm.clear();
					uint32_t cnt1 = 0;
					for (uint32_t i = 0; i < n; i++)
					{
						if (line_dist2(i, l1) < line_dist2(i, l0))
						{
							next_bm.set_bit(i);
							cnt1++;
						}
					}
					if ((next_bm.m[0] == cur_bm.m[0]) && (next_bm.m[1] == cur_bm.m[1]) && (next_bm.m[2] == cur_bm.m[2]))
						break;
					cur_bm = next_bm;
					try_add_mask(cur_bm, cnt1, true);
				}
			};

			const uint32_t line_iters = (ctx.m_pParams->m_effort >= 6) ? 2u : 1u;
			{
				const float mid_t = 0.5f * (pmin + pmax);
				bitmask192 init_bm;
				init_bm.clear();
				for (uint32_t i = 0; i < n; i++)
					if (proj[i] >= mid_t)
						init_bm.set_bit(i);
				refine_2line_mask(init_bm, line_iters);
			}
			if (has_km2 && (ctx.m_pParams->m_effort >= 5))
				refine_2line_mask(km2_bm, line_iters);
			if (has_pca2_mid && (ctx.m_pParams->m_effort >= 6))
				refine_2line_mask(pca2_mid_bm, 1u);
		}

		if (num_desired == 0)
			return 0;

		// Stage 1: Per-mask top-K selection + deduplicated round-robin quotas so newly added higher-effort masks
		// cannot flood Stage 1 and evict lower-effort matches.
		uint32_t s1_cap = minimum<uint32_t>(ctx.m_ecfg.m_p2_stage1_top, minimum<uint32_t>(num_pats, 256u));
		if ((ctx.m_pParams->m_effort >= 1u) && (ctx.m_pParams->m_effort <= 3u) && ctx.m_has_best &&
			(p2_cur_wsse >= 1200.0 * (double)n * p2_cw_sum))
		{
			s1_cap = maximum<uint32_t>(s1_cap, minimum<uint32_t>(32u, num_pats));
		}
		if (s1_cap == 0)
			return 0;

		auto pb_scope = scratch.activate_part();
		auto& pb = pb_scope.get();
		auto& mask_top = pb.m_mask_top;
		{
			uint8_t* dists = pb.m_dists;
			const uint32_t max_d = n >> 1u;
			if (n <= 64u)
			{
				const uint64_t* pM0_lo = ctx.m_pBs->m_p2_mask0_lo.data();
				for (uint32_t d = 0; d < num_desired; d++)
				{
					const uint64_t des64 = desired[d].m[0];
					ctx.m_pSimd->m_p2_hamming_scan(num_pats, n, des64, 0ULL, 0ULL, pM0_lo, nullptr, nullptr, dists);
					select_top_k_by_u8_dist(dists, num_pats, max_d, s1_cap, mask_top[d], ctx.m_pSimd);
				}
			}
			else
			{
				const uint64_t* pM0_w0 = ctx.m_pBs->m_p2_mask0_w0.data();
				const uint64_t* pM0_w1 = ctx.m_pBs->m_p2_mask0_w1.data();
				const uint64_t* pM0_w2 = (n > 128u) ? ctx.m_pBs->m_p2_mask0_w2.data() : nullptr;
				for (uint32_t d = 0; d < num_desired; d++)
				{
					ctx.m_pSimd->m_p2_hamming_scan(num_pats, n, desired[d].m[0], desired[d].m[1], desired[d].m[2], pM0_w0, pM0_w1, pM0_w2, dists);
					select_top_k_by_u8_dist(dists, num_pats, max_d, s1_cap, mask_top[d], ctx.m_pSimd);
				}
			}
		}

		uint16_t s1_indices[280];
		uint32_t s1_count = 0;
		uint32_t cursor[24] = {};
		uint8_t* seen = pb.m_seen;
		memset(seen, 0, num_pats);
		while (s1_count < s1_cap)
		{
			bool any_added = false;
			for (uint32_t d = 0; (d < num_desired) && (s1_count < s1_cap); d++)
			{
				const uint32_t quota = is_primary[d] ? 2u : 1u;
				for (uint32_t q = 0; (q < quota) && (s1_count < s1_cap); q++)
				{
					while (cursor[d] < s1_cap)
					{
						const uint16_t pi = mask_top[d][cursor[d]++];
						if (!seen[pi])
						{
							seen[pi] = 1;
							s1_indices[s1_count++] = pi;
							any_added = true;
							break;
						}
					}
				}
			}
			if (!any_added)
				break;
		}

		bool had_minority_1to4 = false;
		// Secondary non-evicting minority-recall pass for extreme 1..4px outlier masks on >=32px blocks (eff >= 1):
		// keeps all symmetric SIMD Hamming matches intact (zero e0 overhead, zero symmetric eviction) and appends
		// up to 6 top minority-covering patterns so Stage-2 exact variance+line-fit chooses the true winner.
		if ((ctx.m_pParams->m_effort >= 1u) && (s1_cap >= 8u) && (n >= 32u))
		{
			const uint32_t fn_weight = maximum<uint32_t>(8u, n >> 3u);
			const uint32_t max_bonus_total = 6u;
			uint32_t bonus_added = 0u;
			uint32_t minority_masks_scanned = 0u;
			const uint64_t* pM0_lo = (n <= 64u) ? ctx.m_pBs->m_p2_mask0_lo.data() : nullptr;
			const uint64_t* pM0_w0 = (n > 64u) ? ctx.m_pBs->m_p2_mask0_w0.data() : nullptr;
			const uint64_t* pM0_w1 = (n > 64u) ? ctx.m_pBs->m_p2_mask0_w1.data() : nullptr;
			const uint64_t* pM0_w2 = (n > 128u) ? ctx.m_pBs->m_p2_mask0_w2.data() : nullptr;

			for (uint32_t d = 0; (d < num_desired) && (minority_masks_scanned < 2u) && (bonus_added < max_bonus_total); d++)
			{
				const uint32_t c1 = desired_cnt1[d];
				const uint32_t c0 = n - c1;
				const uint32_t min_cnt = (c1 <= c0) ? c1 : c0;
				if ((min_cnt == 0u) || (min_cnt > 4u))
					continue;
				had_minority_1to4 = true;
				minority_masks_scanned++;

				uint64_t mm0 = 0, mm1 = 0, mm2 = 0;
				if (c1 <= c0)
				{
					mm0 = desired[d].m[0];
					mm1 = desired[d].m[1];
					mm2 = desired[d].m[2];
				}
				else
				{
					mm0 = ~desired[d].m[0];
					mm1 = ~desired[d].m[1];
					mm2 = ~desired[d].m[2];
					if (n < 64u) { mm0 &= (1ULL << n) - 1ULL; mm1 = 0ULL; mm2 = 0ULL; }
					else if (n == 64u) { mm1 = 0ULL; mm2 = 0ULL; }
					else if (n < 128u) { mm1 &= (1ULL << (n - 64u)) - 1ULL; mm2 = 0ULL; }
					else if (n == 128u) { mm2 = 0ULL; }
					else if (n < 192u) { mm2 &= (1ULL << (n - 128u)) - 1ULL; }
				}

				static const uint32_t TOP_MIN_K = 6u;
				uint16_t top_pi[TOP_MIN_K] = {};
				uint32_t top_sc[TOP_MIN_K];
				for (uint32_t k = 0; k < TOP_MIN_K; k++)
					top_sc[k] = 0xFFFFFFFFu;

				for (uint32_t pi = 0; pi < num_pats; pi++)
				{
					const uint32_t s0 = (uint32_t)pats[pi].m_subset_ofs[1];
					const uint32_t cov = (n <= 64u)
						? popcnt64(pM0_lo[pi] & mm0)
						: (popcnt64(pM0_w0[pi] & mm0) + popcnt64(pM0_w1[pi] & mm1) + (pM0_w2 ? popcnt64(pM0_w2[pi] & mm2) : 0u));
					const uint32_t sc0 = (s0 - cov) + fn_weight * (min_cnt - cov);
					const uint32_t sc1 = ((n - s0) - (min_cnt - cov)) + fn_weight * cov;
					const uint32_t sc = (sc0 < sc1) ? sc0 : sc1;
					if (sc < top_sc[TOP_MIN_K - 1u])
					{
						uint32_t pos = TOP_MIN_K - 1u;
						while ((pos > 0u) && (sc < top_sc[pos - 1u]))
						{
							top_sc[pos] = top_sc[pos - 1u];
							top_pi[pos] = top_pi[pos - 1u];
							pos--;
						}
						top_sc[pos] = sc;
						top_pi[pos] = (uint16_t)pi;
					}
				}

				for (uint32_t k = 0; (k < TOP_MIN_K) && (bonus_added < max_bonus_total); k++)
				{
					if (top_sc[k] == 0xFFFFFFFFu)
						break;
					const uint16_t pi = top_pi[k];
					if (seen[pi])
						continue;
					seen[pi] = 1;
					if (s1_count < 276u)
						s1_indices[s1_count++] = pi;
					else
						s1_indices[275u - bonus_added] = pi;
					bonus_added++;
				}
			}
		}

		// Secondary non-evicting 2-arm V-shape cross-separation scan on high-error RGBA blocks (eff >= 5, n >= 32):
		// Detects a dominant flat BG (>=40%) + two distinct foreground arms (arm_A, arm_B >=48 LSB apart) where
		// symmetric Hamming penalizes sharing BG across both subsets; scores pure cross-arm separation with BG as
		// don't-care (0% overhead on opaque RGB photos).
		const bool want_v2_scan = (n >= 32u) && (s1_cap >= 8u) && ctx.m_has_best &&
			((ctx.m_has_alpha && (ctx.m_pParams->m_effort >= 5u) && (p2_cur_wsse >= 16.0 * (double)n * p2_cw_sum)) ||
			 ((!ctx.m_has_alpha) && (!ctx.m_is_luma_only) && (ctx.m_pParams->m_effort >= 6u) &&
			  (p2_cur_wsse >= 100.0 * (double)n * p2_cw_sum) && (ctx.m_sp_direct_slam > 0.10f * ctx.m_total_wvar)));
		if (want_v2_scan)
		{
			const uint32_t bw = ctx.m_bw, bh = ctx.m_bh;
			const uint32_t probes[5] = { 0u, bw - 1u, (bh - 1u) * bw, n - 1u, (bh >> 1u) * bw + (bw >> 1u) };
			uint32_t best_bg_cnt = 0;
			float bg[4] = {};
			for (uint32_t qi = 0; qi < 5u; qi++)
			{
				const uint32_t pidx = probes[qi];
				uint32_t cnt = 0;
				for (uint32_t i = 0; i < n; i++)
				{
					float d = 0.0f;
					for (uint32_t c = 0; c < nch; c++)
						d = maximum(d, fabsf(ctx.m_ch[c][i] - ctx.m_ch[c][pidx]));
					if (d <= 6.0f) cnt++;
				}
				if (cnt > best_bg_cnt)
				{
					best_bg_cnt = cnt;
					for (uint32_t c = 0; c < nch; c++) bg[c] = ctx.m_ch[c][pidx];
				}
			}
			const uint32_t fg_cnt = n - best_bg_cnt;
			if ((best_bg_cnt * 5u >= n * 2u) && (fg_cnt >= 2u) && (fg_cnt * 5u <= n * 3u))
			{
				uint8_t fg_idx[MAX_BLOCK_PIXELS];
				uint32_t mc = 0;
				for (uint32_t i = 0; i < n; i++)
				{
					float d = 0.0f;
					for (uint32_t c = 0; c < nch; c++)
						d = maximum(d, fabsf(ctx.m_ch[c][i] - bg[c]));
					if (d > 6.0f) fg_idx[mc++] = (uint8_t)i;
				}
				if (mc >= 2u)
				{
					uint32_t ia = 0, ib = 1;
					float best_pd = 0.0f;
					for (uint32_t u = 0; u < mc; u++)
					{
						for (uint32_t v = u + 1u; v < mc; v++)
						{
							float d = 0.0f;
							for (uint32_t c = 0; c < nch; c++)
								d = maximum(d, fabsf(ctx.m_ch[c][fg_idx[u]] - ctx.m_ch[c][fg_idx[v]]));
							if (d > best_pd) { best_pd = d; ia = u; ib = v; }
						}
					}
					if (best_pd >= 48.0f)
					{
						const uint32_t pa = fg_idx[ia], pb_i = fg_idx[ib];
						bitmask192 mm_a, mm_b;
						mm_a.clear(); mm_b.clear();
						uint32_t cnt_a = 0, cnt_b = 0;
						for (uint32_t u = 0; u < mc; u++)
						{
							const uint32_t idx = fg_idx[u];
							float da = 0.0f, db = 0.0f;
							for (uint32_t c = 0; c < nch; c++)
							{
								const float xa = ctx.m_ch[c][idx] - ctx.m_ch[c][pa];
								const float xb = ctx.m_ch[c][idx] - ctx.m_ch[c][pb_i];
								da += xa * xa * ctx.m_cw_f[c];
								db += xb * xb * ctx.m_cw_f[c];
							}
							if (da <= db) { mm_a.set_bit(idx); cnt_a++; }
							else { mm_b.set_bit(idx); cnt_b++; }
						}
						if ((cnt_a > 0u) && (cnt_b > 0u))
						{
							const uint32_t fn_w = 16u;
							static const uint32_t TOP_V2_K = 6u;
							uint16_t top_pi[TOP_V2_K] = {};
							uint32_t top_sc[TOP_V2_K];
							for (uint32_t k = 0; k < TOP_V2_K; k++) top_sc[k] = 0xFFFFFFFFu;
							const uint64_t* pM0_lo = (n <= 64u) ? ctx.m_pBs->m_p2_mask0_lo.data() : nullptr;
							const uint64_t* pM0_w0 = (n > 64u) ? ctx.m_pBs->m_p2_mask0_w0.data() : nullptr;
							const uint64_t* pM0_w1 = (n > 64u) ? ctx.m_pBs->m_p2_mask0_w1.data() : nullptr;
							const uint64_t* pM0_w2 = (n > 128u) ? ctx.m_pBs->m_p2_mask0_w2.data() : nullptr;
							for (uint32_t pi = 0; pi < num_pats; pi++)
							{
								const uint32_t s0 = (uint32_t)pats[pi].m_subset_ofs[1];
								const uint32_t s1 = n - s0;
								const uint32_t ca = (n <= 64u)
									? popcnt64(pM0_lo[pi] & mm_a.m[0])
									: (popcnt64(pM0_w0[pi] & mm_a.m[0]) + popcnt64(pM0_w1[pi] & mm_a.m[1]) + (pM0_w2 ? popcnt64(pM0_w2[pi] & mm_a.m[2]) : 0u));
								const uint32_t cb = (n <= 64u)
									? popcnt64(pM0_lo[pi] & mm_b.m[0])
									: (popcnt64(pM0_w0[pi] & mm_b.m[0]) + popcnt64(pM0_w1[pi] & mm_b.m[1]) + (pM0_w2 ? popcnt64(pM0_w2[pi] & mm_b.m[2]) : 0u));
								const uint32_t bg_minor = ((s0 <= s1) ? (s0 - ca - cb) : (s1 - (cnt_a - ca) - (cnt_b - cb)));
								const uint32_t sc0 = fn_w * ((cnt_a - ca) + cb) + (bg_minor >> 3u);
								const uint32_t sc1 = fn_w * (ca + (cnt_b - cb)) + (bg_minor >> 3u);
								const uint32_t sc = (sc0 < sc1) ? sc0 : sc1;
								if (sc < top_sc[TOP_V2_K - 1u])
								{
									uint32_t pos = TOP_V2_K - 1u;
									while ((pos > 0u) && (sc < top_sc[pos - 1u]))
									{
										top_sc[pos] = top_sc[pos - 1u];
										top_pi[pos] = top_pi[pos - 1u];
										pos--;
									}
									top_sc[pos] = sc;
									top_pi[pos] = (uint16_t)pi;
								}
							}
							for (uint32_t k = 0; k < TOP_V2_K; k++)
							{
								if (top_sc[k] == 0xFFFFFFFFu) break;
								const uint16_t pi = top_pi[k];
								if (seen[pi] || (s1_count >= 276u)) continue;
								seen[pi] = 1;
								s1_indices[s1_count++] = pi;
							}
						}
					}
				}
			}
		}

		const bool luma_opaque = ctx.m_is_luma_only && (!ctx.m_has_alpha);
		// Ultra-high-MSE near-collinear RGB 1D-proj8 variance top-4 Stage-1 injection (eff >= 6, cur_mse >= 600, slam <= 1% wvar)
		if ((!ctx.m_has_alpha) && (!luma_opaque) && (ctx.m_pParams->m_effort >= 6u) && ctx.m_has_best &&
			(p2_cur_wsse >= 600.0 * (double)n * p2_cw_sum) && (ctx.m_sp_direct_slam <= 0.01f * ctx.m_total_wvar) &&
			(pmax > pmin + EPS_SMALL) && (s1_count < 276u))
		{
			uint8_t p8[MAX_BLOCK_PIXELS];
			const float sc8 = 255.0f / (pmax - pmin);
			for (uint32_t i = 0; i < n; i++)
				p8[i] = (uint8_t)round_clamp_i((proj[i] - pmin) * sc8, 0, 255);
			uint16_t pv_pi[4] = {};
			float pv_sc[4] = { 1e30f, 1e30f, 1e30f, 1e30f };
			for (uint32_t pi = 0; pi < num_pats; pi++)
			{
				const unique_partition& up = pats[pi];
				float vs = 0.0f;
				for (uint32_t p = 0; p < 2u; p++)
				{
					const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1u] - up.m_subset_ofs[p]);
					if (cnt <= 1u) continue;
					const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
					uint32_t s1 = 0u, s2v = 0u;
					for (uint32_t k = 0; k < cnt; k++) { const uint32_t v = p8[pIdx[k]]; s1 += v; s2v += v * v; }
					const uint32_t vn = cnt * s2v - s1 * s1;
					if (vn > 0u) vs += (float)vn / (float)cnt;
				}
				if (vs < pv_sc[3])
				{
					uint32_t pos = 3u;
					while ((pos > 0u) && (vs < pv_sc[pos - 1u])) { pv_sc[pos] = pv_sc[pos - 1u]; pv_pi[pos] = pv_pi[pos - 1u]; pos--; }
					pv_sc[pos] = vs; pv_pi[pos] = (uint16_t)pi;
				}
			}
			for (uint32_t k = 0; k < 4u; k++)
			{
				if ((pv_sc[k] < 1e29f) && (!seen[pv_pi[k]]) && (s1_count < 280u))
				{
					seen[pv_pi[k]] = 1;
					s1_indices[s1_count++] = pv_pi[k];
				}
			}
		}

		// Stage 2: Exact 1-pass covariance line-fit reranking (+ variance tie-breaker for grayscale/1D-collinear blocks!)
		// When 2-subset dual-plane is enabled, also score by dual-plane plane-0 line-fit and reserve ~25-33% of Stage-2
		// output slots for top dual-plane-ranked patterns (deduplicated union with single-plane top patterns).
		const uint32_t out_cnt = minimum<uint32_t>(max_out, s1_count);
		const bool eff_p2_dp = (force_p2_dp >= 0) ? (force_p2_dp != 0) : ctx.m_ecfg.m_p2_dual_plane;
		const bool dp_possible_p2 = (!luma_opaque) && ctx.m_enable_dual_plane && ctx.m_allow_mp_dual_plane && eff_p2_dp;
		const bool want_dp_s2 = dp_possible_p2 && (out_cnt >= 2u);
		const bool can_bnb_s2 = ctx.m_has_best && (!luma_opaque) && ((!dp_possible_p2) || want_dp_s2);
		const double s2_bnb_thresh = can_bnb_s2 ? ctx.get_bnb_slam_prune_thresh(ctx.m_has_alpha) : 1e30;

		const bool can_1d_sep_tie = (!luma_opaque) && ((ctx.m_bw > 6u) || (ctx.m_bh > 6u));
		const float lf_tie_thresh = can_1d_sep_tie ? (1e-4f * ctx.m_total_wvar) : -1.0f;
		auto calc_1d_sep_var = [&](const unique_partition& pat) -> float
		{
			// Exact weighted within-row and within-col color variance summed across both subsets.
			// Zero iff every pixel in each subset along every row (or every col) has identical color -> zero 1D grid blur!
			const uint32_t bw = ctx.m_bw, bh = ctx.m_bh;
			const uint32_t nch = ctx.m_has_alpha ? 4u : 3u;
			const uint8_t* pAss = pat.m_part;
			float row_var = 0.0f, col_var = 0.0f;
			for (uint32_t p = 0; p < 2u; p++)
			{
				// Within-row variance for subset p
				for (uint32_t y = 0; y < bh; y++)
				{
					uint32_t cnt = 0;
					float s[4] = {}, s2[4] = {};
					const uint32_t row_base = y * bw;
					for (uint32_t x = 0; x < bw; x++)
					{
						const uint32_t idx = row_base + x;
						if (pAss[idx] == p)
						{
							cnt++;
							for (uint32_t c = 0; c < nch; c++)
							{
								const float v = ctx.m_ch[c][idx];
								s[c] += v;
								s2[c] += v * v;
							}
						}
					}
					if (cnt > 1u)
					{
						const float inv_c = 1.0f / (float)cnt;
						for (uint32_t c = 0; c < nch; c++)
						{
							const float v = s2[c] - s[c] * s[c] * inv_c;
							if (v > 0.0f) row_var += ctx.m_cw_f[c] * v;
						}
					}
				}
				// Within-col variance for subset p
				for (uint32_t x = 0; x < bw; x++)
				{
					uint32_t cnt = 0;
					float s[4] = {}, s2[4] = {};
					for (uint32_t y = 0; y < bh; y++)
					{
						const uint32_t idx = y * bw + x;
						if (pAss[idx] == p)
						{
							cnt++;
							for (uint32_t c = 0; c < nch; c++)
							{
								const float v = ctx.m_ch[c][idx];
								s[c] += v;
								s2[c] += v * v;
							}
						}
					}
					if (cnt > 1u)
					{
						const float inv_c = 1.0f / (float)cnt;
						for (uint32_t c = 0; c < nch; c++)
						{
							const float v = s2[c] - s[c] * s[c] * inv_c;
							if (v > 0.0f) col_var += ctx.m_cw_f[c] * v;
						}
					}
				}
			}
			return minimum(row_var, col_var);
		};

		s2_score* s2 = pb.m_s2;
		s2_score* s2_dp = pb.m_s2_dp;
		uint32_t s2_count = 0;
		uint16_t var_top_pi[4] = {};
		float var_top_v[4] = { 1e30f, 1e30f, 1e30f, 1e30f };
		uint32_t num_var_top = 0u;
		const bool want_near_col_var_p2 = (!ctx.m_has_alpha) && (!luma_opaque) && (ctx.m_pParams->m_effort >= 6u) &&
			ctx.m_has_best && (p2_cur_wsse >= 160.0 * (double)n * p2_cw_sum) &&
			(ctx.m_sp_direct_slam <= 0.03f * ctx.m_total_wvar);
		const bool want_hi_mse_var_p2 = (!luma_opaque) && (ctx.m_pParams->m_effort >= 6u) &&
			ctx.m_has_best && (p2_cur_wsse >= 500.0 * (double)n * p2_cw_sum) &&
			(ctx.m_sp_direct_slam <= 0.08f * ctx.m_total_wvar);
		bool want_spike_var_p2 = false;
		if ((!luma_opaque) && (ctx.m_pParams->m_effort >= 6u) && (n >= 60u) && had_minority_1to4 &&
			ctx.m_has_best && (p2_cur_wsse >= 80.0 * (double)n * p2_cw_sum) &&
			(ctx.m_sp_direct_slam <= 0.03f * ctx.m_total_wvar) &&
			(!want_near_col_var_p2) && (!want_hi_mse_var_p2))
		{
			uint32_t ocnt = 0u;
			for (uint32_t oi = 0; oi < n; oi++)
			{
				float ld = 0.0f;
				for (uint32_t c = 0; c < nch; c++)
					ld = maximum(ld, fabsf(ctx.m_ch[c][oi] - ctx.m_chan_mean[c]));
				if (ld >= 64.0f) { ocnt++; if (ocnt > 4u) break; }
			}
			if ((ocnt >= 1u) && (ocnt <= 4u))
				want_spike_var_p2 = true;
		}
		uint16_t best_raw_lf0_pi = 0u;
		float best_raw_lf0_var = 1e30f;
		bool has_raw_lf0 = false;
		bool any_const_sub_boost = false;
		for (uint32_t i = 0; i < s1_count; i++)
		{
			const uint16_t pi = s1_indices[i];
			float var_wsse = 0.0f, lf_wsse = 0.0f, dp_wsse = 0.0f;
			score_partition_stage2_fused(ctx, pats[pi], 2, !luma_opaque, want_dp_s2, var_wsse, lf_wsse, dp_wsse);
			if ((do_shield || want_near_col_var_p2 || want_hi_mse_var_p2 || want_spike_var_p2) && (var_wsse < var_top_v[3]))
			{
				uint32_t pos = (num_var_top < 4u) ? num_var_top++ : 3u;
				while ((pos > 0u) && (var_wsse < var_top_v[pos - 1u]))
				{
					var_top_v[pos] = var_top_v[pos - 1u];
					var_top_pi[pos] = var_top_pi[pos - 1u];
					pos--;
				}
				var_top_v[pos] = var_wsse;
				var_top_pi[pos] = pi;
			}
			const double s2_lb = want_dp_s2 ? (double)minimum(lf_wsse, dp_wsse) : (double)lf_wsse;
			if (can_bnb_s2 && (s2_lb >= s2_bnb_thresh + 5e-4 * (double)var_wsse))
				continue;
			if ((!luma_opaque) && (lf_wsse <= 1e-4f * ctx.m_total_wvar) && (var_wsse < best_raw_lf0_var))
			{
				best_raw_lf0_var = var_wsse;
				best_raw_lf0_pi = pi;
				has_raw_lf0 = true;
			}
			float tie_var = var_wsse;
			if (can_1d_sep_tie && (lf_wsse <= lf_tie_thresh))
			{
				const float sv = calc_1d_sep_var(pats[pi]);
				if (sv <= 0.10f * var_wsse)
					tie_var = sv + 1e-3f * var_wsse;
			}
			// On exact/near-exact 2-line partitions (e.g. 3-color blocks), prefer partitions that isolate a constant
			// subset (enabling CEM 6 / CEM 4 + higher BISE precision) over 2-color|2-color splits that tie at lf_wsse=0!
			if ((!luma_opaque) && (lf_wsse <= 1e-4f * ctx.m_total_wvar) && (var_wsse > EPS_SMALL))
			{
				const unique_partition& up_t = pats[pi];
				bool has_const_sub = false;
				for (uint32_t p = 0; p < 2u; p++)
				{
					const uint32_t cnt = (uint32_t)(up_t.m_subset_ofs[p + 1u] - up_t.m_subset_ofs[p]);
					if (cnt <= 1u) { has_const_sub = true; break; }
					const uint8_t* pIdx = up_t.m_subset_texels + up_t.m_subset_ofs[p];
					bool sub_c = true;
					for (uint32_t c = 0; c < nch; c++)
					{
						const float* pCh = ctx.m_ch[c];
						float mn = pCh[pIdx[0]], mx = mn;
						for (uint32_t k = 1u; k < cnt; k++)
						{
							const float v = pCh[pIdx[k]];
							if (v < mn) mn = v;
							if (v > mx) mx = v;
						}
						if (mx - mn > 2.0f) { sub_c = false; break; }
					}
					if (sub_c) { has_const_sub = true; break; }
				}
				if (has_const_sub)
				{
					tie_var *= 0.25f;
					any_const_sub_boost = true;
				}
			}
			const float sp_s = luma_opaque ? var_wsse : (lf_wsse + 1e-3f * tie_var);
			s2[s2_count].m_idx = pi;
			s2[s2_count].m_s1_rank = (uint16_t)i;
			s2[s2_count].m_wsse = std::isfinite(sp_s) ? sp_s : 1e30f;

			if (want_dp_s2)
			{
				s2_dp[s2_count].m_idx = pi;
				s2_dp[s2_count].m_s1_rank = (uint16_t)i;
				const float dp_s = dp_wsse + 1e-3f * var_wsse;
				s2_dp[s2_count].m_wsse = std::isfinite(dp_s) ? dp_s : 1e30f;
			}
			s2_count++;
		}
		if (s2_count == 0u)
			return 0u;
		const uint32_t eff_out_cnt = minimum<uint32_t>(out_cnt, s2_count);

		auto s2_cmp = [](const s2_score& a, const s2_score& b)
		{
			if (a.m_wsse != b.m_wsse) return a.m_wsse < b.m_wsse;
			return a.m_s1_rank < b.m_s1_rank;
		};

		// On decimated high-MSE collinear blocks, reserve 1-2 deduplicated Stage-2 slots for the best constant-shield
		// patterns ranked by exact don't-care relaxed anisotropic grid downsample error (never evicting s2[0]).
		uint16_t best_shield_pi[2] = {};
		uint32_t num_best_shield = 0;
		if (do_shield && (eff_out_cnt >= 2u))
		{
			float proj01[MAX_BLOCK_PIXELS];
			const float inv_pr = 1.0f / (pmax - pmin);
			uint32_t imin = 0, imax = 0;
			for (uint32_t i = 0; i < n; i++)
			{
				proj01[i] = clampf((proj[i] - pmin) * inv_pr, 0.0f, 1.0f);
				if (proj[i] == pmin) imin = i;
				if (proj[i] == pmax) imax = i;
			}
			float span_wsq = 0.0f;
			for (uint32_t c = 0; c < nch; c++)
			{
				const float d = ctx.m_ch[c][imax] - ctx.m_ch[c][imin];
				span_wsq += ctx.m_cw_f[c] * d * d;
			}
			if (span_wsq > 1.0f)
			{
				// Probe top-8 Stage-1 matches of each shield mask + top-8 border-hugging dominant-BG shields (at most 32 candidates)
				uint16_t sh_probed[32];
				uint32_t num_sh_probed = 0;
				float best_sc[2] = { 1e30f, 1e30f };
				auto probe_sh = [&](uint16_t pi)
				{
					for (uint32_t q = 0; q < num_sh_probed; q++)
						if (sh_probed[q] == pi) return;
					if (num_sh_probed < 32u) sh_probed[num_sh_probed++] = pi;
					const float sc = eval_const_shield_proxy(ctx, pats[pi], 2u, proj01, span_wsq);
					if (sc < best_sc[0])
					{
						best_sc[1] = best_sc[0]; best_shield_pi[1] = best_shield_pi[0];
						best_sc[0] = sc; best_shield_pi[0] = pi;
					}
					else if (sc < best_sc[1])
					{
						best_sc[1] = sc; best_shield_pi[1] = pi;
					}
				};
				const uint32_t per_mask_probe = minimum<uint32_t>(s1_cap, 8u);
				for (uint32_t m = shield_mask_first; m < shield_mask_end; m++)
					for (uint32_t r = 0; r < per_mask_probe; r++)
						probe_sh(pb.m_mask_top[m][r]);
				for (uint32_t r = 0; r < num_var_top; r++)
					probe_sh(var_top_pi[r]);

				if (sh_info.m_has_dom_bg)
				{
					static const uint32_t DOM_SH_K = 8u;
					uint16_t dom_top_pi[DOM_SH_K] = {};
					int32_t dom_top_sc[DOM_SH_K];
					for (uint32_t k = 0; k < DOM_SH_K; k++) dom_top_sc[k] = -1000000;
					auto m_and_pop = [](const bitmask192& a, const bitmask192& b) -> uint32_t
					{
						return popcnt64(a.m[0] & b.m[0]) + popcnt64(a.m[1] & b.m[1]) + popcnt64(a.m[2] & b.m[2]);
					};
					for (uint32_t pi = 0; pi < num_pats; pi++)
					{
						const unique_partition& up = pats[pi];
						int32_t best_p_sc = -1000000;
						for (uint32_t p = 0; p < 2u; p++)
						{
							const uint32_t leak = m_and_pop(up.m_mask[p], sh_info.m_dom_fg_mask);
							if (leak > 2u) continue;
							const uint32_t bg_cov = m_and_pop(up.m_mask[p], sh_info.m_dom_bg_mask);
							if (bg_cov * 6u < n) continue;
							const uint32_t adj_cov = m_and_pop(up.m_mask[p], sh_info.m_bg_adj_mask);
							const int32_t s = (int32_t)(adj_cov * 8u + bg_cov) - (int32_t)(leak * 32u);
							if (s > best_p_sc) best_p_sc = s;
						}
						if (best_p_sc > dom_top_sc[DOM_SH_K - 1u])
						{
							uint32_t pos = DOM_SH_K - 1u;
							while ((pos > 0u) && (best_p_sc > dom_top_sc[pos - 1u]))
							{
								dom_top_sc[pos] = dom_top_sc[pos - 1u];
								dom_top_pi[pos] = dom_top_pi[pos - 1u];
								pos--;
							}
							dom_top_sc[pos] = best_p_sc;
							dom_top_pi[pos] = (uint16_t)pi;
						}
					}
					for (uint32_t k = 0; k < DOM_SH_K; k++)
						if (dom_top_sc[k] > -1000000) probe_sh(dom_top_pi[k]);

					// On ultra-high-MSE opaque 2-subset blocks (e.g. dark-blue+black low-span shield vs white corners),
					// scan all patterns in 1D proj space for top-4 lowest-variance shields so Stage-1 never misses them.
					const float pv_span = maximum(ctx.m_chan_max[0] - ctx.m_chan_min[0],
						maximum(ctx.m_chan_max[1] - ctx.m_chan_min[1], ctx.m_chan_max[2] - ctx.m_chan_min[2]));
					if ((!ctx.m_has_alpha) && (ctx.m_pParams->m_effort >= 5u) && (pv_span >= 180.0f) &&
						(p2_cur_wsse >= 225.0 * (double)n * p2_cw_sum))
					{
						uint16_t pv_pi[4] = {};
						float pv_sc[4] = { 1e30f, 1e30f, 1e30f, 1e30f };
						for (uint32_t pi = 0; pi < num_pats; pi++)
						{
							const unique_partition& up = pats[pi];
							float vs = 0.0f;
							for (uint32_t p = 0; p < 2u; p++)
							{
								const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1u] - up.m_subset_ofs[p]);
								if (cnt <= 1u) continue;
								const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
								float s1 = 0.0f, s2v = 0.0f;
								for (uint32_t k = 0; k < cnt; k++) { const float v = proj01[pIdx[k]]; s1 += v; s2v += v * v; }
								const float v = s2v - s1 * s1 / (float)cnt;
								if (v > 0.0f) vs += v;
							}
							if (vs < pv_sc[3])
							{
								uint32_t pos = 3u;
								while ((pos > 0u) && (vs < pv_sc[pos - 1u])) { pv_sc[pos] = pv_sc[pos - 1u]; pv_pi[pos] = pv_pi[pos - 1u]; pos--; }
								pv_sc[pos] = vs; pv_pi[pos] = (uint16_t)pi;
							}
						}
						for (uint32_t k = 0; k < 4u; k++)
							if (pv_sc[k] < 1e29f) probe_sh(pv_pi[k]);
					}
				}

				const float cur_best_f = (float)(ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse);
				const float accept_thresh = cur_best_f * 0.65f;
				const uint32_t max_sh = ((ctx.m_pParams->m_effort >= 5u) && (eff_out_cnt >= 4u)) ? 2u : 1u;
				for (uint32_t k = 0; k < max_sh; k++)
					if (best_sc[k] < accept_thresh) num_best_shield++;
			}
		}

		// 1D-collinear non-gray bimodal/trimodal (wr=0) scan for high-MSE decimated UI/text color ramps (eff >= 5):
		// Strictly gated on near-exact 1D collinearity (slam <= 0.1% total_wvar), high contrast (span >= 120),
		// high error (MSE >= 64), and genuinely bimodal/trimodal error (<20% of min subset variance) -> <0.1% photo trigger!
		uint16_t best_col_bt_pi[2] = {};
		uint32_t num_col_bt = 0u;
		const float col_bt_span = maximum(ctx.m_chan_max[0] - ctx.m_chan_min[0],
			maximum(ctx.m_chan_max[1] - ctx.m_chan_min[1], ctx.m_chan_max[2] - ctx.m_chan_min[2]));
		const bool col_bt_hi_mse = (!ctx.m_has_alpha) && (ctx.m_pParams->m_effort >= 6u) &&
			(p2_cur_wsse >= 40.0 * (double)n * p2_cw_sum) && (ctx.m_sp_direct_slam <= 0.005f * ctx.m_total_wvar);
		if ((ctx.m_pParams->m_effort >= 5u) && (n >= 60u) && (!luma_opaque) && ctx.m_has_best &&
			(col_bt_span >= 120.0f) &&
			(((p2_cur_wsse >= 64.0 * (double)n * p2_cw_sum) && (ctx.m_sp_direct_slam <= 0.001f * ctx.m_total_wvar)) || col_bt_hi_mse) &&
			(pmax > pmin + EPS_SMALL))
		{
			uint8_t p8[MAX_BLOCK_PIXELS];
			const float sc8 = 255.0f / (pmax - pmin);
			for (uint32_t i = 0; i < n; i++)
				p8[i] = (uint8_t)round_clamp_i((proj[i] - pmin) * sc8, 0, 255);
			float best_bi_s = 1e30f, best_tri_s = 1e30f, min_var_s = 1e30f;
			uint16_t bi_pi = 0, tri_pi = 0;
			for (uint32_t pi = 0; pi < num_pats; pi++)
			{
				const unique_partition& up = pats[pi];
				uint32_t bi_sum = 0u, tri_sum4 = 0u;
				float var_sum = 0.0f;
				for (uint32_t p = 0; p < 2u; p++)
				{
					const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1u] - up.m_subset_ofs[p]);
					if (cnt <= 1u) continue;
					const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
					uint32_t mn = 255u, mx = 0u, s1 = 0u, s2i = 0u;
					for (uint32_t k = 0; k < cnt; k++)
					{
						const uint32_t v = p8[pIdx[k]];
						if (v < mn) mn = v;
						if (v > mx) mx = v;
						s1 += v; s2i += v * v;
					}
					const uint32_t vn = cnt * s2i - s1 * s1;
					if (vn > 0u) var_sum += (float)vn / (float)cnt;
					if (mx <= mn) continue;
					const uint32_t md2 = mn + mx;
					for (uint32_t k = 0; k < cnt; k++)
					{
						const uint32_t v = p8[pIdx[k]];
						const uint32_t d0 = v - mn, d1 = mx - v;
						const uint32_t d_bi = (d0 < d1) ? d0 : d1;
						const uint32_t v2 = v << 1u;
						const uint32_t dm2 = (v2 >= md2) ? (v2 - md2) : (md2 - v2);
						const uint32_t d_bi2 = d_bi << 1u;
						const uint32_t d_tri2 = (dm2 < d_bi2) ? dm2 : d_bi2;
						bi_sum += d_bi * d_bi;
						tri_sum4 += d_tri2 * d_tri2;
					}
				}
				if (var_sum < min_var_s) min_var_s = var_sum;
				const float bs = (float)bi_sum + 1e-4f * var_sum;
				const float ts = (float)tri_sum4 * 0.25f + 1e-4f * var_sum;
				if (bs < best_bi_s) { best_bi_s = bs; bi_pi = (uint16_t)pi; }
				if (ts < best_tri_s) { best_tri_s = ts; tri_pi = (uint16_t)pi; }
			}
			if ((best_bi_s < 1e29f) && (best_bi_s <= 0.25f * min_var_s))
				best_col_bt_pi[num_col_bt++] = bi_pi;
			if ((best_tri_s < 1e29f) && (best_tri_s <= 0.20f * min_var_s) && ((num_col_bt == 0u) || (tri_pi != bi_pi)))
				best_col_bt_pi[num_col_bt++] = tri_pi;
		}

		const uint32_t buf_cap = minimum<uint32_t>((max_buf > max_out) ? max_buf : max_out, num_pats);
		const bool append_var_p2 = (want_near_col_var_p2 || want_hi_mse_var_p2 || want_spike_var_p2) && (num_var_top > 0u) && (buf_cap > eff_out_cnt);
		if ((!want_dp_s2) && (num_best_shield == 0u) && (num_col_bt == 0u) && (!append_var_p2))
		{
			basisu::partial_sort(s2, s2 + eff_out_cnt, s2 + s2_count, s2_cmp);
			bool has_raw_in_out = false;
			for (uint32_t i = 0; i < eff_out_cnt; i++)
			{
				pOut_unique_indices[i] = s2[i].m_idx;
				if (s2[i].m_idx == best_raw_lf0_pi)
					has_raw_in_out = true;
			}
			// Preserve lowest-raw-variance lf~=0 partition when has_const_sub 0.25x handicap floods all Stage-2 slots.
			if (any_const_sub_boost && has_raw_lf0 && (!has_raw_in_out) && (eff_out_cnt >= 2u))
				pOut_unique_indices[eff_out_cnt - 1u] = best_raw_lf0_pi;
			return eff_out_cnt;
		}

		const bool append_shield = (num_best_shield > 0u) && (buf_cap > eff_out_cnt);
		const uint32_t dp_quota = (want_dp_s2 && (eff_out_cnt >= 2u)) ? maximum<uint32_t>(1u, eff_out_cnt / 3u) : 0u;
		const uint32_t sh_quota = (num_best_shield > 0u)
			? (append_shield ? minimum<uint32_t>(num_best_shield, buf_cap - eff_out_cnt) : minimum<uint32_t>(num_best_shield, maximum<uint32_t>(1u, eff_out_cnt / 2u)))
			: 0u;
		const uint32_t sh_evict = append_shield ? 0u : sh_quota;
		const uint32_t sp_quota = (eff_out_cnt > (dp_quota + sh_evict)) ? (eff_out_cnt - dp_quota - sh_evict) : 1u;
		basisu::partial_sort(s2, s2 + eff_out_cnt, s2 + s2_count, s2_cmp);
		if (dp_quota > 0u)
			basisu::partial_sort(s2_dp, s2_dp + eff_out_cnt, s2_dp + s2_count, s2_cmp);

		uint8_t* picked = pb.m_picked;
		memset(picked, 0, num_pats);
		uint32_t out_written = 0;
		for (uint32_t i = 0; (i < sp_quota) && (out_written < eff_out_cnt); i++)
		{
			const uint16_t pi = s2[i].m_idx;
			if (!picked[pi])
			{
				picked[pi] = 1;
				pOut_unique_indices[out_written++] = pi;
			}
		}
		const uint32_t sp_written = out_written;
		if (!append_shield)
		{
			for (uint32_t k = 0; (k < sh_quota) && (out_written < eff_out_cnt); k++)
			{
				const uint16_t pi = best_shield_pi[k];
				if (!picked[pi])
				{
					picked[pi] = 1;
					pOut_unique_indices[out_written++] = pi;
				}
			}
		}
		if (dp_quota > 0u)
		{
			for (uint32_t i = 0; (i < eff_out_cnt) && (out_written < eff_out_cnt); i++)
			{
				const uint16_t pi = s2_dp[i].m_idx;
				if (!picked[pi])
				{
					picked[pi] = 1;
					pOut_unique_indices[out_written++] = pi;
				}
			}
		}
		for (uint32_t i = sp_quota; (i < eff_out_cnt) && (out_written < eff_out_cnt); i++)
		{
			const uint16_t pi = s2[i].m_idx;
			if (!picked[pi])
			{
				picked[pi] = 1;
				pOut_unique_indices[out_written++] = pi;
			}
		}
		if (any_const_sub_boost && has_raw_lf0 && (!picked[best_raw_lf0_pi]) && (sp_written >= 2u))
		{
			const uint32_t rep_slot = sp_written - 1u;
			picked[pOut_unique_indices[rep_slot]] = 0;
			pOut_unique_indices[rep_slot] = best_raw_lf0_pi;
			picked[best_raw_lf0_pi] = 1;
		}
		if (append_shield)
		{
			const uint32_t sh_out_cap = minimum<uint32_t>(buf_cap, out_written + sh_quota);
			for (uint32_t k = 0; (k < sh_quota) && (out_written < sh_out_cap); k++)
			{
				const uint16_t pi = best_shield_pi[k];
				if (!picked[pi])
				{
					picked[pi] = 1;
					pOut_unique_indices[out_written++] = pi;
				}
			}
		}
		for (uint32_t k = 0; (k < num_col_bt) && (out_written < buf_cap); k++)
		{
			const uint16_t pi = best_col_bt_pi[k];
			if (!picked[pi])
			{
				picked[pi] = 1;
				pOut_unique_indices[out_written++] = pi;
			}
		}
		if (append_var_p2)
		{
			const uint32_t v_lim = minimum<uint32_t>(num_var_top, want_near_col_var_p2 ? 2u : 1u);
			for (uint32_t k = 0; (k < v_lim) && (out_written < buf_cap); k++)
			{
				const uint16_t pi = var_top_pi[k];
				if (!picked[pi])
				{
					picked[pi] = 1;
					pOut_unique_indices[out_written++] = pi;
				}
			}
		}
		return out_written;
	}

	// Deterministic weighted K-means (K = 2, 3, or 4) in scaled color space, returning K cluster bitmasks
	static bool run_weighted_kmeans(
		const block_context& ctx,
		uint32_t K,
		uint32_t seed_variant, // 0: PCA1+maximin, 1: farthest-from-mean+maximin, 2: PCA2+maximin, 3: PCA1+sum-of-dists (3rd triangle vertex)
		bitmask192 out_masks[MAX_PARTITIONS])
	{
		assert((K >= 2) && (K <= 4));
		const uint32_t n = ctx.m_num_pixels;
		const uint32_t nch = ctx.m_has_alpha ? 4u : 3u;

		// Pre-scale pixels by sqrt(cw)
		float sp[MAX_BLOCK_PIXELS][4];
		for (uint32_t i = 0; i < n; i++)
		{
			for (uint32_t c = 0; c < nch; c++)
				sp[i][c] = ctx.m_ch[c][i] * ctx.m_cw_sqrt[c];
			for (uint32_t c = nch; c < 4; c++)
				sp[i][c] = 0.0f;
		}

		auto sq_dist = [&](const float a[4], const float b[4]) -> float
		{
			const float d0 = a[0] - b[0], d1 = a[1] - b[1], d2 = a[2] - b[2], d3 = a[3] - b[3];
			return d0 * d0 + d1 * d1 + d2 * d2 + d3 * d3;
		};

		float cen[MAX_PARTITIONS][4];
		memset(cen, 0, sizeof(cen));

		if ((seed_variant == 0) || (seed_variant == 2) || (seed_variant == 3))
		{
			// Centroids 0 & 1 = min & max along primary (0, 3) or secondary (2) weighted PCA axis
			const float* pAxis = (seed_variant == 2) ? ctx.m_block_pca.m_axis2 : ctx.m_block_pca.m_axis;
			float alen2 = 0.0f;
			for (uint32_t c = 0; c < nch; c++)
				alen2 += pAxis[c] * pAxis[c];
			if (alen2 <= EPS_SMALL)
				return false;

			uint32_t i_min = 0, i_max = 0;
			float v_min = 1e30f, v_max = -1e30f;
			for (uint32_t i = 0; i < n; i++)
			{
				float d = 0.0f;
				for (uint32_t c = 0; c < nch; c++)
					d += (ctx.m_ch[c][i] - ctx.m_block_pca.m_mean[c]) * pAxis[c] * ctx.m_cw_f[c];
				if (d < v_min) { v_min = d; i_min = i; }
				if (d > v_max) { v_max = d; i_max = i; }
			}
			const float min_spread = (seed_variant == 2) ? 0.25f : EPS_SMALL;
			if ((v_min > v_max) || (i_min == i_max) || ((v_max - v_min) <= min_spread))
				return false;
			memcpy(cen[0], sp[i_min], sizeof(float) * 4);
			memcpy(cen[1], sp[i_max], sizeof(float) * 4);
		}
		else
		{
			// Centroid 0 = farthest pixel from block mean; Centroid 1 = farthest from centroid 0
			float mean_s[4] = { 0, 0, 0, 0 };
			for (uint32_t c = 0; c < nch; c++)
				mean_s[c] = ctx.m_chan_mean[c] * ctx.m_cw_sqrt[c];

			uint32_t i0 = 0;
			float best_d = -1.0f;
			for (uint32_t i = 0; i < n; i++)
			{
				const float d = sq_dist(sp[i], mean_s);
				if (d > best_d) { best_d = d; i0 = i; }
			}
			if (best_d < 0.0f)
				return false;
			memcpy(cen[0], sp[i0], sizeof(float) * 4);

			uint32_t i1 = 0;
			best_d = -1.0f;
			for (uint32_t i = 0; i < n; i++)
			{
				const float d = sq_dist(sp[i], cen[0]);
				if (d > best_d) { best_d = d; i1 = i; }
			}
			if (best_d <= EPS_SMALL)
				return false;
			memcpy(cen[1], sp[i1], sizeof(float) * 4);
		}

		// Remaining centroids: maximin farthest-point (variants 0..2) or sum-of-distances 3rd triangle vertex (variant 3)
		for (uint32_t k = 2; k < K; k++)
		{
			uint32_t best_i = 0;
			float best_score = -1.0f;
			float best_raw_min_d = 0.0f;
			for (uint32_t i = 0; i < n; i++)
			{
				float min_d = 1e30f;
				float sum_d = 0.0f;
				for (uint32_t j = 0; j < k; j++)
				{
					const float d = sq_dist(sp[i], cen[j]);
					if (d < min_d) min_d = d;
					sum_d += d;
				}
				if (min_d <= EPS_SMALL)
					continue;
				const float sc = (seed_variant == 3u) ? sum_d : min_d;
				if (sc > best_score)
				{
					best_score = sc;
					best_raw_min_d = min_d;
					best_i = i;
				}
			}
			if ((best_score <= 0.0f) || (best_raw_min_d <= EPS_SMALL))
				return false;
			memcpy(cen[k], sp[best_i], sizeof(float) * 4);
		}

		// 5 iterations of Lloyd's K-means
		uint8_t assign[MAX_BLOCK_PIXELS];
		memset(assign, 0, n);

		for (uint32_t iter = 0; iter < 5; iter++)
		{
			float sum[MAX_PARTITIONS][4];
			uint32_t cnt_k[MAX_PARTITIONS] = { 0, 0, 0, 0 };
			memset(sum, 0, sizeof(sum));
			bool changed = false;

			for (uint32_t i = 0; i < n; i++)
			{
				uint32_t best_k = 0;
				float best_d = sq_dist(sp[i], cen[0]);
				for (uint32_t k = 1; k < K; k++)
				{
					const float d = sq_dist(sp[i], cen[k]);
					if (d < best_d)
					{
						best_d = d;
						best_k = k;
					}
				}
				if (assign[i] != (uint8_t)best_k)
				{
					assign[i] = (uint8_t)best_k;
					changed = true;
				}
				cnt_k[best_k]++;
				for (uint32_t c = 0; c < nch; c++)
					sum[best_k][c] += sp[i][c];
			}

			for (uint32_t k = 0; k < K; k++)
			{
				if (cnt_k[k] > 0u)
				{
					const float inv_w = 1.0f / (float)cnt_k[k];
					for (uint32_t c = 0; c < nch; c++)
						cen[k][c] = sum[k][c] * inv_w;
				}
			}
			if ((iter > 0) && (!changed))
				break;
		}

		for (uint32_t k = 0; k < K; k++)
			out_masks[k].clear();
		for (uint32_t i = 0; i < n; i++)
			out_masks[assign[i]].set_bit(i);
		return true;
	}

	// Best permutation overlap score between K desired bitmasks and K ASTC pattern bitmasks
	static inline uint32_t max_overlap_k3(const bitmask192 d[MAX_PARTITIONS], const bitmask192 p[MAX_PARTITIONS], bool small64)
	{
		uint32_t c00, c01, c02, c10, c11, c12, c20, c21, c22;
		if (small64)
		{
			c00 = popcnt64(d[0].m[0] & p[0].m[0]); c01 = popcnt64(d[0].m[0] & p[1].m[0]); c02 = popcnt64(d[0].m[0] & p[2].m[0]);
			c10 = popcnt64(d[1].m[0] & p[0].m[0]); c11 = popcnt64(d[1].m[0] & p[1].m[0]); c12 = popcnt64(d[1].m[0] & p[2].m[0]);
			c20 = popcnt64(d[2].m[0] & p[0].m[0]); c21 = popcnt64(d[2].m[0] & p[1].m[0]); c22 = popcnt64(d[2].m[0] & p[2].m[0]);
		}
		else
		{
			c00 = d[0].and_popcount(p[0]); c01 = d[0].and_popcount(p[1]); c02 = d[0].and_popcount(p[2]);
			c10 = d[1].and_popcount(p[0]); c11 = d[1].and_popcount(p[1]); c12 = d[1].and_popcount(p[2]);
			c20 = d[2].and_popcount(p[0]); c21 = d[2].and_popcount(p[1]); c22 = d[2].and_popcount(p[2]);
		}

		uint32_t best = c00 + c11 + c22;
		uint32_t t;
		t = c00 + c12 + c21; if (t > best) best = t;
		t = c01 + c10 + c22; if (t > best) best = t;
		t = c01 + c12 + c20; if (t > best) best = t;
		t = c02 + c10 + c21; if (t > best) best = t;
		t = c02 + c11 + c20; if (t > best) best = t;
		return best;
	}

	// Algebraic 4-popcnt exact overlap for K=3 (uses row/col sum identities on full-block partitions; 2.25x fewer popcnts!)
	static inline uint32_t max_overlap_k3_soa64(const uint64_t d[3], const uint32_t dc[3], const block_size_tables::part_soa64& p)
	{
		const uint32_t c00 = popcnt64(d[0] & p.m[0]);
		const uint32_t c01 = popcnt64(d[0] & p.m[1]);
		const uint32_t c10 = popcnt64(d[1] & p.m[0]);
		const uint32_t c11 = popcnt64(d[1] & p.m[1]);
		const uint32_t c02 = dc[0] - c00 - c01;
		const uint32_t c12 = dc[1] - c10 - c11;
		const uint32_t c20 = (uint32_t)p.cnt[0] - c00 - c10;
		const uint32_t c21 = (uint32_t)p.cnt[1] - c01 - c11;
		const uint32_t c22 = (uint32_t)p.cnt[2] - c02 - c12;

		uint32_t best = c00 + c11 + c22;
		uint32_t t;
		t = c00 + c12 + c21; if (t > best) best = t;
		t = c01 + c10 + c22; if (t > best) best = t;
		t = c01 + c12 + c20; if (t > best) best = t;
		t = c02 + c10 + c21; if (t > best) best = t;
		t = c02 + c11 + c20; if (t > best) best = t;
		return best;
	}

	// Algebraic 9-popcnt + 6 pair-maxes exact overlap for K=4 (replaces 16 popcnts + 24-perm loop, bit-exact!)
	static inline uint32_t max_overlap_k4_soa64(const uint64_t d[4], const uint32_t dc[4], const block_size_tables::part_soa64& p)
	{
		const uint32_t c00 = popcnt64(d[0] & p.m[0]), c01 = popcnt64(d[0] & p.m[1]), c02 = popcnt64(d[0] & p.m[2]);
		const uint32_t c10 = popcnt64(d[1] & p.m[0]), c11 = popcnt64(d[1] & p.m[1]), c12 = popcnt64(d[1] & p.m[2]);
		const uint32_t c20 = popcnt64(d[2] & p.m[0]), c21 = popcnt64(d[2] & p.m[1]), c22 = popcnt64(d[2] & p.m[2]);
		const uint32_t c03 = dc[0] - c00 - c01 - c02;
		const uint32_t c13 = dc[1] - c10 - c11 - c12;
		const uint32_t c23 = dc[2] - c20 - c21 - c22;
		const uint32_t c30 = (uint32_t)p.cnt[0] - c00 - c10 - c20;
		const uint32_t c31 = (uint32_t)p.cnt[1] - c01 - c11 - c21;
		const uint32_t c32 = (uint32_t)p.cnt[2] - c02 - c12 - c22;
		const uint32_t c33 = (uint32_t)p.cnt[3] - c03 - c13 - c23;

		uint32_t best = maximum(c00 + c11, c01 + c10) + maximum(c22 + c33, c23 + c32);
		uint32_t t;
		t = maximum(c00 + c12, c02 + c10) + maximum(c21 + c33, c23 + c31); if (t > best) best = t;
		t = maximum(c00 + c13, c03 + c10) + maximum(c21 + c32, c22 + c31); if (t > best) best = t;
		t = maximum(c01 + c12, c02 + c11) + maximum(c20 + c33, c23 + c30); if (t > best) best = t;
		t = maximum(c01 + c13, c03 + c11) + maximum(c20 + c32, c22 + c30); if (t > best) best = t;
		t = maximum(c02 + c13, c03 + c12) + maximum(c20 + c31, c21 + c30); if (t > best) best = t;
		return best;
	}

	static inline uint32_t max_overlap_k4(const bitmask192 d[MAX_PARTITIONS], const bitmask192 p[MAX_PARTITIONS], bool small64)
	{
		uint32_t c[4][4];
		if (small64)
		{
			for (uint32_t a = 0; a < 4; a++)
				for (uint32_t b = 0; b < 4; b++)
					c[a][b] = popcnt64(d[a].m[0] & p[b].m[0]);
		}
		else
		{
			for (uint32_t a = 0; a < 4; a++)
				for (uint32_t b = 0; b < 4; b++)
					c[a][b] = d[a].and_popcount(p[b]);
		}

		// Exact max over all 24 permutations via 6 pair-maxes
		uint32_t best = maximum(c[0][0] + c[1][1], c[0][1] + c[1][0]) + maximum(c[2][2] + c[3][3], c[2][3] + c[3][2]);
		uint32_t t;
		t = maximum(c[0][0] + c[1][2], c[0][2] + c[1][0]) + maximum(c[2][1] + c[3][3], c[2][3] + c[3][1]); if (t > best) best = t;
		t = maximum(c[0][0] + c[1][3], c[0][3] + c[1][0]) + maximum(c[2][1] + c[3][2], c[2][2] + c[3][1]); if (t > best) best = t;
		t = maximum(c[0][1] + c[1][2], c[0][2] + c[1][1]) + maximum(c[2][0] + c[3][3], c[2][3] + c[3][0]); if (t > best) best = t;
		t = maximum(c[0][1] + c[1][3], c[0][3] + c[1][1]) + maximum(c[2][0] + c[3][2], c[2][2] + c[3][0]); if (t > best) best = t;
		t = maximum(c[0][2] + c[1][3], c[0][3] + c[1][2]) + maximum(c[2][0] + c[3][1], c[2][1] + c[3][0]); if (t > best) best = t;
		return best;
	}

	// Find top 3-subset or 4-subset unique partition indices via weighted K-means + exact 192-bit overlap + Stage-2 rerank
	static ASTCG_NOINLINE uint32_t find_best_partitions_3_or_4(
		block_scratch& scratch,
		uint32_t num_parts,
		uint32_t num_restarts,
		uint32_t stage1_top,
		uint16_t* pOut_unique_indices,
		uint32_t max_out,
		uint32_t max_buf = 0u)
	{
		assert((num_parts == 3) || (num_parts == 4));
		const block_context& ctx = scratch.m_ctx;
		const auto& pats = ctx.m_pBs->m_parts[num_parts - 2];
		const uint32_t num_pats = (uint32_t)pats.size();
		if (num_pats == 0)
			return 0;

		const bool e3_hi_luma_p3 = (ctx.m_pParams->m_effort == 3u) && (num_parts == 3u) && (ctx.m_num_pixels >= 64u) && ctx.m_has_best &&
			((ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse) >= 256.0 * (double)ctx.m_num_pixels * (double)ctx.m_cw_sum_rgb);
		if (is_luma_opaque_like(ctx) && ((ctx.m_pParams->m_effort >= ((ctx.m_num_pixels <= 25u) ? 6u : 4u)) || e3_hi_luma_p3))
			return find_best_partitions_luma_opaque(scratch, num_parts, pOut_unique_indices, max_out, max_buf);

		static const uint32_t MAX_DES_SEEDS = 9u;
		bitmask192 desired[MAX_DES_SEEDS][MAX_PARTITIONS] = {};
		uint32_t num_valid_seeds = 0;
		const uint32_t n = ctx.m_num_pixels;
		if (n < num_parts)
			return 0;
		const uint32_t nch = ctx.m_has_alpha ? 4u : 3u;
		const bool small64 = (n <= 64u);

		auto try_add_seed = [&](const bitmask192 cand[MAX_PARTITIONS])
		{
			if (num_valid_seeds >= MAX_DES_SEEDS)
				return;
			for (uint32_t s = 0; s < num_valid_seeds; s++)
			{
				const uint32_t ov = (num_parts == 3u)
					? max_overlap_k3(cand, desired[s], small64)
					: max_overlap_k4(cand, desired[s], small64);
				if (ov == n)
					return; // exact permutation duplicate
			}
			for (uint32_t k = 0; k < num_parts; k++)
				desired[num_valid_seeds][k] = cand[k];
			num_valid_seeds++;
		};

		// Seed order puts PCA+maximin (0) and PCA+sum-of-dists 3rd-vertex (3) first, then farthest-from-mean (1), then PCA2 (2)
		static const uint32_t s_km_order[4] = { 0u, 3u, 1u, 2u };
		const uint32_t km_tries = minimum<uint32_t>(num_restarts, 4u);
		for (uint32_t r = 0; r < km_tries; r++)
		{
			bitmask192 cand[MAX_PARTITIONS] = {};
			if (run_weighted_kmeans(ctx, num_parts, s_km_order[r], cand))
				try_add_seed(cand);
		}

		// 3-line subspace refinement (ASTC subsets are line segments, not balls — nails elongated 3-subset blocks!)
		if ((num_parts == 3u) && (ctx.m_pParams->m_effort >= 5) && (num_valid_seeds > 0u))
		{
			const uint32_t cmask = ctx.m_has_alpha ? 0xFu : 0x7u;
			auto line_dist2 = [&](uint32_t i, const pca_fit_result& l) -> float
			{
				float d[4], dir[4], l2 = 0.0f, dot = 0.0f;
				for (uint32_t c = 0; c < nch; c++)
				{
					d[c] = ctx.m_ch[c][i] - l.m_lo[c];
					dir[c] = l.m_hi[c] - l.m_lo[c];
					l2 += dir[c] * dir[c] * ctx.m_cw_f[c];
					dot += d[c] * dir[c] * ctx.m_cw_f[c];
				}
				const float t = (l2 > EPS_SMALL) ? clampf(dot / l2, 0.0f, 1.0f) : 0.0f;
				float e = 0.0f;
				for (uint32_t c = 0; c < nch; c++)
				{
					const float r = d[c] - dir[c] * t;
					e += r * r * ctx.m_cw_f[c];
				}
				return e;
			};

			const uint32_t refine_seeds = minimum<uint32_t>(num_valid_seeds, (ctx.m_pParams->m_effort >= 6) ? 2u : 1u);
			for (uint32_t si = 0; (si < refine_seeds) && (num_valid_seeds < MAX_DES_SEEDS); si++)
			{
				bitmask192 cur[MAX_PARTITIONS];
				for (uint32_t k = 0; k < 3u; k++) cur[k] = desired[si][k];
				bool ok_ref = false;
				for (uint32_t it = 0; it < 2u; it++)
				{
					uint8_t idx[3][MAX_BLOCK_PIXELS];
					uint32_t cnt[3] = { 0, 0, 0 };
					for (uint32_t i = 0; i < n; i++)
					{
						for (uint32_t k = 0; k < 3u; k++)
						{
							if ((cur[k].m[i >> 6] >> (i & 63u)) & 1u)
							{
								idx[k][cnt[k]++] = (uint8_t)i;
								break;
							}
						}
					}
					if ((cnt[0] == 0u) || (cnt[1] == 0u) || (cnt[2] == 0u))
						break;
					pca_fit_result lines[3];
					for (uint32_t k = 0; k < 3u; k++)
					{
						if (cnt[k] >= 2u)
						{
							weighted_pca_fit(ctx.m_ch, cnt[k], idx[k], ctx.m_cw_sqrt, cmask, false, lines[k], ctx.m_pSimd);
						}
						else
						{
							const uint32_t pi = idx[k][0];
							for (uint32_t c = 0; c < 4u; c++)
								lines[k].m_lo[c] = lines[k].m_hi[c] = ctx.m_ch[c][pi];
						}
					}
					bitmask192 nxt[MAX_PARTITIONS];
					for (uint32_t k = 0; k < 3u; k++) nxt[k].clear();
					uint32_t ncnt[3] = { 0, 0, 0 };
					for (uint32_t i = 0; i < n; i++)
					{
						uint32_t bk = 0;
						float bd = line_dist2(i, lines[0]);
						for (uint32_t k = 1u; k < 3u; k++)
						{
							const float d = line_dist2(i, lines[k]);
							if (d < bd) { bd = d; bk = k; }
						}
						nxt[bk].set_bit(i);
						ncnt[bk]++;
					}
					if ((ncnt[0] == 0u) || (ncnt[1] == 0u) || (ncnt[2] == 0u))
						break;
					bool same = true;
					for (uint32_t k = 0; k < 3u; k++)
						if ((nxt[k].m[0] != cur[k].m[0]) || (nxt[k].m[1] != cur[k].m[1]) || (nxt[k].m[2] != cur[k].m[2]))
							same = false;
					if (same)
						break;
					for (uint32_t k = 0; k < 3u; k++) cur[k] = nxt[k];
					ok_ref = true;
				}
				if (ok_ref)
					try_add_seed(cur);
			}
		}

		// Constant-region "don't-care" shield seed (single strongest geometry) + dominant-BG info for decimated high-MSE 3/4-subset blocks
		bool do_shield = false;
		const_shield_info sh_info = {};
		bitmask192 shield_des[MAX_PARTITIONS] = {};
		bool has_shield_des = false;
		if ((ctx.m_pParams->m_effort >= 3u) && want_const_shield_search(ctx))
		{
			compute_const_shield_info(ctx, sh_info);
			const uint32_t bw = ctx.m_bw, bh = ctx.m_bh;
			const uint32_t n_sh = num_parts - 1u;
			const uint32_t c_cnt = (sh_info.m_has_col_mask && (sh_info.m_num_const_cols >= n_sh)) ? sh_info.m_col_cnt1 : 0u;
			const uint32_t r_cnt = (sh_info.m_has_row_mask && (sh_info.m_num_const_rows >= n_sh)) ? sh_info.m_row_cnt1 : 0u;
			const uint32_t b_cnt = (sh_info.m_has_bg_mask  && (sh_info.m_bg_cnt1 >= n_sh)) ? sh_info.m_bg_cnt1 : 0u;
			const uint32_t mc_cnt = ((sh_info.m_num_multi_ccol_clusters >= 2u) && (sh_info.m_num_multi_ccol_clusters <= n_sh) && (sh_info.m_num_multi_ccols >= n_sh))
				? (sh_info.m_num_multi_ccols * bh) : 0u;
			const uint32_t mr_cnt = ((sh_info.m_num_multi_crow_clusters >= 2u) && (sh_info.m_num_multi_crow_clusters <= n_sh) && (sh_info.m_num_multi_crows >= n_sh))
				? (sh_info.m_num_multi_crows * bw) : 0u;
			bitmask192 cand[MAX_PARTITIONS] = {};
			bool built_cand = false;
			if ((mc_cnt > c_cnt) && (mc_cnt >= mr_cnt) && (mc_cnt >= r_cnt) && (mc_cnt >= b_cnt))
			{
				// Assign each distinct constant-column color cluster its own subset(s), and non-constant columns to cand[n_sh]
				const uint32_t ncl = sh_info.m_num_multi_ccol_clusters;
				uint32_t cl_sz[3] = {};
				for (uint32_t x = 0; x < bw; x++)
					if (sh_info.m_multi_ccol_id[x] < ncl) cl_sz[sh_info.m_multi_ccol_id[x]]++;
				uint32_t sub_start[3] = {}, sub_cnt[3] = {};
				uint32_t extra = n_sh - ncl;
				uint32_t cur_s = 0u;
				for (uint32_t cid = 0; cid < ncl; cid++)
				{
					sub_start[cid] = cur_s;
					sub_cnt[cid] = 1u;
					if ((extra > 0u) && (cl_sz[cid] >= 2u))
					{
						const uint32_t add = minimum<uint32_t>(extra, cl_sz[cid] - 1u);
						sub_cnt[cid] += add;
						extra -= add;
					}
					cur_s += sub_cnt[cid];
				}
				uint32_t cl_seen[3] = {};
				for (uint32_t x = 0; x < bw; x++)
				{
					const uint8_t cid = sh_info.m_multi_ccol_id[x];
					const uint32_t sub = (cid < ncl)
						? (sub_start[cid] + (cl_seen[cid]++ * sub_cnt[cid]) / cl_sz[cid])
						: n_sh;
					for (uint32_t y = 0; y < bh; y++) cand[sub].set_bit(y * bw + x);
				}
				built_cand = true;
			}
			else if ((mr_cnt > r_cnt) && (mr_cnt >= c_cnt) && (mr_cnt >= b_cnt))
			{
				const uint32_t ncl = sh_info.m_num_multi_crow_clusters;
				uint32_t cl_sz[3] = {};
				for (uint32_t y = 0; y < bh; y++)
					if (sh_info.m_multi_crow_id[y] < ncl) cl_sz[sh_info.m_multi_crow_id[y]]++;
				uint32_t sub_start[3] = {}, sub_cnt[3] = {};
				uint32_t extra = n_sh - ncl;
				uint32_t cur_s = 0u;
				for (uint32_t cid = 0; cid < ncl; cid++)
				{
					sub_start[cid] = cur_s;
					sub_cnt[cid] = 1u;
					if ((extra > 0u) && (cl_sz[cid] >= 2u))
					{
						const uint32_t add = minimum<uint32_t>(extra, cl_sz[cid] - 1u);
						sub_cnt[cid] += add;
						extra -= add;
					}
					cur_s += sub_cnt[cid];
				}
				uint32_t cl_seen[3] = {};
				for (uint32_t y = 0; y < bh; y++)
				{
					const uint8_t cid = sh_info.m_multi_crow_id[y];
					const uint32_t sub = (cid < ncl)
						? (sub_start[cid] + (cl_seen[cid]++ * sub_cnt[cid]) / cl_sz[cid])
						: n_sh;
					for (uint32_t x = 0; x < bw; x++) cand[sub].set_bit(y * bw + x);
				}
				built_cand = true;
			}
			else if ((c_cnt >= r_cnt) && (c_cnt >= b_cnt) && (c_cnt > 0u))
			{
				bool col_used[12] = {};
				for (uint32_t k = 0; k < sh_info.m_num_const_cols; k++)
				{
					const uint32_t x = sh_info.m_const_cols[k];
					const uint32_t sub = (k * n_sh) / sh_info.m_num_const_cols;
					col_used[x] = true;
					for (uint32_t y = 0; y < bh; y++) cand[sub].set_bit(y * bw + x);
				}
				for (uint32_t x = 0; x < bw; x++)
					if (!col_used[x])
						for (uint32_t y = 0; y < bh; y++) cand[n_sh].set_bit(y * bw + x);
				built_cand = true;
			}
			else if ((r_cnt >= b_cnt) && (r_cnt > 0u))
			{
				bool row_used[12] = {};
				for (uint32_t k = 0; k < sh_info.m_num_const_rows; k++)
				{
					const uint32_t y = sh_info.m_const_rows[k];
					const uint32_t sub = (k * n_sh) / sh_info.m_num_const_rows;
					row_used[y] = true;
					for (uint32_t x = 0; x < bw; x++) cand[sub].set_bit(y * bw + x);
				}
				for (uint32_t y = 0; y < bh; y++)
					if (!row_used[y])
						for (uint32_t x = 0; x < bw; x++) cand[n_sh].set_bit(y * bw + x);
				built_cand = true;
			}
			else if (b_cnt > 0u)
			{
				uint32_t bg_seen = 0;
				for (uint32_t y = 0; y < bh; y++)
				{
					for (uint32_t x = 0; x < bw; x++)
					{
						const uint32_t idx = y * bw + x;
						if ((x < sh_info.m_ax0) || (x > sh_info.m_ax1) || (y < sh_info.m_ay0) || (y > sh_info.m_ay1))
						{
							const uint32_t sub = (bg_seen * n_sh) / sh_info.m_bg_cnt1;
							cand[sub].set_bit(idx);
							bg_seen++;
						}
						else
						{
							cand[n_sh].set_bit(idx);
						}
					}
				}
				built_cand = true;
			}
			if (built_cand)
			{
				bool all_nonempty = true;
				for (uint32_t k = 0; k < num_parts; k++)
					if ((cand[k].m[0] | cand[k].m[1] | cand[k].m[2]) == 0u) { all_nonempty = false; break; }
				if (all_nonempty)
				{
					for (uint32_t k = 0; k < num_parts; k++)
						shield_des[k] = cand[k];
					has_shield_des = true;
				}
			}
			do_shield = has_shield_des || sh_info.m_has_dom_bg;
		}

		const double min34_cw_sum = (double)(ctx.m_cw[0] + ctx.m_cw[1] + ctx.m_cw[2] + (ctx.m_has_alpha ? ctx.m_cw[3] : 0u));
		const double min34_cur_wsse = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse;
		const double hi_mse_thresh_34 = ctx.m_has_alpha ? (((num_parts == 4u) && (n <= 64u)) ? 115.0 : 140.0) : 165.0;
		const bool hi_mse_e6_34 = (ctx.m_pParams->m_effort >= 6u) && ctx.m_has_best && (min34_cur_wsse >= hi_mse_thresh_34 * (double)n * min34_cw_sum);
		uint32_t s1_k = minimum<uint32_t>(stage1_top, minimum<uint32_t>(num_pats, 256u));
		if (hi_mse_e6_34)
		{
			const uint32_t exp_k = minimum<uint32_t>(num_pats, (num_parts == 3u) ? 96u : 64u);
			if (exp_k > s1_k) s1_k = exp_k;
		}
		else if ((ctx.m_pParams->m_effort == 3u) && (num_parts == 3u) && ctx.m_has_best)
		{
			const double p3_e3_den = (double)n * min34_cw_sum;
			if (min34_cur_wsse >= 900.0 * p3_e3_den)
			{
				const uint32_t exp_k = minimum<uint32_t>(num_pats, 48u);
				if (exp_k > s1_k) s1_k = exp_k;
			}
			else if ((n <= 64u) && (min34_cur_wsse >= 280.0 * p3_e3_den))
			{
				const uint32_t exp_k = minimum<uint32_t>(num_pats, 24u);
				if (exp_k > s1_k) s1_k = exp_k;
			}
		}
		if (s1_k == 0)
			return 0;

		const uint32_t min34_min_n = ctx.m_has_alpha ? 16u : 32u;
		const double min34_floor_mse = ((num_valid_seeds == 0u) && (ctx.m_pParams->m_effort >= 5u) && (n >= 60u)) ? 0.25 : 16.0;
		const bool want_min34 = (ctx.m_pParams->m_effort >= 3u) && (n >= min34_min_n) && (s1_k >= 8u) &&
			ctx.m_has_best && (min34_cur_wsse >= min34_floor_mse * (double)n * min34_cw_sum);
		const bool want_2col_fallback = (ctx.m_pParams->m_effort >= 6u) && (num_valid_seeds == 0u) && (!ctx.m_has_alpha) &&
			(ctx.m_total_wvar > 1.0f) && (ctx.m_sp_direct_slam <= 1e-4f * ctx.m_total_wvar);

		if ((num_valid_seeds == 0) && (!want_min34) && (!do_shield) && (!want_2col_fallback))
			return 0;

		auto pb_scope = scratch.activate_part();
		auto& pb = pb_scope.get();
		auto& seed_top = pb.m_mask_top;
		if (num_valid_seeds > 0u)
		{
			uint8_t* dists = pb.m_dists;
			const uint32_t max_ov = n;
			for (uint32_t s = 0; s < num_valid_seeds; s++)
			{
				const bitmask192* use_des = desired[s];
				if (small64 && (!ctx.m_pBs->m_p34_soa64[num_parts - 3u].empty()))
				{
					const auto* pSoa = ctx.m_pBs->m_p34_soa64[num_parts - 3u].data();
					uint64_t dm[4] = {};
					uint32_t dc[4] = {};
					for (uint32_t k = 0; k < num_parts; k++)
					{
						dm[k] = use_des[k].m[0];
						dc[k] = popcnt64(dm[k]);
					}
					for (uint32_t pi = 0; pi < num_pats; pi++)
					{
						const uint32_t ov = (num_parts == 3u)
							? max_overlap_k3_soa64(dm, dc, pSoa[pi])
							: max_overlap_k4_soa64(dm, dc, pSoa[pi]);
						dists[pi] = (uint8_t)((ov <= max_ov) ? (max_ov - ov) : 0u);
					}
					select_top_k_by_u8_dist(dists, num_pats, max_ov, s1_k, seed_top[s], ctx.m_pSimd);
				}
				else
				{
					for (uint32_t pi = 0; pi < num_pats; pi++)
					{
						const uint32_t ov = (num_parts == 3)
							? max_overlap_k3(use_des, pats[pi].m_mask, false)
							: max_overlap_k4(use_des, pats[pi].m_mask, false);
						dists[pi] = (uint8_t)((ov <= max_ov) ? (max_ov - ov) : 0u);
					}
					select_top_k_by_u8_dist(dists, num_pats, max_ov, s1_k, seed_top[s], ctx.m_pSimd);
				}
			}
		}

		// Per-restart round-robin deduplicated Stage-1 quotas so adding higher-effort restarts never evicts earlier matches.
		uint16_t s1_indices[288];
		uint32_t s1_count = 0;
		uint32_t cursor[MAX_DES_SEEDS] = {};
		uint8_t* seen = pb.m_seen;
		memset(seen, 0, num_pats);
		while ((num_valid_seeds > 0u) && (s1_count < s1_k))
		{
			bool any_added = false;
			for (uint32_t s = 0; (s < num_valid_seeds) && (s1_count < s1_k); s++)
			{
				while (cursor[s] < s1_k)
				{
					const uint16_t pi = seed_top[s][cursor[s]++];
					if (!seen[pi])
					{
						seen[pi] = 1;
						s1_indices[s1_count++] = pi;
						any_added = true;
						break;
					}
				}
			}
			if (!any_added)
				break;
		}

		// 2-color / collinear <K-color fallback when K-means yields 0 seeds (0% photo overhead)
		if (want_2col_fallback)
		{
			float proj[MAX_BLOCK_PIXELS];
			float pmin = 1e30f, pmax = -1e30f;
			for (uint32_t i = 0; i < n; i++)
			{
				float d = 0.0f;
				for (uint32_t c = 0; c < nch; c++)
					d += (ctx.m_ch[c][i] - ctx.m_block_pca.m_mean[c]) * ctx.m_block_pca.m_axis[c] * ctx.m_cw_f[c];
				proj[i] = d;
				if (d < pmin) pmin = d;
				if (d > pmax) pmax = d;
			}
			if (pmax > pmin + EPS_SMALL)
			{
				uint8_t p8[MAX_BLOCK_PIXELS];
				const float sc8 = 255.0f / (pmax - pmin);
				for (uint32_t i = 0; i < n; i++)
					p8[i] = (uint8_t)round_clamp_i((proj[i] - pmin) * sc8, 0, 255);
				static const uint32_t TOP_2C_K = 12u;
				uint16_t top_pi[TOP_2C_K] = {};
				float top_sc[TOP_2C_K];
				for (uint32_t k = 0; k < TOP_2C_K; k++) top_sc[k] = 1e30f;
				for (uint32_t pi = 0; pi < num_pats; pi++)
				{
					const unique_partition& up = pats[pi];
					float vs = 0.0f;
					for (uint32_t p = 0; p < num_parts; p++)
					{
						const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1u] - up.m_subset_ofs[p]);
						if (cnt <= 1u) continue;
						const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
						uint32_t s1 = 0u, s2v = 0u;
						for (uint32_t k = 0; k < cnt; k++) { const uint32_t v = p8[pIdx[k]]; s1 += v; s2v += v * v; }
						const uint32_t vn = cnt * s2v - s1 * s1;
						if (vn > 0u) vs += (float)vn / (float)cnt;
					}
					if (vs < top_sc[TOP_2C_K - 1u])
					{
						uint32_t pos = TOP_2C_K - 1u;
						while ((pos > 0u) && (vs < top_sc[pos - 1u])) { top_sc[pos] = top_sc[pos - 1u]; top_pi[pos] = top_pi[pos - 1u]; pos--; }
						top_sc[pos] = vs; top_pi[pos] = (uint16_t)pi;
					}
				}
				for (uint32_t k = 0; k < TOP_2C_K; k++)
					if ((top_sc[k] < 1e29f) && (!seen[top_pi[k]]) && (s1_count < 288u)) { seen[top_pi[k]] = 1; s1_indices[s1_count++] = top_pi[k]; }
			}
		}

		// Non-evicting K=4 2-color-per-subset cover scan for 3/4-subset non-collinear blocks:
		// ASTC subsets represent 1D line segments (<=2 colors exact), so splitting 1-2 dominant colors across
		// multiple subsets can yield 0 line-fit error even when K=3/K=4 color-disjoint overlap rejects the partition.
		// For p=4 (eff >= 6, n <= 64, MSE >= 600), reuse already-computed desired[num_valid_seeds >= 2 ? 1 : 0] (zero extra K-means).
		const bool km4_luma_opaque = ctx.m_is_luma_only && (!ctx.m_has_alpha);
		const bool km4_base_hi = (min34_cur_wsse >= 36.0 * (double)n * min34_cw_sum) &&
			(ctx.m_sp_direct_slam > 0.10f * ctx.m_total_wvar);
		const bool km4_p3 = (num_parts == 3u) && ctx.m_has_best &&
			(((ctx.m_pParams->m_effort >= 5u) && (!ctx.m_is_luma_only) && km4_base_hi) ||
			 ((ctx.m_pParams->m_effort >= 6u) && (!km4_luma_opaque) &&
			  (km4_base_hi || ((min34_cur_wsse >= 400.0 * (double)n * min34_cw_sum) && (ctx.m_sp_direct_slam > 0.02f * ctx.m_total_wvar)))));
		const bool km4_ext_p4 = (num_parts == 4u) && (n <= 64u) && (num_valid_seeds > 0u) && (ctx.m_pParams->m_effort >= 6u) && (!km4_luma_opaque) &&
			ctx.m_has_best && (min34_cur_wsse >= 600.0 * (double)n * min34_cw_sum) &&
			(ctx.m_sp_direct_slam > 0.10f * ctx.m_total_wvar);
		if (km4_p3 || km4_ext_p4)
		{
			bitmask192 km4_local[MAX_PARTITIONS] = {};
			const bitmask192* km4 = nullptr;
			if (num_parts == 4u)
				km4 = desired[(num_valid_seeds >= 2u) ? 1u : 0u];
			else if (run_weighted_kmeans(ctx, 4u, 1u, km4_local) || run_weighted_kmeans(ctx, 3u, 1u, km4_local))
				km4 = km4_local;
			if (km4 != nullptr)
			{
				auto leak_of4 = [](uint32_t v0, uint32_t v1, uint32_t v2, uint32_t v3) -> uint32_t
				{
					uint32_t m1 = v0, m2 = v1;
					if (m2 > m1) { const uint32_t t = m1; m1 = m2; m2 = t; }
					if (v2 > m1) { m2 = m1; m1 = v2; } else if (v2 > m2) { m2 = v2; }
					if (v3 > m1) { m2 = m1; m1 = v3; } else if (v3 > m2) { m2 = v3; }
					return (v0 + v1 + v2 + v3) - m1 - m2;
				};
				static const uint32_t TOP_KM4_MAX = 12u;
				const uint32_t top_km4_k = (num_parts == 4u) ? 12u : ((ctx.m_pParams->m_effort >= 6u) ? 8u : 6u);
				uint16_t km4_top_pi[TOP_KM4_MAX] = {};
				uint32_t km4_top_sc[TOP_KM4_MAX];
				for (uint32_t k = 0; k < top_km4_k; k++) km4_top_sc[k] = 0xFFFFFFFFu;
				const uint32_t max_leak = (num_parts == 4u) ? (n / 6u) : ((ctx.m_pParams->m_effort >= 6u) ? (n >> 3u) : minimum<uint32_t>(n >> 3u, 4u));
				auto push_km4 = [&](uint32_t pi, uint32_t leak)
				{
					if ((leak <= max_leak) && (leak < km4_top_sc[top_km4_k - 1u]))
					{
						uint32_t pos = top_km4_k - 1u;
						while ((pos > 0u) && (leak < km4_top_sc[pos - 1u]))
						{
							km4_top_sc[pos] = km4_top_sc[pos - 1u];
							km4_top_pi[pos] = km4_top_pi[pos - 1u];
							pos--;
						}
						km4_top_sc[pos] = leak;
						km4_top_pi[pos] = (uint16_t)pi;
					}
				};

				if (small64 && (!ctx.m_pBs->m_p34_soa64[num_parts - 3u].empty()))
				{
					const auto* pSoa = ctx.m_pBs->m_p34_soa64[num_parts - 3u].data();
					const uint64_t k0 = km4[0].m[0], k1 = km4[1].m[0], k2 = km4[2].m[0];
					const uint32_t kc0 = popcnt64(k0), kc1 = popcnt64(k1), kc2 = popcnt64(k2);
					const uint32_t kc3 = popcnt64(km4[3].m[0]);
					if (num_parts == 3u)
					{
						for (uint32_t pi = 0; pi < num_pats; pi++)
						{
							const uint64_t pm0 = pSoa[pi].m[0], pm1 = pSoa[pi].m[1];
							const uint32_t a0 = popcnt64(pm0 & k0), a1 = popcnt64(pm0 & k1), a2 = popcnt64(pm0 & k2);
							const uint32_t a3 = (uint32_t)pSoa[pi].cnt[0] - a0 - a1 - a2;
							const uint32_t b0 = popcnt64(pm1 & k0), b1 = popcnt64(pm1 & k1), b2 = popcnt64(pm1 & k2);
							const uint32_t b3 = (uint32_t)pSoa[pi].cnt[1] - b0 - b1 - b2;
							const uint32_t c0 = kc0 - a0 - b0, c1 = kc1 - a1 - b1, c2 = kc2 - a2 - b2, c3 = kc3 - a3 - b3;
							push_km4(pi, leak_of4(a0, a1, a2, a3) + leak_of4(b0, b1, b2, b3) + leak_of4(c0, c1, c2, c3));
						}
					}
					else
					{
						for (uint32_t pi = 0; pi < num_pats; pi++)
						{
							const uint64_t pm0 = pSoa[pi].m[0], pm1 = pSoa[pi].m[1], pm2 = pSoa[pi].m[2];
							const uint32_t a0 = popcnt64(pm0 & k0), a1 = popcnt64(pm0 & k1), a2 = popcnt64(pm0 & k2);
							const uint32_t a3 = (uint32_t)pSoa[pi].cnt[0] - a0 - a1 - a2;
							const uint32_t b0 = popcnt64(pm1 & k0), b1 = popcnt64(pm1 & k1), b2 = popcnt64(pm1 & k2);
							const uint32_t b3 = (uint32_t)pSoa[pi].cnt[1] - b0 - b1 - b2;
							const uint32_t c0 = popcnt64(pm2 & k0), c1 = popcnt64(pm2 & k1), c2 = popcnt64(pm2 & k2);
							const uint32_t c3 = (uint32_t)pSoa[pi].cnt[2] - c0 - c1 - c2;
							const uint32_t d0 = kc0 - a0 - b0 - c0, d1 = kc1 - a1 - b1 - c1, d2 = kc2 - a2 - b2 - c2, d3 = kc3 - a3 - b3 - c3;
							push_km4(pi, leak_of4(a0, a1, a2, a3) + leak_of4(b0, b1, b2, b3) + leak_of4(c0, c1, c2, c3) + leak_of4(d0, d1, d2, d3));
						}
					}
				}
				else if (num_parts == 3u)
				{
					auto pop192 = [](const bitmask192& a, const bitmask192& b) -> uint32_t
					{
						return popcnt64(a.m[0] & b.m[0]) + popcnt64(a.m[1] & b.m[1]) + popcnt64(a.m[2] & b.m[2]);
					};
					uint32_t kc[4];
					for (uint32_t c = 0; c < 4u; c++) kc[c] = pop192(km4[c], km4[c]);
					for (uint32_t pi = 0; pi < num_pats; pi++)
					{
						const unique_partition& up = pats[pi];
						const uint32_t sz0 = (uint32_t)(up.m_subset_ofs[1] - up.m_subset_ofs[0]);
						const uint32_t sz1 = (uint32_t)(up.m_subset_ofs[2] - up.m_subset_ofs[1]);
						const uint32_t a0 = pop192(up.m_mask[0], km4[0]), a1 = pop192(up.m_mask[0], km4[1]), a2 = pop192(up.m_mask[0], km4[2]);
						const uint32_t a3 = sz0 - a0 - a1 - a2;
						const uint32_t b0 = pop192(up.m_mask[1], km4[0]), b1 = pop192(up.m_mask[1], km4[1]), b2 = pop192(up.m_mask[1], km4[2]);
						const uint32_t b3 = sz1 - b0 - b1 - b2;
						const uint32_t c0 = kc[0] - a0 - b0, c1 = kc[1] - a1 - b1, c2 = kc[2] - a2 - b2, c3 = kc[3] - a3 - b3;
						push_km4(pi, leak_of4(a0, a1, a2, a3) + leak_of4(b0, b1, b2, b3) + leak_of4(c0, c1, c2, c3));
					}
				}
				for (uint32_t k = 0; k < top_km4_k; k++)
				{
					if ((km4_top_sc[k] != 0xFFFFFFFFu) && (!seen[km4_top_pi[k]]) && (s1_count < 288u))
					{
						seen[km4_top_pi[k]] = 1;
						s1_indices[s1_count++] = km4_top_pi[k];
					}
				}
			}
		}

		// Non-evicting sparse-minority covering scan for 3/4-subset blocks (e.g. chroma-key sprites / corner details
		// where >=83% of pixels are a single flat background and 1..16 minority pixels must land cleanly in 1-2 subsets).
		if (want_min34)
		{
			const uint32_t bw = ctx.m_bw, bh = ctx.m_bh;
			const uint32_t probes[5] = { 0u, bw - 1u, (bh - 1u) * bw, n - 1u, (bh >> 1u) * bw + (bw >> 1u) };
			uint32_t best_bg_cnt = 0;
			float bg[4] = {};
			for (uint32_t pi = 0; pi < 5u; pi++)
			{
				const uint32_t pidx = probes[pi];
				uint32_t cnt = 0;
				for (uint32_t i = 0; i < n; i++)
				{
					float d = 0.0f;
					for (uint32_t c = 0; c < nch; c++)
						d = maximum(d, fabsf(ctx.m_ch[c][i] - ctx.m_ch[c][pidx]));
					if (d <= 6.0f) cnt++;
				}
				if (cnt > best_bg_cnt)
				{
					best_bg_cnt = cnt;
					for (uint32_t c = 0; c < nch; c++) bg[c] = ctx.m_ch[c][pidx];
				}
			}
			const uint32_t min_cnt = n - best_bg_cnt;
			const uint32_t max_min_cnt = (n >= 60u) ? 32u : (ctx.m_has_alpha ? 8u : 16u);
			const bool min_frac_ok = ctx.m_has_alpha ? (min_cnt * 5u <= n * 2u) : (min_cnt * 4u <= n);
			if ((min_cnt >= 1u) && (min_cnt <= max_min_cnt) && min_frac_ok)
			{
				bitmask192 mm; mm.clear();
				uint8_t min_idx[32];
				uint32_t mc = 0;
				for (uint32_t i = 0; i < n; i++)
				{
					float d = 0.0f;
					for (uint32_t c = 0; c < nch; c++)
						d = maximum(d, fabsf(ctx.m_ch[c][i] - bg[c]));
					if (d > 6.0f)
					{
						mm.set_bit(i);
						if (mc < 32u) min_idx[mc++] = (uint8_t)i;
					}
				}

				// If 2..32 minority pixels contain 2 (or 3 for RGBA) widely separated colors (>=64 LSB apart), build 2-way / 3-way splits
				bool has_split_mm = false;
				bitmask192 mm_a, mm_b; mm_a.clear(); mm_b.clear();
				uint32_t cnt_a = 0, cnt_b = 0;
				bool has_split3_mm = false;
				bitmask192 mm3_a, mm3_b, mm3_c; mm3_a.clear(); mm3_b.clear(); mm3_c.clear();
				uint32_t cnt3_a = 0, cnt3_b = 0, cnt3_c = 0;
				if ((mc >= 2u) && (mc <= 32u))
				{
					uint32_t ia = 0, ib = 1;
					float best_pd = 0.0f;
					for (uint32_t u = 0; u < mc; u++)
					{
						for (uint32_t v = u + 1u; v < mc; v++)
						{
							float d = 0.0f;
							for (uint32_t c = 0; c < nch; c++)
								d = maximum(d, fabsf(ctx.m_ch[c][min_idx[u]] - ctx.m_ch[c][min_idx[v]]));
							if (d > best_pd) { best_pd = d; ia = u; ib = v; }
						}
					}
					if (best_pd >= 64.0f)
					{
						const uint32_t pa = min_idx[ia], pb_i = min_idx[ib];
						for (uint32_t u = 0; u < mc; u++)
						{
							const uint32_t idx = min_idx[u];
							float da = 0.0f, db = 0.0f;
							for (uint32_t c = 0; c < nch; c++)
							{
								const float xa = ctx.m_ch[c][idx] - ctx.m_ch[c][pa];
								const float xb = ctx.m_ch[c][idx] - ctx.m_ch[c][pb_i];
								da += xa * xa * ctx.m_cw_f[c];
								db += xb * xb * ctx.m_cw_f[c];
							}
							if (da <= db) { mm_a.set_bit(idx); cnt_a++; }
							else { mm_b.set_bit(idx); cnt_b++; }
						}
						has_split_mm = (cnt_a > 0u) && (cnt_b > 0u);

						// 3-way farthest-point split on RGBA when a 3rd minority pixel is >=64 LSB from both pa and pb_i
						if (ctx.m_has_alpha && has_split_mm && (mc >= 3u) && (mc <= 12u))
						{
							uint32_t ic = 0;
							float best_cd = 0.0f;
							for (uint32_t u = 0; u < mc; u++)
							{
								if ((u == ia) || (u == ib)) continue;
								const uint32_t idx = min_idx[u];
								float da_m = 0.0f, db_m = 0.0f;
								for (uint32_t c = 0; c < nch; c++)
								{
									da_m = maximum(da_m, fabsf(ctx.m_ch[c][idx] - ctx.m_ch[c][pa]));
									db_m = maximum(db_m, fabsf(ctx.m_ch[c][idx] - ctx.m_ch[c][pb_i]));
								}
								const float md = minimum(da_m, db_m);
								if (md > best_cd) { best_cd = md; ic = u; }
							}
							if (best_cd >= 64.0f)
							{
								const uint32_t pc = min_idx[ic];
								for (uint32_t u = 0; u < mc; u++)
								{
									const uint32_t idx = min_idx[u];
									float da = 0.0f, db = 0.0f, dc = 0.0f;
									for (uint32_t c = 0; c < nch; c++)
									{
										const float xa = ctx.m_ch[c][idx] - ctx.m_ch[c][pa];
										const float xb = ctx.m_ch[c][idx] - ctx.m_ch[c][pb_i];
										const float xc = ctx.m_ch[c][idx] - ctx.m_ch[c][pc];
										da += xa * xa * ctx.m_cw_f[c];
										db += xb * xb * ctx.m_cw_f[c];
										dc += xc * xc * ctx.m_cw_f[c];
									}
									if ((da <= db) && (da <= dc)) { mm3_a.set_bit(idx); cnt3_a++; }
									else if (db <= dc) { mm3_b.set_bit(idx); cnt3_b++; }
									else { mm3_c.set_bit(idx); cnt3_c++; }
								}
								has_split3_mm = (cnt3_a > 0u) && (cnt3_b > 0u) && (cnt3_c > 0u);
							}
						}
					}
				}

				const uint32_t fn_w = (n >= 64u) ? 16u : 12u;
				static const uint32_t TOP_MIN1_K = 6u;
				static const uint32_t TOP_MIN2_K = 4u;
				static const uint32_t TOP_MIN2S_K = 4u;
				static const uint32_t TOP_MIN3_K = 4u;
				uint16_t top1_pi[TOP_MIN1_K] = {};
				uint32_t top1_sc[TOP_MIN1_K];
				for (uint32_t k = 0; k < TOP_MIN1_K; k++) top1_sc[k] = 0xFFFFFFFFu;
				uint16_t top2_pi[TOP_MIN2_K] = {};
				uint32_t top2_sc[TOP_MIN2_K];
				for (uint32_t k = 0; k < TOP_MIN2_K; k++) top2_sc[k] = 0xFFFFFFFFu;
				uint16_t top2s_pi[TOP_MIN2S_K] = {};
				uint32_t top2s_sc[TOP_MIN2S_K];
				for (uint32_t k = 0; k < TOP_MIN2S_K; k++) top2s_sc[k] = 0xFFFFFFFFu;
				uint16_t top3_pi[TOP_MIN3_K] = {};
				uint32_t top3_sc[TOP_MIN3_K];
				for (uint32_t k = 0; k < TOP_MIN3_K; k++) top3_sc[k] = 0xFFFFFFFFu;

				auto mask_and_pop = [&](const bitmask192& a, const bitmask192& b) -> uint32_t
				{
					return small64
						? popcnt64(a.m[0] & b.m[0])
						: (popcnt64(a.m[0] & b.m[0]) + popcnt64(a.m[1] & b.m[1]) + popcnt64(a.m[2] & b.m[2]));
				};

				for (uint32_t pi = 0; pi < num_pats; pi++)
				{
					const unique_partition& up = pats[pi];
					uint32_t best1 = 0xFFFFFFFFu;
					uint32_t sc_a[MAX_PARTITIONS], sc_b[MAX_PARTITIONS];
					uint32_t sep_a[MAX_PARTITIONS], sep_b[MAX_PARTITIONS];
					uint32_t s3_a[MAX_PARTITIONS], s3_b[MAX_PARTITIONS], s3_c[MAX_PARTITIONS];
					for (uint32_t p = 0; p < num_parts; p++)
					{
						const uint32_t sub_sz = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
						if (sub_sz == 0u)
						{
							sc_a[p] = sc_b[p] = sep_a[p] = sep_b[p] = 0x3FFFFFFFu;
							s3_a[p] = s3_b[p] = s3_c[p] = 0x1FFFFFFFu;
							continue;
						}
						const uint32_t cov = mask_and_pop(up.m_mask[p], mm);
						const uint32_t sc = (sub_sz - cov) + fn_w * (mc - cov);
						if (sc < best1) best1 = sc;
						if (has_split_mm)
						{
							const uint32_t ca = mask_and_pop(up.m_mask[p], mm_a);
							const uint32_t cb = mask_and_pop(up.m_mask[p], mm_b);
							sc_a[p] = (sub_sz - ca) + fn_w * (cnt_a - ca);
							sc_b[p] = (sub_sz - cb) + fn_w * (cnt_b - cb);
							// Pure cross-group separation (allows bg pixels to share subset with mm_a or mm_b along a 1D bg->fg line!)
							const uint32_t bg_in_p = sub_sz - (ca + cb);
							sep_a[p] = fn_w * ((cnt_a - ca) + cb) + (bg_in_p >> 2u);
							sep_b[p] = fn_w * ((cnt_b - cb) + ca) + (bg_in_p >> 2u);
						}
						if (has_split3_mm)
						{
							const uint32_t ca3 = mask_and_pop(up.m_mask[p], mm3_a);
							const uint32_t cb3 = mask_and_pop(up.m_mask[p], mm3_b);
							const uint32_t cc3 = mask_and_pop(up.m_mask[p], mm3_c);
							const uint32_t tot_m = ca3 + cb3 + cc3;
							const uint32_t bg_tie = (sub_sz > tot_m) ? 1u : 0u;
							s3_a[p] = fn_w * ((cnt3_a - ca3) + (tot_m - ca3)) + bg_tie;
							s3_b[p] = fn_w * ((cnt3_b - cb3) + (tot_m - cb3)) + bg_tie;
							s3_c[p] = fn_w * ((cnt3_c - cc3) + (tot_m - cc3)) + bg_tie;
						}
					}
					if (best1 < top1_sc[TOP_MIN1_K - 1u])
					{
						uint32_t pos = TOP_MIN1_K - 1u;
						while ((pos > 0u) && (best1 < top1_sc[pos - 1u]))
						{
							top1_sc[pos] = top1_sc[pos - 1u];
							top1_pi[pos] = top1_pi[pos - 1u];
							pos--;
						}
						top1_sc[pos] = best1;
						top1_pi[pos] = (uint16_t)pi;
					}
					if (has_split_mm)
					{
						uint32_t best2 = 0xFFFFFFFFu, best2s = 0xFFFFFFFFu;
						for (uint32_t pa = 0; pa < num_parts; pa++)
							for (uint32_t pb_i = 0; pb_i < num_parts; pb_i++)
								if (pa != pb_i)
								{
									const uint32_t s2v = sc_a[pa] + sc_b[pb_i];
									if (s2v < best2) best2 = s2v;
									const uint32_t s2sv = sep_a[pa] + sep_b[pb_i];
									if (s2sv < best2s) best2s = s2sv;
								}
						if (best2 < top2_sc[TOP_MIN2_K - 1u])
						{
							uint32_t pos = TOP_MIN2_K - 1u;
							while ((pos > 0u) && (best2 < top2_sc[pos - 1u]))
							{
								top2_sc[pos] = top2_sc[pos - 1u];
								top2_pi[pos] = top2_pi[pos - 1u];
								pos--;
							}
							top2_sc[pos] = best2;
							top2_pi[pos] = (uint16_t)pi;
						}
						if (best2s < top2s_sc[TOP_MIN2S_K - 1u])
						{
							uint32_t pos = TOP_MIN2S_K - 1u;
							while ((pos > 0u) && (best2s < top2s_sc[pos - 1u]))
							{
								top2s_sc[pos] = top2s_sc[pos - 1u];
								top2s_pi[pos] = top2s_pi[pos - 1u];
								pos--;
							}
							top2s_sc[pos] = best2s;
							top2s_pi[pos] = (uint16_t)pi;
						}
					}
					if (has_split3_mm)
					{
						uint32_t best3 = 0xFFFFFFFFu;
						for (uint32_t pa = 0; pa < num_parts; pa++)
							for (uint32_t pb_i = 0; pb_i < num_parts; pb_i++)
								if (pa != pb_i)
									for (uint32_t pc = 0; pc < num_parts; pc++)
										if ((pc != pa) && (pc != pb_i))
										{
											const uint32_t s3v = s3_a[pa] + s3_b[pb_i] + s3_c[pc];
											if (s3v < best3) best3 = s3v;
										}
						if (best3 < top3_sc[TOP_MIN3_K - 1u])
						{
							uint32_t pos = TOP_MIN3_K - 1u;
							while ((pos > 0u) && (best3 < top3_sc[pos - 1u]))
							{
								top3_sc[pos] = top3_sc[pos - 1u];
								top3_pi[pos] = top3_pi[pos - 1u];
								pos--;
							}
							top3_sc[pos] = best3;
							top3_pi[pos] = (uint16_t)pi;
						}
					}
				}

				auto append_bonus = [&](uint16_t pi)
				{
					if (seen[pi] || (s1_count >= 288u)) return;
					seen[pi] = 1;
					s1_indices[s1_count++] = pi;
				};
				for (uint32_t k = 0; k < TOP_MIN1_K; k++)
					if (top1_sc[k] != 0xFFFFFFFFu) append_bonus(top1_pi[k]);
				if (has_split_mm)
				{
					for (uint32_t k = 0; k < TOP_MIN2_K; k++)
						if (top2_sc[k] != 0xFFFFFFFFu) append_bonus(top2_pi[k]);
					for (uint32_t k = 0; k < TOP_MIN2S_K; k++)
						if (top2s_sc[k] != 0xFFFFFFFFu) append_bonus(top2s_pi[k]);
				}
				if (has_split3_mm)
					for (uint32_t k = 0; k < TOP_MIN3_K; k++)
						if (top3_sc[k] != 0xFFFFFFFFu) append_bonus(top3_pi[k]);
			}
		}

		// Non-evicting active-only (A > 0) don't-care-bg overlap bonus on small RGBA cutout blocks (n <= 36, eff >= 3):
		// When >=25% of pixels are transparent (A == 0), matching only active A>0 pixels lets origin-ray / shared-anchor
		// partitions split transparent anchors freely across subsets (directly lifts e3..e6 RGBA 4x4/5x4/6x6 Pareto!).
		if ((ctx.m_pParams->m_effort >= 3u) && ctx.m_has_alpha && (n <= 36u) && (num_valid_seeds > 0u) && (s1_count < 280u))
		{
			uint64_t act_mask = 0ULL;
			uint32_t act_cnt = 0u;
			for (uint32_t i = 0; i < n; i++)
			{
				if (ctx.m_ch[3][i] > 0.5f)
				{
					act_mask |= (1ULL << i);
					act_cnt++;
				}
			}
			if ((act_cnt >= num_parts) && ((n - act_cnt) * 4u >= n))
			{
				bitmask192 act_des[MAX_PARTITIONS] = {};
				uint32_t non_empty = 0u;
				for (uint32_t k = 0; k < num_parts; k++)
				{
					act_des[k].m[0] = desired[0][k].m[0] & act_mask;
					if (act_des[k].m[0] != 0ULL) non_empty++;
				}
				if (non_empty >= 2u)
				{
					uint8_t* adists = pb.m_dists;
					for (uint32_t pi = 0; pi < num_pats; pi++)
					{
						const uint32_t ov = (num_parts == 3u)
							? max_overlap_k3(act_des, pats[pi].m_mask, true)
							: max_overlap_k4(act_des, pats[pi].m_mask, true);
						adists[pi] = (uint8_t)((ov <= act_cnt) ? (act_cnt - ov) : 0u);
					}
					const uint32_t bonus_k = minimum<uint32_t>(8u, num_pats);
					uint16_t atop[8];
					select_top_k_by_u8_dist(adists, num_pats, act_cnt, bonus_k, atop, ctx.m_pSimd);
					for (uint32_t k = 0; k < bonus_k; k++)
					{
						const uint16_t pi = atop[k];
						if (!seen[pi] && (s1_count < 288u))
						{
							seen[pi] = 1;
							s1_indices[s1_count++] = pi;
						}
					}
				}
			}
		}

		// On high-MSE 6x6 (n == 36) p3 blocks with >=70% flat background (eff >= 6), inject top-4 dominant-BG
		// shield candidates into s1_indices so Stage-2 line-fit can evaluate them without needing full n>=60 shield.
		if ((n == 36u) && (num_parts == 3u) && (ctx.m_pParams->m_effort >= 6u) && ctx.m_has_best &&
			(min34_cur_wsse >= 30.0 * (double)n * min34_cw_sum) && (s1_count < 284u))
		{
			const uint32_t bw = ctx.m_bw, bh = ctx.m_bh;
			const uint32_t qprobes[5] = { 0u, bw - 1u, (bh - 1u) * bw, n - 1u, (bh >> 1u) * bw + (bw >> 1u) };
			uint32_t best_bg = 0u;
			float bg36[4] = {};
			for (uint32_t qi = 0; qi < 5u; qi++)
			{
				const uint32_t pidx = qprobes[qi];
				uint32_t cnt = 0u;
				for (uint32_t i = 0; i < n; i++)
				{
					float d = 0.0f;
					for (uint32_t c = 0; c < nch; c++) d = maximum(d, fabsf(ctx.m_ch[c][i] - ctx.m_ch[c][pidx]));
					if (d <= 8.0f) cnt++;
				}
				if (cnt > best_bg)
				{
					best_bg = cnt;
					for (uint32_t c = 0; c < nch; c++) bg36[c] = ctx.m_ch[c][pidx];
				}
			}
			if ((best_bg * 10u >= n * 7u) && (best_bg <= n - 2u))
			{
				uint64_t fg_m = 0ULL, bg_m = 0ULL;
				for (uint32_t i = 0; i < n; i++)
				{
					float d = 0.0f;
					for (uint32_t c = 0; c < nch; c++) d = maximum(d, fabsf(ctx.m_ch[c][i] - bg36[c]));
					if (d > 8.0f) fg_m |= (1ULL << i);
					else bg_m |= (1ULL << i);
				}
				uint16_t d36_pi[4] = {};
				int32_t d36_sc[4] = { -1000000, -1000000, -1000000, -1000000 };
				for (uint32_t pi = 0; pi < num_pats; pi++)
				{
					const unique_partition& up = pats[pi];
					uint32_t best_sh_bg = 0u;
					for (uint32_t p = 0; p < 3u; p++)
					{
						const uint32_t lk = popcnt64(up.m_mask[p].m[0] & fg_m);
						if (lk > 0u) continue;
						const uint32_t bc = popcnt64(up.m_mask[p].m[0] & bg_m);
						if (bc > best_sh_bg) best_sh_bg = bc;
					}
					if (best_sh_bg < 6u) continue;
					const int32_t sc = (int32_t)best_sh_bg;
					if (sc > d36_sc[3])
					{
						uint32_t pos = 3u;
						while ((pos > 0u) && (sc > d36_sc[pos - 1u])) { d36_sc[pos] = d36_sc[pos - 1u]; d36_pi[pos] = d36_pi[pos - 1u]; pos--; }
						d36_sc[pos] = sc; d36_pi[pos] = (uint16_t)pi;
					}
				}
				for (uint32_t k = 0; k < 4u; k++)
					if ((d36_sc[k] > -1000000) && (!seen[d36_pi[k]]) && (s1_count < 288u))
					{
						seen[d36_pi[k]] = 1;
						s1_indices[s1_count++] = d36_pi[k];
					}
			}
		}

		// Non-evicting alpha-cutout exact-subset scan on hard RGBA cutout blocks (eff >= 5, minA < 4 && maxA > 251):
		// When a uniform transparent region (e.g. 10%-90% (255,255,255,0) or (0,0,0,0)) sits at a sentinel RGB far
		// from opaque/AA foreground pixels, leaking even 1 foreground pixel into the transparent subset wrecks
		// constant-shielding & decimated weight grids (-17 dB), whereas K-means overlap penalizes splitting the
		// opaque foreground across the remaining 2-3 subsets. Directly append top-6 tight transparent-subset matches
		// (0% overhead on all opaque RGB/grayscale/normal blocks and e0..e4).
		if ((ctx.m_pParams->m_effort >= 5u) && ctx.m_has_alpha &&
			(ctx.m_chan_min[3] < 4.0f) && (ctx.m_chan_max[3] > 251.0f) &&
			ctx.m_has_best && (min34_cur_wsse >= 16.0 * (double)n * min34_cw_sum) && (s1_count < 282u))
		{
			bitmask192 cut_m;
			cut_m.clear();
			uint32_t cut_cnt = 0u;
			float cmin[3] = { 255.0f, 255.0f, 255.0f }, cmax[3] = { 0.0f, 0.0f, 0.0f };
			for (uint32_t i = 0; i < n; i++)
			{
				if (ctx.m_ch[3][i] <= 4.0f)
				{
					cut_m.set_bit(i);
					cut_cnt++;
					for (uint32_t c = 0; c < 3u; c++)
					{
						const float v = ctx.m_ch[c][i];
						if (v < cmin[c]) cmin[c] = v;
						if (v > cmax[c]) cmax[c] = v;
					}
				}
			}
			const float cut_rgb_rng = maximum(cmax[0] - cmin[0], maximum(cmax[1] - cmin[1], cmax[2] - cmin[2]));
			if ((cut_cnt >= 2u) && (cut_cnt * 10u >= n) && (cut_cnt * 10u <= n * 9u) && (cut_rgb_rng <= 16.0f))
			{
				static const uint32_t TOP_CUT_K = 6u;
				uint16_t cut_pi[TOP_CUT_K] = {};
				uint32_t cut_sc[TOP_CUT_K];
				for (uint32_t k = 0; k < TOP_CUT_K; k++) cut_sc[k] = 0xFFFFFFFFu;
				const uint32_t max_cut_sc = (n >> 4u) + 4u;
				for (uint32_t pi = 0; pi < num_pats; pi++)
				{
					const unique_partition& up = pats[pi];
					uint32_t best_sc = 0xFFFFFFFFu;
					for (uint32_t p = 0; p < num_parts; p++)
					{
						const uint32_t sub_sz = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
						if (sub_sz == 0u) continue;
						const uint32_t cov = popcnt64(up.m_mask[p].m[0] & cut_m.m[0]) +
							(small64 ? 0u : (popcnt64(up.m_mask[p].m[1] & cut_m.m[1]) + popcnt64(up.m_mask[p].m[2] & cut_m.m[2])));
						const uint32_t sc = (sub_sz - cov) * 4u + (cut_cnt - cov);
						if (sc < best_sc) best_sc = sc;
					}
					if ((best_sc <= max_cut_sc) && (best_sc < cut_sc[TOP_CUT_K - 1u]))
					{
						uint32_t pos = TOP_CUT_K - 1u;
						while ((pos > 0u) && (best_sc < cut_sc[pos - 1u]))
						{
							cut_sc[pos] = cut_sc[pos - 1u];
							cut_pi[pos] = cut_pi[pos - 1u];
							pos--;
						}
						cut_sc[pos] = best_sc;
						cut_pi[pos] = (uint16_t)pi;
					}
				}
				for (uint32_t k = 0; k < TOP_CUT_K; k++)
				{
					if (cut_sc[k] == 0xFFFFFFFFu) break;
					const uint16_t pi = cut_pi[k];
					if (!seen[pi] && (s1_count < 288u))
					{
						seen[pi] = 1;
						s1_indices[s1_count++] = pi;
					}
				}
			}
		}

		// Non-evicting pure-1D 3-band spatial seed (eff >= 5, num_parts == 3, n >= 36):
		// When a block is ~100% 1D vertical (within-row var <= 0.5% total_wvar) or 1D horizontal (within-col var <= 0.5%),
		// uneven color step sizes can trap K-means in singleton rows/cols; probing a contiguous 3-band spatial split
		// nails 1D UI/alpha ramps like 10x6 6-row gradients at <0.1% photo trigger rate.
		if ((num_parts == 3u) && (ctx.m_pParams->m_effort >= 5u) && (n >= 36u) && (ctx.m_total_wvar > 1.0f) && (s1_count < 282u))
		{
			const uint32_t bw = ctx.m_bw, bh = ctx.m_bh;
			float row_var = 0.0f, col_var = 0.0f;
			const float inv_bw = 1.0f / (float)bw, inv_bh = 1.0f / (float)bh;
			for (uint32_t y = 0; y < bh; y++)
			{
				const uint32_t rofs = y * bw;
				for (uint32_t c = 0; c < nch; c++)
				{
					float s1 = 0.0f, s2 = 0.0f;
					const float* pC = ctx.m_ch[c] + rofs;
					for (uint32_t x = 0; x < bw; x++) { s1 += pC[x]; s2 += pC[x] * pC[x]; }
					const float v = s2 - s1 * s1 * inv_bw;
					if (v > 0.0f) row_var += ctx.m_cw_f[c] * v;
				}
			}
			for (uint32_t x = 0; x < bw; x++)
			{
				for (uint32_t c = 0; c < nch; c++)
				{
					float s1 = 0.0f, s2 = 0.0f;
					const float* pC = ctx.m_ch[c];
					for (uint32_t y = 0; y < bh; y++) { const float pv = pC[y * bw + x]; s1 += pv; s2 += pv * pv; }
					const float v = s2 - s1 * s1 * inv_bh;
					if (v > 0.0f) col_var += ctx.m_cw_f[c] * v;
				}
			}
			const float var_lim = 0.005f * ctx.m_total_wvar;
			if ((row_var <= var_lim) || (col_var <= var_lim))
			{
				bitmask192 b1d[MAX_PARTITIONS] = {};
				if (row_var <= col_var)
				{
					for (uint32_t y = 0; y < bh; y++)
					{
						const uint32_t sub = minimum<uint32_t>((y * 3u) / bh, 2u);
						for (uint32_t x = 0; x < bw; x++) b1d[sub].set_bit(y * bw + x);
					}
				}
				else
				{
					for (uint32_t x = 0; x < bw; x++)
					{
						const uint32_t sub = minimum<uint32_t>((x * 3u) / bw, 2u);
						for (uint32_t y = 0; y < bh; y++) b1d[sub].set_bit(y * bw + x);
					}
				}
				uint8_t* bdists = pb.m_dists;
				if (small64 && (!ctx.m_pBs->m_p34_soa64[0].empty()))
				{
					const auto* pSoa = ctx.m_pBs->m_p34_soa64[0].data();
					uint64_t dm[3] = { b1d[0].m[0], b1d[1].m[0], b1d[2].m[0] };
					uint32_t dc[3] = { popcnt64(dm[0]), popcnt64(dm[1]), popcnt64(dm[2]) };
					for (uint32_t pi = 0; pi < num_pats; pi++)
					{
						const uint32_t ov = max_overlap_k3_soa64(dm, dc, pSoa[pi]);
						bdists[pi] = (uint8_t)((ov <= n) ? (n - ov) : 0u);
					}
				}
				else
				{
					for (uint32_t pi = 0; pi < num_pats; pi++)
					{
						const uint32_t ov = max_overlap_k3(b1d, pats[pi].m_mask, false);
						bdists[pi] = (uint8_t)((ov <= n) ? (n - ov) : 0u);
					}
				}
				const uint32_t b1d_k = minimum<uint32_t>(6u, num_pats);
				uint16_t btop[6];
				select_top_k_by_u8_dist(bdists, num_pats, n, b1d_k, btop, ctx.m_pSimd);
				for (uint32_t k = 0; k < b1d_k; k++)
				{
					const uint16_t pi = btop[k];
					if (!seen[pi] && (s1_count < 288u))
					{
						seen[pi] = 1;
						s1_indices[s1_count++] = pi;
					}
				}
			}
		}

		if (s1_count == 0u)
			return 0;

		// Stage 2: Exact 1-pass covariance line-fit reranking (+ variance tie-breaker for grayscale/1D-collinear blocks!)
		// For 3-subset blocks, reserve DP-linefit slot(s) even at effort 5-6 (where 1-2px subsets can otherwise evict
		// true balanced 3-part dp=1 partitions!) plus 1 top Stage-1 overlap slot at effort >= 5.
		const bool luma_opaque = ctx.m_is_luma_only && (!ctx.m_has_alpha);
		const uint32_t out_cnt = minimum<uint32_t>(max_out, s1_count);
		const bool dp_possible_34 = (num_parts == 3u) && (!luma_opaque) && ctx.m_enable_dual_plane && ctx.m_allow_mp_dual_plane && ctx.m_ecfg.m_p3_dual_plane;
		const bool full_dp_s2 = dp_possible_34 && (out_cnt >= 2u);
		const bool want_dp_s2 = full_dp_s2 || ((num_parts == 3u) && (!luma_opaque) && ctx.m_enable_dual_plane && ctx.m_allow_mp_dual_plane && (ctx.m_pParams->m_effort >= 5) && (out_cnt >= 3u));
		const bool keep_s1_top0 = (num_parts == 3u) && (!luma_opaque) && (ctx.m_pParams->m_effort >= 5) && (out_cnt >= 4u);
		const bool can_bnb_s2 = ctx.m_has_best && (!luma_opaque) && (!dp_possible_34) && (!want_dp_s2) && (!keep_s1_top0);
		const double s2_bnb_thresh = can_bnb_s2 ? ctx.get_bnb_slam_prune_thresh(ctx.m_has_alpha) : 1e30;

		s2_score* s2 = pb.m_s2;
		s2_score* s2_dp = pb.m_s2_dp;
		uint32_t s2_count = 0;
		float min_s2_sp_lf = 1e30f;
		uint16_t var_top_pi[4] = {};
		float var_top_v[4] = { 1e30f, 1e30f, 1e30f, 1e30f };
		uint32_t num_var_top = 0u;
		const bool want_near_col_var_34 = (!ctx.m_has_alpha) && (!luma_opaque) && (ctx.m_pParams->m_effort >= 6u) &&
			ctx.m_has_best && (min34_cur_wsse >= 120.0 * (double)n * min34_cw_sum) &&
			(ctx.m_sp_direct_slam <= 0.03f * ctx.m_total_wvar);
		const bool cat_rgba_p4_var = ctx.m_has_alpha && (num_parts == 4u) && (n <= 64u) && (ctx.m_pParams->m_effort >= 6u) &&
			ctx.m_has_best && (min34_cur_wsse >= 200.0 * (double)n * min34_cw_sum);
		for (uint32_t i = 0; i < s1_count; i++)
		{
			const uint16_t pi = s1_indices[i];
			float var_wsse = 0.0f, lf_wsse = 0.0f, dp_wsse = 0.0f;
			score_partition_stage2_fused(ctx, pats[pi], num_parts, !luma_opaque, want_dp_s2, var_wsse, lf_wsse, dp_wsse);
			if ((do_shield || want_near_col_var_34 || cat_rgba_p4_var) && (var_wsse < var_top_v[3]))
			{
				uint32_t pos = (num_var_top < 4u) ? num_var_top++ : 3u;
				while ((pos > 0u) && (var_wsse < var_top_v[pos - 1u]))
				{
					var_top_v[pos] = var_top_v[pos - 1u];
					var_top_pi[pos] = var_top_pi[pos - 1u];
					pos--;
				}
				var_top_v[pos] = var_wsse;
				var_top_pi[pos] = pi;
			}
			if (lf_wsse < min_s2_sp_lf)
				min_s2_sp_lf = lf_wsse;
			if (can_bnb_s2 && ((double)lf_wsse >= s2_bnb_thresh + 5e-4 * (double)var_wsse))
				continue;
			const float sp_tb = minimum(1e-3f * var_wsse, 0.25f * lf_wsse + 1e-4f * var_wsse);
			const float sp_s = luma_opaque ? var_wsse : (lf_wsse + sp_tb);
			s2[s2_count].m_idx = pi;
			s2[s2_count].m_s1_rank = (uint16_t)i;
			s2[s2_count].m_wsse = std::isfinite(sp_s) ? sp_s : 1e30f;

			if (want_dp_s2)
			{
				s2_dp[s2_count].m_idx = pi;
				s2_dp[s2_count].m_s1_rank = (uint16_t)i;
				const float dp_tb = minimum(1e-3f * var_wsse, 0.25f * dp_wsse + 1e-4f * var_wsse);
				const float dp_s = dp_wsse + dp_tb;
				s2_dp[s2_count].m_wsse = std::isfinite(dp_s) ? dp_s : 1e30f;
			}
			s2_count++;
		}

		// Self-gated Stage-1 failure rescue for small blocks (n <= 36, eff >= 5) and high-MSE p3 blocks (n <= 64, eff >= 6):
		// Fires ONLY when current error is high AND Stage-1 K-means found ZERO good SP line-fits, scanning remaining
		// unseen patterns SP-only and keeping top-8 rescued winners (<0.5% trigger on normal photos).
		const double rescue_mse_denom = (double)n * min34_cw_sum;
		const bool rescue_n36 = (n <= 36u) && (ctx.m_pParams->m_effort >= 5u) &&
			(((min34_cur_wsse >= 25.0 * rescue_mse_denom) && (min_s2_sp_lf >= 0.65f * (float)min34_cur_wsse)) ||
			 ((min34_cur_wsse >= 64.0 * rescue_mse_denom) && (min_s2_sp_lf >= 0.45f * (float)min34_cur_wsse)) ||
			 ((n <= 25u) && (ctx.m_pParams->m_effort >= 6u) && (min34_cur_wsse >= 36.0 * rescue_mse_denom) && (min_s2_sp_lf >= 0.45f * (float)min34_cur_wsse)));
		const bool rescue_n64 = (n > 36u) && (n <= 64u) && (num_parts == 3u) && (ctx.m_pParams->m_effort >= 6u) &&
			(min34_cur_wsse >= 160.0 * rescue_mse_denom) && (min_s2_sp_lf >= 0.80f * (float)min34_cur_wsse);
		if ((rescue_n36 || rescue_n64) && (!luma_opaque) && ctx.m_has_best)
		{
			static const uint32_t RESCUE_K = 8u;
			s2_score rescue[RESCUE_K];
			uint32_t rescue_cnt = 0u;
			for (uint32_t pi = 0; pi < num_pats; pi++)
			{
				if (seen[pi]) continue;
				float var_wsse = 0.0f, lf_wsse = 0.0f, dp_wsse = 0.0f;
				score_partition_stage2_fused(ctx, pats[pi], num_parts, true, false, var_wsse, lf_wsse, dp_wsse);
				if (can_bnb_s2 && ((double)lf_wsse >= s2_bnb_thresh + 5e-4 * (double)var_wsse))
					continue;
				if (lf_wsse >= min_s2_sp_lf)
					continue;
				const float sp_s = lf_wsse + minimum(1e-3f * var_wsse, 0.25f * lf_wsse + 1e-4f * var_wsse);
				if (!std::isfinite(sp_s))
					continue;
				if (rescue_cnt < RESCUE_K)
				{
					uint32_t pos = rescue_cnt++;
					while ((pos > 0u) && (sp_s < rescue[pos - 1u].m_wsse))
					{
						rescue[pos] = rescue[pos - 1u];
						pos--;
					}
					rescue[pos].m_idx = (uint16_t)pi;
					rescue[pos].m_s1_rank = (uint16_t)(s1_count + pi);
					rescue[pos].m_wsse = sp_s;
				}
				else if (sp_s < rescue[RESCUE_K - 1u].m_wsse)
				{
					uint32_t pos = RESCUE_K - 1u;
					while ((pos > 0u) && (sp_s < rescue[pos - 1u].m_wsse))
					{
						rescue[pos] = rescue[pos - 1u];
						pos--;
					}
					rescue[pos].m_idx = (uint16_t)pi;
					rescue[pos].m_s1_rank = (uint16_t)(s1_count + pi);
					rescue[pos].m_wsse = sp_s;
				}
			}
			for (uint32_t r = 0; (r < rescue_cnt) && (s2_count < 288u); r++)
			{
				s2[s2_count] = rescue[r];
				if (want_dp_s2)
				{
					s2_dp[s2_count].m_idx = rescue[r].m_idx;
					s2_dp[s2_count].m_s1_rank = rescue[r].m_s1_rank;
					s2_dp[s2_count].m_wsse = 1e30f;
				}
				s2_count++;
			}
		}
		if (s2_count == 0u)
			return 0u;
		const uint32_t eff_out_cnt = minimum<uint32_t>(out_cnt, s2_count);

		auto s2_cmp = [](const s2_score& a, const s2_score& b)
		{
			if (a.m_wsse != b.m_wsse) return a.m_wsse < b.m_wsse;
			return a.m_s1_rank < b.m_s1_rank;
		};

		uint16_t best_shield_pi[2] = {};
		uint32_t num_best_shield = 0;
		if (do_shield && (eff_out_cnt >= 2u))
		{
			float proj[MAX_BLOCK_PIXELS];
			float pmin = 1e30f, pmax = -1e30f;
			uint32_t imin = 0, imax = 0;
			for (uint32_t i = 0; i < n; i++)
			{
				float d = 0.0f;
				for (uint32_t c = 0; c < nch; c++)
					d += (ctx.m_ch[c][i] - ctx.m_block_pca.m_mean[c]) * ctx.m_block_pca.m_axis[c] * ctx.m_cw_f[c];
				proj[i] = d;
				if (d < pmin) { pmin = d; imin = i; }
				if (d > pmax) { pmax = d; imax = i; }
			}
			float span_wsq = 0.0f;
			for (uint32_t c = 0; c < nch; c++)
			{
				const float d = ctx.m_ch[c][imax] - ctx.m_ch[c][imin];
				span_wsq += ctx.m_cw_f[c] * d * d;
			}
			if ((pmax > pmin + EPS_SMALL) && (span_wsq > 1.0f))
			{
				float proj01[MAX_BLOCK_PIXELS];
				const float inv_pr = 1.0f / (pmax - pmin);
				for (uint32_t i = 0; i < n; i++)
					proj01[i] = clampf((proj[i] - pmin) * inv_pr, 0.0f, 1.0f);
				uint16_t sh_probed[64];
				uint32_t num_sh_probed = 0;
				float best_sc[2] = { 1e30f, 1e30f };
				auto probe_sh = [&](uint16_t pi)
				{
					for (uint32_t q = 0; q < num_sh_probed; q++)
						if (sh_probed[q] == pi) return;
					if (num_sh_probed < 64u) sh_probed[num_sh_probed++] = pi;
					const float sc = eval_const_shield_proxy(ctx, pats[pi], num_parts, proj01, span_wsq);
					if (sc < best_sc[0])
					{
						best_sc[1] = best_sc[0]; best_shield_pi[1] = best_shield_pi[0];
						best_sc[0] = sc; best_shield_pi[0] = pi;
					}
					else if (sc < best_sc[1])
					{
						best_sc[1] = sc; best_shield_pi[1] = pi;
					}
				};
				if (has_shield_des)
				{
					const uint32_t per_seed_probe = minimum<uint32_t>(s1_k, 8u);
					uint8_t* sh_dists = pb.m_dists;
					uint16_t sh_top[8];
					if (small64 && (!ctx.m_pBs->m_p34_soa64[num_parts - 3u].empty()))
					{
						const auto* pSoa = ctx.m_pBs->m_p34_soa64[num_parts - 3u].data();
						uint64_t dm[4] = {};
						uint32_t dc[4] = {};
						for (uint32_t k = 0; k < num_parts; k++)
						{
							dm[k] = shield_des[k].m[0];
							dc[k] = popcnt64(dm[k]);
						}
						for (uint32_t pi = 0; pi < num_pats; pi++)
						{
							const uint32_t ov = (num_parts == 3u)
								? max_overlap_k3_soa64(dm, dc, pSoa[pi])
								: max_overlap_k4_soa64(dm, dc, pSoa[pi]);
							sh_dists[pi] = (uint8_t)((ov <= n) ? (n - ov) : 0u);
						}
					}
					else
					{
						for (uint32_t pi = 0; pi < num_pats; pi++)
						{
							const uint32_t ov = (num_parts == 3u)
								? max_overlap_k3(shield_des, pats[pi].m_mask, false)
								: max_overlap_k4(shield_des, pats[pi].m_mask, false);
							sh_dists[pi] = (uint8_t)((ov <= n) ? (n - ov) : 0u);
						}
					}
					select_top_k_by_u8_dist(sh_dists, num_pats, n, per_seed_probe, sh_top, ctx.m_pSimd);
					for (uint32_t r = 0; r < per_seed_probe; r++)
						probe_sh(sh_top[r]);
				}
				for (uint32_t r = 0; r < num_var_top; r++)
					probe_sh(var_top_pi[r]);

				if (sh_info.m_has_dom_bg)
				{
					static const uint32_t DOM_SH_K = 12u;
					uint16_t dom_top_pi[DOM_SH_K] = {};
					int32_t dom_top_sc[DOM_SH_K];
					for (uint32_t k = 0; k < DOM_SH_K; k++) dom_top_sc[k] = -1000000;
					// When non-collinear foreground colors sit on a dominant flat BG (e.g. blue + white/gray on black/transparent),
					// also track top-6 shield partitions that separate the 2 farthest foreground color groups across non-shield subsets!
					bool has_fg_sep = false;
					bitmask192 fg_a, fg_b;
					fg_a.clear(); fg_b.clear();
					static const uint32_t DOM_SEP_K = 6u;
					uint16_t dom_sep_pi[DOM_SEP_K] = {};
					int32_t dom_sep_sc[DOM_SEP_K];
					for (uint32_t k = 0; k < DOM_SEP_K; k++) dom_sep_sc[k] = -1000000;
					const float fg_sep_slam_frac = hi_mse_e6_34 ? 0.03f : 0.05f;
					if ((ctx.m_pParams->m_effort >= 5u) && (!luma_opaque) && (ctx.m_sp_direct_slam > fg_sep_slam_frac * ctx.m_total_wvar) && (sh_info.m_dom_fg_cnt >= 2u) && (sh_info.m_dom_fg_cnt <= 32u))
					{
						uint8_t fidx[32];
						uint32_t fc = 0;
						for (uint32_t i = 0; (i < n) && (fc < 32u); i++)
							if ((sh_info.m_dom_fg_mask.m[i >> 6] >> (i & 63u)) & 1ULL)
								fidx[fc++] = (uint8_t)i;
						if (fc >= 2u)
						{
							uint32_t ia = 0, ib = 1;
							float best_pd = 0.0f;
							for (uint32_t u = 0; u < fc; u++)
								for (uint32_t v = u + 1u; v < fc; v++)
								{
									float d = 0.0f;
									for (uint32_t c = 0; c < nch; c++)
										d = maximum(d, fabsf(ctx.m_ch[c][fidx[u]] - ctx.m_ch[c][fidx[v]]));
									if (d > best_pd) { best_pd = d; ia = u; ib = v; }
								}
							if (best_pd >= 64.0f)
							{
								const uint32_t pa = fidx[ia], pb_i = fidx[ib];
								uint32_t ca_tot = 0, cb_tot = 0;
								for (uint32_t u = 0; u < fc; u++)
								{
									const uint32_t idx = fidx[u];
									float da = 0.0f, db = 0.0f;
									for (uint32_t c = 0; c < nch; c++)
									{
										const float xa = ctx.m_ch[c][idx] - ctx.m_ch[c][pa];
										const float xb = ctx.m_ch[c][idx] - ctx.m_ch[c][pb_i];
										da += xa * xa * ctx.m_cw_f[c];
										db += xb * xb * ctx.m_cw_f[c];
									}
									if (da <= db) { fg_a.set_bit(idx); ca_tot++; }
									else { fg_b.set_bit(idx); cb_tot++; }
								}
								has_fg_sep = (ca_tot > 0u) && (cb_tot > 0u);
							}
						}
					}
					auto m_and_pop = [](const bitmask192& a, const bitmask192& b) -> uint32_t
					{
						return popcnt64(a.m[0] & b.m[0]) + popcnt64(a.m[1] & b.m[1]) + popcnt64(a.m[2] & b.m[2]);
					};
					for (uint32_t pi = 0; pi < num_pats; pi++)
					{
						const unique_partition& up = pats[pi];
						uint32_t n_sh_subs = 0, tot_leak = 0, tot_bg = 0, tot_adj = 0, fg_mix = 0;
						for (uint32_t p = 0; p < num_parts; p++)
						{
							const uint32_t sub_sz = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
							if (sub_sz == 0u) continue;
							const uint32_t leak = m_and_pop(up.m_mask[p], sh_info.m_dom_fg_mask);
							const uint32_t max_sub_leak = (sub_sz >= 48u) ? 3u : ((sub_sz >= 32u) ? 2u : 1u);
							if (leak <= max_sub_leak)
							{
								const uint32_t bg_cov = m_and_pop(up.m_mask[p], sh_info.m_dom_bg_mask);
								if (bg_cov >= 3u * leak)
								{
									n_sh_subs++;
									tot_leak += leak;
									tot_bg += bg_cov;
									tot_adj += m_and_pop(up.m_mask[p], sh_info.m_bg_adj_mask);
									continue;
								}
							}
							if (has_fg_sep)
							{
								const uint32_t ca = m_and_pop(up.m_mask[p], fg_a);
								const uint32_t cb = m_and_pop(up.m_mask[p], fg_b);
								fg_mix += minimum(ca, cb);
							}
						}
						if ((n_sh_subs == 0u) || (n_sh_subs >= num_parts) || (tot_leak > 4u) || (tot_bg * 6u < n))
							continue;
						const int32_t s = (int32_t)(tot_adj * 8u + tot_bg) - (int32_t)(tot_leak * 16u);
						if (s > dom_top_sc[DOM_SH_K - 1u])
						{
							uint32_t pos = DOM_SH_K - 1u;
							while ((pos > 0u) && (s > dom_top_sc[pos - 1u]))
							{
								dom_top_sc[pos] = dom_top_sc[pos - 1u];
								dom_top_pi[pos] = dom_top_pi[pos - 1u];
								pos--;
							}
							dom_top_sc[pos] = s;
							dom_top_pi[pos] = (uint16_t)pi;
						}
						if (has_fg_sep)
						{
							const int32_t ss = s - (int32_t)(fg_mix * 64u);
							if (ss > dom_sep_sc[DOM_SEP_K - 1u])
							{
								uint32_t pos = DOM_SEP_K - 1u;
								while ((pos > 0u) && (ss > dom_sep_sc[pos - 1u]))
								{
									dom_sep_sc[pos] = dom_sep_sc[pos - 1u];
									dom_sep_pi[pos] = dom_sep_pi[pos - 1u];
									pos--;
								}
								dom_sep_sc[pos] = ss;
								dom_sep_pi[pos] = (uint16_t)pi;
							}
						}
					}
					for (uint32_t k = 0; k < DOM_SH_K; k++)
						if (dom_top_sc[k] > -1000000) probe_sh(dom_top_pi[k]);
					if (has_fg_sep)
					{
						float best_sep_sc = 1e30f;
						uint16_t best_sep_pi = 0;
						for (uint32_t k = 0; k < DOM_SEP_K; k++)
						{
							if (dom_sep_sc[k] <= -1000000) continue;
							const uint16_t pi = dom_sep_pi[k];
							float sc = eval_const_shield_proxy(ctx, pats[pi], num_parts, proj01, span_wsq);
							if (sc < 1e29f)
							{
								float v_w = 0.0f, lf_w = 0.0f, dp_w = 0.0f;
								score_partition_stage2_fused(ctx, pats[pi], num_parts, true, false, v_w, lf_w, dp_w);
								sc += lf_w;
								if (sc < best_sep_sc) { best_sep_sc = sc; best_sep_pi = pi; }
							}
						}
						const float cur_best_sep = (float)(ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse);
						if (best_sep_sc < cur_best_sep * 0.90f)
						{
							const float boosted_sc = minimum(best_sep_sc, cur_best_sep * 0.50f);
							if ((best_sc[0] < 1e29f) && (best_sep_pi == best_shield_pi[0]))
							{
								best_sc[0] = minimum(best_sc[0], boosted_sc);
							}
							else if (best_sc[0] < cur_best_sep * 0.65f)
							{
								best_shield_pi[1] = best_sep_pi;
								best_sc[1] = boosted_sc;
							}
							else
							{
								best_shield_pi[1] = best_shield_pi[0];
								best_sc[1] = best_sc[0];
								best_shield_pi[0] = best_sep_pi;
								best_sc[0] = boosted_sc;
							}
						}
					}
				}
				if (hi_mse_e6_34)
				{
					const uint32_t s1_sh_lim = minimum<uint32_t>(s1_count, 16u);
					for (uint32_t r = 0; r < s1_sh_lim; r++)
						probe_sh(s1_indices[r]);
				}

				const float cur_best_f = (float)(ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse);
				const float accept_thresh = cur_best_f * 0.65f;
				const uint32_t sh_buf_cap = minimum<uint32_t>((max_buf > max_out) ? max_buf : max_out, num_pats);
				const uint32_t max_sh = (((ctx.m_pParams->m_effort >= 5u) && (eff_out_cnt >= 4u)) ||
					((ctx.m_pParams->m_effort >= 6u) && hi_mse_e6_34 && (sh_buf_cap >= eff_out_cnt + 2u))) ? 2u : 1u;
				for (uint32_t k = 0; k < max_sh; k++)
					if (best_sc[k] < accept_thresh) num_best_shield++;
			}
		}

		// Fast O(num_pats) 1D-proj8 variance scan on catastrophic near-collinear opaque p=3 blocks (eff >= 6, n >= 60):
		uint16_t p3_var_scan_pi[4] = {};
		uint32_t num_p3_var_scan = 0u;
		if (want_near_col_var_34 && (num_parts == 3u) && (n >= 60u))
		{
			float p1[MAX_BLOCK_PIXELS];
			float mn1 = 1e30f, mx1 = -1e30f;
			for (uint32_t i = 0; i < n; i++)
			{
				float d = 0.0f;
				for (uint32_t c = 0; c < 3u; c++)
					d += (ctx.m_ch[c][i] - ctx.m_block_pca.m_mean[c]) * ctx.m_block_pca.m_axis[c] * ctx.m_cw_f[c];
				p1[i] = d;
				if (d < mn1) mn1 = d;
				if (d > mx1) mx1 = d;
			}
			if (mx1 > mn1 + EPS_SMALL)
			{
				uint8_t p8[MAX_BLOCK_PIXELS];
				const float sc8 = 255.0f / (mx1 - mn1);
				for (uint32_t i = 0; i < n; i++)
					p8[i] = (uint8_t)round_clamp_i((p1[i] - mn1) * sc8, 0, 255);
				float pv_sc[4] = { 1e30f, 1e30f, 1e30f, 1e30f };
				for (uint32_t pi = 0; pi < num_pats; pi++)
				{
					const unique_partition& up = pats[pi];
					float vs = 0.0f;
					for (uint32_t p = 0; p < 3u; p++)
					{
						const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1u] - up.m_subset_ofs[p]);
						if (cnt <= 1u) continue;
						const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
						uint32_t s1i = 0u, s2i = 0u;
						for (uint32_t k = 0; k < cnt; k++) { const uint32_t v = p8[pIdx[k]]; s1i += v; s2i += v * v; }
						const uint32_t vn = cnt * s2i - s1i * s1i;
						if (vn > 0u) vs += (float)vn / (float)cnt;
					}
					if (vs < pv_sc[3])
					{
						uint32_t pos = 3u;
						while ((pos > 0u) && (vs < pv_sc[pos - 1u])) { pv_sc[pos] = pv_sc[pos - 1u]; p3_var_scan_pi[pos] = p3_var_scan_pi[pos - 1u]; pos--; }
						pv_sc[pos] = vs; p3_var_scan_pi[pos] = (uint16_t)pi;
					}
				}
				for (uint32_t k = 0; k < 4u; k++)
					if (pv_sc[k] < 1e29f) num_p3_var_scan++;
			}
		}

		const uint32_t buf_cap = minimum<uint32_t>((max_buf > max_out) ? max_buf : max_out, num_pats);
		const bool cat_rgba_p3_extra = ctx.m_has_alpha && ctx.m_is_luma_only && (num_parts == 3u) && (n <= 64u) &&
			(ctx.m_pParams->m_effort >= 6u) && ctx.m_has_best && (min34_cur_wsse >= 175.0 * (double)n * min34_cw_sum) && (s2_count > eff_out_cnt);
		const bool append_var_34 = want_near_col_var_34 && ((num_var_top > 0u) || (num_p3_var_scan > 0u)) && (buf_cap > eff_out_cnt);
		const bool append_cat_aux = ((cat_rgba_p4_var && (num_var_top > 0u)) || cat_rgba_p3_extra) && (buf_cap > eff_out_cnt);
		const bool protect_sp_p3 = (num_parts == 3u) && hi_mse_e6_34 && (buf_cap > eff_out_cnt);
		if ((!want_dp_s2) && (!keep_s1_top0) && (num_best_shield == 0u) && (!append_var_34) && (!append_cat_aux))
		{
			basisu::partial_sort(s2, s2 + eff_out_cnt, s2 + s2_count, s2_cmp);
			for (uint32_t i = 0; i < eff_out_cnt; i++)
				pOut_unique_indices[i] = s2[i].m_idx;
			return eff_out_cnt;
		}

		const bool append_shield = (num_best_shield > 0u) && (buf_cap > eff_out_cnt);
		const uint32_t dp_quota = (want_dp_s2 && (eff_out_cnt >= 2u)) ? (full_dp_s2 ? maximum<uint32_t>(1u, eff_out_cnt / 3u) : 1u) : 0u;
		const uint32_t s1_quota = (keep_s1_top0 && (eff_out_cnt >= 2u)) ? 1u : 0u;
		const uint32_t sh_quota = (num_best_shield > 0u)
			? (append_shield ? minimum<uint32_t>(num_best_shield, buf_cap - eff_out_cnt) : minimum<uint32_t>(num_best_shield, maximum<uint32_t>(1u, eff_out_cnt / 2u)))
			: 0u;
		const uint32_t sh_evict = append_shield ? 0u : sh_quota;
		const uint32_t sp_quota = protect_sp_p3
			? eff_out_cnt
			: ((eff_out_cnt > (dp_quota + s1_quota + sh_evict)) ? (eff_out_cnt - dp_quota - s1_quota - sh_evict) : 1u);
		const uint32_t aux_lim = protect_sp_p3 ? minimum<uint32_t>(buf_cap, eff_out_cnt + dp_quota + s1_quota) : eff_out_cnt;
		const uint32_t s2_sort_cnt = cat_rgba_p3_extra ? minimum<uint32_t>(s2_count, eff_out_cnt + 2u) : eff_out_cnt;
		basisu::partial_sort(s2, s2 + s2_sort_cnt, s2 + s2_count, s2_cmp);
		if (dp_quota > 0u)
			basisu::partial_sort(s2_dp, s2_dp + eff_out_cnt, s2_dp + s2_count, s2_cmp);

		uint8_t* picked = pb.m_picked;
		memset(picked, 0, num_pats);
		uint32_t out_written = 0;
		for (uint32_t i = 0; (i < sp_quota) && (out_written < eff_out_cnt); i++)
		{
			const uint16_t pi = s2[i].m_idx;
			if (!picked[pi])
			{
				picked[pi] = 1;
				pOut_unique_indices[out_written++] = pi;
			}
		}
		if (!append_shield)
		{
			for (uint32_t k = 0; (k < sh_quota) && (out_written < eff_out_cnt); k++)
			{
				const uint16_t pi = best_shield_pi[k];
				if (!picked[pi])
				{
					picked[pi] = 1;
					pOut_unique_indices[out_written++] = pi;
				}
			}
		}
		if ((s1_quota > 0u) && (out_written < aux_lim))
		{
			const uint16_t pi = s1_indices[0];
			if (!picked[pi])
			{
				picked[pi] = 1;
				pOut_unique_indices[out_written++] = pi;
			}
		}
		if (dp_quota > 0u)
		{
			uint32_t dp_added = 0;
			for (uint32_t i = 0; (i < eff_out_cnt) && (out_written < aux_lim) && (dp_added < dp_quota); i++)
			{
				const uint16_t pi = s2_dp[i].m_idx;
				if (!picked[pi])
				{
					picked[pi] = 1;
					pOut_unique_indices[out_written++] = pi;
					dp_added++;
				}
			}
		}
		for (uint32_t i = sp_quota; (i < eff_out_cnt) && (out_written < eff_out_cnt); i++)
		{
			const uint16_t pi = s2[i].m_idx;
			if (!picked[pi])
			{
				picked[pi] = 1;
				pOut_unique_indices[out_written++] = pi;
			}
		}
		if (append_shield)
		{
			const uint32_t sh_out_cap = minimum<uint32_t>(buf_cap, out_written + sh_quota);
			for (uint32_t k = 0; (k < sh_quota) && (out_written < sh_out_cap); k++)
			{
				const uint16_t pi = best_shield_pi[k];
				if (!picked[pi])
				{
					picked[pi] = 1;
					pOut_unique_indices[out_written++] = pi;
				}
			}
		}
		if (append_var_34)
		{
			const uint32_t v_lim = minimum<uint32_t>(num_var_top, 2u);
			for (uint32_t k = 0; (k < v_lim) && (out_written < buf_cap); k++)
			{
				const uint16_t pi = var_top_pi[k];
				if (!picked[pi]) { picked[pi] = 1; pOut_unique_indices[out_written++] = pi; }
			}
			for (uint32_t k = 0; (k < num_p3_var_scan) && (out_written < buf_cap); k++)
			{
				const uint16_t pi = p3_var_scan_pi[k];
				if (!picked[pi]) { picked[pi] = 1; pOut_unique_indices[out_written++] = pi; }
			}
		}
		if (append_cat_aux)
		{
			if (cat_rgba_p4_var && (num_var_top > 0u) && (out_written < buf_cap))
			{
				const uint16_t pi = var_top_pi[0];
				if (!picked[pi]) { picked[pi] = 1; pOut_unique_indices[out_written++] = pi; }
			}
			if (cat_rgba_p3_extra)
			{
				for (uint32_t i = eff_out_cnt; (i < s2_sort_cnt) && (out_written < buf_cap); i++)
				{
					const uint16_t pi = s2[i].m_idx;
					if (!picked[pi]) { picked[pi] = 1; pOut_unique_indices[out_written++] = pi; }
				}
			}
		}
		return out_written;
	}

	// Per-subset CEM fitness metrics + cached initial endpoints for choosing optimal uniform & mixed CEMs!
	struct subset_cem_metrics
	{
		bool m_is_opaque;
		bool m_is_luma;
		// Per CEM class [0..3]: whether any eligible CEM exists, best eligible CEM in that class, its slam-to-line WSSE, and weighted span^2
		bool m_class_valid[4];
		uint8_t m_class_cem[4];
		float m_class_slam[4];
		float m_class_span_wsq[4];
		// Explicit per-CEM slam & span for uniform alpha/non-alpha choices
		float m_chroma_wsse;
		float m_a255_wsse;
		float m_cem4_slam, m_cem4_span;
		float m_cem6_rgb_slam; // RGB-only base+scale slam (WITHOUT a255_wsse, for MP DP CEM 10 ccs=3 & airtight E3 LB!)
		float m_cem6_slam, m_cem6_span;
		float m_cem8_rgb_slam; // RGB-only direct slam (WITHOUT a255_wsse, for RGBA DP ccs=3 reuse!)
		float m_cem8_slam, m_cem8_span;
		float m_cem10_slam, m_cem10_span;
		float m_cem12_slam, m_cem12_span;
		// Cached initial endpoints (avoids re-running PCA in encode_multi_subset_config_fast!)
		float m_lum_lo, m_lum_hi;
		float m_c4_lo[4], m_c4_hi[4];
		float m_c6_lo[4], m_c6_hi[4];
		float m_c8_lo[4], m_c8_hi[4];
		float m_c10_lo[4], m_c10_hi[4];
		float m_c12_lo[4], m_c12_hi[4];
		float m_cmin[4], m_cmax[4];
		// Dual-plane per CCS: RGB-only (ccs in 0..2, WITHOUT a255_wsse) and RGBA (ccs in 0..3) kept strictly separate!
		float m_dp_rgb_slam[3];
		float m_dp_rgb_span0[3];
		float m_dp_rgb_span1[3];
		float m_dp_rgba_slam[4];
		float m_dp_rgba_span0[4];
		float m_dp_rgba_span1[4];
		// Cached DP plane-0 PCA initial endpoints (avoids recomputing weighted_pca_fit in encode_multi_subset_config_fast!)
		bool m_has_dp_rgb_ep[3];
		float m_dp_rgb_lo[3][4];
		float m_dp_rgb_hi[3][4];
		bool m_has_dp_rgba_ep[4];
		float m_dp_rgba_lo[4][4];
		float m_dp_rgba_hi[4][4];
	};

	static void compute_subset_cem_metrics(
		const block_context& ctx,
		const unique_partition& up,
		uint32_t num_parts,
		bool want_dp,
		subset_cem_metrics out_m[MAX_PARTITIONS])
	{
		const float inv_wrgb = 1.0f / ctx.m_cw_sum_rgb;
		const uint32_t allowed_mask = ctx.m_allowed_cem_mask;
		const uint32_t pref_lum_mask = ctx.m_has_alpha
			? ((1u << astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT) | (1u << astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS))
			: ((1u << astc_helpers::CEM_LDR_LUM_DIRECT) | (1u << astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS));
		// Compute RGB/RGBA metrics for non-luma blocks OR when a restrictive CEM mask disables the preferred luma CEMs on a grayscale block.
		const bool need_rgb_metrics = (!ctx.m_is_luma_only) || ((allowed_mask & pref_lum_mask) == 0);

		auto pick_dir_or_bo = [&](uint32_t dir_cem, uint32_t bo_cem) -> uint32_t
		{
			if (allowed_mask & (1u << dir_cem)) return dir_cem;
			if (allowed_mask & (1u << bo_cem)) return bo_cem;
			return 0xFFu;
		};

		shared_cov4 sub_sc[MAX_PARTITIONS] = {};
		const float l0_w = ctx.m_cw_f[0] * inv_wrgb;
		const float l1_w = ctx.m_cw_f[1] * inv_wrgb;
		const float l2_w = ctx.m_cw_f[2] * inv_wrgb;
		const double alpha_l[3] = {
			(double)ctx.m_cw_f[0] / (double)ctx.m_cw_sum_rgb,
			(double)ctx.m_cw_f[1] / (double)ctx.m_cw_sum_rgb,
			(double)ctx.m_cw_f[2] / (double)ctx.m_cw_sum_rgb
		};

		for (uint32_t p = 0; p < num_parts; p++)
		{
			subset_cem_metrics& m = out_m[p];
			memset(&m, 0, sizeof(m));
			sub_sc[p].clear();
			const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
			const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];

			bool opaque = true;
			bool luma = true;
			float lmin = 255.0f, lmax = 0.0f;
			float cmin[4] = { 255, 255, 255, 255 }, cmax[4] = { 0, 0, 0, 0 };

			// Single-pass accumulation of bounds, flags, AND exact integer 4x4 moments!
			uint32_t m1[4] = { 0u, 0u, 0u, 0u };
			uint32_t m2[4][4] = {};

			for (uint32_t k = 0; k < cnt; k++)
			{
				const uint32_t ti = pIdx[k];
				const color_rgba& px = ctx.m_pSrc_pixels[ti];
				const uint32_t r = px.r, g = px.g, b = px.b, a = px.a;
				if (a != 255u) opaque = false;
				if ((r != g) || (r != b)) luma = false;

				const float v0 = ctx.m_ch[0][ti];
				const float v1 = ctx.m_ch[1][ti];
				const float v2 = ctx.m_ch[2][ti];
				const float v3 = ctx.m_ch[3][ti];
				const float l = v0 * l0_w + v1 * l1_w + v2 * l2_w;
				if (l < lmin) lmin = l;
				if (l > lmax) lmax = l;
				if (v0 < cmin[0]) cmin[0] = v0;
				if (v0 > cmax[0]) cmax[0] = v0;
				if (v1 < cmin[1]) cmin[1] = v1;
				if (v1 > cmax[1]) cmax[1] = v1;
				if (v2 < cmin[2]) cmin[2] = v2;
				if (v2 > cmax[2]) cmax[2] = v2;
				if (v3 < cmin[3]) cmin[3] = v3;
				if (v3 > cmax[3]) cmax[3] = v3;

				m1[0] += r; m1[1] += g; m1[2] += b; m1[3] += a;
				m2[0][0] += r * r; m2[0][1] += r * g; m2[0][2] += r * b; m2[0][3] += r * a;
				m2[1][1] += g * g; m2[1][2] += g * b; m2[1][3] += g * a;
				m2[2][2] += b * b; m2[2][3] += b * a;
				m2[3][3] += a * a;
			}
			sub_sc[p].build_from_int_moments(cnt, m1, m2, ctx.m_cw_sqrt);

			double chroma_wsse_d = 0.0;
			double a255_wsse_d = 0.0;
			if (sub_sc[p].m_valid)
			{
				if (!luma)
				{
					double m_ll = 0.0, rgb_m2 = 0.0;
					for (uint32_t r = 0; r < 3u; r++)
					{
						rgb_m2 += (double)ctx.m_cw_f[r] * sub_sc[p].m_M2_c[r][r];
						for (uint32_t c = 0; c < 3u; c++)
							m_ll += alpha_l[r] * alpha_l[c] * sub_sc[p].m_M2_c[r][c];
					}
					const double mean_l = alpha_l[0] * sub_sc[p].m_mean_d[0] + alpha_l[1] * sub_sc[p].m_mean_d[1] + alpha_l[2] * sub_sc[p].m_mean_d[2];
					double mean_chroma = 0.0;
					for (uint32_t c = 0; c < 3u; c++)
					{
						const double dm = sub_sc[p].m_mean_d[c] - mean_l;
						mean_chroma += (double)ctx.m_cw_f[c] * dm * dm;
					}
					double c_var = rgb_m2 - (double)ctx.m_cw_sum_rgb * m_ll;
					if (c_var < 0.0) c_var = 0.0;
					chroma_wsse_d = c_var + (double)sub_sc[p].m_count * mean_chroma;
				}

				if (!opaque)
				{
					const double da = sub_sc[p].m_mean_d[3] - 255.0;
					a255_wsse_d = (double)ctx.m_cw_f[3] * (sub_sc[p].m_M2_c[3][3] + (double)sub_sc[p].m_count * da * da);
				}
			}
			if (lmin > lmax)
			{
				const float l0 = (ctx.m_chan_mean[0] * ctx.m_cw_f[0] + ctx.m_chan_mean[1] * ctx.m_cw_f[1] + ctx.m_chan_mean[2] * ctx.m_cw_f[2]) * inv_wrgb;
				lmin = lmax = l0;
				for (uint32_t c = 0; c < 4; c++) cmin[c] = cmax[c] = ctx.m_chan_mean[c];
			}

			const float chroma_wsse = (float)chroma_wsse_d;
			const float a255_wsse = (float)a255_wsse_d;
			m.m_is_opaque = opaque;
			m.m_is_luma = luma;
			m.m_chroma_wsse = chroma_wsse;
			m.m_a255_wsse = a255_wsse;
			m.m_lum_lo = lmin; m.m_lum_hi = lmax;
			memcpy(m.m_cmin, cmin, sizeof(cmin));
			memcpy(m.m_cmax, cmax, sizeof(cmax));
			const float lum_span_wsq = ctx.m_cw_sum_rgb * (lmax - lmin) * (lmax - lmin);
			const float a_span_wsq = ctx.m_cw_f[3] * (cmax[3] - cmin[3]) * (cmax[3] - cmin[3]);

			// Initialize all classes and non-luma/DP metrics to invalid / +inf so excluded modes never leak!
			for (uint32_t cl = 0; cl < 4; cl++)
			{
				m.m_class_valid[cl] = false;
				m.m_class_slam[cl] = 1e30f;
				m.m_class_span_wsq[cl] = 0.0f;
			}
			m.m_cem6_rgb_slam = m.m_cem6_slam = m.m_cem8_rgb_slam = m.m_cem8_slam = m.m_cem10_slam = m.m_cem12_slam = 1e30f;
			for (uint32_t ccs = 0; ccs < 3; ccs++)
				m.m_dp_rgb_slam[ccs] = 1e30f;
			for (uint32_t ccs = 0; ccs < 4; ccs++)
				m.m_dp_rgba_slam[ccs] = 1e30f;

			// Class 0: CEM 0 or CEM 1 (Lum, 2 vals)
			const uint32_t c0 = pick_dir_or_bo(astc_helpers::CEM_LDR_LUM_DIRECT, astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS);
			if (c0 != 0xFFu)
			{
				m.m_class_valid[0] = true;
				m.m_class_cem[0] = (uint8_t)c0;
				m.m_class_slam[0] = chroma_wsse + a255_wsse;
				m.m_class_span_wsq[0] = lum_span_wsq;
			}
			else
			{
				m.m_class_cem[0] = astc_helpers::CEM_LDR_LUM_DIRECT;
				m.m_class_slam[0] = chroma_wsse + a255_wsse;
				m.m_class_span_wsq[0] = lum_span_wsq;
			}

			// Exact CEM 4/5 (LA) slam error & endpoints: chroma_wsse + 2D (L, A) ortho error
			float la_2d_slam = 0.0f;
			m.m_c4_lo[0] = m.m_c4_lo[1] = m.m_c4_lo[2] = lmin; m.m_c4_lo[3] = cmin[3];
			m.m_c4_hi[0] = m.m_c4_hi[1] = m.m_c4_hi[2] = lmax; m.m_c4_hi[3] = cmax[3];
			if (!opaque && (cmax[3] - cmin[3] > 0.5f) && (lmax - lmin > 0.5f))
			{
				float la_l0, la_l1, la_a0, la_a1;
				fit_la_pca_from_shared_cov(sub_sc[p], ctx.m_ch, cnt, pIdx, ctx.m_cw_f, ctx.m_cw_sqrt,
					ctx.m_cw_sum_rgb, la_l0, la_l1, la_a0, la_a1, la_2d_slam);
				m.m_c4_lo[0] = m.m_c4_lo[1] = m.m_c4_lo[2] = la_l0; m.m_c4_lo[3] = la_a0;
				m.m_c4_hi[0] = m.m_c4_hi[1] = m.m_c4_hi[2] = la_l1; m.m_c4_hi[3] = la_a1;
			}
			m.m_cem4_slam = chroma_wsse + la_2d_slam;
			m.m_cem4_span = lum_span_wsq + a_span_wsq;

			// CEM 6 (RGB Base+Scale)
			pca_fit_result p6;
			memset(&p6, 0, sizeof(p6));
			float span6 = 0.0f;
			if (need_rgb_metrics)
			{
				fit_pca_from_shared_cov(sub_sc[p], ctx.m_ch, cnt, pIdx, ctx.m_cw_sqrt, 0x7u, true, p6, false, ctx.m_pSimd);
				memcpy(m.m_c6_lo, p6.m_lo, sizeof(m.m_c6_lo));
				memcpy(m.m_c6_hi, p6.m_hi, sizeof(m.m_c6_hi));
				span6 = ctx.m_cw_f[0] * p6.m_span[0] * p6.m_span[0] +
					ctx.m_cw_f[1] * p6.m_span[1] * p6.m_span[1] +
					ctx.m_cw_f[2] * p6.m_span[2] * p6.m_span[2];
				m.m_cem6_rgb_slam = p6.m_slam_wsse;
				m.m_cem6_slam = p6.m_slam_wsse + a255_wsse;
				m.m_cem6_span = span6;
			}

			// Class 1 winner: choose ONLY among eligible CEMs {CEM 4/5, CEM 6}
			{
				const uint32_t c4 = pick_dir_or_bo(astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT, astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS);
				const bool allow_c4 = (c4 != 0xFFu);
				const bool allow_c6 = need_rgb_metrics && ((allowed_mask & (1u << astc_helpers::CEM_LDR_RGB_BASE_SCALE)) != 0);
				if (allow_c6 && ((!allow_c4) || opaque || (m.m_cem6_slam < m.m_cem4_slam)))
				{
					m.m_class_valid[1] = true;
					m.m_class_cem[1] = astc_helpers::CEM_LDR_RGB_BASE_SCALE;
					m.m_class_slam[1] = m.m_cem6_slam;
					m.m_class_span_wsq[1] = m.m_cem6_span;
				}
				else if (allow_c4)
				{
					m.m_class_valid[1] = true;
					m.m_class_cem[1] = (uint8_t)c4;
					m.m_class_slam[1] = m.m_cem4_slam;
					m.m_class_span_wsq[1] = m.m_cem4_span;
				}
			}

			// CEM 8/9 (RGB Direct / Base+Ofs), CEM 10 (RGB BS+2A), CEM 12/13 (RGBA Direct / Base+Ofs)
			pca_fit_result p8;
			memset(&p8, 0, sizeof(p8));
			float span8 = 0.0f;
			if (need_rgb_metrics)
			{
				fit_pca_from_shared_cov(sub_sc[p], ctx.m_ch, cnt, pIdx, ctx.m_cw_sqrt, 0x7u, false, p8, false, ctx.m_pSimd);
				memcpy(m.m_c8_lo, p8.m_lo, sizeof(m.m_c8_lo));
				memcpy(m.m_c8_hi, p8.m_hi, sizeof(m.m_c8_hi));
				span8 = ctx.m_cw_f[0] * p8.m_span[0] * p8.m_span[0] +
					ctx.m_cw_f[1] * p8.m_span[1] * p8.m_span[1] +
					ctx.m_cw_f[2] * p8.m_span[2] * p8.m_span[2];
				m.m_cem8_rgb_slam = p8.m_slam_wsse;
				m.m_cem8_slam = p8.m_slam_wsse + a255_wsse;
				m.m_cem8_span = span8;

				// CEM 10 (RGB Base+Scale+2A): try RGB-driven t, and when alpha span is comparable/larger also try alpha-driven t!
				float c10_best_slam = p6.m_slam_wsse;
				memcpy(m.m_c10_lo, p6.m_lo, sizeof(m.m_c10_lo));
				memcpy(m.m_c10_hi, p6.m_hi, sizeof(m.m_c10_hi));
				m.m_c10_lo[3] = cmin[3];
				m.m_c10_hi[3] = cmax[3];
				if ((!opaque) && (cmax[3] - cmin[3] > 0.5f))
				{
					const float dlen2 = span6;
					if (dlen2 > EPS_SMALL)
					{
						float t_rgb[MAX_BLOCK_PIXELS];
						const float inv_d = 1.0f / dlen2;
						for (uint32_t k = 0; k < cnt; k++)
						{
							const uint32_t ti = pIdx[k];
							const float dot = ctx.m_cw_f[0] * (ctx.m_ch[0][ti] - p6.m_lo[0]) * p6.m_span[0] +
								ctx.m_cw_f[1] * (ctx.m_ch[1][ti] - p6.m_lo[1]) * p6.m_span[1] +
								ctx.m_cw_f[2] * (ctx.m_ch[2][ti] - p6.m_lo[2]) * p6.m_span[2];
							t_rgb[ti] = clampf(dot * inv_d, 0.0f, 1.0f);
						}
						float a0 = 0.0f, a1 = 255.0f;
						solve_1d_ls_endpoints(ctx.m_ch[3], t_rgb, cnt, pIdx, a0, a1, ctx.m_pSimd);
						m.m_c10_lo[3] = a0;
						m.m_c10_hi[3] = a1;
						const float da_span = a1 - a0;
						float c10_a_err = 0.0f;
						for (uint32_t k = 0; k < cnt; k++)
						{
							const uint32_t ti = pIdx[k];
							const float da = (a0 + da_span * t_rgb[ti]) - ctx.m_ch[3][ti];
							c10_a_err += da * da;
						}
						c10_a_err *= ctx.m_cw_f[3];
						c10_best_slam = p6.m_slam_wsse + c10_a_err;

						// If alpha contributes large error when driven by RGB, test alpha-driven t (both polarities) + RGB base+scale LS!
						if (c10_a_err > 0.02f * (float)cnt * a_span_wsq)
						{
							const float inv_as = 1.0f / (cmax[3] - cmin[3]);
							for (uint32_t pol = 0; pol < 2u; pol++)
							{
								float t_a[MAX_BLOCK_PIXELS];
								for (uint32_t k = 0; k < cnt; k++)
								{
									const uint32_t ti = pIdx[k];
									const float ta = clampf((ctx.m_ch[3][ti] - cmin[3]) * inv_as, 0.0f, 1.0f);
									t_a[ti] = (pol == 0u) ? ta : (1.0f - ta);
								}
								float rlo[4] = { 0, 0, 0, 255.0f }, rhi[4] = { 0, 0, 0, 255.0f };
								solve_rgb_base_scale_ls(ctx.m_ch, t_a, nullptr, false, 0u, cnt, pIdx, ctx.m_cw_f, rlo, rhi, ctx.m_pSimd);
								const float rspan[3] = { rhi[0] - rlo[0], rhi[1] - rlo[1], rhi[2] - rlo[2] };
								float rgb_err = 0.0f;
								for (uint32_t k = 0; k < cnt; k++)
								{
									const uint32_t ti = pIdx[k];
									const float tk = t_a[ti];
									for (uint32_t c = 0; c < 3; c++)
									{
										const float dc = (rlo[c] + rspan[c] * tk) - ctx.m_ch[c][ti];
										rgb_err += ctx.m_cw_f[c] * dc * dc;
									}
								}
								if (rgb_err < c10_best_slam)
								{
									c10_best_slam = rgb_err;
									m.m_c10_lo[0] = rlo[0]; m.m_c10_lo[1] = rlo[1]; m.m_c10_lo[2] = rlo[2];
									m.m_c10_hi[0] = rhi[0]; m.m_c10_hi[1] = rhi[1]; m.m_c10_hi[2] = rhi[2];
									m.m_c10_lo[3] = (pol == 0u) ? cmin[3] : cmax[3];
									m.m_c10_hi[3] = (pol == 0u) ? cmax[3] : cmin[3];
								}
							}
						}
					}
					else
					{
						// Solid RGB + varying alpha: CEM 10 encodes constant RGB with scale=255 and exact alpha!
						c10_best_slam = p6.m_slam_wsse;
					}
				}
				m.m_cem10_slam = c10_best_slam;
				{
					float sp10 = 0.0f;
					for (uint32_t c = 0; c < 4; c++)
					{
						const float dc = m.m_c10_hi[c] - m.m_c10_lo[c];
						sp10 += ctx.m_cw_f[c] * dc * dc;
					}
					m.m_cem10_span = sp10;
				}

				// Class 2 winner: choose ONLY among eligible CEMs {CEM 8/9, CEM 10}
				const uint32_t c8 = pick_dir_or_bo(astc_helpers::CEM_LDR_RGB_DIRECT, astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET);
				const bool allow_c8 = (c8 != 0xFFu);
				const bool allow_c10 = ((allowed_mask & (1u << astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A)) != 0);
				if (allow_c8 && ((!allow_c10) || opaque || (m.m_cem8_slam < m.m_cem10_slam)))
				{
					m.m_class_valid[2] = true;
					m.m_class_cem[2] = (uint8_t)c8;
					m.m_class_slam[2] = m.m_cem8_slam;
					m.m_class_span_wsq[2] = m.m_cem8_span;
				}
				else if (allow_c10)
				{
					m.m_class_valid[2] = true;
					m.m_class_cem[2] = astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A;
					m.m_class_slam[2] = m.m_cem10_slam;
					m.m_class_span_wsq[2] = m.m_cem10_span;
				}

				// Class 3: CEM 12/13 (RGBA Direct / Base+Ofs, 8 vals) — ONLY packable on 2 subsets! (On 3 subsets min vals = 8+6+6 = 20 > 18!)
				if (num_parts <= 2)
				{
					if (!opaque)
					{
						pca_fit_result p12;
						fit_pca_from_shared_cov(sub_sc[p], ctx.m_ch, cnt, pIdx, ctx.m_cw_sqrt, 0xFu, false, p12, false, ctx.m_pSimd);
						memcpy(m.m_c12_lo, p12.m_lo, sizeof(m.m_c12_lo));
						memcpy(m.m_c12_hi, p12.m_hi, sizeof(m.m_c12_hi));
						m.m_cem12_slam = p12.m_slam_wsse;
						m.m_cem12_span = ctx.m_cw_f[0] * p12.m_span[0] * p12.m_span[0] +
							ctx.m_cw_f[1] * p12.m_span[1] * p12.m_span[1] +
							ctx.m_cw_f[2] * p12.m_span[2] * p12.m_span[2] +
							ctx.m_cw_f[3] * p12.m_span[3] * p12.m_span[3];
					}
					else
					{
						memcpy(m.m_c12_lo, p8.m_lo, sizeof(m.m_c12_lo));
						memcpy(m.m_c12_hi, p8.m_hi, sizeof(m.m_c12_hi));
						m.m_cem12_slam = p8.m_slam_wsse;
						m.m_cem12_span = span8;
					}
					const uint32_t c12 = pick_dir_or_bo(astc_helpers::CEM_LDR_RGBA_DIRECT, astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET);
					if (c12 != 0xFFu)
					{
						m.m_class_valid[3] = true;
						m.m_class_cem[3] = (uint8_t)c12;
						m.m_class_slam[3] = m.m_cem12_slam;
						m.m_class_span_wsq[3] = m.m_cem12_span;
					}
				}
			}
		}

		// Lazily compute multi-partition direct dual-plane PCAs separately for RGBA (num_parts <= 2) and RGB-only (num_parts <= 3)!
		if (want_dp && need_rgb_metrics)
		{
			const uint32_t rgb_dir_mask =
				(1u << astc_helpers::CEM_LDR_RGB_DIRECT) | (1u << astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET);
			const uint32_t rgba_dir_mask =
				(1u << astc_helpers::CEM_LDR_RGBA_DIRECT) | (1u << astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET);
			const uint32_t alpha_cem_mask =
				(1u << astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT) | (1u << astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS) |
				(1u << astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A) | rgba_dir_mask;
			const double gate_wsse = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse;
			const float gate_thresh = ctx.m_has_best ? (float)(gate_wsse * 0.20) : 0.0f;

			// 1. RGBA direct dual-plane (CEM 12/13, packable on num_parts <= 2 when source has alpha)
			if (ctx.m_has_alpha && (num_parts <= 2u) && ((allowed_mask & rgba_dir_mask) != 0u))
			{
				float total_sp_c12_slam = 0.0f;
				for (uint32_t p = 0; p < num_parts; p++)
					total_sp_c12_slam += out_m[p].m_cem12_slam;
				if (total_sp_c12_slam > gate_thresh)
				{
					for (uint32_t p = 0; p < num_parts; p++)
					{
						subset_cem_metrics& m = out_m[p];
						const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
						const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
						const uint32_t ccs_start = ctx.m_pParams->m_allow_rgb_dual_plane ? 0u : 3u;
						for (uint32_t ccs = ccs_start; ccs < 4u; ccs++)
						{
							if (ccs == 3u)
							{
								// ccs == 3 -> mask 0x7u -> exact reuse of p8!
								m.m_dp_rgba_slam[3] = m.m_cem8_rgb_slam;
								m.m_dp_rgba_span0[3] = m.m_cem8_span;
								memcpy(m.m_dp_rgba_lo[3], m.m_c8_lo, sizeof(float) * 4u);
								memcpy(m.m_dp_rgba_hi[3], m.m_c8_hi, sizeof(float) * 4u);
								m.m_has_dp_rgba_ep[3] = true;
							}
							else
							{
								pca_fit_result pdp;
								fit_pca_from_shared_cov(sub_sc[p], ctx.m_ch, cnt, pIdx, ctx.m_cw_sqrt, 0xFu & ~(1u << ccs), false, pdp, false, ctx.m_pSimd);
								m.m_dp_rgba_slam[ccs] = pdp.m_slam_wsse;
								memcpy(m.m_dp_rgba_lo[ccs], pdp.m_lo, sizeof(float) * 4u);
								memcpy(m.m_dp_rgba_hi[ccs], pdp.m_hi, sizeof(float) * 4u);
								m.m_has_dp_rgba_ep[ccs] = true;
								float sw0 = 0.0f;
								for (uint32_t c = 0; c < 4u; c++)
									if (c != ccs)
										sw0 += ctx.m_cw_f[c] * pdp.m_span[c] * pdp.m_span[c];
								m.m_dp_rgba_span0[ccs] = sw0;
							}
							const float sp1 = m.m_cmax[ccs] - m.m_cmin[ccs];
							m.m_dp_rgba_span1[ccs] = ctx.m_cw_f[ccs] * sp1 * sp1;
						}
					}
				}
			}

			// 2. RGB-only direct dual-plane (CEM 8/9, packable on num_parts <= 3 — also eligible on alpha blocks for
			//    RGB-only CEM locks, near-opaque blocks, 3-subset direct DP, and mixed [CEM 12/13, CEM 8/9] tuples,
			//    and on opaque blocks when only CEM 12/13 is enabled!)
			const bool allow_rgb_dp_mask = ((allowed_mask & rgb_dir_mask) != 0u) ||
				((!ctx.m_has_alpha) && (num_parts <= 2u) && ((allowed_mask & rgba_dir_mask) != 0u));
			if (ctx.m_pParams->m_allow_rgb_dual_plane && (num_parts <= 3u) && allow_rgb_dp_mask)
			{
				bool rgb_dp_eligible = !ctx.m_has_alpha;
				if (!rgb_dp_eligible)
				{
					const bool rgb_tuple_possible = ((allowed_mask & alpha_cem_mask) == 0u) ||
						(ctx.m_a_255_wsse < ctx.m_total_wvar * 0.25f) || (num_parts == 3u);
					bool mixed_12_8_possible = false;
					if ((num_parts == 2u) && ctx.m_ecfg.m_try_mixed_cems && ctx.m_allow_mixed_cems)
					{
						for (uint32_t p = 0; p < num_parts; p++)
						{
							if (out_m[p].m_class_valid[2] &&
								((out_m[p].m_class_cem[2] == astc_helpers::CEM_LDR_RGB_DIRECT) ||
								 (out_m[p].m_class_cem[2] == astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET)))
							{
								mixed_12_8_possible = true;
								break;
							}
						}
					}
					rgb_dp_eligible = rgb_tuple_possible || mixed_12_8_possible;
				}
				if (rgb_dp_eligible)
				{
					float total_sp_c8_slam = 0.0f;
					for (uint32_t p = 0; p < num_parts; p++)
						total_sp_c8_slam += out_m[p].m_cem8_slam;
					if (total_sp_c8_slam > gate_thresh)
					{
						for (uint32_t p = 0; p < num_parts; p++)
						{
							subset_cem_metrics& m = out_m[p];
							const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
							const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
							for (uint32_t ccs = 0; ccs < 3u; ccs++)
							{
								pca_fit_result pdp;
								fit_pca_from_shared_cov(sub_sc[p], ctx.m_ch, cnt, pIdx, ctx.m_cw_sqrt, 0x7u & ~(1u << ccs), false, pdp, false, ctx.m_pSimd);
								m.m_dp_rgb_slam[ccs] = pdp.m_slam_wsse;
								memcpy(m.m_dp_rgb_lo[ccs], pdp.m_lo, sizeof(float) * 4u);
								memcpy(m.m_dp_rgb_hi[ccs], pdp.m_hi, sizeof(float) * 4u);
								m.m_has_dp_rgb_ep[ccs] = true;
								float sw0 = 0.0f;
								for (uint32_t c = 0; c < 3u; c++)
									if (c != ccs)
										sw0 += ctx.m_cw_f[c] * pdp.m_span[c] * pdp.m_span[c];
								m.m_dp_rgb_span0[ccs] = sw0;
								const float sp1 = m.m_cmax[ccs] - m.m_cmin[ccs];
								m.m_dp_rgb_span1[ccs] = ctx.m_cw_f[ccs] * sp1 * sp1;
							}
						}
					}
				}
			}
		}
	}

	struct mp_candidate_cfg
	{
		uint8_t m_gw, m_gh;
		uint8_t m_w_ise, m_ep_ise;
		uint8_t m_dp, m_ccs;
		uint8_t m_cems[MAX_PARTITIONS];
		float m_est_wsse;
		float m_airtight_slam;
	};

	struct mp_top_pool
	{
		astc_helpers::log_astc_block m_blks[6];
		const unique_partition* m_parts[6];
		double m_err[6];
		uint32_t m_count = 0;
		uint32_t m_cap = 2;

		void init(uint32_t cap)
		{
			m_count = 0;
			m_cap = clamp<uint32_t>(cap, 1u, 6u);
		}

		void insert(const astc_helpers::log_astc_block& blk, const unique_partition* pUp, double err)
		{
			if ((!std::isfinite(err)) || (err < 0.0))
				return;
			if (m_count < m_cap)
			{
				uint32_t pos = m_count++;
				while ((pos > 0) && (err < m_err[pos - 1]))
				{
					m_err[pos] = m_err[pos - 1];
					m_blks[pos] = m_blks[pos - 1];
					m_parts[pos] = m_parts[pos - 1];
					pos--;
				}
				m_err[pos] = err;
				m_blks[pos] = blk;
				m_parts[pos] = pUp;
			}
			else if (err < m_err[m_cap - 1])
			{
				uint32_t pos = m_cap - 1;
				while ((pos > 0) && (err < m_err[pos - 1]))
				{
					m_err[pos] = m_err[pos - 1];
					m_blks[pos] = m_blks[pos - 1];
					m_parts[pos] = m_parts[pos - 1];
					pos--;
				}
				m_err[pos] = err;
				m_blks[pos] = blk;
				m_parts[pos] = pUp;
			}
		}
	};

	// Returns true iff swapping (lo, hi) in ASTC CEM 8/12 (RGB/RGBA Direct) is genuinely isoluminant
	// (or solid-RGB alpha-dominant in CEM 12), avoiding collapsing low-contrast monotonic RGB subsets to flat!
	static inline bool is_rgb_isoluminant_flippable(const float lo[4], const float hi[4], bool has_alpha)
	{
		const float abs_sum_diff = fabsf((hi[0] + hi[1] + hi[2]) - (lo[0] + lo[1] + lo[2]));
		if (abs_sum_diff >= 16.0f)
			return false;
		const float rgb_l1 = fabsf(hi[0] - lo[0]) + fabsf(hi[1] - lo[1]) + fabsf(hi[2] - lo[2]);
		if (abs_sum_diff <= 0.20f * rgb_l1)
			return true;
		if (has_alpha && (fabsf(hi[3] - lo[3]) >= 4.0f * abs_sum_diff))
			return true;
		return false;
	}

	// Fast initial encode of a multi-subset config reusing cached subset PCA endpoints!
	static bool encode_multi_subset_config_fast(
		block_context& ctx,
		uint32_t num_parts,
		const unique_partition& up,
		const subset_cem_metrics sm[MAX_PARTITIONS],
		const mp_candidate_cfg& cfg,
		astc_helpers::log_astc_block& out_blk,
		double& out_wsse,
		const bool* pFlip)
	{
		out_blk.clear();
		out_blk.m_grid_width = cfg.m_gw;
		out_blk.m_grid_height = cfg.m_gh;
		out_blk.m_weight_ise_range = cfg.m_w_ise;
		out_blk.m_endpoint_ise_range = cfg.m_ep_ise;
		out_blk.m_dual_plane = (cfg.m_dp != 0);
		out_blk.m_color_component_selector = cfg.m_dp ? cfg.m_ccs : 0u;
		out_blk.m_num_partitions = (uint8_t)num_parts;
		out_blk.m_partition_id = up.m_seed;

		const bool dp = (cfg.m_dp != 0);
		const uint32_t ccs = cfg.m_ccs;
		const bool is_upsampling = (cfg.m_gw < ctx.m_bw) || (cfg.m_gh < ctx.m_bh);

		uint32_t ep_ofs = 0;
		const auto& ep_tab = astc_helpers::g_dequant_tables.get_endpoint_tab(cfg.m_ep_ise);
		int ep8[MAX_PARTITIONS][4][2];
		memset(ep8, 0, sizeof(ep8));

		for (uint32_t p = 0; p < num_parts; p++)
		{
			const uint32_t cem = cfg.m_cems[p];
			out_blk.m_color_endpoint_modes[p] = (uint8_t)cem;
			const uint32_t nvals = astc_helpers::get_num_cem_values(cem);
			const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
			const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];

			float lo[4] = { 0, 0, 0, 255.0f }, hi[4] = { 0, 0, 0, 255.0f };
			const bool has_a = cem_has_alpha(cem);
			const uint32_t base_mask = has_a ? 0xFu : 0x7u;
			const uint32_t mask0 = dp ? (base_mask & ~(1u << ccs)) : base_mask;

			if (!dp)
			{
				// Reuse exact cached initial endpoints computed in compute_subset_cem_metrics()!
				switch (cem)
				{
				case astc_helpers::CEM_LDR_LUM_DIRECT:
				case astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS:
					lo[0] = lo[1] = lo[2] = sm[p].m_lum_lo; lo[3] = 255.0f;
					hi[0] = hi[1] = hi[2] = sm[p].m_lum_hi; hi[3] = 255.0f;
					break;
				case astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT:
				case astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS:
					memcpy(lo, sm[p].m_c4_lo, sizeof(lo));
					memcpy(hi, sm[p].m_c4_hi, sizeof(hi));
					break;
				case astc_helpers::CEM_LDR_RGB_BASE_SCALE:
					memcpy(lo, sm[p].m_c6_lo, sizeof(lo));
					memcpy(hi, sm[p].m_c6_hi, sizeof(hi));
					break;
				case astc_helpers::CEM_LDR_RGB_DIRECT:
				case astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET:
					memcpy(lo, sm[p].m_c8_lo, sizeof(lo));
					memcpy(hi, sm[p].m_c8_hi, sizeof(hi));
					break;
				case astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A:
					memcpy(lo, sm[p].m_c10_lo, sizeof(lo));
					memcpy(hi, sm[p].m_c10_hi, sizeof(hi));
					break;
				case astc_helpers::CEM_LDR_RGBA_DIRECT:
				case astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET:
					memcpy(lo, sm[p].m_c12_lo, sizeof(lo));
					memcpy(hi, sm[p].m_c12_hi, sizeof(hi));
					break;
				default:
					assert(0);
					return false;
				}

				// Propagate realizable cross-seam orientation flips on upsampled grids so shared weights are continuous across seams!
				if (is_upsampling && pFlip[p])
				{
					const bool can_flip = (cem == astc_helpers::CEM_LDR_LUM_DIRECT) ||
						(cem == astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT) ||
						(((cem == astc_helpers::CEM_LDR_RGB_DIRECT) || (cem == astc_helpers::CEM_LDR_RGBA_DIRECT)) &&
							is_rgb_isoluminant_flippable(lo, hi, cem == astc_helpers::CEM_LDR_RGBA_DIRECT));
					if (can_flip)
					{
						for (uint32_t c = 0; c < 4; c++)
							std::swap(lo[c], hi[c]);
					}
				}
			}
			else if (cem_is_lum(cem))
			{
				lo[0] = lo[1] = lo[2] = sm[p].m_lum_lo; lo[3] = sm[p].m_cmin[3];
				hi[0] = hi[1] = hi[2] = sm[p].m_lum_hi; hi[3] = sm[p].m_cmax[3];
			}
			else
			{
				const bool is_bs = cem_is_base_scale(cem);
				const bool use_cached_rgba = (!is_bs) && cem_has_alpha(cem) && sm[p].m_has_dp_rgba_ep[ccs];
				const bool use_cached_rgb = (!is_bs) && (!cem_has_alpha(cem)) && (ccs < 3u) && sm[p].m_has_dp_rgb_ep[ccs];
				if (use_cached_rgba)
				{
					for (uint32_t c = 0; c < 4; c++)
					{
						lo[c] = sm[p].m_dp_rgba_lo[ccs][c];
						hi[c] = sm[p].m_dp_rgba_hi[ccs][c];
					}
				}
				else if (use_cached_rgb)
				{
					for (uint32_t c = 0; c < 4; c++)
					{
						lo[c] = sm[p].m_dp_rgb_lo[ccs][c];
						hi[c] = sm[p].m_dp_rgb_hi[ccs][c];
					}
				}
				else
				{
					pca_fit_result pf;
					weighted_pca_fit(ctx.m_ch, cnt, pIdx, ctx.m_cw_sqrt,
						is_bs ? (mask0 & 0x7u) : mask0,
						is_bs,
						pf, ctx.m_pSimd);
					for (uint32_t c = 0; c < 4; c++)
					{
						lo[c] = pf.m_lo[c];
						hi[c] = pf.m_hi[c];
					}
				}
				lo[ccs] = sm[p].m_cmin[ccs];
				hi[ccs] = sm[p].m_cmax[ccs];
				if (!is_bs && ((hi[0] + hi[1] + hi[2]) < (lo[0] + lo[1] + lo[2])))
				{
					for (uint32_t c = 0; c < 4; c++)
						if (c != ccs)
							std::swap(lo[c], hi[c]);
				}
			}

			if (!encode_cem_endpoints_or_reduced_seed(cem, lo, hi, cfg.m_ep_ise, ctx.m_cw_f, ctx.m_pParams->m_allow_blue_contraction, out_blk.m_endpoints + ep_ofs))
				return false;

			uint8_t deq[8];
			for (uint32_t i = 0; i < nvals; i++)
				deq[i] = ep_tab.m_ISE_to_val[out_blk.m_endpoints[ep_ofs + i]];
			astc_helpers::decode_endpoint(cem, ep8[p], deq);

			ep_ofs += nvals;
		}

		// Compute ideal full-res weights [0..64] across all subsets, fill flat/don't-care subsets cleanly before downsampling!
		float ideal_w0[MAX_BLOCK_PIXELS], ideal_w1[MAX_BLOCK_PIXELS];
		compute_ideal_fullres_weights(
			ctx.m_num_pixels, num_parts, up.m_part, dp, ccs, ep8, ctx.m_ch, ctx.m_cw_f, ideal_w0, ideal_w1, ctx.m_pSimd);

		float grid_w0[MAX_GRID_WEIGHTS], grid_w1[MAX_GRID_WEIGHTS];
		bool did_wls0 = false;
		if (is_upsampling)
		{
			// Prevent flat/don't-care subsets (e.g. solid transparent cutout background) from pulling shared border weights to 0!
			float sens0[MAX_PARTITIONS], sens1[MAX_PARTITIONS];
			bool any_flat0 = false, any_act0 = false;
			bool any_flat1 = false, any_act1 = false;
			for (uint32_t p = 0; p < num_parts; p++)
			{
				float s0 = 0.0f;
				for (uint32_t c = 0; c < 4; c++)
					if (!dp || (c != ccs))
					{
						const float d = (float)(ep8[p][c][1] - ep8[p][c][0]);
						s0 += ctx.m_cw_f[c] * d * d;
					}
				sens0[p] = s0;
				if (s0 <= EPS_SMALL) any_flat0 = true; else any_act0 = true;

				if (dp)
				{
					const float d1 = (float)(ep8[p][ccs][1] - ep8[p][ccs][0]);
					sens1[p] = ctx.m_cw_f[ccs] * d1 * d1;
					if (sens1[p] <= EPS_SMALL) any_flat1 = true; else any_act1 = true;
				}
			}

			uint32_t act0_cnt = 0u;
			if (any_flat0 && any_act0)
			{
				float wsum = 0.0f, ssum = 0.0f;
				for (uint32_t i = 0; i < ctx.m_num_pixels; i++)
				{
					const float s = sens0[up.m_part[i]];
					if (s > EPS_SMALL) { wsum += s * ideal_w0[i]; ssum += s; act0_cnt++; }
				}
				if ((!dp) && (act0_cnt >= 2u) && (act0_cnt * 6u <= ctx.m_num_pixels))
				{
					uint8_t act0[MAX_BLOCK_PIXELS];
					for (uint32_t i = 0; i < ctx.m_num_pixels; i++)
						act0[i] = (sens0[up.m_part[i]] > EPS_SMALL) ? 1u : 0u;
					relax_inactive_scalar_field(ctx.m_bw, ctx.m_bh, act0, act0_cnt, ideal_w0);
				}
				else
				{
					const float fill = (ssum > EPS_TINY) ? (wsum / ssum) : 32.0f;
					for (uint32_t i = 0; i < ctx.m_num_pixels; i++)
						if (sens0[up.m_part[i]] <= EPS_SMALL)
							ideal_w0[i] = fill;
				}
			}
			if (dp && any_flat1 && any_act1)
			{
				float wsum = 0.0f, ssum = 0.0f;
				for (uint32_t i = 0; i < ctx.m_num_pixels; i++)
				{
					const float s = sens1[up.m_part[i]];
					if (s > EPS_SMALL) { wsum += s * ideal_w1[i]; ssum += s; }
				}
				const float fill = (ssum > EPS_TINY) ? (wsum / ssum) : 32.0f;
				for (uint32_t i = 0; i < ctx.m_num_pixels; i++)
					if (sens1[up.m_part[i]] <= EPS_SMALL)
						ideal_w1[i] = fill;
			}

			if ((!dp) && any_flat0 && any_act0 && (act0_cnt >= 2u) && (act0_cnt * 6u <= ctx.m_num_pixels))
			{
				float max_s0 = 0.0f;
				for (uint32_t p = 0; p < num_parts; p++)
					if (sens0[p] > max_s0) max_s0 = sens0[p];
				if (max_s0 > EPS_SMALL)
				{
					// Sparse active subset on a decimated grid (<=25% active pixels): unweighted pseudoinverse lets
					// 75%+ relaxed inactive pixels pull straddling grid nodes away from the active feature, ruining
					// initial wsse and evicting fine anisotropic grids from mp_top_pool before polish runs.
					const uint32_t bw = ctx.m_bw, bh = ctx.m_bh;
					const uint32_t gw = cfg.m_gw, gh = cfg.m_gh;
					const float w_reg = max_s0 * 1e-4f;
					float tmp[MAX_BLOCK_DIM][MAX_BLOCK_DIM];
					float tmp_w[MAX_BLOCK_DIM][MAX_BLOCK_DIM];
					if (gh == bh)
					{
						for (uint32_t y = 0; y < bh; y++)
						{
							for (uint32_t x = 0; x < bw; x++)
							{
								const uint32_t idx = y * bw + x;
								const float s = sens0[up.m_part[idx]];
								tmp[y][x] = ideal_w0[idx];
								tmp_w[y][x] = (s > EPS_SMALL) ? s : w_reg;
							}
						}
					}
					else
					{
						for (uint32_t x = 0; x < bw; x++)
						{
							float col_t[MAX_BLOCK_DIM], col_w[MAX_BLOCK_DIM], out_u[MAX_BLOCK_DIM], out_d[MAX_BLOCK_DIM];
							for (uint32_t y = 0; y < bh; y++)
							{
								const uint32_t idx = y * bw + x;
								const float s = sens0[up.m_part[idx]];
								col_t[y] = ideal_w0[idx];
								col_w[y] = (s > EPS_SMALL) ? s : w_reg;
							}
							solve_1d_wls_tridiag(bh, gh, col_t, col_w, out_u, out_d);
							for (uint32_t gy = 0; gy < gh; gy++)
							{
								tmp[gy][x] = clampf(out_u[gy], 0.0f, 64.0f);
								tmp_w[gy][x] = maximum(out_d[gy], w_reg);
							}
						}
					}
					if (gw == bw)
					{
						for (uint32_t gy = 0; gy < gh; gy++)
							for (uint32_t gx = 0; gx < gw; gx++)
								grid_w0[gy * gw + gx] = tmp[gy][gx];
					}
					else
					{
						for (uint32_t gy = 0; gy < gh; gy++)
						{
							float out_u[MAX_BLOCK_DIM];
							solve_1d_wls_tridiag(bw, gw, tmp[gy], tmp_w[gy], out_u, nullptr);
							for (uint32_t gx = 0; gx < gw; gx++)
								grid_w0[gy * gw + gx] = clampf(out_u[gx], 0.0f, 64.0f);
						}
					}
					did_wls0 = true;
				}
			}
		}

		if (!did_wls0)
			pseudoinverse_downsample_1ch(ctx.m_bw, ctx.m_bh, cfg.m_gw, cfg.m_gh, ideal_w0, grid_w0);
		if (dp)
			pseudoinverse_downsample_1ch(ctx.m_bw, ctx.m_bh, cfg.m_gw, cfg.m_gh, ideal_w1, grid_w1);

		const uint32_t num_grid = (uint32_t)cfg.m_gw * (uint32_t)cfg.m_gh;
		const auto& wtab = astc_helpers::g_dequant_tables.get_weight_tab(cfg.m_w_ise);
		if (!dp)
		{
			for (uint32_t g = 0; g < num_grid; g++)
				out_blk.m_weights[g] = wtab.m_val_to_ise[round_clamp_i(grid_w0[g], 0, 64)];
		}
		else
		{
			for (uint32_t g = 0; g < num_grid; g++)
			{
				out_blk.m_weights[g * 2u] = wtab.m_val_to_ise[round_clamp_i(grid_w0[g], 0, 64)];
				out_blk.m_weights[g * 2u + 1u] = wtab.m_val_to_ise[round_clamp_i(grid_w1[g], 0, 64)];
			}
		}

		full_astc_block_decoder dec;
		dec.init(out_blk, *ctx.m_pBs, ctx.m_is_srgb, &up, ctx.m_pSimd, ctx.src_u8());
		out_wsse = dec.eval_block_wsse(ctx.m_pSrc_pixels, ctx.m_cw);

		// Fast sensitivity-weighted QCD on upsampled multi-subset grids so uneven-span/flat-subset borders snap cleanly
		// BEFORE ranking into mp_top_pool!
		if (is_upsampling && (ctx.m_pParams->m_effort >= 3))
		{
			const uint32_t fast_qcd_sweeps = (ctx.m_pParams->m_effort >= 6) ? 2u : 1u;
			refine_weights_qcd(out_blk, dec, ctx.m_pSrc_pixels, ctx.m_cw, fast_qcd_sweeps, out_wsse, ideal_w0, ideal_w1);
		}

		// Fast LS endpoint refit + weight update: 2 fast passes for full-res grids (4x4/5x4), 1 pass for upsampled grids
		const uint32_t init_passes = (!is_upsampling && (ctx.m_pParams->m_effort >= 3)) ? 2u : 1u;
		refine_block_fullres(ctx, out_blk, &up, init_passes, false, false, out_wsse);
		return true;
	}

	// Fast single-channel 2D DCT Parseval downsample unit-energy table:
	// out_ds_unit[gh - 2][gw - 2] = sum_{dropped (u,v)} DCT(field)(v, u)^2 * scale.
	// Uses pure non-negative float 2D suffix sums (zero subtraction, zero cancellation).
	static void compute_scalar_field_dct_unit(
		uint32_t bw, uint32_t bh, float scale,
		const float field[MAX_BLOCK_PIXELS],
		float out_ds_unit[11][11])
	{
		if ((bw < 4u) || (bw > MAX_BLOCK_DIM) || (bh < 4u) || (bh > MAX_BLOCK_DIM))
		{
			memset(out_ds_unit, 0, sizeof(float) * 11u * 11u);
			return;
		}
		const auto& cx = s_dct_cos[bw];
		const auto& cy = s_dct_cos[bh];

		float tmp[MAX_BLOCK_DIM][MAX_BLOCK_DIM];
		for (uint32_t y = 0; y < bh; y++)
		{
			const float* pRow = field + y * bw;
			for (uint32_t u = 0; u < bw; u++)
			{
				float s = 0.0f;
				const float* pCos = cx[u];
				for (uint32_t x = 0; x < bw; x++)
					s += pCos[x] * pRow[x];
				tmp[y][u] = s;
			}
		}

		// row_suf[v][u] = sum_{x=u}^{bw-1} DCT(v, x)^2 (excluding DC (0,0)), with row_suf[v][bw] = 0.0f
		float row_suf[MAX_BLOCK_DIM][MAX_BLOCK_DIM + 1];
		for (uint32_t v = 0; v < bh; v++)
		{
			const float* pCos = cy[v];
			float e_row[MAX_BLOCK_DIM];
			for (uint32_t u = 0; u < bw; u++)
			{
				float s = 0.0f;
				for (uint32_t y = 0; y < bh; y++)
					s += pCos[y] * tmp[y][u];
				e_row[u] = ((v == 0u) && (u == 0u)) ? 0.0f : (s * s);
			}
			float suf = 0.0f;
			row_suf[v][bw] = 0.0f;
			for (int u = (int)bw - 1; u >= 0; u--)
			{
				suf += e_row[u];
				row_suf[v][u] = suf;
			}
		}

		// col_suf_all[gh] = sum_{v=gh}^{bh-1} row_suf[v][0]
		float col_suf_all[MAX_BLOCK_DIM + 1];
		col_suf_all[bh] = 0.0f;
		for (int v = (int)bh - 1; v >= 0; v--)
			col_suf_all[v] = col_suf_all[v + 1] + row_suf[v][0];

		// top_right_suf[gw] tracks sum_{v=0}^{gh-1} row_suf[v][gw] incrementally as gh advances 2..bh
		float top_right_suf[MAX_BLOCK_DIM + 1];
		for (uint32_t gw = 2u; gw <= bw; gw++)
			top_right_suf[gw] = row_suf[0][gw] + row_suf[1][gw];

		for (uint32_t gh = 2u; gh <= bh; gh++)
		{
			if (gh > 2u)
			{
				for (uint32_t gw = 2u; gw <= bw; gw++)
					top_right_suf[gw] += row_suf[gh - 1u][gw];
			}
			const float bot_e = col_suf_all[gh];
			for (uint32_t gw = 2u; gw <= bw; gw++)
				out_ds_unit[gh - 2u][gw - 2u] = (bot_e + top_right_suf[gw]) * scale;
		}
	}

	// Smoothly relax inactive (don't-care) texels from active neighbors so flat/solid subsets
	// never inject artificial seam steps into the 2D DCT.
	static void relax_inactive_scalar_field(
		uint32_t bw, uint32_t bh,
		const uint8_t active[MAX_BLOCK_PIXELS],
		uint32_t active_cnt,
		float field[MAX_BLOCK_PIXELS])
	{
		const uint32_t n = bw * bh;
		if ((active_cnt == 0) || (active_cnt >= n))
			return;
		float sum = 0.0f;
		for (uint32_t i = 0; i < n; i++)
			if (active[i])
				sum += field[i];
		const float mean_v = sum / (float)active_cnt;
		for (uint32_t i = 0; i < n; i++)
			if (!active[i])
				field[i] = mean_v;

		float next_f[MAX_BLOCK_PIXELS];
		for (uint32_t iter = 0; iter < 3; iter++)
		{
			memcpy(next_f, field, sizeof(float) * n);
			for (uint32_t y = 0; y < bh; y++)
			{
				const uint32_t row = y * bw;
				for (uint32_t x = 0; x < bw; x++)
				{
					const uint32_t i = row + x;
					if (active[i]) continue;
					float s = 0.0f;
					uint32_t c = 0;
					if (x > 0) { s += field[i - 1]; c++; }
					if (x + 1 < bw) { s += field[i + 1]; c++; }
					if (y > 0) { s += field[i - bw]; c++; }
					if (y + 1 < bh) { s += field[i + bw]; c++; }
					if (c > 0)
						next_f[i] = s / (float)c;
				}
			}
			memcpy(field, next_f, sizeof(float) * n);
		}
	}

	// Partition-aware weight-field metrics for multi-subset config shortlisting:
	// 1. Projects each subset onto its best cached color line (including 3/4-subset alpha CEM 8/10/4) -> t(x,y) in [0,1].
	// 2. Aligns per-subset endpoint orientation (t vs 1-t) ONLY for subsets where ASTC can legally flip endpoints
	//    (luma/LA direct or near-isoluminant RGB), weighted by bordering subset span, and outputs out_flip[p].
	// 3. Measures exact span-weighted low-level weight quantization error (w_ise = 0,1,2 -> 2,3,4 levels).
	// 4. Relaxes flat/negligible-span don't-care subsets and computes EXACT span-weighted separable ASTC bilinear
	//    downsampling WSSE via s_pinv1d -> clamp[0,1] -> s_up1d_*.
	static ASTCG_NOINLINE void compute_mp_weight_field_metrics(
		const block_context& ctx,
		const unique_partition& up,
		uint32_t num_parts,
		const subset_cem_metrics sm[MAX_PARTITIONS],
		float out_ds_unit[11][11],
		float out_w_qerr_unit[4],
		bool out_flip[MAX_PARTITIONS],
		bool out_flip_h[MAX_PARTITIONS],
		bool out_flip_v[MAX_PARTITIONS],
		uint32_t max_wbits)
	{
		out_w_qerr_unit[0] = out_w_qerr_unit[1] = out_w_qerr_unit[2] = out_w_qerr_unit[3] = 0.0f;
		for (uint32_t p = 0; p < MAX_PARTITIONS; p++)
		{
			out_flip[p] = false;
			out_flip_h[p] = false;
			out_flip_v[p] = false;
		}

		const uint32_t bw = ctx.m_bw, bh = ctx.m_bh, n = ctx.m_num_pixels;
		const block_size_tables& bs = *ctx.m_pBs;
		float t_field[MAX_BLOCK_PIXELS];
		uint8_t active[MAX_BLOCK_PIXELS];
		float span_wsq[MAX_PARTITIONS] = { 0, 0, 0, 0 };
		bool part_active[MAX_PARTITIONS] = { false, false, false, false };
		bool part_flippable[MAX_PARTITIONS] = { false, false, false, false };

		uint32_t active_cnt = 0;
		float base_span_avg = 0.0f;
		const float inv_n = 1.0f / (float)n;

		for (uint32_t p = 0; p < num_parts; p++)
		{
			const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
			const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];

			float lo[4], hi[4];
			uint32_t cmask = 0x7u;
			bool is_bs = false;
			if (ctx.m_has_alpha && (sm[p].m_cem12_slam < 1e28f))
			{
				memcpy(lo, sm[p].m_c12_lo, sizeof(lo));
				memcpy(hi, sm[p].m_c12_hi, sizeof(hi));
				cmask = 0xFu;
			}
			else if (ctx.m_has_alpha && (sm[p].m_cem8_slam < 1e28f))
			{
				// 3- and 4-subset alpha blocks do not compute CEM 12; pick best of computed CEM 8 (RGB), CEM 10 (RGB BS+2A), or CEM 4 (LA)!
				if (sm[p].m_is_opaque || ((sm[p].m_cem8_slam <= sm[p].m_cem10_slam) && (sm[p].m_cem8_slam <= sm[p].m_cem4_slam)))
				{
					memcpy(lo, sm[p].m_c8_lo, sizeof(lo));
					memcpy(hi, sm[p].m_c8_hi, sizeof(hi));
					cmask = 0x7u;
				}
				else if (sm[p].m_cem10_slam <= sm[p].m_cem4_slam)
				{
					memcpy(lo, sm[p].m_c10_lo, sizeof(lo));
					memcpy(hi, sm[p].m_c10_hi, sizeof(hi));
					cmask = 0xFu;
					is_bs = true;
				}
				else
				{
					memcpy(lo, sm[p].m_c4_lo, sizeof(lo));
					memcpy(hi, sm[p].m_c4_hi, sizeof(hi));
					cmask = 0xFu;
				}
			}
			else if ((!ctx.m_has_alpha) && (sm[p].m_cem8_slam < 1e28f))
			{
				memcpy(lo, sm[p].m_c8_lo, sizeof(lo));
				memcpy(hi, sm[p].m_c8_hi, sizeof(hi));
				cmask = 0x7u;
			}
			else if (ctx.m_has_alpha)
			{
				memcpy(lo, sm[p].m_c4_lo, sizeof(lo));
				memcpy(hi, sm[p].m_c4_hi, sizeof(hi));
				cmask = 0xFu;
			}
			else
			{
				lo[0] = lo[1] = lo[2] = sm[p].m_lum_lo; lo[3] = 255.0f;
				hi[0] = hi[1] = hi[2] = sm[p].m_lum_hi; hi[3] = 255.0f;
				cmask = 0x7u;
			}

			float dir[4] = { 0, 0, 0, 0 };
			float dlen2 = 0.0f;
			for (uint32_t c = 0; c < 4; c++)
			{
				if (cmask & (1u << c))
				{
					dir[c] = hi[c] - lo[c];
					dlen2 += ctx.m_cw_f[c] * dir[c] * dir[c];
				}
			}
			span_wsq[p] = dlen2;
			const float pfrac = (float)cnt * inv_n;
			base_span_avg += pfrac * dlen2;

			// ASTC only allows arbitrary (lo, hi) swap without triggering blue contraction on luma/LA direct
			// (when packable) or genuinely isoluminant RGB / alpha-dominant solid-RGB!
			const uint32_t lum_dir_cem = ctx.m_has_alpha ? astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT : astc_helpers::CEM_LDR_LUM_DIRECT;
			const bool lum_dir_packable = ((ctx.m_allowed_cem_mask & (1u << lum_dir_cem)) != 0) &&
				(ctx.m_is_luma_only || (ctx.m_ecfg.m_try_mixed_cems && ctx.m_allow_mixed_cems));
			part_flippable[p] = (!is_bs) && ((sm[p].m_is_luma && lum_dir_packable) || is_rgb_isoluminant_flippable(lo, hi, cmask == 0xFu));

			if (dlen2 > 1.0f)
			{
				part_active[p] = true;
				const float inv_d = 1.0f / dlen2;
				for (uint32_t k = 0; k < cnt; k++)
				{
					const uint32_t ti = pIdx[k];
					float dot = 0.0f;
					for (uint32_t c = 0; c < 4; c++)
						if (cmask & (1u << c))
							dot += ctx.m_cw_f[c] * (ctx.m_ch[c][ti] - lo[c]) * dir[c];
					t_field[ti] = clampf(dot * inv_d, 0.0f, 1.0f);
					active[ti] = 1;
					active_cnt++;
				}
			}
			else
			{
				for (uint32_t k = 0; k < cnt; k++)
				{
					const uint32_t ti = pIdx[k];
					t_field[ti] = 0.5f;
					active[ti] = 0;
				}
			}
		}

		// Measure exact low-level weight quantization error (w_ise = 0,1,2 -> invariant to t vs 1-t orientation!)
		{
			float e2_sum = 0.0f, e3_sum = 0.0f, e4_sum = 0.0f, e5_sum = 0.0f;
			for (uint32_t p = 0; p < num_parts; p++)
			{
				if (!part_active[p])
					continue;
				const float sp = span_wsq[p];
				const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
				const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
				float pe2 = 0.0f, pe3 = 0.0f, pe4 = 0.0f, pe5 = 0.0f;
				for (uint32_t k = 0; k < cnt; k++)
				{
					const uint32_t ti = pIdx[k];
					const float t = t_field[ti];
					const float d2 = t - ((t >= 0.5f) ? 1.0f : 0.0f);
					const float q3 = (float)(int)(t * 2.0f + 0.5f) * 0.5f;
					const float d3 = t - q3;
					const float q4 = (float)(int)(t * 3.0f + 0.5f) * (1.0f / 3.0f);
					const float d4 = t - q4;
					const float q5 = (float)(int)(t * 4.0f + 0.5f) * 0.25f;
					const float d5 = t - q5;
					pe2 += d2 * d2;
					pe3 += d3 * d3;
					pe4 += d4 * d4;
					pe5 += d5 * d5;
				}
				e2_sum += sp * pe2;
				e3_sum += sp * pe3;
				e4_sum += sp * pe4;
				e5_sum += sp * pe5;
			}
			if (base_span_avg > EPS_SMALL)
			{
				const float inv_s = 1.0f / base_span_avg;
				out_w_qerr_unit[0] = e2_sum * inv_s;
				out_w_qerr_unit[1] = e3_sum * inv_s;
				out_w_qerr_unit[2] = e4_sum * inv_s;
				out_w_qerr_unit[3] = e5_sum * inv_s;
			}
		}

		if ((active_cnt == 0) || (base_span_avg <= EPS_SMALL))
		{
			memset(out_ds_unit, 0, sizeof(float) * 11 * 11);
			return;
		}

		// Realizable cross-seam sign alignment: non-flippable RGB subsets are fixed anchors; flippable subsets
		// (luma/LA direct or genuinely isoluminant RGB) align across seams weighted by neighbor span_wsq.
		// Compute 2D combined (out_flip) plus axis-only alignments (out_flip_h for KxH horizontal-decimated grids,
		// out_flip_v for WxK vertical-decimated grids) so an undecimated axis never flips a decimated seam into a cliff.
		bool any_flippable = false;
		bool flip_h_diff = false, flip_v_diff = false;
		float t_aligned_h[MAX_BLOCK_PIXELS], t_aligned_v[MAX_BLOCK_PIXELS];
		for (uint32_t p = 0; p < num_parts; p++)
			if (part_active[p] && part_flippable[p]) { any_flippable = true; break; }

		if (any_flippable)
		{
			float t_unflipped[MAX_BLOCK_PIXELS];
			memcpy(t_unflipped, t_field, sizeof(float) * n);

			auto run_seam_align = [&](uint32_t axis_mask, float tf[MAX_BLOCK_PIXELS], bool flips[MAX_PARTITIONS])
			{
				bool aligned[MAX_PARTITIONS] = { false, false, false, false };
				float best_anchor_score = -1.0f;
				uint32_t anchor = 0;
				bool any_anchor = false;
				for (uint32_t p = 0; p < num_parts; p++)
				{
					if (!part_active[p])
						continue;
					const float p_score = span_wsq[p];
					if (p_score > best_anchor_score)
					{
						best_anchor_score = p_score;
						anchor = p;
					}
					if (!part_flippable[p])
					{
						aligned[p] = true;
						any_anchor = true;
					}
				}
				if (!any_anchor)
					aligned[anchor] = true;

				for (uint32_t pass = 0; pass < num_parts; pass++)
				{
					bool any_new = false;
					for (uint32_t p = 0; p < num_parts; p++)
					{
						if ((!part_active[p]) || aligned[p] || (!part_flippable[p]))
							continue;
						float same_cost = 0.0f, flip_cost = 0.0f;
						uint32_t borders = 0;
						for (uint32_t y = 0; y < bh; y++)
						{
							const uint32_t row = y * bw;
							for (uint32_t x = 0; x < bw; x++)
							{
								const uint32_t i = row + x;
								const uint32_t pi = up.m_part[i];
								if ((axis_mask & 1u) && (x + 1 < bw))
								{
									const uint32_t j = i + 1;
									const uint32_t pj = up.m_part[j];
									if ((pi == p) && aligned[pj] && part_active[pj])
									{
										const float sw = span_wsq[pj];
										const float d_s = tf[i] - tf[j];
										const float d_f = (1.0f - tf[i]) - tf[j];
										same_cost += sw * d_s * d_s; flip_cost += sw * d_f * d_f; borders++;
									}
									else if ((pj == p) && aligned[pi] && part_active[pi])
									{
										const float sw = span_wsq[pi];
										const float d_s = tf[j] - tf[i];
										const float d_f = (1.0f - tf[j]) - tf[i];
										same_cost += sw * d_s * d_s; flip_cost += sw * d_f * d_f; borders++;
									}
								}
								if ((axis_mask & 2u) && (y + 1 < bh))
								{
									const uint32_t j = i + bw;
									const uint32_t pj = up.m_part[j];
									if ((pi == p) && aligned[pj] && part_active[pj])
									{
										const float sw = span_wsq[pj];
										const float d_s = tf[i] - tf[j];
										const float d_f = (1.0f - tf[i]) - tf[j];
										same_cost += sw * d_s * d_s; flip_cost += sw * d_f * d_f; borders++;
									}
									else if ((pj == p) && aligned[pi] && part_active[pi])
									{
										const float sw = span_wsq[pi];
										const float d_s = tf[j] - tf[i];
										const float d_f = (1.0f - tf[j]) - tf[i];
										same_cost += sw * d_s * d_s; flip_cost += sw * d_f * d_f; borders++;
									}
								}
							}
						}
						if (borders > 0)
						{
							if (flip_cost < same_cost)
							{
								flips[p] = true;
								const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
								const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
								for (uint32_t k = 0; k < cnt; k++)
									tf[pIdx[k]] = 1.0f - tf[pIdx[k]];
							}
							aligned[p] = true;
							any_new = true;
						}
					}
					if (!any_new)
						break;
				}
			};

			memcpy(t_aligned_h, t_unflipped, sizeof(float) * n);
			run_seam_align(1u, t_aligned_h, out_flip_h);
			memcpy(t_aligned_v, t_unflipped, sizeof(float) * n);
			run_seam_align(2u, t_aligned_v, out_flip_v);
			run_seam_align(3u, t_field, out_flip);
			for (uint32_t p = 0; p < num_parts; p++)
			{
				if (out_flip_h[p] != out_flip[p]) flip_h_diff = true;
				if (out_flip_v[p] != out_flip[p]) flip_v_diff = true;
			}
		}

		// Save true per-pixel target t & exact per-pixel RGB/RGBA span weight BEFORE relaxing negligible-span subsets
		float t_true[MAX_BLOCK_PIXELS];
		float px_w[MAX_BLOCK_PIXELS];
		memcpy(t_true, t_field, sizeof(float) * n);

		float max_px_w = 0.0f;
		for (uint32_t i = 0; i < n; i++)
		{
			const uint32_t p = up.m_part[i];
			const float pw = (active[i] != 0) ? span_wsq[p] : 0.0f;
			px_w[i] = pw;
			if (pw > max_px_w)
				max_px_w = pw;
		}

		const float min_relax_w = max_px_w * 0.01f;
		uint8_t relax_active[MAX_BLOCK_PIXELS] = {};
		uint32_t relax_active_cnt = 0;
		for (uint32_t i = 0; i < n; i++)
		{
			if ((px_w[i] > 0.0f) && (px_w[i] >= min_relax_w))
			{
				relax_active[i] = 1;
				relax_active_cnt++;
			}
			else
			{
				relax_active[i] = 0;
			}
		}

		// Relax flat / negligible-span subsets so they never pull shared grid weights away from high-span subsets!
		relax_inactive_scalar_field(bw, bh, relax_active, relax_active_cnt, t_field);

		// Pack zero-tailed row buffers [bh][16] (trailing [bw..15] strictly zeroed -> prevents 0*NaN) and dispatch SIMD sweep!
		const uint16_t* pActive_mask = ctx.m_use_centiles
			? bs.m_active_grid_mask[ctx.m_centile_prof][num_parts - 1u][ctx.m_pParams->m_effort]
			: nullptr;
		const float inv_base_span = 1.0f / base_span_avg;

		// When a decimated block (>=60 px: 10x6..12x12, RGB or RGBA) has a flat/shielded subset (>=25% inactive),
		// or a hard high-contrast 6x6+ block has >=40% inactive pixels, unweighted s_pinv1d pulls straddling
		// decimated grid nodes toward the relaxed inactive pixels, inflating ds_wsse up to 10x+. Solve exact
		// separable active-masked 1D tridiagonal WLS on those shielded partitions; normal partitions stay on fast SIMD.
		bool use_wls = false;
		if ((relax_active_cnt >= 2u) && (relax_active_cnt < n) && (max_px_w > 0.0f))
		{
			if ((n >= 60u) && (relax_active_cnt * 4u <= n * 3u))
				use_wls = true;
			else if ((n >= 36u) && (relax_active_cnt * 5u <= n * 3u) && (ctx.m_pParams->m_effort >= 5u) && ctx.m_has_best)
			{
				const float sp_span = maximum(maximum(ctx.m_chan_max[0] - ctx.m_chan_min[0], ctx.m_chan_max[1] - ctx.m_chan_min[1]),
					maximum(ctx.m_chan_max[2] - ctx.m_chan_min[2], ctx.m_has_alpha ? (ctx.m_chan_max[3] - ctx.m_chan_min[3]) : 0.0f));
				const double cw_s = (double)(ctx.m_cw[0] + ctx.m_cw[1] + ctx.m_cw[2] + (ctx.m_has_alpha ? ctx.m_cw[3] : 0u));
				const double cur_w = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse;
				if ((sp_span >= 120.0f) && ((cur_w >= 16.0 * (double)n * cw_s) || ((relax_active_cnt * 4u <= n) && (cur_w >= 3.0 * (double)n * cw_s))))
					use_wls = true;
			}
			else if ((!ctx.m_has_alpha) && want_const_shield_search(ctx) && (relax_active_cnt * 4u >= n))
				use_wls = true;
		}
		else if ((relax_active_cnt == n) && (n >= 60u) && (n <= 64u) && (num_parts >= 3u) && (ctx.m_pParams->m_effort >= 6u) && ctx.m_has_best && (max_px_w > 0.0f))
		{
			// Strongly heterogeneous subset spans on 10x6/8x8 p3/p4 (e.g. a low-span row/subset <=12% of max subset span
			// on high-MSE blocks): unweighted s_pinv1d lets the low-span subset distort anisotropic grid ds by 5-6x!
			float min_act_span = max_px_w;
			for (uint32_t p = 0; p < num_parts; p++)
				if ((span_wsq[p] > 0.0f) && (span_wsq[p] < min_act_span)) min_act_span = span_wsq[p];
			if (min_act_span <= 0.12f * max_px_w)
			{
				const double cw_s = (double)(ctx.m_cw[0] + ctx.m_cw[1] + ctx.m_cw[2] + (ctx.m_has_alpha ? ctx.m_cw[3] : 0u));
				const double cur_w = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse;
				if (cur_w >= 100.0 * (double)n * cw_s)
					use_wls = true;
			}
		}
		if (use_wls)
		{
			const uint16_t* valid_mask = bs.m_valid_grid_mask;
			bool gw_needed[11] = {};
			for (uint32_t gh = 2u; gh <= bh; gh++)
			{
				const uint16_t comb = valid_mask[gh - 2u] & (pActive_mask ? pActive_mask[gh - 2u] : 0xFFFFu);
				for (uint32_t gw = 2u; gw <= bw; gw++)
				{
					if (((gw == bw) && (gh == bh)) || (gw * gh > max_wbits))
						continue;
					if (comb & (1u << (gw - 2u)))
						gw_needed[gw - 2u] = true;
				}
			}

			const float w_reg = maximum(max_px_w * 1e-5f, 1e-6f);
			float t_eff[MAX_BLOCK_DIM][MAX_BLOCK_DIM];
			float w_eff[MAX_BLOCK_DIM][MAX_BLOCK_DIM];
			for (uint32_t y = 0; y < bh; y++)
			{
				const uint32_t rofs = y * bw;
				for (uint32_t x = 0; x < bw; x++)
				{
					const uint32_t idx = rofs + x;
					if (relax_active[idx])
					{
						t_eff[y][x] = t_true[idx];
						w_eff[y][x] = px_w[idx];
					}
					else
					{
						t_eff[y][x] = t_field[idx];
						w_eff[y][x] = w_reg;
					}
				}
			}

			float hx_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM];
			float hw_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM];
			float gt_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM];
			float v_row[MAX_BLOCK_DIM];
			float col_t[MAX_BLOCK_DIM], col_w[MAX_BLOCK_DIM], col_u[MAX_BLOCK_DIM];

			for (uint32_t gw = 2u; gw <= bw; gw++)
			{
				if (!gw_needed[gw - 2u])
				{
					for (uint32_t gh = 2u; gh <= bh; gh++)
						out_ds_unit[gh - 2u][gw - 2u] = 0.0f;
					continue;
				}
				if (gw == bw)
				{
					for (uint32_t y = 0; y < bh; y++)
					{
						memcpy(hx_row[y], t_eff[y], sizeof(float) * bw);
						memcpy(hw_row[y], w_eff[y], sizeof(float) * bw);
					}
				}
				else
				{
					for (uint32_t y = 0; y < bh; y++)
						solve_1d_wls_tridiag(bw, gw, t_eff[y], w_eff[y], hx_row[y], hw_row[y], gw == 2u, 0.0f, 1.0f);
				}

				const uint8_t* pXg0 = s_up1d_g0[bw][gw], *pXg1 = s_up1d_g1[bw][gw];
				const float* pXw0 = s_up1d_w0[bw][gw], *pXw1 = s_up1d_w1[bw][gw];

				for (uint32_t gh = 2u; gh <= bh; gh++)
				{
					if (((gw == bw) && (gh == bh)) || (gw * gh > max_wbits) ||
						!(valid_mask[gh - 2u] & (1u << (gw - 2u))) ||
						(pActive_mask && !(pActive_mask[gh - 2u] & (1u << (gw - 2u)))))
					{
						out_ds_unit[gh - 2u][gw - 2u] = 0.0f;
						continue;
					}

					if (gh == bh)
					{
						for (uint32_t gy = 0; gy < gh; gy++)
							for (uint32_t gx = 0; gx < gw; gx++)
								gt_row[gy][gx] = clampf(hx_row[gy][gx], 0.0f, 1.0f);
					}
					else
					{
						for (uint32_t gx = 0; gx < gw; gx++)
						{
							for (uint32_t y = 0; y < bh; y++)
							{
								col_t[y] = hx_row[y][gx];
								col_w[y] = hw_row[y][gx];
							}
							solve_1d_wls_tridiag(bh, gh, col_t, col_w, col_u, nullptr, gh == 2u, 0.0f, 1.0f);
							for (uint32_t gy = 0; gy < gh; gy++)
								gt_row[gy][gx] = clampf(col_u[gy], 0.0f, 1.0f);
						}
					}

					const uint8_t* pYg0 = s_up1d_g0[bh][gh], *pYg1 = s_up1d_g1[bh][gh];
					const float* pYw0 = s_up1d_w0[bh][gh], *pYw1 = s_up1d_w1[bh][gh];
					float err_sum = 0.0f;
					for (uint32_t y = 0; y < bh; y++)
					{
						const float* pR0 = gt_row[pYg0[y]];
						const float* pR1 = gt_row[pYg1[y]];
						const float wy0 = pYw0[y], wy1 = pYw1[y];
						for (uint32_t gx = 0; gx < gw; gx++)
							v_row[gx] = wy0 * pR0[gx] + wy1 * pR1[gx];
						const uint32_t rofs = y * bw;
						for (uint32_t x = 0; x < bw; x++)
						{
							const float pred = pXw0[x] * v_row[pXg0[x]] + pXw1[x] * v_row[pXg1[x]];
							const float diff = t_true[rofs + x] - pred;
							err_sum += px_w[rofs + x] * (diff * diff);
						}
					}
					out_ds_unit[gh - 2u][gw - 2u] = err_sum * inv_base_span;
				}
			}
		}
		else
		{
			float t_field_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
			float t_true_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
			float px_w_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
			for (uint32_t y = 0; y < bh; y++)
			{
				const uint32_t rofs = y * bw;
				memcpy(t_field_row[y], t_field + rofs, sizeof(float) * bw);
				memcpy(t_true_row[y], t_true + rofs, sizeof(float) * bw);
				memcpy(px_w_row[y], px_w + rofs, sizeof(float) * bw);
				for (uint32_t x = bw; x < MAX_BLOCK_DIM_PAD; x++)
				{
					t_field_row[y][x] = 0.0f;
					t_true_row[y][x] = 0.0f;
					px_w_row[y][x] = 0.0f;
				}
			}

			const simd::dispatch_table* pSimd = ctx.m_pSimd ? ctx.m_pSimd : &simd::s_dispatch_scalar;
			pSimd->m_mp_weight_field_sweep(
				bw, bh, max_wbits, inv_base_span, pActive_mask, bs.m_valid_grid_mask,
				t_field_row, t_true_row, px_w_row,
				s_pinv1d, s_up1d_g0, s_up1d_g1, s_up1d_w0, s_up1d_w1,
				s_up1d_shuf4_g0, s_up1d_shuf4_g1, s_up1d_perm8_g0, s_up1d_perm8_g1,
				out_ds_unit);
		}

		// When axis-only seam alignment differs from 2D alignment on a flippable partition, update the
		// corresponding 1D-decimated grid entries (WxK uses out_flip_v, KxH uses out_flip_h) so shortlist
		// ranking matches the exact orientation used during encoding.
		if (flip_v_diff || flip_h_diff)
		{
			const uint16_t* valid_mask = bs.m_valid_grid_mask;
			const float w_reg = maximum(max_px_w * 1e-5f, 1e-6f);
			const bool use_wls_1d = use_wls;
			if (flip_v_diff)
			{
				float tv_rel[MAX_BLOCK_PIXELS];
				memcpy(tv_rel, t_aligned_v, sizeof(float) * n);
				relax_inactive_scalar_field(bw, bh, relax_active, relax_active_cnt, tv_rel);
				float col_t[MAX_BLOCK_DIM], col_w[MAX_BLOCK_DIM], col_u[MAX_BLOCK_DIM];
				for (uint32_t gh = 2u; gh < bh; gh++)
				{
					if ((bw * gh > max_wbits) || !(valid_mask[gh - 2u] & (1u << (bw - 2u))) ||
						(pActive_mask && !(pActive_mask[gh - 2u] & (1u << (bw - 2u)))))
						continue;
					const uint8_t* pYg0 = s_up1d_g0[bh][gh], *pYg1 = s_up1d_g1[bh][gh];
					const float* pYw0 = s_up1d_w0[bh][gh], *pYw1 = s_up1d_w1[bh][gh];
					float err_sum = 0.0f;
					for (uint32_t x = 0; x < bw; x++)
					{
						if (use_wls_1d)
						{
							for (uint32_t y = 0; y < bh; y++)
							{
								const uint32_t idx = y * bw + x;
								col_t[y] = relax_active[idx] ? t_aligned_v[idx] : tv_rel[idx];
								col_w[y] = relax_active[idx] ? px_w[idx] : w_reg;
							}
							solve_1d_wls_tridiag(bh, gh, col_t, col_w, col_u, nullptr, gh == 2u, 0.0f, 1.0f);
							for (uint32_t gy = 0; gy < gh; gy++) col_u[gy] = clampf(col_u[gy], 0.0f, 1.0f);
						}
						else
						{
							for (uint32_t gy = 0; gy < gh; gy++)
							{
								const float* pPinv = s_pinv1d[bh][gh][gy];
								float acc = 0.0f;
								for (uint32_t y = 0; y < bh; y++) acc += pPinv[y] * tv_rel[y * bw + x];
								col_u[gy] = clampf(acc, 0.0f, 1.0f);
							}
						}
						for (uint32_t y = 0; y < bh; y++)
						{
							const uint32_t idx = y * bw + x;
							const float pred = pYw0[y] * col_u[pYg0[y]] + pYw1[y] * col_u[pYg1[y]];
							const float diff = t_aligned_v[idx] - pred;
							err_sum += px_w[idx] * (diff * diff);
						}
					}
					out_ds_unit[gh - 2u][bw - 2u] = err_sum * inv_base_span;
				}
			}
			if (flip_h_diff)
			{
				float th_rel[MAX_BLOCK_PIXELS];
				memcpy(th_rel, t_aligned_h, sizeof(float) * n);
				relax_inactive_scalar_field(bw, bh, relax_active, relax_active_cnt, th_rel);
				float row_t[MAX_BLOCK_DIM], row_w[MAX_BLOCK_DIM], row_u[MAX_BLOCK_DIM];
				for (uint32_t gw = 2u; gw < bw; gw++)
				{
					if ((gw * bh > max_wbits) || !(valid_mask[bh - 2u] & (1u << (gw - 2u))) ||
						(pActive_mask && !(pActive_mask[bh - 2u] & (1u << (gw - 2u)))))
						continue;
					const uint8_t* pXg0 = s_up1d_g0[bw][gw], *pXg1 = s_up1d_g1[bw][gw];
					const float* pXw0 = s_up1d_w0[bw][gw], *pXw1 = s_up1d_w1[bw][gw];
					float err_sum = 0.0f;
					for (uint32_t y = 0; y < bh; y++)
					{
						const uint32_t rofs = y * bw;
						if (use_wls_1d)
						{
							for (uint32_t x = 0; x < bw; x++)
							{
								const uint32_t idx = rofs + x;
								row_t[x] = relax_active[idx] ? t_aligned_h[idx] : th_rel[idx];
								row_w[x] = relax_active[idx] ? px_w[idx] : w_reg;
							}
							solve_1d_wls_tridiag(bw, gw, row_t, row_w, row_u, nullptr, gw == 2u, 0.0f, 1.0f);
							for (uint32_t gx = 0; gx < gw; gx++) row_u[gx] = clampf(row_u[gx], 0.0f, 1.0f);
						}
						else
						{
							for (uint32_t gx = 0; gx < gw; gx++)
							{
								const float* pPinv = s_pinv1d[bw][gw][gx];
								float acc = 0.0f;
								for (uint32_t x = 0; x < bw; x++) acc += pPinv[x] * th_rel[rofs + x];
								row_u[gx] = clampf(acc, 0.0f, 1.0f);
							}
						}
						for (uint32_t x = 0; x < bw; x++)
						{
							const uint32_t idx = rofs + x;
							const float pred = pXw0[x] * row_u[pXg0[x]] + pXw1[x] * row_u[pXg1[x]];
							const float diff = t_aligned_h[idx] - pred;
							err_sum += px_w[idx] * (diff * diff);
						}
					}
					out_ds_unit[bh - 2u][gw - 2u] = err_sum * inv_base_span;
				}
			}
		}
	}

	// Build and fast-evaluate top uniform & mixed-CEM configs for a given partition (2, 3, or 4 subsets)
	static ASTCG_NOINLINE void encode_partition_candidates(
		block_context& ctx,
		uint32_t num_parts,
		const unique_partition& up,
		uint32_t max_configs,
		bool allow_dp,
		mp_top_pool& pool)
	{
		if (ctx.m_allowed_cem_mask == 0)
			return;

		const block_size_tables& bs = *ctx.m_pBs;
		const bool want_dp = allow_dp && ctx.m_enable_dual_plane && ctx.m_allow_mp_dual_plane && (num_parts <= 3);

		subset_cem_metrics sm[MAX_PARTITIONS];
		compute_subset_cem_metrics(ctx, up, num_parts, want_dp, sm);

		struct cem_tuple
		{
			uint8_t m_cems[MAX_PARTITIONS];
			uint8_t m_total_vals;
			uint8_t m_is_mixed;
			uint8_t m_has_alpha;
			uint8_t m_has_base_scale;
			uint8_t m_all_direct; // true if every subset is CEM 8, 9, 12, or 13 (valid for direct DP slam!)
			float m_slam_wsse;
			float m_airtight_slam; // Exact global-min continuous slam lower bound for E3 branch-and-bound
			float m_span_wsq;
		};
		cem_tuple tuples[16];
		uint32_t num_tuples = 0;

		auto add_tuple = [&](const uint8_t cems[MAX_PARTITIONS], float slam, float weighted_span_avg)
		{
			for (uint32_t p = 0; p < num_parts; p++)
				if (!(ctx.m_allowed_cem_mask & (1u << cems[p])))
					return;
			bool mixed = false;
			uint32_t total_vals = 0;
			if (!are_cems_packable_together(num_parts, cems, mixed, total_vals))
				return;
			if (mixed && (!ctx.m_ecfg.m_try_mixed_cems || !ctx.m_allow_mixed_cems))
				return;

			for (uint32_t i = 0; i < num_tuples; i++)
			{
				if (memcmp(tuples[i].m_cems, cems, num_parts) == 0)
					return;
			}
			if (num_tuples >= 16)
				return;

			cem_tuple& t = tuples[num_tuples++];
			memset(&t, 0, sizeof(t));
			memcpy(t.m_cems, cems, num_parts);
			t.m_total_vals = (uint8_t)total_vals;
			t.m_is_mixed = mixed ? 1u : 0u;
			bool any_a = false, any_bs = false, all_dir = true;
			float airtight_slam = 0.0f;
			for (uint32_t p = 0; p < num_parts; p++)
			{
				const uint32_t c = cems[p];
				if (cem_has_alpha(c)) any_a = true;
				if (cem_is_base_scale(c)) any_bs = true;
				if ((c != astc_helpers::CEM_LDR_RGB_DIRECT) && (c != astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET) &&
					(c != astc_helpers::CEM_LDR_RGBA_DIRECT) && (c != astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET))
					all_dir = false;
				switch (c)
				{
				case astc_helpers::CEM_LDR_LUM_DIRECT:
				case astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS:
					airtight_slam += sm[p].m_class_slam[0]; break;
				case astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT:
				case astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS:
					airtight_slam += sm[p].m_cem4_slam; break;
				case astc_helpers::CEM_LDR_RGB_BASE_SCALE:
					airtight_slam += sm[p].m_cem6_slam; break;
				case astc_helpers::CEM_LDR_RGB_DIRECT:
				case astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET:
					airtight_slam += sm[p].m_cem8_slam; break;
				case astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A:
					// Both RGB-BS-through-origin slam and 4D RGBA direct slam (when computed) are airtight global lower bounds!
					airtight_slam += (sm[p].m_cem12_slam < 1e28f)
						? maximum(sm[p].m_cem12_slam, sm[p].m_cem6_rgb_slam)
						: sm[p].m_cem6_rgb_slam;
					break;
				case astc_helpers::CEM_LDR_RGBA_DIRECT:
				case astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET:
					airtight_slam += sm[p].m_cem12_slam; break;
				default:
					break;
				}
			}
			t.m_has_alpha = any_a ? 1u : 0u;
			t.m_has_base_scale = any_bs ? 1u : 0u;
			t.m_all_direct = all_dir ? 1u : 0u;
			t.m_slam_wsse = slam;
			t.m_airtight_slam = airtight_slam;
			t.m_span_wsq = weighted_span_avg;
		};

		const float inv_num_px = 1.0f / (float)ctx.m_num_pixels;
		auto get_pfrac = [&](uint32_t p) -> float
		{
			return (float)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]) * inv_num_px;
		};

		// Explicit uniform CEM tuples with EXACT per-CEM slam & weight-fraction average span!
		auto add_uniform = [&](uint32_t cem)
		{
			if (!(ctx.m_allowed_cem_mask & (1u << cem)))
				return;
			const uint32_t nvals = astc_helpers::get_num_cem_values(cem);
			if (num_parts * nvals > MAX_ENDPOINT_VALS)
				return;
			uint8_t cems[MAX_PARTITIONS] = { 0 };
			float slam = 0.0f, span = 0.0f;
			for (uint32_t p = 0; p < num_parts; p++)
			{
				const float pfrac = get_pfrac(p);
				cems[p] = (uint8_t)cem;
				switch (cem)
				{
				case astc_helpers::CEM_LDR_LUM_DIRECT:
				case astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS:
					slam += sm[p].m_class_slam[0]; span += pfrac * sm[p].m_class_span_wsq[0]; break;
				case astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT:
				case astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS:
					slam += sm[p].m_cem4_slam; span += pfrac * sm[p].m_cem4_span; break;
				case astc_helpers::CEM_LDR_RGB_BASE_SCALE:
					slam += sm[p].m_cem6_slam; span += pfrac * sm[p].m_cem6_span; break;
				case astc_helpers::CEM_LDR_RGB_DIRECT:
				case astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET:
					slam += sm[p].m_cem8_slam; span += pfrac * sm[p].m_cem8_span; break;
				case astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A:
					slam += sm[p].m_cem10_slam; span += pfrac * sm[p].m_cem10_span; break;
				case astc_helpers::CEM_LDR_RGBA_DIRECT:
				case astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET:
					slam += sm[p].m_cem12_slam; span += pfrac * sm[p].m_cem12_span; break;
				default:
					assert(0);
					return;
				}
			}
			if (slam >= 1e29f)
				return;
			add_tuple(cems, slam, span);
		};

		auto add_uniform_dir_or_bo = [&](uint32_t dir_cem, uint32_t bo_cem)
		{
			if (ctx.m_allowed_cem_mask & (1u << dir_cem))
				add_uniform(dir_cem);
			else if (ctx.m_allowed_cem_mask & (1u << bo_cem))
				add_uniform(bo_cem);
		};

		const uint32_t pref_lum_mask = ctx.m_has_alpha
			? ((1u << astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT) | (1u << astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS))
			: ((1u << astc_helpers::CEM_LDR_LUM_DIRECT) | (1u << astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS));
		const bool need_rgb_metrics = (!ctx.m_is_luma_only) || ((ctx.m_allowed_cem_mask & pref_lum_mask) == 0);

		if (ctx.m_is_luma_only && (!need_rgb_metrics))
		{
			if (ctx.m_has_alpha)
			{
				add_uniform_dir_or_bo(astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT, astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS);
				if (ctx.m_a_255_wsse < ctx.m_total_wvar * 0.25f)
					add_uniform_dir_or_bo(astc_helpers::CEM_LDR_LUM_DIRECT, astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS);
			}
			else
			{
				add_uniform_dir_or_bo(astc_helpers::CEM_LDR_LUM_DIRECT, astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS);
			}
		}
		else if (!ctx.m_has_alpha)
		{
			add_uniform_dir_or_bo(astc_helpers::CEM_LDR_LUM_DIRECT, astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS);
			add_uniform(astc_helpers::CEM_LDR_RGB_BASE_SCALE);
			add_uniform_dir_or_bo(astc_helpers::CEM_LDR_RGB_DIRECT, astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET);
		}
		else
		{
			add_uniform_dir_or_bo(astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT, astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS);
			add_uniform(astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A);
			add_uniform_dir_or_bo(astc_helpers::CEM_LDR_RGBA_DIRECT, astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET);
			if (ctx.m_a_255_wsse < ctx.m_total_wvar * 0.25f)
			{
				add_uniform(astc_helpers::CEM_LDR_RGB_BASE_SCALE);
				add_uniform_dir_or_bo(astc_helpers::CEM_LDR_RGB_DIRECT, astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET);
			}
		}

		// Fallback if a restrictive CEM mask excluded all preferred uniform CEMs (e.g. CEM 12/13 on opaque or CEM 8/9 on alpha)
		if (num_tuples == 0)
		{
			static const uint8_t s_all_ldr_cems[10] = {
				astc_helpers::CEM_LDR_LUM_DIRECT, astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS,
				astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT, astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS,
				astc_helpers::CEM_LDR_RGB_BASE_SCALE,
				astc_helpers::CEM_LDR_RGB_DIRECT, astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET,
				astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A,
				astc_helpers::CEM_LDR_RGBA_DIRECT, astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET
			};
			for (uint32_t i = 0; i < 10; i++)
				add_uniform(s_all_ldr_cems[i]);
		}

		// Same-class mixed CEMs (e.g., CEM 4/5 + CEM 6 in Class 1, or CEM 8/9 + CEM 10 in Class 2)
		if (ctx.m_ecfg.m_try_mixed_cems && ctx.m_allow_mixed_cems && ctx.m_has_alpha && need_rgb_metrics)
		{
			for (uint32_t cl = 1; cl <= 2; cl++)
			{
				if (num_parts * (2u + 2u * cl) > MAX_ENDPOINT_VALS)
					continue;
				uint8_t cems[MAX_PARTITIONS] = { 0 };
				float slam = 0.0f, span = 0.0f;
				bool all_valid = true;
				for (uint32_t p = 0; p < num_parts; p++)
				{
					if (!sm[p].m_class_valid[cl]) { all_valid = false; break; }
					const float pfrac = get_pfrac(p);
					cems[p] = sm[p].m_class_cem[cl];
					slam += sm[p].m_class_slam[cl];
					span += pfrac * sm[p].m_class_span_wsq[cl];
				}
				if (all_valid)
					add_tuple(cems, slam, span);
			}
		}

		// Adjacent-class mixed CEM tuples ({0,1}, {1,2}, {2,3}; for luma-only blocks with luma CEMs only {0,1} = CEM 0/1 + CEM 4/5!)
		if (ctx.m_ecfg.m_try_mixed_cems && ctx.m_allow_mixed_cems)
		{
			const uint32_t max_base_cl = (!need_rgb_metrics) ? 0u : ((ctx.m_has_alpha && (num_parts <= 2)) ? 2u : 1u);
			for (uint32_t base_cl = 0; base_cl <= max_base_cl; base_cl++)
			{
				const uint32_t hi_cl = base_cl + 1;
				if ((hi_cl == 3) && (!ctx.m_has_alpha || (num_parts > 2)))
					continue;
				if ((!need_rgb_metrics) && (!ctx.m_has_alpha))
					continue;

				const uint32_t total_masks = (1u << num_parts) - 1u;
				float best_slam_for_vals[MAX_ENDPOINT_VALS + 1];
				uint32_t best_mask_for_vals[MAX_ENDPOINT_VALS + 1];
				for (uint32_t v = 0; v <= MAX_ENDPOINT_VALS; v++)
				{
					best_slam_for_vals[v] = 1e30f;
					best_mask_for_vals[v] = 0;
				}

				for (uint32_t mask = 1; mask < total_masks; mask++)
				{
					uint32_t vals = 0;
					float slam = 0.0f;
					bool ok = true;
					for (uint32_t p = 0; p < num_parts; p++)
					{
						const uint32_t cl = (mask & (1u << p)) ? hi_cl : base_cl;
						if (!sm[p].m_class_valid[cl]) { ok = false; break; }
						vals += 2u + 2u * cl;
						slam += sm[p].m_class_slam[cl];
					}
					if (ok && (vals <= MAX_ENDPOINT_VALS) && (slam < best_slam_for_vals[vals]))
					{
						best_slam_for_vals[vals] = slam;
						best_mask_for_vals[vals] = mask;
					}
				}

				for (uint32_t v = 2; v <= MAX_ENDPOINT_VALS; v++)
				{
					if (best_mask_for_vals[v] != 0)
					{
						const uint32_t mask = best_mask_for_vals[v];
						uint8_t cems[MAX_PARTITIONS] = { 0 };
						float slam = 0.0f, span = 0.0f;
						for (uint32_t p = 0; p < num_parts; p++)
						{
							const float pfrac = get_pfrac(p);
							const uint32_t cl = (mask & (1u << p)) ? hi_cl : base_cl;
							cems[p] = sm[p].m_class_cem[cl];
							slam += sm[p].m_class_slam[cl];
							span += pfrac * sm[p].m_class_span_wsq[cl];
						}
						add_tuple(cems, slam, span);
					}
				}
			}
		}

		if (num_tuples == 0u)
			return;

		// Exact E3 partition-level branch-and-bound + dynamic packable max_wbits BEFORE compute_mp_weight_field_metrics!
		const double bnb_rgb_aff = ctx.get_bnb_slam_prune_thresh(false, false);
		const double bnb_rgba_aff = ctx.get_bnb_slam_prune_thresh(true, false);
		const double bnb_rgb_bs = ctx.get_bnb_slam_prune_thresh(false, true);
		const double bnb_rgba_bs = ctx.get_bnb_slam_prune_thresh(true, true);
		auto get_tuple_bnb_thresh = [&](const cem_tuple& t) -> double
		{
			if (t.m_has_base_scale)
				return t.m_has_alpha ? bnb_rgba_bs : bnb_rgb_bs;
			return t.m_has_alpha ? bnb_rgba_aff : bnb_rgb_aff;
		};
		bool sp_tuple_alive[16] = {};
		bool any_sp_alive = false;
		bool any_dp_alive = false;
		uint32_t max_wbits = 0u;

		for (uint32_t ti = 0; ti < num_tuples; ti++)
		{
			const cem_tuple& t = tuples[ti];
			const double thresh = get_tuple_bnb_thresh(t);
			const uint32_t min_ep_bits = (uint32_t)astc_helpers::get_ise_sequence_bits((int)t.m_total_vals, astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE);

			if ((!ctx.m_has_best) || ((double)t.m_airtight_slam < thresh))
			{
				sp_tuple_alive[ti] = true;
				any_sp_alive = true;
				const uint32_t sp_hdr = get_header_bits(num_parts, false, t.m_is_mixed != 0);
				if (sp_hdr + min_ep_bits < 128u)
					max_wbits = maximum(max_wbits, 128u - sp_hdr - min_ep_bits);
			}

			if (want_dp)
			{
				float dp_min_slam = 1e30f;
				if (t.m_all_direct)
				{
					if (!t.m_has_alpha)
					{
						for (uint32_t ccs = 0; ccs < 3u; ccs++)
						{
							float sl = 0.0f;
							bool ok = true;
							for (uint32_t p = 0; p < num_parts; p++)
							{
								if (sm[p].m_dp_rgb_slam[ccs] >= 1e29f) { ok = false; break; }
								sl += sm[p].m_dp_rgb_slam[ccs] + sm[p].m_a255_wsse;
							}
							if (ok && (sl < dp_min_slam)) dp_min_slam = sl;
						}
					}
					else if (!ctx.m_has_alpha)
					{
						for (uint32_t ccs = 0; ccs < 3u; ccs++)
						{
							float sl = 0.0f;
							bool ok = true;
							for (uint32_t p = 0; p < num_parts; p++)
							{
								if (sm[p].m_dp_rgb_slam[ccs] >= 1e29f) { ok = false; break; }
								sl += sm[p].m_dp_rgb_slam[ccs];
							}
							if (ok && (sl < dp_min_slam)) dp_min_slam = sl;
						}
					}
					else
					{
						const uint32_t ccs_start = ctx.m_pParams->m_allow_rgb_dual_plane ? 0u : 3u;
						for (uint32_t ccs = ccs_start; ccs < 4u; ccs++)
						{
							float sl = 0.0f;
							bool ok = true;
							for (uint32_t p = 0; p < num_parts; p++)
							{
								if (cem_has_alpha(t.m_cems[p]))
								{
									if (sm[p].m_dp_rgba_slam[ccs] >= 1e29f) { ok = false; break; }
									sl += sm[p].m_dp_rgba_slam[ccs];
								}
								else if (ccs < 3u)
								{
									if (sm[p].m_dp_rgb_slam[ccs] >= 1e29f) { ok = false; break; }
									sl += sm[p].m_dp_rgb_slam[ccs] + sm[p].m_a255_wsse;
								}
								else
								{
									if (sm[p].m_cem8_slam >= 1e29f) { ok = false; break; }
									sl += sm[p].m_cem8_slam;
								}
							}
							if (ok && (sl < dp_min_slam)) dp_min_slam = sl;
						}
					}
				}
				else if (ctx.m_has_alpha && (!t.m_is_mixed) && (t.m_cems[0] == astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A))
				{
					dp_min_slam = 0.0f;
					for (uint32_t p = 0; p < num_parts; p++)
						dp_min_slam += sm[p].m_cem6_rgb_slam;
				}
				else if (ctx.m_has_alpha && (!t.m_is_mixed) &&
					((t.m_cems[0] == astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT) || (t.m_cems[0] == astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS)))
				{
					dp_min_slam = 0.0f;
					for (uint32_t p = 0; p < num_parts; p++)
						dp_min_slam += sm[p].m_chroma_wsse;
				}

				if ((dp_min_slam < 1e29f) && ((!ctx.m_has_best) || ((double)dp_min_slam < thresh)))
				{
					any_dp_alive = true;
					const uint32_t dp_hdr = get_header_bits(num_parts, true, t.m_is_mixed != 0);
					if (dp_hdr + min_ep_bits < 128u)
						max_wbits = maximum(max_wbits, (128u - dp_hdr - min_ep_bits) >> 1u);
				}
			}
		}

		// Entire partition is mathematically incapable of beating current best -> skip weight-field metrics & all encodes!
		if ((!any_sp_alive) && (!any_dp_alive))
			return;
		if (max_wbits == 0u)
			return;

		// Partition-aware exact span-weighted bilinear downsample WSSE + measured low-level weight quant error
		float mp_ds_unit[11][11];
		float mp_w_qerr_unit[4];
		bool mp_flip[MAX_PARTITIONS], mp_flip_h[MAX_PARTITIONS], mp_flip_v[MAX_PARTITIONS];
		compute_mp_weight_field_metrics(ctx, up, num_parts, sm, mp_ds_unit, mp_w_qerr_unit, mp_flip, mp_flip_h, mp_flip_v, max_wbits);

		// Fallback downsampling scale ONLY when needed (sp_pass == 1 centile-empty fallback)
		float ds_part_scale = 0.75f;

		// 1. Single-plane shortlist (NEVER crowded out by dual-plane; deduplicated per (gw, gh, w_ise) mode for grid diversity!)
		mp_candidate_cfg shortlist[24];
		uint32_t num_shortlist = 0;
		const uint32_t cap = minimum<uint32_t>(max_configs, 16u);
		mp_candidate_cfg best_uniform = {};
		bool has_best_uniform = false;
		best_uniform.m_est_wsse = 1e30f;
		mp_candidate_cfg best_fullres = {};
		bool has_best_fullres = false;
		best_fullres.m_est_wsse = 1e30f;
		mp_candidate_cfg best_max_grid = {};
		bool has_best_max_grid = false;
		uint32_t max_packable_area = 0;
		best_max_grid.m_est_wsse = 1e30f;
		mp_candidate_cfg best_h_aniso = {}, best_v_aniso = {}, best_hi_prec = {}, best_low_slam = {}, best_min_ds = {}, best_est_wr0 = {};
		bool has_best_h_aniso = false, has_best_v_aniso = false, has_best_hi_prec = false, has_best_low_slam = false, best_low_slam_strong = false, has_best_min_ds = false, has_best_est_wr0 = false;
		best_h_aniso.m_est_wsse = 1e30f;
		best_v_aniso.m_est_wsse = 1e30f;
		best_hi_prec.m_est_wsse = 1e30f;
		best_low_slam.m_est_wsse = 1e30f;
		best_min_ds.m_est_wsse = 1e30f;
		best_est_wr0.m_est_wsse = 1e30f;
		float best_min_ds_val = 1e30f;
		const double ep_cur_wsse = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse;
		const double ep_cw_sum = (double)(ctx.m_cw[0] + ctx.m_cw[1] + ctx.m_cw[2] + (ctx.m_has_alpha ? ctx.m_cw[3] : 0u));
		const double ep_mse_denom = (double)ctx.m_num_pixels * ep_cw_sum;
		const bool ep_e6 = (ctx.m_pParams->m_effort >= 6u);
		const bool ep_hi_mse120 = ep_e6 && ctx.m_has_best && (ep_cur_wsse >= 120.0 * ep_mse_denom);
		const bool ep_hi_mse160 = ep_e6 && ctx.m_has_best && (ep_cur_wsse >= 160.0 * ep_mse_denom);
		// Pixel-weighted non-extremal (subset, channel) fraction for low-BISE ep_ise <= 5 scaling on catastrophic decimated non-luma e6 blocks (0 and 255 quantize exact!)
		float low_bise_nonext_frac = 1.0f;
		if (ep_hi_mse120 && (ctx.m_num_pixels >= 60u) && (!ctx.m_is_luma_only))
		{
			const uint32_t ep_nch = ctx.m_has_alpha ? 4u : 3u;
			uint32_t tot_sc = 0u, non_ext_sc = 0u;
			for (uint32_t p = 0; p < num_parts; p++)
			{
				const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1u] - up.m_subset_ofs[p]);
				if (cnt == 0u) continue;
				for (uint32_t c = 0; c < ep_nch; c++)
				{
					tot_sc += cnt;
					const float mn = sm[p].m_cmin[c], mx = sm[p].m_cmax[c];
					const bool mn_ext = (mn <= 1.0f) || (mn >= 254.0f);
					const bool mx_ext = (mx <= 1.0f) || (mx >= 254.0f);
					if (!(mn_ext && mx_ext)) non_ext_sc += cnt;
				}
			}
			if (tot_sc > 0u)
				low_bise_nonext_frac = maximum(0.10f, (float)non_ext_sc / (float)tot_sc);
		}

		auto insert_mp = [&](const mp_candidate_cfg& c)
		{
			if (!std::isfinite(c.m_est_wsse))
				return;
			if (num_shortlist < cap)
			{
				uint32_t pos = num_shortlist++;
				while ((pos > 0) && (c.m_est_wsse < shortlist[pos - 1].m_est_wsse))
				{
					shortlist[pos] = shortlist[pos - 1];
					pos--;
				}
				shortlist[pos] = c;
			}
			else if (c.m_est_wsse < shortlist[cap - 1].m_est_wsse)
			{
				uint32_t pos = cap - 1;
				while ((pos > 0) && (c.m_est_wsse < shortlist[pos - 1].m_est_wsse))
				{
					shortlist[pos] = shortlist[pos - 1];
					pos--;
				}
				shortlist[pos] = c;
			}
		};

		float min_tuple_span = 1e30f;
		int best_uni_tuple = -1;
		float best_uni_slam = 1e30f;
		for (uint32_t ti = 0; ti < num_tuples; ti++)
		{
			if (!sp_tuple_alive[ti])
				continue;
			if (tuples[ti].m_span_wsq < min_tuple_span)
				min_tuple_span = tuples[ti].m_span_wsq;
			if ((!tuples[ti].m_is_mixed) && (tuples[ti].m_slam_wsse < best_uni_slam))
			{
				best_uni_slam = tuples[ti].m_slam_wsse;
				best_uni_tuple = (int)ti;
			}
		}
		if (min_tuple_span >= 1e29f)
			min_tuple_span = 0.0f;

		const float mp_ds_weight = 0.90f;
		// Exclude constant all-extremal ({0, 255}) subsets from endpoint quantization pixel count ONLY on sparse
		// feature-on-exact-zero/255 backgrounds (>=75% exact extremal pixels, e.g. 142/144 (0,0,0,0) cutouts),
		// so normal RGBA edge blocks at low effort (e3) keep their balanced ep_ise shortlisting.
		float ep_eff_pixels = (float)ctx.m_num_pixels;
		{
			const uint32_t ep_nch = ctx.m_has_alpha ? 4u : 3u;
			uint32_t exact_ext_px = 0u;
			for (uint32_t p = 0; p < num_parts; p++)
			{
				const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1u] - up.m_subset_ofs[p]);
				bool exact_ext = (cnt > 0u);
				for (uint32_t c = 0; c < ep_nch; c++)
				{
					const float mn = sm[p].m_cmin[c], mx = sm[p].m_cmax[c];
					if ((mn != mx) || ((mn != 0.0f) && (mn != 255.0f)))
					{
						exact_ext = false;
						break;
					}
				}
				if (exact_ext)
					exact_ext_px += cnt;
			}
			if (exact_ext_px * 4u >= ctx.m_num_pixels * 3u)
				ep_eff_pixels = maximum((float)(ctx.m_num_pixels - exact_ext_px), (float)ctx.m_num_pixels * 0.05f);
			else if ((ctx.m_pParams->m_effort >= 5u) && (!ctx.m_is_luma_only) && (ctx.m_num_pixels >= 60u) && (ctx.m_num_pixels <= 64u) &&
				((!ctx.m_has_alpha) || (ctx.m_chan_var[3] <= 16.0f)) && ctx.m_has_best && (ep_cur_wsse >= 36.0 * ep_mse_denom))
			{
				// On non-luma <=64px blocks without significant alpha gradient where >=90% of pixels lie on exact
				// {0, 255} RGB (and extremal/near-zero A), every BISE endpoint range hits 0 and 255 with zero quant error.
				uint32_t px_ext = 0u;
				const color_rgba* pSrc = ctx.m_pSrc_pixels;
				for (uint32_t i = 0; i < ctx.m_num_pixels; i++)
				{
					const color_rgba px = pSrc[i];
					if (((px.r == 0u) || (px.r == 255u)) && ((px.g == 0u) || (px.g == 255u)) && ((px.b == 0u) || (px.b == 255u)) &&
						((!ctx.m_has_alpha) || (px.a <= 4u) || (px.a >= 251u)))
						px_ext++;
				}
				if (px_ext * 10u >= ctx.m_num_pixels * 9u)
					ep_eff_pixels = maximum((float)(ctx.m_num_pixels - px_ext), (float)ctx.m_num_pixels * 0.05f);
			}
		}
		const bool want_div_sentinels = (ctx.m_pParams->m_effort >= 6);
		const uint32_t c_prof = ctx.m_centile_prof;
		const uint32_t c_eff = ctx.m_pParams->m_effort;
		const uint32_t c_pidx = num_parts - 1u;

		float mp_fallback_ds[11][11];
		const float (*pMp_fallback_ds)[11] = ctx.m_downsample_wsse;
		for (uint32_t sp_pass = 0; any_sp_alive && (sp_pass < 2u); sp_pass++)
		{
			const bool use_cent = ctx.m_use_centiles && (sp_pass == 0u);
			const bool use_mp_ds = (sp_pass == 0u);
			if (sp_pass == 1u)
			{
				const float within_var = score_partition_variance_wsse(ctx, up, num_parts);
				ds_part_scale = (ctx.m_total_wvar > EPS_SMALL) ? clampf(within_var / ctx.m_total_wvar, 0.55f, 1.0f) : 0.75f;
				if (ctx.m_use_centiles || (!ctx.m_has_downsample_wsse))
				{
					compute_bilinear_downsample_wsse(ctx, mp_fallback_ds, nullptr, ctx.m_pParams->m_effort <= 7u);
					pMp_fallback_ds = mp_fallback_ds;
				}
			}

			const uint32_t mp_sp_n = use_cent
				? (uint32_t)bs.m_centile_mp_sp_modes[c_prof][c_pidx - 1u][c_eff].size()
				: (uint32_t)bs.m_sp_modes.size();
			const uint16_t* pMp_sp_idx = use_cent ? bs.m_centile_mp_sp_modes[c_prof][c_pidx - 1u][c_eff].data() : nullptr;
			for (uint32_t mi = 0; mi < mp_sp_n; mi++)
			{
				const grid_mode_entry& m = bs.m_sp_modes[pMp_sp_idx ? (uint32_t)pMp_sp_idx[mi] : mi];
				const bool is_fullres = (m.m_gw == ctx.m_bw) && (m.m_gh == ctx.m_bh);
				const uint32_t mode_area = (uint32_t)m.m_gw * (uint32_t)m.m_gh;
				const float w_gamma = bs.get_geom(m.m_gw, m.m_gh)->m_weight_gamma;
				const float raw_ds_fallback = use_mp_ds ? 0.0f : (pMp_fallback_ds[m.m_gh - 2][m.m_gw - 2] * ds_part_scale);
				const float min_ds_wsse = use_mp_ds
					? (mp_ds_unit[m.m_gh - 2][m.m_gw - 2] * min_tuple_span)
					: raw_ds_fallback;
				// Only prune coarser grids once we cannot beat shortlist, uniform sentinel, finest-packable grid, OR competitive diversity sentinels!
				if ((!is_fullres) && (mode_area < max_packable_area) && (num_shortlist == cap))
				{
					const float sentinel_thresh = want_div_sentinels ? (shortlist[0].m_est_wsse * 1.50f) : 0.0f;
					const float prune_thresh = maximum(shortlist[cap - 1].m_est_wsse, sentinel_thresh);
					if ((min_ds_wsse * mp_ds_weight >= prune_thresh) &&
						(has_best_uniform && (min_ds_wsse * mp_ds_weight >= best_uniform.m_est_wsse)))
						continue;
				}

				// Pick the single best CEM tuple for this (gw, gh, w_ise) mode so mixed-CEM variants of one grid
				// never consume all shortlist slots and crowd out distinct grid aspects/precisions!
				mp_candidate_cfg best_mode_cfg;
				bool has_best_mode = false;
				best_mode_cfg.m_est_wsse = 1e30f;
				float best_mode_slam = 1e30f;
				float best_mode_ds = 1e30f;
				mp_candidate_cfg mode_low_slam = {};
				bool has_mode_low_slam = false;
				float mode_low_slam_val = 1e30f;

				for (uint32_t ti = 0; ti < num_tuples; ti++)
				{
					if (!sp_tuple_alive[ti])
						continue;
					const cem_tuple& t = tuples[ti];
					const uint32_t hdr = get_header_bits(num_parts, false, t.m_is_mixed != 0);
					if (hdr + m.m_weight_bits > 128u)
						continue;
					const int8_t ep_ise = s_ep_range_for_bits[t.m_total_vals][128u - hdr - m.m_weight_bits];
					if (ep_ise < (int8_t)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE)
						continue;

					const float ds_wsse = use_mp_ds
						? (mp_ds_unit[m.m_gh - 2][m.m_gw - 2] * t.m_span_wsq)
						: raw_ds_fallback;
					const float tuple_w_qerr[4] = {
						mp_w_qerr_unit[0] * t.m_span_wsq,
						mp_w_qerr_unit[1] * t.m_span_wsq,
						mp_w_qerr_unit[2] * t.m_span_wsq,
						mp_w_qerr_unit[3] * t.m_span_wsq
					};

					const float cw_sum = t.m_has_alpha ? ctx.m_cw_sum_rgba : ctx.m_cw_sum_rgb;
					const float eff_ep_px = (ep_hi_mse120 && (ctx.m_num_pixels >= 60u) && (ep_ise <= 5)) ? minimum(ep_eff_pixels, (float)ctx.m_num_pixels * low_bise_nonext_frac) : ep_eff_pixels;
					const float est = analytical_quant_wsse(
						t.m_slam_wsse, ds_wsse,
						t.m_span_wsq, 0.0f,
						(uint32_t)ep_ise, m.m_w_ise,
						eff_ep_px, cw_sum, false, t.m_has_base_scale != 0,
						tuple_w_qerr, mp_ds_weight, w_gamma);

					mp_candidate_cfg c;
					c.m_gw = m.m_gw; c.m_gh = m.m_gh;
					c.m_w_ise = m.m_w_ise; c.m_ep_ise = (uint8_t)ep_ise;
					c.m_dp = 0; c.m_ccs = 0;
					memcpy(c.m_cems, t.m_cems, MAX_PARTITIONS);
					c.m_est_wsse = est;
					c.m_airtight_slam = t.m_airtight_slam;
					if (est < best_mode_cfg.m_est_wsse)
					{
						best_mode_cfg = c;
						best_mode_slam = t.m_slam_wsse;
						best_mode_ds = ds_wsse;
						has_best_mode = true;
					}
					if ((t.m_slam_wsse < mode_low_slam_val) || ((t.m_slam_wsse == mode_low_slam_val) && (est < mode_low_slam.m_est_wsse)))
					{
						mode_low_slam = c;
						mode_low_slam_val = t.m_slam_wsse;
						has_mode_low_slam = true;
					}
					if ((!t.m_is_mixed) && (est < best_uniform.m_est_wsse))
					{
						best_uniform = c;
						has_best_uniform = true;
					}
					if (is_fullres && (est < best_fullres.m_est_wsse))
					{
						best_fullres = c;
						has_best_fullres = true;
					}
					if (((int)ti == best_uni_tuple) &&
						((mode_area > max_packable_area) || ((mode_area == max_packable_area) && (est < best_max_grid.m_est_wsse))))
					{
						max_packable_area = mode_area;
						best_max_grid = c;
						has_best_max_grid = true;
					}
				}

				if (has_best_mode)
				{
					insert_mp(best_mode_cfg);
					if (want_div_sentinels)
					{
						const bool low_slam_cat34 = ep_hi_mse120 && (num_parts >= 3u) && has_mode_low_slam &&
							(mode_low_slam_val <= 0.25f * best_mode_slam) &&
							(mode_low_slam.m_est_wsse <= 1.30f * best_mode_cfg.m_est_wsse);
						const bool low_slam_drop20x = ctx.m_has_alpha && (num_parts >= 2u) && ctx.m_has_best && (ep_cur_wsse >= 16.0 * ep_mse_denom) &&
							has_mode_low_slam && (best_mode_slam >= 8.0f * (float)ep_mse_denom) &&
							(mode_low_slam_val <= 0.02f * best_mode_slam) &&
							(mode_low_slam.m_est_wsse <= 1.60f * best_mode_cfg.m_est_wsse);
						if ((low_slam_cat34 || low_slam_drop20x) && (mode_low_slam.m_est_wsse < best_low_slam.m_est_wsse))
						{
							best_low_slam = mode_low_slam;
							has_best_low_slam = true;
							best_low_slam_strong = best_low_slam_strong || low_slam_drop20x;
						}
						if (ep_hi_mse160 && (ctx.m_num_pixels >= 60u) && (best_mode_cfg.m_w_ise == 0u) &&
							((best_mode_ds < best_min_ds_val) || ((best_mode_ds == best_min_ds_val) && (best_mode_cfg.m_est_wsse < best_min_ds.m_est_wsse))))
						{
							best_min_ds = best_mode_cfg;
							best_min_ds_val = best_mode_ds;
							has_best_min_ds = true;
						}
						if (ep_hi_mse160 && (ctx.m_num_pixels >= 60u) && (!is_fullres) && (best_mode_cfg.m_w_ise == 0u) && (best_mode_cfg.m_ep_ise >= 7u) &&
							(best_mode_cfg.m_est_wsse < best_est_wr0.m_est_wsse))
						{
							best_est_wr0 = best_mode_cfg;
							has_best_est_wr0 = true;
						}
						if ((best_mode_cfg.m_gw > best_mode_cfg.m_gh) && (best_mode_cfg.m_est_wsse < best_h_aniso.m_est_wsse))
						{
							best_h_aniso = best_mode_cfg;
							has_best_h_aniso = true;
						}
						if ((best_mode_cfg.m_gh > best_mode_cfg.m_gw) && (best_mode_cfg.m_est_wsse < best_v_aniso.m_est_wsse))
						{
							best_v_aniso = best_mode_cfg;
							has_best_v_aniso = true;
						}
						const bool hi_prec_ep_ok = (best_mode_cfg.m_ep_ise >= 6u) ||
							((ctx.m_num_pixels <= 20u) && (best_mode_cfg.m_w_ise >= 3u) && (best_mode_cfg.m_ep_ise >= 4u));
						if ((best_mode_cfg.m_w_ise >= 1u) && hi_prec_ep_ok && (best_mode_cfg.m_est_wsse < best_hi_prec.m_est_wsse))
						{
							best_hi_prec = best_mode_cfg;
							has_best_hi_prec = true;
						}
					}
				}
			}

			// Pure-luma 1D exact-grid (and high-MSE p=4 Wx2/2xH) centile unlock (eff >= 6): RGB-trained centiles prune
			// high-wr 2xH/Wx2 grids on 3/4-subset decimated blocks, even though pure-luma CEM 0/1 has huge endpoint headroom!
			const bool luma_p4_aniso_hi = (num_parts == 4u) && ep_hi_mse120 && (ctx.m_num_pixels >= 60u);
			if (use_cent && ctx.m_is_luma_only && (!ctx.m_has_alpha) && (c_eff >= 6u) &&
				((mp_ds_unit[ctx.m_bh - 2u][0] < 0.01f) || (mp_ds_unit[0][ctx.m_bw - 2u] < 0.01f) || luma_p4_aniso_hi))
			{
				const bool want_2xh = (mp_ds_unit[ctx.m_bh - 2u][0] < 0.01f) || luma_p4_aniso_hi;
				const bool want_wx2 = (mp_ds_unit[0][ctx.m_bw - 2u] < 0.01f) || luma_p4_aniso_hi;
				const uint32_t all_sp_n = (uint32_t)bs.m_sp_modes.size();
				for (uint32_t mi = 0; mi < all_sp_n; mi++)
				{
					const grid_mode_entry& m = bs.m_sp_modes[mi];
					const bool is_1d_match = (want_2xh && (m.m_gw == 2u) && (m.m_gh == ctx.m_bh)) ||
						(want_wx2 && (m.m_gw == ctx.m_bw) && (m.m_gh == 2u));
					if (!is_1d_match)
						continue;
					bool already_in = false;
					for (uint32_t si = 0; si < num_shortlist; si++)
						if ((shortlist[si].m_gw == m.m_gw) && (shortlist[si].m_gh == m.m_gh) && (shortlist[si].m_w_ise == m.m_w_ise))
						{ already_in = true; break; }
					if (already_in)
						continue;
					const float w_gamma = bs.get_geom(m.m_gw, m.m_gh)->m_weight_gamma;
					mp_candidate_cfg best_mode_cfg;
					bool has_best_mode = false;
					best_mode_cfg.m_est_wsse = 1e30f;
					for (uint32_t ti = 0; ti < num_tuples; ti++)
					{
						if (!sp_tuple_alive[ti]) continue;
						const cem_tuple& t = tuples[ti];
						const uint32_t hdr = get_header_bits(num_parts, false, t.m_is_mixed != 0);
						if (hdr + m.m_weight_bits > 128u) continue;
						const int8_t ep_ise = s_ep_range_for_bits[t.m_total_vals][128u - hdr - m.m_weight_bits];
						if (ep_ise < (int8_t)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE) continue;
						const float ds_wsse = mp_ds_unit[m.m_gh - 2][m.m_gw - 2] * t.m_span_wsq;
						const float tuple_w_qerr[4] = {
							mp_w_qerr_unit[0] * t.m_span_wsq,
							mp_w_qerr_unit[1] * t.m_span_wsq,
							mp_w_qerr_unit[2] * t.m_span_wsq,
							mp_w_qerr_unit[3] * t.m_span_wsq
						};
						const float est = analytical_quant_wsse(
							t.m_slam_wsse, ds_wsse, t.m_span_wsq, 0.0f,
							(uint32_t)ep_ise, m.m_w_ise, (float)ctx.m_num_pixels, ctx.m_cw_sum_rgb,
							false, t.m_has_base_scale != 0, tuple_w_qerr, mp_ds_weight, w_gamma);
						if (est < best_mode_cfg.m_est_wsse)
						{
							best_mode_cfg.m_gw = m.m_gw; best_mode_cfg.m_gh = m.m_gh;
							best_mode_cfg.m_w_ise = m.m_w_ise; best_mode_cfg.m_ep_ise = (uint8_t)ep_ise;
							best_mode_cfg.m_dp = 0; best_mode_cfg.m_ccs = 0;
							memcpy(best_mode_cfg.m_cems, t.m_cems, MAX_PARTITIONS);
							best_mode_cfg.m_est_wsse = est;
							best_mode_cfg.m_airtight_slam = t.m_airtight_slam;
							has_best_mode = true;
						}
					}
					if (has_best_mode)
						insert_mp(best_mode_cfg);
				}
			}

			if ((num_shortlist > 0u) || (!use_cent))
				break;
		}

		// Guarantee at least one 1:1 full-res grid config is evaluated on <=64px block sizes (huge win on 4x4/6x6/8x8 sharp edges!)
		if (has_best_fullres && (num_shortlist > 0) && (num_shortlist < 24u))
		{
			bool any_fullres = false;
			for (uint32_t i = 0; i < num_shortlist; i++)
				if ((shortlist[i].m_gw == ctx.m_bw) && (shortlist[i].m_gh == ctx.m_bh)) { any_fullres = true; break; }
			if (!any_fullres)
				shortlist[num_shortlist++] = best_fullres;
		}

		// Guarantee the finest packable grid area for the best uniform CEM (e.g. 7x8/8x7 w=0 ep=4 [12,12] on 8x8 p2 RGBA)
		// is evaluated when reasonably competitive!
		if (want_div_sentinels && has_best_max_grid && (num_shortlist > 0) && (num_shortlist < 24u) &&
			(best_max_grid.m_est_wsse <= shortlist[0].m_est_wsse * 2.25f))
		{
			bool any_max_grid = false;
			for (uint32_t i = 0; i < num_shortlist; i++)
				if ((shortlist[i].m_gw == best_max_grid.m_gw) && (shortlist[i].m_gh == best_max_grid.m_gh) &&
					(shortlist[i].m_w_ise == best_max_grid.m_w_ise))
				{ any_max_grid = true; break; }
			if (!any_max_grid)
				shortlist[num_shortlist++] = best_max_grid;
		}

		// Guarantee at least one uniform single-plane config is evaluated so mixed CEMs never crowd out uniform winners!
		if (has_best_uniform && (num_shortlist > 0) && (num_shortlist < 24u))
		{
			bool any_uniform = false;
			for (uint32_t i = 0; i < num_shortlist; i++)
			{
				bool uni = true;
				for (uint32_t p = 1; p < num_parts; p++)
					if (shortlist[i].m_cems[p] != shortlist[i].m_cems[0]) { uni = false; break; }
				if (uni) { any_uniform = true; break; }
			}
			if (!any_uniform)
				shortlist[num_shortlist++] = best_uniform;
		}

		// At effort >= 6, guarantee competitive horizontal-aniso, vertical-aniso, and higher-precision coarser grid diversity!
		if (want_div_sentinels && (num_shortlist > 0))
		{
			const float top_est = shortlist[0].m_est_wsse;
			if (has_best_h_aniso && (num_shortlist < 24u) && (best_h_aniso.m_est_wsse <= top_est * 1.40f))
			{
				bool any_h = false;
				for (uint32_t i = 0; i < num_shortlist; i++)
					if (shortlist[i].m_gw > shortlist[i].m_gh) { any_h = true; break; }
				if (!any_h)
					shortlist[num_shortlist++] = best_h_aniso;
			}
			if (has_best_v_aniso && (num_shortlist < 24u) && (best_v_aniso.m_est_wsse <= top_est * 1.40f))
			{
				bool any_v = false;
				for (uint32_t i = 0; i < num_shortlist; i++)
					if (shortlist[i].m_gh > shortlist[i].m_gw) { any_v = true; break; }
				if (!any_v)
					shortlist[num_shortlist++] = best_v_aniso;
			}
			if (has_best_hi_prec && (num_shortlist < 24u) && ((shortlist[0].m_ep_ise <= 5u) || (shortlist[0].m_w_ise == 0u)) && (best_hi_prec.m_est_wsse <= top_est * 1.45f))
			{
				bool any_hp = false;
				for (uint32_t i = 0; i < num_shortlist; i++)
					if ((shortlist[i].m_w_ise >= 1u) && (shortlist[i].m_ep_ise >= 6u)) { any_hp = true; break; }
				if (!any_hp)
					shortlist[num_shortlist++] = best_hi_prec;
			}
			// Low-slam CEM sentinel: prevents single-CEM-per-grid collapse from dropping a much lower-slam mixed CEM (e.g. [10,4,4,4] vs [4,4,4,4], or [4,10] vs [4,4]).
			if (has_best_low_slam && (num_shortlist < 24u) && (best_low_slam.m_est_wsse <= top_est * (best_low_slam_strong ? 1.65f : 1.35f)))
			{
				bool dup = false;
				for (uint32_t i = 0; i < num_shortlist; i++)
					if ((shortlist[i].m_gw == best_low_slam.m_gw) && (shortlist[i].m_gh == best_low_slam.m_gh) &&
						(shortlist[i].m_w_ise == best_low_slam.m_w_ise) && (memcmp(shortlist[i].m_cems, best_low_slam.m_cems, num_parts) == 0))
					{ dup = true; break; }
				if (!dup)
					shortlist[num_shortlist++] = best_low_slam;
			}
			// Min-ds wr=0 spatial sentinel on catastrophic decimated blocks (e.g. 5x11 / 12x5 / 12x4 wr=0):
			if (has_best_min_ds && (num_shortlist < 24u) && (best_min_ds.m_est_wsse <= top_est * 1.60f))
			{
				bool dup = false;
				for (uint32_t i = 0; i < num_shortlist; i++)
					if ((shortlist[i].m_gw == best_min_ds.m_gw) && (shortlist[i].m_gh == best_min_ds.m_gh) && (shortlist[i].m_w_ise == 0u))
					{ dup = true; break; }
				if (!dup)
					shortlist[num_shortlist++] = best_min_ds;
			}
			// Best sub-sampled wr=0 ep>=7 sentinel on catastrophic decimated blocks (e.g. 5x11 / 5x8 / 9x5 wr=0)
			// strictly when shortlist has no non-fullres wr=0 candidate yet:
			if (has_best_est_wr0 && (num_shortlist < 24u) && (shortlist[0].m_w_ise >= 1u) && (best_est_wr0.m_est_wsse <= top_est * 2.25f))
			{
				bool any_sub_wr0 = false;
				for (uint32_t i = 0; i < num_shortlist; i++)
					if ((shortlist[i].m_w_ise == 0u) && ((shortlist[i].m_gw < ctx.m_bw) || (shortlist[i].m_gh < ctx.m_bh)))
					{ any_sub_wr0 = true; break; }
				if (!any_sub_wr0)
					shortlist[num_shortlist++] = best_est_wr0;
			}
			// Sub-sampled wr=0 binary-weight twin sentinel on p=2 (eff >= 6): bilinear upsampling of a sub-sampled
			// {0,1} grid synthesizes intermediate anti-aliased edge weights while jumping endpoint precision >= +3 ranges!
			if ((num_parts == 2u) && (!ctx.m_has_alpha) && (num_shortlist < 24u) && (ctx.m_num_pixels <= 64u) &&
				ctx.m_has_best && (ep_cur_wsse >= 5.0 * ep_mse_denom) &&
				((shortlist[0].m_gw < ctx.m_bw) || (shortlist[0].m_gh < ctx.m_bh)) &&
				(shortlist[0].m_w_ise >= 1u) && (shortlist[0].m_ep_ise <= 12u) &&
				(mp_ds_unit[shortlist[0].m_gh - 2u][shortlist[0].m_gw - 2u] <= 0.12f) &&
				(mp_w_qerr_unit[1] <= 0.10f))
			{
				const uint32_t tgw = shortlist[0].m_gw, tgh = shortlist[0].m_gh;
				bool has_wr0 = false;
				for (uint32_t i = 0; i < num_shortlist; i++)
					if ((shortlist[i].m_gw == tgw) && (shortlist[i].m_gh == tgh) && (shortlist[i].m_w_ise == 0u))
					{ has_wr0 = true; break; }
				if (!has_wr0)
				{
					const uint32_t all_sp_n = (uint32_t)bs.m_sp_modes.size();
					for (uint32_t mi = 0; mi < all_sp_n; mi++)
					{
						const grid_mode_entry& m0 = bs.m_sp_modes[mi];
						if ((m0.m_gw != tgw) || (m0.m_gh != tgh) || (m0.m_w_ise != 0u))
							continue;
						mp_candidate_cfg wr0_best = {};
						wr0_best.m_est_wsse = 1e30f;
						bool ok0 = false;
						for (uint32_t ti = 0; ti < num_tuples; ti++)
						{
							if (!sp_tuple_alive[ti]) continue;
							const cem_tuple& t = tuples[ti];
							const uint32_t hdr = get_header_bits(2u, false, t.m_is_mixed != 0);
							if (hdr + m0.m_weight_bits > 128u) continue;
							const int8_t ep0 = s_ep_range_for_bits[t.m_total_vals][128u - hdr - m0.m_weight_bits];
							if (ep0 < (int8_t)(shortlist[0].m_ep_ise + 3u)) continue;
							const float cw_sum0 = t.m_has_alpha ? ctx.m_cw_sum_rgba : ctx.m_cw_sum_rgb;
							const float ep0_step_var = (ep0 < (int8_t)astc_helpers::BISE_256_LEVELS) ? s_aq_luts.m_ep_step_sq_div12[ep0] : 0.0f;
							const float ep0_scale = t.m_has_base_scale ? s_aq_luts.m_ep_scale_bs[0] : s_aq_luts.m_ep_scale[0];
							const float ep0_wsse = ep_eff_pixels * cw_sum0 * ep0_step_var * ep0_scale;
							const float est0 = t.m_slam_wsse + ep0_wsse + mp_ds_unit[tgh - 2u][tgw - 2u] * t.m_span_wsq * mp_ds_weight;
							if (est0 < wr0_best.m_est_wsse)
							{
								wr0_best.m_gw = (uint8_t)tgw; wr0_best.m_gh = (uint8_t)tgh;
								wr0_best.m_w_ise = 0u; wr0_best.m_ep_ise = (uint8_t)ep0;
								wr0_best.m_dp = 0u; wr0_best.m_ccs = 0u;
								memcpy(wr0_best.m_cems, t.m_cems, MAX_PARTITIONS);
								wr0_best.m_est_wsse = est0;
								wr0_best.m_airtight_slam = t.m_airtight_slam;
								ok0 = true;
							}
						}
						if (ok0)
							shortlist[num_shortlist++] = wr0_best;
						break;
					}
				}
			}
		}

		// 2. Multi-partition dual-plane (strictly matched to RGB/RGBA/mixed direct CEMs, CEM 10 ccs=3, and CEM 4/5 ccs=3!)
		if (any_dp_alive)
		{
			uint32_t best_rgb_ccs = 0;
			float best_rgb_dp_slam = 1e30f;
			float best_rgb_dp_sp0 = 0.0f, best_rgb_dp_sp1 = 0.0f;
			for (uint32_t ccs = 0; ccs < 3u; ccs++)
			{
				float sl = 0.0f, s0 = 0.0f, s1 = 0.0f;
				bool valid = true;
				for (uint32_t p = 0; p < num_parts; p++)
				{
					if (sm[p].m_dp_rgb_slam[ccs] >= 1e29f)
					{
						valid = false;
						break;
					}
					const float pfrac = get_pfrac(p);
					sl += sm[p].m_dp_rgb_slam[ccs] + (ctx.m_has_alpha ? sm[p].m_a255_wsse : 0.0f);
					s0 += pfrac * sm[p].m_dp_rgb_span0[ccs];
					s1 += pfrac * sm[p].m_dp_rgb_span1[ccs];
				}
				if (valid && ((sl < best_rgb_dp_slam) || ((sl == best_rgb_dp_slam) && ((s0 + s1) < (best_rgb_dp_sp0 + best_rgb_dp_sp1)))))
				{
					best_rgb_dp_slam = sl;
					best_rgb_dp_sp0 = s0;
					best_rgb_dp_sp1 = s1;
					best_rgb_ccs = ccs;
				}
			}

			uint32_t best_rgba_ccs = 0;
			float best_rgba_dp_slam = 1e30f;
			float best_rgba_dp_sp0 = 0.0f, best_rgba_dp_sp1 = 0.0f;
			if (ctx.m_has_alpha && (num_parts <= 2u))
			{
				for (uint32_t ccs = 0; ccs < 4u; ccs++)
				{
					float sl = 0.0f, s0 = 0.0f, s1 = 0.0f;
					bool valid = true;
					for (uint32_t p = 0; p < num_parts; p++)
					{
						if (sm[p].m_dp_rgba_slam[ccs] >= 1e29f)
						{
							valid = false;
							break;
						}
						const float pfrac = get_pfrac(p);
						sl += sm[p].m_dp_rgba_slam[ccs];
						s0 += pfrac * sm[p].m_dp_rgba_span0[ccs];
						s1 += pfrac * sm[p].m_dp_rgba_span1[ccs];
					}
					if (valid && ((sl < best_rgba_dp_slam) || ((sl == best_rgba_dp_slam) && ((s0 + s1) < (best_rgba_dp_sp0 + best_rgba_dp_sp1)))))
					{
						best_rgba_dp_slam = sl;
						best_rgba_dp_sp0 = s0;
						best_rgba_dp_sp1 = s1;
						best_rgba_ccs = ccs;
					}
				}
			}

			// Skip dead DP scan on opaque partitions when no direct DP candidate passed gating
			if ((best_rgba_dp_slam < 1e29f) || (best_rgb_dp_slam < 1e29f) || ctx.m_has_alpha)
			{
				mp_candidate_cfg best_dp_cfg;
				bool has_dp_cfg = false;
				best_dp_cfg.m_est_wsse = (num_shortlist > 0u) ? (shortlist[0].m_est_wsse * 1.10f) : 1e30f; // only evaluate DP if truly competitive with SP!

				// Lazy partition-seam-free plane-1 1D channel DCT helper (with don't-care relaxation + active_cnt scaling)
				auto compute_ccs_ds_unit = [&](uint32_t ccs, float out_unit[11][11])
				{
					const uint32_t n = ctx.m_num_pixels;
					float p1_field[MAX_BLOCK_PIXELS];
					uint8_t p1_active[MAX_BLOCK_PIXELS];
					uint32_t p1_active_cnt = 0;
					for (uint32_t p = 0; p < num_parts; p++)
					{
						const uint32_t cnt = (uint32_t)(up.m_subset_ofs[p + 1] - up.m_subset_ofs[p]);
						const uint8_t* pIdx = up.m_subset_texels + up.m_subset_ofs[p];
						const float cmin = sm[p].m_cmin[ccs], cmax = sm[p].m_cmax[ccs];
						const float sp = cmax - cmin;
						if (sp > 0.5f)
						{
							const float inv_sp = 1.0f / sp;
							for (uint32_t k = 0; k < cnt; k++)
							{
								const uint32_t ti = pIdx[k];
								p1_field[ti] = clampf((ctx.m_ch[ccs][ti] - cmin) * inv_sp, 0.0f, 1.0f);
								p1_active[ti] = 1;
								p1_active_cnt++;
							}
						}
						else
						{
							for (uint32_t k = 0; k < cnt; k++)
							{
								const uint32_t ti = pIdx[k];
								p1_field[ti] = 0.5f;
								p1_active[ti] = 0;
							}
						}
					}
					if (p1_active_cnt > 0)
					{
						relax_inactive_scalar_field(ctx.m_bw, ctx.m_bh, p1_active, p1_active_cnt, p1_field);
						const float active_inv_frac = (p1_active_cnt < n) ? ((float)n / (float)p1_active_cnt) : 1.0f;
						compute_scalar_field_dct_unit(ctx.m_bw, ctx.m_bh, active_inv_frac, p1_field, out_unit);
					}
					else
					{
						memset(out_unit, 0, sizeof(float) * 11 * 11);
					}
				};

				float dp_p1_ds_unit[4][11][11];
				bool has_dp_p1_ds[4] = { false, false, false, false };

				const uint32_t mp_dp_n = ctx.m_use_centiles
					? (uint32_t)bs.m_centile_mp_dp_modes[c_prof][c_pidx - 1u][c_eff].size()
					: (uint32_t)bs.m_dp_modes.size();
				const uint16_t* pMp_dp_idx = ctx.m_use_centiles ? bs.m_centile_mp_dp_modes[c_prof][c_pidx - 1u][c_eff].data() : nullptr;
				for (uint32_t mi = 0; mi < mp_dp_n; mi++)
				{
					const grid_mode_entry& m = bs.m_dp_modes[pMp_dp_idx ? (uint32_t)pMp_dp_idx[mi] : mi];

					for (uint32_t ti = 0; ti < num_tuples; ti++)
					{
						const cem_tuple& t = tuples[ti];
						float dp_slam = 1e30f;
						float dp_sp0 = 0.0f;
						float dp_sp1 = 0.0f;
						uint32_t use_ccs = 0;

						if (t.m_all_direct)
						{
							if ((!ctx.m_has_alpha) || (!t.m_has_alpha))
							{
								// Pure RGB direct tuple ([8/9, 8/9] or [8/9, 8/9, 8/9]): legal even when source has alpha!
								if (best_rgb_dp_slam >= 1e29f)
									continue;
								dp_slam = best_rgb_dp_slam;
								dp_sp0 = best_rgb_dp_sp0;
								dp_sp1 = best_rgb_dp_sp1;
								use_ccs = best_rgb_ccs;
							}
							else
							{
								bool all_alpha = true;
								for (uint32_t p = 0; p < num_parts; p++)
									if (!cem_has_alpha(t.m_cems[p])) { all_alpha = false; break; }
								if (all_alpha)
								{
									if (best_rgba_dp_slam >= 1e29f)
										continue;
									dp_slam = best_rgba_dp_slam;
									dp_sp0 = best_rgba_dp_sp0;
									dp_sp1 = best_rgba_dp_sp1;
									use_ccs = best_rgba_ccs;
								}
								else
								{
									// Mixed [CEM 12/13, CEM 8/9]: evaluate all ccs in 0..3 with exact per-subset RGB/RGBA metrics
									const uint32_t ccs_start = ctx.m_pParams->m_allow_rgb_dual_plane ? 0u : 3u;
									for (uint32_t ccs = ccs_start; ccs < 4u; ccs++)
									{
										float sl = 0.0f, s0 = 0.0f, s1 = 0.0f;
										bool ok_ccs = true;
										for (uint32_t p = 0; p < num_parts; p++)
										{
											const float pfrac = get_pfrac(p);
											if (cem_has_alpha(t.m_cems[p]))
											{
												if (sm[p].m_dp_rgba_slam[ccs] >= 1e29f) { ok_ccs = false; break; }
												sl += sm[p].m_dp_rgba_slam[ccs];
												s0 += pfrac * sm[p].m_dp_rgba_span0[ccs];
												s1 += pfrac * sm[p].m_dp_rgba_span1[ccs];
											}
											else if (ccs < 3u)
											{
												if (sm[p].m_dp_rgb_slam[ccs] >= 1e29f) { ok_ccs = false; break; }
												sl += sm[p].m_dp_rgb_slam[ccs] + sm[p].m_a255_wsse;
												s0 += pfrac * sm[p].m_dp_rgb_span0[ccs];
												s1 += pfrac * sm[p].m_dp_rgb_span1[ccs];
											}
											else
											{
												// ccs == 3 on non-alpha subset: plane 0 is single-plane RGB (CEM 8/9), plane 1 is fixed A=255
												if (sm[p].m_cem8_slam >= 1e29f) { ok_ccs = false; break; }
												sl += sm[p].m_cem8_slam;
												s0 += pfrac * sm[p].m_cem8_span;
											}
										}
										if (ok_ccs && ((sl < dp_slam) || ((sl == dp_slam) && ((s0 + s1) < (dp_sp0 + dp_sp1)))))
										{
											dp_slam = sl;
											dp_sp0 = s0;
											dp_sp1 = s1;
											use_ccs = ccs;
										}
									}
									if (dp_slam >= 1e29f)
										continue;
								}
							}
						}
						else if (ctx.m_has_alpha && (!t.m_is_mixed) && (t.m_cems[0] == astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A))
						{
							// Exact ccs==3 dual-plane slam for CEM 10 is sum of RGB-only base+scale slams (NO a255_wsse!)
							use_ccs = 3;
							dp_slam = 0.0f; dp_sp0 = 0.0f; dp_sp1 = 0.0f;
							for (uint32_t p = 0; p < num_parts; p++)
							{
								const float pfrac = get_pfrac(p);
								dp_slam += sm[p].m_cem6_rgb_slam;
								dp_sp0 += pfrac * sm[p].m_cem6_span;
								const float asp = sm[p].m_cmax[3] - sm[p].m_cmin[3];
								dp_sp1 += pfrac * ctx.m_cw_f[3] * asp * asp;
							}
						}
						else if (ctx.m_has_alpha && (!t.m_is_mixed) &&
							((t.m_cems[0] == astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT) || (t.m_cems[0] == astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS)))
						{
							// Exact ccs==3 dual-plane slam for CEM 4/5 (Luma on plane 0, Alpha on plane 1)!
							use_ccs = 3;
							dp_slam = 0.0f; dp_sp0 = 0.0f; dp_sp1 = 0.0f;
							for (uint32_t p = 0; p < num_parts; p++)
							{
								const float pfrac = get_pfrac(p);
								dp_slam += sm[p].m_chroma_wsse;
								dp_sp0 += pfrac * sm[p].m_class_span_wsq[0];
								const float asp = sm[p].m_cmax[3] - sm[p].m_cmin[3];
								dp_sp1 += pfrac * ctx.m_cw_f[3] * asp * asp;
							}
						}
						else
						{
							continue; // Never assign direct DP slam to incompatible CEMs!
						}

						if (ctx.m_has_best && ((double)dp_slam >= get_tuple_bnb_thresh(t)))
							continue;

						const uint32_t hdr = get_header_bits(num_parts, true, t.m_is_mixed != 0);
						if (hdr + m.m_weight_bits > 128u)
							continue;
						const int8_t ep_ise = s_ep_range_for_bits[t.m_total_vals][128u - hdr - m.m_weight_bits];
						if (ep_ise < (int8_t)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE)
							continue;

						float p1_u = 0.0f;
						if ((m.m_gw != ctx.m_bw) || (m.m_gh != ctx.m_bh))
						{
							if (!has_dp_p1_ds[use_ccs])
							{
								compute_ccs_ds_unit(use_ccs, dp_p1_ds_unit[use_ccs]);
								has_dp_p1_ds[use_ccs] = true;
							}
							p1_u = dp_p1_ds_unit[use_ccs][m.m_gh - 2][m.m_gw - 2];
						}
						const float ds_wsse = mp_ds_unit[m.m_gh - 2][m.m_gw - 2] * dp_sp0 + p1_u * dp_sp1;

						const float cw_sum = t.m_has_alpha ? ctx.m_cw_sum_rgba : ctx.m_cw_sum_rgb;
						const float dp_w_gamma = bs.get_geom(m.m_gw, m.m_gh)->m_weight_gamma;
						const float est = analytical_quant_wsse(
							dp_slam, ds_wsse,
							dp_sp0, dp_sp1,
							(uint32_t)ep_ise, m.m_w_ise,
							(float)ctx.m_num_pixels, cw_sum, true, t.m_has_base_scale != 0,
							nullptr, mp_ds_weight, dp_w_gamma);

						if (est < best_dp_cfg.m_est_wsse)
						{
							best_dp_cfg.m_gw = m.m_gw; best_dp_cfg.m_gh = m.m_gh;
							best_dp_cfg.m_w_ise = m.m_w_ise; best_dp_cfg.m_ep_ise = (uint8_t)ep_ise;
							best_dp_cfg.m_dp = 1; best_dp_cfg.m_ccs = (uint8_t)use_ccs;
							memcpy(best_dp_cfg.m_cems, t.m_cems, MAX_PARTITIONS);
							best_dp_cfg.m_est_wsse = est;
							best_dp_cfg.m_airtight_slam = dp_slam;
							has_dp_cfg = true;
						}
					}
				}

				if (has_dp_cfg && (num_shortlist < 24u))
					shortlist[num_shortlist++] = best_dp_cfg;
			}
		}

		// Fast-encode shortlisted configs and insert into top-K pool (heavy QCD+polish deferred to pool winners!)
		for (uint32_t i = 0; i < num_shortlist; i++)
		{
			if (ctx.work_budget_exceeded())
				break;
			// Exact E3 branch-and-bound against dynamically tightened best_wsse
			if (ctx.m_has_best && (shortlist[i].m_airtight_slam < 1e29f))
			{
				bool any_a = false, any_bs = false;
				for (uint32_t p = 0; p < num_parts; p++)
				{
					if (cem_has_alpha(shortlist[i].m_cems[p])) any_a = true;
					if (cem_is_base_scale(shortlist[i].m_cems[p])) any_bs = true;
				}
				if ((double)shortlist[i].m_airtight_slam >= ctx.get_bnb_slam_prune_thresh(any_a, any_bs))
					continue;
			}
			astc_helpers::log_astc_block blk;
			double wsse = 1e30;
			ctx.m_work_units++;
			const bool* pUse_flip = ((shortlist[i].m_gw == ctx.m_bw) && (shortlist[i].m_gh < ctx.m_bh)) ? mp_flip_v
				: ((shortlist[i].m_gh == ctx.m_bh) && (shortlist[i].m_gw < ctx.m_bw)) ? mp_flip_h
				: mp_flip;
			if (!encode_multi_subset_config_fast(ctx, num_parts, up, sm, shortlist[i], blk, wsse, pUse_flip))
				continue;
			ctx.consider_candidate(blk, wsse);
			pool.insert(blk, &up, wsse);
			if (wsse == 0.0)
				return;
		}
	}

	static void polish_mp_pool(block_context& ctx, mp_top_pool& pool)
	{
		const uint32_t extra_passes = (ctx.m_ecfg.m_alt_refine_passes > 1u) ? (ctx.m_ecfg.m_alt_refine_passes - 1u) : ctx.m_ecfg.m_alt_refine_passes;
		if ((extra_passes == 0) && (!ctx.m_ecfg.m_use_qcd) && (!ctx.m_ecfg.m_use_weight_polish))
			return;
		for (uint32_t i = 0; i < pool.m_count; i++)
		{
			if (ctx.work_budget_exceeded())
				break;
			double wsse = pool.m_err[i];
			refine_block_fullres(ctx, pool.m_blks[i], pool.m_parts[i],
				extra_passes, ctx.m_ecfg.m_use_qcd, ctx.m_ecfg.m_use_weight_polish, wsse);
			pool.m_err[i] = wsse;
			ctx.consider_candidate(pool.m_blks[i], wsse);
			if (wsse == 0.0)
				return;
		}

		// Optional high-effort shortlist angular-sum alignment on competitive multi-partition candidates
		if ((ctx.m_pParams->m_angular_align_mode >= cAngularAlignEnabled) && (ctx.m_ecfg.m_ang_shortlist_k > 0) && ctx.m_ecfg.m_ang_allow_multi_part)
		{
			const uint32_t cnt = minimum<uint32_t>(pool.m_count, 6u);
			uint32_t order[6];
			for (uint32_t i = 0; i < cnt; i++) order[i] = i;
			for (uint32_t i = 1; i < cnt; i++)
			{
				const uint32_t key = order[i];
				const double key_err = pool.m_err[key];
				uint32_t j = i;
				while ((j > 0u) && ((key_err < pool.m_err[order[j - 1u]]) || ((key_err == pool.m_err[order[j - 1u]]) && (key < order[j - 1u]))))
				{
					order[j] = order[j - 1u];
					j--;
				}
				order[j] = key;
			}
			uint32_t aligned_cnt = 0;
			for (uint32_t oi = 0; (oi < cnt) && (aligned_cnt < ctx.m_ecfg.m_ang_shortlist_k); oi++)
			{
				if (ctx.work_budget_exceeded())
					break;
				const uint32_t idx = order[oi];
				if (pool.m_blks[idx].m_weight_ise_range > ctx.m_ecfg.m_ang_max_w_ise)
					continue;
				if (pool.m_err[idx] > ctx.m_best_wsse * 1.25)
					continue;
				double wsse = pool.m_err[idx];
				bool tried = false;
				const bool acc = try_angular_weight_align_block(ctx, pool.m_blks[idx], pool.m_parts[idx], wsse, true, &tried);
				if (tried)
				{
					aligned_cnt++;
					pool.m_err[idx] = wsse;
					if (acc)
						ctx.consider_candidate(pool.m_blks[idx], wsse, true);
					if (wsse == 0.0)
						return;
				}
			}
		}
	}

	static ASTCG_NOINLINE void run_multi_subset_search(block_scratch& scratch)
	{
		block_context& ctx = scratch.m_ctx;
		if ((!ctx.m_pParams->m_allow_multi_partition) || (ctx.m_allowed_cem_mask == 0) || ctx.work_budget_exceeded())
			return;

		const uint32_t max_subs = minimum<uint32_t>(ctx.m_ecfg.m_max_subsets, ctx.m_max_partitions);
		if (max_subs < 2)
			return;

		const float eff_min_subset_var = (ctx.m_pParams->m_min_subset_var > 0.0f)
			? ctx.m_pParams->m_min_subset_var
			: (ctx.m_pParams->m_xuastc_rate_friendly ? 36.0f : 0.0f);
		if (eff_min_subset_var > 0.0f)
		{
			const float max_chan_var = maximum(
				maximum(ctx.m_chan_var[0], ctx.m_chan_var[1]),
				maximum(ctx.m_chan_var[2], ctx.m_has_alpha ? ctx.m_chan_var[3] : 0.0f));
			if (max_chan_var < eff_min_subset_var)
				return;
		}

		const uint32_t eff = ctx.m_pParams->m_effort;
		const bool const_rgb_alpha = ctx.m_has_alpha && (eff >= 1u) &&
			(ctx.m_chan_var[0] == 0.0f) && (ctx.m_chan_var[1] == 0.0f) && (ctx.m_chan_var[2] == 0.0f) &&
			(ctx.m_chan_var[3] > 0.0f);
		const double mse_denom = (double)ctx.m_num_pixels *
			(double)(const_rgb_alpha ? ctx.m_cw_f[3] : (ctx.m_has_alpha ? ctx.m_cw_sum_rgba : ctx.m_cw_sum_rgb));
		const bool luma_opaque_like = (eff >= 6u) ? is_luma_opaque_like(ctx) : (ctx.m_is_luma_only && (!ctx.m_has_alpha));
		const bool luma_opaque_small = luma_opaque_like && (ctx.m_num_pixels <= 25u) && (eff <= 7u);
		double skip_p2_wsse = (double)ctx.m_ecfg.m_subset_skip_mse_thresh * mse_denom;
		double skip_p3_wsse = skip_p2_wsse;
		double skip_p4_wsse = skip_p2_wsse;
		if (luma_opaque_small)
		{
			// On small 1-channel opaque luminance blocks (<=25 px, CEM 0/1 = 2 endpoint vals/subset),
			// 1..4 subsets all retain BISE_128..256 endpoints and reach 58-66 dB; RGB-calibrated
			// m_subset_skip_mse_thresh (16..0.5) and m_eo_p3/p4_mse (2.68..59.6) starve 2/3/4-subset wins.
			const double luma_p2_scale = (ctx.m_num_pixels <= 16u) ? 0.12 : 0.22;
			skip_p2_wsse *= luma_p2_scale;
			const double p3_floor = (eff <= 3u) ? 0.65 : (eff <= 5u) ? 0.35 : (eff == 6u) ? 0.15 : 0.05;
			const double p4_floor = (eff <= 5u) ? 0.85 : (eff == 6u) ? 0.30 : 0.10;
			skip_p3_wsse = maximum(skip_p2_wsse * 4.0, p3_floor * mse_denom);
			skip_p4_wsse = maximum(skip_p2_wsse * 10.0, p4_floor * mse_denom);
		}
		else if (ctx.m_use_centiles && (eff <= 7u))
		{
			const centile_profile_desc& eo_cd = s_centile_profiles[ctx.m_pBs->m_bs_idx][ctx.m_centile_prof];
			const bool luma_alpha = ctx.m_is_luma_only && ctx.m_has_alpha;
			const float max_rgb_var_eo = maximum(ctx.m_chan_var[0], maximum(ctx.m_chan_var[1], ctx.m_chan_var[2]));
			const float max_rgb_span_eo = maximum(ctx.m_chan_max[0] - ctx.m_chan_min[0],
				maximum(ctx.m_chan_max[1] - ctx.m_chan_min[1], ctx.m_chan_max[2] - ctx.m_chan_min[2]));
			// Dedicated near-constant-RGB + hard-alpha-edge guard (only tightens p2_eo_wsse; keeps const_rgb_alpha & mse_denom exact).
			const bool near_const_rgb_alpha = ctx.m_has_alpha && (eff >= 1u) && (!const_rgb_alpha) &&
				(max_rgb_var_eo <= 1.0f) && (max_rgb_span_eo <= 4.0f) && (ctx.m_chan_var[3] > 25.0f);
			double eo_scale = 1.0;
			if (eff >= 1u)
			{
				if (const_rgb_alpha)
					eo_scale = (eff <= 4u) ? 0.45 : (eff == 5u) ? 0.40 : 0.15;
				else if (luma_alpha && (eff >= 5u))
					eo_scale = (eff == 5u) ? 0.45 : 0.22;
			}
			const double eo_p2_scale = near_const_rgb_alpha ? minimum(eo_scale, 0.25) : eo_scale;
			const double eo_p2_mse = ((eff == 0u) && (eo_cd.m_eo_p2_mse[0] == 0.0f))
				? ((double)eo_cd.m_eo_p2_mse[1] * 1.5)
				: (double)eo_cd.m_eo_p2_mse[eff];
			const double eo_floor_wsse = (const_rgb_alpha || luma_alpha) ? (2.0 * mse_denom) : 0.0;
			const double eo_p2_floor_wsse = (const_rgb_alpha || luma_alpha || near_const_rgb_alpha) ? (2.0 * mse_denom) : 0.0;
			const double base_p2_eo_wsse = eo_p2_mse * mse_denom;
			const double base_p3_eo_wsse = (double)eo_cd.m_eo_p3_mse[eff] * mse_denom;
			const double base_p4_eo_wsse = (double)eo_cd.m_eo_p4_mse[eff] * mse_denom;
			const double p2_eo_wsse = (eo_p2_scale < 1.0) ? minimum(base_p2_eo_wsse, maximum(eo_p2_floor_wsse, base_p2_eo_wsse * eo_p2_scale)) : base_p2_eo_wsse;
			const double p3_eo_wsse = (eo_scale < 1.0) ? minimum(base_p3_eo_wsse, maximum(eo_floor_wsse, base_p3_eo_wsse * eo_scale)) : base_p3_eo_wsse;
			const double p4_eo_wsse = (eo_scale < 1.0) ? minimum(base_p4_eo_wsse, maximum(eo_floor_wsse, base_p4_eo_wsse * eo_scale)) : base_p4_eo_wsse;
			skip_p2_wsse = maximum(skip_p2_wsse, p2_eo_wsse);
			skip_p3_wsse = maximum(skip_p3_wsse, p3_eo_wsse);
			skip_p4_wsse = maximum(skip_p4_wsse, p4_eo_wsse);
		}

		// For large (>25 px) opaque grayscale/near-luma blocks at eff 5..7, avoid blanket centile early-out reduction
		// (which slows down smooth photographic grayscale by 30-46%); instead, only override early-out when a block
		// sitting in the visible-error band [3.5 MSE, normal_eo] has high contrast and a spiky localized residual
		// (text/UI/sharp-edge outliers like maxE >= 6 and max_sq >= 7.0 * avg_mse).
		const float luma_rgb_span = maximum(ctx.m_chan_max[0] - ctx.m_chan_min[0],
			maximum(ctx.m_chan_max[1] - ctx.m_chan_min[1], ctx.m_chan_max[2] - ctx.m_chan_min[2]));
		auto should_luma_eo_override = [&](double cur_wsse, double skip_wsse, double relaxed_scale, uint32_t min_max_abs, double min_peak_ratio) -> bool
		{
			if ((!ctx.m_use_centiles) || luma_opaque_small || (eff < 5u) || (eff > 7u) || (luma_rgb_span < 80.0f))
				return false;
			const bool cur_luma_like = luma_opaque_like || ((eff >= 6u) && is_luma_opaque_like(ctx));
			if (!cur_luma_like)
				return false;
			const bool luma_lo_mse_ok = (eff >= 6u) && (cur_wsse > 2.5 * mse_denom);
			if ((cur_wsse <= 3.5 * mse_denom) && (!luma_lo_mse_ok))
				return false;
			if (cur_wsse <= skip_wsse * relaxed_scale)
				return false;
			if (!(ctx.m_has_best_unaligned || ctx.m_has_best))
				return false;
			const astc_helpers::log_astc_block& wblk = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_log : ctx.m_best_log;
			color_rgba dec_px[MAX_BLOCK_PIXELS];
			if (!astc_helpers::decode_block(wblk, dec_px, ctx.m_bw, ctx.m_bh, ctx.m_pParams->m_decode_mode))
				return false;
			const double avg_mse = cur_wsse / mse_denom;
			const double cw0 = (double)ctx.m_cw_f[0], cw1 = (double)ctx.m_cw_f[1], cw2 = (double)ctx.m_cw_f[2];
			const double inv_cw = (ctx.m_cw_sum_rgb > 0.0f) ? (1.0 / (double)ctx.m_cw_sum_rgb) : (1.0 / 3.0);
			uint32_t max_abs = 0u;
			double max_px_mse = 0.0;
			const color_rgba* pSrc = ctx.m_pSrc_pixels;
			for (uint32_t i = 0; i < ctx.m_num_pixels; i++)
			{
				const int dr = (int)pSrc[i].r - (int)dec_px[i].r;
				const int dg = (int)pSrc[i].g - (int)dec_px[i].g;
				const int db = (int)pSrc[i].b - (int)dec_px[i].b;
				const uint32_t ad = maximum<uint32_t>((uint32_t)(dr < 0 ? -dr : dr),
					maximum<uint32_t>((uint32_t)(dg < 0 ? -dg : dg), (uint32_t)(db < 0 ? -db : db)));
				if (ad > max_abs) max_abs = ad;
				const double pm = ((double)(dr * dr) * cw0 + (double)(dg * dg) * cw1 + (double)(db * db) * cw2) * inv_cw;
				if (pm > max_px_mse) max_px_mse = pm;
			}
			if (cur_wsse <= 3.5 * mse_denom)
				return (max_abs >= maximum<uint32_t>(min_max_abs, 10u)) && (max_px_mse >= maximum(min_peak_ratio, 14.0) * avg_mse);
			return (max_abs >= min_max_abs) && (max_px_mse >= min_peak_ratio * avg_mse);
		};
		const double luma_eo_relax_p23 = (eff == 5u) ? 0.60 : (eff == 6u) ? 0.45 : 0.35;
		const double luma_eo_relax_p4  = (eff == 5u) ? 0.50 : 0.25;

		// Sparse localized spike & pure 1D-stripe UI early-out overrides for decimated blocks (>=60 px):
		// O(1) kurtosis + skew pre-filters guarantee <0.2% decode overhead on normal textured blocks,
		// while rescuing extreme 1-8px corner/detail spikes (e.g. 143 flat bg + 1 spike) from Stage-B/C/D cutoffs.
		uint32_t spiky_max_c = 0u;
		float spiky_max_span = ctx.m_chan_max[0] - ctx.m_chan_min[0];
		const uint32_t spiky_nch = ctx.m_has_alpha ? 4u : 3u;
		for (uint32_t c = 1u; c < spiky_nch; c++)
		{
			const float sp = ctx.m_chan_max[c] - ctx.m_chan_min[c];
			if (sp > spiky_max_span) { spiky_max_span = sp; spiky_max_c = c; }
		}
		const float spiky_max_var = maximum(maximum(ctx.m_chan_var[0], ctx.m_chan_var[1]),
			maximum(ctx.m_chan_var[2], ctx.m_has_alpha ? ctx.m_chan_var[3] : 0.0f));
		const float spiky_skew = minimum(ctx.m_chan_mean[spiky_max_c] - ctx.m_chan_min[spiky_max_c],
			ctx.m_chan_max[spiky_max_c] - ctx.m_chan_mean[spiky_max_c]);
		const bool spiky_eff_ok = ctx.m_use_centiles && (eff >= 5u) && (eff <= 7u) && (spiky_max_var > 0.0f);
		const float spiky_p2_var_lim = ctx.m_has_alpha ? 0.030f : 0.020f;
		const bool spiky_p2_prefilter_ok = spiky_eff_ok && (ctx.m_num_pixels >= 60u) &&
			(spiky_max_span >= 48.0f) && (spiky_max_var <= spiky_p2_var_lim * spiky_max_span * spiky_max_span) &&
			(spiky_skew <= (ctx.m_has_alpha ? 0.12f : 0.10f) * spiky_max_span);
		const float spiky_low_var_lim = (ctx.m_num_pixels >= 100u) ? 0.020f : ((spiky_skew <= 0.06f * spiky_max_span) ? 0.036f : 0.032f);
		const bool spiky_p2_low_eff_ok = ctx.m_use_centiles && (eff >= 1u) && (eff <= 4u) && (ctx.m_num_pixels >= 60u) &&
			(spiky_max_var > 0.0f) && (spiky_max_span >= ((eff <= 2u) ? 120.0f : 96.0f)) &&
			(spiky_max_var <= spiky_low_var_lim * spiky_max_span * spiky_max_span) && (spiky_skew <= 0.10f * spiky_max_span);
		const bool spiky_p2_low_ultra_ok = ctx.m_use_centiles && (eff >= 1u) && (eff <= 4u) && (ctx.m_num_pixels >= 60u) &&
			(spiky_max_var > 0.0f) && (spiky_max_span >= 96.0f) &&
			(spiky_max_var <= 0.012f * spiky_max_span * spiky_max_span) && (spiky_skew <= 0.025f * spiky_max_span);
		const bool spiky_p3_prefilter_ok = spiky_eff_ok && (ctx.m_num_pixels >= 60u) &&
			(((spiky_max_span >= 120.0f) && (spiky_max_var <= 0.08f * spiky_max_span * spiky_max_span)) ||
			 (ctx.m_has_alpha && (spiky_max_span >= 96.0f) && (spiky_max_var <= 0.025f * spiky_max_span * spiky_max_span)));
		const bool spiky_p3_ultra_ok = spiky_eff_ok && (eff >= 6u) && (ctx.m_num_pixels >= 60u) &&
			(spiky_max_span >= 48.0f) && (spiky_max_var <= 0.016f * spiky_max_span * spiky_max_span) &&
			(spiky_skew <= 0.10f * spiky_max_span);
		const bool spiky_p3_low_eff_ok = ctx.m_use_centiles && (eff >= 3u) && (eff <= 4u) && (ctx.m_num_pixels >= 60u) &&
			ctx.m_has_alpha && (spiky_max_var > 0.0f) && (spiky_max_span >= 96.0f) &&
			(spiky_max_var <= 0.020f * spiky_max_span * spiky_max_span) && (spiky_skew <= 0.10f * spiky_max_span);
		const bool spiky_p4_prefilter_ok = spiky_eff_ok &&
			(((ctx.m_num_pixels >= 60u) && (spiky_max_span >= 120.0f) && (spiky_max_var <= 0.08f * spiky_max_span * spiky_max_span)) ||
			 ((ctx.m_num_pixels >= 60u) && (spiky_max_span >= 96.0f) && (spiky_max_var <= 0.04f * spiky_max_span * spiky_max_span)) ||
			 ((ctx.m_num_pixels >= 36u) && ctx.m_has_alpha && ctx.m_is_luma_only && (spiky_max_span >= 120.0f) && (spiky_max_var <= 0.14f * spiky_max_span * spiky_max_span)));

		// Pure 1D horizontal/vertical UI stripe detector (all rows identical OR all cols identical within <=2 LSB):
		// Fires on <0.01% of natural photos, only checked when a decimated block is about to early-out with high MSE.
		auto is_pure_1d_stripe_eo = [&]() -> bool
		{
			if ((!ctx.m_use_centiles) || (eff < 1u) || (eff > 7u) || (ctx.m_num_pixels < 36u) || (spiky_max_span < 96.0f))
				return false;
			const uint32_t bw = ctx.m_bw, bh = ctx.m_bh;
			const color_rgba* pSrc = ctx.m_pSrc_pixels;
			bool all_rows_const = true;
			for (uint32_t y = 0; (y < bh) && all_rows_const; y++)
			{
				const color_rgba ref = pSrc[y * bw];
				for (uint32_t x = 1u; x < bw; x++)
				{
					const color_rgba px = pSrc[y * bw + x];
					const int dr = (int)px.r - (int)ref.r;
					const int dg = (int)px.g - (int)ref.g;
					const int db = (int)px.b - (int)ref.b;
					const int da = ctx.m_has_alpha ? ((int)px.a - (int)ref.a) : 0;
					if ((dr < -2) || (dr > 2) || (dg < -2) || (dg > 2) || (db < -2) || (db > 2) || (da < -2) || (da > 2))
					{
						all_rows_const = false;
						break;
					}
				}
			}
			if (all_rows_const)
				return true;
			bool all_cols_const = true;
			for (uint32_t x = 0; (x < bw) && all_cols_const; x++)
			{
				const color_rgba ref = pSrc[x];
				for (uint32_t y = 1u; y < bh; y++)
				{
					const color_rgba px = pSrc[y * bw + x];
					const int dr = (int)px.r - (int)ref.r;
					const int dg = (int)px.g - (int)ref.g;
					const int db = (int)px.b - (int)ref.b;
					const int da = ctx.m_has_alpha ? ((int)px.a - (int)ref.a) : 0;
					if ((dr < -2) || (dr > 2) || (dg < -2) || (dg > 2) || (db < -2) || (db > 2) || (da < -2) || (da > 2))
					{
						all_cols_const = false;
						break;
					}
				}
			}
			return all_cols_const;
		};
		auto should_spiky_eo_override = [&](bool prefilter_ok, double cur_wsse, double min_mse, uint32_t min_max_abs, double min_peak_ratio) -> bool
		{
			if ((!prefilter_ok) || (cur_wsse < min_mse * mse_denom) || (!(ctx.m_has_best_unaligned || ctx.m_has_best)))
				return false;
			const astc_helpers::log_astc_block& wblk = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_log : ctx.m_best_log;
			color_rgba dec_px[MAX_BLOCK_PIXELS];
			if (!astc_helpers::decode_block(wblk, dec_px, ctx.m_bw, ctx.m_bh, ctx.m_pParams->m_decode_mode))
				return false;
			const double avg_mse = cur_wsse / mse_denom;
			const double cw0 = (double)ctx.m_cw_f[0], cw1 = (double)ctx.m_cw_f[1], cw2 = (double)ctx.m_cw_f[2];
			const double cw3 = ctx.m_has_alpha ? (double)ctx.m_cw_f[3] : 0.0;
			const double cw_s = const_rgb_alpha ? (double)ctx.m_cw_f[3] : (ctx.m_has_alpha ? (double)ctx.m_cw_sum_rgba : (double)ctx.m_cw_sum_rgb);
			const double inv_cw = (cw_s > 0.0) ? (1.0 / cw_s) : (const_rgb_alpha ? 1.0 : (ctx.m_has_alpha ? 0.25 : (1.0 / 3.0)));
			const double eff_peak_ratio = (ctx.m_num_pixels < 60u) ? minimum(min_peak_ratio, 0.20 * (double)ctx.m_num_pixels) : min_peak_ratio;
			const double peak_thresh = eff_peak_ratio * avg_mse;
			uint32_t max_abs = 0u, spiky_cnt = 0u;
			double max_px_mse = 0.0;
			const color_rgba* pSrc = ctx.m_pSrc_pixels;
			for (uint32_t i = 0; i < ctx.m_num_pixels; i++)
			{
				const int dr = (int)pSrc[i].r - (int)dec_px[i].r;
				const int dg = (int)pSrc[i].g - (int)dec_px[i].g;
				const int db = (int)pSrc[i].b - (int)dec_px[i].b;
				const int da = ctx.m_has_alpha ? ((int)pSrc[i].a - (int)dec_px[i].a) : 0;
				uint32_t ad = maximum<uint32_t>((uint32_t)(dr < 0 ? -dr : dr),
					maximum<uint32_t>((uint32_t)(dg < 0 ? -dg : dg), (uint32_t)(db < 0 ? -db : db)));
				if (ctx.m_has_alpha)
					ad = maximum<uint32_t>(ad, (uint32_t)(da < 0 ? -da : da));
				if (ad > max_abs) max_abs = ad;
				const double pm = ((double)(dr * dr) * cw0 + (double)(dg * dg) * cw1 + (double)(db * db) * cw2 + (double)(da * da) * cw3) * inv_cw;
				if (pm > max_px_mse) max_px_mse = pm;
				if (pm >= peak_thresh) spiky_cnt++;
			}
			return (max_abs >= min_max_abs) && (max_px_mse >= peak_thresh) && (spiky_cnt >= 1u) && (spiky_cnt <= 8u);
		};

		const double unal_wsse0 = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse;
		const bool spiky_p2_ortho_rgba = spiky_eff_ok && ctx.m_has_alpha && (ctx.m_num_pixels >= 64u) &&
			(spiky_max_span >= 180.0f) && (spiky_max_var <= 0.08f * spiky_max_span * spiky_max_span) &&
			(unal_wsse0 >= 4.0 * mse_denom) && (ctx.m_sp_direct_slam >= 0.50f * (float)unal_wsse0);
		const bool spiky_p2_extreme_ok = spiky_eff_ok && (eff >= 6u) && (ctx.m_num_pixels >= 100u) &&
			(spiky_max_span >= 120.0f) && (spiky_max_var <= 0.085f * spiky_max_span * spiky_max_span) &&
			(spiky_skew <= 0.10f * spiky_max_span);
		const double spiky_p2_low_min_mse = 20.0;
		const double stripe_p2_min_mse = (eff >= 5u) ? 4.0 : 10.0;
		const bool stripe_1d_p2_eo = (eff >= 1u) && (eff <= 7u) && (unal_wsse0 >= stripe_p2_min_mse * mse_denom) && is_pure_1d_stripe_eo();
		if ((ctx.m_best_wsse == 0.0) || ((unal_wsse0 <= skip_p2_wsse) &&
			(!should_luma_eo_override(unal_wsse0, skip_p2_wsse, luma_eo_relax_p23, 6u, 7.0)) &&
			(!spiky_p2_ortho_rgba) &&
			(!stripe_1d_p2_eo) &&
			(!should_spiky_eo_override(spiky_p2_prefilter_ok, unal_wsse0, 3.0, 16u, 25.0)) &&
			(!should_spiky_eo_override(spiky_p2_extreme_ok, unal_wsse0, 3.0, 40u, 80.0)) &&
			(!should_spiky_eo_override(spiky_p2_low_eff_ok, unal_wsse0, spiky_p2_low_min_mse, 24u, 20.0)) &&
			(!should_spiky_eo_override(spiky_p2_low_ultra_ok, unal_wsse0, 12.0, 32u, 40.0))))
			return;

		// Save Stage-A single-subset unaligned WSSE so Stage C/D gates stay independent of angular shortlist alignment!
		const double sp_best_wsse = unal_wsse0;

		// Conservative early gate at fast/medium effort using strictly SINGLE-PLANE direct slam error!
		// Never skip on alpha cutout blocks, grayscale blocks, OR blocks whose Stage-A winner used an upsampled grid
		// or low weight precision (e.g. 2-color sharp edges or single-channel masks where 1D slam is identically 0!).
		const astc_helpers::log_astc_block& sp_win_blk = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_log : ctx.m_best_log;
		const bool sp_spatial_limited = (ctx.m_has_best_unaligned || ctx.m_has_best) && (!sp_win_blk.m_solid_color_flag_ldr) &&
			((sp_win_blk.m_grid_width < ctx.m_bw) || (sp_win_blk.m_grid_height < ctx.m_bh) ||
			 (sp_win_blk.m_weight_ise_range < astc_helpers::BISE_8_LEVELS));
		const bool sp_win_is_lum = (ctx.m_has_best_unaligned || ctx.m_has_best) && (!sp_win_blk.m_solid_color_flag_ldr) &&
			cem_is_lum(sp_win_blk.m_color_endpoint_modes[0]);
		const bool near_luma_opaque = (!ctx.m_has_alpha) && (ctx.m_sp_slam_wsse[0] <= (float)(ctx.m_num_pixels * 2u));
		const bool skip_gate_blocked = (ctx.m_has_alpha && (ctx.m_chan_var[3] > 25.0f)) ||
			ctx.m_is_luma_only || sp_win_is_lum || near_luma_opaque || is_luma_opaque_like(ctx) || sp_spatial_limited;
		const double gate2_frac = (ctx.m_pParams->m_effort <= 5) ? 0.03 : 0.02;
		if ((ctx.m_pParams->m_effort <= 6) && (!skip_gate_blocked) && (sp_best_wsse < 4.0 * mse_denom) && (ctx.m_sp_direct_slam < (float)(sp_best_wsse * gate2_frac)))
			return;

		// Lazily compute secondary PCA eigenvector (m_axis2) only now that Stage B/C is actually running at eff >= 2
		// (or at eff == 1 strictly on high-error non-collinear multi-color triads).
		const bool need_e1_eig2 = (eff == 1u) && (!ctx.m_is_luma_only) &&
			(ctx.m_sp_direct_slam > 0.15f * ctx.m_total_wvar) && (sp_best_wsse >= 36.0 * mse_denom);
		if (((eff >= 2u) || need_e1_eig2) && (!ctx.m_block_pca_has_eig2))
		{
			ensure_block_pca_eig2_from_shared_cov(ctx.m_fullres_sc, ctx.m_cw_sqrt, ctx.m_has_alpha ? 0xFu : 0x7u, ctx.m_block_pca, ctx.m_pSimd);
			ctx.m_block_pca_has_eig2 = true;
		}

		const uint32_t mp_polish_k = (ctx.m_pParams->m_effort <= 2) ? 2u : (ctx.m_pParams->m_effort <= 4) ? 3u : (ctx.m_pParams->m_effort <= 6) ? 4u : (ctx.m_pParams->m_effort <= 8) ? 5u : 6u;

		// Stage B: 2-subset search (enable targeted 2-subset DP on hard 4x4 varying-alpha at e2/e3 and hard 4x4/5x4 RGB at e3)
		bool p2_ran_zero = false;
		if ((max_subs >= 2) && (ctx.m_ecfg.m_p2_stage2_top > 0) && (ctx.m_ecfg.m_p2_configs_per_pat > 0))
		{
			const bool p2_dp_eff = ctx.m_ecfg.m_p2_dual_plane ||
				((eff >= 2u) && (eff <= 3u) && (ctx.m_num_pixels <= 16u) &&
				 ctx.m_has_alpha && (ctx.m_chan_var[3] > 0.0f) && (sp_best_wsse >= 18.0 * mse_denom)) ||
				((eff == 3u) && (!ctx.m_has_alpha) && (ctx.m_num_pixels <= 20u) && (sp_best_wsse >= 64.0 * mse_denom));
			uint16_t pats2[64];
			const uint32_t cnt2 = find_best_partitions_2(scratch, pats2, minimum<uint32_t>(ctx.m_ecfg.m_p2_stage2_top, 64u), 64u, p2_dp_eff ? 1 : 0);
			p2_ran_zero = (cnt2 == 0u);
			const auto& ptable = ctx.m_pBs->m_parts[0];
			mp_top_pool pool;
			pool.init(mp_polish_k);
			for (uint32_t i = 0; i < cnt2; i++)
			{
				if (ctx.work_budget_exceeded())
					break;
				encode_partition_candidates(ctx, 2, ptable[pats2[i]], ctx.m_ecfg.m_p2_configs_per_pat, p2_dp_eff, pool);
				if (ctx.m_best_wsse == 0.0)
					return;
			}
			polish_mp_pool(ctx, pool);
		}

		// If Stage B promoted a small (<=25 px) near-luma block into a luminance CEM (e.g. CEM 6 -> CEM [0,0]),
		// apply the small-luma Stage C/D early-out floors before deciding whether to run Stage C/D.
		if ((!luma_opaque_small) && (ctx.m_num_pixels <= 25u) && (eff >= 6u) && (eff <= 7u) && is_luma_opaque_like(ctx))
		{
			const double p3_floor = (eff == 6u) ? 0.15 : 0.05;
			const double p4_floor = (eff == 6u) ? 0.30 : 0.10;
			skip_p3_wsse = minimum(skip_p3_wsse, maximum(skip_p2_wsse * 4.0, p3_floor * mse_denom));
			skip_p4_wsse = minimum(skip_p4_wsse, maximum(skip_p2_wsse * 10.0, p4_floor * mse_denom));
		}

		const double unal_wsse_p3 = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse;
		const bool rgba_small_var_a = ctx.m_has_alpha && (ctx.m_chan_var[3] > 0.0f) && (ctx.m_num_pixels <= 36u);
		if (rgba_small_var_a && ((eff == 3u) || (eff == 4u)) && (ctx.m_max_partitions >= 3u))
			skip_p3_wsse = minimum(skip_p3_wsse, ((ctx.m_num_pixels <= 16u) ? 16.0 : 28.0) * mse_denom);
		const bool rgba_lean_p3 = (rgba_small_var_a && (ctx.m_max_partitions >= 3u) &&
			(((eff == 1u) && (unal_wsse_p3 > ((ctx.m_num_pixels <= 16u) ? 48.0 : 72.0) * mse_denom)) ||
			 ((eff == 2u) && (unal_wsse_p3 > ((ctx.m_num_pixels <= 16u) ? 16.0 : 28.0) * mse_denom)))) ||
			(((eff == 1u) || (eff == 2u)) && ctx.m_has_alpha && (ctx.m_chan_var[3] > 0.0f) && (ctx.m_num_pixels > 36u) &&
			 (ctx.m_num_pixels <= 64u) && (ctx.m_max_partitions >= 3u) && (unal_wsse_p3 >= 900.0 * mse_denom));
		const bool p2_has_win = ctx.m_has_best_unaligned || ctx.m_has_best;
		const astc_helpers::log_astc_block& p2_wblk = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_log : ctx.m_best_log;
		const bool p2_zero_dp_rescue_p3 = p2_ran_zero && p2_has_win && (!p2_wblk.m_solid_color_flag_ldr) &&
			p2_wblk.m_dual_plane && rgba_small_var_a && (eff >= 3u) && (eff <= 5u) && (ctx.m_max_partitions >= 3u) &&
			(unal_wsse_p3 >= 8.0 * mse_denom);
		const bool luma_spiky_p3 = (spiky_max_var > 0.0f) && (spiky_max_var <= 0.09f * spiky_max_span * spiky_max_span);
		const bool pure_luma_e67 = ctx.m_is_luma_only && (!ctx.m_has_alpha) && (eff >= 6u) && (eff <= 7u);
		const double luma_p3_relax = luma_spiky_p3 ? minimum(luma_eo_relax_p23, 0.25) : luma_eo_relax_p23;
		const uint32_t luma_p3_min_abs = (luma_spiky_p3 || (pure_luma_e67 && (unal_wsse_p3 >= 5.0 * mse_denom))) ? 8u : 12u;
		const double luma_p3_min_peak = luma_spiky_p3 ? 7.0 : (pure_luma_e67 ? 11.0 : 16.0);
		const double stripe_p3_min_mse = (eff >= 6u) ? 8.0 : 25.0;
		const bool stripe_1d_p3_eo = (eff >= 3u) && (eff <= 7u) && (unal_wsse_p3 >= stripe_p3_min_mse * mse_denom) && is_pure_1d_stripe_eo();
		if ((ctx.m_best_wsse == 0.0) || (((unal_wsse_p3 <= skip_p3_wsse) && (!rgba_lean_p3) && (!p2_zero_dp_rescue_p3)) &&
			(!should_luma_eo_override(unal_wsse_p3, skip_p3_wsse, luma_p3_relax, luma_p3_min_abs, luma_p3_min_peak)) &&
			(!stripe_1d_p3_eo) &&
			(!should_spiky_eo_override(spiky_p3_prefilter_ok, unal_wsse_p3, 4.0, 24u, 25.0)) &&
			(!should_spiky_eo_override(spiky_p3_prefilter_ok && (eff >= 6u) && ctx.m_has_alpha, unal_wsse_p3, 4.2, 20u, 30.0)) &&
			(!should_spiky_eo_override(spiky_p3_ultra_ok, unal_wsse_p3, 6.0, 28u, 60.0)) &&
			(!should_spiky_eo_override(spiky_p3_low_eff_ok, unal_wsse_p3, 12.0, 24u, 20.0))) || ctx.work_budget_exceeded())
			return;

		// Stage C: 3-subset search (plus lean high-error RGBA p=3 at e1/e2 and boosted e3/e4 on <=36px varying-alpha blocks)
		const bool skip_stage_c_slam = (!rgba_lean_p3) && (!p2_zero_dp_rescue_p3) &&
			(ctx.m_pParams->m_effort <= 6) && (!skip_gate_blocked) &&
			(ctx.m_sp_direct_slam < (float)(sp_best_wsse * 0.08));
		if ((((max_subs >= 3) && (ctx.m_ecfg.m_p3_stage2_top > 0) && (ctx.m_ecfg.m_p3_configs_per_pat > 0)) || rgba_lean_p3) && (!skip_stage_c_slam))
		{

			const bool rgba_e3_boost = rgba_small_var_a && ((eff == 3u) || (eff == 4u)) && (unal_wsse_p3 >= 28.0 * mse_denom);
			const uint32_t p3_restarts = rgba_lean_p3 ? 1u : (rgba_e3_boost ? maximum<uint32_t>(ctx.m_ecfg.m_p3_kmeans_restarts, 2u) : ctx.m_ecfg.m_p3_kmeans_restarts);
			const uint32_t p3_s1_top = rgba_lean_p3 ? ((eff == 1u) ? 8u : 12u) : (rgba_e3_boost ? maximum<uint32_t>(ctx.m_ecfg.m_p3_stage1_top, 18u) : ctx.m_ecfg.m_p3_stage1_top);
			const uint32_t p3_s2_top = rgba_lean_p3 ? ((eff == 1u) ? 1u : 2u) : (rgba_e3_boost ? maximum<uint32_t>(ctx.m_ecfg.m_p3_stage2_top, 3u) : ctx.m_ecfg.m_p3_stage2_top);
			const uint32_t p3_cfgs = rgba_lean_p3 ? 1u : ctx.m_ecfg.m_p3_configs_per_pat;
			const bool p3_dp = rgba_lean_p3 ? false : ctx.m_ecfg.m_p3_dual_plane;

			uint16_t pats3[64];
			const uint32_t cnt3 = find_best_partitions_3_or_4(
				scratch, 3, p3_restarts, p3_s1_top,
				pats3, minimum<uint32_t>(p3_s2_top, 64u), 64u);
			const auto& ptable = ctx.m_pBs->m_parts[1];
			mp_top_pool pool;
			pool.init(mp_polish_k);
			for (uint32_t i = 0; i < cnt3; i++)
			{
				if (ctx.work_budget_exceeded())
					break;
				encode_partition_candidates(ctx, 3, ptable[pats3[i]], p3_cfgs, p3_dp, pool);
				if (ctx.m_best_wsse == 0.0)
					return;
			}
			polish_mp_pool(ctx, pool);
		}

		const double unal_wsse_p4 = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse;
		const bool rgba_lean_p4 = (rgba_small_var_a && ((eff == 3u) || (eff == 4u)) && (ctx.m_max_partitions >= 4u) &&
			(unal_wsse_p4 >= 64.0 * mse_denom)) ||
			(((eff == 3u) || (eff == 4u)) && ctx.m_has_alpha && (ctx.m_chan_var[3] > 0.0f) && (ctx.m_num_pixels > 36u) &&
			 (ctx.m_max_partitions >= 4u) && (unal_wsse_p4 >= 1250.0 * mse_denom));
		const double luma_p4_relax = pure_luma_e67 ? 0.14 : (luma_spiky_p3 ? minimum(luma_eo_relax_p4, 0.15) : luma_eo_relax_p4);
		const uint32_t luma_p4_min_abs = pure_luma_e67 ? 10u : 12u;
		const double luma_p4_min_peak = pure_luma_e67
			? ((unal_wsse_p4 >= 0.50 * skip_p4_wsse) ? 8.0 : 20.0)
			: (luma_spiky_p3 ? 10.0 : 16.0);
		if ((ctx.m_best_wsse == 0.0) || (((unal_wsse_p4 <= skip_p4_wsse) && (!rgba_lean_p4)) && (!should_luma_eo_override(unal_wsse_p4, skip_p4_wsse, luma_p4_relax, luma_p4_min_abs, luma_p4_min_peak)) && (!should_spiky_eo_override(spiky_p4_prefilter_ok, unal_wsse_p4, 0.25, 16u, 32.0))) || ctx.work_budget_exceeded())
			return;

		// Stage D: 4-subset search (single-plane only per ASTC spec)
		if (((max_subs >= 4) && (ctx.m_ecfg.m_p4_stage2_top > 0) && (ctx.m_ecfg.m_p4_configs_per_pat > 0)) || rgba_lean_p4)
		{
			if ((!rgba_lean_p4) && (ctx.m_pParams->m_effort <= 6) && (!skip_gate_blocked) && (ctx.m_sp_direct_slam < (float)(sp_best_wsse * 0.15)))
				return;

			uint16_t pats4[64];
			const uint32_t p4_restarts = rgba_lean_p4 ? 1u : ((ctx.m_pParams->m_effort >= 7) ? 3u : ((ctx.m_pParams->m_effort >= 5) ? 2u : 1u));
			const uint32_t p4_s1_top = rgba_lean_p4 ? 12u : ctx.m_ecfg.m_p4_stage1_top;
			const uint32_t p4_s2_top = rgba_lean_p4 ? 1u : ctx.m_ecfg.m_p4_stage2_top;
			const uint32_t p4_cfgs = rgba_lean_p4 ? 1u : ctx.m_ecfg.m_p4_configs_per_pat;
			const uint32_t cnt4 = find_best_partitions_3_or_4(
				scratch, 4, p4_restarts, p4_s1_top,
				pats4, minimum<uint32_t>(p4_s2_top, 64u), 64u);
			const auto& ptable = ctx.m_pBs->m_parts[2];
			mp_top_pool pool;
			pool.init(minimum<uint32_t>(mp_polish_k, 3u));
			for (uint32_t i = 0; i < cnt4; i++)
			{
				if (ctx.work_budget_exceeded())
					break;
				encode_partition_candidates(ctx, 4, ptable[pats4[i]], p4_cfgs, false, pool);
				if (ctx.m_best_wsse == 0.0)
					return;
			}
			polish_mp_pool(ctx, pool);
		}
	}

	// Probe suboptimal multi-partition CEM encoding (m_uses_suboptimal_cem_encoding = true):
	// Forces multi-partition CEM header on a uniform-CEM block, stepping endpoint_ise_range down onto an
	// alternate trit/quint BISE lattice that can occasionally match endpoint colors more closely.
	static void try_suboptimal_cem_probe(const block_context& ctx, astc_helpers::log_astc_block& blk, double& wsse)
	{
		if (!ctx.m_allow_suboptimal_cem || blk.m_solid_color_flag_ldr || ctx.work_budget_exceeded())
			return;
		const uint32_t P = blk.m_num_partitions;
		if ((P <= 1) || blk.m_uses_suboptimal_cem_encoding)
			return;

		for (uint32_t p = 1; p < P; p++)
			if (blk.m_color_endpoint_modes[p] != blk.m_color_endpoint_modes[0])
				return; // already uses multi-partition CEM encoding

		const uint32_t total_vals = astc_helpers::get_total_endpoint_vals(blk);
		const uint32_t num_w = astc_helpers::get_total_weights(blk);
		const uint32_t wbits = (uint32_t)astc_helpers::get_ise_sequence_bits((int)num_w, blk.m_weight_ise_range);
		const uint32_t hdr = get_header_bits(P, blk.m_dual_plane, true);
		if (hdr + wbits > 128u)
			return;

		const int8_t new_ep_ise = s_ep_range_for_bits[total_vals][128u - hdr - wbits];
		if ((new_ep_ise < (int8_t)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE) || (new_ep_ise == (int8_t)blk.m_endpoint_ise_range))
			return;

		const int16_t u_idx = ctx.m_pBs->m_seed_to_unique[P - 2][blk.m_partition_id];
		if (u_idx < 0)
			return;
		const unique_partition* pUp = &ctx.m_pBs->m_parts[P - 2][u_idx];

		astc_helpers::log_astc_block trial(blk);
		trial.m_uses_suboptimal_cem_encoding = true;
		trial.m_endpoint_ise_range = (uint8_t)new_ep_ise;

		// Re-solve endpoints directly against the current upsampled weights in the new endpoint BISE lattice
		full_astc_block_decoder cur_dec;
		cur_dec.init(blk, *ctx.m_pBs, ctx.m_is_srgb, pUp, ctx.m_pSimd, ctx.src_u8());
		uint8_t w0_u8[MAX_BLOCK_PIXELS_PAD], w1_u8[MAX_BLOCK_PIXELS_PAD];
		cur_dec.upsample_weights(w0_u8, w1_u8);
		float t0[MAX_BLOCK_PIXELS], t1[MAX_BLOCK_PIXELS];
		for (uint32_t i = 0; i < ctx.m_num_pixels; i++)
		{
			t0[i] = (float)w0_u8[i] * (1.0f / 64.0f);
			if (trial.m_dual_plane) t1[i] = (float)w1_u8[i] * (1.0f / 64.0f);
		}

		const uint32_t cem = trial.m_color_endpoint_modes[0];
		const uint32_t nvals = astc_helpers::get_num_cem_values(cem);
		for (uint32_t p = 0; p < P; p++)
		{
			const uint32_t cnt = (uint32_t)(pUp->m_subset_ofs[p + 1] - pUp->m_subset_ofs[p]);
			const uint8_t* pIdx = pUp->m_subset_texels + pUp->m_subset_ofs[p];
			float lo[4] = {}, hi[4] = {};
			refine_subset_endpoints_ls(cem, trial.m_dual_plane, trial.m_color_component_selector,
				ctx.m_ch, t0, trial.m_dual_plane ? t1 : nullptr, cnt, pIdx, ctx.m_cw_f, lo, hi, ctx.m_pSimd);
			if (!encode_cem_endpoints(cem, lo, hi, (uint32_t)new_ep_ise, ctx.m_cw_f, ctx.m_pParams->m_allow_blue_contraction, trial.m_endpoints + p * nvals))
				return;
		}

		full_astc_block_decoder tdec;
		tdec.init(trial, *ctx.m_pBs, ctx.m_is_srgb, pUp, ctx.m_pSimd, ctx.src_u8());
		double err = tdec.eval_block_wsse(ctx.m_pSrc_pixels, ctx.m_cw);
		polish_weights_incremental(trial, tdec, ctx.m_pSrc_pixels, ctx.m_cw, 1, 1, err);
		if (err < wsse)
		{
			blk = trial;
			wsse = err;
		}
	}

	// Stage E: Suboptimal CEM probe + discrete endpoint polish + weight polish on one candidate block
	static void run_stage_e_polish(const block_context& ctx, astc_helpers::log_astc_block& blk, double& wsse)
	{
		if (blk.m_solid_color_flag_ldr || (wsse <= 0.0) || (!ctx.m_ecfg.m_use_endpoint_polish))
			return;

		try_suboptimal_cem_probe(ctx, blk, wsse);

		const unique_partition* pUp = nullptr;
		if (blk.m_num_partitions > 1)
		{
			const int16_t u_idx = ctx.m_pBs->m_seed_to_unique[blk.m_num_partitions - 2][blk.m_partition_id];
			assert(u_idx >= 0);
			if (u_idx >= 0)
				pUp = &ctx.m_pBs->m_parts[blk.m_num_partitions - 2][u_idx];
		}

		full_astc_block_decoder dec;
		dec.init(blk, *ctx.m_pBs, ctx.m_is_srgb, pUp, ctx.m_pSimd, ctx.src_u8());
		if (polish_endpoints_incremental(blk, dec, pUp, ctx.m_pSrc_pixels, ctx.m_cw,
			ctx.m_pParams->m_allow_blue_contraction, ctx.m_ecfg.m_endpoint_polish_passes, wsse))
		{
			if (ctx.m_ecfg.m_use_weight_polish)
			{
				polish_weights_incremental(blk, dec, ctx.m_pSrc_pixels, ctx.m_cw,
					ctx.m_ecfg.m_weight_polish_passes, ctx.m_ecfg.m_weight_polish_radius, wsse);
			}
		}
	}

	// Guaranteed-legal on-demand fallback builder for Debug & Release recovery (!ctx.m_has_best or pack/XUASTC failure).
	// Never runs on the normal hot path; builds and compares both constant-mean and bounded 1-subset fitted candidates
	// (plus void-extent when permitted) while honoring m_allowed_cem_mask, m_allow_void_extent, m_allow_blue_contraction,
	// and m_xuastc_ldr_subset_only. Self-contained: builds local channel buffers directly from ctx.m_pSrc_pixels.
	static ASTCG_NOINLINE bool try_build_verified_fallback_block(
		const block_context& ctx,
		astc_helpers::log_astc_block& out_log,
		astc_helpers::astc_block& out_phys,
		double& out_wsse)
	{
		const block_size_tables& bs_tbl = *ctx.m_pBs;
		const encode_params& params = *ctx.m_pParams;
		const uint32_t num_pixels = ctx.m_num_pixels;

		// Build self-contained local channel buffers & stats directly from ctx.m_pSrc_pixels
		// (safe even if caller constructed a minimal block_context without analyze_block()).
		assert(num_pixels > 0u);
		float ch_buf[4][MAX_BLOCK_PIXELS_PAD];
		uint32_t sum_u32[4] = { 0u, 0u, 0u, 0u };

		for (uint32_t i = 0; i < num_pixels; i++)
		{
			const color_rgba& px = ctx.m_pSrc_pixels[i];
			const uint32_t r = px.r, g = px.g, b = px.b, a = px.a;
			ch_buf[0][i] = (float)r;
			ch_buf[1][i] = (float)g;
			ch_buf[2][i] = (float)b;
			ch_buf[3][i] = (float)a;
			sum_u32[0] += r;
			sum_u32[1] += g;
			sum_u32[2] += b;
			sum_u32[3] += a;
		}

		const float inv_n = 1.0f / (float)num_pixels;
		float chan_mean[4];
		for (uint32_t c = 0; c < 4; c++)
			chan_mean[c] = clampf((float)sum_u32[c] * inv_n, 0.0f, 255.0f);

		bool found = false;
		astc_helpers::log_astc_block best_log;
		astc_helpers::astc_block best_phys;
		double best_wsse = 1e300;
		best_log.clear();
		memset(&best_phys, 0, sizeof(best_phys));

		auto try_verify_and_keep = [&](const astc_helpers::log_astc_block& cand) -> bool
		{
			if (params.m_xuastc_ldr_subset_only && (find_xuastc_trial_mode_index(ctx.m_bw, ctx.m_bh, cand) < -1))
				return false;

			astc_helpers::astc_block phys;
			if (!astc_helpers::pack_astc_block(phys, cand))
				return false;

			double wsse = 0.0;
			if (cand.m_solid_color_flag_ldr)
			{
				const int r = cand.m_solid_color[0] >> 8;
				const int g = cand.m_solid_color[1] >> 8;
				const int b = cand.m_solid_color[2] >> 8;
				const int a = cand.m_solid_color[3] >> 8;
				uint64_t s = 0;
				for (uint32_t i = 0; i < num_pixels; i++)
				{
					const int dr = r - (int)ctx.m_pSrc_pixels[i].r;
					const int dg = g - (int)ctx.m_pSrc_pixels[i].g;
					const int db = b - (int)ctx.m_pSrc_pixels[i].b;
					const int da = a - (int)ctx.m_pSrc_pixels[i].a;
					s += (uint64_t)(dr * dr) * ctx.m_cw[0] + (uint64_t)(dg * dg) * ctx.m_cw[1] +
						(uint64_t)(db * db) * ctx.m_cw[2] + (uint64_t)(da * da) * ctx.m_cw[3];
				}
				wsse = (double)s;
			}
			else
			{
				full_astc_block_decoder fdec;
				fdec.init(cand, bs_tbl, ctx.m_is_srgb, nullptr, ctx.m_pSimd, ctx.src_u8());
				wsse = fdec.eval_block_wsse(ctx.m_pSrc_pixels, ctx.m_cw);
			}

			if ((!std::isfinite(wsse)) || (wsse < 0.0))
				return false;

			if ((!found) || (wsse < best_wsse))
			{
				found = true;
				best_log = cand;
				best_phys = phys;
				best_wsse = wsse;
			}
			return true;
		};

		if (ctx.m_allowed_cem_mask != 0)
		{
			// Prefer general-purpose CEMs first, then any permitted CEM in the effective mask
			static const uint8_t s_pref_cems[10] = {
				astc_helpers::CEM_LDR_RGBA_DIRECT,
				astc_helpers::CEM_LDR_RGB_DIRECT,
				astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET,
				astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET,
				astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A,
				astc_helpers::CEM_LDR_RGB_BASE_SCALE,
				astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT,
				astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS,
				astc_helpers::CEM_LDR_LUM_DIRECT,
				astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS
			};

			const uint32_t hdr = get_header_bits(1, false, false);
			uint32_t verified_cems = 0;

			for (uint32_t ci = 0; (ci < 10u) && (verified_cems < 2u); ci++)
			{
				const uint32_t cem = s_pref_cems[ci];
				if ((ctx.m_allowed_cem_mask & (1u << cem)) == 0)
					continue;
				const uint32_t nvals = astc_helpers::get_num_cem_values(cem);

				// Explicitly select up to 3 distinct legal modes for this CEM:
				//   0: min_wbits_mi   - smallest m_weight_bits (maximizes endpoint bit budget for constant & low-bit fits)
				//   1: finest_bal_mi  - largest grid (gw*gh) with ep_ise >= BISE_32_LEVELS (fallback >= BISE_16_LEVELS, else any)
				//   2: fine_weight_mi - highest w_ise with ep_ise >= BISE_32_LEVELS (helps smooth ramps on large footprints)
				int min_wbits_mi = -1;
				int finest_bal_mi = -1;
				int finest_bal_tier = -1; // 2: ep>=32, 1: ep>=16, 0: any legal
				int fine_weight_mi = -1;
				int fine_weight_tier = -1;

				for (int mi = 0; mi < (int)bs_tbl.m_sp_modes.size(); mi++)
				{
					const grid_mode_entry& m = bs_tbl.m_sp_modes[(size_t)mi];
					if (hdr + (uint32_t)m.m_weight_bits > 128u)
						continue;
					const int8_t ep_ise = s_ep_range_for_bits[nvals][128u - hdr - (uint32_t)m.m_weight_bits];
					if (ep_ise < (int8_t)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE)
						continue;

					const uint32_t m_grid = (uint32_t)m.m_gw * (uint32_t)m.m_gh;

					if (min_wbits_mi < 0)
					{
						min_wbits_mi = mi;
					}
					else
					{
						const grid_mode_entry& cur = bs_tbl.m_sp_modes[(size_t)min_wbits_mi];
						const uint32_t cur_grid = (uint32_t)cur.m_gw * (uint32_t)cur.m_gh;
						if ((m.m_weight_bits < cur.m_weight_bits) ||
							((m.m_weight_bits == cur.m_weight_bits) && (m_grid > cur_grid)) ||
							((m.m_weight_bits == cur.m_weight_bits) && (m_grid == cur_grid) && (m.m_w_ise > cur.m_w_ise)))
						{
							min_wbits_mi = mi;
						}
					}

					const int tier = (ep_ise >= (int8_t)astc_helpers::BISE_32_LEVELS) ? 2 :
						((ep_ise >= (int8_t)astc_helpers::BISE_16_LEVELS) ? 1 : 0);

					if (finest_bal_mi < 0)
					{
						finest_bal_mi = mi;
						finest_bal_tier = tier;
					}
					else
					{
						const grid_mode_entry& cur = bs_tbl.m_sp_modes[(size_t)finest_bal_mi];
						const uint32_t cur_grid = (uint32_t)cur.m_gw * (uint32_t)cur.m_gh;
						const bool better_tier = (tier > finest_bal_tier);
						const bool same_tier_better = (tier == finest_bal_tier) &&
							((m_grid > cur_grid) || ((m_grid == cur_grid) && (m.m_w_ise > cur.m_w_ise)));
						if (better_tier || same_tier_better)
						{
							finest_bal_mi = mi;
							finest_bal_tier = tier;
						}
					}

					if (fine_weight_mi < 0)
					{
						fine_weight_mi = mi;
						fine_weight_tier = tier;
					}
					else
					{
						const grid_mode_entry& cur = bs_tbl.m_sp_modes[(size_t)fine_weight_mi];
						const uint32_t cur_grid = (uint32_t)cur.m_gw * (uint32_t)cur.m_gh;
						const bool better_tier = (tier > fine_weight_tier);
						const bool same_tier_better = (tier == fine_weight_tier) &&
							((m.m_w_ise > cur.m_w_ise) || ((m.m_w_ise == cur.m_w_ise) && (m_grid > cur_grid)));
						if (better_tier || same_tier_better)
						{
							fine_weight_mi = mi;
							fine_weight_tier = tier;
						}
					}
				}

				int mode_list[3];
				uint32_t num_modes = 0;
				auto add_unique_mode = [&](int mi)
				{
					if (mi < 0) return;
					for (uint32_t k = 0; k < num_modes; k++)
						if (mode_list[k] == mi) return;
					mode_list[num_modes++] = mi;
				};
				add_unique_mode(finest_bal_mi);
				add_unique_mode(fine_weight_mi);
				add_unique_mode(min_wbits_mi);

				bool cem_verified = false;
				for (uint32_t k = 0; k < num_modes; k++)
				{
					const grid_mode_entry& m = bs_tbl.m_sp_modes[(size_t)mode_list[k]];
					const int8_t ep_ise = s_ep_range_for_bits[nvals][128u - hdr - (uint32_t)m.m_weight_bits];
					const uint32_t gw = m.m_gw;
					const uint32_t gh = m.m_gh;
					const uint32_t num_grid = gw * gh;
					const bool grid_is_fullres = (gw == ctx.m_bw) && (gh == ctx.m_bh);

					// 1. Constant-mean legal candidate (tested on min_wbits_mi or if nothing verified yet for this CEM)
					if ((mode_list[k] == min_wbits_mi) || (!cem_verified))
					{
						astc_helpers::log_astc_block const_cand;
						const_cand.clear();
						const_cand.m_grid_width = (uint8_t)gw;
						const_cand.m_grid_height = (uint8_t)gh;
						const_cand.m_weight_ise_range = m.m_w_ise;
						const_cand.m_endpoint_ise_range = (uint8_t)ep_ise;
						const_cand.m_dual_plane = false;
						const_cand.m_color_component_selector = 0;
						const_cand.m_num_partitions = 1;
						const_cand.m_partition_id = 0;
						const_cand.m_color_endpoint_modes[0] = (uint8_t)cem;

						if (!encode_cem_endpoints_or_reduced_seed(cem, chan_mean, chan_mean, (uint32_t)ep_ise, ctx.m_cw_f, params.m_allow_blue_contraction, const_cand.m_endpoints))
							memset(const_cand.m_endpoints, 0, sizeof(const_cand.m_endpoints));

						if (try_verify_and_keep(const_cand))
							cem_verified = true;
					}

					// 2. Bounded 1-subset fitted candidate (downsampled grid + PCA/luma seed + 2 LS/weight iters)
					astc_helpers::log_astc_block fit_cand;
					fit_cand.clear();
					fit_cand.m_grid_width = (uint8_t)gw;
					fit_cand.m_grid_height = (uint8_t)gh;
					fit_cand.m_weight_ise_range = m.m_w_ise;
					fit_cand.m_endpoint_ise_range = (uint8_t)ep_ise;
					fit_cand.m_dual_plane = false;
					fit_cand.m_color_component_selector = 0;
					fit_cand.m_num_partitions = 1;
					fit_cand.m_partition_id = 0;
					fit_cand.m_color_endpoint_modes[0] = (uint8_t)cem;

					float grid_ch_storage[4][MAX_BLOCK_PIXELS_PAD];
					const float (*grid_ch)[MAX_BLOCK_PIXELS_PAD] = ch_buf;
					if (!grid_is_fullres)
					{
						float tmp_ds[4][MAX_GRID_WEIGHTS];
						pseudoinverse_downsample_rgba(ctx.m_bw, ctx.m_bh, gw, gh, ch_buf, tmp_ds, 4u, ctx.m_pSimd);
						for (uint32_t c = 0; c < 4; c++)
						{
							for (uint32_t i = 0; i < num_grid; i++)
								grid_ch_storage[c][i] = clampf(tmp_ds[c][i], 0.0f, 255.0f);
						}
						grid_ch = grid_ch_storage;
					}

					const bool has_a = cem_has_alpha(cem);
					float lo[4] = { 0, 0, 0, 255.0f }, hi[4] = { 0, 0, 0, 255.0f };

					if (cem_is_lum(cem))
					{
						const float inv_wrgb = 1.0f / maximum(ctx.m_cw_sum_rgb, EPS_SMALL);
						float lmin = 255.0f, lmax = 0.0f;
						float lum_arr[MAX_BLOCK_PIXELS] = {};
						for (uint32_t i = 0; i < num_grid; i++)
						{
							const float l = clampf((grid_ch[0][i] * ctx.m_cw_f[0] + grid_ch[1][i] * ctx.m_cw_f[1] + grid_ch[2][i] * ctx.m_cw_f[2]) * inv_wrgb, 0.0f, 255.0f);
							lum_arr[i] = l;
							if (l < lmin) lmin = l;
							if (l > lmax) lmax = l;
						}
						if (lmin > lmax) { lmin = lmax = lum_arr[0]; }
						lo[0] = lo[1] = lo[2] = lmin;
						hi[0] = hi[1] = hi[2] = lmax;
						if (has_a)
						{
							float lum_buf[4][MAX_BLOCK_PIXELS_PAD];
							for (uint32_t i = 0; i < num_grid; i++)
							{
								lum_buf[0][i] = lum_arr[i];
								lum_buf[1][i] = 0.0f;
								lum_buf[2][i] = 0.0f;
								lum_buf[3][i] = clampf(grid_ch[3][i], 0.0f, 255.0f);
							}
							const float la_sq[4] = { safe_sqrtf(ctx.m_cw_sum_rgb), 1.0f, 1.0f, ctx.m_cw_sqrt[3] };
							pca_fit_result la_fit;
							weighted_pca_fit(lum_buf, num_grid, nullptr, la_sq, 0x9u, false, la_fit, ctx.m_pSimd);
							lo[0] = lo[1] = lo[2] = la_fit.m_lo[0];
							hi[0] = hi[1] = hi[2] = la_fit.m_hi[0];
							lo[3] = la_fit.m_lo[3];
							hi[3] = la_fit.m_hi[3];
						}
					}
					else
					{
						pca_fit_result pfit;
						weighted_pca_fit(grid_ch, num_grid, nullptr, ctx.m_cw_sqrt,
							has_a ? 0xFu : 0x7u, cem_is_base_scale(cem), pfit, ctx.m_pSimd);
						for (uint32_t c = 0; c < 4; c++)
						{
							lo[c] = pfit.m_lo[c];
							hi[c] = pfit.m_hi[c];
						}
						if (!has_a)
						{
							lo[3] = 255.0f;
							hi[3] = 255.0f;
						}
					}

					if (encode_cem_endpoints_or_reduced_seed(cem, lo, hi, (uint32_t)ep_ise, ctx.m_cw_f, params.m_allow_blue_contraction, fit_cand.m_endpoints))
					{
						const auto& wtab = astc_helpers::g_dequant_tables.get_weight_tab(m.m_w_ise);
						full_astc_block_decoder fdec;
						fdec.init(fit_cand, bs_tbl, ctx.m_is_srgb, nullptr, ctx.m_pSimd, ctx.src_u8());

						auto project_grid_weights = [&]()
						{
							float w0_g[MAX_BLOCK_PIXELS], w1_g[MAX_BLOCK_PIXELS];
							compute_ideal_fullres_weights(num_grid, 1u, nullptr, false, 0u, fdec.m_ep8, grid_ch, ctx.m_cw_f, w0_g, w1_g, ctx.m_pSimd);
							for (uint32_t g = 0; g < num_grid; g++)
								fit_cand.m_weights[g] = wtab.m_val_to_ise[round_clamp_i(w0_g[g], 0, 64)];
						};

						project_grid_weights();
						double fit_wsse = fdec.eval_block_wsse(ctx.m_pSrc_pixels, ctx.m_cw);

						for (uint32_t it = 0; (it < 2u) && std::isfinite(fit_wsse) && (fit_wsse > 0.0); it++)
						{
							if (grid_is_fullres)
								polish_weights_incremental(fit_cand, fdec, ctx.m_pSrc_pixels, ctx.m_cw, 1u, 1, fit_wsse);
							else
								refine_weights_gd(fit_cand, fdec, ctx.m_pSrc_pixels, ch_buf, ctx.m_cw, ctx.m_cw_f, fit_wsse);

							uint8_t up0[MAX_BLOCK_PIXELS_PAD], up1[MAX_BLOCK_PIXELS_PAD];
							fdec.upsample_weights(up0, up1);
							float t0[MAX_BLOCK_PIXELS];
							for (uint32_t i = 0; i < num_pixels; i++)
								t0[i] = (float)up0[i] * (1.0f / 64.0f);

							float ref_lo[4], ref_hi[4];
							refine_subset_endpoints_ls(cem, false, 0u, ch_buf, t0, nullptr, num_pixels, nullptr,
								ctx.m_cw_f, ref_lo, ref_hi, ctx.m_pSimd);

							uint8_t trial_ep[18];
							if (encode_cem_endpoints(cem, ref_lo, ref_hi, (uint32_t)ep_ise, ctx.m_cw_f, params.m_allow_blue_contraction, trial_ep))
							{
								astc_helpers::log_astc_block trial_blk(fit_cand);
								memcpy(trial_blk.m_endpoints, trial_ep, nvals);
								full_astc_block_decoder tdec;
								tdec.init(trial_blk, bs_tbl, ctx.m_is_srgb, nullptr, ctx.m_pSimd, ctx.src_u8());
								const double twsse = tdec.eval_block_wsse(ctx.m_pSrc_pixels, ctx.m_cw);
								if (std::isfinite(twsse) && (twsse < fit_wsse))
								{
									fit_cand = trial_blk;
									fit_wsse = twsse;
									fdec.init(fit_cand, bs_tbl, ctx.m_is_srgb, nullptr, ctx.m_pSimd, ctx.src_u8());
								}
							}
						}

						if (try_verify_and_keep(fit_cand))
							cem_verified = true;
					}
				}

				if (cem_verified)
					verified_cems++;
			}
		}

		if (params.m_allow_void_extent)
		{
			const uint32_t r = (uint32_t)round_clamp_i(chan_mean[0], 0, 255);
			const uint32_t g = (uint32_t)round_clamp_i(chan_mean[1], 0, 255);
			const uint32_t b = (uint32_t)round_clamp_i(chan_mean[2], 0, 255);
			const uint32_t a = (uint32_t)round_clamp_i(chan_mean[3], 0, 255);
			astc_helpers::log_astc_block solid_blk;
			astc_helpers::set_ldr_solid_block(solid_blk, r, g, b, a);
			try_verify_and_keep(solid_blk);
		}

		if (!found)
			return false;

		out_log = best_log;
		out_phys = best_phys;
		out_wsse = best_wsse;
		return true;
	}

	// Unified Debug & Release finalization: validates XUASTC compliance & packs the block, invokes
	// try_build_verified_fallback_block() on any failure in BOTH Debug and Release, reports exact WSSE,
	// and asserts post-recovery invariants in Debug builds.
	static bool finalize_and_pack_block_result(
		block_context& ctx,
		block_encode_result& local_res)
	{
		const encode_params& params = *ctx.m_pParams;
		const block_size_tables& bs_tbl = *ctx.m_pBs;
		const color_rgba* pBlock_pixels = ctx.m_pSrc_pixels;
		const uint32_t num_pixels = ctx.m_num_pixels;

		bool packed = false;
		if (ctx.m_has_best)
		{
			bool xuastc_ok = true;
			if (params.m_xuastc_ldr_subset_only)
				xuastc_ok = (find_xuastc_trial_mode_index(ctx.m_bw, ctx.m_bh, ctx.m_best_log) >= -1);

			if (xuastc_ok && astc_helpers::pack_astc_block(local_res.m_phys_block, ctx.m_best_log))
			{
				local_res.m_log_block = ctx.m_best_log;
				packed = true;
			}
		}

		if (!packed)
		{
			// Pack recovery: select the lowest-WSSE packable block across {m_best_unaligned_log} U ctx.m_cands
			// so the single best packable candidate is chosen once and published consistently to out_result and out_candidates[0].
			double best_rec_wsse = 1e30;
			if (ctx.m_has_best_unaligned)
			{
				bool xuastc_ok = true;
				if (params.m_xuastc_ldr_subset_only)
					xuastc_ok = (find_xuastc_trial_mode_index(ctx.m_bw, ctx.m_bh, ctx.m_best_unaligned_log) >= -1);

				astc_helpers::astc_block unal_phys;
				if (xuastc_ok && astc_helpers::pack_astc_block(unal_phys, ctx.m_best_unaligned_log))
				{
					double unaligned_wsse = 0.0;
					if (ctx.m_best_unaligned_log.m_solid_color_flag_ldr)
					{
						const int r = ctx.m_best_unaligned_log.m_solid_color[0] >> 8;
						const int g = ctx.m_best_unaligned_log.m_solid_color[1] >> 8;
						const int b = ctx.m_best_unaligned_log.m_solid_color[2] >> 8;
						const int a = ctx.m_best_unaligned_log.m_solid_color[3] >> 8;
						uint64_t s = 0;
						for (uint32_t i = 0; i < num_pixels; i++)
						{
							const int dr = r - (int)pBlock_pixels[i].r;
							const int dg = g - (int)pBlock_pixels[i].g;
							const int db = b - (int)pBlock_pixels[i].b;
							const int da = a - (int)pBlock_pixels[i].a;
							s += (uint64_t)(dr * dr) * ctx.m_cw[0] + (uint64_t)(dg * dg) * ctx.m_cw[1] +
								(uint64_t)(db * db) * ctx.m_cw[2] + (uint64_t)(da * da) * ctx.m_cw[3];
						}
						unaligned_wsse = (double)s;
					}
					else
					{
						const unique_partition* pUnal_up = nullptr;
						if (ctx.m_best_unaligned_log.m_num_partitions > 1)
						{
							const int16_t u_idx = bs_tbl.m_seed_to_unique[ctx.m_best_unaligned_log.m_num_partitions - 2][ctx.m_best_unaligned_log.m_partition_id];
							assert(u_idx >= 0);
							if (u_idx >= 0)
								pUnal_up = &bs_tbl.m_parts[ctx.m_best_unaligned_log.m_num_partitions - 2][u_idx];
						}
						full_astc_block_decoder unal_dec;
						unal_dec.init(ctx.m_best_unaligned_log, bs_tbl, ctx.m_is_srgb, pUnal_up, ctx.m_pSimd, ctx.src_u8());
						unaligned_wsse = unal_dec.eval_block_wsse(pBlock_pixels, ctx.m_cw);
					}

					if (std::isfinite(unaligned_wsse) && (unaligned_wsse >= 0.0))
					{
						local_res.m_phys_block = unal_phys;
						local_res.m_log_block = ctx.m_best_unaligned_log;
						ctx.m_has_best = true;
						ctx.m_best_log = ctx.m_best_unaligned_log;
						ctx.m_best_wsse = unaligned_wsse;
						best_rec_wsse = unaligned_wsse;
						local_res.m_angular_align_accepted = false;
						local_res.m_angular_align_wsse_saved = 0.0;
						packed = true;
					}
				}
			}

			if (ctx.m_cand_count > 0u)
			{
				// Filter finite non-negative candidates before sorting (preserves strict weak ordering even under synthetic inputs).
				uint32_t order[MAX_BLOCK_CANDIDATES];
				uint32_t valid_cnt = 0u;
				for (uint32_t i = 0u; i < ctx.m_cand_count; i++)
				{
					const double wi = ctx.m_cands[i].m_wsse;
					if (std::isfinite(wi) && (wi >= 0.0))
						order[valid_cnt++] = i;
				}
				basisu::sort(order, order + valid_cnt, [&](uint32_t a, uint32_t b)
				{
					const double wa = ctx.m_cands[a].m_wsse;
					const double wb = ctx.m_cands[b].m_wsse;
					if (wa != wb)
						return wa < wb;
					return ctx.m_cands[a].m_seq < ctx.m_cands[b].m_seq;
				});
				for (uint32_t oi = 0u; oi < valid_cnt; oi++)
				{
					const block_context::raw_candidate& rc = ctx.m_cands[order[oi]];
					if (packed && (rc.m_wsse >= best_rec_wsse))
						break;
					if (params.m_xuastc_ldr_subset_only)
					{
						const int rc_tm_idx = find_xuastc_trial_mode_index(ctx.m_bw, ctx.m_bh, rc.m_log);
						assert(rc_tm_idx >= -1);
						if (rc_tm_idx < -1)
							continue;
					}
					astc_helpers::astc_block rc_phys;
					if (astc_helpers::pack_astc_block(rc_phys, rc.m_log))
					{
						local_res.m_phys_block = rc_phys;
						local_res.m_log_block = rc.m_log;
						ctx.m_has_best = true;
						ctx.m_best_log = rc.m_log;
						ctx.m_best_wsse = rc.m_wsse;
						local_res.m_angular_align_accepted = false;
						local_res.m_angular_align_wsse_saved = 0.0;
						packed = true;
						break;
					}
				}
			}
		}

		if (!packed)
		{
			// Unified Debug & Release recovery: retry with verified fallback block
			double fb_wsse = 0.0;
			if (!try_build_verified_fallback_block(ctx, local_res.m_log_block, local_res.m_phys_block, fb_wsse))
				return false;
			ctx.m_has_best = true;
			ctx.m_best_log = local_res.m_log_block;
			ctx.m_best_wsse = fb_wsse;
			local_res.m_angular_align_accepted = false;
			local_res.m_angular_align_wsse_saved = 0.0;
			packed = true;
		}

		local_res.m_wsse = ctx.m_best_wsse;

		// In XUASTC-only mode, every emitted block MUST map cleanly to an XUASTC trial mode index (>= 0)
		// or void-extent (-1); mapping failure is a hard error. In non-XUASTC mode, m_xuastc_tm_index stays -2.
		local_res.m_xuastc_tm_index = -2;
		if (params.m_xuastc_ldr_subset_only)
		{
			const int tm_idx = find_xuastc_trial_mode_index(ctx.m_bw, ctx.m_bh, local_res.m_log_block);
			assert(tm_idx >= -1);
			if (tm_idx < -1)
				return false;
			local_res.m_xuastc_tm_index = tm_idx;
		}

#if BASISU_DEBUG_CHECKS
		// Post-recovery paranoia check in Debug builds: verify final invariants & bit-exact decode match!
		assert(packed);
		if (params.m_xuastc_ldr_subset_only)
		{
			const bool final_xuastc_ok = astc_helpers::is_block_xuastc_ldr(local_res.m_log_block) && (!local_res.m_log_block.m_uses_suboptimal_cem_encoding);
			assert(final_xuastc_ok);
			BASISU_NOTE_UNUSED(final_xuastc_ok);
		}
		{
			astc_helpers::log_astc_block unpacked;
			const bool unp_ok = astc_helpers::unpack_block(&local_res.m_phys_block, unpacked, ctx.m_bw, ctx.m_bh);
			assert(unp_ok);
			color_rgba ref_px[MAX_BLOCK_PIXELS];
			const bool dec_ok = astc_helpers::decode_block(unpacked, ref_px, ctx.m_bw, ctx.m_bh, params.m_decode_mode);
			assert(dec_ok);
			if (params.m_xuastc_ldr_subset_only)
			{
				const int unp_tm_idx = find_xuastc_trial_mode_index(ctx.m_bw, ctx.m_bh, unpacked);
				assert(unp_tm_idx == local_res.m_xuastc_tm_index);
				BASISU_NOTE_UNUSED(unp_tm_idx);
				color_rgba xu_ref_px[MAX_BLOCK_PIXELS];
				const bool xu_dec_ok = astc_helpers::decode_block_xuastc_ldr(unpacked, xu_ref_px, ctx.m_bw, ctx.m_bh, params.m_decode_mode);
				assert(xu_dec_ok);
				assert(memcmp(xu_ref_px, ref_px, num_pixels * sizeof(color_rgba)) == 0);
				BASISU_NOTE_UNUSED(xu_dec_ok);
			}

			uint64_t ref_wsse = 0;
			for (uint32_t i = 0; i < num_pixels; i++)
			{
				const int dr = (int)ref_px[i].r - (int)pBlock_pixels[i].r;
				const int dg = (int)ref_px[i].g - (int)pBlock_pixels[i].g;
				const int db = (int)ref_px[i].b - (int)pBlock_pixels[i].b;
				const int da = (int)ref_px[i].a - (int)pBlock_pixels[i].a;
				ref_wsse += (uint64_t)(dr * dr) * ctx.m_cw[0] + (uint64_t)(dg * dg) * ctx.m_cw[1] +
					(uint64_t)(db * db) * ctx.m_cw[2] + (uint64_t)(da * da) * ctx.m_cw[3];
			}
			assert((double)ref_wsse == local_res.m_wsse);
			BASISU_NOTE_UNUSED(ref_wsse);
			BASISU_NOTE_UNUSED(unp_ok);
			BASISU_NOTE_UNUSED(dec_ok);
		}
#endif
		BASISU_NOTE_UNUSED(packed);
		return true;
	}

	// Build the final verified, packable, sorted top-K candidate list for a block (called only when requested).
	// Preserves caller capacity (never reallocating/shrinking when out_cands.capacity() >= cap) and returns false on OOM
	// without mutating out_cands or winner_res. Guarantees out_cands[0] always matches winner_res.
	static bool finalize_block_candidates(
		const block_context& ctx,
		block_encode_result& winner_res,
		basisu::vector<block_candidate>& out_cands)
	{
		const encode_params& params = *ctx.m_pParams;
		const uint32_t cap = params.m_max_candidates;
		if (cap == 0u)
		{
			out_cands.resize(0);
			return true;
		}

		// Grow capacity only when needed (basisu::vector::try_reserve shrinks when new_capacity < capacity!).
		if (out_cands.capacity() < cap)
		{
			if (!out_cands.try_reserve(cap))
				return false;
		}
		out_cands.resize(0);

		// Candidate 0 is always the finalized, pack-verified winning block.
		block_candidate win_c;
		win_c.m_phys_block = winner_res.m_phys_block;
		win_c.m_log_block = winner_res.m_log_block;
		win_c.m_wsse = winner_res.m_wsse;
		win_c.m_xuastc_tm_index = winner_res.m_xuastc_tm_index;
		out_cands.push_back(win_c);

		if ((cap > 1u) && (ctx.m_cand_count > 0u))
		{
			uint32_t order[MAX_BLOCK_CANDIDATES];
			uint32_t valid_cnt = 0u;
			for (uint32_t i = 0u; i < ctx.m_cand_count; i++)
			{
				const double wi = ctx.m_cands[i].m_wsse;
				if (std::isfinite(wi) && (wi >= 0.0))
					order[valid_cnt++] = i;
			}
			basisu::sort(order, order + valid_cnt, [&](uint32_t a, uint32_t b)
			{
				const double wa = ctx.m_cands[a].m_wsse;
				const double wb = ctx.m_cands[b].m_wsse;
				if (wa != wb)
					return wa < wb;
				return ctx.m_cands[a].m_seq < ctx.m_cands[b].m_seq;
			});

			const uint64_t win_mode_key = (params.m_candidate_dedup_mode == cCandDedupMode)
				? block_context::compute_candidate_mode_key(winner_res.m_log_block)
				: 0ULL;

			for (uint32_t oi = 0u; (oi < valid_cnt) && (out_cands.size_u32() < cap); oi++)
			{
				const block_context::raw_candidate& rc = ctx.m_cands[order[oi]];
				if ((params.m_candidate_dedup_mode == cCandDedupMode) && (rc.m_key == win_mode_key))
					continue;

				astc_helpers::astc_block phys;
				if (!astc_helpers::pack_astc_block(phys, rc.m_log))
					continue;

				int tm_idx = -2;
				if (params.m_xuastc_ldr_subset_only)
				{
					tm_idx = find_xuastc_trial_mode_index(ctx.m_bw, ctx.m_bh, rc.m_log);
					assert(tm_idx >= -1);
					if (tm_idx < -1)
						continue;
				}

				if (params.m_candidate_dedup_mode == cCandDedupExact)
				{
					bool dup_phys = false;
					for (uint32_t j = 0u; j < out_cands.size_u32(); j++)
					{
						if (memcmp(&out_cands[j].m_phys_block, &phys, sizeof(phys)) == 0)
						{
							dup_phys = true;
							break;
						}
					}
					if (dup_phys)
						continue;
				}

				block_candidate bc;
				bc.m_phys_block = phys;
				bc.m_log_block = rc.m_log;
				bc.m_wsse = rc.m_wsse;
				bc.m_xuastc_tm_index = tm_idx;
				out_cands.push_back(bc);
			}

			// In-place stable insertion sort (zero heap allocation, O(N) common case since [1..N-1] is already sorted;
			// winner stays first on ties) and publish the single index-0 winner to both outputs.
			const uint32_t n_cands = out_cands.size_u32();
			for (uint32_t i = 1u; i < n_cands; i++)
			{
				if (out_cands[i].m_wsse < out_cands[i - 1u].m_wsse)
				{
					const block_candidate key = out_cands[i];
					uint32_t j = i;
					while ((j > 0u) && (key.m_wsse < out_cands[j - 1u].m_wsse))
					{
						out_cands[j] = out_cands[j - 1u];
						j--;
					}
					out_cands[j] = key;
				}
			}
			if (memcmp(&out_cands[0].m_phys_block, &winner_res.m_phys_block, sizeof(winner_res.m_phys_block)) != 0)
			{
				winner_res.m_phys_block = out_cands[0].m_phys_block;
				winner_res.m_log_block = out_cands[0].m_log_block;
				winner_res.m_wsse = out_cands[0].m_wsse;
				winner_res.m_xuastc_tm_index = out_cands[0].m_xuastc_tm_index;
				winner_res.m_angular_align_accepted = false;
				winner_res.m_angular_align_wsse_saved = 0.0;
			}
		}

#if BASISU_DEBUG_CHECKS
		assert((out_cands.size_u32() >= 1u) && (out_cands.size_u32() <= cap));
		assert(memcmp(&out_cands[0].m_phys_block, &winner_res.m_phys_block, sizeof(winner_res.m_phys_block)) == 0);
		assert(out_cands[0].m_wsse == winner_res.m_wsse);
		for (uint32_t ci = 0u; ci < out_cands.size_u32(); ci++)
		{
			const block_candidate& bc = out_cands[ci];
			if (ci > 0u)
				assert(bc.m_wsse >= out_cands[ci - 1u].m_wsse);
			astc_helpers::log_astc_block unp;
			const bool unp_ok = astc_helpers::unpack_block(&bc.m_phys_block, unp, ctx.m_bw, ctx.m_bh);
			assert(unp_ok);
			color_rgba ref_px[MAX_BLOCK_PIXELS];
			const bool dec_ok = astc_helpers::decode_block(unp, ref_px, ctx.m_bw, ctx.m_bh, params.m_decode_mode);
			assert(dec_ok);
			if (params.m_xuastc_ldr_subset_only)
			{
				const bool xu_ok = astc_helpers::is_block_xuastc_ldr(unp) && (!unp.m_uses_suboptimal_cem_encoding);
				assert(xu_ok);
				const int unp_tm = find_xuastc_trial_mode_index(ctx.m_bw, ctx.m_bh, unp);
				assert((unp_tm >= -1) && (unp_tm == bc.m_xuastc_tm_index));
				color_rgba xu_px[MAX_BLOCK_PIXELS];
				const bool xu_dec = astc_helpers::decode_block_xuastc_ldr(unp, xu_px, ctx.m_bw, ctx.m_bh, params.m_decode_mode);
				assert(xu_dec && (memcmp(xu_px, ref_px, ctx.m_num_pixels * sizeof(color_rgba)) == 0));
				BASISU_NOTE_UNUSED(xu_ok);
				BASISU_NOTE_UNUSED(unp_tm);
				BASISU_NOTE_UNUSED(xu_dec);
			}
			uint64_t ref_wsse = 0;
			for (uint32_t i = 0u; i < ctx.m_num_pixels; i++)
			{
				const int dr = (int)ref_px[i].r - (int)ctx.m_pSrc_pixels[i].r;
				const int dg = (int)ref_px[i].g - (int)ctx.m_pSrc_pixels[i].g;
				const int db = (int)ref_px[i].b - (int)ctx.m_pSrc_pixels[i].b;
				const int da = (int)ref_px[i].a - (int)ctx.m_pSrc_pixels[i].a;
				ref_wsse += (uint64_t)(dr * dr) * ctx.m_cw[0] + (uint64_t)(dg * dg) * ctx.m_cw[1] +
					(uint64_t)(db * db) * ctx.m_cw[2] + (uint64_t)(da * da) * ctx.m_cw[3];
			}
			assert((double)ref_wsse == bc.m_wsse);
			BASISU_NOTE_UNUSED(ref_wsse);
			BASISU_NOTE_UNUSED(unp_ok);
			BASISU_NOTE_UNUSED(dec_ok);
		}
#endif
		return true;
	}

	//----------------------------------------------------------------------------------------------------
	// Public Entry Points: compress_block() and compress_image()
	//----------------------------------------------------------------------------------------------------

	struct prepared_encode_state
	{
		const encode_params* m_pParams = nullptr;
		const block_size_tables* m_pBs = nullptr;
		const simd::dispatch_table* m_pSimd = nullptr;
		effort_config m_ecfg;
		uint32_t m_num_pixels = 0;
		uint32_t m_allowed_cem_mask = 0;
		uint32_t m_max_partitions = 4;
		uint32_t m_max_work_units = 0;
		bool m_is_srgb = true;
		bool m_allow_mixed_cems = true;
		bool m_allow_mp_dual_plane = true;
		bool m_allow_suboptimal_cem = true;
		uint32_t m_cw[4];
		float m_cw_f[4];
		float m_cw_sqrt[4];
		float m_cw_sum_rgb = 3.0f;
		float m_cw_sum_rgba = 4.0f;
	};

	static bool init_prepared_encode_state(const encode_params& params, int32_t work_cap_override, prepared_encode_state& out_st)
	{
		if (!params.validate())
			return false;

		const int bs_idx = astc_helpers::find_astc_block_size_index(params.m_block_width, params.m_block_height);
		assert(bs_idx >= 0);
		if (bs_idx < 0)
			return false;

		const block_size_tables& bs_tbl = get_block_size_tables((uint32_t)bs_idx);
		out_st.m_pParams = &params;
		out_st.m_pBs = &bs_tbl;
		out_st.m_pSimd = get_dispatch_table(params.m_simd_isa, params.m_allow_non_deterministic);
		out_st.m_ecfg = g_effort_configs[params.m_effort];
		out_st.m_num_pixels = bs_tbl.m_num_pixels;
		out_st.m_is_srgb = (params.m_decode_mode == astc_helpers::cDecodeModeSRGB8);
		out_st.m_allowed_cem_mask = params.get_effective_cem_mask();
		if (params.m_xuastc_ldr_subset_only)
		{
			out_st.m_max_partitions = minimum<uint32_t>(params.m_max_partitions, 3u);
			out_st.m_allow_mixed_cems = false;
			out_st.m_allow_mp_dual_plane = false;
			out_st.m_allow_suboptimal_cem = false;
		}
		else
		{
			out_st.m_max_partitions = params.m_max_partitions;
			out_st.m_allow_mixed_cems = params.m_allow_mixed_cems;
			out_st.m_allow_mp_dual_plane = params.m_allow_multi_part_dual_plane;
			out_st.m_allow_suboptimal_cem = params.m_allow_suboptimal_cem;
		}
		for (uint32_t c = 0; c < 4u; c++)
		{
			out_st.m_cw[c] = params.m_chan_weights[c];
			out_st.m_cw_f[c] = (float)params.m_chan_weights[c];
			out_st.m_cw_sqrt[c] = safe_sqrtf(out_st.m_cw_f[c]);
		}
		out_st.m_cw_sum_rgb = out_st.m_cw_f[0] + out_st.m_cw_f[1] + out_st.m_cw_f[2];
		out_st.m_cw_sum_rgba = out_st.m_cw_sum_rgb + out_st.m_cw_f[3];

		static const uint32_t s_max_work_units[MAX_EFFORT + 1] = {
			32u, 96u, 160u, 320u, 520u, 840u, 1300u, 2200u, 3600u, 5600u, 8000u
		};
		out_st.m_max_work_units = (work_cap_override >= 0) ? (uint32_t)work_cap_override : s_max_work_units[params.m_effort];
		return true;
	}

	static bool compress_block_prepared(
		const prepared_encode_state& prep,
		const color_rgba* pBlock_pixels,
		block_encode_result& out_result,
		block_scratch* pScratch,
		basisu::vector<block_candidate>* pOut_candidates = nullptr)
	{
		if (!pBlock_pixels)
			return false;

		const encode_params& params = *prep.m_pParams;
		const block_size_tables& bs_tbl = *prep.m_pBs;
		const uint32_t num_pixels = prep.m_num_pixels;

		block_encode_result local_res;
		local_res.m_xuastc_tm_index = -2;
		local_res.m_angular_align_tried = false;
		local_res.m_angular_align_accepted = false;
		local_res.m_angular_align_tried_wise_mask = 0;
		local_res.m_angular_align_wsse_before = 0.0;
		local_res.m_angular_align_wsse_saved = 0.0;

		// Fast path: solid-color block -> LDR void-extent (exact, 0 error; runs before any scratch allocation!)
		if (params.m_allow_void_extent)
		{
			const color_rgba c0 = pBlock_pixels[0];
			bool is_solid = true;
			for (uint32_t i = 1; i < num_pixels; i++)
			{
				if (pBlock_pixels[i] != c0)
				{
					is_solid = false;
					break;
				}
			}
			if (is_solid)
			{
				astc_helpers::set_ldr_solid_block(local_res.m_log_block, c0.r, c0.g, c0.b, c0.a);
				const bool packed = astc_helpers::pack_astc_block(local_res.m_phys_block, local_res.m_log_block);
				assert(packed);
				if (!packed)
					return false;
				if (params.m_xuastc_ldr_subset_only)
				{
					const int tm_idx = find_xuastc_trial_mode_index(params.m_block_width, params.m_block_height, local_res.m_log_block);
					assert(tm_idx == -1);
					if (tm_idx != -1)
						return false;
					local_res.m_xuastc_tm_index = tm_idx;
#if BASISU_DEBUG_CHECKS
					astc_helpers::log_astc_block unp_solid;
					const bool unp_ok = astc_helpers::unpack_block(&local_res.m_phys_block, unp_solid, params.m_block_width, params.m_block_height);
					assert(unp_ok && (find_xuastc_trial_mode_index(params.m_block_width, params.m_block_height, unp_solid) == -1));
					BASISU_NOTE_UNUSED(unp_ok);
#endif
				}
				local_res.m_wsse = 0.0;
				if (pOut_candidates)
				{
					if (params.m_max_candidates > 0u)
					{
						if ((pOut_candidates->capacity() < 1u) && (!pOut_candidates->try_reserve(1u)))
							return false;
						pOut_candidates->resize(0);
						block_candidate solid_c;
						solid_c.m_phys_block = local_res.m_phys_block;
						solid_c.m_log_block = local_res.m_log_block;
						solid_c.m_wsse = 0.0;
						solid_c.m_xuastc_tm_index = local_res.m_xuastc_tm_index;
						pOut_candidates->push_back(solid_c);
					}
					else
					{
						pOut_candidates->resize(0);
					}
				}
				out_result = local_res;
				return true;
			}
		}

		std::unique_ptr<block_scratch> owned_scratch;
		if (!pScratch)
		{
			owned_scratch.reset(new (std::nothrow) block_scratch());
			if (!owned_scratch)
				return false;
			pScratch = owned_scratch.get();
		}

		block_scratch& scratch = *pScratch;
		block_context& ctx = scratch.m_ctx;
#if BASISU_DEBUG_CHECKS && defined(BASISU_ASTCG_POISON_SCRATCH) && BASISU_ASTCG_POISON_SCRATCH
		memset(static_cast<void*>(&ctx), 0xFF, sizeof(ctx));
		::new (static_cast<void*>(&ctx)) block_context();
		// Re-poison arrays inside ctx that aren't default-initialized by block_context(), then run reset_for_block()
		memset(ctx.m_ch, 0xFF, sizeof(ctx.m_ch));
		memset(ctx.m_src_u8, 0xFF, sizeof(ctx.m_src_u8));
		memset(ctx.m_downsample_wsse, 0xFF, sizeof(ctx.m_downsample_wsse));
		memset(ctx.m_sp_slam_wsse, 0xFF, sizeof(ctx.m_sp_slam_wsse));
		memset(ctx.m_sp_span_wsq, 0xFF, sizeof(ctx.m_sp_span_wsq));
		memset(ctx.m_sp_w_qerr_wsse, 0xFF, sizeof(ctx.m_sp_w_qerr_wsse));
		memset(ctx.m_dp_slam_wsse, 0xFF, sizeof(ctx.m_dp_slam_wsse));
		memset(ctx.m_dp_span_wsq0, 0xFF, sizeof(ctx.m_dp_span_wsq0));
		memset(ctx.m_dp_span_wsq1, 0xFF, sizeof(ctx.m_dp_span_wsq1));
		memset(ctx.m_fullres_pca_lo, 0xFF, sizeof(ctx.m_fullres_pca_lo));
		memset(ctx.m_fullres_pca_hi, 0xFF, sizeof(ctx.m_fullres_pca_hi));
		memset(ctx.m_fullres_pca_slam, 0xFF, sizeof(ctx.m_fullres_pca_slam));
		memset(ctx.m_int_m1, 0xFF, sizeof(ctx.m_int_m1));
		memset(ctx.m_int_m2, 0xFF, sizeof(ctx.m_int_m2));
#endif
		ctx.reset_for_block();
		BASISU_ASTCG_SIMD_DISPATCH_HOOK((simd_isa)prep.m_pSimd->m_isa);
		ctx.m_pParams = &params;
		ctx.m_pBs = &bs_tbl;
		ctx.m_pSimd = prep.m_pSimd;
		ctx.m_ecfg = prep.m_ecfg;
		ctx.m_bw = params.m_block_width;
		ctx.m_bh = params.m_block_height;
		ctx.m_num_pixels = num_pixels;
		ctx.m_is_srgb = prep.m_is_srgb;
		ctx.m_pSrc_pixels = pBlock_pixels;
		if (pOut_candidates && (params.m_max_candidates > 1u))
		{
			ctx.m_cand_cap = params.m_max_candidates;
			ctx.m_cand_dedup = params.m_candidate_dedup_mode;
		}

		ctx.m_allowed_cem_mask = prep.m_allowed_cem_mask;
		ctx.m_max_partitions = prep.m_max_partitions;
		ctx.m_allow_mixed_cems = prep.m_allow_mixed_cems;
		ctx.m_allow_mp_dual_plane = prep.m_allow_mp_dual_plane;
		ctx.m_allow_suboptimal_cem = prep.m_allow_suboptimal_cem;

		for (uint32_t c = 0; c < 4u; c++)
		{
			ctx.m_cw[c] = prep.m_cw[c];
			ctx.m_cw_f[c] = prep.m_cw_f[c];
			ctx.m_cw_sqrt[c] = prep.m_cw_sqrt[c];
		}
		ctx.m_cw_sum_rgb = prep.m_cw_sum_rgb;
		ctx.m_cw_sum_rgba = prep.m_cw_sum_rgba;

		ctx.m_work_units = 0u;
		ctx.m_has_work_cap = true;
		ctx.m_max_work_units = prep.m_max_work_units;

		// Analyze block statistics, exact bilinear downsample table, and single-subset PCA metrics
		analyze_block(ctx);
		if ((params.m_effort == 1u) && (!ctx.m_is_srgb) && (!ctx.m_has_alpha))
			ctx.m_ecfg.m_try_mixed_cems = false;

		// Consider a constant-color LDR void-extent block in O(1) via exact integer Steiner identity on m_int_m1/m_int_m2!
		auto try_void_extent = [&]()
		{
			const uint32_t rc[4] = {
				(uint32_t)round_clamp_i(ctx.m_chan_mean[0], 0, 255),
				(uint32_t)round_clamp_i(ctx.m_chan_mean[1], 0, 255),
				(uint32_t)round_clamp_i(ctx.m_chan_mean[2], 0, 255),
				(uint32_t)round_clamp_i(ctx.m_chan_mean[3], 0, 255)
			};
			uint64_t solid_wsse = 0;
			const int64_t n64 = (int64_t)num_pixels;
			for (uint32_t c = 0; c < 4u; c++)
			{
				const int64_t rv = (int64_t)rc[c];
				const int64_t ch_sse = (int64_t)ctx.m_int_m2[c][c] - 2LL * rv * (int64_t)ctx.m_int_m1[c] + n64 * rv * rv;
				assert(ch_sse >= 0);
				solid_wsse += (uint64_t)ch_sse * (uint64_t)ctx.m_cw[c];
			}
			astc_helpers::log_astc_block solid_blk;
			astc_helpers::set_ldr_solid_block(solid_blk, rc[0], rc[1], rc[2], rc[3]);
			ctx.consider_candidate(solid_blk, (double)solid_wsse);
		};
		if (params.m_allow_void_extent)
			try_void_extent();

		// Stage A: Single-subset search (single-plane + dual-plane)
		run_single_subset_search(scratch);

		// Stages B/C/D: Multi-subset search (2, 3, 4 subsets + mixed CEMs + 2/3-subset dual-plane)
		if ((!ctx.m_has_best) || (ctx.m_best_wsse > 0.0))
			run_multi_subset_search(scratch);

		// Fallback recovery if no candidate succeeded (honors m_allow_void_extent, m_allowed_cem_mask, and XUASTC constraints)
		if (!ctx.m_has_best)
		{
			astc_helpers::log_astc_block fb_log;
			astc_helpers::astc_block fb_phys;
			double fb_wsse = 0.0;
			if (try_build_verified_fallback_block(ctx, fb_log, fb_phys, fb_wsse))
				ctx.consider_candidate(fb_log, fb_wsse);
			else
				return false;
		}

		if ((params.m_angular_align_mode == cAngularAlignDisabled) || (ctx.m_ecfg.m_ang_num_spans == 0u))
		{
			run_stage_e_polish(ctx, ctx.m_best_log, ctx.m_best_wsse);
			if (params.m_angular_align_mode != cAngularAlignDisabled)
			{
				local_res.m_angular_align_accepted = false;
				local_res.m_angular_align_wsse_before = ctx.m_best_wsse;
				local_res.m_angular_align_wsse_saved = 0.0;
				local_res.m_angular_align_tried = false;
				local_res.m_angular_align_tried_wise_mask = 0u;
			}
		}
		else
		{
			// Preserve unaligned finalist so aligned vs unaligned comparison is ALWAYS decided post-Stage-E (strict monotonicity!)
			astc_helpers::log_astc_block unaligned_blk = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_log : ctx.m_best_log;
			double unaligned_wsse = ctx.m_has_best_unaligned ? ctx.m_best_unaligned_wsse : ctx.m_best_wsse;

			bool ang_acc = false;
			if ((!ctx.m_best_log.m_solid_color_flag_ldr) && (ctx.m_best_wsse > 0.0))
			{
				const unique_partition* pWin_up = nullptr;
				if (ctx.m_best_log.m_num_partitions > 1)
				{
					const int16_t u_idx = bs_tbl.m_seed_to_unique[ctx.m_best_log.m_num_partitions - 2][ctx.m_best_log.m_partition_id];
					assert(u_idx >= 0);
					if (u_idx >= 0)
						pWin_up = &bs_tbl.m_parts[ctx.m_best_log.m_num_partitions - 2][u_idx];
				}
				// Always run full-budget winner alignment on the final winner (shortlist Point 2 only used lightweight 1-trial budget!)
				ang_acc = try_angular_weight_align_block(ctx, ctx.m_best_log, pWin_up, ctx.m_best_wsse, false, nullptr);
			}

			const bool has_aligned_cand = (ctx.m_best_angular_accepted || ang_acc) && (ctx.m_best_wsse < unaligned_wsse);
			if (has_aligned_cand)
			{
				// Polish BOTH finalists through Stage E and pick strictly by final post-polish decoded WSSE
				run_stage_e_polish(ctx, unaligned_blk, unaligned_wsse);
				ctx.m_best_unaligned_log = unaligned_blk;
				ctx.m_best_unaligned_wsse = unaligned_wsse;
				ctx.m_has_best_unaligned = true;
				run_stage_e_polish(ctx, ctx.m_best_log, ctx.m_best_wsse);
				if (ctx.m_best_wsse < unaligned_wsse)
				{
					local_res.m_angular_align_accepted = true;
					local_res.m_angular_align_wsse_before = unaligned_wsse;
					local_res.m_angular_align_wsse_saved = unaligned_wsse - ctx.m_best_wsse;
				}
				else
				{
					ctx.m_best_log = unaligned_blk;
					ctx.m_best_wsse = unaligned_wsse;
					local_res.m_angular_align_accepted = false;
					local_res.m_angular_align_wsse_before = unaligned_wsse;
					local_res.m_angular_align_wsse_saved = 0.0;
				}
			}
			else
			{
				// No aligned candidate beat the unaligned finalist pre-polish: polish unaligned finalist once (0 extra polish cost)
				ctx.m_best_log = unaligned_blk;
				ctx.m_best_wsse = unaligned_wsse;
				run_stage_e_polish(ctx, ctx.m_best_log, ctx.m_best_wsse);
				local_res.m_angular_align_accepted = false;
				local_res.m_angular_align_wsse_before = ctx.m_best_wsse;
				local_res.m_angular_align_wsse_saved = 0.0;
			}

			local_res.m_angular_align_tried = ctx.m_any_angular_align_tried;
			local_res.m_angular_align_tried_wise_mask = ctx.m_angular_align_tried_wise_mask;
		}

		if (!finalize_and_pack_block_result(ctx, local_res))
			return false;

		if (pOut_candidates)
		{
			if (params.m_max_candidates > 0u)
			{
				if (!finalize_block_candidates(ctx, local_res, *pOut_candidates))
					return false;
			}
			else
			{
				pOut_candidates->resize(0);
			}
		}

		out_result = local_res;
		return true;
	}

	static bool compress_block_with_scratch(
		const encode_params& params,
		const color_rgba* pBlock_pixels,
		block_encode_result& out_result,
		block_scratch* pScratch,
		int32_t work_cap_override = -1,
		basisu::vector<block_candidate>* pOut_candidates = nullptr)
	{
		prepared_encode_state prep;
		if (!pBlock_pixels || !init_prepared_encode_state(params, work_cap_override, prep))
			return false;
		return compress_block_prepared(prep, pBlock_pixels, out_result, pScratch, pOut_candidates);
	}

	block_encode_scratch::block_encode_scratch()
		: m_pImpl(new (std::nothrow) block_scratch())
	{
	}

	block_encode_scratch::~block_encode_scratch()
	{
		delete m_pImpl;
		m_pImpl = nullptr;
	}

	block_encode_scratch::block_encode_scratch(block_encode_scratch&& other) noexcept
		: m_pImpl(other.m_pImpl)
	{
		other.m_pImpl = nullptr;
	}

	block_encode_scratch& block_encode_scratch::operator=(block_encode_scratch&& other) noexcept
	{
		if (this != &other)
		{
			delete m_pImpl;
			m_pImpl = other.m_pImpl;
			other.m_pImpl = nullptr;
		}
		return *this;
	}

	bool compress_block(
		const encode_params& params,
		const color_rgba* pBlock_pixels,
		block_encode_result& out_result,
		basisu::vector<block_candidate>* pOut_candidates,
		block_encode_scratch* pScratch)
	{
		block_scratch* pRaw = nullptr;
		if (pScratch)
		{
			if (!pScratch->m_pImpl)
				pScratch->m_pImpl = new (std::nothrow) block_scratch();
			if (!pScratch->m_pImpl)
				return false;
			pRaw = pScratch->m_pImpl;
		}
		return compress_block_with_scratch(params, pBlock_pixels, out_result, pRaw, -1, pOut_candidates);
	}

	void encode_stats::clear()
	{
		memset(this, 0, sizeof(*this));
	}

	void encode_stats::accumulate(const astc_helpers::log_astc_block& blk, bool compute_pack_bits)
	{
		m_total_blocks++;
		if (astc_helpers::is_block_xuastc_ldr(blk) && (!blk.m_uses_suboptimal_cem_encoding))
			m_xuastc_compliant_blocks++;

		if (compute_pack_bits)
		{
			astc_helpers::astc_block tmp_phys;
			astc_helpers::pack_stats ps;
			ps.clear();
			if (astc_helpers::pack_astc_block(tmp_phys, blk, nullptr, &ps, astc_helpers::cValidateSkipFinalEndpointWeightPacking))
			{
				m_total_header_bits += ps.m_header_bits;
				m_total_endpoint_bits += ps.m_endpoint_bits;
				m_total_weight_bits += ps.m_weight_bits;
			}
		}

		if (blk.m_solid_color_flag_ldr)
		{
			m_void_extent_blocks++;
			return;
		}

		const uint32_t P = blk.m_num_partitions;
		assert((P >= 1) && (P <= MAX_PARTITIONS));
		m_subset_hist[P - 1]++;
		if ((P >= 2) && (blk.m_partition_id < NUM_PARTITION_PATTERNS))
			m_part_seed_hist[P - 2][blk.m_partition_id]++;

		if ((blk.m_endpoint_ise_range >= astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE) &&
			(blk.m_endpoint_ise_range <= astc_helpers::LAST_VALID_ENDPOINT_ISE_RANGE))
			m_endpoint_ise_hist[blk.m_endpoint_ise_range - astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE]++;

		if ((blk.m_weight_ise_range >= astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE) &&
			(blk.m_weight_ise_range <= astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE))
			m_weight_ise_hist[blk.m_weight_ise_range - astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE]++;

		if ((blk.m_grid_width <= MAX_BLOCK_DIM) && (blk.m_grid_height <= MAX_BLOCK_DIM))
			m_grid_dim_hist[blk.m_grid_height][blk.m_grid_width]++;
		const uint32_t gsamples = (uint32_t)blk.m_grid_width * (uint32_t)blk.m_grid_height;
		if (gsamples <= MAX_GRID_WEIGHTS)
			m_grid_samples_hist[gsamples]++;

		if (blk.m_dual_plane)
		{
			m_total_dp_blocks++;
			m_dp_ccs_hist[blk.m_color_component_selector & 3u]++;
			m_dp_subset_hist[P - 1]++;
		}
		if (blk.m_uses_suboptimal_cem_encoding)
			m_total_suboptimal_cem_blocks++;

		bool block_mixed = false;
		bool block_bc = false;
		bool block_bo = false;
		uint32_t block_cem_mask = 0;
		uint32_t ep_ofs = 0;
		for (uint32_t p = 0; p < P; p++)
		{
			const uint32_t cem = blk.m_color_endpoint_modes[p] & 15u;
			const uint32_t nvals = astc_helpers::get_num_cem_values(cem);
			if ((p > 0) && (cem != (blk.m_color_endpoint_modes[0] & 15u)))
				block_mixed = true;

			block_cem_mask |= (1u << cem);
			m_cem_used_hist[cem]++;
			m_cem_used_by_subsets[cem][P - 1]++;
			if (P > 1) m_cem_used_subsets[cem]++;
			if (blk.m_dual_plane) m_cem_used_dp[cem]++;

			if (astc_helpers::used_blue_contraction(cem, blk.m_endpoints + ep_ofs, blk.m_endpoint_ise_range))
			{
				m_cem_used_bc[cem]++;
				block_bc = true;
			}
			if ((cem == astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS) ||
				(cem == astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS) ||
				(cem == astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET) ||
				(cem == astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET))
			{
				block_bo = true;
			}
			ep_ofs += nvals;
		}

		for (uint32_t c = 0; c < 16; c++)
			if (block_cem_mask & (1u << c))
				m_cem_block_hist[c]++;

		if (block_mixed) m_total_mixed_cem_blocks++;
		if (block_bc) m_total_bc_blocks++;
		if (block_bo) m_total_base_ofs_blocks++;
	}

	void encode_stats::accumulate_angular_align(const astc_helpers::log_astc_block& blk, bool tried, bool accepted, double wsse_before, double wsse_saved, uint32_t tried_wise_mask)
	{
		if (wsse_before > 0.0)
			m_angular_align_total_wsse_before += wsse_before;
		if (!tried)
			return;
		m_angular_align_tried_blocks++;
		if (wsse_before > 0.0)
			m_angular_align_tried_wsse_before += wsse_before;
		const double saved = (accepted && (wsse_saved > 0.0)) ? wsse_saved : 0.0;
		if (accepted)
		{
			m_angular_align_accepted_blocks++;
			if (wsse_before > 0.0)
				m_angular_align_accepted_wsse_before += wsse_before;
			m_angular_align_wsse_saved += saved;
			if (saved > m_angular_align_max_wsse_saved)
				m_angular_align_max_wsse_saved = saved;
			if ((wsse_before > 0.0) && (saved > 0.0))
			{
				const double pct = 100.0 * saved / wsse_before;
				if (pct > m_angular_align_max_block_pct)
					m_angular_align_max_block_pct = pct;
			}
			if (!blk.m_solid_color_flag_ldr)
			{
				const uint32_t P = blk.m_num_partitions;
				if ((P >= 1) && (P <= MAX_PARTITIONS))
					m_angular_align_accepted_by_subsets[P - 1]++;
				if (blk.m_dual_plane)
					m_angular_align_accepted_dp_blocks++;
				if ((blk.m_weight_ise_range >= astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE) &&
					(blk.m_weight_ise_range <= astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE))
				{
					const uint32_t win_wi = blk.m_weight_ise_range - astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE;
					m_angular_align_accepted_by_wise[win_wi]++;
					m_angular_align_wsse_saved_by_wise[win_wi] += saved;
				}
			}
		}

		// Credit tried ISE bins from the actual attempted mask (fallback to winner's ISE only when caller omits mask)
		uint32_t mask = tried_wise_mask;
		if ((mask == 0) && (!blk.m_solid_color_flag_ldr) &&
			(blk.m_weight_ise_range >= astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE) &&
			(blk.m_weight_ise_range <= astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE))
		{
			mask = 1u << (blk.m_weight_ise_range - astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE);
		}
		for (uint32_t wi = 0; wi < NUM_WT_ISE_RANGES; wi++)
		{
			if (mask & (1u << wi))
			{
				m_angular_align_tried_by_wise[wi]++;
				if (wsse_before > 0.0)
					m_angular_align_tried_wsse_before_by_wise[wi] += wsse_before;
			}
		}
	}

	void encode_stats::merge(const encode_stats& other)
	{
		m_total_blocks += other.m_total_blocks;
		m_void_extent_blocks += other.m_void_extent_blocks;
		m_xuastc_compliant_blocks += other.m_xuastc_compliant_blocks;
		for (uint32_t i = 0; i < MAX_PARTITIONS; i++)
		{
			m_subset_hist[i] += other.m_subset_hist[i];
			m_dp_subset_hist[i] += other.m_dp_subset_hist[i];
		}
		for (uint32_t p = 0; p < 3; p++)
			for (uint32_t s = 0; s < NUM_PARTITION_PATTERNS; s++)
				m_part_seed_hist[p][s] += other.m_part_seed_hist[p][s];
		for (uint32_t i = 0; i < 16; i++)
		{
			m_cem_block_hist[i] += other.m_cem_block_hist[i];
			m_cem_used_hist[i] += other.m_cem_used_hist[i];
			for (uint32_t p = 0; p < MAX_PARTITIONS; p++)
				m_cem_used_by_subsets[i][p] += other.m_cem_used_by_subsets[i][p];
			m_cem_used_bc[i] += other.m_cem_used_bc[i];
			m_cem_used_subsets[i] += other.m_cem_used_subsets[i];
			m_cem_used_dp[i] += other.m_cem_used_dp[i];
		}
		m_total_bc_blocks += other.m_total_bc_blocks;
		m_total_base_ofs_blocks += other.m_total_base_ofs_blocks;
		m_total_mixed_cem_blocks += other.m_total_mixed_cem_blocks;
		m_total_suboptimal_cem_blocks += other.m_total_suboptimal_cem_blocks;
		m_total_dp_blocks += other.m_total_dp_blocks;
		for (uint32_t i = 0; i < 4; i++)
			m_dp_ccs_hist[i] += other.m_dp_ccs_hist[i];
		for (uint32_t i = 0; i < NUM_EP_ISE_RANGES; i++)
			m_endpoint_ise_hist[i] += other.m_endpoint_ise_hist[i];
		for (uint32_t i = 0; i < NUM_WT_ISE_RANGES; i++)
			m_weight_ise_hist[i] += other.m_weight_ise_hist[i];
		for (uint32_t gh = 0; gh <= MAX_BLOCK_DIM; gh++)
			for (uint32_t gw = 0; gw <= MAX_BLOCK_DIM; gw++)
				m_grid_dim_hist[gh][gw] += other.m_grid_dim_hist[gh][gw];
		for (uint32_t i = 0; i <= MAX_GRID_WEIGHTS; i++)
			m_grid_samples_hist[i] += other.m_grid_samples_hist[i];
		m_total_header_bits += other.m_total_header_bits;
		m_total_endpoint_bits += other.m_total_endpoint_bits;
		m_total_weight_bits += other.m_total_weight_bits;
		m_angular_align_tried_blocks += other.m_angular_align_tried_blocks;
		m_angular_align_accepted_blocks += other.m_angular_align_accepted_blocks;
		m_angular_align_accepted_dp_blocks += other.m_angular_align_accepted_dp_blocks;
		m_angular_align_total_wsse_before += other.m_angular_align_total_wsse_before;
		m_angular_align_tried_wsse_before += other.m_angular_align_tried_wsse_before;
		m_angular_align_accepted_wsse_before += other.m_angular_align_accepted_wsse_before;
		m_angular_align_wsse_saved += other.m_angular_align_wsse_saved;
		if (other.m_angular_align_max_wsse_saved > m_angular_align_max_wsse_saved)
			m_angular_align_max_wsse_saved = other.m_angular_align_max_wsse_saved;
		if (other.m_angular_align_max_block_pct > m_angular_align_max_block_pct)
			m_angular_align_max_block_pct = other.m_angular_align_max_block_pct;
		for (uint32_t i = 0; i < MAX_PARTITIONS; i++)
			m_angular_align_accepted_by_subsets[i] += other.m_angular_align_accepted_by_subsets[i];
		for (uint32_t i = 0; i < NUM_WT_ISE_RANGES; i++)
		{
			m_angular_align_tried_by_wise[i] += other.m_angular_align_tried_by_wise[i];
			m_angular_align_accepted_by_wise[i] += other.m_angular_align_accepted_by_wise[i];
			m_angular_align_tried_wsse_before_by_wise[i] += other.m_angular_align_tried_wsse_before_by_wise[i];
			m_angular_align_wsse_saved_by_wise[i] += other.m_angular_align_wsse_saved_by_wise[i];
		}
	}

	uint32_t encode_stats::get_unique_partition_count(uint32_t num_parts) const
	{
		if ((num_parts < 2) || (num_parts > MAX_PARTITIONS))
			return 0;
		uint32_t cnt = 0;
		const uint32_t pi = num_parts - 2;
		for (uint32_t s = 0; s < NUM_PARTITION_PATTERNS; s++)
			if (m_part_seed_hist[pi][s] > 0)
				cnt++;
		return cnt;
	}

	void encode_stats::print_compact(const char* pPrefix) const
	{
		const char* pre = pPrefix ? pPrefix : "";
		const double inv_blks = (m_total_blocks > 0) ? (100.0 / (double)m_total_blocks) : 0.0;
		printf("%sblks=%llu solid=%.1f%% p1=%.1f%% p2=%.1f%% p3=%.1f%% p4=%.1f%% | dp=%.1f%% bc=%.1f%% bo=%.1f%% mixed=%.1f%%\n",
			pre,
			(unsigned long long)m_total_blocks,
			(double)m_void_extent_blocks * inv_blks,
			(double)m_subset_hist[0] * inv_blks,
			(double)m_subset_hist[1] * inv_blks,
			(double)m_subset_hist[2] * inv_blks,
			(double)m_subset_hist[3] * inv_blks,
			(double)m_total_dp_blocks * inv_blks,
			(double)m_total_bc_blocks * inv_blks,
			(double)m_total_base_ofs_blocks * inv_blks,
			(double)m_total_mixed_cem_blocks * inv_blks);
		printf("%sCEM%% (blk) 0:%.1f 1:%.1f 4:%.1f 5:%.1f 6:%.1f 8:%.1f 9:%.1f 10:%.1f 12:%.1f 13:%.1f\n",
			pre,
			(double)m_cem_block_hist[0] * inv_blks,
			(double)m_cem_block_hist[1] * inv_blks,
			(double)m_cem_block_hist[4] * inv_blks,
			(double)m_cem_block_hist[5] * inv_blks,
			(double)m_cem_block_hist[6] * inv_blks,
			(double)m_cem_block_hist[8] * inv_blks,
			(double)m_cem_block_hist[9] * inv_blks,
			(double)m_cem_block_hist[10] * inv_blks,
			(double)m_cem_block_hist[12] * inv_blks,
			(double)m_cem_block_hist[13] * inv_blks);
	}

	void encode_stats::print(const char* pPrefix) const
	{
		const char* pre = pPrefix ? pPrefix : "";
		const double inv_blks = (m_total_blocks > 0) ? (100.0 / (double)m_total_blocks) : 0.0;
		const uint64_t non_void = m_total_blocks - m_void_extent_blocks;
		const uint64_t multi_sub = m_subset_hist[1] + m_subset_hist[2] + m_subset_hist[3];
		const uint64_t total_sp = (non_void >= m_total_dp_blocks) ? (non_void - m_total_dp_blocks) : 0ULL;
		uint64_t sp_sub[MAX_PARTITIONS] = { 0 };
		for (uint32_t p = 0; p < MAX_PARTITIONS; p++)
			sp_sub[p] = (m_subset_hist[p] >= m_dp_subset_hist[p]) ? (m_subset_hist[p] - m_dp_subset_hist[p]) : 0ULL;
		const double inv_dp = (m_total_dp_blocks > 0) ? (100.0 / (double)m_total_dp_blocks) : 0.0;

		printf("%s=== ASTCG Feature Usage Statistics ===\n", pre);
		printf("%sTotal blocks: %llu (non-void: %llu [%.2f%%], void-extent: %llu [%.2f%%], XUASTC-compliant: %llu [%.2f%%])\n",
			pre, (unsigned long long)m_total_blocks,
			(unsigned long long)non_void, (double)non_void * inv_blks,
			(unsigned long long)m_void_extent_blocks, (double)m_void_extent_blocks * inv_blks,
			(unsigned long long)m_xuastc_compliant_blocks, (double)m_xuastc_compliant_blocks * inv_blks);
		printf("%sFeature blocks: MultiSub=%llu (%.2f%%) | SP=%llu (%.2f%%) | DP=%llu (%.2f%%: R=%.1f%% G=%.1f%% B=%.1f%% A=%.1f%%) | BC=%llu (%.2f%%) | Base+Ofs=%llu (%.2f%%) | MixedCEM=%llu (%.2f%%) | SuboptCEM=%llu (%.2f%%)\n",
			pre,
			(unsigned long long)multi_sub, (double)multi_sub * inv_blks,
			(unsigned long long)total_sp, (double)total_sp * inv_blks,
			(unsigned long long)m_total_dp_blocks, (double)m_total_dp_blocks * inv_blks,
			(double)m_dp_ccs_hist[0] * inv_dp, (double)m_dp_ccs_hist[1] * inv_dp, (double)m_dp_ccs_hist[2] * inv_dp, (double)m_dp_ccs_hist[3] * inv_dp,
			(unsigned long long)m_total_bc_blocks, (double)m_total_bc_blocks * inv_blks,
			(unsigned long long)m_total_base_ofs_blocks, (double)m_total_base_ofs_blocks * inv_blks,
			(unsigned long long)m_total_mixed_cem_blocks, (double)m_total_mixed_cem_blocks * inv_blks,
			(unsigned long long)m_total_suboptimal_cem_blocks, (double)m_total_suboptimal_cem_blocks * inv_blks);
		printf("%sSubsets (all):  1=%7llu (%6.2f%%), 2=%7llu (%6.2f%%, %4u unique), 3=%7llu (%6.2f%%, %4u unique), 4=%7llu (%6.2f%%, %4u unique)\n",
			pre,
			(unsigned long long)m_subset_hist[0], (double)m_subset_hist[0] * inv_blks,
			(unsigned long long)m_subset_hist[1], (double)m_subset_hist[1] * inv_blks, get_unique_partition_count(2),
			(unsigned long long)m_subset_hist[2], (double)m_subset_hist[2] * inv_blks, get_unique_partition_count(3),
			(unsigned long long)m_subset_hist[3], (double)m_subset_hist[3] * inv_blks, get_unique_partition_count(4));
		printf("%s  Single-plane: 1=%7llu (%6.2f%%), 2=%7llu (%6.2f%%),               3=%7llu (%6.2f%%),               4=%7llu (%6.2f%%) | total=%llu (%.2f%%)\n",
			pre,
			(unsigned long long)sp_sub[0], (double)sp_sub[0] * inv_blks,
			(unsigned long long)sp_sub[1], (double)sp_sub[1] * inv_blks,
			(unsigned long long)sp_sub[2], (double)sp_sub[2] * inv_blks,
			(unsigned long long)sp_sub[3], (double)sp_sub[3] * inv_blks,
			(unsigned long long)total_sp, (double)total_sp * inv_blks);
		printf("%s  Dual-plane:   1=%7llu (%6.2f%%), 2=%7llu (%6.2f%%),               3=%7llu (%6.2f%%),               4=%7llu (%6.2f%%) | total=%llu (%.2f%%)\n",
			pre,
			(unsigned long long)m_dp_subset_hist[0], (double)m_dp_subset_hist[0] * inv_blks,
			(unsigned long long)m_dp_subset_hist[1], (double)m_dp_subset_hist[1] * inv_blks,
			(unsigned long long)m_dp_subset_hist[2], (double)m_dp_subset_hist[2] * inv_blks,
			(unsigned long long)m_dp_subset_hist[3], (double)m_dp_subset_hist[3] * inv_blks,
			(unsigned long long)m_total_dp_blocks, (double)m_total_dp_blocks * inv_blks);

		if ((m_total_header_bits + m_total_endpoint_bits + m_total_weight_bits) > 0 && m_total_blocks > 0)
		{
			const double inv_b = 1.0 / (double)m_total_blocks;
			printf("%sAvg bits/block: header=%.2f, endpoints=%.2f, hdr+ep=%.2f, weights=%.2f, total=%.2f\n",
				pre,
				(double)m_total_header_bits * inv_b,
				(double)m_total_endpoint_bits * inv_b,
				(double)(m_total_header_bits + m_total_endpoint_bits) * inv_b,
				(double)m_total_weight_bits * inv_b,
				(double)(m_total_header_bits + m_total_endpoint_bits + m_total_weight_bits) * inv_b);
		}

		uint64_t total_cem_instances = 0;
		for (uint32_t i = 0; i < 16; i++) total_cem_instances += m_cem_used_hist[i];
		const double inv_cems = (total_cem_instances > 0) ? (100.0 / (double)total_cem_instances) : 0.0;
		printf("%sCEM win-rate histogram (blocks=%llu, subset instances=%llu; p1..p4/BC/DP = %% of subset instances):\n",
			pre, (unsigned long long)m_total_blocks, (unsigned long long)total_cem_instances);
		for (uint32_t i = 0; i < 16; i++)
		{
			if (astc_helpers::is_cem_hdr(i))
				continue;
			printf("%s  CEM %2u %-39s: blks=%7llu (%6.2f%%) | subs=%7llu (%6.2f%%) | p1=%6.2f%% p2=%6.2f%% p3=%6.2f%% p4=%6.2f%% | BC=%6.2f%% DP=%6.2f%%\n",
				pre, i, astc_helpers::get_cem_name(i),
				(unsigned long long)m_cem_block_hist[i], (double)m_cem_block_hist[i] * inv_blks,
				(unsigned long long)m_cem_used_hist[i], (double)m_cem_used_hist[i] * inv_cems,
				(double)m_cem_used_by_subsets[i][0] * inv_cems,
				(double)m_cem_used_by_subsets[i][1] * inv_cems,
				(double)m_cem_used_by_subsets[i][2] * inv_cems,
				(double)m_cem_used_by_subsets[i][3] * inv_cems,
				(double)m_cem_used_bc[i] * inv_cems,
				(double)m_cem_used_dp[i] * inv_cems);
		}

		printf("%sEndpoint ISE levels:", pre);
		for (uint32_t i = 0; i < NUM_EP_ISE_RANGES; i++)
			if (m_endpoint_ise_hist[i])
				printf(" %u:%llu(%.1f%%)", astc_helpers::get_ise_levels(astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE + i),
					(unsigned long long)m_endpoint_ise_hist[i], (double)m_endpoint_ise_hist[i] * inv_blks);
		printf("\n%sWeight ISE levels:  ", pre);
		for (uint32_t i = 0; i < NUM_WT_ISE_RANGES; i++)
			if (m_weight_ise_hist[i])
				printf(" %u:%llu(%.1f%%)", astc_helpers::get_ise_levels(astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE + i),
					(unsigned long long)m_weight_ise_hist[i], (double)m_weight_ise_hist[i] * inv_blks);
		printf("\n%sWeight grids:       ", pre);
		for (uint32_t gh = 2; gh <= MAX_BLOCK_DIM; gh++)
			for (uint32_t gw = 2; gw <= MAX_BLOCK_DIM; gw++)
				if (m_grid_dim_hist[gh][gw])
					printf(" %ux%u:%llu(%.1f%%)", gw, gh,
						(unsigned long long)m_grid_dim_hist[gh][gw], (double)m_grid_dim_hist[gh][gw] * inv_blks);
		printf("\n%sGrid samples:       ", pre);
		for (uint32_t s = 1; s <= MAX_GRID_WEIGHTS; s++)
			if (m_grid_samples_hist[s])
				printf(" %u:%llu(%.1f%%)", s,
					(unsigned long long)m_grid_samples_hist[s], (double)m_grid_samples_hist[s] * inv_blks);
		printf("\n");
		if (m_angular_align_tried_blocks > 0)
		{
			auto wsse_gain_db = [](double before, double saved) -> double
			{
				if ((before <= 0.0) || (saved <= 0.0))
					return 0.0;
				const double after = before - saved;
				if (after <= 1e-12)
					return 99.9999;
				return 10.0 * log10(before / after);
			};

			const double rate_tried = 100.0 * (double)m_angular_align_accepted_blocks / (double)m_angular_align_tried_blocks;
			const double rate_all = (m_total_blocks > 0) ? (100.0 * (double)m_angular_align_accepted_blocks / (double)m_total_blocks) : 0.0;
			const double ov_before = (m_angular_align_total_wsse_before > 0.0) ? m_angular_align_total_wsse_before : m_angular_align_tried_wsse_before;
			const double ov_pct = (ov_before > 0.0) ? (100.0 * m_angular_align_wsse_saved / ov_before) : 0.0;
			const double ov_db = wsse_gain_db(ov_before, m_angular_align_wsse_saved);

			if ((m_angular_align_accepted_blocks > 0) && (m_angular_align_wsse_saved > 0.0))
			{
				const double acc_pct = (m_angular_align_accepted_wsse_before > 0.0) ? (100.0 * m_angular_align_wsse_saved / m_angular_align_accepted_wsse_before) : 0.0;
				const double acc_db = wsse_gain_db(m_angular_align_accepted_wsse_before, m_angular_align_wsse_saved);
				const double avg_saved = m_angular_align_wsse_saved / (double)m_angular_align_accepted_blocks;
				printf("%sAngular alignment:   WIN on %llu/%llu tried (%.2f%% of tried, %.2f%% of all) | overall WSSE: -%.2f%% (%+.4f dB, saved %.0f / %.0f)\n",
					pre,
					(unsigned long long)m_angular_align_accepted_blocks, (unsigned long long)m_angular_align_tried_blocks,
					rate_tried, rate_all, ov_pct, ov_db, m_angular_align_wsse_saved, ov_before);
				printf("%sAngular align wins:  on winning blocks: -%.2f%% WSSE (%+.3f dB, avg -%.1f / max -%.1f WSSE, max -%.1f%% blk) | subsets: p1=%llu p2=%llu p3=%llu p4=%llu | DP=%llu\n",
					pre, acc_pct, acc_db, avg_saved, m_angular_align_max_wsse_saved, m_angular_align_max_block_pct,
					(unsigned long long)m_angular_align_accepted_by_subsets[0], (unsigned long long)m_angular_align_accepted_by_subsets[1],
					(unsigned long long)m_angular_align_accepted_by_subsets[2], (unsigned long long)m_angular_align_accepted_by_subsets[3],
					(unsigned long long)m_angular_align_accepted_dp_blocks);
			}
			else
			{
				printf("%sAngular alignment:   NO WIN (0/%llu tried blocks accepted, 0.00%%, +0.0000 dB)\n",
					pre, (unsigned long long)m_angular_align_tried_blocks);
			}

			printf("%sAngular align by K: ", pre);
			for (uint32_t i = 0; i < NUM_WT_ISE_RANGES; i++)
			{
				if (m_angular_align_tried_by_wise[i] > 0)
				{
					const double r = 100.0 * (double)m_angular_align_accepted_by_wise[i] / (double)m_angular_align_tried_by_wise[i];
					const double k_before = m_angular_align_tried_wsse_before_by_wise[i];
					const double k_saved = m_angular_align_wsse_saved_by_wise[i];
					const double k_pct = (k_before > 0.0) ? (100.0 * k_saved / k_before) : 0.0;
					const double k_db = wsse_gain_db(k_before, k_saved);
					printf(" %u:%llu/%llu(%.1f%%,-%.2f%%/%+.3fdB)",
						astc_helpers::get_ise_levels(astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE + i),
						(unsigned long long)m_angular_align_accepted_by_wise[i], (unsigned long long)m_angular_align_tried_by_wise[i],
						r, k_pct, k_db);
				}
			}
			printf("\n");
		}
	}

	bool compress_image(
		const encode_params& params,
		const image& src_img,
		basisu::vector<astc_helpers::astc_block>& out_phys_blocks,
		basisu::vector<astc_helpers::log_astc_block>* pOut_log_blocks,
		job_pool* pJob_pool,
		double* pTotal_wsse,
		encode_stats* pOut_stats,
		basisu::vector<int>* pOut_xuastc_tm_indices,
		image_candidates* pOut_candidates)
	{
		if (!params.validate())
			return false;

		const uint32_t img_w = src_img.get_width();
		const uint32_t img_h = src_img.get_height();
		if (!img_w || !img_h)
			return false;

		const int bs_idx = astc_helpers::find_astc_block_size_index(params.m_block_width, params.m_block_height);
		if (bs_idx < 0)
			return false;

		// Ensure tables for this block size are initialized before spawning worker threads
		get_block_size_tables((uint32_t)bs_idx);

		const uint32_t bw = params.m_block_width;
		const uint32_t bh = params.m_block_height;
		const uint64_t num_blocks_x_u64 = ((uint64_t)img_w + (uint64_t)bw - 1ULL) / (uint64_t)bw;
		const uint64_t num_blocks_y_u64 = ((uint64_t)img_h + (uint64_t)bh - 1ULL) / (uint64_t)bh;
		const uint64_t total_blocks_u64 = num_blocks_x_u64 * num_blocks_y_u64;
		const bool want_cands = (pOut_candidates != nullptr) && (params.m_max_candidates > 0u);
		// Configurable total transient peak candidate memory budget (row staging + flattened CSR output).
		// Each half is capped at (m_max_image_candidates_bytes / 2), guaranteeing total peak <= m_max_image_candidates_bytes
		// (default 2 GiB on 64-bit, 512 MiB on 32-bit/WASM32; 0 = unlimited, bounded by UINT32_MAX/SIZE_MAX + fallible OOM).
		uint64_t max_cands_cap = minimum<uint64_t>((uint64_t)UINT32_MAX, (uint64_t)(SIZE_MAX / sizeof(block_candidate)));
		if (params.m_max_image_candidates_bytes > 0ULL)
		{
			const uint64_t half_budget_bytes = params.m_max_image_candidates_bytes / 2ULL;
			max_cands_cap = minimum<uint64_t>(max_cands_cap, half_budget_bytes / (uint64_t)sizeof(block_candidate));
		}
		if ((total_blocks_u64 == 0ULL) || (total_blocks_u64 > (uint64_t)UINT32_MAX) ||
			(total_blocks_u64 > (uint64_t)(SIZE_MAX / sizeof(astc_helpers::astc_block))) ||
			(pOut_log_blocks && (total_blocks_u64 > (uint64_t)(SIZE_MAX / sizeof(astc_helpers::log_astc_block)))) ||
			(pOut_xuastc_tm_indices && (total_blocks_u64 > (uint64_t)(SIZE_MAX / sizeof(int)))) ||
			(want_cands && ((total_blocks_u64 >= (uint64_t)UINT32_MAX) ||
				((total_blocks_u64 + 1ULL) > (uint64_t)(SIZE_MAX / sizeof(uint32_t))) ||
				(total_blocks_u64 > max_cands_cap))))
			return false;
		const uint32_t num_blocks_x = (uint32_t)num_blocks_x_u64;
		const uint32_t num_blocks_y = (uint32_t)num_blocks_y_u64;
		const uint32_t total_blocks = (uint32_t)total_blocks_u64;

		// Stage into temporary buffers using fallible allocations and swap into caller vectors only after every block succeeds (strong failure safety).
		basisu::vector<astc_helpers::astc_block> tmp_phys_blocks;
		if (!tmp_phys_blocks.try_resize(total_blocks))
			return false;
		basisu::vector<astc_helpers::log_astc_block> tmp_log_blocks;
		if (pOut_log_blocks && (!tmp_log_blocks.try_resize(total_blocks)))
			return false;
		basisu::vector<int> tmp_xuastc_tm_indices;
		if (pOut_xuastc_tm_indices && (!tmp_xuastc_tm_indices.try_resize(total_blocks)))
			return false;

		// Per-row double-valued angular-align sums (28 doubles = 224 B/row) merged in strict row order 0..num_blocks_y-1
		// so encode_stats is 100% bit-identical across thread counts and worker schedules.
		struct row_ang_double_stats
		{
			double m_total_wsse_before = 0.0;
			double m_tried_wsse_before = 0.0;
			double m_accepted_wsse_before = 0.0;
			double m_wsse_saved = 0.0;
			double m_tried_wsse_before_by_wise[encode_stats::NUM_WT_ISE_RANGES] = { 0.0 };
			double m_wsse_saved_by_wise[encode_stats::NUM_WT_ISE_RANGES] = { 0.0 };

			void accumulate(const astc_helpers::log_astc_block& blk, bool tried, bool accepted, double wsse_before, double wsse_saved, uint32_t tried_wise_mask)
			{
				if (wsse_before > 0.0)
					m_total_wsse_before += wsse_before;
				if (!tried)
					return;
				if (wsse_before > 0.0)
					m_tried_wsse_before += wsse_before;
				const double saved = (accepted && (wsse_saved > 0.0)) ? wsse_saved : 0.0;
				if (accepted)
				{
					if (wsse_before > 0.0)
						m_accepted_wsse_before += wsse_before;
					m_wsse_saved += saved;
					if ((!blk.m_solid_color_flag_ldr) &&
						(blk.m_weight_ise_range >= astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE) &&
						(blk.m_weight_ise_range <= astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE))
					{
						const uint32_t win_wi = blk.m_weight_ise_range - astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE;
						m_wsse_saved_by_wise[win_wi] += saved;
					}
				}
				uint32_t mask = tried_wise_mask;
				if ((mask == 0) && (!blk.m_solid_color_flag_ldr) &&
					(blk.m_weight_ise_range >= astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE) &&
					(blk.m_weight_ise_range <= astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE))
				{
					mask = 1u << (blk.m_weight_ise_range - astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE);
				}
				for (uint32_t wi = 0; wi < encode_stats::NUM_WT_ISE_RANGES; wi++)
				{
					if ((mask & (1u << wi)) && (wsse_before > 0.0))
						m_tried_wsse_before_by_wise[wi] += wsse_before;
				}
			}
		};

		basisu::vector<double> row_wsse;
		if (!row_wsse.try_resize(num_blocks_y))
			return false;
		basisu::vector<row_ang_double_stats> row_ang_stats;
		if (pOut_stats && (!row_ang_stats.try_resize(num_blocks_y)))
			return false;
		struct row_cand_slabs
		{
			struct slab
			{
				basisu::vector<block_candidate> m_data;
				size_t m_cap = 0; // exact budget-claimed capacity (never exceeded, avoiding realloc/memcpy)
			};
			basisu::vector<slab> m_slabs;
			size_t m_total_cands = 0;
		};
		basisu::vector<row_cand_slabs> row_cands;
		basisu::vector<basisu::vector<uint32_t>> row_cand_counts;
		if (want_cands)
		{
			if ((!row_cands.try_resize(num_blocks_y)) || (!row_cand_counts.try_resize(num_blocks_y)))
				return false;
		}
		prepared_encode_state prep;
		if (!init_prepared_encode_state(params, -1, prep))
			return false;

		std::atomic<bool> any_failed(false);
		std::atomic<uint64_t> total_row_cand_cap(0ULL);
		auto try_claim_cand_budget = [&](uint64_t min_need, uint64_t desired, uint64_t& out_claimed) -> bool
		{
			uint64_t cur = total_row_cand_cap.load(std::memory_order_relaxed);
			for (;;)
			{
				if (cur > max_cands_cap)
					return false;
				const uint64_t avail = max_cands_cap - cur;
				if (avail < min_need)
					return false;
				const uint64_t take = minimum<uint64_t>(desired, avail);
				if (total_row_cand_cap.compare_exchange_weak(cur, cur + take, std::memory_order_relaxed))
				{
					out_claimed = take;
					return true;
				}
			}
		};

		auto process_row = [&](uint32_t by, encode_stats* pRow_st, block_scratch* pWorker_scratch, basisu::vector<block_candidate>* pWorker_blk_cands)
		{
			color_rgba blk_px[MAX_BLOCK_PIXELS];
			double r_wsse = 0.0;
			row_ang_double_stats* pRow_ang = pOut_stats ? &row_ang_stats[by] : nullptr;
			if (want_cands)
			{
				if (!row_cand_counts[by].try_resize(num_blocks_x))
				{
					any_failed.store(true);
					return;
				}
			}

			for (uint32_t bx = 0; bx < num_blocks_x; bx++)
			{
				if (any_failed.load(std::memory_order_relaxed))
					return;
				const uint64_t x0 = (uint64_t)bx * (uint64_t)bw;
				const uint64_t y0 = (uint64_t)by * (uint64_t)bh;
				const bool is_border = ((x0 + (uint64_t)bw) > (uint64_t)img_w) || ((y0 + (uint64_t)bh) > (uint64_t)img_h);

				if (!is_border)
				{
					const color_rgba* pSrc_base = src_img.get_ptr() + (size_t)y0 * (size_t)img_w + (size_t)x0;
					const size_t row_bytes = (size_t)bw * sizeof(color_rgba);
					for (uint32_t y = 0; y < bh; y++)
						memcpy(blk_px + (size_t)y * (size_t)bw, pSrc_base + (size_t)y * (size_t)img_w, row_bytes);
				}
				else
				{
					// Replicate edge rows/columns on partial border blocks so encoder inputs are always full blocks.
					for (uint32_t y = 0; y < bh; y++)
					{
						const uint32_t sy = ((y0 + (uint64_t)y) < (uint64_t)img_h) ? (uint32_t)(y0 + (uint64_t)y) : (img_h - 1u);
						for (uint32_t x = 0; x < bw; x++)
						{
							const uint32_t sx = ((x0 + (uint64_t)x) < (uint64_t)img_w) ? (uint32_t)(x0 + (uint64_t)x) : (img_w - 1u);
							blk_px[x + y * bw] = src_img(sx, sy);
						}
					}
				}

				block_encode_result res;
				if (!compress_block_prepared(prep, blk_px, res, pWorker_scratch, want_cands ? pWorker_blk_cands : nullptr))
				{
					any_failed.store(true);
					return;
				}

				const size_t blk_idx = (size_t)bx + (size_t)by * (size_t)num_blocks_x;
				tmp_phys_blocks[blk_idx] = res.m_phys_block;
				if (pOut_log_blocks)
					tmp_log_blocks[blk_idx] = res.m_log_block;
				if (pOut_xuastc_tm_indices)
					tmp_xuastc_tm_indices[blk_idx] = res.m_xuastc_tm_index;
				if (want_cands)
				{
					const uint32_t nb_cands = pWorker_blk_cands->size_u32();
					row_cand_counts[by][bx] = nb_cands;
					row_cand_slabs& rcs = row_cands[by];
					// Append into fixed-capacity row slabs (max 2048 cands = 256 KiB/slab) with CAS-clamped budget accounting:
					// zero realloc/memcpy churn during encoding and no spurious +num_blocks_x over-reservations near the cap.
					if (rcs.m_slabs.empty() || ((rcs.m_slabs.back().m_data.size() + (size_t)nb_cands) > rcs.m_slabs.back().m_cap))
					{
						const uint64_t rem_blks = (uint64_t)(num_blocks_x - bx);
						const uint64_t est_per_blk = (bx == 0u) ? (uint64_t)nb_cands
							: maximum<uint64_t>(1ULL, ((uint64_t)rcs.m_total_cands + (uint64_t)nb_cands + (uint64_t)bx) / (uint64_t)(bx + 1u));
						const uint64_t est_rem = minimum<uint64_t>(rem_blks * est_per_blk, 2048ULL);
						const uint64_t desired = maximum<uint64_t>((uint64_t)nb_cands, est_rem);
						uint64_t claimed = 0ULL;
						if (!try_claim_cand_budget((uint64_t)nb_cands, desired, claimed))
						{
							any_failed.store(true);
							return;
						}
						const size_t new_idx = rcs.m_slabs.size();
						if (!rcs.m_slabs.try_resize(new_idx + 1u))
						{
							any_failed.store(true);
							return;
						}
						if (!rcs.m_slabs[new_idx].m_data.try_reserve((size_t)claimed))
						{
							any_failed.store(true);
							return;
						}
						rcs.m_slabs[new_idx].m_cap = (size_t)claimed;
					}
					basisu::vector<block_candidate>& cur_slab = rcs.m_slabs.back().m_data;
					const size_t old_sz = cur_slab.size();
					if (!cur_slab.try_resize(old_sz + (size_t)nb_cands))
					{
						any_failed.store(true);
						return;
					}
					if (nb_cands > 0u)
						memcpy(cur_slab.data() + old_sz, pWorker_blk_cands->data(), (size_t)nb_cands * sizeof(block_candidate));
					rcs.m_total_cands += (size_t)nb_cands;
				}
				if (pRow_st)
				{
					pRow_st->accumulate(res.m_log_block, true);
					pRow_st->accumulate_angular_align(res.m_log_block, res.m_angular_align_tried, res.m_angular_align_accepted,
						res.m_angular_align_wsse_before, res.m_angular_align_wsse_saved, res.m_angular_align_tried_wise_mask);
				}
				if (pRow_ang)
				{
					pRow_ang->accumulate(res.m_log_block, res.m_angular_align_tried, res.m_angular_align_accepted,
						res.m_angular_align_wsse_before, res.m_angular_align_wsse_saved, res.m_angular_align_tried_wise_mask);
				}
				if (pTotal_wsse)
				{
					if (is_border)
					{
						color_rgba dec_px[MAX_BLOCK_PIXELS];
						if (astc_helpers::decode_block(res.m_log_block, dec_px, bw, bh, params.m_decode_mode))
						{
							const uint32_t wr = params.m_chan_weights[0], wg = params.m_chan_weights[1];
							const uint32_t wb = params.m_chan_weights[2], wa = params.m_chan_weights[3];
							uint64_t b_wsse = 0;
							const uint32_t max_y = (uint32_t)minimum<uint64_t>((uint64_t)bh, (uint64_t)img_h - y0);
							const uint32_t max_x = (uint32_t)minimum<uint64_t>((uint64_t)bw, (uint64_t)img_w - x0);
							for (uint32_t y = 0; y < max_y; y++)
							{
								for (uint32_t x = 0; x < max_x; x++)
								{
									const uint32_t ti = x + y * bw;
									const int dr = (int)dec_px[ti].r - (int)blk_px[ti].r;
									const int dg = (int)dec_px[ti].g - (int)blk_px[ti].g;
									const int db = (int)dec_px[ti].b - (int)blk_px[ti].b;
									const int da = (int)dec_px[ti].a - (int)blk_px[ti].a;
									b_wsse += (uint64_t)(dr * dr) * wr + (uint64_t)(dg * dg) * wg +
									          (uint64_t)(db * db) * wb + (uint64_t)(da * da) * wa;
								}
							}
							r_wsse += (double)b_wsse;
						}
						else
						{
							r_wsse += res.m_wsse;
						}
					}
					else
					{
						r_wsse += res.m_wsse;
					}
				}
			}

			row_wsse[by] = r_wsse;
		};

		// Bound full stats accumulators and reusable per-worker heap scratch by worker count (1 in serial, <= num_threads in parallel);
		// merge the 28 double-valued angular-align sums separately from row_ang_stats in strict row order.
		const bool use_parallel = pJob_pool && (pJob_pool->get_total_threads() > 1) && (num_blocks_y > 1);
		const uint32_t num_workers = use_parallel ? minimum<uint32_t>((uint32_t)pJob_pool->get_total_threads(), num_blocks_y) : 1u;
		basisu::vector<std::unique_ptr<block_scratch>> worker_scratches;
		if (!worker_scratches.try_resize(num_workers))
			return false;
		for (uint32_t w = 0; w < num_workers; w++)
		{
			worker_scratches[w].reset(new (std::nothrow) block_scratch());
			if (!worker_scratches[w])
				return false;
		}
		basisu::vector<encode_stats> worker_stats;
		if (pOut_stats)
		{
			if (!worker_stats.try_resize(num_workers))
				return false;
			for (uint32_t w = 0; w < num_workers; w++)
				worker_stats[w].clear();
		}

		basisu::vector<basisu::vector<block_candidate>> worker_blk_cands;
		if (want_cands)
		{
			if (!worker_blk_cands.try_resize(num_workers))
				return false;
			for (uint32_t w = 0; w < num_workers; w++)
			{
				if (!worker_blk_cands[w].try_reserve(params.m_max_candidates))
					return false;
			}
		}

		if (use_parallel)
		{
			// Declare next_row BEFORE wait_guard so reverse destruction order always joins workers before destroying next_row!
			std::atomic<uint64_t> next_row(0);
			struct job_wait_guard
			{
				job_pool* m_pPool;
				std::atomic<bool>* m_pFailed;
				~job_wait_guard()
				{
					if (m_pPool)
					{
						if (m_pFailed) m_pFailed->store(true, std::memory_order_relaxed);
						m_pPool->wait_for_all();
					}
				}
			} wait_guard{ pJob_pool, &any_failed };

			for (uint32_t w = 0; w < num_workers; w++)
			{
				pJob_pool->add_job([&, w]()
				{
					encode_stats* pWst = pOut_stats ? &worker_stats[w] : nullptr;
					block_scratch* pWscr = worker_scratches[w].get();
					basisu::vector<block_candidate>* pWbc = want_cands ? &worker_blk_cands[w] : nullptr;
					for (;;)
					{
						if (any_failed.load(std::memory_order_relaxed))
							break;
						const uint64_t by = next_row.fetch_add(1ULL, std::memory_order_relaxed);
						if (by >= (uint64_t)num_blocks_y)
							break;
						process_row((uint32_t)by, pWst, pWscr, pWbc);
					}
				});
			}
			wait_guard.m_pPool = nullptr;
			pJob_pool->wait_for_all();
		}
		else
		{
			encode_stats* pWst = pOut_stats ? &worker_stats[0] : nullptr;
			block_scratch* pWscr = worker_scratches[0].get();
			basisu::vector<block_candidate>* pWbc = want_cands ? &worker_blk_cands[0] : nullptr;
			for (uint32_t by = 0; by < num_blocks_y; by++)
			{
				if (any_failed.load(std::memory_order_relaxed))
					break;
				process_row(by, pWst, pWscr, pWbc);
			}
		}

		if (any_failed.load())
			return false;

		image_candidates tmp_cands;
		if (want_cands)
		{
			uint64_t total_cands_u64 = 0ULL;
			for (uint32_t by = 0u; by < num_blocks_y; by++)
				total_cands_u64 += (uint64_t)row_cands[by].m_total_cands;
			if ((total_cands_u64 > max_cands_cap) ||
				(!tmp_cands.m_candidates.try_resize((size_t)total_cands_u64)) ||
				(!tmp_cands.m_block_offsets.try_resize((size_t)total_blocks + 1u)))
				return false;
			uint32_t cur_ofs = 0u;
			uint32_t blk_cursor = 0u;
			size_t dst_cursor = 0u;
			for (uint32_t by = 0u; by < num_blocks_y; by++)
			{
				for (uint32_t bx = 0u; bx < num_blocks_x; bx++)
				{
					tmp_cands.m_block_offsets[blk_cursor++] = cur_ofs;
					cur_ofs += row_cand_counts[by][bx];
				}
				row_cand_slabs& rcs = row_cands[by];
				for (size_t si = 0; si < rcs.m_slabs.size(); si++)
				{
					basisu::vector<block_candidate>& sd = rcs.m_slabs[si].m_data;
					if (!sd.empty())
					{
						memcpy(tmp_cands.m_candidates.data() + dst_cursor, sd.data(), sd.size_in_bytes());
						dst_cursor += sd.size();
					}
					sd.clear();
				}
				rcs.m_slabs.clear();
				row_cand_counts[by].clear();
			}
			tmp_cands.m_block_offsets[total_blocks] = cur_ofs;
			assert(cur_ofs == (uint32_t)total_cands_u64);
			assert(dst_cursor == (size_t)total_cands_u64);
		}

		out_phys_blocks.swap(tmp_phys_blocks);
		if (pOut_log_blocks)
			pOut_log_blocks->swap(tmp_log_blocks);
		if (pOut_xuastc_tm_indices)
			pOut_xuastc_tm_indices->swap(tmp_xuastc_tm_indices);
		if (pOut_candidates)
		{
			if (want_cands)
			{
				pOut_candidates->m_candidates.swap(tmp_cands.m_candidates);
				pOut_candidates->m_block_offsets.swap(tmp_cands.m_block_offsets);
			}
			else
			{
				pOut_candidates->clear();
			}
		}

		if (pTotal_wsse)
		{
			double total = 0.0;
			for (uint32_t by = 0; by < num_blocks_y; by++)
				total += row_wsse[by];
			*pTotal_wsse = total;
		}
		if (pOut_stats)
		{
			for (uint32_t w = 0; w < num_workers; w++)
			{
				// Zero schedule-dependent double sums before merging integer histograms and commutative maxes.
				worker_stats[w].m_angular_align_total_wsse_before = 0.0;
				worker_stats[w].m_angular_align_tried_wsse_before = 0.0;
				worker_stats[w].m_angular_align_accepted_wsse_before = 0.0;
				worker_stats[w].m_angular_align_wsse_saved = 0.0;
				memset(worker_stats[w].m_angular_align_tried_wsse_before_by_wise, 0, sizeof(worker_stats[w].m_angular_align_tried_wsse_before_by_wise));
				memset(worker_stats[w].m_angular_align_wsse_saved_by_wise, 0, sizeof(worker_stats[w].m_angular_align_wsse_saved_by_wise));
				pOut_stats->merge(worker_stats[w]);
			}
			for (uint32_t by = 0; by < num_blocks_y; by++)
			{
				const row_ang_double_stats& ra = row_ang_stats[by];
				pOut_stats->m_angular_align_total_wsse_before += ra.m_total_wsse_before;
				pOut_stats->m_angular_align_tried_wsse_before += ra.m_tried_wsse_before;
				pOut_stats->m_angular_align_accepted_wsse_before += ra.m_accepted_wsse_before;
				pOut_stats->m_angular_align_wsse_saved += ra.m_wsse_saved;
				for (uint32_t wi = 0; wi < encode_stats::NUM_WT_ISE_RANGES; wi++)
				{
					pOut_stats->m_angular_align_tried_wsse_before_by_wise[wi] += ra.m_tried_wsse_before_by_wise[wi];
					pOut_stats->m_angular_align_wsse_saved_by_wise[wi] += ra.m_wsse_saved_by_wise[wi];
				}
			}
		}

		return true;
	}

#if BASISU_ASTCG_ENABLE_SELF_TESTS
	// Internal math fixtures & independent piecewise-quadratic 1D reference oracle for angular-sum weight alignment
	bool run_angular_align_self_tests()
	{
		global_init();

		// 1. Verify O(1) ang_nearest_rank matches independent brute-force argmin |t - a_k| across all 12 ASTC weight ISE tables
		//    (dense grid + exact dyadic midpoints (u_k + u_{k+1})/128 and midpoint +/- 1e-6f)
		for (uint32_t r_w = astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE; r_w <= astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE; r_w++)
		{
			const angular_weight_table& wt = s_ang_wtab[r_w - astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE];
			const astc_helpers::dequant_table& dq = astc_helpers::g_dequant_tables.get_weight_tab(r_w);
			const uint32_t K = astc_helpers::get_ise_levels(r_w);
			float ref_a[32];
			for (uint32_t k = 0; k < K; k++) ref_a[k] = (float)dq.m_ISE_to_val[k] * (1.0f / 64.0f);
			basisu::sort(ref_a, ref_a + K);

			auto check_t = [&](float t) -> bool
			{
				const uint32_t got = ang_nearest_rank(wt, t);
				float best_d = fabsf(t - ref_a[0]);
				for (uint32_t k = 1; k < K; k++)
				{
					const float d = fabsf(t - ref_a[k]);
					if (d < best_d) best_d = d;
				}
				if (fabsf(fabsf(t - wt.m_a[got]) - best_d) > 1e-6f)
				{
					fprintf(stderr, "ang_nearest_rank mismatch at r_w=%u t=%.7f (got=%u d=%.7f best=%.7f)!\n", r_w, t, got, fabsf(t - wt.m_a[got]), best_d);
					return false;
				}
				return true;
			};

			for (uint32_t si = 0; si <= 10000; si++)
				if (!check_t((float)si * (1.0f / 10000.0f)))
					return false;
			for (uint32_t k = 0; k + 1u < K; k++)
			{
				const float mid = 0.5f * (ref_a[k] + ref_a[k + 1u]);
				if (!check_t(mid) || !check_t(mid - 1e-6f) || !check_t(mid + 1e-6f))
					return false;
			}
		}

		// 1b. Verify matched proposal budget parity between range_only=false and range_only=true across max_spans = 4, 7, 12
		{
			const float w_bp[16] = { 0.03f, 0.08f, 0.14f, 0.21f, 0.27f, 0.34f, 0.42f, 0.49f, 0.56f, 0.62f, 0.69f, 0.75f, 0.81f, 0.88f, 0.93f, 0.97f };
			const float l_bp[16] = { 1, 2, 1, 3, 2, 1, 2, 3, 2, 1, 2, 3, 1, 2, 1, 2 };
			const uint32_t caps[3] = { 4u, 7u, 12u };
			for (uint32_t ci = 0; ci < 3; ci++)
			{
				ang_proposal out_a[4], out_r[4];
				ang_proposal_stats st_a, st_r;
				const uint32_t na = ang_generate_proposals(w_bp, l_bp, 16, astc_helpers::BISE_8_LEVELS, -0.25f, 1.25f, 1.5f, caps[ci], false, out_a, 4, &st_a);
				const uint32_t nr = ang_generate_proposals(w_bp, l_bp, 16, astc_helpers::BISE_8_LEVELS, -0.25f, 1.25f, 1.5f, caps[ci], true, out_r, 4, &st_r);
				if ((na == 0) || (nr == 0) || (st_a.m_num_spans != st_r.m_num_spans) || (st_a.m_num_spans > caps[ci]))
				{
					fprintf(stderr, "RangeOnly span budget parity mismatch at cap=%u (ang=%u rng=%u)!\n", caps[ci], st_a.m_num_spans, st_r.m_num_spans);
					return false;
				}
				for (uint32_t s = 0; s < st_a.m_num_spans; s++)
				{
					if (fabsf(st_a.m_spans[s] - st_r.m_spans[s]) > 1e-6f)
					{
						fprintf(stderr, "RangeOnly span[%u] mismatch (%.5f vs %.5f)!\n", s, st_a.m_spans[s], st_r.m_spans[s]);
						return false;
					}
				}
				const uint32_t max_budget = 6u + 5u * st_a.m_num_spans;
				if ((st_a.m_eval_ls_calls > max_budget) || (st_r.m_eval_ls_calls > max_budget))
				{
					fprintf(stderr, "Proposal eval_ls budget exceeded at cap=%u (ang=%u rng=%u max=%u)!\n", caps[ci], st_a.m_eval_ls_calls, st_r.m_eval_ls_calls, max_budget);
					return false;
				}
			}
		}

		// 2. Exact shifted lattice {0.12, 0.37, 0.62} at K=3 (BISE_3, s=0.25) -> exact recovery & affine endpoint check
		{
			const float w[3] = { 0.12f, 0.37f, 0.62f };
			const float lam[3] = { 1.0f, 1.0f, 1.0f };
			ang_proposal out[4];
			const uint32_t n = ang_generate_proposals(w, lam, 3, astc_helpers::BISE_3_LEVELS, 0.0f, 1.0f, 1.0f, 8, false, out, 4);
			if ((n == 0) || (fabsf(out[0].m_L - 0.12f) > 1e-3f) || (fabsf(out[0].m_S - 0.50f) > 1e-3f) || (out[0].m_err > 1e-7))
			{
				fprintf(stderr, "Shifted lattice fixture failed (n=%u L=%.5f S=%.5f err=%.3e)!\n", n, n ? out[0].m_L : -1.0f, n ? out[0].m_S : -1.0f, n ? out[0].m_err : -1.0);
				return false;
			}
		}

		// 3. Expanded-bound BISE_4 3-level ramp {0.0, 0.5, 1.0}: H = 1.5 aligns {0, 21/64, 43/64} -> ~0.50 with ~500x lower error!
		{
			const float w[3] = { 0.0f, 0.5f, 1.0f };
			const float lam[3] = { 1.0f, 1.0f, 1.0f };
			ang_proposal out_clamped[4], out_exp[4];
			const uint32_t nc = ang_generate_proposals(w, lam, 3, astc_helpers::BISE_4_LEVELS, 0.0f, 1.0f, 1.0f, 8, false, out_clamped, 4);
			const uint32_t ne = ang_generate_proposals(w, lam, 3, astc_helpers::BISE_4_LEVELS, 0.0f, 1.5f, 1.5f, 8, false, out_exp, 4);
			if ((nc == 0) || (ne == 0) || !(out_exp[0].m_err < out_clamped[0].m_err * 0.02))
			{
				fprintf(stderr, "Expanded BISE_4 ramp fixture failed (clamped=%.3e expanded=%.3e)!\n", nc ? out_clamped[0].m_err : -1.0, ne ? out_exp[0].m_err : -1.0);
				return false;
			}
		}

		// 4. Phase wraparound across 0/s, constant weights, cancelling phases (R=0), all-zero importance, and outlier robustness
		{
			// Wraparound across 0/s at s=0.25
			const float w_wrap[4] = { 0.01f, 0.26f, 0.51f, 0.99f };
			const float lam4[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
			ang_proposal out[4];
			if (ang_generate_proposals(w_wrap, lam4, 4, astc_helpers::BISE_5_LEVELS, -0.25f, 1.25f, 1.5f, 8, false, out, 4) == 0)
			{
				fprintf(stderr, "Wraparound fixture returned 0 proposals!\n");
				return false;
			}

			// Constant samples -> cleanly returns 0
			const float w_const[4] = { 0.42f, 0.42f, 0.42f, 0.42f };
			if (ang_generate_proposals(w_const, lam4, 4, astc_helpers::BISE_5_LEVELS, 0.0f, 1.0f, 1.0f, 8, false, out, 4) != 0)
			{
				fprintf(stderr, "Constant samples fixture should return 0!\n");
				return false;
			}

			// All-zero importance -> cleanly returns 0
			const float lam_zero[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
			if (ang_generate_proposals(w_wrap, lam_zero, 4, astc_helpers::BISE_5_LEVELS, 0.0f, 1.0f, 1.0f, 8, false, out, 4) != 0)
			{
				fprintf(stderr, "All-zero importance fixture should return 0!\n");
				return false;
			}

			// Cancelling phases {0.0, 0.125} at s=0.25 (R=0) -> cleanly falls back to valid proposals
			const float w_cancel[2] = { 0.0f, 0.125f };
			const float lam2[2] = { 1.0f, 1.0f };
			if (ang_generate_proposals(w_cancel, lam2, 2, astc_helpers::BISE_3_LEVELS, 0.0f, 1.0f, 1.0f, 8, false, out, 4) == 0)
			{
				fprintf(stderr, "Cancelling phases fixture returned 0 proposals!\n");
				return false;
			}

			// Outlier robustness: 14 samples on [0.40, 0.96] lattice + 1 low outlier at 0.0
			float w_out[16], lam_out[16];
			w_out[0] = 0.0f; lam_out[0] = 1.0f;
			for (uint32_t i = 1; i < 16; i++)
			{
				w_out[i] = 0.40f + 0.08f * (float)((i - 1) % 8);
				lam_out[i] = 1.0f;
			}
			const uint32_t no = ang_generate_proposals(w_out, lam_out, 16, astc_helpers::BISE_8_LEVELS, 0.0f, 1.0f, 1.0f, 10, false, out, 4);
			if ((no == 0) || (out[0].m_err > 0.25))
			{
				fprintf(stderr, "Outlier robustness fixture failed (err=%.4f)!\n", no ? out[0].m_err : -1.0);
				return false;
			}
		}

		// 5. Independent brute-force exact piecewise-quadratic 1D scalar reference oracle across uniform & nonuniform tables
		{
			auto exact_oracle_for_S = [](const float* pW, const float* pLam, uint32_t M, uint32_t r_w, float S, float L_lo, float H_hi) -> double
			{
				// Build sorted legal normalized weights independently from astc_helpers::g_dequant_tables (zero dependency on s_ang_wtab / ang_nearest_rank!)
				const astc_helpers::dequant_table& dq = astc_helpers::g_dequant_tables.get_weight_tab(r_w);
				const uint32_t K = astc_helpers::get_ise_levels(r_w);
				double a_lvl[32];
				for (uint32_t k = 0; k < K; k++)
					a_lvl[k] = (double)dq.m_ISE_to_val[k] * (1.0 / 64.0);
				basisu::sort(a_lvl, a_lvl + K);

				auto brute_nearest = [&](double t) -> uint32_t
				{
					uint32_t best_k = 0;
					double best_d = fabs(t - a_lvl[0]);
					for (uint32_t k = 1; k < K; k++)
					{
						const double d = fabs(t - a_lvl[k]);
						if (d < best_d) { best_d = d; best_k = k; }
					}
					return best_k;
				};

				const double L_hi = (double)H_hi - (double)S;
				if (L_hi < (double)L_lo - 1e-7)
					return 1e30;

				// Handle single feasible offset directly (e.g., [0, 1] bounds with S == 1.0f where L_hi == L_lo == 0.0f)
				if (L_hi - (double)L_lo < 1e-7)
				{
					const double L_only = (double)L_lo;
					double e = 0.0;
					for (uint32_t i = 0; i < M; i++)
					{
						const uint32_t rk = brute_nearest(((double)pW[i] - L_only) / (double)S);
						const double d = (double)pW[i] - (L_only + (double)S * a_lvl[rk]);
						e += (double)pLam[i] * d * d;
					}
					return e;
				}

				basisu::vector<double> bps;
				bps.push_back((double)L_lo);
				bps.push_back(L_hi);
				for (uint32_t i = 0; i < M; i++)
				{
					for (uint32_t k = 0; k + 1u < K; k++)
					{
						const double mid_a = 0.5 * (a_lvl[k] + a_lvl[k + 1u]);
						const double bp = (double)pW[i] - (double)S * mid_a;
						if ((bp > (double)L_lo) && (bp < L_hi))
							bps.push_back(bp);
					}
				}
				basisu::sort(bps.begin(), bps.end());

				double lam_sum = 0.0;
				for (uint32_t i = 0; i < M; i++) lam_sum += (double)pLam[i];

				double best_err = 1e30;
				for (size_t bi = 0; bi + 1 < bps.size(); bi++)
				{
					const double a = bps[bi], b = bps[bi + 1];
					if (b - a < 1e-9) continue;
					const double mid = 0.5 * (a + b);
					double num = 0.0;
					uint32_t rk[64];
					for (uint32_t i = 0; i < M; i++)
					{
						rk[i] = brute_nearest(((double)pW[i] - mid) / (double)S);
						num += (double)pLam[i] * ((double)pW[i] - (double)S * a_lvl[rk[i]]);
					}
					const double L_star = clamp<double>(num / lam_sum, a, b);
					double e = 0.0;
					for (uint32_t i = 0; i < M; i++)
					{
						const double d = (double)pW[i] - (L_star + (double)S * a_lvl[rk[i]]);
						e += (double)pLam[i] * d * d;
					}
					if (e < best_err) best_err = e;
				}
				return best_err;
			};

			const uint32_t test_ranges[5] = {
				astc_helpers::BISE_3_LEVELS,
				astc_helpers::BISE_4_LEVELS,
				astc_helpers::BISE_6_LEVELS,
				astc_helpers::BISE_8_LEVELS,
				astc_helpers::BISE_12_LEVELS
			};

			// Single feasible offset check: [0, 1] with S = 1.0f and samples on exact legal levels -> oracle must return ~0 (not 1e30!)
			for (uint32_t ri = 0; ri < 5; ri++)
			{
				const uint32_t r_w = test_ranges[ri];
				const astc_helpers::dequant_table& dq = astc_helpers::g_dequant_tables.get_weight_tab(r_w);
				const uint32_t K = astc_helpers::get_ise_levels(r_w);
				float w_exact[32], lam_exact[32];
				for (uint32_t k = 0; k < K; k++)
				{
					w_exact[k] = (float)dq.m_ISE_to_val[k] * (1.0f / 64.0f);
					lam_exact[k] = 1.0f;
				}
				const double ora_single = exact_oracle_for_S(w_exact, lam_exact, K, r_w, 1.0f, 0.0f, 1.0f);
				if (!(ora_single < 1e-12))
				{
					fprintf(stderr, "Single feasible offset oracle failed at r_w=%u (got %.3e)!\n", r_w, ora_single);
					return false;
				}
			}
			uint32_t rng = 0x51A9C0DEu;
			auto next_f = [&]() -> float
			{
				rng = rng * 1664525u + 1013904223u;
				return (float)((rng >> 8) & 0xFFFFu) * (1.0f / 65535.0f);
			};

			for (uint32_t ri = 0; ri < 5; ri++)
			{
				const uint32_t r_w = test_ranges[ri];
				for (uint32_t trial = 0; trial < 8; trial++)
				{
					float w[16], lam[16];
					for (uint32_t i = 0; i < 16; i++)
					{
						w[i] = 0.1f + 0.8f * next_f();
						lam[i] = 0.25f + 2.0f * next_f();
					}
					ang_proposal out[4];
					const uint32_t n = ang_generate_proposals(w, lam, 16, r_w, -0.25f, 1.25f, 1.5f, 10, false, out, 4);
					if (n == 0)
					{
						fprintf(stderr, "Oracle check got 0 proposals (r_w=%u trial=%u)!\n", r_w, trial);
						return false;
					}
					const double ora = exact_oracle_for_S(w, lam, 16, r_w, out[0].m_S, -0.25f, 1.25f);
					if (out[0].m_err < ora - 1e-5)
					{
						fprintf(stderr, "Angular proposal beat exact oracle (impossible bug: got=%.6f ora=%.6f)!\n", out[0].m_err, ora);
						return false;
					}
					if (out[0].m_err > ora + 0.05)
					{
						fprintf(stderr, "Angular proposal gap above exact oracle too large (r_w=%u trial=%u got=%.6f ora=%.6f)!\n", r_w, trial, out[0].m_err, ora);
						return false;
					}
					// Also test [0, 1] constrained oracle
					ang_proposal out01[4];
					const uint32_t n01 = ang_generate_proposals(w, lam, 16, r_w, 0.0f, 1.0f, 1.0f, 10, false, out01, 4);
					if (n01 == 0)
						return false;
					const double ora01 = exact_oracle_for_S(w, lam, 16, r_w, out01[0].m_S, 0.0f, 1.0f);
					if ((out01[0].m_err < ora01 - 1e-5) || (out01[0].m_err > ora01 + 0.05))
					{
						fprintf(stderr, "Angular [0,1] oracle check failed (r_w=%u trial=%u got=%.6f ora=%.6f)!\n", r_w, trial, out01[0].m_err, ora01);
						return false;
					}
				}
			}
		}

		return true;
	}

	bool run_robustness_self_tests()
	{
		global_init();

		// Heap-backed reusable block_context so self-test sub-blocks don't inflate stack frame size (MSVC C6262)
		std::unique_ptr<block_context> sp_test_ctx;
		auto fresh_ctx = [&]() -> block_context&
		{
			sp_test_ctx.reset(new block_context());
			return *sp_test_ctx;
		};

		// 1. Exhaustive popcnt64 & popcnt64_portable validation against naive bit loop (catches 32-bit mask bugs!)
		auto ref_popcnt64 = [](uint64_t x) -> uint32_t
		{
			uint32_t c = 0;
			for (uint32_t b = 0; b < 64u; b++)
				c += (uint32_t)((x >> b) & 1ULL);
			return c;
		};
		auto check_pop = [&](uint64_t v) -> bool
		{
			const uint32_t expected = ref_popcnt64(v);
			if ((popcnt64_portable(v) != expected) || (popcnt64(v) != expected))
			{
				fprintf(stderr, "popcnt64 mismatch for 0x%016llX: portable=%u fast=%u expected=%u\n",
					(unsigned long long)v, popcnt64_portable(v), popcnt64(v), expected);
				return false;
			}
			return true;
		};
		if (!check_pop(0ULL) || !check_pop(~0ULL) || !check_pop(0xFFFFFFFFULL) || !check_pop(0xFFFFFFFF00000000ULL) ||
			!check_pop(0x5555555555555555ULL) || !check_pop(0xAAAAAAAAAAAAAAAAULL) ||
			!check_pop(0x0F0F0F0F0F0F0F0FULL) || !check_pop(0xF0F0F0F0F0F0F0F0ULL))
			return false;
		for (uint32_t b = 0; b < 64u; b++)
		{
			if (!check_pop(1ULL << b) || !check_pop(~(1ULL << b)))
				return false;
		}
		uint64_t prng = 0xD1B54A32D192ED03ULL;
		for (uint32_t i = 0; i < 4096u; i++)
		{
			prng ^= prng >> 12;
			prng ^= prng << 25;
			prng ^= prng >> 27;
			if (!check_pop(prng * 0x2545F4914F6CDD1DULL))
				return false;
		}

		// 2. Verify consider_candidate and mp_top_pool::insert reject NaN, +Inf, -Inf, and negative WSSE in Release
		//    (In Debug, consider_candidate asserts on nonfinite; test mp_top_pool unconditionally and consider_candidate in Release)
		{
			astc_helpers::log_astc_block b_ok;
			astc_helpers::set_ldr_solid_block(b_ok, 12, 34, 56, 255);
			constexpr double nan_v = std::numeric_limits<double>::quiet_NaN();
			constexpr double inf_v = std::numeric_limits<double>::infinity();

			mp_top_pool pool;
			pool.init(2);
			pool.insert(b_ok, nullptr, nan_v);
			pool.insert(b_ok, nullptr, inf_v);
			pool.insert(b_ok, nullptr, -inf_v);
			pool.insert(b_ok, nullptr, -1.0);
			if (pool.m_count != 0)
			{
				fprintf(stderr, "mp_top_pool::insert accepted nonfinite/negative error!\n");
				return false;
			}
			pool.insert(b_ok, nullptr, 42.0);
			pool.insert(b_ok, nullptr, -inf_v);
			pool.insert(b_ok, nullptr, nan_v);
			if ((pool.m_count != 1) || (pool.m_err[0] != 42.0))
			{
				fprintf(stderr, "mp_top_pool::insert corrupted valid entry on nonfinite error!\n");
				return false;
			}
#if defined(NDEBUG)
			block_context& ctx = fresh_ctx();
			ctx.consider_candidate(b_ok, nan_v);
			ctx.consider_candidate(b_ok, inf_v);
			ctx.consider_candidate(b_ok, -inf_v);
			ctx.consider_candidate(b_ok, -0.5);
			if (ctx.m_has_best || ctx.m_has_best_unaligned)
			{
				fprintf(stderr, "consider_candidate accepted nonfinite/negative error in Release!\n");
				return false;
			}
			ctx.consider_candidate(b_ok, 100.0);
			ctx.consider_candidate(b_ok, -inf_v);
			ctx.consider_candidate(b_ok, nan_v);
			if ((!ctx.m_has_best) || (ctx.m_best_wsse != 100.0))
			{
				fprintf(stderr, "consider_candidate corrupted valid best on nonfinite error in Release!\n");
				return false;
			}
#endif
		}

		// 3. Verify try_build_verified_fallback_block across all 14 block sizes x all 10 single-CEM locks (allow_void_extent=false)
		//    plus XUASTC subset compliance for legal XUASTC CEMs
		{
			static const uint32_t s_all_cems[10] = { 0, 1, 4, 5, 6, 8, 9, 10, 12, 13 };
			color_rgba px[MAX_BLOCK_PIXELS];
			for (uint32_t i = 0; i < MAX_BLOCK_PIXELS; i++)
				px[i].set((uint8_t)((i * 19u) & 255u), (uint8_t)((i * 37u + 40u) & 255u), (uint8_t)((i * 73u + 90u) & 255u), (uint8_t)(200u + (i & 55u)));

			for (uint32_t bs_idx = 0; bs_idx < NUM_ASTC_BLOCK_SIZES; bs_idx++)
			{
				uint32_t bw = 0, bh = 0;
				astc_helpers::get_astc_block_size_by_index(bs_idx, bw, bh);
				const block_size_tables& bs_tbl = get_block_size_tables(bs_idx);

				for (uint32_t ci = 0; ci < 10; ci++)
				{
					const uint32_t cem = s_all_cems[ci];
					for (uint32_t xmode = 0; xmode < 2; xmode++)
					{
						const bool xuastc = (xmode != 0);
						if (xuastc && ((cem == astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS) || (cem == astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS)))
							continue;

						encode_params ep;
						ep.m_block_width = bw;
						ep.m_block_height = bh;
						ep.m_effort = 0;
						ep.m_allow_void_extent = false;
						ep.m_xuastc_ldr_subset_only = xuastc;
						ep.m_allowed_cem_mask = (1u << cem);

						block_context& ctx = fresh_ctx();
						ctx.m_pParams = &ep;
						ctx.m_pBs = &bs_tbl;
						ctx.m_bw = bw;
						ctx.m_bh = bh;
						ctx.m_num_pixels = bw * bh;
						ctx.m_is_srgb = true;
						ctx.m_pSrc_pixels = px;
						ctx.m_allowed_cem_mask = ep.get_effective_cem_mask();
						for (uint32_t c = 0; c < 4; c++)
						{
							ctx.m_cw[c] = 1;
							ctx.m_cw_f[c] = 1.0f;
							ctx.m_cw_sqrt[c] = 1.0f;
							ctx.m_chan_mean[c] = 128.0f;
						}
						ctx.m_cw_sum_rgb = 3.0f;
						ctx.m_cw_sum_rgba = 4.0f;

						astc_helpers::log_astc_block fb_log;
						astc_helpers::astc_block fb_phys;
						double fb_wsse = -1.0;
						if (!try_build_verified_fallback_block(ctx, fb_log, fb_phys, fb_wsse) || (!std::isfinite(fb_wsse)) || (fb_wsse < 0.0))
						{
							fprintf(stderr, "try_build_verified_fallback_block failed (%ux%u cem=%u xuastc=%u)!\n", bw, bh, cem, xmode);
							return false;
						}
						astc_helpers::log_astc_block unp;
						color_rgba dec_px[MAX_BLOCK_PIXELS];
						if (!astc_helpers::unpack_block(&fb_phys, unp, bw, bh) ||
							!astc_helpers::decode_block(unp, dec_px, bw, bh, ep.m_decode_mode) ||
							unp.m_solid_color_flag_ldr ||
							(unp.m_color_endpoint_modes[0] != cem) ||
							(xuastc && !astc_helpers::is_block_xuastc_ldr(unp)))
						{
							fprintf(stderr, "Verified fallback unpack/spec check failed (%ux%u cem=%u xuastc=%u)!\n", bw, bh, cem, xmode);
							return false;
						}
					}
				}
			}
		}

		// 4. Centered 2-pass 1D LS endpoint solver regression (exact interior, equal t, active box boundary,
		//    and dual-plane luminance branch including skewed channel weights)
		{
			auto eval_1d_oracle = [](const float* pY, const float* pT, uint32_t cnt, double x0, double x1) -> double
			{
				double sse = 0.0;
				for (uint32_t i = 0; i < cnt; i++)
				{
					const double pred = (1.0 - (double)pT[i]) * x0 + (double)pT[i] * x1;
					const double d = pred - (double)pY[i];
					sse += d * d;
				}
				return sse;
			};

			// 4a. Exact interior solution: t=[0.5, 1.0], y=[64, 128] -> exact (0, 128)
			{
				const float y[2] = { 64.0f, 128.0f };
				const float t[2] = { 0.5f, 1.0f };
				float lo = -1.0f, hi = -1.0f;
				solve_1d_ls_endpoints(y, t, 2u, nullptr, lo, hi);
				const double res = eval_1d_oracle(y, t, 2u, lo, hi);
				if ((fabsf(lo - 0.0f) > 1e-3f) || (fabsf(hi - 128.0f) > 1e-3f) || (res > 1e-10))
				{
					fprintf(stderr, "1D LS exact interior failed: got (%.6f, %.6f) res=%.6e\n", lo, hi, res);
					return false;
				}
			}

			// 4b. Equal interpolation factors -> mean
			{
				const float y[2] = { 40.0f, 200.0f };
				const float t[2] = { 0.5f, 0.5f };
				float lo = -1.0f, hi = -1.0f;
				solve_1d_ls_endpoints(y, t, 2u, nullptr, lo, hi);
				if ((fabsf(lo - 120.0f) > 1e-4f) || (fabsf(hi - 120.0f) > 1e-4f))
				{
					fprintf(stderr, "1D LS equal-t failed: got (%.6f, %.6f) expected (120, 120)\n", lo, hi);
					return false;
				}
			}

			// 4c. Optimum on box boundary (x0 = 0): t=[0.5, 1.0], y=[64, 250]
			{
				const float y[2] = { 64.0f, 250.0f };
				const float t[2] = { 0.5f, 1.0f };
				float lo = -1.0f, hi = -1.0f;
				solve_1d_ls_endpoints(y, t, 2u, nullptr, lo, hi);
				const double got_res = eval_1d_oracle(y, t, 2u, lo, hi);
				const double opt_x1 = (0.5 * 64.0 + 1.0 * 250.0) / (0.25 + 1.0);
				const double opt_res = eval_1d_oracle(y, t, 2u, 0.0, opt_x1);
				if ((fabsf(lo - 0.0f) > 1e-4f) || (fabs(hi - opt_x1) > 1e-3) || (got_res > opt_res + 1e-9))
				{
					fprintf(stderr, "1D LS box-boundary failed: got (%.6f, %.6f) res=%.6e opt_res=%.6e\n", lo, hi, got_res, opt_res);
					return false;
				}
			}

			// 4d. Dual-plane luminance branch in refine_subset_endpoints_ls (uniform & skewed channel weights)
			{
				float ch_buf[4][MAX_BLOCK_PIXELS_PAD] = {};
				const float t0[2] = { 0.5f, 1.0f };
				const float t1[2] = { 0.5f, 1.0f };
				for (uint32_t c = 0; c < 3; c++) { ch_buf[c][0] = 64.0f; ch_buf[c][1] = 128.0f; }
				ch_buf[3][0] = ch_buf[3][1] = 255.0f;
				const float cw_cases[2][4] = { { 1.0f, 1.0f, 1.0f, 1.0f }, { 256.0f, 1.0f, 1.0f, 1.0f } };
				for (uint32_t ci = 0; ci < 2u; ci++)
				{
					float out_lo[4], out_hi[4];
					refine_subset_endpoints_ls(astc_helpers::CEM_LDR_LUM_DIRECT, true, 0u, ch_buf, t0, t1, 2u, nullptr, cw_cases[ci], out_lo, out_hi);
					if ((fabsf(out_lo[0] - 0.0f) > 1e-3f) || (fabsf(out_hi[0] - 128.0f) > 1e-3f))
					{
						fprintf(stderr, "Dual-plane lum 1D LS failed (ci=%u): got (%.6f, %.6f)\n", ci, out_lo[0], out_hi[0]);
						return false;
					}
				}
			}
		}

		// 5. Deterministic symmetric eigensolver regression in weighted_pca_fit & score_partition_stage2_fused
		{
			auto populate_int_moments = [](block_context& bctx, const color_rgba* pSrc, uint32_t n)
			{
				memset(bctx.m_int_m1, 0, sizeof(bctx.m_int_m1));
				memset(bctx.m_int_m2, 0, sizeof(bctx.m_int_m2));
				for (uint32_t i = 0; i < n; i++)
				{
					const uint32_t v[4] = { pSrc[i].r, pSrc[i].g, pSrc[i].b, pSrc[i].a };
					for (uint32_t r = 0; r < 4u; r++)
					{
						bctx.m_int_m1[r] += v[r];
						for (uint32_t c = 0; c < 4u; c++)
							bctx.m_int_m2[r][c] += v[r] * v[c];
					}
				}
			};

			// 5a. Review fixture (118/138, 119/137, 119/137) + all 6 channel permutations: exact line error = 400 (NOT 648!)
			static const uint8_t s_perms[6][3] = {
				{ 0, 1, 2 }, { 0, 2, 1 }, { 1, 0, 2 }, { 1, 2, 0 }, { 2, 0, 1 }, { 2, 1, 0 }
			};
			const uint8_t base_pts[4][3] = {
				{ 118, 119, 119 }, { 118, 137, 137 }, { 138, 119, 119 }, { 138, 137, 137 }
			};
			const block_size_tables& bs4 = get_block_size_tables(0); // 4x4
			for (uint32_t pi = 0; pi < 6u; pi++)
			{
				color_rgba px[16];
				float ch_buf[4][MAX_BLOCK_PIXELS_PAD] = {};
				for (uint32_t i = 0; i < 4u; i++)
				{
					uint8_t rgb[3];
					rgb[s_perms[pi][0]] = base_pts[i][0];
					rgb[s_perms[pi][1]] = base_pts[i][1];
					rgb[s_perms[pi][2]] = base_pts[i][2];
					px[i].set(rgb[0], rgb[1], rgb[2], 255);
					ch_buf[0][i] = (float)rgb[0];
					ch_buf[1][i] = (float)rgb[1];
					ch_buf[2][i] = (float)rgb[2];
					ch_buf[3][i] = 255.0f;
				}
				for (uint32_t i = 4u; i < 16u; i++)
					px[i].set(128, 128, 128, 255);

				const float cw_f[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
				pca_fit_result pf;
				weighted_pca_fit(ch_buf, 4u, nullptr, cw_f, 0x7u, false, pf);
				if (fabsf(pf.m_slam_wsse - 400.0f) > 1e-2f)
				{
					fprintf(stderr, "weighted_pca_fit perm=%u line error=%.4f expected 400.0\n", pi, pf.m_slam_wsse);
					return false;
				}

				// Check both 3x3 RGB and 4x4 RGBA paths in live score_partition_stage2_fused
				unique_partition up;
				memset(&up, 0, sizeof(up));
				up.m_subset_ofs[0] = 0;
				up.m_subset_ofs[1] = 4;
				for (uint32_t i = 0; i < 4u; i++) up.m_subset_texels[i] = (uint8_t)i;

				block_context& pctx = fresh_ctx();
				pctx.reset_for_block();
				pctx.m_pBs = &bs4;
				pctx.m_pSrc_pixels = px;
				for (uint32_t c = 0; c < 4; c++) { pctx.m_cw[c] = 1; pctx.m_cw_f[c] = 1.0f; pctx.m_cw_sqrt[c] = 1.0f; }
				populate_int_moments(pctx, px, 4u);

				float v3 = 0.0f, s3 = 0.0f, d3 = 0.0f;
				pctx.m_has_alpha = false;
				score_partition_stage2_fused(pctx, up, 1u, true, false, v3, s3, d3);
				float v4 = 0.0f, s4 = 0.0f, d4 = 0.0f;
				pctx.m_has_alpha = true;
				score_partition_stage2_fused(pctx, up, 1u, true, false, v4, s4, d4);
				if ((fabsf(s3 - 400.0f) > 1e-2f) || (fabsf(s4 - 400.0f) > 1e-2f))
				{
					fprintf(stderr, "score_partition_stage2_fused perm=%u got rgb=%.4f rgba=%.4f expected 400.0\n", pi, s3, s4);
					return false;
				}
			}

			// 5b. Shortlist cutoff fixture: true partition (exact line error 400) vs distractor (line error 576)
			//     Old power-iteration scored true partition as 648 > 576 and evicted it at cutoff=1!
			{
				const unique_partition& up_true = bs4.m_parts[0][0];
				const uint32_t cnt0 = (uint32_t)(up_true.m_subset_ofs[1] - up_true.m_subset_ofs[0]);
				const uint32_t cnt1 = (uint32_t)(up_true.m_subset_ofs[2] - up_true.m_subset_ofs[1]);
				if ((cnt0 >= 4u) && (cnt1 >= 4u))
				{
					color_rgba px[16];
					for (uint32_t i = 0; i < 16u; i++) px[i].set(128, 128, 128, 255);
					// Populate first 4 texels of subset 0 with the orthogonal-seed fixture (exact error 400)
					for (uint32_t k = 0; k < 4u; k++)
					{
						const uint32_t ti = up_true.m_subset_texels[up_true.m_subset_ofs[0] + k];
						px[ti].set(base_pts[k][0], base_pts[k][1], base_pts[k][2], 255);
					}
					// Populate subset 1 with a clean constant offset far away in RGB so mixing subsets costs > 500
					for (uint32_t k = 0; k < cnt1; k++)
					{
						const uint32_t ti = up_true.m_subset_texels[up_true.m_subset_ofs[1] + k];
						px[ti].set(10, 240, 10, 255);
					}

					block_context& pctx = fresh_ctx();
					pctx.reset_for_block();
					pctx.m_pBs = &bs4;
					pctx.m_pSrc_pixels = px;
					pctx.m_has_alpha = false;
					for (uint32_t c = 0; c < 4; c++) { pctx.m_cw[c] = 1; pctx.m_cw_f[c] = 1.0f; pctx.m_cw_sqrt[c] = 1.0f; }
					populate_int_moments(pctx, px, 16u);

					float true_var = 0.0f, true_score = 0.0f, true_dp = 0.0f;
					score_partition_stage2_fused(pctx, up_true, 2u, true, false, true_var, true_score, true_dp);
					// Construct synthetic distractor subset with exact line error 576 vs 400
					color_rgba px_dist[16];
					for (uint32_t i = 0; i < 16u; i++) px_dist[i].set(128, 128, 128, 255);
					const uint8_t dist_pts[4][3] = {
						{ 116, 116, 128 }, { 116, 140, 128 }, { 140, 116, 128 }, { 140, 140, 128 }
					}; // eigenvalues 576, 576, 0 -> line error = 576 (< old buggy 648, > exact 400!)
					for (uint32_t k = 0; k < 4u; k++)
					{
						const uint32_t ti = up_true.m_subset_texels[up_true.m_subset_ofs[0] + k];
						px_dist[ti].set(dist_pts[k][0], dist_pts[k][1], dist_pts[k][2], 255);
					}
					pctx.m_pSrc_pixels = px_dist;
					populate_int_moments(pctx, px_dist, 16u);
					float dist_var = 0.0f, dist_score = 0.0f, dist_dp = 0.0f;
					score_partition_stage2_fused(pctx, up_true, 2u, true, false, dist_var, dist_score, dist_dp);
					if (!(true_score < dist_score) || (fabsf(true_score - 400.0f) > 1e-2f) || (fabsf(dist_score - 576.0f) > 1e-2f))
					{
						fprintf(stderr, "Shortlist cutoff eigensolver check failed: true=%.4f (exp 400) dist=%.4f (exp 576)\n", true_score, dist_score);
						return false;
					}
				}
			}
		}

		// 6. Bounded fitted fallback quality regression (vertical B/W edge & smooth ramp, full & XUASTC)
		{
			const uint32_t test_cems[3] = {
				astc_helpers::CEM_LDR_LUM_DIRECT,
				astc_helpers::CEM_LDR_RGB_DIRECT,
				astc_helpers::CEM_LDR_RGBA_DIRECT
			};

			// 6a. 4x4 half-black / half-white vertical edge -> exact WSSE == 0 (old constant fallback was 780,312!)
			color_rgba edge4[16];
			for (uint32_t y = 0; y < 4u; y++)
				for (uint32_t x = 0; x < 4u; x++)
					edge4[x + y * 4u].set(x < 2u ? 0 : 255, x < 2u ? 0 : 255, x < 2u ? 0 : 255, 255);

			// 6b. 4x4 smooth RGB ramp (for RGB/RGBA CEMs) & 4x4 smooth grayscale ramp (for LUM CEM)
			color_rgba ramp4[16];
			color_rgba gray_ramp4[16];
			for (uint32_t i = 0; i < 16u; i++)
			{
				const uint8_t v = (uint8_t)(i * 17u);
				ramp4[i].set(v, (uint8_t)(v / 2u + 32u), (uint8_t)(255u - v), 255);
				gray_ramp4[i].set(v, v, v, 255);
			}

			const block_size_tables& bs4 = get_block_size_tables(0);
			for (uint32_t ci = 0; ci < 3u; ci++)
			{
				const uint32_t cem = test_cems[ci];
				for (uint32_t xmode = 0; xmode < 2u; xmode++)
				{
					const bool xuastc = (xmode != 0);
					encode_params ep;
					ep.m_block_width = 4;
					ep.m_block_height = 4;
					ep.m_allow_void_extent = false;
					ep.m_xuastc_ldr_subset_only = xuastc;
					ep.m_allowed_cem_mask = (1u << cem);

					block_context& ctx = fresh_ctx();
					ctx.m_pParams = &ep;
					ctx.m_pBs = &bs4;
					ctx.m_bw = 4; ctx.m_bh = 4; ctx.m_num_pixels = 16;
					ctx.m_is_srgb = true;
					ctx.m_allowed_cem_mask = ep.get_effective_cem_mask();
					for (uint32_t c = 0; c < 4; c++) { ctx.m_cw[c] = 1; ctx.m_cw_f[c] = 1.0f; ctx.m_cw_sqrt[c] = 1.0f; }
					ctx.m_cw_sum_rgb = 3.0f; ctx.m_cw_sum_rgba = 4.0f;

					// Edge test
					ctx.m_pSrc_pixels = edge4;
					astc_helpers::log_astc_block fb_log;
					astc_helpers::astc_block fb_phys;
					double fb_wsse = -1.0;
					if (!try_build_verified_fallback_block(ctx, fb_log, fb_phys, fb_wsse) || (fb_wsse > 0.0))
					{
						fprintf(stderr, "Fallback edge quality failed (cem=%u xuastc=%u): wsse=%.2f expected 0\n", cem, xmode, fb_wsse);
						return false;
					}
					astc_helpers::log_astc_block unp;
					color_rgba dec_px[16];
					if (!astc_helpers::unpack_block(&fb_phys, unp, 4, 4) ||
						!astc_helpers::decode_block(unp, dec_px, 4, 4, ep.m_decode_mode) ||
						(unp.m_color_endpoint_modes[0] != cem) ||
						(xuastc && !astc_helpers::is_block_xuastc_ldr(unp)))
					{
						fprintf(stderr, "Fallback edge unpack/spec failed (cem=%u xuastc=%u)!\n", cem, xmode);
						return false;
					}

					// Ramp test: fitted fallback must crush constant-mean baseline (>100x lower error!)
					ctx.m_pSrc_pixels = (cem == astc_helpers::CEM_LDR_LUM_DIRECT) ? gray_ramp4 : ramp4;
					if (!try_build_verified_fallback_block(ctx, fb_log, fb_phys, fb_wsse))
					{
						fprintf(stderr, "Fallback ramp build failed (cem=%u xuastc=%u)!\n", cem, xmode);
						return false;
					}
					// Constant-mean SSE is ~295,000 for gray_ramp4 and ~214,000 for ramp4; fitted fallback should be < 2000
					const double max_allowed = (cem == astc_helpers::CEM_LDR_LUM_DIRECT) ? 500.0 : 2000.0;
					if (fb_wsse > max_allowed)
					{
						fprintf(stderr, "Fallback ramp quality failed (cem=%u xuastc=%u): wsse=%.2f > %.2f\n", cem, xmode, fb_wsse, max_allowed);
						return false;
					}
				}
			}
		}

		// 7. solve_rgb_base_scale_ls final closed-form B refit optimality (single-plane & dual-plane)
		{
			auto eval_bs_sse = [](const float ch_buf[4][MAX_BLOCK_PIXELS_PAD], const float* pT0, const float* pT1,
				bool dp, uint32_t ccs, uint32_t cnt, const double B[3], double alpha) -> double
			{
				double sse = 0.0;
				for (uint32_t k = 0; k < cnt; k++)
				{
					for (uint32_t c = 0; c < 3u; c++)
					{
						const double t = (dp && (c == ccs) && pT1) ? (double)pT1[k] : (double)pT0[k];
						const double pred = ((1.0 - t) * alpha + t) * B[c];
						const double d = pred - (double)ch_buf[c][k];
						sse += d * d;
					}
				}
				return sse;
			};

			float ch_buf[4][MAX_BLOCK_PIXELS_PAD] = {};
			for (uint32_t c = 0; c < 3u; c++) { ch_buf[c][0] = 64.0f; ch_buf[c][1] = 128.0f; }
			ch_buf[3][0] = ch_buf[3][1] = 255.0f;
			const float t0[2] = { 0.25f, 0.75f };
			const float t1[2] = { 0.125f, 0.875f };
			const float cw_f[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

			for (uint32_t dp = 0; dp < 2u; dp++)
			{
				float out_lo[4], out_hi[4];
				solve_rgb_base_scale_ls(ch_buf, t0, dp ? t1 : nullptr, dp != 0, 0u, 2u, nullptr, cw_f, out_lo, out_hi);
				const double B[3] = { (double)out_hi[0], (double)out_hi[1], (double)out_hi[2] };
				const double alpha = (B[1] > 0.0) ? ((double)out_lo[1] / B[1]) : 0.0;
				const double sse0 = eval_bs_sse(ch_buf, t0, dp ? t1 : nullptr, dp != 0, 0u, 2u, B, alpha);

				if ((dp == 0) && (sse0 > 0.27))
				{
					fprintf(stderr, "solve_rgb_base_scale_ls single-plane SSE=%.8f > 0.27 (expected ~0.262)\n", sse0);
					return false;
				}
				for (uint32_t c = 0; c < 3u; c++)
				{
					for (int dir = -1; dir <= 1; dir += 2)
					{
						double Bp[3] = { B[0], B[1], B[2] };
						Bp[c] = clamp<double>(Bp[c] + 0.05 * (double)dir, 0.0, 255.0);
						const double ssep = eval_bs_sse(ch_buf, t0, dp ? t1 : nullptr, dp != 0, 0u, 2u, Bp, alpha);
						if (ssep + 1e-4 < sse0)
						{
							fprintf(stderr, "solve_rgb_base_scale_ls not optimal in B[%u] (dp=%u): sse0=%.8f ssep=%.8f\n", c, dp, sse0, ssep);
							return false;
						}
					}
				}
			}
		}

		// 8. Unified Debug & Release pack/XUASTC recovery via finalize_and_pack_block_result
		{
			color_rgba px[16];
			for (uint32_t i = 0; i < 16u; i++)
				px[i].set((uint8_t)(i * 16u), (uint8_t)(255u - i * 16u), (uint8_t)((i & 3u) * 80u), 255);
			const block_size_tables& bs4 = get_block_size_tables(0);

			auto verify_recovered = [&](const block_encode_result& res, const encode_params& ep, bool xuastc) -> bool
			{
				astc_helpers::log_astc_block unp;
				color_rgba dec_px[16];
				if (!astc_helpers::unpack_block(&res.m_phys_block, unp, 4, 4) ||
					!astc_helpers::decode_block(unp, dec_px, 4, 4, ep.m_decode_mode))
					return false;
				if (xuastc && (!astc_helpers::is_block_xuastc_ldr(unp) || unp.m_uses_suboptimal_cem_encoding))
					return false;
				uint64_t ref_wsse = 0;
				for (uint32_t i = 0; i < 16u; i++)
				{
					const int dr = (int)dec_px[i].r - (int)px[i].r;
					const int dg = (int)dec_px[i].g - (int)px[i].g;
					const int db = (int)dec_px[i].b - (int)px[i].b;
					const int da = (int)dec_px[i].a - (int)px[i].a;
					ref_wsse += (uint64_t)(dr * dr + dg * dg + db * db + da * da);
				}
				return ((double)ref_wsse == res.m_wsse);
			};

			// 8a. Rejected XUASTC winner (CEM 1 = LUM_BASE_PLUS_OFS disallowed in XUASTC) -> recovers in Debug & Release
			{
				encode_params ep;
				ep.m_block_width = 4; ep.m_block_height = 4;
				ep.m_xuastc_ldr_subset_only = true;
				ep.m_allow_void_extent = false;

				block_context& ctx = fresh_ctx();
				ctx.m_pParams = &ep; ctx.m_pBs = &bs4;
				ctx.m_bw = 4; ctx.m_bh = 4; ctx.m_num_pixels = 16;
				ctx.m_is_srgb = true; ctx.m_pSrc_pixels = px;
				ctx.m_allowed_cem_mask = ep.get_effective_cem_mask();
				for (uint32_t c = 0; c < 4; c++) { ctx.m_cw[c] = 1; ctx.m_cw_f[c] = 1.0f; ctx.m_cw_sqrt[c] = 1.0f; }
				ctx.m_cw_sum_rgb = 3.0f; ctx.m_cw_sum_rgba = 4.0f;

				ctx.m_has_best = true;
				ctx.m_best_log.clear();
				ctx.m_best_log.m_grid_width = 4; ctx.m_best_log.m_grid_height = 4;
				ctx.m_best_log.m_weight_ise_range = astc_helpers::BISE_8_LEVELS;
				ctx.m_best_log.m_endpoint_ise_range = astc_helpers::BISE_256_LEVELS;
				ctx.m_best_log.m_num_partitions = 1;
				ctx.m_best_log.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS;

				block_encode_result res;
				if (!finalize_and_pack_block_result(ctx, res) || !verify_recovered(res, ep, true))
				{
					fprintf(stderr, "Unified recovery on invalid XUASTC winner failed!\n");
					return false;
				}
			}

			// 8b. Unpackable winner (invalid grid dimensions 1x1) -> recovers in Debug & Release
			{
				encode_params ep;
				ep.m_block_width = 4; ep.m_block_height = 4;
				ep.m_allow_void_extent = false;

				block_context& ctx = fresh_ctx();
				ctx.m_pParams = &ep; ctx.m_pBs = &bs4;
				ctx.m_bw = 4; ctx.m_bh = 4; ctx.m_num_pixels = 16;
				ctx.m_is_srgb = true; ctx.m_pSrc_pixels = px;
				ctx.m_allowed_cem_mask = ep.get_effective_cem_mask();
				for (uint32_t c = 0; c < 4; c++) { ctx.m_cw[c] = 1; ctx.m_cw_f[c] = 1.0f; ctx.m_cw_sqrt[c] = 1.0f; }
				ctx.m_cw_sum_rgb = 3.0f; ctx.m_cw_sum_rgba = 4.0f;

				ctx.m_has_best = true;
				ctx.m_best_log.clear();
				ctx.m_best_log.m_grid_width = 1; ctx.m_best_log.m_grid_height = 1;
				ctx.m_best_log.m_num_partitions = 1;

				block_encode_result res;
				if (!finalize_and_pack_block_result(ctx, res) || !verify_recovered(res, ep, false))
				{
					fprintf(stderr, "Unified recovery on unpackable winner failed!\n");
					return false;
				}
			}

			// 8c. Forced recovery failure returns false & compress_block preserves caller's sentinel result
			{
				encode_params ep;
				ep.m_block_width = 4; ep.m_block_height = 4;
				ep.m_allow_void_extent = false;
				ep.m_allowed_cem_mask = 0;

				block_context& ctx = fresh_ctx();
				ctx.m_pParams = &ep; ctx.m_pBs = &bs4;
				ctx.m_bw = 4; ctx.m_bh = 4; ctx.m_num_pixels = 16;
				ctx.m_is_srgb = true; ctx.m_pSrc_pixels = px;
				ctx.m_allowed_cem_mask = 0;
				for (uint32_t c = 0; c < 4; c++) { ctx.m_cw[c] = 1; ctx.m_cw_f[c] = 1.0f; ctx.m_cw_sqrt[c] = 1.0f; }
				ctx.m_has_best = true;
				ctx.m_best_log.clear();
				ctx.m_best_log.m_grid_width = 1; ctx.m_best_log.m_grid_height = 1;

				block_encode_result local_res;
				if (finalize_and_pack_block_result(ctx, local_res))
				{
					fprintf(stderr, "finalize_and_pack_block_result succeeded when recovery was impossible!\n");
					return false;
				}

				block_encode_result sentinel;
				sentinel.m_wsse = 12345.678;
				sentinel.m_xuastc_tm_index = 777;
				sentinel.m_angular_align_accepted = true;
				sentinel.m_angular_align_tried = true;
				sentinel.m_angular_align_tried_wise_mask = 0x5555u;
				memset(&sentinel.m_phys_block, 0xA5, sizeof(sentinel.m_phys_block));
				astc_helpers::set_ldr_solid_block(sentinel.m_log_block, 11, 22, 33, 44);
				const block_encode_result expected_sentinel = sentinel;
				if (compress_block(ep, px, sentinel) ||
					(sentinel.m_wsse != expected_sentinel.m_wsse) ||
					(sentinel.m_xuastc_tm_index != expected_sentinel.m_xuastc_tm_index) ||
					(sentinel.m_angular_align_accepted != expected_sentinel.m_angular_align_accepted) ||
					(sentinel.m_angular_align_tried != expected_sentinel.m_angular_align_tried) ||
					(sentinel.m_angular_align_tried_wise_mask != expected_sentinel.m_angular_align_tried_wise_mask) ||
					(memcmp(&sentinel.m_phys_block, &expected_sentinel.m_phys_block, sizeof(sentinel.m_phys_block)) != 0) ||
					(sentinel.m_log_block.m_solid_color[0] != expected_sentinel.m_log_block.m_solid_color[0]))
				{
					fprintf(stderr, "compress_block failed to preserve caller sentinel on failure!\n");
					return false;
				}
			}

			// 8d. Unaligned winner recovery before fallback in finalize_and_pack_block_result (Claim #7-res)
			{
				encode_params ep;
				ep.m_block_width = 4; ep.m_block_height = 4;
				ep.m_allow_void_extent = false;

				// Build a valid distinct 4x4 CEM 8 logical block as the unaligned finalist
				block_encode_result seed_res;
				encode_params ep_seed = ep;
				ep_seed.m_effort = 0;
				ep_seed.m_allowed_cem_mask = (1u << astc_helpers::CEM_LDR_RGB_DIRECT);
				if (!compress_block(ep_seed, px, seed_res))
				{
					fprintf(stderr, "Failed to build valid unaligned seed block!\n");
					return false;
				}

				block_context& ctx = fresh_ctx();
				ctx.m_pParams = &ep; ctx.m_pBs = &bs4;
				ctx.m_bw = 4; ctx.m_bh = 4; ctx.m_num_pixels = 16;
				ctx.m_is_srgb = true; ctx.m_pSrc_pixels = px;
				ctx.m_allowed_cem_mask = ep.get_effective_cem_mask();
				for (uint32_t c = 0; c < 4; c++) { ctx.m_cw[c] = 1; ctx.m_cw_f[c] = 1.0f; ctx.m_cw_sqrt[c] = 1.0f; }
				ctx.m_cw_sum_rgb = 3.0f; ctx.m_cw_sum_rgba = 4.0f;

				// Corrupt primary best_log so packing fails, while providing a valid unaligned finalist
				ctx.m_has_best = true;
				ctx.m_best_log.clear();
				ctx.m_best_log.m_grid_width = 1; ctx.m_best_log.m_grid_height = 1;
				ctx.m_has_best_unaligned = true;
				ctx.m_best_unaligned_log = seed_res.m_log_block;
				ctx.m_best_unaligned_wsse = seed_res.m_wsse;

				block_encode_result res;
				if (!finalize_and_pack_block_result(ctx, res) ||
					!verify_recovered(res, ep, false) ||
					(memcmp(&res.m_phys_block, &seed_res.m_phys_block, sizeof(res.m_phys_block)) != 0))
				{
					fprintf(stderr, "finalize_and_pack_block_result did not adopt valid m_best_unaligned_log before fallback!\n");
					return false;
				}

				// In XUASTC mode, an illegal unaligned finalist (CEM 1) must be skipped in favor of verified fallback
				ep.m_xuastc_ldr_subset_only = true;
				ctx.m_allowed_cem_mask = ep.get_effective_cem_mask();
				ctx.m_has_best = true;
				ctx.m_best_log.clear();
				ctx.m_best_log.m_grid_width = 1; ctx.m_best_log.m_grid_height = 1;
				ctx.m_has_best_unaligned = true;
				ctx.m_best_unaligned_log.clear();
				ctx.m_best_unaligned_log.m_grid_width = 4; ctx.m_best_unaligned_log.m_grid_height = 4;
				ctx.m_best_unaligned_log.m_weight_ise_range = astc_helpers::BISE_8_LEVELS;
				ctx.m_best_unaligned_log.m_endpoint_ise_range = astc_helpers::BISE_256_LEVELS;
				ctx.m_best_unaligned_log.m_num_partitions = 1;
				ctx.m_best_unaligned_log.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS;

				block_encode_result res_x;
				if (!finalize_and_pack_block_result(ctx, res_x) || !verify_recovered(res_x, ep, true))
				{
					fprintf(stderr, "finalize_and_pack_block_result failed XUASTC fallback after rejecting illegal unaligned finalist!\n");
					return false;
				}
			}
		}

		// 9. Base+Scale LS multi-start convergence + 10x10 constant-RGB CEM 10 regression (Claim #1)
		{
			// 9a. Direct solve_rgb_base_scale_ls with 90% zero weights and constant RGB (87, 168, 207)
			float ch_buf[4][MAX_BLOCK_PIXELS_PAD] = {};
			float t0[MAX_BLOCK_PIXELS] = {};
			for (uint32_t i = 0; i < 100u; i++)
			{
				ch_buf[0][i] = 87.0f;
				ch_buf[1][i] = 168.0f;
				ch_buf[2][i] = 207.0f;
				ch_buf[3][i] = 0.0f;
				t0[i] = (i < 10u) ? ((float)(10u - i) * 0.1f) : 0.0f;
			}
			const float cw_f[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
			float out_lo[4], out_hi[4];
			solve_rgb_base_scale_ls(ch_buf, t0, nullptr, false, 0u, 100u, nullptr, cw_f, out_lo, out_hi);
			double rgb_sse = 0.0;
			for (uint32_t i = 0; i < 100u; i++)
			{
				for (uint32_t c = 0; c < 3u; c++)
				{
					const double pred = (1.0 - (double)t0[i]) * (double)out_lo[c] + (double)t0[i] * (double)out_hi[c];
					const double d = pred - (double)ch_buf[c][i];
					rgb_sse += d * d;
				}
			}
			// Exact global minimum at alpha = 255/256 for this 100-texel fixture is ~4.289 (old buggy solver gave > 5000)
			if (rgb_sse > 5.0)
			{
				fprintf(stderr, "solve_rgb_base_scale_ls mostly-zero-weight convergence failed: rgb_sse=%.4f (expected <= 5.0)\n", rgb_sse);
				return false;
			}

			// 9b. End-to-end 10x10 block: RGB (87, 168, 207), alpha 0 except col 0 = {22,20,18,16,14,12,10,8,6,5}
			static const uint8_t s_col0_a[10] = { 22, 20, 18, 16, 14, 12, 10, 8, 6, 5 };
			color_rgba blk10[100];
			for (uint32_t y = 0; y < 10u; y++)
				for (uint32_t x = 0; x < 10u; x++)
					blk10[x + y * 10u].set(87, 168, 207, (x == 0u) ? (int)s_col0_a[y] : 0);

			const uint32_t test_efforts[3] = { 0u, 3u, 5u };
			for (uint32_t ei = 0; ei < 3u; ei++)
			{
				encode_params ep;
				ep.init(10, 10, test_efforts[ei]);
				ep.m_allow_void_extent = false;
				ep.m_allowed_cem_mask = (1u << astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A);
				block_encode_result res;
				if (!compress_block(ep, blk10, res) || (res.m_wsse > 300.0))
				{
					fprintf(stderr, "10x10 constant-RGB CEM 10 regression failed at effort=%u: wsse=%.2f (expected <= 300)\n",
						test_efforts[ei], res.m_wsse);
					return false;
				}
			}
		}

		// 10. Nested PCA threshold fractions & 2/3-subset dual-plane Stage-2 shortlist (Claim #2)
		{
			// 10a. Verify s_p2_pca_fracs prefix nesting (9 distinct fractions in (0, 1))
			for (uint32_t i = 0; i < 9u; i++)
			{
				if (!((s_p2_pca_fracs[i] > 0.0f) && (s_p2_pca_fracs[i] < 1.0f)))
				{
					fprintf(stderr, "s_p2_pca_fracs[%u]=%.4f out of (0,1)!\n", i, s_p2_pca_fracs[i]);
					return false;
				}
				for (uint32_t j = i + 1u; j < 9u; j++)
				{
					if (fabsf(s_p2_pca_fracs[i] - s_p2_pca_fracs[j]) < 1e-4f)
					{
						fprintf(stderr, "Duplicate fraction in s_p2_pca_fracs[%u] vs [%u]!\n", i, j);
						return false;
					}
				}
			}

			const block_size_tables& bs4 = get_block_size_tables(0);

			// 10b. 2-subset dual-plane shortlist: (R, G) exact line per subset, B orthogonal -> DP linefit == 0, SP linefit >> 0
			{
				const auto& pats2 = bs4.m_parts[0];
				uint32_t target_pi = 0;
				for (uint32_t pi = 0; pi < (uint32_t)pats2.size(); pi++)
				{
					const uint32_t c0 = (uint32_t)(pats2[pi].m_subset_ofs[1] - pats2[pi].m_subset_ofs[0]);
					const uint32_t c1 = (uint32_t)(pats2[pi].m_subset_ofs[2] - pats2[pi].m_subset_ofs[1]);
					if ((c0 == 8u) && (c1 == 8u))
					{
						target_pi = pi;
						break;
					}
				}
				const unique_partition& up2 = pats2[target_pi];
				color_rgba px[16];
				for (uint32_t p = 0; p < 2u; p++)
				{
					const uint32_t s = up2.m_subset_ofs[p], e = up2.m_subset_ofs[p + 1u];
					for (uint32_t k = s; k < e; k++)
					{
						const uint32_t ti = up2.m_subset_texels[k];
						const uint32_t local_k = k - s;
						const uint8_t b = (local_k & 1u) ? 160u : 96u;
						if (p == 0u)
						{
							const uint8_t v = (uint8_t)(20u + local_k * 8u);
							px[ti].set(v, v, b, 255);
						}
						else
						{
							const uint8_t r = (uint8_t)(180u + local_k * 8u);
							const uint8_t g = (uint8_t)(240u - local_k * 8u);
							px[ti].set(r, g, b, 255);
						}
					}
				}

				encode_params ep;
				ep.init(4, 4, 5);
				std::unique_ptr<block_scratch> scr_buf(new (std::nothrow) block_scratch());
				if (!scr_buf) return false;
				block_context& ctx = scr_buf->m_ctx;
				ctx = block_context();
				ctx.m_pParams = &ep; ctx.m_pBs = &bs4; ctx.m_ecfg = g_effort_configs[5];
				ctx.m_bw = 4; ctx.m_bh = 4; ctx.m_num_pixels = 16;
				ctx.m_is_srgb = true; ctx.m_pSrc_pixels = px;
				for (uint32_t c = 0; c < 4; c++) { ctx.m_cw[c] = 1; ctx.m_cw_f[c] = 1.0f; ctx.m_cw_sqrt[c] = 1.0f; }
				ctx.m_cw_sum_rgb = 3.0f; ctx.m_cw_sum_rgba = 4.0f;
				analyze_block(ctx);

				float var_err = 0.0f, sp_err = 0.0f, dp_err = 0.0f;
				score_partition_stage2_fused(ctx, up2, 2u, true, true, var_err, sp_err, dp_err);
				if ((dp_err > 1e-2f) || (sp_err < 5000.0f))
				{
					fprintf(stderr, "2-part DP linefit score mismatch: dp=%.4f (exp ~0) sp=%.4f (exp >5000)\n", dp_err, sp_err);
					return false;
				}

				uint16_t out2[64];
				const uint32_t cnt2 = find_best_partitions_2(*scr_buf, out2, 6u);
				bool found2 = false;
				for (uint32_t i = 0; i < cnt2; i++)
					if (out2[i] == target_pi)
						found2 = true;
				if (!found2)
				{
					fprintf(stderr, "find_best_partitions_2 missed exact dual-plane target partition %u!\n", target_pi);
					return false;
				}
			}

			// 10c. 3-subset dual-plane shortlist: 3 well-separated (R, G) lines + orthogonal B
			{
				const auto& pats3 = bs4.m_parts[1];
				uint32_t target_pi = 0;
				for (uint32_t pi = 0; pi < (uint32_t)pats3.size(); pi++)
				{
					const uint32_t c0 = (uint32_t)(pats3[pi].m_subset_ofs[1] - pats3[pi].m_subset_ofs[0]);
					const uint32_t c1 = (uint32_t)(pats3[pi].m_subset_ofs[2] - pats3[pi].m_subset_ofs[1]);
					const uint32_t c2 = (uint32_t)(pats3[pi].m_subset_ofs[3] - pats3[pi].m_subset_ofs[2]);
					if ((c0 >= 4u) && (c1 >= 4u) && (c2 >= 4u))
					{
						target_pi = pi;
						break;
					}
				}
				const unique_partition& up3 = pats3[target_pi];
				color_rgba px[16];
				for (uint32_t p = 0; p < 3u; p++)
				{
					const uint32_t s = up3.m_subset_ofs[p], e = up3.m_subset_ofs[p + 1u];
					for (uint32_t k = s; k < e; k++)
					{
						const uint32_t ti = up3.m_subset_texels[k];
						const uint32_t lk = k - s;
						const uint8_t b = (lk & 1u) ? 156u : 100u;
						if (p == 0u)
							px[ti].set((uint8_t)(10u + lk * 6u), (uint8_t)(10u + lk * 6u), b, 255);
						else if (p == 1u)
							px[ti].set((uint8_t)(200u + lk * 6u), (uint8_t)(10u + lk * 6u), b, 255);
						else
							px[ti].set((uint8_t)(10u + lk * 6u), (uint8_t)(200u + lk * 6u), b, 255);
					}
				}

				encode_params ep;
				ep.init(4, 4, 7);
				std::unique_ptr<block_scratch> scr_buf(new (std::nothrow) block_scratch());
				if (!scr_buf) return false;
				block_context& ctx = scr_buf->m_ctx;
				ctx = block_context();
				ctx.m_pParams = &ep; ctx.m_pBs = &bs4; ctx.m_ecfg = g_effort_configs[7];
				ctx.m_bw = 4; ctx.m_bh = 4; ctx.m_num_pixels = 16;
				ctx.m_is_srgb = true; ctx.m_pSrc_pixels = px;
				for (uint32_t c = 0; c < 4; c++) { ctx.m_cw[c] = 1; ctx.m_cw_f[c] = 1.0f; ctx.m_cw_sqrt[c] = 1.0f; }
				ctx.m_cw_sum_rgb = 3.0f; ctx.m_cw_sum_rgba = 4.0f;
				analyze_block(ctx);

				float var_err = 0.0f, sp_err = 0.0f, dp_err = 0.0f;
				score_partition_stage2_fused(ctx, up3, 3u, true, true, var_err, sp_err, dp_err);
				if ((dp_err > 1e-2f) || (sp_err < 1500.0f))
				{
					fprintf(stderr, "3-part DP linefit score mismatch: dp=%.4f (exp ~0) sp=%.4f (exp >1500)\n", dp_err, sp_err);
					return false;
				}

				uint16_t out3[64];
				const uint32_t cnt3 = find_best_partitions_3_or_4(*scr_buf, 3u, ctx.m_ecfg.m_p3_kmeans_restarts, ctx.m_ecfg.m_p3_stage1_top, out3, 8u);
				bool found3 = false;
				for (uint32_t i = 0; i < cnt3; i++)
					if (out3[i] == target_pi)
						found3 = true;
				if (!found3)
				{
					fprintf(stderr, "find_best_partitions_3_or_4 missed exact dual-plane target partition %u!\n", target_pi);
					return false;
				}
			}
		}

		// 12. Partial border image edge-replication & exact in-bounds *pTotal_wsse (unit & unequal cw, 1x1 / narrow / tall / non-square)
		{
			struct border_case
			{
				uint32_t iw, ih, bw, bh;
				uint32_t cw[4];
			};
			static const border_case s_border_cases[5] = {
				{  7u,  5u,  4u,  4u, {   1u,  1u, 1u,  1u } },
				{  7u,  5u,  4u,  4u, { 256u, 16u, 4u, 32u } },
				{  1u,  1u,  6u,  5u, {  64u,  8u, 2u, 16u } },
				{  1u, 13u, 12u, 10u, {  32u,  4u, 1u,  8u } },
				{ 13u,  1u, 12u, 10u, { 128u, 16u, 4u,  1u } }
			};
			for (uint32_t ci = 0; ci < 5u; ci++)
			{
				const border_case& bc = s_border_cases[ci];
				image img(bc.iw, bc.ih);
				for (uint32_t y = 0; y < bc.ih; y++)
				{
					for (uint32_t x = 0; x < bc.iw; x++)
						img(x, y).set((uint8_t)(x * 35u + 10u), (uint8_t)(y * 50u + 15u), (uint8_t)((x ^ y) * 30u), (uint8_t)(200u + x * 7u));
				}

				encode_params ep;
				ep.init(bc.bw, bc.bh, 4);
				for (uint32_t c = 0; c < 4u; c++)
					ep.m_chan_weights[c] = bc.cw[c];

				basisu::vector<astc_helpers::astc_block> phys;
				double total_wsse = -1.0;
				if (!compress_image(ep, img, phys, nullptr, nullptr, &total_wsse, nullptr))
				{
					fprintf(stderr, "compress_image failed on border case %u (%ux%u, %ux%u)!\n", ci, bc.iw, bc.ih, bc.bw, bc.bh);
					return false;
				}
				const uint32_t nbx = (bc.iw + bc.bw - 1u) / bc.bw;
				const uint32_t nby = (bc.ih + bc.bh - 1u) / bc.bh;
				if (phys.size() != (size_t)nbx * (size_t)nby)
				{
					fprintf(stderr, "compress_image wrong block count on border case %u (%zu != %u)!\n", ci, phys.size(), nbx * nby);
					return false;
				}

				// Compute exact reference WSSE over ONLY in-bounds image pixels (0..iw-1, 0..ih-1)
				uint64_t ref_wsse = 0;
				for (uint32_t by = 0; by < nby; by++)
				{
					for (uint32_t bx = 0; bx < nbx; bx++)
					{
						astc_helpers::log_astc_block unp;
						color_rgba dec_px[MAX_BLOCK_PIXELS];
						if (!astc_helpers::unpack_block(&phys[bx + by * nbx], unp, bc.bw, bc.bh) ||
							!astc_helpers::decode_block(unp, dec_px, bc.bw, bc.bh, ep.m_decode_mode))
							return false;
						for (uint32_t y = 0; y < bc.bh; y++)
						{
							const uint32_t iy = by * bc.bh + y;
							if (iy >= bc.ih) continue;
							for (uint32_t x = 0; x < bc.bw; x++)
							{
								const uint32_t ix = bx * bc.bw + x;
								if (ix >= bc.iw) continue;
								const color_rgba& src = img(ix, iy);
								const color_rgba& dst = dec_px[x + y * bc.bw];
								const int dr = (int)dst.r - (int)src.r;
								const int dg = (int)dst.g - (int)src.g;
								const int db = (int)dst.b - (int)src.b;
								const int da = (int)dst.a - (int)src.a;
								ref_wsse += (uint64_t)(dr * dr) * bc.cw[0] + (uint64_t)(dg * dg) * bc.cw[1] +
									(uint64_t)(db * db) * bc.cw[2] + (uint64_t)(da * da) * bc.cw[3];
							}
						}
					}
				}
				if (total_wsse != (double)ref_wsse)
				{
					fprintf(stderr, "Border case %u *pTotal_wsse mismatch: got=%.6f expected_in_bounds=%llu!\n", ci, total_wsse, (unsigned long long)ref_wsse);
					return false;
				}
			}
		}

		// 13. Bit-exact encode_stats determinism across ST vs 4T compress_image (Claim #9)
		{
			const uint32_t iw = 32u, ih = 32u;
			image img(iw, ih);
			uint32_t rng = 0xCAFEBABEu;
			auto next_u8 = [&]() -> uint8_t
			{
				rng = rng * 1664525u + 1013904223u;
				return (uint8_t)((rng >> 16) & 255u);
			};
			for (uint32_t y = 0; y < ih; y++)
			{
				for (uint32_t x = 0; x < iw; x++)
				{
					const uint8_t r = (uint8_t)((x * 7u + y * 3u + (next_u8() & 31u)) & 255u);
					const uint8_t g = (uint8_t)((x * 3u + y * 9u + (next_u8() & 31u)) & 255u);
					const uint8_t b = (uint8_t)(((x ^ y) * 11u + (next_u8() & 63u)) & 255u);
					img(x, y).set(r, g, b, 255);
				}
			}

			encode_params ep;
			ep.init(4, 4, 5);
			ep.m_angular_align_mode = cAngularAlignEnabled;

			basisu::vector<astc_helpers::astc_block> phys_st, phys_mt;
			double wsse_st = 0.0, wsse_mt = 0.0;
			basisu::vector<encode_stats> stats_buf(2);
			encode_stats& stats_st = stats_buf[0];
			encode_stats& stats_mt = stats_buf[1];
			stats_st.clear();
			stats_mt.clear();

			if (!compress_image(ep, img, phys_st, nullptr, nullptr, &wsse_st, &stats_st))
			{
				fprintf(stderr, "ST compress_image failed in determinism test!\n");
				return false;
			}
			job_pool jp(4);
			if (!compress_image(ep, img, phys_mt, nullptr, &jp, &wsse_mt, &stats_mt))
			{
				fprintf(stderr, "4T compress_image failed in determinism test!\n");
				return false;
			}
			if ((phys_st.size() != phys_mt.size()) ||
				(memcmp(phys_st.data(), phys_mt.data(), phys_st.size() * sizeof(astc_helpers::astc_block)) != 0) ||
				(wsse_st != wsse_mt) ||
				(stats_st.m_angular_align_tried_blocks == 0) ||
				(memcmp(&stats_st, &stats_mt, sizeof(encode_stats)) != 0))
			{
				fprintf(stderr, "ST vs 4T bit-exact determinism failed (wsse %.6f vs %.6f, tried=%llu)!\n",
					wsse_st, wsse_mt, (unsigned long long)stats_st.m_angular_align_tried_blocks);
				return false;
			}
		}

		// 16. Single-bit CEM locks x !allow_bc x xuastc + direct internal guard tests (encode_cem8_12_direct, ang_generate_proposals, sym3x3_max_eig)
		{
			const uint32_t bw = 12u, bh = 12u;
			color_rgba px[MAX_BLOCK_PIXELS];
			for (uint32_t y = 0; y < bh; y++)
			{
				for (uint32_t x = 0; x < bw; x++)
				{
					const uint32_t i = x + y * bw;
					px[i].set(
						(uint8_t)((x * 23u + y * 5u) & 255u),
						(uint8_t)((255u - x * 21u + y * 13u) & 255u),
						(uint8_t)(((x ^ y) * 31u) & 255u),
						(uint8_t)((y * 23u) & 255u));
				}
			}

			static const uint32_t s_cems[10] = {
				astc_helpers::CEM_LDR_LUM_DIRECT, astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS,
				astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT, astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS,
				astc_helpers::CEM_LDR_RGB_BASE_SCALE,
				astc_helpers::CEM_LDR_RGB_DIRECT, astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET,
				astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A,
				astc_helpers::CEM_LDR_RGBA_DIRECT, astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET
			};
			for (uint32_t ci = 0; ci < 10u; ci++)
			{
				for (uint32_t bc = 0; bc < 2u; bc++)
				{
					for (uint32_t xu = 0; xu < 2u; xu++)
					{
						encode_params ep;
						ep.init(bw, bh, 6u);
						ep.m_allowed_cem_mask = (1u << s_cems[ci]);
						ep.m_allow_void_extent = false;
						ep.m_allow_blue_contraction = (bc != 0u);
						ep.m_xuastc_ldr_subset_only = (xu != 0u);
						if (!ep.validate())
							continue; // e.g., XUASTC excludes CEM 1/5
						block_encode_result res;
						if (!compress_block(ep, px, res))
						{
							fprintf(stderr, "Hang/torture test: single-bit CEM %u (bc=%u xu=%u) failed!\n", s_cems[ci], bc, xu);
							return false;
						}
						astc_helpers::log_astc_block unp;
						if (!astc_helpers::unpack_block(&res.m_phys_block, unp, bw, bh))
						{
							fprintf(stderr, "Hang/torture test: single-bit CEM %u unpack failed!\n", s_cems[ci]);
							return false;
						}
					}
				}
			}

			// Direct test: encode_cem8_12_direct maximally inverted (255,255,255) vs (0,0,0) at BISE_256 with !allow_bc
			{
				const float lo[4] = { 255.0f, 255.0f, 255.0f, 255.0f };
				const float hi[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
				const float cw[4] = { 256.0f, 1.0f, 1.0f, 1.0f };
				uint8_t ise[8] = {};
				encode_cem8_12_direct(astc_helpers::CEM_LDR_RGB_DIRECT, lo, hi, astc_helpers::BISE_256_LEVELS, cw, false, ise);
				const auto& tab = astc_helpers::g_dequant_tables.get_endpoint_tab(astc_helpers::BISE_256_LEVELS);
				const int s0 = (int)tab.m_ISE_to_val[ise[0]] + (int)tab.m_ISE_to_val[ise[2]] + (int)tab.m_ISE_to_val[ise[4]];
				const int s1 = (int)tab.m_ISE_to_val[ise[1]] + (int)tab.m_ISE_to_val[ise[3]] + (int)tab.m_ISE_to_val[ise[5]];
				if (s1 < s0)
				{
					fprintf(stderr, "Hang/torture test: encode_cem8_12_direct !allow_bc violated s1 >= s0 (%d < %d)!\n", s1, s0);
					return false;
				}
			}

			// Direct test: ang_generate_proposals rejects NaN/Inf cleanly without UB
			{
				constexpr float qnan = std::numeric_limits<float>::quiet_NaN();
				constexpr float pinf = std::numeric_limits<float>::infinity();
				float w_arr[16], l_arr[16];
				for (uint32_t i = 0; i < 16; i++) { w_arr[i] = (float)i * (1.0f / 15.0f); l_arr[i] = 1.0f; }
				ang_proposal props[8];
				if ((ang_generate_proposals(w_arr, l_arr, 16u, astc_helpers::BISE_6_LEVELS, qnan, 1.0f, 1.0f, 8u, false, props, 8u) != 0u) ||
					(ang_generate_proposals(w_arr, l_arr, 16u, astc_helpers::BISE_6_LEVELS, 0.0f, pinf, 1.0f, 8u, false, props, 8u) != 0u) ||
					(ang_generate_proposals(w_arr, l_arr, 16u, astc_helpers::BISE_6_LEVELS, 0.0f, 1.0f, qnan, 8u, false, props, 8u) != 0u))
				{
					fprintf(stderr, "Hang/torture test: ang_generate_proposals failed to reject NaN/Inf bounds!\n");
					return false;
				}
				w_arr[0] = qnan; l_arr[1] = pinf;
				const uint32_t n_poison = ang_generate_proposals(w_arr, l_arr, 16u, astc_helpers::BISE_6_LEVELS, 0.0f, 1.0f, 1.0f, 8u, false, props, 8u);
				for (uint32_t k = 0; k < n_poison; k++)
				{
					if ((!std::isfinite(props[k].m_L)) || (!std::isfinite(props[k].m_S)) || (!std::isfinite(props[k].m_err)))
					{
						fprintf(stderr, "Hang/torture test: ang_generate_proposals returned non-finite proposal on poisoned input!\n");
						return false;
					}
				}
			}

			// Direct test: sym3x3_max_eig on zero, subnormal, and large matrices
			{
				const double e0 = sym3x3_max_eig(0.0, 0.0, 0.0, 0.0, 0.0, 0.0);
				const double es = sym3x3_max_eig(1e-200, 1e-201, 0.0, 1e-200, 0.0, 1e-200);
				const double el = sym3x3_max_eig(1e100, 1e99, 1e98, 2e100, 1e99, 3e100);
				if ((!std::isfinite(e0)) || (!std::isfinite(es)) || (!std::isfinite(el)))
				{
					fprintf(stderr, "Hang/torture test: sym3x3_max_eig returned non-finite!\n");
					return false;
				}
			}
		}

		// 17. Partial 13x13 border image at 12x12 (binary-mask Stage-1 fast path + ST==4T determinism) & luma_opaque PRNG at e=10
		{
			image img(13, 13);
			uint32_t rng = 0xDEADBEEFu;
			for (uint32_t y = 0; y < 13; y++)
			{
				for (uint32_t x = 0; x < 13; x++)
				{
					rng = rng * 1664525u + 1013904223u;
					const uint8_t r = (uint8_t)((rng >> 16) & 255u);
					rng = rng * 1664525u + 1013904223u;
					const uint8_t g = (uint8_t)((rng >> 16) & 255u);
					rng = rng * 1664525u + 1013904223u;
					const uint8_t b = (uint8_t)((rng >> 16) & 255u);
					img(x, y).set(r, g, b, 255u);
				}
			}
			encode_params ep;
			ep.init(12, 12, 6);
			basisu::vector<astc_helpers::astc_block> st_blks, mt_blks;
			double st_wsse = 0.0, mt_wsse = 0.0;
			job_pool jp(4);
			if (!compress_image(ep, img, st_blks, nullptr, nullptr, &st_wsse) ||
				!compress_image(ep, img, mt_blks, nullptr, &jp, &mt_wsse))
			{
				fprintf(stderr, "Hang/torture test: 13x13 partial-border 12x12 compress_image failed!\n");
				return false;
			}
			if ((st_blks.size() != 4u) || (mt_blks.size() != 4u) ||
				(memcmp(st_blks.data(), mt_blks.data(), 4u * sizeof(astc_helpers::astc_block)) != 0) ||
				(st_wsse != mt_wsse))
			{
				fprintf(stderr, "Hang/torture test: 13x13 partial-border ST vs 4T mismatch!\n");
				return false;
			}

			// Pure opaque grayscale PRNG block at 12x12 e=10 (exercises luma_opaque 1024-pattern path + max effort)
			color_rgba gpx[MAX_BLOCK_PIXELS];
			for (uint32_t i = 0; i < 144u; i++)
			{
				rng = rng * 1664525u + 1013904223u;
				const uint8_t v = (uint8_t)((rng >> 16) & 255u);
				gpx[i].set(v, v, v, 255u);
			}
			encode_params ep10;
			ep10.init(12, 12, 10);
			block_encode_result gres;
			if (!compress_block(ep10, gpx, gres) || (!std::isfinite(gres.m_wsse)))
			{
				fprintf(stderr, "Hang/torture test: 12x12 luma_opaque e=10 failed!\n");
				return false;
			}
		}

		// 18. Invalid/out-of-range parameter rejection
		{
			color_rgba px[16];
			for (uint32_t i = 0; i < 16; i++) px[i].set(10, 20, 30, 255);
			block_encode_result res;
			encode_params ep;
			ep.init(4, 4, 5); ep.m_effort = 11u;
			if (compress_block(ep, px, res)) { fprintf(stderr, "Accepted effort=11!\n"); return false; }
			ep.init(4, 4, 5); ep.m_max_partitions = 0u;
			if (compress_block(ep, px, res)) { fprintf(stderr, "Accepted max_partitions=0!\n"); return false; }
			ep.init(4, 4, 5); ep.m_max_partitions = 5u;
			if (compress_block(ep, px, res)) { fprintf(stderr, "Accepted max_partitions=5!\n"); return false; }
			ep.init(4, 4, 5); ep.m_chan_weights[0] = 0u;
			if (compress_block(ep, px, res)) { fprintf(stderr, "Accepted cw=0!\n"); return false; }
			ep.init(4, 4, 5); ep.m_chan_weights[0] = 257u;
			if (compress_block(ep, px, res)) { fprintf(stderr, "Accepted cw=257!\n"); return false; }
			ep.init(4, 4, 5); ep.m_block_width = 3u;
			if (compress_block(ep, px, res)) { fprintf(stderr, "Accepted bw=3!\n"); return false; }
			ep.init(4, 4, 5); ep.m_angular_align_mode = static_cast<angular_align_mode>(4u);
			if (compress_block(ep, px, res)) { fprintf(stderr, "Accepted angular_align_mode=4!\n"); return false; }
			ep.init(4, 4, 5); ep.m_allowed_cem_mask = 0u; ep.m_allow_void_extent = false;
			if (compress_block(ep, px, res)) { fprintf(stderr, "Accepted cem_mask=0 without void-extent!\n"); return false; }
			ep.m_allow_void_extent = true;
			if (!compress_block(ep, px, res) || (!res.m_log_block.m_solid_color_flag_ldr))
			{
				fprintf(stderr, "Failed void-extent solid block with cem_mask=0!\n");
				return false;
			}
		}

		// 19. RGB dual-plane partition candidates on alpha blocks (2-subset locked & unlocked + 3-subset locked)
		{
			const auto& tbl4 = get_block_size_tables((uint32_t)astc_helpers::find_astc_block_size_index(4, 4));
			const unique_partition* pPat2 = nullptr;
			for (const auto& p : tbl4.m_parts[0])
			{
				uint32_t combos[2] = { 0, 0 };
				for (uint32_t i = 0; i < 16u; i++)
					combos[p.m_part[i]] |= 1u << ((i & 1u) + 2u * ((i >> 2u) & 1u));
				if ((combos[0] == 15u) && (combos[1] == 15u))
				{
					pPat2 = &p;
					break;
				}
			}
			if (!pPat2)
			{
				fprintf(stderr, "Review test 19: failed to find 4x4 2-subset pattern!\n");
				return false;
			}
			astc_helpers::log_astc_block cand;
			cand.clear();
			cand.m_grid_width = cand.m_grid_height = 4;
			cand.m_num_partitions = 2;
			cand.m_partition_id = pPat2->m_seed;
			cand.m_dual_plane = true;
			cand.m_color_component_selector = 0;
			cand.m_weight_ise_range = astc_helpers::BISE_2_LEVELS;
			const int ep_ise2 = s_ep_range_for_bits[12][128u - get_header_bits(2, true, false) - 32u];
			cand.m_endpoint_ise_range = (uint8_t)ep_ise2;
			const float cw16[4] = { 16.0f, 16.0f, 16.0f, 1.0f };
			for (uint32_t p = 0; p < 2u; p++)
			{
				cand.m_color_endpoint_modes[p] = astc_helpers::CEM_LDR_RGB_DIRECT;
				const float v = p ? 224.0f : 0.0f;
				float lo[4] = { v, v, v, 255.0f };
				float hi[4] = { v + 31.0f, v + 31.0f, v + 31.0f, 255.0f };
				if (!encode_cem_endpoints_or_reduced_seed(astc_helpers::CEM_LDR_RGB_DIRECT, lo, hi, (uint32_t)ep_ise2, cw16, false, cand.m_endpoints + 6u * p))
					return false;
			}
			const auto& wtab2 = astc_helpers::g_dequant_tables.get_weight_tab(cand.m_weight_ise_range);
			for (uint32_t i = 0; i < 16u; i++)
			{
				astc_helpers::get_weight(cand, 0, i) = wtab2.m_val_to_ise[(i & 1u) ? 64u : 0u];
				astc_helpers::get_weight(cand, 1, i) = wtab2.m_val_to_ise[(i & 4u) ? 64u : 0u];
			}
			astc_helpers::astc_block packed;
			astc_helpers::log_astc_block unp;
			color_rgba pixels[16];
			if (!astc_helpers::pack_astc_block(packed, cand) ||
				!astc_helpers::unpack_block(&packed, unp, 4, 4) ||
				!astc_helpers::decode_block(unp, pixels, 4, 4, astc_helpers::cDecodeModeSRGB8))
				return false;

			encode_params ep;
			ep.init(4, 4, 10);
			ep.m_allowed_cem_mask = (1u << astc_helpers::CEM_LDR_RGB_DIRECT);
			ep.m_allow_void_extent = false;
			ep.m_allow_blue_contraction = false;
			ep.m_allow_mixed_cems = false;
			ep.m_max_partitions = 2;
			ep.m_allow_suboptimal_cem = false;
			ep.m_angular_align_mode = cAngularAlignDisabled;
			ep.m_chan_weights[0] = ep.m_chan_weights[1] = ep.m_chan_weights[2] = 16u;
			ep.m_chan_weights[3] = 1u;

			block_encode_result r_op, r_al, r_un;
			if (!compress_block(ep, pixels, r_op) || (r_op.m_wsse > 0.0))
			{
				fprintf(stderr, "Review test 19: opaque CEM8 DP witness WSSE=%.3f (expected 0)!\n", r_op.m_wsse);
				return false;
			}
			pixels[0].a = 254;
			if (!compress_block(ep, pixels, r_al) || (r_al.m_wsse > 1.0) || (!r_al.m_log_block.m_dual_plane) || (r_al.m_log_block.m_num_partitions != 2u))
			{
				fprintf(stderr, "Review test 19: alpha-edited CEM8 locked DP witness failed (WSSE=%.3f, P=%u, DP=%u)!\n",
					r_al.m_wsse, r_al.m_log_block.m_num_partitions, (uint32_t)r_al.m_log_block.m_dual_plane);
				return false;
			}
			// Independently verify physically decoded WSSE
			astc_helpers::log_astc_block u_al;
			color_rgba d_al[16];
			if (!astc_helpers::unpack_block(&r_al.m_phys_block, u_al, 4, 4) ||
				!astc_helpers::decode_block(u_al, d_al, 4, 4, ep.m_decode_mode))
				return false;
			double dec_wsse = 0.0;
			for (uint32_t i = 0; i < 16u; i++)
			{
				const int dr = (int)d_al[i].r - (int)pixels[i].r;
				const int dg = (int)d_al[i].g - (int)pixels[i].g;
				const int db = (int)d_al[i].b - (int)pixels[i].b;
				const int da = (int)d_al[i].a - (int)pixels[i].a;
				dec_wsse += 16.0 * (dr * dr + dg * dg + db * db) + (double)(da * da);
			}
			if (dec_wsse > 1.0)
			{
				fprintf(stderr, "Review test 19: decoded WSSE=%.3f > 1!\n", dec_wsse);
				return false;
			}

			// Unlocked CEM mask on the same a[0]=254 witness must also achieve WSSE <= 1
			encode_params ep_un = ep;
			ep_un.m_allowed_cem_mask = 0xFFFFFFFFu;
			ep_un.m_allow_mixed_cems = true;
			if (!compress_block(ep_un, pixels, r_un) || (r_un.m_wsse > 1.0))
			{
				fprintf(stderr, "Review test 19: unlocked alpha-edited witness failed (WSSE=%.3f > 1, P=%u dp=%u ccs=%u cem0=%u cem1=%u gw=%u gh=%u wi=%u ei=%u pid=%u target=%u)!\n",
					r_un.m_wsse, r_un.m_log_block.m_num_partitions, (uint32_t)r_un.m_log_block.m_dual_plane,
					r_un.m_log_block.m_color_component_selector, r_un.m_log_block.m_color_endpoint_modes[0],
					r_un.m_log_block.m_color_endpoint_modes[1], r_un.m_log_block.m_grid_width, r_un.m_log_block.m_grid_height,
					r_un.m_log_block.m_weight_ise_range, r_un.m_log_block.m_endpoint_ise_range,
					r_un.m_log_block.m_partition_id, pPat2->m_seed);
				return false;
			}

			// 3-subset locked CEM 8 dual-plane on alpha block
			const unique_partition& pat3 = tbl4.m_parts[1][0];
			astc_helpers::log_astc_block cand3;
			cand3.clear();
			cand3.m_grid_width = 4; cand3.m_grid_height = 3;
			cand3.m_num_partitions = 3;
			cand3.m_partition_id = pat3.m_seed;
			cand3.m_dual_plane = true;
			cand3.m_color_component_selector = 0;
			cand3.m_weight_ise_range = astc_helpers::BISE_2_LEVELS;
			const int wbits3 = astc_helpers::get_ise_sequence_bits(24, cand3.m_weight_ise_range);
			const int ep_ise3 = s_ep_range_for_bits[18][128u - get_header_bits(3, true, false) - (uint32_t)wbits3];
			if (ep_ise3 >= (int)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE)
			{
				cand3.m_endpoint_ise_range = (uint8_t)ep_ise3;
				for (uint32_t p = 0; p < 3u; p++)
				{
					cand3.m_color_endpoint_modes[p] = astc_helpers::CEM_LDR_RGB_DIRECT;
					const float v = (float)(p * 80u);
					float lo[4] = { v, v, v, 255.0f };
					float hi[4] = { v + 60.0f, v + 60.0f, v + 60.0f, 255.0f };
					if (!encode_cem_endpoints_or_reduced_seed(astc_helpers::CEM_LDR_RGB_DIRECT, lo, hi, (uint32_t)ep_ise3, cw16, false, cand3.m_endpoints + 6u * p))
						return false;
				}
				for (uint32_t i = 0; i < 12u; i++)
				{
					astc_helpers::get_weight(cand3, 0, i) = wtab2.m_val_to_ise[(i & 1u) ? 64u : 0u];
					astc_helpers::get_weight(cand3, 1, i) = wtab2.m_val_to_ise[(i & 2u) ? 64u : 0u];
				}
				astc_helpers::astc_block pk3;
				astc_helpers::log_astc_block up3;
				color_rgba px3[16];
				if (astc_helpers::pack_astc_block(pk3, cand3) &&
					astc_helpers::unpack_block(&pk3, up3, 4, 4) &&
					astc_helpers::decode_block(up3, px3, 4, 4, astc_helpers::cDecodeModeSRGB8))
				{
					px3[0].a = 254;
					encode_params ep3 = ep;
					ep3.m_max_partitions = 3;
					block_encode_result r3;
					if (!compress_block(ep3, px3, r3) || (!std::isfinite(r3.m_wsse)))
					{
						fprintf(stderr, "Review test 19: 3-subset alpha CEM8 DP encode failed!\n");
						return false;
					}
				}
			}

			// Opaque 2-subset DP with CEM 12-only lock must still evaluate 2-subset DP and beat non-MP-DP
			{
				pixels[0].a = 255;
				encode_params ep_c12 = ep;
				ep_c12.m_allowed_cem_mask = (1u << astc_helpers::CEM_LDR_RGBA_DIRECT);
				encode_params ep_c12_nodp = ep_c12;
				ep_c12_nodp.m_allow_multi_part_dual_plane = false;
				block_encode_result r_c12, r_c12_nodp;
				if (!compress_block(ep_c12, pixels, r_c12) ||
					!compress_block(ep_c12_nodp, pixels, r_c12_nodp) ||
					(!r_c12.m_log_block.m_dual_plane) ||
					(r_c12.m_log_block.m_num_partitions != 2u) ||
					(r_c12.m_wsse >= r_c12_nodp.m_wsse))
				{
					fprintf(stderr, "Review test 19: opaque CEM12-only 2-subset DP failed (wsse=%.2f vs nodp=%.2f P=%u dp=%d)!\n",
						r_c12.m_wsse, r_c12_nodp.m_wsse, r_c12.m_log_block.m_num_partitions, (int)r_c12.m_log_block.m_dual_plane);
					return false;
				}
			}
		}

		// 20. Exact rounded 2D infill projection (Banded Cholesky)
		{
			astc_helpers::log_astc_block c;
			c.clear();
			c.m_grid_width = c.m_grid_height = 3;
			c.m_num_partitions = 1;
			c.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_LUM_DIRECT;
			c.m_weight_ise_range = astc_helpers::BISE_8_LEVELS;
			c.m_endpoint_ise_range = astc_helpers::BISE_256_LEVELS;
			const auto& ep_t = astc_helpers::g_dequant_tables.get_endpoint_tab(c.m_endpoint_ise_range);
			const auto& w_t = astc_helpers::g_dequant_tables.get_weight_tab(c.m_weight_ise_range);
			c.m_endpoints[0] = ep_t.m_val_to_ise[0];
			c.m_endpoints[1] = ep_t.m_val_to_ise[64];
			static const uint8_t s_w33[9] = { 0, 0, 64, 64, 64, 0, 0, 64, 0 };
			for (uint32_t g = 0; g < 9u; g++)
				astc_helpers::get_weight(c, 0, g) = w_t.m_val_to_ise[s_w33[g]];
			astc_helpers::astc_block pk;
			astc_helpers::log_astc_block unp;
			color_rgba px[16];
			if (!astc_helpers::pack_astc_block(pk, c) ||
				!astc_helpers::unpack_block(&pk, unp, 4, 4) ||
				!astc_helpers::decode_block(unp, px, 4, 4, astc_helpers::cDecodeModeSRGB8))
				return false;

			{
				block_context& ctx = fresh_ctx();
				ctx.m_bw = ctx.m_bh = 4;
				ctx.m_num_pixels = 16;
				ctx.m_has_alpha = false;
				ctx.m_pBs = nullptr; // also tests null m_pBs fallback!
				ctx.m_cw_f[0] = ctx.m_cw_f[1] = ctx.m_cw_f[2] = 1.0f;
				ctx.m_cw_f[3] = 1.0f;
				for (uint32_t i = 0; i < 16u; i++)
					for (uint32_t ch = 0; ch < 3u; ch++)
						ctx.m_ch[ch][i] = (float)px[i].r;

				float ds[11][11] = {};
				compute_bilinear_downsample_wsse(ctx, ds);
				if (ds[1][1] > 1e-4f)
				{
					fprintf(stderr, "Review test 20: 4x4/3x3 exact rounded infill ds=%.6g (expected 0)!\n", ds[1][1]);
					return false;
				}
			}

			// Verify non-square rounded-infill exact projection (6x5 / 5x2 and 8x6 / 7x4) on random exact grid outputs
			const uint32_t ns_cases[2][4] = { { 6u, 5u, 5u, 2u }, { 8u, 6u, 7u, 4u } };
			for (uint32_t ci = 0; ci < 2u; ci++)
			{
				const uint32_t bw = ns_cases[ci][0], bh = ns_cases[ci][1], gw = ns_cases[ci][2], gh = ns_cases[ci][3];
				const auto& tbl = get_block_size_tables((uint32_t)astc_helpers::find_astc_block_size_index(bw, bh));
				const grid_geom_table& gg = *tbl.get_geom(gw, gh);
				block_context& nctx = fresh_ctx();
				nctx.m_bw = bw; nctx.m_bh = bh; nctx.m_num_pixels = bw * bh;
				nctx.m_has_alpha = false; nctx.m_pBs = &tbl;
				nctx.m_cw_f[0] = nctx.m_cw_f[1] = nctx.m_cw_f[2] = nctx.m_cw_f[3] = 1.0f;
				uint32_t rng = 0x51A7BEEFu + ci * 997u;
				for (uint32_t ch = 0; ch < 3u; ch++)
				{
					double gval[MAX_GRID_WEIGHTS];
					for (uint32_t g = 0; g < gw * gh; g++)
					{
						rng = rng * 1664525u + 1013904223u;
						gval[g] = (double)((rng >> 16) & 255u);
					}
					for (uint32_t ty = 0; ty < bh; ty++)
					{
						const uint32_t gy0 = s_up1d_g0[bh][gh][ty], gy1 = s_up1d_g1[bh][gh][ty];
						for (uint32_t tx = 0; tx < bw; tx++)
						{
							const uint32_t gx0 = s_up1d_g0[bw][gw][tx], gx1 = s_up1d_g1[bw][gw][tx];
							const double w00 = (double)gg.m_row_w01[ty][tx * 2u];
							const double w01 = (double)gg.m_row_w01[ty][tx * 2u + 1u];
							const double w10 = (double)gg.m_row_w23[ty][tx * 2u];
							const double w11 = (double)gg.m_row_w23[ty][tx * 2u + 1u];
							const double acc = w00 * gval[gx0 + gy0 * gw] + w01 * gval[gx1 + gy0 * gw]
								+ w10 * gval[gx0 + gy1 * gw] + w11 * gval[gx1 + gy1 * gw];
							nctx.m_ch[ch][ty * bw + tx] = (float)(acc * (1.0 / 16.0));
						}
					}
				}
				float nds[11][11] = {};
				compute_bilinear_downsample_wsse(nctx, nds);
				if (nds[gh - 2u][gw - 2u] > 1e-3f)
				{
					fprintf(stderr, "Review test 20: %ux%u/%ux%u exact rounded infill ds=%.6g (expected 0)!\n", bw, bh, gw, gh, nds[gh - 2u][gw - 2u]);
					return false;
				}
			}
		}

		// 21. RGB base+scale 1D profile+Brent solver
		{
			// Exact reviewer fixture: ch=[140, 161] at t=[0, 0.25] -> lo=140, hi=224, RGB SSE=0
			const float t2[2] = { 0.0f, 0.25f };
			const float cw1[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
			float ch[4][MAX_BLOCK_PIXELS_PAD] = {};
			for (uint32_t c = 0; c < 3u; c++) { ch[c][0] = 140.0f; ch[c][1] = 161.0f; }
			float lo[4], hi[4];
			solve_rgb_base_scale_ls(ch, t2, nullptr, false, 0u, 2u, nullptr, cw1, lo, hi);
			const double d0 = (double)lo[0] - 140.0;
			const double d1 = 0.75 * (double)lo[0] + 0.25 * (double)hi[0] - 161.0;
			const double rgb_sse = 3.0 * (d0 * d0 + d1 * d1);
			if ((rgb_sse > 1e-6) || (fabs(lo[0] - 140.0f) > 1e-3f) || (fabs(hi[0] - 224.0f) > 1e-3f))
			{
				fprintf(stderr, "Review test 21: base+scale exact fixture failed (lo=%.5f hi=%.5f sse=%.6g)!\n", lo[0], hi[0], rgb_sse);
				return false;
			}

			// Degenerate all-zero t (D_c(0) == 0) must remain finite
			const float t_zero[2] = { 0.0f, 0.0f };
			solve_rgb_base_scale_ls(ch, t_zero, nullptr, false, 0u, 2u, nullptr, cw1, lo, hi);
			for (uint32_t c = 0; c < 4u; c++)
				if ((!std::isfinite(lo[c])) || (!std::isfinite(hi[c])))
					return false;

			// Clustered-t SP & DP base+scale checked against dense 2048-point profile oracle
			uint32_t rng = 0x20261127u;
			for (uint32_t tc = 0; tc < 12u; tc++)
			{
				const bool dp = (tc >= 6u);
				const uint32_t ccs = tc % 3u;
				float t0a[8], t1a[8], chc[4][MAX_BLOCK_PIXELS_PAD] = {};
				for (uint32_t i = 0; i < 8u; i++)
				{
					rng = rng * 1664525u + 1013904223u;
					t0a[i] = (float)(rng & 15u) * (0.25f / 15.0f);
					rng = rng * 1664525u + 1013904223u;
					t1a[i] = 0.75f + (float)(rng & 15u) * (0.25f / 15.0f);
					for (uint32_t c = 0; c < 3u; c++)
					{
						rng = rng * 1664525u + 1013904223u;
						chc[c][i] = (float)((rng >> 16) & 255u);
					}
				}
				float glo[4], ghi[4];
				solve_rgb_base_scale_ls(chc, t0a, dp ? t1a : nullptr, dp, ccs, 8u, nullptr, cw1, glo, ghi);
				double got_sse = 0.0;
				for (uint32_t i = 0; i < 8u; i++)
				{
					for (uint32_t c = 0; c < 3u; c++)
					{
						const double t = (double)((dp && (c == ccs)) ? t1a[i] : t0a[i]);
						const double pred = (1.0 - t) * (double)glo[c] + t * (double)ghi[c];
						const double d = pred - (double)chc[c][i];
						got_sse += d * d;
					}
				}
				double oracle_sse = 1e300;
				for (uint32_t ai = 0; ai <= 2048u; ai++)
				{
					const double al = (double)ai * (255.0 / 256.0) / 2048.0;
					double sse_a = 0.0;
					for (uint32_t c = 0; c < 3u; c++)
					{
						double num = 0.0, den = 0.0;
						for (uint32_t i = 0; i < 8u; i++)
						{
							const double t = (double)((dp && (c == ccs)) ? t1a[i] : t0a[i]);
							const double f = (1.0 - t) * al + t;
							num += f * (double)chc[c][i];
							den += f * f;
						}
						const double bc = (num <= 0.0) ? 0.0 : ((num >= 255.0 * den) ? 255.0 : (num / den));
						for (uint32_t i = 0; i < 8u; i++)
						{
							const double t = (double)((dp && (c == ccs)) ? t1a[i] : t0a[i]);
							const double d = ((1.0 - t) * al + t) * bc - (double)chc[c][i];
							sse_a += d * d;
						}
					}
					if (sse_a < oracle_sse)
						oracle_sse = sse_a;
				}
				if (got_sse > oracle_sse + 1e-2)
				{
					fprintf(stderr, "Review test 21: base+scale tc=%u dp=%u got_sse=%.6f > oracle=%.6f!\n", tc, (uint32_t)dp, got_sse, oracle_sse);
					return false;
				}
			}
		}

		// 22. Effort 1->2 DP monotonicity & work-budget hang-guard early-exit + fallback verification
		{
			// 4x4 dual-plane ccs=3, CEM 12, w_ise=0, ep_ise=20 witness: e=2 must NOT regress vs e=1!
			astc_helpers::log_astc_block dp_blk;
			dp_blk.clear();
			dp_blk.m_grid_width = dp_blk.m_grid_height = 4;
			dp_blk.m_num_partitions = 1;
			dp_blk.m_dual_plane = true;
			dp_blk.m_color_component_selector = 3;
			dp_blk.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_RGBA_DIRECT;
			dp_blk.m_weight_ise_range = astc_helpers::BISE_2_LEVELS;
			dp_blk.m_endpoint_ise_range = astc_helpers::BISE_256_LEVELS;
			const auto& ept = astc_helpers::g_dequant_tables.get_endpoint_tab(dp_blk.m_endpoint_ise_range);
			const auto& wt = astc_helpers::g_dequant_tables.get_weight_tab(dp_blk.m_weight_ise_range);
			const uint8_t epv[8] = { 10, 240, 30, 210, 50, 190, 20, 235 };
			for (uint32_t i = 0; i < 8u; i++) dp_blk.m_endpoints[i] = ept.m_val_to_ise[epv[i]];
			for (uint32_t i = 0; i < 16u; i++)
			{
				astc_helpers::get_weight(dp_blk, 0, i) = wt.m_val_to_ise[(i & 1u) ? 64u : 0u];
				astc_helpers::get_weight(dp_blk, 1, i) = wt.m_val_to_ise[(i & 4u) ? 64u : 0u];
			}
			astc_helpers::astc_block pk;
			astc_helpers::log_astc_block up;
			color_rgba px[16];
			if (!astc_helpers::pack_astc_block(pk, dp_blk) ||
				!astc_helpers::unpack_block(&pk, up, 4, 4) ||
				!astc_helpers::decode_block(up, px, 4, 4, astc_helpers::cDecodeModeSRGB8))
				return false;
			encode_params e1, e2;
			e1.init(4, 4, 1);
			e2.init(4, 4, 2);
			block_encode_result r1, r2;
			if (!compress_block(e1, px, r1) || !compress_block(e2, px, r2) || (r2.m_wsse > r1.m_wsse))
			{
				fprintf(stderr, "Review test 22: e=2 (%.3f) regressed vs e=1 (%.3f) on 4x4 DP witness!\n", r2.m_wsse, r1.m_wsse);
				return false;
			}

			// Exercise work-budget early-exit paths (cap = 0 forces immediate verified fallback; 1, 5, 25 hit mid-loop exits)
			std::unique_ptr<block_scratch> test_scratch(new (std::nothrow) block_scratch());
			if (!test_scratch)
				return false;
			const uint32_t dims[3][2] = { { 4u, 4u }, { 8u, 8u }, { 12u, 12u } };
			const int32_t caps[4] = { 0, 1, 5, 25 };
			uint32_t rng = 0xCAFEBABEu;
			for (uint32_t di = 0; di < 3u; di++)
			{
				const uint32_t bw = dims[di][0], bh = dims[di][1], n = bw * bh;
				color_rgba rpx[MAX_BLOCK_PIXELS];
				for (uint32_t i = 0; i < n; i++)
				{
					rng = rng * 1664525u + 1013904223u; const uint8_t r = (uint8_t)(rng >> 16);
					rng = rng * 1664525u + 1013904223u; const uint8_t g = (uint8_t)(rng >> 16);
					rng = rng * 1664525u + 1013904223u; const uint8_t b = (uint8_t)(rng >> 16);
					rng = rng * 1664525u + 1013904223u; const uint8_t a = (uint8_t)(rng >> 16);
					rpx[i].set(r, g, b, a);
				}
				for (int32_t wcap : caps)
				{
					for (uint32_t ve = 0; ve < 2u; ve++)
					{
						encode_params ep;
						ep.init(bw, bh, (wcap >= 5) ? 10u : 5u);
						ep.m_allow_void_extent = (ve != 0u);
						block_encode_result res;
						if (!compress_block_with_scratch(ep, rpx, res, test_scratch.get(), wcap))
						{
							fprintf(stderr, "Review test 22: work_cap=%d ve=%u %ux%u failed!\n", wcap, ve, bw, bh);
							return false;
						}
						astc_helpers::log_astc_block unp_w;
						color_rgba dec_w[MAX_BLOCK_PIXELS];
						if ((!std::isfinite(res.m_wsse)) || (res.m_wsse < 0.0) ||
							!astc_helpers::unpack_block(&res.m_phys_block, unp_w, bw, bh) ||
							!astc_helpers::decode_block(unp_w, dec_w, bw, bh, ep.m_decode_mode))
						{
							fprintf(stderr, "Review test 22: invalid output at work_cap=%d ve=%u %ux%u!\n", wcap, ve, bw, bh);
							return false;
						}
					}
				}
			}
		}

		// 23. block_scratch::phase_union RAII lifetime reuse across Stage A, grayscale luma partitions, and general color partitions (ST == MT)
		{
			std::unique_ptr<block_scratch> reuse_scratch(new (std::nothrow) block_scratch());
			if (!reuse_scratch)
				return false;
			image mix_img(16, 16);
			for (uint32_t y = 0; y < 16u; y++)
			{
				for (uint32_t x = 0; x < 16u; x++)
				{
					const uint32_t bx = x / 4u, by = y / 4u;
					const uint32_t bi = by * 4u + bx;
					if ((bi % 3u) == 0u)
					{
						// Grayscale non-solid -> triggers Stage A + luma_opaque partition screening (effort >= 4)
						const uint8_t v = (uint8_t)(((x & 3u) * 40u + (y & 3u) * 35u + bi * 7u) & 255u);
						mix_img(x, y).set(v, v, v, 255);
					}
					else if ((bi % 3u) == 1u)
					{
						// Color multi-cluster -> triggers Stage A + general 2/3/4-part screening
						mix_img(x, y).set((uint8_t)((x * 53u + bi * 19u) & 255u),
							(uint8_t)((y * 71u + bi * 31u) & 255u),
							(uint8_t)(((x ^ y) * 97u + bi * 13u) & 255u), 255);
					}
					else
					{
						// RGBA multi-cluster -> triggers Stage A + alpha general 2/3/4-part screening
						mix_img(x, y).set((uint8_t)((x * 61u) & 255u), (uint8_t)((y * 83u) & 255u),
							(uint8_t)(((x + y) * 29u) & 255u), (uint8_t)(((x * 37u + y * 43u) & 255u)));
					}
				}
			}
			// Explicitly alternate phases on one single reused block_scratch
			encode_params ep;
			ep.init(4, 4, 6);
			for (uint32_t by = 0; by < 4u; by++)
			{
				for (uint32_t bx = 0; bx < 4u; bx++)
				{
					color_rgba blk[16];
					for (uint32_t py = 0; py < 4u; py++)
						for (uint32_t px = 0; px < 4u; px++)
							blk[py * 4u + px] = mix_img(bx * 4u + px, by * 4u + py);
					block_encode_result res;
					if (!compress_block_with_scratch(ep, blk, res, reuse_scratch.get()))
					{
						fprintf(stderr, "Review test 23: reused block_scratch failed at (%u,%u)!\n", bx, by);
						return false;
					}
				}
			}
			// Verify serial == parallel compress_image determinism with worker scratch reuse
			basisu::vector<astc_helpers::astc_block> phys_st, phys_mt;
			double wsse_st = 0.0, wsse_mt = 0.0;
			job_pool jp(4);
			if (!compress_image(ep, mix_img, phys_st, nullptr, nullptr, &wsse_st) ||
				!compress_image(ep, mix_img, phys_mt, nullptr, &jp, &wsse_mt) ||
				(phys_st.size() != phys_mt.size()) ||
				(memcmp(phys_st.data(), phys_mt.data(), phys_st.size() * sizeof(astc_helpers::astc_block)) != 0))
			{
				fprintf(stderr, "Review test 23: ST != MT determinism with reused phase_union scratch!\n");
				return false;
			}
		}

		// Test 29: XUASTC trial-mode (tm) mapping verification across all 14 block sizes:
		// (a) Partition seed table parity vs basist::astc_ldr_t::g_unique_index_to_astc_part_seed (2- & 3-subset)
		// (b) Exhaustive XUASTC mode table mapping check (every packable XUASTC grid/CEM/subset/DP/CCS combo -> tm >= 0)
		// (c) Negative tests (non-XUASTC CEMs, 4-subset, 2-subset DP, mixed CEM, suboptimal CEM, illegal DP CCS, non-canonical seed)
		// (d) End-to-end XUASTC-only encoding across all 14 block sizes (solid, gradient, RGBA, CEM locks, !allow_void_extent)
#if BASISD_SUPPORT_XUASTC
		{
			// (a) & (b): All 14 block sizes partition parity + exhaustive mode mapping
			const uint32_t xuastc_cems[8] = {
				astc_helpers::CEM_LDR_LUM_DIRECT,
				astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT,
				astc_helpers::CEM_LDR_RGB_BASE_SCALE,
				astc_helpers::CEM_LDR_RGB_DIRECT,
				astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET,
				astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A,
				astc_helpers::CEM_LDR_RGBA_DIRECT,
				astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET
			};

			for (uint32_t bs_idx = 0; bs_idx < NUM_ASTC_BLOCK_SIZES; bs_idx++)
			{
				const block_size_tables& tbl = get_block_size_tables(bs_idx);
				const uint32_t bw = tbl.m_bw, bh = tbl.m_bh;

				// (a) Exact 2- and 3-subset canonical unique partition seed parity (and strict ascending sort) with transcoder XUASTC tables
				for (uint32_t np = 2u; np <= 3u; np++)
				{
					const uint32_t n_trans = basist::astc_ldr_t::get_total_unique_patterns(bs_idx, np);
					const auto& g_parts = tbl.m_parts[np - 2u];
					if (g_parts.size() != n_trans)
					{
						fprintf(stderr, "Test 29a: unique partition count mismatch on %ux%u P=%u (astcg=%zu vs basist=%u)!\n",
							bw, bh, np, g_parts.size(), n_trans);
						return false;
					}
					int prev_seed = -1;
					for (uint32_t ui = 0; ui < n_trans; ui++)
					{
						const uint16_t t_seed = basist::astc_ldr_t::unique_pat_index_to_part_seed(bs_idx, np, ui);
						if (((int)t_seed <= prev_seed) || (g_parts[ui].m_seed != t_seed))
						{
							fprintf(stderr, "Test 29a: unique partition seed mismatch/unsorted on %ux%u P=%u ui=%u (astcg=%u vs basist=%u prev=%d)!\n",
								bw, bh, np, ui, g_parts[ui].m_seed, t_seed, prev_seed);
							return false;
						}
						prev_seed = (int)t_seed;
					}
				}

				// (b) Exact 1:1 bijection check: every packable XUASTC (grid, wise, eise, CEM, subsets, DP/CCS) mode maps to tm >= 0
				// and the count of non-alias modes equals basist::astc_ldr_t::g_encoder_trial_modes[bs_idx].size().
				uint32_t verified_non_alias_modes = 0u;
				for (uint32_t dp = 0u; dp < 2u; dp++)
				{
					const auto& modes = dp ? tbl.m_dp_modes : tbl.m_sp_modes;
					const uint32_t max_p = dp ? 1u : 3u;
					for (uint32_t mi = 0; mi < modes.size(); mi++)
					{
						const grid_mode_entry& gm = modes[mi];
						for (uint32_t np = 1u; np <= max_p; np++)
						{
							const uint16_t part_seed = (np == 1u) ? 0u : tbl.m_parts[np - 2u][0].m_seed;
							for (uint32_t ci = 0; ci < 8u; ci++)
							{
								const uint32_t cem = xuastc_cems[ci];
								uint32_t ccs_begin = 0u, ccs_end = 1u;
								if (dp)
								{
									if (cem == astc_helpers::CEM_LDR_LUM_DIRECT)
										continue; // CEM 0 has no dual-plane in XUASTC
									else if (cem == astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT)
									{
										ccs_begin = 3u; ccs_end = 4u;
									}
									else if ((cem == astc_helpers::CEM_LDR_RGB_BASE_SCALE) ||
										(cem == astc_helpers::CEM_LDR_RGB_DIRECT) ||
										(cem == astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET))
									{
										ccs_begin = 0u; ccs_end = 3u;
									}
									else
									{
										ccs_begin = 0u; ccs_end = 4u;
									}
								}

								const uint32_t num_ep_vals = np * astc_helpers::get_num_cem_values(cem);
								if (num_ep_vals > MAX_ENDPOINT_VALS)
									continue;
								const uint32_t header_bits = get_header_bits(np, dp != 0u, false);
								const uint32_t avail_bits = (header_bits + gm.m_weight_bits <= 128u) ? (128u - header_bits - gm.m_weight_bits) : 0u;
								int best_eise = -1;
								for (int er = (int)astc_helpers::LAST_VALID_ENDPOINT_ISE_RANGE; er >= (int)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE; er--)
								{
									const int ep_bits = astc_helpers::get_ise_sequence_bits((int)num_ep_vals, er);
									if ((ep_bits >= 0) && ((uint32_t)ep_bits <= avail_bits))
									{
										best_eise = er;
										break;
									}
								}
								if (best_eise < 0)
									continue;

								const bool is_alias_cem = (cem == astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET) || (cem == astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET);
								for (uint32_t ccs = ccs_begin; ccs < ccs_end; ccs++)
								{
									astc_helpers::log_astc_block lb;
									lb.clear();
									lb.m_grid_width = gm.m_gw;
									lb.m_grid_height = gm.m_gh;
									lb.m_num_partitions = (uint8_t)np;
									lb.m_partition_id = part_seed;
									lb.m_dual_plane = (dp != 0u);
									lb.m_color_component_selector = (uint8_t)(dp ? ccs : 0u);
									lb.m_weight_ise_range = gm.m_w_ise;
									lb.m_endpoint_ise_range = (uint8_t)best_eise;
									for (uint32_t p = 0; p < np; p++)
										lb.m_color_endpoint_modes[p] = (uint8_t)cem;

									astc_helpers::astc_block pk;
									if (!astc_helpers::pack_astc_block(pk, lb, nullptr, nullptr, astc_helpers::cValidateSkipFinalEndpointWeightPacking))
									{
										fprintf(stderr, "Test 29b: expected packable XUASTC mode rejected by pack_astc_block on %ux%u (grid=%ux%u wise=%u eise=%d cem=%u P=%u dp=%u ccs=%u)!\n",
											bw, bh, gm.m_gw, gm.m_gh, gm.m_w_ise, best_eise, cem, np, dp, ccs);
										return false;
									}

									const int tm_idx = find_xuastc_trial_mode_index(bw, bh, lb);
									if (tm_idx < 0)
									{
										fprintf(stderr, "Test 29b: packable XUASTC mode failed TM lookup on %ux%u (grid=%ux%u wise=%u eise=%d cem=%u P=%u dp=%u ccs=%u) -> %d!\n",
											bw, bh, gm.m_gw, gm.m_gh, gm.m_w_ise, best_eise, cem, np, dp, ccs, tm_idx);
										return false;
									}
									if (!is_alias_cem)
										verified_non_alias_modes++;
								}
							}
						}
					}
				}
				const uint32_t expected_tm_count = basist::astc_ldr_t::g_encoder_trial_modes[bs_idx].size_u32();
				if (verified_non_alias_modes != expected_tm_count)
				{
					fprintf(stderr, "Test 29b: XUASTC mode bijection count mismatch on %ux%u (verified=%u vs g_encoder_trial_modes=%u)!\n",
						bw, bh, verified_non_alias_modes, expected_tm_count);
					return false;
				}
			}

			// (c) Positive controls and negative tests for find_xuastc_trial_mode_index()
			{
				astc_helpers::log_astc_block solid_lb;
				astc_helpers::set_ldr_solid_block(solid_lb, 12, 34, 56, 255);
				if (find_xuastc_trial_mode_index(4, 4, solid_lb) != -1)
				{
					fprintf(stderr, "Test 29c: solid void-extent did not map to -1!\n");
					return false;
				}
				if (find_xuastc_trial_mode_index(7, 7, solid_lb) != -2)
				{
					fprintf(stderr, "Test 29c: invalid block size 7x7 did not return -2!\n");
					return false;
				}
				{
					astc_helpers::log_astc_block dual_solid = solid_lb;
					dual_solid.m_solid_color_flag_hdr = true;
					if (find_xuastc_trial_mode_index(4, 4, dual_solid) != -2)
					{
						fprintf(stderr, "Test 29c: LDR+HDR solid flags both set not rejected!\n");
						return false;
					}
					dual_solid.m_solid_color_flag_ldr = false;
					if (find_xuastc_trial_mode_index(4, 4, dual_solid) != -2)
					{
						fprintf(stderr, "Test 29c: HDR solid flag not rejected!\n");
						return false;
					}
				}
				solid_lb.m_error_flag = true;
				if (find_xuastc_trial_mode_index(4, 4, solid_lb) != -2)
				{
					fprintf(stderr, "Test 29c: error-flagged block did not return -2!\n");
					return false;
				}

				// Start from a known-good 4x4 1-subset CEM 8 block
				astc_helpers::log_astc_block good;
				good.clear();
				good.m_grid_width = 4;
				good.m_grid_height = 4;
				good.m_num_partitions = 1;
				good.m_partition_id = 0;
				good.m_weight_ise_range = 3; // 0..4
				good.m_endpoint_ise_range = 20; // 0..255
				good.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_RGB_DIRECT;
				const int good_tm = find_xuastc_trial_mode_index(4, 4, good);
				if (good_tm < 0)
				{
					fprintf(stderr, "Test 29c: baseline valid 4x4 CEM 8 block failed TM lookup!\n");
					return false;
				}
				// Base+offset CEM 9 -> CEM 8 and CEM 13 -> CEM 12 alias parity
				astc_helpers::log_astc_block b = good;
				b.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET;
				if (find_xuastc_trial_mode_index(4, 4, b) != good_tm)
				{
					fprintf(stderr, "Test 29c: CEM 9 did not map to same TM as CEM 8!\n");
					return false;
				}
				{
					astc_helpers::log_astc_block c12 = good;
					c12.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_RGBA_DIRECT;
					c12.m_weight_ise_range = 2; // 0..3 -> 32 wbits, 8 eps @ range 20 = 64 bits (17+32+64=113 <= 128)
					c12.m_endpoint_ise_range = 20;
					const int tm12 = find_xuastc_trial_mode_index(4, 4, c12);
					astc_helpers::log_astc_block c13 = c12;
					c13.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET;
					if ((tm12 < 0) || (find_xuastc_trial_mode_index(4, 4, c13) != tm12))
					{
						fprintf(stderr, "Test 29c: CEM 13 did not map to same TM as CEM 12 (tm12=%d)!\n", tm12);
						return false;
					}
				}
				// Non-zero partition_id on 1-subset and non-zero ccs on single-plane must fail
				b = good; b.m_partition_id = 1;
				if (find_xuastc_trial_mode_index(4, 4, b) != -2)
				{
					fprintf(stderr, "Test 29c: 1-subset non-zero partition_id not rejected!\n");
					return false;
				}
				b = good; b.m_color_component_selector = 1;
				if (find_xuastc_trial_mode_index(4, 4, b) != -2)
				{
					fprintf(stderr, "Test 29c: single-plane non-zero CCS not rejected!\n");
					return false;
				}
				// Suboptimal CEM encoding must fail
				b = good; b.m_uses_suboptimal_cem_encoding = true;
				if (find_xuastc_trial_mode_index(4, 4, b) != -2)
				{
					fprintf(stderr, "Test 29c: suboptimal CEM encoding not rejected!\n");
					return false;
				}
				// Non-XUASTC CEM 1 and CEM 5 must fail
				b = good; b.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS;
				if (find_xuastc_trial_mode_index(4, 4, b) != -2)
				{
					fprintf(stderr, "Test 29c: CEM 1 not rejected!\n");
					return false;
				}
				b = good; b.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS;
				if (find_xuastc_trial_mode_index(4, 4, b) != -2)
				{
					fprintf(stderr, "Test 29c: CEM 5 not rejected!\n");
					return false;
				}
				// Dual-plane CCS positive controls & negative checks on 4x4 with 3x3 DP grid (w_ise=3, e_ise=20)
				b = good; b.m_grid_width = 3; b.m_grid_height = 3; b.m_dual_plane = true;
				b.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT; b.m_color_component_selector = 3;
				if (find_xuastc_trial_mode_index(4, 4, b) < 0)
				{
					fprintf(stderr, "Test 29c: positive control CEM 4 DP CCS=3 failed!\n");
					return false;
				}
				b.m_color_component_selector = 0;
				if (find_xuastc_trial_mode_index(4, 4, b) != -2)
				{
					fprintf(stderr, "Test 29c: CEM 4 dual-plane CCS=0 not rejected!\n");
					return false;
				}
				b.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_LUM_DIRECT; b.m_color_component_selector = 0;
				if (find_xuastc_trial_mode_index(4, 4, b) != -2)
				{
					fprintf(stderr, "Test 29c: CEM 0 dual-plane not rejected!\n");
					return false;
				}
				b.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_RGB_DIRECT; b.m_color_component_selector = 0;
				if (find_xuastc_trial_mode_index(4, 4, b) < 0)
				{
					fprintf(stderr, "Test 29c: positive control CEM 8 DP CCS=0 failed!\n");
					return false;
				}
				b.m_color_component_selector = 3;
				if (find_xuastc_trial_mode_index(4, 4, b) != -2)
				{
					fprintf(stderr, "Test 29c: CEM 8 dual-plane CCS=3 not rejected!\n");
					return false;
				}
				// 4-subset, 2-subset DP, mixed CEM
				b = good; b.m_num_partitions = 4; b.m_partition_id = 0;
				for (uint32_t p = 0; p < 4; p++) b.m_color_endpoint_modes[p] = astc_helpers::CEM_LDR_RGB_DIRECT;
				if (find_xuastc_trial_mode_index(4, 4, b) != -2)
				{
					fprintf(stderr, "Test 29c: 4-subset block not rejected!\n");
					return false;
				}
				b = good; b.m_num_partitions = 2; b.m_partition_id = 1; b.m_dual_plane = true; b.m_color_component_selector = 0;
				b.m_color_endpoint_modes[1] = astc_helpers::CEM_LDR_RGB_DIRECT;
				if (find_xuastc_trial_mode_index(4, 4, b) != -2)
				{
					fprintf(stderr, "Test 29c: 2-subset dual-plane not rejected!\n");
					return false;
				}
				b = good; b.m_num_partitions = 2; b.m_partition_id = 1; b.m_color_endpoint_modes[1] = astc_helpers::CEM_LDR_LUM_DIRECT;
				if (find_xuastc_trial_mode_index(4, 4, b) != -2)
				{
					fprintf(stderr, "Test 29c: mixed-CEM 2-subset not rejected!\n");
					return false;
				}
				// Non-canonical 2-subset seed (with positive control on exact packable config: 4x4 p2 CEM 8 w_ise=2 e_ise=12)
				b = good; b.m_num_partitions = 2; b.m_partition_id = 1; b.m_color_endpoint_modes[1] = astc_helpers::CEM_LDR_RGB_DIRECT;
				b.m_weight_ise_range = 2; b.m_endpoint_ise_range = 12;
				if (find_xuastc_trial_mode_index(4, 4, b) < 0)
				{
					fprintf(stderr, "Test 29c: positive control 4x4 p2 canonical seed 1 failed!\n");
					return false;
				}
				b.m_partition_id = 0; // degenerate / non-canonical on 4x4 p2
				if (find_xuastc_trial_mode_index(4, 4, b) != -2)
				{
					fprintf(stderr, "Test 29c: non-canonical 4x4 p2 seed 0 not rejected!\n");
					return false;
				}
				b.m_partition_id = 6; // duplicate / non-canonical on 4x4 p2 (g_unique_to_seed_4x4_p2 skips 6)
				if (find_xuastc_trial_mode_index(4, 4, b) != -2)
				{
					fprintf(stderr, "Test 29c: non-canonical 4x4 p2 duplicate seed 6 not rejected!\n");
					return false;
				}
				// Non-canonical 3-subset seed (with positive control: 4x4 p3 CEM 8 w_ise=1 [26 wbits] e_ise=8 [72 ebits]; canonical seed 0 vs non-canonical seed 1)
				b = good; b.m_num_partitions = 3; b.m_partition_id = 0;
				b.m_color_endpoint_modes[1] = astc_helpers::CEM_LDR_RGB_DIRECT;
				b.m_color_endpoint_modes[2] = astc_helpers::CEM_LDR_RGB_DIRECT;
				b.m_weight_ise_range = 1; b.m_endpoint_ise_range = 8;
				if (find_xuastc_trial_mode_index(4, 4, b) < 0)
				{
					fprintf(stderr, "Test 29c: positive control 4x4 p3 canonical seed 0 failed!\n");
					return false;
				}
				b.m_partition_id = 1; // non-canonical on 4x4 p3 (g_unique_to_seed_4x4_p3 starts 0, 3, 8...)
				if (find_xuastc_trial_mode_index(4, 4, b) != -2)
				{
					fprintf(stderr, "Test 29c: non-canonical 4x4 p3 seed 1 not rejected!\n");
					return false;
				}
				// Active endpoint and weight symbol range checks (and unused tail tolerance)
				{
					// Single-plane weight boundary (4x4, w_ise=3 -> 5 levels [0..4], 16 active weights)
					astc_helpers::log_astc_block s = good;
					s.m_weights[15] = 4;
					s.m_weights[16] = 255; // unused tail slot must not trigger false rejection
					if (find_xuastc_trial_mode_index(4, 4, s) != good_tm)
					{
						fprintf(stderr, "Test 29c: valid max active weight + unused tail weight rejected!\n");
						return false;
					}
					s.m_weights[15] = 5; // out-of-range active weight
					if (find_xuastc_trial_mode_index(4, 4, s) != -2)
					{
						fprintf(stderr, "Test 29c: out-of-range active weight symbol not rejected!\n");
						return false;
					}

					// Dual-plane plane-1 weight boundary (3x3 DP, w_ise=3 -> 5 levels [0..4], 18 active weights)
					s = good;
					s.m_grid_width = 3; s.m_grid_height = 3; s.m_dual_plane = true; s.m_color_component_selector = 0;
					s.m_weights[17] = 4;
					s.m_weights[18] = 255; // unused tail
					if (find_xuastc_trial_mode_index(4, 4, s) < 0)
					{
						fprintf(stderr, "Test 29c: valid dual-plane max plane-1 weight + unused tail rejected!\n");
						return false;
					}
					s.m_weights[17] = 5; // out-of-range plane-1 weight
					if (find_xuastc_trial_mode_index(4, 4, s) != -2)
					{
						fprintf(stderr, "Test 29c: out-of-range dual-plane plane-1 weight not rejected!\n");
						return false;
					}

					// Multi-subset active endpoint boundary (4x4 p2 CEM 8, 12 active endpoints [0..11], e_ise=12 -> BISE_40_LEVELS [0..39])
					s = good;
					s.m_num_partitions = 2; s.m_partition_id = 1;
					s.m_color_endpoint_modes[1] = astc_helpers::CEM_LDR_RGB_DIRECT;
					s.m_weight_ise_range = 2; s.m_endpoint_ise_range = 12;
					const uint32_t ep_levels = astc_helpers::get_ise_levels(s.m_endpoint_ise_range);
					s.m_endpoints[11] = (uint8_t)(ep_levels - 1u);
					s.m_endpoints[12] = 255; // unused tail
					if (find_xuastc_trial_mode_index(4, 4, s) < 0)
					{
						fprintf(stderr, "Test 29c: valid max active endpoint + unused tail endpoint rejected!\n");
						return false;
					}
					s.m_endpoints[11] = (uint8_t)ep_levels; // out-of-range active endpoint in subset 1
					if (find_xuastc_trial_mode_index(4, 4, s) != -2)
					{
						fprintf(stderr, "Test 29c: out-of-range active endpoint symbol not rejected!\n");
						return false;
					}
				}

				// Recovery gate check: poisoned TM-unmappable best_log (illegal CEM 8 DP CCS=3) must be rejected and recovered via fallback!
				{
					encode_params ep;
					ep.init(4, 4, 0);
					ep.m_xuastc_ldr_subset_only = true;
					ep.m_allow_void_extent = false;
					color_rgba rpx[16];
					for (uint32_t i = 0; i < 16u; i++)
						rpx[i].set((uint8_t)(i * 15u), (uint8_t)(255u - i * 12u), (uint8_t)(40u + i * 9u), 255u);
					block_context& rctx = fresh_ctx();
					rctx.reset_for_block();
					rctx.m_pParams = &ep;
					rctx.m_pBs = &get_block_size_tables(0);
					rctx.m_bw = 4; rctx.m_bh = 4; rctx.m_num_pixels = 16;
					rctx.m_is_srgb = true;
					rctx.m_pSrc_pixels = rpx;
					rctx.m_allowed_cem_mask = ep.get_effective_cem_mask();
					for (uint32_t c = 0; c < 4u; c++) { rctx.m_cw[c] = 1u; rctx.m_cw_f[c] = 1.0f; rctx.m_cw_sqrt[c] = 1.0f; }
					rctx.m_cw_sum_rgb = 3.0f; rctx.m_cw_sum_rgba = 4.0f;
					rctx.m_has_best = true;
					rctx.m_best_wsse = 0.0;
					rctx.m_best_log = good;
					rctx.m_best_log.m_grid_width = 3; rctx.m_best_log.m_grid_height = 3;
					rctx.m_best_log.m_dual_plane = true; rctx.m_best_log.m_color_component_selector = 3; // packable ASTC, but illegal XUASTC TM!
					block_encode_result rres;
					if (!finalize_and_pack_block_result(rctx, rres) ||
						(rres.m_xuastc_tm_index < 0) ||
						(find_xuastc_trial_mode_index(4, 4, rres.m_log_block) != rres.m_xuastc_tm_index))
					{
						fprintf(stderr, "Test 29c: finalize_and_pack_block_result failed to recover from TM-unmappable best_log (tm=%d)!\n", rres.m_xuastc_tm_index);
						return false;
					}
				}
			}

			// (d) End-to-end XUASTC-only block encodes across all 14 block sizes (solid, gradient+alpha, all 8 XUASTC CEM locks, !allow_void_extent)
			for (uint32_t bs_idx = 0; bs_idx < NUM_ASTC_BLOCK_SIZES; bs_idx++)
			{
				const block_size_tables& tbl = get_block_size_tables(bs_idx);
				const uint32_t bw = tbl.m_bw, bh = tbl.m_bh, npix = tbl.m_num_pixels;

				// Solid block with allow_void_extent=true (-> tm == -1) and false (-> tm >= 0)
				color_rgba solid_px[MAX_BLOCK_PIXELS];
				color_rgba grad_px[MAX_BLOCK_PIXELS];
				for (uint32_t i = 0; i < npix; i++)
				{
					solid_px[i].set(91, 142, 203, 180);
					const uint32_t x = i % bw, y = i / bw;
					grad_px[i].set((uint8_t)((x * 230u) / maximum(1u, bw - 1u)),
						(uint8_t)((y * 220u) / maximum(1u, bh - 1u)),
						(uint8_t)(((x + y) * 190u) / maximum(1u, bw + bh - 2u)),
						(uint8_t)(40u + ((x ^ y) * 200u) / maximum(1u, maximum(bw, bh))));
				}

				for (int allow_ve = 0; allow_ve < 2; allow_ve++)
				{
					encode_params ep;
					ep.init(bw, bh, 5);
					ep.m_xuastc_ldr_subset_only = true;
					ep.m_allow_void_extent = (allow_ve != 0);
					block_encode_result r_s, r_g;
					if (!compress_block(ep, solid_px, r_s) || !compress_block(ep, grad_px, r_g))
					{
						fprintf(stderr, "Test 29d: XUASTC compress_block failed on %ux%u allow_ve=%d!\n", bw, bh, allow_ve);
						return false;
					}
					const int tm_s = find_xuastc_trial_mode_index(bw, bh, r_s.m_log_block);
					const int tm_g = find_xuastc_trial_mode_index(bw, bh, r_g.m_log_block);
					if ((allow_ve && (tm_s != -1)) || (!allow_ve && (tm_s < 0)) || (tm_g < -1) ||
						(r_s.m_xuastc_tm_index != tm_s) || (r_g.m_xuastc_tm_index != tm_g))
					{
						fprintf(stderr, "Test 29d: unexpected TM index on %ux%u allow_ve=%d (tm_s=%d/%d tm_g=%d/%d)!\n",
							bw, bh, allow_ve, r_s.m_xuastc_tm_index, tm_s, r_g.m_xuastc_tm_index, tm_g);
						return false;
					}
				}

				// Non-XUASTC mode must return m_xuastc_tm_index == -2
				{
					encode_params ep_full;
					ep_full.init(bw, bh, 2);
					ep_full.m_xuastc_ldr_subset_only = false;
					block_encode_result r_full;
					if (!compress_block(ep_full, grad_px, r_full) || (r_full.m_xuastc_tm_index != -2))
					{
						fprintf(stderr, "Test 29d: non-XUASTC compress_block returned tm=%d (expected -2)!\n", r_full.m_xuastc_tm_index);
						return false;
					}
				}
			}

			// All 8 individual XUASTC CEM locks on 6x6 with !allow_void_extent
			for (uint32_t ci = 0; ci < 8u; ci++)
			{
				color_rgba px[36];
				for (uint32_t i = 0; i < 36u; i++)
					px[i].set((uint8_t)(i * 7u), (uint8_t)(255u - i * 6u), (uint8_t)((i * 19u) & 255u), (uint8_t)(30u + i * 5u));
				encode_params ep;
				ep.init(6, 6, 5);
				ep.m_xuastc_ldr_subset_only = true;
				ep.m_allow_void_extent = false;
				ep.m_allowed_cem_mask = (1u << xuastc_cems[ci]);
				block_encode_result r;
				if (!compress_block(ep, px, r))
				{
					fprintf(stderr, "Test 29d: XUASTC CEM %u lock failed on 6x6!\n", xuastc_cems[ci]);
					return false;
				}
				const int tm_i = find_xuastc_trial_mode_index(6, 6, r.m_log_block);
				if ((tm_i < 0) || (r.m_xuastc_tm_index != tm_i))
				{
					fprintf(stderr, "Test 29d: XUASTC CEM %u lock returned tm=%d (expected %d)!\n", xuastc_cems[ci], r.m_xuastc_tm_index, tm_i);
					return false;
				}
			}

			// (e) Texture-level compress_image(..., &tm_indices): XUASTC (solid + gradient blocks), non-XUASTC (-2), and strong failure safety
			{
				image timg(20, 14); // non-multiple of 6x6 -> exercises border replication + solid + non-solid blocks
				for (uint32_t y = 0; y < 14u; y++)
				{
					for (uint32_t x = 0; x < 20u; x++)
					{
						if ((x < 6u) && (y < 6u))
							timg(x, y).set(100, 150, 200, 255); // solid block -> tm == -1
						else
							timg(x, y).set((uint8_t)(x * 12u), (uint8_t)(y * 17u), (uint8_t)((x + y) * 7u), (uint8_t)(80u + x * 8u));
					}
				}
				encode_params ep;
				ep.init(6, 6, 5);
				ep.m_xuastc_ldr_subset_only = true;
				basisu::vector<astc_helpers::astc_block> phys_st, phys_mt;
				basisu::vector<astc_helpers::log_astc_block> logs_st;
				basisu::vector<int> tms_st, tms_mt;
				job_pool jp(2);
				if (!compress_image(ep, timg, phys_st, &logs_st, nullptr, nullptr, nullptr, &tms_st) ||
					!compress_image(ep, timg, phys_mt, nullptr, &jp, nullptr, nullptr, &tms_mt))
				{
					fprintf(stderr, "Test 29e: compress_image with pOut_xuastc_tm_indices failed!\n");
					return false;
				}
				if ((tms_st.size() != phys_st.size()) || (tms_mt != tms_st) || (tms_st[0] != -1))
				{
					fprintf(stderr, "Test 29e: compress_image TM vector mismatch or block 0 not -1 (got %d)!\n", tms_st.empty() ? -99 : tms_st[0]);
					return false;
				}
				bool saw_non_solid = false;
				for (size_t bi = 0; bi < logs_st.size(); bi++)
				{
					const int exp_tm = find_xuastc_trial_mode_index(6, 6, logs_st[bi]);
					if ((tms_st[bi] < -1) || (tms_st[bi] != exp_tm))
					{
						fprintf(stderr, "Test 29e: block %zu tm=%d != expected %d!\n", bi, tms_st[bi], exp_tm);
						return false;
					}
					if (tms_st[bi] >= 0)
						saw_non_solid = true;
				}
				if (!saw_non_solid)
				{
					fprintf(stderr, "Test 29e: expected at least one non-solid XUASTC block!\n");
					return false;
				}

				// Non-XUASTC compress_image must fill pOut_xuastc_tm_indices with -2
				ep.m_xuastc_ldr_subset_only = false;
				basisu::vector<int> tms_full;
				if (!compress_image(ep, timg, phys_st, nullptr, nullptr, nullptr, nullptr, &tms_full) ||
					(tms_full.size() != phys_st.size()))
				{
					fprintf(stderr, "Test 29e: non-XUASTC compress_image failed!\n");
					return false;
				}
				for (int v : tms_full)
				{
					if (v != -2)
					{
						fprintf(stderr, "Test 29e: non-XUASTC compress_image returned tm=%d (expected -2)!\n", v);
						return false;
					}
				}

				// Strong failure safety: invalid params must preserve caller's pOut_xuastc_tm_indices
				basisu::vector<int> sentinel_tms;
				sentinel_tms.push_back(4242);
				encode_params bad_ep = ep;
				bad_ep.m_block_width = 7;
				if (compress_image(bad_ep, timg, phys_st, nullptr, nullptr, nullptr, nullptr, &sentinel_tms) ||
					(sentinel_tms.size() != 1u) || (sentinel_tms[0] != 4242))
				{
					fprintf(stderr, "Test 29e: failure safety violated for pOut_xuastc_tm_indices!\n");
					return false;
				}
			}
		}
#endif

		// 30. Centile pruning tables & toggle (bounds/monotonicity across 14x4 profiles, skewed cw parity, e=0..9)
		{
			const uint32_t mpool_sz = (uint32_t)(sizeof(s_centile_mode_pool) / sizeof(s_centile_mode_pool[0]));
			for (uint32_t bs_i = 0; bs_i < NUM_ASTC_BLOCK_SIZES; bs_i++)
			{
				const block_size_tables& tbl = get_block_size_tables(bs_i);
				for (uint32_t prof = 0; prof < 4u; prof++)
				{
					const centile_profile_desc& cd = s_centile_profiles[bs_i][prof];
					for (uint32_t p_idx = 0; p_idx < 4u; p_idx++)
					{
						uint32_t prev = 0;
						for (uint32_t e = 0; e < 8u; e++)
						{
							const uint32_t c = cd.m_mode_tier_cnt[p_idx][e];
							if ((c < prev) || ((c > 0u) && ((cd.m_mode_ofs[p_idx] + c) > mpool_sz)))
							{
								fprintf(stderr, "Test 30: invalid mode tier bs=%u prof=%u p=%u e=%u (c=%u prev=%u)!\n", bs_i, prof, p_idx, e, c, prev);
								return false;
							}
							prev = c;
						}
					}
					// Early-out MSE thresholds must be non-increasing across e=0..7 (P2, including synthesized e=0 floor), e=3..7 (P3), e=5..7 (P4)
					const double eo_p2_e0 = (cd.m_eo_p2_mse[0] == 0.0f) ? ((double)cd.m_eo_p2_mse[1] * 1.5) : (double)cd.m_eo_p2_mse[0];
					const double eff_p2_e0 = maximum((double)g_effort_configs[0].m_subset_skip_mse_thresh, eo_p2_e0);
					const double eff_p2_e1 = maximum((double)g_effort_configs[1].m_subset_skip_mse_thresh, (double)cd.m_eo_p2_mse[1]);
					if (eff_p2_e1 > eff_p2_e0 + 1e-4) return false;
					for (uint32_t e = 2; e < 8u; e++)
						if (cd.m_eo_p2_mse[e] > cd.m_eo_p2_mse[e - 1] + 1e-4f) return false;
					for (uint32_t e = 4; e < 8u; e++)
						if (cd.m_eo_p3_mse[e] > cd.m_eo_p3_mse[e - 1] + 1e-4f) return false;
					for (uint32_t e = 6; e < 8u; e++)
						if (cd.m_eo_p4_mse[e] > cd.m_eo_p4_mse[e - 1] + 1e-4f) return false;
					// Synthesized P2 tier-0 active grid mask must be non-empty and monotone into tier 1
					uint32_t p2_mask0_or = 0u;
					for (uint32_t y = 0; y < 11u; y++)
					{
						const uint16_t m0 = tbl.m_active_grid_mask[prof][1][0][y];
						const uint16_t m1 = tbl.m_active_grid_mask[prof][1][1][y];
						if ((m0 & ~m1) != 0u) return false;
						p2_mask0_or |= m0;
					}
					if (p2_mask0_or == 0u) return false;
				}
			}

			color_rgba cblk[MAX_BLOCK_PIXELS];
			uint32_t rng = 0xC3A71E50u;
			for (uint32_t i = 0; i < MAX_BLOCK_PIXELS; i++)
			{
				rng = rng * 1664525u + 1013904223u; const uint8_t r = (uint8_t)(rng >> 16);
				rng = rng * 1664525u + 1013904223u; const uint8_t g = (uint8_t)(rng >> 16);
				rng = rng * 1664525u + 1013904223u; const uint8_t b = (uint8_t)(rng >> 16);
				rng = rng * 1664525u + 1013904223u; const uint8_t a = (uint8_t)(rng >> 16);
				cblk[i].set(r, g, b, a);
			}
			const uint32_t dims30[2][2] = { { 6u, 6u }, { 12u, 12u } };
			const uint32_t effs30[6] = { 0u, 3u, 6u, 7u, 8u, 9u };
			for (uint32_t di = 0; di < 2u; di++)
			{
				const uint32_t bw = dims30[di][0], bh = dims30[di][1];
				for (uint32_t xu = 0; xu < 2u; xu++)
				{
					for (uint32_t eff : effs30)
					{
						encode_params ep_on, ep_off;
						ep_on.init(bw, bh, eff);
						ep_on.m_xuastc_ldr_subset_only = (xu != 0u);
						ep_on.m_use_centile_pruning = true;
						ep_off = ep_on;
						ep_off.m_use_centile_pruning = false;
						block_encode_result r_on, r_off;
						if (!compress_block(ep_on, cblk, r_on) || !compress_block(ep_off, cblk, r_off))
						{
							fprintf(stderr, "Test 30: compress_block failed (%ux%u xu=%u eff=%u)!\n", bw, bh, xu, eff);
							return false;
						}
						if (eff >= 8u)
						{
							if ((memcmp(&r_on.m_phys_block, &r_off.m_phys_block, sizeof(r_on.m_phys_block)) != 0) ||
								(r_on.m_wsse != r_off.m_wsse))
							{
								fprintf(stderr, "Test 30: centile ON != OFF at eff=%u (%ux%u xu=%u)!\n", eff, bw, bh, xu);
								return false;
							}
						}
					}
				}
			}
			// Non-uniform channel weights (including basisu's default sRGB {9,11,1,11} and skewed {1,1,1,256})
			// honor m_use_centile_pruning at eff<=7 and remain bit-exact ON == OFF at eff>=8.
			{
				const uint32_t wsets[2][4] = { { 9u, 11u, 1u, 11u }, { 1u, 1u, 1u, 256u } };
				for (uint32_t wi = 0; wi < 2u; wi++)
				{
					for (uint32_t eff : { 5u, 8u })
					{
						encode_params ep_on, ep_off;
						ep_on.init(8, 8, eff);
						for (uint32_t c = 0; c < 4u; c++) ep_on.m_chan_weights[c] = wsets[wi][c];
						ep_on.m_use_centile_pruning = true;
						ep_off = ep_on;
						ep_off.m_use_centile_pruning = false;
						block_encode_result r_on, r_off;
						if (!compress_block(ep_on, cblk, r_on) || !compress_block(ep_off, cblk, r_off))
						{
							fprintf(stderr, "Test 30: weighted centile test failed (wi=%u eff=%u)!\n", wi, eff);
							return false;
						}
						if ((eff >= 8u) &&
							((memcmp(&r_on.m_phys_block, &r_off.m_phys_block, sizeof(r_on.m_phys_block)) != 0) ||
							 (r_on.m_wsse != r_off.m_wsse)))
						{
							fprintf(stderr, "Test 30: weighted centile ON != OFF at eff=%u (wi=%u)!\n", eff, wi);
							return false;
						}
					}
				}
			}
		}

		// 31. Batch A regression tests: Base+Scale (CEM 6) E3 B&B airtightness in SRGB8 & LDR8,
		// and smart_prune collinear DP skip without 1e30f dp_list pollution.
		{
			// 31a. Exact 0-WSSE CEM 6 witnesses whose endpoint floor (v*s)>>8 shifts e0 off the origin ray
			for (uint32_t dm = 0; dm < 2u; dm++)
			{
				const bool is_srgb = (dm == 0u);
				color_rgba bs_px[16];
				for (uint32_t i = 0; i < 15u; i++)
					bs_px[i] = is_srgb ? color_rgba(0, 0, 11, 255) : color_rgba(0, 0, 14, 255);
				bs_px[15] = is_srgb ? color_rgba(31, 31, 251, 255) : color_rgba(31, 31, 255, 255);

				encode_params ep;
				ep.init(4, 4, 8);
				ep.m_decode_mode = is_srgb ? astc_helpers::cDecodeModeSRGB8 : astc_helpers::cDecodeModeLDR8;
				ep.m_allowed_cem_mask = (1u << astc_helpers::CEM_LDR_RGB_BASE_SCALE);
				ep.m_allow_void_extent = false;
				block_encode_result r;
				if (!compress_block(ep, bs_px, r) || (r.m_wsse > 0.0))
				{
					fprintf(stderr, "Test 31a: exact CEM 6 witness failed (%s, wsse=%.3f, expected 0)!\n",
						is_srgb ? "SRGB8" : "LDR8", r.m_wsse);
					return false;
				}
			}

			// 31b. Collinear 1D RGB ramp where smart_prune disables DP PCA at e<=7: must never emit bogus DP configs
			// and must stay within parity of unpruned (m_allow_dual_plane = false) across e=0..8.
			{
				color_rgba col_px[16];
				for (uint32_t i = 0; i < 16u; i++)
				{
					const uint8_t v = (uint8_t)(20u + i * 14u);
					col_px[i] = color_rgba(v, (uint8_t)(255u - (v >> 1u)), (uint8_t)(40u + (v >> 2u)), 255u);
				}
				for (uint32_t eff : { 0u, 2u, 5u, 7u, 8u })
				{
					encode_params ep;
					ep.init(4, 4, eff);
					encode_params ep_nodp = ep;
					ep_nodp.m_allow_dual_plane = false;
					block_encode_result r, r_nodp;
					if (!compress_block(ep, col_px, r) || !compress_block(ep_nodp, col_px, r_nodp) ||
						(!std::isfinite(r.m_wsse)) || (r.m_wsse > r_nodp.m_wsse + 1e-6))
					{
						fprintf(stderr, "Test 31b: collinear smart_prune block failed at eff=%u (wsse=%.3f vs nodp=%.3f)!\n",
							eff, r.m_wsse, r_nodp.m_wsse);
						return false;
					}
					if ((eff <= 7u) && r.m_log_block.m_dual_plane)
					{
						fprintf(stderr, "Test 31b: collinear block emitted bogus DP config at eff=%u!\n", eff);
						return false;
					}
				}
			}
		}

		// Test 32: Optional hard-capped Top-K candidate list API (compress_block & compress_image CSR)
		{
			auto verify_block_cands = [](const encode_params& ep, const color_rgba* pPx, const block_encode_result& res,
				const basisu::vector<block_candidate>& cands, const char* pTag) -> bool
			{
				const uint32_t bw = ep.m_block_width, bh = ep.m_block_height, n = bw * bh;
				if ((cands.size_u32() < 1u) || (cands.size_u32() > ep.m_max_candidates))
				{
					fprintf(stderr, "Test 32 (%s): bad candidate count %u (cap=%u)!\n", pTag, cands.size_u32(), ep.m_max_candidates);
					return false;
				}
				if ((cands[0].m_wsse != res.m_wsse) ||
					(memcmp(&cands[0].m_phys_block, &res.m_phys_block, sizeof(res.m_phys_block)) != 0))
				{
					fprintf(stderr, "Test 32 (%s): candidate 0 does not match winning block!\n", pTag);
					return false;
				}
				for (uint32_t ci = 0u; ci < cands.size_u32(); ci++)
				{
					const block_candidate& bc = cands[ci];
					if ((ci > 0u) && (bc.m_wsse < cands[ci - 1u].m_wsse))
					{
						fprintf(stderr, "Test 32 (%s): candidates not sorted ascending at %u (%.3f < %.3f)!\n",
							pTag, ci, bc.m_wsse, cands[ci - 1u].m_wsse);
						return false;
					}
					astc_helpers::log_astc_block unp;
					if (!astc_helpers::unpack_block(&bc.m_phys_block, unp, bw, bh))
					{
						fprintf(stderr, "Test 32 (%s): candidate %u failed unpack_block!\n", pTag, ci);
						return false;
					}
					color_rgba dec_px[MAX_BLOCK_PIXELS];
					if (!astc_helpers::decode_block(unp, dec_px, bw, bh, ep.m_decode_mode))
					{
						fprintf(stderr, "Test 32 (%s): candidate %u failed decode_block!\n", pTag, ci);
						return false;
					}
					uint64_t ref_wsse = 0;
					for (uint32_t i = 0u; i < n; i++)
					{
						const int dr = (int)dec_px[i].r - (int)pPx[i].r;
						const int dg = (int)dec_px[i].g - (int)pPx[i].g;
						const int db = (int)dec_px[i].b - (int)pPx[i].b;
						const int da = (int)dec_px[i].a - (int)pPx[i].a;
						ref_wsse += (uint64_t)(dr * dr) * ep.m_chan_weights[0] + (uint64_t)(dg * dg) * ep.m_chan_weights[1] +
							(uint64_t)(db * db) * ep.m_chan_weights[2] + (uint64_t)(da * da) * ep.m_chan_weights[3];
					}
					if ((double)ref_wsse != bc.m_wsse)
					{
						fprintf(stderr, "Test 32 (%s): candidate %u WSSE mismatch (reported=%.3f decoded=%.3f)!\n",
							pTag, ci, bc.m_wsse, (double)ref_wsse);
						return false;
					}
					if (ep.m_xuastc_ldr_subset_only)
					{
						if ((!astc_helpers::is_block_xuastc_ldr(unp)) || unp.m_uses_suboptimal_cem_encoding)
						{
							fprintf(stderr, "Test 32 (%s): candidate %u violates XUASTC subset!\n", pTag, ci);
							return false;
						}
						const int unp_tm = find_xuastc_trial_mode_index(bw, bh, unp);
						if ((unp_tm < -1) || (unp_tm != bc.m_xuastc_tm_index))
						{
							fprintf(stderr, "Test 32 (%s): candidate %u bad XUASTC tm index (%d vs %d)!\n",
								pTag, ci, bc.m_xuastc_tm_index, unp_tm);
							return false;
						}
						color_rgba xu_px[MAX_BLOCK_PIXELS];
						if (!astc_helpers::decode_block_xuastc_ldr(unp, xu_px, bw, bh, ep.m_decode_mode) ||
							(memcmp(xu_px, dec_px, n * sizeof(color_rgba)) != 0))
						{
							fprintf(stderr, "Test 32 (%s): candidate %u XUASTC decode mismatch!\n", pTag, ci);
							return false;
						}
					}
					else if (bc.m_xuastc_tm_index != -2)
					{
						fprintf(stderr, "Test 32 (%s): candidate %u non-XUASTC tm index != -2!\n", pTag, ci);
						return false;
					}
					// Verify deduplication invariant
					for (uint32_t cj = 0u; cj < ci; cj++)
					{
						if (ep.m_candidate_dedup_mode == cCandDedupMode)
						{
							const uint64_t ki = block_context::compute_candidate_mode_key(bc.m_log_block);
							const uint64_t kj = block_context::compute_candidate_mode_key(cands[cj].m_log_block);
							if (ki == kj)
							{
								fprintf(stderr, "Test 32 (%s): duplicate ASTC mode key between candidates %u and %u!\n", pTag, cj, ci);
								return false;
							}
						}
						else
						{
							if (memcmp(&bc.m_phys_block, &cands[cj].m_phys_block, sizeof(bc.m_phys_block)) == 0)
							{
								fprintf(stderr, "Test 32 (%s): duplicate physical block between candidates %u and %u!\n", pTag, cj, ci);
								return false;
							}
						}
					}
				}
				return true;
			};

			// (a) Validation & strong failure safety (invalid cap / dedup mode must not mutate sentinel outputs)
			{
				color_rgba px[16];
				for (uint32_t i = 0; i < 16u; i++) px[i] = color_rgba((uint8_t)(i * 15u), 80u, (uint8_t)(255u - i * 10u), 255u);
				encode_params bad_ep;
				bad_ep.init(4u, 4u, 2u);
				bad_ep.m_max_candidates = MAX_BLOCK_CANDIDATES + 1u;
				block_encode_result res;
				res.m_wsse = 12345.0;
				basisu::vector<block_candidate> sentinel(1);
				sentinel[0].m_wsse = 777.0;
				if (bad_ep.validate() || compress_block(bad_ep, px, res, &sentinel) ||
					(res.m_wsse != 12345.0) || (sentinel.size() != 1u) || (sentinel[0].m_wsse != 777.0))
				{
					fprintf(stderr, "Test 32a: invalid m_max_candidates was not rejected safely!\n");
					return false;
				}
				bad_ep.m_max_candidates = 4u;
				bad_ep.m_candidate_dedup_mode = (candidate_dedup_mode)99;
				if (bad_ep.validate() || compress_block(bad_ep, px, res, &sentinel) ||
					(sentinel.size() != 1u) || (sentinel[0].m_wsse != 777.0))
				{
					fprintf(stderr, "Test 32a: invalid m_candidate_dedup_mode was not rejected safely!\n");
					return false;
				}
				// m_max_candidates == 0 clears pOut_candidates and matches nullptr output bit-for-bit
				encode_params ep0;
				ep0.init(4u, 4u, 2u);
				ep0.m_max_candidates = 0u;
				block_encode_result r_null, r_zero;
				if (!compress_block(ep0, px, r_null) || !compress_block(ep0, px, r_zero, &sentinel) ||
					(!sentinel.empty()) ||
					(memcmp(&r_null.m_phys_block, &r_zero.m_phys_block, sizeof(r_null.m_phys_block)) != 0))
				{
					fprintf(stderr, "Test 32a: m_max_candidates == 0 did not clear output or match default!\n");
					return false;
				}
			}

			// (b) Solid block fast path emits 1 void-extent candidate
			{
				color_rgba solid_px[36];
				for (uint32_t i = 0; i < 36u; i++) solid_px[i] = color_rgba(42u, 128u, 211u, 255u);
				encode_params ep;
				ep.init(6u, 6u, 2u);
				ep.m_max_candidates = 8u;
				block_encode_result r;
				basisu::vector<block_candidate> cands;
				if (!compress_block(ep, solid_px, r, &cands) || (cands.size() != 1u) ||
					(!cands[0].m_log_block.m_solid_color_flag_ldr) || (cands[0].m_wsse != 0.0) ||
					!verify_block_cands(ep, solid_px, r, cands, "solid_6x6"))
					return false;
			}

			// (c) Cap enforcement (K=1,4,8,16), dedup modes (Mode vs Exact), channel weights, decode modes, and diverse sizes
			{
				const uint32_t sizes[4][2] = { {4,4}, {6,6}, {8,5}, {12,12} };
				const uint32_t caps[4] = { 1u, 4u, 8u, 16u };
				uint32_t rng = 0x51A7C0DEu;
				auto nxt = [&]() -> uint32_t { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; };

				for (uint32_t si = 0u; si < 4u; si++)
				{
					const uint32_t bw = sizes[si][0], bh = sizes[si][1];
					color_rgba px[MAX_BLOCK_PIXELS];
					for (uint32_t y = 0u; y < bh; y++)
					{
						for (uint32_t x = 0u; x < bw; x++)
						{
							const uint32_t r = ((x * 220u) / maximum(1u, bw - 1u) + (nxt() & 31u)) & 255u;
							const uint32_t g = ((y * 210u) / maximum(1u, bh - 1u) + (nxt() & 31u)) & 255u;
							const uint32_t b = (((x + y) * 100u) / maximum(1u, bw + bh - 2u) + (nxt() & 63u)) & 255u;
							const uint32_t a = (si == 2u) ? (128u + (nxt() & 127u)) : 255u;
							px[y * bw + x] = color_rgba((uint8_t)r, (uint8_t)g, (uint8_t)b, (uint8_t)a);
						}
					}

					encode_params ep0;
					ep0.init(bw, bh, (si == 3u) ? 2u : 4u);
					ep0.m_decode_mode = (si & 1u) ? astc_helpers::cDecodeModeLDR8 : astc_helpers::cDecodeModeSRGB8;
					if (si == 2u) { ep0.m_chan_weights[0] = 4u; ep0.m_chan_weights[1] = 1u; ep0.m_chan_weights[2] = 8u; ep0.m_chan_weights[3] = 2u; }
					block_encode_result r0;
					if (!compress_block(ep0, px, r0))
						return false;

					for (uint32_t ci = 0u; ci < 4u; ci++)
					{
						for (uint32_t dm = 0u; dm < 2u; dm++)
						{
							encode_params ep = ep0;
							ep.m_max_candidates = caps[ci];
							ep.m_candidate_dedup_mode = (dm == 0u) ? cCandDedupMode : cCandDedupExact;
							block_encode_result r;
							basisu::vector<block_candidate> cands;
							if (!compress_block(ep, px, r, &cands) || !verify_block_cands(ep, px, r, cands, "sweep"))
								return false;
							if ((caps[ci] == 1u) && (memcmp(&r.m_phys_block, &r0.m_phys_block, sizeof(r.m_phys_block)) != 0))
							{
								fprintf(stderr, "Test 32c: K=1 altered winning block vs K=0!\n");
								return false;
							}
							if (r.m_wsse > r0.m_wsse + 1e-6)
							{
								fprintf(stderr, "Test 32c: K=%u regressed winner WSSE (%.3f > %.3f)!\n", caps[ci], r.m_wsse, r0.m_wsse);
								return false;
							}
							if ((caps[ci] == 16u) && (si == 1u) && (cands.size_u32() < 4u))
							{
								fprintf(stderr, "Test 32c: expected >=4 diverse candidates on textured 6x6 block, got %u!\n", cands.size_u32());
								return false;
							}
						}
					}
				}
			}

			// (d) XUASTC LDR subset candidate validation
#if BASISD_SUPPORT_XUASTC
			{
				const uint32_t xu_sizes[3][2] = { {4,4}, {6,6}, {8,8} };
				for (uint32_t si = 0u; si < 3u; si++)
				{
					const uint32_t bw = xu_sizes[si][0], bh = xu_sizes[si][1];
					color_rgba px[MAX_BLOCK_PIXELS];
					for (uint32_t y = 0u; y < bh; y++)
						for (uint32_t x = 0u; x < bw; x++)
							px[y * bw + x] = color_rgba((uint8_t)(20u + x * 28u), (uint8_t)(220u - y * 24u), (uint8_t)(((x ^ y) * 37u) & 255u), 255u);
					encode_params ep;
					ep.init(bw, bh, 3u);
					ep.m_xuastc_ldr_subset_only = true;
					ep.m_max_candidates = 8u;
					ep.m_candidate_dedup_mode = cCandDedupMode;
					block_encode_result r;
					basisu::vector<block_candidate> cands;
					if (!compress_block(ep, px, r, &cands) || !verify_block_cands(ep, px, r, cands, "xuastc"))
						return false;
				}
			}
#endif

			// (e) compress_image flat CSR candidates: non-multiple border dimensions (37x29 @ 6x6), ST vs MT determinism, failure safety
			{
				const uint32_t W = 37u, H = 29u, bw = 6u, bh = 6u;
				image img(W, H);
				for (uint32_t y = 0u; y < H; y++)
				{
					for (uint32_t x = 0u; x < W; x++)
					{
						if ((x < 12u) && (y < 12u))
							img(x, y) = color_rgba(90u, 140u, 200u, 255u); // solid region (must produce 1 candidate per block)
						else
							img(x, y) = color_rgba((uint8_t)((x * 7u + y * 3u) & 255u), (uint8_t)((y * 9u + (x ^ y) * 5u) & 255u), (uint8_t)(255u - ((x * 5u) & 255u)), 255u);
					}
				}
				encode_params ep;
				ep.init(bw, bh, 2u);
				ep.m_max_candidates = 8u;
				ep.m_candidate_dedup_mode = cCandDedupMode;

				basisu::vector<astc_helpers::astc_block> phys_st, phys_mt;
				image_candidates ic_st, ic_mt;
				job_pool jp(4);
				if (!compress_image(ep, img, phys_st, nullptr, nullptr, nullptr, nullptr, nullptr, &ic_st) ||
					!compress_image(ep, img, phys_mt, nullptr, &jp, nullptr, nullptr, nullptr, &ic_mt))
				{
					fprintf(stderr, "Test 32e: compress_image with candidates failed!\n");
					return false;
				}
				const uint32_t nbx = (W + bw - 1u) / bw, nby = (H + bh - 1u) / bh, nblk = nbx * nby;
				if ((ic_st.get_num_blocks() != nblk) || (ic_mt.m_block_offsets != ic_st.m_block_offsets) ||
					(ic_mt.m_candidates.size() != ic_st.m_candidates.size()))
				{
					fprintf(stderr, "Test 32e: compress_image ST vs MT candidate layout mismatch!\n");
					return false;
				}
				for (size_t i = 0; i < ic_st.m_candidates.size(); i++)
				{
					if ((ic_st.m_candidates[i].m_wsse != ic_mt.m_candidates[i].m_wsse) ||
						(memcmp(&ic_st.m_candidates[i].m_phys_block, &ic_mt.m_candidates[i].m_phys_block, sizeof(astc_helpers::astc_block)) != 0))
					{
						fprintf(stderr, "Test 32e: compress_image ST vs MT candidate %zu mismatch!\n", i);
						return false;
					}
				}
				// Verify block 0 (solid) has 1 candidate, and verify every block's candidates unpack/decode accurately
				if (ic_st.get_block_candidate_count(0u) != 1u)
				{
					fprintf(stderr, "Test 32e: solid image block 0 expected 1 candidate, got %u!\n", ic_st.get_block_candidate_count(0u));
					return false;
				}
				for (uint32_t by = 0u; by < nby; by++)
				{
					for (uint32_t bx = 0u; bx < nbx; bx++)
					{
						const uint32_t bi = bx + by * nbx;
						const uint32_t cnt = ic_st.get_block_candidate_count(bi);
						const block_candidate* pC = ic_st.get_block_candidates(bi);
						if ((cnt < 1u) || (cnt > ep.m_max_candidates) ||
							(memcmp(&pC[0].m_phys_block, &phys_st[bi], sizeof(astc_helpers::astc_block)) != 0))
						{
							fprintf(stderr, "Test 32e: block %u candidate 0 != out_phys_blocks[%u]!\n", bi, bi);
							return false;
						}
						color_rgba blk_px[MAX_BLOCK_PIXELS];
						for (uint32_t y = 0u; y < bh; y++)
						{
							const uint32_t sy = minimum<uint32_t>(by * bh + y, H - 1u);
							for (uint32_t x = 0u; x < bw; x++)
							{
								const uint32_t sx = minimum<uint32_t>(bx * bw + x, W - 1u);
								blk_px[x + y * bw] = img(sx, sy);
							}
						}
						block_encode_result fake_res;
						fake_res.m_phys_block = phys_st[bi];
						fake_res.m_wsse = pC[0].m_wsse;
						basisu::vector<block_candidate> bv(cnt);
						for (uint32_t ci = 0u; ci < cnt; ci++) bv[ci] = pC[ci];
						if (!verify_block_cands(ep, blk_px, fake_res, bv, "img_csr"))
							return false;
					}
				}
				// Strong failure safety on compress_image
				encode_params bad_ep = ep;
				bad_ep.m_max_candidates = MAX_BLOCK_CANDIDATES + 1u;
				const size_t prev_cnt = ic_st.m_candidates.size();
				if (compress_image(bad_ep, img, phys_st, nullptr, nullptr, nullptr, nullptr, nullptr, &ic_st) ||
					(ic_st.m_candidates.size() != prev_cnt))
				{
					fprintf(stderr, "Test 32e: compress_image mutated pOut_candidates on failure!\n");
					return false;
				}
			}

			// (f) Public reusable block_encode_scratch (move semantics + bit-exact reuse across sizes & candidate caps)
			{
				block_encode_scratch s1;
				if (!s1.is_valid())
					return false;
				block_encode_scratch s2(std::move(s1));
				if (s1.is_valid() || !s2.is_valid())
					return false;
				block_encode_scratch s3;
				s3 = std::move(s2);
				if (s2.is_valid() || !s3.is_valid())
					return false;

				const uint32_t reuse_sizes[3][2] = { {4,4}, {8,5}, {12,12} };
				for (uint32_t si = 0u; si < 3u; si++)
				{
					const uint32_t bw = reuse_sizes[si][0], bh = reuse_sizes[si][1];
					color_rgba px[MAX_BLOCK_PIXELS];
					for (uint32_t i = 0u; i < bw * bh; i++)
						px[i] = color_rgba((uint8_t)((i * 17u) & 255u), (uint8_t)((i * 31u + 40u) & 255u), (uint8_t)(255u - ((i * 11u) & 255u)), 255u);
					encode_params ep;
					ep.init(bw, bh, 2u);
					ep.m_max_candidates = (si == 0u) ? 0u : 8u;
					block_encode_result r_fresh, r_reuse;
					basisu::vector<block_candidate> c_fresh, c_reuse;
					if (!compress_block(ep, px, r_fresh, &c_fresh, nullptr) ||
						!compress_block(ep, px, r_reuse, &c_reuse, &s3) ||
						(memcmp(&r_fresh.m_phys_block, &r_reuse.m_phys_block, sizeof(r_fresh.m_phys_block)) != 0) ||
						(r_fresh.m_wsse != r_reuse.m_wsse) ||
						(c_fresh.size() != c_reuse.size()))
					{
						fprintf(stderr, "Test 32f: block_encode_scratch reuse mismatch on %ux%u!\n", bw, bh);
						return false;
					}
					for (size_t ci = 0; ci < c_fresh.size(); ci++)
					{
						if ((c_fresh[ci].m_wsse != c_reuse[ci].m_wsse) ||
							(memcmp(&c_fresh[ci].m_phys_block, &c_reuse[ci].m_phys_block, sizeof(astc_helpers::astc_block)) != 0))
						{
							fprintf(stderr, "Test 32f: block_encode_scratch candidate %zu mismatch on %ux%u!\n", ci, bw, bh);
							return false;
						}
					}
				}
			}

			// (g) Code-review regression tests:
			//   1. Reusable pOut_candidates preserves caller buffer & capacity across solid, non-solid, and cap=0 calls
			//   2. Pack recovery promotes best packable retained candidate and keeps out_result == out_candidates[0]
			//   3. Exact 2-node box-constrained WLS projection on opposite-bound violation (B=4, G=2)
			//   4. Synthesized P3 (e1/e2) and P4 (e3) centile tables are non-empty across all 14 block sizes
			{
				// 1. Reusable pOut_candidates buffer preservation
				block_encode_scratch s_cap;
				basisu::vector<block_candidate> c_buf;
				c_buf.reserve(16u);
				const block_candidate* orig_ptr = c_buf.data();
				const size_t orig_cap = c_buf.capacity();
				color_rgba solid_px[16], grad_px[16];
				for (uint32_t i = 0u; i < 16u; i++)
				{
					solid_px[i] = color_rgba(40u, 80u, 120u, 255u);
					grad_px[i] = color_rgba((uint8_t)(i * 15u), (uint8_t)(255u - i * 12u), (uint8_t)((i * 29u) & 255u), 255u);
				}
				encode_params ep_cap;
				ep_cap.init(4u, 4u, 2u);
				ep_cap.m_max_candidates = 8u;
				block_encode_result r_cap;
				if (!compress_block(ep_cap, grad_px, r_cap, &c_buf, &s_cap) || c_buf.empty() || (c_buf.data() != orig_ptr) || (c_buf.capacity() != orig_cap))
				{
					fprintf(stderr, "Test 32g: non-solid compress_block reallocated/shrunk caller pOut_candidates buffer!\n");
					return false;
				}
				if (!compress_block(ep_cap, solid_px, r_cap, &c_buf, &s_cap) || (c_buf.size() != 1u) || (c_buf.data() != orig_ptr) || (c_buf.capacity() != orig_cap))
				{
					fprintf(stderr, "Test 32g: solid compress_block reallocated/shrunk caller pOut_candidates buffer!\n");
					return false;
				}
				ep_cap.m_max_candidates = 0u;
				if (!compress_block(ep_cap, grad_px, r_cap, &c_buf, &s_cap) || (!c_buf.empty()) || (c_buf.data() != orig_ptr) || (c_buf.capacity() != orig_cap))
				{
					fprintf(stderr, "Test 32g: cap=0 non-solid compress_block reallocated/freed caller pOut_candidates buffer!\n");
					return false;
				}
				if (!compress_block(ep_cap, solid_px, r_cap, &c_buf, &s_cap) || (!c_buf.empty()) || (c_buf.data() != orig_ptr) || (c_buf.capacity() != orig_cap))
				{
					fprintf(stderr, "Test 32g: cap=0 solid compress_block reallocated/freed caller pOut_candidates buffer!\n");
					return false;
				}
				ep_cap.m_max_candidates = 24u;
				if (!compress_block(ep_cap, grad_px, r_cap, &c_buf, &s_cap) || c_buf.empty() || (c_buf.capacity() < 24u))
				{
					fprintf(stderr, "Test 32g: compress_block failed to grow caller pOut_candidates buffer past orig_cap!\n");
					return false;
				}

				// 2. Pack recovery across {m_best_unaligned_log} U ctx.m_cands + finalize_block_candidates winner-resync
				{
					encode_params ep_rec;
					ep_rec.init(4u, 4u, 2u);
					ep_rec.m_max_candidates = 4u;
					block_encode_result base_res, solid_res;
					basisu::vector<block_candidate> base_cands;
					if (!compress_block(ep_rec, grad_px, base_res, &base_cands, &s_cap) || base_cands.empty() ||
						!compress_block(ep_rec, solid_px, solid_res, nullptr, &s_cap))
					{
						fprintf(stderr, "Test 32g: baseline compress_block for pack recovery test failed!\n");
						return false;
					}
					prepared_encode_state prep_rec;
					if (!init_prepared_encode_state(ep_rec, -1, prep_rec))
						return false;
					std::unique_ptr<block_scratch> rec_scr(new block_scratch());
					block_context& rctx = rec_scr->m_ctx;
					rctx.reset_for_block();
					rctx.m_pParams = &ep_rec;
					rctx.m_pBs = prep_rec.m_pBs;
					rctx.m_pSimd = prep_rec.m_pSimd;
					rctx.m_ecfg = prep_rec.m_ecfg;
					rctx.m_bw = 4u; rctx.m_bh = 4u; rctx.m_num_pixels = 16u;
					rctx.m_is_srgb = true;
					rctx.m_pSrc_pixels = grad_px;
					rctx.m_allowed_cem_mask = prep_rec.m_allowed_cem_mask;
					rctx.m_max_partitions = prep_rec.m_max_partitions;
					rctx.m_cand_cap = 4u;
					rctx.m_cand_dedup = ep_rec.m_candidate_dedup_mode;
					for (uint32_t c = 0u; c < 4u; c++) { rctx.m_cw[c] = prep_rec.m_cw[c]; rctx.m_cw_f[c] = prep_rec.m_cw_f[c]; rctx.m_cw_sqrt[c] = prep_rec.m_cw_sqrt[c]; }
					rctx.m_cw_sum_rgb = prep_rec.m_cw_sum_rgb; rctx.m_cw_sum_rgba = prep_rec.m_cw_sum_rgba;
					analyze_block(rctx);
					// Seed ctx.m_cands with an unpackable lower-WSSE candidate AND the valid packable base_res,
					// plus a valid but worse m_best_unaligned_log (solid_res), then corrupt m_best_log.
					astc_helpers::log_astc_block bad_cand = base_res.m_log_block;
					bad_cand.m_grid_width = 15u; // guaranteed unpackable (> 12) and distinct 4-bit mode-key grid_width
					rctx.consider_candidate(bad_cand, 0.0, true);
					rctx.consider_candidate(base_res.m_log_block, base_res.m_wsse, true);
					rctx.m_best_unaligned_log = solid_res.m_log_block;
					rctx.m_best_unaligned_wsse = 1e9;
					rctx.m_has_best_unaligned = true;
					rctx.m_best_log = bad_cand;
					block_encode_result rec_res;
					basisu::vector<block_candidate> rec_cands;
					if (!finalize_and_pack_block_result(rctx, rec_res) || !finalize_block_candidates(rctx, rec_res, rec_cands) ||
						rec_cands.empty() ||
						(memcmp(&rec_res.m_phys_block, &rec_cands[0].m_phys_block, sizeof(rec_res.m_phys_block)) != 0) ||
						(rec_res.m_wsse != base_res.m_wsse) || (rec_cands[0].m_wsse != rec_res.m_wsse))
					{
						fprintf(stderr, "Test 32g: pack recovery missed better retained candidate over m_best_unaligned_log or desynced out_candidates[0]!\n");
						return false;
					}
					// Also directly exercise finalize_block_candidates winner-resync + in-place stable insertion sort
					// using solid_res's exact decoded WSSE against grad_px so Debug-build exact-WSSE asserts pass.
					uint64_t solid_vs_grad_wsse = 0ULL;
					for (uint32_t i = 0u; i < 16u; i++)
					{
						const int dr = (int)solid_px[0].r - (int)grad_px[i].r;
						const int dg = (int)solid_px[0].g - (int)grad_px[i].g;
						const int db = (int)solid_px[0].b - (int)grad_px[i].b;
						const int da = (int)solid_px[0].a - (int)grad_px[i].a;
						solid_vs_grad_wsse += (uint64_t)(dr * dr + dg * dg + db * db + da * da);
					}
					block_encode_result stale_win = solid_res;
					stale_win.m_wsse = (double)solid_vs_grad_wsse;
					basisu::vector<block_candidate> sync_cands;
					if (!finalize_block_candidates(rctx, stale_win, sync_cands) || sync_cands.empty() ||
						(memcmp(&stale_win.m_phys_block, &base_res.m_phys_block, sizeof(base_res.m_phys_block)) != 0) ||
						(memcmp(&stale_win.m_phys_block, &sync_cands[0].m_phys_block, sizeof(stale_win.m_phys_block)) != 0) ||
						(stale_win.m_wsse != base_res.m_wsse))
					{
						fprintf(stderr, "Test 32g: finalize_block_candidates failed to resync winner_res with out_cands[0]!\n");
						return false;
					}
				}

				// 3. Exact 2-node box-constrained WLS projection (B=4, G=2 opposite-bound violation).
				// ASTC 1D infill weights at i=1,2 are (11/16, 5/16) and (5/16, 11/16); unconstrained optimum is
				// (-0.25, 1.4833), old corner clamp returned (0.0, 1.0), exact KKT optimum is (40.4/146, 1.0) ~= (0.27671, 1.0).
				{
					const float t4[4] = { 0.0f, 0.4f, 1.0f, 0.0f };
					const float w4[4] = { 1e-6f, 1.0f, 1.0f, 1e-6f };
					float u2[2] = { 0.0f, 0.0f };
					solve_1d_wls_tridiag(4u, 2u, t4, w4, u2, nullptr, true, 0.0f, 1.0f);
					const float expect_u0 = 40.4f / 146.0f;
					if ((fabsf(u2[0] - expect_u0) > 1e-4f) || (fabsf(u2[1] - 1.0f) > 1e-4f))
					{
						fprintf(stderr, "Test 32g: solve_1d_wls_tridiag G=2 box clamp expected (%.5f, 1.0), got (%.5f, %.5f)!\n", expect_u0, u2[0], u2[1]);
						return false;
					}
				}

				// 4. Synthesized centile tiers for P3 (e1/e2) & P4 (e3) non-empty across all 14 block sizes
				for (uint32_t bs_i = 0u; bs_i < astc_helpers::NUM_ASTC_BLOCK_SIZES; bs_i++)
				{
					const block_size_tables& bt = get_block_size_tables(bs_i);
					if (bt.m_centile_mp_sp_modes[1][1][1].empty() || bt.m_centile_mp_sp_modes[1][1][2].empty() ||
						bt.m_centile_mp_sp_modes[3][1][1].empty() || bt.m_centile_mp_sp_modes[3][1][2].empty() ||
						bt.m_centile_mp_sp_modes[1][2][3].empty())
					{
						fprintf(stderr, "Test 32g: synthesized RGBA P3(e1/e2) or P4(e3) centile tier empty on block size %ux%u!\n", bt.m_bw, bt.m_bh);
						return false;
					}
				}
				// 5. Configurable m_max_image_candidates_bytes budget (tiny cap rejects cleanly without mutating outputs; 0 = unlimited succeeds)
				{
					image img_cap(16u, 16u);
					for (uint32_t y = 0u; y < 16u; y++)
						for (uint32_t x = 0u; x < 16u; x++)
							img_cap(x, y) = color_rgba((uint8_t)(x * 16u), (uint8_t)(y * 16u), (uint8_t)((x + y) * 8u), 255u);
					encode_params ep_img;
					ep_img.init(4u, 4u, 1u);
					ep_img.m_max_candidates = 8u;
					ep_img.m_max_image_candidates_bytes = 512ULL; // far too small for 16 blocks
					basisu::vector<astc_helpers::astc_block> out_b(3u);
					image_candidates out_ic;
					if (compress_image(ep_img, img_cap, out_b, nullptr, nullptr, nullptr, nullptr, nullptr, &out_ic) || (out_b.size() != 3u))
					{
						fprintf(stderr, "Test 32g: tiny m_max_image_candidates_bytes failed to reject cleanly or mutated outputs!\n");
						return false;
					}
					ep_img.m_max_image_candidates_bytes = 0ULL; // unlimited
					if (!compress_image(ep_img, img_cap, out_b, nullptr, nullptr, nullptr, nullptr, nullptr, &out_ic) ||
						(out_b.size() != 16u) || (out_ic.m_block_offsets.size() != 17u) || out_ic.m_candidates.empty())
					{
						fprintf(stderr, "Test 32g: m_max_image_candidates_bytes=0 (unlimited) compress_image failed!\n");
						return false;
					}
					// Tight exact budget (2 * exact_cands * sizeof(block_candidate)) must succeed without spurious +num_blocks_x rejection (P-08)
					const uint64_t exact_cands = (uint64_t)out_ic.m_candidates.size();
					ep_img.m_max_image_candidates_bytes = exact_cands * 2ULL * (uint64_t)sizeof(block_candidate);
					image_candidates out_ic_tight;
					if (!compress_image(ep_img, img_cap, out_b, nullptr, nullptr, nullptr, nullptr, nullptr, &out_ic_tight) ||
						(out_ic_tight.m_candidates.size() != out_ic.m_candidates.size()))
					{
						fprintf(stderr, "Test 32g: tight exact m_max_image_candidates_bytes (%llu cands) spuriously failed!\n", (unsigned long long)exact_cands);
						return false;
					}
					// 1 candidate below exact budget must cleanly reject without mutating outputs
					if (exact_cands > 16ULL)
					{
						ep_img.m_max_image_candidates_bytes = (exact_cands - 1ULL) * 2ULL * (uint64_t)sizeof(block_candidate);
						basisu::vector<astc_helpers::astc_block> out_b_guard(2u);
						if (compress_image(ep_img, img_cap, out_b_guard, nullptr, nullptr, nullptr, nullptr, nullptr, &out_ic_tight) ||
							(out_b_guard.size() != 2u))
						{
							fprintf(stderr, "Test 32g: exact_cands-1 budget failed to reject cleanly or mutated outputs!\n");
							return false;
						}
					}
				}
			}

			// (h) Round-5 quality & monotonicity regression tests (P2-1A, P2-1B, P3-1):
			{
				block_encode_scratch s_r5;
				// 1. P2-1A: 12x10 gray ramp with constant alpha A=108 must use Stage-A RGB centiles (not starved by alpha-DP modes)
				color_rgba gray_ca[120];
				for (uint32_t y = 0u; y < 10u; y++)
					for (uint32_t x = 0u; x < 12u; x++)
					{
						const uint8_t v = (uint8_t)((x * 22u + y * 1u) & 255u);
						gray_ca[y * 12u + x] = color_rgba(v, v, v, 108u);
					}
				encode_params ep_ca0, ep_ca1;
				ep_ca0.init(12u, 10u, 0u);
				ep_ca1.init(12u, 10u, 1u);
				block_encode_result r_ca0, r_ca1;
				if (!compress_block(ep_ca0, gray_ca, r_ca0, nullptr, &s_r5) ||
					!compress_block(ep_ca1, gray_ca, r_ca1, nullptr, &s_r5) ||
					(r_ca0.m_wsse > 8000.0) || (r_ca1.m_wsse > 9000.0))
				{
					fprintf(stderr, "Test 32h: P2-1A 12x10 gray ramp + const alpha regressed (e0=%.1f, e1=%.1f)!\n", r_ca0.m_wsse, r_ca1.m_wsse);
					return false;
				}

				// 2. P2-1B: 12x10 nearly-flat RGB (1 LSB jitter) + hard 0/255 alpha edge must not early-out before Stage B
				color_rgba near_flat_a[120];
				for (uint32_t y = 0u; y < 10u; y++)
					for (uint32_t x = 0u; x < 12u; x++)
					{
						const uint8_t jit = (uint8_t)(((x + y) == 5u || (x == 11u && y == 9u)) ? 1u : 0u);
						const uint8_t a = ((x + y) >= 10u) ? 255u : 0u;
						near_flat_a[y * 12u + x] = color_rgba((uint8_t)(100u + jit), 140u, (uint8_t)(180u - jit), a);
					}
				encode_params ep_nf5;
				ep_nf5.init(12u, 10u, 5u);
				block_encode_result r_nf5;
				if (!compress_block(ep_nf5, near_flat_a, r_nf5, nullptr, &s_r5) || (r_nf5.m_wsse > 2000.0))
				{
					fprintf(stderr, "Test 32h: P2-1B 12x10 near-const RGB + hard alpha edge early-out regressed (e5=%.1f)!\n", r_nf5.m_wsse);
					return false;
				}

				// 3. P3-1: 6x6 high-error 4-color RGBA block must not drop from e3 to e4 (rgba_lean_p4 cliff)
				color_rgba quad_rgba[36];
				for (uint32_t y = 0u; y < 6u; y++)
					for (uint32_t x = 0u; x < 6u; x++)
					{
						const uint32_t q = ((y >= 3u) ? 2u : 0u) + ((x >= 3u) ? 1u : 0u);
						static const color_rgba kQ[4] = {
							color_rgba(240u, 20u, 20u, 255u),
							color_rgba(20u, 240u, 20u, 180u),
							color_rgba(20u, 20u, 240u, 90u),
							color_rgba(240u, 240u, 20u, 10u)
						};
						quad_rgba[y * 6u + x] = kQ[q];
					}
				encode_params ep_q3, ep_q4;
				ep_q3.init(6u, 6u, 3u);
				ep_q4.init(6u, 6u, 4u);
				block_encode_result r_q3, r_q4;
				if (!compress_block(ep_q3, quad_rgba, r_q3, nullptr, &s_r5) ||
					!compress_block(ep_q4, quad_rgba, r_q4, nullptr, &s_r5) ||
					(r_q4.m_wsse > r_q3.m_wsse + 1.0))
				{
					fprintf(stderr, "Test 32h: P3-1 6x6 RGBA e3->e4 cliff regressed (e3=%.1f, e4=%.1f)!\n", r_q3.m_wsse, r_q4.m_wsse);
					return false;
				}
			}
		}

		return true;
	}

	bool run_simd_parity_self_tests()
	{
		global_init();

		// 1. Exhaustive 256 x 256 x 65 = 4,259,840-triple proof of exact 16-bit ASTC interpolation identity (SRGB8 & LDR8)
		for (uint32_t w = 0; w <= 64u; w++)
		{
			const uint32_t w0 = 64u - w;
			for (uint32_t l0 = 0; l0 < 256u; l0++)
			{
				const uint32_t e0_s = (l0 << 8) | 0x80u;
				const uint32_t e0_l = (l0 << 8) | l0;
				const int16_t l0_shl6 = (int16_t)(l0 << 6);
				for (uint32_t l1 = 0; l1 < 256u; l1++)
				{
					const uint32_t e1_s = (l1 << 8) | 0x80u;
					const uint32_t e1_l = (l1 << 8) | l1;
					const uint32_t ref_s = (e0_s * w0 + e1_s * w + 32u) >> 14;
					const uint32_t ref_l = (e0_l * w0 + e1_l * w + 32u) >> 14;

					const int16_t dl = (int16_t)((int)l1 - (int)l0);
					const int16_t a = (int16_t)(l0_shl6 + dl * (int16_t)w);
					const uint32_t got_s = (uint32_t)((uint16_t)(a + 32) >> 6);
					const uint32_t got_l = (uint32_t)((uint16_t)(a + (int16_t)((uint16_t)(a + 32) >> 8)) >> 6);
					if ((got_s != ref_s) || (got_l != ref_l))
					{
						fprintf(stderr, "SIMD parity: 16-bit interp mismatch at l0=%u l1=%u w=%u (s:%u/%u l:%u/%u)!\n",
							l0, l1, w, got_s, ref_s, got_l, ref_l);
						return false;
					}
				}
			}
		}

		// 2. round_clamp_i bit-exact parity against floorf(v + 0.5f) across normal, half-integer, negative, and NaN/Inf inputs
		{
			const float nan_v = std::numeric_limits<float>::quiet_NaN();
			const float inf_v = std::numeric_limits<float>::infinity();
			const float test_vals[] = {
				nan_v, -inf_v, inf_v, -100.0f, -31.6f, -31.5f, -31.0f, -0.6f, -0.5f, -0.4999f, -0.0f,
				0.0f, 0.4999999f, 0.5f, 0.5000001f, 1.5f, 63.4999f, 63.5f, 64.0f, 64.5f, 254.5f, 255.0f, 300.0f
			};
			const int bounds[3][2] = { { 0, 64 }, { 0, 255 }, { -31, 31 } };
			for (uint32_t bi = 0; bi < 3u; bi++)
			{
				const int lo = bounds[bi][0], hi = bounds[bi][1];
				for (float v : test_vals)
				{
					int ref = (!(v >= (float)lo)) ? lo : ((v >= (float)hi) ? hi : clamp((int)floorf(v + 0.5f), lo, hi));
					int got = round_clamp_i(v, lo, hi);
					if (got != ref)
					{
						fprintf(stderr, "SIMD parity: round_clamp_i(%g, %d, %d) = %d != ref %d!\n", v, lo, hi, got, ref);
						return false;
					}
				}
			}
		}

		// 3. encode_params::m_simd_isa validation
		{
			encode_params ep;
			ep.init(4, 4, 1);
			for (uint32_t isa = 0; isa < (uint32_t)cSimdISACount; isa++)
			{
				ep.m_simd_isa = (simd_isa)isa;
				if (!ep.validate())
				{
					fprintf(stderr, "SIMD parity: encode_params::validate() rejected legal m_simd_isa=%u!\n", isa);
					return false;
				}
			}
			ep.m_simd_isa = (simd_isa)cSimdISACount;
			if (ep.validate())
			{
				fprintf(stderr, "SIMD parity: encode_params::validate() accepted out-of-range m_simd_isa!\n");
				return false;
			}
			// Verify default 4-wide determinism policy & opt-in flag on resolve_simd_isa()
			const simd_isa auto_def = resolve_simd_isa(cSimdISAAuto, false);
			if ((auto_def == cSimdISAAVX2) || (auto_def == cSimdISAScalar1x))
			{
				fprintf(stderr, "SIMD parity: default resolve_simd_isa(Auto, false) picked non-4-wide ISA %s!\n",
					get_simd_isa_name(auto_def));
				return false;
			}
			// Explicit cSimdISAScalarEmu / cSimdISAScalar1x requests must always be honored regardless of allow_non_deterministic.
			if ((resolve_simd_isa(cSimdISAScalarEmu, false) != cSimdISAScalarEmu) ||
				(resolve_simd_isa(cSimdISAScalarEmu, true) != cSimdISAScalarEmu) ||
				(resolve_simd_isa(cSimdISAScalar1x, false) != cSimdISAScalar1x) ||
				(resolve_simd_isa(cSimdISAScalar1x, true) != cSimdISAScalar1x))
			{
				fprintf(stderr, "SIMD parity: resolve_simd_isa explicit scalar policy mismatch!\n");
				return false;
			}
#if BASISU_ASTCG_HAS_SSE41
			if (s_cpu_caps.m_has_sse41 && (resolve_simd_isa(cSimdISASSE41, true) != cSimdISASSE41))
			{
				fprintf(stderr, "SIMD parity: resolve_simd_isa(SSE41, allow_non_deterministic=true) did not stay on SSE4.1!\n");
				return false;
			}
#endif
#if BASISU_ASTCG_HAS_AVX2
			if (g_library_initialized && g_use_simd_if_available && g_cpu_supports_sse41 && g_cpu_supports_avx2 && s_cpu_caps.m_has_avx2)
			{
				if (resolve_simd_isa(cSimdISAAuto, true) != cSimdISAAVX2)
				{
					fprintf(stderr, "SIMD parity: resolve_simd_isa(Auto, allow_non_deterministic=true) did not select AVX2!\n");
					return false;
				}
			}
#endif
		}

		// 4. Compare 4-wide Scalar (scalar_emu) against EVERY runtime-available SIMD ISA + legacy 1-wide FastScalar across all 14 ASTC block sizes
		const simd::dispatch_table* pRef = &simd::s_dispatch_scalar;
		const simd_isa cand_isas[4] = { cSimdISASSE41, cSimdISAAVX2, cSimdISANEON, cSimdISAScalar1x };
		uint32_t tested_isa_mask = 0;
		uint32_t rng = 0x12345678u;
		auto next_u32 = [&]() -> uint32_t { rng = rng * 1664525u + 1013904223u; return rng; };

		for (simd_isa isa : cand_isas)
		{
			if (!is_simd_isa_supported(isa))
				continue;
			const simd::dispatch_table* pSimd = get_dispatch_table(isa);
			if ((pSimd == pRef) || (pSimd->m_isa != (uint8_t)isa))
			{
				fprintf(stderr, "SIMD parity: get_dispatch_table(%s) returned wrong ISA %u!\n",
					get_simd_isa_name(isa), (unsigned)pSimd->m_isa);
				return false;
			}
			// Verify every one of the 19 leaf function pointers in pSimd is non-null and distinct from scalar.
#define ASTCG_CHECK_SIMD_FN(field) \
			if (!pSimd->field || (pSimd->field == pRef->field)) \
			{ \
				fprintf(stderr, "SIMD parity (%s): dispatch_table::" #field " is null or still points to scalar!\n", get_simd_isa_name(isa)); \
				return false; \
			}
			ASTCG_CHECK_SIMD_FN(m_upsample_weights_1plane);
			ASTCG_CHECK_SIMD_FN(m_eval_wsse_with_weights);
			ASTCG_CHECK_SIMD_FN(m_mp_weight_field_sweep);
			ASTCG_CHECK_SIMD_FN(m_bilinear_ds_sep_sweep);
			ASTCG_CHECK_SIMD_FN(m_bilinear_ds_nonsep_chol);
			ASTCG_CHECK_SIMD_FN(m_pinv_downsample_rgba);
			ASTCG_CHECK_SIMD_FN(m_compute_ideal_fullres_weights);
			ASTCG_CHECK_SIMD_FN(m_polish_weights_fullgrid);
			ASTCG_CHECK_SIMD_FN(m_polish_weights_upsampled);
			ASTCG_CHECK_SIMD_FN(m_p2_hamming_scan);
			ASTCG_CHECK_SIMD_FN(m_select_top_k_u8);
			ASTCG_CHECK_SIMD_FN(m_solve_1d_ls_moments);
			ASTCG_CHECK_SIMD_FN(m_solve_rgb_base_scale_ls);
			ASTCG_CHECK_SIMD_FN(m_eval_grid_wsse);
			ASTCG_CHECK_SIMD_FN(m_sym4x4_principal_eig);
			ASTCG_CHECK_SIMD_FN(m_sym3x3_max_eig_f_x4);
			ASTCG_CHECK_SIMD_FN(m_analyze_block_pixels);
			ASTCG_CHECK_SIMD_FN(m_shared_cov4_moments);
			ASTCG_CHECK_SIMD_FN(m_pca_project_minmax);
#undef ASTCG_CHECK_SIMD_FN
			tested_isa_mask |= (1u << (uint32_t)isa);

			for (uint32_t bs_idx = 0; bs_idx < NUM_ASTC_BLOCK_SIZES; bs_idx++)
			{
				const block_size_tables& bs = get_block_size_tables(bs_idx);
				const uint32_t bw = bs.m_bw, bh = bs.m_bh, n = bs.m_num_pixels;

				// 4a. S1.1A: upsample_weights_1plane (Tier 1 bit-exact across ALL valid grids, including non-separable!)
				for (uint32_t gh = 2u; gh <= bh; gh++)
				{
					for (uint32_t gw = 2u; gw <= bw; gw++)
					{
						const grid_geom_table* pG = bs.get_geom(gw, gh);
						if (!pG || !pG->m_valid)
							continue;
						const uint32_t ng = gw * gh;
						uint8_t g_val[MAX_GRID_WEIGHTS_PAD];
						memset(g_val, 0, sizeof(g_val));
						for (uint32_t g = 0; g < ng; g++)
							g_val[g] = (uint8_t)(next_u32() % 65u);

						uint8_t ref_up[MAX_BLOCK_PIXELS_PAD], got_up[MAX_BLOCK_PIXELS_PAD];
						memset(ref_up, 0xCC, sizeof(ref_up));
						memset(got_up, 0x55, sizeof(got_up));

						const uint8_t* pYg0 = s_up1d_g0[bh][gh], *pYg1 = s_up1d_g1[bh][gh];
						const uint8_t* pRefXgA = s_up1d_xg01[bw][gw], *pRefXgB = nullptr;
						const uint8_t* pRefRwA = &pG->m_row_w01[0][0], *pRefRwB = &pG->m_row_w23[0][0], *pRefRwC = nullptr, *pRefRwD = nullptr;
						const uint8_t* pSimdXgA = pRefXgA, *pSimdXgB = pRefXgB;
						const uint8_t* pSimdRwA = pRefRwA, *pSimdRwB = pRefRwB, *pSimdRwC = pRefRwC, *pSimdRwD = pRefRwD;
#if BASISU_ASTCG_HAS_NEON
						if (isa == cSimdISANEON)
						{
							pSimdXgA = s_up1d_g0[bw][gw]; pSimdXgB = s_up1d_g1[bw][gw];
							pSimdRwA = &pG->m_neon_row_w00[0][0]; pSimdRwB = &pG->m_neon_row_w01[0][0];
							pSimdRwC = &pG->m_neon_row_w10[0][0]; pSimdRwD = &pG->m_neon_row_w11[0][0];
						}
#endif
						pRef->m_upsample_weights_1plane(bw, bh, gw, gh, g_val, pYg0, pYg1, pRefXgA, pRefXgB, pRefRwA, pRefRwB, pRefRwC, pRefRwD, ref_up);
						pSimd->m_upsample_weights_1plane(bw, bh, gw, gh, g_val, pYg0, pYg1, pSimdXgA, pSimdXgB, pSimdRwA, pSimdRwB, pSimdRwC, pSimdRwD, got_up);
						if (memcmp(ref_up, got_up, n) != 0)
						{
							fprintf(stderr, "SIMD parity (%s): upsample_weights mismatch on %ux%u / %ux%u!\n",
								get_simd_isa_name(isa), bw, bh, gw, gh);
							return false;
						}
					}
				}

				// 4b. S1.1B: eval_wsse_with_weights (Tier 1 bit-exact across 1..4 parts, SP/DP, SRGB8/LDR8, unit & extreme cw)
				uint8_t src_u8[4][MAX_BLOCK_PIXELS_PAD];
				memset(src_u8, 0, sizeof(src_u8));
				for (uint32_t c = 0; c < 4u; c++)
					for (uint32_t i = 0; i < n; i++)
						src_u8[c][i] = (uint8_t)(next_u32() & 255u);
				uint8_t w0[MAX_BLOCK_PIXELS_PAD], w1[MAX_BLOCK_PIXELS_PAD];
				memset(w0, 0, sizeof(w0));
				memset(w1, 0, sizeof(w1));
				for (uint32_t i = 0; i < n; i++)
				{
					w0[i] = (uint8_t)(next_u32() % 65u);
					w1[i] = (uint8_t)(next_u32() % 65u);
				}
				int ep8[4][4][2];
				for (uint32_t p = 0; p < 4u; p++)
					for (uint32_t c = 0; c < 4u; c++)
					{
						ep8[p][c][0] = (int)(next_u32() & 255u);
						ep8[p][c][1] = (int)(next_u32() & 255u);
					}
				const uint32_t cw_cases[3][4] = { { 1, 1, 1, 1 }, { 256, 1, 1, 1 }, { 256, 256, 256, 256 } };
				for (uint32_t num_parts = 1u; num_parts <= 4u; num_parts++)
				{
					const uint8_t* pPart_src = (num_parts > 1u && !bs.m_parts[num_parts - 2u].empty())
						? bs.m_parts[num_parts - 2u][0].m_part : nullptr;
					if ((num_parts > 1u) && !pPart_src)
						continue;
					// Exact-sized heap allocation for pPart_map -> proves zero tail OOB reads on odd block sizes under ASAN!
					basisu::vector<uint8_t> part_heap;
					const uint8_t* pPart = nullptr;
					if (pPart_src)
					{
						part_heap.resize(n);
						memcpy(part_heap.data(), pPart_src, n);
						pPart = part_heap.data();
					}
					for (uint32_t is_srgb = 0; is_srgb <= 1u; is_srgb++)
					{
						for (uint32_t dp = 0; dp <= 1u; dp++)
						{
							const uint32_t ccs = next_u32() & 3u;
							for (uint32_t ci = 0; ci < 3u; ci++)
							{
								const uint64_t ref_e = pRef->m_eval_wsse_with_weights(
									n, num_parts, pPart, is_srgb != 0, dp != 0, ccs, ep8, w0, dp ? w1 : nullptr, src_u8, cw_cases[ci]);
								const uint64_t got_e = pSimd->m_eval_wsse_with_weights(
									n, num_parts, pPart, is_srgb != 0, dp != 0, ccs, ep8, w0, dp ? w1 : nullptr, src_u8, cw_cases[ci]);
								if (ref_e != got_e)
								{
									fprintf(stderr, "SIMD parity (%s): eval_wsse mismatch %ux%u P=%u srgb=%u dp=%u ci=%u (got=%llu ref=%llu)!\n",
										get_simd_isa_name(isa), bw, bh, num_parts, is_srgb, dp, ci,
										(unsigned long long)got_e, (unsigned long long)ref_e);
									return false;
								}
							}
						}
					}
				}

				// 4c. S1.4: compute_ideal_fullres_weights (Tier 1 bit-exact including NaN -> 0.0f and small num_grid=4,6!)
				{
					float ch_f[4][MAX_BLOCK_PIXELS_PAD];
					memset(ch_f, 0, sizeof(ch_f));
					for (uint32_t c = 0; c < 4u; c++)
						for (uint32_t i = 0; i < n; i++)
							ch_f[c][i] = (float)src_u8[c][i];
					ch_f[0][0] = std::numeric_limits<float>::quiet_NaN(); // verify NaN -> 0.0f parity

					float ep0_f[4][4] = {}, dir0[4][4] = {}, inv_l2[4] = {}, inv_d1[4] = {};
					for (uint32_t p = 0; p < 4u; p++)
					{
						for (uint32_t c = 0; c < 4u; c++)
						{
							ep0_f[p][c] = (float)ep8[p][c][0];
							dir0[p][c] = (float)(ep8[p][c][1] - ep8[p][c][0]);
						}
						inv_l2[p] = 64.0f / (1.0f + dir0[p][0]*dir0[p][0] + dir0[p][1]*dir0[p][1] + dir0[p][2]*dir0[p][2] + dir0[p][3]*dir0[p][3]);
						inv_d1[p] = (fabsf(dir0[p][3]) > 1e-3f) ? (64.0f / dir0[p][3]) : 0.0f;
					}
					const uint8_t* pPart4 = (!bs.m_parts[2].empty()) ? bs.m_parts[2][0].m_part : nullptr;
					const uint32_t test_ns[3] = { 4u, 6u, n };
					for (uint32_t tni = 0; tni < 3u; tni++)
					{
						const uint32_t tn = test_ns[tni];
						for (uint32_t np : { 1u, 4u })
						{
							if ((np == 4u) && ((tn < n) || !pPart4))
								continue;
							float r0[MAX_BLOCK_PIXELS], r1[MAX_BLOCK_PIXELS], g0[MAX_BLOCK_PIXELS], g1[MAX_BLOCK_PIXELS];
							pRef->m_compute_ideal_fullres_weights(tn, np, (np > 1u) ? pPart4 : nullptr, true, 3u, ep0_f, dir0, inv_l2, inv_d1, ch_f, r0, r1);
							pSimd->m_compute_ideal_fullres_weights(tn, np, (np > 1u) ? pPart4 : nullptr, true, 3u, ep0_f, dir0, inv_l2, inv_d1, ch_f, g0, g1);
							for (uint32_t i = 0; i < tn; i++)
							{
								if ((memcmp(&r0[i], &g0[i], sizeof(float)) != 0) || (memcmp(&r1[i], &g1[i], sizeof(float)) != 0))
								{
									fprintf(stderr, "SIMD parity (%s): compute_ideal_fullres_weights mismatch %ux%u tn=%u np=%u i=%u (%.7g/%.7g)!\n",
										get_simd_isa_name(isa), bw, bh, tn, np, i, g0[i], r0[i]);
									return false;
								}
							}
						}
					}
				}

				// 4d. S1.2: mp_weight_field_sweep (Tier 2 tight float tolerance)
				{
					float tf[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD], tt[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD], pw[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
					memset(tf, 0, sizeof(tf)); memset(tt, 0, sizeof(tt)); memset(pw, 0, sizeof(pw));
					for (uint32_t y = 0; y < bh; y++)
						for (uint32_t x = 0; x < bw; x++)
						{
							tf[y][x] = (float)(next_u32() & 1023u) * (1.0f / 1023.0f);
							tt[y][x] = (float)(next_u32() & 1023u) * (1.0f / 1023.0f);
							pw[y][x] = 1.0f + (float)(next_u32() & 255u);
						}
					float ref_ds[11][11] = {}, got_ds[11][11] = {};
					pRef->m_mp_weight_field_sweep(bw, bh, 64u, 0.01f, nullptr, bs.m_valid_grid_mask, tf, tt, pw,
						s_pinv1d, s_up1d_g0, s_up1d_g1, s_up1d_w0, s_up1d_w1, s_up1d_shuf4_g0, s_up1d_shuf4_g1, s_up1d_perm8_g0, s_up1d_perm8_g1, ref_ds);
					pSimd->m_mp_weight_field_sweep(bw, bh, 64u, 0.01f, nullptr, bs.m_valid_grid_mask, tf, tt, pw,
						s_pinv1d, s_up1d_g0, s_up1d_g1, s_up1d_w0, s_up1d_w1, s_up1d_shuf4_g0, s_up1d_shuf4_g1, s_up1d_perm8_g0, s_up1d_perm8_g1, got_ds);
					for (uint32_t gh = 2u; gh <= bh; gh++)
						for (uint32_t gw = 2u; gw <= bw; gw++)
						{
							const float d = fabsf(got_ds[gh - 2u][gw - 2u] - ref_ds[gh - 2u][gw - 2u]);
							const float tol = 1e-4f * maximum(1.0f, fabsf(ref_ds[gh - 2u][gw - 2u]));
							if (!std::isfinite(got_ds[gh - 2u][gw - 2u]) || (d > tol) ||
								(((isa == cSimdISASSE41) || (isa == cSimdISANEON)) && (memcmp(&got_ds[gh - 2u][gw - 2u], &ref_ds[gh - 2u][gw - 2u], sizeof(float)) != 0)))
							{
								fprintf(stderr, "SIMD parity (%s): mp_weight_field_sweep mismatch %ux%u/%ux%u (got=%.7g ref=%.7g)!\n",
									get_simd_isa_name(isa), bw, bh, gw, gh, got_ds[gh - 2u][gw - 2u], ref_ds[gh - 2u][gw - 2u]);
								return false;
							}
						}
				}

				// 4e. S1.3A/B/C: bilinear_ds_sep_sweep + nonsep_chol + pinv_downsample_rgba (Tier 2)
				{
					float xc_row[4][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
					float xc_aos[MAX_BLOCK_PIXELS][4];
					float ch_f[4][MAX_BLOCK_PIXELS_PAD];
					memset(xc_row, 0, sizeof(xc_row));
					memset(ch_f, 0, sizeof(ch_f));
					for (uint32_t c = 0; c < 4u; c++)
						for (uint32_t y = 0; y < bh; y++)
							for (uint32_t x = 0; x < bw; x++)
							{
								const float v = (float)src_u8[c][y * bw + x] - 127.5f;
								xc_row[c][y][x] = v;
								xc_aos[y * bw + x][c] = v;
								ch_f[c][y * bw + x] = (float)src_u8[c][y * bw + x];
							}
					const float cw_f[4] = { 2.0f, 3.0f, 1.0f, 4.0f };
					uint16_t sep_mask[11] = {};
					for (uint32_t gh = 2u; gh <= bh; gh++)
						for (uint32_t gw = 2u; gw <= bw; gw++)
							if (!((gw == bw) && (gh == bh)) && bs.get_geom(gw, gh))
								sep_mask[gw - 2u] |= (uint16_t)(1u << (gh - 2u));

					for (uint32_t nch_t : { 3u, 4u })
					{
						float xc_row_t[4][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
						float xc_aos_t[MAX_BLOCK_PIXELS][4];
						memcpy(xc_row_t, xc_row, sizeof(xc_row_t));
						memcpy(xc_aos_t, xc_aos, sizeof(xc_aos_t));
						if (nch_t == 3u)
						{
							memset(xc_row_t[3], 0, sizeof(xc_row_t[3]));
							for (uint32_t ti = 0; ti < n; ti++) xc_aos_t[ti][3] = 0.0f;
						}
						double ref_k[11][11] = {}, got_k[11][11] = {};
						pRef->m_bilinear_ds_sep_sweep(bw, bh, nch_t, cw_f, xc_row_t, sep_mask, s_orth1d, s_proj1d, ref_k);
						pSimd->m_bilinear_ds_sep_sweep(bw, bh, nch_t, cw_f, xc_row_t, sep_mask, s_orth1d, s_proj1d, got_k);
						for (uint32_t gh = 2u; gh <= bh; gh++)
							for (uint32_t gw = 2u; gw <= bw; gw++)
							{
								const double d = fabs(got_k[gh - 2u][gw - 2u] - ref_k[gh - 2u][gw - 2u]);
								const double tol = 1e-4 * maximum(1.0, fabs(ref_k[gh - 2u][gw - 2u]));
								if (!std::isfinite(got_k[gh - 2u][gw - 2u]) || (d > tol) ||
									(((isa == cSimdISASSE41) || (isa == cSimdISANEON)) && (memcmp(&got_k[gh - 2u][gw - 2u], &ref_k[gh - 2u][gw - 2u], sizeof(double)) != 0)))
								{
									fprintf(stderr, "SIMD parity (%s): bilinear_ds_sep_sweep mismatch %ux%u/%ux%u nch=%u (got=%.9g ref=%.9g)!\n",
										get_simd_isa_name(isa), bw, bh, gw, gh, nch_t, got_k[gh - 2u][gw - 2u], ref_k[gh - 2u][gw - 2u]);
									return false;
								}
							}

						for (uint32_t gh = 2u; gh <= bh; gh++)
						{
							for (uint32_t gw = 2u; gw <= bw; gw++)
							{
								const grid_geom_table* pG = bs.get_geom(gw, gh);
								if (!pG || !pG->m_valid) continue;
								if (pG->m_nonsep_infill && pG->m_has_mode)
								{
									const double r_ch = pRef->m_bilinear_ds_nonsep_chol(gw * gh, pG->m_chol_bw, nch_t, cw_f, xc_aos_t,
										pG->m_inf_ofs, pG->m_inf_texel, pG->m_inf_wf, &bs.m_chol_pool[pG->m_chol_ofs]);
									const double g_ch = pSimd->m_bilinear_ds_nonsep_chol(gw * gh, pG->m_chol_bw, nch_t, cw_f, xc_aos_t,
										pG->m_inf_ofs, pG->m_inf_texel, pG->m_inf_wf, &bs.m_chol_pool[pG->m_chol_ofs]);
									if (!std::isfinite(g_ch) || (fabs(g_ch - r_ch) > 1e-4 * maximum(1.0, fabs(r_ch))) ||
										(((isa == cSimdISASSE41) || (isa == cSimdISANEON)) && (memcmp(&g_ch, &r_ch, sizeof(double)) != 0)))
									{
										fprintf(stderr, "SIMD parity (%s): bilinear_ds_nonsep_chol mismatch %ux%u/%ux%u nch=%u!\n",
											get_simd_isa_name(isa), bw, bh, gw, gh, nch_t);
										return false;
									}
								}
								if ((gw == 2u) || (gw == bw - 1u) || (gh == 2u))
								{
									float r_ds[4][MAX_GRID_WEIGHTS], g_ds[4][MAX_GRID_WEIGHTS];
									pRef->m_pinv_downsample_rgba(bw, bh, gw, gh, nch_t, ch_f, r_ds, s_pinv1d[bw][gw], s_pinv1d[bh][gh]);
									pSimd->m_pinv_downsample_rgba(bw, bh, gw, gh, nch_t, ch_f, g_ds, s_pinv1d[bw][gw], s_pinv1d[bh][gh]);
									for (uint32_t c = 0; c < nch_t; c++)
										for (uint32_t gi = 0; gi < gw * gh; gi++)
											if ((fabsf(g_ds[c][gi] - r_ds[c][gi]) > 1e-3f) ||
												(((isa == cSimdISASSE41) || (isa == cSimdISANEON)) && (memcmp(&g_ds[c][gi], &r_ds[c][gi], sizeof(float)) != 0)))
											{
												fprintf(stderr, "SIMD parity (%s): pinv_downsample_rgba mismatch %ux%u/%ux%u nch=%u c=%u gi=%u (%.6g/%.6g)!\n",
													get_simd_isa_name(isa), bw, bh, gw, gh, nch_t, c, gi, g_ds[c][gi], r_ds[c][gi]);
												return false;
											}
								}
							}
						}
					}
				}
			}

			// 4b. Batch S2 kernel parity checks (Tier-1 bit-exact + Tier-2 bounded float)
			{
				// S2.1A: polish_weights_fullgrid (Tier-1 0-diff bit-exact across odd sizes, 1..4 parts, up to 32 levels & radius 4!)
				const uint32_t fg_sizes[5][2] = { {4,4}, {5,5}, {6,6}, {8,5}, {8,8} };
				for (uint32_t fi = 0; fi < 5u; fi++)
				{
					const uint32_t bw = fg_sizes[fi][0], bh = fg_sizes[fi][1], npix = bw * bh;
					const int bs_idx = astc_helpers::find_astc_block_size_index(bw, bh);
					assert(bs_idx >= 0);
					const block_size_tables& bs = get_block_size_tables((uint32_t)bs_idx);
					color_rgba src_px[MAX_BLOCK_PIXELS];
					for (uint32_t i = 0; i < npix; i++)
						src_px[i] = color_rgba((uint8_t)(next_u32() & 255u), (uint8_t)(next_u32() & 255u),
							(uint8_t)(next_u32() & 255u), (uint8_t)(next_u32() & 255u));
					int ep8[4][4][2];
					for (uint32_t p = 0; p < 4u; p++)
						for (uint32_t c = 0; c < 4u; c++)
						{
							ep8[p][c][0] = (int)(next_u32() & 255u);
							ep8[p][c][1] = (int)(next_u32() & 255u);
						}
					const uint32_t w_ranges[5] = { 11u, 7u, 2u, 5u, 4u }; // 32, 12, 4, 8, 6 levels (covers max ASTC 32-level range!)
					const uint32_t w_range = w_ranges[fi];
					const auto& wtab = astc_helpers::g_dequant_tables.get_weight_tab(w_range);
					const int nlev = (int)astc_helpers::get_ise_levels(w_range);

					const uint32_t cw_cases[3][4] = { {1,1,1,1}, {3,17,5,256}, {1,10000,2,500} };
					for (uint32_t cwi = 0; cwi < 3u; cwi++)
					{
						for (uint32_t dp = 0; dp < 2u; dp++)
						{
							if (dp && (npix * 2u > MAX_GRID_WEIGHTS)) continue;
							const uint32_t nparts = dp ? 1u : ((fi == 4u) ? 4u : ((fi == 3u) ? 3u : 2u));
							const uint8_t* pPart = (nparts > 1u && !bs.m_parts[nparts - 2u].empty()) ? bs.m_parts[nparts - 2u][0].m_part : nullptr;
							if ((nparts > 1u) && !pPart) continue;
							uint8_t w_ref[MAX_GRID_WEIGHTS], w_got[MAX_GRID_WEIGHTS];
							const uint32_t nw = npix * (dp ? 2u : 1u);
							for (uint32_t i = 0; i < nw; i++)
								w_ref[i] = w_got[i] = (uint8_t)(next_u32() % (uint32_t)nlev);
							uint64_t t_ref = 0, t_got = 0;
							const bool is_srgb = ((fi + cwi + dp) & 1u) != 0u;
							const int rad = (fi == 0u && cwi == 1u) ? 4 : ((cwi == 1u) ? 2 : 1);
							const bool ch_ref = pRef->m_polish_weights_fullgrid(
								npix, nparts, pPart, is_srgb, dp != 0u, (fi + cwi) & 3u, nlev,
								wtab.m_ISE_to_val.data(), wtab.m_ISE_to_rank.data(), wtab.m_rank_to_ISE.data(), wtab.m_val_to_ise.data(),
								ep8, &src_px[0].r, cw_cases[cwi], 2u, rad, w_ref, t_ref);
							const bool ch_got = pSimd->m_polish_weights_fullgrid(
								npix, nparts, pPart, is_srgb, dp != 0u, (fi + cwi) & 3u, nlev,
								wtab.m_ISE_to_val.data(), wtab.m_ISE_to_rank.data(), wtab.m_rank_to_ISE.data(), wtab.m_val_to_ise.data(),
								ep8, &src_px[0].r, cw_cases[cwi], 2u, rad, w_got, t_got);
							if ((ch_got != ch_ref) || (t_got != t_ref) || (memcmp(w_got, w_ref, nw) != 0))
							{
								fprintf(stderr, "SIMD parity (%s): polish_weights_fullgrid mismatch %ux%u cwi=%u dp=%u np=%u (ch=%d/%d tot=%llu/%llu)!\n",
									get_simd_isa_name(isa), bw, bh, cwi, dp, nparts, (int)ch_got, (int)ch_ref, (unsigned long long)t_got, (unsigned long long)t_ref);
								return false;
							}
						}
					}
				}

				// S2.1B: polish_weights_upsampled (Tier-1 0-diff bit-exact across odd sizes, 1..4 parts, 32-level & radius 4!)
				const uint32_t up_cases[5][4] = { {6,6, 4,4}, {8,8, 5,5}, {12,12, 6,6}, {10,5, 5,3}, {12,10, 4,4} };
				for (uint32_t ui = 0; ui < 5u; ui++)
				{
					const uint32_t bw = up_cases[ui][0], bh = up_cases[ui][1], gw = up_cases[ui][2], gh = up_cases[ui][3];
					const uint32_t npix = bw * bh, ng = gw * gh;
					const int bs_idx = astc_helpers::find_astc_block_size_index(bw, bh);
					assert(bs_idx >= 0);
					const block_size_tables& bs = get_block_size_tables((uint32_t)bs_idx);
					const grid_geom_table* pG = bs.get_geom(gw, gh);
					assert(pG && pG->m_valid);
					color_rgba src_px[MAX_BLOCK_PIXELS];
					for (uint32_t i = 0; i < npix; i++)
						src_px[i] = color_rgba((uint8_t)(next_u32() & 255u), (uint8_t)(next_u32() & 255u),
							(uint8_t)(next_u32() & 255u), (uint8_t)(next_u32() & 255u));
					int ep8[4][4][2];
					for (uint32_t p = 0; p < 4u; p++)
						for (uint32_t c = 0; c < 4u; c++)
						{
							ep8[p][c][0] = (int)(next_u32() & 255u);
							ep8[p][c][1] = (int)(next_u32() & 255u);
						}
					const uint32_t uw_range = (ui == 4u) ? 11u : 4u; // 32 levels on 12x10/4x4, 6 levels on others
					const auto& wtab = astc_helpers::g_dequant_tables.get_weight_tab(uw_range);
					const int nlev = (int)astc_helpers::get_ise_levels(uw_range);
					const uint32_t cw_cases[2][4] = { {1,1,1,1}, {4,19,7,64} };
					for (uint32_t cwi = 0; cwi < 2u; cwi++)
					{
						for (uint32_t dp = 0; dp < 2u; dp++)
						{
							if (dp && (ng * 2u > MAX_GRID_WEIGHTS)) continue;
							const uint32_t nparts = dp ? 1u : ((ui == 4u) ? 4u : ((ui == 3u) ? 3u : ((ui == 1u) ? 2u : 1u)));
							const uint8_t* pPart = (nparts > 1u && !bs.m_parts[nparts - 2u].empty()) ? bs.m_parts[nparts - 2u][0].m_part : nullptr;
							if ((nparts > 1u) && !pPart) continue;
							uint8_t w_ref[MAX_GRID_WEIGHTS], w_got[MAX_GRID_WEIGHTS];
							const uint32_t nw = ng * (dp ? 2u : 1u);
							for (uint32_t i = 0; i < nw; i++)
								w_ref[i] = w_got[i] = (uint8_t)(next_u32() % (uint32_t)nlev);
							uint64_t t_ref = 0, t_got = 0;
							const int rad = (ui == 4u && cwi == 0u) ? 4 : ((cwi == 0u) ? 2 : 1);
							const bool ch_ref = pRef->m_polish_weights_upsampled(
								npix, ng, nparts, pPart, (ui & 1u) != 0u, dp != 0u, (ui + cwi) & 3u, nlev,
								wtab.m_ISE_to_val.data(), wtab.m_ISE_to_rank.data(), wtab.m_rank_to_ISE.data(),
								ep8, &src_px[0].r, cw_cases[cwi],
								pG->m_inf_ofs, pG->m_inf_texel, pG->m_inf_w16, pG->m_grid_nbr_mask,
								2u, rad, w_ref, t_ref);
							const bool ch_got = pSimd->m_polish_weights_upsampled(
								npix, ng, nparts, pPart, (ui & 1u) != 0u, dp != 0u, (ui + cwi) & 3u, nlev,
								wtab.m_ISE_to_val.data(), wtab.m_ISE_to_rank.data(), wtab.m_rank_to_ISE.data(),
								ep8, &src_px[0].r, cw_cases[cwi],
								pG->m_inf_ofs, pG->m_inf_texel, pG->m_inf_w16, pG->m_grid_nbr_mask,
								2u, rad, w_got, t_got);
							if ((ch_got != ch_ref) || (t_got != t_ref) || (memcmp(w_got, w_ref, nw) != 0))
							{
								fprintf(stderr, "SIMD parity (%s): polish_weights_upsampled mismatch %ux%u/%ux%u cwi=%u dp=%u np=%u!\n",
									get_simd_isa_name(isa), bw, bh, gw, gh, cwi, dp, nparts);
								return false;
							}
						}
					}
				}

				// S2.2A: p2_hamming_scan (Tier-1 0-diff bit-exact across n<=64, 65..128, 129..144!)
				const uint32_t ham_sizes[3][2] = { {4,4}, {10,8}, {12,12} };
				for (uint32_t hi = 0; hi < 3u; hi++)
				{
					const uint32_t bw = ham_sizes[hi][0], bh = ham_sizes[hi][1], npix = bw * bh;
					const int bs_idx = astc_helpers::find_astc_block_size_index(bw, bh);
					assert(bs_idx >= 0);
					const block_size_tables& bs = get_block_size_tables((uint32_t)bs_idx);
					const uint32_t npats = (uint32_t)bs.m_parts[0].size();
					const bitmask192 des = bs.m_parts[0][npats / 3u].m_mask[0];
					uint8_t d_ref[NUM_PARTITION_PATTERNS + 32u], d_got[NUM_PARTITION_PATTERNS + 32u];
					memset(d_ref, 0xCC, sizeof(d_ref));
					memset(d_got, 0xCC, sizeof(d_got));
					const uint64_t* w0 = (npix <= 64u) ? bs.m_p2_mask0_lo.data() : bs.m_p2_mask0_w0.data();
					const uint64_t* w1 = (npix > 64u) ? bs.m_p2_mask0_w1.data() : nullptr;
					const uint64_t* w2 = (npix > 128u) ? bs.m_p2_mask0_w2.data() : nullptr;
					pRef->m_p2_hamming_scan(npats, npix, des.m[0], des.m[1], des.m[2], w0, w1, w2, d_ref);
					pSimd->m_p2_hamming_scan(npats, npix, des.m[0], des.m[1], des.m[2], w0, w1, w2, d_got);
					if (memcmp(d_ref, d_got, npats) != 0)
					{
						fprintf(stderr, "SIMD parity (%s): p2_hamming_scan mismatch on %ux%u!\n", get_simd_isa_name(isa), bw, bh);
						return false;
					}
				}

				// S2.2B: select_top_k_u8 (Tier-1 0-diff bit-exact, unpadded heap arrays for ASAN!)
				const uint32_t sel_lens[4] = { 17u, 63u, 100u, 1024u };
				const uint32_t sel_mds[5]  = { 8u, 15u, 32u, 72u, 255u };
				for (uint32_t li = 0; li < 4u; li++)
				{
					const uint32_t npats = sel_lens[li];
					basisu::vector<uint8_t> d_arr(npats); // exact-sized heap alloc -> catches any OOB read under ASAN!
					for (uint32_t mi = 0; mi < 5u; mi++)
					{
						const uint32_t md = sel_mds[mi];
						for (uint32_t i = 0; i < npats; i++)
							d_arr[i] = (uint8_t)(next_u32() % (md + 5u)); // includes values > md to test clamping!
						const uint32_t out_k = minimum<uint32_t>(npats, (li == 0u) ? 7u : 48u);
						basisu::vector<uint16_t> top_ref(out_k), top_got(out_k);
						pRef->m_select_top_k_u8(d_arr.data(), npats, md, out_k, top_ref.data());
						pSimd->m_select_top_k_u8(d_arr.data(), npats, md, out_k, top_got.data());
						if (memcmp(top_ref.data(), top_got.data(), sizeof(uint16_t) * out_k) != 0)
						{
							fprintf(stderr, "SIMD parity (%s): select_top_k_u8 mismatch len=%u md=%u!\n", get_simd_isa_name(isa), npats, md);
							return false;
						}
					}
				}

				// S2.3A: solve_1d_ls_moments (Tier-2, unpadded heap arrays for ASAN!)
				const uint32_t ls_lens[5] = { 8u, 13u, 16u, 37u, 144u };
				for (uint32_t li = 0; li < 5u; li++)
				{
					const uint32_t cnt = ls_lens[li];
					basisu::vector<float> y_arr(cnt), t_arr(cnt);
					for (uint32_t i = 0; i < cnt; i++)
					{
						y_arr[i] = (float)(next_u32() & 255u);
						t_arr[i] = (float)(next_u32() & 63u) * (1.0f / 64.0f);
					}
					double rMt, rMy, rMtt, rMty, rTmin, rTmax;
					double gMt, gMy, gMtt, gMty, gTmin, gTmax;
					pRef->m_solve_1d_ls_moments(y_arr.data(), t_arr.data(), cnt, rMt, rMy, rMtt, rMty, rTmin, rTmax);
					pSimd->m_solve_1d_ls_moments(y_arr.data(), t_arr.data(), cnt, gMt, gMy, gMtt, gMty, gTmin, gTmax);
					if ((fabs(gMt - rMt) > 1e-9 * maximum(1.0, fabs(rMt))) ||
						(fabs(gMy - rMy) > 1e-9 * maximum(1.0, fabs(rMy))) ||
						(fabs(gMtt - rMtt) > 1e-9 * maximum(1.0, fabs(rMtt))) ||
						(fabs(gMty - rMty) > 1e-9 * maximum(1.0, fabs(rMty))) ||
						(gTmin != rTmin) || (gTmax != rTmax) ||
						(((isa == cSimdISASSE41) || (isa == cSimdISANEON)) && (
							(memcmp(&gMt, &rMt, sizeof(double)) != 0) || (memcmp(&gMy, &rMy, sizeof(double)) != 0) ||
							(memcmp(&gMtt, &rMtt, sizeof(double)) != 0) || (memcmp(&gMty, &rMty, sizeof(double)) != 0) ||
							(memcmp(&gTmin, &rTmin, sizeof(double)) != 0) || (memcmp(&gTmax, &rTmax, sizeof(double)) != 0))))
					{
						fprintf(stderr, "SIMD parity (%s): solve_1d_ls_moments mismatch cnt=%u!\n", get_simd_isa_name(isa), cnt);
						return false;
					}
				}

				// S2.3B: solve_rgb_base_scale_ls (Tier-2 SSE parity + degenerate t_zero NaN check!)
				{
					float ch_bs[4][MAX_BLOCK_PIXELS_PAD];
					memset(ch_bs, 0, sizeof(ch_bs));
					float t0_bs[64], t1_bs[64], t_zero[16];
					for (uint32_t i = 0; i < 64u; i++)
					{
						for (uint32_t c = 0; c < 4u; c++)
							ch_bs[c][i] = (float)(next_u32() & 255u);
						t0_bs[i] = (float)(next_u32() & 63u) * (1.0f / 64.0f);
						t1_bs[i] = (float)(next_u32() & 63u) * (1.0f / 64.0f);
					}
					for (uint32_t i = 0; i < 16u; i++) t_zero[i] = 0.0f;
					const float cw_bs[4] = { 1.0f, 2.0f, 1.5f, 1.0f };

					// Degenerate t_zero check (must be finite, zero NaN!)
					float zlo[4], zhi[4];
					pSimd->m_solve_rgb_base_scale_ls(ch_bs, t_zero, nullptr, false, 0u, 16u, nullptr, cw_bs, zlo, zhi);
					for (uint32_t c = 0; c < 4u; c++)
						if (!std::isfinite(zlo[c]) || !std::isfinite(zhi[c]))
						{
							fprintf(stderr, "SIMD parity (%s): solve_rgb_base_scale_ls t_zero produced NaN/Inf!\n", get_simd_isa_name(isa));
							return false;
						}

					const uint32_t bs_counts[6] = { 5u, 7u, 13u, 17u, 37u, 64u };
					for (uint32_t ci = 0; ci < 6u; ci++)
					{
						const uint32_t cnt = bs_counts[ci];
						basisu::vector<uint8_t> idx_arr(cnt);
						for (uint32_t i = 0; i < cnt; i++)
							idx_arr[i] = (uint8_t)((i * 3u + 1u) % 64u);
						for (uint32_t use_idx = 0; use_idx < 2u; use_idx++)
						{
							const uint8_t* pIdx = use_idx ? idx_arr.data() : nullptr;
							for (uint32_t dp = 0; dp < 2u; dp++)
							{
								float rlo[4], rhi[4], glo[4], ghi[4];
								pRef->m_solve_rgb_base_scale_ls(ch_bs, t0_bs, dp ? t1_bs : nullptr, dp != 0u, 1u, cnt, pIdx, cw_bs, rlo, rhi);
								pSimd->m_solve_rgb_base_scale_ls(ch_bs, t0_bs, dp ? t1_bs : nullptr, dp != 0u, 1u, cnt, pIdx, cw_bs, glo, ghi);
								double sse_r = 0.0, sse_g = 0.0;
								for (uint32_t i = 0; i < cnt; i++)
								{
									const uint32_t k = pIdx ? (uint32_t)pIdx[i] : i;
									for (uint32_t c = 0; c < 3u; c++)
									{
										const double tk = (dp && (c == 1u)) ? (double)t1_bs[k] : (double)t0_bs[k];
										const double dr = ((1.0 - tk) * rlo[c] + tk * rhi[c]) - (double)ch_bs[c][k];
										const double dg = ((1.0 - tk) * glo[c] + tk * ghi[c]) - (double)ch_bs[c][k];
										sse_r += (double)cw_bs[c] * dr * dr;
										sse_g += (double)cw_bs[c] * dg * dg;
									}
								}
								if (!std::isfinite(sse_g) || (fabs(sse_g - sse_r) > 1e-2 * maximum(1.0, sse_r)) ||
									(((isa == cSimdISASSE41) || (isa == cSimdISANEON)) && ((memcmp(glo, rlo, sizeof(glo)) != 0) || (memcmp(ghi, rhi, sizeof(ghi)) != 0))))
								{
									fprintf(stderr, "SIMD parity (%s): solve_rgb_base_scale_ls SSE mismatch cnt=%u idx=%u dp=%u (got=%.6f ref=%.6f)!\n",
										get_simd_isa_name(isa), cnt, use_idx, dp, sse_g, sse_r);
									return false;
								}
							}
						}
					}
				}

				// S2.3C: eval_grid_wsse (Tier-2, unpadded pT0/pT1 for ASAN!)
				const uint32_t gw_lens[5] = { 4u, 9u, 16u, 25u, 64u };
				float gch_t[4][MAX_BLOCK_PIXELS_PAD];
				memset(gch_t, 0, sizeof(gch_t));
				for (uint32_t c = 0; c < 4u; c++)
					for (uint32_t i = 0; i < 64u; i++)
						gch_t[c][i] = (float)(next_u32() & 255u);
				const float e0_t[4] = { 12.0f, 34.0f, 56.0f, 78.0f };
				const float ed_t[4] = { 120.0f, -20.0f, 180.0f, 90.0f };
				const float cw_t[4] = { 1.0f, 3.0f, 2.0f, 4.0f };
				for (uint32_t li = 0; li < 5u; li++)
				{
					const uint32_t ng = gw_lens[li];
					basisu::vector<float> t0_g(ng), t1_g(ng);
					for (uint32_t i = 0; i < ng; i++)
					{
						t0_g[i] = (float)(next_u32() & 63u) * (1.0f / 64.0f);
						t1_g[i] = (float)(next_u32() & 63u) * (1.0f / 64.0f);
					}
					for (uint32_t dp = 0; dp < 2u; dp++)
						for (uint32_t fl = 0; fl < 2u; fl++)
						{
							const float r_e = pRef->m_eval_grid_wsse(ng, gch_t, t0_g.data(), dp ? t1_g.data() : nullptr, dp != 0u, 2u, fl != 0u, e0_t, ed_t, cw_t);
							const float g_e = pSimd->m_eval_grid_wsse(ng, gch_t, t0_g.data(), dp ? t1_g.data() : nullptr, dp != 0u, 2u, fl != 0u, e0_t, ed_t, cw_t);
							if (!std::isfinite(g_e) || (fabsf(g_e - r_e) > 1e-4f * maximum(1.0f, fabsf(r_e))) ||
								(((isa == cSimdISASSE41) || (isa == cSimdISANEON)) && (memcmp(&g_e, &r_e, sizeof(float)) != 0)))
							{
								fprintf(stderr, "SIMD parity (%s): eval_grid_wsse mismatch ng=%u dp=%u fl=%u (got=%.6g ref=%.6g)!\n",
									get_simd_isa_name(isa), ng, dp, fl, g_e, r_e);
								return false;
							}
						}
				}

				// S3.1: sym4x4_principal_eig (well-separated, near-degenerate, double-root, identity, rank-1, with & without pOut_eig2)
				{
					auto build_psd4 = [&](uint32_t kind, double out_m[4][4])
					{
						memset(out_m, 0, sizeof(double) * 16u);
						if (kind == 0u) // identity (4-fold degenerate)
						{
							for (uint32_t i = 0; i < 4u; i++) out_m[i][i] = 1.0;
						}
						else if (kind == 1u) // diagonal distinct
						{
							out_m[0][0] = 0.25; out_m[1][1] = 1.0; out_m[2][2] = 0.6; out_m[3][3] = 0.1;
						}
						else if (kind == 2u) // rank-1
						{
							const double v[4] = { 0.3, -0.7, 0.5, 0.4 };
							for (uint32_t r = 0; r < 4u; r++)
								for (uint32_t c = 0; c < 4u; c++)
									out_m[r][c] = v[r] * v[c];
						}
						else if (kind == 3u) // exact double top root
						{
							const double v1[4] = { 0.5, 0.5, 0.5, 0.5 };
							const double v2[4] = { 0.5, -0.5, 0.5, -0.5 };
							for (uint32_t r = 0; r < 4u; r++)
								for (uint32_t c = 0; c < 4u; c++)
									out_m[r][c] = v1[r] * v1[c] + v2[r] * v2[c] + ((r == c) ? 0.05 : 0.0);
						}
						else if (kind == 4u) // near-degenerate (1.0 vs 0.999999)
						{
							const double v1[4] = { 0.6, 0.8, 0.0, 0.0 };
							const double v2[4] = { -0.8, 0.6, 0.0, 0.0 };
							for (uint32_t r = 0; r < 4u; r++)
								for (uint32_t c = 0; c < 4u; c++)
									out_m[r][c] = v1[r] * v1[c] + 0.999999 * v2[r] * v2[c] + ((r == c) ? 0.01 : 0.0);
						}
						else // general random PSD A = sum_k x_k x_k^T normalized by max_diag
						{
							for (uint32_t s = 0; s < 6u; s++)
							{
								double x[4];
								for (uint32_t c = 0; c < 4u; c++)
									x[c] = ((double)(int32_t)(next_u32() & 255u) - 127.5) * (1.0 / 128.0);
								for (uint32_t r = 0; r < 4u; r++)
									for (uint32_t c = 0; c < 4u; c++)
										out_m[r][c] += x[r] * x[c];
							}
						}
						double md = 0.0;
						for (uint32_t i = 0; i < 4u; i++)
							if (out_m[i][i] > md) md = out_m[i][i];
						if (md > 0.0)
							for (uint32_t r = 0; r < 4u; r++)
								for (uint32_t c = 0; c < 4u; c++)
									out_m[r][c] /= md;
					};

					auto rayleigh4 = [](const double m[4][4], const double v[4]) -> double
					{
						double s = 0.0;
						for (uint32_t r = 0; r < 4u; r++)
							for (uint32_t c = 0; c < 4u; c++)
								s += v[r] * m[r][c] * v[c];
						return s;
					};

					for (uint32_t ki = 0; ki < 16u; ki++)
					{
						double m[4][4];
						build_psd4(ki, m);
						for (uint32_t need2 = 0; need2 < 2u; need2++)
						{
							double ref1[4], ref2[4], got1[4], got2[4];
							pRef->m_sym4x4_principal_eig(m, ref1, need2 ? ref2 : nullptr);
							pSimd->m_sym4x4_principal_eig(m, got1, need2 ? got2 : nullptr);

							const double nrm = sqrt(got1[0] * got1[0] + got1[1] * got1[1] + got1[2] * got1[2] + got1[3] * got1[3]);
							const double lam_r = rayleigh4(m, ref1);
							const double lam_g = rayleigh4(m, got1);
							double res2 = 0.0;
							for (uint32_t r = 0; r < 4u; r++)
							{
								double av = 0.0;
								for (uint32_t c = 0; c < 4u; c++) av += m[r][c] * got1[c];
								const double d = av - lam_g * got1[r];
								res2 += d * d;
							}
							if (!std::isfinite(nrm) || (fabs(nrm - 1.0) > 1e-6) ||
								(fabs(lam_g - lam_r) > 1e-6 * maximum(1.0, fabs(lam_r))) ||
								(sqrt(res2) > 1e-5 * maximum(1.0, fabs(lam_g))) ||
								(((isa == cSimdISASSE41) || (isa == cSimdISANEON)) && (memcmp(got1, ref1, sizeof(got1)) != 0)))
							{
								fprintf(stderr, "SIMD parity (%s): sym4x4_principal_eig failed ki=%u need2=%u (nrm=%.8f lam_g=%.8f lam_r=%.8f res=%.3e)!\n",
									get_simd_isa_name(isa), ki, need2, nrm, lam_g, lam_r, sqrt(res2));
								return false;
							}
							if (need2)
							{
								const double dot12 = fabs(got1[0] * got2[0] + got1[1] * got2[1] + got1[2] * got2[2] + got1[3] * got2[3]);
								const double l2_r = rayleigh4(m, ref2);
								const double l2_g = rayleigh4(m, got2);
								if ((dot12 > 1e-6) || (fabs(l2_g - l2_r) > 1e-6 * maximum(1.0, fabs(l2_r))) ||
									(((isa == cSimdISASSE41) || (isa == cSimdISANEON)) && (memcmp(got2, ref2, sizeof(got2)) != 0)))
								{
									fprintf(stderr, "SIMD parity (%s): sym4x4_principal_eig eig2 mismatch ki=%u (dot12=%.3e l2_g=%.8f l2_r=%.8f)!\n",
										get_simd_isa_name(isa), ki, dot12, l2_g, l2_r);
									return false;
								}
							}
						}
					}
				}

				// S3.2: sym3x3_max_eig_f_x4 (general, diagonal, zero, rank-1, scaled)
				{
					for (uint32_t ti = 0; ti < 8u; ti++)
					{
						float c00[4], c01[4], c02[4], c11[4], c12[4], c22[4];
						for (uint32_t j = 0; j < 4u; j++)
						{
							if ((ti == 0u) && (j == 0u)) // zero matrix
							{
								c00[j] = c01[j] = c02[j] = c11[j] = c12[j] = c22[j] = 0.0f;
							}
							else if ((ti == 0u) && (j == 1u)) // pure diagonal
							{
								c00[j] = 5.0f; c11[j] = 17.0f; c22[j] = 3.0f; c01[j] = c02[j] = c12[j] = 0.0f;
							}
							else if ((ti == 0u) && (j == 2u)) // scalar multiple of identity
							{
								c00[j] = c11[j] = c22[j] = 42.0f; c01[j] = c02[j] = c12[j] = 0.0f;
							}
							else if ((ti == 0u) && (j == 3u)) // exact double top root (r == -1, df == 0 <= 1e-6f)
							{
								// 10*(v1 v1^T + v2 v2^T) + 1*v3 v3^T with non-zero off-diagonals
								// v3 = (1,1,1)/sqrt(3) -> 10*I - 9*(1/3)*J = 7 on diag, -3 on off-diag (eigs = 10, 10, 1)
								c00[j] = c11[j] = c22[j] = 7.0f; c01[j] = c02[j] = c12[j] = -3.0f;
							}
							else // random PSD 3x3
							{
								float m[3][3] = {};
								for (uint32_t s = 0; s < 4u; s++)
								{
									float x[3];
									for (uint32_t c = 0; c < 3u; c++)
										x[c] = (float)((int32_t)(next_u32() & 255u) - 128) * 0.5f;
									for (uint32_t r = 0; r < 3u; r++)
										for (uint32_t c = 0; c < 3u; c++)
											m[r][c] += x[r] * x[c];
								}
								c00[j] = m[0][0]; c01[j] = m[0][1]; c02[j] = m[0][2];
								c11[j] = m[1][1]; c12[j] = m[1][2]; c22[j] = m[2][2];
							}
						}
						float l_ref[4], l_got[4];
						pRef->m_sym3x3_max_eig_f_x4(c00, c01, c02, c11, c12, c22, l_ref);
						pSimd->m_sym3x3_max_eig_f_x4(c00, c01, c02, c11, c12, c22, l_got);
						for (uint32_t j = 0; j < 4u; j++)
						{
							if (!std::isfinite(l_got[j]) || (fabsf(l_got[j] - l_ref[j]) > 1e-4f * maximum(1.0f, fabsf(l_ref[j]))) ||
								(((isa == cSimdISASSE41) || (isa == cSimdISANEON)) && (memcmp(&l_got[j], &l_ref[j], sizeof(float)) != 0)))
							{
								fprintf(stderr, "SIMD parity (%s): sym3x3_max_eig_f_x4 mismatch ti=%u lane=%u (got=%.6g ref=%.6g)!\n",
									get_simd_isa_name(isa), ti, j, l_got[j], l_ref[j]);
								return false;
							}
						}
					}
				}

				// S3.3A: analyze_block_pixels (Tier-1 0-diff bit-exact, exact-sized heap buffer for ASAN!)
				{
					const uint32_t ab_lens[11] = { 0u, 7u, 15u, 16u, 20u, 25u, 36u, 40u, 64u, 100u, 144u };
					for (uint32_t li = 0; li < 11u; li++)
					{
						const uint32_t npix = ab_lens[li];
						basisu::vector<uint8_t> rgba(npix * 4u);
						for (uint32_t mode = 0; mode < 3u; mode++)
						{
							for (uint32_t i = 0; i < npix; i++)
							{
								if (mode == 0u) // pure grayscale, opaque
								{
									const uint8_t y = (uint8_t)(next_u32() & 255u);
									rgba[i * 4u + 0u] = y; rgba[i * 4u + 1u] = y; rgba[i * 4u + 2u] = y; rgba[i * 4u + 3u] = 255u;
								}
								else if (mode == 1u) // full RGBA random
								{
									for (uint32_t c = 0; c < 4u; c++) rgba[i * 4u + c] = (uint8_t)(next_u32() & 255u);
								}
								else // 0/255 extreme corners (stress max moments)
								{
									for (uint32_t c = 0; c < 4u; c++) rgba[i * 4u + c] = (next_u32() & 1u) ? 255u : 0u;
								}
							}
							float r_ch[4][MAX_BLOCK_PIXELS_PAD], g_ch[4][MAX_BLOCK_PIXELS_PAD];
							uint8_t r_u8[4][MAX_BLOCK_PIXELS_PAD], g_u8[4][MAX_BLOCK_PIXELS_PAD];
							memset(r_ch, 0x5A, sizeof(r_ch)); memset(g_ch, 0xA5, sizeof(g_ch));
							memset(r_u8, 0x5A, sizeof(r_u8)); memset(g_u8, 0xA5, sizeof(g_u8));
							uint32_t r_m1[4], g_m1[4], r_m2[4][4], g_m2[4][4];
							uint8_t r_mn[4], g_mn[4], r_mx[4], g_mx[4];
							bool r_luma = false, g_luma = false, r_alpha = false, g_alpha = false;
							pRef->m_analyze_block_pixels(npix, rgba.data(), r_ch, r_u8, r_m1, r_m2, r_mn, r_mx, r_luma, r_alpha);
							pSimd->m_analyze_block_pixels(npix, rgba.data(), g_ch, g_u8, g_m1, g_m2, g_mn, g_mx, g_luma, g_alpha);
							if ((memcmp(r_ch, g_ch, sizeof(r_ch)) != 0) ||
								(memcmp(r_u8, g_u8, sizeof(r_u8)) != 0) ||
								(memcmp(r_m1, g_m1, sizeof(r_m1)) != 0) ||
								(memcmp(r_m2, g_m2, sizeof(r_m2)) != 0) ||
								(memcmp(r_mn, g_mn, sizeof(r_mn)) != 0) ||
								(memcmp(r_mx, g_mx, sizeof(r_mx)) != 0) ||
								(r_luma != g_luma) || (r_alpha != g_alpha))
							{
								fprintf(stderr, "SIMD parity (%s): analyze_block_pixels mismatch npix=%u mode=%u!\n",
									get_simd_isa_name(isa), npix, mode);
								return false;
							}
						}
					}
				}

				// S3.3B & S3.3C: shared_cov4_moments & pca_project_minmax (tail poisoned with NaN to prove zero OOB reads!)
				{
					const uint32_t cov_lens[10] = { 8u, 9u, 13u, 15u, 16u, 25u, 30u, 31u, 37u, 64u };
					const float qnan = std::numeric_limits<float>::quiet_NaN();
					for (uint32_t li = 0; li < 10u; li++)
					{
						const uint32_t cnt = cov_lens[li];
						float ch_buf[4][MAX_BLOCK_PIXELS_PAD];
						for (uint32_t c = 0; c < 4u; c++)
						{
							for (uint32_t k = 0; k < cnt; k++)
								ch_buf[c][k] = (float)(next_u32() & 255u) + (float)(next_u32() & 7u) * (1.0f / 7.0f) + 0.1f;
							for (uint32_t k = cnt; k < MAX_BLOCK_PIXELS_PAD; k++)
								ch_buf[c][k] = qnan;
						}
						const double anchor[4] = { (double)ch_buf[0][0], (double)ch_buf[1][0], (double)ch_buf[2][0], (double)ch_buf[3][0] };
						double rM1[4], gM1[4], rM2[4][4], gM2[4][4];
						pRef->m_shared_cov4_moments(ch_buf, cnt, anchor, rM1, rM2);
						pSimd->m_shared_cov4_moments(ch_buf, cnt, anchor, gM1, gM2);
						for (uint32_t r = 0; r < 4u; r++)
						{
							if (!std::isfinite(gM1[r]) || (fabs(gM1[r] - rM1[r]) > 1e-9 * maximum(1.0, fabs(rM1[r]))) ||
								(((isa == cSimdISASSE41) || (isa == cSimdISANEON)) && (memcmp(&gM1[r], &rM1[r], sizeof(double)) != 0)))
							{
								fprintf(stderr, "SIMD parity (%s): shared_cov4_moments M1 mismatch cnt=%u r=%u!\n",
									get_simd_isa_name(isa), cnt, r);
								return false;
							}
							for (uint32_t c = 0; c < 4u; c++)
							{
								if (!std::isfinite(gM2[r][c]) || (fabs(gM2[r][c] - rM2[r][c]) > 1e-9 * maximum(1.0, fabs(rM2[r][c]))) ||
									(((isa == cSimdISASSE41) || (isa == cSimdISANEON)) && (memcmp(&gM2[r][c], &rM2[r][c], sizeof(double)) != 0)))
								{
									fprintf(stderr, "SIMD parity (%s): shared_cov4_moments M2 mismatch cnt=%u (%u,%u)!\n",
										get_simd_isa_name(isa), cnt, r, c);
									return false;
								}
							}
						}

						const float we[4] = { 0.45f, -0.62f, 0.31f, -0.55f };
						const uint32_t act_sets[3][4] = { { 1u, 2u, 0u, 0u }, { 0u, 2u, 3u, 0u }, { 0u, 1u, 2u, 3u } };
						const uint32_t num_acts[3] = { 2u, 3u, 4u };
						for (uint32_t ai = 0; ai < 3u; ai++)
						{
							float r_mn = 0.0f, r_mx = 0.0f, g_mn = 0.0f, g_mx = 0.0f;
							pRef->m_pca_project_minmax(ch_buf, cnt, num_acts[ai], act_sets[ai], we, r_mn, r_mx);
							pSimd->m_pca_project_minmax(ch_buf, cnt, num_acts[ai], act_sets[ai], we, g_mn, g_mx);
							if (!std::isfinite(g_mn) || !std::isfinite(g_mx) ||
								(fabsf(g_mn - r_mn) > 1e-4f * maximum(1.0f, fabsf(r_mn))) ||
								(fabsf(g_mx - r_mx) > 1e-4f * maximum(1.0f, fabsf(r_mx))) ||
								(((isa == cSimdISASSE41) || (isa == cSimdISANEON)) && ((memcmp(&g_mn, &r_mn, sizeof(float)) != 0) || (memcmp(&g_mx, &r_mx, sizeof(float)) != 0))))
							{
								fprintf(stderr, "SIMD parity (%s): pca_project_minmax mismatch cnt=%u num_act=%u (got=[%.6g,%.6g] ref=[%.6g,%.6g])!\n",
									get_simd_isa_name(isa), cnt, num_acts[ai], g_mn, g_mx, r_mn, r_mx);
								return false;
							}
						}
					}

					// Signed-zero (-0.0f/+0.0f) & NaN bit-exact parity regressions for 4-wide SSE4.1 & ARM64 NEON
					// (catches FMINNM/FMAXNM vs SSE MINPS/MAXPS sign-bit and NaN divergences!).
					if ((isa == cSimdISASSE41) || (isa == cSimdISANEON))
					{
						// 1. solve_1d_ls_moments: mixed -0.0f / +0.0f in both lane orders, odd tail counts, and NaN in 2nd operand
						const float ls_t_cases[6][8] = {
							{ -0.0f,  0.0f, -0.0f,  0.0f, -0.0f,  0.0f, -0.0f,  0.0f },
							{  0.0f, -0.0f,  0.0f, -0.0f,  0.0f, -0.0f,  0.0f, -0.0f },
							{ -0.0f, -0.0f,  0.0f,  0.0f, -0.0f,  0.0f,  0.0f, -0.0f },
							{  0.0f,  0.0f, -0.0f, -0.0f,  0.0f, -0.0f, -0.0f,  0.0f },
							{  1.0f,  2.0f,  qnan,  4.0f,  0.5f,  3.0f,  2.5f,  1.5f },
							{  1.0f,  2.0f,  3.0f,  qnan,  0.5f,  3.0f,  2.5f,  1.5f }
						};
						const float ls_y_case[8] = { 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f };
						const uint32_t ls_sz_counts[3] = { 4u, 5u, 7u };
						for (uint32_t ci = 0; ci < 6u; ci++)
						{
							const bool has_nan = (ci >= 4u);
							for (uint32_t si = 0; si < 3u; si++)
							{
								const uint32_t cnt = ls_sz_counts[si];
								double rMt, rMy, rMtt, rMty, rTmin, rTmax;
								double gMt, gMy, gMtt, gMty, gTmin, gTmax;
								pRef->m_solve_1d_ls_moments(ls_y_case, ls_t_cases[ci], cnt, rMt, rMy, rMtt, rMty, rTmin, rTmax);
								pSimd->m_solve_1d_ls_moments(ls_y_case, ls_t_cases[ci], cnt, gMt, gMy, gMtt, gMty, gTmin, gTmax);
								const bool tmin_ok = (std::isnan(gTmin) && std::isnan(rTmin)) || (memcmp(&gTmin, &rTmin, sizeof(double)) == 0);
								const bool tmax_ok = (std::isnan(gTmax) && std::isnan(rTmax)) || (memcmp(&gTmax, &rTmax, sizeof(double)) == 0);
								if (!tmin_ok || !tmax_ok ||
									(!has_nan && ((memcmp(&gMt, &rMt, sizeof(double)) != 0) || (memcmp(&gMy, &rMy, sizeof(double)) != 0) ||
									(memcmp(&gMtt, &rMtt, sizeof(double)) != 0) || (memcmp(&gMty, &rMty, sizeof(double)) != 0))))
								{
									fprintf(stderr, "SIMD parity (%s): solve_1d_ls_moments signed-zero/NaN mismatch case=%u cnt=%u!\n",
										get_simd_isa_name(isa), ci, cnt);
									return false;
								}
							}
						}

						// 2. sym3x3_max_eig_f_x4: diagonal-only signed-zero & NaN in 2nd operand of inner max(c11, c22)
						{
							const float c00_s[4] = {  0.0f, -0.0f, -0.0f,  2.0f };
							const float c11_s[4] = { -0.0f,  0.0f, -0.0f,  5.0f };
							const float c22_s[4] = { -0.0f, -0.0f,  0.0f,  qnan };
							const float z4[4]    = {  0.0f,  0.0f,  0.0f,  0.0f };
							float l_ref[4], l_got[4];
							pRef->m_sym3x3_max_eig_f_x4(c00_s, z4, z4, c11_s, z4, c22_s, l_ref);
							pSimd->m_sym3x3_max_eig_f_x4(c00_s, z4, z4, c11_s, z4, c22_s, l_got);
							if ((memcmp(l_got, l_ref, sizeof(float) * 3u) != 0) || !std::isnan(l_got[3]) || !std::isnan(l_ref[3]) ||
								(memcmp(&l_got[3], &l_ref[3], sizeof(float)) != 0))
							{
								fprintf(stderr, "SIMD parity (%s): sym3x3_max_eig_f_x4 signed-zero/NaN mismatch!\n",
									get_simd_isa_name(isa));
								return false;
							}
						}

						// 3. pca_project_minmax: signed-zero (-0.0f/+0.0f) loop & horizontal reduction + NaN lane
						{
							const float sz_pats[5][8] = {
								{  0.0f, -0.0f,  0.0f, -0.0f,  0.0f, -0.0f,  0.0f, -0.0f },
								{ -0.0f,  0.0f, -0.0f,  0.0f, -0.0f,  0.0f, -0.0f,  0.0f },
								{ -0.0f, -0.0f, -0.0f, -0.0f,  0.0f,  0.0f,  0.0f,  0.0f },
								{  0.0f,  0.0f,  0.0f,  0.0f, -0.0f, -0.0f, -0.0f, -0.0f },
								{  1.0f,  2.0f,  qnan,  4.0f, -3.0f,  qnan,  5.0f,  0.0f }
							};
							const uint32_t act_sets_sz[3][4] = { { 0u, 1u, 0u, 0u }, { 0u, 1u, 2u, 0u }, { 0u, 1u, 2u, 3u } };
							const uint32_t num_acts_sz[3] = { 2u, 3u, 4u };
							// Use -0.0f weights on zeroed secondary channels so (-0.0f) + (-0.0f) preserves -0.0f
							// while (+0.0f) + (-0.0f) preserves +0.0f under IEEE-754 RNE across num_act = 2, 3, 4.
							const float we_sz[4] = { 1.0f, -0.0f, -0.0f, -0.0f };
							const uint32_t cnts_sz[3] = { 4u, 7u, 8u };
							for (uint32_t pi = 0; pi < 5u; pi++)
							{
								float ch_sz[4][MAX_BLOCK_PIXELS_PAD];
								memset(ch_sz, 0, sizeof(ch_sz));
								for (uint32_t k = 0; k < 8u; k++)
									ch_sz[0][k] = sz_pats[pi][k];
								for (uint32_t ci = 0; ci < 3u; ci++)
								{
									for (uint32_t ai = 0; ai < 3u; ai++)
									{
										float r_mn = 0.0f, r_mx = 0.0f, g_mn = 0.0f, g_mx = 0.0f;
										pRef->m_pca_project_minmax(ch_sz, cnts_sz[ci], num_acts_sz[ai], act_sets_sz[ai], we_sz, r_mn, r_mx);
										pSimd->m_pca_project_minmax(ch_sz, cnts_sz[ci], num_acts_sz[ai], act_sets_sz[ai], we_sz, g_mn, g_mx);
										if ((memcmp(&g_mn, &r_mn, sizeof(float)) != 0) || (memcmp(&g_mx, &r_mx, sizeof(float)) != 0))
										{
											fprintf(stderr, "SIMD parity (%s): pca_project_minmax signed-zero/NaN mismatch pat=%u cnt=%u num_act=%u!\n",
												get_simd_isa_name(isa), pi, cnts_sz[ci], num_acts_sz[ai]);
											return false;
										}
									}
								}
							}
						}
					}
				}
			}

			// 5. End-to-end compress_block parity across diverse block sizes (including odd sizes!)
			const uint32_t e2e_sizes[6][2] = { {4,4}, {5,5}, {6,6}, {8,5}, {8,8}, {12,12} };
			for (uint32_t si = 0; si < 6u; si++)
			{
				const uint32_t bw = e2e_sizes[si][0], bh = e2e_sizes[si][1];
				color_rgba px[MAX_BLOCK_PIXELS];
				for (uint32_t i = 0; i < bw * bh; i++)
					px[i] = color_rgba((uint8_t)(next_u32() & 255u), (uint8_t)(next_u32() & 255u),
						(uint8_t)(next_u32() & 255u), (si & 1u) ? (uint8_t)(next_u32() & 255u) : 255u);

				for (uint32_t mode = 0; mode < 3u; mode++)
				{
					encode_params ep_ref, ep_simd;
					ep_ref.init(bw, bh, 2);
					if (mode == 1u)
					{
						ep_ref.m_decode_mode = astc_helpers::cDecodeModeLDR8;
						ep_ref.m_chan_weights[0] = 3u; ep_ref.m_chan_weights[1] = 6u; ep_ref.m_chan_weights[2] = 1u; ep_ref.m_chan_weights[3] = 4u;
					}
					else if (mode == 2u)
					{
						ep_ref.m_xuastc_ldr_subset_only = true;
						ep_ref.m_max_candidates = 8u;
					}
					ep_ref.m_simd_isa = cSimdISAScalarEmu;
					ep_simd = ep_ref;
					ep_simd.m_simd_isa = isa;

					block_encode_result r_ref, r_simd;
					for (uint32_t k = 0; k < (uint32_t)cSimdISACount; k++)
						s_astcg_simd_dispatch_calls[k].store(0, std::memory_order_relaxed);
					const bool ok_ref = compress_block(ep_ref, px, r_ref);
					const uint64_t ref_sc_hits = s_astcg_simd_dispatch_calls[(uint32_t)cSimdISAScalarEmu].load(std::memory_order_relaxed);
					const uint64_t ref_si_hits = s_astcg_simd_dispatch_calls[(uint32_t)isa].load(std::memory_order_relaxed);

					for (uint32_t k = 0; k < (uint32_t)cSimdISACount; k++)
						s_astcg_simd_dispatch_calls[k].store(0, std::memory_order_relaxed);
					const bool ok_simd = compress_block(ep_simd, px, r_simd);
					const uint64_t simd_sc_hits = s_astcg_simd_dispatch_calls[(uint32_t)cSimdISAScalarEmu].load(std::memory_order_relaxed);
					const uint64_t simd_si_hits = s_astcg_simd_dispatch_calls[(uint32_t)isa].load(std::memory_order_relaxed);

					if (!ok_ref || !ok_simd)
					{
						fprintf(stderr, "SIMD parity (%s): compress_block failed on %ux%u mode=%u!\n", get_simd_isa_name(isa), bw, bh, mode);
						return false;
					}
					if ((ref_sc_hits == 0) || (ref_si_hits != 0) || (simd_sc_hits != 0) || (simd_si_hits == 0))
					{
						fprintf(stderr, "SIMD parity (%s): compress_block dispatch hook mismatch on %ux%u mode=%u (ref sc=%llu si=%llu, simd sc=%llu si=%llu)!\n",
							get_simd_isa_name(isa), bw, bh, mode,
							(unsigned long long)ref_sc_hits, (unsigned long long)ref_si_hits,
							(unsigned long long)simd_sc_hits, (unsigned long long)simd_si_hits);
						return false;
					}
					const double rel = fabs(r_simd.m_wsse - r_ref.m_wsse) / maximum(1.0, r_ref.m_wsse);
					if (!std::isfinite(r_simd.m_wsse) || (rel > 5e-3) ||
						(((isa == cSimdISASSE41) || (isa == cSimdISANEON)) && ((r_simd.m_wsse != r_ref.m_wsse) || (memcmp(&r_simd.m_phys_block, &r_ref.m_phys_block, sizeof(r_ref.m_phys_block)) != 0))))
					{
						fprintf(stderr, "SIMD parity (%s): compress_block WSSE diverged on %ux%u mode=%u (simd=%.3f ref=%.3f)!\n",
							get_simd_isa_name(isa), bw, bh, mode, r_simd.m_wsse, r_ref.m_wsse);
						return false;
					}
				}
			}

			// 6. Regression test: 6x6 grayscale ramp + transpose at effort 0 (catastrophic-cancellation near-tie between 2x6 and 6x2 grids)
			for (uint32_t transp = 0; transp < 2u; transp++)
			{
				color_rgba px[36];
				for (uint32_t y = 0; y < 6u; y++)
				{
					for (uint32_t x = 0; x < 6u; x++)
					{
						const uint32_t rx = transp ? y : x;
						const uint32_t ry = transp ? x : y;
						const uint8_t v = (uint8_t)((137u * rx) / 5u + (118u * ry) / 5u);
						px[y * 6u + x] = color_rgba(v, v, v, 255u);
					}
				}
				encode_params ep_ref, ep_simd;
				ep_ref.init(6u, 6u, 0u);
				ep_ref.m_decode_mode = astc_helpers::cDecodeModeSRGB8;
				ep_ref.m_simd_isa = cSimdISAScalarEmu;
				ep_simd = ep_ref;
				ep_simd.m_simd_isa = isa;

				block_encode_result r_ref, r_simd;
				if (!compress_block(ep_ref, px, r_ref) || !compress_block(ep_simd, px, r_simd))
				{
					fprintf(stderr, "SIMD parity (%s): 6x6 ramp (transp=%u) compress_block failed!\n", get_simd_isa_name(isa), transp);
					return false;
				}
				color_rgba dec_px[36];
				if (!astc_helpers::decode_block(r_simd.m_log_block, dec_px, 6u, 6u, astc_helpers::cDecodeModeSRGB8))
				{
					fprintf(stderr, "SIMD parity (%s): 6x6 ramp (transp=%u) decode_block failed!\n", get_simd_isa_name(isa), transp);
					return false;
				}
				double dec_wsse = 0.0;
				for (uint32_t i = 0; i < 36u; i++)
				{
					for (uint32_t c = 0; c < 4u; c++)
					{
						const double d = (double)dec_px[i][c] - (double)px[i][c];
						dec_wsse += d * d;
					}
				}
				if ((fabs(dec_wsse - r_simd.m_wsse) > 1e-6) || (r_simd.m_wsse > r_ref.m_wsse + 1e-6) ||
					(((isa == cSimdISASSE41) || (isa == cSimdISANEON)) && ((r_simd.m_wsse != r_ref.m_wsse) || (memcmp(&r_simd.m_phys_block, &r_ref.m_phys_block, sizeof(r_ref.m_phys_block)) != 0))))
				{
					fprintf(stderr, "SIMD parity (%s): 6x6 ramp (transp=%u) effort-0 regression (simd=%.3f dec=%.3f ref=%.3f)!\n",
						get_simd_isa_name(isa), transp, r_simd.m_wsse, dec_wsse, r_ref.m_wsse);
					return false;
				}
			}
		}

		// Fail closed: every compiled-in SIMD ISA supported by this host MUST have been exercised above (0-iteration loop cannot silently pass).
		{
			cpu_caps fresh_caps;
			detect_cpu_caps(fresh_caps);
#if BASISU_ASTCG_HAS_SSE41
			if ((fresh_caps.m_has_sse41 || g_cpu_supports_sse41) && ((tested_isa_mask & (1u << (uint32_t)cSimdISASSE41)) == 0u))
			{
				fprintf(stderr, "SIMD parity: compiled SSE4.1 path was expected on this host (caps=%d g_cpu=%d) but never exercised!\n",
					(int)fresh_caps.m_has_sse41, (int)g_cpu_supports_sse41);
				return false;
			}
#endif
#if BASISU_ASTCG_HAS_AVX2
			if (fresh_caps.m_has_avx2 && ((tested_isa_mask & (1u << (uint32_t)cSimdISAAVX2)) == 0u))
			{
				fprintf(stderr, "SIMD parity: compiled AVX2 path was expected on this host but never exercised!\n");
				return false;
			}
#endif
#if BASISU_ASTCG_HAS_NEON
			if ((tested_isa_mask & (1u << (uint32_t)cSimdISANEON)) == 0u)
			{
				fprintf(stderr, "SIMD parity: compiled NEON path was expected on this host but never exercised!\n");
				return false;
			}
#endif
			if ((tested_isa_mask & (1u << (uint32_t)cSimdISAScalar1x)) == 0u)
			{
				fprintf(stderr, "SIMD parity: cSimdISAScalar1x path was expected on every host but never exercised!\n");
				return false;
			}
			(void)fresh_caps;
			(void)tested_isa_mask;
		}

		// 7. Pure x86 CPUID bit-masking unit test (verifies AVX2 requires full x86-64-v3 / MSVC /arch:AVX2 envelope)
		{
			x86_cpuid_raw full_v3;
			full_v3.m_max_basic_leaf = 7u;
			full_v3.m_leaf1_edx = (1u << 25) | (1u << 26); // SSE, SSE2
			full_v3.m_leaf1_ecx = (1u << 0) | (1u << 9) | (1u << 12) | (1u << 19) | (1u << 20) |
			                      (1u << 22) | (1u << 23) | (1u << 27) | (1u << 28) | (1u << 29);
			full_v3.m_leaf7_ebx = (1u << 3) | (1u << 5) | (1u << 8); // BMI1, AVX2, BMI2
			full_v3.m_max_ext_leaf = 0x80000001u;
			full_v3.m_ext1_ecx = (1u << 5); // LZCNT
			full_v3.m_xcr0 = 0x6ULL;        // XMM + YMM OS state

			cpu_caps c_ok;
			eval_x86_cpu_caps(full_v3, c_ok);
			if (!c_ok.m_has_sse41 || !c_ok.m_has_avx2 || !c_ok.m_has_popcnt)
			{
				fprintf(stderr, "CPUID unit test: full x86-64-v3 mask failed!\n");
				return false;
			}

			// Clearing any single AVX2 / x86-64-v3 companion bit must disable AVX2 while preserving SSE4.1 fallback.
			const uint32_t ecx1_avx2_bits[] = { 12u, 20u, 22u, 23u, 27u, 28u, 29u }; // FMA, SSE4.2, MOVBE, POPCNT, OSXSAVE, AVX, F16C
			for (uint32_t bi = 0; bi < sizeof(ecx1_avx2_bits) / sizeof(ecx1_avx2_bits[0]); bi++)
			{
				x86_cpuid_raw m = full_v3;
				m.m_leaf1_ecx &= ~(1u << ecx1_avx2_bits[bi]);
				cpu_caps c;
				eval_x86_cpu_caps(m, c);
				if (!c.m_has_sse41 || c.m_has_avx2)
				{
					fprintf(stderr, "CPUID unit test: clearing leaf1 ECX bit %u did not safely fall back to SSE4.1!\n", ecx1_avx2_bits[bi]);
					return false;
				}
			}
			const uint32_t ebx7_avx2_bits[] = { 3u, 5u, 8u }; // BMI1, AVX2, BMI2
			for (uint32_t bi = 0; bi < sizeof(ebx7_avx2_bits) / sizeof(ebx7_avx2_bits[0]); bi++)
			{
				x86_cpuid_raw m = full_v3;
				m.m_leaf7_ebx &= ~(1u << ebx7_avx2_bits[bi]);
				cpu_caps c;
				eval_x86_cpu_caps(m, c);
				if (!c.m_has_sse41 || c.m_has_avx2)
				{
					fprintf(stderr, "CPUID unit test: clearing leaf7 EBX bit %u did not safely fall back to SSE4.1!\n", ebx7_avx2_bits[bi]);
					return false;
				}
			}
			// Clearing LZCNT, max_ext_leaf, max_basic_leaf, or either XCR0 bit must disable AVX2.
			for (uint32_t ci = 0; ci < 5u; ci++)
			{
				x86_cpuid_raw m = full_v3;
				if (ci == 0u) m.m_ext1_ecx &= ~(1u << 5);
				else if (ci == 1u) m.m_max_ext_leaf = 0x80000000u;
				else if (ci == 2u) m.m_max_basic_leaf = 6u;
				else if (ci == 3u) m.m_xcr0 = 0x2ULL; // missing YMM
				else m.m_xcr0 = 0x4ULL;               // missing XMM
				cpu_caps c;
				eval_x86_cpu_caps(m, c);
				if (!c.m_has_sse41 || c.m_has_avx2)
				{
					fprintf(stderr, "CPUID unit test: mask case %u did not safely fall back to SSE4.1!\n", ci);
					return false;
				}
			}
			// Clearing SSE4.1 must disable both SSE4.1 and AVX2.
			{
				x86_cpuid_raw m = full_v3;
				m.m_leaf1_ecx &= ~(1u << 19);
				cpu_caps c;
				eval_x86_cpu_caps(m, c);
				if (c.m_has_sse41 || c.m_has_avx2)
				{
					fprintf(stderr, "CPUID unit test: clearing SSE4.1 did not disable SSE4.1+AVX2!\n");
					return false;
				}
			}
		}

		// 8. Dedicated nullptr / poisoned pPart_map hardening & parity test across ALL backends
		//    (Scalar, SSE4.1, AVX2, NEON). Catches Clang 19/20 -march=native AVX-512 masked-load
		//    NULL faults in `(num_parts > 1u) ? pPart_map[i] : 0u` loops and verifies num_parts == 1
		//    never reads garbage from a non-zero pPart_map.
		{
			uint8_t poison_part[MAX_BLOCK_PIXELS_PAD];
			memset(poison_part, 3, sizeof(poison_part));

			uint8_t src_u8[4][MAX_BLOCK_PIXELS_PAD];
			color_rgba src_px[MAX_BLOCK_PIXELS];
			float ch_f[4][MAX_BLOCK_PIXELS_PAD];
			uint8_t w0_u8[MAX_BLOCK_PIXELS_PAD], w1_u8[MAX_BLOCK_PIXELS_PAD];
			memset(src_u8, 0, sizeof(src_u8));
			memset(ch_f, 0, sizeof(ch_f));
			memset(w0_u8, 0, sizeof(w0_u8));
			memset(w1_u8, 0, sizeof(w1_u8));
			for (uint32_t i = 0; i < MAX_BLOCK_PIXELS; i++)
			{
				const uint8_t r = (uint8_t)(next_u32() & 255u);
				const uint8_t g = (uint8_t)(next_u32() & 255u);
				const uint8_t b = (uint8_t)(next_u32() & 255u);
				const uint8_t a = (uint8_t)(next_u32() & 255u);
				src_px[i] = color_rgba(r, g, b, a);
				src_u8[0][i] = r; src_u8[1][i] = g; src_u8[2][i] = b; src_u8[3][i] = a;
				ch_f[0][i] = (float)r; ch_f[1][i] = (float)g; ch_f[2][i] = (float)b; ch_f[3][i] = (float)a;
				w0_u8[i] = (uint8_t)(next_u32() % 65u);
				w1_u8[i] = (uint8_t)(next_u32() % 65u);
			}

			// Make subset 3 endpoints wildly distinct from subset 0 so any accidental read of poison_part fails immediately.
			int ep8[MAX_PARTITIONS][4][2] = {};
			for (uint32_t c = 0; c < 4u; c++)
			{
				ep8[0][c][0] = 16 + (int)(c * 17u);
				ep8[0][c][1] = 220 - (int)(c * 13u);
				ep8[1][c][0] = 90 + (int)(c * 7u);
				ep8[1][c][1] = 140 + (int)(c * 9u);
				ep8[2][c][0] = 40;
				ep8[2][c][1] = 60;
				ep8[3][c][0] = 245;
				ep8[3][c][1] = 5;
			}
			const float cw_f[4] = { 2.0f, 3.0f, 1.0f, 4.0f };
			const uint32_t cw_cases[2][4] = { { 1u, 1u, 1u, 1u }, { 2u, 3u, 1u, 4u } };

			float ep0_f[4][4] = {}, dir0[4][4] = {}, inv_l2[4] = {}, inv_d1[4] = {};
			for (uint32_t p = 0; p < 4u; p++)
			{
				float l2 = 0.0f;
				for (uint32_t c = 0; c < 4u; c++)
				{
					ep0_f[p][c] = (float)ep8[p][c][0];
					const float d = (float)(ep8[p][c][1] - ep8[p][c][0]);
					dir0[p][c] = (c == 3u) ? 0.0f : (d * cw_f[c]);
					if (c != 3u) l2 += d * d * cw_f[c];
				}
				inv_l2[p] = (l2 > EPS_SMALL) ? (64.0f / l2) : 0.0f;
				const float d1 = (float)(ep8[p][3][1] - ep8[p][3][0]);
				inv_d1[p] = (fabsf(d1) > EPS_SMALL) ? (64.0f / d1) : 0.0f;
			}

			const simd_isa all_isas[5] = { cSimdISAScalarEmu, cSimdISASSE41, cSimdISAAVX2, cSimdISANEON, cSimdISAScalar1x };
			const uint32_t test_counts[11] = { 1u, 3u, 4u, 6u, 7u, 8u, 15u, 16u, 25u, 36u, 144u };
			const uint32_t fg_sizes[4][2] = { { 4u, 4u }, { 5u, 5u }, { 6u, 6u }, { 8u, 5u } };
			const uint32_t up_cases[4][4] = { { 6u, 6u, 4u, 4u }, { 8u, 8u, 5u, 5u }, { 10u, 5u, 5u, 3u }, { 12u, 12u, 6u, 6u } };

			for (simd_isa isa : all_isas)
			{
				if (!is_simd_isa_supported(isa))
					continue;
				const simd::dispatch_table* pD = get_dispatch_table(isa);

				// 8a. eval_wsse_with_weights: num_parts == 1 (nullptr / zero / poison) and num_parts == 2 (nullptr / zero)
				for (uint32_t n : test_counts)
				{
					for (uint32_t is_srgb = 0; is_srgb <= 1u; is_srgb++)
					{
						for (uint32_t dp = 0; dp <= 1u; dp++)
						{
							for (uint32_t ci = 0; ci < 2u; ci++)
							{
								const uint64_t ref_p1 = pRef->m_eval_wsse_with_weights(
									n, 1u, simd::s_zero_part_map, is_srgb != 0u, dp != 0u, 3u, ep8, w0_u8, dp ? w1_u8 : nullptr, src_u8, cw_cases[ci]);
								const uint64_t got_zero = pD->m_eval_wsse_with_weights(
									n, 1u, simd::s_zero_part_map, is_srgb != 0u, dp != 0u, 3u, ep8, w0_u8, dp ? w1_u8 : nullptr, src_u8, cw_cases[ci]);
								const uint64_t got_null = pD->m_eval_wsse_with_weights(
									n, 1u, nullptr, is_srgb != 0u, dp != 0u, 3u, ep8, w0_u8, dp ? w1_u8 : nullptr, src_u8, cw_cases[ci]);
								const uint64_t got_pois = pD->m_eval_wsse_with_weights(
									n, 1u, poison_part, is_srgb != 0u, dp != 0u, 3u, ep8, w0_u8, dp ? w1_u8 : nullptr, src_u8, cw_cases[ci]);
								const uint64_t got_p2_null = pD->m_eval_wsse_with_weights(
									n, 2u, nullptr, is_srgb != 0u, dp != 0u, 3u, ep8, w0_u8, dp ? w1_u8 : nullptr, src_u8, cw_cases[ci]);
								if ((got_zero != ref_p1) || (got_null != ref_p1) || (got_pois != ref_p1) || (got_p2_null != ref_p1))
								{
									fprintf(stderr, "pPart_map harden (%s): eval_wsse mismatch n=%u srgb=%u dp=%u ci=%u!\n",
										get_simd_isa_name(isa), n, is_srgb, dp, ci);
									return false;
								}
							}
						}
					}
				}

				// 8b. compute_ideal_fullres_weights: both direct dispatch and top-level wrapper
				for (uint32_t n : test_counts)
				{
					for (uint32_t dp = 0; dp <= 1u; dp++)
					{
						float ref_w0[MAX_BLOCK_PIXELS], ref_w1[MAX_BLOCK_PIXELS];
						float g0_null[MAX_BLOCK_PIXELS], g1_null[MAX_BLOCK_PIXELS];
						float g0_pois[MAX_BLOCK_PIXELS], g1_pois[MAX_BLOCK_PIXELS];
						float g0_p2null[MAX_BLOCK_PIXELS], g1_p2null[MAX_BLOCK_PIXELS];
						float w0_wrap_ref[MAX_BLOCK_PIXELS], w1_wrap_ref[MAX_BLOCK_PIXELS];
						float w0_wrap_null[MAX_BLOCK_PIXELS], w1_wrap_null[MAX_BLOCK_PIXELS];
						float w0_wrap_pois[MAX_BLOCK_PIXELS], w1_wrap_pois[MAX_BLOCK_PIXELS];
						memset(ref_w0, 0, sizeof(ref_w0)); memset(ref_w1, 0, sizeof(ref_w1));
						memset(g0_null, 0, sizeof(g0_null)); memset(g1_null, 0, sizeof(g1_null));
						memset(g0_pois, 0, sizeof(g0_pois)); memset(g1_pois, 0, sizeof(g1_pois));
						memset(g0_p2null, 0, sizeof(g0_p2null)); memset(g1_p2null, 0, sizeof(g1_p2null));
						memset(w0_wrap_ref, 0, sizeof(w0_wrap_ref)); memset(w1_wrap_ref, 0, sizeof(w1_wrap_ref));
						memset(w0_wrap_null, 0, sizeof(w0_wrap_null)); memset(w1_wrap_null, 0, sizeof(w1_wrap_null));
						memset(w0_wrap_pois, 0, sizeof(w0_wrap_pois)); memset(w1_wrap_pois, 0, sizeof(w1_wrap_pois));

						pRef->m_compute_ideal_fullres_weights(n, 1u, simd::s_zero_part_map, dp != 0u, 3u, ep0_f, dir0, inv_l2, inv_d1, ch_f, ref_w0, dp ? ref_w1 : nullptr);
						pD->m_compute_ideal_fullres_weights(n, 1u, nullptr, dp != 0u, 3u, ep0_f, dir0, inv_l2, inv_d1, ch_f, g0_null, dp ? g1_null : nullptr);
						pD->m_compute_ideal_fullres_weights(n, 1u, poison_part, dp != 0u, 3u, ep0_f, dir0, inv_l2, inv_d1, ch_f, g0_pois, dp ? g1_pois : nullptr);
						pD->m_compute_ideal_fullres_weights(n, 2u, nullptr, dp != 0u, 3u, ep0_f, dir0, inv_l2, inv_d1, ch_f, g0_p2null, dp ? g1_p2null : nullptr);

						compute_ideal_fullres_weights(n, 1u, simd::s_zero_part_map, dp != 0u, 3u, ep8, ch_f, cw_f, w0_wrap_ref, dp ? w1_wrap_ref : nullptr, pRef);
						compute_ideal_fullres_weights(n, 1u, nullptr, dp != 0u, 3u, ep8, ch_f, cw_f, w0_wrap_null, dp ? w1_wrap_null : nullptr, pD);
						compute_ideal_fullres_weights(n, 1u, poison_part, dp != 0u, 3u, ep8, ch_f, cw_f, w0_wrap_pois, dp ? w1_wrap_pois : nullptr, pD);

						const size_t nbytes = (size_t)n * sizeof(float);
						if ((memcmp(ref_w0, g0_null, nbytes) != 0) || (memcmp(ref_w0, g0_pois, nbytes) != 0) ||
							(memcmp(ref_w0, g0_p2null, nbytes) != 0) ||
							(dp && ((memcmp(ref_w1, g1_null, nbytes) != 0) || (memcmp(ref_w1, g1_pois, nbytes) != 0) ||
								(memcmp(ref_w1, g1_p2null, nbytes) != 0))) ||
							(memcmp(w0_wrap_ref, w0_wrap_null, nbytes) != 0) || (memcmp(w0_wrap_ref, w0_wrap_pois, nbytes) != 0) ||
							(dp && ((memcmp(w1_wrap_ref, w1_wrap_null, nbytes) != 0) || (memcmp(w1_wrap_ref, w1_wrap_pois, nbytes) != 0))))
						{
							fprintf(stderr, "pPart_map harden (%s): compute_ideal_fullres_weights mismatch n=%u dp=%u!\n",
								get_simd_isa_name(isa), n, dp);
							return false;
						}
					}
				}

				// 8c. polish_weights_fullgrid: num_parts == 1 (nullptr / zero / poison) and num_parts == 2 (nullptr)
				{
					const auto& wtab = astc_helpers::g_dequant_tables.get_weight_tab(7u); // 12 levels
					const int nlev = (int)astc_helpers::get_ise_levels(7u);
					for (uint32_t fi = 0; fi < 4u; fi++)
					{
						const uint32_t npix = fg_sizes[fi][0] * fg_sizes[fi][1];
						for (uint32_t dp = 0; dp <= 1u; dp++)
						{
							if (dp && (npix * 2u > MAX_GRID_WEIGHTS))
								continue;
							const uint32_t nw = npix * (dp ? 2u : 1u);
							uint8_t w_init[MAX_GRID_WEIGHTS];
							for (uint32_t i = 0; i < nw; i++)
								w_init[i] = (uint8_t)(next_u32() % (uint32_t)nlev);
							for (uint32_t ci = 0; ci < 2u; ci++)
							{
								const bool is_srgb = ((fi + dp + ci) & 1u) != 0u;
								uint8_t w_ref[MAX_GRID_WEIGHTS], w_null[MAX_GRID_WEIGHTS], w_pois[MAX_GRID_WEIGHTS], w_p2n[MAX_GRID_WEIGHTS];
								memcpy(w_ref, w_init, nw); memcpy(w_null, w_init, nw);
								memcpy(w_pois, w_init, nw); memcpy(w_p2n, w_init, nw);
								uint64_t t_ref = 0, t_null = 0, t_pois = 0, t_p2n = 0;
								const bool c_ref = pRef->m_polish_weights_fullgrid(
									npix, 1u, simd::s_zero_part_map, is_srgb, dp != 0u, 3u, nlev,
									wtab.m_ISE_to_val.data(), wtab.m_ISE_to_rank.data(), wtab.m_rank_to_ISE.data(), wtab.m_val_to_ise.data(),
									ep8, &src_px[0].r, cw_cases[ci], 2u, 2, w_ref, t_ref);
								const bool c_null = pD->m_polish_weights_fullgrid(
									npix, 1u, nullptr, is_srgb, dp != 0u, 3u, nlev,
									wtab.m_ISE_to_val.data(), wtab.m_ISE_to_rank.data(), wtab.m_rank_to_ISE.data(), wtab.m_val_to_ise.data(),
									ep8, &src_px[0].r, cw_cases[ci], 2u, 2, w_null, t_null);
								const bool c_pois = pD->m_polish_weights_fullgrid(
									npix, 1u, poison_part, is_srgb, dp != 0u, 3u, nlev,
									wtab.m_ISE_to_val.data(), wtab.m_ISE_to_rank.data(), wtab.m_rank_to_ISE.data(), wtab.m_val_to_ise.data(),
									ep8, &src_px[0].r, cw_cases[ci], 2u, 2, w_pois, t_pois);
								const bool c_p2n = pD->m_polish_weights_fullgrid(
									npix, 2u, nullptr, is_srgb, dp != 0u, 3u, nlev,
									wtab.m_ISE_to_val.data(), wtab.m_ISE_to_rank.data(), wtab.m_rank_to_ISE.data(), wtab.m_val_to_ise.data(),
									ep8, &src_px[0].r, cw_cases[ci], 2u, 2, w_p2n, t_p2n);
								if ((c_null != c_ref) || (t_null != t_ref) || (memcmp(w_null, w_ref, nw) != 0) ||
									(c_pois != c_ref) || (t_pois != t_ref) || (memcmp(w_pois, w_ref, nw) != 0) ||
									(c_p2n != c_ref) || (t_p2n != t_ref) || (memcmp(w_p2n, w_ref, nw) != 0))
								{
									fprintf(stderr, "pPart_map harden (%s): polish_weights_fullgrid mismatch fi=%u dp=%u ci=%u!\n",
										get_simd_isa_name(isa), fi, dp, ci);
									return false;
								}
							}
						}
					}
				}

				// 8d. polish_weights_upsampled: num_parts == 1 (nullptr / zero / poison) and num_parts == 2 (nullptr)
				{
					const auto& wtab = astc_helpers::g_dequant_tables.get_weight_tab(4u); // 6 levels
					const int nlev = (int)astc_helpers::get_ise_levels(4u);
					for (uint32_t ui = 0; ui < 4u; ui++)
					{
						const uint32_t bw = up_cases[ui][0], bh = up_cases[ui][1], gw = up_cases[ui][2], gh = up_cases[ui][3];
						const uint32_t npix = bw * bh, ng = gw * gh;
						const int bs_idx = astc_helpers::find_astc_block_size_index(bw, bh);
						assert(bs_idx >= 0);
						const block_size_tables& bs = get_block_size_tables((uint32_t)bs_idx);
						const grid_geom_table* pG = bs.get_geom(gw, gh);
						assert(pG && pG->m_valid);
						for (uint32_t dp = 0; dp <= 1u; dp++)
						{
							if (dp && (ng * 2u > MAX_GRID_WEIGHTS))
								continue;
							const uint32_t nw = ng * (dp ? 2u : 1u);
							uint8_t w_init[MAX_GRID_WEIGHTS];
							for (uint32_t i = 0; i < nw; i++)
								w_init[i] = (uint8_t)(next_u32() % (uint32_t)nlev);
							for (uint32_t ci = 0; ci < 2u; ci++)
							{
								const bool is_srgb = ((ui + dp + ci) & 1u) != 0u;
								uint8_t w_ref[MAX_GRID_WEIGHTS], w_null[MAX_GRID_WEIGHTS], w_pois[MAX_GRID_WEIGHTS], w_p2n[MAX_GRID_WEIGHTS];
								memcpy(w_ref, w_init, nw); memcpy(w_null, w_init, nw);
								memcpy(w_pois, w_init, nw); memcpy(w_p2n, w_init, nw);
								uint64_t t_ref = 0, t_null = 0, t_pois = 0, t_p2n = 0;
								const bool c_ref = pRef->m_polish_weights_upsampled(
									npix, ng, 1u, simd::s_zero_part_map, is_srgb, dp != 0u, 3u, nlev,
									wtab.m_ISE_to_val.data(), wtab.m_ISE_to_rank.data(), wtab.m_rank_to_ISE.data(),
									ep8, &src_px[0].r, cw_cases[ci],
									pG->m_inf_ofs, pG->m_inf_texel, pG->m_inf_w16, pG->m_grid_nbr_mask,
									2u, 2, w_ref, t_ref);
								const bool c_null = pD->m_polish_weights_upsampled(
									npix, ng, 1u, nullptr, is_srgb, dp != 0u, 3u, nlev,
									wtab.m_ISE_to_val.data(), wtab.m_ISE_to_rank.data(), wtab.m_rank_to_ISE.data(),
									ep8, &src_px[0].r, cw_cases[ci],
									pG->m_inf_ofs, pG->m_inf_texel, pG->m_inf_w16, pG->m_grid_nbr_mask,
									2u, 2, w_null, t_null);
								const bool c_pois = pD->m_polish_weights_upsampled(
									npix, ng, 1u, poison_part, is_srgb, dp != 0u, 3u, nlev,
									wtab.m_ISE_to_val.data(), wtab.m_ISE_to_rank.data(), wtab.m_rank_to_ISE.data(),
									ep8, &src_px[0].r, cw_cases[ci],
									pG->m_inf_ofs, pG->m_inf_texel, pG->m_inf_w16, pG->m_grid_nbr_mask,
									2u, 2, w_pois, t_pois);
								const bool c_p2n = pD->m_polish_weights_upsampled(
									npix, ng, 2u, nullptr, is_srgb, dp != 0u, 3u, nlev,
									wtab.m_ISE_to_val.data(), wtab.m_ISE_to_rank.data(), wtab.m_rank_to_ISE.data(),
									ep8, &src_px[0].r, cw_cases[ci],
									pG->m_inf_ofs, pG->m_inf_texel, pG->m_inf_w16, pG->m_grid_nbr_mask,
									2u, 2, w_p2n, t_p2n);
								if ((c_null != c_ref) || (t_null != t_ref) || (memcmp(w_null, w_ref, nw) != 0) ||
									(c_pois != c_ref) || (t_pois != t_ref) || (memcmp(w_pois, w_ref, nw) != 0) ||
									(c_p2n != c_ref) || (t_p2n != t_ref) || (memcmp(w_p2n, w_ref, nw) != 0))
								{
									fprintf(stderr, "pPart_map harden (%s): polish_weights_upsampled mismatch ui=%u dp=%u ci=%u!\n",
										get_simd_isa_name(isa), ui, dp, ci);
									return false;
								}
							}
						}
					}
				}
			}
		}

		return true;
	}
#endif // BASISU_ASTCG_ENABLE_SELF_TESTS

} // namespace astcg
} // namespace basisu
