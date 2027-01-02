// basisu_enc.cpp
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
// Place BEFORE any #pragma fp_contract(off) / #pragma GCC optimize("fp-contract=off") /
// #pragma clang fp contract(off) so probes observe the TU's compiler command-line flags.
// Fast-math detection is ALWAYS active; FP-contraction detection is controlled by BASISU_DETECT_FP_CONTRACTION (default 1).
#ifndef BASISU_DETECT_FP_CONTRACTION
#define BASISU_DETECT_FP_CONTRACTION 1
#endif

#include <cfloat>
#include <cstdint>
#include <cstring>

#if defined(_MSC_VER) && !defined(__clang__)
	#define BASISU_FP_PROBE_NOINLINE __declspec(noinline)
	#define BASISU_FP_PROBE_RESTRICT __restrict
#elif defined(__GNUC__) || defined(__clang__)
	#define BASISU_FP_PROBE_NOINLINE __attribute__((noinline))
	#define BASISU_FP_PROBE_RESTRICT __restrict__
#else
	#define BASISU_FP_PROBE_NOINLINE
	#define BASISU_FP_PROBE_RESTRICT
#endif

namespace basisu
{
namespace fp_probe_detail
{
#if BASISU_DETECT_FP_CONTRACTION
	// 1. double 1 +- 2^-52 (exact product = 1 - 2^-104):
	//    Rounds to 1.0 in BOTH 53-bit IEEE double AND 64-bit x87 extended (FLT_EVAL_METHOD == 2).
	//    Zero false positives on Linux -m32 x87 and MSVC x86!
	static BASISU_FP_PROBE_NOINLINE bool muladd_f64_contracted(double a, double b, double c)
	{
		return (a * b + c) != 0.0;
	}

#if !defined(FLT_EVAL_METHOD) || ((FLT_EVAL_METHOD != 1) && (FLT_EVAL_METHOD != 2))
	// 2. 4-lane vectorizable float32 loop (1 +- 2^-23, exact product = 1 - 2^-46):
	//    Catches WASM -msimd128 -mrelaxed-simd (f32x4.relaxed_madd, where ALL scalar probes are blind)
	//    AND catches MSVC /fp:fast vectorized FMA leaks even when #pragma fp_contract(off) is active.
	//    Excluded only when float evaluates at double/x87 precision (1 or 2); keeps FLT_EVAL_METHOD == -1 enabled (MSVC /fp:fast).
	static BASISU_FP_PROBE_NOINLINE void muladd_f32x4(
		const float* BASISU_FP_PROBE_RESTRICT a,
		const float* BASISU_FP_PROBE_RESTRICT b,
		const float* BASISU_FP_PROBE_RESTRICT c,
		float* BASISU_FP_PROBE_RESTRICT out)
	{
		for (int i = 0; i < 4; ++i)
			out[i] = a[i] * b[i] + c[i];
	}

	// 3. Scalar float32 probe returning bool (never float, avoiding MSVC x86 cdecl st(0) 53-bit ABI trap).
	static BASISU_FP_PROBE_NOINLINE bool muladd_f32_contracted(float a, float b, float c)
	{
		return (a * b + c) != 0.0f;
	}
#endif
#endif // BASISU_DETECT_FP_CONTRACTION

	// --- Fast-math / unsafe-FP / FTZ-DAZ runtime probes (all NOINLINE, non-volatile params, x87-safe) ---

	static BASISU_FP_PROBE_NOINLINE bool probe_nan_eq_broken(float qnan)
	{
		return (qnan == qnan); // IEEE-754: false; -ffast-math / -ffinite-math-only / /fp:fast: true
	}

	static BASISU_FP_PROBE_NOINLINE bool probe_inf_sub_broken(float pos_inf)
	{
		return (pos_inf - pos_inf) == 0.0f; // IEEE-754: NaN == 0 -> false; unsafe/finite: true
	}

	static BASISU_FP_PROBE_NOINLINE bool probe_assoc_broken(float one)
	{
		// 2^70 exceeds even 64-bit x87 extended significand -> zero false positives on -m32 x87 & MSVC x86!
		return ((one + 1180591620717411303424.0f) - 1180591620717411303424.0f) != 0.0f;
	}

	static BASISU_FP_PROBE_NOINLINE bool probe_signed_zero_broken(float neg_zero)
	{
		float r = neg_zero + 0.0f; // IEEE-754: (-0.0f) + (+0.0f) MUST be +0.0f (0x00000000)
		uint32_t bits = 0;
		std::memcpy(&bits, &r, sizeof(bits));
		return bits != 0u; // -fno-signed-zeros / -ffast-math / /fp:fast keeps -0.0f (0x80000000)
	}

	static BASISU_FP_PROBE_NOINLINE bool probe_recip_broken(float forty_one, float one, float three)
	{
		// 41.0f * (1.0f / 41.0f) == 0x3f7fffff != 1.0f in IEEE-754 binary32 (-freciprocal-math / -ffast-math / /fp:fast).
		// 1.0f / 3.0f must also round to exact 0x3eaaaaabU (-mrecip / approximate rcpss).
		const float q13 = one / three;
		uint32_t q13_bits = 0;
		std::memcpy(&q13_bits, &q13, sizeof(q13_bits));
		return ((forty_one / 41.0f) != 1.0f) || (q13_bits != 0x3eaaaaabU);
	}

	static BASISU_FP_PROBE_NOINLINE bool probe_ftz_daz_active(float flt_min_val, float subnormal_val)
	{
		// Detects MXCSR FTZ/DAZ, ARM64 FPCR.FZ, or crtfastmath.o linked anywhere in the process.
		return ((flt_min_val * 0.5f) == 0.0f) || ((subnormal_val * 2.0f) == 0.0f);
	}

	static BASISU_FP_PROBE_NOINLINE bool probe_rounding_mode_non_default(float one, float three_qtr_ulp, float half_ulp)
	{
		// Exact binary32 normal inputs (unaffected by FTZ/DAZ or FMA contraction, exact in 64-bit x87 extended
		// before the forced 32-bit memcpy store):
		//   1.0f + 3*2^-25 -> 0x3f800001 in FE_TONEAREST/FE_UPWARD;   0x3f800000 in FE_DOWNWARD/FE_TOWARDZERO
		//  -1.0f - 3*2^-25 -> 0xbf800001 in FE_TONEAREST/FE_DOWNWARD; 0xbf800000 in FE_UPWARD/FE_TOWARDZERO
		//   1.0f + 2^-24   -> 0x3f800000 in FE_TONEAREST (tie-even);  0x3f800001 in FE_UPWARD / tie-away
		const float p = one + three_qtr_ulp;
		const float n = (-one) - three_qtr_ulp;
		const float h = one + half_ulp;
		uint32_t pb = 0, nb = 0, hb = 0;
		std::memcpy(&pb, &p, sizeof(pb));
		std::memcpy(&nb, &n, sizeof(nb));
		std::memcpy(&hb, &h, sizeof(hb));
		return (pb != 0x3f800001u) || (nb != 0xbf800001u) || (hb != 0x3f800000u);
	}

	static float bits_to_f32(uint32_t u)
	{
		// Load through volatile uint32_t so compilers (e.g. ARM64 GCC 14 -ffast-math) cannot
		// constant-fold -0.0f bit-patterns to +0.0f before storing to volatile float.
		volatile uint32_t vu = u;
		const uint32_t tmp = vu;
		float f = 0.0f;
		std::memcpy(&f, &tmp, sizeof(f));
		return f;
	}

	static bool fp_contraction_active()
	{
#if BASISU_DETECT_FP_CONTRACTION
		volatile double da = 1.0 + 1.0 / 4503599627370496.0; // 1 + 2^-52 (0x3ff0000000000001)
		volatile double db = 1.0 - 1.0 / 4503599627370496.0; // 1 - 2^-52 (0x3feffffffffffffe)
		volatile double dc = -1.0;
		if (muladd_f64_contracted(da, db, dc))
			return true;

#if !defined(FLT_EVAL_METHOD) || ((FLT_EVAL_METHOD != 1) && (FLT_EVAL_METHOD != 2))
		volatile float fa = 1.0f + 1.0f / 8388608.0f; // 1 + 2^-23 (0x3f800001)
		volatile float fb = 1.0f - 1.0f / 8388608.0f; // 1 - 2^-23 (0x3f7ffffe)
		volatile float fc = -1.0f;
		if (muladd_f32_contracted(fa, fb, fc))
			return true;

		float va[4] = { fa, fa, fa, fa };
		float vb[4] = { fb, fb, fb, fb };
		float vc[4] = { fc, fc, fc, fc };
		float vout[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		muladd_f32x4(va, vb, vc, vout);
		if ((vout[0] != 0.0f) || (vout[1] != 0.0f) || (vout[2] != 0.0f) || (vout[3] != 0.0f))
			return true;
#endif
#endif // BASISU_DETECT_FP_CONTRACTION

		return false;
	}
} // namespace fp_probe_detail
} // namespace basisu
#undef BASISU_FP_PROBE_NOINLINE
#undef BASISU_FP_PROBE_RESTRICT

#include "basisu_enc.h"

// Warn when compiling with optimizations enabled (__OPTIMIZE__ on GCC/Clang/Emscripten/clang-cl) without NDEBUG,
// or with MSVC cl.exe when neither NDEBUG nor BASISU_DEBUG_CHECKS/_DEBUG is set: assertions remain active and can
// significantly hurt encoding performance.
// Suppressed when BASISU_DEBUG_CHECKS is enabled (which requires NDEBUG undefined, including _DEBUG/DEBUG builds)
// or when BASISU_NO_OPTIMIZED_ASSERT_WARNING is defined (non-zero or empty).
#if defined(__OPTIMIZE__) && !defined(NDEBUG) && !BASISU_DEBUG_CHECKS && !BASISU_NO_OPTIMIZED_ASSERT_WARNING
	#if defined(__GNUC__) || defined(__clang__)
		#warning "Building Basis Universal encoder with optimizations enabled (__OPTIMIZE__) but NDEBUG is not defined: assertions remain active and will reduce performance. Define -DNDEBUG for Release builds (or -DBASISU_NO_OPTIMIZED_ASSERT_WARNING to silence)."
	#else
		#pragma message("Warning: Building Basis Universal encoder with optimizations enabled (__OPTIMIZE__) but NDEBUG is not defined: assertions remain active and will reduce performance. Define -DNDEBUG for Release builds (or -DBASISU_NO_OPTIMIZED_ASSERT_WARNING to silence).")
	#endif
#elif defined(_MSC_VER) && !defined(__clang__) && !defined(NDEBUG) && !BASISU_DEBUG_CHECKS && !BASISU_NO_OPTIMIZED_ASSERT_WARNING && !((defined(_DEBUG) && ((0 - _DEBUG - 1) != -1)) || (defined(DEBUG) && ((0 - DEBUG - 1) != -1)))
	#pragma message("Warning: Building Basis Universal encoder with MSVC without _DEBUG or NDEBUG defined: assertions remain active and will reduce performance. Define /DNDEBUG for Release builds (or /DBASISU_NO_OPTIMIZED_ASSERT_WARNING to silence).")
#endif
#include "basisu_resampler.h"
#include "basisu_resampler_fast.h"
#include "basisu_resampler_filters.h"
#include <memory>
#include <atomic>
#include "basisu_etc.h"
#include "../transcoder/basisu_transcoder.h"
#include "basisu_bc7enc.h"
#include "basisu_bc7e_scalar.h"
#include "basisu_opencl.h"
#include "basisu_uastc_enc.h"
#include "basisu_uastc_hdr_4x4_enc.h"
#include "basisu_astc_hdr_6x6_enc.h"
#include "basisu_astc_ldr_common.h"
#include "basisu_astc_ldr_encode.h"
#include "basisu_astc_ldr_gencode.h"
#include "basisu_astc_ldr_gencode_cpuid.h"
// The one compiled copy of basisu::job_pool (transcoder/basisu_job_pool.h) for the encoder library.
#define BASISU_JOB_POOL_IMPLEMENTATION
#include "../transcoder/basisu_job_pool.h"

#include <vector>
#include <limits>
#include <cfloat>
#include <locale.h>
#if defined(__APPLE__) || defined(__FreeBSD__)
#include <xlocale.h>
#endif
#include <time.h> // clock_gettime()/CLOCK_MONOTONIC for interval_timer (non-Windows)

#define TINYEXR_USE_MINIZ (0)
#include "3rdparty/tinyexr.h"

#ifndef MINIZ_HEADER_FILE_ONLY
#define MINIZ_HEADER_FILE_ONLY
#endif
#ifndef MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#endif
#include "basisu_miniz.h"

#if BASISU_SUPPORT_FPNG
#include "fpng2.h"
#endif

// qoi.h is only used for writing .QOI (qoi_encode()); .QOI files are read with Wuffs. No qoi_read()/qoi_write() (stdio) either.
#define QOI_NO_STDIO
#define QOI_IMPLEMENTATION
#include "3rdparty/qoi.h"

// Wuffs (https://github.com/google/wuffs, 3rdparty/wuffs/wuffs-v0.4.c): declarations only. The implementation is compiled once, in its
// own translation unit with its warnings silenced: 3rdparty/wuffs/basisu_wuffs.cpp. Both include the same configuration header.
#include "../3rdparty/wuffs/basisu_wuffs_config.h"
#include "../3rdparty/wuffs/wuffs-v0.4.c"

#if defined(_WIN32)
// For QueryPerformanceCounter/QueryPerformanceFrequency
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/stat.h>	// stat(), realpath(), getcwd() for get_file_id()/get_path_key()/get_path_status()
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <unistd.h>
#endif

namespace basisu
{
	uint64_t interval_timer::g_init_ticks, interval_timer::g_freq;
	double interval_timer::g_timer_freq;

	bool g_cpu_supports_sse41 = false;
	bool g_cpu_supports_avx2 = false;
	bool g_use_simd_if_available = true;

	void detect_avx2()
	{
		astcg::cpu_caps caps;
		astcg::detect_cpu_caps(caps);
		g_cpu_supports_avx2 = caps.m_has_avx2;
	}

	uint64_t get_lib_transcoder_config_fingerprint()
	{
		constexpr uint64_t k = basist::get_build_config_fingerprint(); // evaluated here, with this TU's configuration
		return k;
	}

	fast_linear_to_srgb g_fast_linear_to_srgb;
		
	uint8_t g_hamming_dist[256] =
	{
		0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4,
		1, 2, 2, 3, 2, 3, 3, 4, 2, 3, 3, 4, 3, 4, 4, 5,
		1, 2, 2, 3, 2, 3, 3, 4, 2, 3, 3, 4, 3, 4, 4, 5,
		2, 3, 3, 4, 3, 4, 4, 5, 3, 4, 4, 5, 4, 5, 5, 6,
		1, 2, 2, 3, 2, 3, 3, 4, 2, 3, 3, 4, 3, 4, 4, 5,
		2, 3, 3, 4, 3, 4, 4, 5, 3, 4, 4, 5, 4, 5, 5, 6,
		2, 3, 3, 4, 3, 4, 4, 5, 3, 4, 4, 5, 4, 5, 5, 6,
		3, 4, 4, 5, 4, 5, 5, 6, 4, 5, 5, 6, 5, 6, 6, 7,
		1, 2, 2, 3, 2, 3, 3, 4, 2, 3, 3, 4, 3, 4, 4, 5,
		2, 3, 3, 4, 3, 4, 4, 5, 3, 4, 4, 5, 4, 5, 5, 6,
		2, 3, 3, 4, 3, 4, 4, 5, 3, 4, 4, 5, 4, 5, 5, 6,
		3, 4, 4, 5, 4, 5, 5, 6, 4, 5, 5, 6, 5, 6, 6, 7,
		2, 3, 3, 4, 3, 4, 4, 5, 3, 4, 4, 5, 4, 5, 5, 6,
		3, 4, 4, 5, 4, 5, 5, 6, 4, 5, 5, 6, 5, 6, 6, 7,
		3, 4, 4, 5, 4, 5, 5, 6, 4, 5, 5, 6, 5, 6, 6, 7,
		4, 5, 5, 6, 5, 6, 6, 7, 5, 6, 6, 7, 6, 7, 7, 8
	};

	// This is a Public Domain 8x8 font from here:
	// https://github.com/dhepper/font8x8/blob/master/font8x8_basic.h
	const uint8_t g_debug_font8x8_basic[127 - 32 + 1][8] = 
	{
	 { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},	// U+0020 ( )
	 { 0x18, 0x3C, 0x3C, 0x18, 0x18, 0x00, 0x18, 0x00},   // U+0021 (!)
	 { 0x36, 0x36, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},   // U+0022 (")
	 { 0x36, 0x36, 0x7F, 0x36, 0x7F, 0x36, 0x36, 0x00},   // U+0023 (#)
	 { 0x0C, 0x3E, 0x03, 0x1E, 0x30, 0x1F, 0x0C, 0x00},   // U+0024 ($)
	 { 0x00, 0x63, 0x33, 0x18, 0x0C, 0x66, 0x63, 0x00},   // U+0025 (%)
	 { 0x1C, 0x36, 0x1C, 0x6E, 0x3B, 0x33, 0x6E, 0x00},   // U+0026 (&)
	 { 0x06, 0x06, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00},   // U+0027 (')
	 { 0x18, 0x0C, 0x06, 0x06, 0x06, 0x0C, 0x18, 0x00},   // U+0028 (()
	 { 0x06, 0x0C, 0x18, 0x18, 0x18, 0x0C, 0x06, 0x00},   // U+0029 ())
	 { 0x00, 0x66, 0x3C, 0xFF, 0x3C, 0x66, 0x00, 0x00},   // U+002A (*)
	 { 0x00, 0x0C, 0x0C, 0x3F, 0x0C, 0x0C, 0x00, 0x00},   // U+002B (+)
	 { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C, 0x06},   // U+002C (,)
	 { 0x00, 0x00, 0x00, 0x3F, 0x00, 0x00, 0x00, 0x00},   // U+002D (-)
	 { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C, 0x00},   // U+002E (.)
	 { 0x60, 0x30, 0x18, 0x0C, 0x06, 0x03, 0x01, 0x00},   // U+002F (/)
	 { 0x3E, 0x63, 0x73, 0x7B, 0x6F, 0x67, 0x3E, 0x00},   // U+0030 (0)
	 { 0x0C, 0x0E, 0x0C, 0x0C, 0x0C, 0x0C, 0x3F, 0x00},   // U+0031 (1)
	 { 0x1E, 0x33, 0x30, 0x1C, 0x06, 0x33, 0x3F, 0x00},   // U+0032 (2)
	 { 0x1E, 0x33, 0x30, 0x1C, 0x30, 0x33, 0x1E, 0x00},   // U+0033 (3)
	 { 0x38, 0x3C, 0x36, 0x33, 0x7F, 0x30, 0x78, 0x00},   // U+0034 (4)
	 { 0x3F, 0x03, 0x1F, 0x30, 0x30, 0x33, 0x1E, 0x00},   // U+0035 (5)
	 { 0x1C, 0x06, 0x03, 0x1F, 0x33, 0x33, 0x1E, 0x00},   // U+0036 (6)
	 { 0x3F, 0x33, 0x30, 0x18, 0x0C, 0x0C, 0x0C, 0x00},   // U+0037 (7)
	 { 0x1E, 0x33, 0x33, 0x1E, 0x33, 0x33, 0x1E, 0x00},   // U+0038 (8)
	 { 0x1E, 0x33, 0x33, 0x3E, 0x30, 0x18, 0x0E, 0x00},   // U+0039 (9)
	 { 0x00, 0x0C, 0x0C, 0x00, 0x00, 0x0C, 0x0C, 0x00},   // U+003A (:)
	 { 0x00, 0x0C, 0x0C, 0x00, 0x00, 0x0C, 0x0C, 0x06},   // U+003B (;)
	 { 0x18, 0x0C, 0x06, 0x03, 0x06, 0x0C, 0x18, 0x00},   // U+003C (<)
	 { 0x00, 0x00, 0x3F, 0x00, 0x00, 0x3F, 0x00, 0x00},   // U+003D (=)
	 { 0x06, 0x0C, 0x18, 0x30, 0x18, 0x0C, 0x06, 0x00},   // U+003E (>)
	 { 0x1E, 0x33, 0x30, 0x18, 0x0C, 0x00, 0x0C, 0x00},   // U+003F (?)
	 { 0x3E, 0x63, 0x7B, 0x7B, 0x7B, 0x03, 0x1E, 0x00},   // U+0040 (@)
	 { 0x0C, 0x1E, 0x33, 0x33, 0x3F, 0x33, 0x33, 0x00},   // U+0041 (A)
	 { 0x3F, 0x66, 0x66, 0x3E, 0x66, 0x66, 0x3F, 0x00},   // U+0042 (B)
	 { 0x3C, 0x66, 0x03, 0x03, 0x03, 0x66, 0x3C, 0x00},   // U+0043 (C)
	 { 0x1F, 0x36, 0x66, 0x66, 0x66, 0x36, 0x1F, 0x00},   // U+0044 (D)
	 { 0x7F, 0x46, 0x16, 0x1E, 0x16, 0x46, 0x7F, 0x00},   // U+0045 (E)
	 { 0x7F, 0x46, 0x16, 0x1E, 0x16, 0x06, 0x0F, 0x00},   // U+0046 (F)
	 { 0x3C, 0x66, 0x03, 0x03, 0x73, 0x66, 0x7C, 0x00},   // U+0047 (G)
	 { 0x33, 0x33, 0x33, 0x3F, 0x33, 0x33, 0x33, 0x00},   // U+0048 (H)
	 { 0x1E, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x1E, 0x00},   // U+0049 (I)
	 { 0x78, 0x30, 0x30, 0x30, 0x33, 0x33, 0x1E, 0x00},   // U+004A (J)
	 { 0x67, 0x66, 0x36, 0x1E, 0x36, 0x66, 0x67, 0x00},   // U+004B (K)
	 { 0x0F, 0x06, 0x06, 0x06, 0x46, 0x66, 0x7F, 0x00},   // U+004C (L)
	 { 0x63, 0x77, 0x7F, 0x7F, 0x6B, 0x63, 0x63, 0x00},   // U+004D (M)
	 { 0x63, 0x67, 0x6F, 0x7B, 0x73, 0x63, 0x63, 0x00},   // U+004E (N)
	 { 0x1C, 0x36, 0x63, 0x63, 0x63, 0x36, 0x1C, 0x00},   // U+004F (O)
	 { 0x3F, 0x66, 0x66, 0x3E, 0x06, 0x06, 0x0F, 0x00},   // U+0050 (P)
	 { 0x1E, 0x33, 0x33, 0x33, 0x3B, 0x1E, 0x38, 0x00},   // U+0051 (Q)
	 { 0x3F, 0x66, 0x66, 0x3E, 0x36, 0x66, 0x67, 0x00},   // U+0052 (R)
	 { 0x1E, 0x33, 0x07, 0x0E, 0x38, 0x33, 0x1E, 0x00},   // U+0053 (S)
	 { 0x3F, 0x2D, 0x0C, 0x0C, 0x0C, 0x0C, 0x1E, 0x00},   // U+0054 (T)
	 { 0x33, 0x33, 0x33, 0x33, 0x33, 0x33, 0x3F, 0x00},   // U+0055 (U)
	 { 0x33, 0x33, 0x33, 0x33, 0x33, 0x1E, 0x0C, 0x00},   // U+0056 (V)
	 { 0x63, 0x63, 0x63, 0x6B, 0x7F, 0x77, 0x63, 0x00},   // U+0057 (W)
	 { 0x63, 0x63, 0x36, 0x1C, 0x1C, 0x36, 0x63, 0x00},   // U+0058 (X)
	 { 0x33, 0x33, 0x33, 0x1E, 0x0C, 0x0C, 0x1E, 0x00},   // U+0059 (Y)
	 { 0x7F, 0x63, 0x31, 0x18, 0x4C, 0x66, 0x7F, 0x00},   // U+005A (Z)
	 { 0x1E, 0x06, 0x06, 0x06, 0x06, 0x06, 0x1E, 0x00},   // U+005B ([)
	 { 0x03, 0x06, 0x0C, 0x18, 0x30, 0x60, 0x40, 0x00},   // U+005C (\)
	 { 0x1E, 0x18, 0x18, 0x18, 0x18, 0x18, 0x1E, 0x00},   // U+005D (])
	 { 0x08, 0x1C, 0x36, 0x63, 0x00, 0x00, 0x00, 0x00},   // U+005E (^)
	 { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF},   // U+005F (_)
	 { 0x0C, 0x0C, 0x18, 0x00, 0x00, 0x00, 0x00, 0x00},   // U+0060 (`)
	 { 0x00, 0x00, 0x1E, 0x30, 0x3E, 0x33, 0x6E, 0x00},   // U+0061 (a)
	 { 0x07, 0x06, 0x06, 0x3E, 0x66, 0x66, 0x3B, 0x00},   // U+0062 (b)
	 { 0x00, 0x00, 0x1E, 0x33, 0x03, 0x33, 0x1E, 0x00},   // U+0063 (c)
	 { 0x38, 0x30, 0x30, 0x3e, 0x33, 0x33, 0x6E, 0x00},   // U+0064 (d)
	 { 0x00, 0x00, 0x1E, 0x33, 0x3f, 0x03, 0x1E, 0x00},   // U+0065 (e)
	 { 0x1C, 0x36, 0x06, 0x0f, 0x06, 0x06, 0x0F, 0x00},   // U+0066 (f)
	 { 0x00, 0x00, 0x6E, 0x33, 0x33, 0x3E, 0x30, 0x1F},   // U+0067 (g)
	 { 0x07, 0x06, 0x36, 0x6E, 0x66, 0x66, 0x67, 0x00},   // U+0068 (h)
	 { 0x0C, 0x00, 0x0E, 0x0C, 0x0C, 0x0C, 0x1E, 0x00},   // U+0069 (i)
	 { 0x30, 0x00, 0x30, 0x30, 0x30, 0x33, 0x33, 0x1E},   // U+006A (j)
	 { 0x07, 0x06, 0x66, 0x36, 0x1E, 0x36, 0x67, 0x00},   // U+006B (k)
	 { 0x0E, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x1E, 0x00},   // U+006C (l)
	 { 0x00, 0x00, 0x33, 0x7F, 0x7F, 0x6B, 0x63, 0x00},   // U+006D (m)
	 { 0x00, 0x00, 0x1F, 0x33, 0x33, 0x33, 0x33, 0x00},   // U+006E (n)
	 { 0x00, 0x00, 0x1E, 0x33, 0x33, 0x33, 0x1E, 0x00},   // U+006F (o)
	 { 0x00, 0x00, 0x3B, 0x66, 0x66, 0x3E, 0x06, 0x0F},   // U+0070 (p)
	 { 0x00, 0x00, 0x6E, 0x33, 0x33, 0x3E, 0x30, 0x78},   // U+0071 (q)
	 { 0x00, 0x00, 0x3B, 0x6E, 0x66, 0x06, 0x0F, 0x00},   // U+0072 (r)
	 { 0x00, 0x00, 0x3E, 0x03, 0x1E, 0x30, 0x1F, 0x00},   // U+0073 (s)
	 { 0x08, 0x0C, 0x3E, 0x0C, 0x0C, 0x2C, 0x18, 0x00},   // U+0074 (t)
	 { 0x00, 0x00, 0x33, 0x33, 0x33, 0x33, 0x6E, 0x00},   // U+0075 (u)
	 { 0x00, 0x00, 0x33, 0x33, 0x33, 0x1E, 0x0C, 0x00},   // U+0076 (v)
	 { 0x00, 0x00, 0x63, 0x6B, 0x7F, 0x7F, 0x36, 0x00},   // U+0077 (w)
	 { 0x00, 0x00, 0x63, 0x36, 0x1C, 0x36, 0x63, 0x00},   // U+0078 (x)
	 { 0x00, 0x00, 0x33, 0x33, 0x33, 0x3E, 0x30, 0x1F},   // U+0079 (y)
	 { 0x00, 0x00, 0x3F, 0x19, 0x0C, 0x26, 0x3F, 0x00},   // U+007A (z)
	 { 0x38, 0x0C, 0x0C, 0x07, 0x0C, 0x0C, 0x38, 0x00},   // U+007B ({)
	 { 0x18, 0x18, 0x18, 0x00, 0x18, 0x18, 0x18, 0x00},   // U+007C (|)
	 { 0x07, 0x0C, 0x0C, 0x38, 0x0C, 0x0C, 0x07, 0x00},   // U+007D (})
	 { 0x6E, 0x3B, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},   // U+007E (~)
	 { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}    // U+007F
	};

	bool g_library_initialized;
	std::mutex g_encoder_init_mutex;

	float g_srgb_to_linear_table[256];

	static const int RESAMPLE_LINEAR_TO_SRGB_TABLE_SIZE = 8192;
	static float g_resample_u8_to_linear_table[256];
	static float g_resample_srgb_to_linear_table[256];
	static uint8_t g_resample_linear_to_srgb_table[RESAMPLE_LINEAR_TO_SRGB_TABLE_SIZE];
	static std::atomic<bool> g_resample_luts_initialized(false);

	static void init_resample_luts()
	{
		if (g_resample_luts_initialized.load(std::memory_order_acquire))
			return;
		for (int i = 0; i < 256; ++i)
		{
			g_resample_u8_to_linear_table[i] = (float)i * (1.0f / 255.0f);
			g_resample_srgb_to_linear_table[i] = srgb_to_linear((float)i * (1.0f / 255.0f));
		}
		for (int i = 0; i < RESAMPLE_LINEAR_TO_SRGB_TABLE_SIZE; ++i)
			g_resample_linear_to_srgb_table[i] = (uint8_t)clamp<int>((int)(255.0f * linear_to_srgb((float)i * (1.0f / (RESAMPLE_LINEAR_TO_SRGB_TABLE_SIZE - 1))) + .5f), 0, 255);
		g_resample_luts_initialized.store(true, std::memory_order_release);
	}

	static void ensure_resample_luts_initialized()
	{
		if (g_resample_luts_initialized.load(std::memory_order_acquire))
			return;
		std::lock_guard<std::mutex> lock(g_encoder_init_mutex);
		init_resample_luts();
	}
		
	void init_srgb_to_linear_table()
	{
		for (int i = 0; i < 256; ++i)
			g_srgb_to_linear_table[i] = srgb_to_linear((float)i * (1.0f / 255.0f));
	}

	// Global constructor sanity check: a workaround for WASI hosts that don't run C++ global constructors (dynamic initializers), e.g. a WASI
	// "command" module whose exports are called without running _start. In that case every C++ global with a dynamic initializer silently stays
	// zero (and e.g. the encoder quietly produces worse output).
	// The check object below is only set by its constructor, which isn't constexpr, so this is dynamic initialization: it runs with the other
	// global constructors at startup, and if they never run the check detects it. The member is volatile so that, in practice, optimizers
	// don't fold the constructor's write into static (constant initialized) data. This is a practical guarantee, not a language one: the
	// standard permits a dynamic initialization to be performed statically if it yields the same value.
	const uint32_t ENCODER_GLOBAL_CTOR_CHECK_MAGIC = 0xC7E1A5EDU;

	struct encoder_global_ctor_check
	{
		volatile uint32_t m_magic;

		encoder_global_ctor_check() { m_magic = ENCODER_GLOBAL_CTOR_CHECK_MAGIC; }
	};

	static encoder_global_ctor_check g_encoder_global_ctor_check;

	bool basisu_encoder_global_ctors_were_called()
	{
		return g_encoder_global_ctor_check.m_magic == ENCODER_GLOBAL_CTOR_CHECK_MAGIC;
	}

	fp_env_status check_fp_environment()
	{
		fp_env_status st;
		memset(&st, 0, sizeof(st));

#if (defined(__FAST_MATH__) && (__FAST_MATH__ != 0)) || \
	(defined(_M_FP_FAST) && (_M_FP_FAST != 0)) || \
	(defined(__FINITE_MATH_ONLY__) && (__FINITE_MATH_ONLY__ != 0)) || \
	(defined(__NO_SIGNED_ZEROS__) && (__NO_SIGNED_ZEROS__ != 0)) || \
	(defined(__ASSOCIATIVE_MATH__) && (__ASSOCIATIVE_MATH__ != 0)) || \
	(defined(__RECIPROCAL_MATH__) && (__RECIPROCAL_MATH__ != 0))
		st.m_fast_math_macro = true;
#endif

		volatile float v_qnan = fp_probe_detail::bits_to_f32(0x7fc00000u);
		volatile float v_inf  = fp_probe_detail::bits_to_f32(0x7f800000u);
		volatile float v_one  = 1.0f;
		volatile float v_three = 3.0f;
		volatile float v_neg0 = fp_probe_detail::bits_to_f32(0x80000000u);
		volatile float v_41   = 41.0f;
		volatile float v_fmin = fp_probe_detail::bits_to_f32(0x00800000u); // FLT_MIN
		volatile float v_sub  = fp_probe_detail::bits_to_f32(0x00400000u); // FLT_MIN * 0.5f
		volatile float v_3qtr = 3.0f / 33554432.0f; // 3 * 2^-25 (exact binary32 normal)
		volatile float v_half = 1.0f / 16777216.0f; // 2^-24     (exact binary32 normal)

		st.m_non_default_rounding = fp_probe_detail::probe_rounding_mode_non_default(v_one, v_3qtr, v_half);
		st.m_no_nans = fp_probe_detail::probe_nan_eq_broken(v_qnan) || fp_probe_detail::probe_inf_sub_broken(v_inf);
		st.m_ftz_daz = fp_probe_detail::probe_ftz_daz_active(v_fmin, v_sub);

		// Only run FE_TONEAREST-assuming probes when default rounding is active, so a non-default rounding mode
		// reports m_non_default_rounding cleanly without cascading false fast-math / FMA flags.
		if (!st.m_non_default_rounding)
		{
			st.m_reassociation = fp_probe_detail::probe_assoc_broken(v_one);
			st.m_signed_zero_broken = fp_probe_detail::probe_signed_zero_broken(v_neg0);
			st.m_reciprocal_approx = fp_probe_detail::probe_recip_broken(v_41, v_one, v_three);
			st.m_fma_contract = fp_probe_detail::fp_contraction_active();
		}

		st.m_fast_math = st.m_fast_math_macro || st.m_no_nans || st.m_reassociation || st.m_signed_zero_broken || st.m_reciprocal_approx;
		st.m_ok = !st.m_fast_math && !st.m_fma_contract && !st.m_ftz_daz && !st.m_non_default_rounding;
		return st;
	}

	static void report_unsafe_fp_environment()
	{
		const fp_env_status st = check_fp_environment();
		if (st.m_ok)
			return;

		if (st.m_fma_contract && !st.m_fast_math && !st.m_ftz_daz && !st.m_non_default_rounding)
		{
			fprintf(stderr,
				"\n"
				"================================================================================\n"
				"Basis Universal Encoder: WARNING: floating-point contraction (FMA fusion) is active!\n"
				"  Output quality is unaffected, but encoded output may not be bitwise exact\n"
				"  vs. the SIMD kernels or across different compilers / ISAs.\n"
				"  Fix: compile with -ffp-contract=off (GCC/Clang), /clang:-ffp-contract=off\n"
				"  (clang-cl), or /fp:precise (MSVC), or define -DBASISU_DETECT_FP_CONTRACTION=0\n"
				"  to silence this check.\n"
				"================================================================================\n");
			fflush(stderr);
			return;
		}

		fprintf(stderr,
			"\n"
			"================================================================================\n"
			"Basis Universal Encoder: ERROR: detected an UNSAFE floating-point environment!\n"
			"  Detected:%s%s%s%s%s%s%s%s\n"
			"  Non-IEEE-754 floating-point math or non-default rounding breaks NaN/Inf checks,\n"
			"  half-float helpers, and bit-exact cross-ISA / scalar-vs-SIMD encoding.\n"
			"  Fix: rebuild without -ffast-math / -Ofast / -ffinite-math-only /\n"
			"  -funsafe-math-optimizations / -fassociative-math / -fno-signed-zeros /\n"
			"  -freciprocal-math / /fp:fast, pass -ffp-contract=off (GCC/Clang) or\n"
			"  /fp:precise (MSVC), disable CPU FTZ/DAZ, and keep default IEEE-754 rounding\n"
			"  (FE_TONEAREST).\n"
			"  Continuing execution, but output may be incorrect or non-deterministic.\n"
			"================================================================================\n",
			st.m_fast_math_macro ? " fast-math-macro" : "",
			st.m_no_nans ? " NaN-Inf-unsafe" : "",
			st.m_reassociation ? " associative-math" : "",
			st.m_signed_zero_broken ? " no-signed-zeros" : "",
			st.m_reciprocal_approx ? " reciprocal-approx" : "",
			st.m_fma_contract ? " FMA-contraction" : "",
			st.m_ftz_daz ? " FTZ-DAZ" : "",
			st.m_non_default_rounding ? " non-default-rounding-mode" : "");
		fflush(stderr);
	}
					
