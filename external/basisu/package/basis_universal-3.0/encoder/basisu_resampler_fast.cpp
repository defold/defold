// basisu_resampler_fast.cpp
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
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

#include "basisu_resampler_fast.h"
#include "basisu_resampler_filters.h"
#include <atomic>
#include <cmath>

// SIMD backends:
//  - SSE 4.1 (x86/x64, and Emscripten WASM SIMD128 compiled with -msimd128 -msse4.1 -DBASISU_SUPPORT_SSE=1)
//  - ARM64 NEON (Linux/macOS/Windows ARM64)
//  - Portable scalar fallback
#if defined(BASISU_SUPPORT_SSE) && BASISU_SUPPORT_SSE && ( \
	((defined(__i386__) || defined(__x86_64__) || defined(_M_IX86) || defined(_M_X64)) && !defined(_M_ARM64EC) && !defined(__wasm__)) || \
	(defined(__EMSCRIPTEN__) && defined(__wasm_simd128__) && defined(__SSE4_1__)))
#define BASISU_FAST_RESAMPLER_USE_SSE41 1
#include <smmintrin.h>
#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#endif
#else
#define BASISU_FAST_RESAMPLER_USE_SSE41 0
#endif

#ifndef BASISU_SUPPORT_NEON
	#ifdef BASISD_SUPPORT_NEON
		#define BASISU_SUPPORT_NEON BASISD_SUPPORT_NEON
	#else
		#define BASISU_SUPPORT_NEON 0
	#endif
#endif

#if !BASISU_FAST_RESAMPLER_USE_SSE41 && BASISU_SUPPORT_NEON && \
	((defined(__aarch64__) && defined(__ARM_NEON)) || (defined(_M_ARM64) && !defined(__clang__))) && \
	!defined(_M_ARM64EC) && !defined(__AARCH64EB__) && !defined(__EMSCRIPTEN__) && !defined(__wasm__)
#define BASISU_FAST_RESAMPLER_USE_NEON 1
#if defined(_MSC_VER) && defined(_M_ARM64) && !defined(__clang__)
#include <arm64_neon.h>
#else
#include <arm_neon.h>
#endif
#else
#define BASISU_FAST_RESAMPLER_USE_NEON 0
#endif

#define BASISU_FAST_RESAMPLER_HAS_SIMD (BASISU_FAST_RESAMPLER_USE_SSE41 || BASISU_FAST_RESAMPLER_USE_NEON)

#if defined(_MSC_VER)
	#define BASISU_FR_NOINLINE __declspec(noinline)
	#define BASISU_FR_RESTRICT __restrict
#elif defined(__GNUC__) || defined(__clang__)
	#define BASISU_FR_NOINLINE __attribute__((noinline))
	#define BASISU_FR_RESTRICT __restrict__
#else
	#define BASISU_FR_NOINLINE
	#define BASISU_FR_RESTRICT
#endif

#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
	#define BASISU_FR_LITTLE_ENDIAN 0
#else
	#define BASISU_FR_LITTLE_ENDIAN 1
#endif

namespace basisu
{
#if BASISU_FAST_RESAMPLER_HAS_SIMD
	extern bool g_library_initialized;
	extern bool g_use_simd_if_available;
#endif
#if BASISU_FAST_RESAMPLER_USE_SSE41
	extern bool g_cpu_supports_sse41;
#endif

	static std::atomic<bool> g_fast_resampler_simd_enabled(true);
	static std::atomic<uint64_t> g_fast_resampler_simd_x_calls(0);
	static std::atomic<uint64_t> g_fast_resampler_simd_y_calls(0);
	static std::atomic<uint64_t> g_fast_resampler_simd_io_calls(0);

	void fast_resampler_set_simd_enabled(bool enabled)
	{
		g_fast_resampler_simd_enabled.store(enabled, std::memory_order_relaxed);
	}

	bool fast_resampler_get_simd_toggle()
	{
		return g_fast_resampler_simd_enabled.load(std::memory_order_relaxed);
	}

	bool fast_resampler_get_simd_enabled()
	{
#if BASISU_FAST_RESAMPLER_USE_SSE41
		// Never run SSE 4.1 / WASM SIMD128 before basisu_encoder_init() or when SIMD is disabled.
		return g_fast_resampler_simd_enabled.load(std::memory_order_relaxed) &&
			g_library_initialized && g_use_simd_if_available && g_cpu_supports_sse41;
#elif BASISU_FAST_RESAMPLER_USE_NEON
		return g_fast_resampler_simd_enabled.load(std::memory_order_relaxed) &&
			g_library_initialized && g_use_simd_if_available;
#else
		return false;
#endif
	}

	bool fast_resampler_has_compiled_simd()
	{
#if BASISU_FAST_RESAMPLER_HAS_SIMD
		return true;
#else
		return false;
#endif
	}

	void fast_resampler_reset_simd_dispatch_counters()
	{
		g_fast_resampler_simd_x_calls.store(0, std::memory_order_relaxed);
		g_fast_resampler_simd_y_calls.store(0, std::memory_order_relaxed);
		g_fast_resampler_simd_io_calls.store(0, std::memory_order_relaxed);
	}

	void fast_resampler_get_simd_dispatch_counters(uint64_t &x_calls, uint64_t &y_calls, uint64_t &io_calls)
	{
		x_calls = g_fast_resampler_simd_x_calls.load(std::memory_order_relaxed);
		y_calls = g_fast_resampler_simd_y_calls.load(std::memory_order_relaxed);
		io_calls = g_fast_resampler_simd_io_calls.load(std::memory_order_relaxed);
	}

#if BASISU_FAST_RESAMPLER_HAS_SIMD
#if BASISU_FAST_RESAMPLER_USE_SSE41
	typedef __m128 fvec4;
	static inline fvec4 fvec4_zero() { return _mm_setzero_ps(); }
	static inline fvec4 fvec4_splat(float v) { return _mm_set1_ps(v); }
	static inline fvec4 fvec4_loadu(const float *p) { return _mm_loadu_ps(p); }
	static inline void fvec4_storeu(float *p, fvec4 v) { _mm_storeu_ps(p, v); }
	static inline fvec4 fvec4_mul(fvec4 a, fvec4 b) { return _mm_mul_ps(a, b); }
	static inline fvec4 fvec4_add(fvec4 a, fvec4 b) { return _mm_add_ps(a, b); }
	// Exact match to scalar clamp_sample(): NaN -> lo, -0.0f preserved when lo == 0.0f, finite clamped to [lo, hi].
	static inline fvec4 fvec4_clamp(fvec4 v, fvec4 lo, fvec4 hi)
	{
#if defined(__wasm_simd128__)
		const v128_t t = wasm_v128_bitselect(v, lo, wasm_f32x4_ge(v, lo));
		return wasm_v128_bitselect(hi, t, wasm_f32x4_gt(t, hi));
#else
		const fvec4 t = _mm_blendv_ps(lo, v, _mm_cmpge_ps(v, lo));
		return _mm_min_ps(hi, t);
#endif
	}
	// Truncate finite in-range floats to int32 (avoids Emscripten's per-lane overflow-sentinel emulation of _mm_cvttps_epi32).
	static inline __m128i sse41_cvttps_epi32(__m128 v)
	{
#if defined(__wasm_simd128__)
		return wasm_i32x4_trunc_sat_f32x4(v);
#else
		return _mm_cvttps_epi32(v);
#endif
	}
#elif BASISU_FAST_RESAMPLER_USE_NEON
	typedef float32x4_t fvec4;
	static inline fvec4 fvec4_zero() { return vdupq_n_f32(0.0f); }
	static inline fvec4 fvec4_splat(float v) { return vdupq_n_f32(v); }
	static inline fvec4 fvec4_loadu(const float *p) { return vld1q_f32(p); }
	static inline void fvec4_storeu(float *p, fvec4 v) { vst1q_f32(p, v); }
	static inline fvec4 fvec4_mul(fvec4 a, fvec4 b) { return vmulq_f32(a, b); }
	static inline fvec4 fvec4_add(fvec4 a, fvec4 b) { return vaddq_f32(a, b); }
	static inline fvec4 fvec4_clamp(fvec4 v, fvec4 lo, fvec4 hi)
	{
		const float32x4_t t = vbslq_f32(vcgeq_f32(v, lo), v, lo);
		return vbslq_f32(vcgtq_f32(t, hi), hi, t);
	}
#endif
#endif // BASISU_FAST_RESAMPLER_HAS_SIMD

	namespace
	{
		static const uint32_t FAST_Y_CHUNK = 16;

		struct Clist_Guard
		{
			Resampler::Contrib_List *p;
			Clist_Guard() : p(NULL) {}
			explicit Clist_Guard(Resampler::Contrib_List *ptr) : p(ptr) {}
			~Clist_Guard() { Resampler::free_clist(p); }
			Clist_Guard(const Clist_Guard &) = delete;
			Clist_Guard &operator=(const Clist_Guard &) = delete;
		};

		static inline float scalar_clamp_01(float f)
		{
			if (!(f >= 0.0f))
				return 0.0f;
			if (f > 1.0f)
				return 1.0f;
			return f;
		}

		static inline int64_t count_clist_ops(const Resampler::Contrib_List *pClist, uint32_t count)
		{
			int64_t total = 0;
			for (uint32_t i = 0; i < count; i++)
				total += (int64_t)pClist[i].n;
			return total;
		}

		static inline bool contrib_is_contiguous(const Resampler::Contrib_List &cl)
		{
			const uint32_t n = cl.n;
			if (n == 0)
				return false;
			const uint32_t p0 = cl.p[0].pixel;
			for (uint32_t j = 1; j < n; j++)
			{
				if ((uint32_t)cl.p[j].pixel != p0 + j)
					return false;
			}
			return true;
		}

		static inline bool contrib_same_weights(const Resampler::Contrib_List &a, const Resampler::Contrib_List &b)
		{
			const uint32_t n = a.n;
			if (b.n != n)
				return false;
			for (uint32_t j = 0; j < n; j++)
			{
				if (memcmp(&a.p[j].weight, &b.p[j].weight, sizeof(float)) != 0)
					return false;
			}
			return true;
		}

		// Precompiled flat X-pass plan for packed float4 RGBA resampling (100% bit-exact tap order).
		enum X_Op_Kind
		{
			X_OP_SAMEW_4 = 0,
			X_OP_CONTIG_4 = 1,
			X_OP_CONTIG_2 = 2,
			X_OP_CONTIG_1 = 3,
			X_OP_GEN_1 = 4
		};

		struct X_Plan_Op
		{
			size_t w_ofs;
			uint32_t n;
			uint16_t dst_i;
			uint16_t p[4];
			uint8_t kind;
			uint8_t n_extra; // 2 bits per lane for mixed-n X_OP_CONTIG_4
			uint8_t pad[2];
		};

