// basisu_metrics_fast.h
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
// Fast LDR PSNR, PSNR-HVS, and PSNR-HVS-M implementations (Scalar-Opt,
// SSE 4.1 / WASM SIMD128, AVX2, ARM64 NEON):
//   - LDR PSNR: unconditionally 0-ULP bitwise-exact vs. untouched basisu_enc.cpp
//     oracle on every platform (pure integer accumulation + identical finalization).
//   - PSNR-HVS / PSNR-HVS-M: 0-ULP bitwise-exact vs. untouched basisu_enc.cpp
//     oracle on all standard IEEE-754 float32 builds without FMA contraction
//     (x64, ARM64, ARM64EC, WASM/WASI, RISC-V, Linux -m32 -mfpmath=sse). On
//     default Win32 MSVC x86 (/arch:SSE2), fast Scalar and SSE 4.1 match pure
//     IEEE-754 float32 to 0 ULP (and match Oracle 1 m_mseh_hvs/m_psnr_hvs to
//     0 ULP), while untouched Oracle 1's x87 st(0) float return tail relaxes
//     m_mseh_hvsm/m_psnr_hvsm verification to <= 1e-8 + 1e-7 * max(|a|,|b|);
//     on full x87 or FMA-contracting builds, all 4 HVS/HVS-M fields relax to
//     <= 1e-4 + 1e-4 * max(|a|,|b|).
//
// HARD INVARIANTS:
//   1. Existing oracles in encoder/basisu_enc.cpp remain 100% unmodified.
//   2. Strictly single-threaded by default (pJob_pool = nullptr). Multi-threading
//      is strictly an explicit caller opt-in when the caller is 100% certain it
//      is NOT inside a job_pool worker and no other thread shares pJob_pool.
//   3. Encoder-only: zero impact on transcoder library.
#pragma once

#include "basisu_enc.h"

// Compile-time default selecting untouched oracle (0) vs. fast metrics (1).
// Fast metrics are always compiled in and enabled by default (1); this macro
// controls the initial runtime default (overridable via
// basisu_set_use_fast_metrics(), basis_compressor_params::m_use_fast_metrics,
// CLI -fast_metrics/-no_fast_metrics, and Emscripten JS wrapper).
#ifndef BASISU_DEFAULT_USE_FAST_METRICS
#define BASISU_DEFAULT_USE_FAST_METRICS 1
#endif

namespace basisu
{
	enum class metrics_simd_backend : uint32_t
	{
		cAuto = 0,
		cScalar = 1,
		cSSE41 = 2,
		cAVX2 = 3,
		cNEON = 4
	};

	const char* metrics_backend_name(metrics_simd_backend backend);

	struct metrics_simd_dispatch_counters
	{
		uint64_t m_ldr_scalar;
		uint64_t m_ldr_sse41;
		uint64_t m_ldr_avx2;
		uint64_t m_ldr_neon;
		uint64_t m_hvs_scalar;
		uint64_t m_hvs_sse41;
		uint64_t m_hvs_avx2;
		uint64_t m_hvs_neon;
	};

	// Global runtime default controls (initialized from BASISU_DEFAULT_USE_FAST_METRICS).
	bool basisu_get_use_fast_metrics();
	void basisu_set_use_fast_metrics(bool enabled);

	// Optional live verification switch: when enabled, *_maybe_fast() wrappers run BOTH
	// the untouched oracle and the fast implementation and fail on unexpected mismatches:
	//   - LDR PSNR: 0-ULP strict everywhere.
	//   - PSNR-HVS / PSNR-HVS-M: 0-ULP strict on standard IEEE-754 float32 builds without FMA
	//     contraction; on Win32 MSVC x86 (/arch:SSE2), keeps m_mseh_hvs/m_psnr_hvs 0-ULP and
	//     relaxes m_mseh_hvsm/m_psnr_hvsm to <= 1e-8 + 1e-7*max(|a|,|b|) (Oracle 1 x87 tail);
	//     on full x87 or FMA-contracting builds, relaxes all 4 HVS/HVS-M fields to <= 1e-4 + 1e-4*max.
	bool basisu_get_verify_fast_metrics();
	void basisu_set_verify_fast_metrics(bool enabled);

	// Resolves tri-state override (-1 = follow global default, 0 = force oracle, 1 = force fast).
	bool basisu_resolve_use_fast_metrics(int param_override);

	// Runtime backend inspection & dispatch counters (for testing & diagnostics).
	// Calling fast metrics compute, print, or backend-query APIs before basisu_encoder_init()
	// (or after basisu_encoder_deinit()) is unsupported: Debug asserts via
	// BASISU_ASSERT_CALLER_ERROR(), and Release logs to stderr, zeroes outputs (0 PSNR),
	// and fails closed (returns false, cScalar for metrics_get_active_backend(),
	// "uninitialized" for basisu_metrics_engine_tag(), or no-op for void print_ldr_image_metrics_fast()).
	// Both metrics_get_active_backend() and metrics_is_backend_available() / explicit *_fast_ex()
	// honor -no_simd / g_use_simd_if_available / g_cpu_supports_* (explicit SIMD backend requests
	// fail closed returning false when SIMD is disabled at runtime).
	metrics_simd_backend metrics_get_active_backend();
	bool metrics_is_backend_available(metrics_simd_backend backend);
	// Concise display tag for metrics output headers: "oracle", "fastscalar",
	// "SSE4.1", "WASM SIMD", "AVX2", or "NEON" (returns "uninitialized" before init).
	const char* basisu_metrics_engine_tag(int param_override = -1);
	metrics_simd_dispatch_counters metrics_get_simd_dispatch_counters();
	void metrics_reset_simd_dispatch_counters();

