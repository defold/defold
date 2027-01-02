// basisu_metrics_fast_kernels.inl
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
// Shared W-wide SoA PSNR-HVS / PSNR-HVS-M kernel body (included strictly inside
// an anonymous namespace in basisu_metrics_fast.cpp for W=4 SSE4.1 & NEON, and
// in basisu_metrics_fast_avx2.cpp for W=8 AVX2).
//
// Every arithmetic operation strictly matches encoder/basisu_enc.cpp:3270-3431
// and transcoder/basisu_transcoder.cpp:34864-34893 in exact IEEE-754 float32
// order with ZERO FMA contraction and ZERO reciprocal approximations.

template <typename Traits>
static void psnr_hvs_dct8x8_soa(
	const typename Traits::vec* pIn,
	typename Traits::vec* pOut,
	const basisu::metrics_fast_detail::psnr_hvs_dct8_tables_pod& tbl)
{
	using vec = typename Traits::vec;

	vec work[64];
	const vec vzero = Traits::zero();

	// Horizontal pass: 2 frequencies at a time (10 live vector regs -> zero spills on 16-reg x86-64!).
	// Exact sequential 0.0f + sum_{y=0..7} (in[x][y] * c[v][y]) * a[v].
	// Note: c[0][0..7] == cosf(0.0f) == 1.0f exact, so x * 1.0f == x (0-ULP identical).
	for (uint32_t x = 0; x < 8u; ++x)
	{
		const vec* pRowIn = pIn + x * 8u;
		vec* pRowT = work + x * 8u;

		const vec r0 = pRowIn[0];
		const vec r1 = pRowIn[1];
		const vec r2 = pRowIn[2];
		const vec r3 = pRowIn[3];
		const vec r4 = pRowIn[4];
		const vec r5 = pRowIn[5];
		const vec r6 = pRowIn[6];
		const vec r7 = pRowIn[7];

		// v = 0 (c[0][y] == 1.0f exact) and v = 1
		{
			const float* c1 = tbl.m_c[1];
			vec s0 = vzero, s1 = vzero;
			s0 = Traits::add(s0, r0); s1 = Traits::add(s1, Traits::mul(r0, Traits::splat(c1[0])));
			s0 = Traits::add(s0, r1); s1 = Traits::add(s1, Traits::mul(r1, Traits::splat(c1[1])));
			s0 = Traits::add(s0, r2); s1 = Traits::add(s1, Traits::mul(r2, Traits::splat(c1[2])));
			s0 = Traits::add(s0, r3); s1 = Traits::add(s1, Traits::mul(r3, Traits::splat(c1[3])));
			s0 = Traits::add(s0, r4); s1 = Traits::add(s1, Traits::mul(r4, Traits::splat(c1[4])));
			s0 = Traits::add(s0, r5); s1 = Traits::add(s1, Traits::mul(r5, Traits::splat(c1[5])));
			s0 = Traits::add(s0, r6); s1 = Traits::add(s1, Traits::mul(r6, Traits::splat(c1[6])));
			s0 = Traits::add(s0, r7); s1 = Traits::add(s1, Traits::mul(r7, Traits::splat(c1[7])));
			pRowT[0] = Traits::mul(s0, Traits::splat(tbl.m_a[0]));
			pRowT[1] = Traits::mul(s1, Traits::splat(tbl.m_a[1]));
		}

		for (uint32_t vbase = 2u; vbase < 8u; vbase += 2u)
		{
			const float* c0 = tbl.m_c[vbase + 0];
			const float* c1 = tbl.m_c[vbase + 1];

			vec s0 = vzero, s1 = vzero;
			s0 = Traits::add(s0, Traits::mul(r0, Traits::splat(c0[0])));
			s1 = Traits::add(s1, Traits::mul(r0, Traits::splat(c1[0])));
			s0 = Traits::add(s0, Traits::mul(r1, Traits::splat(c0[1])));
			s1 = Traits::add(s1, Traits::mul(r1, Traits::splat(c1[1])));
			s0 = Traits::add(s0, Traits::mul(r2, Traits::splat(c0[2])));
			s1 = Traits::add(s1, Traits::mul(r2, Traits::splat(c1[2])));
			s0 = Traits::add(s0, Traits::mul(r3, Traits::splat(c0[3])));
			s1 = Traits::add(s1, Traits::mul(r3, Traits::splat(c1[3])));
			s0 = Traits::add(s0, Traits::mul(r4, Traits::splat(c0[4])));
			s1 = Traits::add(s1, Traits::mul(r4, Traits::splat(c1[4])));
			s0 = Traits::add(s0, Traits::mul(r5, Traits::splat(c0[5])));
			s1 = Traits::add(s1, Traits::mul(r5, Traits::splat(c1[5])));
			s0 = Traits::add(s0, Traits::mul(r6, Traits::splat(c0[6])));
			s1 = Traits::add(s1, Traits::mul(r6, Traits::splat(c1[6])));
			s0 = Traits::add(s0, Traits::mul(r7, Traits::splat(c0[7])));
			s1 = Traits::add(s1, Traits::mul(r7, Traits::splat(c1[7])));

			pRowT[vbase + 0] = Traits::mul(s0, Traits::splat(tbl.m_a[vbase + 0]));
			pRowT[vbase + 1] = Traits::mul(s1, Traits::splat(tbl.m_a[vbase + 1]));
		}
	}

	// Vertical pass: 2 frequencies at a time (zero spills), preserving exact sequential 0.0f + ... order.
	for (uint32_t v = 0; v < 8u; ++v)
	{
		const vec w0 = work[0 * 8 + v];
		const vec w1 = work[1 * 8 + v];
		const vec w2 = work[2 * 8 + v];
		const vec w3 = work[3 * 8 + v];
		const vec w4 = work[4 * 8 + v];
		const vec w5 = work[5 * 8 + v];
		const vec w6 = work[6 * 8 + v];
		const vec w7 = work[7 * 8 + v];

		// u = 0 (c[0][x] == 1.0f exact) and u = 1
		{
			const float* c1 = tbl.m_c[1];
			vec s0 = vzero, s1 = vzero;
			s0 = Traits::add(s0, w0); s1 = Traits::add(s1, Traits::mul(w0, Traits::splat(c1[0])));
			s0 = Traits::add(s0, w1); s1 = Traits::add(s1, Traits::mul(w1, Traits::splat(c1[1])));
			s0 = Traits::add(s0, w2); s1 = Traits::add(s1, Traits::mul(w2, Traits::splat(c1[2])));
			s0 = Traits::add(s0, w3); s1 = Traits::add(s1, Traits::mul(w3, Traits::splat(c1[3])));
			s0 = Traits::add(s0, w4); s1 = Traits::add(s1, Traits::mul(w4, Traits::splat(c1[4])));
			s0 = Traits::add(s0, w5); s1 = Traits::add(s1, Traits::mul(w5, Traits::splat(c1[5])));
			s0 = Traits::add(s0, w6); s1 = Traits::add(s1, Traits::mul(w6, Traits::splat(c1[6])));
			s0 = Traits::add(s0, w7); s1 = Traits::add(s1, Traits::mul(w7, Traits::splat(c1[7])));
			pOut[0 * 8 + v] = Traits::mul(s0, Traits::splat(tbl.m_a[0]));
			pOut[1 * 8 + v] = Traits::mul(s1, Traits::splat(tbl.m_a[1]));
		}

		for (uint32_t ubase = 2u; ubase < 8u; ubase += 2u)
		{
			const float* c0 = tbl.m_c[ubase + 0];
			const float* c1 = tbl.m_c[ubase + 1];

			vec s0 = vzero, s1 = vzero;
			s0 = Traits::add(s0, Traits::mul(w0, Traits::splat(c0[0])));
			s1 = Traits::add(s1, Traits::mul(w0, Traits::splat(c1[0])));
			s0 = Traits::add(s0, Traits::mul(w1, Traits::splat(c0[1])));
			s1 = Traits::add(s1, Traits::mul(w1, Traits::splat(c1[1])));
			s0 = Traits::add(s0, Traits::mul(w2, Traits::splat(c0[2])));
			s1 = Traits::add(s1, Traits::mul(w2, Traits::splat(c1[2])));
			s0 = Traits::add(s0, Traits::mul(w3, Traits::splat(c0[3])));
			s1 = Traits::add(s1, Traits::mul(w3, Traits::splat(c1[3])));
			s0 = Traits::add(s0, Traits::mul(w4, Traits::splat(c0[4])));
			s1 = Traits::add(s1, Traits::mul(w4, Traits::splat(c1[4])));
			s0 = Traits::add(s0, Traits::mul(w5, Traits::splat(c0[5])));
			s1 = Traits::add(s1, Traits::mul(w5, Traits::splat(c1[5])));
			s0 = Traits::add(s0, Traits::mul(w6, Traits::splat(c0[6])));
			s1 = Traits::add(s1, Traits::mul(w6, Traits::splat(c1[6])));
			s0 = Traits::add(s0, Traits::mul(w7, Traits::splat(c0[7])));
			s1 = Traits::add(s1, Traits::mul(w7, Traits::splat(c1[7])));

			pOut[(ubase + 0) * 8 + v] = Traits::mul(s0, Traits::splat(tbl.m_a[ubase + 0]));
			pOut[(ubase + 1) * 8 + v] = Traits::mul(s1, Traits::splat(tbl.m_a[ubase + 1]));
		}
	}
}