		struct X_Plan
		{
			X_Plan_Op *ops;
			uint32_t num_ops;
			float *weights;

			X_Plan() : ops(NULL), num_ops(0), weights(NULL) {}
			~X_Plan()
			{
				free(ops);
				free(weights);
			}
			X_Plan(const X_Plan &) = delete;
			X_Plan &operator=(const X_Plan &) = delete;

			bool build(const Resampler::Contrib_List *pClist_x, uint32_t dst_w)
			{
				const int64_t total_taps64 = count_clist_ops(pClist_x, dst_w);
				if (total_taps64 <= 0)
					return false;
				const uint64_t total_taps = (uint64_t)total_taps64;
				if (total_taps > (uint64_t)(SIZE_MAX / sizeof(float)))
					return false;

				ops = (X_Plan_Op *)malloc((size_t)dst_w * sizeof(X_Plan_Op));
				if (!ops)
					return false;

				weights = (float *)malloc((size_t)total_taps * sizeof(float));
				if (!weights)
					return false;

				uint8_t *is_contig = (uint8_t *)malloc((size_t)dst_w);
				if (!is_contig)
					return false;

				for (uint32_t i = 0; i < dst_w; i++)
					is_contig[i] = contrib_is_contiguous(pClist_x[i]) ? 1 : 0;

				uint32_t count = 0;
				size_t w_ofs = 0;
				uint32_t i = 0;

				while (i < dst_w)
				{
					const uint32_t n0 = pClist_x[i].n;
					if ((i + 4 <= dst_w) &&
						is_contig[i] && is_contig[i + 1] && is_contig[i + 2] && is_contig[i + 3])
					{
						const uint32_t n1 = pClist_x[i + 1].n;
						const uint32_t n2 = pClist_x[i + 2].n;
						const uint32_t n3 = pClist_x[i + 3].n;
						uint32_t n_min = n0;
						if (n1 < n_min) n_min = n1;
						if (n2 < n_min) n_min = n2;
						if (n3 < n_min) n_min = n3;
						uint32_t n_max = n0;
						if (n1 > n_max) n_max = n1;
						if (n2 > n_max) n_max = n2;
						if (n3 > n_max) n_max = n3;

						if ((n_max - n_min) <= 3U)
						{
							X_Plan_Op &op = ops[count++];
							op.dst_i = (uint16_t)i;
							op.n = n_min;
							op.w_ofs = w_ofs;
							op.p[0] = pClist_x[i + 0].p[0].pixel;
							op.p[1] = pClist_x[i + 1].p[0].pixel;
							op.p[2] = pClist_x[i + 2].p[0].pixel;
							op.p[3] = pClist_x[i + 3].p[0].pixel;
							op.n_extra = (uint8_t)(((n0 - n_min) & 3U) | (((n1 - n_min) & 3U) << 2) | (((n2 - n_min) & 3U) << 4) | (((n3 - n_min) & 3U) << 6));
							op.pad[0] = op.pad[1] = 0;

							if ((op.n_extra == 0) &&
								contrib_same_weights(pClist_x[i], pClist_x[i + 1]) &&
								contrib_same_weights(pClist_x[i], pClist_x[i + 2]) &&
								contrib_same_weights(pClist_x[i], pClist_x[i + 3]))
							{
								op.kind = X_OP_SAMEW_4;
								for (uint32_t j = 0; j < n_min; j++)
									weights[w_ofs++] = pClist_x[i].p[j].weight;
							}
							else
							{
								op.kind = X_OP_CONTIG_4;
								for (uint32_t j = 0; j < n_min; j++)
								{
									weights[w_ofs++] = pClist_x[i + 0].p[j].weight;
									weights[w_ofs++] = pClist_x[i + 1].p[j].weight;
									weights[w_ofs++] = pClist_x[i + 2].p[j].weight;
									weights[w_ofs++] = pClist_x[i + 3].p[j].weight;
								}
							}
							i += 4;
							continue;
						}
					}

					if ((i + 2 <= dst_w) && is_contig[i] && is_contig[i + 1] && (pClist_x[i + 1].n == n0))
					{
						X_Plan_Op &op = ops[count++];
						op.kind = X_OP_CONTIG_2;
						op.dst_i = (uint16_t)i;
						op.n = n0;
						op.w_ofs = w_ofs;
						op.p[0] = pClist_x[i + 0].p[0].pixel;
						op.p[1] = pClist_x[i + 1].p[0].pixel;
						op.p[2] = op.p[3] = 0;
						op.n_extra = 0;
						op.pad[0] = op.pad[1] = 0;
						for (uint32_t j = 0; j < n0; j++)
						{
							weights[w_ofs++] = pClist_x[i + 0].p[j].weight;
							weights[w_ofs++] = pClist_x[i + 1].p[j].weight;
						}
						i += 2;
					}
					else if (is_contig[i])
					{
						X_Plan_Op &op = ops[count++];
						op.kind = X_OP_CONTIG_1;
						op.dst_i = (uint16_t)i;
						op.n = n0;
						op.w_ofs = w_ofs;
						op.p[0] = pClist_x[i].p[0].pixel;
						op.p[1] = op.p[2] = op.p[3] = 0;
						op.n_extra = 0;
						op.pad[0] = op.pad[1] = 0;
						for (uint32_t j = 0; j < n0; j++)
							weights[w_ofs++] = pClist_x[i].p[j].weight;
						i += 1;
					}
					else
					{
						X_Plan_Op &op = ops[count++];
						op.kind = X_OP_GEN_1;
						op.dst_i = (uint16_t)i;
						op.n = n0;
						op.w_ofs = 0;
						op.p[0] = op.p[1] = op.p[2] = op.p[3] = 0;
						op.n_extra = 0;
						op.pad[0] = op.pad[1] = 0;
						i += 1;
					}
				}

				assert((uint64_t)w_ofs <= total_taps);
				num_ops = count;
				free(is_contig);
				return true;
			}
		};

		// Bounded direct-mapped rolling row cache (at most 64 rows in main cache, so 4K WRAP uses ~2 MB instead of 128 MB!)
		// with lazy collision-proof overflow slots (at most FAST_Y_CHUNK=16) for pathological same-chunk mod-64 collisions.
		struct Rolling_Row_Cache
		{
			float *buf;
			int *tags;
			uint32_t *pin_gen;
			float *overflow_buf;
			uint32_t num_slots;
			uint32_t mask; // 0 when direct-indexed (src_h <= num_slots)
			size_t row_floats;
			bool direct;

			Rolling_Row_Cache() : buf(NULL), tags(NULL), pin_gen(NULL), overflow_buf(NULL), num_slots(0), mask(0), row_floats(0), direct(false) {}
			~Rolling_Row_Cache()
			{
				free(buf);
				free(tags);
				free(pin_gen);
				free(overflow_buf);
			}
			Rolling_Row_Cache(const Rolling_Row_Cache &) = delete;
			Rolling_Row_Cache &operator=(const Rolling_Row_Cache &) = delete;

			bool init(uint32_t src_h, uint32_t row_pixels, uint32_t max_y_taps)
			{
				row_floats = (size_t)row_pixels * 4;
				if (src_h <= 64U)
				{
					num_slots = src_h;
					direct = true;
					mask = 0;
				}
				else
				{
					// Power-of-2 window in [32, 64] sized to cover the active filter window cleanly.
					uint32_t slots = 32U;
					if (max_y_taps > 16U)
						slots = 64U;
					num_slots = slots;
					direct = false;
					mask = slots - 1U;
				}

				const uint64_t total_floats = (uint64_t)num_slots * (uint64_t)row_floats;
				if (total_floats > (uint64_t)(SIZE_MAX / sizeof(float)))
					return false;

				buf = (float *)malloc((size_t)total_floats * sizeof(float));
				tags = (int *)malloc((size_t)num_slots * sizeof(int));
				pin_gen = (uint32_t *)calloc((size_t)num_slots, sizeof(uint32_t));
				if (!buf || !tags || !pin_gen)
					return false;

				for (uint32_t i = 0; i < num_slots; i++)
					tags[i] = -1;
				return true;
			}

			// Returns pointer to cached row for `src_y`, invoking `fill_fn(float *dst_row, uint32_t src_y)` on cache miss.
			// Guarantees all rows fetched within the same `chunk_gen` remain valid simultaneously.
			template <typename FillFn>
			const float *get_or_fill(uint32_t src_y, uint32_t chunk_gen, uint32_t &overflow_used, FillFn &&fill_fn)
			{
				if (direct)
				{
					float *slot_ptr = buf + (size_t)src_y * row_floats;
					if (tags[src_y] != (int)src_y)
					{
						fill_fn(slot_ptr, src_y);
						tags[src_y] = (int)src_y;
					}
					return slot_ptr;
				}

				const uint32_t slot = src_y & mask;
				float *slot_ptr = buf + (size_t)slot * row_floats;
				if (tags[slot] == (int)src_y)
				{
					pin_gen[slot] = chunk_gen;
					return slot_ptr;
				}
				if (pin_gen[slot] != chunk_gen)
				{
					fill_fn(slot_ptr, src_y);
					tags[slot] = (int)src_y;
					pin_gen[slot] = chunk_gen;
					return slot_ptr;
				}

				// Rare same-chunk modulo collision: allocate lazy overflow strip (at most FAST_Y_CHUNK rows).
				if (!overflow_buf)
				{
					overflow_buf = (float *)malloc((size_t)FAST_Y_CHUNK * row_floats * sizeof(float));
					if (!overflow_buf)
						return NULL;
				}
				assert(overflow_used < FAST_Y_CHUNK);
				float *ov_ptr = overflow_buf + (size_t)(overflow_used++) * row_floats;
				fill_fn(ov_ptr, src_y);
				return ov_ptr;
			}
		};

