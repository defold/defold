// basisu_metrics_fast.cpp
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
// Bitwise-exact (0-ULP on standard IEEE-754 float32 builds) fast LDR PSNR,
// PSNR-HVS, and PSNR-HVS-M implementations.
// Note: placed BEFORE #pragma fp_contract(off) so this tiny probe reflects the
// TU's command-line FP contraction mode (matching untouched basisu_enc.cpp / basisu_transcoder.cpp).
#include <cfloat>
namespace basisu
{
namespace metrics_fast_detail
{
#if !((defined(__i386__) && !defined(__SSE2_MATH__)) || (defined(_M_IX86) && (!defined(_M_IX86_FP) || (_M_IX86_FP < 2))) || (defined(FLT_EVAL_METHOD) && (FLT_EVAL_METHOD == 2)))
#if defined(_MSC_VER) && !defined(__clang__)
	#define BASISU_METRICS_PROBE_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
	#define BASISU_METRICS_PROBE_NOINLINE __attribute__((noinline))
#else
	#define BASISU_METRICS_PROBE_NOINLINE
#endif

	// double 1 +- 2^-52 (exact product = 1 - 2^-104): rounds to 1.0 in BOTH 53-bit IEEE double
	// AND 64-bit x87 extended (FLT_EVAL_METHOD == 2), eliminating -m32 x87 false positives.
	static BASISU_METRICS_PROBE_NOINLINE bool probe_muladd_f64_contracted(double a, double b, double c)
	{
		return (a * b + c) != 0.0;
	}

#if !defined(FLT_EVAL_METHOD) || ((FLT_EVAL_METHOD != 1) && (FLT_EVAL_METHOD != 2))
	// Returns bool (never float, avoiding MSVC x86 cdecl st(0) 53-bit ABI false positive).
	static BASISU_METRICS_PROBE_NOINLINE bool probe_muladd_f32_contracted(float a, float b, float c)
	{
		return (a * b + c) != 0.0f;
	}
#endif

	static BASISU_METRICS_PROBE_NOINLINE bool probe_build_fma_contraction()
	{
		volatile double da = 1.0 + 1.0 / 4503599627370496.0; // 1 + 2^-52
		volatile double db = 1.0 - 1.0 / 4503599627370496.0; // 1 - 2^-52
		volatile double dc = -1.0;
		if (probe_muladd_f64_contracted(da, db, dc))
			return true;
#if !defined(FLT_EVAL_METHOD) || ((FLT_EVAL_METHOD != 1) && (FLT_EVAL_METHOD != 2))
		volatile float fa = 1.0f + 1.0f / 8388608.0f; // 1 + 2^-23
		volatile float fb = 1.0f - 1.0f / 8388608.0f; // 1 - 2^-23
		volatile float fc = -1.0f;
		if (probe_muladd_f32_contracted(fa, fb, fc))
			return true;
#endif
		return false;
	}
#undef BASISU_METRICS_PROBE_NOINLINE
#endif
} // namespace metrics_fast_detail
} // namespace basisu

#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

#include "basisu_metrics_fast.h"
#include "basisu_metrics_fast_simd.h"
#include "basisu_astc_ldr_gencode_cpuid.h"

#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstring>

#if BASISU_METRICS_HAS_SSE41
#include <smmintrin.h>
#endif

#if BASISU_METRICS_HAS_NEON
	#if defined(_MSC_VER) && defined(_M_ARM64) && !defined(__clang__)
		#include <arm64_neon.h>
	#else
		#include <arm_neon.h>
	#endif
#endif

namespace basisu
{
namespace
{
	std::atomic<bool> g_use_fast_metrics_default(BASISU_DEFAULT_USE_FAST_METRICS != 0);
	std::atomic<bool> g_verify_fast_metrics_default(false);

	std::atomic<uint64_t> g_disp_ldr_scalar(0);
	std::atomic<uint64_t> g_disp_ldr_sse41(0);
	std::atomic<uint64_t> g_disp_ldr_avx2(0);
	std::atomic<uint64_t> g_disp_ldr_neon(0);
	std::atomic<uint64_t> g_disp_hvs_scalar(0);
	std::atomic<uint64_t> g_disp_hvs_sse41(0);
	std::atomic<uint64_t> g_disp_hvs_avx2(0);
	std::atomic<uint64_t> g_disp_hvs_neon(0);

	const astcg::cpu_caps& get_cached_hw_caps()
	{
		static const astcg::cpu_caps s_caps = []()
		{
			astcg::cpu_caps caps;
			astcg::detect_cpu_caps(caps);
			return caps;
		}();
		return s_caps;
	}

	// Normative Ponomarenko CSF and masking tables (matching encoder/basisu_enc.cpp:3246-3268).
	static constexpr float s_psnr_hvs_csf[64] =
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

	static constexpr float s_psnr_hvs_mask[64] =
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

	// Compile-time 8x8 DCT + CSF + masking table (zero runtime cosf()/sqrtf() calls in Release).
	static constexpr metrics_fast_detail::psnr_hvs_dct8_tables_pod make_psnr_hvs_dct8_tables()
	{
		metrics_fast_detail::psnr_hvs_dct8_tables_pod tbl = {};
		for (uint32_t u = 0; u < 8u; ++u)
			for (uint32_t x = 0; x < 8u; ++x)
				tbl.m_c[u][x] = basist::astc_ldr_t::dct2f::s_dct8_c[u][x];
		for (uint32_t v = 0; v < 8u; ++v)
			tbl.m_a[v] = basist::astc_ldr_t::dct2f::s_dct8_a[v];
		for (uint32_t i = 0; i < 64u; ++i)
		{
			tbl.m_csf[i] = s_psnr_hvs_csf[i];
			tbl.m_mask[i] = s_psnr_hvs_mask[i];
		}
		return tbl;
	}

	static constexpr metrics_fast_detail::psnr_hvs_dct8_tables_pod s_psnr_hvs_dct8_tables = make_psnr_hvs_dct8_tables();

	static const metrics_fast_detail::psnr_hvs_dct8_tables_pod& get_psnr_hvs_dct8_tables()
	{
#if BASISU_DEBUG_CHECKS
		static const bool s_verified = []() -> bool
		{
			const float pi = 3.14159265358979323846f;
			const float inv_n = 1.0f / 8.0f;
			for (uint32_t v = 0; v < 8u; ++v)
			{
				const float expected_a = (v == 0u) ? sqrtf(inv_n) : sqrtf(2.0f * inv_n);
				BASISU_ASSERT(fabsf(s_psnr_hvs_dct8_tables.m_a[v] - expected_a) <= 1e-6f);
			}
			for (uint32_t u = 0; u < 8u; ++u)
			{
				for (uint32_t x = 0; x < 8u; ++x)
				{
					const float angle = (pi * static_cast<float>((2u * x + 1u) * u)) / 16.0f;
					const float expected_c = basisu::det_cosf(angle);
					BASISU_ASSERT(fabsf(s_psnr_hvs_dct8_tables.m_c[u][x] - expected_c) <= 1e-6f);
				}
			}
			return true;
		}();
		(void)s_verified;
#endif
		return s_psnr_hvs_dct8_tables;
	}

	static inline uint32_t u8_abs_diff(uint32_t a, uint32_t b)
	{
		return (a >= b) ? (a - b) : (b - a);
	}

	static inline uint32_t scalar_luma_601(uint32_t r, uint32_t g, uint32_t b)
	{
		return (19595U * r + 38470U * g + 7471U * b + 32768U) >> 16U;
	}

	static inline uint32_t scalar_luma_709(uint32_t r, uint32_t g, uint32_t b)
	{
		return (13938U * r + 46869U * g + 4729U * b + 32768U) >> 16U;
	}

	// Exact match to get_psnr_hvs_601_y(c): verified 0 mismatches across all 256^3 RGB triples.
	static inline uint8_t fast_psnr_hvs_601_y8(uint8_t r, uint8_t g, uint8_t b)
	{
		const float inv255 = 1.0f / 255.0f;
		const float y = (((16.0f + (65.481f * (float)r) * inv255) + (128.553f * (float)g) * inv255) + (24.966f * (float)b) * inv255);
		return (uint8_t)(int)(y + 0.5f);
	}

	// Exact match to get_psnr_hvs_601_yf(c).
	static inline float fast_psnr_hvs_601_yf(uint8_t r, uint8_t g, uint8_t b)
	{
		const float rf = (float)r, gf = (float)g, bf = (float)b;
		return (((16.0f + (65.481f / 255.0f) * rf) + (128.553f / 255.0f) * gf) + (24.966f / 255.0f) * bf) * (1.0f / 255.0f);
	}

	static inline uint64_t double_bits(double v)
	{
		uint64_t bits = 0;
		memcpy(&bits, &v, sizeof(bits));
		return bits;
	}

	// =========================================================================
	// LDR PSNR Finalization (exact oracle math from encoder/basisu_enc.cpp:3199-3206)
	// =========================================================================

	static void finalize_ldr_image_metrics(
		uint32_t width, uint32_t height,
		uint32_t total_chans, bool avg_comp_error,
		uint64_t sum_abs, uint64_t sum_sq,
		uint64_t sum_a, uint64_t sum_b,
		uint8_t max_diff,
		image_metrics& out)
	{
		out.clear();
		out.m_width = width;
		out.m_height = height;
		out.m_sum_a = sum_a;
		out.m_sum_b = sum_b;
		out.m_max = (double)max_diff;

		double total_values = (double)width * (double)height;
		if (avg_comp_error)
			total_values *= (double)clamp<uint32_t>(total_chans, 1u, 4u);

		const double sum = (double)sum_abs;
		const double sum2 = (double)sum_sq;

		out.m_mean = (float)clamp<double>(sum / total_values, 0.0f, 255.0);
		out.m_mean_squared = (float)clamp<double>(sum2 / total_values, 0.0f, 255.0f * 255.0f);
		out.m_rms = (float)sqrt(out.m_mean_squared);
		out.m_psnr = out.m_rms ? (float)clamp<double>(log10(255.0 / out.m_rms) * 20.0f, 0.0f, 100.0f) : 100.0f;
	}

	static void finalize_ldr_all_metrics(
		uint32_t width, uint32_t height,
		const metrics_fast_detail::ldr_all_accum_pod& acc,
		ldr_image_metrics_all& out)
	{
		// Single channels: R, G, B, A
		finalize_ldr_image_metrics(width, height, 1u, true, acc.m_sum_abs[0], acc.m_sum_sq[0], acc.m_sum_a[0], acc.m_sum_b[0], acc.m_max_diff[0], out.m_r);
		finalize_ldr_image_metrics(width, height, 1u, true, acc.m_sum_abs[1], acc.m_sum_sq[1], acc.m_sum_a[1], acc.m_sum_b[1], acc.m_max_diff[1], out.m_g);
		finalize_ldr_image_metrics(width, height, 1u, true, acc.m_sum_abs[2], acc.m_sum_sq[2], acc.m_sum_a[2], acc.m_sum_b[2], acc.m_max_diff[2], out.m_b);
		finalize_ldr_image_metrics(width, height, 1u, true, acc.m_sum_abs[3], acc.m_sum_sq[3], acc.m_sum_a[3], acc.m_sum_b[3], acc.m_max_diff[3], out.m_a);

		// RG (for BC5 / EAC_RG11 / R8G8)
		const uint64_t rg_abs = acc.m_sum_abs[0] + acc.m_sum_abs[1];
		const uint64_t rg_sq = acc.m_sum_sq[0] + acc.m_sum_sq[1];
		const uint64_t rg_sa = acc.m_sum_a[0] + acc.m_sum_a[1];
		const uint64_t rg_sb = acc.m_sum_b[0] + acc.m_sum_b[1];
		const uint8_t rg_max = maximum(acc.m_max_diff[0], acc.m_max_diff[1]);
		finalize_ldr_image_metrics(width, height, 2u, true, rg_abs, rg_sq, rg_sa, rg_sb, rg_max, out.m_rg);

		// RGB
		const uint64_t rgb_abs = rg_abs + acc.m_sum_abs[2];
		const uint64_t rgb_sq = rg_sq + acc.m_sum_sq[2];
		const uint64_t rgb_sa = rg_sa + acc.m_sum_a[2];
		const uint64_t rgb_sb = rg_sb + acc.m_sum_b[2];
		const uint8_t rgb_max = maximum(rg_max, acc.m_max_diff[2]);
		finalize_ldr_image_metrics(width, height, 3u, true, rgb_abs, rgb_sq, rgb_sa, rgb_sb, rgb_max, out.m_rgb);

		// RGBA
		const uint64_t rgba_abs = rgb_abs + acc.m_sum_abs[3];
		const uint64_t rgba_sq = rgb_sq + acc.m_sum_sq[3];
		const uint64_t rgba_sa = rgb_sa + acc.m_sum_a[3];
		const uint64_t rgba_sb = rgb_sb + acc.m_sum_b[3];
		const uint8_t rgba_max = maximum(rgb_max, acc.m_max_diff[3]);
		finalize_ldr_image_metrics(width, height, 4u, true, rgba_abs, rgba_sq, rgba_sa, rgba_sb, rgba_max, out.m_rgba);

		// Luma Y709 and Y601 (oracle sums R + G + B for m_sum_a / m_sum_b in luma mode!)
		finalize_ldr_image_metrics(width, height, 0u, true, acc.m_sum_abs[4], acc.m_sum_sq[4], rgb_sa, rgb_sb, acc.m_max_diff[4], out.m_y709);
		finalize_ldr_image_metrics(width, height, 0u, true, acc.m_sum_abs[5], acc.m_sum_sq[5], rgb_sa, rgb_sb, acc.m_max_diff[5], out.m_y601);
	}

	// =========================================================================
	// LDR PSNR Kernels: Scalar-Opt, SSE 4.1 (incl. WASM SIMD128), ARM64 NEON
	// =========================================================================

	static void ldr_accum_all_rows_scalar(
		const uint8_t* pA, uint32_t pitch_a_px,
		const uint8_t* pB, uint32_t pitch_b_px,
		uint32_t width, uint32_t y_begin, uint32_t y_end,
		metrics_fast_detail::ldr_all_accum_pod& out)
	{
		memset(&out, 0, sizeof(out));

		uint64_t sum_abs[6] = { 0, 0, 0, 0, 0, 0 };
		uint64_t sum_sq[6] = { 0, 0, 0, 0, 0, 0 };
		uint64_t sum_a[4] = { 0, 0, 0, 0 };
		uint64_t sum_b[4] = { 0, 0, 0, 0 };
		uint32_t max_d[6] = { 0, 0, 0, 0, 0, 0 };

		const size_t stride_a = (size_t)pitch_a_px * 4u;
		const size_t stride_b = (size_t)pitch_b_px * 4u;

		for (uint32_t y = y_begin; y < y_end; ++y)
		{
			const uint8_t* pRowA = pA + (size_t)y * stride_a;
			const uint8_t* pRowB = pB + (size_t)y * stride_b;

			for (uint32_t x = 0; x < width; ++x)
			{
				const uint32_t ar = pRowA[0], ag = pRowA[1], ab = pRowA[2], aa = pRowA[3];
				const uint32_t br = pRowB[0], bg = pRowB[1], bb = pRowB[2], ba = pRowB[3];
				pRowA += 4;
				pRowB += 4;

				sum_a[0] += ar; sum_a[1] += ag; sum_a[2] += ab; sum_a[3] += aa;
				sum_b[0] += br; sum_b[1] += bg; sum_b[2] += bb; sum_b[3] += ba;

				const uint32_t dr = u8_abs_diff(ar, br);
				const uint32_t dg = u8_abs_diff(ag, bg);
				const uint32_t db = u8_abs_diff(ab, bb);
				const uint32_t da = u8_abs_diff(aa, ba);

				sum_abs[0] += dr; sum_sq[0] += (uint64_t)(dr * dr); if (dr > max_d[0]) max_d[0] = dr;
				sum_abs[1] += dg; sum_sq[1] += (uint64_t)(dg * dg); if (dg > max_d[1]) max_d[1] = dg;
				sum_abs[2] += db; sum_sq[2] += (uint64_t)(db * db); if (db > max_d[2]) max_d[2] = db;
				sum_abs[3] += da; sum_sq[3] += (uint64_t)(da * da); if (da > max_d[3]) max_d[3] = da;

				const uint32_t d709 = u8_abs_diff(scalar_luma_709(ar, ag, ab), scalar_luma_709(br, bg, bb));
				sum_abs[4] += d709; sum_sq[4] += (uint64_t)(d709 * d709); if (d709 > max_d[4]) max_d[4] = d709;

				const uint32_t d601 = u8_abs_diff(scalar_luma_601(ar, ag, ab), scalar_luma_601(br, bg, bb));
				sum_abs[5] += d601; sum_sq[5] += (uint64_t)(d601 * d601); if (d601 > max_d[5]) max_d[5] = d601;
			}
		}

		for (uint32_t c = 0; c < 4u; ++c)
		{
			out.m_sum_a[c] = sum_a[c];
			out.m_sum_b[c] = sum_b[c];
		}
		for (uint32_t c = 0; c < 6u; ++c)
		{
			out.m_sum_abs[c] = sum_abs[c];
			out.m_sum_sq[c] = sum_sq[c];
			out.m_max_diff[c] = (uint8_t)max_d[c];
		}
	}

