// File: basisu_astc_ldr_gencode.h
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
// "astcg": Full 2D ASTC LDR encoder (superset of the XUASTC LDR subset).
// Supports all 14 standard 2D ASTC block sizes, all 10 LDR CEMs (0, 1, 4, 5, 6, 8, 9, 10, 12, 13),
// 1-4 partitions, heterogeneous/mixed per-partition CEMs, single- and multi-partition (1-3 subset)
// dual-plane, LDR8 and SRGB8 decode modes, and integer RGBA channel weights in [1, 256].
#pragma once

#include "basisu_enc.h"
#include "../transcoder/basisu_astc_helpers.h"

namespace basisu
{
namespace astcg
{
	const uint32_t MIN_EFFORT = 0;
	const uint32_t MAX_EFFORT = 10;
	const uint32_t DEFAULT_EFFORT = 5;

	const uint32_t MIN_CHAN_WEIGHT = 1;
	const uint32_t MAX_CHAN_WEIGHT = 256;
	const uint32_t MAX_BLOCK_CANDIDATES = 64;

	// Deduplication strategy when collecting optional top-K block candidates (encode_params::m_max_candidates > 0).
	enum candidate_dedup_mode : uint8_t
	{
		// Default (recommended for DCT/LZ RDO): keep at most 1 best-WSSE candidate per distinct ASTC mode
		// (solid flag, num_partitions, dual_plane, CCS, weight grid WxH, weight ISE range, suboptimal flag, per-subset CEMs).
		// Prevents endpoint polish / angular alignment from filling all K slots with near-identical copies of one mode.
		cCandDedupMode  = 0,
		// Keep distinct packed 128-bit physical blocks (allows multiple partition seeds / endpoints sharing the same mode).
		cCandDedupExact = 1
	};

	// Optional circular-mean (angular-sum) weight alignment mode for improving weight-to-endpoint lattice fit.
	enum angular_align_mode : uint8_t
	{
		cAngularAlignDisabled = 0,    // Off (zero overhead)
		cAngularAlignWinnerBasic = 1, // Isolated mode: winner-only, 1-subset, single-plane, fixed CEM 8/12, [0, 1] bounds
		cAngularAlignEnabled = 2,     // Default: Pareto-optimal effort-budgeted angular-sum alignment (off at effort 0, active at efforts 1-10)
		cAngularAlignRangeOnly = 3    // Matched-budget control: observed/quantile range trials without circular phase estimation
	};

	// Default total transient peak candidate memory budget for compress_image() (row staging + flattened CSR output).
	// Default: 2 GiB on 64-bit builds (<= 1 GiB flattened), 512 MiB on 32-bit/WASM32 builds (<= 256 MiB flattened).
	static constexpr uint64_t DEFAULT_MAX_IMAGE_CANDIDATES_BYTES = (sizeof(size_t) >= 8u)
		? (2048ULL * 1024ULL * 1024ULL)
		: (512ULL * 1024ULL * 1024ULL);