		static BASISU_FR_NOINLINE void resample_x_rgba(
			float * BASISU_FR_RESTRICT pDst, const float * BASISU_FR_RESTRICT pSrc,
			const Resampler::Contrib_List * BASISU_FR_RESTRICT pClist_x, uint32_t dst_w,
			const X_Plan * BASISU_FR_RESTRICT pPlan, bool use_simd)
		{
#if BASISU_FAST_RESAMPLER_HAS_SIMD
			if (use_simd && pPlan && pPlan->ops)
			{
				g_fast_resampler_simd_x_calls.fetch_add(1, std::memory_order_relaxed);
				const uint32_t num_ops = pPlan->num_ops;
				const X_Plan_Op * BASISU_FR_RESTRICT ops = pPlan->ops;
				const float * BASISU_FR_RESTRICT wbase = pPlan->weights;

				for (uint32_t oi = 0; oi < num_ops; oi++)
				{
					const X_Plan_Op &op = ops[oi];
					const uint32_t i = op.dst_i;
					const uint32_t n = op.n;

					switch (op.kind)
					{
						case X_OP_SAMEW_4:
						{
							const float * BASISU_FR_RESTRICT s0 = pSrc + (size_t)op.p[0] * 4;
							const float * BASISU_FR_RESTRICT s1 = pSrc + (size_t)op.p[1] * 4;
							const float * BASISU_FR_RESTRICT s2 = pSrc + (size_t)op.p[2] * 4;
							const float * BASISU_FR_RESTRICT s3 = pSrc + (size_t)op.p[3] * 4;
							const float * BASISU_FR_RESTRICT w = wbase + op.w_ofs;
							fvec4 acc0 = fvec4_zero();
							fvec4 acc1 = fvec4_zero();
							fvec4 acc2 = fvec4_zero();
							fvec4 acc3 = fvec4_zero();
							for (uint32_t j = 0; j < n; j++)
							{
								const fvec4 wv = fvec4_splat(w[j]);
								const size_t off = (size_t)j * 4;
								acc0 = fvec4_add(acc0, fvec4_mul(fvec4_loadu(s0 + off), wv));
								acc1 = fvec4_add(acc1, fvec4_mul(fvec4_loadu(s1 + off), wv));
								acc2 = fvec4_add(acc2, fvec4_mul(fvec4_loadu(s2 + off), wv));
								acc3 = fvec4_add(acc3, fvec4_mul(fvec4_loadu(s3 + off), wv));
							}
							float *d = pDst + (size_t)i * 4;
							fvec4_storeu(d +  0, acc0);
							fvec4_storeu(d +  4, acc1);
							fvec4_storeu(d +  8, acc2);
							fvec4_storeu(d + 12, acc3);
							break;
						}
						case X_OP_CONTIG_4:
						{
							const float * BASISU_FR_RESTRICT s0 = pSrc + (size_t)op.p[0] * 4;
							const float * BASISU_FR_RESTRICT s1 = pSrc + (size_t)op.p[1] * 4;
							const float * BASISU_FR_RESTRICT s2 = pSrc + (size_t)op.p[2] * 4;
							const float * BASISU_FR_RESTRICT s3 = pSrc + (size_t)op.p[3] * 4;
							const float * BASISU_FR_RESTRICT w = wbase + op.w_ofs;
							fvec4 acc0 = fvec4_zero();
							fvec4 acc1 = fvec4_zero();
							fvec4 acc2 = fvec4_zero();
							fvec4 acc3 = fvec4_zero();
							for (uint32_t j = 0; j < n; j++, w += 4)
							{
								const size_t off = (size_t)j * 4;
								acc0 = fvec4_add(acc0, fvec4_mul(fvec4_loadu(s0 + off), fvec4_splat(w[0])));
								acc1 = fvec4_add(acc1, fvec4_mul(fvec4_loadu(s1 + off), fvec4_splat(w[1])));
								acc2 = fvec4_add(acc2, fvec4_mul(fvec4_loadu(s2 + off), fvec4_splat(w[2])));
								acc3 = fvec4_add(acc3, fvec4_mul(fvec4_loadu(s3 + off), fvec4_splat(w[3])));
							}
							if (op.n_extra)
							{
								const uint32_t e0 = (op.n_extra >> 0) & 3U;
								const uint32_t e1 = (op.n_extra >> 2) & 3U;
								const uint32_t e2 = (op.n_extra >> 4) & 3U;
								const uint32_t e3 = (op.n_extra >> 6) & 3U;
								for (uint32_t j = n; j < n + e0; j++)
									acc0 = fvec4_add(acc0, fvec4_mul(fvec4_loadu(s0 + (size_t)j * 4), fvec4_splat(pClist_x[i + 0].p[j].weight)));
								for (uint32_t j = n; j < n + e1; j++)
									acc1 = fvec4_add(acc1, fvec4_mul(fvec4_loadu(s1 + (size_t)j * 4), fvec4_splat(pClist_x[i + 1].p[j].weight)));
								for (uint32_t j = n; j < n + e2; j++)
									acc2 = fvec4_add(acc2, fvec4_mul(fvec4_loadu(s2 + (size_t)j * 4), fvec4_splat(pClist_x[i + 2].p[j].weight)));
								for (uint32_t j = n; j < n + e3; j++)
									acc3 = fvec4_add(acc3, fvec4_mul(fvec4_loadu(s3 + (size_t)j * 4), fvec4_splat(pClist_x[i + 3].p[j].weight)));
							}
							float *d = pDst + (size_t)i * 4;
							fvec4_storeu(d +  0, acc0);
							fvec4_storeu(d +  4, acc1);
							fvec4_storeu(d +  8, acc2);
							fvec4_storeu(d + 12, acc3);
							break;
						}
						case X_OP_CONTIG_2:
						{
							const float * BASISU_FR_RESTRICT s0 = pSrc + (size_t)op.p[0] * 4;
							const float * BASISU_FR_RESTRICT s1 = pSrc + (size_t)op.p[1] * 4;
							const float * BASISU_FR_RESTRICT w = wbase + op.w_ofs;
							fvec4 acc0 = fvec4_zero();
							fvec4 acc1 = fvec4_zero();
							for (uint32_t j = 0; j < n; j++, w += 2)
							{
								const size_t off = (size_t)j * 4;
								acc0 = fvec4_add(acc0, fvec4_mul(fvec4_loadu(s0 + off), fvec4_splat(w[0])));
								acc1 = fvec4_add(acc1, fvec4_mul(fvec4_loadu(s1 + off), fvec4_splat(w[1])));
							}
							float *d = pDst + (size_t)i * 4;
							fvec4_storeu(d + 0, acc0);
							fvec4_storeu(d + 4, acc1);
							break;
						}
						case X_OP_CONTIG_1:
						{
							const float * BASISU_FR_RESTRICT s0 = pSrc + (size_t)op.p[0] * 4;
							const float * BASISU_FR_RESTRICT w = wbase + op.w_ofs;
							fvec4 acc0 = fvec4_zero();
							for (uint32_t j = 0; j < n; j++)
								acc0 = fvec4_add(acc0, fvec4_mul(fvec4_loadu(s0 + (size_t)j * 4), fvec4_splat(w[j])));
							fvec4_storeu(pDst + (size_t)i * 4, acc0);
							break;
						}
						default: // X_OP_GEN_1
						{
							const Resampler::Contrib * BASISU_FR_RESTRICT p = pClist_x[i].p;
							fvec4 acc0 = fvec4_zero();
							for (uint32_t j = 0; j < n; j++)
								acc0 = fvec4_add(acc0, fvec4_mul(fvec4_loadu(pSrc + (size_t)p[j].pixel * 4), fvec4_splat(p[j].weight)));
							fvec4_storeu(pDst + (size_t)i * 4, acc0);
							break;
						}
					}
				}
				return;
			}
#else
			BASISU_NOTE_UNUSED(pPlan);
			BASISU_NOTE_UNUSED(use_simd);
#endif

			for (uint32_t i = 0; i < dst_w; i++)
			{
				float a0 = 0.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
				const Resampler::Contrib * BASISU_FR_RESTRICT p = pClist_x[i].p;
				const uint32_t n = pClist_x[i].n;
				for (uint32_t j = 0; j < n; j++, p++)
				{
					const float *sp = pSrc + (size_t)p->pixel * 4;
					const float w = p->weight;
					a0 += sp[0] * w;
					a1 += sp[1] * w;
					a2 += sp[2] * w;
					a3 += sp[3] * w;
				}
				float *dp = pDst + (size_t)i * 4;
				dp[0] = a0; dp[1] = a1; dp[2] = a2; dp[3] = a3;
			}
		}

		static void clamp_buf_01(float * BASISU_FR_RESTRICT pDst, uint32_t n_floats, bool use_simd)
		{
#if BASISU_FAST_RESAMPLER_HAS_SIMD
			if (use_simd)
			{
				const fvec4 vlo = fvec4_zero();
				const fvec4 vhi = fvec4_splat(1.0f);
				uint32_t i = 0;
				for (; i + 16 <= n_floats; i += 16)
				{
					fvec4_storeu(pDst + i +  0, fvec4_clamp(fvec4_loadu(pDst + i +  0), vlo, vhi));
					fvec4_storeu(pDst + i +  4, fvec4_clamp(fvec4_loadu(pDst + i +  4), vlo, vhi));
					fvec4_storeu(pDst + i +  8, fvec4_clamp(fvec4_loadu(pDst + i +  8), vlo, vhi));
					fvec4_storeu(pDst + i + 12, fvec4_clamp(fvec4_loadu(pDst + i + 12), vlo, vhi));
				}
				for (; i + 4 <= n_floats; i += 4)
					fvec4_storeu(pDst + i, fvec4_clamp(fvec4_loadu(pDst + i), vlo, vhi));
				for (; i < n_floats; i++)
					pDst[i] = scalar_clamp_01(pDst[i]);
				return;
			}
#else
			BASISU_NOTE_UNUSED(use_simd);
#endif
			for (uint32_t i = 0; i < n_floats; i++)
				pDst[i] = scalar_clamp_01(pDst[i]);
		}

#if BASISU_FAST_RESAMPLER_HAS_SIMD
		template <bool IsFirst, bool DoClamp>
		static BASISU_FR_NOINLINE void accumulate_y_chunk_simd(
			float * BASISU_FR_RESTRICT pDst,
			const float *const * BASISU_FR_RESTRICT rows,
			const float * BASISU_FR_RESTRICT weights,
			uint32_t chunk_n, uint32_t width_floats)
		{
			const uint32_t X_TILE = 256;
			const fvec4 vlo = fvec4_zero();
			const fvec4 vhi = fvec4_splat(1.0f);
			BASISU_NOTE_UNUSED(vlo);
			BASISU_NOTE_UNUSED(vhi);
			const float * BASISU_FR_RESTRICT r0 = rows[0];
			const fvec4 w0 = fvec4_splat(weights[0]);
			BASISU_NOTE_UNUSED(r0);
			BASISU_NOTE_UNUSED(w0);

			for (uint32_t x0 = 0; x0 < width_floats; x0 += X_TILE)
			{
				const uint32_t x1 = (x0 + X_TILE < width_floats) ? (x0 + X_TILE) : width_floats;
				uint32_t x = x0;
				for (; x + 16 <= x1; x += 16)
				{
					fvec4 a0, a1, a2, a3;
					if constexpr (IsFirst)
					{
						a0 = fvec4_mul(fvec4_loadu(r0 + x +  0), w0);
						a1 = fvec4_mul(fvec4_loadu(r0 + x +  4), w0);
						a2 = fvec4_mul(fvec4_loadu(r0 + x +  8), w0);
						a3 = fvec4_mul(fvec4_loadu(r0 + x + 12), w0);
					}
					else
					{
						a0 = fvec4_loadu(pDst + x +  0);
						a1 = fvec4_loadu(pDst + x +  4);
						a2 = fvec4_loadu(pDst + x +  8);
						a3 = fvec4_loadu(pDst + x + 12);
					}
					for (uint32_t k = IsFirst ? 1U : 0U; k < chunk_n; k++)
					{
						const float * BASISU_FR_RESTRICT rk = rows[k] + x;
						const fvec4 wk = fvec4_splat(weights[k]);
						a0 = fvec4_add(a0, fvec4_mul(fvec4_loadu(rk +  0), wk));
						a1 = fvec4_add(a1, fvec4_mul(fvec4_loadu(rk +  4), wk));
						a2 = fvec4_add(a2, fvec4_mul(fvec4_loadu(rk +  8), wk));
						a3 = fvec4_add(a3, fvec4_mul(fvec4_loadu(rk + 12), wk));
					}
					if constexpr (DoClamp)
					{
						a0 = fvec4_clamp(a0, vlo, vhi);
						a1 = fvec4_clamp(a1, vlo, vhi);
						a2 = fvec4_clamp(a2, vlo, vhi);
						a3 = fvec4_clamp(a3, vlo, vhi);
					}
					fvec4_storeu(pDst + x +  0, a0);
					fvec4_storeu(pDst + x +  4, a1);
					fvec4_storeu(pDst + x +  8, a2);
					fvec4_storeu(pDst + x + 12, a3);
				}
				for (; x + 4 <= x1; x += 4)
				{
					fvec4 a0;
					if constexpr (IsFirst)
						a0 = fvec4_mul(fvec4_loadu(r0 + x), w0);
					else
						a0 = fvec4_loadu(pDst + x);
					for (uint32_t k = IsFirst ? 1U : 0U; k < chunk_n; k++)
						a0 = fvec4_add(a0, fvec4_mul(fvec4_loadu(rows[k] + x), fvec4_splat(weights[k])));
					if constexpr (DoClamp)
						a0 = fvec4_clamp(a0, vlo, vhi);
					fvec4_storeu(pDst + x, a0);
				}
			}
		}
#endif