template <typename Traits>
static typename Traits::vec psnr_hvs_vari_4x4_soa(
	const typename Traits::vec* pBlk, uint32_t x0, uint32_t y0)
{
	using vec = typename Traits::vec;

	vec mean = Traits::zero();
	for (uint32_t y = 0; y < 4u; ++y)
		for (uint32_t x = 0; x < 4u; ++x)
			mean = Traits::add(mean, pBlk[(y0 + y) * 8u + (x0 + x)]);
	mean = Traits::mul(mean, Traits::splat(1.0f / 16.0f)); // exact power-of-2 division

	vec sum_sq = Traits::zero();
	for (uint32_t y = 0; y < 4u; ++y)
	{
		for (uint32_t x = 0; x < 4u; ++x)
		{
			const vec d = Traits::sub(pBlk[(y0 + y) * 8u + (x0 + x)], mean);
			sum_sq = Traits::add(sum_sq, Traits::mul(d, d));
		}
	}

	return Traits::mul(sum_sq, Traits::splat(16.0f / 15.0f));
}

template <typename Traits>
static typename Traits::vec psnr_hvs_compute_mask_strength_soa(
	const typename Traits::vec* pBlk,
	const typename Traits::vec* pDct,
	const basisu::metrics_fast_detail::psnr_hvs_dct8_tables_pod& tbl)
{
	using vec = typename Traits::vec;

	// Exact sequential i=1..63: (dct[i] * dct[i]) * g_mask[i]
	vec mask = Traits::zero();
	for (uint32_t i = 1u; i < 64u; ++i)
	{
		const vec d = pDct[i];
		mask = Traits::add(mask, Traits::mul(Traits::mul(d, d), Traits::splat(tbl.m_mask[i])));
	}

	// vari_8x8_ddof1_times_n (exact sequential i=0..63; 64.0f is exact power of 2)
	vec mean = Traits::zero();
	for (uint32_t i = 0; i < 64u; ++i)
		mean = Traits::add(mean, pBlk[i]);
	mean = Traits::mul(mean, Traits::splat(1.0f / 64.0f));

	vec sum_sq = Traits::zero();
	for (uint32_t i = 0; i < 64u; ++i)
	{
		const vec d = Traits::sub(pBlk[i], mean);
		sum_sq = Traits::add(sum_sq, Traits::mul(d, d));
	}
	vec pop = Traits::mul(sum_sq, Traits::splat(64.0f / 63.0f));

	// Fast batch skip when all W lanes have pop == 0.0f; UBSan-safe masked divide otherwise.
	const typename Traits::mask_t nonzero_mask = Traits::cmp_neq(pop, Traits::zero());
	if (Traits::any_true(nonzero_mask))
	{
		const vec q00 = psnr_hvs_vari_4x4_soa<Traits>(pBlk, 0, 0);
		const vec q40 = psnr_hvs_vari_4x4_soa<Traits>(pBlk, 4, 0);
		const vec q04 = psnr_hvs_vari_4x4_soa<Traits>(pBlk, 0, 4);
		const vec q44 = psnr_hvs_vari_4x4_soa<Traits>(pBlk, 4, 4);

		// Strict left-to-right addition order: (((q00 + q40) + q04) + q44)
		const vec qsum = Traits::add(Traits::add(Traits::add(q00, q40), q04), q44);
		const vec safe_pop = Traits::select(nonzero_mask, pop, Traits::splat(1.0f));
		const vec ratio = Traits::div(qsum, safe_pop);
		pop = Traits::select(nonzero_mask, ratio, pop);
	}

	// Exact order: std::sqrt(mask * pop / 16.0f / 64.0f)
	const vec scaled = Traits::mul(Traits::mul(Traits::mul(mask, pop), Traits::splat(1.0f / 16.0f)), Traits::splat(1.0f / 64.0f));
	return Traits::sqrt(scaled);
}