	static void ldr_accum_single_rows_scalar(
		const uint8_t* pA, uint32_t pitch_a_px,
		const uint8_t* pB, uint32_t pitch_b_px,
		uint32_t width, uint32_t y_begin, uint32_t y_end,
		uint32_t first_chan, uint32_t total_chans, bool use_601_luma,
		metrics_fast_detail::ldr_single_accum_pod& out)
	{
		memset(&out, 0, sizeof(out));

		uint64_t sum_abs = 0, sum_sq = 0, sum_a = 0, sum_b = 0;
		uint32_t max_d = 0;

		const size_t stride_a = (size_t)pitch_a_px * 4u;
		const size_t stride_b = (size_t)pitch_b_px * 4u;

		for (uint32_t y = y_begin; y < y_end; ++y)
		{
			const uint8_t* pRowA = pA + (size_t)y * stride_a;
			const uint8_t* pRowB = pB + (size_t)y * stride_b;

			if (total_chans)
			{
				for (uint32_t x = 0; x < width; ++x)
				{
					for (uint32_t c = 0; c < total_chans; ++c)
					{
						const uint32_t av = pRowA[first_chan + c];
						const uint32_t bv = pRowB[first_chan + c];
						const uint32_t d = u8_abs_diff(av, bv);
						sum_a += av;
						sum_b += bv;
						sum_abs += d;
						sum_sq += (uint64_t)(d * d);
						if (d > max_d) max_d = d;
					}
					pRowA += 4;
					pRowB += 4;
				}
			}
			else if (use_601_luma)
			{
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint32_t ar = pRowA[0], ag = pRowA[1], ab = pRowA[2];
					const uint32_t br = pRowB[0], bg = pRowB[1], bb = pRowB[2];
					pRowA += 4;
					pRowB += 4;
					sum_a += ar + ag + ab;
					sum_b += br + bg + bb;
					const uint32_t d = u8_abs_diff(scalar_luma_601(ar, ag, ab), scalar_luma_601(br, bg, bb));
					sum_abs += d;
					sum_sq += (uint64_t)(d * d);
					if (d > max_d) max_d = d;
				}
			}
			else
			{
				for (uint32_t x = 0; x < width; ++x)
				{
					const uint32_t ar = pRowA[0], ag = pRowA[1], ab = pRowA[2];
					const uint32_t br = pRowB[0], bg = pRowB[1], bb = pRowB[2];
					pRowA += 4;
					pRowB += 4;
					sum_a += ar + ag + ab;
					sum_b += br + bg + bb;
					const uint32_t d = u8_abs_diff(scalar_luma_709(ar, ag, ab), scalar_luma_709(br, bg, bb));
					sum_abs += d;
					sum_sq += (uint64_t)(d * d);
					if (d > max_d) max_d = d;
				}
			}
		}

		out.m_sum_abs = sum_abs;
		out.m_sum_sq = sum_sq;
		out.m_sum_a = sum_a;
		out.m_sum_b = sum_b;
		out.m_max_diff = (uint8_t)max_d;
	}

#if BASISU_METRICS_HAS_SSE41
	static inline uint64_t hsum_u64_sse(__m128i v)
	{
		alignas(16) uint64_t tmp[2];
		_mm_storeu_si128(reinterpret_cast<__m128i*>(tmp), v);
		return tmp[0] + tmp[1];
	}

	static inline uint64_t hsum_u32_sse(__m128i v)
	{
		alignas(16) uint32_t tmp[4];
		_mm_storeu_si128(reinterpret_cast<__m128i*>(tmp), v);
		return (uint64_t)tmp[0] + (uint64_t)tmp[1] + (uint64_t)tmp[2] + (uint64_t)tmp[3];
	}

	static inline uint8_t hmax_u8_sse(__m128i v)
	{
		__m128i m = _mm_max_epu8(v, _mm_srli_si128(v, 8));
		m = _mm_max_epu8(m, _mm_srli_si128(m, 4));
		m = _mm_max_epu8(m, _mm_srli_si128(m, 2));
		m = _mm_max_epu8(m, _mm_srli_si128(m, 1));
		return (uint8_t)_mm_cvtsi128_si32(m);
	}