	// SIMD kernel backend selection enum passed via encode_params::m_simd_isa (isolates CPUID from encoder kernels).
	// Default (cSimdISAAuto with m_allow_non_deterministic=false) ALWAYS selects a 4-wide backend:
	//   - x86/x64 / Emscripten WASM SIMD128: cSimdISASSE41 (4-wide SSE4.1)
	//   - ARM64:                             cSimdISANEON (4-wide NEON)
	//   - Scalar / -no_simd / RISC-V / WASM: cSimdISAScalarEmu (4-wide SSE4.1-emulated scalar)
	// All three 4-wide backends are tested bit-exact identical across platforms, compilers, STLs, and -no_simd.
	// Optional faster non-4-wide backends (permitted only when m_allow_non_deterministic=true or requested explicitly;
	// minor 1-ULP float reduction-order tie-breaks vs. 4-wide):
	//   - cSimdISAAVX2:    8-wide AVX2 on AVX2-capable x86-64 CPUs (when SIMD is enabled)
	//   - cSimdISAScalar1x: legacy 1-wide scalar on scalar/non-SIMD CPUs (or -no_simd)
	enum simd_isa : uint8_t
	{
		cSimdISAAuto       = 0, // Auto-detect best available 4-wide ISA (or AVX2/FastScalar when explicitly opted in via encode_params)
		cSimdISAScalarEmu     = 1, // Force portable 4-wide SSE4.1-emulated scalar kernels (bit-exact with SSE4.1 / NEON / WASM SIMD128)
		cSimdISASSE41      = 2, // Request 4-wide SSE 4.1 kernels (also reused by Emscripten WASM SIMD128; falls back cleanly to Scalar if unavailable/unsupported)
		cSimdISAAVX2       = 3, // Request 8-wide AVX2 kernels (falls back cleanly to SSE4.1 -> Scalar if unavailable/unsupported)
		cSimdISANEON       = 4, // Request 4-wide ARM64 NEON kernels (falls back cleanly to Scalar if unavailable/unsupported)
		cSimdISAScalar1x = 5, // Force legacy 1-wide scalar kernels (faster on pure-scalar CPUs, minor 1-ULP tie-breaks vs. 4-wide)
		cSimdISACount      = 6
	};

	struct encode_params
	{
		uint32_t m_block_width = 4;
		uint32_t m_block_height = 4;

		// Effort level in [0, 10] (improves quality monotonically in expectation; not strictly monotone on every single block):
		// 0: ultra-fast (1-subset + 1 high-error 2-subset fallback)
		// 1-2: fast (1-2 subsets; effort 2 adds base+ofs and gated high-error 2-subset dual-plane / lean RGBA 3-subset)
		// 3-4: fast-medium (1-3 subsets + lean RGBA 4-subset, mixed CEMs; effort 4 enables general 2-subset dual-plane)
		// 5-6: medium (1-4 subsets, mixed CEMs, wider 2/3-subset search, QCD; effort 6 adds 1-pass endpoint polish)
		// 7-8: thorough (wider partition/config search, 3-subset dual-plane, multi-pass endpoint polish)
		// 9-10: very thorough / exhaustive
		uint32_t m_effort = DEFAULT_EFFORT;

		// Per-channel integer error weights in [1, 256] for R, G, B, A.
		uint32_t m_chan_weights[4] = { 1, 1, 1, 1 };

		// Supported decode modes: astc_helpers::cDecodeModeSRGB8 or astc_helpers::cDecodeModeLDR8.
		astc_helpers::decode_mode m_decode_mode = astc_helpers::cDecodeModeSRGB8;

		// Feature toggles (all enabled by default for full ASTC LDR coverage).
		bool m_allow_dual_plane = true;
		bool m_allow_rgb_dual_plane = true;        // when false, disables RGB dual-plane (ccs 0/1/2) while still allowing alpha dual-plane (ccs 3)
		bool m_allow_multi_partition = true;
		uint32_t m_max_partitions = 4; // [1, 4]
		bool m_allow_mixed_cems = true;
		bool m_allow_multi_part_dual_plane = true; // 2- and 3-subset dual-plane
		bool m_allow_lum_base_ofs = true;          // CEM 1 and CEM 5
		bool m_allow_rgb_base_ofs = true;          // CEM 9 and CEM 13
		bool m_allow_blue_contraction = true;
		bool m_allow_suboptimal_cem = true;        // m_uses_suboptimal_cem_encoding on multi-partition blocks
		bool m_allow_void_extent = true;           // constant-color LDR void-extent blocks

		// Optional bitmask of allowed LDR CEMs (bit (1u << cem) for CEMs 0,1,4,5,6,8,9,10,12,13).
		// Default 0xFFFFFFFFu allows all valid LDR CEMs. Useful for LZ RDO candidate generation.
		uint32_t m_allowed_cem_mask = 0xFFFFFFFFu;