	// Encoder library initialization (just call once at startup).
	// Assumes default IEEE-754 round-to-nearest-even (FE_TONEAREST) rounding mode; non-default rounding modes are unsupported.
	bool basisu_encoder_init(bool use_opencl, bool opencl_force_serialization, bool use_simd_if_available)
	{
		std::lock_guard<std::mutex> lock(g_encoder_init_mutex);

		if (g_library_initialized)
			return true;

		// Check if the transcoder was already initialized ahead of time (its SIMD mode is one-shot/immutable).
		const bool transcoder_already_init = basist::basisu_transcoder_is_initialized();
		if (transcoder_already_init)
		{
			if (use_simd_if_available && basist::basisu_transcoder_is_simd_available() && !basist::basisu_transcoder_is_simd_enabled())
			{
				warning_printf("basisu_encoder_init: transcoder was already initialized with SIMD disabled; disabling encoder SIMD to match\n");
				use_simd_if_available = false;
			}
			else if (!use_simd_if_available && basist::basisu_transcoder_is_simd_enabled())
			{
				warning_printf("basisu_encoder_init: transcoder was already initialized with SIMD enabled; disabling encoder SIMD only (transcoder state cannot be changed)\n");
			}
		}

		// Optionally never use the optional SIMD code paths, in the encoder or in the transcoder initialized below.
		g_use_simd_if_available = use_simd_if_available;
		if (use_simd_if_available)
		{
			detect_sse41();
			detect_avx2();
		}
		else
		{
			g_cpu_supports_sse41 = false;
			g_cpu_supports_avx2 = false;
		}
				
		// Let the transcoder use its optional SIMD code paths (SSE 4.1, WASM SIMD, or ARM64 NEON) when requested and available.
		// (XUASTC LDR output may then very slightly differ vs. scalar builds, as the encoder also uses the transcoder's IDCT.)
		if (!transcoder_already_init)
			basist::basisu_transcoder_init(use_simd_if_available);

		// Loudly report any unsafe floating-point compilation/CPU environment on stderr, then continue execution.
		report_unsafe_fp_environment();
		pack_etc1_solid_color_init();
		uastc_enc_init();
		bc7enc_compress_block_init(); // must be after uastc_init()
		bc7e_scalar::bc7e_compress_block_init();

		// Don't bother initializing the OpenCL module at all if it's been completely disabled.
		if (use_opencl)
		{
			opencl_init(opencl_force_serialization);
		}

		interval_timer::init(); // make sure interval_timer globals are initialized from main thread to avoid TSAN reports

		astc_hdr_enc_init();
		basist::bc6h_enc_init();
		astc_6x6_hdr::global_init();
		astc_ldr::global_init();
		astc_ldr::encoder_init();
		astcg::global_init();

		init_srgb_to_linear_table();
		init_resample_luts();

#if BASISU_SUPPORT_FPNG
		fpng2::fpng_init();
		fpng2::fpng_set_simd_level(use_simd_if_available ? 3 : 0);
#endif
				
		g_library_initialized = true;
		return true;
	}

	void basisu_encoder_deinit()
	{
		std::lock_guard<std::mutex> lock(g_encoder_init_mutex);

		opencl_deinit();

		g_cpu_supports_sse41 = false;
		g_cpu_supports_avx2 = false;
#if BASISU_SUPPORT_FPNG
		if (g_library_initialized)
			fpng2::fpng_set_simd_level(0);
#endif

		g_library_initialized = false;
	}
		
	// Shared formatter for error_vprintf()/warning_vprintf(): prefixes pPrefix and writes the whole message to pFile.
	static void prefixed_vprintf(FILE* pFile, const char* pPrefix, const char* pFmt, va_list args)
	{
		const uint32_t BUF_SIZE = 256;
		char buf[BUF_SIZE];

		va_list args_copy;
		va_copy(args_copy, args);
		int total_chars = vsnprintf(buf, sizeof(buf), pFmt, args_copy);
		va_end(args_copy);

		if (total_chars < 0)
		{
			assert(0);
			return;
		}

		// Keep ordering with anything already buffered on stdout.
		fflush(stdout);

		if (total_chars >= (int)BUF_SIZE)
		{
			basisu::vector<char> var_buf(total_chars + 1);
			
			va_copy(args_copy, args);
			int total_chars_retry = vsnprintf(var_buf.data(), var_buf.size(), pFmt, args_copy);
			va_end(args_copy);

			if (total_chars_retry < 0)
			{
				assert(0);
				return;
			}

			fprintf(pFile, "%s%s", pPrefix, var_buf.data());
		}
		else
		{
			fprintf(pFile, "%s%s", pPrefix, buf);
		}

		fflush(pFile);
	}

	void error_vprintf(const char* pFmt, va_list args)
	{
		prefixed_vprintf(stderr, "ERROR: ", pFmt, args);
	}

	void error_printf(const char *pFmt, ...)
	{
		va_list args;
		va_start(args, pFmt);
		error_vprintf(pFmt, args);
		va_end(args);
	}

	// Warnings always go to stdout and are never gated by any quiet/status flag; stderr is for errors only.
	void warning_vprintf(const char* pFmt, va_list args)
	{
		prefixed_vprintf(stdout, "Warning: ", pFmt, args);
	}

	void warning_printf(const char* pFmt, ...)
	{
		va_list args;
		va_start(args, pFmt);
		warning_vprintf(pFmt, args);
		va_end(args);
	}

#if defined(_WIN32)
	void platform_sleep(uint32_t ms)
	{
		Sleep(ms);
	}
#else
	void platform_sleep(uint32_t ms)
	{
		// TODO
		BASISU_NOTE_UNUSED(ms);
	}
#endif

#if defined(_WIN32)
	inline void query_counter(timer_ticks* pTicks)
	{
		QueryPerformanceCounter(reinterpret_cast<LARGE_INTEGER*>(pTicks));
	}
	inline void query_counter_frequency(timer_ticks* pTicks)
	{
		QueryPerformanceFrequency(reinterpret_cast<LARGE_INTEGER*>(pTicks));
	}
#elif defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__EMSCRIPTEN__) || defined(__HAIKU__)
#include <sys/time.h>
	inline void query_counter(timer_ticks* pTicks)
	{
#if defined(CLOCK_MONOTONIC)
		// Prefer the monotonic clock: the wall clock (gettimeofday) can step backwards (NTP, VM/WSL2 time resync).
		// gettimeofday() remains the fallback for SDKs without CLOCK_MONOTONIC (e.g. macOS < 10.12) or if the call fails.
		struct timespec cur_ts;
		if (clock_gettime(CLOCK_MONOTONIC, &cur_ts) == 0)
		{
			*pTicks = static_cast<unsigned long long>(cur_ts.tv_sec) * 1000000ULL + static_cast<unsigned long long>(cur_ts.tv_nsec / 1000);
			return;
		}
#endif
		struct timeval cur_time;
		gettimeofday(&cur_time, NULL);
		*pTicks = static_cast<unsigned long long>(cur_time.tv_sec) * 1000000ULL + static_cast<unsigned long long>(cur_time.tv_usec);
	}
	inline void query_counter_frequency(timer_ticks* pTicks)
	{
		*pTicks = 1000000;
	}
#elif defined(__GNUC__)
#include <sys/timex.h>
	inline void query_counter(timer_ticks* pTicks)
	{
#if defined(CLOCK_MONOTONIC)
		// Prefer the monotonic clock: the wall clock (gettimeofday) can step backwards (NTP, VM/WSL2 time resync).
		// gettimeofday() remains the fallback if CLOCK_MONOTONIC isn't available or the call fails.
		struct timespec cur_ts;
		if (clock_gettime(CLOCK_MONOTONIC, &cur_ts) == 0)
		{
			*pTicks = static_cast<unsigned long long>(cur_ts.tv_sec) * 1000000ULL + static_cast<unsigned long long>(cur_ts.tv_nsec / 1000);
			return;
		}
#endif
		struct timeval cur_time;
		gettimeofday(&cur_time, NULL);
		*pTicks = static_cast<unsigned long long>(cur_time.tv_sec) * 1000000ULL + static_cast<unsigned long long>(cur_time.tv_usec);
	}
	inline void query_counter_frequency(timer_ticks* pTicks)
	{
		*pTicks = 1000000;
	}
#else
#error TODO
#endif
				
	interval_timer::interval_timer() : m_start_time(0), m_stop_time(0), m_started(false), m_stopped(false)
	{
		if (!g_timer_freq)
			init();
	}

	void interval_timer::start()
	{
		query_counter(&m_start_time);
		m_started = true;
		m_stopped = false;
	}

	void interval_timer::stop()
	{
		assert(m_started);
		query_counter(&m_stop_time);
		m_stopped = true;
	}

	double interval_timer::get_elapsed_secs() const
	{
		assert(m_started);
		if (!m_started)
			return 0;

		timer_ticks stop_time = m_stop_time;
		if (!m_stopped)
			query_counter(&stop_time);

		// The clock can step backwards or two readings can be equal: never return 0 or a wrapped (huge) unsigned delta.
		// 1 microsecond is a minimal valid answer.
		if (stop_time <= m_start_time)
			return 1e-6;

		timer_ticks delta = stop_time - m_start_time;
		return delta * g_timer_freq;
	}
		
	void interval_timer::init()
	{
		if (!g_timer_freq)
		{
			query_counter_frequency(&g_freq);
			g_timer_freq = 1.0f / g_freq;
			query_counter(&g_init_ticks);
		}
	}

	timer_ticks interval_timer::get_ticks()
	{
		if (!g_timer_freq)
			init();
		timer_ticks ticks;
		query_counter(&ticks);

		// The clock can step backwards or two readings can be equal: never return 0 or a wrapped (huge) unsigned delta.
		// 1 microsecond worth of ticks (rounded up, at least 1 tick) is a minimal valid answer.
		if (ticks <= g_init_ticks)
			return basisu::maximum<timer_ticks>(1, (g_freq + 999999) / 1000000);

		return ticks - g_init_ticks;
	}

	double interval_timer::ticks_to_secs(timer_ticks ticks)
	{
		if (!g_timer_freq)
			init();
		return ticks * g_timer_freq;
	}

	// Note this is linear<->sRGB, NOT REC709 which uses slightly different equations/transfer functions. 
	// However the gamuts/white points of REC709 and sRGB are the same.
	float linear_to_srgb(float l)
	{
		// Always clamp first, in all builds: callers normalize with rounded reciprocals (e.g. 255 * (1.0f / 255.0f)), which can arrive
		// slightly above 1 when the product is kept in x87 extended precision. The assert below still catches NaN's.
		l = saturate(l);
		assert(l >= 0.0f && l <= 1.0f);
		if (l < .0031308f)
			return saturate(l * 12.92f);
		else
			return saturate(1.055f * det_powf(l, 1.0f / 2.4f) - .055f);
	}
		
	float srgb_to_linear(float s)
	{
		// Always clamp first, in all builds (see linear_to_srgb()).
		s = saturate(s);
		assert(s >= 0.0f && s <= 1.0f);
		if (s < .04045f)
			return saturate(s * (1.0f / 12.92f));
		else
			return saturate(det_powf((s + .055f) * (1.0f / 1.055f), 2.4f));
	}
		
	const uint32_t MAX_32BIT_ALLOC_SIZE = 250000000;

	// The decode caps (see basisu_enc.h), checked from the image header (decode_image_config) BEFORE any pixel or work buffer is allocated.
	const uint32_t WUFFS_LDR_MAX_DIM = BASISU_WUFFS_LDR_MAX_DIM;
	const uint64_t WUFFS_LDR_MAX_WORKBUF_BYTES = BASISU_WUFFS_LDR_MAX_WORKBUF_BYTES;

	enum class wuffs_ldr_format { cPNG, cTGA, cJPEG, cQOI, cWEBP };

	// Decoder object storage. The object lives in our own (zeroed) memory; Wuffs itself never allocates.
	// Calls go to each format's own functions, not through Wuffs' wuffs_base__image_decoder interface: that interface dispatches via
	// function pointers whose type differs from the functions' (void* vs. the decoder's own type), which clang's -fsanitize=function
	// (part of -fsanitize=undefined) and CFI builds reject.
	struct wuffs_ldr_decoder
	{
		uint8_vec m_mem;
		wuffs_ldr_format m_fmt = wuffs_ldr_format::cPNG;

		bool init(wuffs_ldr_format fmt)
		{
			m_fmt = fmt;

			wuffs_base__status status = wuffs_base__make_status(nullptr);
			switch (fmt)
			{
			case wuffs_ldr_format::cPNG:
				if (!m_mem.try_resize(sizeof__wuffs_png__decoder()))
					return false;
				status = wuffs_png__decoder__initialize((wuffs_png__decoder*)m_mem.data(), m_mem.size(), WUFFS_VERSION, 0);
				break;
			case wuffs_ldr_format::cTGA:
				if (!m_mem.try_resize(sizeof__wuffs_targa__decoder()))
					return false;
				status = wuffs_targa__decoder__initialize((wuffs_targa__decoder*)m_mem.data(), m_mem.size(), WUFFS_VERSION, 0);
				break;
			case wuffs_ldr_format::cJPEG:
				if (!m_mem.try_resize(sizeof__wuffs_jpeg__decoder()))
					return false;
				status = wuffs_jpeg__decoder__initialize((wuffs_jpeg__decoder*)m_mem.data(), m_mem.size(), WUFFS_VERSION, 0);
				break;
			case wuffs_ldr_format::cQOI:
				if (!m_mem.try_resize(sizeof__wuffs_qoi__decoder()))
					return false;
				status = wuffs_qoi__decoder__initialize((wuffs_qoi__decoder*)m_mem.data(), m_mem.size(), WUFFS_VERSION, 0);
				break;
#if BASISU_SUPPORT_WEBP
			case wuffs_ldr_format::cWEBP:
				if (!m_mem.try_resize(sizeof__wuffs_webp__decoder()))
					return false;
				status = wuffs_webp__decoder__initialize((wuffs_webp__decoder*)m_mem.data(), m_mem.size(), WUFFS_VERSION, 0);
				break;
#endif
			default:
				assert(0); // caller misuse, never file data
				return false;
			}
			return wuffs_base__status__is_ok(&status);
		}

		wuffs_base__status decode_image_config(wuffs_base__image_config* pIC, wuffs_base__io_buffer* pSrc)
		{
			switch (m_fmt)
			{
			case wuffs_ldr_format::cPNG: return wuffs_png__decoder__decode_image_config((wuffs_png__decoder*)m_mem.data(), pIC, pSrc);
			case wuffs_ldr_format::cTGA: return wuffs_targa__decoder__decode_image_config((wuffs_targa__decoder*)m_mem.data(), pIC, pSrc);
			case wuffs_ldr_format::cJPEG: return wuffs_jpeg__decoder__decode_image_config((wuffs_jpeg__decoder*)m_mem.data(), pIC, pSrc);
			case wuffs_ldr_format::cQOI: return wuffs_qoi__decoder__decode_image_config((wuffs_qoi__decoder*)m_mem.data(), pIC, pSrc);
#if BASISU_SUPPORT_WEBP
			case wuffs_ldr_format::cWEBP: return wuffs_webp__decoder__decode_image_config((wuffs_webp__decoder*)m_mem.data(), pIC, pSrc);
#endif
			default: break;
			}
			return wuffs_base__make_status(wuffs_base__error__bad_argument);
		}

		// Returns UINT64_MAX on an unknown format, which every caller's cap rejects.
		uint64_t workbuf_len_max_incl()
		{
			switch (m_fmt)
			{
			case wuffs_ldr_format::cPNG: return wuffs_png__decoder__workbuf_len((wuffs_png__decoder*)m_mem.data()).max_incl;
			case wuffs_ldr_format::cTGA: return wuffs_targa__decoder__workbuf_len((wuffs_targa__decoder*)m_mem.data()).max_incl;
			case wuffs_ldr_format::cJPEG: return wuffs_jpeg__decoder__workbuf_len((wuffs_jpeg__decoder*)m_mem.data()).max_incl;
			case wuffs_ldr_format::cQOI: return wuffs_qoi__decoder__workbuf_len((wuffs_qoi__decoder*)m_mem.data()).max_incl;
#if BASISU_SUPPORT_WEBP
			case wuffs_ldr_format::cWEBP: return wuffs_webp__decoder__workbuf_len((wuffs_webp__decoder*)m_mem.data()).max_incl;
#endif
			default: break;
			}
			return UINT64_MAX;
		}

		wuffs_base__status decode_frame(wuffs_base__pixel_buffer* pDst, wuffs_base__io_buffer* pSrc, wuffs_base__slice_u8 workbuf)
		{
			switch (m_fmt)
			{
			case wuffs_ldr_format::cPNG: return wuffs_png__decoder__decode_frame((wuffs_png__decoder*)m_mem.data(), pDst, pSrc, WUFFS_BASE__PIXEL_BLEND__SRC, workbuf, nullptr);
			case wuffs_ldr_format::cTGA: return wuffs_targa__decoder__decode_frame((wuffs_targa__decoder*)m_mem.data(), pDst, pSrc, WUFFS_BASE__PIXEL_BLEND__SRC, workbuf, nullptr);
			case wuffs_ldr_format::cJPEG: return wuffs_jpeg__decoder__decode_frame((wuffs_jpeg__decoder*)m_mem.data(), pDst, pSrc, WUFFS_BASE__PIXEL_BLEND__SRC, workbuf, nullptr);
			case wuffs_ldr_format::cQOI: return wuffs_qoi__decoder__decode_frame((wuffs_qoi__decoder*)m_mem.data(), pDst, pSrc, WUFFS_BASE__PIXEL_BLEND__SRC, workbuf, nullptr);
#if BASISU_SUPPORT_WEBP
			case wuffs_ldr_format::cWEBP: return wuffs_webp__decoder__decode_frame((wuffs_webp__decoder*)m_mem.data(), pDst, pSrc, WUFFS_BASE__PIXEL_BLEND__SRC, workbuf, nullptr);
#endif
			default: break;
			}
			return wuffs_base__make_status(wuffs_base__error__bad_argument);
		}
	};

	static void wuffs_report(const wuffs_base__status& status, const char* pFilename)
	{
		error_printf("Failed loading image \"%s\" (Wuffs: %s)\n", pFilename, wuffs_base__status__message(&status));
	}

	// Decodes a whole .PNG/.TGA/.JPG/.QOI/.WEBP file in memory to 8-bit RGBA (non-premultiplied; alpha is 255 for formats/images without alpha).
	// Wuffs' accept/reject and pixels are final (no fallback, no fixups). On failure img is unchanged; never asserts on file data.
	static bool wuffs_load_ldr(const uint8_t* pBuf, size_t buf_size, wuffs_ldr_format fmt, image& img, const char* pFilename)
	{
		if (!pFilename)
			pFilename = "(memory)";

		if ((!pBuf) || (!buf_size))
			return false;

		wuffs_ldr_decoder dec;
		if (!dec.init(fmt))
			return false;

		// The whole file is in memory: a closed reader, so running out of data is "#truncated input", never a suspension.
		wuffs_base__io_buffer src = wuffs_base__ptr_u8__reader(const_cast<uint8_t*>(pBuf), buf_size, true);

		// 1. Header only (no allocations): dimensions.
		wuffs_base__image_config ic;
		memset(&ic, 0, sizeof(ic));
		wuffs_base__status status = dec.decode_image_config(&ic, &src);
		if (!wuffs_base__status__is_ok(&status))
		{
			wuffs_report(status, pFilename);
			return false;
		}

		const uint32_t width = wuffs_base__pixel_config__width(&ic.pixcfg);
		const uint32_t height = wuffs_base__pixel_config__height(&ic.pixcfg);

		// 2. The decode cap, before any pixel/work buffer exists.
		if ((!width) || (!height))
		{
			error_printf("Failed loading image \"%s\": empty image (%ux%u)\n", pFilename, width, height);
			return false;
		}

		if ((width > WUFFS_LDR_MAX_DIM) || (height > WUFFS_LDR_MAX_DIM))
		{
			error_printf("Failed loading image \"%s\": %ux%u exceeds the maximum supported dimension (%u)\n", pFilename, width, height, WUFFS_LDR_MAX_DIM);
			return false;
		}

		if ((sizeof(void*) == sizeof(uint32_t)) && (((uint64_t)width * height * 4) > MAX_32BIT_ALLOC_SIZE))
		{
			error_printf("Image \"%s\" is too large (%ux%u) to process in a 32-bit build!\n", pFilename, width, height);
			return false;
		}

		uint64_t workbuf_len = dec.workbuf_len_max_incl();

		// Wuffs v0.4's WebP workbuf_len() leaves out the width*height alpha plane its VP8 decoder needs at the front of the work buffer for a
		// lossy image with an ALPH chunk (only found later, in decode_frame()), which then fails with "bad workbuf length". Always add it.
		// (Only when within the cap, so the sum can't wrap; both terms are bounded there.)
		if ((fmt == wuffs_ldr_format::cWEBP) && (workbuf_len <= WUFFS_LDR_MAX_WORKBUF_BYTES))
			workbuf_len += (uint64_t)width * height;

		if ((workbuf_len > WUFFS_LDR_MAX_WORKBUF_BYTES) || (workbuf_len > (uint64_t)SIZE_MAX))
		{
			error_printf("Failed loading image \"%s\": decoder work buffer too large (%llu bytes)\n", pFilename, (unsigned long long)workbuf_len);
			return false;
		}

		// 3. Ask for 8-bit RGBA, which is color_rgba's exact memory layout, so Wuffs writes straight into the image.
		wuffs_base__pixel_config__set(&ic.pixcfg, WUFFS_BASE__PIXEL_FORMAT__RGBA_NONPREMUL, WUFFS_BASE__PIXEL_SUBSAMPLING__NONE, width, height);

		// try_alloc() initializes every pixel (opaque black), so nothing can expose uninitialized memory.
		image tmp_img;
		if (!tmp_img.try_alloc(width, height))
		{
			error_printf("Failed loading image \"%s\": out of memory\n", pFilename);
			return false;
		}

		wuffs_base__pixel_buffer pb;
		memset(&pb, 0, sizeof(pb));
		status = wuffs_base__pixel_buffer__set_from_slice(&pb, &ic.pixcfg, wuffs_base__make_slice_u8(reinterpret_cast<uint8_t*>(tmp_img.get_ptr()), (size_t)width * height * sizeof(color_rgba)));
		if (!wuffs_base__status__is_ok(&status))
		{
			wuffs_report(status, pFilename);
			return false;
		}

		uint8_vec workbuf;
		if (!workbuf.try_resize((size_t)workbuf_len))
		{
			error_printf("Failed loading image \"%s\": out of memory (%llu byte decoder work buffer)\n", pFilename, (unsigned long long)workbuf_len);
			return false;
		}

		// 4. Decode (the first frame, for an APNG). decode_frame() reads the frame config itself.
		status = dec.decode_frame(&pb, &src, wuffs_base__make_slice_u8(workbuf.data(), workbuf.size()));
		if (!wuffs_base__status__is_ok(&status))
		{
			wuffs_report(status, pFilename);
			return false;
		}

		img.swap(tmp_img);
		return true;
	}

	static bool wuffs_load_ldr_file(const char* pFilename, wuffs_ldr_format fmt, image& img)
	{
		uint8_vec buffer;
		if (!read_file_to_vec(pFilename, buffer))
		{
			error_printf("Failed reading file \"%s\"!\n", pFilename);
			return false;
		}

		return wuffs_load_ldr(buffer.data(), buffer.size(), fmt, img, pFilename);
	}

	bool get_ldr_image_info(const uint8_t* pBuf, size_t buf_size, const char* pExt, uint32_t& width, uint32_t& height)
	{
		width = 0;
		height = 0;

		if ((!pBuf) || (!buf_size) || (!pExt))
			return false;

		wuffs_ldr_format fmt;
		if (ascii_strcasecmp(pExt, "png") == 0)
			fmt = wuffs_ldr_format::cPNG;
		else if (ascii_strcasecmp(pExt, "tga") == 0)
			fmt = wuffs_ldr_format::cTGA;
		else if ((ascii_strcasecmp(pExt, "jpg") == 0) || (ascii_strcasecmp(pExt, "jpeg") == 0) || (ascii_strcasecmp(pExt, "jfif") == 0))
			fmt = wuffs_ldr_format::cJPEG;
		else if (ascii_strcasecmp(pExt, "qoi") == 0)
			fmt = wuffs_ldr_format::cQOI;
#if BASISU_SUPPORT_WEBP
		else if (ascii_strcasecmp(pExt, "webp") == 0)
			fmt = wuffs_ldr_format::cWEBP;
#endif
		else
			return false;

		wuffs_ldr_decoder dec;
		if (!dec.init(fmt))
			return false;

		wuffs_base__io_buffer src = wuffs_base__ptr_u8__reader(const_cast<uint8_t*>(pBuf), buf_size, true);
		wuffs_base__image_config ic;
		memset(&ic, 0, sizeof(ic));
		wuffs_base__status status = dec.decode_image_config(&ic, &src);
		if (!wuffs_base__status__is_ok(&status))
			return false;

		// Deliberately no WUFFS_LDR_MAX_DIM check here: the query reports the file's true dimensions.
		width = wuffs_base__pixel_config__width(&ic.pixcfg);
		height = wuffs_base__pixel_config__height(&ic.pixcfg);
		return true;
	}

	bool load_tga(const char* pFilename, image& img)
	{
		return wuffs_load_ldr_file(pFilename, wuffs_ldr_format::cTGA, img);
	}

	bool load_qoi(const uint8_t* pBuf, size_t buf_size, image& img)
	{
		return wuffs_load_ldr(pBuf, buf_size, wuffs_ldr_format::cQOI, img, nullptr);
	}

	bool load_qoi(const char* pFilename, image& img)
	{
		return wuffs_load_ldr_file(pFilename, wuffs_ldr_format::cQOI, img);
	}

	// .WEBP still images (lossless and lossy). With BASISU_SUPPORT_WEBP=0 it always fails.
	// Wuffs v0.4 rejects animated .WEBP files ("webp: bad chunk order") and lossless .WEBP files in the extended (VP8X) container, e.g. with
	// ICC/EXIF/XMP metadata ("bad ALPH+VP8L combination" / "bad Huffman code"): a Wuffs bug, not worked around here.
	bool load_webp(const uint8_t* pBuf, size_t buf_size, image& img, const char* pFilename)
	{
#if BASISU_SUPPORT_WEBP
		return wuffs_load_ldr(pBuf, buf_size, wuffs_ldr_format::cWEBP, img, pFilename);
#else
		BASISU_NOTE_UNUSED(pBuf);
		BASISU_NOTE_UNUSED(buf_size);
		BASISU_NOTE_UNUSED(img);
		error_printf("Failed loading .WEBP image \"%s\": WebP support was disabled at build time (BASISU_SUPPORT_WEBP=0)\n", pFilename ? pFilename : "(memory)");
		return false;
#endif
	}

	bool load_webp(const char* pFilename, image& img)
	{
#if BASISU_SUPPORT_WEBP
		return wuffs_load_ldr_file(pFilename, wuffs_ldr_format::cWEBP, img);
#else
		return load_webp(nullptr, 0, img, pFilename);
#endif
	}

	bool load_png(const uint8_t *pBuf, size_t buf_size, image &img, const char *pFilename)
	{
		if (!buf_size)
			return false;

		return wuffs_load_ldr(pBuf, buf_size, wuffs_ldr_format::cPNG, img, pFilename);
	}
		
	bool load_png(const char* pFilename, image& img)
	{
		uint8_vec buffer;
		if (!read_file_to_vec(pFilename, buffer))
		{
			error_printf("load_png: Failed reading file \"%s\"!\n", pFilename);
			return false;
		}

		return load_png(buffer.data(), buffer.size(), img, pFilename);
	}

	// Wuffs' accept/reject is final. Known valid JPEGs it rejects (and so we can't load): 16-bit (Pq=1)
	// quantization tables ("jpeg: unsupported precision"), which libjpeg writes when a quantizer exceeds 255 and libjpeg-turbo
	// decodes; also truncated files / files missing the EOI marker, and images over 16384 in either dimension.
	bool load_jpg(const char *pFilename, image& img)
	{
		return wuffs_load_ldr_file(pFilename, wuffs_ldr_format::cJPEG, img);
	}

	bool load_jpg(const uint8_t* pBuf, size_t buf_size, image& img)
	{
		return wuffs_load_ldr(pBuf, buf_size, wuffs_ldr_format::cJPEG, img, nullptr);
	}

	bool load_image(const char* pFilename, image& img)
	{
		std::string ext(string_get_extension(std::string(pFilename)));

		if (ext.length() == 0)
			return false;

		const char *pExt = ext.c_str();

		if (ascii_strcasecmp(pExt, "png") == 0)
			return load_png(pFilename, img);
		if (ascii_strcasecmp(pExt, "tga") == 0)
			return load_tga(pFilename, img);
		if (ascii_strcasecmp(pExt, "qoi") == 0)
			return load_qoi(pFilename, img);
		if ( (ascii_strcasecmp(pExt, "jpg") == 0) || (ascii_strcasecmp(pExt, "jfif") == 0) || (ascii_strcasecmp(pExt, "jpeg") == 0) )
			return load_jpg(pFilename, img);
		if (ascii_strcasecmp(pExt, "webp") == 0)
			return load_webp(pFilename, img);

		return false;
	}

	void convert_ldr_to_hdr_image(imagef &img, const image &ldr_img, bool ldr_srgb_to_linear, float linear_nit_multiplier, float ldr_black_bias)
	{
		img.resize(ldr_img.get_width(), ldr_img.get_height());

		for (uint32_t y = 0; y < ldr_img.get_height(); y++)
		{
			for (uint32_t x = 0; x < ldr_img.get_width(); x++)
			{
				const color_rgba& c = ldr_img(x, y);

				vec4F& d = img(x, y);
				if (ldr_srgb_to_linear)
				{
					float r = (float)c[0];
					float g = (float)c[1];
					float b = (float)c[2];

					if (ldr_black_bias > 0.0f)
					{
						// ASTC HDR is noticeably weaker dealing with blocks containing some pixels with components set to 0.
						// Add a very slight bias less than .5 to avoid this difficulity. When the HDR image is mapped to SDR sRGB and rounded back to 8-bits, this bias will still result in zero.
						// (FWIW, in reality, a physical monitor would be unlikely to have a perfectly zero black level.)
						// This is purely optional and on most images it doesn't matter visually.
						if (r == 0.0f)
							r = ldr_black_bias;
						if (g == 0.0f)
							g = ldr_black_bias;
						if (b == 0.0f)
							b = ldr_black_bias;
					}

					// Compute how much linear light would be emitted by a SDR 80-100 nit monitor.
					d[0] = srgb_to_linear(r * (1.0f / 255.0f)) * linear_nit_multiplier;
					d[1] = srgb_to_linear(g * (1.0f / 255.0f)) * linear_nit_multiplier;
					d[2] = srgb_to_linear(b * (1.0f / 255.0f)) * linear_nit_multiplier;
				}
				else
				{
					d[0] = c[0] * (1.0f / 255.0f) * linear_nit_multiplier;
					d[1] = c[1] * (1.0f / 255.0f) * linear_nit_multiplier;
					d[2] = c[2] * (1.0f / 255.0f) * linear_nit_multiplier;
				}
				d[3] = c[3] * (1.0f / 255.0f);
			}
		}
	}

	bool load_image_hdr(const void* pMem, size_t mem_size, imagef& img, uint32_t width, uint32_t height, hdr_image_type img_type, bool ldr_srgb_to_linear, float linear_nit_multiplier, float ldr_black_bias)
	{
		if ((!pMem) || (!mem_size))
		{
			assert(0);
			return false;
		}

		switch (img_type)
		{
		case hdr_image_type::cHITRGBAHalfFloat:
		{
			if (mem_size != (uint64_t)width * height * sizeof(basist::half_float) * 4)
			{
				assert(0);
				return false;
			}

			if ((!width) || (!height))
			{
				assert(0);
				return false;
			}

			const basist::half_float* pSrc_image_h = static_cast<const basist::half_float *>(pMem);

			if (!img.try_alloc(width, height))
				return false;
			for (uint32_t y = 0; y < height; y++)
			{
				for (uint32_t x = 0; x < width; x++)
				{
					const basist::half_float* pSrc_pixel = &pSrc_image_h[x * 4];

					vec4F& dst = img(x, y);
					dst[0] = basist::half_to_float(pSrc_pixel[0]);
					dst[1] = basist::half_to_float(pSrc_pixel[1]);
					dst[2] = basist::half_to_float(pSrc_pixel[2]);
					dst[3] = basist::half_to_float(pSrc_pixel[3]);
				}
			
				pSrc_image_h += (width * 4);
			}

			break;
		}
		case hdr_image_type::cHITRGBAFloat:
		{
			if (mem_size != (uint64_t)width * height * sizeof(float) * 4)
			{
				assert(0);
				return false;
			}

			if ((!width) || (!height))
			{
				assert(0);
				return false;
			}

			if (!img.try_alloc(width, height))
				return false;
			memcpy((void *)img.get_ptr(), pMem, (size_t)width * height * sizeof(float) * 4);

			break;
		}
		case hdr_image_type::cHITJPGImage:
		{
			image ldr_img;
			if (!load_jpg(static_cast<const uint8_t*>(pMem), mem_size, ldr_img))
				return false;

			if (!img.try_alloc(ldr_img.get_width(), ldr_img.get_height()))
				return false;

			convert_ldr_to_hdr_image(img, ldr_img, ldr_srgb_to_linear, linear_nit_multiplier, ldr_black_bias);
			break;
		}
		case hdr_image_type::cHITPNGImage:
		{
			image ldr_img;
			if (!load_png(static_cast<const uint8_t *>(pMem), mem_size, ldr_img))
				return false;

			if (!img.try_alloc(ldr_img.get_width(), ldr_img.get_height()))
				return false;

			convert_ldr_to_hdr_image(img, ldr_img, ldr_srgb_to_linear, linear_nit_multiplier, ldr_black_bias);
			break;
		}
		case hdr_image_type::cHITQOIImage:
		{
			image ldr_img;
			if (!load_qoi(static_cast<const uint8_t*>(pMem), mem_size, ldr_img))
				return false;

			if (!img.try_alloc(ldr_img.get_width(), ldr_img.get_height()))
				return false;

			convert_ldr_to_hdr_image(img, ldr_img, ldr_srgb_to_linear, linear_nit_multiplier, ldr_black_bias);
			break;
		}
		case hdr_image_type::cHITWEBPImage:
		{
			image ldr_img;
			if (!load_webp(static_cast<const uint8_t*>(pMem), mem_size, ldr_img))
				return false;

			if (!img.try_alloc(ldr_img.get_width(), ldr_img.get_height()))
				return false;

			convert_ldr_to_hdr_image(img, ldr_img, ldr_srgb_to_linear, linear_nit_multiplier, ldr_black_bias);
			break;
		}
		case hdr_image_type::cHITRGBA8Image:
		{
			if (!width || !height)
				return false;

			const uint64_t expected_size = (uint64_t)width * height * sizeof(uint32_t);
			if (mem_size != expected_size)
				return false;

			image ldr_img;
			if (!ldr_img.try_alloc(width, height))
				return false;
			memcpy((void *)ldr_img.get_ptr(), pMem, (size_t)expected_size);

			// Allocate the destination without aborting; convert_ldr_to_hdr_image()'s resize() is then a no-op.
			if (!img.try_alloc(width, height))
				return false;

			convert_ldr_to_hdr_image(img, ldr_img, ldr_srgb_to_linear, linear_nit_multiplier, ldr_black_bias);
						
			break;
		}
		case hdr_image_type::cHITEXRImage:
		{
			if (!read_exr(pMem, mem_size, img))
				return false;

			break;
		}
		case hdr_image_type::cHITHDRImage:
		{
			uint8_vec buf(mem_size);
			memcpy(buf.get_ptr(), pMem, mem_size);

			rgbe_header_info hdr;
			if (!read_rgbe(buf, img, hdr))
				return false;

			break;
		}
		default:
			assert(0);
			return false;
		}

		return true;
	}

