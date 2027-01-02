// bc7e_scalar.h - Portable C++17 port of bc7e.ispc (no ISPC compiler required),
// with optional bit-exact SSE 4.1 / WASM SIMD128, AVX2, and ARM64 NEON acceleration
// (see bc7e_simd_backend below; honors basisu_encoder_init()'s SIMD toggle and CPUID).
// Drop-in alternative BC7 encoder exposing the same surface as the ISPC build,
// in the bc7e_scalar:: namespace so it can run side-by-side with ispc:: for
// quality comparison, encoding one 4x4 block at a time.
#pragma once

#include <stdint.h>

namespace bc7e_scalar
{
	// Mirrors ispc::bc7e_compress_block_params (identical layout). Semantics are identical except two bc7e_scalar-only
	// options that reuse its padding bools: m_use_luts (formerly m_unused0) and m_opaque_settings.m_exact_opaque_alpha
	// (formerly m_unused1). Their defaults (true / false) give bc7e's original behavior.
	struct bc7e_compress_block_params
	{
		uint32_t m_max_partitions_mode[8];

		uint32_t m_weights[4];

		uint32_t m_uber_level;
		uint32_t m_refinement_passes;

		uint32_t m_mode4_rotation_mask;
		uint32_t m_mode4_index_mask;
		uint32_t m_mode5_rotation_mask;
		uint32_t m_uber1_mask;

		bool m_perceptual;
		bool m_pbit_search;
		bool m_mode6_only;
		// When false, color_cell_compression() is NOT allowed to use the precomputed
		// "one color" optimal-endpoint lookup tables (the solid/allSame and average-
		// color paths). Disabling them avoids the extreme-endpoint "trap" blocks that
		// decode badly under lossy weight coding. Default TRUE (matches bc7e's original
		// behavior); callers disable it when needed (e.g. XBC7 below lossless Q).
		// (Repurposed from the former m_unused0 padding bool.)
		bool m_use_luts;

		struct
		{
			uint32_t m_max_mode13_partitions_to_try;
			uint32_t m_max_mode0_partitions_to_try;
			uint32_t m_max_mode2_partitions_to_try;
			bool m_use_mode[7];
			// Opaque in, opaque out (like basist::bc7f::cPackBC7FlagExactOpaqueAlpha): when true, every opaque
			// block (all 16 source alphas 255) decodes with alpha 255 exactly. Mode 6 shares each endpoint's
			// p-bit between RGB and A, so on opaque blocks its p-bits are forced to 1 (A = (127 << 1) | 1 = 255)
			// instead of chosen for RGB, which can otherwise decode A as 254; one extra mode 6 candidate with the RGB
			// endpoints rounded outward to odd values (kept only if its error is lower) avoids the near-flat blocks
			// collapsing to a single color under the odd-only endpoints. Modes 4/5 (opaque blocks, linear
			// metric only) with a non-zero rotation code A in a color channel: a trial is kept only if both of that
			// channel's endpoints are its maximum (A = 255). Modes 0-3, mode 4/5 rotation 0 and the solid mode 5
			// path already keep A = 255. Blocks with alpha < 255 are unaffected. Default FALSE (output identical to
			// bc7e's original behavior); the params_init_*() functions set it false. (Repurposed from the former
			// m_unused1 padding bool, so the layout is unchanged.)
			bool m_exact_opaque_alpha;
		} m_opaque_settings;

		struct
		{
			uint32_t m_max_mode7_partitions_to_try;
			uint32_t m_mode67_error_weight_mul[4];

			bool m_use_mode4;
			bool m_use_mode5;
			bool m_use_mode6;
			bool m_use_mode7;

			bool m_use_mode4_rotation;
			bool m_use_mode5_rotation;
			bool m_unused2;
			bool m_unused3;
		} m_alpha_settings;
	};

	// Initialize global BC7E lookup tables. Must be called once and complete before any worker
	// threads call bc7e_compress_blocks() or bc7e_compress_block_single_mode().
	void bc7e_compress_block_init();

	void bc7e_compress_block_params_init(bc7e_compress_block_params* p, bool perceptual);
	void bc7e_compress_block_params_init_basic(bc7e_compress_block_params* p, bool perceptual);
	void bc7e_compress_block_params_init_fast(bc7e_compress_block_params* p, bool perceptual);
	void bc7e_compress_block_params_init_slow(bc7e_compress_block_params* p, bool perceptual);
	void bc7e_compress_block_params_init_slowest(bc7e_compress_block_params* p, bool perceptual);
	void bc7e_compress_block_params_init_ultrafast(bc7e_compress_block_params* p, bool perceptual);
	void bc7e_compress_block_params_init_veryfast(bc7e_compress_block_params* p, bool perceptual);
	void bc7e_compress_block_params_init_veryslow(bc7e_compress_block_params* p, bool perceptual);

	// pUsed_lut (optional, one byte per block): set to 1 if the WINNING encoding of that
	// block used the precomputed "one color" optimal-endpoint lookup tables on any subset
	// (solid/allSame or average-color path) -- a hint that the block placed endpoints at
	// extreme positions and may be "weird"/fragile under lossy weight recoding. 0 otherwise.
	void bc7e_compress_blocks(uint32_t num_blocks, uint64_t* pBlocks, const uint32_t* pPixelsRGBA, const bc7e_compress_block_params* pComp_params, uint8_t* pUsed_lut = nullptr);