		static BASISU_FR_NOINLINE void accumulate_y_chunk(
			float * BASISU_FR_RESTRICT pDst,
			const float *const * BASISU_FR_RESTRICT rows,
			const float * BASISU_FR_RESTRICT weights,
			uint32_t chunk_n, uint32_t width_floats,
			bool is_first, bool do_clamp_01, bool use_simd)
		{
#if BASISU_FAST_RESAMPLER_HAS_SIMD
			if (use_simd)
			{
				if (is_first)
				{
					if (do_clamp_01)
						accumulate_y_chunk_simd<true, true>(pDst, rows, weights, chunk_n, width_floats);
					else
						accumulate_y_chunk_simd<true, false>(pDst, rows, weights, chunk_n, width_floats);
				}
				else
				{
					if (do_clamp_01)
						accumulate_y_chunk_simd<false, true>(pDst, rows, weights, chunk_n, width_floats);
					else
						accumulate_y_chunk_simd<false, false>(pDst, rows, weights, chunk_n, width_floats);
				}
				return;
			}
#else
			BASISU_NOTE_UNUSED(use_simd);
#endif
			for (uint32_t k = 0; k < chunk_n; k++)
			{
				const float * BASISU_FR_RESTRICT rk = rows[k];
				const float wk = weights[k];
				if (is_first && (k == 0))
				{
					for (uint32_t x = 0; x < width_floats; x++)
						pDst[x] = rk[x] * wk;
				}
				else
				{
					for (uint32_t x = 0; x < width_floats; x++)
						pDst[x] += rk[x] * wk;
				}
			}
			if (do_clamp_01)
				clamp_buf_01(pDst, width_floats, false);
		}

		// =====================================================================
		// Portable SIMD-accelerated bit-exact LDR RGBA8 <-> float4 conversions
		// =====================================================================

		static BASISU_FR_NOINLINE void convert_rgba8_row_to_float4(
			float * BASISU_FR_RESTRICT pDst_rgba,
			const uint8_t * BASISU_FR_RESTRICT pSrc_rgba8,
			uint32_t width,
			bool srgb, uint32_t num_comps,
			const float * BASISU_FR_RESTRICT pSrgb_to_linear_lut,
			const float * BASISU_FR_RESTRICT pU8_to_linear_lut,
			bool use_simd)
		{
			if (!srgb)
			{
				uint32_t x = 0;
#if BASISU_FAST_RESAMPLER_HAS_SIMD
				if (use_simd && (width >= 4))
				{
					g_fast_resampler_simd_io_calls.fetch_add(1, std::memory_order_relaxed);
#if BASISU_FAST_RESAMPLER_USE_SSE41
					const __m128 vscale = _mm_set1_ps(1.0f / 255.0f);
					for (; x + 4 <= width; x += 4)
					{
						const __m128i b = _mm_loadu_si128((const __m128i *)(pSrc_rgba8 + (size_t)x * 4));
						float *d = pDst_rgba + (size_t)x * 4;
						_mm_storeu_ps(d +  0, _mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(b)), vscale));
						_mm_storeu_ps(d +  4, _mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_srli_si128(b, 4))), vscale));
						_mm_storeu_ps(d +  8, _mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_srli_si128(b, 8))), vscale));
						_mm_storeu_ps(d + 12, _mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_srli_si128(b, 12))), vscale));
					}
#elif BASISU_FAST_RESAMPLER_USE_NEON
					const float32x4_t vscale = vdupq_n_f32(1.0f / 255.0f);
					for (; x + 4 <= width; x += 4)
					{
						const uint8x16_t b = vld1q_u8(pSrc_rgba8 + (size_t)x * 4);
						const uint16x8_t lo16 = vmovl_u8(vget_low_u8(b));
						const uint16x8_t hi16 = vmovl_u8(vget_high_u8(b));
						float *d = pDst_rgba + (size_t)x * 4;
						vst1q_f32(d +  0, vmulq_f32(vcvtq_f32_u32(vmovl_u16(vget_low_u16(lo16))), vscale));
						vst1q_f32(d +  4, vmulq_f32(vcvtq_f32_u32(vmovl_u16(vget_high_u16(lo16))), vscale));
						vst1q_f32(d +  8, vmulq_f32(vcvtq_f32_u32(vmovl_u16(vget_low_u16(hi16))), vscale));
						vst1q_f32(d + 12, vmulq_f32(vcvtq_f32_u32(vmovl_u16(vget_high_u16(hi16))), vscale));
					}
#endif
				}
#else
				BASISU_NOTE_UNUSED(use_simd);