	bool is_image_filename_hdr(const char *pFilename)
	{
		std::string ext(string_get_extension(std::string(pFilename)));

		if (ext.length() == 0)
			return false;

		const char* pExt = ext.c_str();

		return ((ascii_strcasecmp(pExt, "hdr") == 0) || (ascii_strcasecmp(pExt, "exr") == 0));
	}

	// Moved from basisu_pack_tool.cpp (now shared with basisu -dds). Reads a .dds file's header and classifies it the way basis_compressor's
	// DDS loader (read_uncompressed_dds_file()) does: HDR = half or float RGBA (DX10 DXGI 10 / 2, or the legacy D3DFMT_A16B16G16R16F /
	// A32B32G32R32F FourCCs 113 / 116). Returns false if the file can't be read or isn't a DDS file (then the compressor reports it).
	bool peek_dds_is_hdr(const char* pFilename, bool& is_hdr)
	{
		is_hdr = false;
		FILE* pFile = fopen_safe(pFilename, "rb");
		if (!pFile)
			return false;
		uint8_t h[148];
		const size_t n = fread(h, 1, sizeof(h), pFile);
		fclose(pFile);
		if ((n < 128) || (memcmp(h, "DDS ", 4) != 0))
			return false;
		auto rd = [&](size_t ofs) { return (uint32_t)h[ofs] | ((uint32_t)h[ofs + 1] << 8) | ((uint32_t)h[ofs + 2] << 16) | ((uint32_t)h[ofs + 3] << 24); };
		const uint32_t pf_flags = rd(80), fourcc = rd(84);
		if ((pf_flags & 4) && (fourcc == 0x30315844))		// DDPF_FOURCC "DX10"
		{
			if (n < 148)
				return false;
			const uint32_t dxgi = rd(128);
			is_hdr = (dxgi == 10) || (dxgi == 2);
		}
		else if (pf_flags & 4)
			is_hdr = (fourcc == 113) || (fourcc == 116);
		return true;
	}

	// TODO: move parameters to struct, add a HDR clean flag to eliminate NaN's/Inf's
	bool load_image_hdr(const char* pFilename, imagef& img, bool ldr_srgb_to_linear, float linear_nit_multiplier, float ldr_black_bias)
	{
		std::string ext(string_get_extension(std::string(pFilename)));

		if (ext.length() == 0)
			return false;

		const char* pExt = ext.c_str();

		if (ascii_strcasecmp(pExt, "hdr") == 0)
		{
			rgbe_header_info rgbe_info;
			if (!read_rgbe(pFilename, img, rgbe_info))
				return false;
			return true;
		}
					
		if (ascii_strcasecmp(pExt, "exr") == 0)
		{
			int n_chans = 0;
			if (!read_exr(pFilename, img, n_chans))
				return false;
			return true;
		}

		// Try loading image as LDR, then optionally convert to linear light.
		{
			image ldr_img;
			if (!load_image(pFilename, ldr_img))
				return false;

			if (!img.try_alloc(ldr_img.get_width(), ldr_img.get_height()))
				return false;

			convert_ldr_to_hdr_image(img, ldr_img, ldr_srgb_to_linear, linear_nit_multiplier, ldr_black_bias);
		}

		return true;
	}
			
#if BASISU_SUPPORT_FPNG
	static std::atomic<int> g_default_png_writer_mode(static_cast<int>(png_writer_mode::cFPNG_Fast));
#endif

	void set_default_png_writer_mode(png_writer_mode mode)
	{
		if ((mode != png_writer_mode::cFPNG_Fast) && (mode != png_writer_mode::cFPNG_Slower) && (mode != png_writer_mode::cMiniz))
		{
			BASISU_ASSERT_CALLER_ERROR();
			return;
		}
#if BASISU_SUPPORT_FPNG
		g_default_png_writer_mode.store(static_cast<int>(mode), std::memory_order_relaxed);
#endif
	}

	png_writer_mode get_default_png_writer_mode()
	{
#if BASISU_SUPPORT_FPNG
		return static_cast<png_writer_mode>(g_default_png_writer_mode.load(std::memory_order_relaxed));
#else
		return png_writer_mode::cMiniz;
#endif
	}

	bool save_png(const char* pFilename, const image &img, uint32_t image_save_flags, uint32_t grayscale_comp)
	{
		if (!g_library_initialized)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_printf("save_png: basisu_encoder_init() must be called first!\n");
			return false;
		}

		if (!pFilename || !img.get_total_pixels())
			return false;

		const uint32_t w = img.get_width();
		const uint32_t h = img.get_height();
		uint32_t num_chans = 0;
		uint8_vec packed_pixels;
		const void* pPixels = nullptr;

		if (image_save_flags & cImageSaveGrayscale)
		{
			num_chans = 1;
			packed_pixels.resize(img.get_total_pixels());
			uint8_t* pDst = &packed_pixels[0];

			for (uint32_t y = 0; y < h; y++)
				for (uint32_t x = 0; x < w; x++)
					*pDst++ = img(x, y)[grayscale_comp];

			pPixels = packed_pixels.data();
		}
		else
		{
			bool has_alpha = false;
			
			if ((image_save_flags & cImageSaveIgnoreAlpha) == 0)
				has_alpha = img.has_alpha();

			if (!has_alpha)
			{
				num_chans = 3;
				packed_pixels.resize(img.get_total_pixels() * 3);
				uint8_t* pDst = &packed_pixels[0];

				for (uint32_t y = 0; y < h; y++)
				{
					const color_rgba* pSrc = &img(0, y);
					for (uint32_t x = 0; x < w; x++)
					{
						pDst[0] = pSrc->r;
						pDst[1] = pSrc->g;
						pDst[2] = pSrc->b;
						
						pSrc++;
						pDst += 3;
					}
				}

				pPixels = packed_pixels.data();
			}
			else
			{
				num_chans = 4;
				pPixels = img.get_ptr();
			}
		}

#if BASISU_SUPPORT_FPNG
		const png_writer_mode mode = get_default_png_writer_mode();
		if ((mode != png_writer_mode::cMiniz) && (w <= (1u << 24)) && (h <= (1u << 24)) && ((((uint64_t)w * num_chans + 1ULL) * h) <= 0x7FF00000ULL))
		{
			fpng2::fpng_encode_params params;
			if (mode == png_writer_mode::cFPNG_Slower)
				params.m_flags = fpng2::FPNG_ENCODE_SLOWER;

			std::vector<uint8_t> out_buf;
			if (!fpng2::fpng_encode_image_to_memory_ex(pPixels, w, h, num_chans, 8, out_buf, params))
				return false;

			bool status = write_data_to_file(pFilename, out_buf.data(), out_buf.size());
			if (!status)
			{
				error_printf("save_png: Failed writing to filename \"%s\"!\n", pFilename);
			}

			return status;
		}
#endif

		size_t PNG_data_size = 0;
		void* pPNG_data = buminiz::tdefl_write_image_to_png_file_in_memory_ex(pPixels, w, h, num_chans, &PNG_data_size, 1, false);
		if (!pPNG_data)
			return false;

		bool status = write_data_to_file(pFilename, pPNG_data, PNG_data_size);
		if (!status)
		{
			error_printf("save_png: Failed writing to filename \"%s\"!\n", pFilename);
		}

		free(pPNG_data);
						
		return status;
	}

	bool save_qoi(const char* pFilename, const image& img, uint32_t qoi_colorspace)
	{
		assert(img.get_width() && img.get_height());

		qoi_desc desc;
		clear_obj(desc);

		desc.width = img.get_width();
		desc.height = img.get_height();
		desc.channels = 4;
		desc.colorspace = (uint8_t)qoi_colorspace;
		
		int out_len = 0;
		void* pData = qoi_encode(img.get_ptr(), &desc, &out_len);
		if ((!pData) || (!out_len))
			return false;

		const bool status = write_data_to_file(pFilename, pData, out_len);

		QOI_FREE(pData);
		pData = nullptr;

		return status;
	}
		
	// The supported listing file encodings, for the error messages.
	static const char* const s_listing_formats = "only ASCII, UTF-8 or UTF-16 (with a single leading byte order mark) listing files are supported (save it as UTF-8)";

	// Checks a listing file's UTF-8 text (raw bytes, or UTF-16 already converted by decode_listing_text(), whose BOM was the file's one BOM).
	// Returns true with text_ofs just past a UTF-8 BOM (EF BB BF at the very start, absorbed only when absorb_bom; else 0), or false with err_msg
	// for a UTF-32 BOM, a NUL byte (UTF-16/32 without a BOM), invalid UTF-8 (is_valid_utf8()) or any other U+FEFF (a second or misplaced byte
	// order mark), naming the line.
	static bool check_listing_file_text(const uint8_t* pData, size_t size, bool absorb_bom, size_t& text_ofs, std::string& err_msg)
	{
		text_ofs = 0;
		err_msg.clear();

		// UTF-16 BOMs never get here (decode_listing_text() converts UTF-16 first; FF FE 00 00 is UTF-32 LE, not UTF-16).
		static const struct { uint8_t m_bom[4]; const char* m_pDesc; } s_boms[] =
		{
			{ { 0xFF, 0xFE, 0x00, 0x00 }, "UTF-32 LE (byte order mark FF FE 00 00)" },
			{ { 0x00, 0x00, 0xFE, 0xFF }, "UTF-32 BE (byte order mark 00 00 FE FF)" },
		};
		for (const auto& b : s_boms)
		{
			if ((size >= 4) && (memcmp(pData, b.m_bom, 4) == 0))
			{
				err_msg = string_format("is %s: %s", b.m_pDesc, s_listing_formats);
				return false;
			}
		}

		if ((absorb_bom) && (size >= 3) && (pData[0] == 0xEF) && (pData[1] == 0xBB) && (pData[2] == 0xBF))
			text_ofs = 3;

		// Line by line, so the error names the line ('\n' is never part of a multi-byte sequence, so this checks the whole text).
		uint32_t line = 1;
		for (size_t ofs = text_ofs; ofs < size; line++)
		{
			const uint8_t* pEnd = static_cast<const uint8_t*>(memchr(pData + ofs, '\n', size - ofs));
			const size_t end = pEnd ? (size_t)(pEnd - pData) : size;
			if (memchr(pData + ofs, 0, end - ofs))
			{
				err_msg = string_format("contains NUL bytes (line %u; UTF-16 without a byte order mark, or UTF-32?): %s", line, s_listing_formats);
				return false;
			}
			if (!is_valid_utf8(reinterpret_cast<const char*>(pData + ofs), end - ofs))
			{
				err_msg = string_format("isn't valid UTF-8 (line %u): %s", line, s_listing_formats);
				return false;
			}
			// In valid UTF-8, EF BB BF is always U+FEFF.
			for (size_t i = ofs; (i + 2) < end; i++)
			{
				if ((pData[i] == 0xEF) && (pData[i + 1] == 0xBB) && (pData[i + 2] == 0xBF))
				{
					err_msg = string_format("has a misplaced byte order mark (U+FEFF) on line %u: %s", line, s_listing_formats);
					return false;
				}
			}
			ofs = end + 1;
		}
		return true;
	}

	// UTF-16 (no BOM) -> UTF-8 in two passes, so the output can be allocated once, exactly sized: pOut nullptr validates the text and sets
	// out_size to the UTF-8 byte count (errors are only reported here); otherwise the bytes are written to pOut (out_size of them, from the first pass).
	static bool utf16_convert(const uint8_t* pData, size_t size, bool big_endian, uint8_t* pOut, size_t& out_size, std::string& err_msg)
	{
		err_msg.clear();
		if (size & 1)
		{
			err_msg = string_format("is UTF-16 with an odd number of bytes (truncated?): %s", s_listing_formats);
			return false;
		}
		size_t n = 0;
		auto put = [&](uint32_t b) { if (pOut) pOut[n] = (uint8_t)b; n++; };
		uint32_t line = 1;
		for (size_t i = 0; i < size; i += 2)
		{
			uint32_t c = big_endian ? (((uint32_t)pData[i] << 8) | pData[i + 1]) : (pData[i] | ((uint32_t)pData[i + 1] << 8));
			if ((c >= 0xD800) && (c <= 0xDBFF))
			{
				// A high surrogate needs a low surrogate right after it.
				const uint32_t c2 = ((i + 3) < size) ? (big_endian ? (((uint32_t)pData[i + 2] << 8) | pData[i + 3]) : (pData[i + 2] | ((uint32_t)pData[i + 3] << 8))) : 0;
				if ((c2 < 0xDC00) || (c2 > 0xDFFF))
				{
					err_msg = string_format("isn't valid UTF-16 (line %u: an unpaired high surrogate): %s", line, s_listing_formats);
					return false;
				}
				c = 0x10000 + ((c - 0xD800) << 10) + (c2 - 0xDC00);
				i += 2;
			}
			else if ((c >= 0xDC00) && (c <= 0xDFFF))
			{
				err_msg = string_format("isn't valid UTF-16 (line %u: an unpaired low surrogate): %s", line, s_listing_formats);
				return false;
			}
			else if (!c)
			{
				err_msg = string_format("contains NUL characters (line %u): %s", line, s_listing_formats);
				return false;
			}

			if (c < 0x80)
				put(c);
			else if (c < 0x800)
			{
				put(0xC0 | (c >> 6));
				put(0x80 | (c & 0x3F));
			}
			else if (c < 0x10000)
			{
				put(0xE0 | (c >> 12));
				put(0x80 | ((c >> 6) & 0x3F));
				put(0x80 | (c & 0x3F));
			}
			else
			{
				put(0xF0 | (c >> 18));
				put(0x80 | ((c >> 12) & 0x3F));
				put(0x80 | ((c >> 6) & 0x3F));
				put(0x80 | (c & 0x3F));
			}
			if (c == '\n')
				line++;
		}
		BASISU_ASSERT((!pOut) || (n == out_size));
		out_size = n;
		return true;
	}

	bool utf16_to_utf8(const uint8_t* pData, size_t size, bool big_endian, std::string& out, std::string& err_msg)
	{
		out.clear();
		size_t n = 0;
		if (!utf16_convert(pData, size, big_endian, nullptr, n, err_msg))
			return false;
		if (n)
		{
			out.resize(n);
			utf16_convert(pData, size, big_endian, reinterpret_cast<uint8_t*>(&out[0]), n, err_msg);
		}
		return true;
	}

	// A listing file's bytes -> its UTF-8 text without a BOM, [pText, pText + text_size): inside pData for ASCII/UTF-8, or (UTF-16 with a BOM)
	// in conv, converted into an exactly sized buffer (try_resize(): out of memory is an error, not an abort). No copy of the text otherwise.
	static bool decode_listing_text(const uint8_t* pData, size_t size, uint8_vec& conv, const uint8_t*& pText, size_t& text_size, std::string& err_msg)
	{
		conv.clear();
		pText = pData;
		text_size = size;
		err_msg.clear();
		if ((!pData) && (size))
		{
			err_msg = "can't be read (no data)";
			return false;
		}

		// UTF-16 with a byte order mark (FF FE, but not FF FE 00 00: UTF-32 LE; or FE FF): converted to UTF-8, then checked like a UTF-8 file.
		const bool utf16_le = (size >= 2) && (pData[0] == 0xFF) && (pData[1] == 0xFE) && !((size >= 4) && (!pData[2]) && (!pData[3]));
		const bool utf16_be = (size >= 2) && (pData[0] == 0xFE) && (pData[1] == 0xFF);
		if ((utf16_le) || (utf16_be))
		{
			size_t n = 0;
			if (!utf16_convert(pData + 2, size - 2, utf16_be, nullptr, n, err_msg))
				return false;
			if (!conv.try_resize(n))
			{
				err_msg = "is too large (out of memory)";
				return false;
			}
			if (n)
				utf16_convert(pData + 2, size - 2, utf16_be, conv.data(), n, err_msg);
			pText = conv.data();
			text_size = n;
		}

		// One BOM only: after a UTF-16 BOM, a U+FEFF (e.g. iconv's FF FE FF FE ... from a UTF-8 file with a BOM) is a misplaced BOM (an error).
		size_t ofs = 0;
		if (!check_listing_file_text(pText, text_size, (!utf16_le) && (!utf16_be), ofs, err_msg))
			return false;
		if (ofs)
		{
			pText += ofs;
			text_size -= ofs;
		}
		return true;
	}

	bool listing_file_text_to_utf8(const uint8_t* pData, size_t size, std::string& text, std::string& err_msg)
	{
		text.clear();
		uint8_vec conv;
		const uint8_t* pText = nullptr;
		size_t text_size = 0;
		if (!decode_listing_text(pData, size, conv, pText, text_size, err_msg))
			return false;
		if (text_size)
			text.assign(reinterpret_cast<const char*>(pText), text_size);
		return true;
	}

	const char* const cReadTextFileOpenError = "can't be opened";
	const char* const cReadTextFileReadError = "can't be read (read error)";

	bool read_text_file_lines(const char* pFilename, basisu::vector<std::string>& lines, std::string* pError)
	{
		lines.clear();
		if (pError)
			pError->clear();

		// A stream read to EOF (no fseek()/ftell(): those fail on pipes), capped so @/dev/zero can't take all memory.
		FILE* pFile = fopen_safe(pFilename, "rb");
		if (!pFile)
		{
			if (pError)
				*pError = cReadTextFileOpenError;
			return false;
		}
		const size_t cMaxSize = (size_t)256 * 1024 * 1024, cChunk = 64 * 1024;
		uint8_vec data;
		for ( ; ; )
		{
			const size_t old_size = data.size();
			if (old_size > cMaxSize)
			{
				fclose(pFile);
				if (pError)
					*pError = "is larger than 256 MB";
				return false;
			}
			// Geometric growth, capped one chunk past the limit (enough to see that a file is larger), so a large file isn't reallocated once per chunk.
			if ((old_size + cChunk > data.capacity()) &&
				(!data.try_reserve(minimum<size_t>(maximum<size_t>(data.capacity() * 2, (size_t)1024 * 1024), cMaxSize + cChunk))))
			{
				fclose(pFile);
				if (pError)
					*pError = "is too large (out of memory)";
				return false;
			}
			if (!data.try_resize(old_size + cChunk))
			{
				fclose(pFile);
				if (pError)
					*pError = "is too large (out of memory)";
				return false;
			}
			const size_t n = fread(&data[old_size], 1, cChunk, pFile);
			data.resize(old_size + n);
			if (n < cChunk)
			{
				const bool read_error = ferror(pFile) != 0;
				fclose(pFile);
				if (read_error)
				{
					if (pError)
						*pError = cReadTextFileReadError;
					return false;
				}
				break;
			}
		}
		if (data.size() > cMaxSize)
		{
			if (pError)
				*pError = "is larger than 256 MB";
			return false;
		}

		// ASCII, UTF-8 or UTF-16 with a byte order mark, as UTF-8 without a BOM: split straight from the file's bytes, or from the converted
		// UTF-16 (the file's bytes are freed first).
		uint8_vec conv;
		const uint8_t* pText = nullptr;
		size_t text_size = 0;
		std::string enc_err;
		if (!decode_listing_text(data.data(), data.size(), conv, pText, text_size, enc_err))
		{
			if (pError)
				*pError = enc_err;
			return false;
		}
		if (conv.size())
			data.clear();		// the text is in conv

		// Two passes: count the lines, reserve them (out of memory is an error, not an abort), then add them.
		auto is_space = [](uint8_t c) { return (c == ' ') || (c == '\t') || (c == '\r') || (c == '\n') || (c == '\v') || (c == '\f'); };
		for (uint32_t pass = 0; pass < 2; pass++)
		{
			size_t num_lines = 0;
			for (size_t ofs = 0; ofs < text_size; )
			{
				const uint8_t* pEnd = static_cast<const uint8_t*>(memchr(pText + ofs, '\n', text_size - ofs));
				const size_t end = pEnd ? (size_t)(pEnd - pText) : text_size;
				size_t b0 = ofs, b1 = end;
				while ((b0 < b1) && is_space(pText[b0]))
					b0++;
				while ((b1 > b0) && is_space(pText[b1 - 1]))
					b1--;
				if (b1 > b0)
				{
					if (pass)
						lines.push_back(std::string(reinterpret_cast<const char*>(pText + b0), b1 - b0));
					num_lines++;
				}
				ofs = end + 1;
			}
			if ((!pass) && (!lines.try_reserve(num_lines)))
			{
				if (pError)
					*pError = "is too large (out of memory)";
				return false;
			}
		}
		return true;
	}

	bool read_file_to_vec(const char* pFilename, uint8_vec& data)
	{
		FILE* pFile = nullptr;
#ifdef _WIN32
		fopen_s(&pFile, pFilename, "rb");
#else
		pFile = fopen(pFilename, "rb");
#endif
		if (!pFile)
			return false;
				
		fseek(pFile, 0, SEEK_END);
#ifdef _WIN32
		int64_t filesize = _ftelli64(pFile);
#elif defined(__ANDROID__) && !defined(__LP64__) && defined(__ANDROID_API__) && (__ANDROID_API__ < 24)
		// 32-bit Android Bionic hides ftello() under _FILE_OFFSET_BITS=64 prior to API 24 (ftello64).
		int64_t filesize = (int64_t)ftell(pFile);
#else
		int64_t filesize = ftello(pFile);
#endif
		if (filesize < 0)
		{
			fclose(pFile);
			return false;
		}
		fseek(pFile, 0, SEEK_SET);

		if (sizeof(size_t) == sizeof(uint32_t))
		{
			if (filesize > 0x70000000)
			{
				// File might be too big to load safely in one alloc
				fclose(pFile);
				return false;
			}
		}

		if (!data.try_resize((size_t)filesize))
		{
			fclose(pFile);
			return false;
		}

		if (filesize)
		{
			if (fread(&data[0], 1, (size_t)filesize, pFile) != (size_t)filesize)
			{
				fclose(pFile);
				return false;
			}
		}

		fclose(pFile);
		return true;
	}

	bool read_file_to_data(const char* pFilename, void *pData, size_t len)
	{
		assert(pData && len);
		if ((!pData) || (!len))
			return false;

		FILE* pFile = nullptr;
#ifdef _WIN32
		fopen_s(&pFile, pFilename, "rb");
#else
		pFile = fopen(pFilename, "rb");
#endif
		if (!pFile)
			return false;

		fseek(pFile, 0, SEEK_END);
#ifdef _WIN32
		int64_t filesize = _ftelli64(pFile);
#elif defined(__ANDROID__) && !defined(__LP64__) && defined(__ANDROID_API__) && (__ANDROID_API__ < 24)
		// 32-bit Android Bionic hides ftello() under _FILE_OFFSET_BITS=64 prior to API 24 (ftello64).
		int64_t filesize = (int64_t)ftell(pFile);
#else
		int64_t filesize = ftello(pFile);
#endif

		if ((filesize < 0) || ((size_t)filesize < len))
		{
			fclose(pFile);
			return false;
		}
		fseek(pFile, 0, SEEK_SET);
				
		if (fread(pData, 1, (size_t)len, pFile) != (size_t)len)
		{
			fclose(pFile);
			return false;
		}

		fclose(pFile);
		return true;
	}

	bool write_data_to_file(const char* pFilename, const void* pData, size_t len)
	{
		FILE* pFile = nullptr;
#ifdef _WIN32
		fopen_s(&pFile, pFilename, "wb");
#else
		pFile = fopen(pFilename, "wb");
#endif
		if (!pFile)
			return false;

		if (len)
		{
			if (fwrite(pData, 1, len, pFile) != len)
			{
				fclose(pFile);
				return false;
			}
		}

		return fclose(pFile) != EOF;
	}
		
	// Checks the Resamplers image_resample() just created (it must: a Resampler that failed to initialize has no contributor lists, and
	// using it crashes). Returns 0 if they're usable. Otherwise deletes them all and returns -1 if the caller should give up (an unknown filter
	// name, or any failure at a kernel scale >= 1.0), or 1 if it should retry with a kernel scale of 1.0.
	// Why the retry: a kernel scale (filter_scale, e.g. basisu's -mip_scale) below 1.0 narrows the filter kernel. Narrowed far enough, no
	// source sample under it gets a non-zero weight, and the Resampler can't build its contributor lists (make_clist() returns NULL and the
	// status is STATUS_OUT_OF_MEMORY). When halving, the source samples nearest each output pixel are 0.5 texel away, so this happens below a
	// scale of 0.25 / filter support: box < 0.5, tent < 0.25, kaiser (the default) < ~0.083, lanczos4 < 0.0625. Nothing proper can be produced
	// with such a kernel; it's a rare, user-chosen setting, so we warn and fall back to the filter's natural size (scale 1.0), which always works.
	// warn_on_retry false: the caller prints its own warning (it asked for the used scale).
	static int check_image_resampler_status(Resampler::Status status, const char* pFilter, float filter_scale, float filter_scale_y,
		uint32_t src_w, uint32_t src_h, uint32_t dst_w, uint32_t dst_h, bool warn_on_retry)
	{
		if (status == Resampler::STATUS_OKAY)
			return 0;

		if (status == Resampler::STATUS_BAD_FILTER_NAME)
		{
			error_printf("image_resample: unknown filter \"%s\"\n", pFilter ? pFilter : "(null)");
			return -1;
		}

		if ((filter_scale < 1.0f) || ((filter_scale_y >= 0.0f) && (filter_scale_y < 1.0f)))
		{
			if (warn_on_retry)
				fmt_warning_printf("image_resample: filter \"{}\" with kernel scale {} is too narrow to resample {}x{} to {}x{} (no source pixels fall "
					"under the kernel); retrying with kernel scale 1.0\n", pFilter ? pFilter : BASISU_RESAMPLER_DEFAULT_FILTER,
					(filter_scale_y >= 0.0f) ? minimum(filter_scale, filter_scale_y) : filter_scale, src_w, src_h, dst_w, dst_h);
			return 1;
		}

		error_printf("image_resample: the resampler failed to initialize (status %i)\n", (int)status);
		return -1;
	}

	bool image_resample(const image &src, image &dst, bool srgb,
		const char *pFilter, float filter_scale,
		bool wrapping,
		uint32_t first_comp, uint32_t num_comps,
		float filter_scale_y, float* pUsed_filter_scale,
		bool use_fast_resampler)
	{
		if (pUsed_filter_scale)
			*pUsed_filter_scale = filter_scale;

		const uint32_t cMaxComps = 4;

		const uint32_t src_w = src.get_width(), src_h = src.get_height();
		const uint32_t dst_w = dst.get_width(), dst_h = dst.get_height();

		if (maximum(src_w, src_h) > BASISU_RESAMPLER_MAX_DIMENSION)
		{
			error_printf("Image is too large!\n");
			return false;
		}

		if (!src_w || !src_h || !dst_w || !dst_h)
			return false;

		if ((num_comps < 1) || (num_comps > cMaxComps) || (first_comp > cMaxComps) || ((first_comp + num_comps) > cMaxComps))
			return false;

		if ((minimum(dst_w, dst_h) < 1) || (maximum(dst_w, dst_h) > BASISU_RESAMPLER_MAX_DIMENSION))
		{
			error_printf("Image is too large!\n");
			return false;
		}

		if (!std::isfinite(filter_scale) || !(filter_scale > 0.0f) || !std::isfinite(filter_scale_y) || (filter_scale_y == 0.0f))
			return false;

		const char *pEff_filter = pFilter ? pFilter : BASISU_RESAMPLER_DEFAULT_FILTER;
		if (find_resample_filter(pEff_filter) < 0)
		{
			error_printf("image_resample: unknown filter \"%s\"\n", pFilter ? pFilter : "(null)");
			return false;
		}

		if ( (src_w == dst_w) && (src_h == dst_h) && 
			(filter_scale == 1.0f) &&
			((filter_scale_y < 0.0f) || (filter_scale_y == 1.0f)) )
		{
			if (&src == &dst)
				return true;
			if ((first_comp == 0) && (num_comps == 4))
			{
				dst = src;
			}
			else
			{
				for (uint32_t y = 0; y < dst_h; ++y)
				{
					const color_rgba *pS = &src(0, y);
					color_rgba *pD = &dst(0, y);
					for (uint32_t x = 0; x < dst_w; ++x)
						for (uint32_t c = 0; c < num_comps; ++c)
							pD[x][first_comp + c] = pS[x][first_comp + c];
				}
			}
			return true;
		}

		if (&src == &dst)
		{
			image src_copy(src);
			return image_resample(src_copy, dst, srgb, pFilter, filter_scale, wrapping, first_comp, num_comps, filter_scale_y, pUsed_filter_scale, use_fast_resampler);
		}

		ensure_resample_luts_initialized();
		const int LINEAR_TO_SRGB_TABLE_SIZE = RESAMPLE_LINEAR_TO_SRGB_TABLE_SIZE;
		const float* const srgb_to_linear_table = g_resample_srgb_to_linear_table;
		const float* const u8_to_linear_table = g_resample_u8_to_linear_table;
		const uint8_t* const linear_to_srgb_table = g_resample_linear_to_srgb_table;

		const float eff_scale_y = (filter_scale_y >= 0.0f) ? filter_scale_y : filter_scale;

		static_assert(sizeof(color_rgba) == 4, "color_rgba must be 4 bytes");

		// Fast pure-2D packed-RGBA SIMD resampler (100% bit-exact to classic scalar Resampler below).
		if (use_fast_resampler && (first_comp == 0) && ((num_comps == 3) || (num_comps == 4)))
		{
			const Resampler::Status st = fast_resample_rgba8(
				(const uint8_t *)&src(0, 0), src_w, src_h, src.get_pitch(),
				(uint8_t *)&dst(0, 0), dst_w, dst_h, dst.get_pitch(),
				srgb, pEff_filter, filter_scale, eff_scale_y,
				wrapping ? Resampler::BOUNDARY_WRAP : Resampler::BOUNDARY_CLAMP,
				num_comps,
				srgb_to_linear_table, u8_to_linear_table,
				linear_to_srgb_table, LINEAR_TO_SRGB_TABLE_SIZE);

			const int check = check_image_resampler_status(st, pFilter, filter_scale, filter_scale_y, src_w, src_h, dst_w, dst_h, !pUsed_filter_scale);
			if (check == 0)
				return true;
			if (check < 0)
				return false;
			if (pUsed_filter_scale)
				*pUsed_filter_scale = 1.0f;
			return image_resample(src, dst, srgb, pFilter, 1.0f, wrapping, first_comp, num_comps, (filter_scale_y >= 0.0f) ? 1.0f : filter_scale_y, nullptr, use_fast_resampler);
		}

		// Classic scalar Resampler path (permanent oracle, and used for non-RGBA channel slices or when use_fast_resampler == false).
		std::vector<float> samples[cMaxComps];
		std::unique_ptr<Resampler> resamplers[cMaxComps];

		resamplers[0].reset(new Resampler(src_w, src_h, dst_w, dst_h,
			wrapping ? Resampler::BOUNDARY_WRAP : Resampler::BOUNDARY_CLAMP, 0.0f, 1.0f,
			pEff_filter, nullptr, nullptr, 
			filter_scale, eff_scale_y, 0, 0));

		Resampler::Status status = resamplers[0]->status();
		if (status == Resampler::STATUS_OKAY)
		{
			samples[0].resize(src_w);
			for (uint32_t i = 1; i < num_comps; ++i)
			{
				resamplers[i].reset(new Resampler(src_w, src_h, dst_w, dst_h,
					wrapping ? Resampler::BOUNDARY_WRAP : Resampler::BOUNDARY_CLAMP, 0.0f, 1.0f,
					pEff_filter, resamplers[0]->get_clist_x(), resamplers[0]->get_clist_y(),
					filter_scale, eff_scale_y, 0, 0));
				if (resamplers[i]->status() != Resampler::STATUS_OKAY)
				{
					status = resamplers[i]->status();
					break;
				}
				samples[i].resize(src_w);
			}
		}

		const int check = check_image_resampler_status(status, pFilter, filter_scale, filter_scale_y, src_w, src_h, dst_w, dst_h, !pUsed_filter_scale);
		if (check < 0)
			return false;
		if (check > 0)
		{
			if (pUsed_filter_scale)
				*pUsed_filter_scale = 1.0f;
			return image_resample(src, dst, srgb, pFilter, 1.0f, wrapping, first_comp, num_comps, (filter_scale_y >= 0.0f) ? 1.0f : filter_scale_y, nullptr, use_fast_resampler);
		}

		uint32_t dst_y = 0;

		for (uint32_t src_y = 0; src_y < src_h; ++src_y)
		{
			const color_rgba *pSrc = &src(0, src_y);

			// Put source lines into resampler(s)
			for (uint32_t x = 0; x < src_w; ++x)
			{
				for (uint32_t c = 0; c < num_comps; ++c)
				{
					const uint32_t comp_index = first_comp + c;
					const uint32_t v = (*pSrc)[comp_index];

					if (!srgb || (comp_index == 3))
						samples[c][x] = u8_to_linear_table[v];
					else
						samples[c][x] = srgb_to_linear_table[v];
				}

				pSrc++;
			}

			for (uint32_t c = 0; c < num_comps; ++c)
			{
				if (!resamplers[c]->put_line(&samples[c][0]))
					return false;
			}

			// Now retrieve any output lines
			for (;;)
			{
				uint32_t c;
				for (c = 0; c < num_comps; ++c)
				{
					const uint32_t comp_index = first_comp + c;

					const float *pOutput_samples = resamplers[c]->get_line();
					if (!pOutput_samples)
						break;

					const bool linear_flag = !srgb || (comp_index == 3);
					
					color_rgba *pDst = &dst(0, dst_y);

					for (uint32_t x = 0; x < dst_w; x++)
					{
						// TODO: Add dithering
						if (linear_flag)
						{
							int j = (int)(255.0f * pOutput_samples[x] + .5f);
							(*pDst)[comp_index] = (uint8_t)clamp<int>(j, 0, 255);
						}
						else
						{
							int j = (int)((LINEAR_TO_SRGB_TABLE_SIZE - 1) * pOutput_samples[x] + .5f);
							(*pDst)[comp_index] = linear_to_srgb_table[clamp<int>(j, 0, LINEAR_TO_SRGB_TABLE_SIZE - 1)];
						}

						pDst++;
					}
				}
				if (c < num_comps)
					break;

				++dst_y;
			}
		}

		return true;
	}