	// Compress a single 4x4 RGBA block (16 pixels) to ONE specified BC7 mode only, using
	// the given settings. Writes the 16-byte block to pBlock and returns its encoding error
	// (or UINT64_MAX with pBlock zeroed if the codec is uninitialized or mode > 7).
	// Additive testing API - does not affect bc7e_compress_blocks().
	//   mode           : 0..7
	//   partition      : modes 0,1,2,3,7 -> partition pattern index; -1 = auto-select optimal
	//                    (existing logic). Ignored for modes 4,5,6.
	//   rotation       : modes 4,5 -> dual-plane component rotation [0..3] (0 = none). A non-zero
	//                    rotation forces linear (non-perceptual) error internally. Ignored otherwise.
	//   index_selector : mode 4 -> 0 or 1 index-set selector. Ignored otherwise.
	// Note: forcing an opaque mode (0-3) on a block with alpha drops alpha (A becomes 255).
	// m_opaque_settings.m_exact_opaque_alpha: honored for modes 0-3, mode 4/5 rotation 0 and mode 6. On an opaque
	// block mode 6 then uses the opaque mode 6 path (p-bits 1), whose returned error is RGB only (flag off, mode 6
	// goes through the alpha path and returns an RGBA error). Forcing mode 7, or mode 4/5 with a non-zero rotation,
	// on an opaque block can still decode A below 255: that remains the caller's responsibility (it forced that
	// encoding).
	uint64_t bc7e_compress_block_single_mode(uint64_t* pBlock, const uint32_t* pPixelsRGBA, const bc7e_compress_block_params* pComp_params,
		uint32_t mode, int partition = -1, uint32_t rotation = 0, uint32_t index_selector = 0);

	// Optional bit-exact SIMD backend inspection, runtime override, and dispatch counters
	// (primarily for differential tests & diagnostics; default cAuto honors basisu_encoder_init()'s
	// SIMD toggle / -no_simd and runtime CPUID).
	// Note: Emscripten WASM SIMD128 (-msimd128 -msse4.1) reuses the cSSE41 code path (and
	// m_k*_sse41 counters) while bc7e_simd_backend_name(cSSE41) reports "WASM SIMD".
	// Thread safety: backend override, counter enable/reset, and basisu::g_use_simd_if_available
	// should be configured on a quiescent/setup thread (not concurrently with compression workers).
	enum class bc7e_simd_backend : uint32_t
	{
		cAuto = 0,
		cScalar = 1,
		cSSE41 = 2,
		cAVX2 = 3,
		cNEON = 4
	};

	struct bc7e_simd_dispatch_counters
	{
		uint64_t m_k1_scalar;
		uint64_t m_k1_sse41;
		uint64_t m_k1_avx2;
		uint64_t m_k1_neon;
		uint64_t m_k2_scalar;
		uint64_t m_k2_sse41;
		uint64_t m_k2_avx2;
		uint64_t m_k2_neon;
		uint64_t m_k3_scalar;
		uint64_t m_k3_sse41;
		uint64_t m_k3_neon;
	};

	const char* bc7e_simd_backend_name(bc7e_simd_backend backend);
	// True if 'backend' is compiled in and supported on the current CPU (independent of -no_simd override).
	// Always returns true for cAuto and cScalar.
	bool bc7e_is_simd_backend_available(bc7e_simd_backend backend);
	// Returns the concrete backend (cScalar/cSSE41/cAVX2/cNEON) currently selected for compression.
	bc7e_simd_backend bc7e_get_active_simd_backend();
	// Test/diagnostic override (cAuto = normal runtime dispatch; requesting an unavailable backend falls back to cScalar).
	void bc7e_set_simd_backend_override(bc7e_simd_backend backend);
	bc7e_simd_backend bc7e_get_simd_backend_override();
	// Dispatch counters default to disabled (zero atomic contention in production hot loops).
	// Enable explicitly in diagnostic/test runs before calling bc7e_get_simd_dispatch_counters().
	void bc7e_set_simd_dispatch_counters_enabled(bool enabled);
	bool bc7e_get_simd_dispatch_counters_enabled();
	bc7e_simd_dispatch_counters bc7e_get_simd_dispatch_counters();
	void bc7e_reset_simd_dispatch_counters();

#if defined(BASISU_BC7E_ENABLE_SELF_TESTS) && BASISU_BC7E_ENABLE_SELF_TESTS
	struct bc7e_direct_kernel_test_stats
	{
		uint64_t m_k1_checks;
		uint64_t m_k2_checks;
		uint64_t m_k3_checks;
		uint64_t m_k2_sentinel_hits[3]; // N=4, N=8, N=16
		uint64_t m_k3_be255_hits;
	};
	bool bc7e_run_direct_kernel_parity_tests(bc7e_simd_backend backend, bc7e_direct_kernel_test_stats* pStats = nullptr);
#endif

} // namespace bc7e_scalar