#endif
				const float oo255 = 1.0f / 255.0f;
				for (; x < width; ++x)
				{
					const uint8_t *s = pSrc_rgba8 + (size_t)x * 4;
					float *d = pDst_rgba + (size_t)x * 4;
					d[0] = (float)s[0] * oo255;
					d[1] = (float)s[1] * oo255;
					d[2] = (float)s[2] * oo255;
					d[3] = (float)s[3] * oo255;
				}
			}
			else if (num_comps == 4)
			{
				const float * BASISU_FR_RESTRICT srgb_lut = pSrgb_to_linear_lut;
				const float * BASISU_FR_RESTRICT u8_lut = pU8_to_linear_lut;
				const uint8_t * BASISU_FR_RESTRICT s = pSrc_rgba8;
				const uint8_t * const s_end = pSrc_rgba8 + (size_t)width * 4;
				float * BASISU_FR_RESTRICT d = pDst_rgba;
#if BASISU_FAST_RESAMPLER_HAS_SIMD
				if (use_simd && (width > 0))
				{
					g_fast_resampler_simd_io_calls.fetch_add(1, std::memory_order_relaxed);
#if BASISU_FAST_RESAMPLER_USE_SSE41
					for (; s + 8 <= s_end; s += 8, d += 8)
					{
						__m128 v0 = _mm_load_ss(&srgb_lut[s[0]]);
						__m128 v1 = _mm_load_ss(&srgb_lut[s[4]]);
						v0 = _mm_insert_ps(v0, _mm_load_ss(&srgb_lut[s[1]]), 0x10);
						v1 = _mm_insert_ps(v1, _mm_load_ss(&srgb_lut[s[5]]), 0x10);
						v0 = _mm_insert_ps(v0, _mm_load_ss(&srgb_lut[s[2]]), 0x20);
						v1 = _mm_insert_ps(v1, _mm_load_ss(&srgb_lut[s[6]]), 0x20);
						v0 = _mm_insert_ps(v0, _mm_load_ss(&u8_lut[s[3]]),   0x30);
						v1 = _mm_insert_ps(v1, _mm_load_ss(&u8_lut[s[7]]),   0x30);
						_mm_storeu_ps(d + 0, v0);
						_mm_storeu_ps(d + 4, v1);
					}
					for (; s < s_end; s += 4, d += 4)
					{
						__m128 v = _mm_load_ss(&srgb_lut[s[0]]);
						v = _mm_insert_ps(v, _mm_load_ss(&srgb_lut[s[1]]), 0x10);
						v = _mm_insert_ps(v, _mm_load_ss(&srgb_lut[s[2]]), 0x20);
						v = _mm_insert_ps(v, _mm_load_ss(&u8_lut[s[3]]),   0x30);
						_mm_storeu_ps(d, v);
					}
					return;
#elif BASISU_FAST_RESAMPLER_USE_NEON
					for (; s + 8 <= s_end; s += 8, d += 8)
					{
						float32x4_t v0 = vld1q_dup_f32(&srgb_lut[s[0]]);
						float32x4_t v1 = vld1q_dup_f32(&srgb_lut[s[4]]);
						v0 = vld1q_lane_f32(&srgb_lut[s[1]], v0, 1);
						v1 = vld1q_lane_f32(&srgb_lut[s[5]], v1, 1);
						v0 = vld1q_lane_f32(&srgb_lut[s[2]], v0, 2);
						v1 = vld1q_lane_f32(&srgb_lut[s[6]], v1, 2);
						v0 = vld1q_lane_f32(&u8_lut[s[3]],   v0, 3);
						v1 = vld1q_lane_f32(&u8_lut[s[7]],   v1, 3);
						vst1q_f32(d + 0, v0);
						vst1q_f32(d + 4, v1);
					}
					for (; s < s_end; s += 4, d += 4)
					{
						float32x4_t v = vld1q_dup_f32(&srgb_lut[s[0]]);
						v = vld1q_lane_f32(&srgb_lut[s[1]], v, 1);
						v = vld1q_lane_f32(&srgb_lut[s[2]], v, 2);
						v = vld1q_lane_f32(&u8_lut[s[3]],   v, 3);
						vst1q_f32(d, v);
					}
					return;
#endif
				}
#endif
				for (; s < s_end; s += 4, d += 4)
				{
					d[0] = srgb_lut[s[0]];
					d[1] = srgb_lut[s[1]];
					d[2] = srgb_lut[s[2]];
					d[3] = u8_lut[s[3]];
				}
			}
			else
			{
				const float * BASISU_FR_RESTRICT srgb_lut = pSrgb_to_linear_lut;
				const uint8_t * BASISU_FR_RESTRICT s = pSrc_rgba8;
				const uint8_t * const s_end = pSrc_rgba8 + (size_t)width * 4;
				float * BASISU_FR_RESTRICT d = pDst_rgba;
#if BASISU_FAST_RESAMPLER_HAS_SIMD
				if (use_simd && (width > 0))
				{
					g_fast_resampler_simd_io_calls.fetch_add(1, std::memory_order_relaxed);
#if BASISU_FAST_RESAMPLER_USE_SSE41
					for (; s + 8 <= s_end; s += 8, d += 8)
					{
						__m128 v0 = _mm_load_ss(&srgb_lut[s[0]]);
						__m128 v1 = _mm_load_ss(&srgb_lut[s[4]]);
						v0 = _mm_insert_ps(v0, _mm_load_ss(&srgb_lut[s[1]]), 0x10);
						v1 = _mm_insert_ps(v1, _mm_load_ss(&srgb_lut[s[5]]), 0x10);
						v0 = _mm_insert_ps(v0, _mm_load_ss(&srgb_lut[s[2]]), 0x20);
						v1 = _mm_insert_ps(v1, _mm_load_ss(&srgb_lut[s[6]]), 0x20);
						_mm_storeu_ps(d + 0, v0);
						_mm_storeu_ps(d + 4, v1);
					}
					for (; s < s_end; s += 4, d += 4)
					{
						__m128 v = _mm_load_ss(&srgb_lut[s[0]]);
						v = _mm_insert_ps(v, _mm_load_ss(&srgb_lut[s[1]]), 0x10);
						v = _mm_insert_ps(v, _mm_load_ss(&srgb_lut[s[2]]), 0x20);
						_mm_storeu_ps(d, v);
					}
					return;
#elif BASISU_FAST_RESAMPLER_USE_NEON
					const float32x4_t vzero = vdupq_n_f32(0.0f);
					for (; s + 8 <= s_end; s += 8, d += 8)
					{
						float32x4_t v0 = vld1q_lane_f32(&srgb_lut[s[0]], vzero, 0);
						float32x4_t v1 = vld1q_lane_f32(&srgb_lut[s[4]], vzero, 0);
						v0 = vld1q_lane_f32(&srgb_lut[s[1]], v0, 1);
						v1 = vld1q_lane_f32(&srgb_lut[s[5]], v1, 1);
						v0 = vld1q_lane_f32(&srgb_lut[s[2]], v0, 2);
						v1 = vld1q_lane_f32(&srgb_lut[s[6]], v1, 2);
						vst1q_f32(d + 0, v0);
						vst1q_f32(d + 4, v1);
					}
					for (; s < s_end; s += 4, d += 4)
					{
						float32x4_t v = vld1q_lane_f32(&srgb_lut[s[0]], vzero, 0);
						v = vld1q_lane_f32(&srgb_lut[s[1]], v, 1);
						v = vld1q_lane_f32(&srgb_lut[s[2]], v, 2);
						vst1q_f32(d, v);
					}
					return;
#endif
				}
#endif
				for (; s < s_end; s += 4, d += 4)
				{
					d[0] = srgb_lut[s[0]];
					d[1] = srgb_lut[s[1]];
					d[2] = srgb_lut[s[2]];
					d[3] = 0.0f;
				}
			}
		}

		static BASISU_FR_NOINLINE void convert_float4_row_to_rgba8(
			uint8_t * BASISU_FR_RESTRICT pDst_rgba8,
			const float * BASISU_FR_RESTRICT pSrc_rgba,
			uint32_t width,
			bool srgb, uint32_t num_comps,
			const uint8_t * BASISU_FR_RESTRICT pLinear_to_srgb_lut,
			int lut_size, bool use_simd)
		{
			if (!srgb)
			{
				uint32_t x = 0;
#if BASISU_FAST_RESAMPLER_HAS_SIMD
				if (use_simd && (width >= 4))
				{
					g_fast_resampler_simd_io_calls.fetch_add(1, std::memory_order_relaxed);
#if BASISU_FAST_RESAMPLER_USE_SSE41
					const __m128 v255 = _mm_set1_ps(255.0f);
					const __m128 vhalf = _mm_set1_ps(0.5f);
					const __m128i mask_rgb = _mm_set1_epi32(0x00FFFFFF);
					const __m128i mask_a = _mm_set1_epi32((int)0xFF000000u);
					if (num_comps == 4)
					{
						for (; x + 4 <= width; x += 4)
						{
							const float *s = pSrc_rgba + (size_t)x * 4;
							const __m128i i0 = sse41_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s +  0), v255), vhalf));
							const __m128i i1 = sse41_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s +  4), v255), vhalf));
							const __m128i i2 = sse41_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s +  8), v255), vhalf));
							const __m128i i3 = sse41_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s + 12), v255), vhalf));
							const __m128i packed = _mm_packus_epi16(_mm_packs_epi32(i0, i1), _mm_packs_epi32(i2, i3));
							_mm_storeu_si128((__m128i *)(pDst_rgba8 + (size_t)x * 4), packed);
						}
					}
					else
					{
						for (; x + 4 <= width; x += 4)
						{
							const float *s = pSrc_rgba + (size_t)x * 4;
							const __m128i i0 = sse41_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s +  0), v255), vhalf));
							const __m128i i1 = sse41_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s +  4), v255), vhalf));
							const __m128i i2 = sse41_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s +  8), v255), vhalf));
							const __m128i i3 = sse41_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s + 12), v255), vhalf));
							__m128i packed = _mm_packus_epi16(_mm_packs_epi32(i0, i1), _mm_packs_epi32(i2, i3));
							const __m128i orig = _mm_loadu_si128((const __m128i *)(pDst_rgba8 + (size_t)x * 4));
							packed = _mm_or_si128(_mm_and_si128(packed, mask_rgb), _mm_and_si128(orig, mask_a));
							_mm_storeu_si128((__m128i *)(pDst_rgba8 + (size_t)x * 4), packed);
						}
					}
#elif BASISU_FAST_RESAMPLER_USE_NEON
					const float32x4_t v255 = vdupq_n_f32(255.0f);
					const float32x4_t vhalf = vdupq_n_f32(0.5f);
					const uint32x4_t mask_rgb = vdupq_n_u32(0x00FFFFFFu);
					const uint32x4_t mask_a = vdupq_n_u32(0xFF000000u);
					if (num_comps == 4)
					{
						for (; x + 4 <= width; x += 4)
						{
							const float *s = pSrc_rgba + (size_t)x * 4;
							const int32x4_t i0 = vcvtq_s32_f32(vaddq_f32(vmulq_f32(vld1q_f32(s +  0), v255), vhalf));
							const int32x4_t i1 = vcvtq_s32_f32(vaddq_f32(vmulq_f32(vld1q_f32(s +  4), v255), vhalf));
							const int32x4_t i2 = vcvtq_s32_f32(vaddq_f32(vmulq_f32(vld1q_f32(s +  8), v255), vhalf));
							const int32x4_t i3 = vcvtq_s32_f32(vaddq_f32(vmulq_f32(vld1q_f32(s + 12), v255), vhalf));
							const int16x8_t p01 = vcombine_s16(vqmovn_s32(i0), vqmovn_s32(i1));
							const int16x8_t p23 = vcombine_s16(vqmovn_s32(i2), vqmovn_s32(i3));
							vst1q_u8(pDst_rgba8 + (size_t)x * 4, vcombine_u8(vqmovun_s16(p01), vqmovun_s16(p23)));
						}
					}
					else
					{
						for (; x + 4 <= width; x += 4)
						{
							const float *s = pSrc_rgba + (size_t)x * 4;
							const int32x4_t i0 = vcvtq_s32_f32(vaddq_f32(vmulq_f32(vld1q_f32(s +  0), v255), vhalf));
							const int32x4_t i1 = vcvtq_s32_f32(vaddq_f32(vmulq_f32(vld1q_f32(s +  4), v255), vhalf));
							const int32x4_t i2 = vcvtq_s32_f32(vaddq_f32(vmulq_f32(vld1q_f32(s +  8), v255), vhalf));
							const int32x4_t i3 = vcvtq_s32_f32(vaddq_f32(vmulq_f32(vld1q_f32(s + 12), v255), vhalf));
							const int16x8_t p01 = vcombine_s16(vqmovn_s32(i0), vqmovn_s32(i1));
							const int16x8_t p23 = vcombine_s16(vqmovn_s32(i2), vqmovn_s32(i3));
							uint8x16_t packed = vcombine_u8(vqmovun_s16(p01), vqmovun_s16(p23));
							const uint8x16_t orig = vld1q_u8(pDst_rgba8 + (size_t)x * 4);
							packed = vreinterpretq_u8_u32(vorrq_u32(vandq_u32(vreinterpretq_u32_u8(packed), mask_rgb), vandq_u32(vreinterpretq_u32_u8(orig), mask_a)));
							vst1q_u8(pDst_rgba8 + (size_t)x * 4, packed);
						}
					}
#endif
				}
#else
				BASISU_NOTE_UNUSED(use_simd);
#endif
				if (num_comps == 4)
				{
					for (; x < width; ++x)
					{
						const float *s = pSrc_rgba + (size_t)x * 4;
						uint8_t *d = pDst_rgba8 + (size_t)x * 4;
						d[0] = (uint8_t)clamp<int>((int)(255.0f * s[0] + .5f), 0, 255);
						d[1] = (uint8_t)clamp<int>((int)(255.0f * s[1] + .5f), 0, 255);
						d[2] = (uint8_t)clamp<int>((int)(255.0f * s[2] + .5f), 0, 255);
						d[3] = (uint8_t)clamp<int>((int)(255.0f * s[3] + .5f), 0, 255);
					}
				}
				else
				{
					for (; x < width; ++x)
					{
						const float *s = pSrc_rgba + (size_t)x * 4;
						uint8_t *d = pDst_rgba8 + (size_t)x * 4;
						d[0] = (uint8_t)clamp<int>((int)(255.0f * s[0] + .5f), 0, 255);
						d[1] = (uint8_t)clamp<int>((int)(255.0f * s[1] + .5f), 0, 255);
						d[2] = (uint8_t)clamp<int>((int)(255.0f * s[2] + .5f), 0, 255);
					}
				}
				return;
			}

			const int max_idx = lut_size - 1;
			const uint8_t * BASISU_FR_RESTRICT lut = pLinear_to_srgb_lut;
			uint32_t x = 0;