	bool image_resample(const imagef& src, imagef& dst, 
		const char* pFilter, float filter_scale,
		bool wrapping,
		uint32_t first_comp, uint32_t num_comps, float* pUsed_filter_scale,
		bool use_fast_resampler)
	{
		if (pUsed_filter_scale)
			*pUsed_filter_scale = filter_scale;

		const uint32_t cMaxComps = 4;

		const uint32_t src_w = src.get_width(), src_h = src.get_height();
		const uint32_t dst_w = dst.get_width(), dst_h = dst.get_height();

		if (maximum(src_w, src_h) > BASISU_RESAMPLER_MAX_DIMENSION)
		{
			error_printf("Image is too large!\n");
			return false;
		}

		if (!src_w || !src_h || !dst_w || !dst_h)
			return false;

		if ((num_comps < 1) || (num_comps > cMaxComps) || (first_comp > cMaxComps) || ((first_comp + num_comps) > cMaxComps))
			return false;

		if ((minimum(dst_w, dst_h) < 1) || (maximum(dst_w, dst_h) > BASISU_RESAMPLER_MAX_DIMENSION))
		{
			error_printf("Image is too large!\n");
			return false;
		}

		if (!std::isfinite(filter_scale) || !(filter_scale > 0.0f))
			return false;

		const char *pEff_filter = pFilter ? pFilter : BASISU_RESAMPLER_DEFAULT_FILTER;
		if (find_resample_filter(pEff_filter) < 0)
		{
			error_printf("image_resample: unknown filter \"%s\"\n", pFilter ? pFilter : "(null)");
			return false;
		}

		if ((src_w == dst_w) && (src_h == dst_h) && (filter_scale == 1.0f))
		{
			if (&src == &dst)
				return true;
			if ((first_comp == 0) && (num_comps == 4))
			{
				dst = src;
			}
			else
			{
				for (uint32_t y = 0; y < dst_h; ++y)
				{
					const vec4F *pS = &src(0, y);
					vec4F *pD = &dst(0, y);
					for (uint32_t x = 0; x < dst_w; ++x)
						for (uint32_t c = 0; c < num_comps; ++c)
							pD[x][first_comp + c] = pS[x][first_comp + c];
				}
			}
			return true;
		}

		if (&src == &dst)
		{
			imagef src_copy(src);
			return image_resample(src_copy, dst, pFilter, filter_scale, wrapping, first_comp, num_comps, pUsed_filter_scale, use_fast_resampler);
		}

		static_assert(sizeof(vec4F) == 4 * sizeof(float), "vec4F must be 4 contiguous floats");

		// Fast pure-2D packed-RGBA float4 SIMD resampler (100% bit-exact to classic scalar Resampler below).
		if (use_fast_resampler && (first_comp == 0) && ((num_comps == 3) || (num_comps == 4)))
		{
			const Resampler::Status st = fast_resample_rgba_f32(
				&src(0, 0)[0], src_w, src_h, src.get_pitch(),
				&dst(0, 0)[0], dst_w, dst_h, dst.get_pitch(),
				pEff_filter, filter_scale, filter_scale,
				wrapping ? Resampler::BOUNDARY_WRAP : Resampler::BOUNDARY_CLAMP,
				num_comps);

			const int check = check_image_resampler_status(st, pFilter, filter_scale, -1.0f, src_w, src_h, dst_w, dst_h, !pUsed_filter_scale);
			if (check == 0)
				return true;
			if (check < 0)
				return false;
			if (pUsed_filter_scale)
				*pUsed_filter_scale = 1.0f;
			return image_resample(src, dst, pFilter, 1.0f, wrapping, first_comp, num_comps, nullptr, use_fast_resampler);
		}

		// Classic scalar Resampler path (permanent oracle, and used for non-RGBA channel slices or when use_fast_resampler == false).
		std::vector<float> samples[cMaxComps];
		std::unique_ptr<Resampler> resamplers[cMaxComps];

		resamplers[0].reset(new Resampler(src_w, src_h, dst_w, dst_h,
			wrapping ? Resampler::BOUNDARY_WRAP : Resampler::BOUNDARY_CLAMP, 1.0f, 0.0f, // no clamping
			pEff_filter, nullptr, nullptr, filter_scale, filter_scale, 0, 0));

		Resampler::Status status = resamplers[0]->status();
		if (status == Resampler::STATUS_OKAY)
		{
			samples[0].resize(src_w);
			for (uint32_t i = 1; i < num_comps; ++i)
			{
				resamplers[i].reset(new Resampler(src_w, src_h, dst_w, dst_h,
					wrapping ? Resampler::BOUNDARY_WRAP : Resampler::BOUNDARY_CLAMP, 1.0f, 0.0f, // no clamping
					pEff_filter, resamplers[0]->get_clist_x(), resamplers[0]->get_clist_y(), filter_scale, filter_scale, 0, 0));
				if (resamplers[i]->status() != Resampler::STATUS_OKAY)
				{
					status = resamplers[i]->status();
					break;
				}
				samples[i].resize(src_w);
			}
		}

		const int check = check_image_resampler_status(status, pFilter, filter_scale, -1.0f, src_w, src_h, dst_w, dst_h, !pUsed_filter_scale);
		if (check < 0)
			return false;
		if (check > 0)
		{
			if (pUsed_filter_scale)
				*pUsed_filter_scale = 1.0f;
			return image_resample(src, dst, pFilter, 1.0f, wrapping, first_comp, num_comps, nullptr, use_fast_resampler);
		}

		uint32_t dst_y = 0;

		for (uint32_t src_y = 0; src_y < src_h; ++src_y)
		{
			const vec4F* pSrc = &src(0, src_y);

			// Put source lines into resampler(s)
			for (uint32_t x = 0; x < src_w; ++x)
			{
				for (uint32_t c = 0; c < num_comps; ++c)
				{
					const uint32_t comp_index = first_comp + c;
					const float v = (*pSrc)[comp_index];

					samples[c][x] = v;
				}

				pSrc++;
			}

			for (uint32_t c = 0; c < num_comps; ++c)
			{
				if (!resamplers[c]->put_line(&samples[c][0]))
					return false;
			}

			// Now retrieve any output lines
			for (;;)
			{
				uint32_t c;
				for (c = 0; c < num_comps; ++c)
				{
					const uint32_t comp_index = first_comp + c;

					const float* pOutput_samples = resamplers[c]->get_line();
					if (!pOutput_samples)
						break;
										
					vec4F* pDst = &dst(0, dst_y);

					for (uint32_t x = 0; x < dst_w; x++)
					{
						(*pDst)[comp_index] = pOutput_samples[x];
						pDst++;
					}
				}
				if (c < num_comps)
					break;

				++dst_y;
			}
		}

		return true;
	}

	void canonical_huffman_calculate_minimum_redundancy(sym_freq *A, int num_syms)
	{
		// See the paper "In-Place Calculation of Minimum Redundancy Codes" by Moffat and Katajainen
		if (!num_syms)
			return;

		if (1 == num_syms)
		{
			A[0].m_key = 1;
			return;
		}
		
		A[0].m_key += A[1].m_key;
		
		int s = 2, r = 0, next;
		for (next = 1; next < (num_syms - 1); ++next)
		{
			if ((s >= num_syms) || (A[r].m_key < A[s].m_key))
			{
				A[next].m_key = A[r].m_key;
				A[r].m_key = next;
				++r;
			}
			else
			{
				A[next].m_key = A[s].m_key;
				++s;
			}

			if ((s >= num_syms) || ((r < next) && A[r].m_key < A[s].m_key))
			{
				A[next].m_key = A[next].m_key + A[r].m_key;
				A[r].m_key = next;
				++r;
			}
			else
			{
				A[next].m_key = A[next].m_key + A[s].m_key;
				++s;
			}
		}
		A[num_syms - 2].m_key = 0;

		for (next = num_syms - 3; next >= 0; --next)
		{
			A[next].m_key = 1 + A[A[next].m_key].m_key;
		}

		int num_avail = 1, num_used = 0, depth = 0;
		r = num_syms - 2;
		next = num_syms - 1;
		while (num_avail > 0)
		{
			for ( ; (r >= 0) && ((int)A[r].m_key == depth); ++num_used, --r )
				;

			for ( ; num_avail > num_used; --next, --num_avail)
				A[next].m_key = depth;

			num_avail = 2 * num_used;
			num_used = 0;
			++depth;
		}
	}

	void canonical_huffman_enforce_max_code_size(int *pNum_codes, int code_list_len, int max_code_size)
	{
		int i;
		uint32_t total = 0;
		if (code_list_len <= 1)
			return;

		for (i = max_code_size + 1; i <= cHuffmanMaxSupportedInternalCodeSize; i++)
			pNum_codes[max_code_size] += pNum_codes[i];

		for (i = max_code_size; i > 0; i--)
			total += (((uint32_t)pNum_codes[i]) << (max_code_size - i));

		while (total != (1UL << max_code_size))
		{
			pNum_codes[max_code_size]--;
			for (i = max_code_size - 1; i > 0; i--)
			{
				if (pNum_codes[i])
				{
					pNum_codes[i]--;
					pNum_codes[i + 1] += 2;
					break;
				}
			}

			total--;
		}
	}

	sym_freq *canonical_huffman_radix_sort_syms(uint32_t num_syms, sym_freq *pSyms0, sym_freq *pSyms1)
	{
		uint32_t total_passes = 2, pass_shift, pass, i, hist[256 * 2];
		sym_freq *pCur_syms = pSyms0, *pNew_syms = pSyms1;

		clear_obj(hist);

		for (i = 0; i < num_syms; i++)
		{
			uint32_t freq = pSyms0[i].m_key;
			
			// We scale all input frequencies to 16-bits.
			assert(freq <= UINT16_MAX);

			hist[freq & 0xFF]++;
			hist[256 + ((freq >> 8) & 0xFF)]++;
		}

		while ((total_passes > 1) && (num_syms == hist[(total_passes - 1) * 256]))
			total_passes--;

		for (pass_shift = 0, pass = 0; pass < total_passes; pass++, pass_shift += 8)
		{
			const uint32_t *pHist = &hist[pass << 8];
			uint32_t offsets[256], cur_ofs = 0;
			for (i = 0; i < 256; i++)
			{
				offsets[i] = cur_ofs;
				cur_ofs += pHist[i];
			}

			for (i = 0; i < num_syms; i++)
				pNew_syms[offsets[(pCur_syms[i].m_key >> pass_shift) & 0xFF]++] = pCur_syms[i];

			sym_freq *t = pCur_syms;
			pCur_syms = pNew_syms;
			pNew_syms = t;
		}

		return pCur_syms;
	}

	bool huffman_encoding_table::init(uint32_t num_syms, const uint16_t *pFreq, uint32_t max_code_size)
	{
		if (max_code_size > cHuffmanMaxSupportedCodeSize)
			return false;
		if ((!num_syms) || (num_syms > cHuffmanMaxSyms))
			return false;

		uint32_t total_used_syms = 0;
		for (uint32_t i = 0; i < num_syms; i++)
			if (pFreq[i])
				total_used_syms++;

		if (!total_used_syms)
			return false;

		std::vector<sym_freq> sym_freq0(total_used_syms), sym_freq1(total_used_syms);
		for (uint32_t i = 0, j = 0; i < num_syms; i++)
		{
			if (pFreq[i])
			{
				sym_freq0[j].m_key = pFreq[i];
				sym_freq0[j++].m_sym_index = static_cast<uint16_t>(i);
			}
		}

		sym_freq *pSym_freq = canonical_huffman_radix_sort_syms(total_used_syms, &sym_freq0[0], &sym_freq1[0]);

		canonical_huffman_calculate_minimum_redundancy(pSym_freq, total_used_syms);

		int num_codes[cHuffmanMaxSupportedInternalCodeSize + 1];
		clear_obj(num_codes);

		for (uint32_t i = 0; i < total_used_syms; i++)
		{
			if (pSym_freq[i].m_key > cHuffmanMaxSupportedInternalCodeSize)
				return false;

			num_codes[pSym_freq[i].m_key]++;
		}

		canonical_huffman_enforce_max_code_size(num_codes, total_used_syms, max_code_size);

		m_code_sizes.resize(0);
		m_code_sizes.resize(num_syms);

		m_codes.resize(0);
		m_codes.resize(num_syms);

		for (uint32_t i = 1, j = total_used_syms; i <= max_code_size; i++)
			for (uint32_t l = num_codes[i]; l > 0; l--)
				m_code_sizes[pSym_freq[--j].m_sym_index] = static_cast<uint8_t>(i);

		uint32_t next_code[cHuffmanMaxSupportedInternalCodeSize + 1];

		next_code[1] = 0;
		for (uint32_t j = 0, i = 2; i <= max_code_size; i++)
			next_code[i] = j = ((j + num_codes[i - 1]) << 1);

		for (uint32_t i = 0; i < num_syms; i++)
		{
			uint32_t rev_code = 0, code, code_size;
			if ((code_size = m_code_sizes[i]) == 0)
				continue;
			if (code_size > cHuffmanMaxSupportedInternalCodeSize)
				return false;
			code = next_code[code_size]++;
			for (uint32_t l = code_size; l > 0; l--, code >>= 1)
				rev_code = (rev_code << 1) | (code & 1);
			m_codes[i] = static_cast<uint16_t>(rev_code);
		}

		return true;
	}

	bool huffman_encoding_table::init(uint32_t num_syms, const uint32_t *pSym_freq, uint32_t max_code_size)
	{
		if ((!num_syms) || (num_syms > cHuffmanMaxSyms))
			return false;

		uint16_vec sym_freq(num_syms);

		uint32_t max_freq = 0;
		for (uint32_t i = 0; i < num_syms; i++)
			max_freq = maximum(max_freq, pSym_freq[i]);

		if (max_freq < UINT16_MAX)
		{
			for (uint32_t i = 0; i < num_syms; i++)
				sym_freq[i] = static_cast<uint16_t>(pSym_freq[i]);
		}
		else
		{
			for (uint32_t i = 0; i < num_syms; i++)
			{
				if (pSym_freq[i])
				{
					uint32_t f = static_cast<uint32_t>((static_cast<uint64_t>(pSym_freq[i]) * 65534U + (max_freq >> 1)) / max_freq);
					sym_freq[i] = static_cast<uint16_t>(clamp<uint32_t>(f, 1, 65534));
				}
			}
		}

		return init(num_syms, &sym_freq[0], max_code_size);
	}

	void bitwise_coder::end_nonzero_run(uint16_vec &syms, uint32_t &run_size, uint32_t len)
	{
		if (run_size)
		{
			if (run_size < cHuffmanSmallRepeatSizeMin)
			{
				while (run_size--)
					syms.push_back(static_cast<uint16_t>(len));
			}
			else if (run_size <= cHuffmanSmallRepeatSizeMax)
			{
				syms.push_back(static_cast<uint16_t>(cHuffmanSmallRepeatCode | ((run_size - cHuffmanSmallRepeatSizeMin) << 6)));
			}
			else
			{
				assert((run_size >= cHuffmanBigRepeatSizeMin) && (run_size <= cHuffmanBigRepeatSizeMax));
				syms.push_back(static_cast<uint16_t>(cHuffmanBigRepeatCode | ((run_size - cHuffmanBigRepeatSizeMin) << 6)));
			}
		}

		run_size = 0;
	}

	void bitwise_coder::end_zero_run(uint16_vec &syms, uint32_t &run_size)
	{
		if (run_size)
		{
			if (run_size < cHuffmanSmallZeroRunSizeMin)
			{
				while (run_size--)
					syms.push_back(0);
			}
			else if (run_size <= cHuffmanSmallZeroRunSizeMax)
			{
				syms.push_back(static_cast<uint16_t>(cHuffmanSmallZeroRunCode | ((run_size - cHuffmanSmallZeroRunSizeMin) << 6)));
			}
			else
			{
				assert((run_size >= cHuffmanBigZeroRunSizeMin) && (run_size <= cHuffmanBigZeroRunSizeMax));
				syms.push_back(static_cast<uint16_t>(cHuffmanBigZeroRunCode | ((run_size - cHuffmanBigZeroRunSizeMin) << 6)));
			}
		}

		run_size = 0;
	}

	uint32_t bitwise_coder::emit_huffman_table(const huffman_encoding_table &tab)
	{
		const uint64_t start_bits = m_total_bits;

		const uint8_vec &code_sizes = tab.get_code_sizes();

		uint32_t total_used = tab.get_total_used_codes();
		put_bits(total_used, cHuffmanMaxSymsLog2);
			
		if (!total_used)
			return 0;

		uint16_vec syms;
		syms.reserve(total_used + 16);

		uint32_t prev_code_len = UINT_MAX, zero_run_size = 0, nonzero_run_size = 0;

		for (uint32_t i = 0; i <= total_used; ++i)
		{
			const uint32_t code_len = (i == total_used) ? 0xFF : code_sizes[i];
			assert((code_len == 0xFF) || (code_len <= 16));

			if (code_len)
			{
				end_zero_run(syms, zero_run_size);

				if (code_len != prev_code_len)
				{
					end_nonzero_run(syms, nonzero_run_size, prev_code_len);
					if (code_len != 0xFF)
						syms.push_back(static_cast<uint16_t>(code_len));
				}
				else if (++nonzero_run_size == cHuffmanBigRepeatSizeMax)
					end_nonzero_run(syms, nonzero_run_size, prev_code_len);
			}
			else
			{
				end_nonzero_run(syms, nonzero_run_size, prev_code_len);

				if (++zero_run_size == cHuffmanBigZeroRunSizeMax)
					end_zero_run(syms, zero_run_size);
			}

			prev_code_len = code_len;
		}

		histogram h(cHuffmanTotalCodelengthCodes);
		for (uint32_t i = 0; i < syms.size(); i++)
			h.inc(syms[i] & 63);

		huffman_encoding_table ct;
		if (!ct.init(h, 7))
			return 0;

		assert(cHuffmanTotalSortedCodelengthCodes == cHuffmanTotalCodelengthCodes);

		uint32_t total_codelength_codes;
		for (total_codelength_codes = cHuffmanTotalSortedCodelengthCodes; total_codelength_codes > 0; total_codelength_codes--)
			if (ct.get_code_sizes()[g_huffman_sorted_codelength_codes[total_codelength_codes - 1]])
				break;

		assert(total_codelength_codes);

		put_bits(total_codelength_codes, 5);
		for (uint32_t i = 0; i < total_codelength_codes; i++)
			put_bits(ct.get_code_sizes()[g_huffman_sorted_codelength_codes[i]], 3);

		for (uint32_t i = 0; i < syms.size(); ++i)
		{
			const uint32_t l = syms[i] & 63, e = syms[i] >> 6;

			put_code(l, ct);
				
			if (l == cHuffmanSmallZeroRunCode)
				put_bits(e, cHuffmanSmallZeroRunExtraBits);
			else if (l == cHuffmanBigZeroRunCode)
				put_bits(e, cHuffmanBigZeroRunExtraBits);
			else if (l == cHuffmanSmallRepeatCode)
				put_bits(e, cHuffmanSmallRepeatExtraBits);
			else if (l == cHuffmanBigRepeatCode)
				put_bits(e, cHuffmanBigRepeatExtraBits);
		}

		return (uint32_t)(m_total_bits - start_bits);
	}

	bool huffman_test(int rand_seed, uint32_t num_iters)
	{
		histogram h(19);

		// Feed in a fibonacci sequence to force large codesizes
		h[0] += 1; h[1] += 1; h[2] += 2; h[3] += 3;
		h[4] += 5; h[5] += 8; h[6] += 13; h[7] += 21;
		h[8] += 34; h[9] += 55; h[10] += 89; h[11] += 144;
		h[12] += 233; h[13] += 377; h[14] += 610; h[15] += 987;
		h[16] += 1597; h[17] += 2584; h[18] += 4181;

		huffman_encoding_table etab;
		etab.init(h, 16);
		
		for (uint32_t q = 0; q < 1024; q++)
		{
			bitwise_coder c;
			c.init(1024);

			c.emit_huffman_table(etab);
			for (int i = 0; i < 19; i++)
				c.put_code(i, etab);

			c.flush();

			basist::bitwise_decoder d;
			d.init(&c.get_bytes()[0], static_cast<uint32_t>(c.get_bytes().size()));

			basist::huffman_decoding_table dtab;
			bool success = d.read_huffman_table(dtab);
			if (!success)
			{
				assert(0);
				printf("Failure 5\n");
				return false;
			}

			for (uint32_t i = 0; i < 19; i++)
			{
				uint32_t s = d.decode_huffman(dtab);
				if (s != i)
				{
					assert(0);
					printf("Failure 5\n");
					return false;
				}
			}
		}

		// Exhaustive single-symbol incomplete prefix-tree test across code sizes 1..16
		static const uint32_t s_single_sizes[] = { 1, 2, 16, 256 };
		for (uint32_t total_syms : s_single_sizes)
		{
			uint8_vec code_sizes(total_syms);
			const uint32_t sym = total_syms - 1;
			for (uint32_t code_size = 1; code_size <= cHuffmanMaxSupportedCodeSize; code_size++)
			{
				code_sizes[sym] = static_cast<uint8_t>(code_size);
				basist::huffman_decoding_table dtab;
				if (!dtab.init(total_syms, code_sizes.data()) || ((dtab.get_tree().size() & 1U) != 0))
				{
					assert(0);
					printf("Failure 6 (single-sym init)\n");
					return false;
				}
				const uint32_t code_mask = (1U << code_size) - 1U;
				for (uint32_t pat = 0; pat < 65536U; pat++)
				{
					uint8_t buf[4] = { static_cast<uint8_t>(pat & 0xFFU), static_cast<uint8_t>((pat >> 8) & 0xFFU), 0, 0 };
					basist::bitwise_decoder dec;
					dec.init(buf, sizeof(buf));
					const uint32_t decoded = dec.decode_huffman(dtab);
					const uint32_t expected = ((pat & code_mask) == 0U) ? sym : 0U;
					if (decoded != expected)
					{
						assert(0);
						printf("Failure 6 (single-sym decode)\n");
						return false;
					}
				}
			}
		}

		basisu::rand r;
		r.seed(rand_seed);

		for (uint32_t iter = 0; iter < num_iters; iter++)
		{
			uint32_t max_sym = r.irand(0, 8193);
			uint32_t num_codes = r.irand(1, 10000);
			uint_vec syms(num_codes);

			const bool all_gaussian = r.iprob(25);

			for (uint32_t i = 0; i < num_codes; i++)
			{
				if ((!all_gaussian) && (r.bit()))
					syms[i] = r.irand(0, max_sym);
				else
				{
					int s = (int)(r.gaussian((float)max_sym / 2, (float)maximum<int>(1, max_sym / 2)) + .5f);
					s = basisu::clamp<int>(s, 0, max_sym);

					syms[i] = s;
				}

			}

			histogram h1(max_sym + 1);
			for (uint32_t i = 0; i < num_codes; i++)
				h1[syms[i]]++;

			huffman_encoding_table etab2;
			if (!etab2.init(h1, 16))
			{
				assert(0);
				printf("Failed 0\n");
				return false;
			}

			bitwise_coder c;
			c.init(1024);

			c.emit_huffman_table(etab2);

			for (uint32_t i = 0; i < num_codes; i++)
				c.put_code(syms[i], etab2);

			c.flush();

			basist::bitwise_decoder d;
			d.init(&c.get_bytes()[0], (uint32_t)c.get_bytes().size());

			basist::huffman_decoding_table dtab;
			bool success = d.read_huffman_table(dtab);
			if (!success)
			{
				assert(0);
				printf("Failed 2\n");
				return false;
			}

			for (uint32_t i = 0; i < num_codes; i++)
			{
				uint32_t s = d.decode_huffman(dtab);
				if (s != syms[i])
				{
					assert(0);
					printf("Failed 4\n");
					return false;
				}
			}

		}
		return true;
	}

	void palette_index_reorderer::init(uint32_t num_indices, const uint32_t *pIndices, uint32_t num_syms, pEntry_dist_func pDist_func, void *pCtx, float dist_func_weight)
	{
		assert((num_syms > 0) && (num_indices > 0));
		assert((dist_func_weight >= 0.0f) && (dist_func_weight <= 1.0f));

		clear();

		m_remap_table.resize(num_syms);
		m_entries_picked.reserve(num_syms);
		m_total_count_to_picked.resize(num_syms);

		if (num_indices <= 1)
			return;

		prepare_hist(num_syms, num_indices, pIndices);
		find_initial(num_syms);

		while (m_entries_to_do.size())
		{
			// Find the best entry to move into the picked list.
			uint32_t best_entry;
			double best_count;
			find_next_entry(best_entry, best_count, pDist_func, pCtx, dist_func_weight);

			// We now have chosen an entry to place in the picked list, now determine which side it goes on.
			const uint32_t entry_to_move = m_entries_to_do[best_entry];
								
			float side = pick_side(num_syms, entry_to_move, pDist_func, pCtx, dist_func_weight);
								
			// Put entry_to_move either on the "left" or "right" side of the picked entries
			if (side <= 0)
				m_entries_picked.push_back(entry_to_move);
			else
				m_entries_picked.insert(m_entries_picked.begin(), entry_to_move);

			// Erase best_entry from the todo list
			m_entries_to_do.erase(m_entries_to_do.begin() + best_entry);

			// We've just moved best_entry to the picked list, so now we need to update m_total_count_to_picked[] to factor the additional count to best_entry
			for (uint32_t i = 0; i < m_entries_to_do.size(); i++)
				m_total_count_to_picked[m_entries_to_do[i]] += get_hist(m_entries_to_do[i], entry_to_move, num_syms);
		}

		for (uint32_t i = 0; i < num_syms; i++)
			m_remap_table[m_entries_picked[i]] = i;
	}

	void palette_index_reorderer::prepare_hist(uint32_t num_syms, uint32_t num_indices, const uint32_t *pIndices)
	{
		m_hist.resize(0);
		m_hist.resize(num_syms * num_syms);

		for (uint32_t i = 0; i < num_indices; i++)
		{
			const uint32_t idx = pIndices[i];
			inc_hist(idx, (i < (num_indices - 1)) ? pIndices[i + 1] : -1, num_syms);
			inc_hist(idx, (i > 0) ? pIndices[i - 1] : -1, num_syms);
		}
	}

	void palette_index_reorderer::find_initial(uint32_t num_syms)
	{
		uint32_t max_count = 0, max_index = 0;
		for (uint32_t i = 0; i < num_syms * num_syms; i++)
			if (m_hist[i] > max_count)
				max_count = m_hist[i], max_index = i;

		uint32_t a = max_index / num_syms, b = max_index % num_syms;

		const size_t ofs = m_entries_picked.size();

		m_entries_picked.push_back(a);
		m_entries_picked.push_back(b);

		for (uint32_t i = 0; i < num_syms; i++)
			if ((i != m_entries_picked[ofs + 1]) && (i != m_entries_picked[ofs]))
				m_entries_to_do.push_back(i);

		for (uint32_t i = 0; i < m_entries_to_do.size(); i++)
			for (uint32_t j = 0; j < m_entries_picked.size(); j++)
				m_total_count_to_picked[m_entries_to_do[i]] += get_hist(m_entries_to_do[i], m_entries_picked[j], num_syms);
	}

	void palette_index_reorderer::find_next_entry(uint32_t &best_entry, double &best_count, pEntry_dist_func pDist_func, void *pCtx, float dist_func_weight)
	{
		best_entry = 0;
		best_count = 0;

		for (uint32_t i = 0; i < m_entries_to_do.size(); i++)
		{
			const uint32_t u = m_entries_to_do[i];
			double total_count = m_total_count_to_picked[u];

			if (pDist_func)
			{
				float w = maximum<float>((*pDist_func)(u, m_entries_picked.front(), pCtx), (*pDist_func)(u, m_entries_picked.back(), pCtx));
				assert((w >= 0.0f) && (w <= 1.0f));
				total_count = (total_count + 1.0f) * lerp(1.0f - dist_func_weight, 1.0f + dist_func_weight, w);
			}

			if (total_count <= best_count)
				continue;

			best_entry = i;
			best_count = total_count;
		}
	}

	float palette_index_reorderer::pick_side(uint32_t num_syms, uint32_t entry_to_move, pEntry_dist_func pDist_func, void *pCtx, float dist_func_weight)
	{
		float which_side = 0;

		int l_count = 0, r_count = 0;
		for (uint32_t j = 0; j < m_entries_picked.size(); j++)
		{
			const int count = get_hist(entry_to_move, m_entries_picked[j], num_syms), r = ((int)m_entries_picked.size() + 1 - 2 * (j + 1));
			which_side += static_cast<float>(r * count);
			if (r >= 0)
				l_count += r * count;
			else
				r_count += -r * count;
		}

		if (pDist_func)
		{
			float w_left = lerp(1.0f - dist_func_weight, 1.0f + dist_func_weight, (*pDist_func)(entry_to_move, m_entries_picked.front(), pCtx));
			float w_right = lerp(1.0f - dist_func_weight, 1.0f + dist_func_weight, (*pDist_func)(entry_to_move, m_entries_picked.back(), pCtx));
			which_side = w_left * l_count - w_right * r_count;
		}
		return which_side;
	}
	
	void image_metrics::calc(const imagef& a, const imagef& b, uint32_t first_chan, uint32_t total_chans, bool avg_comp_error, bool log)
	{
		assert((first_chan < 4U) && (first_chan + total_chans <= 4U));

		const uint32_t width = basisu::minimum(a.get_width(), b.get_width());
		const uint32_t height = basisu::minimum(a.get_height(), b.get_height());

		double max_e = -1e+30f;
		double sum = 0.0f, sum_sqr = 0.0f;

		m_width = width;
		m_height = height;
		
		m_has_neg = false;
		m_any_abnormal = false;
		m_hf_mag_overflow = false;
				
		for (uint32_t y = 0; y < height; y++)
		{
			for (uint32_t x = 0; x < width; x++)
			{
				const vec4F& ca = a(x, y), &cb = b(x, y);
								
				if (total_chans)
				{
					for (uint32_t c = 0; c < total_chans; c++)
					{
						float fa = ca[first_chan + c], fb = cb[first_chan + c];

						if ((fabsf(fa) > basist::MAX_HALF_FLOAT) || (fabsf(fb) > basist::MAX_HALF_FLOAT))
							m_hf_mag_overflow = true;

						if ((fa < 0.0f) || (fb < 0.0f))
							m_has_neg = true;

						if (std::isinf(fa) || std::isinf(fb) || std::isnan(fa) || std::isnan(fb))
							m_any_abnormal = true;
												
						const double delta = fabsf(fa - fb);
						max_e = basisu::maximum<double>(max_e, delta);

						if (log)
						{
							double log2_delta = basisu::det_log2f(basisu::maximum(0.0f, fa) + 1.0f) - basisu::det_log2f(basisu::maximum(0.0f, fb) + 1.0f);

							sum += fabs(log2_delta);
							sum_sqr += log2_delta * log2_delta;
						}
						else
						{
							sum += fabs(delta);
							sum_sqr += delta * delta;
						}
					}
				}
				else
				{
					for (uint32_t c = 0; c < 3; c++)
					{
						float fa = ca[c], fb = cb[c];

						if ((fabsf(fa) > basist::MAX_HALF_FLOAT) || (fabsf(fb) > basist::MAX_HALF_FLOAT))
							m_hf_mag_overflow = true;

						if ((fa < 0.0f) || (fb < 0.0f))
							m_has_neg = true;

						if (std::isinf(fa) || std::isinf(fb) || std::isnan(fa) || std::isnan(fb))
							m_any_abnormal = true;
					}

					double ca_l = get_luminance(ca), cb_l = get_luminance(cb);
					
					double delta = fabs(ca_l - cb_l);
					max_e = basisu::maximum(max_e, delta);
					
					if (log)
					{
						double log2_delta = log2(basisu::maximum<double>(0.0f, ca_l) + 1.0f) - log2(basisu::maximum<double>(0.0f, cb_l) + 1.0f);

						sum += fabs(log2_delta);
						sum_sqr += log2_delta * log2_delta;
					}
					else
					{
						sum += delta;
						sum_sqr += delta * delta;
					}
				}
			}
		}

		m_max = (double)(max_e);

		double total_values = (double)width * (double)height;
		if (avg_comp_error)
			total_values *= (double)clamp<uint32_t>(total_chans, 1, 4);

		m_mean = (float)(sum / total_values);
		m_mean_squared = (float)(sum_sqr / total_values);
		m_rms = (float)sqrt(sum_sqr / total_values);
		
		const double max_val = 1.0f;
		m_psnr = m_rms ? (float)clamp<double>(log10(max_val / m_rms) * 20.0f, 0.0f, 1000.0f) : 1000.0f;
	}

	void image_metrics::calc_half(const imagef& a, const imagef& b, uint32_t first_chan, uint32_t total_chans, bool avg_comp_error)
	{
		assert(total_chans);
		assert((first_chan < 4U) && (first_chan + total_chans <= 4U));

		const uint32_t width = basisu::minimum(a.get_width(), b.get_width());
		const uint32_t height = basisu::minimum(a.get_height(), b.get_height());

		m_width = width;
		m_height = height;

		m_has_neg = false;
		m_hf_mag_overflow = false;
		m_any_abnormal = false;

		uint_vec hist(65536);
		
		for (uint32_t y = 0; y < height; y++)
		{
			for (uint32_t x = 0; x < width; x++)
			{
				const vec4F& ca = a(x, y), &cb = b(x, y);

				for (uint32_t i = 0; i < 4; i++)
				{
					if ((ca[i] < 0.0f) || (cb[i] < 0.0f))
						m_has_neg = true;
					
					if ((fabsf(ca[i]) > basist::MAX_HALF_FLOAT) || (fabsf(cb[i]) > basist::MAX_HALF_FLOAT))
						m_hf_mag_overflow = true;

					if (std::isnan(ca[i]) || std::isnan(cb[i]) || std::isinf(ca[i]) || std::isinf(cb[i]))
						m_any_abnormal = true;
				}

				int cah[4] = { basist::float_to_half(ca[0]), basist::float_to_half(ca[1]), basist::float_to_half(ca[2]), basist::float_to_half(ca[3]) };
				int cbh[4] = { basist::float_to_half(cb[0]), basist::float_to_half(cb[1]), basist::float_to_half(cb[2]), basist::float_to_half(cb[3]) };

				for (uint32_t c = 0; c < total_chans; c++)
					hist[iabs(cah[first_chan + c] - cbh[first_chan + c]) & 65535]++;

			} // x
		} // y

		m_max = 0;
		double sum = 0.0f, sum2 = 0.0f;
		for (uint32_t i = 0; i < 65536; i++)
		{
			if (hist[i])
			{
				m_max = basisu::maximum<double>(m_max, (double)i);
				double v = (double)i * (double)hist[i];
				sum += v;
				sum2 += (double)i * v;
			}
		}

		double total_values = (double)width * (double)height;
		if (avg_comp_error)
			total_values *= (double)clamp<uint32_t>(total_chans, 1, 4);

		const float max_val = 65535.0f;
		m_mean = (float)clamp<double>(sum / total_values, 0.0f, max_val);
		m_mean_squared = (float)clamp<double>(sum2 / total_values, 0.0f, max_val * max_val);
		m_rms = (float)sqrt(m_mean_squared);
		m_psnr = m_rms ? (float)clamp<double>(log10(max_val / m_rms) * 20.0f, 0.0f, 1000.0f) : 1000.0f;
	}

	// Alt. variant, same as calc_half(), for validation.
	void image_metrics::calc_half2(const imagef& a, const imagef& b, uint32_t first_chan, uint32_t total_chans, bool avg_comp_error)
	{
		assert(total_chans);
		assert((first_chan < 4U) && (first_chan + total_chans <= 4U));

		const uint32_t width = basisu::minimum(a.get_width(), b.get_width());
		const uint32_t height = basisu::minimum(a.get_height(), b.get_height());

		m_width = width;
		m_height = height;

		m_has_neg = false;
		m_hf_mag_overflow = false;
		m_any_abnormal = false;
				
		double sum = 0.0f, sum2 = 0.0f;
		m_max = 0;

		for (uint32_t y = 0; y < height; y++)
		{
			for (uint32_t x = 0; x < width; x++)
			{
				const vec4F& ca = a(x, y), & cb = b(x, y);

				for (uint32_t i = 0; i < 4; i++)
				{
					if ((ca[i] < 0.0f) || (cb[i] < 0.0f))
						m_has_neg = true;

					if ((fabsf(ca[i]) > basist::MAX_HALF_FLOAT) || (fabsf(cb[i]) > basist::MAX_HALF_FLOAT))
						m_hf_mag_overflow = true;

					if (std::isnan(ca[i]) || std::isnan(cb[i]) || std::isinf(ca[i]) || std::isinf(cb[i]))
						m_any_abnormal = true;
				}

				int cah[4] = { basist::float_to_half(ca[0]), basist::float_to_half(ca[1]), basist::float_to_half(ca[2]), basist::float_to_half(ca[3]) };
				int cbh[4] = { basist::float_to_half(cb[0]), basist::float_to_half(cb[1]), basist::float_to_half(cb[2]), basist::float_to_half(cb[3]) };

				for (uint32_t c = 0; c < total_chans; c++)
				{
					int diff = iabs(cah[first_chan + c] - cbh[first_chan + c]);
					if (diff)
						m_max = std::max<double>(m_max, (double)diff);

					sum += diff;
					sum2 += squarei(cah[first_chan + c] - cbh[first_chan + c]);
				}

			} // x
		} // y
						
		double total_values = (double)width * (double)height;
		if (avg_comp_error)
			total_values *= (double)clamp<uint32_t>(total_chans, 1, 4);

		const float max_val = 65535.0f;
		m_mean = (float)clamp<double>(sum / total_values, 0.0f, max_val);
		m_mean_squared = (float)clamp<double>(sum2 / total_values, 0.0f, max_val * max_val);
		m_rms = (float)sqrt(m_mean_squared);
		m_psnr = m_rms ? (float)clamp<double>(log10(max_val / m_rms) * 20.0f, 0.0f, 1000.0f) : 1000.0f;
	}