		// If true, strictly restricts output to the XUASTC LDR subset (1-3 subsets, 1-subset dual-plane only,
		// identical CEM across all partitions, CEMs {0, 4, 6, 8, 9, 10, 12, 13} only, no suboptimal CEM encoding).
		// Requires BASISD_SUPPORT_XUASTC != 0 (validate() returns false if compiled with BASISD_SUPPORT_XUASTC == 0).
		// Default is false (full 2D ASTC LDR).
		bool m_xuastc_ldr_subset_only = false;

		// Optional XUASTC rate/compressibility-friendly heuristics (default false: standalone ASTC is bit-for-bit untouched).
		// When true, gates multi-partition search on low-variance blocks (via m_min_subset_var, defaulting to 36.0f)
		// and includes DCT-friendly 1-subset configs in Stage A consistently regardless of m_max_candidates.
		bool m_xuastc_rate_friendly = false;

		// Optional minimum max-channel pixel variance (in [0, 255]^2) required to attempt 2+ partitions.
		// Default 0.0f disables the gate (unless m_xuastc_rate_friendly is true, which defaults to 36.0f = 6.0^2).
		float m_min_subset_var = 0.0f;

		// Angular-sum weight alignment mode (default enabled on efforts 1-10; effort 0 stays off for ultra-fast mode).
		angular_align_mode m_angular_align_mode = cAngularAlignEnabled;

		// Enable training-statistics-driven centile pruning on efforts 0..7 (mode centiles, active grid masks,
		// and learned per-stage MSE early-out thresholds).
		// Efforts 8..10 are always unpruned regardless of this option. Set false for statistics-free search or A/B testing.
		bool m_use_centile_pruning = true;

		// SIMD kernel backend to use for this encode (cSimdISAAuto selects the 4-wide backend by default for 100% cross-platform
		// bit-exact determinism across x86/x64 SSE4.1, ARM64 NEON, WASM SIMD128, and scalar/-no_simd).
		// Explicit ISA choices safely fall back to the highest supported lower ISA (or Scalar) if unavailable on this build/CPU.
		simd_isa m_simd_isa = cSimdISAAuto;

		// Permit faster non-4-wide ISA kernels when m_simd_isa == cSimdISAAuto (or when an explicitly requested hardware
		// ISA is unavailable and falls back to scalar) (default: false).
		// When true:
		//   - On AVX2-capable x86-64 CPUs with SIMD enabled: permits 8-wide AVX2 (cSimdISAAVX2).
		//   - In scalar mode (-no_simd, BASISU_SSE=OFF, BASISU_NEON=OFF, RISC-V, ARM64EC, WASM scalar):
		//     permits legacy 1-wide scalar (cSimdISAScalar1x) instead of 4-wide SSE4.1 emulation (cSimdISAScalarEmu).
		// Never downgrades active hardware SIMD to scalar, and never overrides an explicit cSimdISAScalarEmu / cSimdISASSE41 request.
		// NOTE: Enabling this permits outputs that are NOT bit-exact (NOT cross-ISA deterministic) versus the default
		// internal 4-way deterministic paths (SSE4.1 / NEON / WASM SIMD128 / 4-wide SSE4.1 scalar emulation).
		bool m_allow_non_deterministic = false;

		// Optional hard cap on top-K block candidates returned when a non-null candidate output container is passed
		// to compress_block() or compress_image(). Valid range: [0, MAX_BLOCK_CANDIDATES].
		// Default 0 disables candidate collection with zero RAM and zero search overhead.
		// Note: m_max_candidates > 1 relaxes Stage-A early-out and branch-and-bound pruning to preserve mode diversity
		// for RDO callers, so candidate 0 can occasionally differ slightly from m_max_candidates <= 1.
		uint32_t m_max_candidates = 0;

		// Deduplication mode for optional top-K candidate collection (ignored when m_max_candidates == 0).
		candidate_dedup_mode m_candidate_dedup_mode = cCandDedupMode;