#if BASISU_FAST_RESAMPLER_HAS_SIMD
			if (use_simd && (width > 0) && (max_idx <= 32767))
			{
				g_fast_resampler_simd_io_calls.fetch_add(1, std::memory_order_relaxed);
#if BASISU_FAST_RESAMPLER_USE_SSE41
				const __m128 vscale = _mm_set_ps(255.0f, (float)max_idx, (float)max_idx, (float)max_idx);
				const __m128 vhalf = _mm_set1_ps(0.5f);
				const __m128i vmin0 = _mm_setzero_si128();
				const __m128i vmax_srgb = _mm_set_epi16(255, (short)max_idx, (short)max_idx, (short)max_idx,
					255, (short)max_idx, (short)max_idx, (short)max_idx);
				if (num_comps == 4)
				{
					for (; x + 2 <= width; x += 2)
					{
						const float *s = pSrc_rgba + (size_t)x * 4;
						const __m128i iv0 = sse41_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s + 0), vscale), vhalf));
						const __m128i iv1 = sse41_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s + 4), vscale), vhalf));
						const __m128i p16 = _mm_min_epi16(_mm_max_epi16(_mm_packs_epi32(iv0, iv1), vmin0), vmax_srgb);
#if defined(__x86_64__) || defined(_M_X64)
						const uint64_t q0 = (uint64_t)_mm_cvtsi128_si64(p16);
						const uint64_t q1 = (uint64_t)_mm_extract_epi64(p16, 1);
						const uint32_t out0 = (uint32_t)lut[q0 & 0xFFFFu] | ((uint32_t)lut[(q0 >> 16) & 0xFFFFu] << 8) |
							((uint32_t)lut[(q0 >> 32) & 0xFFFFu] << 16) | ((uint32_t)(q0 >> 48) << 24);
						const uint32_t out1 = (uint32_t)lut[q1 & 0xFFFFu] | ((uint32_t)lut[(q1 >> 16) & 0xFFFFu] << 8) |
							((uint32_t)lut[(q1 >> 32) & 0xFFFFu] << 16) | ((uint32_t)(q1 >> 48) << 24);
#else
						const uint32_t rg0 = (uint32_t)_mm_cvtsi128_si32(p16);
						const uint32_t ba0 = (uint32_t)_mm_extract_epi32(p16, 1);
						const uint32_t rg1 = (uint32_t)_mm_extract_epi32(p16, 2);
						const uint32_t ba1 = (uint32_t)_mm_extract_epi32(p16, 3);
						const uint32_t out0 = (uint32_t)lut[rg0 & 0xFFFFu] | ((uint32_t)lut[rg0 >> 16] << 8) |
							((uint32_t)lut[ba0 & 0xFFFFu] << 16) | ((ba0 >> 16) << 24);
						const uint32_t out1 = (uint32_t)lut[rg1 & 0xFFFFu] | ((uint32_t)lut[rg1 >> 16] << 8) |
							((uint32_t)lut[ba1 & 0xFFFFu] << 16) | ((ba1 >> 16) << 24);
#endif
						uint8_t *d = pDst_rgba8 + (size_t)x * 4;
						memcpy(d + 0, &out0, 4);
						memcpy(d + 4, &out1, 4);
					}
					for (; x < width; ++x)
					{
						const float *s = pSrc_rgba + (size_t)x * 4;
						const __m128i iv = sse41_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s), vscale), vhalf));
						const __m128i p16 = _mm_min_epi16(_mm_max_epi16(_mm_packs_epi32(iv, iv), vmin0), vmax_srgb);
#if defined(__x86_64__) || defined(_M_X64)
						const uint64_t q0 = (uint64_t)_mm_cvtsi128_si64(p16);
						const uint32_t out0 = (uint32_t)lut[q0 & 0xFFFFu] | ((uint32_t)lut[(q0 >> 16) & 0xFFFFu] << 8) |
							((uint32_t)lut[(q0 >> 32) & 0xFFFFu] << 16) | ((uint32_t)(q0 >> 48) << 24);
#else
						const uint32_t rg = (uint32_t)_mm_cvtsi128_si32(p16);
						const uint32_t ba = (uint32_t)_mm_extract_epi32(p16, 1);
						const uint32_t out0 = (uint32_t)lut[rg & 0xFFFFu] | ((uint32_t)lut[rg >> 16] << 8) |
							((uint32_t)lut[ba & 0xFFFFu] << 16) | ((ba >> 16) << 24);
#endif
						memcpy(pDst_rgba8 + (size_t)x * 4, &out0, 4);
					}
				}
				else
				{
					for (; x + 2 <= width; x += 2)
					{
						const float *s = pSrc_rgba + (size_t)x * 4;
						const __m128i iv0 = sse41_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s + 0), vscale), vhalf));
						const __m128i iv1 = sse41_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s + 4), vscale), vhalf));
						const __m128i p16 = _mm_min_epi16(_mm_max_epi16(_mm_packs_epi32(iv0, iv1), vmin0), vmax_srgb);
#if defined(__x86_64__) || defined(_M_X64)
						const uint64_t q0 = (uint64_t)_mm_cvtsi128_si64(p16);
						const uint64_t q1 = (uint64_t)_mm_extract_epi64(p16, 1);
						uint8_t *d = pDst_rgba8 + (size_t)x * 4;
						d[0] = lut[q0 & 0xFFFFu];
						d[1] = lut[(q0 >> 16) & 0xFFFFu];
						d[2] = lut[(q0 >> 32) & 0xFFFFu];
						d[4] = lut[q1 & 0xFFFFu];
						d[5] = lut[(q1 >> 16) & 0xFFFFu];
						d[6] = lut[(q1 >> 32) & 0xFFFFu];
#else
						const uint32_t rg0 = (uint32_t)_mm_cvtsi128_si32(p16);
						const uint32_t ba0 = (uint32_t)_mm_extract_epi32(p16, 1);
						const uint32_t rg1 = (uint32_t)_mm_extract_epi32(p16, 2);
						const uint32_t ba1 = (uint32_t)_mm_extract_epi32(p16, 3);
						uint8_t *d = pDst_rgba8 + (size_t)x * 4;
						d[0] = lut[rg0 & 0xFFFFu];
						d[1] = lut[rg0 >> 16];
						d[2] = lut[ba0 & 0xFFFFu];
						d[4] = lut[rg1 & 0xFFFFu];
						d[5] = lut[rg1 >> 16];
						d[6] = lut[ba1 & 0xFFFFu];
#endif
					}
					for (; x < width; ++x)
					{
						const float *s = pSrc_rgba + (size_t)x * 4;
						const __m128i iv = sse41_cvttps_epi32(_mm_add_ps(_mm_mul_ps(_mm_loadu_ps(s), vscale), vhalf));
						const __m128i p16 = _mm_min_epi16(_mm_max_epi16(_mm_packs_epi32(iv, iv), vmin0), vmax_srgb);
#if defined(__x86_64__) || defined(_M_X64)
						const uint64_t q0 = (uint64_t)_mm_cvtsi128_si64(p16);
						uint8_t *d = pDst_rgba8 + (size_t)x * 4;
						d[0] = lut[q0 & 0xFFFFu];
						d[1] = lut[(q0 >> 16) & 0xFFFFu];
						d[2] = lut[(q0 >> 32) & 0xFFFFu];
#else
						const uint32_t rg = (uint32_t)_mm_cvtsi128_si32(p16);
						const uint32_t ba = (uint32_t)_mm_extract_epi32(p16, 1);
						uint8_t *d = pDst_rgba8 + (size_t)x * 4;
						d[0] = lut[rg & 0xFFFFu];
						d[1] = lut[rg >> 16];
						d[2] = lut[ba & 0xFFFFu];
#endif
					}
				}