	static inline void deinterleave_16_rgba_sse(
		const uint8_t* pSrc, const __m128i shuf,
		__m128i& outR, __m128i& outG, __m128i& outB, __m128i& outA)
	{
		const __m128i s0 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pSrc + 0)), shuf);
		const __m128i s1 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pSrc + 16)), shuf);
		const __m128i s2 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pSrc + 32)), shuf);
		const __m128i s3 = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(pSrc + 48)), shuf);

		const __m128i rg01 = _mm_unpacklo_epi32(s0, s1);
		const __m128i ba01 = _mm_unpackhi_epi32(s0, s1);
		const __m128i rg23 = _mm_unpacklo_epi32(s2, s3);
		const __m128i ba23 = _mm_unpackhi_epi32(s2, s3);

		outR = _mm_unpacklo_epi64(rg01, rg23);
		outG = _mm_unpackhi_epi64(rg01, rg23);
		outB = _mm_unpacklo_epi64(ba01, ba23);
		outA = _mm_unpackhi_epi64(ba01, ba23);
	}

	static inline __m128i compute_luma_16_sse(
		__m128i R, __m128i G, __m128i B,
		const __m128i zero, const __m128i coeff_rb, const __m128i coeff_gg, const __m128i round32)
	{
		const __m128i r_lo = _mm_unpacklo_epi8(R, zero);
		const __m128i r_hi = _mm_unpackhi_epi8(R, zero);
		const __m128i g_lo = _mm_unpacklo_epi8(G, zero);
		const __m128i g_hi = _mm_unpackhi_epi8(G, zero);
		const __m128i b_lo = _mm_unpacklo_epi8(B, zero);
		const __m128i b_hi = _mm_unpackhi_epi8(B, zero);

		const __m128i y0 = _mm_srli_epi32(
			_mm_add_epi32(
				_mm_add_epi32(
					_mm_madd_epi16(_mm_unpacklo_epi16(r_lo, b_lo), coeff_rb),
					_mm_madd_epi16(_mm_unpacklo_epi16(g_lo, g_lo), coeff_gg)),
				round32), 16);

		const __m128i y1 = _mm_srli_epi32(
			_mm_add_epi32(
				_mm_add_epi32(
					_mm_madd_epi16(_mm_unpackhi_epi16(r_lo, b_lo), coeff_rb),
					_mm_madd_epi16(_mm_unpackhi_epi16(g_lo, g_lo), coeff_gg)),
				round32), 16);

		const __m128i y2 = _mm_srli_epi32(
			_mm_add_epi32(
				_mm_add_epi32(
					_mm_madd_epi16(_mm_unpacklo_epi16(r_hi, b_hi), coeff_rb),
					_mm_madd_epi16(_mm_unpacklo_epi16(g_hi, g_hi), coeff_gg)),
				round32), 16);

		const __m128i y3 = _mm_srli_epi32(
			_mm_add_epi32(
				_mm_add_epi32(
					_mm_madd_epi16(_mm_unpackhi_epi16(r_hi, b_hi), coeff_rb),
					_mm_madd_epi16(_mm_unpackhi_epi16(g_hi, g_hi), coeff_gg)),
				round32), 16);

		return _mm_packus_epi16(_mm_packus_epi32(y0, y1), _mm_packus_epi32(y2, y3));
	}

	static inline void accum_diff_16_sse(
		__m128i va, __m128i vb, const __m128i zero,
		__m128i& vmax, __m128i& vsum_abs, __m128i& vsum_sq32)
	{
		const __m128i diff = _mm_or_si128(_mm_subs_epu8(va, vb), _mm_subs_epu8(vb, va));
		vmax = _mm_max_epu8(vmax, diff);
		vsum_abs = _mm_add_epi64(vsum_abs, _mm_sad_epu8(diff, zero));
		const __m128i d_lo = _mm_unpacklo_epi8(diff, zero);
		const __m128i d_hi = _mm_unpackhi_epi8(diff, zero);
		vsum_sq32 = _mm_add_epi32(vsum_sq32, _mm_add_epi32(_mm_madd_epi16(d_lo, d_lo), _mm_madd_epi16(d_hi, d_hi)));
	}

	static void ldr_accum_all_rows_sse41(
		const uint8_t* pA, uint32_t pitch_a_px,
		const uint8_t* pB, uint32_t pitch_b_px,
		uint32_t width, uint32_t y_begin, uint32_t y_end,
		metrics_fast_detail::ldr_all_accum_pod& out)
	{
		memset(&out, 0, sizeof(out));

		const __m128i zero = _mm_setzero_si128();
		const __m128i shuf = _mm_setr_epi8(0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
		const __m128i c709_rb = _mm_set1_epi32((4729 << 16) | 13938);
		const __m128i c709_gg = _mm_set1_epi32((23435 << 16) | 23434);
		const __m128i c601_rb = _mm_set1_epi32((7471 << 16) | 19595);
		const __m128i c601_gg = _mm_set1_epi32((19235 << 16) | 19235);
		const __m128i round32 = _mm_set1_epi32(32768);

		__m128i vmax[6], vsum_abs[6], vsum_sq32[6], vsum_a[4], vsum_b[4];
		for (uint32_t c = 0; c < 6u; ++c) { vmax[c] = zero; vsum_abs[c] = zero; vsum_sq32[c] = zero; }
		for (uint32_t c = 0; c < 4u; ++c) { vsum_a[c] = zero; vsum_b[c] = zero; }

		uint64_t sum_sq_u64[6] = { 0, 0, 0, 0, 0, 0 };
		uint32_t sq_chunk_iters = 0;

		auto flush_sq32 = [&]()
		{
			for (uint32_t c = 0; c < 6u; ++c)
			{
				sum_sq_u64[c] += hsum_u32_sse(vsum_sq32[c]);
				vsum_sq32[c] = zero;
			}
			sq_chunk_iters = 0;
		};

		const size_t stride_a = (size_t)pitch_a_px * 4u;
		const size_t stride_b = (size_t)pitch_b_px * 4u;

		for (uint32_t y = y_begin; y < y_end; ++y)
		{
			const uint8_t* pRowA = pA + (size_t)y * stride_a;
			const uint8_t* pRowB = pB + (size_t)y * stride_b;

			uint32_t x = 0;
			for (; x + 16u <= width; x += 16u)
			{
				__m128i aR, aG, aB, aA, bR, bG, bB, bA;
				deinterleave_16_rgba_sse(pRowA + (size_t)x * 4u, shuf, aR, aG, aB, aA);
				deinterleave_16_rgba_sse(pRowB + (size_t)x * 4u, shuf, bR, bG, bB, bA);

				vsum_a[0] = _mm_add_epi64(vsum_a[0], _mm_sad_epu8(aR, zero));
				vsum_a[1] = _mm_add_epi64(vsum_a[1], _mm_sad_epu8(aG, zero));
				vsum_a[2] = _mm_add_epi64(vsum_a[2], _mm_sad_epu8(aB, zero));
				vsum_a[3] = _mm_add_epi64(vsum_a[3], _mm_sad_epu8(aA, zero));

				vsum_b[0] = _mm_add_epi64(vsum_b[0], _mm_sad_epu8(bR, zero));
				vsum_b[1] = _mm_add_epi64(vsum_b[1], _mm_sad_epu8(bG, zero));
				vsum_b[2] = _mm_add_epi64(vsum_b[2], _mm_sad_epu8(bB, zero));
				vsum_b[3] = _mm_add_epi64(vsum_b[3], _mm_sad_epu8(bA, zero));

				accum_diff_16_sse(aR, bR, zero, vmax[0], vsum_abs[0], vsum_sq32[0]);
				accum_diff_16_sse(aG, bG, zero, vmax[1], vsum_abs[1], vsum_sq32[1]);
				accum_diff_16_sse(aB, bB, zero, vmax[2], vsum_abs[2], vsum_sq32[2]);
				accum_diff_16_sse(aA, bA, zero, vmax[3], vsum_abs[3], vsum_sq32[3]);

				const __m128i aY709 = compute_luma_16_sse(aR, aG, aB, zero, c709_rb, c709_gg, round32);
				const __m128i bY709 = compute_luma_16_sse(bR, bG, bB, zero, c709_rb, c709_gg, round32);
				accum_diff_16_sse(aY709, bY709, zero, vmax[4], vsum_abs[4], vsum_sq32[4]);

				const __m128i aY601 = compute_luma_16_sse(aR, aG, aB, zero, c601_rb, c601_gg, round32);
				const __m128i bY601 = compute_luma_16_sse(bR, bG, bB, zero, c601_rb, c601_gg, round32);
				accum_diff_16_sse(aY601, bY601, zero, vmax[5], vsum_abs[5], vsum_sq32[5]);

				// Flush <= 256 iterations (= 4096 pixels) unconditionally
				if (++sq_chunk_iters == 256u)
					flush_sq32();
			}

			for (; x < width; ++x)
			{
				const uint8_t* pa = pRowA + (size_t)x * 4u;
				const uint8_t* pb = pRowB + (size_t)x * 4u;
				for (uint32_t c = 0; c < 4u; ++c)
				{
					const uint32_t av = pa[c], bv = pb[c];
					const uint32_t d = u8_abs_diff(av, bv);
					out.m_sum_a[c] += av;
					out.m_sum_b[c] += bv;
					out.m_sum_abs[c] += d;
					out.m_sum_sq[c] += (uint64_t)(d * d);
					if ((uint8_t)d > out.m_max_diff[c]) out.m_max_diff[c] = (uint8_t)d;
				}
				const uint32_t d709 = u8_abs_diff(scalar_luma_709(pa[0], pa[1], pa[2]), scalar_luma_709(pb[0], pb[1], pb[2]));
				out.m_sum_abs[4] += d709; out.m_sum_sq[4] += (uint64_t)(d709 * d709);
				if ((uint8_t)d709 > out.m_max_diff[4]) out.m_max_diff[4] = (uint8_t)d709;

				const uint32_t d601 = u8_abs_diff(scalar_luma_601(pa[0], pa[1], pa[2]), scalar_luma_601(pb[0], pb[1], pb[2]));
				out.m_sum_abs[5] += d601; out.m_sum_sq[5] += (uint64_t)(d601 * d601);
				if ((uint8_t)d601 > out.m_max_diff[5]) out.m_max_diff[5] = (uint8_t)d601;
			}
		}

		if (sq_chunk_iters)
			flush_sq32();

		for (uint32_t c = 0; c < 4u; ++c)
		{
			out.m_sum_a[c] += hsum_u64_sse(vsum_a[c]);
			out.m_sum_b[c] += hsum_u64_sse(vsum_b[c]);
		}
		for (uint32_t c = 0; c < 6u; ++c)
		{
			out.m_sum_abs[c] += hsum_u64_sse(vsum_abs[c]);
			out.m_sum_sq[c] += sum_sq_u64[c];
			const uint8_t m = hmax_u8_sse(vmax[c]);
			if (m > out.m_max_diff[c]) out.m_max_diff[c] = m;
		}
	}

	static void ldr_accum_single_rows_sse41(
		const uint8_t* pA, uint32_t pitch_a_px,
		const uint8_t* pB, uint32_t pitch_b_px,
		uint32_t width, uint32_t y_begin, uint32_t y_end,
		uint32_t first_chan, uint32_t total_chans, bool use_601_luma,
		metrics_fast_detail::ldr_single_accum_pod& out)
	{
		memset(&out, 0, sizeof(out));

		const __m128i zero = _mm_setzero_si128();
		const __m128i shuf = _mm_setr_epi8(0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15);
		const __m128i coeff_rb = use_601_luma ? _mm_set1_epi32((7471 << 16) | 19595) : _mm_set1_epi32((4729 << 16) | 13938);
		const __m128i coeff_gg = use_601_luma ? _mm_set1_epi32((19235 << 16) | 19235) : _mm_set1_epi32((23435 << 16) | 23434);
		const __m128i round32 = _mm_set1_epi32(32768);

		__m128i vmax = zero, vsum_abs = zero, vsum_sq32 = zero, vsum_a = zero, vsum_b = zero;
		uint64_t sum_sq_u64 = 0;
		uint32_t sq_chunk_iters = 0;

		auto flush_sq32 = [&]()
		{
			sum_sq_u64 += hsum_u32_sse(vsum_sq32);
			vsum_sq32 = zero;
			sq_chunk_iters = 0;
		};

		const size_t stride_a = (size_t)pitch_a_px * 4u;
		const size_t stride_b = (size_t)pitch_b_px * 4u;

		for (uint32_t y = y_begin; y < y_end; ++y)
		{
			const uint8_t* pRowA = pA + (size_t)y * stride_a;
			const uint8_t* pRowB = pB + (size_t)y * stride_b;

			uint32_t x = 0;
			for (; x + 16u <= width; x += 16u)
			{
				__m128i aCh[4], bCh[4];
				deinterleave_16_rgba_sse(pRowA + (size_t)x * 4u, shuf, aCh[0], aCh[1], aCh[2], aCh[3]);
				deinterleave_16_rgba_sse(pRowB + (size_t)x * 4u, shuf, bCh[0], bCh[1], bCh[2], bCh[3]);

				if (total_chans)
				{
					for (uint32_t c = 0; c < total_chans; ++c)
					{
						const uint32_t ch = first_chan + c;
						vsum_a = _mm_add_epi64(vsum_a, _mm_sad_epu8(aCh[ch], zero));
						vsum_b = _mm_add_epi64(vsum_b, _mm_sad_epu8(bCh[ch], zero));
						accum_diff_16_sse(aCh[ch], bCh[ch], zero, vmax, vsum_abs, vsum_sq32);
					}
				}
				else
				{
					for (uint32_t c = 0; c < 3u; ++c)
					{
						vsum_a = _mm_add_epi64(vsum_a, _mm_sad_epu8(aCh[c], zero));
						vsum_b = _mm_add_epi64(vsum_b, _mm_sad_epu8(bCh[c], zero));
					}
					const __m128i aY = compute_luma_16_sse(aCh[0], aCh[1], aCh[2], zero, coeff_rb, coeff_gg, round32);
					const __m128i bY = compute_luma_16_sse(bCh[0], bCh[1], bCh[2], zero, coeff_rb, coeff_gg, round32);
					accum_diff_16_sse(aY, bY, zero, vmax, vsum_abs, vsum_sq32);
				}

				if (++sq_chunk_iters == 64u)
					flush_sq32();
			}

			for (; x < width; ++x)
			{
				const uint8_t* pa = pRowA + (size_t)x * 4u;
				const uint8_t* pb = pRowB + (size_t)x * 4u;
				if (total_chans)
				{
					for (uint32_t c = 0; c < total_chans; ++c)
					{
						const uint32_t av = pa[first_chan + c], bv = pb[first_chan + c];
						const uint32_t d = u8_abs_diff(av, bv);
						out.m_sum_a += av;
						out.m_sum_b += bv;
						out.m_sum_abs += d;
						out.m_sum_sq += (uint64_t)(d * d);
						if ((uint8_t)d > out.m_max_diff) out.m_max_diff = (uint8_t)d;
					}
				}
				else
				{
					for (uint32_t c = 0; c < 3u; ++c)
					{
						out.m_sum_a += pa[c];
						out.m_sum_b += pb[c];
					}
					const uint32_t ay = use_601_luma ? scalar_luma_601(pa[0], pa[1], pa[2]) : scalar_luma_709(pa[0], pa[1], pa[2]);
					const uint32_t by = use_601_luma ? scalar_luma_601(pb[0], pb[1], pb[2]) : scalar_luma_709(pb[0], pb[1], pb[2]);
					const uint32_t d = u8_abs_diff(ay, by);
					out.m_sum_abs += d;
					out.m_sum_sq += (uint64_t)(d * d);
					if ((uint8_t)d > out.m_max_diff) out.m_max_diff = (uint8_t)d;
				}
			}
		}

		if (sq_chunk_iters)
			flush_sq32();

		out.m_sum_a += hsum_u64_sse(vsum_a);
		out.m_sum_b += hsum_u64_sse(vsum_b);
		out.m_sum_abs += hsum_u64_sse(vsum_abs);
		out.m_sum_sq += sum_sq_u64;
		const uint8_t m = hmax_u8_sse(vmax);
		if (m > out.m_max_diff) out.m_max_diff = m;
	}

	struct sse41_f32_traits
	{
		using vec = __m128;
		using mask_t = __m128;
		static constexpr uint32_t kWidth = 4;

		static inline vec zero() { return _mm_setzero_ps(); }
		static inline vec splat(float v) { return _mm_set1_ps(v); }
		static inline vec load(const float* p) { return _mm_loadu_ps(p); }
		static inline void store(float* p, vec v) { _mm_storeu_ps(p, v); }
		static inline vec add(vec a, vec b) { return _mm_add_ps(a, b); }
		static inline vec sub(vec a, vec b) { return _mm_sub_ps(a, b); }
		static inline vec mul(vec a, vec b) { return _mm_mul_ps(a, b); }
		static inline vec div(vec a, vec b) { return _mm_div_ps(a, b); }
		static inline vec sqrt(vec a) { return _mm_sqrt_ps(a); }
		static inline vec abs(vec a) { return _mm_andnot_ps(_mm_set1_ps(-0.0f), a); }
		static inline mask_t cmp_lt(vec a, vec b) { return _mm_cmplt_ps(a, b); }
		static inline mask_t cmp_gt(vec a, vec b) { return _mm_cmpgt_ps(a, b); }
		static inline mask_t cmp_neq(vec a, vec b) { return _mm_cmpneq_ps(a, b); }
		static inline vec select(mask_t m, vec t, vec f) { return _mm_blendv_ps(f, t, m); }
		static inline bool any_true(mask_t m) { return _mm_movemask_ps(m) != 0; }
	};
#endif // BASISU_METRICS_HAS_SSE41

#if BASISU_METRICS_HAS_NEON
	static inline uint64_t hsum_u16_neon(uint16x8_t v)
	{
		const uint32x4_t v32 = vpaddlq_u16(v);
		const uint64x2_t v64 = vpaddlq_u32(v32);
		return vgetq_lane_u64(v64, 0) + vgetq_lane_u64(v64, 1);
	}

	static inline uint64_t hsum_u32_neon(uint32x4_t v)
	{
		const uint64x2_t v64 = vpaddlq_u32(v);
		return vgetq_lane_u64(v64, 0) + vgetq_lane_u64(v64, 1);
	}

	static inline uint8x16_t compute_luma_16_neon(
		uint8x16_t R, uint8x16_t G, uint8x16_t B,
		uint16_t cR, uint16_t cG, uint16_t cB)
	{
		const uint32x4_t round32 = vdupq_n_u32(32768u);

		const uint16x8_t r_lo = vmovl_u8(vget_low_u8(R));
		const uint16x8_t g_lo = vmovl_u8(vget_low_u8(G));
		const uint16x8_t b_lo = vmovl_u8(vget_low_u8(B));
		const uint16x8_t r_hi = vmovl_u8(vget_high_u8(R));
		const uint16x8_t g_hi = vmovl_u8(vget_high_u8(G));
		const uint16x8_t b_hi = vmovl_u8(vget_high_u8(B));

		const uint32x4_t y0 = vmlal_n_u16(vmlal_n_u16(vmlal_n_u16(round32, vget_low_u16(r_lo), cR), vget_low_u16(g_lo), cG), vget_low_u16(b_lo), cB);
		const uint32x4_t y1 = vmlal_n_u16(vmlal_n_u16(vmlal_n_u16(round32, vget_high_u16(r_lo), cR), vget_high_u16(g_lo), cG), vget_high_u16(b_lo), cB);
		const uint32x4_t y2 = vmlal_n_u16(vmlal_n_u16(vmlal_n_u16(round32, vget_low_u16(r_hi), cR), vget_low_u16(g_hi), cG), vget_low_u16(b_hi), cB);
		const uint32x4_t y3 = vmlal_n_u16(vmlal_n_u16(vmlal_n_u16(round32, vget_high_u16(r_hi), cR), vget_high_u16(g_hi), cG), vget_high_u16(b_hi), cB);

		const uint16x8_t y01 = vcombine_u16(vshrn_n_u32(y0, 16), vshrn_n_u32(y1, 16));
		const uint16x8_t y23 = vcombine_u16(vshrn_n_u32(y2, 16), vshrn_n_u32(y3, 16));
		return vcombine_u8(vmovn_u16(y01), vmovn_u16(y23));
	}

	static inline void accum_diff_16_neon(
		uint8x16_t va, uint8x16_t vb,
		uint8x16_t& vmax, uint16x8_t& vsum_abs_u16, uint32x4_t& vsum_sq_u32)
	{
		const uint8x16_t diff = vabdq_u8(va, vb);
		vmax = vmaxq_u8(vmax, diff);
		vsum_abs_u16 = vpadalq_u8(vsum_abs_u16, diff);
		// Widen vmull_u8 (max 65025) IMMEDIATELY into uint32x4_t on EVERY iteration!
		const uint16x8_t sq_lo = vmull_u8(vget_low_u8(diff), vget_low_u8(diff));
		const uint16x8_t sq_hi = vmull_u8(vget_high_u8(diff), vget_high_u8(diff));
		vsum_sq_u32 = vpadalq_u16(vsum_sq_u32, sq_lo);
		vsum_sq_u32 = vpadalq_u16(vsum_sq_u32, sq_hi);
	}

	static void ldr_accum_all_rows_neon(
		const uint8_t* pA, uint32_t pitch_a_px,
		const uint8_t* pB, uint32_t pitch_b_px,
		uint32_t width, uint32_t y_begin, uint32_t y_end,
		metrics_fast_detail::ldr_all_accum_pod& out)
	{
		memset(&out, 0, sizeof(out));

		const uint8x16_t z8 = vdupq_n_u8(0);
		const uint16x8_t z16 = vdupq_n_u16(0);
		const uint32x4_t z32 = vdupq_n_u32(0);

		uint8x16_t vmax[6];
		uint16x8_t vsum_abs16[6], vsum_a16[4], vsum_b16[4];
		uint32x4_t vsum_sq32[6];
		for (uint32_t c = 0; c < 6u; ++c) { vmax[c] = z8; vsum_abs16[c] = z16; vsum_sq32[c] = z32; }
		for (uint32_t c = 0; c < 4u; ++c) { vsum_a16[c] = z16; vsum_b16[c] = z16; }

		uint32_t chunk_iters = 0;

		// Flush uint16x8_t (max +510/iter -> 32,640 at 64 iters << 65,535) AND uint32x4_t
		// unconditionally every <= 64 iterations (<= 1024 pixels)!
		auto flush_chunk = [&]()
		{
			for (uint32_t c = 0; c < 4u; ++c)
			{
				out.m_sum_a[c] += hsum_u16_neon(vsum_a16[c]);
				out.m_sum_b[c] += hsum_u16_neon(vsum_b16[c]);
				vsum_a16[c] = z16;
				vsum_b16[c] = z16;
			}
			for (uint32_t c = 0; c < 6u; ++c)
			{
				out.m_sum_abs[c] += hsum_u16_neon(vsum_abs16[c]);
				out.m_sum_sq[c] += hsum_u32_neon(vsum_sq32[c]);
				vsum_abs16[c] = z16;
				vsum_sq32[c] = z32;
			}
			chunk_iters = 0;
		};

		const size_t stride_a = (size_t)pitch_a_px * 4u;
		const size_t stride_b = (size_t)pitch_b_px * 4u;

		for (uint32_t y = y_begin; y < y_end; ++y)
		{
			const uint8_t* pRowA = pA + (size_t)y * stride_a;
			const uint8_t* pRowB = pB + (size_t)y * stride_b;

			uint32_t x = 0;
			for (; x + 16u <= width; x += 16u)
			{
				const uint8x16x4_t a4 = vld4q_u8(pRowA + (size_t)x * 4u);
				const uint8x16x4_t b4 = vld4q_u8(pRowB + (size_t)x * 4u);

				for (uint32_t c = 0; c < 4u; ++c)
				{
					vsum_a16[c] = vpadalq_u8(vsum_a16[c], a4.val[c]);
					vsum_b16[c] = vpadalq_u8(vsum_b16[c], b4.val[c]);
					accum_diff_16_neon(a4.val[c], b4.val[c], vmax[c], vsum_abs16[c], vsum_sq32[c]);
				}

				const uint8x16_t aY709 = compute_luma_16_neon(a4.val[0], a4.val[1], a4.val[2], 13938u, 46869u, 4729u);
				const uint8x16_t bY709 = compute_luma_16_neon(b4.val[0], b4.val[1], b4.val[2], 13938u, 46869u, 4729u);
				accum_diff_16_neon(aY709, bY709, vmax[4], vsum_abs16[4], vsum_sq32[4]);

				const uint8x16_t aY601 = compute_luma_16_neon(a4.val[0], a4.val[1], a4.val[2], 19595u, 38470u, 7471u);
				const uint8x16_t bY601 = compute_luma_16_neon(b4.val[0], b4.val[1], b4.val[2], 19595u, 38470u, 7471u);
				accum_diff_16_neon(aY601, bY601, vmax[5], vsum_abs16[5], vsum_sq32[5]);

				if (++chunk_iters == 64u)
					flush_chunk();
			}

			for (; x < width; ++x)
			{
				const uint8_t* pa = pRowA + (size_t)x * 4u;
				const uint8_t* pb = pRowB + (size_t)x * 4u;
				for (uint32_t c = 0; c < 4u; ++c)
				{
					const uint32_t av = pa[c], bv = pb[c];
					const uint32_t d = u8_abs_diff(av, bv);
					out.m_sum_a[c] += av;
					out.m_sum_b[c] += bv;
					out.m_sum_abs[c] += d;
					out.m_sum_sq[c] += (uint64_t)(d * d);
					if ((uint8_t)d > out.m_max_diff[c]) out.m_max_diff[c] = (uint8_t)d;
				}
				const uint32_t d709 = u8_abs_diff(scalar_luma_709(pa[0], pa[1], pa[2]), scalar_luma_709(pb[0], pb[1], pb[2]));
				out.m_sum_abs[4] += d709; out.m_sum_sq[4] += (uint64_t)(d709 * d709);
				if ((uint8_t)d709 > out.m_max_diff[4]) out.m_max_diff[4] = (uint8_t)d709;

				const uint32_t d601 = u8_abs_diff(scalar_luma_601(pa[0], pa[1], pa[2]), scalar_luma_601(pb[0], pb[1], pb[2]));
				out.m_sum_abs[5] += d601; out.m_sum_sq[5] += (uint64_t)(d601 * d601);
				if ((uint8_t)d601 > out.m_max_diff[5]) out.m_max_diff[5] = (uint8_t)d601;
			}
		}

		if (chunk_iters)
			flush_chunk();

		for (uint32_t c = 0; c < 6u; ++c)
		{
			const uint8_t m = vmaxvq_u8(vmax[c]);
			if (m > out.m_max_diff[c]) out.m_max_diff[c] = m;
		}
	}

	static void ldr_accum_single_rows_neon(
		const uint8_t* pA, uint32_t pitch_a_px,
		const uint8_t* pB, uint32_t pitch_b_px,
		uint32_t width, uint32_t y_begin, uint32_t y_end,
		uint32_t first_chan, uint32_t total_chans, bool use_601_luma,
		metrics_fast_detail::ldr_single_accum_pod& out)
	{
		memset(&out, 0, sizeof(out));

		const uint16x8_t z16 = vdupq_n_u16(0);
		const uint32x4_t z32 = vdupq_n_u32(0);

		uint8x16_t vmax = vdupq_n_u8(0);
		uint16x8_t vsum_abs16 = z16, vsum_a16 = z16, vsum_b16 = z16;
		uint32x4_t vsum_sq32 = z32;
		uint32_t chunk_iters = 0;

		// Max 4 channels per iter -> +2040/iter per uint16_t lane -> flush every <= 16 iterations
		// (16 * 2040 = 32,640 << 65,535; zero uint16_t or uint32_t overflow possible!).
		auto flush_chunk = [&]()
		{
			out.m_sum_a += hsum_u16_neon(vsum_a16);
			out.m_sum_b += hsum_u16_neon(vsum_b16);
			out.m_sum_abs += hsum_u16_neon(vsum_abs16);
			out.m_sum_sq += hsum_u32_neon(vsum_sq32);
			vsum_a16 = z16;
			vsum_b16 = z16;
			vsum_abs16 = z16;
			vsum_sq32 = z32;
			chunk_iters = 0;
		};

		const uint16_t cR = use_601_luma ? 19595u : 13938u;
		const uint16_t cG = use_601_luma ? 38470u : 46869u;
		const uint16_t cB = use_601_luma ? 7471u : 4729u;

		const size_t stride_a = (size_t)pitch_a_px * 4u;
		const size_t stride_b = (size_t)pitch_b_px * 4u;

		for (uint32_t y = y_begin; y < y_end; ++y)
		{
			const uint8_t* pRowA = pA + (size_t)y * stride_a;
			const uint8_t* pRowB = pB + (size_t)y * stride_b;

			uint32_t x = 0;
			for (; x + 16u <= width; x += 16u)
			{
				const uint8x16x4_t a4 = vld4q_u8(pRowA + (size_t)x * 4u);
				const uint8x16x4_t b4 = vld4q_u8(pRowB + (size_t)x * 4u);

				if (total_chans)
				{
					for (uint32_t c = 0; c < total_chans; ++c)
					{
						const uint32_t ch = first_chan + c;
						vsum_a16 = vpadalq_u8(vsum_a16, a4.val[ch]);
						vsum_b16 = vpadalq_u8(vsum_b16, b4.val[ch]);
						accum_diff_16_neon(a4.val[ch], b4.val[ch], vmax, vsum_abs16, vsum_sq32);
					}
				}
				else
				{
					for (uint32_t c = 0; c < 3u; ++c)
					{
						vsum_a16 = vpadalq_u8(vsum_a16, a4.val[c]);
						vsum_b16 = vpadalq_u8(vsum_b16, b4.val[c]);
					}
					const uint8x16_t aY = compute_luma_16_neon(a4.val[0], a4.val[1], a4.val[2], cR, cG, cB);
					const uint8x16_t bY = compute_luma_16_neon(b4.val[0], b4.val[1], b4.val[2], cR, cG, cB);
					accum_diff_16_neon(aY, bY, vmax, vsum_abs16, vsum_sq32);
				}

				if (++chunk_iters == 16u)
					flush_chunk();
			}

			for (; x < width; ++x)
			{
				const uint8_t* pa = pRowA + (size_t)x * 4u;
				const uint8_t* pb = pRowB + (size_t)x * 4u;
				if (total_chans)
				{
					for (uint32_t c = 0; c < total_chans; ++c)
					{
						const uint32_t av = pa[first_chan + c], bv = pb[first_chan + c];
						const uint32_t d = u8_abs_diff(av, bv);
						out.m_sum_a += av;
						out.m_sum_b += bv;
						out.m_sum_abs += d;
						out.m_sum_sq += (uint64_t)(d * d);
						if ((uint8_t)d > out.m_max_diff) out.m_max_diff = (uint8_t)d;
					}
				}
				else
				{
					for (uint32_t c = 0; c < 3u; ++c)
					{
						out.m_sum_a += pa[c];
						out.m_sum_b += pb[c];
					}
					const uint32_t ay = use_601_luma ? scalar_luma_601(pa[0], pa[1], pa[2]) : scalar_luma_709(pa[0], pa[1], pa[2]);
					const uint32_t by = use_601_luma ? scalar_luma_601(pb[0], pb[1], pb[2]) : scalar_luma_709(pb[0], pb[1], pb[2]);
					const uint32_t d = u8_abs_diff(ay, by);
					out.m_sum_abs += d;
					out.m_sum_sq += (uint64_t)(d * d);
					if ((uint8_t)d > out.m_max_diff) out.m_max_diff = (uint8_t)d;
				}
			}
		}

		if (chunk_iters)
			flush_chunk();

		const uint8_t m = vmaxvq_u8(vmax);
		if (m > out.m_max_diff) out.m_max_diff = m;
	}

	struct neon_f32_traits
	{
		using vec = float32x4_t;
		using mask_t = uint32x4_t;
		static constexpr uint32_t kWidth = 4;

		static inline vec zero() { return vdupq_n_f32(0.0f); }
		static inline vec splat(float v) { return vdupq_n_f32(v); }
		static inline vec load(const float* p) { return vld1q_f32(p); }
		static inline void store(float* p, vec v) { vst1q_f32(p, v); }
		static inline vec add(vec a, vec b) { return vaddq_f32(a, b); }
		static inline vec sub(vec a, vec b) { return vsubq_f32(a, b); }
		static inline vec mul(vec a, vec b) { return vmulq_f32(a, b); } // NEVER vfmaq_f32!
		static inline vec div(vec a, vec b) { return vdivq_f32(a, b); } // Exact IEEE-754 fdiv
		static inline vec sqrt(vec a) { return vsqrtq_f32(a); }         // Exact IEEE-754 fsqrt
		static inline vec abs(vec a) { return vabsq_f32(a); }
		static inline mask_t cmp_lt(vec a, vec b) { return vcltq_f32(a, b); }
		static inline mask_t cmp_gt(vec a, vec b) { return vcgtq_f32(a, b); }
		static inline mask_t cmp_neq(vec a, vec b) { return vmvnq_u32(vceqq_f32(a, b)); }
		static inline vec select(mask_t m, vec t, vec f) { return vbslq_f32(m, t, f); }
		static inline bool any_true(mask_t m) { return vmaxvq_u32(m) != 0; }
	};
#endif // BASISU_METRICS_HAS_NEON

	// Include shared W-wide SoA PSNR-HVS/HVS-M kernel body for SSE4.1 & NEON (internal linkage only).
#if BASISU_METRICS_HAS_SSE41 || BASISU_METRICS_HAS_NEON
	#include "basisu_metrics_fast_kernels.inl"
#endif

	// =========================================================================
	// Fast Scalar-Opt PSNR-HVS / PSNR-HVS-M Block Kernel (0-ULP Exact)
	// =========================================================================

	static void psnr_hvs_dct8x8_scalar(
		const float in[64], float out[64],
		const metrics_fast_detail::psnr_hvs_dct8_tables_pod& tbl)
	{
		float work[64];

		for (uint32_t x = 0; x < 8u; ++x)
		{
			const float* pRow = in + x * 8u;
			float* pT = work + x * 8u;
			const float r0 = pRow[0], r1 = pRow[1], r2 = pRow[2], r3 = pRow[3];
			const float r4 = pRow[4], r5 = pRow[5], r6 = pRow[6], r7 = pRow[7];

			for (uint32_t vb = 0; vb < 8u; vb += 4u)
			{
				const float* c0 = tbl.m_c[vb + 0];
				const float* c1 = tbl.m_c[vb + 1];
				const float* c2 = tbl.m_c[vb + 2];
				const float* c3 = tbl.m_c[vb + 3];

				float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, s3 = 0.0f;
				s0 += r0 * c0[0]; s1 += r0 * c1[0]; s2 += r0 * c2[0]; s3 += r0 * c3[0];
				s0 += r1 * c0[1]; s1 += r1 * c1[1]; s2 += r1 * c2[1]; s3 += r1 * c3[1];
				s0 += r2 * c0[2]; s1 += r2 * c1[2]; s2 += r2 * c2[2]; s3 += r2 * c3[2];
				s0 += r3 * c0[3]; s1 += r3 * c1[3]; s2 += r3 * c2[3]; s3 += r3 * c3[3];
				s0 += r4 * c0[4]; s1 += r4 * c1[4]; s2 += r4 * c2[4]; s3 += r4 * c3[4];
				s0 += r5 * c0[5]; s1 += r5 * c1[5]; s2 += r5 * c2[5]; s3 += r5 * c3[5];
				s0 += r6 * c0[6]; s1 += r6 * c1[6]; s2 += r6 * c2[6]; s3 += r6 * c3[6];
				s0 += r7 * c0[7]; s1 += r7 * c1[7]; s2 += r7 * c2[7]; s3 += r7 * c3[7];

				pT[vb + 0] = s0 * tbl.m_a[vb + 0];
				pT[vb + 1] = s1 * tbl.m_a[vb + 1];
				pT[vb + 2] = s2 * tbl.m_a[vb + 2];
				pT[vb + 3] = s3 * tbl.m_a[vb + 3];
			}
		}

		for (uint32_t v = 0; v < 8u; ++v)
		{
			const float w0 = work[0 * 8 + v], w1 = work[1 * 8 + v], w2 = work[2 * 8 + v], w3 = work[3 * 8 + v];
			const float w4 = work[4 * 8 + v], w5 = work[5 * 8 + v], w6 = work[6 * 8 + v], w7 = work[7 * 8 + v];

			for (uint32_t ub = 0; ub < 8u; ub += 4u)
			{
				const float* c0 = tbl.m_c[ub + 0];
				const float* c1 = tbl.m_c[ub + 1];
				const float* c2 = tbl.m_c[ub + 2];
				const float* c3 = tbl.m_c[ub + 3];

				float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, s3 = 0.0f;
				s0 += w0 * c0[0]; s1 += w0 * c1[0]; s2 += w0 * c2[0]; s3 += w0 * c3[0];
				s0 += w1 * c0[1]; s1 += w1 * c1[1]; s2 += w1 * c2[1]; s3 += w1 * c3[1];
				s0 += w2 * c0[2]; s1 += w2 * c1[2]; s2 += w2 * c2[2]; s3 += w2 * c3[2];
				s0 += w3 * c0[3]; s1 += w3 * c1[3]; s2 += w3 * c2[3]; s3 += w3 * c3[3];
				s0 += w4 * c0[4]; s1 += w4 * c1[4]; s2 += w4 * c2[4]; s3 += w4 * c3[4];
				s0 += w5 * c0[5]; s1 += w5 * c1[5]; s2 += w5 * c2[5]; s3 += w5 * c3[5];
				s0 += w6 * c0[6]; s1 += w6 * c1[6]; s2 += w6 * c2[6]; s3 += w6 * c3[6];
				s0 += w7 * c0[7]; s1 += w7 * c1[7]; s2 += w7 * c2[7]; s3 += w7 * c3[7];

				out[(ub + 0) * 8 + v] = s0 * tbl.m_a[ub + 0];
				out[(ub + 1) * 8 + v] = s1 * tbl.m_a[ub + 1];
				out[(ub + 2) * 8 + v] = s2 * tbl.m_a[ub + 2];
				out[(ub + 3) * 8 + v] = s3 * tbl.m_a[ub + 3];
			}
		}
	}

	BASISU_FORCE_INLINE static void psnr_hvs_vari_4x4_scalar(const float blk[64], uint32_t x0, uint32_t y0, float& out_var)
	{
		float mean = 0.0f;
		for (uint32_t y = 0; y < 4u; ++y)
			for (uint32_t x = 0; x < 4u; ++x)
				mean += blk[(y0 + y) * 8u + (x0 + x)];
		mean /= 16.0f;

		float sum_sq = 0.0f;
		for (uint32_t y = 0; y < 4u; ++y)
		{
			for (uint32_t x = 0; x < 4u; ++x)
			{
				const float d = blk[(y0 + y) * 8u + (x0 + x)] - mean;
				sum_sq += d * d;
			}
		}
		out_var = sum_sq * (16.0f / 15.0f);
	}

	static void psnr_hvs_compute_mask_strength_scalar(
		const float blk[64], const float dct[64],
		const metrics_fast_detail::psnr_hvs_dct8_tables_pod& tbl,
		float& out_mask)
	{
		float mask = 0.0f;
		for (uint32_t i = 1u; i < 64u; ++i)
			mask += (dct[i] * dct[i]) * tbl.m_mask[i];

		float mean = 0.0f;
		for (uint32_t i = 0; i < 64u; ++i)
			mean += blk[i];
		mean /= 64.0f;

		float sum_sq = 0.0f;
		for (uint32_t i = 0; i < 64u; ++i)
		{
			const float d = blk[i] - mean;
			sum_sq += d * d;
		}
		float pop = sum_sq * (64.0f / 63.0f);

		if (pop != 0.0f)
		{
			// Return via out-param + force-inline so 32-bit x86 MSVC __cdecl never leaks x87 st(0) precision into qsum / pop!
			float q00 = 0.0f, q40 = 0.0f, q04 = 0.0f, q44 = 0.0f;
			psnr_hvs_vari_4x4_scalar(blk, 0, 0, q00);
			psnr_hvs_vari_4x4_scalar(blk, 4, 0, q40);
			psnr_hvs_vari_4x4_scalar(blk, 0, 4, q04);
			psnr_hvs_vari_4x4_scalar(blk, 4, 4, q44);
			const float qsum = ((q00 + q40) + q04) + q44;
			pop = qsum / pop;
		}

		out_mask = std::sqrt(((mask * pop) * (1.0f / 16.0f)) * (1.0f / 64.0f));
	}

	static void psnr_hvs_process_block_scalar(
		const float a_blk[64], const float b_blk[64],
		const metrics_fast_detail::psnr_hvs_dct8_tables_pod& tbl,
		float hvs_sq_out[64], float hvsm_sq_out[64])
	{
		float a_dct[64], b_dct[64];
		psnr_hvs_dct8x8_scalar(a_blk, a_dct, tbl);
		psnr_hvs_dct8x8_scalar(b_blk, b_dct, tbl);

		float mask_a = 0.0f, mask_b = 0.0f;
		psnr_hvs_compute_mask_strength_scalar(a_blk, a_dct, tbl, mask_a);
		psnr_hvs_compute_mask_strength_scalar(b_blk, b_dct, tbl, mask_b);
		if (mask_b > mask_a)
			mask_a = mask_b;

		// i == 0 (DC)
		{
			const float u = std::fabs(a_dct[0] - b_dct[0]);
			const float w = u * tbl.m_csf[0];
			const float w2 = w * w;
			hvs_sq_out[0] = w2;
			hvsm_sq_out[0] = w2;
		}

		if (mask_a != 0.0f)
		{
			for (uint32_t i = 1u; i < 64u; ++i)
			{
				float u = std::fabs(a_dct[i] - b_dct[i]);
				const float w_hvs = u * tbl.m_csf[i];
				hvs_sq_out[i] = w_hvs * w_hvs;

				const float threshold = mask_a / tbl.m_mask[i];
				if (u < threshold)
					u = 0.0f;
				else
					u = u - threshold;

				const float w_hvsm = u * tbl.m_csf[i];
				hvsm_sq_out[i] = w_hvsm * w_hvsm;
			}
		}
		else
		{
			for (uint32_t i = 1u; i < 64u; ++i)
			{
				const float u = std::fabs(a_dct[i] - b_dct[i]);
				const float w = u * tbl.m_csf[i];
				const float w2 = w * w;
				hvs_sq_out[i] = w2;
				hvsm_sq_out[i] = w2;
			}
		}
	}

	static const float* get_u8_to_f_table()
	{
		static const struct tbl_t
		{
			float v[256];
			tbl_t()
			{
				const float inv255 = 1.0f / 255.0f;
				for (uint32_t i = 0; i < 256u; ++i)
					v[i] = (float)i * inv255;
			}
		} s_t;
		return s_t.v;
	}

	// Extracts a single 8x8 channel block from a and b with independent border clamping
	// and single-channel identical-block skip. Writes strided by `out_stride` (1 for scalar, W for SoA lane).
	// Returns false if all 64 samples are identical (0-ULP exact skip).
	static bool extract_psnr_hvs_block_pair(
		const image& a, const image& b,
		uint32_t bx, uint32_t by,
		int chan,
		float* a_out, float* b_out, uint32_t out_stride = 1u)
	{
		const uint32_t aw = a.get_width(), ah = a.get_height();
		const uint32_t bw = b.get_width(), bh = b.get_height();
		const uint32_t x0 = bx * 8u, y0 = by * 8u;
		const bool interior = (x0 + 8u <= aw) && (x0 + 8u <= bw) && (y0 + 8u <= ah) && (y0 + 8u <= bh);

		const float* u8_to_f = get_u8_to_f_table();

		if ((chan >= 0) && (chan < 4))
		{
			const uint32_t uch = static_cast<uint32_t>(chan);
			uint32_t diff_or = 0;
			if (interior)
			{
				const uint32_t pa = a.get_pitch(), pb = b.get_pitch();
				const color_rgba* pA = a.get_ptr() + (size_t)y0 * pa + x0;
				const color_rgba* pB = b.get_ptr() + (size_t)y0 * pb + x0;
				float* dstA = a_out;
				float* dstB = b_out;
				for (uint32_t y = 0; y < 8u; ++y)
				{
					for (uint32_t x = 0; x < 8u; ++x)
					{
						const uint8_t av = pA[x][uch];
						const uint8_t bv = pB[x][uch];
						diff_or |= (uint32_t)(av ^ bv);
						*dstA = u8_to_f[av]; dstA += out_stride;
						*dstB = u8_to_f[bv]; dstB += out_stride;
					}
					pA += pa;
					pB += pb;
				}
			}
			else
			{
				float* dstA = a_out;
				float* dstB = b_out;
				for (uint32_t y = 0; y < 8u; ++y)
				{
					const uint32_t ay = (y0 + y < ah) ? (y0 + y) : (ah - 1u);
					const uint32_t by_c = (y0 + y < bh) ? (y0 + y) : (bh - 1u);
					const color_rgba* pRowA = a.get_ptr() + (size_t)ay * a.get_pitch();
					const color_rgba* pRowB = b.get_ptr() + (size_t)by_c * b.get_pitch();
					for (uint32_t x = 0; x < 8u; ++x)
					{
						const uint32_t ax = (x0 + x < aw) ? (x0 + x) : (aw - 1u);
						const uint32_t bx_c = (x0 + x < bw) ? (x0 + x) : (bw - 1u);
						const uint8_t av = pRowA[ax][uch];
						const uint8_t bv = pRowB[bx_c][uch];
						diff_or |= (uint32_t)(av ^ bv);
						*dstA = u8_to_f[av]; dstA += out_stride;
						*dstB = u8_to_f[bv]; dstB += out_stride;
					}
				}
			}
			return diff_or != 0u;
		}
		else if (chan == (int)psnr_hvs_channel_use::cUse601Y8Bit)
		{
			uint32_t diff_or = 0;
			if (interior)
			{
				const uint32_t pa = a.get_pitch(), pb = b.get_pitch();
				const color_rgba* pA = a.get_ptr() + (size_t)y0 * pa + x0;
				const color_rgba* pB = b.get_ptr() + (size_t)y0 * pb + x0;
				uint32_t rgb_diff = 0;
				for (uint32_t y = 0; y < 8u; ++y)
				{
					const color_rgba* rA = pA + (size_t)y * pa;
					const color_rgba* rB = pB + (size_t)y * pb;
					for (uint32_t x = 0; x < 8u; ++x)
						rgb_diff |= (uint32_t)(rA[x].r ^ rB[x].r) | (uint32_t)(rA[x].g ^ rB[x].g) | (uint32_t)(rA[x].b ^ rB[x].b);
				}
				if (rgb_diff == 0u)
					return false;

				float* dstA = a_out;
				float* dstB = b_out;
				for (uint32_t y = 0; y < 8u; ++y)
				{
					for (uint32_t x = 0; x < 8u; ++x)
					{
						const uint8_t av = fast_psnr_hvs_601_y8(pA[x][0], pA[x][1], pA[x][2]);
						const uint8_t bv = fast_psnr_hvs_601_y8(pB[x][0], pB[x][1], pB[x][2]);
						diff_or |= (uint32_t)(av ^ bv);
						*dstA = u8_to_f[av]; dstA += out_stride;
						*dstB = u8_to_f[bv]; dstB += out_stride;
					}
					pA += pa;
					pB += pb;
				}
			}
			else
			{
				float* dstA = a_out;
				float* dstB = b_out;
				for (uint32_t y = 0; y < 8u; ++y)
				{
					const uint32_t ay = (y0 + y < ah) ? (y0 + y) : (ah - 1u);
					const uint32_t by_c = (y0 + y < bh) ? (y0 + y) : (bh - 1u);
					const color_rgba* pRowA = a.get_ptr() + (size_t)ay * a.get_pitch();
					const color_rgba* pRowB = b.get_ptr() + (size_t)by_c * b.get_pitch();
					for (uint32_t x = 0; x < 8u; ++x)
					{
						const uint32_t ax = (x0 + x < aw) ? (x0 + x) : (aw - 1u);
						const uint32_t bx_c = (x0 + x < bw) ? (x0 + x) : (bw - 1u);
						const color_rgba& ca = pRowA[ax];
						const color_rgba& cb = pRowB[bx_c];
						const uint8_t av = fast_psnr_hvs_601_y8(ca[0], ca[1], ca[2]);
						const uint8_t bv = fast_psnr_hvs_601_y8(cb[0], cb[1], cb[2]);
						diff_or |= (uint32_t)(av ^ bv);
						*dstA = u8_to_f[av]; dstA += out_stride;
						*dstB = u8_to_f[bv]; dstB += out_stride;
					}
				}
			}
			return diff_or != 0u;
		}
		else // cUse601YFloat (-2)
		{
			bool any_diff = false;
			if (interior)
			{
				const uint32_t pa = a.get_pitch(), pb = b.get_pitch();
				const color_rgba* pA = a.get_ptr() + (size_t)y0 * pa + x0;
				const color_rgba* pB = b.get_ptr() + (size_t)y0 * pb + x0;
				uint32_t rgb_diff = 0;
				for (uint32_t y = 0; y < 8u; ++y)
				{
					const color_rgba* rA = pA + (size_t)y * pa;
					const color_rgba* rB = pB + (size_t)y * pb;
					for (uint32_t x = 0; x < 8u; ++x)
						rgb_diff |= (uint32_t)(rA[x].r ^ rB[x].r) | (uint32_t)(rA[x].g ^ rB[x].g) | (uint32_t)(rA[x].b ^ rB[x].b);
				}
				if (rgb_diff == 0u)
					return false;

				float* dstA = a_out;
				float* dstB = b_out;
				for (uint32_t y = 0; y < 8u; ++y)
				{
					for (uint32_t x = 0; x < 8u; ++x)
					{
						const float av = fast_psnr_hvs_601_yf(pA[x][0], pA[x][1], pA[x][2]);
						const float bv = fast_psnr_hvs_601_yf(pB[x][0], pB[x][1], pB[x][2]);
						if (av != bv) any_diff = true;
						*dstA = av; dstA += out_stride;
						*dstB = bv; dstB += out_stride;
					}
					pA += pa;
					pB += pb;
				}
			}
			else
			{
				float* dstA = a_out;
				float* dstB = b_out;
				for (uint32_t y = 0; y < 8u; ++y)
				{
					const uint32_t ay = (y0 + y < ah) ? (y0 + y) : (ah - 1u);
					const uint32_t by_c = (y0 + y < bh) ? (y0 + y) : (bh - 1u);
					const color_rgba* pRowA = a.get_ptr() + (size_t)ay * a.get_pitch();
					const color_rgba* pRowB = b.get_ptr() + (size_t)by_c * b.get_pitch();
					for (uint32_t x = 0; x < 8u; ++x)
					{
						const uint32_t ax = (x0 + x < aw) ? (x0 + x) : (aw - 1u);
						const uint32_t bx_c = (x0 + x < bw) ? (x0 + x) : (bw - 1u);
						const color_rgba& ca = pRowA[ax];
						const color_rgba& cb = pRowB[bx_c];
						const float av = fast_psnr_hvs_601_yf(ca[0], ca[1], ca[2]);
						const float bv = fast_psnr_hvs_601_yf(cb[0], cb[1], cb[2]);
						if (av != bv) any_diff = true;
						*dstA = av; dstA += out_stride;
						*dstB = bv; dstB += out_stride;
					}
				}
			}
			return any_diff;
		}
	}

	static void psnr_hvs_process_block_rows_st(
		const image& a, const image& b,
		uint32_t num_blocks_x,
		uint32_t by_begin, uint32_t by_end,
		int chan,
		metrics_simd_backend active,
		const metrics_fast_detail::psnr_hvs_dct8_tables_pod& tbl,
		double& sum_hvs, double& sum_hvsm)
	{
		if (active == metrics_simd_backend::cScalar)
		{
			float a_blk[64], b_blk[64], hvs_sq[64], hvsm_sq[64];
			for (uint32_t by = by_begin; by < by_end; ++by)
			{
				for (uint32_t bx = 0; bx < num_blocks_x; ++bx)
				{
					if (!extract_psnr_hvs_block_pair(a, b, bx, by, chan, a_blk, b_blk))
						continue;
					psnr_hvs_process_block_scalar(a_blk, b_blk, tbl, hvs_sq, hvsm_sq);
					for (uint32_t i = 0; i < 64u; ++i)
					{
						sum_hvs += static_cast<double>(hvs_sq[i]);
						sum_hvsm += static_cast<double>(hvsm_sq[i]);
					}
				}
			}
			return;
		}

		// W-wide SoA batching (W=8 for AVX2, W=4 for SSE4.1 / NEON) — extracts directly into SoA lane!
		const uint32_t W = (active == metrics_simd_backend::cAVX2) ? 8u : 4u;
		alignas(32) float a_soa[64 * 8];
		alignas(32) float b_soa[64 * 8];
		alignas(32) float hvs_sq_batch[8 * 64];
		alignas(32) float hvsm_sq_batch[8 * 64];

		uint32_t batch_cnt = 0;

		auto flush_batch = [&]()
		{
			if (batch_cnt == 0u)
				return;

			// Zero-pad unused lanes so they are guaranteed finite (0.0f)
			if (batch_cnt < W)
			{
				for (uint32_t i = 0; i < 64u; ++i)
				{
					for (uint32_t l = batch_cnt; l < W; ++l)
					{
						a_soa[i * W + l] = 0.0f;
						b_soa[i * W + l] = 0.0f;
					}
				}
			}

			bool ran_simd = false;
#if BASISU_METRICS_HAS_AVX2
			if (active == metrics_simd_backend::cAVX2)
			{
				metrics_fast_detail::psnr_hvs_process_batch8_avx2(a_soa, b_soa, batch_cnt, &tbl, hvs_sq_batch, hvsm_sq_batch);
				ran_simd = true;
			}
#endif
#if BASISU_METRICS_HAS_SSE41
			if (!ran_simd && (active == metrics_simd_backend::cSSE41))
			{
				psnr_hvs_process_batch_soa<sse41_f32_traits>(a_soa, b_soa, batch_cnt, tbl, hvs_sq_batch, hvsm_sq_batch);
				ran_simd = true;
			}
#endif
#if BASISU_METRICS_HAS_NEON
			if (!ran_simd && (active == metrics_simd_backend::cNEON))
			{
				psnr_hvs_process_batch_soa<neon_f32_traits>(a_soa, b_soa, batch_cnt, tbl, hvs_sq_batch, hvsm_sq_batch);
				ran_simd = true;
			}
#endif
			if (!ran_simd)
			{
				batch_cnt = 0;
				return;
			}

			// Fold valid lanes in exact raster (by, bx, i) order into double accumulators
			for (uint32_t l = 0; l < batch_cnt; ++l)
			{
				const float* pH = hvs_sq_batch + l * 64u;
				const float* pM = hvsm_sq_batch + l * 64u;
				for (uint32_t i = 0; i < 64u; ++i)
				{
					sum_hvs += static_cast<double>(pH[i]);
					sum_hvsm += static_cast<double>(pM[i]);
				}
			}

			batch_cnt = 0;
		};

		for (uint32_t by = by_begin; by < by_end; ++by)
		{
			for (uint32_t bx = 0; bx < num_blocks_x; ++bx)
			{
				if (!extract_psnr_hvs_block_pair(a, b, bx, by, chan, a_soa + batch_cnt, b_soa + batch_cnt, W))
					continue;
				if (++batch_cnt == W)
				{
					flush_batch();
					batch_cnt = 0;
				}
			}
		}

		flush_batch();
		batch_cnt = 0;
	}

	// Tier-2 strip worker: writes per-block squared errors into pre-allocated chunk buffer
	// so outer thread folds in exact raster (by, bx, i) order for 0-ULP MT identity.
	static void psnr_hvs_process_block_rows_to_buf(
		const image& a, const image& b,
		uint32_t num_blocks_x,
		uint32_t chunk_by_start,
		uint32_t by_begin, uint32_t by_end,
		int chan,
		metrics_simd_backend active,
		const metrics_fast_detail::psnr_hvs_dct8_tables_pod& tbl,
		uint8_t* pNonIdenticalFlags,
		float* pHvsSqBuf,
		float* pHvsmSqBuf)
	{
		if (active == metrics_simd_backend::cScalar)
		{
			float a_blk[64], b_blk[64];
			for (uint32_t by = by_begin; by < by_end; ++by)
			{
				const size_t row_base = (size_t)(by - chunk_by_start) * num_blocks_x;
				for (uint32_t bx = 0; bx < num_blocks_x; ++bx)
				{
					const size_t idx = row_base + bx;
					if (!extract_psnr_hvs_block_pair(a, b, bx, by, chan, a_blk, b_blk))
					{
						pNonIdenticalFlags[idx] = 0;
						continue;
					}
					pNonIdenticalFlags[idx] = 1;
					psnr_hvs_process_block_scalar(a_blk, b_blk, tbl, pHvsSqBuf + idx * 64u, pHvsmSqBuf + idx * 64u);
				}
			}
			return;
		}

		const uint32_t W = (active == metrics_simd_backend::cAVX2) ? 8u : 4u;
		alignas(32) float a_soa[64 * 8];
		alignas(32) float b_soa[64 * 8];
		alignas(32) float hvs_sq_batch[8 * 64];
		alignas(32) float hvsm_sq_batch[8 * 64];
		size_t batch_idx[8];
		uint32_t batch_cnt = 0;

		auto flush_batch = [&]()
		{
			if (batch_cnt == 0u)
				return;

			if (batch_cnt < W)
			{
				for (uint32_t i = 0; i < 64u; ++i)
				{
					for (uint32_t l = batch_cnt; l < W; ++l)
					{
						a_soa[i * W + l] = 0.0f;
						b_soa[i * W + l] = 0.0f;
					}
				}
			}

			bool ran_simd = false;
#if BASISU_METRICS_HAS_AVX2
			if (active == metrics_simd_backend::cAVX2)
			{
				metrics_fast_detail::psnr_hvs_process_batch8_avx2(a_soa, b_soa, batch_cnt, &tbl, hvs_sq_batch, hvsm_sq_batch);
				ran_simd = true;
			}
#endif
#if BASISU_METRICS_HAS_SSE41
			if (!ran_simd && (active == metrics_simd_backend::cSSE41))
			{
				psnr_hvs_process_batch_soa<sse41_f32_traits>(a_soa, b_soa, batch_cnt, tbl, hvs_sq_batch, hvsm_sq_batch);
				ran_simd = true;
			}
#endif
#if BASISU_METRICS_HAS_NEON
			if (!ran_simd && (active == metrics_simd_backend::cNEON))
			{
				psnr_hvs_process_batch_soa<neon_f32_traits>(a_soa, b_soa, batch_cnt, tbl, hvs_sq_batch, hvsm_sq_batch);
				ran_simd = true;
			}
#endif
			if (!ran_simd)
			{
				batch_cnt = 0;
				return;
			}

			for (uint32_t l = 0; l < batch_cnt; ++l)
			{
				const size_t idx = batch_idx[l];
				memcpy(pHvsSqBuf + idx * 64u, hvs_sq_batch + l * 64u, 64u * sizeof(float));
				memcpy(pHvsmSqBuf + idx * 64u, hvsm_sq_batch + l * 64u, 64u * sizeof(float));
			}

			batch_cnt = 0;
		};

		for (uint32_t by = by_begin; by < by_end; ++by)
		{
			const size_t row_base = (size_t)(by - chunk_by_start) * num_blocks_x;
			for (uint32_t bx = 0; bx < num_blocks_x; ++bx)
			{
				const size_t idx = row_base + bx;
				if (!extract_psnr_hvs_block_pair(a, b, bx, by, chan, a_soa + batch_cnt, b_soa + batch_cnt, W))
				{
					pNonIdenticalFlags[idx] = 0;
					continue;
				}
				pNonIdenticalFlags[idx] = 1;
				if (batch_cnt < 8u)
					batch_idx[batch_cnt] = idx;
				if (++batch_cnt == W)
				{
					flush_batch();
					batch_cnt = 0;
				}
			}
		}

		flush_batch();
		batch_cnt = 0;
	}

	static void bump_ldr_dispatch_counter(metrics_simd_backend b)
	{
		switch (b)
		{
			case metrics_simd_backend::cScalar: g_disp_ldr_scalar.fetch_add(1, std::memory_order_relaxed); break;
			case metrics_simd_backend::cSSE41:  g_disp_ldr_sse41.fetch_add(1, std::memory_order_relaxed); break;
			case metrics_simd_backend::cAVX2:   g_disp_ldr_avx2.fetch_add(1, std::memory_order_relaxed); break;
			case metrics_simd_backend::cNEON:   g_disp_ldr_neon.fetch_add(1, std::memory_order_relaxed); break;
			default: break;
		}
	}

	static void bump_hvs_dispatch_counter(metrics_simd_backend b)
	{
		switch (b)
		{
			case metrics_simd_backend::cScalar: g_disp_hvs_scalar.fetch_add(1, std::memory_order_relaxed); break;
			case metrics_simd_backend::cSSE41:  g_disp_hvs_sse41.fetch_add(1, std::memory_order_relaxed); break;
			case metrics_simd_backend::cAVX2:   g_disp_hvs_avx2.fetch_add(1, std::memory_order_relaxed); break;
			case metrics_simd_backend::cNEON:   g_disp_hvs_neon.fetch_add(1, std::memory_order_relaxed); break;
			default: break;
		}
	}

	// Resolves backend request. Returns false (fail-closed) if an explicit non-cAuto backend is unavailable!
	static bool resolve_backend(metrics_simd_backend requested, metrics_simd_backend& out_active)
	{
		if (requested == metrics_simd_backend::cAuto)
		{
			out_active = metrics_get_active_backend();
			return true;
		}
		if (!metrics_is_backend_available(requested))
			return false;
		out_active = requested;
		return true;
	}

	static void run_ldr_all_band(
		const uint8_t* pA, uint32_t pitch_a,
		const uint8_t* pB, uint32_t pitch_b,
		uint32_t width, uint32_t y_begin, uint32_t y_end,
		metrics_simd_backend active,
		metrics_fast_detail::ldr_all_accum_pod& out)
	{
		switch (active)
		{
#if BASISU_METRICS_HAS_AVX2
			case metrics_simd_backend::cAVX2:
				metrics_fast_detail::ldr_accum_all_rows_avx2(pA, pitch_a, pB, pitch_b, width, y_begin, y_end, &out);
				return;
#endif
#if BASISU_METRICS_HAS_SSE41
			case metrics_simd_backend::cSSE41:
				ldr_accum_all_rows_sse41(pA, pitch_a, pB, pitch_b, width, y_begin, y_end, out);
				return;
#endif
#if BASISU_METRICS_HAS_NEON
			case metrics_simd_backend::cNEON:
				ldr_accum_all_rows_neon(pA, pitch_a, pB, pitch_b, width, y_begin, y_end, out);
				return;
#endif
			case metrics_simd_backend::cScalar:
			default:
				ldr_accum_all_rows_scalar(pA, pitch_a, pB, pitch_b, width, y_begin, y_end, out);
				return;
		}
	}

	static void run_ldr_single_band(
		const uint8_t* pA, uint32_t pitch_a,
		const uint8_t* pB, uint32_t pitch_b,
		uint32_t width, uint32_t y_begin, uint32_t y_end,
		uint32_t first_chan, uint32_t total_chans, bool use_601_luma,
		metrics_simd_backend active,
		metrics_fast_detail::ldr_single_accum_pod& out)
	{
		switch (active)
		{
#if BASISU_METRICS_HAS_AVX2
			case metrics_simd_backend::cAVX2:
				metrics_fast_detail::ldr_accum_single_rows_avx2(pA, pitch_a, pB, pitch_b, width, y_begin, y_end, first_chan, total_chans, use_601_luma, &out);
				return;
#endif
#if BASISU_METRICS_HAS_SSE41
			case metrics_simd_backend::cSSE41:
				ldr_accum_single_rows_sse41(pA, pitch_a, pB, pitch_b, width, y_begin, y_end, first_chan, total_chans, use_601_luma, out);
				return;
#endif
#if BASISU_METRICS_HAS_NEON
			case metrics_simd_backend::cNEON:
				ldr_accum_single_rows_neon(pA, pitch_a, pB, pitch_b, width, y_begin, y_end, first_chan, total_chans, use_601_luma, out);
				return;
#endif
			case metrics_simd_backend::cScalar:
			default:
				ldr_accum_single_rows_scalar(pA, pitch_a, pB, pitch_b, width, y_begin, y_end, first_chan, total_chans, use_601_luma, out);
				return;
		}
	}

} // anonymous namespace

	const char* metrics_backend_name(metrics_simd_backend backend)
	{
		switch (backend)
		{
			case metrics_simd_backend::cAuto:   return "Auto";
			case metrics_simd_backend::cScalar: return "Scalar";
			case metrics_simd_backend::cSSE41:
#if defined(__EMSCRIPTEN__) && defined(__wasm_simd128__)
				return "WASM-SIMD128";
#else
				return "SSE4.1";
#endif
			case metrics_simd_backend::cAVX2:   return "AVX2";
			case metrics_simd_backend::cNEON:   return "NEON";
			default:                            return "Unknown";
		}
	}

	bool basisu_get_use_fast_metrics()
	{
		return g_use_fast_metrics_default.load(std::memory_order_relaxed);
	}

	void basisu_set_use_fast_metrics(bool enabled)
	{
		g_use_fast_metrics_default.store(enabled, std::memory_order_relaxed);
	}

	bool basisu_get_verify_fast_metrics()
	{
		return g_verify_fast_metrics_default.load(std::memory_order_relaxed);
	}

	void basisu_set_verify_fast_metrics(bool enabled)
	{
		g_verify_fast_metrics_default.store(enabled, std::memory_order_relaxed);
	}

	bool basisu_resolve_use_fast_metrics(int param_override)
	{
		if (param_override == 0)
			return false;
		if (param_override > 0)
			return true;
		return basisu_get_use_fast_metrics();
	}

	const char* basisu_metrics_engine_tag(int param_override)
	{
		if (!g_library_initialized)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_printf("basisu_metrics_engine_tag: basisu_encoder_init() must be called before using fast metrics APIs!\n");
			return "uninitialized";
		}

		if (!basisu_resolve_use_fast_metrics(param_override))
			return "oracle";

		switch (metrics_get_active_backend())
		{
			case metrics_simd_backend::cScalar: return "fastscalar";
			case metrics_simd_backend::cSSE41:
#if defined(__EMSCRIPTEN__) && defined(__wasm_simd128__)
				return "WASM SIMD";
#else
				return "SSE4.1";
#endif
			case metrics_simd_backend::cAVX2:   return "AVX2";
			case metrics_simd_backend::cNEON:   return "NEON";
			default:                            return "fastscalar";
		}
	}

	bool metrics_is_backend_available(metrics_simd_backend backend)
	{
		if (!g_library_initialized)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_printf("metrics_is_backend_available: basisu_encoder_init() must be called before using fast metrics APIs!\n");
			return false;
		}
		const astcg::cpu_caps& caps = get_cached_hw_caps();
		switch (backend)
		{
			case metrics_simd_backend::cAuto:
			case metrics_simd_backend::cScalar:
				return true;
			case metrics_simd_backend::cSSE41:
#if BASISU_METRICS_HAS_SSE41
				if (!g_use_simd_if_available)
					return false;
				return caps.m_has_sse41 && g_cpu_supports_sse41;
#else
				BASISU_NOTE_UNUSED(caps);
				return false;
#endif
			case metrics_simd_backend::cAVX2:
#if BASISU_METRICS_HAS_AVX2
				if (!g_use_simd_if_available)
					return false;
				return caps.m_has_avx2 && g_cpu_supports_sse41 && g_cpu_supports_avx2;
#else
				BASISU_NOTE_UNUSED(caps);
				return false;
#endif
			case metrics_simd_backend::cNEON:
#if BASISU_METRICS_HAS_NEON
				if (!g_use_simd_if_available)
					return false;
				return caps.m_has_neon;
#else
				BASISU_NOTE_UNUSED(caps);
				return false;
#endif
			default:
				return false;
		}
	}

	metrics_simd_backend metrics_get_active_backend()
	{
		if (!g_library_initialized)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_printf("metrics_get_active_backend: basisu_encoder_init() must be called before using fast metrics APIs!\n");
			return metrics_simd_backend::cScalar;
		}
		if (!g_use_simd_if_available)
			return metrics_simd_backend::cScalar;

