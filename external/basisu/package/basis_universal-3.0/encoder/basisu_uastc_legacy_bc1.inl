// basisu_uastc_legacy_bc1.inl
// Frozen v2.50.0 BC1 + UASTC hint1 encoder oracle (with UB fixes only).
// Present solely so UASTC LDR 4x4's compute_bc1_hints() can dual-verify bc1_hint0 and bc1_hint1
// against both the v3.0 transcoder and shipped v2.50.0/older transcoders in the field, ensuring
// newly generated UASTC KTX2/Basis files do not regress on legacy transcoders.
// WARNING: Do NOT use this legacy encoder for any new encoder work — use basist::encode_bc1()
// in transcoder/basisu_transcoder.cpp instead, which is faster and higher quality.
// WARNING: Do NOT modify the algorithm or rounding behavior in this file — any changes here
// could impact BC1/BC3 transcode quality or compatibility with older shipped transcoders.

namespace uastc_legacy_bc1
{
	struct vec3f
	{
		float c[3];
	};

	struct bc1_match_entry
	{
		uint8_t m_hi;
		uint8_t m_lo;
	};

	static void prepare_bc1_single_color_table(bc1_match_entry* pTable, const uint8_t* pExpand, int size0, int size1)
	{
		for (int i = 0; i < 256; i++)
		{
			int lowest_e = 256;
			for (int lo = 0; lo < size0; lo++)
			{
				for (int hi = 0; hi < size1; hi++)
				{
					const int lo_e = pExpand[lo], hi_e = pExpand[hi];
					int e = basisu::iabs(((hi_e * 2 + lo_e) / 3) - i);
					e += (basisu::iabs(hi_e - lo_e) * 3) / 100;

					if (e < lowest_e)
					{
						pTable[i].m_hi = static_cast<uint8_t>(hi);
						pTable[i].m_lo = static_cast<uint8_t>(lo);
						lowest_e = e;
					}
				}
			}
		}
	}

	static bc1_match_entry g_match5_equals_1[256];
	static bc1_match_entry g_match6_equals_1[256];
	static bool g_initialized = false;

	static void init()
	{
		if (g_initialized)
			return;

		uint8_t bc1_expand5[32];
		for (int i = 0; i < 32; i++)
			bc1_expand5[i] = static_cast<uint8_t>((i << 3) | (i >> 2));
		prepare_bc1_single_color_table(g_match5_equals_1, bc1_expand5, 32, 32);

		uint8_t bc1_expand6[64];
		for (int i = 0; i < 64; i++)
			bc1_expand6[i] = static_cast<uint8_t>((i << 2) | (i >> 4));
		prepare_bc1_single_color_table(g_match6_equals_1, bc1_expand6, 64, 64);

		g_initialized = true;
	}

	static void bc1_find_sels(const basist::color32* pSrc_pixels, uint32_t lr, uint32_t lg, uint32_t lb, uint32_t hr, uint32_t hg, uint32_t hb, uint8_t sels[16])
	{
		uint32_t block_r[4], block_g[4], block_b[4];

		block_r[0] = (lr << 3) | (lr >> 2); block_g[0] = (lg << 2) | (lg >> 4); block_b[0] = (lb << 3) | (lb >> 2);
		block_r[3] = (hr << 3) | (hr >> 2); block_g[3] = (hg << 2) | (hg >> 4); block_b[3] = (hb << 3) | (hb >> 2);
		block_r[1] = (block_r[0] * 2 + block_r[3]) / 3; block_g[1] = (block_g[0] * 2 + block_g[3]) / 3; block_b[1] = (block_b[0] * 2 + block_b[3]) / 3;
		block_r[2] = (block_r[3] * 2 + block_r[0]) / 3; block_g[2] = (block_g[3] * 2 + block_g[0]) / 3; block_b[2] = (block_b[3] * 2 + block_b[0]) / 3;

		int ar = (int)block_r[3] - (int)block_r[0], ag = (int)block_g[3] - (int)block_g[0], ab = (int)block_b[3] - (int)block_b[0];

		int dots[4];
		for (uint32_t i = 0; i < 4; i++)
			dots[i] = (int)block_r[i] * ar + (int)block_g[i] * ag + (int)block_b[i] * ab;

		int t0 = dots[0] + dots[1], t1 = dots[1] + dots[2], t2 = dots[2] + dots[3];

		ar *= 2; ag *= 2; ab *= 2;

		for (uint32_t i = 0; i < 16; i++)
		{
			const int d = pSrc_pixels[i].r * ar + pSrc_pixels[i].g * ag + pSrc_pixels[i].b * ab;
			static const uint8_t s_sels[4] = { 3, 2, 1, 0 };

			sels[i] = s_sels[(d <= t0) + (d < t1) + (d < t2)];
		}
	}