		// Optional total transient peak candidate memory budget (bytes) for compress_image() (row staging + flattened CSR).
		// Defaults to DEFAULT_MAX_IMAGE_CANDIDATES_BYTES (2 GiB on 64-bit, 512 MiB on 32-bit/WASM32).
		// Set to 0 to disable the upfront/live byte cap (still uses fallible allocations and UINT32_MAX/SIZE_MAX guards).
		uint64_t m_max_image_candidates_bytes = DEFAULT_MAX_IMAGE_CANDIDATES_BYTES;

		void init(uint32_t block_width = 4, uint32_t block_height = 4, uint32_t effort = DEFAULT_EFFORT)
		{
			m_block_width = block_width;
			m_block_height = block_height;
			m_effort = effort;
			m_chan_weights[0] = 1;
			m_chan_weights[1] = 1;
			m_chan_weights[2] = 1;
			m_chan_weights[3] = 1;
			m_decode_mode = astc_helpers::cDecodeModeSRGB8;
			m_allow_dual_plane = true;
			m_allow_rgb_dual_plane = true;
			m_allow_multi_partition = true;
			m_max_partitions = 4;
			m_allow_mixed_cems = true;
			m_allow_multi_part_dual_plane = true;
			m_allow_lum_base_ofs = true;
			m_allow_rgb_base_ofs = true;
			m_allow_blue_contraction = true;
			m_allow_suboptimal_cem = true;
			m_allow_void_extent = true;
			m_allowed_cem_mask = 0xFFFFFFFFu;
			m_xuastc_ldr_subset_only = false;
			m_xuastc_rate_friendly = false;
			m_min_subset_var = 0.0f;
			m_angular_align_mode = cAngularAlignEnabled;
			m_use_centile_pruning = true;
			m_simd_isa = cSimdISAAuto;
			m_allow_non_deterministic = false;
			m_max_candidates = 0;
			m_candidate_dedup_mode = cCandDedupMode;
			m_max_image_candidates_bytes = DEFAULT_MAX_IMAGE_CANDIDATES_BYTES;
		}

		uint32_t get_effective_cem_mask() const
		{
			const uint32_t valid_ldr_cems =
				(1u << astc_helpers::CEM_LDR_LUM_DIRECT) |
				(1u << astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS) |
				(1u << astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT) |
				(1u << astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS) |
				(1u << astc_helpers::CEM_LDR_RGB_BASE_SCALE) |
				(1u << astc_helpers::CEM_LDR_RGB_DIRECT) |
				(1u << astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET) |
				(1u << astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A) |
				(1u << astc_helpers::CEM_LDR_RGBA_DIRECT) |
				(1u << astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET);
			uint32_t mask = m_allowed_cem_mask & valid_ldr_cems;
			if ((!m_allow_lum_base_ofs) || m_xuastc_ldr_subset_only)
				mask &= ~((1u << astc_helpers::CEM_LDR_LUM_BASE_PLUS_OFS) | (1u << astc_helpers::CEM_LDR_LUM_ALPHA_BASE_PLUS_OFS));
			if (!m_allow_rgb_base_ofs)
				mask &= ~((1u << astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET) | (1u << astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET));
			return mask;
		}

		bool validate() const
		{
			if (!astc_helpers::is_valid_block_size(m_block_width, m_block_height))
				return false;
			if (m_effort > MAX_EFFORT)
				return false;
			if ((m_decode_mode != astc_helpers::cDecodeModeLDR8) && (m_decode_mode != astc_helpers::cDecodeModeSRGB8))
				return false;
			if ((m_max_partitions < 1) || (m_max_partitions > astc_helpers::MAX_PARTITIONS))
				return false;
			for (uint32_t c = 0; c < 4; c++)
			{
				if ((m_chan_weights[c] < MIN_CHAN_WEIGHT) || (m_chan_weights[c] > MAX_CHAN_WEIGHT))
					return false;
			}
			// At least one ordinary LDR CEM or void-extent must remain enabled after feature flags and XUASTC restrictions.
			if ((get_effective_cem_mask() == 0) && (!m_allow_void_extent))
				return false;
#if !BASISD_SUPPORT_XUASTC
			if (m_xuastc_ldr_subset_only)
				return false;
#endif
			if ((uint32_t)m_angular_align_mode > (uint32_t)cAngularAlignRangeOnly)
				return false;
			if ((uint32_t)m_simd_isa >= (uint32_t)cSimdISACount)
				return false;
			if (m_max_candidates > MAX_BLOCK_CANDIDATES)
				return false;
			if ((uint32_t)m_candidate_dedup_mode > (uint32_t)cCandDedupExact)
				return false;
			if ((!std::isfinite(m_min_subset_var)) || (m_min_subset_var < 0.0f))
				return false;
			return true;
		}
	};