#elif BASISU_FAST_RESAMPLER_USE_NEON
				const float scale_arr[4] = { (float)max_idx, (float)max_idx, (float)max_idx, 255.0f };
				const float32x4_t vscale = vld1q_f32(scale_arr);
				const float32x4_t vhalf = vdupq_n_f32(0.5f);
				const int32x4_t vmin0 = vdupq_n_s32(0);
				const int32_t max_arr[4] = { max_idx, max_idx, max_idx, 255 };
				const int32x4_t vmax_srgb = vld1q_s32(max_arr);
				if (num_comps == 4)
				{
					for (; x + 2 <= width; x += 2)
					{
						const float *s = pSrc_rgba + (size_t)x * 4;
						const int32x4_t iv0 = vminq_s32(vmaxq_s32(vcvtq_s32_f32(vaddq_f32(vmulq_f32(vld1q_f32(s + 0), vscale), vhalf)), vmin0), vmax_srgb);
						const int32x4_t iv1 = vminq_s32(vmaxq_s32(vcvtq_s32_f32(vaddq_f32(vmulq_f32(vld1q_f32(s + 4), vscale), vhalf)), vmin0), vmax_srgb);
						uint8_t *d = pDst_rgba8 + (size_t)x * 4;
#if BASISU_FR_LITTLE_ENDIAN
						const uint32_t out0 = (uint32_t)lut[vgetq_lane_s32(iv0, 0)] | ((uint32_t)lut[vgetq_lane_s32(iv0, 1)] << 8) |
							((uint32_t)lut[vgetq_lane_s32(iv0, 2)] << 16) | ((uint32_t)vgetq_lane_s32(iv0, 3) << 24);
						const uint32_t out1 = (uint32_t)lut[vgetq_lane_s32(iv1, 0)] | ((uint32_t)lut[vgetq_lane_s32(iv1, 1)] << 8) |
							((uint32_t)lut[vgetq_lane_s32(iv1, 2)] << 16) | ((uint32_t)vgetq_lane_s32(iv1, 3) << 24);
						memcpy(d + 0, &out0, 4);
						memcpy(d + 4, &out1, 4);
#else
						d[0] = lut[vgetq_lane_s32(iv0, 0)]; d[1] = lut[vgetq_lane_s32(iv0, 1)]; d[2] = lut[vgetq_lane_s32(iv0, 2)]; d[3] = (uint8_t)vgetq_lane_s32(iv0, 3);
						d[4] = lut[vgetq_lane_s32(iv1, 0)]; d[5] = lut[vgetq_lane_s32(iv1, 1)]; d[6] = lut[vgetq_lane_s32(iv1, 2)]; d[7] = (uint8_t)vgetq_lane_s32(iv1, 3);
#endif
					}
					for (; x < width; ++x)
					{
						const float *s = pSrc_rgba + (size_t)x * 4;
						const int32x4_t iv = vminq_s32(vmaxq_s32(vcvtq_s32_f32(vaddq_f32(vmulq_f32(vld1q_f32(s), vscale), vhalf)), vmin0), vmax_srgb);
						uint8_t *d = pDst_rgba8 + (size_t)x * 4;
						d[0] = lut[vgetq_lane_s32(iv, 0)];
						d[1] = lut[vgetq_lane_s32(iv, 1)];
						d[2] = lut[vgetq_lane_s32(iv, 2)];
						d[3] = (uint8_t)vgetq_lane_s32(iv, 3);
					}
				}
				else
				{
					for (; x + 2 <= width; x += 2)
					{
						const float *s = pSrc_rgba + (size_t)x * 4;
						const int32x4_t iv0 = vminq_s32(vmaxq_s32(vcvtq_s32_f32(vaddq_f32(vmulq_f32(vld1q_f32(s + 0), vscale), vhalf)), vmin0), vmax_srgb);
						const int32x4_t iv1 = vminq_s32(vmaxq_s32(vcvtq_s32_f32(vaddq_f32(vmulq_f32(vld1q_f32(s + 4), vscale), vhalf)), vmin0), vmax_srgb);
						uint8_t *d = pDst_rgba8 + (size_t)x * 4;
						d[0] = lut[vgetq_lane_s32(iv0, 0)];
						d[1] = lut[vgetq_lane_s32(iv0, 1)];
						d[2] = lut[vgetq_lane_s32(iv0, 2)];
						d[4] = lut[vgetq_lane_s32(iv1, 0)];
						d[5] = lut[vgetq_lane_s32(iv1, 1)];
						d[6] = lut[vgetq_lane_s32(iv1, 2)];
					}
					for (; x < width; ++x)
					{
						const float *s = pSrc_rgba + (size_t)x * 4;
						const int32x4_t iv = vminq_s32(vmaxq_s32(vcvtq_s32_f32(vaddq_f32(vmulq_f32(vld1q_f32(s), vscale), vhalf)), vmin0), vmax_srgb);
						uint8_t *d = pDst_rgba8 + (size_t)x * 4;
						d[0] = lut[vgetq_lane_s32(iv, 0)];
						d[1] = lut[vgetq_lane_s32(iv, 1)];
						d[2] = lut[vgetq_lane_s32(iv, 2)];
					}
				}
#endif
			}
#else
			BASISU_NOTE_UNUSED(use_simd);