template <typename Traits>
static void psnr_hvs_process_batch_soa(
	const float* pA_soa,
	const float* pB_soa,
	uint32_t active_lanes,
	const basisu::metrics_fast_detail::psnr_hvs_dct8_tables_pod& tbl,
	float* pHvs_sq_out,
	float* pHvsm_sq_out)
{
	using vec = typename Traits::vec;
	constexpr uint32_t W = Traits::kWidth;

	// Process A then B sequentially using ONE shared 2 KiB blk buffer (cuts stack footprint in half!).
	vec blk[64];
	vec a_dct[64], b_dct[64];

	for (uint32_t i = 0; i < 64u; ++i)
		blk[i] = Traits::load(pA_soa + i * W);
	psnr_hvs_dct8x8_soa<Traits>(blk, a_dct, tbl);
	const vec mask_a_val = psnr_hvs_compute_mask_strength_soa<Traits>(blk, a_dct, tbl);

	for (uint32_t i = 0; i < 64u; ++i)
		blk[i] = Traits::load(pB_soa + i * W);
	psnr_hvs_dct8x8_soa<Traits>(blk, b_dct, tbl);
	const vec mask_b_val = psnr_hvs_compute_mask_strength_soa<Traits>(blk, b_dct, tbl);

	// Exact oracle: if (mask_b > mask_a) mask_a = mask_b;
	const vec mask_a = Traits::select(Traits::cmp_gt(mask_b_val, mask_a_val), mask_b_val, mask_a_val);

	const vec vzero = Traits::zero();
	const bool any_mask_nonzero = Traits::any_true(Traits::cmp_neq(mask_a, vzero));

	// Write contiguous SoA outputs first (64 vector stores), then transpose cleanly once into block-major output.
	alignas(32) float hvs_soa[64 * W];
	alignas(32) float hvsm_soa[64 * W];

	// i == 0 (DC): no contrast masking applied
	{
		const vec u = Traits::abs(Traits::sub(a_dct[0], b_dct[0]));
		const vec w = Traits::mul(u, Traits::splat(tbl.m_csf[0]));
		const vec w2 = Traits::mul(w, w);
		Traits::store(hvs_soa, w2);
		Traits::store(hvsm_soa, w2);
	}

	if (any_mask_nonzero)
	{
		for (uint32_t i = 1u; i < 64u; ++i)
		{
			const vec csf = Traits::splat(tbl.m_csf[i]);
			const vec u = Traits::abs(Traits::sub(a_dct[i], b_dct[i]));

			const vec w_hvs = Traits::mul(u, csf);
			Traits::store(hvs_soa + i * W, Traits::mul(w_hvs, w_hvs));

			const vec threshold = Traits::div(mask_a, Traits::splat(tbl.m_mask[i]));
			const vec u_m = Traits::select(Traits::cmp_lt(u, threshold), vzero, Traits::sub(u, threshold));

			const vec w_hvsm = Traits::mul(u_m, csf);
			Traits::store(hvsm_soa + i * W, Traits::mul(w_hvsm, w_hvsm));
		}
	}
	else
	{
		for (uint32_t i = 1u; i < 64u; ++i)
		{
			const vec csf = Traits::splat(tbl.m_csf[i]);
			const vec u = Traits::abs(Traits::sub(a_dct[i], b_dct[i]));
			const vec w = Traits::mul(u, csf);
			const vec w2 = Traits::mul(w, w);
			Traits::store(hvs_soa + i * W, w2);
			Traits::store(hvsm_soa + i * W, w2);
		}
	}

	const uint32_t lane_count = (active_lanes <= W) ? active_lanes : W;
	for (uint32_t l = 0; l < lane_count; ++l)
	{
		float* dstH = pHvs_sq_out + l * 64u;
		float* dstM = pHvsm_sq_out + l * 64u;
		for (uint32_t i = 0; i < 64u; ++i)
		{
			dstH[i] = hvs_soa[i * W + l];
			dstM[i] = hvsm_soa[i * W + l];
		}
	}
}