	// Single verified ASTC block candidate returned by optional top-K candidate collection (sorted ascending by m_wsse).
	// Fields are packed without internal or trailing padding (exact 128 bytes = 2 cache lines).
	struct block_candidate
	{
		double m_wsse = 0.0;                      // Exact decoded weighted SSE over the (bw x bh) block
		astc_helpers::astc_block m_phys_block;    // Verified packable 128-bit physical ASTC block
		int m_xuastc_tm_index = -2;               // >= 0 XUASTC trial mode index or -1 solid when m_xuastc_ldr_subset_only; -2 otherwise
		astc_helpers::log_astc_block m_log_block; // ISE-space logical ASTC block (ready for DCT weight coding / XUASTC RDO)
	};
	static_assert(sizeof(block_candidate) == 128, "block_candidate should pack cleanly to 128 bytes (2 cache lines)");

	// Compact flat (CSR) per-image candidate container returned by compress_image(..., pOut_candidates).
	// Avoids per-block heap allocations and stores only actual distinct candidates (<= m_max_candidates per block).
	struct image_candidates
	{
		basisu::vector<block_candidate> m_candidates; // Contiguous candidates across all blocks (sorted ascending by m_wsse per block)
		basisu::vector<uint32_t> m_block_offsets;     // Size == total_blocks + 1; block i uses [m_block_offsets[i], m_block_offsets[i + 1])

		void clear()
		{
			m_candidates.clear();
			m_block_offsets.clear();
		}

		uint32_t get_num_blocks() const
		{
			return m_block_offsets.empty() ? 0u : (uint32_t)(m_block_offsets.size() - 1u);
		}

		uint32_t get_block_candidate_count(uint32_t blk_idx) const
		{
			return m_block_offsets[blk_idx + 1u] - m_block_offsets[blk_idx];
		}

		const block_candidate* get_block_candidates(uint32_t blk_idx) const
		{
			return m_candidates.data() + m_block_offsets[blk_idx];
		}
	};

	struct block_encode_result
	{
		astc_helpers::astc_block m_phys_block;
		astc_helpers::log_astc_block m_log_block;
		double m_wsse = 0.0;
		int m_xuastc_tm_index = -2; // In XUASTC mode (m_xuastc_ldr_subset_only): >= 0 trial mode index, -1 for void-extent; -2 when not in XUASTC mode
		bool m_angular_align_tried = false;
		bool m_angular_align_accepted = false;
		uint32_t m_angular_align_tried_wise_mask = 0; // Bitmask of (w_ise_range - FIRST_VALID_WEIGHT_ISE_RANGE) tried on this block
		double m_angular_align_wsse_before = 0.0;     // Post-Stage-E unaligned baseline WSSE (populated when angular alignment is enabled)
		double m_angular_align_wsse_saved = 0.0;      // Exact post-Stage-E WSSE reduced by angular alignment (> 0 iff m_angular_align_accepted)
	};

	// Optional ASTC LDR feature usage statistics (CEM histograms, unique partition patterns,
	// dual-plane/CCS counts, blue contraction, base+offset, suboptimal CEM, weight/endpoint ISE ranges,
	// weight grid histograms, and physical bit-budget breakdown).
	struct encode_stats
	{
		static const uint32_t NUM_EP_ISE_RANGES = astc_helpers::LAST_VALID_ENDPOINT_ISE_RANGE - astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE + 1;
		static const uint32_t NUM_WT_ISE_RANGES = astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE - astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE + 1;