#endif
			if (num_comps == 4)
			{
				for (; x < width; ++x)
				{
					const float *s = pSrc_rgba + (size_t)x * 4;
					uint8_t *d = pDst_rgba8 + (size_t)x * 4;
					d[0] = lut[clamp<int>((int)((float)max_idx * s[0] + .5f), 0, max_idx)];
					d[1] = lut[clamp<int>((int)((float)max_idx * s[1] + .5f), 0, max_idx)];
					d[2] = lut[clamp<int>((int)((float)max_idx * s[2] + .5f), 0, max_idx)];
					d[3] = (uint8_t)clamp<int>((int)(255.0f * s[3] + .5f), 0, 255);
				}
			}
			else
			{
				for (; x < width; ++x)
				{
					const float *s = pSrc_rgba + (size_t)x * 4;
					uint8_t *d = pDst_rgba8 + (size_t)x * 4;
					d[0] = lut[clamp<int>((int)((float)max_idx * s[0] + .5f), 0, max_idx)];
					d[1] = lut[clamp<int>((int)((float)max_idx * s[1] + .5f), 0, max_idx)];
					d[2] = lut[clamp<int>((int)((float)max_idx * s[2] + .5f), 0, max_idx)];
				}
			}
		}

		struct Scoped_Float_Buf
		{
			float *p;
			Scoped_Float_Buf() : p(NULL) {}
			~Scoped_Float_Buf() { free(p); }
			Scoped_Float_Buf(const Scoped_Float_Buf &) = delete;
			Scoped_Float_Buf &operator=(const Scoped_Float_Buf &) = delete;
			bool alloc(size_t count)
			{
				p = (float *)calloc(count, sizeof(float));
				return p != NULL;
			}
		};

	} // anonymous namespace

	Resampler::Status fast_resample_rgba8(
		const uint8_t *pSrc_rgba8, uint32_t src_w, uint32_t src_h, uint32_t src_row_pitch_pixels,
		uint8_t *pDst_rgba8, uint32_t dst_w, uint32_t dst_h, uint32_t dst_row_pitch_pixels,
		bool srgb, const char *pFilter_name,
		float filter_scale_x, float filter_scale_y,
		Resampler::Boundary_Op boundary_op,
		uint32_t num_comps,
		const float *pSrgb_to_linear_lut,
		const float *pU8_to_linear_lut,
		const uint8_t *pLinear_to_srgb_lut, int linear_to_srgb_lut_size)
	{
		if (!pSrc_rgba8 || !pDst_rgba8 || (pSrc_rgba8 == pDst_rgba8) ||
			(srgb && (!pSrgb_to_linear_lut || !pLinear_to_srgb_lut || (linear_to_srgb_lut_size < 2) || ((num_comps == 4) && !pU8_to_linear_lut))) ||
			(src_w == 0) || (src_h == 0) || (dst_w == 0) || (dst_h == 0) ||
			(src_w > BASISU_RESAMPLER_MAX_DIMENSION) || (src_h > BASISU_RESAMPLER_MAX_DIMENSION) ||
			(dst_w > BASISU_RESAMPLER_MAX_DIMENSION) || (dst_h > BASISU_RESAMPLER_MAX_DIMENSION) ||
			(src_row_pitch_pixels < src_w) || (dst_row_pitch_pixels < dst_w) ||
			((num_comps != 3) && (num_comps != 4)))
		{
			return Resampler::STATUS_OUT_OF_MEMORY;
		}

		if (pFilter_name == NULL)
			pFilter_name = BASISU_RESAMPLER_DEFAULT_FILTER;

		const int filter_idx = find_resample_filter(pFilter_name);
		if (filter_idx < 0)
			return Resampler::STATUS_BAD_FILTER_NAME;

		Resample_Real(*func)(Resample_Real) = g_resample_filters[filter_idx].func;
		const Resample_Real support = g_resample_filters[filter_idx].support;

		Clist_Guard clist_x(Resampler::make_clist((int)src_w, (int)dst_w, boundary_op, func, support, filter_scale_x, 0.0f));
		if (!clist_x.p)
			return Resampler::STATUS_OUT_OF_MEMORY;

		Clist_Guard clist_y(Resampler::make_clist((int)src_h, (int)dst_h, boundary_op, func, support, filter_scale_y, 0.0f));
		if (!clist_y.p)
			return Resampler::STATUS_OUT_OF_MEMORY;

		const int64_t x_ops = count_clist_ops(clist_x.p, dst_w);
		const int64_t y_ops = count_clist_ops(clist_y.p, dst_h);
		const int64_t xy_ops = x_ops * (int64_t)src_h + (4LL * y_ops * (int64_t)dst_w) / 3LL;
		const int64_t yx_ops = (4LL * y_ops * (int64_t)src_w) / 3LL + x_ops * (int64_t)dst_h;
		const bool delay_x = (xy_ops > yx_ops) || ((xy_ops == yx_ops) && (src_w < dst_w));

		const bool use_simd = fast_resampler_get_simd_enabled();
		X_Plan x_plan;
		if (use_simd)
		{
			if (!x_plan.build(clist_x.p, dst_w))
				return Resampler::STATUS_OUT_OF_MEMORY;
		}

		uint32_t max_y_taps = 0;
		for (uint32_t dy = 0; dy < dst_h; dy++)
			if (clist_y.p[dy].n > max_y_taps)
				max_y_taps = clist_y.p[dy].n;

		Scoped_Float_Buf dst_f4;
		if (!dst_f4.alloc((size_t)dst_w * 4))
			return Resampler::STATUS_OUT_OF_MEMORY;

		Rolling_Row_Cache cache;
		const float *rows[FAST_Y_CHUNK];
		float weights[FAST_Y_CHUNK];
		uint32_t chunk_gen = 0;

		if (!delay_x)
		{
			// X-first (all downscales and 1x blurs): cache X-resampled float4 rows of width dst_w.
			Scoped_Float_Buf src_f4;
			if (!src_f4.alloc((size_t)src_w * 4) || !cache.init(src_h, dst_w, max_y_taps))
				return Resampler::STATUS_OUT_OF_MEMORY;

			for (uint32_t dy = 0; dy < dst_h; dy++)
			{
				const Resampler::Contrib_List &cl = clist_y.p[dy];
				const uint32_t n = cl.n;
#if BASISU_FAST_RESAMPLER_HAS_SIMD
				if (use_simd && (n > 0))
					g_fast_resampler_simd_y_calls.fetch_add(1, std::memory_order_relaxed);
#endif
				for (uint32_t base = 0; base < n; base += FAST_Y_CHUNK)
				{
					const uint32_t chunk_n = (n - base < FAST_Y_CHUNK) ? (n - base) : FAST_Y_CHUNK;
					const bool is_first = (base == 0);
					const bool is_last = (base + chunk_n == n);
					++chunk_gen;
					uint32_t overflow_used = 0;

					for (uint32_t k = 0; k < chunk_n; k++)
					{
						const uint32_t sy = cl.p[base + k].pixel;
						rows[k] = cache.get_or_fill(sy, chunk_gen, overflow_used, [&](float *dst_row, uint32_t row_y) {
							convert_rgba8_row_to_float4(src_f4.p, pSrc_rgba8 + (size_t)row_y * src_row_pitch_pixels * 4,
								src_w, srgb, num_comps, pSrgb_to_linear_lut, pU8_to_linear_lut, use_simd);
							resample_x_rgba(dst_row, src_f4.p, clist_x.p, dst_w, &x_plan, use_simd);
						});
						if (!rows[k])
							return Resampler::STATUS_OUT_OF_MEMORY;
						weights[k] = cl.p[base + k].weight;
					}

					accumulate_y_chunk(dst_f4.p, rows, weights, chunk_n, dst_w * 4, is_first, is_last, use_simd);
				}

				convert_float4_row_to_rgba8(pDst_rgba8 + (size_t)dy * dst_row_pitch_pixels * 4, dst_f4.p, dst_w,
					srgb, num_comps, pLinear_to_srgb_lut, linear_to_srgb_lut_size, use_simd);
			}
		}
		else
		{
			// Y-first (upscales): cache converted float4 input rows of width src_w, resample Y -> tmp, then resample X + clamp.
			Scoped_Float_Buf tmp_f4;
			if (!tmp_f4.alloc((size_t)src_w * 4) || !cache.init(src_h, src_w, max_y_taps))
				return Resampler::STATUS_OUT_OF_MEMORY;

			for (uint32_t dy = 0; dy < dst_h; dy++)
			{
				const Resampler::Contrib_List &cl = clist_y.p[dy];
				const uint32_t n = cl.n;
#if BASISU_FAST_RESAMPLER_HAS_SIMD
				if (use_simd && (n > 0))
					g_fast_resampler_simd_y_calls.fetch_add(1, std::memory_order_relaxed);
#endif
				for (uint32_t base = 0; base < n; base += FAST_Y_CHUNK)
				{
					const uint32_t chunk_n = (n - base < FAST_Y_CHUNK) ? (n - base) : FAST_Y_CHUNK;
					const bool is_first = (base == 0);
					++chunk_gen;
					uint32_t overflow_used = 0;

					for (uint32_t k = 0; k < chunk_n; k++)
					{
						const uint32_t sy = cl.p[base + k].pixel;
						rows[k] = cache.get_or_fill(sy, chunk_gen, overflow_used, [&](float *dst_row, uint32_t row_y) {
							convert_rgba8_row_to_float4(dst_row, pSrc_rgba8 + (size_t)row_y * src_row_pitch_pixels * 4,
								src_w, srgb, num_comps, pSrgb_to_linear_lut, pU8_to_linear_lut, use_simd);
						});
						if (!rows[k])
							return Resampler::STATUS_OUT_OF_MEMORY;
						weights[k] = cl.p[base + k].weight;
					}

					accumulate_y_chunk(tmp_f4.p, rows, weights, chunk_n, src_w * 4, is_first, false, use_simd);
				}

				resample_x_rgba(dst_f4.p, tmp_f4.p, clist_x.p, dst_w, &x_plan, use_simd);
				clamp_buf_01(dst_f4.p, dst_w * 4, use_simd);
				convert_float4_row_to_rgba8(pDst_rgba8 + (size_t)dy * dst_row_pitch_pixels * 4, dst_f4.p, dst_w,
					srgb, num_comps, pLinear_to_srgb_lut, linear_to_srgb_lut_size, use_simd);
			}
		}

		return Resampler::STATUS_OKAY;
	}

	Resampler::Status fast_resample_rgba_f32(
		const float *pSrc_rgba, uint32_t src_w, uint32_t src_h, uint32_t src_row_pitch_pixels,
		float *pDst_rgba, uint32_t dst_w, uint32_t dst_h, uint32_t dst_row_pitch_pixels,
		const char *pFilter_name,
		float filter_scale_x, float filter_scale_y,
		Resampler::Boundary_Op boundary_op,
		uint32_t num_comps)
	{
		if (!pSrc_rgba || !pDst_rgba || (pSrc_rgba == pDst_rgba) ||
			(src_w == 0) || (src_h == 0) || (dst_w == 0) || (dst_h == 0) ||
			(src_w > BASISU_RESAMPLER_MAX_DIMENSION) || (src_h > BASISU_RESAMPLER_MAX_DIMENSION) ||
			(dst_w > BASISU_RESAMPLER_MAX_DIMENSION) || (dst_h > BASISU_RESAMPLER_MAX_DIMENSION) ||
			(src_row_pitch_pixels < src_w) || (dst_row_pitch_pixels < dst_w) ||
			((num_comps != 3) && (num_comps != 4)))
		{
			return Resampler::STATUS_OUT_OF_MEMORY;
		}

		if (pFilter_name == NULL)
			pFilter_name = BASISU_RESAMPLER_DEFAULT_FILTER;

		const int filter_idx = find_resample_filter(pFilter_name);
		if (filter_idx < 0)
			return Resampler::STATUS_BAD_FILTER_NAME;

		Resample_Real(*func)(Resample_Real) = g_resample_filters[filter_idx].func;
		const Resample_Real support = g_resample_filters[filter_idx].support;

		Clist_Guard clist_x(Resampler::make_clist((int)src_w, (int)dst_w, boundary_op, func, support, filter_scale_x, 0.0f));
		if (!clist_x.p)
			return Resampler::STATUS_OUT_OF_MEMORY;

		Clist_Guard clist_y(Resampler::make_clist((int)src_h, (int)dst_h, boundary_op, func, support, filter_scale_y, 0.0f));
		if (!clist_y.p)
			return Resampler::STATUS_OUT_OF_MEMORY;

		const int64_t x_ops = count_clist_ops(clist_x.p, dst_w);
		const int64_t y_ops = count_clist_ops(clist_y.p, dst_h);
		const int64_t xy_ops = x_ops * (int64_t)src_h + (4LL * y_ops * (int64_t)dst_w) / 3LL;
		const int64_t yx_ops = (4LL * y_ops * (int64_t)src_w) / 3LL + x_ops * (int64_t)dst_h;
		const bool delay_x = (xy_ops > yx_ops) || ((xy_ops == yx_ops) && (src_w < dst_w));

		const bool use_simd = fast_resampler_get_simd_enabled();
		X_Plan x_plan;
		if (use_simd)
		{
			if (!x_plan.build(clist_x.p, dst_w))
				return Resampler::STATUS_OUT_OF_MEMORY;
		}

		Scoped_Float_Buf dst_tmp_f4;
		if (num_comps == 3)
		{
			if (!dst_tmp_f4.alloc((size_t)dst_w * 4))
				return Resampler::STATUS_OUT_OF_MEMORY;
		}

		const float *rows[FAST_Y_CHUNK];
		float weights[FAST_Y_CHUNK];

		if (!delay_x)
		{
			// X-first: zero input copy; cache X-resampled float4 rows of width dst_w; write directly into pDst_rgba for 4-comp.
			uint32_t max_y_taps = 0;
			for (uint32_t dy = 0; dy < dst_h; dy++)
				if (clist_y.p[dy].n > max_y_taps)
					max_y_taps = clist_y.p[dy].n;

			Rolling_Row_Cache cache;
			if (!cache.init(src_h, dst_w, max_y_taps))
				return Resampler::STATUS_OUT_OF_MEMORY;

			uint32_t chunk_gen = 0;
			for (uint32_t dy = 0; dy < dst_h; dy++)
			{
				const Resampler::Contrib_List &cl = clist_y.p[dy];
				const uint32_t n = cl.n;
				float *dst_row = (num_comps == 4) ? (pDst_rgba + (size_t)dy * dst_row_pitch_pixels * 4) : dst_tmp_f4.p;
#if BASISU_FAST_RESAMPLER_HAS_SIMD
				if (use_simd && (n > 0))
					g_fast_resampler_simd_y_calls.fetch_add(1, std::memory_order_relaxed);
#endif
				for (uint32_t base = 0; base < n; base += FAST_Y_CHUNK)
				{
					const uint32_t chunk_n = (n - base < FAST_Y_CHUNK) ? (n - base) : FAST_Y_CHUNK;
					const bool is_first = (base == 0);
					++chunk_gen;
					uint32_t overflow_used = 0;

					for (uint32_t k = 0; k < chunk_n; k++)
					{
						const uint32_t sy = cl.p[base + k].pixel;
						rows[k] = cache.get_or_fill(sy, chunk_gen, overflow_used, [&](float *cache_row, uint32_t row_y) {
							resample_x_rgba(cache_row, pSrc_rgba + (size_t)row_y * src_row_pitch_pixels * 4,
								clist_x.p, dst_w, &x_plan, use_simd);
						});
						if (!rows[k])
							return Resampler::STATUS_OUT_OF_MEMORY;
						weights[k] = cl.p[base + k].weight;
					}

					accumulate_y_chunk(dst_row, rows, weights, chunk_n, dst_w * 4, is_first, false, use_simd);
				}

				if (num_comps == 3)
				{
					float *out_row = pDst_rgba + (size_t)dy * dst_row_pitch_pixels * 4;
					for (uint32_t x = 0; x < dst_w; x++)
					{
						out_row[(size_t)x * 4 + 0] = dst_row[(size_t)x * 4 + 0];
						out_row[(size_t)x * 4 + 1] = dst_row[(size_t)x * 4 + 1];
						out_row[(size_t)x * 4 + 2] = dst_row[(size_t)x * 4 + 2];
					}
				}
			}
		}
		else
		{
			// Y-first (upscales): ZERO row cache needed — read directly from pSrc_rgba, write into 1 tmp row, resample X directly into pDst_rgba!
			Scoped_Float_Buf tmp_f4;
			if (!tmp_f4.alloc((size_t)src_w * 4))
				return Resampler::STATUS_OUT_OF_MEMORY;

			for (uint32_t dy = 0; dy < dst_h; dy++)
			{
				const Resampler::Contrib_List &cl = clist_y.p[dy];
				const uint32_t n = cl.n;
#if BASISU_FAST_RESAMPLER_HAS_SIMD
				if (use_simd && (n > 0))
					g_fast_resampler_simd_y_calls.fetch_add(1, std::memory_order_relaxed);
#endif
				for (uint32_t base = 0; base < n; base += FAST_Y_CHUNK)
				{
					const uint32_t chunk_n = (n - base < FAST_Y_CHUNK) ? (n - base) : FAST_Y_CHUNK;
					const bool is_first = (base == 0);

					for (uint32_t k = 0; k < chunk_n; k++)
					{
						rows[k] = pSrc_rgba + (size_t)cl.p[base + k].pixel * src_row_pitch_pixels * 4;
						weights[k] = cl.p[base + k].weight;
					}

					accumulate_y_chunk(tmp_f4.p, rows, weights, chunk_n, src_w * 4, is_first, false, use_simd);
				}

				float *dst_row = (num_comps == 4) ? (pDst_rgba + (size_t)dy * dst_row_pitch_pixels * 4) : dst_tmp_f4.p;
				resample_x_rgba(dst_row, tmp_f4.p, clist_x.p, dst_w, &x_plan, use_simd);

				if (num_comps == 3)
				{
					float *out_row = pDst_rgba + (size_t)dy * dst_row_pitch_pixels * 4;
					for (uint32_t x = 0; x < dst_w; x++)
					{
						out_row[(size_t)x * 4 + 0] = dst_row[(size_t)x * 4 + 0];
						out_row[(size_t)x * 4 + 1] = dst_row[(size_t)x * 4 + 1];
						out_row[(size_t)x * 4 + 2] = dst_row[(size_t)x * 4 + 2];
					}
				}
			}
		}

		return Resampler::STATUS_OKAY;
	}

} // namespace basisu