	// Fused single-pass LDR metrics bundle (all exact image_metrics structs, zero-initialized).
	struct ldr_image_metrics_all
	{
		image_metrics m_rgb;
		image_metrics m_rgba;
		image_metrics m_rg;
		image_metrics m_r;
		image_metrics m_g;
		image_metrics m_b;
		image_metrics m_a;
		image_metrics m_y709;
		image_metrics m_y601;

		ldr_image_metrics_all() { clear(); }

		void clear()
		{
			m_rgb.clear();
			m_rgba.clear();
			m_rg.clear();
			m_r.clear();
			m_g.clear();
			m_b.clear();
			m_a.clear();
			m_y709.clear();
			m_y601.clear();
		}
	};

	// -------------------------------------------------------------------------
	// Direct Fast Metrics APIs (strictly single-threaded by default!)
	//
	// Precondition: basisu_encoder_init() must be called first (not after
	// basisu_encoder_deinit()). Uninitialized calls assert in Debug and fail
	// closed in Release (log to stderr, zero outputs, return false / no-op).
	//
	// pJob_pool: Optional explicit opt-in multi-threading. Leave nullptr (the default)
	// for single-threaded execution. ONLY pass a non-null job_pool* if you are 100%
	// certain (1) the calling thread is NOT already a worker inside pJob_pool, and
	// (2) no other thread is concurrently submitting to or waiting on pJob_pool.
	// -------------------------------------------------------------------------

	bool calc_ldr_image_metrics_fast(
		const image& a, const image& b,
		uint32_t first_chan, uint32_t total_chans,
		bool avg_comp_error, bool use_601_luma,
		image_metrics& out,
		job_pool* pJob_pool = nullptr);

	bool calc_ldr_image_metrics_fast_ex(
		const image& a, const image& b,
		uint32_t first_chan, uint32_t total_chans,
		bool avg_comp_error, bool use_601_luma,
		image_metrics& out,
		metrics_simd_backend backend,
		job_pool* pJob_pool = nullptr);

	bool calc_ldr_image_metrics_all_fast(
		const image& a, const image& b,
		ldr_image_metrics_all& out,
		job_pool* pJob_pool = nullptr);

	bool calc_ldr_image_metrics_all_fast_ex(
		const image& a, const image& b,
		ldr_image_metrics_all& out,
		metrics_simd_backend backend,
		job_pool* pJob_pool = nullptr);

	// chan: 0..3 for R/G/B/A, or (int)psnr_hvs_channel_use::cUse601Y8Bit (-1) / cUse601YFloat (-2).
	bool psnr_hvs_compute_chan_fast(
		const image& a, const image& b,
		int chan,
		psnr_hvs_chan_metrics& res,
		job_pool* pJob_pool = nullptr);

	bool psnr_hvs_compute_chan_fast_ex(
		const image& a, const image& b,
		int chan,
		psnr_hvs_chan_metrics& res,
		metrics_simd_backend backend,
		job_pool* pJob_pool = nullptr);

	bool psnr_hvs_compute_metrics_fast(
		const image& a, const image& b,
		psnr_hvs_metrics& res,
		job_pool* pJob_pool = nullptr);

	bool psnr_hvs_compute_metrics_fast_ex(
		const image& a, const image& b,
		psnr_hvs_metrics& res,
		metrics_simd_backend backend,
		job_pool* pJob_pool = nullptr);

	void print_ldr_image_metrics_fast(const image& a, const image& b, job_pool* pJob_pool = nullptr);
	bool print_psnr_hvs_image_metrics_fast(const image& a, const image& b, job_pool* pJob_pool = nullptr);

	// -------------------------------------------------------------------------
	// Old-Oracle vs. New-Fast Dispatch & Live Verification Helpers
	// (The three *_equal_bitwise() helpers are pure value comparisons and do
	//  not require initialization. All *_maybe_fast() helpers below require
	//  basisu_encoder_init() to have been called; uninitialized calls assert
	//  in Debug and fail closed in Release (zeroing any output struct). All
	//  are strictly single-threaded by default; verify_override == true runs
	//  both engines even when use_fast is false and returns false on any
	//  mismatch beyond the build's documented tolerance (0 ULP on standard
	//  IEEE-754 float32 builds without FMA contraction).)
	// -------------------------------------------------------------------------

	bool image_metrics_equal_bitwise(const image_metrics& a, const image_metrics& b);
	bool psnr_hvs_chan_metrics_equal_bitwise(const psnr_hvs_chan_metrics& a, const psnr_hvs_chan_metrics& b);
	bool psnr_hvs_metrics_equal_bitwise(const psnr_hvs_metrics& a, const psnr_hvs_metrics& b);

	bool calc_ldr_image_metrics_maybe_fast(
		const image& a, const image& b,
		uint32_t first_chan, uint32_t total_chans,
		bool avg_comp_error, bool use_601_luma,
		image_metrics& out,
		int use_fast_override = -1,
		bool verify_override = false);

	bool calc_ldr_image_metrics_all_maybe_fast(
		const image& a, const image& b,
		ldr_image_metrics_all& out,
		int use_fast_override = -1,
		bool verify_override = false);

	bool psnr_hvs_compute_metrics_maybe_fast(
		const image& a, const image& b,
		psnr_hvs_metrics& out,
		int use_fast_override = -1,
		bool verify_override = false);

	bool print_ldr_image_metrics_maybe_fast(
		const image& a, const image& b,
		int use_fast_override = -1,
		bool verify_override = false);

	bool print_psnr_hvs_image_metrics_maybe_fast(
		const image& a, const image& b,
		int use_fast_override = -1,
		bool verify_override = false);

} // namespace basisu