	static bool compute_least_squares_endpoints_rgb(const basist::color32* pColors, const uint8_t* pSelectors, vec3f* pXl, vec3f* pXh)
	{
		uint32_t uq00_r = 0, ut_r = 0, uq00_g = 0, ut_g = 0, uq00_b = 0, ut_b = 0;

		static const uint32_t s_weight_vals[4] = { 0x000009, 0x010204, 0x040201, 0x090000 };

		uint32_t weight_accum = 0;
		for (uint32_t i = 0; i < 16; i++)
		{
			const uint32_t r = pColors[i].c[0], g = pColors[i].c[1], b = pColors[i].c[2];
			const uint32_t sel = pSelectors[i];
			ut_r += r;
			ut_g += g;
			ut_b += b;
			weight_accum += s_weight_vals[sel];
			uq00_r += sel * r;
			uq00_g += sel * g;
			uq00_b += sel * b;
		}

		float q00_r = (float)uq00_r, t_r = (float)ut_r;
		float q00_g = (float)uq00_g, t_g = (float)ut_g;
		float q00_b = (float)uq00_b, t_b = (float)ut_b;

		float q10_r = t_r * 3.0f - q00_r;
		float q10_g = t_g * 3.0f - q00_g;
		float q10_b = t_b * 3.0f - q00_b;

		float z00 = (float)((weight_accum >> 16) & 0xFF);
		float z10 = (float)((weight_accum >> 8) & 0xFF);
		float z11 = (float)(weight_accum & 0xFF);
		float z01 = z10;

		float det = z00 * z11 - z01 * z10;
		if (fabsf(det) < 1e-8f)
			return false;

		det = 3.0f / det;

		float iz00, iz01, iz10, iz11;
		iz00 = z11 * det;
		iz01 = -z01 * det;
		iz10 = -z10 * det;
		iz11 = z00 * det;

		pXl->c[0] = iz00 * q00_r + iz01 * q10_r; pXh->c[0] = iz10 * q00_r + iz11 * q10_r;
		pXl->c[1] = iz00 * q00_g + iz01 * q10_g; pXh->c[1] = iz10 * q00_g + iz11 * q10_g;
		pXl->c[2] = iz00 * q00_b + iz01 * q10_b; pXh->c[2] = iz10 * q00_b + iz11 * q10_b;

		for (uint32_t c = 0; c < 3; c++)
		{
			if ((pXl->c[c] < 0.0f) || (pXh->c[c] > 255.0f))
			{
				uint32_t lo_v = UINT32_MAX, hi_v = 0;
				for (uint32_t i = 0; i < 16; i++)
				{
					lo_v = basisu::minimumu(lo_v, pColors[i].c[c]);
					hi_v = basisu::maximumu(hi_v, pColors[i].c[c]);
				}

				if (lo_v == hi_v)
				{
					pXl->c[c] = (float)lo_v;
					pXh->c[c] = (float)hi_v;
				}
			}
		}

		return true;
	}

	static void encode_bc1_solid_block(void* pDst, uint32_t fr, uint32_t fg, uint32_t fb)
	{
		BASISU_ASSERT(g_initialized);
		dxt1_block* pDst_block = static_cast<dxt1_block*>(pDst);

		uint32_t mask = 0xAA;
		uint32_t max16 = ((uint32_t)g_match5_equals_1[fr].m_hi << 11) | ((uint32_t)g_match6_equals_1[fg].m_hi << 5) | (uint32_t)g_match5_equals_1[fb].m_hi;
		uint32_t min16 = ((uint32_t)g_match5_equals_1[fr].m_lo << 11) | ((uint32_t)g_match6_equals_1[fg].m_lo << 5) | (uint32_t)g_match5_equals_1[fb].m_lo;

		if (min16 == max16)
		{
			mask = 0;

			if (min16 > 0)
				min16--;
			else
			{
				BASISU_ASSERT(min16 == max16 && max16 == 0);

				max16 = 1;
				min16 = 0;
				mask = 0x55;
			}

			BASISU_ASSERT(max16 > min16);
		}

		if (max16 < min16)
		{
			std::swap(max16, min16);
			mask ^= 0x55;
		}

		pDst_block->set_low_color(static_cast<uint16_t>(max16));
		pDst_block->set_high_color(static_cast<uint16_t>(min16));
		pDst_block->m_selectors[0] = static_cast<uint8_t>(mask);
		pDst_block->m_selectors[1] = static_cast<uint8_t>(mask);
		pDst_block->m_selectors[2] = static_cast<uint8_t>(mask);
		pDst_block->m_selectors[3] = static_cast<uint8_t>(mask);
	}

