// File: basisu_astc_ldr_gencode_scalar_fast.inl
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
// Opt-in legacy 1-wide fast scalar astcg kernels (cSimdISAScalar1x, enabled via
// encode_params::m_allow_non_deterministic / -allow_non_deterministic when in scalar mode).
// Note: trades 4-wide cross-ISA bit-exactness for higher pure-scalar throughput.
// The 3 shared fallback kernels (scalar_eval_wsse_with_weights, scalar_compute_ideal_fullres_weights,
// scalar_solve_rgb_base_scale_ls) live in basisu_astc_ldr_gencode_simd_helpers.inl.

	static void scalar_fast_upsample_weights_1plane(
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
		uint8_t* pOut_up)
	{
		(void)gh;
		for (uint32_t y = 0; y < bh; y++)
		{
			const uint8_t* pR0 = pG_val + (uint32_t)pYg0[y] * gw;
			const uint8_t* pR1 = pG_val + (uint32_t)pYg1[y] * gw;
			uint8_t* pDst = pOut_up + y * bw;
			(void)pXg1_tbl; (void)pRow_wC; (void)pRow_wD;
			const uint8_t* pW01 = pRow_wA + y * 32u;
			const uint8_t* pW23 = pRow_wB + y * 32u;
			for (uint32_t x = 0; x < bw; x++)
			{
				const uint32_t gx0 = pXg_tbl[x * 2u];
				const uint32_t gx1 = pXg_tbl[x * 2u + 1u];
				const uint32_t acc =
					(uint32_t)pW01[x * 2u]      * (uint32_t)pR0[gx0] +
					(uint32_t)pW01[x * 2u + 1u] * (uint32_t)pR0[gx1] +
					(uint32_t)pW23[x * 2u]      * (uint32_t)pR1[gx0] +
					(uint32_t)pW23[x * 2u + 1u] * (uint32_t)pR1[gx1];
				pDst[x] = (uint8_t)((acc + 8u) >> 4);
			}
		}
	}

	static void scalar_fast_mp_weight_field_sweep(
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
		float out_ds_unit[11][11])
	{
		(void)up1d_shuf4_g0; (void)up1d_shuf4_g1; (void)up1d_perm8_g0; (void)up1d_perm8_g1;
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

		float hx_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
		float gt_row[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
		float v_row[MAX_BLOCK_DIM];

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
				memcpy(hx_row, t_field_row, sizeof(float) * bh * MAX_BLOCK_DIM_PAD);
			}
			else
			{
				const auto& px = pinv1d[bw][gw];
				for (uint32_t y = 0; y < bh; y++)
				{
					const float* pRow = t_field_row[y];
					float* pDst = hx_row[y];
					for (uint32_t gx = 0; gx < gw; gx++)
					{
						float s = 0.0f;
						const float* pCoeff = px[gx];
						for (uint32_t x = 0; x < bw; x++)
							s += pCoeff[x] * pRow[x];
						pDst[gx] = s;
					}
				}
			}

			const uint8_t* pXg0 = up1d_g0[bw][gw], *pXg1 = up1d_g1[bw][gw];
			const float* pXw0 = up1d_w0[bw][gw], *pXw1 = up1d_w1[bw][gw];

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
							gt_row[gy][gx] = scalar_clampf_nan_lo(hx_row[gy][gx], 0.0f, 1.0f);
				}
				else
				{
					const auto& py = pinv1d[bh][gh];
					for (uint32_t gy = 0; gy < gh; gy++)
					{
						const float* pCoeff = py[gy];
						float* pDstRow = gt_row[gy];
						const float c0 = pCoeff[0];
						for (uint32_t gx = 0; gx < gw; gx++)
							pDstRow[gx] = c0 * hx_row[0][gx];
						for (uint32_t y = 1u; y < bh; y++)
						{
							const float cy = pCoeff[y];
							const float* pHx = hx_row[y];
							for (uint32_t gx = 0; gx < gw; gx++)
								pDstRow[gx] += cy * pHx[gx];
						}
						for (uint32_t gx = 0; gx < gw; gx++)
							pDstRow[gx] = scalar_clampf_nan_lo(pDstRow[gx], 0.0f, 1.0f);
					}
				}

				const uint8_t* pYg0 = up1d_g0[bh][gh], *pYg1 = up1d_g1[bh][gh];
				const float* pYw0 = up1d_w0[bh][gh], *pYw1 = up1d_w1[bh][gh];
				float err_sum = 0.0f;
				for (uint32_t y = 0; y < bh; y++)
				{
					const float* pR0 = gt_row[pYg0[y]];
					const float* pR1 = gt_row[pYg1[y]];
					const float wy0 = pYw0[y], wy1 = pYw1[y];
					for (uint32_t gx = 0; gx < gw; gx++)
						v_row[gx] = wy0 * pR0[gx] + wy1 * pR1[gx];
					const float* pT = t_true_row[y];
					const float* pW = px_w_row[y];
					for (uint32_t x = 0; x < bw; x++)
					{
						const float pred = pXw0[x] * v_row[pXg0[x]] + pXw1[x] * v_row[pXg1[x]];
						const float diff = pT[x] - pred;
						err_sum += pW[x] * (diff * diff);
					}
				}
				out_ds_unit[gh - 2u][gw - 2u] = err_sum * inv_base_span;
			}
		}
	}

	static void scalar_fast_bilinear_ds_sep_sweep(
		uint32_t bw, uint32_t bh,
		uint32_t nch,
		const float cw_f[4],
		const float xc_row[4][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const uint16_t sep_gh_mask[11],
		const float orth1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float proj1d[MAX_BLOCK_DIM + 1][MAX_BLOCK_DIM + 1][MAX_BLOCK_TRI_PAD],
		double out_kept_wsse[11][11])
	{
		const uint32_t tri_bh = (bh * (bh + 1u)) >> 1;
		const double wc0 = (double)cw_f[0], wc1 = (double)cw_f[1], wc2 = (double)cw_f[2], wc3 = (double)cw_f[3];
		double hx[4][MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD];
		double gy_packed[MAX_BLOCK_TRI_PAD];

		for (uint32_t gw = 2u; gw <= bw; gw++)
		{
			const uint16_t gh_bits = sep_gh_mask[gw - 2u];
			if (!gh_bits)
				continue;
			if (gw == bw)
			{
				for (uint32_t c = 0; c < nch; c++)
				{
					for (uint32_t y = 0; y < bh; y++)
					{
						for (uint32_t x = 0; x < bw; x++)
							hx[c][y][x] = (double)xc_row[c][y][x];
						for (uint32_t x = bw; x < MAX_BLOCK_DIM_PAD; x++)
							hx[c][y][x] = 0.0;
					}
				}
			}
			else
			{
				for (uint32_t c = 0; c < nch; c++)
				{
					for (uint32_t y = 0; y < bh; y++)
					{
						const float* pRow = xc_row[c][y];
						double* pDst = hx[c][y];
						for (uint32_t gx = 0; gx < gw; gx++)
						{
							const float* pQx = orth1d[bw][gw][gx];
							double s = 0.0;
							for (uint32_t x = 0; x < bw; x++)
								s += (double)pQx[x] * (double)pRow[x];
							pDst[gx] = s;
						}
						for (uint32_t k = gw; k < MAX_BLOCK_DIM_PAD; k++)
							pDst[k] = 0.0;
					}
				}
			}

			uint32_t pk = 0;
			if (nch == 3u)
			{
				for (uint32_t y1 = 0; y1 < bh; y1++)
				{
					const double* r0a = hx[0][y1], *r1a = hx[1][y1], *r2a = hx[2][y1];
					for (uint32_t y2 = y1; y2 < bh; y2++)
					{
						const double* r0b = hx[0][y2], *r1b = hx[1][y2], *r2b = hx[2][y2];
						double s0 = 0.0, s1 = 0.0, s2 = 0.0;
						for (uint32_t gx = 0; gx < gw; gx++)
						{
							s0 += r0a[gx] * r0b[gx];
							s1 += r1a[gx] * r1b[gx];
							s2 += r2a[gx] * r2b[gx];
						}
						gy_packed[pk++] = wc0 * s0 + wc1 * s1 + wc2 * s2;
					}
				}
			}
			else
			{
				for (uint32_t y1 = 0; y1 < bh; y1++)
				{
					const double* r0a = hx[0][y1], *r1a = hx[1][y1], *r2a = hx[2][y1], *r3a = hx[3][y1];
					for (uint32_t y2 = y1; y2 < bh; y2++)
					{
						const double* r0b = hx[0][y2], *r1b = hx[1][y2], *r2b = hx[2][y2], *r3b = hx[3][y2];
						double s0 = 0.0, s1 = 0.0, s2 = 0.0, s3 = 0.0;
						for (uint32_t gx = 0; gx < gw; gx++)
						{
							s0 += r0a[gx] * r0b[gx];
							s1 += r1a[gx] * r1b[gx];
							s2 += r2a[gx] * r2b[gx];
							s3 += r3a[gx] * r3b[gx];
						}
						gy_packed[pk++] = wc0 * s0 + wc1 * s1 + wc2 * s2 + wc3 * s3;
					}
				}
			}

			for (uint32_t gh = 2u; gh <= bh; gh++)
			{
				if (!(gh_bits & (1u << (gh - 2u))))
					continue;
				const float* pPy = proj1d[bh][gh];
				double kept = 0.0;
				for (uint32_t k = 0; k < tri_bh; k++)
					kept += (double)pPy[k] * gy_packed[k];
				out_kept_wsse[gh - 2u][gw - 2u] = kept;
			}
		}
	}

	static double scalar_fast_bilinear_ds_nonsep_chol(
		uint32_t ng,
		uint32_t cbw,
		uint32_t nch,
		const float cw_f[4],
		const float xc_aos[MAX_BLOCK_PIXELS][4],
		const uint16_t* pInf_ofs,
		const uint8_t* pInf_texel,
		const float* pInf_wf,
		const float* pChol)
	{
		float b_rhs[MAX_GRID_WEIGHTS][4];
		float y_sol[MAX_GRID_WEIGHTS][4];
		const uint32_t stride = cbw + 1u;

		for (uint32_t gi = 0; gi < ng; gi++)
		{
			const uint32_t s = pInf_ofs[gi];
			const uint32_t e = pInf_ofs[gi + 1u];
			float a0 = 0.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
			for (uint32_t k = s; k < e; k++)
			{
				const float* x = xc_aos[pInf_texel[k]];
				const float w = pInf_wf[k];
				a0 += w * x[0];
				a1 += w * x[1];
				a2 += w * x[2];
				a3 += w * x[3];
			}
			b_rhs[gi][0] = a0; b_rhs[gi][1] = a1; b_rhs[gi][2] = a2; b_rhs[gi][3] = a3;
		}

		float k0 = 0.0f, k1 = 0.0f, k2 = 0.0f, k3 = 0.0f;
		for (uint32_t i = 0; i < ng; i++)
		{
			const float* pL = pChol + i * stride;
			const float inv_diag = pL[0];
			const uint32_t max_d = (i < cbw) ? i : cbw;
			float s0 = b_rhs[i][0], s1 = b_rhs[i][1], s2 = b_rhs[i][2], s3 = b_rhs[i][3];
			for (uint32_t d = 1u; d <= max_d; d++)
			{
				const float ld = pL[d];
				const float* py = y_sol[i - d];
				s0 -= ld * py[0];
				s1 -= ld * py[1];
				s2 -= ld * py[2];
				s3 -= ld * py[3];
			}
			const float y0 = s0 * inv_diag, y1 = s1 * inv_diag, y2 = s2 * inv_diag, y3 = s3 * inv_diag;
			y_sol[i][0] = y0; y_sol[i][1] = y1; y_sol[i][2] = y2; y_sol[i][3] = y3;
			k0 += y0 * y0; k1 += y1 * y1; k2 += y2 * y2; k3 += y3 * y3;
		}
		double res = (double)cw_f[0] * (double)k0 + (double)cw_f[1] * (double)k1 + (double)cw_f[2] * (double)k2;
		if (nch > 3u)
			res += (double)cw_f[3] * (double)k3;
		return res;
	}

	static void scalar_fast_pinv_downsample_rgba(
		uint32_t bw, uint32_t bh,
		uint32_t gw, uint32_t gh,
		uint32_t nch,
		const float src_ch[4][MAX_BLOCK_PIXELS_PAD],
		float dst_ch[4][MAX_GRID_WEIGHTS],
		const float px[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD],
		const float py[MAX_BLOCK_DIM][MAX_BLOCK_DIM_PAD])
	{
		const uint32_t ng = gw * gh;
		if ((gw == bw) && (gh == bh))
		{
			const uint32_t n = bw * bh;
			for (uint32_t c = 0; c < nch; c++)
				memcpy(dst_ch[c], src_ch[c], n * sizeof(float));
			if (nch < 4u)
				for (uint32_t i = 0; i < ng; i++)
					dst_ch[3][i] = 255.0f;
			return;
		}

		float tmp[MAX_BLOCK_DIM * MAX_BLOCK_DIM];
		for (uint32_t c = 0; c < nch; c++)
		{
			const float* pSrc = src_ch[c];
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

			float* pDst = dst_ch[c];
			if (gh == bh)
			{
				memcpy(pDst, tmp, ng * sizeof(float));
			}
			else
			{
				for (uint32_t gy = 0; gy < gh; gy++)
				{
					const float* pCoeff = py[gy];
					float* pDstRow = pDst + gy * gw;
					const float c0 = pCoeff[0];
					for (uint32_t gx = 0; gx < gw; gx++)
						pDstRow[gx] = c0 * tmp[gx];
					for (uint32_t y = 1u; y < bh; y++)
					{
						const float cy = pCoeff[y];
						const float* pTmpRow = tmp + y * gw;
						for (uint32_t gx = 0; gx < gw; gx++)
							pDstRow[gx] += cy * pTmpRow[gx];
					}
				}
			}
		}
		if (nch < 4u)
			for (uint32_t i = 0; i < ng; i++)
				dst_ch[3][i] = 255.0f;
	}

	static inline uint8_t scalar_interp_u8(int l0, int l1, uint32_t w, bool is_srgb)
	{
		const int a = (l0 << 6) + (l1 - l0) * (int)w;
		if (is_srgb)
			return (uint8_t)((a + 32) >> 6);
		return (uint8_t)((a + ((a + 32) >> 8)) >> 6);
	}

	static inline uint32_t simd_popcnt64(uint64_t x)
	{
		return basist::popcount64(x);
	}

	static bool scalar_fast_polish_weights_fullgrid(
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
		uint64_t& out_total_u64)
	{
		if ((num_parts <= 1u) || !pPart_map)
			pPart_map = s_zero_part_map;

		uint8_t rank_lut[4][32][4];
		for (uint32_t s = 0; s < num_parts; s++)
		{
			for (int r = 0; r < num_levels; r++)
			{
				const uint32_t w = (uint32_t)pISE_to_val[pRank_to_ISE[r]];
				for (uint32_t c = 0; c < 4u; c++)
					rank_lut[s][r][c] = scalar_interp_u8(ep8[s][c][0], ep8[s][c][1], w, is_srgb);
			}
		}

		const uint32_t num_planes = dual_plane ? 2u : 1u;
		bool any_changed = false;
		uint64_t total_u64 = 0;

		for (uint32_t plane = 0; plane < num_planes; plane++)
		{
			for (uint32_t ti = 0; ti < num_pixels; ti++)
			{
				const uint32_t subset = (num_parts > 1u) ? (uint32_t)pPart_map[ti] : 0u;
				const uint8_t* px = pSrc_rgba + ti * 4u;
				const uint32_t w_idx = ti * num_planes + plane;
				const uint8_t orig_ise = pWeights[w_idx];
				int best_rank = (int)pISE_to_rank[orig_ise];

				uint64_t best_e = simd_eval_rgba_u64_scalar(rank_lut[subset][best_rank], px, cw, dual_plane, plane, ccs);
				if (best_e == 0)
					continue;

				uint8_t best_ise = orig_ise;

				{
					int64_t num = 0, den = 0;
					for (uint32_t c = 0; c < 4u; c++)
					{
						if (dual_plane)
						{
							if ((plane == 1u) && (c != ccs)) continue;
							if ((plane == 0u) && (c == ccs)) continue;
						}
						const int e0 = ep8[subset][c][0];
						const int d = ep8[subset][c][1] - e0;
						if (d != 0)
						{
							num += (int64_t)cw[c] * (int64_t)((int)px[c] - e0) * (int64_t)d;
							den += (int64_t)cw[c] * (int64_t)d * (int64_t)d;
						}
					}
					if (den > 0)
					{
						int w_ideal;
						if (num <= 0) w_ideal = 0;
						else if (num >= den) w_ideal = 64;
						else w_ideal = (int)((num * 64 + (den >> 1)) / den);
						const int r_ideal = (int)pISE_to_rank[pVal_to_ise[w_ideal]];
						for (int dr = -1; dr <= 1; dr++)
						{
							const int nr = r_ideal + dr;
							if ((nr < 0) || (nr >= num_levels)) continue;
							const uint64_t te = simd_eval_rgba_u64_scalar(rank_lut[subset][nr], px, cw, dual_plane, plane, ccs);
							if (te < best_e)
							{
								best_e = te;
								best_ise = pRank_to_ISE[nr];
								best_rank = nr;
								any_changed = true;
							}
						}
					}
				}

				for (uint32_t pass = 0; (pass < max_passes) && (best_e > 0); pass++)
				{
					const int center_rank = best_rank;
					bool improved = false;
					for (int step = 1; step <= search_radius; step++)
					{
						for (int dir = -1; dir <= 1; dir += 2)
						{
							const int nr = center_rank + dir * step;
							if ((nr < 0) || (nr >= num_levels)) continue;
							const uint64_t te = simd_eval_rgba_u64_scalar(rank_lut[subset][nr], px, cw, dual_plane, plane, ccs);
							if (te < best_e)
							{
								best_e = te;
								best_ise = pRank_to_ISE[nr];
								best_rank = nr;
								improved = true;
								any_changed = true;
							}
						}
					}
					if (!improved)
						break;
				}
				pWeights[w_idx] = best_ise;
				total_u64 += best_e;
			}
		}
		out_total_u64 = total_u64;
		return any_changed;
	}

	static bool scalar_fast_polish_weights_upsampled(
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
		uint64_t& out_total_u64)
	{
		if ((num_parts <= 1u) || !pPart_map)
			pPart_map = s_zero_part_map;

		uint8_t interp_lut[4][65][4];
		for (uint32_t s = 0; s < num_parts; s++)
		{
			for (uint32_t w = 0; w <= 64u; w++)
				for (uint32_t c = 0; c < 4u; c++)
					interp_lut[s][w][c] = scalar_interp_u8(ep8[s][c][0], ep8[s][c][1], w, is_srgb);
		}

		const uint32_t num_planes = dual_plane ? 2u : 1u;
		const uint32_t wr = cw[0], wg = cw[1], wb = cw[2], wa = cw[3];

		int acc[2][MAX_BLOCK_PIXELS];
		memset(acc, 0, sizeof(acc));
		for (uint32_t plane = 0; plane < num_planes; plane++)
		{
			for (uint32_t g = 0; g < num_grid; g++)
			{
				const int v = (int)pISE_to_val[pWeights[g * num_planes + plane]];
				if (v == 0) continue;
				const uint16_t start = pInf_ofs[g];
				const uint16_t end = pInf_ofs[g + 1u];
				for (uint16_t e = start; e < end; e++)
					acc[plane][pInf_texel[e]] += (int)pInf_w16[e] * v;
			}
		}

		auto eval_texel_u64 = [&](uint32_t plane, uint32_t ti, uint32_t w) -> uint64_t
		{
			const uint32_t subset = (num_parts > 1u) ? (uint32_t)pPart_map[ti] : 0u;
			return simd_eval_rgba_u64_scalar(interp_lut[subset][w], pSrc_rgba + ti * 4u, cw, dual_plane, plane, ccs);
		};

		const uint64_t all_grid_mask = (num_grid >= 64u) ? ~0ULL : (((uint64_t)1u << num_grid) - 1u);
		uint64_t dirty_mask[2] = { all_grid_mask, all_grid_mask };
		bool any_changed = false;

		uint64_t tex_err[2][MAX_BLOCK_PIXELS];
		uint64_t total_wsse_u64 = 0;
		for (uint32_t plane = 0; plane < num_planes; plane++)
		{
			const int* pAcc = acc[plane];
			for (uint32_t ti = 0; ti < num_pixels; ti++)
			{
				const uint32_t w = (uint32_t)(pAcc[ti] + 8) >> 4;
				const uint64_t te = eval_texel_u64(plane, ti, w);
				tex_err[plane][ti] = te;
				total_wsse_u64 += te;
			}
		}

		for (uint32_t pass = 0; pass < max_passes; pass++)
		{
			bool pass_changed = false;
			for (uint32_t plane = 0; plane < num_planes; plane++)
			{
				uint64_t cur_dirty = dirty_mask[plane];
				dirty_mask[plane] = 0ULL;
				if (!cur_dirty) continue;

				int* pAcc = acc[plane];
				uint64_t* pTexErr = tex_err[plane];
				for (uint32_t g = 0; g < num_grid; g++)
				{
					if (!((cur_dirty >> g) & 1ULL)) continue;
					const uint16_t start = pInf_ofs[g];
					const uint16_t end = pInf_ofs[g + 1u];
					if (start == end) continue;

					uint64_t orig_local = 0;
					for (uint16_t e = start; e < end; e++)
						orig_local += pTexErr[pInf_texel[e]];
					if (orig_local == 0) continue;

					const uint32_t w_idx = g * num_planes + plane;
					const uint8_t orig_ise = pWeights[w_idx];
					const int orig_val = (int)pISE_to_val[orig_ise];
					const int cur_rank = (int)pISE_to_rank[orig_ise];
					uint64_t best_local = orig_local;
					uint8_t best_ise = orig_ise;
					int best_dv = 0;

					for (int step = 1; step <= search_radius; step++)
					{
						for (int dir = -1; dir <= 1; dir += 2)
						{
							const int nr = cur_rank + dir * step;
							if ((nr < 0) || (nr >= num_levels)) continue;
							const uint8_t trial_ise = pRank_to_ISE[nr];
							const int dv = (int)pISE_to_val[trial_ise] - orig_val;
							uint64_t err = 0;
							if (!dual_plane)
							{
								for (uint16_t e = start; e < end; e++)
								{
									const uint32_t ti = pInf_texel[e];
									const uint32_t w = (uint32_t)(pAcc[ti] + (int)pInf_w16[e] * dv + 8) >> 4;
									const uint32_t subset = (num_parts > 1u) ? (uint32_t)pPart_map[ti] : 0u;
									const uint8_t* dc = interp_lut[subset][w];
									const uint8_t* px = pSrc_rgba + ti * 4u;
									const int dr = (int)dc[0] - (int)px[0];
									const int dg = (int)dc[1] - (int)px[1];
									const int db = (int)dc[2] - (int)px[2];
									const int da = (int)dc[3] - (int)px[3];
									err += (uint64_t)(dr * dr) * wr + (uint64_t)(dg * dg) * wg +
										(uint64_t)(db * db) * wb + (uint64_t)(da * da) * wa;
									if (err >= best_local) break;
								}
							}
							else
							{
								for (uint16_t e = start; e < end; e++)
								{
									const uint32_t ti = pInf_texel[e];
									const uint32_t w = (uint32_t)(pAcc[ti] + (int)pInf_w16[e] * dv + 8) >> 4;
									err += eval_texel_u64(plane, ti, w);
									if (err >= best_local) break;
								}
							}
							if (err < best_local)
							{
								best_local = err;
								best_ise = trial_ise;
								best_dv = dv;
								pass_changed = true;
								any_changed = true;
							}
						}
					}

					if (best_dv != 0)
					{
						pWeights[w_idx] = best_ise;
						total_wsse_u64 = total_wsse_u64 - orig_local + best_local;
						for (uint16_t e = start; e < end; e++)
						{
							const uint32_t ti = pInf_texel[e];
							const int new_acc = pAcc[ti] + (int)pInf_w16[e] * best_dv;
							pAcc[ti] = new_acc;
							pTexErr[ti] = eval_texel_u64(plane, ti, (uint32_t)(new_acc + 8) >> 4);
						}
						const uint64_t nbr = pGrid_nbr_mask[g];
						cur_dirty |= nbr;
						dirty_mask[plane] |= nbr;
					}
				}
			}
			if (!pass_changed) break;
		}
		out_total_u64 = total_wsse_u64;
		return any_changed;
	}

	static void scalar_fast_p2_hamming_scan(
		uint32_t num_pats,
		uint32_t num_pixels,
		uint64_t des_w0,
		uint64_t des_w1,
		uint64_t des_w2,
		const uint64_t* pM0_w0,
		const uint64_t* pM0_w1,
		const uint64_t* pM0_w2,
		uint8_t* pOut_dists)
	{
		if (num_pixels <= 64u)
		{
			for (uint32_t pi = 0; pi < num_pats; pi++)
			{
				const uint32_t x = simd_popcnt64(pM0_w0[pi] ^ des_w0);
				pOut_dists[pi] = (uint8_t)((x < num_pixels - x) ? x : (num_pixels - x));
			}
		}
		else if (num_pixels <= 128u)
		{
			for (uint32_t pi = 0; pi < num_pats; pi++)
			{
				const uint32_t x = simd_popcnt64(pM0_w0[pi] ^ des_w0) + simd_popcnt64(pM0_w1[pi] ^ des_w1);
				pOut_dists[pi] = (uint8_t)((x < num_pixels - x) ? x : (num_pixels - x));
			}
		}
		else
		{
			for (uint32_t pi = 0; pi < num_pats; pi++)
			{
				const uint32_t x = simd_popcnt64(pM0_w0[pi] ^ des_w0) + simd_popcnt64(pM0_w1[pi] ^ des_w1) + simd_popcnt64(pM0_w2[pi] ^ des_w2);
				pOut_dists[pi] = (uint8_t)((x < num_pixels - x) ? x : (num_pixels - x));
			}
		}
	}

	static void scalar_fast_select_top_k_u8(
		const uint8_t* pDists,
		uint32_t num_pats,
		uint32_t max_dist,
		uint32_t out_k,
		uint16_t* pOut_top)
	{
		if (out_k == 0u)
			return;
		const uint32_t md = (max_dist <= 255u) ? max_dist : 255u;

		uint16_t cnt0[256], cnt1[256], cnt2[256], cnt3[256];
		const size_t nbytes = sizeof(uint16_t) * (md + 1u);
		memset(cnt0, 0, nbytes);
		memset(cnt1, 0, nbytes);
		memset(cnt2, 0, nbytes);
		memset(cnt3, 0, nbytes);
		uint32_t pi = 0;
		for (; pi + 4u <= num_pats; pi += 4u)
		{
			const uint32_t d0 = pDists[pi];
			const uint32_t d1 = pDists[pi + 1u];
			const uint32_t d2 = pDists[pi + 2u];
			const uint32_t d3 = pDists[pi + 3u];
			cnt0[(d0 <= md) ? d0 : md]++;
			cnt1[(d1 <= md) ? d1 : md]++;
			cnt2[(d2 <= md) ? d2 : md]++;
			cnt3[(d3 <= md) ? d3 : md]++;
		}
		for (; pi < num_pats; pi++)
		{
			const uint32_t d0 = pDists[pi];
			cnt0[(d0 <= md) ? d0 : md]++;
		}

		uint16_t ofs[256];
		uint32_t acc = 0;
		uint32_t cutoff_d = md;
		for (uint32_t b = 0; b <= md; b++)
		{
			ofs[b] = (uint16_t)acc;
			acc += (uint32_t)cnt0[b] + (uint32_t)cnt1[b] + (uint32_t)cnt2[b] + (uint32_t)cnt3[b];
			if (acc >= out_k)
			{
				cutoff_d = b;
				break;
			}
		}

		uint32_t below_rem = ofs[cutoff_d];
		uint32_t last_rem = out_k - below_rem;
		uint32_t active_cutoff = cutoff_d;
		for (pi = 0; pi < num_pats; pi++)
		{
			const uint32_t d = pDists[pi];
			const uint32_t b = (d <= md) ? d : md;
			if (b <= active_cutoff)
			{
				const uint32_t pos = ofs[b];
				ofs[b] = (uint16_t)(pos + 1u);
				pOut_top[pos] = (uint16_t)pi;
				if (b < cutoff_d)
				{
					below_rem--;
					if ((below_rem | last_rem) == 0u)
						break;
				}
				else
				{
					last_rem--;
					if (last_rem == 0u)
					{
						if (below_rem == 0u)
							break;
						active_cutoff = cutoff_d - 1u;
					}
				}
			}
		}
	}

	static void scalar_fast_solve_1d_ls_moments(
		const float* pY,
		const float* pT,
		uint32_t count,
		double& out_M_t,
		double& out_M_y,
		double& out_M_tt,
		double& out_M_ty,
		double& out_t_min,
		double& out_t_max)
	{
		const double t_ref = (double)pT[0];
		const double y_ref = (double)pY[0];
		double t_min = t_ref, t_max = t_ref;
		double M_t = 0.0, M_y = 0.0, M_tt = 0.0, M_ty = 0.0;
		for (uint32_t k = 1u; k < count; k++)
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
		out_M_t = M_t;
		out_M_y = M_y;
		out_M_tt = M_tt;
		out_M_ty = M_ty;
		out_t_min = t_min;
		out_t_max = t_max;
	}

	static float scalar_fast_eval_grid_wsse(
		uint32_t num_grid,
		const float grid_ch_full[4][MAX_BLOCK_PIXELS_PAD],
		const float* pT0,
		const float* pT1,
		bool dual_plane,
		uint32_t ccs,
		bool flip_t0,
		const float e0[4],
		const float ed[4],
		const float cw_f[4])
	{
		float sse = 0.0f;
		for (uint32_t i = 0; i < num_grid; i++)
		{
			const float w0 = flip_t0 ? (1.0f - pT0[i]) : pT0[i];
			const float w1 = dual_plane ? pT1[i] : w0;
			float pe = 0.0f;
			for (uint32_t c = 0; c < 4u; c++)
			{
				const float w = (dual_plane && (c == ccs)) ? w1 : w0;
				const float pred = e0[c] + ed[c] * w;
				const float d = pred - grid_ch_full[c][i];
				pe += cw_f[c] * d * d;
			}
			sse += pe;
		}
		return sse;
	}

	//------------------------------------------------------------------------------------------------
	// Batch S3 Scalar Reference Kernels
	//------------------------------------------------------------------------------------------------

	static void scalar_fast_sym4x4_principal_eig(
		const double mat[4][4],
		double out_eig[4],
		double* pOut_eig2)
	{
		out_eig[0] = out_eig[1] = out_eig[2] = out_eig[3] = 0.0;
		if (pOut_eig2)
			pOut_eig2[0] = pOut_eig2[1] = pOut_eig2[2] = pOut_eig2[3] = 0.0;

		if (!pOut_eig2)
		{
			const double tr = mat[0][0] + mat[1][1] + mat[2][2] + mat[3][3];
			const double q = 0.25 * tr;
			const double a00 = mat[0][0] - q, a11 = mat[1][1] - q, a22 = mat[2][2] - q, a33 = mat[3][3] - q;
			const double a01 = mat[0][1], a02 = mat[0][2], a03 = mat[0][3];
			const double a12 = mat[1][2], a13 = mat[1][3], a23 = mat[2][3];
			const double frob2 = a00 * a00 + a11 * a11 + a22 * a22 + a33 * a33 +
				2.0 * (a01 * a01 + a02 * a02 + a03 * a03 + a12 * a12 + a13 * a13 + a23 * a23);

			if (frob2 > 1e-18 * tr * tr)
			{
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
				for (uint32_t it = 0; it < 8u; it++)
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
					if (dx <= 1e-12 * y)
						break;
				}

				const double lam = q + y;
				const double m00 = mat[0][0] - lam, m11 = mat[1][1] - lam, m22 = mat[2][2] - lam, m33 = mat[3][3] - lam;
				const double p01 = m00 * m11 - a01 * a01;
				const double p02 = m00 * a12 - a01 * a02;
				const double p03 = m00 * a13 - a01 * a03;
				const double p12 = a01 * a12 - a02 * m11;
				const double p13 = a01 * a13 - a03 * m11;
				const double q01 = a02 * a13 - a03 * a12;
				const double q02 = a02 * a23 - m22 * a03;
				const double q03 = a02 * m33 - a23 * a03;
				const double q12 = a12 * a23 - m22 * a13;
				const double q13 = a12 * m33 - a23 * a13;
				const double q23 = m22 * m33 - a23 * a23;

				const double C00 = m11 * q23 - a12 * q13 + a13 * q12;
				const double C01 = -a01 * q23 + a12 * q03 - a13 * q02;
				const double C02 = a01 * q13 - m11 * q03 + a13 * q01;
				const double C03 = -a01 * q12 + m11 * q02 - a12 * q01;
				const double C11 = m00 * q23 - a02 * q03 + a03 * q02;
				const double C12 = -m00 * q13 + a01 * q03 - a03 * q01;
				const double C13 = m00 * q12 - a01 * q02 + a02 * q01;
				const double C22 = a03 * p13 - a13 * p03 + m33 * p01;
				const double C23 = -a03 * p12 + a13 * p02 - a23 * p01;
				const double C33 = a02 * p12 - a12 * p02 + m22 * p01;

				const double rows[4][4] = {
					{ C00, C01, C02, C03 },
					{ C01, C11, C12, C13 },
					{ C02, C12, C22, C23 },
					{ C03, C13, C23, C33 }
				};
				uint32_t best_r = 0;
				double best_n = -1.0;
				for (uint32_t r = 0; r < 4u; r++)
				{
					const double nr = rows[r][0] * rows[r][0] + rows[r][1] * rows[r][1] +
						rows[r][2] * rows[r][2] + rows[r][3] * rows[r][3];
					if (nr > best_n) { best_n = nr; best_r = r; }
				}

				const double tr_abs = fabs(mat[0][0]) + fabs(mat[1][1]) + fabs(mat[2][2]) + fabs(mat[3][3]) + 1e-12;
				const double tr2 = tr_abs * tr_abs;
				const double tr6 = tr2 * tr2 * tr2;
				if (best_n > 1e-10 * tr6)
				{
					const double inv_len = 1.0 / sqrt(best_n);
					for (uint32_t c = 0; c < 4u; c++)
						out_eig[c] = rows[best_r][c] * inv_len;
					return;
				}
			}
		}

		// Exact 4x4 Jacobi fallback
		double A[4][4];
		double V[4][4] = {};
		for (uint32_t r = 0; r < 4u; r++)
		{
			V[r][r] = 1.0;
			for (uint32_t c = 0; c < 4u; c++)
				A[r][c] = mat[r][c];
		}

		for (uint32_t sweep = 0; sweep < 6u; sweep++)
		{
			double max_off = 0.0;
			for (uint32_t p = 0; p < 4u; p++)
			{
				for (uint32_t q = p + 1u; q < 4u; q++)
				{
					const double apq = A[p][q];
					const double abs_apq = fabs(apq);
					if (abs_apq > max_off) max_off = abs_apq;
					if (abs_apq <= 1e-9) continue;

					const double tau = (A[q][q] - A[p][p]) / (2.0 * apq);
					const double t = (tau >= 0.0)
						? (1.0 / (tau + sqrt(1.0 + tau * tau)))
						: (-1.0 / (-tau + sqrt(1.0 + tau * tau)));
					const double c = 1.0 / sqrt(1.0 + t * t);
					const double s = t * c;

					A[p][p] -= t * apq;
					A[q][q] += t * apq;
					A[p][q] = A[q][p] = 0.0;

					for (uint32_t k = 0; k < 4u; k++)
					{
						if ((k == p) || (k == q)) continue;
						const double akp = A[k][p], akq = A[k][q];
						A[k][p] = A[p][k] = c * akp - s * akq;
						A[k][q] = A[q][k] = s * akp + c * akq;
					}
					for (uint32_t k = 0; k < 4u; k++)
					{
						const double vkp = V[k][p], vkq = V[k][q];
						V[k][p] = c * vkp - s * vkq;
						V[k][q] = s * vkp + c * vkq;
					}
				}
			}
			if (max_off <= 1e-8) break;
		}

		uint32_t best_k = 0;
		for (uint32_t k = 1u; k < 4u; k++)
			if (A[k][k] > A[best_k][best_k]) best_k = k;
		for (uint32_t k = 0; k < 4u; k++)
			out_eig[k] = V[k][best_k];

		if (pOut_eig2)
		{
			uint32_t second_k = (best_k == 0u) ? 1u : 0u;
			for (uint32_t k = 0; k < 4u; k++)
				if ((k != best_k) && (A[k][k] > A[second_k][second_k]))
					second_k = k;
			if (A[second_k][second_k] > 1e-6)
			{
				for (uint32_t k = 0; k < 4u; k++)
					pOut_eig2[k] = V[k][second_k];
			}
		}
	}

	static void scalar_fast_sym3x3_max_eig_f_x4(
		const float c00[4], const float c01[4], const float c02[4],
		const float c11[4], const float c12[4], const float c22[4],
		float out_lam[4])
	{
		for (uint32_t i = 0; i < 4u; i++)
		{
			const float a00 = c00[i], a01 = c01[i], a02 = c02[i], a11 = c11[i], a12 = c12[i], a22 = c22[i];
			const float p1 = a01 * a01 + a02 * a02 + a12 * a12;
			if (p1 <= 0.0f)
			{
				const float m12 = (a11 > a22) ? a11 : a22;
				out_lam[i] = (a00 > m12) ? a00 : m12;
				continue;
			}
			const float q = (a00 + a11 + a22) * (1.0f / 3.0f);
			const float b00 = a00 - q, b11 = a11 - q, b22 = a22 - q;
			const float p2 = b00 * b00 + b11 * b11 + b22 * b22 + 2.0f * p1;
			const float p = sqrtf((p2 > 0.0f) ? (p2 * (1.0f / 6.0f)) : 0.0f);
			if (p <= 0.0f)
			{
				out_lam[i] = q;
				continue;
			}
			const float inv_p = 1.0f / p;
			const float m00 = b00 * inv_p, m11 = b11 * inv_p, m22 = b22 * inv_p;
			const float m01 = a01 * inv_p, m02 = a02 * inv_p, m12 = a12 * inv_p;
			const float detB =
				m00 * (m11 * m22 - m12 * m12) -
				m01 * (m01 * m22 - m12 * m02) +
				m02 * (m01 * m12 - m11 * m02);
			const float r = scalar_clampf_nan_lo(detB * 0.5f, -1.0f, 1.0f);
			const float u_arg = 0.5f * (1.0f + r);
			const float u = sqrtf((u_arg > 0.0f) ? u_arg : 0.0f);
			const float p4 = (((0.005475628f * u - 0.022259157f) * u + 0.05014254f) * u - 0.11068631f) * u + 0.5773371f;
			float x = 0.5f + u * p4;
			const float df = 12.0f * x * x - 3.0f;
			if (df > 1e-6f)
			{
				const float t = x - 0.5f;
				x -= (t * t * (6.0f + 4.0f * t) - (1.0f + r)) / df;
			}
			out_lam[i] = q + 2.0f * p * x;
		}
	}

	static void scalar_fast_analyze_block_pixels(
		uint32_t num_pixels,
		const uint8_t* pSrc_rgba,
		float out_ch[4][MAX_BLOCK_PIXELS_PAD],
		uint8_t out_src_u8[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t out_m1[4],
		uint32_t out_m2[4][4],
		uint8_t out_mn[4],
		uint8_t out_mx[4],
		bool& out_luma_only,
		bool& out_has_alpha)
	{
		bool luma_only = true;
		uint32_t s0 = 0, s1 = 0, s2 = 0, s3 = 0;
		uint32_t m00 = 0, m01 = 0, m02 = 0, m03 = 0;
		uint32_t m11 = 0, m12 = 0, m13 = 0;
		uint32_t m22 = 0, m23 = 0, m33 = 0;
		uint32_t mn0 = 255u, mn1 = 255u, mn2 = 255u, mn3 = 255u;
		uint32_t mx0 = 0, mx1 = 0, mx2 = 0, mx3 = 0;

		for (uint32_t i = 0; i < num_pixels; i++)
		{
			const uint32_t r = pSrc_rgba[i * 4u + 0u];
			const uint32_t g = pSrc_rgba[i * 4u + 1u];
			const uint32_t b = pSrc_rgba[i * 4u + 2u];
			const uint32_t a = pSrc_rgba[i * 4u + 3u];
			if ((r != g) || (r != b))
				luma_only = false;
			if (r < mn0) mn0 = r; if (r > mx0) mx0 = r;
			if (g < mn1) mn1 = g; if (g > mx1) mx1 = g;
			if (b < mn2) mn2 = b; if (b > mx2) mx2 = b;
			if (a < mn3) mn3 = a; if (a > mx3) mx3 = a;
			out_ch[0][i] = (float)r; out_ch[1][i] = (float)g; out_ch[2][i] = (float)b; out_ch[3][i] = (float)a;
			out_src_u8[0][i] = (uint8_t)r; out_src_u8[1][i] = (uint8_t)g; out_src_u8[2][i] = (uint8_t)b; out_src_u8[3][i] = (uint8_t)a;
			s0 += r; s1 += g; s2 += b; s3 += a;
			m00 += r * r; m01 += r * g; m02 += r * b; m03 += r * a;
			m11 += g * g; m12 += g * b; m13 += g * a;
			m22 += b * b; m23 += b * a; m33 += a * a;
		}
		if (num_pixels < MAX_BLOCK_PIXELS_PAD)
		{
			for (uint32_t c = 0; c < 4u; c++)
			{
				memset(out_ch[c] + num_pixels, 0, sizeof(float) * (MAX_BLOCK_PIXELS_PAD - num_pixels));
				memset(out_src_u8[c] + num_pixels, 0, MAX_BLOCK_PIXELS_PAD - num_pixels);
			}
		}

		out_m1[0] = s0; out_m1[1] = s1; out_m1[2] = s2; out_m1[3] = s3;
		out_m2[0][0] = m00; out_m2[0][1] = out_m2[1][0] = m01; out_m2[0][2] = out_m2[2][0] = m02; out_m2[0][3] = out_m2[3][0] = m03;
		out_m2[1][1] = m11; out_m2[1][2] = out_m2[2][1] = m12; out_m2[1][3] = out_m2[3][1] = m13;
		out_m2[2][2] = m22; out_m2[2][3] = out_m2[3][2] = m23;
		out_m2[3][3] = m33;
		out_mn[0] = (uint8_t)mn0; out_mn[1] = (uint8_t)mn1; out_mn[2] = (uint8_t)mn2; out_mn[3] = (uint8_t)mn3;
		out_mx[0] = (uint8_t)mx0; out_mx[1] = (uint8_t)mx1; out_mx[2] = (uint8_t)mx2; out_mx[3] = (uint8_t)mx3;
		out_luma_only = luma_only;
		out_has_alpha = (num_pixels > 0u) && (mn3 < 255u);
	}

	static void scalar_fast_shared_cov4_moments(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t count,
		const double anchor[4],
		double out_M1[4],
		double out_M2[4][4])
	{
		double M1[4] = { 0.0, 0.0, 0.0, 0.0 };
		double M2[4][4] = {};
		for (uint32_t k = 0; k < count; k++)
		{
			const double d0 = (double)ch_buf[0][k] - anchor[0];
			const double d1 = (double)ch_buf[1][k] - anchor[1];
			const double d2 = (double)ch_buf[2][k] - anchor[2];
			const double d3 = (double)ch_buf[3][k] - anchor[3];
			M1[0] += d0; M1[1] += d1; M1[2] += d2; M1[3] += d3;
			M2[0][0] += d0 * d0; M2[0][1] += d0 * d1; M2[0][2] += d0 * d2; M2[0][3] += d0 * d3;
			M2[1][1] += d1 * d1; M2[1][2] += d1 * d2; M2[1][3] += d1 * d3;
			M2[2][2] += d2 * d2; M2[2][3] += d2 * d3;
			M2[3][3] += d3 * d3;
		}
		for (uint32_t c = 0; c < 4u; c++)
			out_M1[c] = M1[c];
		for (uint32_t r = 0; r < 4u; r++)
			for (uint32_t c = r; c < 4u; c++)
				out_M2[r][c] = out_M2[c][r] = M2[r][c];
	}

	static void scalar_fast_pca_project_minmax(
		const float ch_buf[4][MAX_BLOCK_PIXELS_PAD],
		uint32_t count,
		uint32_t num_act,
		const uint32_t act[4],
		const float we[4],
		float& out_p_min,
		float& out_p_max)
	{
		float p_min = 1e30f, p_max = -1e30f;
		if (num_act == 2u)
		{
			const float* p0 = ch_buf[act[0]];
			const float* p1 = ch_buf[act[1]];
			const float w0 = we[act[0]], w1 = we[act[1]];
			for (uint32_t k = 0; k < count; k++)
			{
				const float proj = w0 * p0[k] + w1 * p1[k];
				if (proj < p_min) p_min = proj;
				if (proj > p_max) p_max = proj;
			}
		}
		else if (num_act == 3u)
		{
			const float* p0 = ch_buf[act[0]];
			const float* p1 = ch_buf[act[1]];
			const float* p2 = ch_buf[act[2]];
			const float w0 = we[act[0]], w1 = we[act[1]], w2 = we[act[2]];
			for (uint32_t k = 0; k < count; k++)
			{
				const float proj = w0 * p0[k] + w1 * p1[k] + w2 * p2[k];
				if (proj < p_min) p_min = proj;
				if (proj > p_max) p_max = proj;
			}
		}
		else
		{
			const float* p0 = ch_buf[0];
			const float* p1 = ch_buf[1];
			const float* p2 = ch_buf[2];
			const float* p3 = ch_buf[3];
			const float w0 = we[0], w1 = we[1], w2 = we[2], w3 = we[3];
			for (uint32_t k = 0; k < count; k++)
			{
				const float proj = w0 * p0[k] + w1 * p1[k] + w2 * p2[k] + w3 * p3[k];
				if (proj < p_min) p_min = proj;
				if (proj > p_max) p_max = proj;
			}
		}
		out_p_min = p_min;
		out_p_max = p_max;
	}