#if BASISU_METRICS_HAS_AVX2
		if (metrics_is_backend_available(metrics_simd_backend::cAVX2))
			return metrics_simd_backend::cAVX2;
#endif

#if BASISU_METRICS_HAS_SSE41
		if (metrics_is_backend_available(metrics_simd_backend::cSSE41))
			return metrics_simd_backend::cSSE41;
#endif

#if BASISU_METRICS_HAS_NEON
		if (metrics_is_backend_available(metrics_simd_backend::cNEON))
			return metrics_simd_backend::cNEON;
#endif

		return metrics_simd_backend::cScalar;
	}

	metrics_simd_dispatch_counters metrics_get_simd_dispatch_counters()
	{
		metrics_simd_dispatch_counters c;
		c.m_ldr_scalar = g_disp_ldr_scalar.load(std::memory_order_relaxed);
		c.m_ldr_sse41 = g_disp_ldr_sse41.load(std::memory_order_relaxed);
		c.m_ldr_avx2 = g_disp_ldr_avx2.load(std::memory_order_relaxed);
		c.m_ldr_neon = g_disp_ldr_neon.load(std::memory_order_relaxed);
		c.m_hvs_scalar = g_disp_hvs_scalar.load(std::memory_order_relaxed);
		c.m_hvs_sse41 = g_disp_hvs_sse41.load(std::memory_order_relaxed);
		c.m_hvs_avx2 = g_disp_hvs_avx2.load(std::memory_order_relaxed);
		c.m_hvs_neon = g_disp_hvs_neon.load(std::memory_order_relaxed);
		return c;
	}

	void metrics_reset_simd_dispatch_counters()
	{
		g_disp_ldr_scalar.store(0, std::memory_order_relaxed);
		g_disp_ldr_sse41.store(0, std::memory_order_relaxed);
		g_disp_ldr_avx2.store(0, std::memory_order_relaxed);
		g_disp_ldr_neon.store(0, std::memory_order_relaxed);
		g_disp_hvs_scalar.store(0, std::memory_order_relaxed);
		g_disp_hvs_sse41.store(0, std::memory_order_relaxed);
		g_disp_hvs_avx2.store(0, std::memory_order_relaxed);
		g_disp_hvs_neon.store(0, std::memory_order_relaxed);
	}

	// =========================================================================
	// Public Fast LDR PSNR APIs
	// =========================================================================

	bool calc_ldr_image_metrics_fast_ex(
		const image& a, const image& b,
		uint32_t first_chan, uint32_t total_chans,
		bool avg_comp_error, bool use_601_luma,
		image_metrics& out,
		metrics_simd_backend backend,
		job_pool* pJob_pool)
	{
		out.clear();

		if (!g_library_initialized)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_printf("calc_ldr_image_metrics_fast_ex: basisu_encoder_init() must be called before using fast metrics APIs!\n");
			return false;
		}

		if ((first_chan >= 4u) || (total_chans > 4u - first_chan))
			return false;

		const uint32_t width = minimum(a.get_width(), b.get_width());
		const uint32_t height = minimum(a.get_height(), b.get_height());
		if (!width || !height)
			return false;

		metrics_simd_backend active = metrics_simd_backend::cScalar;
		if (!resolve_backend(backend, active))
			return false;

		bump_ldr_dispatch_counter(active);

		const uint8_t* pA = reinterpret_cast<const uint8_t*>(a.get_ptr());
		const uint8_t* pB = reinterpret_cast<const uint8_t*>(b.get_ptr());
		const uint32_t pitch_a = a.get_pitch();
		const uint32_t pitch_b = b.get_pitch();

		metrics_fast_detail::ldr_single_accum_pod acc;
		memset(&acc, 0, sizeof(acc));

		const uint64_t total_px = (uint64_t)width * (uint64_t)height;
		if (pJob_pool && (pJob_pool->get_total_threads() > 1u) && (total_px >= 65536ULL) && (height >= 4u))
		{
			const uint32_t pool_threads = static_cast<uint32_t>(pJob_pool->get_total_threads());
			const uint32_t num_tasks = minimum<uint32_t>(height, maximum<uint32_t>(pool_threads * 2u, 16u));
			basisu::vector<metrics_fast_detail::ldr_single_accum_pod> band_acc(num_tasks);

			for (uint32_t t = 0; t < num_tasks; ++t)
			{
				const uint32_t y0 = (uint32_t)(((uint64_t)t * height) / num_tasks);
				const uint32_t y1 = (uint32_t)(((uint64_t)(t + 1u) * height) / num_tasks);
				metrics_fast_detail::ldr_single_accum_pod* pDst = &band_acc[t];
				pJob_pool->add_job([=]()
				{
					run_ldr_single_band(pA, pitch_a, pB, pitch_b, width, y0, y1, first_chan, total_chans, use_601_luma, active, *pDst);
				});
			}
			pJob_pool->wait_for_all();

			for (uint32_t t = 0; t < num_tasks; ++t)
			{
				acc.m_sum_abs += band_acc[t].m_sum_abs;
				acc.m_sum_sq += band_acc[t].m_sum_sq;
				acc.m_sum_a += band_acc[t].m_sum_a;
				acc.m_sum_b += band_acc[t].m_sum_b;
				if (band_acc[t].m_max_diff > acc.m_max_diff)
					acc.m_max_diff = band_acc[t].m_max_diff;
			}
		}
		else
		{
			run_ldr_single_band(pA, pitch_a, pB, pitch_b, width, 0u, height, first_chan, total_chans, use_601_luma, active, acc);
		}

		finalize_ldr_image_metrics(width, height, total_chans, avg_comp_error,
			acc.m_sum_abs, acc.m_sum_sq, acc.m_sum_a, acc.m_sum_b, acc.m_max_diff, out);
		return true;
	}

	bool calc_ldr_image_metrics_fast(
		const image& a, const image& b,
		uint32_t first_chan, uint32_t total_chans,
		bool avg_comp_error, bool use_601_luma,
		image_metrics& out,
		job_pool* pJob_pool)
	{
		return calc_ldr_image_metrics_fast_ex(a, b, first_chan, total_chans, avg_comp_error, use_601_luma, out, metrics_simd_backend::cAuto, pJob_pool);
	}

	bool calc_ldr_image_metrics_all_fast_ex(
		const image& a, const image& b,
		ldr_image_metrics_all& out,
		metrics_simd_backend backend,
		job_pool* pJob_pool)
	{
		out.clear();

		if (!g_library_initialized)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_printf("calc_ldr_image_metrics_all_fast_ex: basisu_encoder_init() must be called before using fast metrics APIs!\n");
			return false;
		}

		const uint32_t width = minimum(a.get_width(), b.get_width());
		const uint32_t height = minimum(a.get_height(), b.get_height());
		if (!width || !height)
			return false;

		metrics_simd_backend active = metrics_simd_backend::cScalar;
		if (!resolve_backend(backend, active))
			return false;

		bump_ldr_dispatch_counter(active);

		const uint8_t* pA = reinterpret_cast<const uint8_t*>(a.get_ptr());
		const uint8_t* pB = reinterpret_cast<const uint8_t*>(b.get_ptr());
		const uint32_t pitch_a = a.get_pitch();
		const uint32_t pitch_b = b.get_pitch();

		metrics_fast_detail::ldr_all_accum_pod acc;
		memset(&acc, 0, sizeof(acc));

		const uint64_t total_px = (uint64_t)width * (uint64_t)height;
		if (pJob_pool && (pJob_pool->get_total_threads() > 1u) && (total_px >= 65536ULL) && (height >= 4u))
		{
			const uint32_t pool_threads = static_cast<uint32_t>(pJob_pool->get_total_threads());
			const uint32_t num_tasks = minimum<uint32_t>(height, maximum<uint32_t>(pool_threads * 2u, 16u));
			basisu::vector<metrics_fast_detail::ldr_all_accum_pod> band_acc(num_tasks);

			for (uint32_t t = 0; t < num_tasks; ++t)
			{
				const uint32_t y0 = (uint32_t)(((uint64_t)t * height) / num_tasks);
				const uint32_t y1 = (uint32_t)(((uint64_t)(t + 1u) * height) / num_tasks);
				metrics_fast_detail::ldr_all_accum_pod* pDst = &band_acc[t];
				pJob_pool->add_job([=]()
				{
					run_ldr_all_band(pA, pitch_a, pB, pitch_b, width, y0, y1, active, *pDst);
				});
			}
			pJob_pool->wait_for_all();

			for (uint32_t t = 0; t < num_tasks; ++t)
			{
				for (uint32_t c = 0; c < 4u; ++c)
				{
					acc.m_sum_a[c] += band_acc[t].m_sum_a[c];
					acc.m_sum_b[c] += band_acc[t].m_sum_b[c];
				}
				for (uint32_t c = 0; c < 6u; ++c)
				{
					acc.m_sum_abs[c] += band_acc[t].m_sum_abs[c];
					acc.m_sum_sq[c] += band_acc[t].m_sum_sq[c];
					if (band_acc[t].m_max_diff[c] > acc.m_max_diff[c])
						acc.m_max_diff[c] = band_acc[t].m_max_diff[c];
				}
			}
		}
		else
		{
			run_ldr_all_band(pA, pitch_a, pB, pitch_b, width, 0u, height, active, acc);
		}

		finalize_ldr_all_metrics(width, height, acc, out);
		return true;
	}

	bool calc_ldr_image_metrics_all_fast(
		const image& a, const image& b,
		ldr_image_metrics_all& out,
		job_pool* pJob_pool)
	{
		return calc_ldr_image_metrics_all_fast_ex(a, b, out, metrics_simd_backend::cAuto, pJob_pool);
	}

	// =========================================================================
	// Public Fast PSNR-HVS & PSNR-HVS-M APIs
	// =========================================================================

	bool psnr_hvs_compute_chan_fast_ex(
		const image& a, const image& b,
		int chan,
		psnr_hvs_chan_metrics& res,
		metrics_simd_backend backend,
		job_pool* pJob_pool)
	{
		clear_obj(res);

		if (!g_library_initialized)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_printf("psnr_hvs_compute_chan_fast_ex: basisu_encoder_init() must be called before using fast metrics APIs!\n");
			return false;
		}

		if ((chan != (int)psnr_hvs_channel_use::cUse601Y8Bit) &&
			(chan != (int)psnr_hvs_channel_use::cUse601YFloat) &&
			((chan < 0) || (chan > 3)))
			return false;

		const uint32_t width = minimum(a.get_width(), b.get_width());
		const uint32_t height = minimum(a.get_height(), b.get_height());
		if (!width || !height)
			return false;

		metrics_simd_backend active = metrics_simd_backend::cScalar;
		if (!resolve_backend(backend, active))
			return false;

		bump_hvs_dispatch_counter(active);

		const uint32_t num_blocks_x = (width - 1u) / 8u + 1u;
		const uint32_t num_blocks_y = (height - 1u) / 8u + 1u;
		const metrics_fast_detail::psnr_hvs_dct8_tables_pod& tbl = get_psnr_hvs_dct8_tables();

		double sum_hvs = 0.0, sum_hvsm = 0.0;

		// Hard 8 MB Tier-2 scratch cap (16384 blocks * 512 B = 8 MiB).
		constexpr uint32_t kMaxChunkBlocks = 16384u;

		if (pJob_pool && (pJob_pool->get_total_threads() > 1u) && (num_blocks_y >= 2u) && (num_blocks_x <= kMaxChunkBlocks))
		{
			const uint32_t chunk_rows = clamp<uint32_t>(kMaxChunkBlocks / num_blocks_x, 1u, num_blocks_y);
			const size_t max_chunk_blocks = (size_t)chunk_rows * (size_t)num_blocks_x;

			basisu::vector<uint8_t> non_id_flags(max_chunk_blocks);
			basisu::vector<float> hvs_sq_buf(max_chunk_blocks * 64u);
			basisu::vector<float> hvsm_sq_buf(max_chunk_blocks * 64u);

			const uint32_t pool_threads = static_cast<uint32_t>(pJob_pool->get_total_threads());
			const uint32_t max_tasks = maximum<uint32_t>(pool_threads * 2u, 8u);

			for (uint32_t chunk_by = 0; chunk_by < num_blocks_y; chunk_by += chunk_rows)
			{
				const uint32_t rows_in_chunk = minimum<uint32_t>(chunk_rows, num_blocks_y - chunk_by);
				const uint32_t num_tasks = minimum<uint32_t>(rows_in_chunk, max_tasks);

				uint8_t* pFlags = non_id_flags.data();
				float* pHvs = hvs_sq_buf.data();
				float* pHvsm = hvsm_sq_buf.data();

				for (uint32_t t = 0; t < num_tasks; ++t)
				{
					const uint32_t r0 = chunk_by + (uint32_t)(((uint64_t)t * rows_in_chunk) / num_tasks);
					const uint32_t r1 = chunk_by + (uint32_t)(((uint64_t)(t + 1u) * rows_in_chunk) / num_tasks);
					pJob_pool->add_job([&a, &b, &tbl, num_blocks_x, chunk_by, r0, r1, chan, active, pFlags, pHvs, pHvsm]()
					{
						psnr_hvs_process_block_rows_to_buf(a, b, num_blocks_x, chunk_by, r0, r1, chan, active, tbl, pFlags, pHvs, pHvsm);
					});
				}
				pJob_pool->wait_for_all();

				// Exact raster (by, bx, i) ordered fold -> 0-ULP bitwise-identical across 1..N threads!
				const size_t blocks_in_chunk = (size_t)rows_in_chunk * (size_t)num_blocks_x;
				for (size_t idx = 0; idx < blocks_in_chunk; ++idx)
				{
					if (!pFlags[idx])
						continue;
					const float* pH = pHvs + idx * 64u;
					const float* pM = pHvsm + idx * 64u;
					for (uint32_t i = 0; i < 64u; ++i)
					{
						sum_hvs += static_cast<double>(pH[i]);
						sum_hvsm += static_cast<double>(pM[i]);
					}
				}
			}
		}
		else
		{
			psnr_hvs_process_block_rows_st(a, b, num_blocks_x, 0u, num_blocks_y, chan, active, tbl, sum_hvs, sum_hvsm);
		}

		const uint64_t total_blocks = (uint64_t)num_blocks_x * (uint64_t)num_blocks_y;
		const uint64_t total_samples = total_blocks * 64ULL;

		res.m_mseh_hvs = sum_hvs / static_cast<double>(total_samples);
		res.m_mseh_hvsm = sum_hvsm / static_cast<double>(total_samples);
		res.m_psnr_hvs = psnr_hvs_calc_psnr(res.m_mseh_hvs, 1.0f);
		res.m_psnr_hvsm = psnr_hvs_calc_psnr(res.m_mseh_hvsm, 1.0f);
		return true;
	}

	bool psnr_hvs_compute_chan_fast(
		const image& a, const image& b,
		int chan,
		psnr_hvs_chan_metrics& res,
		job_pool* pJob_pool)
	{
		return psnr_hvs_compute_chan_fast_ex(a, b, chan, res, metrics_simd_backend::cAuto, pJob_pool);
	}

	bool psnr_hvs_compute_metrics_fast_ex(
		const image& a, const image& b,
		psnr_hvs_metrics& metrics,
		metrics_simd_backend backend,
		job_pool* pJob_pool)
	{
		metrics.clear();

		if (!g_library_initialized)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_printf("psnr_hvs_compute_metrics_fast_ex: basisu_encoder_init() must be called before using fast metrics APIs!\n");
			return false;
		}

		const uint32_t width = minimum(a.get_width(), b.get_width());
		const uint32_t height = minimum(a.get_height(), b.get_height());
		if (!width || !height)
			return false;

		metrics_simd_backend active = metrics_simd_backend::cScalar;
		if (!resolve_backend(backend, active))
			return false;

		// Ensure static DCT tables are initialized on the calling thread before any optional worker dispatch.
		(void)get_psnr_hvs_dct8_tables();

		const int chans[6] =
		{
			(int)psnr_hvs_channel_use::cUse601Y8Bit,
			(int)psnr_hvs_channel_use::cUse601YFloat,
			0, 1, 2, 3
		};
		psnr_hvs_chan_metrics* pDsts[6] =
		{
			&metrics.m_y_601_8bit,
			&metrics.m_y_601_float,
			&metrics.m_chan[0],
			&metrics.m_chan[1],
			&metrics.m_chan[2],
			&metrics.m_chan[3]
		};

		bool ok[6] = { false, false, false, false, false, false };

		const uint32_t pool_threads = pJob_pool ? static_cast<uint32_t>(pJob_pool->get_total_threads()) : 1u;

		if (pJob_pool && (pool_threads > 1u) && (pool_threads <= 6u))
		{
			// Tier 1: flat 6-channel dispatch, strictly passing pJob_pool = nullptr inside each job (ZERO nesting!).
			for (uint32_t k = 0; k < 6u; ++k)
			{
				const int ch = chans[k];
				psnr_hvs_chan_metrics* pDst = pDsts[k];
				bool* pOk = &ok[k];
				pJob_pool->add_job([&a, &b, ch, pDst, active, pOk]()
				{
					*pOk = psnr_hvs_compute_chan_fast_ex(a, b, ch, *pDst, active, nullptr);
				});
			}
			pJob_pool->wait_for_all();
			for (uint32_t k = 0; k < 6u; ++k)
			{
				if (!ok[k])
				{
					metrics.clear();
					return false;
				}
			}
		}
		else if (pJob_pool && (pool_threads > 6u))
		{
			// Tier 2: outer caller thread drives 6 channels sequentially, each using flat strip-MT (ZERO nesting, 1 single 8 MB cap!).
			for (uint32_t k = 0; k < 6u; ++k)
			{
				if (!psnr_hvs_compute_chan_fast_ex(a, b, chans[k], *pDsts[k], active, pJob_pool))
				{
					metrics.clear();
					return false;
				}
			}
		}
		else
		{
			// Default: strictly single-threaded, zero job_pool interaction.
			for (uint32_t k = 0; k < 6u; ++k)
			{
				if (!psnr_hvs_compute_chan_fast_ex(a, b, chans[k], *pDsts[k], active, nullptr))
				{
					metrics.clear();
					return false;
				}
			}
		}

		// Reduce m_rgb and m_rgba in exact c = 0, 1, 2, 3 order (matching encoder/basisu_enc.cpp:3464-3495).
		double sum_hvs_rgb = 0.0, sum_hvsm_rgb = 0.0;
		double sum_hvs_rgba = 0.0, sum_hvsm_rgba = 0.0;
		for (uint32_t c = 0; c < 4u; ++c)
		{
			const auto& cm = metrics.m_chan[c];
			if (c < 3u)
			{
				sum_hvs_rgb += cm.m_mseh_hvs;
				sum_hvsm_rgb += cm.m_mseh_hvsm;
			}
			sum_hvs_rgba += cm.m_mseh_hvs;
			sum_hvsm_rgba += cm.m_mseh_hvsm;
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

	bool psnr_hvs_compute_metrics_fast(
		const image& a, const image& b,
		psnr_hvs_metrics& res,
		job_pool* pJob_pool)
	{
		return psnr_hvs_compute_metrics_fast_ex(a, b, res, metrics_simd_backend::cAuto, pJob_pool);
	}

	void print_ldr_image_metrics_fast(const image& a, const image& b, job_pool* pJob_pool)
	{
		if (!g_library_initialized)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_printf("print_ldr_image_metrics_fast: basisu_encoder_init() must be called before using fast metrics APIs!\n");
			return;
		}

		ldr_image_metrics_all all;
		if (!calc_ldr_image_metrics_all_fast(a, b, all, pJob_pool))
			return;

		all.m_rgb.print("RGB    ");
		all.m_rgba.print("RGBA   ");
		all.m_r.print("R      ");
		all.m_g.print("G      ");
		all.m_b.print("B      ");
		all.m_a.print("A      ");
		all.m_y709.print("Y 709  ");
		all.m_y601.print("Y 601  ");
	}

	bool print_psnr_hvs_image_metrics_fast(const image& a, const image& b, job_pool* pJob_pool)
	{
		if (!g_library_initialized)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_printf("print_psnr_hvs_image_metrics_fast: basisu_encoder_init() must be called before using fast metrics APIs!\n");
			return false;
		}

		psnr_hvs_metrics m;
		if (!psnr_hvs_compute_metrics_fast(a, b, m, pJob_pool))
		{
			error_printf("print_psnr_hvs_image_metrics_fast: psnr_hvs_compute_metrics_fast() failed!\n");
			return false;
		}
		psnr_hvs_print_metrics(m);
		return true;
	}

	// =========================================================================
	// Bitwise Comparison & Old-Oracle vs. New-Fast Switch / Verify Wrappers
	// =========================================================================

	bool image_metrics_equal_bitwise(const image_metrics& a, const image_metrics& b)
	{
		return (a.m_width == b.m_width) &&
			(a.m_height == b.m_height) &&
			(double_bits(a.m_max) == double_bits(b.m_max)) &&
			(double_bits(a.m_mean) == double_bits(b.m_mean)) &&
			(double_bits(a.m_mean_squared) == double_bits(b.m_mean_squared)) &&
			(double_bits(a.m_rms) == double_bits(b.m_rms)) &&
			(double_bits(a.m_psnr) == double_bits(b.m_psnr)) &&
			(double_bits(a.m_ssim) == double_bits(b.m_ssim)) &&
			(a.m_has_neg == b.m_has_neg) &&
			(a.m_hf_mag_overflow == b.m_hf_mag_overflow) &&
			(a.m_any_abnormal == b.m_any_abnormal) &&
			(a.m_sum_a == b.m_sum_a) &&
			(a.m_sum_b == b.m_sum_b);
	}

	bool psnr_hvs_chan_metrics_equal_bitwise(const psnr_hvs_chan_metrics& a, const psnr_hvs_chan_metrics& b)
	{
		return (double_bits(a.m_mseh_hvs) == double_bits(b.m_mseh_hvs)) &&
			(double_bits(a.m_mseh_hvsm) == double_bits(b.m_mseh_hvsm)) &&
			(double_bits(a.m_psnr_hvs) == double_bits(b.m_psnr_hvs)) &&
			(double_bits(a.m_psnr_hvsm) == double_bits(b.m_psnr_hvsm));
	}

	bool psnr_hvs_metrics_equal_bitwise(const psnr_hvs_metrics& a, const psnr_hvs_metrics& b)
	{
		if (a.m_valid != b.m_valid)
			return false;
		if (!psnr_hvs_chan_metrics_equal_bitwise(a.m_y_601_8bit, b.m_y_601_8bit))
			return false;
		if (!psnr_hvs_chan_metrics_equal_bitwise(a.m_y_601_float, b.m_y_601_float))
			return false;
		for (uint32_t c = 0; c < 4u; ++c)
		{
			if (!psnr_hvs_chan_metrics_equal_bitwise(a.m_chan[c], b.m_chan[c]))
				return false;
		}
		if (!psnr_hvs_chan_metrics_equal_bitwise(a.m_rgb, b.m_rgb))
			return false;
		if (!psnr_hvs_chan_metrics_equal_bitwise(a.m_rgba, b.m_rgba))
			return false;
		return true;
	}

	bool calc_ldr_image_metrics_maybe_fast(
		const image& a, const image& b,
		uint32_t first_chan, uint32_t total_chans,
		bool avg_comp_error, bool use_601_luma,
		image_metrics& out,
		int use_fast_override,
		bool verify_override)
	{
		if (!g_library_initialized)
		{
			out.clear();
			BASISU_ASSERT_CALLER_ERROR();
			error_printf("calc_ldr_image_metrics_maybe_fast: basisu_encoder_init() must be called before using fast metrics APIs!\n");
			return false;
		}

		const bool use_fast = basisu_resolve_use_fast_metrics(use_fast_override);
		const bool do_verify = verify_override || basisu_get_verify_fast_metrics();

		if (do_verify)
		{
			image_metrics oracle_res, fast_res;
			const bool fast_ok = calc_ldr_image_metrics_fast(a, b, first_chan, total_chans, avg_comp_error, use_601_luma, fast_res, nullptr);
			if (!fast_ok)
			{
				out.clear();
				return false;
			}
			oracle_res.calc(a, b, first_chan, total_chans, avg_comp_error, use_601_luma);
			out = use_fast ? fast_res : oracle_res;
			if (!image_metrics_equal_bitwise(oracle_res, fast_res))
			{
				error_printf("verify_fast_metrics: LDR mismatch (first=%u total=%u avg=%d 601=%d backend=%s): oracle(max=%.6g mean=%.9g rms=%.9g psnr=%.9g) vs fast(max=%.6g mean=%.9g rms=%.9g psnr=%.9g)\n",
					first_chan, total_chans, (int)avg_comp_error, (int)use_601_luma, metrics_backend_name(metrics_get_active_backend()),
					oracle_res.m_max, oracle_res.m_mean, oracle_res.m_rms, oracle_res.m_psnr,
					fast_res.m_max, fast_res.m_mean, fast_res.m_rms, fast_res.m_psnr);
				return false;
			}
			return true;
		}

		if (use_fast)
			return calc_ldr_image_metrics_fast(a, b, first_chan, total_chans, avg_comp_error, use_601_luma, out, nullptr);

		out.clear();
		if ((first_chan >= 4u) || (total_chans > 4u - first_chan) || !a.get_width() || !a.get_height() || !b.get_width() || !b.get_height())
			return false;
		out.calc(a, b, first_chan, total_chans, avg_comp_error, use_601_luma);
		return true;
	}

	bool calc_ldr_image_metrics_all_maybe_fast(
		const image& a, const image& b,
		ldr_image_metrics_all& out,
		int use_fast_override,
		bool verify_override)
	{
		if (!g_library_initialized)
		{
			out.clear();
			BASISU_ASSERT_CALLER_ERROR();
			error_printf("calc_ldr_image_metrics_all_maybe_fast: basisu_encoder_init() must be called before using fast metrics APIs!\n");
			return false;
		}

		const bool use_fast = basisu_resolve_use_fast_metrics(use_fast_override);
		const bool do_verify = verify_override || basisu_get_verify_fast_metrics();

		auto run_oracle_all = [&](ldr_image_metrics_all& dst) -> bool
		{
			dst.clear();
			if (!a.get_width() || !a.get_height() || !b.get_width() || !b.get_height())
				return false;
			dst.m_rgb.calc(a, b, 0, 3);
			dst.m_rgba.calc(a, b, 0, 4);
			dst.m_rg.calc(a, b, 0, 2);
			dst.m_r.calc(a, b, 0, 1);
			dst.m_g.calc(a, b, 1, 1);
			dst.m_b.calc(a, b, 2, 1);
			dst.m_a.calc(a, b, 3, 1);
			dst.m_y709.calc(a, b, 0, 0);
			dst.m_y601.calc(a, b, 0, 0, true, true);
			return true;
		};

		if (do_verify)
		{
			ldr_image_metrics_all oracle_all, fast_all;
			if (!calc_ldr_image_metrics_all_fast(a, b, fast_all, nullptr))
			{
				out.clear();
				return false;
			}
			run_oracle_all(oracle_all);
			out = use_fast ? fast_all : oracle_all;
			const bool eq =
				image_metrics_equal_bitwise(oracle_all.m_rgb, fast_all.m_rgb) &&
				image_metrics_equal_bitwise(oracle_all.m_rgba, fast_all.m_rgba) &&
				image_metrics_equal_bitwise(oracle_all.m_rg, fast_all.m_rg) &&
				image_metrics_equal_bitwise(oracle_all.m_r, fast_all.m_r) &&
				image_metrics_equal_bitwise(oracle_all.m_g, fast_all.m_g) &&
				image_metrics_equal_bitwise(oracle_all.m_b, fast_all.m_b) &&
				image_metrics_equal_bitwise(oracle_all.m_a, fast_all.m_a) &&
				image_metrics_equal_bitwise(oracle_all.m_y709, fast_all.m_y709) &&
				image_metrics_equal_bitwise(oracle_all.m_y601, fast_all.m_y601);
			if (!eq)
			{
				error_printf("verify_fast_metrics: LDR fused-all mismatch (backend=%s, %ux%u)!\n",
					metrics_backend_name(metrics_get_active_backend()),
					minimum(a.get_width(), b.get_width()), minimum(a.get_height(), b.get_height()));
				return false;
			}
			return true;
		}

		if (use_fast)
			return calc_ldr_image_metrics_all_fast(a, b, out, nullptr);

		return run_oracle_all(out);
	}

	bool psnr_hvs_compute_metrics_maybe_fast(
		const image& a, const image& b,
		psnr_hvs_metrics& out,
		int use_fast_override,
		bool verify_override)
	{
		if (!g_library_initialized)
		{
			out.clear();
			BASISU_ASSERT_CALLER_ERROR();
			error_printf("psnr_hvs_compute_metrics_maybe_fast: basisu_encoder_init() must be called before using fast metrics APIs!\n");
			return false;
		}

		const bool use_fast = basisu_resolve_use_fast_metrics(use_fast_override);
		const bool do_verify = verify_override || basisu_get_verify_fast_metrics();

		if (do_verify)
		{
			psnr_hvs_metrics oracle_res, fast_res;
			if (!psnr_hvs_compute_metrics_fast(a, b, fast_res, nullptr))
			{
				out.clear();
				return false;
			}
			if (!psnr_hvs_compute_metrics(a, b, oracle_res))
			{
				out.clear();
				return false;
			}
			out = use_fast ? fast_res : oracle_res;
			bool match_ok = psnr_hvs_metrics_equal_bitwise(oracle_res, fast_res);
			if (!match_ok && (oracle_res.m_valid == fast_res.m_valid))
			{
				// Check whether the untouched oracle (basisu_enc.cpp) runs with x87 excess precision
				// or compiler FMA contraction (e.g., 32-bit x87 GCC/Clang, MSVC /arch:IA32, or standalone
				// -march=native/-mfma without -ffp-contract=off). On standard IEEE-754 float32 builds
				// (x64, ARM64, WASM, WASI, RISC-V, Linux -m32 -mfpmath=sse) this stays strictly 0-ULP!
#if (defined(__i386__) && !defined(__SSE2_MATH__)) || (defined(_M_IX86) && (!defined(_M_IX86_FP) || (_M_IX86_FP < 2))) || (defined(FLT_EVAL_METHOD) && (FLT_EVAL_METHOD == 2))
				const bool full_x87_or_fma = true;
#else
				static const bool s_build_fma = metrics_fast_detail::probe_build_fma_contraction();
				const bool full_x87_or_fma = s_build_fma;
#endif
				if (full_x87_or_fma)
				{
					auto chan_ok_fp = [](const psnr_hvs_chan_metrics& o, const psnr_hvs_chan_metrics& f) -> bool
					{
						auto close_v = [](double x, double y) -> bool
						{
							const double d = std::fabs(x - y);
							const double m = (std::fabs(x) > std::fabs(y)) ? std::fabs(x) : std::fabs(y);
							return d <= (1e-4 + 1e-4 * m);
						};
						return close_v(o.m_mseh_hvs, f.m_mseh_hvs) &&
							close_v(o.m_mseh_hvsm, f.m_mseh_hvsm) &&
							close_v(o.m_psnr_hvs, f.m_psnr_hvs) &&
							close_v(o.m_psnr_hvsm, f.m_psnr_hvsm);
					};
					match_ok =
						chan_ok_fp(oracle_res.m_y_601_8bit, fast_res.m_y_601_8bit) &&
						chan_ok_fp(oracle_res.m_y_601_float, fast_res.m_y_601_float) &&
						chan_ok_fp(oracle_res.m_chan[0], fast_res.m_chan[0]) &&
						chan_ok_fp(oracle_res.m_chan[1], fast_res.m_chan[1]) &&
						chan_ok_fp(oracle_res.m_chan[2], fast_res.m_chan[2]) &&
						chan_ok_fp(oracle_res.m_chan[3], fast_res.m_chan[3]) &&
						chan_ok_fp(oracle_res.m_rgb, fast_res.m_rgb) &&
						chan_ok_fp(oracle_res.m_rgba, fast_res.m_rgba);
				}
#if defined(_MSC_VER) && defined(_M_IX86) && defined(_M_IX86_FP) && (_M_IX86_FP >= 2)
				else
				{
					// Default Win32 MSVC x86 (/arch:SSE2): untouched basisu_enc.cpp::vari_4x4_ddof1_times_n
					// returns float in x87 st(0) and MSVC evaluates qsum / pop via x87 faddp/fdiv (53-bit intermediates),
					// whereas pure IEEE-754 float32 (Scalar/SSE4.1 fast path, x64, ARM64, Linux, macOS, WASM) rounds each
					// float32 op. Still require 0-ULP bitwise identity on m_mseh_hvs/m_psnr_hvs, and <= 1e-7 rel / 1e-8 abs
					// on m_mseh_hvsm/m_psnr_hvsm!
					auto chan_ok_win32 = [](const psnr_hvs_chan_metrics& o, const psnr_hvs_chan_metrics& f) -> bool
					{
						if ((double_bits(o.m_mseh_hvs) != double_bits(f.m_mseh_hvs)) ||
							(double_bits(o.m_psnr_hvs) != double_bits(f.m_psnr_hvs)))
							return false;
						auto close_m = [](double x, double y) -> bool
						{
							const double d = std::fabs(x - y);
							const double m = (std::fabs(x) > std::fabs(y)) ? std::fabs(x) : std::fabs(y);
							return d <= (1e-8 + 1e-7 * m);
						};
						return close_m(o.m_mseh_hvsm, f.m_mseh_hvsm) && close_m(o.m_psnr_hvsm, f.m_psnr_hvsm);
					};
					match_ok =
						chan_ok_win32(oracle_res.m_y_601_8bit, fast_res.m_y_601_8bit) &&
						chan_ok_win32(oracle_res.m_y_601_float, fast_res.m_y_601_float) &&
						chan_ok_win32(oracle_res.m_chan[0], fast_res.m_chan[0]) &&
						chan_ok_win32(oracle_res.m_chan[1], fast_res.m_chan[1]) &&
						chan_ok_win32(oracle_res.m_chan[2], fast_res.m_chan[2]) &&
						chan_ok_win32(oracle_res.m_chan[3], fast_res.m_chan[3]) &&
						chan_ok_win32(oracle_res.m_rgb, fast_res.m_rgb) &&
						chan_ok_win32(oracle_res.m_rgba, fast_res.m_rgba);
				}
#endif
			}
			if (!match_ok)
			{
				error_printf("verify_fast_metrics: PSNR-HVS mismatch (backend=%s, %ux%u): oracle(RGB %.9g/%.9g) vs fast(RGB %.9g/%.9g)\n",
					metrics_backend_name(metrics_get_active_backend()),
					minimum(a.get_width(), b.get_width()), minimum(a.get_height(), b.get_height()),
					oracle_res.m_rgb.m_psnr_hvs, oracle_res.m_rgb.m_psnr_hvsm,
					fast_res.m_rgb.m_psnr_hvs, fast_res.m_rgb.m_psnr_hvsm);
				return false;
			}
			return true;
		}

		if (use_fast)
			return psnr_hvs_compute_metrics_fast(a, b, out, nullptr);

		if (!a.get_width() || !a.get_height() || !b.get_width() || !b.get_height())
		{
			out.clear();
			return false;
		}
		return psnr_hvs_compute_metrics(a, b, out);
	}

	bool print_ldr_image_metrics_maybe_fast(
		const image& a, const image& b,
		int use_fast_override,
		bool verify_override)
	{
		if (!g_library_initialized)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_printf("print_ldr_image_metrics_maybe_fast: basisu_encoder_init() must be called before using fast metrics APIs!\n");
			return false;
		}

		if (!a.get_width() || !a.get_height() || !b.get_width() || !b.get_height())
			return false;

		const bool use_fast = basisu_resolve_use_fast_metrics(use_fast_override);
		const bool do_verify = verify_override || basisu_get_verify_fast_metrics();

		if (!use_fast && !do_verify)
		{
			print_image_metrics(a, b);
			return true;
		}

		ldr_image_metrics_all all;
		const bool ok = calc_ldr_image_metrics_all_maybe_fast(a, b, all, use_fast_override, verify_override);
		if (!all.m_rgb.m_width || !all.m_rgb.m_height)
			return false;
		all.m_rgb.print("RGB    ");
		all.m_rgba.print("RGBA   ");
		all.m_r.print("R      ");
		all.m_g.print("G      ");
		all.m_b.print("B      ");
		all.m_a.print("A      ");
		all.m_y709.print("Y 709  ");
		all.m_y601.print("Y 601  ");
		return ok;
	}

	bool print_psnr_hvs_image_metrics_maybe_fast(
		const image& a, const image& b,
		int use_fast_override,
		bool verify_override)
	{
		if (!g_library_initialized)
		{
			BASISU_ASSERT_CALLER_ERROR();
			error_printf("print_psnr_hvs_image_metrics_maybe_fast: basisu_encoder_init() must be called before using fast metrics APIs!\n");
			return false;
		}

		psnr_hvs_metrics m;
		const bool ok = psnr_hvs_compute_metrics_maybe_fast(a, b, m, use_fast_override, verify_override);
		if (m.m_valid)
			psnr_hvs_print_metrics(m);
		return ok;
	}

} // namespace basisu