	static inline uint8_t to_5(uint32_t v) { v = v * 31 + 128; return (uint8_t)((v + (v >> 8)) >> 8); }
	static inline uint8_t to_6(uint32_t v) { v = v * 63 + 128; return (uint8_t)((v + (v >> 8)) >> 8); }

	static void encode_bc1(void* pDst, const uint8_t* pPixels, uint32_t flags)
	{
		BASISU_ASSERT(g_initialized);
		const basist::color32* pSrc_pixels = (const basist::color32*)pPixels;
		dxt1_block* pDst_block = static_cast<dxt1_block*>(pDst);

		int avg_r = -1, avg_g = 0, avg_b = 0;
		uint32_t lr = 0, lg = 0, lb = 0, hr = 0, hg = 0, hb = 0;
		uint8_t sels[16];

		const bool use_sels = (flags & basist::cEncodeBC1UseSelectors) != 0;
		if (use_sels)
		{
			const uint32_t s = (uint32_t)pDst_block->m_selectors[0] | ((uint32_t)pDst_block->m_selectors[1] << 8) | ((uint32_t)pDst_block->m_selectors[2] << 16) | ((uint32_t)pDst_block->m_selectors[3] << 24);

			static const uint8_t s_sel_tran[4] = { 0, 3, 1, 2 };

			for (uint32_t i = 0; i < 16; i++)
				sels[i] = s_sel_tran[(s >> (i * 2)) & 3];
		}
		else
		{
			const uint32_t fr = pSrc_pixels[0].r, fg = pSrc_pixels[0].g, fb = pSrc_pixels[0].b;

			uint32_t j;
			for (j = 1; j < 16; j++)
				if ((pSrc_pixels[j].r != fr) || (pSrc_pixels[j].g != fg) || (pSrc_pixels[j].b != fb))
					break;

			if (j == 16)
			{
				encode_bc1_solid_block(pDst, fr, fg, fb);
				return;
			}

			int total_r = (int)fr, total_g = (int)fg, total_b = (int)fb;
			int max_r = (int)fr, max_g = (int)fg, max_b = (int)fb;
			int min_r = (int)fr, min_g = (int)fg, min_b = (int)fb;
			for (uint32_t i = 1; i < 16; i++)
			{
				const int r = pSrc_pixels[i].r, g = pSrc_pixels[i].g, b = pSrc_pixels[i].b;
				max_r = basisu::maximum(max_r, r); max_g = basisu::maximum(max_g, g); max_b = basisu::maximum(max_b, b);
				min_r = basisu::minimum(min_r, r); min_g = basisu::minimum(min_g, g); min_b = basisu::minimum(min_b, b);
				total_r += r; total_g += g; total_b += b;
			}

			avg_r = (total_r + 8) >> 4;
			avg_g = (total_g + 8) >> 4;
			avg_b = (total_b + 8) >> 4;

			int icov[6] = { 0, 0, 0, 0, 0, 0 };
			for (uint32_t i = 0; i < 16; i++)
			{
				int r = (int)pSrc_pixels[i].r - avg_r;
				int g = (int)pSrc_pixels[i].g - avg_g;
				int b = (int)pSrc_pixels[i].b - avg_b;
				icov[0] += r * r;
				icov[1] += r * g;
				icov[2] += r * b;
				icov[3] += g * g;
				icov[4] += g * b;
				icov[5] += b * b;
			}

			float cov[6];
			for (uint32_t i = 0; i < 6; i++)
				cov[i] = static_cast<float>(icov[i]) * (1.0f / 255.0f);

			float xr = (float)(max_r - min_r);
			float xg = (float)(max_g - min_g);
			float xb = (float)(max_b - min_b);
			for (uint32_t power_iter = 0; power_iter < 4; power_iter++)
			{
				float r = xr * cov[0] + xg * cov[1] + xb * cov[2];
				float g = xr * cov[1] + xg * cov[3] + xb * cov[4];
				float b = xr * cov[2] + xg * cov[4] + xb * cov[5];
				xr = r; xg = g; xb = b;
			}

			float k = basisu::maximum(fabsf(xr), fabsf(xg), fabsf(xb));
			int saxis_r = 306, saxis_g = 601, saxis_b = 117;
			if (k >= 2)
			{
				float m = 1024.0f / k;
				saxis_r = (int)(xr * m);
				saxis_g = (int)(xg * m);
				saxis_b = (int)(xb * m);
			}

			int low_dot = INT_MAX, high_dot = INT_MIN;
			uint32_t low_c = 0, high_c = 0;
			for (uint32_t i = 0; i < 16; i++)
			{
				int dot = pSrc_pixels[i].r * saxis_r + pSrc_pixels[i].g * saxis_g + pSrc_pixels[i].b * saxis_b;
				if (dot < low_dot)
				{
					low_dot = dot;
					low_c = i;
				}
				if (dot > high_dot)
				{
					high_dot = dot;
					high_c = i;
				}
			}

			lr = to_5(pSrc_pixels[low_c].r);
			lg = to_6(pSrc_pixels[low_c].g);
			lb = to_5(pSrc_pixels[low_c].b);

			hr = to_5(pSrc_pixels[high_c].r);
			hg = to_6(pSrc_pixels[high_c].g);
			hb = to_5(pSrc_pixels[high_c].b);

			bc1_find_sels(pSrc_pixels, lr, lg, lb, hr, hg, hb, sels);
		}

		const uint32_t total_ls_passes = (flags & basist::cEncodeBC1HigherQuality) ? 3 : (flags & basist::cEncodeBC1HighQuality ? 2 : 1);
		for (uint32_t ls_pass = 0; ls_pass < total_ls_passes; ls_pass++)
		{
			vec3f xl, xh;
			if (!compute_least_squares_endpoints_rgb(pSrc_pixels, sels, &xl, &xh))
			{
				if (avg_r < 0)
				{
					int total_r = 0, total_g = 0, total_b = 0;
					for (uint32_t i = 0; i < 16; i++)
					{
						total_r += pSrc_pixels[i].r;
						total_g += pSrc_pixels[i].g;
						total_b += pSrc_pixels[i].b;
					}

					avg_r = (total_r + 8) >> 4;
					avg_g = (total_g + 8) >> 4;
					avg_b = (total_b + 8) >> 4;
				}

				lr = g_match5_equals_1[avg_r].m_hi;
				lg = g_match6_equals_1[avg_g].m_hi;
				lb = g_match5_equals_1[avg_b].m_hi;

				hr = g_match5_equals_1[avg_r].m_lo;
				hg = g_match6_equals_1[avg_g].m_lo;
				hb = g_match5_equals_1[avg_b].m_lo;
			}
			else
			{
				lr = static_cast<uint32_t>(basisu::clamp((int)((xl.c[0]) * (31.0f / 255.0f) + .5f), 0, 31));
				lg = static_cast<uint32_t>(basisu::clamp((int)((xl.c[1]) * (63.0f / 255.0f) + .5f), 0, 63));
				lb = static_cast<uint32_t>(basisu::clamp((int)((xl.c[2]) * (31.0f / 255.0f) + .5f), 0, 31));

				hr = static_cast<uint32_t>(basisu::clamp((int)((xh.c[0]) * (31.0f / 255.0f) + .5f), 0, 31));
				hg = static_cast<uint32_t>(basisu::clamp((int)((xh.c[1]) * (63.0f / 255.0f) + .5f), 0, 63));
				hb = static_cast<uint32_t>(basisu::clamp((int)((xh.c[2]) * (31.0f / 255.0f) + .5f), 0, 31));
			}

			bc1_find_sels(pSrc_pixels, lr, lg, lb, hr, hg, hb, sels);
		}

		uint32_t lc16 = dxt1_block::pack_unscaled_color(lr, lg, lb);
		uint32_t hc16 = dxt1_block::pack_unscaled_color(hr, hg, hb);

		if (lc16 == hc16)
		{
			uint8_t mask = 0;

			if (hc16 > 0)
				hc16--;
			else
			{
				BASISU_ASSERT(lc16 == hc16 && hc16 == 0);

				hc16 = 0;
				lc16 = 1;
				mask = 0x55;
			}

			BASISU_ASSERT(lc16 > hc16);
			pDst_block->set_low_color(static_cast<uint16_t>(lc16));
			pDst_block->set_high_color(static_cast<uint16_t>(hc16));

			pDst_block->m_selectors[0] = mask;
			pDst_block->m_selectors[1] = mask;
			pDst_block->m_selectors[2] = mask;
			pDst_block->m_selectors[3] = mask;
		}
		else
		{
			uint8_t invert_mask = 0;
			if (lc16 < hc16)
			{
				std::swap(lc16, hc16);
				invert_mask = 0x55;
			}

			BASISU_ASSERT(lc16 > hc16);
			pDst_block->set_low_color((uint16_t)lc16);
			pDst_block->set_high_color((uint16_t)hc16);

			uint32_t packed_sels = 0;
			static const uint8_t s_sel_trans[4] = { 0, 2, 3, 1 };
			for (uint32_t i = 0; i < 16; i++)
				packed_sels |= ((uint32_t)s_sel_trans[sels[i]] << (i * 2));

			pDst_block->m_selectors[0] = static_cast<uint8_t>((packed_sels & 0xFFU) ^ invert_mask);
			pDst_block->m_selectors[1] = static_cast<uint8_t>(((packed_sels >> 8) & 0xFFU) ^ invert_mask);
			pDst_block->m_selectors[2] = static_cast<uint8_t>(((packed_sels >> 16) & 0xFFU) ^ invert_mask);
			pDst_block->m_selectors[3] = static_cast<uint8_t>(((packed_sels >> 24) & 0xFFU) ^ invert_mask);
		}
	}

