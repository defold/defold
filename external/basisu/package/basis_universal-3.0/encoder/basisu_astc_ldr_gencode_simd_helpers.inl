// File: basisu_astc_ldr_gencode_simd_helpers.inl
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
// Shared pure-C++17 internal-linkage scalar edge-case fallbacks and tiny bit/memory helpers
// used by basisu_astc_ldr_gencode_sse41_kernels.inl (both hardware SSE4.1 and scalar_emu)
// and ARM64 NEON kernels in basisu_astc_ldr_gencode_simd_kernels.inl.
// Zero SIMD intrinsics, zero <intrin.h> dependency, zero external symbols.

	static inline float scalar_clampf_nan_lo(float v, float lo, float hi)
	{
		if (!(v > lo))
			return lo;
		if (v > hi)
			return hi;
		return v;
	}

	static inline uint32_t simd_ctz32(uint32_t m)
	{
#if defined(__GNUC__) || defined(__clang__)
		return (uint32_t)__builtin_ctz(m);
#else
		// Portable branchless De Bruijn CTZ for non-zero 32-bit masks (avoids <intrin.h> / __m128 pollution).
		static const uint8_t s_debruijn32[32] = {
			0, 1, 28, 2, 29, 14, 24, 3, 30, 22, 20, 15, 25, 17, 4, 8,
			31, 27, 13, 23, 21, 19, 16, 7, 26, 12, 18, 6, 11, 5, 10, 9
		};
		return (uint32_t)s_debruijn32[((uint32_t)(m & (0u - m)) * 0x077CB531u) >> 27];
#endif
	}

	static inline uint32_t simd_load_u32(const void* p)
	{
		uint32_t v;
		memcpy(&v, p, sizeof(uint32_t));
		return v;
	}

	static inline uint64_t simd_eval_rgba_u64_scalar(
		const uint8_t dec_c[4],
		const uint8_t px[4],
		const uint32_t cw[4],
		bool dual_plane,
		uint32_t plane,
		uint32_t ccs)
	{
		if (!dual_plane)
		{
			const int dr = (int)dec_c[0] - (int)px[0];
			const int dg = (int)dec_c[1] - (int)px[1];
			const int db = (int)dec_c[2] - (int)px[2];
			const int da = (int)dec_c[3] - (int)px[3];
			return (uint64_t)(dr * dr) * cw[0] + (uint64_t)(dg * dg) * cw[1] +
				(uint64_t)(db * db) * cw[2] + (uint64_t)(da * da) * cw[3];
		}
		if (plane == 1u)
		{
			const int d = (int)dec_c[ccs] - (int)px[ccs];
			return (uint64_t)(d * d) * cw[ccs];
		}
		uint64_t e = 0;
		if (ccs != 0u) { const int d = (int)dec_c[0] - (int)px[0]; e += (uint64_t)(d * d) * cw[0]; }
		if (ccs != 1u) { const int d = (int)dec_c[1] - (int)px[1]; e += (uint64_t)(d * d) * cw[1]; }
		if (ccs != 2u) { const int d = (int)dec_c[2] - (int)px[2]; e += (uint64_t)(d * d) * cw[2]; }
		if (ccs != 3u) { const int d = (int)dec_c[3] - (int)px[3]; e += (uint64_t)(d * d) * cw[3]; }
		return e;
	}

	// Degenerate small-count (< 8 pixels) fallback for eval_wsse_with_weights.
	static uint64_t scalar_eval_wsse_with_weights(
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
		const uint32_t cw[4])
	{
		if ((num_parts <= 1u) || !pPart_map)
			pPart_map = s_zero_part_map;

		int ep16[4][4][2];
		for (uint32_t p = 0; p < num_parts; p++)
		{
			for (uint32_t c = 0; c < 4u; c++)
			{
				const int l = ep8[p][c][0];
				const int h = ep8[p][c][1];
				if (is_srgb)
				{
					ep16[p][c][0] = (l << 8) | 0x80;
					ep16[p][c][1] = (h << 8) | 0x80;
				}
				else
				{
					ep16[p][c][0] = (l << 8) | l;
					ep16[p][c][1] = (h << 8) | h;
				}
			}
		}

		const uint32_t wr = cw[0], wg = cw[1], wb = cw[2], wa = cw[3];
		const bool unit_cw = (wr == 1u) && (wg == 1u) && (wb == 1u) && (wa == 1u);
		const uint8_t* pwr = (dual_plane && (ccs == 0u)) ? pW1 : pW0;
		const uint8_t* pwg = (dual_plane && (ccs == 1u)) ? pW1 : pW0;
		const uint8_t* pwb = (dual_plane && (ccs == 2u)) ? pW1 : pW0;
		const uint8_t* pwa = (dual_plane && (ccs == 3u)) ? pW1 : pW0;

		if (num_parts <= 1u)
		{
			const int r0 = ep16[0][0][0] * 64 + 32, dr_e = ep16[0][0][1] - ep16[0][0][0];
			const int g0 = ep16[0][1][0] * 64 + 32, dg_e = ep16[0][1][1] - ep16[0][1][0];
			const int b0 = ep16[0][2][0] * 64 + 32, db_e = ep16[0][2][1] - ep16[0][2][0];
			const int a0 = ep16[0][3][0] * 64 + 32, da_e = ep16[0][3][1] - ep16[0][3][0];
			if (unit_cw)
			{
				uint32_t total = 0;
				for (uint32_t i = 0; i < num_pixels; i++)
				{
					const int dr = (int)((uint32_t)(r0 + dr_e * (int)pwr[i]) >> 14) - (int)src_u8[0][i];
					const int dg = (int)((uint32_t)(g0 + dg_e * (int)pwg[i]) >> 14) - (int)src_u8[1][i];
					const int db = (int)((uint32_t)(b0 + db_e * (int)pwb[i]) >> 14) - (int)src_u8[2][i];
					const int da = (int)((uint32_t)(a0 + da_e * (int)pwa[i]) >> 14) - (int)src_u8[3][i];
					total += (uint32_t)(dr * dr + dg * dg + db * db + da * da);
				}
				return (uint64_t)total;
			}
			uint64_t total = 0;
			for (uint32_t i = 0; i < num_pixels; i++)
			{
				const int dr = (int)((uint32_t)(r0 + dr_e * (int)pwr[i]) >> 14) - (int)src_u8[0][i];
				const int dg = (int)((uint32_t)(g0 + dg_e * (int)pwg[i]) >> 14) - (int)src_u8[1][i];
				const int db = (int)((uint32_t)(b0 + db_e * (int)pwb[i]) >> 14) - (int)src_u8[2][i];
				const int da = (int)((uint32_t)(a0 + da_e * (int)pwa[i]) >> 14) - (int)src_u8[3][i];
				total += (uint64_t)(dr * dr) * wr + (uint64_t)(dg * dg) * wg +
				         (uint64_t)(db * db) * wb + (uint64_t)(da * da) * wa;
			}
			return total;
		}
		else
		{
			uint64_t total = 0;
			for (uint32_t i = 0; i < num_pixels; i++)
			{
				const auto& ep = ep16[pPart_map[i]];
				const uint32_t rw = pwr[i], gw_ = pwg[i], bw_ = pwb[i], aw = pwa[i];
				const int dr = (int)(((uint32_t)ep[0][0] * (64u - rw)  + (uint32_t)ep[0][1] * rw  + 32u) >> 14) - (int)src_u8[0][i];
				const int dg = (int)(((uint32_t)ep[1][0] * (64u - gw_) + (uint32_t)ep[1][1] * gw_ + 32u) >> 14) - (int)src_u8[1][i];
				const int db = (int)(((uint32_t)ep[2][0] * (64u - bw_) + (uint32_t)ep[2][1] * bw_ + 32u) >> 14) - (int)src_u8[2][i];
				const int da = (int)(((uint32_t)ep[3][0] * (64u - aw)  + (uint32_t)ep[3][1] * aw  + 32u) >> 14) - (int)src_u8[3][i];
				total += (uint64_t)(dr * dr) * wr + (uint64_t)(dg * dg) * wg +
				         (uint64_t)(db * db) * wb + (uint64_t)(da * da) * wa;
			}
			return total;
		}
	}

	// Degenerate small-count (< 4 pixels) fallback for compute_ideal_fullres_weights.
	static void scalar_compute_ideal_fullres_weights(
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
		float out_w1[MAX_BLOCK_PIXELS])
	{
		if ((num_parts <= 1u) || !pPart_map)
			pPart_map = s_zero_part_map;

		for (uint32_t i = 0; i < num_pixels; i++)
		{
			const uint32_t p = (num_parts > 1u) ? (uint32_t)pPart_map[i] : 0u;
			const float* d0 = dir0[p];
			const float* e0 = ep0_f[p];
			const float dot0 =
				(ch_buf[0][i] - e0[0]) * d0[0] +
				(ch_buf[1][i] - e0[1]) * d0[1] +
				(ch_buf[2][i] - e0[2]) * d0[2] +
				(ch_buf[3][i] - e0[3]) * d0[3];
			out_w0[i] = scalar_clampf_nan_lo(dot0 * inv_len2_0[p], 0.0f, 64.0f);
			if (dual_plane && out_w1)
				out_w1[i] = scalar_clampf_nan_lo((ch_buf[ccs][i] - e0[ccs]) * inv_d1[p], 0.0f, 64.0f);
		}
	}

	// Rare catastrophic-cancellation exact fallback for solve_rgb_base_scale_ls.
	static void scalar_solve_rgb_base_scale_ls(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		const float* pT0,
		const float* pT1,
		bool dual_plane,
		uint32_t ccs,
		uint32_t count,
		const uint8_t* pIndices,
		const float cw_f[4],
		float out_lo[4],
		float out_hi[4])
	{
		double s_uu[3] = { 0, 0, 0 }, s_ut[3] = { 0, 0, 0 }, s_tt[3] = { 0, 0, 0 };
		double s_up[3] = { 0, 0, 0 }, s_tp[3] = { 0, 0, 0 };
		double s_pp = 0.0;
		const bool is_dp = dual_plane && (pT1 != nullptr) && (ccs < 3u);
		const double cw0 = (double)cw_f[0], cw1 = (double)cw_f[1], cw2 = (double)cw_f[2];

		if (!is_dp)
		{
			double suu = 0.0, sut = 0.0, stt = 0.0;
			double sup0 = 0.0, sup1 = 0.0, sup2 = 0.0;
			double stp0 = 0.0, stp1 = 0.0, stp2 = 0.0;
			for (uint32_t k = 0; k < count; k++)
			{
				const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
				const double t = (double)pT0[idx];
				const double u = 1.0 - t;
				const double p0 = (double)ch_buf[0][idx];
				const double p1 = (double)ch_buf[1][idx];
				const double p2 = (double)ch_buf[2][idx];
				suu += u * u; sut += u * t; stt += t * t;
				sup0 += u * p0; sup1 += u * p1; sup2 += u * p2;
				stp0 += t * p0; stp1 += t * p1; stp2 += t * p2;
				s_pp += cw0 * p0 * p0 + cw1 * p1 * p1 + cw2 * p2 * p2;
			}
			s_uu[0] = s_uu[1] = s_uu[2] = suu;
			s_ut[0] = s_ut[1] = s_ut[2] = sut;
			s_tt[0] = s_tt[1] = s_tt[2] = stt;
			s_up[0] = sup0; s_up[1] = sup1; s_up[2] = sup2;
			s_tp[0] = stp0; s_tp[1] = stp1; s_tp[2] = stp2;
		}
		else
		{
			for (uint32_t k = 0; k < count; k++)
			{
				const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
				const double t0 = (double)pT0[idx];
				const double t1 = (double)pT1[idx];
				for (uint32_t c = 0; c < 3u; c++)
				{
					const double t = (c == ccs) ? t1 : t0;
					const double u = 1.0 - t;
					const double p = (double)ch_buf[c][idx];
					s_uu[c] += u * u; s_ut[c] += u * t; s_tt[c] += t * t;
					s_up[c] += u * p; s_tp[c] += t * p;
					s_pp += (double)cw_f[c] * p * p;
				}
			}
		}

		if (!(s_pp > 0.0))
		{
			out_lo[0] = out_lo[1] = out_lo[2] = 0.0f;
			out_hi[0] = out_hi[1] = out_hi[2] = 0.0f;
			out_lo[3] = 255.0f;
			out_hi[3] = 255.0f;
			return;
		}

		auto refit_base = [&](double cur_alpha, double out_B[3])
		{
			const double a2 = cur_alpha * cur_alpha;
			const double a2x = 2.0 * cur_alpha;
			if (!is_dp)
			{
				const double denom = a2 * s_uu[0] + a2x * s_ut[0] + s_tt[0];
				const double d255 = 255.0 * denom;
				const double inv_d = (denom > 0.0) ? (1.0 / denom) : 0.0;
				for (uint32_t c = 0; c < 3u; c++)
				{
					const double num = cur_alpha * s_up[c] + s_tp[c];
					out_B[c] = (num <= 0.0) ? 0.0 : ((num >= d255) ? 255.0 : (num * inv_d));
				}
			}
			else
			{
				for (uint32_t c = 0; c < 3u; c++)
				{
					const double denom = a2 * s_uu[c] + a2x * s_ut[c] + s_tt[c];
					const double num = cur_alpha * s_up[c] + s_tp[c];
					if (num <= 0.0) out_B[c] = 0.0;
					else if (num >= 255.0 * denom) out_B[c] = 255.0;
					else out_B[c] = num / denom;
				}
			}
		};

		auto refit_base_exact = [&](double cur_alpha, double out_B[3])
		{
			double denom[3] = { 0.0, 0.0, 0.0 };
			double num[3] = { 0.0, 0.0, 0.0 };
			for (uint32_t k = 0; k < count; k++)
			{
				const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
				const double t0 = (double)pT0[idx];
				const double t1 = is_dp ? (double)pT1[idx] : t0;
				for (uint32_t c = 0; c < 3u; c++)
				{
					const double t = (is_dp && (c == ccs)) ? t1 : t0;
					const double f = (1.0 - t) * cur_alpha + t;
					denom[c] += f * f;
					num[c] += f * (double)ch_buf[c][idx];
				}
			}
			for (uint32_t c = 0; c < 3u; c++)
			{
				if (num[c] <= 0.0) out_B[c] = 0.0;
				else if (num[c] >= 255.0 * denom[c]) out_B[c] = 255.0;
				else out_B[c] = num[c] / denom[c];
			}
		};

		double best_alpha = 255.0 / 256.0;
		double best_f = 1e300;
		auto eval_profile = [&](double cur_alpha) -> double
		{
			const double a2 = cur_alpha * cur_alpha;
			const double a2x = 2.0 * cur_alpha;
			double val = 0.0;
			if (!is_dp)
			{
				const double denom = a2 * s_uu[0] + a2x * s_ut[0] + s_tt[0];
				const double d255 = 255.0 * denom;
				const double inv_d = (denom > 0.0) ? (1.0 / denom) : 0.0;
				const double n0 = cur_alpha * s_up[0] + s_tp[0];
				const double n1 = cur_alpha * s_up[1] + s_tp[1];
				const double n2 = cur_alpha * s_up[2] + s_tp[2];
				const double b0 = (n0 <= 0.0) ? 0.0 : ((n0 >= d255) ? 255.0 : (n0 * inv_d));
				const double b1 = (n1 <= 0.0) ? 0.0 : ((n1 >= d255) ? 255.0 : (n1 * inv_d));
				const double b2 = (n2 <= 0.0) ? 0.0 : ((n2 >= d255) ? 255.0 : (n2 * inv_d));
				val = cw0 * b0 * (b0 * denom - 2.0 * n0)
				    + cw1 * b1 * (b1 * denom - 2.0 * n1)
				    + cw2 * b2 * (b2 * denom - 2.0 * n2);
			}
			else
			{
				const double d0 = a2 * s_uu[0] + a2x * s_ut[0] + s_tt[0];
				const double d1 = a2 * s_uu[1] + a2x * s_ut[1] + s_tt[1];
				const double d2 = a2 * s_uu[2] + a2x * s_ut[2] + s_tt[2];
				const double n0 = cur_alpha * s_up[0] + s_tp[0];
				const double n1 = cur_alpha * s_up[1] + s_tp[1];
				const double n2 = cur_alpha * s_up[2] + s_tp[2];
				const double b0 = (n0 <= 0.0) ? 0.0 : ((n0 >= 255.0 * d0) ? 255.0 : (n0 / d0));
				const double b1 = (n1 <= 0.0) ? 0.0 : ((n1 >= 255.0 * d1) ? 255.0 : (n1 / d1));
				const double b2 = (n2 <= 0.0) ? 0.0 : ((n2 >= 255.0 * d2) ? 255.0 : (n2 / d2));
				val = cw0 * b0 * (b0 * d0 - 2.0 * n0)
				    + cw1 * b1 * (b1 * d1 - 2.0 * n1)
				    + cw2 * b2 * (b2 * d2 - 2.0 * n2);
			}
			if (val < best_f) { best_f = val; best_alpha = cur_alpha; }
			return val;
		};

		auto eval_exact = [&](double cur_alpha) -> double
		{
			double B[3];
			refit_base_exact(cur_alpha, B);
			double val = 0.0;
			for (uint32_t k = 0; k < count; k++)
			{
				const uint32_t idx = pIndices ? (uint32_t)pIndices[k] : k;
				const double t0 = (double)pT0[idx];
				const double t1 = is_dp ? (double)pT1[idx] : t0;
				double pe = 0.0;
				for (uint32_t c = 0; c < 3u; c++)
				{
					const double t = (is_dp && (c == ccs)) ? t1 : t0;
					const double f = (1.0 - t) * cur_alpha + t;
					const double d = f * B[c] - (double)ch_buf[c][idx];
					pe += (double)cw_f[c] * d * d;
				}
				val += pe;
			}
			if (val < best_f) { best_f = val; best_alpha = cur_alpha; }
			return val;
		};

		static const uint32_t NGRID = 9u;
		static const double s_grid_a[NGRID] = {
			0.0 / 8.0, 1.0 / 8.0, 2.0 / 8.0, 3.0 / 8.0,
			4.0 / 8.0, 5.0 / 8.0, 6.0 / 8.0, 7.0 / 8.0, 255.0 / 256.0
		};
		double gf[NGRID];
		uint32_t global_idx = 0;
		double gf_min = 1e300;
		for (uint32_t i = 0; i < NGRID; i++)
		{
			const double v = eval_profile(s_grid_a[i]);
			gf[i] = v;
			if (v < gf_min) { gf_min = v; global_idx = i; }
		}

		const bool use_exact = ((s_pp + gf_min) < (-1e-9 * s_pp));
		if (use_exact)
		{
			best_f = 1e300;
			best_alpha = 255.0 / 256.0;
			global_idx = 0;
			for (uint32_t i = 0; i < NGRID; i++)
			{
				gf[i] = eval_exact(s_grid_a[i]);
				if (gf[i] < gf[global_idx]) global_idx = i;
			}
		}

		uint32_t min_idx[2] = { global_idx, global_idx };
		uint32_t num_mins = 1u;
		double second_f = 1e300;
		for (uint32_t i = 0; i < NGRID; i++)
		{
			if (i == global_idx) continue;
			const bool le_left = (i == 0u) || (gf[i] <= gf[i - 1u]);
			const bool le_right = (i + 1u == NGRID) || (gf[i] <= gf[i + 1u]);
			if (le_left && le_right && (gf[i] < second_f))
			{
				if ((i + 1u == global_idx) || (global_idx + 1u == i)) continue;
				second_f = gf[i]; min_idx[1] = i; num_mins = 2u;
			}
		}

		// 1D minimization via Brent's method (golden-section search + successive parabolic
		// interpolation; R. P. Brent, "Algorithms for Minimization without Derivatives",
		// Prentice-Hall, 1973, Ch. 5, Section 5.8).
		auto eval_obj = [&](double cur_alpha) -> double { return use_exact ? eval_exact(cur_alpha) : eval_profile(cur_alpha); };
		const uint32_t max_brent_iters = use_exact ? 20u : 12u;
		const double brent_tol = use_exact ? 1e-8 : 1e-4;
		for (uint32_t mi = 0; mi < num_mins; mi++)
		{
			static const double c = 0.38196601125010515; // (3 - sqrt(5)) / 2
			const uint32_t ci = min_idx[mi];
			double a = s_grid_a[(ci > 0u) ? (ci - 1u) : 0u];
			double b = s_grid_a[(ci + 1u < NGRID) ? (ci + 1u) : (NGRID - 1u)];
			double x = (ci > 0u && ci + 1u < NGRID) ? s_grid_a[ci] : (a + c * (b - a));
			double w = x, v = x;
			double fx = (ci > 0u && ci + 1u < NGRID) ? gf[ci] : eval_obj(x);
			double fw = fx, fv = fx, d = 0.0, e = 0.0;
			for (uint32_t iter = 0; iter < max_brent_iters; iter++)
			{
				const double m = 0.5 * (a + b);
				const double tol = brent_tol * fabs(x) + (brent_tol * 0.1);
				const double t2 = 2.0 * tol;
				if (fabs(x - m) <= (t2 - 0.5 * (b - a))) break;
				double p = 0.0, q = 0.0, r = 0.0;
				if (fabs(e) > tol)
				{
					r = (x - w) * (fx - fv);
					q = (x - v) * (fx - fw);
					p = (x - v) * q - (x - w) * r;
					q = 2.0 * (q - r);
					if (q > 0.0) p = -p; else q = -q;
					r = e;
					e = d;
				}
				if ((fabs(p) < fabs(0.5 * q * r)) && (p > q * (a - x)) && (p < q * (b - x)))
				{
					d = p / q;
					const double u_try = x + d;
					if (((u_try - a) < t2) || ((b - u_try) < t2)) d = (x < m) ? tol : -tol;
				}
				else
				{
					e = ((x < m) ? b : a) - x;
					d = c * e;
				}
				const double u = (fabs(d) >= tol) ? (x + d) : (x + ((d > 0.0) ? tol : -tol));
				const double fu = eval_obj(u);
				if (fu <= fx) { if (u >= x) a = x; else b = x; v = w; fv = fw; w = x; fw = fx; x = u; fx = fu; }
				else { if (u < x) a = u; else b = u; if ((fu <= fw) || (w == x)) { v = w; fv = fw; w = u; fw = fu; } else if ((fu <= fv) || (v == x) || (v == w)) { v = u; fv = fu; } }
			}
		}

		double best_B[3] = { 0, 0, 0 };
		if (use_exact) refit_base_exact(best_alpha, best_B);
		else refit_base(best_alpha, best_B);
		for (uint32_t c = 0; c < 3u; c++)
		{
			out_hi[c] = (float)best_B[c];
			out_lo[c] = scalar_clampf_nan_lo((float)(best_B[c] * best_alpha), 0.0f, 255.0f);
		}
		out_lo[3] = 255.0f;
		out_hi[3] = 255.0f;
	}