	void image_metrics::calc(const image &a, const image &b, uint32_t first_chan, uint32_t total_chans, bool avg_comp_error, bool use_601_luma)
	{
		assert((first_chan < 4U) && (first_chan + total_chans <= 4U));

		const uint32_t width = basisu::minimum(a.get_width(), b.get_width());
		const uint32_t height = basisu::minimum(a.get_height(), b.get_height());

		m_width = width;
		m_height = height;

		double hist[256];
		clear_obj(hist);

		m_has_neg = false;
		m_any_abnormal = false;
		m_hf_mag_overflow = false;
		m_sum_a = 0;
		m_sum_b = 0;

		for (uint32_t y = 0; y < height; y++)
		{
			for (uint32_t x = 0; x < width; x++)
			{
				const color_rgba &ca = a(x, y), &cb = b(x, y);

				if (total_chans)
				{
					for (uint32_t c = 0; c < total_chans; c++)
					{
						hist[iabs(ca[first_chan + c] - cb[first_chan + c])]++;
						m_sum_a += ca[first_chan + c];
						m_sum_b += cb[first_chan + c];
					}
				}
				else
				{
					if (use_601_luma)
						hist[iabs(ca.get_601_luma() - cb.get_601_luma())]++;
					else
						hist[iabs(ca.get_709_luma() - cb.get_709_luma())]++;

					for (uint32_t c = 0; c < 3; c++)
					{
						m_sum_a += ca[c];
						m_sum_b += cb[c];
					}
				}
			}
		}

		m_max = 0;
		double sum = 0.0f, sum2 = 0.0f;
		for (uint32_t i = 0; i < 256; i++)
		{
			if (hist[i])
			{
				m_max = basisu::maximum<double>(m_max, (double)i);
				double v = i * hist[i];
				sum += v;
				sum2 += i * v;
			}
		}

		double total_values = (double)width * (double)height;
		if (avg_comp_error)
			total_values *= (double)clamp<uint32_t>(total_chans, 1, 4);

		m_mean = (float)clamp<double>(sum / total_values, 0.0f, 255.0);
		m_mean_squared = (float)clamp<double>(sum2 / total_values, 0.0f, 255.0f * 255.0f);
		m_rms = (float)sqrt(m_mean_squared);
		m_psnr = m_rms ? (float)clamp<double>(log10(255.0 / m_rms) * 20.0f, 0.0f, 100.0f) : 100.0f;
	}

	void print_image_metrics(const image& a, const image& b)
	{
		image_metrics im;
		im.calc(a, b, 0, 3);
		im.print("RGB    ");

		im.calc(a, b, 0, 4);
		im.print("RGBA   ");

		im.calc(a, b, 0, 1);
		im.print("R      ");

		im.calc(a, b, 1, 1);
		im.print("G      ");

		im.calc(a, b, 2, 1);
		im.print("B      ");

		im.calc(a, b, 3, 1);
		im.print("A      ");

		im.calc(a, b, 0, 0);
		im.print("Y 709  ");

		im.calc(a, b, 0, 0, true, true);
		im.print("Y 601  ");
	}

	// PSNR-HVS and PSNR-HVS-M references:
	// https://www.researchgate.net/profile/Vladimir_Lukin2/publication/251229783_A_NEW_FULL-REFERENCE_QUALITY_METRICS_BASED_ON_HVS/links/0046351f669a9c1869000000.pdf
    // https://www.ponomarenko.info/psnrhvsm.htm
    // https://github.com/lyckantropen/psnr_hvsm
	// Note: to Match the Python implementation, convert to 8-bit REC 601 like this and compute only on Y.
	// static inline uint8_t get_601_y(int r, int g, int b) { return (uint8_t)std::round(16.0f + 65.481f * (float)r / 255.0f + 128.553f * (float)g / 255.0f + 24.966f * (float)b / 255.0f); }
	// For testing (image must be divisible by 8 pixels on each dimension, can't be grayscale): python3.12 -m psnr_hvsm image_a.png image_b.png
	// Our 8-bit 601 Y metrics should very closely (within ~.001 dB) match the Python implementation (as of 4/1/2026) on RGB images divisible by 8 pixels on each dimension, otherwise there's something wrong.
		
	static const float g_csf[64] = 
	{
		1.608443f, 2.339554f, 2.573509f, 1.608443f, 1.072295f, 0.643377f, 0.504610f, 0.421887f,
		2.144591f, 2.144591f, 1.838221f, 1.354478f, 0.989811f, 0.443708f, 0.428918f, 0.467911f,
		1.838221f, 1.979622f, 1.608443f, 1.072295f, 0.643377f, 0.451493f, 0.372972f, 0.459555f,
		1.838221f, 1.513829f, 1.169777f, 0.887417f, 0.504610f, 0.295806f, 0.321689f, 0.415082f,
		1.429727f, 1.169777f, 0.695543f, 0.459555f, 0.378457f, 0.236102f, 0.249855f, 0.334222f,
		1.072295f, 0.735288f, 0.467911f, 0.402111f, 0.317717f, 0.247453f, 0.227744f, 0.279729f,
		0.525206f, 0.402111f, 0.329937f, 0.295806f, 0.249855f, 0.212687f, 0.214459f, 0.254803f,
		0.357432f, 0.279729f, 0.270896f, 0.262603f, 0.229778f, 0.257351f, 0.249855f, 0.259950f
	};

	static const float g_mask[64] =
	{
		0.390625f, 0.826446f, 1.000000f, 0.390625f, 0.173611f, 0.062500f, 0.038447f, 0.026874f,
		0.694444f, 0.694444f, 0.510204f, 0.277008f, 0.147929f, 0.029727f, 0.027778f, 0.033058f,
		0.510204f, 0.591716f, 0.390625f, 0.173611f, 0.062500f, 0.030779f, 0.021004f, 0.031888f,
		0.510204f, 0.346021f, 0.206612f, 0.118906f, 0.038447f, 0.013212f, 0.015625f, 0.026015f,
		0.308642f, 0.206612f, 0.073046f, 0.031888f, 0.021626f, 0.008417f, 0.009426f, 0.016866f,
		0.173611f, 0.081633f, 0.033058f, 0.024414f, 0.015242f, 0.009246f, 0.007831f, 0.011815f,
		0.041649f, 0.024414f, 0.016437f, 0.013212f, 0.009426f, 0.006830f, 0.006944f, 0.009803f,
		0.019290f, 0.011815f, 0.011080f, 0.010412f, 0.007972f, 0.010000f, 0.009426f, 0.010203f
	};

	static float vari_ddof1_times_n(const float* s, uint32_t n)
	{
		assert(n);

		if (n <= 1)
			return 0.0f;

		float mean = 0.0f;
		for (uint32_t i = 0; i < n; ++i)
			mean += s[i];
		mean /= static_cast<float>(n);

		float sum_sq = 0.0f;
		for (uint32_t i = 0; i < n; ++i)
		{
			const float d = s[i] - mean;
			sum_sq += d * d;
		}

		// sample variance * N = sum_sq/(N-1) * N (to match the Python implementation)
		return sum_sq * (static_cast<float>(n) / static_cast<float>(n - 1));
	}

	static float vari_8x8_ddof1_times_n(const float block[64])
	{
		return vari_ddof1_times_n(block, 64);
	}

	static float vari_4x4_ddof1_times_n(const float block[64], uint32_t x0, uint32_t y0)
	{
		float tmp[16];
		uint32_t k = 0;
		for (uint32_t y = 0; y < 4; ++y)
			for (uint32_t x = 0; x < 4; ++x)
				tmp[k++] = block[(y0 + y) * 8 + (x0 + x)];
		return vari_ddof1_times_n(tmp, 16);
	}

	static float compute_mask_strength(const float block[64], const float dct[64])
	{
		float mask = 0.0f;
		for (uint32_t i = 1; i < 64; ++i)
			mask += (dct[i] * dct[i]) * g_mask[i];

		float pop = vari_8x8_ddof1_times_n(block);
		if (pop != 0.0f)
		{
			const float qsum = vari_4x4_ddof1_times_n(block, 0, 0) + vari_4x4_ddof1_times_n(block, 4, 0) + vari_4x4_ddof1_times_n(block, 0, 4) + vari_4x4_ddof1_times_n(block, 4, 4);
			pop = qsum / pop;
		}

		return std::sqrt(mask * pop / 16.0f / 64.0f);
	}
		
	bool psnr_hvs_compute_chan(const image& a, const image& b, int chan, psnr_hvs_chan_metrics&res)
	{
		clear_obj(res);
				
		// we allow the inputs to differ due to block size padding (which we assume has been done with clamping beyond the valid edges)
		const uint32_t width = minimum(a.get_width(), b.get_width());
		const uint32_t height = minimum(a.get_height(), b.get_height());
		
		if (!width || !height)
		{
			assert(0);
			return false;
		}

		const uint32_t num_blocks_x = (width + 7) / 8;
		const uint32_t num_blocks_y = (height + 7) / 8;
				
		basist::astc_ldr_t::dct2f dct2d;
		
		bool status = dct2d.init(8, 8);
		assert(status);
			
		if (!status)
			return false;

		basist::astc_ldr_t::fvec dct_work;

		double sum_hvs = 0.0f, sum_hvsm = 0.0f;

		// Note: Python/Matlab variants only process full blocks, we process ALL blocks with clamping as needed.
		for (uint32_t by = 0; by < num_blocks_y; by++)
		{
			for (uint32_t bx = 0; bx < num_blocks_x; bx++)
			{
				color_rgba a_block_rgba[64];
				a.extract_block_clamped(a_block_rgba, bx * 8, by * 8, 8, 8);
																
				color_rgba b_block_rgba[64];
				b.extract_block_clamped(b_block_rgba, bx * 8, by * 8, 8, 8);

				float a_block[64], b_block[64];
				if (chan < 0)
				{
					if ((psnr_hvs_channel_use)chan == psnr_hvs_channel_use::cUse601Y8Bit)
					{
						// convert to BT.601 Y 8-bit to match the Python implementation for testing/verification
						for (uint32_t i = 0; i < 64; i++)
						{
							a_block[i] = (float)get_psnr_hvs_601_y(a_block_rgba[i]) * (1.0f / 255.0f);
							b_block[i] = (float)get_psnr_hvs_601_y(b_block_rgba[i]) * (1.0f / 255.0f);
						}
					}
					else
					{
						assert((psnr_hvs_channel_use)chan == psnr_hvs_channel_use::cUse601YFloat);

						// convert to BT.601 Y float for more precision (but doesn't match the Python implementation, resulting in significantly different output)
						for (uint32_t i = 0; i < 64; i++)
						{
							a_block[i] = get_psnr_hvs_601_yf(a_block_rgba[i]);
							b_block[i] = get_psnr_hvs_601_yf(b_block_rgba[i]);
						}
					}
				}
				else
				{
					for (uint32_t i = 0; i < 64; i++)
					{
						a_block[i] = (float)(a_block_rgba[i])[chan] * (1.0f / 255.0f);
						b_block[i] = (float)(b_block_rgba[i])[chan] * (1.0f / 255.0f);
					}
				}

				float a_dct[64], b_dct[64];
				dct2d.forward(a_block, a_dct, dct_work);
				dct2d.forward(b_block, b_dct, dct_work);

				float mask_a = compute_mask_strength(a_block, a_dct);
				float mask_b = compute_mask_strength(b_block, b_dct);
				if (mask_b > mask_a)
					mask_a = mask_b;
								
				for (uint32_t i = 0; i < 64; i++)
				{
					float u = std::fabs(a_dct[i] - b_dct[i]);

					// PSNR-HVS
					{
						const float weighted = u * g_csf[i];
						sum_hvs += static_cast<double>(weighted * weighted);
					}

					// PSNR-HVS-M
					if (i != 0)
					{
						const float threshold = mask_a / g_mask[i];
						if (u < threshold)
							u = 0.0f;
						else
							u = u - threshold;
					}

					{
						const float weighted = u * g_csf[i];
						sum_hvsm += static_cast<double>(weighted * weighted);
					}

				} // j

			} // bx
		} // by

		const uint32_t total_blocks = num_blocks_x * num_blocks_y;
		const uint32_t total_samples = total_blocks * 64;

		res.m_mseh_hvs = sum_hvs / double(total_samples);
		res.m_mseh_hvsm = sum_hvsm / double(total_samples);

		res.m_psnr_hvs = psnr_hvs_calc_psnr(res.m_mseh_hvs, 1.0f);
		res.m_psnr_hvsm = psnr_hvs_calc_psnr(res.m_mseh_hvsm, 1.0f);
				
		return true;
	}
				
	bool psnr_hvs_compute_metrics(const image& a, const image& b, psnr_hvs_metrics& metrics)
	{
		metrics.clear();

		// This should closely match the psnr_hvsm project's output, but see Issue #9: https://github.com/lyckantropen/psnr_hvsm/issues/9
		bool status = psnr_hvs_compute_chan(a, b, (int)psnr_hvs_channel_use::cUse601Y8Bit, metrics.m_y_601_8bit);
		if (!status)
			return false;
		
		// Now compute as 601 float - noticeably more precise, but doesn't match psnr_hvsm (python)
		status = psnr_hvs_compute_chan(a, b, (int)psnr_hvs_channel_use::cUse601YFloat, metrics.m_y_601_float);
		if (!status)
			return false;
								
		double sum_hvs_rgb = 0, sum_hvsm_rgb = 0;
		double sum_hvs_rgba = 0, sum_hvsm_rgba = 0;
		for (uint32_t c = 0; c < 4; c++)
		{
			auto& chan_metrics = metrics.m_chan[c];

			bool status2 = psnr_hvs_compute_chan(a, b, c, chan_metrics);
			if (!status2)
				return false;
									
			if (c < 3)
			{
				sum_hvs_rgb += chan_metrics.m_mseh_hvs;
				sum_hvsm_rgb += chan_metrics.m_mseh_hvsm;
			}
			sum_hvs_rgba += chan_metrics.m_mseh_hvs;
			sum_hvsm_rgba += chan_metrics.m_mseh_hvsm;
		}

		sum_hvs_rgb /= 3.0f;
		sum_hvsm_rgb /= 3.0f;

		sum_hvs_rgba /= 4.0f;
		sum_hvsm_rgba /= 4.0f;

		metrics.m_rgb.m_mseh_hvs = sum_hvs_rgb;
		metrics.m_rgb.m_mseh_hvsm = sum_hvsm_rgb;
		metrics.m_rgb.m_psnr_hvs = psnr_hvs_calc_psnr(sum_hvs_rgb, 1.0f);
		metrics.m_rgb.m_psnr_hvsm = psnr_hvs_calc_psnr(sum_hvsm_rgb, 1.0f);

		metrics.m_rgba.m_mseh_hvs = sum_hvs_rgba;
		metrics.m_rgba.m_mseh_hvsm = sum_hvsm_rgba;
		metrics.m_rgba.m_psnr_hvs = psnr_hvs_calc_psnr(sum_hvs_rgba, 1.0f);
		metrics.m_rgba.m_psnr_hvsm = psnr_hvs_calc_psnr(sum_hvsm_rgba, 1.0f);

		metrics.m_valid = true;
				
		return true;
	}

	void psnr_hvs_print_metrics(const psnr_hvs_metrics& metrics)
	{
		if (!metrics.m_valid)
		{
			fmt_printf("  PSNR-HVS metrics are not valid.\n");
			return;
		}

		fmt_printf("  Float Y 601 PSNR-HVS: {1.3} dB, PSNR-HVS-M: {1.3} dB\n", metrics.m_y_601_float.m_psnr_hvs, metrics.m_y_601_float.m_psnr_hvsm);
		fmt_printf("  8-Bit Y 601 PSNR-HVS: {1.3} dB, PSNR-HVS-M: {1.3} dB\n", metrics.m_y_601_8bit.m_psnr_hvs, metrics.m_y_601_8bit.m_psnr_hvsm);
		
		fmt_printf("    RGB  Avg. PSNR-HVS: {1.3} dB, PSNR-HVS-M: {1.3} dB\n", metrics.m_rgb.m_psnr_hvs, metrics.m_rgb.m_psnr_hvsm);
		fmt_printf("    RGBA Avg. PSNR-HVS: {1.3} dB, PSNR-HVS-M: {1.3} dB\n", metrics.m_rgba.m_psnr_hvs, metrics.m_rgba.m_psnr_hvsm);

		for (uint32_t c = 0; c < 4; c++)
		{
			fmt_printf("            {c} PSNR-HVS: {1.3} dB, PSNR-HVS-M: {1.3} dB\n", "RGBA"[c], metrics.m_chan[c].m_psnr_hvs, metrics.m_chan[c].m_psnr_hvsm);
		}
	}

	void print_psnr_hvs_image_metrics(const image& a, const image& b)
	{
		psnr_hvs_metrics metrics;
		if (!psnr_hvs_compute_metrics(a, b, metrics))
		{
			fmt_error_printf("print_psnr_hvs_image_metrics: psnr_hvs_compute_metrics() failed!\n");
			return;
		}

		psnr_hvs_print_metrics(metrics);
	}

	void fill_buffer_with_random_bytes(void *pBuf, size_t size, uint32_t seed)
	{
		rand r(seed);

		uint8_t *pDst = static_cast<uint8_t *>(pBuf);

		while (size >= sizeof(uint32_t))
		{
			const uint32_t v = r.urand32(); // materialized for byte-wise memcpy store below
			memcpy(pDst, &v, sizeof(uint32_t)); // memcpy avoids misaligned uint32_t* store UB under -fsanitize=alignment when pBuf is not 4-byte aligned
			pDst += sizeof(uint32_t);
			size -= sizeof(uint32_t);
		}

		while (size)
		{
			*pDst++ = r.byte();
			size--;
		}
	}

	// WARNING (determinism): Do NOT call from codec/encoder output paths. Uses STL <random>
	// distributions (std::uniform_real_distribution, std::bernoulli_distribution, std::generate_canonical,
	// and std::random_device when seed == 0), which produce different outputs across libstdc++, libc++,
	// and MSVC STL. Use basisu::rand for deterministic sampling.
	std::vector<float> bounded_samples(
		size_t num_samples,
		float half_span,
		float sigma,
		uint32_t seed,
		float min_tail_prob,
		float tail_amp_cap,
		bool fix_tail_count,
		bool recenter)
	{
		assert(num_samples > 0);
		assert(half_span > 0.0f);

		if (sigma < 0.0f)
			sigma = 0.0f;
		if (sigma > half_span)
			sigma = half_span;
		tail_amp_cap = clamp(tail_amp_cap, 0.0f, 1.0f);

		std::mt19937 rng(seed ? seed : std::random_device{}());
		std::uniform_real_distribution<float> uniform_dist(-half_span, half_span);
		std::bernoulli_distribution coin(0.5);
		auto unit_rand = [&]() { return std::generate_canonical<float, 24>(rng); };

		const float H = half_span;
		const float H2 = H * H;
		const float V = sigma * sigma;           // target variance
		const float varU = H2 / 3.0f;            // variance of Uniform[-H, H]
		const float Amax = tail_amp_cap;

		float p = 0.0f;     // tail probability
		float A = 0.0f;     // tail amplitude fraction actually used (<= Amax)
		float k2 = 0.0f;    // bulk scale^2 for the k*Uniform component

		if (V <= varU + 1e-12f)
		{
			// Small target sigma: a scaled uniform already covers the variance, unless occasional tails are requested.
			if (min_tail_prob <= 0.0f)
			{
				p = 0.0f;
				k2 = (varU > 0.0f) ? (V / varU) : 0.0f; // support +/-kH
			}
			else
			{
				// Enforce a small tail probability, shrinking the amplitude so p*A^2*H^2 <= V.
				p = clamp(min_tail_prob, 0.0f, 1.0f);

				// Max feasible amplitude for this p under the variance budget: A_needed <= sqrt(V/(p*H^2)).
				float A_needed = (p > 0.0f) ? std::sqrt(maximum(0.0f, V) / (p * H2)) : 0.0f;
				A = clamp(A_needed, 0.0f, Amax);
				const float varT = (A * A) * H2;

				// Remaining variance goes to the scaled uniform.
				const float denom = (1.0f - p) * varU;
				k2 = (denom > 0.0f) ? ((V - p * varT) / denom) : 0.0f;
				k2 = clamp(k2, 0.0f, 1.0f);
			}
		}
		else
		{
			// Large target sigma: need enough tail mass to exceed the uniform's variance.
			// Use the maximum tail amplitude, then solve for the required tail probability.
			A = Amax;
			const float varT = (A * A) * H2;
			const float denom = (varT - varU);
			float p_needed = (denom > 0.0f) ? ((V - varU) / denom) : 1.0f;
			p_needed = clamp(p_needed, 0.0f, 1.0f);

			// Take at least p_needed, but also honor any requested baseline tail probability.
			p = maximum(p_needed, clamp(min_tail_prob, 0.0f, 1.0f));
			if (p >= 1.0f - 1e-12f)
			{
				p = 1.0f;
				k2 = 0.0f;
			}
			else
			{
				const float denom2 = (1.0f - p) * varU;
				k2 = (denom2 > 0.0f) ? ((V - p * varT) / denom2) : 0.0f;
				k2 = clamp(k2, 0.0f, 1.0f);
			}
		}

		const float k = std::sqrt(k2);
		const float edge = A * H;

		std::vector<float> out;
		out.reserve(num_samples);

		if (p == 0.0f)
		{
			// Scaled uniform only (support +/-kH).
			for (size_t i = 0; i < num_samples; ++i)
				out.push_back(k * uniform_dist(rng));
		}
		else if (fix_tail_count)
		{
			size_t num_tail = static_cast<size_t>(std::round(p * num_samples));
			if (num_tail > num_samples)
				num_tail = num_samples;
			if (num_tail & 1)
			{
				// Keep the tail count even so the +edge / -edge halves stay symmetric.
				if (num_tail < num_samples)
					++num_tail;
				else
					--num_tail;
			}

			for (size_t i = 0; i < num_tail / 2; ++i)
				out.push_back(+edge);
			for (size_t i = 0; i < num_tail / 2; ++i)
				out.push_back(-edge);
			for (size_t i = out.size(); i < num_samples; ++i)
				out.push_back(k * uniform_dist(rng));
		}
		else
		{
			for (size_t i = 0; i < num_samples; ++i)
			{
				if (unit_rand() < p)
					out.push_back(coin(rng) ? +edge : -edge);
				else
					out.push_back(k * uniform_dist(rng));
			}
		}

		if (recenter)
		{
			float sum = 0.0f;
			for (float v : out)
				sum += v;

			const float mu = sum / static_cast<float>(num_samples);
			if (std::abs(mu) > 0.0f)
			{
				for (float& v : out)
				{
					v -= mu;
					if (v > H)
						v = H;
					else if (v < -H)
						v = -H;
				}
			}
		}

		return out;
	}

	static inline void hdr_convert(const color_rgba& rgbe, vec4F& c)
	{
		if (rgbe[3] != 0)
		{
			float scale = ldexpf(1.0f, rgbe[3] - 128 - 8);
			c.set((float)rgbe[0] * scale, (float)rgbe[1] * scale, (float)rgbe[2] * scale, 1.0f);
		}
		else
		{
			c.set(0.0f, 0.0f, 0.0f, 1.0f);
		}
	}

	bool string_begins_with(const std::string& str, const char* pPhrase)
	{
		const size_t str_len = str.size();

		const size_t phrase_len = strlen(pPhrase);
		assert(phrase_len);

		if (str_len >= phrase_len)
		{
			if (ascii_strncasecmp(pPhrase, str.c_str(), phrase_len) == 0)
				return true;
		}

		return false;
	}

	std::string format_float_c_locale(double v, bool g_format, int precision)
	{
		std::string s;
		if (precision < 0)
			s = g_format ? string_format("%g", v) : string_format("%f", v);
		else
			s = g_format ? string_format("%.*g", precision, v) : string_format("%.*f", precision, v);

		normalize_float_decimal_point_c_locale(s);
		return s;
	}

	std::string format_float_c_locale(double v, bool g_format)
	{
		return format_float_c_locale(v, g_format, -1);
	}

	// Strict RFC 3629 / Unicode "well-formed UTF-8" (Table 3-7) check. Safe on any bytes: never reads past len, no asserts.
	// 0x00 is accepted as U+0000 (a valid 1-byte code point): callers that pass the bytes on as a C string must check for embedded NULs themselves.
	// nullptr with len 0 is the empty string (valid), nullptr with len > 0 is invalid.
	bool is_valid_utf8(const char* pStr, size_t len)
	{
		if (!len)
			return true;
		if (!pStr)
			return false;

		const uint8_t* p = reinterpret_cast<const uint8_t*>(pStr);
		size_t i = 0;
		while (i < len)
		{
			const uint32_t c = p[i];
			if (c < 0x80)
			{
				i++;
				continue;
			}

			// n = continuation bytes; [lo, hi] = the allowed range of the first continuation byte (the others are always 80-BF).
			size_t n;
			uint32_t lo = 0x80, hi = 0xBF;
			if (c < 0xC2)
				return false;		// 80-BF: stray continuation byte, C0-C1: overlong 2-byte lead
			else if (c < 0xE0)
				n = 1;
			else if (c < 0xF0)
			{
				n = 2;
				if (c == 0xE0)
					lo = 0xA0;		// E0 80-9F: overlong
				else if (c == 0xED)
					hi = 0x9F;		// ED A0-BF: UTF-16 surrogates U+D800-DFFF
			}
			else if (c < 0xF5)
			{
				n = 3;
				if (c == 0xF0)
					lo = 0x90;		// F0 80-8F: overlong
				else if (c == 0xF4)
					hi = 0x8F;		// F4 90-BF: above U+10FFFF
			}
			else
				return false;		// F5-FF: above U+10FFFF or never valid

			// i < len, so len - i - 1 can't underflow.
			if ((len - i - 1) < n)
				return false;		// truncated at the end of the buffer

			const uint32_t c1 = p[i + 1];
			if ((c1 < lo) || (c1 > hi))
				return false;

			for (size_t k = 2; k <= n; k++)
				if ((p[i + k] & 0xC0) != 0x80)
					return false;

			i += n + 1;
		}

		return true;
	}

#ifdef _WIN32
	// UTF-8 name -> UTF-16 for the W APIs (the tools assume the UTF-8 manifest on Windows). False for an empty name, an embedded NUL or invalid
	// UTF-8 (MB_ERR_INVALID_CHARS): fail open.
	static bool utf8_to_wide_path(const std::string& s, std::wstring& w)
	{
		w.clear();
		if ((s.empty()) || (s.size() > (size_t)INT32_MAX) || (s.find('\0') != std::string::npos))
			return false;
		const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
		if (n <= 0)
			return false;
		w.resize((size_t)n);
		return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), &w[0], n) == n;
	}

	// GetFullPathNameW() (absolute, '/' -> '\', "." and ".." resolved lexically). False on failure.
	static bool get_full_path_wide(const std::string& filename, std::wstring& full)
	{
		std::wstring w;
		if (!utf8_to_wide_path(filename, w))
			return false;
		const DWORD n = GetFullPathNameW(w.c_str(), 0, nullptr, nullptr);
		if (!n)
			return false;
		full.assign((size_t)n, L'\0');
		const DWORD m = GetFullPathNameW(w.c_str(), n, &full[0], nullptr);
		if ((!m) || (m >= n))
			return false;
		full.resize(m);
		return true;
	}

	// UTF-16 -> UTF-8; empty on failure.
	static std::string wide_to_narrow(const std::wstring& w)
	{
		if (w.empty())
			return std::string();
		const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
		if (n <= 0)
			return std::string();
		std::string s((size_t)n, ' ');
		if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr) != n)
			return std::string();
		return s;
	}
#endif

	bool get_file_id(const std::string& filename, file_id& id)
	{
		id.m_dev = 0;
		id.m_index = 0;
		id.m_index_hi = 0;

#ifdef _WIN32
		std::wstring w;
		if (!utf8_to_wide_path(filename, w))
			return false;

		// No access rights requested (metadata only), every share mode, directories too.
#if defined(WINAPI_FAMILY) && (WINAPI_FAMILY != WINAPI_FAMILY_DESKTOP_APP)
		CREATEFILE2_EXTENDED_PARAMETERS ext = {};
		ext.dwSize = sizeof(ext);
		ext.dwFileFlags = FILE_FLAG_BACKUP_SEMANTICS;
		HANDLE h = CreateFile2(w.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, OPEN_EXISTING, &ext);
#else
		HANDLE h = CreateFileW(w.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
#endif
		if (h == INVALID_HANDLE_VALUE)
			return false;

		bool ok = false;
#if defined(_WIN32_WINNT) && (_WIN32_WINNT >= 0x0602)
		FILE_ID_INFO fid;
		if (GetFileInformationByHandleEx(h, FileIdInfo, &fid, sizeof(fid)))
		{
			static_assert(sizeof(fid.FileId.Identifier) == 16, "FILE_ID_128");
			id.m_dev = fid.VolumeSerialNumber;
			memcpy(&id.m_index, &fid.FileId.Identifier[0], 8);
			memcpy(&id.m_index_hi, &fid.FileId.Identifier[8], 8);
			ok = !id.is_zero();		// an all-zero 128-bit ID: try the 64-bit index below
		}
#endif
		if (!ok)
		{
			BY_HANDLE_FILE_INFORMATION info;
			if (GetFileInformationByHandle(h, &info))
			{
				id.m_dev = info.dwVolumeSerialNumber;
				id.m_index = ((uint64_t)info.nFileIndexHigh << 32) | info.nFileIndexLow;
				id.m_index_hi = 0;
				ok = true;
			}
		}

		CloseHandle(h);
#else
		if ((filename.empty()) || (filename.find('\0') != std::string::npos))
			return false;

		struct stat st;
		if (stat(filename.c_str(), &st) != 0)
			return false;

		id.m_dev = (uint64_t)st.st_dev;
		id.m_index = (uint64_t)st.st_ino;
		const bool ok = true;
#endif
		// Some file systems and runtimes (FUSE, network redirectors, some WASI hosts) report 0 for every file: that's no ID, not one shared ID.
		return ok && (!id.is_zero());
	}

#ifndef _WIN32
	// Lexical normalization of an absolute '/' path: no empty or "." components, ".." removes the previous one (none above the root).
	static std::string normalize_path_lexically(const std::string& path)
	{
		basisu::vector<std::string> parts;
		size_t i = 0;
		while (i <= path.size())
		{
			size_t j = path.find('/', i);
			if (j == std::string::npos)
				j = path.size();
			const std::string part(path, i, j - i);
			if (part == "..")
			{
				if (parts.size())
					parts.pop_back();
			}
			else if ((part.size()) && (part != "."))
				parts.push_back(part);
			i = j + 1;
		}
		std::string res;
		for (uint32_t k = 0; k < parts.size(); k++)
			res += "/" + parts[k];
		return res.size() ? res : std::string("/");
	}
#endif

	std::string get_full_path(const std::string& filename)
	{
#ifdef _WIN32
		std::wstring full;
		return get_full_path_wide(filename, full) ? wide_to_narrow(full) : std::string();
#elif defined(__wasi__)
		(void)filename;
		return std::string();
#else
		if ((filename.empty()) || (filename.find('\0') != std::string::npos))
			return std::string();
		char r[PATH_MAX + 1];
		return realpath(filename.c_str(), r) ? std::string(r) : std::string();
#endif
	}

	std::string get_path_key(const std::string& filename)
	{
#ifdef _WIN32
		std::wstring full;
		if (!get_full_path_wide(filename, full))
			return std::string();

		// Case folded like the file system compares names (NTFS upcases).
		const int len = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, full.c_str(), (int)full.size(), nullptr, 0, nullptr, nullptr, 0);
		if (len <= 0)
			return std::string();
		std::wstring folded((size_t)len, L'\0');
		if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, full.c_str(), (int)full.size(), &folded[0], len, nullptr, nullptr, 0) != len)
			return std::string();
		return wide_to_narrow(folded);
#else
		if ((filename.empty()) || (filename.find('\0') != std::string::npos))
			return std::string();

#ifndef __wasi__
		char r[PATH_MAX + 1];
		if (realpath(filename.c_str(), r))
			return std::string(r);

		// Not there (yet): the real path of its directory + the name.
		std::string dir, name;
		const size_t slash = filename.find_last_of('/');
		if (slash == std::string::npos)
		{
			dir = ".";
			name = filename;
		}
		else
		{
			dir = slash ? filename.substr(0, slash) : std::string("/");
			name = filename.substr(slash + 1);
		}
		if ((name.size()) && (name != ".") && (name != "..") && (realpath(dir.c_str(), r)))
		{
			const std::string d(r);
			return ((d.size()) && (d.back() == '/')) ? (d + name) : (d + "/" + name);
		}
#endif

		// Lexical: getcwd() + the name (symlinks in it aren't resolved).
		if (filename[0] == '/')
			return normalize_path_lexically(filename);
		char cwd[4096];
		if (!getcwd(cwd, sizeof(cwd)))
			return std::string();
		return normalize_path_lexically(std::string(cwd) + "/" + filename);