	static void transcode_uastc_to_bc1_hint1(const basist::unpacked_uastc_block& unpacked_src_blk, const basist::color32 block_pixels[4][4], void* pDst, bool high_quality)
	{
		static const uint8_t s_uastc5_to_bc1[32] = { 0, 0, 0, 0, 0, 0, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 1, 1, 1, 1, 1, 1 };
		static const uint8_t s_uastc4_to_bc1[16] = { 0, 0, 0, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 1, 1, 1 };
		static const uint8_t s_uastc3_to_bc1[8] = { 0, 0, 2, 2, 3, 3, 1, 1 };
		static const uint8_t s_uastc2_to_bc1[4] = { 0, 2, 3, 1 };
		static const uint8_t s_uastc1_to_bc1[2] = { 0, 1 };
		static const uint8_t* const s_legacy_uastc_to_bc1_weights[6] = { nullptr, s_uastc1_to_bc1, s_uastc2_to_bc1, s_uastc3_to_bc1, s_uastc4_to_bc1, s_uastc5_to_bc1 };

		const uint32_t mode = unpacked_src_blk.m_mode;
		const basist::astc_block_desc& astc_blk = unpacked_src_blk.m_astc;
		dxt1_block& b = *static_cast<dxt1_block*>(pDst);

		b.set_low_color(1);
		b.set_high_color(0);

		const uint8_t* pTran = s_legacy_uastc_to_bc1_weights[basist::g_uastc_mode_weight_bits[mode]];
		const uint32_t plane_shift = basist::g_uastc_mode_planes[mode] - 1;

		uint32_t sels = 0;
		for (int i = 15; i >= 0; --i)
		{
			sels <<= 2;
			sels |= pTran[astc_blk.m_weights[i << plane_shift]];
		}

		b.m_selectors[0] = static_cast<uint8_t>(sels & 0xFFU);
		b.m_selectors[1] = static_cast<uint8_t>((sels >> 8) & 0xFFU);
		b.m_selectors[2] = static_cast<uint8_t>((sels >> 16) & 0xFFU);
		b.m_selectors[3] = static_cast<uint8_t>((sels >> 24) & 0xFFU);

		encode_bc1(&b, (const uint8_t*)&block_pixels[0][0].c[0], (high_quality ? basist::cEncodeBC1HighQuality : 0) | basist::cEncodeBC1UseSelectors);
	}
}