		uint64_t m_total_blocks = 0;
		uint64_t m_void_extent_blocks = 0;
		uint64_t m_xuastc_compliant_blocks = 0;

		uint64_t m_subset_hist[astc_helpers::MAX_PARTITIONS] = { 0 };
		uint64_t m_part_seed_hist[3][astc_helpers::NUM_PARTITION_PATTERNS] = { { 0 } }; // [0]=2-sub, [1]=3-sub, [2]=4-sub

		// Per-CEM counts: m_cem_block_hist counts blocks using CEM i in >=1 subset (block win rate);
		// m_cem_used_* count per-subset CEM instances (plus 1..4 subset, BC, multi-subset, and dual-plane breakdowns).
		uint64_t m_cem_block_hist[16] = { 0 };
		uint64_t m_cem_used_hist[16] = { 0 };
		uint64_t m_cem_used_by_subsets[16][astc_helpers::MAX_PARTITIONS] = { { 0 } };
		uint64_t m_cem_used_bc[16] = { 0 };
		uint64_t m_cem_used_subsets[16] = { 0 };
		uint64_t m_cem_used_dp[16] = { 0 };

		uint64_t m_total_bc_blocks = 0;
		uint64_t m_total_base_ofs_blocks = 0;
		uint64_t m_total_mixed_cem_blocks = 0;
		uint64_t m_total_suboptimal_cem_blocks = 0;

		uint64_t m_total_dp_blocks = 0;
		uint64_t m_dp_ccs_hist[4] = { 0 };
		uint64_t m_dp_subset_hist[astc_helpers::MAX_PARTITIONS] = { 0 };

		uint64_t m_endpoint_ise_hist[NUM_EP_ISE_RANGES] = { 0 };
		uint64_t m_weight_ise_hist[NUM_WT_ISE_RANGES] = { 0 };
		uint64_t m_grid_dim_hist[astc_helpers::MAX_BLOCK_DIM + 1][astc_helpers::MAX_BLOCK_DIM + 1] = { { 0 } };
		uint64_t m_grid_samples_hist[astc_helpers::MAX_GRID_WEIGHTS + 1] = { 0 };

		uint64_t m_total_header_bits = 0;
		uint64_t m_total_endpoint_bits = 0;
		uint64_t m_total_weight_bits = 0;

		uint64_t m_angular_align_tried_blocks = 0;
		uint64_t m_angular_align_accepted_blocks = 0;
		uint64_t m_angular_align_tried_by_wise[NUM_WT_ISE_RANGES] = { 0 };
		uint64_t m_angular_align_accepted_by_wise[NUM_WT_ISE_RANGES] = { 0 };
		uint64_t m_angular_align_accepted_by_subsets[astc_helpers::MAX_PARTITIONS] = { 0 };
		uint64_t m_angular_align_accepted_dp_blocks = 0;
		double m_angular_align_total_wsse_before = 0.0;
		double m_angular_align_tried_wsse_before = 0.0;
		double m_angular_align_accepted_wsse_before = 0.0;
		double m_angular_align_wsse_saved = 0.0;
		double m_angular_align_max_wsse_saved = 0.0;
		double m_angular_align_max_block_pct = 0.0;
		double m_angular_align_tried_wsse_before_by_wise[NUM_WT_ISE_RANGES] = { 0.0 };
		double m_angular_align_wsse_saved_by_wise[NUM_WT_ISE_RANGES] = { 0.0 };

		void clear();
		void accumulate(const astc_helpers::log_astc_block& blk, bool compute_pack_bits = true);
		void accumulate_angular_align(const astc_helpers::log_astc_block& blk, bool tried, bool accepted, double wsse_before = 0.0, double wsse_saved = 0.0, uint32_t tried_wise_mask = 0);
		void merge(const encode_stats& other);
		uint32_t get_unique_partition_count(uint32_t num_parts) const; // num_parts in [2, 4]
		void print_compact(const char* pPrefix = nullptr) const;
		void print(const char* pPrefix = nullptr) const;
	};