#endif
	}

	bool is_same_file(const std::string& a, const std::string& b)
	{
		file_id id_a, id_b;
		const bool have_a = get_file_id(a, id_a), have_b = get_file_id(b, id_b);
		if ((have_a) && (have_b))
			return id_a == id_b;
		if ((have_a) || (have_b))
			return false;		// one exists, the other doesn't
		const std::string key_a(get_path_key(a));
		return (key_a.size()) && (key_a == get_path_key(b));
	}

	size_t file_registry::string_hasher::operator()(const std::string& s) const
	{
		uint64_t h = 0xCBF29CE484222325ull;
		for (size_t i = 0; i < s.size(); i++)
			h = (h ^ (uint8_t)s[i]) * 0x100000001B3ull;
		return (size_t)h;
	}

	void file_registry::add_entry(const std::string& key, const file_id* pId, int owner)
	{
		if ((pId) && (pId->is_zero()))
			pId = nullptr;		// an all-zero ID is no ID
		if (pId)
		{
			// The file exists now: its ID decides from here on. A key-only entry for it is switched to the ID with its first owner.
			int id_owner = owner;
			if (key.size())
			{
				const auto it = m_keys_no_id.find(key);
				if (it != m_keys_no_id.end())
				{
					id_owner = it->second;
					m_keys_no_id.erase(key);
				}
			}
			m_ids.insert(*pId, id_owner);		// keeps an existing owner
		}
		else if (key.size())
			m_keys_no_id.insert(key, owner);
	}

	int file_registry::find_entry(const std::string& key, const file_id* pId) const
	{
		if ((pId) && (!pId->is_zero()))
		{
			const auto it = m_ids.find(*pId);
			if (it != m_ids.end())
				return it->second;
		}
		if (key.size())
		{
			const auto it = m_keys_no_id.find(key);
			if (it != m_keys_no_id.end())
				return it->second;
		}
		return -1;
	}

	void file_registry::add(const std::string& filename, int owner)
	{
		file_id id;
		const bool have_id = get_file_id(filename, id);
		add_entry(get_path_key(filename), have_id ? &id : nullptr, owner);
	}

	void file_registry::add(const basisu::vector<std::string>& filenames)
	{
		for (uint32_t i = 0; i < filenames.size(); i++)
			add(filenames[i], (int)i);
	}

	int file_registry::find(const std::string& filename) const
	{
		file_id id;
		const bool have_id = get_file_id(filename, id);
		if (have_id)
		{
			const int owner = find_entry(std::string(), &id);
			if (owner >= 0)
				return owner;
		}
		// The path key only matters for entries that had no ID (e.g. a file registered before it existed).
		return find_entry(get_path_key(filename), nullptr);
	}

	bool check_output_not_input(const std::string& out_filename, const file_registry& inputs, const basisu::vector<std::string>& in_filenames, std::string* pMsg)
	{
		const int index = inputs.find(out_filename);
		if (index < 0)
			return true;
		if ((uint32_t)index >= in_filenames.size())
		{
			BASISU_ASSERT_CALLER_ERROR();	// inputs wasn't built from in_filenames
			return true;					// fail open
		}
		const std::string msg(string_format("Output file \"%s\" is the input file \"%s\": not overwriting an input (choose another output name)",
			out_filename.c_str(), in_filenames[index].c_str()));
		if (pMsg)
			*pMsg = msg;
		else
			error_printf("%s\n", msg.c_str());
		return false;
	}

	bool check_output_path_dir(const std::string& output_path)
	{
		const path_status st = get_path_status(output_path);
		if ((st != path_status::cMissing) && (st != path_status::cNotDirectory))
			return true;
		error_printf("-output_path \"%s\" isn't an existing directory\n", output_path.c_str());
		return false;
	}

	// Strict number parsing. Explicit character sets: the "C" locale's isspace() set and '0'-'9' (isspace()/isdigit() on a negative char is UB,
	// and an assert in MSVC Debug builds).
	static inline bool numparse_is_space(char c) { return (c == ' ') || (c == '\t') || (c == '\n') || (c == '\v') || (c == '\f') || (c == '\r'); }
	static inline bool numparse_is_digit(char c) { return (c >= '0') && (c <= '9'); }

	double parse_double_c_locale(const char* pStr, const char** ppEnd)
	{
		if (!pStr)
		{
			if (ppEnd)
				*ppEnd = nullptr;
			return 0.0;
		}

		// Scan the ASCII "C" decimal float prefix upfront so all platforms (fast-path _strtod_l/strtod_l and fallback)
		// agree identically on grammar, whitespace, and rejecting inf/nan/hex floats.
		const char* p = pStr;
		while (numparse_is_space(*p))
			p++;
		const char* const pTokStart = p;
		if ((*p == '+') || (*p == '-'))
			p++;
		uint32_t num_digits = 0;
		for (; numparse_is_digit(*p); p++)
			num_digits++;
		const char* pDot = nullptr;
		if (*p == '.')
		{
			pDot = p;
			for (p++; numparse_is_digit(*p); p++)
				num_digits++;
		}
		if (!num_digits)
		{
			if (ppEnd)
				*ppEnd = pStr;
			return 0.0;
		}
		if ((*p == 'e') || (*p == 'E'))
		{
			const char* pExp = p + 1;
			if ((*pExp == '+') || (*pExp == '-'))
				pExp++;
			if (numparse_is_digit(*pExp))
			{
				while (numparse_is_digit(*pExp))
					pExp++;
				p = pExp;
			}
		}

		const size_t tok_len = (size_t)(p - pTokStart);
		char stack_buf[128];
		std::string heap_buf;
		const char* pNum = pTokStart;
		if (*p != '\0')
		{
			if (tok_len < sizeof(stack_buf))
			{
				memcpy(stack_buf, pTokStart, tok_len);
				stack_buf[tok_len] = '\0';
				pNum = stack_buf;
			}
			else
			{
				heap_buf.assign(pTokStart, tok_len);
				pNum = heap_buf.c_str();
			}
		}

#if defined(_MSC_VER)
		struct c_locale_holder
		{
			_locale_t m_loc;
			c_locale_holder() : m_loc(_create_locale(LC_ALL, "C")) {}
			~c_locale_holder() { if (m_loc) { _free_locale(m_loc); m_loc = nullptr; } }
		};
		static c_locale_holder s_c_locale;
		if (s_c_locale.m_loc)
		{
			char* pEnd = nullptr;
			const double v = _strtod_l(pNum, &pEnd, s_c_locale.m_loc);
			if (ppEnd)
				*ppEnd = (pEnd && (*pEnd == '\0') && (pEnd != pNum)) ? p : pStr;
			return v;
		}
#elif (defined(__GLIBC__) && defined(_GNU_SOURCE)) || defined(__APPLE__) || defined(__FreeBSD__) || (defined(__ANDROID__) && defined(__ANDROID_API__) && (__ANDROID_API__ >= 26))
		struct c_locale_holder
		{
			locale_t m_loc;
			c_locale_holder() : m_loc(newlocale(LC_ALL_MASK, "C", (locale_t)0)) {}
			~c_locale_holder() { if (m_loc) { freelocale(m_loc); m_loc = (locale_t)0; } }
		};
		static c_locale_holder s_c_locale;
		if (s_c_locale.m_loc)
		{
			char* pEnd = nullptr;
			const double v = strtod_l(pNum, &pEnd, s_c_locale.m_loc);
			if (ppEnd)
				*ppEnd = (pEnd && (*pEnd == '\0') && (pEnd != pNum)) ? p : pStr;
			return v;
		}
#endif

		// Portable fallback (e.g. WASI/Emscripten/MinGW/musl, or if newlocale/_create_locale failed):
		// Rewrite '.' to the active locale's decimal_point if different, and parse the validated decimal token with strtod().
		const struct lconv* pL = localeconv();
		const char* pDP = (pL && pL->decimal_point && pL->decimal_point[0]) ? pL->decimal_point : ".";
		std::string buf;
		if (pDot && ((pDP[0] != '.') || (pDP[1] != '\0')))
		{
			buf.reserve(tok_len + 8);
			buf.append(pTokStart, (size_t)(pDot - pTokStart));
			buf.append(pDP);
			buf.append(pDot + 1, (size_t)(p - (pDot + 1)));
			pNum = buf.c_str();
		}

		char* pBufEnd = nullptr;
		const double v = strtod(pNum, &pBufEnd);
		if (ppEnd)
			*ppEnd = (pBufEnd && (*pBufEnd == '\0') && (pBufEnd != pNum)) ? p : pStr;
		return v;
	}

	// [ws*] [+|-] digit+ (base 10, or 16 with an optional 0x/0X) and nothing else, as a sign and a magnitude in a checked uint64 accumulator.
	static bool numparse_magnitude(const char* p, uint32_t base, bool& neg, uint64_t& mag)
	{
		neg = false;
		mag = 0;
		while (numparse_is_space(*p))
			p++;
		if ((*p == '+') || (*p == '-'))
			neg = (*p++ == '-');
		if ((base == 16) && (p[0] == '0') && ((p[1] == 'x') || (p[1] == 'X')))
			p += 2;
		if (!*p)
			return false;
		for ( ; *p; p++)
		{
			uint32_t d;
			if (numparse_is_digit(*p))
				d = (uint32_t)(*p - '0');
			else if ((base == 16) && (*p >= 'a') && (*p <= 'f'))
				d = (uint32_t)(*p - 'a') + 10;
			else if ((base == 16) && (*p >= 'A') && (*p <= 'F'))
				d = (uint32_t)(*p - 'A') + 10;
			else
				return false;
			if (mag > (UINT64_MAX - d) / base)
				return false;		// overflow
			mag = mag * base + d;
		}
		return true;
	}

	bool parse_int_strict(const char* pStr, int64_t lo, int64_t hi, int64_t& val)
	{
		if ((!pStr) || (lo > hi))
		{
			BASISU_ASSERT_CALLER_ERROR();
			return false;
		}
		bool neg;
		uint64_t mag;
		if (!numparse_magnitude(pStr, 10, neg, mag))
			return false;
		const uint64_t cMaxNeg = (uint64_t)INT64_MAX + 1;
		if (mag > (neg ? cMaxNeg : (uint64_t)INT64_MAX))
			return false;
		const int64_t v = !neg ? (int64_t)mag : ((mag == cMaxNeg) ? INT64_MIN : -(int64_t)mag);
		if ((v < lo) || (v > hi))
			return false;
		val = v;
		return true;
	}

	bool parse_uint_strict(const char* pStr, uint64_t lo, uint64_t hi, uint64_t& val, uint32_t base)
	{
		if ((!pStr) || (lo > hi) || ((base != 10) && (base != 16)))
		{
			BASISU_ASSERT_CALLER_ERROR();
			return false;
		}
		bool neg;
		uint64_t mag;
		if ((!numparse_magnitude(pStr, base, neg, mag)) || (neg) || (mag < lo) || (mag > hi))
			return false;
		val = mag;
		return true;
	}

	bool parse_float_strict(const char* pStr, double lo, double hi, double& val)
	{
		if ((!pStr) || (!(lo <= hi)))
		{
			BASISU_ASSERT_CALLER_ERROR();
			return false;
		}
		// The grammar first, so parse_double_c_locale() never sees hex floats, inf, nan or a locale's other forms.
		const char* p = pStr;
		while (numparse_is_space(*p))
			p++;
		if ((*p == '+') || (*p == '-'))
			p++;
		uint32_t num_digits = 0;
		for ( ; numparse_is_digit(*p); p++)
			num_digits++;
		if (*p == '.')
			for (p++; numparse_is_digit(*p); p++)
				num_digits++;
		if (!num_digits)
			return false;
		if ((*p == 'e') || (*p == 'E'))
		{
			p++;
			if ((*p == '+') || (*p == '-'))
				p++;
			if (!numparse_is_digit(*p))
				return false;
			while (numparse_is_digit(*p))
				p++;
		}
		if (*p)
			return false;

		// No errno check: whether an underflow sets ERANGE differs between C libraries; the rounded result doesn't.
		const char* pEnd = nullptr;
		const double v = parse_double_c_locale(pStr, &pEnd);
		if ((pEnd == pStr) || (*pEnd != '\0') || (!std::isfinite(v)) || (!((v >= lo) && (v <= hi))))
			return false;
		val = v;
		return true;
	}

	bool parse_opt_int(const char* pOpt, const char* pStr, int lo, int hi, int& val, std::string& err)
	{
		if ((!pOpt) || (!pStr) || (lo > hi))
		{
			BASISU_ASSERT_CALLER_ERROR();
			err = "internal error: bad number parse request";
			return false;
		}
		int64_t v;
		if (parse_int_strict(pStr, lo, hi, v))
		{
			val = (int)v;
			return true;
		}
		err = ((lo == INT_MIN) && (hi == INT_MAX)) ? string_format("%s: expected an integer, got \"%s\"", pOpt, pStr) :
			string_format("%s: expected an integer in [%i,%i], got \"%s\"", pOpt, lo, hi, pStr);
		return false;
	}

	bool parse_opt_transcode_channels(const char* pOpt, const char* pC0, const char* pC1, int& c0, int& c1, std::string& err)
	{
		int v0 = -1, v1 = -1;
		if ((!parse_opt_int(pOpt, pC0, -1, 3, v0, err)) || (!parse_opt_int(pOpt, pC1, -1, 3, v1, err)))
			return false;
		c0 = v0;
		c1 = v1;
		return true;
	}

	bool parse_opt_swizzle(const char* pOpt, const char* pStr, int swizzle[4], std::string& err)
	{
		if ((!pOpt) || (!pStr) || (!swizzle))
		{
			BASISU_ASSERT_CALLER_ERROR();
			err = "internal error: bad swizzle parse request";
			return false;
		}
		if (strlen(pStr) != 4)
		{
			err = string_format("%s: expected exactly 4 characters (the sources of output R,G,B,A: r g b a or x y z w, or 0/1 for the constants 0/255), got \"%s\"", pOpt, pStr);
			return false;
		}
		int v[4];
		bool rgba_set = false, xyzw_set = false;
		for (uint32_t i = 0; i < 4; i++)
		{
			const char c = ascii_tolower(pStr[i]);
			static const char s_rgba[] = "rgba", s_xyzw[] = "xyzw";
			const char* pRGBA = c ? strchr(s_rgba, c) : nullptr;
			const char* pXYZW = c ? strchr(s_xyzw, c) : nullptr;
			if (pRGBA) { v[i] = (int)(pRGBA - s_rgba); rgba_set = true; }
			else if (pXYZW) { v[i] = (int)(pXYZW - s_xyzw); xyzw_set = true; }
			else if (c == '0') v[i] = 4;		// basist::cImageSwizzleZero: constant 0
			else if (c == '1') v[i] = 5;		// basist::cImageSwizzleOne: constant 255
			else
			{
				err = string_format("%s: invalid character '%c' in \"%s\" (expected r g b a or x y z w, or 0/1 for the constants 0/255)", pOpt, pStr[i], pStr);
				return false;
			}
		}
		if (rgba_set && xyzw_set)
		{
			err = string_format("%s: \"%s\" mixes the letter sets r g b a and x y z w: use one of them", pOpt, pStr);
			return false;
		}
		for (uint32_t i = 0; i < 4; i++)
			swizzle[i] = v[i];
		return true;
	}

	bool parse_opt_uint32(const char* pOpt, const char* pStr, uint32_t lo, uint32_t hi, uint32_t& val, std::string& err, uint32_t base)
	{
		if ((!pOpt) || (!pStr) || (lo > hi) || ((base != 10) && (base != 16)))
		{
			BASISU_ASSERT_CALLER_ERROR();
			err = "internal error: bad number parse request";
			return false;
		}
		uint64_t v;
		if (parse_uint_strict(pStr, lo, hi, v, base))
		{
			val = (uint32_t)v;
			return true;
		}
		const bool full = (!lo) && (hi == UINT32_MAX);
		if (base == 16)
			err = full ? string_format("%s: expected a hex value, got \"%s\"", pOpt, pStr) :
				string_format("%s: expected a hex value in [0x%X,0x%X], got \"%s\"", pOpt, lo, hi, pStr);
		else
			err = full ? string_format("%s: expected a non-negative integer, got \"%s\"", pOpt, pStr) :
				string_format("%s: expected an integer in [%u,%u], got \"%s\"", pOpt, lo, hi, pStr);
		return false;
	}

	bool parse_opt_float(const char* pOpt, const char* pStr, float lo, float hi, float& val, std::string& err)
	{
		if ((!pOpt) || (!pStr) || (!(lo <= hi)))
		{
			BASISU_ASSERT_CALLER_ERROR();
			err = "internal error: bad number parse request";
			return false;
		}
		// The range is checked on the value that's stored: the float. A double rounds to a finite float (so the cast is defined) iff
		// |v| < FLT_MAX + half an ulp (2^103): e.g. "3.40282347e+38" (FLT_MAX printed with %.9g) rounds to FLT_MAX and is accepted.
		static const double s_float_round_limit = (double)FLT_MAX + ldexp(1.0, 103);
		double v;
		if ((parse_float_strict(pStr, -DBL_MAX, DBL_MAX, v)) && (fabs(v) < s_float_round_limit))
		{
			const float f = (float)v;
			if ((f >= lo) && (f <= hi))
			{
				val = f;
				return true;
			}
		}
		err = ((lo == -FLT_MAX) && (hi == FLT_MAX)) ? string_format("%s: expected a number, got \"%s\"", pOpt, pStr) :
			string_format("%s: expected a number in [%s,%s], got \"%s\"", pOpt, format_float_c_locale((double)lo, true).c_str(), format_float_c_locale((double)hi, true).c_str(), pStr);
		return false;
	}

	path_status get_path_status(const std::string& path)
	{
#ifdef _WIN32
		if ((path.empty()) || (path.find('\0') != std::string::npos))
			return path_status::cMissing;
		std::wstring w;
		if (!utf8_to_wide_path(path, w))
			return path_status::cUnknown;	// invalid UTF-8: unknown, never "missing"

		const DWORD attr = GetFileAttributesW(w.c_str());
		if (attr == INVALID_FILE_ATTRIBUTES)
		{
			const DWORD err = GetLastError();
			if ((err == ERROR_FILE_NOT_FOUND) || (err == ERROR_PATH_NOT_FOUND) || (err == ERROR_INVALID_NAME) || (err == ERROR_BAD_PATHNAME) ||
				(err == ERROR_INVALID_DRIVE) || (err == ERROR_BAD_NETPATH) || (err == ERROR_BAD_NET_NAME) || (err == ERROR_DIRECTORY))
				return path_status::cMissing;
			return path_status::cUnknown;	// e.g. access denied, a sharing violation, a too long path
		}
		return (attr & FILE_ATTRIBUTE_DIRECTORY) ? path_status::cDirectory : path_status::cNotDirectory;
#else
		if ((path.empty()) || (path.find('\0') != std::string::npos))
			return path_status::cMissing;

		struct stat st;
		if (stat(path.c_str(), &st) != 0)
		{
			if ((errno == ENOENT) || (errno == ENOTDIR) || (errno == ENAMETOOLONG) || (errno == ELOOP))
				return path_status::cMissing;
			return path_status::cUnknown;	// e.g. EACCES (a parent isn't searchable), EIO
		}
		return S_ISDIR(st.st_mode) ? path_status::cDirectory : path_status::cNotDirectory;
#endif
	}

	// Radiance RGBE (.HDR) image reading.
	// This code tries to preserve the original logic in Radiance's ray/src/common/color.c code:
	// https://www.radiance-online.org/cgi-bin/viewcvs.cgi/ray/src/common/color.c?revision=2.26&view=markup&sortby=log
	// Also see: https://flipcode.com/archives/HDR_Image_Reader.shtml.
	// https://github.com/LuminanceHDR/LuminanceHDR/blob/master/src/Libpfs/io/rgbereader.cpp.
	// https://radsite.lbl.gov/radiance/refer/filefmts.pdf
	// Buggy readers:
	// stb_image.h: appears to be a clone of rgbe.c, but with goto's (doesn't support old format files, doesn't support mixture of RLE/non-RLE scanlines)
	// http://www.graphics.cornell.edu/~bjw/rgbe.html - rgbe.c/h
	// http://www.graphics.cornell.edu/online/formats/rgbe/ - rgbe.c/.h - buggy
	bool read_rgbe(const uint8_vec &filedata, imagef& img, rgbe_header_info& hdr_info)
	{
		hdr_info.clear();

		// Also keeps width * height well within uint32_t (65536x65536 wrapped the image allocation size to 0).
		const uint32_t MAX_SUPPORTED_DIM = 16384;

		if (filedata.size() < 4)
			return false;

		// stb_image.h checks for the string "#?RADIANCE" or "#?RGBE" in the header.
		// The original Radiance header code doesn't care about the specific string.
		// opencv's reader only checks for "#?", so that's what we're going to do.
		if ((filedata[0] != '#') || (filedata[1] != '?'))
			return false;

		//uint32_t width = 0, height = 0;
		bool is_rgbe = false;
		size_t cur_ofs = 0;

		// Parse the lines until we encounter a blank line.
		std::string cur_line;
		for (; ; )
		{
			if (cur_ofs >= filedata.size())
				return false;

			const uint32_t HEADER_TOO_BIG_SIZE = 4096;
			if (cur_ofs >= HEADER_TOO_BIG_SIZE)
			{
				// Header seems too large - something is likely wrong. Return failure.
				return false;
			}

			uint8_t c = filedata[cur_ofs++];

			if (c == '\n')
			{
				if (!cur_line.size())
					break;

				if ((cur_line[0] == '#') && (!string_begins_with(cur_line, "#?")) && (!hdr_info.m_program.size()))
				{
					cur_line.erase(0, 1);
					while (cur_line.size() && (cur_line[0] == ' '))
						cur_line.erase(0, 1);

					hdr_info.m_program = cur_line;
				}
				else if (string_begins_with(cur_line, "EXPOSURE=") && (cur_line.size() > 9))
				{
					hdr_info.m_exposure = parse_double_c_locale(cur_line.c_str() + 9);
					hdr_info.m_has_exposure = true;
				}
				else if (string_begins_with(cur_line, "GAMMA=") && (cur_line.size() > 6))
				{
					hdr_info.m_gamma = parse_double_c_locale(cur_line.c_str() + 6);
					hdr_info.m_has_gamma = true;
				}
				else if (cur_line == "FORMAT=32-bit_rle_rgbe")
				{
					is_rgbe = true;
				}

				cur_line.resize(0);
			}
			else
				cur_line.push_back((char)c);
		}

		if (!is_rgbe)
			return false;

		// Assume and require the final line to have the image's dimensions. We're not supporting flipping.
		for (; ; )
		{
			if (cur_ofs >= filedata.size())
				return false;
			uint8_t c = filedata[cur_ofs++];
			if (c == '\n')
				break;
			cur_line.push_back((char)c);
		}

		int comp[2] = { 1, 0 }; // y, x (major, minor)
		int dir[2] = { -1, 1 }; // -1, 1, (major, minor), for y -1=up
		uint32_t major_dim = 0, minor_dim = 0;

		// Parse the dimension string, normally it'll be "-Y # +X #" (major, minor), rarely it differs
		for (uint32_t d = 0; d < 2; d++) // 0=major, 1=minor
		{
			const bool is_neg_x = (strncmp(&cur_line[0], "-X ", 3) == 0);
			const bool is_pos_x = (strncmp(&cur_line[0], "+X ", 3) == 0);
			const bool is_x = is_neg_x || is_pos_x;

			const bool is_neg_y = (strncmp(&cur_line[0], "-Y ", 3) == 0);
			const bool is_pos_y = (strncmp(&cur_line[0], "+Y ", 3) == 0);
			const bool is_y = is_neg_y || is_pos_y;

			if (cur_line.size() < 3)
				return false;
			
			if (!is_x && !is_y)
				return false;

			comp[d] = is_x ? 0 : 1;
			dir[d] = (is_neg_x || is_neg_y) ? -1 : 1;
			
			uint32_t& dim = d ? minor_dim : major_dim;

			cur_line.erase(0, 3);

			while (cur_line.size())
			{
				char c = cur_line[0];
				if (c != ' ')
					break;
				cur_line.erase(0, 1);
			}

			bool has_digits = false;
			while (cur_line.size())
			{
				char c = cur_line[0];
				cur_line.erase(0, 1);

				if (c == ' ')
					break;

				if ((c < '0') || (c > '9'))
					return false;

				const uint32_t prev_dim = dim;
				dim = dim * 10 + (c - '0');
				if (dim < prev_dim)
					return false;

				has_digits = true;
			}
			if (!has_digits)
				return false;

			if ((dim < 1) || (dim > MAX_SUPPORTED_DIM))
				return false;
		}
				
		// Every scanline takes at least 4 bytes in both the old and new formats, so reject files too small to hold major_dim scanlines before allocating.
		if ((cur_ofs > filedata.size()) || (((filedata.size() - cur_ofs) / 4) < major_dim))
			return false;

		// temp image: width=minor, height=major
		if (!img.try_alloc(minor_dim, major_dim))
			return false;

		std::vector<color_rgba> temp_scanline(minor_dim);

		// Read the scanlines.
		for (uint32_t y = 0; y < major_dim; y++)
		{
			vec4F* pDst = &img(0, y);

			if ((filedata.size() - cur_ofs) < 4)
				return false;

			// Determine if the line uses the new or old format. See the logic in color.c.
			bool old_decrunch = false;
			if ((minor_dim < 8) || (minor_dim > 0x7FFF))
			{
				// Line is too short or long; must be old format.
				old_decrunch = true;
			}
			else if (filedata[cur_ofs] != 2)
			{
				// R is not 2, must be old format
				old_decrunch = true;
			}
			else
			{
				// c[0]/red is 2.Check GB and E for validity.				
				color_rgba c;
				memcpy(&c, &filedata[cur_ofs], 4);

				if ((c[1] != 2) || (c[2] & 0x80))
				{
					// G isn't 2, or the high bit of B is set which is impossible (image's > 0x7FFF pixels can't get here). Use old format.
					old_decrunch = true;
				}
				else
				{
					// Check B and E. If this isn't the minor_dim in network order, something is wrong. The pixel would also be denormalized, and invalid.
					uint32_t w = (c[2] << 8) | c[3];
					if (w != minor_dim)
						return false;

					cur_ofs += 4;
				}
			}

			if (old_decrunch)
			{
				uint32_t rshift = 0, x = 0;

				while (x < minor_dim)
				{
					if ((filedata.size() - cur_ofs) < 4)
						return false;

					color_rgba c;
					memcpy(&c, &filedata[cur_ofs], 4);
					cur_ofs += 4;

					if ((c[0] == 1) && (c[1] == 1) && (c[2] == 1))
					{
						// We'll allow RLE matches to cross scanlines, but not on the very first pixel.
						if ((!x) && (!y))
							return false;

						// Consecutive run records build the count 8 bits at a time (as in Radiance's oldreadcolrs()). A nonzero count shifted by
						// 24 or more is far longer than any scanline (and would overflow), so reject it before shifting.
						uint32_t run_len = 0;
						if (c[3])
						{
							if (rshift >= 24)
								return false;
							run_len = (uint32_t)c[3] << rshift;
						}
						const vec4F run_color(pDst[-1]);

						if ((x + run_len) > minor_dim)
							return false;

						for (uint32_t i = 0; i < run_len; i++)
							*pDst++ = run_color;

						rshift += 8;
						x += run_len;
					}
					else
					{
						rshift = 0;

						hdr_convert(c, *pDst);
						pDst++;
						x++;
					}
				}
				continue;
			}

			// New format
			for (uint32_t s = 0; s < 4; s++)
			{
				uint32_t x_ofs = 0;
				while (x_ofs < minor_dim)
				{
					uint32_t num_remaining = minor_dim - x_ofs;

					if (cur_ofs >= filedata.size())
						return false;

					uint8_t count = filedata[cur_ofs++];
					if (count > 128)
					{
						count -= 128;
						if (count > num_remaining)
							return false;

						if (cur_ofs >= filedata.size())
							return false;
						const uint8_t val = filedata[cur_ofs++];

						for (uint32_t i = 0; i < count; i++)
							temp_scanline[x_ofs + i][s] = val;

						x_ofs += count;
					}
					else
					{
						if ((!count) || (count > num_remaining))
							return false;

						for (uint32_t i = 0; i < count; i++)
						{
							if (cur_ofs >= filedata.size())
								return false;
							const uint8_t val = filedata[cur_ofs++];

							temp_scanline[x_ofs + i][s] = val;
						}

						x_ofs += count;
					}
				} // while (x_ofs < minor_dim)
			} // c

			// Convert all the RGBE pixels to float now
			for (uint32_t x = 0; x < minor_dim; x++, pDst++)
				hdr_convert(temp_scanline[x], *pDst);

			assert((pDst - &img(0, y)) == (int)minor_dim);

		} // y

		// at here:
		// img(width,height)=image pixels as read from file, x=minor axis, y=major axis
		// width=minor axis dimension
		// height=major axis dimension
		// in file, pixels are emitted in minor order, them major (so major=scanlines in the file)
		
		imagef final_img;
		if (comp[0] == 0) // if major axis is X
		{
			if (!final_img.try_alloc(major_dim, minor_dim))
				return false;
		}
		else // major axis is Y, minor is X
		{
			if (!final_img.try_alloc(minor_dim, major_dim))
				return false;
		}

		// TODO: optimize the identity case
		for (uint32_t major_iter = 0; major_iter < major_dim; major_iter++)
		{
			for (uint32_t minor_iter = 0; minor_iter < minor_dim; minor_iter++)
			{
				const vec4F& p = img(minor_iter, major_iter);

				uint32_t dst_x = 0, dst_y = 0;

				// is the minor dim output x?
				if (comp[1] == 0) 
				{
					// minor axis is x, major is y
					
					// is minor axis (which is output x) flipped?
					if (dir[1] < 0)
						dst_x = minor_dim - 1 - minor_iter;
					else
						dst_x = minor_iter;

					// is major axis (which is output y) flipped? -1=down in raster order, 1=up
					if (dir[0] < 0)
						dst_y = major_iter;
					else
						dst_y = major_dim - 1 - major_iter;
				}
				else
				{
					// minor axis is output y, major is output x

					// is minor axis (which is output y) flipped?
					if (dir[1] < 0)
						dst_y = minor_iter;
					else
						dst_y = minor_dim - 1 - minor_iter;

					// is major axis (which is output x) flipped?
					if (dir[0] < 0)
						dst_x = major_dim - 1 - major_iter;
					else
						dst_x = major_iter;
				}

				final_img(dst_x, dst_y) = p;
			}
		}

		final_img.swap(img);

		return true;
	}

	bool read_rgbe(const char* pFilename, imagef& img, rgbe_header_info& hdr_info)
	{
		uint8_vec filedata;
		if (!read_file_to_vec(pFilename, filedata))
			return false;
		return read_rgbe(filedata, img, hdr_info);
	}

	static uint8_vec& append_string(uint8_vec& buf, const char* pStr)
	{
		const size_t str_len = strlen(pStr);
		if (!str_len)
			return buf;

		const size_t ofs = buf.size();
		buf.resize(ofs + str_len);
		memcpy(&buf[ofs], pStr, str_len);

		return buf;
	}
	
	static uint8_vec& append_string(uint8_vec& buf, const std::string& str)
	{
		if (!str.size())
			return buf;
		return append_string(buf, str.c_str());
	}

	static inline void float2rgbe(color_rgba &rgbe, const vec4F &c)
	{
		const float red = c[0], green = c[1], blue = c[2];
		assert(red >= 0.0f && green >= 0.0f && blue >= 0.0f);

		const float max_v = basisu::maximumf(basisu::maximumf(red, green), blue);

		if (max_v < 1e-32f)
			rgbe.clear();
		else 
		{
			int e;
			const float scale = frexpf(max_v, &e) * 256.0f / max_v;
			rgbe[0] = (uint8_t)(clamp<int>((int)(red * scale), 0, 255));
			rgbe[1] = (uint8_t)(clamp<int>((int)(green * scale), 0, 255));
			rgbe[2] = (uint8_t)(clamp<int>((int)(blue * scale), 0, 255));
			rgbe[3] = (uint8_t)(e + 128);
		}
	}

	const bool RGBE_FORCE_RAW = false;
	const bool RGBE_FORCE_OLD_CRUNCH = false; // note must readers (particularly stb_image.h's) don't properly support this, when they should
		
	bool write_rgbe(uint8_vec &file_data, imagef& img, rgbe_header_info& hdr_info)
	{
		if (!img.get_width() || !img.get_height())
			return false;

		const uint32_t width = img.get_width(), height = img.get_height();
		
		file_data.resize(0);
		file_data.reserve(1024 + img.get_width() * img.get_height() * 4);

		append_string(file_data, "#?RADIANCE\n");

		if (hdr_info.m_has_exposure)
			append_string(file_data, "EXPOSURE=" + format_float_c_locale(hdr_info.m_exposure, true) + "\n");	// "%g", always '.'

		if (hdr_info.m_has_gamma)
			append_string(file_data, "GAMMA=" + format_float_c_locale(hdr_info.m_gamma, true) + "\n");	// "%g", always '.'

		append_string(file_data, "FORMAT=32-bit_rle_rgbe\n\n");
		append_string(file_data, string_format("-Y %u +X %u\n", height, width));

		if (((width < 8) || (width > 0x7FFF)) || (RGBE_FORCE_RAW))
		{
			for (uint32_t y = 0; y < height; y++)
			{
				for (uint32_t x = 0; x < width; x++)
				{
					color_rgba rgbe;
					float2rgbe(rgbe, img(x, y));
					append_vector(file_data, (const uint8_t *)&rgbe, sizeof(rgbe));
				}
			}
		}
		else if (RGBE_FORCE_OLD_CRUNCH)
		{
			for (uint32_t y = 0; y < height; y++)
			{
				int prev_r = -1, prev_g = -1, prev_b = -1, prev_e = -1;
				uint32_t cur_run_len = 0;
				
				for (uint32_t x = 0; x < width; x++)
				{
					color_rgba rgbe;
					float2rgbe(rgbe, img(x, y));

					if ((rgbe[0] == prev_r) && (rgbe[1] == prev_g) && (rgbe[2] == prev_b) && (rgbe[3] == prev_e))
					{
						if (++cur_run_len == 255)
						{
							// this ensures rshift stays 0, it's lame but this path is only for testing readers
							color_rgba f(1, 1, 1, cur_run_len - 1);
							append_vector(file_data, (const uint8_t*)&f, sizeof(f));
							append_vector(file_data, (const uint8_t*)&rgbe, sizeof(rgbe)); 
							cur_run_len = 0;
						}
					}
					else
					{
						if (cur_run_len > 0)
						{
							color_rgba f(1, 1, 1, cur_run_len);
							append_vector(file_data, (const uint8_t*)&f, sizeof(f));
							
							cur_run_len = 0;
						}
						
						append_vector(file_data, (const uint8_t*)&rgbe, sizeof(rgbe));
																		
						prev_r = rgbe[0];
						prev_g = rgbe[1];
						prev_b = rgbe[2];
						prev_e = rgbe[3];
					}
				} // x

				if (cur_run_len > 0)
				{
					color_rgba f(1, 1, 1, cur_run_len);
					append_vector(file_data, (const uint8_t*)&f, sizeof(f));
				}
			} // y
		}
		else
		{
			uint8_vec temp[4];
			for (uint32_t c = 0; c < 4; c++)
				temp[c].resize(width);

			for (uint32_t y = 0; y < height; y++)
			{
				color_rgba rgbe(2, 2, width >> 8, width & 0xFF);
				append_vector(file_data, (const uint8_t*)&rgbe, sizeof(rgbe));
								
				for (uint32_t x = 0; x < width; x++)
				{
					float2rgbe(rgbe, img(x, y));

					for (uint32_t c = 0; c < 4; c++)
						temp[c][x] = rgbe[c];
				}

				for (uint32_t c = 0; c < 4; c++)
				{
					int raw_ofs = -1;
					
					uint32_t x = 0;
					while (x < width)
					{
						const uint32_t num_bytes_remaining = width - x;
						const uint32_t max_run_len = basisu::minimum<uint32_t>(num_bytes_remaining, 127);
						const uint8_t cur_byte = temp[c][x];

						uint32_t run_len = 1;
						while (run_len < max_run_len)
						{
							if (temp[c][x + run_len] != cur_byte)
								break;
							run_len++;
						}
												
						const uint32_t cost_to_keep_raw = ((raw_ofs != -1) ? 0 : 1) + run_len; // 0 or 1 bytes to start a raw run, then the repeated bytes issued as raw
						const uint32_t cost_to_take_run = 2 + 1; // 2 bytes to issue the RLE, then 1 bytes to start whatever follows it (raw or RLE)

						if ((run_len >= 3) && (cost_to_take_run < cost_to_keep_raw))
						{
							file_data.push_back((uint8_t)(128 + run_len));
							file_data.push_back(cur_byte);

							x += run_len;
							raw_ofs = -1;
						}
						else
						{
							if (raw_ofs < 0)
							{
								raw_ofs = (int)file_data.size();
								file_data.push_back(0);
							}

							if (++file_data[raw_ofs] == 128)
								raw_ofs = -1;

							file_data.push_back(cur_byte);
							
							x++;
						}
					} // x

				} // c
			} // y
		}

		return true;
	}

	bool write_rgbe(const char* pFilename, imagef& img, rgbe_header_info& hdr_info)
	{
		uint8_vec file_data;
		if (!write_rgbe(file_data, img, hdr_info))
			return false;
		return write_vec_to_file(pFilename, file_data);
	}

	bool read_exr(const char* pFilename, imagef& img, int& n_chans)
	{
		n_chans = 0;

		int width = 0, height = 0;
		float* out_rgba = nullptr;
		const char* err = nullptr;

		int status = LoadEXRWithLayer(&out_rgba, &width, &height, pFilename, nullptr, &err);
		if (status != 0)
		{
			error_printf("Failed loading .EXR image \"%s\"! (TinyEXR error: %s)\n", pFilename, err ? err : "?");
			FreeEXRErrorMessage(err);
			free(out_rgba);
			return false;
		}

		const uint32_t MAX_SUPPORTED_DIM = 32768;
		if ((width < 1) || (height < 1) || (width > (int)MAX_SUPPORTED_DIM) || (height > (int)MAX_SUPPORTED_DIM))
		{
			error_printf("Invalid dimensions of .EXR image \"%s\"!\n", pFilename);
			free(out_rgba);
			return false;
		}

		if (!img.try_alloc(width, height))
		{
			error_printf("Out of memory loading .EXR image \"%s\"!\n", pFilename);
			free(out_rgba);
			return false;
		}

		memcpy((void*)img.get_ptr(), out_rgba, static_cast<size_t>(sizeof(float) * 4 * img.get_total_pixels()));
		
		free(out_rgba);
		out_rgba = nullptr;

		uint32_t total_all_same_rgba = 0, total_all_same_rgb = 0, total_has_alpha = 0;

		for (int y = 0; y < height; y++)
		{
			for (int x = 0; x < width; x++)
			{
				const vec4F& p = img(x, y);

				if ((p[0] == p[1]) && (p[0] == p[2]))
					total_all_same_rgb++;

				const float a = p[3];

				if ((a == p[0]) && (a == p[1]) && (a == p[2]))
					total_all_same_rgba++;
								
				if (a != 1.0f)
					total_has_alpha++;

			} // x
		} // y

		const uint32_t total_pixels = width * height;
		if (total_all_same_rgba == total_pixels)
		{
			// TinyEXR loads single channel EXR images into all output channels (including alpha) - assume they are luminance and fix our alpha.
			// Odds are this is an opaque luminance-only image, not a true alpha channel image. (As of early 2026 we don't support any HDR format with alpha, anyway.)
			for (int y = 0; y < height; y++)
				for (int x = 0; x < width; x++)
					img(x, y)[3] = 1.0f;
			
			n_chans = 1;
		}
		else if (total_has_alpha)
		{
			n_chans = 4;
		}
		else if (total_all_same_rgb == total_pixels)
		{
			n_chans = 1;
		}
		else
		{
			n_chans = 3;
		}

		//fmt_printf("Number of detected EXR channels: {}\n", n_chans);
				
		return true;
	}

	bool read_exr(const void* pMem, size_t mem_size, imagef& img)
	{
		float* out_rgba = nullptr;
		int width = 0, height = 0;
		const char* pErr = nullptr;
		int res = LoadEXRFromMemory(&out_rgba, &width, &height, (const uint8_t*)pMem, mem_size, &pErr);
		if (res < 0)
		{
			error_printf("Failed loading .EXR image from memory! (TinyEXR error: %s)\n", pErr ? pErr : "?");
			FreeEXRErrorMessage(pErr);
			free(out_rgba);
			return false;
		}

		// Same limit as the .EXR file loader (TinyEXR itself allows up to 8M per dimension).
		const uint32_t MAX_SUPPORTED_DIM = 32768;
		if ((width < 1) || (height < 1) || (width > (int)MAX_SUPPORTED_DIM) || (height > (int)MAX_SUPPORTED_DIM))
		{
			error_printf("Invalid dimensions of .EXR image in memory!\n");
			free(out_rgba);
			return false;
		}

		if (!img.try_alloc(width, height))
		{
			error_printf("Out of memory loading .EXR image from memory!\n");
			free(out_rgba);
			return false;
		}
		memcpy((void *)img.get_ptr(), out_rgba, (size_t)width * height * sizeof(float) * 4);
		free(out_rgba);

		// TODO: detect luminance-only etc.

		return true;
	}

	bool write_exr(const char* pFilename, const imagef& img, uint32_t n_chans, uint32_t flags)
	{
		assert((n_chans == 1) || (n_chans == 3) || (n_chans == 4));

		const bool linear_hint = (flags & WRITE_EXR_LINEAR_HINT) != 0, 
			store_float = (flags & WRITE_EXR_STORE_FLOATS) != 0,
			no_compression = (flags & WRITE_EXR_NO_COMPRESSION) != 0;
								
		const uint32_t width = img.get_width(), height = img.get_height();
		assert(width && height);
		
		if (!width || !height)
			return false;
		
		// Check n_chans before anything is indexed by it (it sizes layers[], image_ptrs[] and header.channels below).
		if ((n_chans != 1) && (n_chans != 3) && (n_chans != 4))
			return false;

		float_vec layers[4];
		float* image_ptrs[4];
		for (uint32_t c = 0; c < n_chans; c++)
		{
			layers[c].resize(width * height);
			image_ptrs[c] = layers[c].get_ptr();
		}

		// ABGR
		int chan_order[4] = { 3, 2, 1, 0 };

		if (n_chans == 1)
		{
			// Y
			chan_order[0] = 0;
		}
		else if (n_chans == 3)
		{
			// BGR
			chan_order[0] = 2;
			chan_order[1] = 1;
			chan_order[2] = 0;
		}
		else if (n_chans != 4)
		{
			assert(0);
			return false;
		}
		
		for (uint32_t y = 0; y < height; y++)
		{
			for (uint32_t x = 0; x < width; x++)
			{
				const vec4F& p = img(x, y);

				for (uint32_t c = 0; c < n_chans; c++)
					layers[c][x + y * width] = p[chan_order[c]];
			} // x
		} // y

		EXRHeader header;
		InitEXRHeader(&header);

		EXRImage image;
		InitEXRImage(&image);

		image.num_channels = n_chans;
		image.images = (unsigned char**)image_ptrs;
		image.width = width;
		image.height = height;

		header.num_channels = n_chans;
		
		// At most 4 channels (checked above): fixed arrays instead of calloc(), so there's no allocation to check or free.
		EXRChannelInfo channels[4];
		int pixel_types[4], requested_pixel_types[4];
		memset(channels, 0, sizeof(channels));
		memset(pixel_types, 0, sizeof(pixel_types));
		memset(requested_pixel_types, 0, sizeof(requested_pixel_types));

		header.channels = channels;

		// Must be (A)BGR order, since most of EXR viewers expect this channel order. (The constant loop bound plus the break, not
		// i < n_chans, is for gcc 12: it otherwise warns -Wstringop-overflow about a channels[4] write it thinks is reachable.)
		for (uint32_t i = 0; i < 4; i++)
		{
			if (i >= n_chans)
				break;

			char c = 'Y';
			if (n_chans == 3)
				c = "BGR"[i];
			else if (n_chans == 4)
				c = "ABGR"[i];
						
			header.channels[i].name[0] = c;
			header.channels[i].name[1] = '\0';

			header.channels[i].p_linear = linear_hint;
		}
		
		header.pixel_types = pixel_types;
		header.requested_pixel_types = requested_pixel_types;
		
		if (!no_compression)
			header.compression_type = TINYEXR_COMPRESSIONTYPE_ZIP;

		for (int i = 0; i < header.num_channels; i++) 
		{
			// pixel type of input image
			header.pixel_types[i] = TINYEXR_PIXELTYPE_FLOAT; 

			// pixel type of output image to be stored in .EXR
			header.requested_pixel_types[i] = store_float ? TINYEXR_PIXELTYPE_FLOAT : TINYEXR_PIXELTYPE_HALF; 
		}

		const char* pErr_msg = nullptr;

		int ret = SaveEXRImageToFile(&image, &header, pFilename, &pErr_msg);
		if (ret != TINYEXR_SUCCESS) 
		{
			error_printf("Save EXR err: %s\n", pErr_msg);
			FreeEXRErrorMessage(pErr_msg);
		}
		
		return (ret == TINYEXR_SUCCESS);
	}

	void image::debug_text(uint32_t x_ofs, uint32_t y_ofs, uint32_t scale_x, uint32_t scale_y, const color_rgba& fg, const color_rgba* pBG, bool alpha_only, const char* pFmt, ...)
	{
		char buf[2048];

		va_list args;
		va_start(args, pFmt);
#ifdef _WIN32		
		vsprintf_s(buf, sizeof(buf), pFmt, args);
#else
		vsnprintf(buf, sizeof(buf), pFmt, args);
#endif
		va_end(args);

		const char* p = buf;

		const uint32_t orig_x_ofs = x_ofs;

		while (*p)
		{
			uint8_t c = *p++;
			if ((c < 32) || (c > 127))
				c = '.';

			const uint8_t* pGlpyh = &g_debug_font8x8_basic[c - 32][0];

			for (uint32_t y = 0; y < 8; y++)
			{
				uint32_t row_bits = pGlpyh[y];
				for (uint32_t x = 0; x < 8; x++)
				{
					const uint32_t q = row_bits & (1 << x);
										
					const color_rgba* pColor = q ? &fg : pBG;
					if (!pColor)
						continue;

					if (alpha_only)
						fill_box_alpha(x_ofs + x * scale_x, y_ofs + y * scale_y, scale_x, scale_y, *pColor);
					else
						fill_box(x_ofs + x * scale_x, y_ofs + y * scale_y, scale_x, scale_y, *pColor);
				}
			}

			x_ofs += 8 * scale_x;
			if ((x_ofs + 8 * scale_x) > m_width)
			{
				x_ofs = orig_x_ofs;
				y_ofs += 8 * scale_y;
			}
		}
	}
	
	// Very basic global Reinhard tone mapping, output converted to sRGB with no dithering, alpha is carried through unchanged. 
	// Only used for debugging/development.
	void tonemap_image_reinhard(image &ldr_img, const imagef &hdr_img, float exposure, bool add_noise, bool per_component, bool luma_scaling)
	{
		uint32_t width = hdr_img.get_width(), height = hdr_img.get_height();

		ldr_img.resize(width, height);

		rand r;
		r.seed(128);
				
		for (uint32_t y = 0; y < height; y++)
		{
			for (uint32_t x = 0; x < width; x++)
			{
				vec4F c(hdr_img(x, y));

				if (per_component)
				{
					for (uint32_t t = 0; t < 3; t++)
					{
						if (c[t] <= 0.0f)
						{
							c[t] = 0.0f;
						}
						else
						{
							c[t] *= exposure;
							c[t] = c[t] / (1.0f + c[t]);
						}
					}
				}
				else
				{
					c[0] *= exposure;
					c[1] *= exposure;
					c[2] *= exposure;

					const float L = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];

					float Lmapped = 0.0f;
					if (L > 0.0f)
					{
						//Lmapped = L / (1.0f + L);
						//Lmapped /= L;
						
						Lmapped = 1.0f / (1.0f + L);
					}

					c[0] = c[0] * Lmapped;
					c[1] = c[1] * Lmapped;
					c[2] = c[2] * Lmapped;

					if (luma_scaling)
					{
						// Keeps the ratio of r/g/b intact
						float m = maximum(c[0], c[1], c[2]);
						if (m > 1.0f)
						{
							c /= m;
						}
					}
				}

				c.clamp(0.0f, 1.0f);

				c[3] = c[3] * 255.0f;

				color_rgba& o = ldr_img(x, y);

				if (add_noise)
				{
					c[0] = linear_to_srgb(c[0]) * 255.0f;
					c[1] = linear_to_srgb(c[1]) * 255.0f;
					c[2] = linear_to_srgb(c[2]) * 255.0f;

					const float NOISE_AMP = .5f;
					c[0] += r.frand(-NOISE_AMP, NOISE_AMP);
					c[1] += r.frand(-NOISE_AMP, NOISE_AMP);
					c[2] += r.frand(-NOISE_AMP, NOISE_AMP);

					c.clamp(0.0f, 255.0f);

					o[0] = (uint8_t)fast_roundf_int(c[0]);
					o[1] = (uint8_t)fast_roundf_int(c[1]);
					o[2] = (uint8_t)fast_roundf_int(c[2]);
					o[3] = (uint8_t)fast_roundf_int(c[3]);
				}
				else
				{
					o[0] = g_fast_linear_to_srgb.convert(c[0]);
					o[1] = g_fast_linear_to_srgb.convert(c[1]);
					o[2] = g_fast_linear_to_srgb.convert(c[2]);
					o[3] = (uint8_t)fast_roundf_int(c[3]);
				}
			}
		}
	}

	bool tonemap_image_compressive(image& dst_img, const imagef& hdr_test_img)
	{
		const uint32_t width = hdr_test_img.get_width();
		const uint32_t height = hdr_test_img.get_height();

		uint16_vec orig_half_img(width * 3 * height);
		uint16_vec half_img(width * 3 * height);

		// 32 = no nonzero value seen yet (see the all-black check after the loop).
		int max_shift = 32;

		for (uint32_t y = 0; y < height; y++)
		{
			for (uint32_t x = 0; x < width; x++)
			{
				const vec4F& p = hdr_test_img(x, y);

				for (uint32_t i = 0; i < 3; i++)
				{
					// Fixed 2026-11-30 (clang static analysis): -0.0 and NaN (either sign) passed the < 0.0f check. float_to_half() keeps the
					// sign, so h << 1 below became 0x1xxxx, lz was -1 (Debug assert, Release shift by -1 = UB). They're invalid input: return false.
					if (std::isnan(p[i]) || std::signbit(p[i]))
						return false;
					if (p[i] < 0.0f)
						return false;
					if (p[i] > basist::MAX_HALF_FLOAT)
						return false;

					uint32_t h = basist::float_to_half(p[i]);
					//uint32_t orig_h = h;

					orig_half_img[(x + y * width) * 3 + i] = (uint16_t)h;

					// Rotate sign bit into LSB
					//h = rot_left16((uint16_t)h, 1);
					//assert(rot_right16((uint16_t)h, 1) == orig_h);
					h <<= 1;

					half_img[(x + y * width) * 3 + i] = (uint16_t)h;

					// Determine # of leading zero bits, ignoring the sign bit
					if (h)
					{
						int lz = clz(h) - 16;
						assert(lz >= 0 && lz <= 16);

						assert((h << lz) <= 0xFFFF);

						max_shift = basisu::minimum<int>(max_shift, lz);
					}
				} // i
			} // x
		} // y

		// All-black image (every half value is 0, incl. tiny floats that round to half 0): no shift is needed. Fixed 2026-11-30 (clang static analysis): max_shift stayed 32, shift by 32 = UB.
		if (max_shift == 32)
			max_shift = 0;

		//printf("tonemap_image_compressive: Max leading zeros: %i\n", max_shift);

		uint32_t high_hist[256];
		clear_obj(high_hist);

		for (uint32_t y = 0; y < height; y++)
		{
			for (uint32_t x = 0; x < width; x++)
			{
				for (uint32_t i = 0; i < 3; i++)
				{
					uint16_t& hf = half_img[(x + y * width) * 3 + i];

					assert(((uint32_t)hf << max_shift) <= 65535);

					hf <<= max_shift;

					uint32_t h = (uint8_t)(hf >> 8);
					high_hist[h]++;
				}
			} // x
		} // y

		uint32_t total_vals_used = 0;
		int remap_old_to_new[256];
		for (uint32_t i = 0; i < 256; i++)
			remap_old_to_new[i] = -1;

		for (uint32_t i = 0; i < 256; i++)
		{
			if (high_hist[i] != 0)
			{
				remap_old_to_new[i] = total_vals_used;
				total_vals_used++;
			}
		}

		assert(total_vals_used >= 1);

		//printf("tonemap_image_compressive: Total used high byte values: %u, unused: %u\n", total_vals_used, 256 - total_vals_used);

		bool val_used[256];
		clear_obj(val_used);

		int remap_new_to_old[256];
		for (uint32_t i = 0; i < 256; i++)
			remap_new_to_old[i] = -1;
		BASISU_NOTE_UNUSED(remap_new_to_old);

		int prev_c = -1;
		BASISU_NOTE_UNUSED(prev_c);
		for (uint32_t i = 0; i < 256; i++)
		{
			if (remap_old_to_new[i] >= 0)
			{
				int c;
				if (total_vals_used <= 1)
					c = remap_old_to_new[i];
				else
				{
					c = (remap_old_to_new[i] * 255 + ((total_vals_used - 1) / 2)) / (total_vals_used - 1);

					assert(c > prev_c);
				}

				assert(!val_used[c]);

				remap_new_to_old[c] = i;

				remap_old_to_new[i] = c;
				prev_c = c;

				//printf("%u ", c);

				val_used[c] = true;
			}
		} // i
		//printf("\n");

		dst_img.resize(width, height);

		for (uint32_t y = 0; y < height; y++)
		{
			for (uint32_t x = 0; x < width; x++)
			{
				for (uint32_t c = 0; c < 3; c++)
				{
					uint16_t& v16 = half_img[(x + y * width) * 3 + c];

					uint32_t hb = v16 >> 8;
					//uint32_t lb = v16 & 0xFF;

					assert(remap_old_to_new[hb] != -1);
					assert(remap_old_to_new[hb] <= 255);
					assert(remap_new_to_old[remap_old_to_new[hb]] == (int)hb);

					hb = remap_old_to_new[hb];

					//v16 = (uint16_t)((hb << 8) | lb);

					dst_img(x, y)[c] = (uint8_t)hb;
				}
			} // x
		} // y

		return true;
	}

	bool tonemap_image_compressive2(image& dst_img, const imagef& hdr_test_img)
	{
		const uint32_t width = hdr_test_img.get_width();
		const uint32_t height = hdr_test_img.get_height();

		dst_img.resize(width, height);
		dst_img.set_all(color_rgba(0, 0, 0, 255));

		basisu::vector<basist::half_float> half_img(width * 3 * height);
				
		uint32_t low_h = UINT32_MAX, high_h = 0;

		for (uint32_t y = 0; y < height; y++)
		{
			for (uint32_t x = 0; x < width; x++)
			{
				const vec4F& p = hdr_test_img(x, y);

				for (uint32_t i = 0; i < 3; i++)
				{
					float f = p[i];

					if (std::isnan(f) || std::isinf(f))
						f = 0.0f;
					else if (f < 0.0f)
						f = 0.0f;
					else if (f > basist::MAX_HALF_FLOAT)
						f = basist::MAX_HALF_FLOAT;

					uint32_t h = basist::float_to_half(f);

					low_h = minimum(low_h, h);
					high_h = maximum(high_h, h);
					
					half_img[(x + y * width) * 3 + i] = (basist::half_float)h;

				} // i
			} // x
		} // y

		if (low_h == high_h)
			return false;

		for (uint32_t y = 0; y < height; y++)
		{
			for (uint32_t x = 0; x < width; x++)
			{
				for (uint32_t i = 0; i < 3; i++)
				{
					basist::half_float h = half_img[(x + y * width) * 3 + i];
					
					float f = (float)(h - low_h) / (float)(high_h - low_h);

					int iv = basisu::clamp<int>((int)std::round(f * 255.0f), 0, 255);

					dst_img(x, y)[i] = (uint8_t)iv;

				} // i
			} // x
		} // y

		return true;
	}

	bool arith_test()
	{
		basist::arith_fastbits_f32::init();

		fmt_printf("random bit test\n");

		const uint32_t N = 1000;

		// random bit test
		for (uint32_t i = 0; i < N; i++)
		{
			basist::arith::arith_enc enc;
			enc.init(4096);

			{
				basisu::rand r;
				r.seed(i + 1);
				uint32_t num_vals = r.irand(1, 20000);

				for (uint32_t j = 0; j < num_vals; j++)
					enc.put_bit(r.bit());

				enc.flush();
			}

			{
				basisu::rand r;
				r.seed(i + 1);
				uint32_t num_vals = r.irand(1, 20000);

				basist::arith::arith_dec dec;
				dec.init(enc.get_data_buf().get_ptr(), enc.get_data_buf().size());

				for (uint32_t j = 0; j < num_vals; j++)
				{
					uint32_t t = r.bit();

					uint32_t a = dec.get_bit();
					if (t != a)
					{
						fmt_printf("error!");
						return false;
					}
				}
			}
		}

		fmt_printf("Random bit test OK\n");

		fmt_printf("random bits test\n");

		// random bits test
		for (uint32_t i = 0; i < N; i++)
		{
			basist::arith::arith_enc enc;
			enc.init(4096);

			{
				basisu::rand r;
				r.seed(i + 1);
				uint32_t num_vals = r.irand(1, 20000);
				uint32_t num_bits = r.irand(1, 20);

				for (uint32_t j = 0; j < num_vals; j++)
					enc.put_bits(r.urand32() & ((1 << num_bits) - 1), num_bits);

				enc.flush();
			}

			{
				basisu::rand r;
				r.seed(i + 1);
				uint32_t num_vals = r.irand(1, 20000);
				uint32_t num_bits = r.irand(1, 20);

				basist::arith::arith_dec dec;
				dec.init(enc.get_data_buf().get_ptr(), enc.get_data_buf().size());

				for (uint32_t j = 0; j < num_vals; j++)
				{
					uint32_t t = r.urand32() & ((1 << num_bits) - 1);

					uint32_t a = dec.get_bits(num_bits);
					if (t != a)
					{
						fmt_printf("error!");
						return false;
					}
				}
			}
		}

		fmt_printf("Random bits test OK\n");

		fmt_printf("random adaptive bit model test\n");

		// adaptive bit model random test
		for (uint32_t i = 0; i < N; i++)
		{
			basist::arith::arith_enc enc;
			enc.init(4096);

			{
				basisu::rand r;
				r.seed(i + 1);
				uint32_t num_vals = r.irand(1, 20000);

				basist::arith::arith_bit_model bm;
				bm.init();

				for (uint32_t j = 0; j < num_vals; j++)
					enc.encode(r.bit(), bm);

				enc.flush();
			}

			{
				basisu::rand r;
				r.seed(i + 1);
				uint32_t num_vals = r.irand(1, 20000);

				basist::arith::arith_dec dec;
				dec.init(enc.get_data_buf().get_ptr(), enc.get_data_buf().size());

				basist::arith::arith_bit_model bm;
				bm.init();

				for (uint32_t j = 0; j < num_vals; j++)
				{
					uint32_t t = r.bit();

					uint32_t a = dec.decode_bit(bm);
					if (t != a)
					{
						fmt_printf("error!");
						return false;
					}
				}
			}
		}
		fmt_printf("Random adaptive bits test OK\n");

		fmt_printf("random adaptive bit model 0 or 1 run test\n");

		// adaptive bit model 0 or 1 test
		for (uint32_t i = 0; i < N; i++)
		{
			basist::arith::arith_enc enc;
			enc.init(4096);

			{
				basisu::rand r;
				r.seed(i + 1);
				uint32_t num_vals = r.irand(1, 20000);

				basist::arith::arith_bit_model bm;
				bm.init();

				for (uint32_t j = 0; j < num_vals; j++)
					enc.encode(i & 1, bm);

				enc.flush();
			}

			{
				basisu::rand r;
				r.seed(i + 1);
				uint32_t num_vals = r.irand(1, 20000);

				basist::arith::arith_dec dec;
				dec.init(enc.get_data_buf().get_ptr(), enc.get_data_buf().size());

				basist::arith::arith_bit_model bm;
				bm.init();

				for (uint32_t j = 0; j < num_vals; j++)
				{
					uint32_t t = i & 1;

					uint32_t a = dec.decode_bit(bm);
					if (t != a)
					{
						fmt_printf("error!");
						return false;
					}
				}
			}
		}

		fmt_printf("Adaptive bit model 0 or 1 run test OK\n");

		fmt_printf("random adaptive bit model 0 or 1 run 2 test\n");

		// adaptive bit model 0 or 1 run test
		for (uint32_t i = 0; i < N; i++)
		{
			basist::arith::arith_enc enc;
			enc.init(4096);

			{
				basisu::rand r;
				r.seed(i + 1);
				uint32_t num_vals = r.irand(1, 2000);

				basist::arith::arith_bit_model bm;
				bm.init();

				for (uint32_t j = 0; j < num_vals; j++)
				{
					const uint32_t run_len = r.irand(1, 128);
					const uint32_t t = r.bit();
					for (uint32_t k = 0; k < run_len; k++)
						enc.encode(t, bm);
				}

				if (r.frand(0.0f, 1.0f) < .1f)
				{
					for (uint32_t q = 0; q < 1000; q++)
						enc.encode(0, bm);
				}

				enc.flush();
			}

			{
				basisu::rand r;
				r.seed(i + 1);
				uint32_t num_vals = r.irand(1, 2000);

				basist::arith::arith_dec dec;
				dec.init(enc.get_data_buf().get_ptr(), enc.get_data_buf().size());

				basist::arith::arith_bit_model bm;
				bm.init();

				for (uint32_t j = 0; j < num_vals; j++)
				{
					const uint32_t run_len = r.irand(1, 128);
					const uint32_t t = r.bit();

					for (uint32_t k = 0; k < run_len; k++)
					{
						uint32_t a = dec.decode_bit(bm);
						if (a != t)
						{
							fmt_printf("adaptive bit model random run test failed!\n");
							return false;
						}
					}
				}

				if (r.frand(0.0f, 1.0f) < .1f)
				{
					for (uint32_t q = 0; q < 1000; q++)
					{
						uint32_t d = dec.decode_bit(bm);
						if (d != 0)
						{
							fmt_printf("adaptive bit model random run test failed!\n");
							return false;
						}
					}
				}
			}
		}

		fmt_printf("Random data model test\n");

		// random data model test
		for (uint32_t i = 0; i < N; i++)
		{
			basist::arith::arith_enc enc;
			enc.init(4096);

			{
				basisu::rand r;
				r.seed(i + 1);
				const uint32_t num_vals = r.irand(1, 60000);

				uint32_t num_syms = r.irand(2, basist::arith::ArithMaxSyms);

				basist::arith::arith_data_model dm;
				dm.init(num_syms);

				for (uint32_t j = 0; j < num_vals; j++)
					enc.encode(r.irand(0, num_syms - 1), dm);

				enc.flush();
			}

			{
				basisu::rand r;
				r.seed(i + 1);
				uint32_t num_vals = r.irand(1, 60000);

				const uint32_t num_syms = r.irand(2, basist::arith::ArithMaxSyms);

				basist::arith::arith_dec dec;
				dec.init(enc.get_data_buf().get_ptr(), enc.get_data_buf().size());

				basist::arith::arith_data_model dm;
				dm.init(num_syms);

				for (uint32_t j = 0; j < num_vals; j++)
				{
					uint32_t expected = r.irand(0, num_syms - 1);
					uint32_t actual = dec.decode_sym(dm);
					if (actual != expected)
					{
						fmt_printf("adaptive data model random test failed!\n");
						return false;
					}
				}
			}
		}

		fmt_printf("Adaptive data model random test OK\n");

		fmt_printf("Overall OK\n");
		return true;
	}

	static void rasterize_line(image& dst, int xs, int ys, int xe, int ye, int pred, int inc_dec, int e, int e_inc, int e_no_inc, const color_rgba& color)
	{
		int start, end, var;

		if (pred)
		{
			start = ys; end = ye; var = xs;
			for (int i = start; i <= end; i++)
			{
				dst.set_clipped(var, i, color);
				if (e < 0)
					e += e_no_inc;
				else
				{
					var += inc_dec;
					e += e_inc;
				}
			}
		}
		else
		{
			start = xs; end = xe; var = ys;
			for (int i = start; i <= end; i++)
			{
				dst.set_clipped(i, var, color);
				if (e < 0)
					e += e_no_inc;
				else
				{
					var += inc_dec;
					e += e_inc;
				}
			}
		}
	}

	void draw_line(image& dst, int xs, int ys, int xe, int ye, const color_rgba& color)
	{
		if (xs > xe)
		{
			std::swap(xs, xe);
			std::swap(ys, ye);
		}

		int dx = xe - xs, dy = ye - ys;
		if (!dx)
		{
			if (ys > ye)
				std::swap(ys, ye);
			for (int i = ys; i <= ye; i++)
				dst.set_clipped(xs, i, color);
		}
		else if (!dy)
		{
			for (int i = xs; i < xe; i++)
				dst.set_clipped(i, ys, color);
		}
		else if (dy > 0)
		{
			if (dy <= dx)
			{
				int e = 2 * dy - dx, e_no_inc = 2 * dy, e_inc = 2 * (dy - dx);
				rasterize_line(dst, xs, ys, xe, ye, 0, 1, e, e_inc, e_no_inc, color);
			}
			else
			{
				int e = 2 * dx - dy, e_no_inc = 2 * dx, e_inc = 2 * (dx - dy);
				rasterize_line(dst, xs, ys, xe, ye, 1, 1, e, e_inc, e_no_inc, color);
			}
		}
		else
		{
			dy = -dy;
			if (dy <= dx)
			{
				int e = 2 * dy - dx, e_no_inc = 2 * dy, e_inc = 2 * (dy - dx);
				rasterize_line(dst, xs, ys, xe, ye, 0, -1, e, e_inc, e_no_inc, color);
			}
			else
			{
				int e = 2 * dx - dy, e_no_inc = (2 * dx), e_inc = 2 * (dx - dy);
				rasterize_line(dst, xe, ye, xs, ys, 1, -1, e, e_inc, e_no_inc, color);
			}
		}
	}

	// Used for generating random test data
	void draw_circle(image& dst, int cx, int cy, int r, const color_rgba& color)
	{
		assert(r >= 0);
		if (r < 0)
			return;

		int x = r;
		int y = 0;
		int err = 1 - x;

		while (x >= y) 
		{
			dst.set_clipped(cx + x, cy + y, color);
			dst.set_clipped(cx + y, cy + x, color);
			dst.set_clipped(cx - y, cy + x, color);
			dst.set_clipped(cx - x, cy + y, color);
			dst.set_clipped(cx - x, cy - y, color);
			dst.set_clipped(cx - y, cy - x, color);
			dst.set_clipped(cx + y, cy - x, color);
			dst.set_clipped(cx + x, cy - y, color);

			++y;

			if (err < 0) 
			{
				err += 2 * y + 1;
			}
			else 
			{
				--x;
				err += 2 * (y - x) + 1;
			}
		}
	}

	void set_image_alpha(image& img, uint32_t a)
	{
		for (uint32_t y = 0; y < img.get_height(); y++)
			for (uint32_t x = 0; x < img.get_width(); x++)
				img(x, y).a = (uint8_t)a;
	}

	// red=3 subsets, blue=2 subsets, green=mode 6, white=mode 7, purple = 2 plane
	const color_rgba g_bc7_mode_vis_colors[8] =
	{
		color_rgba(190, 0,   0, 255), // 0
		color_rgba(0, 0, 255, 255), // 1
		color_rgba(255, 0, 0, 255), // 2
		color_rgba(0, 0,  130, 255), // 3
		color_rgba(255, 0, 255, 255), // 4 
		color_rgba(190,  0,  190, 255), // 5
		color_rgba(50, 167, 30, 255), // 6
		color_rgba(255,   255,   255, 255)  // 7
	};

	void create_bc7_debug_images(
		uint32_t width, uint32_t height, 
		const void *pBlocks, 
		const char *pFilename_prefix)
	{
		assert(width && height && pBlocks );

		const uint32_t num_bc7_blocks_x = (width + 3) >> 2;
		const uint32_t num_bc7_blocks_y = (height + 3) >> 2;
		const uint32_t total_bc7_blocks = num_bc7_blocks_x * num_bc7_blocks_y;

		image bc7_mode_vis(width, height);

		uint32_t bc7_mode_hist[9] = {};

		uint32_t mode4_index_hist[2] = {};
		uint32_t mode4_rot_hist[4] = {};
		uint32_t mode5_rot_hist[4] = {};

		uint32_t num_2subsets = 0, num_3subsets = 0, num_dp = 0;

		uint32_t total_solid_bc7_blocks = 0;
		uint32_t num_unpack_failures = 0;

		for (uint32_t by = 0; by < num_bc7_blocks_y; by++)
		{
			const uint32_t base_y = by * 4;

			for (uint32_t bx = 0; bx < num_bc7_blocks_x; bx++)
			{
				const uint32_t base_x = bx * 4;
								
				const basist::bc7_block& blk = ((const basist::bc7_block *)pBlocks)[bx + by * num_bc7_blocks_x];

				color_rgba unpacked_pixels[16];
				bool status = basist::bc7u::unpack_bc7(&blk, (basist::color_rgba*)unpacked_pixels);
				if (!status)
					num_unpack_failures++;

				int mode_index = basist::bc7u::determine_bc7_mode(&blk);

				bool is_solid = false;
				
				// assumes our transcoder's analytical BC7 encoder wrote the solid block
				if (mode_index == 5)
				{
					const uint8_t* pBlock_bytes = (const uint8_t *)&blk;
										
					if (pBlock_bytes[0] == 0b00100000)
					{
						static const uint8_t s_tail_bytes[8] = { 0xac, 0xaa, 0xaa, 0xaa, 0, 0, 0, 0 };
						if ((pBlock_bytes[8] & ~3) == (s_tail_bytes[0] & ~3))
						{
							if (memcmp(pBlock_bytes + 9, s_tail_bytes + 1, 7) == 0)
							{
								is_solid = true;
							}
						}
					}
				}

				total_solid_bc7_blocks += is_solid;

				if ((mode_index == 0) || (mode_index == 2))
					num_3subsets++;
				else if ((mode_index == 1) || (mode_index == 3))
					num_2subsets++;

				bc7_mode_hist[mode_index + 1]++;

				if (mode_index == 4)
				{
					num_dp++;
					mode4_index_hist[range_check(basist::bc7u::determine_bc7_mode_4_index_mode(&blk), 0, 1)]++;
					mode4_rot_hist[range_check(basist::bc7u::determine_bc7_mode_4_or_5_rotation(&blk), 0, 3)]++;
				}
				else if (mode_index == 5)
				{
					num_dp++;
					mode5_rot_hist[range_check(basist::bc7u::determine_bc7_mode_4_or_5_rotation(&blk), 0, 3)]++;
				}

				color_rgba c((mode_index < 0) ? g_black_color : g_bc7_mode_vis_colors[mode_index]);

				if (is_solid)
					c.set(64, 0, 64, 255);

				bc7_mode_vis.fill_box(base_x, base_y, 4, 4, c);

			} // bx

		} // by

		fmt_debug_printf("--------- BC7 statistics:\n");
		fmt_debug_printf("\nTotal BC7 unpack failures: {}\n", num_unpack_failures);
		fmt_debug_printf("Total solid blocks: {} {3.2}%\n", total_solid_bc7_blocks, (float)total_solid_bc7_blocks * (float)100.0f / (float)total_bc7_blocks);

		fmt_debug_printf("\nTotal 2-subsets: {} {3.2}%\n", num_2subsets, (float)num_2subsets * 100.0f / (float)total_bc7_blocks);
		fmt_debug_printf("Total 3-subsets: {} {3.2}%\n", num_3subsets, (float)num_3subsets * 100.0f / (float)total_bc7_blocks);
		fmt_debug_printf("Total Dual Plane: {} {3.2}%\n", num_dp, (float)num_dp * 100.0f / (float)total_bc7_blocks);

		fmt_debug_printf("\nBC7 mode histogram:\n");
		for (int i = -1; i <= 7; i++)
		{
			fmt_debug_printf(" {}: {} {3.3}%\n", i, bc7_mode_hist[1 + i], (float)bc7_mode_hist[1 + i] * 100.0f / (float)total_bc7_blocks);
		}

		fmt_debug_printf("\nMode 4 index bit histogram: {} {3.2}%, {} {3.2}%\n",
			mode4_index_hist[0], (float)mode4_index_hist[0] * 100.0f / (float)total_bc7_blocks,
			mode4_index_hist[1], (float)mode4_index_hist[1] * 100.0f / (float)total_bc7_blocks);

		fmt_debug_printf("\nMode 4 rotation histogram:\n");
		for (uint32_t i = 0; i < 4; i++)
		{
			fmt_debug_printf(" {}: {} {3.2}%\n", i, mode4_rot_hist[i], (float)mode4_rot_hist[i] * 100.0f / (float)total_bc7_blocks);
		}

		fmt_debug_printf("\nMode 5 rotation histogram:\n");
		for (uint32_t i = 0; i < 4; i++)
		{
			fmt_debug_printf(" {}: {} {3.2}%\n", i, mode5_rot_hist[i], (float)mode5_rot_hist[i] * 100.0f / (float)total_bc7_blocks);
		}
				
		if (pFilename_prefix)
		{
			std::string mode_vis_filename(std::string(pFilename_prefix) + "_bc7_mode_vis.png");
			save_png(mode_vis_filename, bc7_mode_vis);

			fmt_debug_printf("Wrote BC7 mode visualization to PNG file {}\n", mode_vis_filename);
		}
		
		fmt_debug_printf("--------- End BC7 statistics\n");
		fmt_debug_printf("\n");
	}

	static inline float edge(const vec2F& a, const vec2F& b, const vec2F& pos)
	{
		return (pos[0] - a[0]) * (b[1] - a[1]) - (pos[1] - a[1]) * (b[0] - a[0]);
	}

	void draw_tri2(image& dst, const image* pTex, const tri2& tri, bool alpha_blend)
	{
		assert(dst.get_total_pixels());

		float area = edge(tri.p0, tri.p1, tri.p2);
		if (std::fabs(area) < 1e-6f)
			return;

		const float oo_area = 1.0f / area;

		int minx = (int)std::floor(basisu::minimum(tri.p0[0], tri.p1[0], tri.p2[0] ));
		int miny = (int)std::floor(basisu::minimum(tri.p0[1], tri.p1[1], tri.p2[1] ));

		int maxx = (int)std::ceil(basisu::maximum(tri.p0[0], tri.p1[0], tri.p2[0]));
		int maxy = (int)std::ceil(basisu::maximum(tri.p0[1], tri.p1[1], tri.p2[1]));

		auto clamp8 = [&](float fv) { int v = (int)(fv + .5f); if (v < 0) v = 0; else if (v > 255) v = 255;  return (uint8_t)v; };

		if ((maxx < 0) || (maxy < 0))
			return;
		if ((minx >= (int)dst.get_width()) || (miny >= (int)dst.get_height()))
			return;

		if (minx < 0)
			minx = 0;
		if (maxx >= (int)dst.get_width())
			maxx = dst.get_width() - 1;
		if (miny < 0)
			miny = 0;
		if (maxy >= (int)dst.get_height())
			maxy = dst.get_height() - 1;

		vec4F tex(1.0f);

		for (int y = miny; y <= maxy; ++y)
		{
			assert((y >= 0) && (y < (int)dst.get_height()));

			for (int x = minx; x <= maxx; ++x)
			{
				assert((x >= 0) && (x < (int)dst.get_width()));

				vec2F p{ (float)x + 0.5f, (float)y + 0.5f };

				float w0 = edge(tri.p1, tri.p2, p) * oo_area;
				float w1 = edge(tri.p2, tri.p0, p) * oo_area;
				float w2 = edge(tri.p0, tri.p1, p) * oo_area;

				if ((w0 < 0) || (w1 < 0) || (w2 < 0))
					continue;

				float u = tri.t0[0] * w0 + tri.t1[0] * w1 + tri.t2[0] * w2;
				float v = tri.t0[1] * w0 + tri.t1[1] * w1 + tri.t2[1] * w2;

				if (pTex)
					tex = pTex->get_filtered_vec4F(u * float(pTex->get_width()), v * float(pTex->get_height())) * (1.0f / 255.0f);

				float r = (float)tri.c0.r * w0 + (float)tri.c1.r * w1 + (float)tri.c2.r * w2;
				float g = (float)tri.c0.g * w0 + (float)tri.c1.g * w1 + (float)tri.c2.g * w2;
				float b = (float)tri.c0.b * w0 + (float)tri.c1.b * w1 + (float)tri.c2.b * w2;
				float a = (float)tri.c0.a * w0 + (float)tri.c1.a * w1 + (float)tri.c2.a * w2;

				r *= tex[0];
				g *= tex[1];
				b *= tex[2];
				a *= tex[3];

				if (alpha_blend)
				{
					color_rgba dst_color(dst(x, y));

					const float fa = (float)a * (1.0f / 255.0f);

					r = lerp((float)dst_color[0], r, fa);
					g = lerp((float)dst_color[1], g, fa);
					b = lerp((float)dst_color[2], b, fa);
					a = lerp((float)dst_color[3], a, fa);

					dst(x, y) = color_rgba(clamp8(r), clamp8(g), clamp8(b), clamp8(a));
				}
				else
				{
					dst(x, y) = color_rgba(clamp8(r), clamp8(g), clamp8(b), clamp8(a));
				}

			} // x
		} // y
	}
		
	static inline float eval_rotated_gaussian(float x, float y, float cos_t, float sin_t, float sigma_par, float sigma_perp)
	{
		// Project (x,y) onto the rotated axes
		const float u = cos_t * x + sin_t * y; // parallel to blur direction
		const float v = -sin_t * x + cos_t * y; // perpendicular

		const float inv_par2 = 1.0f / (2.0f * sigma_par * sigma_par);
		const float inv_perp2 = 1.0f / (2.0f * sigma_perp * sigma_perp);

		// Evaluate exp() in double and narrow to float so kernel weights are identically rounded across all libms.
		return det_narrow_f32(std::exp(-static_cast<double>(u * u * inv_par2 + v * v * inv_perp2)));
	}

	DirectionalKernel make_directional_kernel(float angle_deg, float sigma_par, float sigma_perp)
	{
		assert(sigma_par > 0.0f && "sigma_par must be positive");
		assert(sigma_perp > 0.0f && "sigma_perp must be positive");

		// Convert angle to radians; evaluate trig in double then narrow to float for cross-libm determinism.
		const float angle_rad = angle_deg * (3.14159265358979323846f / 180.0f);
		const float cos_t = det_cosf(angle_rad);
		const float sin_t = det_sinf(angle_rad);

		// Determine kernel half-size and total size
		const float sigma_x = sqrtf(sigma_par * sigma_par * cos_t * cos_t + sigma_perp * sigma_perp * sin_t * sin_t);
		const float sigma_y = sqrtf(sigma_par * sigma_par * sin_t * sin_t + sigma_perp * sigma_perp * cos_t * cos_t);
		const float reach = 3.0f * basisu::maximum(sigma_x, sigma_y) + 0.5f;
		int half = maximum(1, static_cast<int>(ceilf(reach)));

		const int size = 2 * half + 1; // always odd
		assert(size >= 3 && "kernel must be at least 3x3");

		DirectionalKernel kernel;
		kernel.m_size = size;
		kernel.m_data.resize(size * size, 0.0f);

		// Fill with un-normalised Gaussian values, accumulate sum for normalisation
		float sum = 0.0f;
		for (int row = 0; row < size; ++row)
		{
			// y offset from kernel centre (positive = downward in image space)
			const float y = static_cast<float>(row - half);

			for (int col = 0; col < size; ++col)
			{
				const float x = static_cast<float>(col - half);
				const float w = eval_rotated_gaussian(x, y, cos_t, sin_t, sigma_par, sigma_perp);
				kernel.m_data[row * size + col] = w;
				sum += w;
			}
		}
				
		assert(sum > 0.0f && "kernel sum is zero - sigma values too small?");
		const float inv_sum = 1.0f / sum;
		for (float& v : kernel.m_data)
			v *= inv_sum;

#if BASISU_DEBUG_CHECKS
		{
			float check = 0.0f;
			for (float v : kernel.m_data) check += v;
			assert(std::abs(check - 1.0f) < 1e-4f && "kernel normalisation failed");
		}
#endif

		return kernel;
	}

	void directional_gaussian_blur(const image& src_img, image& dst_img, float angle_deg, float sigma_par, float sigma_perp)
	{
		assert((sigma_par > 0.0f) && (sigma_perp > 0.0f));

		dst_img.match_dimensions(src_img);

		const int width = src_img.get_width();
		const int height = src_img.get_height();

		DirectionalKernel kernel(make_directional_kernel(angle_deg, sigma_par, sigma_perp));
		const int kernel_size = kernel.m_size;
		const int half_kernel_size = kernel_size >> 1;

		for (int y = 0; y < height; y++)
		{
			for (int x = 0; x < width; x++)
			{
				float sum_r = 0, sum_g = 0, sum_b = 0, sum_a = 0;

				for (int ky = 0; ky < kernel_size; ky++)
				{
					const int sy = clamp(y + (ky - half_kernel_size), 0, height - 1);

					for (int kx = 0; kx < kernel_size; kx++)
					{
						const int sx = clamp(x + (kx - half_kernel_size), 0, width - 1);

						float weight = kernel.m_data[kx + ky * kernel_size];

						const color_rgba& pixel = src_img(sx, sy);

						sum_r += (float)pixel.r * weight;
						sum_g += (float)pixel.g * weight;
						sum_b += (float)pixel.b * weight;
						sum_a += (float)pixel.a * weight;

					} // kx

				} // ky

				color_rgba& dst_pixel = dst_img(x, y);
				dst_pixel.set(basisu::fast_roundf_pos_int(sum_r), basisu::fast_roundf_pos_int(sum_g), basisu::fast_roundf_pos_int(sum_b), basisu::fast_roundf_pos_int(sum_a));

			} // x
		} // y
	}

	// macro sent by CMakeLists.txt file when (TARGET_WASM AND WASM_THREADING)
#if BASISU_WASI_THREADS
	// Default to 8 - seems reasonable.
	static int g_num_wasi_threads = 8;
#else
	static int g_num_wasi_threads = 0;
#endif

	void set_num_wasi_threads(uint32_t num_threads)
	{
#if defined(__wasi__) && !BASISU_WASI_THREADS
		BASISU_NOTE_UNUSED(num_threads);
		g_num_wasi_threads = 0;
#else
		g_num_wasi_threads = num_threads;
#endif
	}

	int get_num_hardware_threads()
	{
#ifdef __wasi__
		int num_threads = g_num_wasi_threads;
#else
		int num_threads = std::thread::hardware_concurrency();
#endif
				
		return num_threads;
	}
		
	bool display_astc_statistics(
		const vector2D<astc_helpers::astc_block>& blocks,
		uint32_t block_width, uint32_t block_height, uint32_t image_width, uint32_t image_height, bool verbose)
	{
		const uint32_t total_block_pixels = block_width * block_height;

		fmt_printf("------- display_astc_statistics:\n");
		fmt_printf("Image dimensions in pixels: {}x{}, blocks: {}x{}\n", image_width, image_height, blocks.get_width(), blocks.get_height());
		fmt_printf("Block dimensions in pixels: {}x{}, {} total pixels\n", block_width, block_height, total_block_pixels);

		fmt_printf("Extra cols/rows to pad image to ASTC block dimensions: {}x{}\n",
			blocks.get_width() * block_width - image_width,
			blocks.get_height() * block_height - image_height);

		// The decoded images are only for the verbose PNG/EXR dumps: skip them for huge images (a legal 32768x32768 file would need 16+ GiB).
		// The blocks are still decoded below (that validates them).
		const bool write_decoded_images = verbose && (((uint64_t)image_width * image_height) <= (8192ULL * 8192ULL));

		image dec_image_srgb, dec_image_linear;
		imagef dec_image_float;
		if (write_decoded_images)
		{
			dec_image_srgb.resize(image_width, image_height);
			dec_image_linear.resize(image_width, image_height);
			dec_image_float.resize(image_width, image_height);
		}

		uint32_t cem_hist[16] = { };
		uint32_t cem_dp_hist[16] = { };
		uint32_t cem_used_bc_hist[16] = { };
		uint32_t total_dp = 0;
		uint32_t cem_ccs_hist[16][4] = { };
		uint32_t cem_part_hist[16][4] = { }; // 1-4 subsets

		uint32_t total_solid_blocks_ldr = 0;
		uint32_t total_solid_blocks_hdr = 0;
		uint32_t total_normal_blocks = 0;

		uint32_t part_hist[4] = { };
		uint32_t used_endpoint_levels_hist[astc_helpers::LAST_VALID_ENDPOINT_ISE_RANGE - astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE + 1] = { };
		uint32_t used_weight_levels_hist[astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE - astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE + 1] = { };

		uint32_t total_unequal_cem_blocks = 0;
		uint32_t total_unequal_cem_blocks_2subsets = 0;
		uint32_t total_unequal_cem_blocks_3subsets = 0;
		uint32_t total_unequal_cem_blocks_4subsets = 0;

		uint32_t highest_part_seed = 0;

		uint32_t total_suboptimal_cem_blocks = 0;
		uint32_t total_unnecessary_suboptimal_cem_blocks = 0;
		uint32_t total_useful_suboptimal_cem_blocks = 0;
		uint32_t total_unrepackable_suboptimal_cem_blocks = 0; // should stay 0: repacking without the flag failed for another reason (a pack/unpack inconsistency)

		int min_weight_grid_width = INT_MAX, min_weight_grid_height = INT_MAX;
		int max_weight_grid_width = 0, max_weight_grid_height = 0;

		uint32_t total_ldr_blocks = 0, total_hdr_blocks = 0;

		basisu::hash_map<uint32_t, uint32_t> weight_grid_histogram;

		basisu::hash_map<uint32_t, uint32_t> part_seed_hash;

		struct log_astc_block_config_cmp_t
		{
			bool operator()(const astc_helpers::log_astc_block& a,
				const astc_helpers::log_astc_block& b) const
			{
				// This only compares the ASTC configuration for equality, NOT the contents.
				if (a.m_error_flag != b.m_error_flag)
					return false;
				if (a.m_error_flag)
					return true;

				if (a.m_grid_width != b.m_grid_width)
					return false;
				if (a.m_grid_height != b.m_grid_height)
					return false;

				if (a.m_solid_color_flag_ldr != b.m_solid_color_flag_ldr)
					return false;
				if (a.m_solid_color_flag_hdr != b.m_solid_color_flag_hdr)
					return false;

				if (a.m_solid_color_flag_ldr || a.m_solid_color_flag_hdr)
					return true;

				if (a.m_dual_plane != b.m_dual_plane)
					return false;
				if (a.m_color_component_selector != b.m_color_component_selector)
					return false;

				if (a.m_num_partitions != b.m_num_partitions)
					return false;
				if (a.m_uses_suboptimal_cem_encoding != b.m_uses_suboptimal_cem_encoding)
					return false;

				if (a.m_endpoint_ise_range != b.m_endpoint_ise_range)
					return false;
				if (a.m_weight_ise_range != b.m_weight_ise_range)
					return false;

				for (uint32_t i = 0; i < a.m_num_partitions; i++)
					if (a.m_color_endpoint_modes[i] != b.m_color_endpoint_modes[i])
						return false;

				return true;
			}
		};

		basisu::hash_map<astc_helpers::log_astc_block, uint32_t, basist::bit_hasher<astc_helpers::log_astc_block>, log_astc_block_config_cmp_t > unique_config_histogram;

		uint32_t total_subsets = 0;

		for (uint32_t by = 0; by < blocks.get_height(); by++)
		{
			for (uint32_t bx = 0; bx < blocks.get_width(); bx++)
			{
				astc_helpers::log_astc_block log_blk;

				if (!astc_helpers::unpack_block(&blocks(bx, by), log_blk, block_width, block_height))
				{
					fmt_error_printf("astc_helpers::unpack_block() failed on block {}x{}\n", bx, by);
					return false;
				}

				if (log_blk.m_error_flag)
				{
					fmt_error_printf("astc_helpers::unpack_block() returned an error flag on block {}x{}\n", bx, by);
					return false;
				}

				if (log_blk.m_uses_suboptimal_cem_encoding)
				{
					total_suboptimal_cem_blocks++;

					astc_helpers::log_astc_block temp_log_blk(log_blk);
					temp_log_blk.m_uses_suboptimal_cem_encoding = false;

					astc_helpers::astc_block temp_phys_block;

					int expected_endpoint_range = -1;

					bool pack_status = astc_helpers::pack_astc_block(temp_phys_block, temp_log_blk, &expected_endpoint_range);

					// If the packing succeeded without the suboptimal CEM encoding, it means the BISE endpoint range didn't change, and it was unnecessary to use the suboptimal CEM encoding in the first place.
					if (pack_status)
					{
						total_unnecessary_suboptimal_cem_blocks++;
					}
					else
					{
						// The endpoint range should have changed, and be valid (unpack only sets the flag when the extra CEM bits are redundant, so this always holds today);
						// the block comes from a file (-peek_astc): count, don't assert.
						if ((expected_endpoint_range != -1) && (expected_endpoint_range != log_blk.m_endpoint_ise_range))
							total_useful_suboptimal_cem_blocks++;
						else
							total_unrepackable_suboptimal_cem_blocks++;
					}
				}

				{
					astc_helpers::log_astc_block scrubbed_log_blk;
					memset(&scrubbed_log_blk, 0, sizeof(scrubbed_log_blk));

					// just record the config, not the contents, so only the config hashes
					scrubbed_log_blk.m_solid_color_flag_ldr = log_blk.m_solid_color_flag_ldr;
					scrubbed_log_blk.m_solid_color_flag_hdr = log_blk.m_solid_color_flag_hdr;
					scrubbed_log_blk.m_dual_plane = log_blk.m_dual_plane;
					scrubbed_log_blk.m_color_component_selector = log_blk.m_color_component_selector;
					scrubbed_log_blk.m_grid_width = log_blk.m_grid_width;
					scrubbed_log_blk.m_grid_height = log_blk.m_grid_height;
					scrubbed_log_blk.m_num_partitions = log_blk.m_num_partitions;
					scrubbed_log_blk.m_uses_suboptimal_cem_encoding = log_blk.m_uses_suboptimal_cem_encoding;
					scrubbed_log_blk.m_color_endpoint_modes[0] = log_blk.m_color_endpoint_modes[0];
					scrubbed_log_blk.m_color_endpoint_modes[1] = log_blk.m_color_endpoint_modes[1];
					scrubbed_log_blk.m_color_endpoint_modes[2] = log_blk.m_color_endpoint_modes[2];
					scrubbed_log_blk.m_color_endpoint_modes[3] = log_blk.m_color_endpoint_modes[3];
					scrubbed_log_blk.m_weight_ise_range = log_blk.m_weight_ise_range;
					scrubbed_log_blk.m_endpoint_ise_range = log_blk.m_endpoint_ise_range;

					auto ins_res(unique_config_histogram.insert(scrubbed_log_blk, 0));
					(ins_res.first)->second = (ins_res.first)->second + 1;
				}

				bool is_hdr = log_blk.m_solid_color_flag_hdr;

				// (total_ldr_blocks/total_hdr_blocks are counted once for every block by the is_hdr classification below.)
				if (log_blk.m_solid_color_flag_ldr)
				{
					total_solid_blocks_ldr++;
				}
				else if (log_blk.m_solid_color_flag_hdr)
				{
					total_solid_blocks_hdr++;
				}
				else
				{
					total_normal_blocks++;

					min_weight_grid_width = minimum<int>(min_weight_grid_width, log_blk.m_grid_width);
					min_weight_grid_height = minimum<int>(min_weight_grid_height, log_blk.m_grid_height);

					max_weight_grid_width = maximum<int>(max_weight_grid_width, log_blk.m_grid_width);
					max_weight_grid_height = maximum<int>(max_weight_grid_height, log_blk.m_grid_height);

					{
						uint32_t weight_grid_hash_key = log_blk.m_grid_width | (log_blk.m_grid_height << 8);
						auto ins_res(weight_grid_histogram.insert(weight_grid_hash_key, 0));
						(ins_res.first)->second = (ins_res.first)->second + 1;
					}

					if (log_blk.m_dual_plane)
					{
						total_dp++;
						cem_ccs_hist[log_blk.m_color_endpoint_modes[0]][log_blk.m_color_component_selector]++;
					}

					cem_part_hist[log_blk.m_color_endpoint_modes[0]][log_blk.m_num_partitions - 1]++;

					part_hist[log_blk.m_num_partitions - 1]++;

					// For debugging seed packing bugs
					highest_part_seed = basisu::maximum<uint32_t>(highest_part_seed, log_blk.m_partition_id);

					if (log_blk.m_num_partitions > 1)
					{
						auto ins_it = part_seed_hash.insert(log_blk.m_partition_id, 0);
						(ins_it.first)->second = (ins_it.first)->second + 1;
					}

					uint32_t cur_endpoint_ofs = 0;
					bool has_unequal_cems = false;

					total_subsets += log_blk.m_num_partitions;

					for (uint32_t p = 0; p < log_blk.m_num_partitions; p++)
					{
						if (astc_helpers::is_cem_hdr(log_blk.m_color_endpoint_modes[p]))
							is_hdr = true;

						cem_hist[log_blk.m_color_endpoint_modes[p]]++;

						if (log_blk.m_dual_plane)
							cem_dp_hist[log_blk.m_color_endpoint_modes[p]]++;

						if ((p) && (log_blk.m_color_endpoint_modes[p] != log_blk.m_color_endpoint_modes[0]))
						{
							has_unequal_cems = true;
						}

						if (astc_helpers::is_cem_ldr(log_blk.m_color_endpoint_modes[p]))
						{
							bool uses_bc = astc_helpers::used_blue_contraction(log_blk.m_color_endpoint_modes[p], log_blk.m_endpoints + cur_endpoint_ofs, log_blk.m_endpoint_ise_range);

							cem_used_bc_hist[log_blk.m_color_endpoint_modes[p]] += uses_bc;
						}

						cur_endpoint_ofs += astc_helpers::get_num_cem_values(log_blk.m_color_endpoint_modes[p]);
					}

					if (log_blk.m_num_partitions >= 2)
					{
						total_unequal_cem_blocks += has_unequal_cems;

						if (log_blk.m_num_partitions == 2)
							total_unequal_cem_blocks_2subsets += has_unequal_cems;
						else if (log_blk.m_num_partitions == 3)
							total_unequal_cem_blocks_3subsets += has_unequal_cems;
						else if (log_blk.m_num_partitions == 4)
							total_unequal_cem_blocks_4subsets += has_unequal_cems;
					}

					used_weight_levels_hist[open_range_check<int>(log_blk.m_weight_ise_range - astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE, std::size(used_weight_levels_hist))]++;
					used_endpoint_levels_hist[open_range_check<int>(log_blk.m_endpoint_ise_range - astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE, std::size(used_endpoint_levels_hist))]++;
				}

				if (is_hdr)
				{
					total_hdr_blocks++;
				}
				else
				{
					total_ldr_blocks++;

					color_rgba block_pixels[astc_helpers::MAX_BLOCK_PIXELS];

					// sRGB8 decode profile unpack
					bool status = astc_helpers::decode_block(log_blk, block_pixels, block_width, block_height, astc_helpers::cDecodeModeSRGB8);
					if (!status)
					{
						fmt_error_printf("astc_helpers::decode_block() failed on block {}x{}\n", bx, by);
						return false;
					}

					if (write_decoded_images)
						dec_image_srgb.set_block_clipped(block_pixels, bx * block_width, by * block_height, block_width, block_height);

					// linear8 decode profile unpack
					status = astc_helpers::decode_block(log_blk, block_pixels, block_width, block_height, astc_helpers::cDecodeModeLDR8);
					if (!status)
					{
						fmt_error_printf("astc_helpers::decode_block() failed on block {}x{}\n", bx, by);
						return false;
					}

					if (write_decoded_images)
						dec_image_linear.set_block_clipped(block_pixels, bx * block_width, by * block_height, block_width, block_height);
				}

				// half float unpack
				{
					basist::half_float block_pixels_half[astc_helpers::MAX_BLOCK_PIXELS][4];

					bool status = astc_helpers::decode_block(log_blk, block_pixels_half, block_width, block_height, astc_helpers::cDecodeModeHDR16);
					if (!status)
					{
						fmt_error_printf("astc_helpers::decode_block() failed on block {}x{}\n", bx, by);
						return false;
					}

					if (write_decoded_images)
					{
						vec4F block_pixels_float[astc_helpers::MAX_BLOCK_PIXELS];
						for (uint32_t i = 0; i < total_block_pixels; i++)
							for (uint32_t j = 0; j < 4; j++)
								block_pixels_float[i][j] = basist::half_to_float(block_pixels_half[i][j]);

						dec_image_float.set_block_clipped(block_pixels_float, bx * block_width, by * block_height, block_width, block_height);
					}
				}

			} // bx

		} //by

		fmt_printf("Total LDR blocks: {}, total HDR blocks: {}\n", total_ldr_blocks, total_hdr_blocks);

		if (write_decoded_images)
		{
			save_png("astc_decoded_srgb8_ldr.png", dec_image_srgb);
			fmt_printf("Wrote astc_decoded_srgb8_ldr.png\n");

			save_png("astc_decoded_linear8_ldr.png", dec_image_linear);
			fmt_printf("Wrote astc_decoded_linear8_ldr.png\n");

			write_exr("astc_decoded_half.exr", dec_image_float, 4, 0);
			fmt_printf("Wrote astc_decoded_half.exr\n");
		}
		else if (verbose)
		{
			fmt_printf("Decoded images not written (image larger than 8192x8192)\n");
		}

		fmt_printf("\nASTC file statistics:\n");

		const uint32_t total_blocks = (uint32_t)blocks.size();

		fmt_printf("Total blocks: {}, total void extent LDR: {}, total void extent HDR: {}, total normal: {}\n", total_blocks, total_solid_blocks_ldr, total_solid_blocks_hdr, total_normal_blocks);
		fmt_printf("Total dual plane: {} {3.2}%\n", total_dp, total_dp * 100.0f / (float)total_blocks);

		fmt_printf("Total blocks using suboptimal CEM encodings: {} {3.2}%\n", total_suboptimal_cem_blocks, total_suboptimal_cem_blocks * 100.0f / (float)total_blocks);
		fmt_printf("Total blocks using unnecessary suboptimal CEM encodings: {} {3.2}%\n", total_unnecessary_suboptimal_cem_blocks, total_unnecessary_suboptimal_cem_blocks * 100.0f / (float)total_blocks);
		fmt_printf("Total blocks using useful suboptimal CEM encodings: {} {3.2}%\n", total_useful_suboptimal_cem_blocks, total_useful_suboptimal_cem_blocks * 100.0f / (float)total_blocks);
		if (total_unrepackable_suboptimal_cem_blocks)
			fmt_printf("Total blocks using suboptimal CEM encodings that failed to repack without it (unexpected, pack/unpack mismatch): {}\n", total_unrepackable_suboptimal_cem_blocks);

		fmt_printf("Total subsets across all blocks: {}, Avg. subsets per block: {}\n", total_subsets, (float)total_subsets / (float)total_blocks);

		if (total_normal_blocks)
		{
			fmt_printf("Min weight grid usage bounds: {}x{}\n", min_weight_grid_width, min_weight_grid_height);
			fmt_printf("Max weight grid usage bounds: {}x{}\n", max_weight_grid_width, max_weight_grid_height);
		}
		else
		{
			fmt_printf("Min weight grid usage bounds: n/a (no normal blocks)\n");
			fmt_printf("Max weight grid usage bounds: n/a (no normal blocks)\n");
		}

		fmt_printf("\nPartition usage histogram:\n");
		for (uint32_t i = 0; i < 4; i++)
			fmt_printf("{}: {} {3.2}%\n", i + 1, part_hist[i], (float)part_hist[i] * 100.0f / (float)total_blocks);

		fmt_printf("\nCEM usage histogram (percentages relative to total overall subsets used in texture):\n");
		// No subsets at all (e.g. every block is void extent): print 0%, not NaN.
		const float subset_pct_scale = total_subsets ? (100.0f / (float)total_subsets) : 0.0f;
		for (uint32_t i = 0; i < 15; i++)
		{
			fmt_printf("{}: {} {3.2}%, total BC: {} {3.2}%, total DP: {} {3.2}% (R:{} G:{} B:{} A:{}), parts: {} {} {} {})\n", i,
				cem_hist[i], (float)cem_hist[i] * subset_pct_scale,
				cem_used_bc_hist[i], (float)cem_used_bc_hist[i] * subset_pct_scale,
				cem_dp_hist[i], (float)cem_dp_hist[i] * subset_pct_scale,
				cem_ccs_hist[i][0], cem_ccs_hist[i][1], cem_ccs_hist[i][2], cem_ccs_hist[i][3],
				cem_part_hist[i][0], cem_part_hist[i][1], cem_part_hist[i][2], cem_part_hist[i][3]);
		}

		fmt_printf("\nUsed endpoint ISE levels:\n");
		for (uint32_t i = 0; i < std::size(used_endpoint_levels_hist); i++)
			fmt_printf("{} levels: {}\n", astc_helpers::get_ise_levels(astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE + i), used_endpoint_levels_hist[i]);

		fmt_printf("\nUsed weight ISE levels:\n");
		for (uint32_t i = 0; i < std::size(used_weight_levels_hist); i++)
			fmt_printf("{} levels: {}\n", astc_helpers::get_ise_levels(astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE + i), used_weight_levels_hist[i]);

		fmt_printf("\nTotal 2+ subset blocks using unequal CEM's: {} {3.2}%\n", total_unequal_cem_blocks, (float)total_unequal_cem_blocks * 100.0f / (float)total_blocks);
		fmt_printf("Total 2 subset blocks using unequal CEM's: {} {3.2}%\n", total_unequal_cem_blocks_2subsets, (float)total_unequal_cem_blocks_2subsets * 100.0f / (float)total_blocks);
		fmt_printf("Total 3 subset blocks using unequal CEM's: {} {3.2}%\n", total_unequal_cem_blocks_3subsets, (float)total_unequal_cem_blocks_3subsets * 100.0f / (float)total_blocks);
		fmt_printf("Total 4 subset blocks using unequal CEM's: {} {3.2}%\n", total_unequal_cem_blocks_4subsets, (float)total_unequal_cem_blocks_4subsets * 100.0f / (float)total_blocks);

		fmt_printf("\nHighest part ID seed: {}, 0x{0x}\n", highest_part_seed, highest_part_seed);

		fmt_printf("Total used partition seed ID's: {}\n", part_seed_hash.size_u32());
		if (verbose)
		{
			for (auto it = part_seed_hash.begin(); it != part_seed_hash.end(); ++it)
				fmt_printf("  Seed ID {} used {} times\n", it->first, it->second);
		}

		fmt_printf("\nWeight grid usage histogram:\n");

		uint64_vec v;
		for (auto it = weight_grid_histogram.begin(); it != weight_grid_histogram.end(); ++it)
			v.push_back(((uint64_t)it->first << 32) | it->second);

		v.sort();

		for (uint32_t i = 0; i < v.size(); i++)
			fmt_printf("  {}x{}: total blocks {}\n", (v[i] >> 32) & 0xFF, (v[i] >> 40) & 0xFF, v[i] & UINT32_MAX);

		fmt_printf("\nTotal unique ASTC configurations: {}\n", unique_config_histogram.size_u32());

		if (verbose)
		{
			uint32_t config_idx = 0;
			for (auto it = unique_config_histogram.begin(); it != unique_config_histogram.end(); ++it)
			{
				const auto& l = it->first;
				const uint32_t total = it->second;

				fmt_printf("  {}. Used {} {3.2}% times: Solid LDR: {} HDR: {}, Grid: {}x{}, Dual Plane: {}, CCS: {}, NumParts: {}, SuboptimalCEM: {}, CEMS: {} {} {} {}, WeightISERange: {} ({} levels), EndpointISERange: {} ({} levels)\n",
					config_idx, total, float(total) * 100.0f / total_blocks,
					l.m_solid_color_flag_ldr, l.m_solid_color_flag_hdr,
					l.m_grid_width, l.m_grid_height,
					l.m_dual_plane, l.m_color_component_selector,
					l.m_num_partitions, l.m_uses_suboptimal_cem_encoding,
					l.m_color_endpoint_modes[0], l.m_color_endpoint_modes[1], l.m_color_endpoint_modes[2], l.m_color_endpoint_modes[3],
					l.m_weight_ise_range, astc_helpers::get_ise_levels(l.m_weight_ise_range),
					l.m_endpoint_ise_range, astc_helpers::get_ise_levels(l.m_endpoint_ise_range));

				config_idx++;
			}
		}

		fmt_printf("------- display_astc_statistics: OK\n");
		return true;
	}

	bool display_astc_statistics(
		const vector2D<astc_helpers::log_astc_block>& blocks,
		uint32_t block_width, uint32_t block_height, uint32_t image_width, uint32_t image_height, bool verbose)
	{
		vector2D<astc_helpers::astc_block> phys_blocks(blocks.get_width(), blocks.get_height());

		// ugh, but it's just for development/testing
		for (uint32_t y = 0; y < blocks.get_height(); y++)
			for (uint32_t x = 0; x < blocks.get_width(); x++)
				if (!astc_helpers::pack_astc_block(phys_blocks(x, y), blocks(x, y)))
					return false;

		return display_astc_statistics(
			phys_blocks,
			block_width, block_height, image_width, image_height, verbose);
	}

	basisu::vector<convar*>& get_convars()
	{
		static basisu::vector<convar*> s_convars;
		return s_convars;
	}

	void list_convars()
	{
		fmt_printf("{} convars:\n", get_convars().size_u32());

		for (size_t i = 0; i < get_convars().size(); i++)
		{
			const convar* p = get_convars()[i];

			fmt_printf("convar: {} type: {} value: {}\n", p->get_name(), get_convar_type_string(p->get_type()), p->get_val_as_string());
		}
	}

	static convar* find_convar(const std::string& name)
	{
		for (size_t i = 0; i < get_convars().size(); i++)
			if (name == get_convars()[i]->get_name())
				return get_convars()[i];

		return nullptr;
	}

	void print_convar(const std::string& name)
	{
		convar* p = find_convar(name);
		if (!p)
		{
			fmt_printf("error: convar \"{}\" not found\n", name);
			return;
		}
		
		fmt_printf("convar: {} type: {} value: {}\n", name, get_convar_type_string(p->get_type()), p->get_val_as_string());
	}

	void reset_convar(const std::string& name)
	{
		convar* p = find_convar(name);
		if (!p)
		{
			fmt_printf("error: convar \"{}\" not found\n", name);
			return;
		}

		p->reset();

		fmt_printf("OK\n");
	}

	// Dev-only API: reached only through the JS setConvar binding in webgl/transcoder/basis_wrappers.cpp.
	// Uses strict locale-independent parsing and rejects non-finite / out-of-range / non-numeric values.
	void set_convar(const std::string& name, const std::string& val)
	{
		convar* p = find_convar(name);
		if (!p)
		{
			fmt_printf("error: convar \"{}\" not found\n", name);
			return;
		}

		if (!val.size())
		{
			fmt_printf("error: empty value for convar \"{}\"\n", name);
			return;
		}

		if (p->get_type() == cConvarFloat)
		{
			double v = 0.0;
			if (!parse_float_strict(val.c_str(), -(double)FLT_MAX, (double)FLT_MAX, v))
			{
				fmt_printf("error: invalid float value \"{}\" for convar \"{}\"\n", val, name);
				return;
			}
			p->set((float)v);
		}
		else
		{
			int64_t v = 0;
			if (!parse_int_strict(val.c_str(), INT_MIN, INT_MAX, v))
			{
				fmt_printf("error: invalid integer value \"{}\" for convar \"{}\"\n", val, name);
				return;
			}
			p->set((int)v);
		}

		fmt_printf("OK\n");
	}

	bool basis_file_has_malformed_key_values(const void* pData, uint32_t data_size)
	{
		if ((!pData) || (data_size <= sizeof(basist::basis_file_header)))
			return false;

		const basist::basis_file_header* pHeader = static_cast<const basist::basis_file_header*>(pData);
		if (!pHeader->m_extended_file_size)
			return false;

		basist::basisu_transcoder dec;

		// get_total_images() is 0 only if the header fails the quick checks (get_key_values() fails on those too).
		if (!dec.get_total_images(pData, data_size))
			return false;

		basist::key_value_vec key_values;
		return !dec.get_key_values(pData, data_size, key_values);
	}

	bool check_and_dedup_key_values(basist::key_value_vec& key_values, bool sort_keys, std::string& err)
	{
		err.clear();

		// The key for messages: at most 64 bytes (up to its terminator, or all of it if it has none), non-printable bytes (an embedded NUL too) as '?'.
		const auto key_text = [](const basisu::uint8_vec& k) -> std::string
		{
			const size_t n = (k.size() && !k.back()) ? (k.size() - 1) : k.size();
			std::string s;
			for (size_t i = 0; (i < n) && (i < 64); i++)
				s.push_back(((k[i] >= 32) && (k[i] < 127)) ? (char)k[i] : '?');
			if (n > 64)
				s += "...";
			return s;
		};

		for (const basist::key_value& kv : key_values)
		{
			if ((kv.m_key.size() < 2) || (kv.m_key.back() != 0) || memchr(kv.m_key.data(), 0, kv.m_key.size() - 1))
			{
				err = string_format("invalid key/value key \"%s\" (%u bytes): a key must be at least 1 byte followed by its NUL terminator, with no other zero byte",
					key_text(kv.m_key).c_str(), (uint32_t)kv.m_key.size());
				return false;
			}
		}

		const uint32_t n = key_values.size_u32();
		if (n > 1)
		{
			// Sort the entry indices by (key, index) and compare each run of equal keys with its first entry. Each key's only NUL is its last byte
			// (checked above), so strcmp() compares keys exactly.
			basisu::vector<uint32_t> order(n);
			for (uint32_t i = 0; i < n; i++)
				order[i] = i;
			basisu::sort(order.begin(), order.end(), [&key_values](uint32_t a, uint32_t b)
			{
				const int c = strcmp((const char*)key_values[a].m_key.data(), (const char*)key_values[b].m_key.data());
				return (c < 0) || (!c && (a < b));
			});

			basisu::vector<uint8_t> drop(n);		// zero-initialized
			uint32_t num_dropped = 0;
			for (uint32_t i = 1; i < n; i++)
			{
				const basist::key_value& prev = key_values[order[i - 1]];
				const basist::key_value& cur = key_values[order[i]];
				if (strcmp((const char*)prev.m_key.data(), (const char*)cur.m_key.data()) != 0)
					continue;
				// prev is identical to its run's first entry (or it would have failed), so comparing with it compares with the first.
				if ((prev.m_value.size() != cur.m_value.size()) || (cur.m_value.size() && memcmp(prev.m_value.data(), cur.m_value.data(), cur.m_value.size())))
				{
					err = string_format("key/value key \"%s\" appears more than once with different values (%u and %u bytes)", key_text(cur.m_key).c_str(),
						prev.m_value.size_u32(), cur.m_value.size_u32());
					return false;
				}
				drop[order[i]] = 1;
				num_dropped++;
			}

			if (num_dropped)
			{
				basist::key_value_vec kept;
				kept.reserve(n - num_dropped);
				for (uint32_t i = 0; i < n; i++)
					if (!drop[i])
						kept.push_back(key_values[i]);
				key_values.swap(kept);
			}
		}

		if (sort_keys)
			key_values.sort();

		return true;
	}

} // namespace basisu