	// Query SIMD ISA availability and resolve an explicit/auto simd_isa enum against compiled & runtime CPU capabilities.
	bool is_simd_isa_supported(simd_isa isa);
	simd_isa resolve_simd_isa(simd_isa requested = cSimdISAAuto, bool allow_non_deterministic = false);
	const char* get_simd_isa_name(simd_isa isa);

// Compile out the large (~4,400-line) internal astcg self-test suite by default.
// Define BASISU_ASTCG_ENABLE_SELF_TESTS=1 (or configure CMake with -DBASISU_ASTCG_SELF_TESTS=ON) to enable it.
#ifndef BASISU_ASTCG_ENABLE_SELF_TESTS
#define BASISU_ASTCG_ENABLE_SELF_TESTS 0
#endif

#if BASISU_ASTCG_ENABLE_SELF_TESTS
	// Runtime SIMD dispatch verification counters (populated by BASISU_ASTCG_SIMD_DISPATCH_HOOK when BASISU_ASTCG_ENABLE_SELF_TESTS=1).
	uint64_t get_simd_dispatch_count(simd_isa isa);
	void reset_simd_dispatch_counts();

	// Cross-ISA SIMD parity self-tests (exhaustive 4.26M ASTC interp proof + Scalar vs SSE4.1/AVX2/NEON kernel & end-to-end checks).
	bool run_simd_parity_self_tests();

	// Internal math & reference-oracle self-tests for angular-sum weight alignment.
	bool run_angular_align_self_tests();

	// Internal robustness self-tests (popcnt64, nonfinite candidate guards, verified fallback & pack-retry across all 14 sizes x 10 CEMs).
	bool run_robustness_self_tests();
#endif

	// Thread-safe one-time initialization of shared ASTC lookup tables (BISE bit budgets and 1D DCT/pseudoinverse matrices).
	// Precondition: basisu_encoder_init() must have completed during single-threaded startup before calling any astcg entry point.
	// Per-block-size tables (grid modes, upsample influence lists, deduplicated partitions) are lazily initialized
	// on first use of each block size (plain bool on single-threaded WASI/Emscripten; double-checked atomic+mutex on threaded builds, no std::call_once).
	void global_init();

	// Validates that log_blk is a legal XUASTC LDR block for (block_width, block_height) (including canonical unique
	// 2/3-subset partition seeds and non-suboptimal CEM encoding) and maps it to its XUASTC trial mode index in
	// basist::astc_ldr_t::g_encoder_trial_modes[block_size_index] (mirroring ldr_astc_block_encode_image_astcenc() / find_tm_index()).
	// Precondition: basisu_encoder_init() / basist::basisu_transcoder_init() must have initialized the XUASTC trial mode tables.
	// Returns:
	//   -1   : valid LDR solid / void-extent block
	//   >= 0 : valid XUASTC trial mode (tm) config index
	//   -2   : invalid / non-XUASTC / unmappable block (or BASISD_SUPPORT_XUASTC == 0 / uninitialized tables)
	int find_xuastc_trial_mode_index(uint32_t block_width, uint32_t block_height, const astc_helpers::log_astc_block& log_blk);

	// Opaque reusable per-thread scratch buffer for compress_block().
	// Create one instance per worker thread and pass it to compress_block() to eliminate per-block heap
	// allocations when streaming blocks from a caller's own thread pool (e.g., DCT/LZ RDO encoding).
	// Not safe to share one instance concurrently across threads; safe to reuse sequentially across any
	// block size, effort level, decode mode, or candidate cap.
	struct block_scratch;
	struct block_encode_result;
	struct block_candidate;
	class block_encode_scratch
	{
	public:
		block_encode_scratch();
		~block_encode_scratch();
		block_encode_scratch(const block_encode_scratch&) = delete;
		block_encode_scratch& operator=(const block_encode_scratch&) = delete;
		block_encode_scratch(block_encode_scratch&& other) noexcept;
		block_encode_scratch& operator=(block_encode_scratch&& other) noexcept;
		bool is_valid() const { return m_pImpl != nullptr; }

	private:
		friend bool compress_block(
			const encode_params& params,
			const color_rgba* pBlock_pixels,
			block_encode_result& out_result,
			basisu::vector<block_candidate>* pOut_candidates,
			block_encode_scratch* pScratch);
		block_scratch* m_pImpl = nullptr;
	};

	// Compress a single block of (m_block_width * m_block_height) RGBA8 texels in row-major order.
	// Returns false without mutating out_result or pOut_candidates if pBlock_pixels is null, params.validate() fails, or OOM occurs.
	// Optional pOut_candidates: when non-null and params.m_max_candidates > 0, receives up to params.m_max_candidates
	// verified candidates sorted ascending by exact decoded WSSE (index 0 is always the winning block matching out_result).
	// Preserves caller buffer capacity without reallocating when pOut_candidates->capacity() >= params.m_max_candidates.
	// When non-null and params.m_max_candidates == 0, pOut_candidates is resized to 0 (preserving capacity) and zero extra candidate work runs.
	// Optional pScratch: reusable per-thread scratch (avoids per-block heap allocation when non-null).
	bool compress_block(
		const encode_params& params,
		const color_rgba* pBlock_pixels,
		block_encode_result& out_result,
		basisu::vector<block_candidate>* pOut_candidates = nullptr,
		block_encode_scratch* pScratch = nullptr);

	// Compress a whole RGBA8 image into physical 128-bit ASTC blocks (and optionally logical blocks).
	// Edge pixels are replicated (clamped) on partial border blocks when image dimensions are not multiples of block dimensions,
	// so every block passed to the encoder is always a full block. Reported *pTotal_wsse always sums exact in-bounds image pixels.
	// Strong failure safety: returns false without mutating out_phys_blocks, pOut_log_blocks, pTotal_wsse, pOut_stats,
	// pOut_xuastc_tm_indices, or pOut_candidates if params/image are invalid or encoding (including XUASTC TM mapping) fails.
	// Optional pJob_pool: follows BasisU's single-owner, non-reentrant job_pool pattern (if non-null and >1 thread, encodes in parallel;
	// do not call wait_for_all()-based APIs recursively from a worker on the same pool or concurrently from multiple external threads;
	// output, pOut_stats, and pOut_candidates are strictly deterministic across thread counts).
	// Optional pOut_stats: if non-null, accumulates full ASTC LDR feature usage statistics (not cleared beforehand, or call clear() first).
	// Optional pOut_xuastc_tm_indices: if non-null, receives one int per block (>= 0 XUASTC trial mode index or -1 void-extent when
	// params.m_xuastc_ldr_subset_only is true; -2 when params.m_xuastc_ldr_subset_only is false).
	// Optional pOut_candidates: when non-null and params.m_max_candidates > 0, receives per-block top-K verified candidates in flat CSR layout
	// (each candidate's m_wsse is exact over the edge-replicated bw x bh block). Enforces params.m_max_image_candidates_bytes (default 2 GiB
	// total peak on 64-bit, 512 MiB on 32-bit/WASM32; 0 = unlimited) and uses fallible allocations so OOM/oversized requests return false
	// cleanly without mutating caller outputs. Cleared if params.m_max_candidates == 0.
	bool compress_image(
		const encode_params& params,
		const image& src_img,
		basisu::vector<astc_helpers::astc_block>& out_phys_blocks,
		basisu::vector<astc_helpers::log_astc_block>* pOut_log_blocks = nullptr,
		job_pool* pJob_pool = nullptr,
		double* pTotal_wsse = nullptr,
		encode_stats* pOut_stats = nullptr,
		basisu::vector<int>* pOut_xuastc_tm_indices = nullptr,
		image_candidates* pOut_candidates = nullptr);

} // namespace astcg
} // namespace basisu
