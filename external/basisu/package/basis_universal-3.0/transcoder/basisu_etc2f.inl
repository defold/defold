// File: basisu_etc2f.inl
// etc2f: real-time ETC2 RGB block encoder, for ETC2 RGB output and the color half of ETC2 RGBA output from XUASTC LDR, ASTC LDR, XUBC7, DDS
// and UASTC LDR 4x4 sources (unless cDecodeFlagsNoFullETC2Encoder is set), and for the blocks the ETC1S cDecodeFlagsETC1SHighQualityChromaFiltering chroma filter
// re-encodes. It adds ETC2's planar, T and H modes to etc1f, picking the mode from cheap integer block statistics
// instead of encoding every mode. Declarations: namespace etc2f in basisu_transcoder_internal.h.
// Included by basisu_transcoder.cpp inside namespace basist, right after namespace etc1f, and only if BASISD_SUPPORT_XUASTC and
// BASISD_SUPPORT_FULL_ETC2_ENCODER are both 1. Reuses (doesn't modify) etc1f: pack_etc1(), corr_round_444(), get_block_colors(), expand4(),
// and for solid blocks its gray table, solid tables (g_solid8_5/4_*, g_solid8_th) and write_solid_etc1_block().
//
// Per block (all decisions are integer/fixed point, so the output is identical on every compiler and CPU):
//   1. Solid block (without a hint): always a solid block (one color for all 16 pixels, never a sloped plane, see pack_solid_no_hint()): etc1f's exact
//      gray table for grays, else the lowest RGB SSE of planar O=H=V, a single selector ETC1 block and a single paint T block (the last searched color's block is memoized in the state's ETC2 slot).
//   2. One statistics pass: RGB SSE about the mean, its chroma part (perpendicular to gray), the least squares plane residual, luma range.
//   3. Predict etc1f's SSE from those statistics (a linear fit, x4096 fixed point).
//   4. Planar: super-flat blocks, or plane residual well below the etc1f prediction (refused if a fitted corner color has to be clamped).
//      A super-flat plane whose exact SSE is above 1.5x the block's SSE about the mean is verified against etc1f (high quality: any
//      super-flat plane with a nonzero SSE).
//   5. T/H, for blocks with enough variance and chroma or luma range: principal axis, 1-D 2-means, cluster base colors, and an analytic
//      choice of the distance; used if the two cluster estimate is well below the etc1f prediction, then fitted exactly.
//   6. Otherwise etc1f. With the verify flags, etc1f also runs on the planar/T/H candidates, and the lower exact SSE wins.
//   7. Near-solid (high quality only): when the result is the ETC1 block (step 6, or the kept hint) and the SSE about the mean is small
//      (m_near_solid_max_sse, 512), the solid block nearest the exact mean (see try_near_solid()) replaces it if its exact SSE is strictly
//      lower. Most of these blocks are ones etc1f encodes as two flat halves. Off in the default preset: there it averaged +0.01-0.03 dB for
//      about 4-5% more instructions.
// The thresholds (pack_params) were tuned on the Kodak images, tough.png and wikipedia.png.
// High quality (pack_etc2() with high_quality=true): fits both T and H, always verifies planar against etc1f, and uses looser planar and T/H gates.
//
// With an ETC1 hint (a caller-supplied plain ETC1 block, e.g. UASTC's; it MUST be plain ETC1, which only a Debug build checks, see pack_etc2()):
// the hint replaces etc1f (etc1f never runs) and its exact SSE replaces the
// predicted etc1f error in steps 4-5 (planar gate at max(planar_k, 1000) per mille, T/H at th_k). Every candidate is then verified against the
// hint, including solid and super-flat planar blocks and planar blocks with a clamped corner, a plane that loses still goes on to T/H, and the
// hint is kept unless a candidate's exact SSE is strictly lower.
//
// No mutable global state (only init-time tables are read: etc1f's, and etc2f's own decoded solid values, built by init()), no heap. The only per-call state is pack_etc1_etc2_state: etc2f reads and writes only its ETC2 slot (the last no-hint
// solid block that needed the search), and etc1f (run for non-solid no-hint blocks only) only its ETC1 slot. The solid search uses etc1f's tables (built in etc1f::init()).

namespace etc2f
{
	// ETC2 T/H distance table
	static const int g_th_dist[8] = { 3, 6, 11, 16, 23, 32, 41, 64 };

	// Exact round-half-up of sum/n (1 <= n <= 16) without a division: uint32 ceil(65536/n)
	static const uint32_t g_recip16[17] = { 0, 65536, 32768, 21846, 16384, 13108, 10923, 9363, 8192, 7282, 6554, 5958, 5462, 5042, 4682, 4370, 4096 };

	// Decision thresholds. Errors are RGB sums of squared 8-bit differences over the 16 pixels (48 = 1.0 MSE).
	struct pack_params
	{
		// Predicted etc1f SSE, x4096: pred = c0 + c_sse*SSE_total + c_chroma*chroma_SSE + c_resid*plane_resid + c_range2*luma_range^2
		int m_pred_c0, m_pred_sse, m_pred_chroma, m_pred_resid, m_pred_range2;

		// Planar when plane_resid + m_planar_quant <= m_planar_k/1000 * pred (m_planar_quant ~ the 6/7/6 quantization SSE)
		int m_planar_k;
		int m_planar_quant;
		int m_planar_max_resid;			// never planar above this plane residual (real edge/texture energy)
		int m_planar_max_luma_range;
		int m_flat_max_sse_total;		// super-flat: planar without the classifier when SSE_total <= this
		int m_flat_verify_k;			// super-flat, no hint: verify the plane against etc1f when its exact SSE * 16 > this * SSE_total (24 = 1.5x), 0 = always
		bool m_planar_verify;			// run etc1f on the planar blocks and keep it when it's better (else refuse planar only if a corner clamped)
		int m_solid_planar_max_sse;		// solid blocks with a hint: planar O=H=V when its per pixel SSE <= this (and below the hint's), -1 = never

		// T/H: pre-gate SSE_total >= min_sse_total and (chroma_SSE >= min_chroma or luma_range >= min_luma_range), then
		// T/H when the analytic two cluster SSE < m_th_k/1000 * pred
		int m_th_min_sse_total;
		int m_th_min_chroma;
		int m_th_min_luma_range;
		int m_th_k;
		bool m_th_verify;				// run etc1f on the T/H blocks and keep it when it's better
		bool m_th_fit_both;				// fit both T and H exactly (else only the one with the lower analytic SSE)

		// Near-solid: when the result is the ETC1 block (etc1f's or a kept hint, including after a refused plane) and SSE_total <= this, try the
		// solid block nearest the exact mean (try_near_solid()) and keep it only if its exact SSE is strictly lower. 0 = never. (Below
		// m_th_min_sse_total T/H isn't tried.)
		int m_near_solid_max_sse;
	};

	// Predictor: (152.2, -0.0562, 0.5806, 0.0649, 0.4527) * 4096, a least squares fit on Kodak, tough.png and wikipedia.png.
	static const pack_params g_default_params =
	{
		623519, -230, 2378, 266, 1854,
		600, 80, 1024, 255, 192, 24, false, 1 << 30,
		4096, 1024, 96, 700, true, false,
		0
	};

	// High quality: always verify planar, fit both T and H, looser planar and T/H gates, and the near-solid rule.
	static const pack_params g_hq_params =
	{
		623519, -230, 2378, 266, 1854,
		1000, 80, 1024, 255, 192, 0, true, 1 << 30,
		4096, 1024, 96, 1000, true, true,
		512
	};

	static inline int iabs(int v) { return v < 0 ? -v : v; }
	static inline int expand6(int v) { return (v << 2) | (v >> 4); }
	static inline int expand7(int v) { return (v << 1) | (v >> 6); }
	static inline int q4(int v8) { return (v8 * 15 + 127) / 255; }
	static inline int q6(int v8) { return (v8 * 63 + 127) / 255; }
	static inline int q7(int v8) { return (v8 * 127 + 127) / 255; }

	//------------------------------------------------------------------------------------------------
	// Bit packing. The 64-bit word w has bit 63 = the first bit of byte 0 (the spec's numbering), stored big endian.
	// Pixel (x,y) has selector index i = x*4+y: MSB at bit 16+i, LSB at bit i.

	static inline void store_block(uint8_t* pBlock, uint64_t w)
	{
		for (uint32_t i = 0; i < 8; i++)
			pBlock[i] = (uint8_t)(w >> (56 - 8 * i));
	}

	// sels[y*4+x] in 0..3 (palette index, MSB = bit 1)
	static inline uint64_t pack_selectors(const uint8_t* pSels)
	{
		uint32_t lsb = 0, msb = 0;
		for (uint32_t y = 0; y < 4; y++)
		{
			for (uint32_t x = 0; x < 4; x++)
			{
				const uint32_t s = pSels[y * 4 + x], i = x * 4 + y;
				lsb |= (s & 1) << i;
				msb |= (s >> 1) << i;
			}
		}
		return (uint64_t)(lsb | (msb << 16));
	}

	// T, H and planar are signalled by a differential channel overflowing (base5 + delta3 outside [0,31]). For a channel whose payload bits
	// are a b (the base's two low bits) and c d (the delta's two low bits), returns true if the 3 free base bits must be 111 and the free
	// delta bit 0 (base + delta >= 32), false for 000 and 1 (base + delta < 0).
	static inline bool overflow_high(int a, int b, int c, int d)
	{
		return (a * 2 + b) + (c * 2 + d) >= 4;
	}

	// T: c0/c1 444, dist 0..7, palette 0=c0, 1=c1+d, 2=c1, 3=c1-d. Red overflows.
	static inline uint64_t pack_t_with_sels(const int c0[3], const int c1[3], int dist, uint64_t sel_bits)
	{
		const int r0 = c0[0];
		uint64_t w = 0;
		if (overflow_high((r0 >> 3) & 1, (r0 >> 2) & 1, (r0 >> 1) & 1, r0 & 1))
			w |= 7ull << 61;
		else
			w |= 1ull << 58;
		w |= (uint64_t)((r0 >> 2) & 3) << 59;
		w |= (uint64_t)(r0 & 3) << 56;
		w |= (uint64_t)c0[1] << 52;
		w |= (uint64_t)c0[2] << 48;
		w |= (uint64_t)c1[0] << 44;
		w |= (uint64_t)c1[1] << 40;
		w |= (uint64_t)c1[2] << 36;
		w |= (uint64_t)(dist >> 1) << 34;
		w |= 1ull << 33; // diff bit
		w |= (uint64_t)(dist & 1) << 32;
		w |= sel_bits;
		return w;
	}

	static uint64_t pack_t(const int c0[3], const int c1[3], int dist, const uint8_t* pSels)
	{
		return pack_t_with_sels(c0, c1, dist, pack_selectors(pSels));
	}

	// H: palette 0=c0+d, 1=c0-d, 2=c1+d, 3=c1-d. Red doesn't overflow, green does. The distance's low bit is implied by
	// (c0 packed >= c1 packed), so the caller must order the colors (see finish_th()).
	static inline uint64_t pack_h_with_sels(const int c0[3], const int c1[3], int dist, uint64_t sel_bits)
	{
		uint64_t w = 0;
		const int r0 = c0[0], g0 = c0[1], b0 = c0[2];
		if (!((r0 >> 3) & 1))
			w |= 1ull << 63;
		w |= (uint64_t)r0 << 59;
		w |= (uint64_t)(g0 >> 1) << 56;
		if (overflow_high(g0 & 1, (b0 >> 3) & 1, (b0 >> 2) & 1, (b0 >> 1) & 1))
			w |= 7ull << 53;
		else
			w |= 1ull << 50;
		w |= (uint64_t)(g0 & 1) << 52;
		w |= (uint64_t)((b0 >> 3) & 1) << 51;
		w |= (uint64_t)(b0 & 7) << 47;
		w |= (uint64_t)c1[0] << 43;
		w |= (uint64_t)c1[1] << 39;
		w |= (uint64_t)c1[2] << 35;
		w |= (uint64_t)((dist >> 2) & 1) << 34;
		w |= 1ull << 33; // diff bit
		w |= (uint64_t)((dist >> 1) & 1) << 32;
		w |= sel_bits;
		return w;
	}

	static uint64_t pack_h(const int c0[3], const int c1[3], int dist, const uint8_t* pSels)
	{
		return pack_h_with_sels(c0, c1, dist, pack_selectors(pSels));
	}

	// Planar: o/h/v are (r6,g7,b6). Red and green don't overflow, blue does.
	static uint64_t pack_planar(const int o[3], const int h[3], const int v[3])
	{
		uint64_t w = 0;
		const int ro = o[0], go = o[1], bo = o[2];
		if (!((ro >> 5) & 1))
			w |= 1ull << 63;
		w |= (uint64_t)ro << 57;
		w |= (uint64_t)((go >> 6) & 1) << 56;
		if (!((go >> 5) & 1))
			w |= 1ull << 55;
		w |= (uint64_t)(go & 63) << 49;
		w |= (uint64_t)((bo >> 5) & 1) << 48;
		if (overflow_high((bo >> 4) & 1, (bo >> 3) & 1, (bo >> 2) & 1, (bo >> 1) & 1))
			w |= 7ull << 45;
		else
			w |= 1ull << 42;
		w |= (uint64_t)((bo >> 3) & 3) << 43;
		w |= (uint64_t)(bo & 7) << 39;
		w |= (uint64_t)(h[0] >> 1) << 34;
		w |= 1ull << 33; // diff bit
		w |= (uint64_t)(h[0] & 1) << 32;
		w |= (uint64_t)h[1] << 25;
		w |= (uint64_t)h[2] << 19;
		w |= (uint64_t)v[0] << 13;
		w |= (uint64_t)v[1] << 6;
		w |= (uint64_t)v[2];
		return w;
	}

	//------------------------------------------------------------------------------------------------
	// Exact RGB SSE of a plain ETC1 block (individual, or differential without overflow: etc1f's, or the caller's hint). For any other 8 bytes (a bad
	// hint in a release build) it's still memory safe: etc1f::get_block_colors() clamps base5 + delta3 to [0,31] and every table index is a masked
	// bit field (intensity tables 3 bits, selectors 2 bits), so the result is just the SSE of a different block than the one the bytes decode to.

	static uint32_t etc1_block_sse(const uint8_t* pBlock, const color_rgba* pPixels)
	{
		color_rgba pal[2][4]; // [subblock][g_etc1_inten_tables index]
		etc1f::get_block_colors(const_cast<uint8_t*>(pBlock), pal[0], pal[1]);

		// ETC1 selector (MSB:LSB) -> g_etc1_inten_tables index
		static const uint8_t s_etc1_to_inten_index[4] = { 2, 3, 1, 0 };

		const bool flip = (pBlock[3] & 1) != 0;
		const uint32_t msb = ((uint32_t)pBlock[4] << 8) | pBlock[5], lsb = ((uint32_t)pBlock[6] << 8) | pBlock[7];

		uint32_t sse = 0;
		for (uint32_t y = 0; y < 4; y++)
		{
			for (uint32_t x = 0; x < 4; x++)
			{
				const uint32_t i = x * 4 + y;
				const color_rgba& c = pal[flip ? (y >> 1) : (x >> 1)][s_etc1_to_inten_index[((lsb >> i) & 1) | (((msb >> i) & 1) << 1)]];
				const color_rgba& p = pPixels[y * 4 + x];
				sse += basisu::squarei(c.r - p.r) + basisu::squarei(c.g - p.g) + basisu::squarei(c.b - p.b);
			}
		}
		return sse;
	}

	//------------------------------------------------------------------------------------------------
	// Block statistics (one pass)

	struct block_stats
	{
		int m_sum[3];			// channel sums
		int m_min_s, m_max_s;	// min/max of r+g+b
		int m_px[3], m_py[3];	// plane moments: sum (2x-3)*c, sum (2y-3)*c

		int m_sse16;			// 16 * the RGB SSE about the block mean (exact)
		int m_sse_total;		// RGB SSE about the block mean (m_sse16 >> 4)
		int m_chroma_sse;		// the part of m_sse_total perpendicular to (1,1,1)
		int m_planar_resid;		// least squares plane residual (unquantized)
	};

	static void compute_stats(const color_rgba* pPixels, block_stats& st)
	{
		int sr = 0, sg = 0, sb = 0, q = 0, ss = 0, qs = 0;
		int pxr = 0, pxg = 0, pxb = 0, pyr = 0, pyg = 0, pyb = 0;
		int mins = INT_MAX, maxs = -1;
		static const int s_w[4] = { -3, -1, 1, 3 };

		for (uint32_t y = 0; y < 4; y++)
		{
			const int wy = s_w[y];
			for (uint32_t x = 0; x < 4; x++)
			{
				const color_rgba& p = pPixels[y * 4 + x];
				const int r = p.r, g = p.g, b = p.b, wx = s_w[x];
				sr += r; sg += g; sb += b;
				q += r * r + g * g + b * b;
				const int s = r + g + b;
				ss += s; qs += s * s;
				mins = basisu::minimum(mins, s);
				maxs = basisu::maximum(maxs, s);
				pxr += wx * r; pxg += wx * g; pxb += wx * b;
				pyr += wy * r; pyg += wy * g; pyb += wy * b;
			}
		}

		st.m_sum[0] = sr; st.m_sum[1] = sg; st.m_sum[2] = sb;
		st.m_min_s = mins; st.m_max_s = maxs;
		st.m_px[0] = pxr; st.m_px[1] = pxg; st.m_px[2] = pxb;
		st.m_py[0] = pyr; st.m_py[1] = pyg; st.m_py[2] = pyb;

		const int sse16 = 16 * q - (sr * sr + sg * sg + sb * sb);	// 16 * SSE_total
		st.m_sse16 = sse16;
		st.m_sse_total = sse16 >> 4;
		const int luma16 = (16 * qs - ss * ss) / 3;					// 16 * SSE along (1,1,1)
		st.m_chroma_sse = basisu::maximum(0, (sse16 - luma16) >> 4);

		// Explained by the plane: sum over channels of (Px^2 + Py^2) / 80 (the sum over the 16 pixels of (2x-3)^2 is 80)
		const int expl80 = pxr * pxr + pxg * pxg + pxb * pxb + pyr * pyr + pyg * pyg + pyb * pyb;
		st.m_planar_resid = basisu::maximum(0, st.m_sse_total - expl80 / 80);
	}

	//------------------------------------------------------------------------------------------------
	// Planar: the least squares plane per channel, evaluated at ETC2's corner points O=(0,0), H=(4,0), V=(0,4), quantized to 6/7/6.
	// With X=2x-3, Y=2y-3: c(x,y) = mean + a*X + b*Y, a = Px/80, b = Py/80, so O*80 = 5*S - 3*Px - 3*Py, H*80 = 5*S + 5*Px - 3*Py,
	// V*80 = 5*S - 3*Px + 5*Py (S = channel sum). Returns true if a corner had to be clamped.

	static bool fit_planar(const block_stats& st, int o[3], int h[3], int v[3])
	{
		bool clamped = false;
		const int den = 80 * 255;

		for (uint32_t c = 0; c < 3; c++)
		{
			const int S5 = 5 * st.m_sum[c], px = st.m_px[c], py = st.m_py[c];
			const int lev = (c == 1) ? 127 : 63;
			const int v80[3] = { S5 - 3 * px - 3 * py, S5 + 5 * px - 3 * py, S5 - 3 * px + 5 * py };
			int q[3];

			for (uint32_t k = 0; k < 3; k++)
			{
				// round(v80 * levels / (80*255)), the division truncating toward 0: a corner less than 1.5 levels below 0 becomes 0 without
				// counting as clamped (the thresholds were tuned with this rounding)
				q[k] = (v80[k] * lev + den / 2) / den;
				if (q[k] < 0) { q[k] = 0; clamped = true; }
				if (q[k] > lev) { q[k] = lev; clamped = true; }
			}

			o[c] = q[0]; h[c] = q[1]; v[c] = q[2];
		}

		return clamped;
	}

	// Exact SSE of a quantized plane against the source
	static uint32_t planar_sse(const int o[3], const int h[3], const int v[3], const color_rgba* pPixels)
	{
		int o8[3], dh[3], dv[3];
		for (uint32_t c = 0; c < 3; c++)
		{
			const int oo = (c == 1) ? expand7(o[c]) : expand6(o[c]);
			const int hh = (c == 1) ? expand7(h[c]) : expand6(h[c]);
			const int vv = (c == 1) ? expand7(v[c]) : expand6(v[c]);
			o8[c] = 4 * oo + 2; dh[c] = hh - oo; dv[c] = vv - oo;
		}

		uint32_t sse = 0;
		for (int y = 0; y < 4; y++)
		{
			int r = o8[0] + y * dv[0], g = o8[1] + y * dv[1], b = o8[2] + y * dv[2];
			for (uint32_t x = 0; x < 4; x++)
			{
				const color_rgba& p = pPixels[y * 4 + x];
				sse += basisu::squarei(clamp255(r >> 2) - p.r) + basisu::squarei(clamp255(g >> 2) - p.g) + basisu::squarei(clamp255(b >> 2) - p.b);
				r += dh[0]; g += dh[1]; b += dh[2];
			}
		}
		return sse;
	}

	//------------------------------------------------------------------------------------------------
	// Two cluster (T/H) analysis
	//
	// 1. Principal axis of the RGB covariance: integer covariance, power iteration in int64 started from the covariance column with the
	//    largest diagonal entry (never annihilated by a PSD matrix, unlike the variance diagonal on an anti-gray axis such as (1,-1,0)).
	// 2. 1-D 2-means on the integer projections (2 refinement passes, floor division midpoint) -> cluster mask.
	// 3. Base colors: H = both cluster means through etc1f::corr_round_444() (the +-d offsets absorb the error along gray); T = one
	//    cluster's mean nearest-rounded to 444 (its single color), the other as for H. Both T assignments are scored.
	// 4. Distance choice without per-distance pixel loops: with a base c and offsets +-d on all channels, a pixel's best-of-two error is
	//        min_s |p - c - s d (1,1,1)|^2 = A - 2 d |B| + 3 d^2,  A = |p-c|^2,  B = sum_ch (p-c)   (exact while c+-d stays inside [0,255])
	//    so a cluster's SSE at distance d is sum A - 2 d sum|B| + 3 n d^2, and one pass gives every table distance in O(1).

	struct th_analysis
	{
		int m_base_h[2][3];			// 444 bases for H (per cluster)
		int m_base_t0[2][3];		// 444 single color if cluster k is T's single color cluster
		int m_tight;				// T: the cluster that becomes the single color (the assignment with the lower analytic SSE)
		int m_est_h, m_est_t;		// analytic SSE at the best distance
		int m_d_h, m_d_t, m_d_t_other; // best distance indices (m_d_t_other: the other T assignment)
		bool m_sat_h, m_sat_t;		// a palette channel would clamp at the chosen distance (the formula was approximate)
	};

	static inline int round_div(int sum, int n)
	{
		int q = (int)(((uint64_t)(uint32_t)sum * g_recip16[n]) >> 16); // floor(sum/n) or floor(sum/n)+1
		if (q * n > sum)
			q--;
		if (2 * (sum - q * n) >= n)
			q++;
		return q;
	}

	static inline int64_t floor_div64(int64_t a, int64_t b)
	{
		int64_t q = a / b;
		if ((a % b != 0) && ((a < 0) != (b < 0)))
			q--;
		return q;
	}

	static inline int bit_length64(uint64_t v)
	{
		int n = 0;
		while (v)
		{
			n++;
			v >>= 1;
		}
		return n;
	}

	static inline uint64_t abs64(int64_t v) { return (uint64_t)(v < 0 ? -v : v); }

	// Scores the 8 table distances for constant + sumA - 2 d sumAbsB + 3 n d^2, returns the best index and its SSE
	static inline int best_distance(int sumA, int sumAbsB, int n, int constant, int& best_sse)
	{
		best_sse = INT_MAX;
		int best = 0;
		for (int i = 0; i < 8; i++)
		{
			const int d = g_th_dist[i];
			const int e = constant + sumA - 2 * d * sumAbsB + 3 * n * d * d;
			if (e < best_sse)
			{
				best_sse = e;
				best = i;
			}
		}
		best_sse = basisu::maximum(best_sse, 0);
		return best;
	}

	static inline bool palette_saturates(const int b8[3], int d)
	{
		return (b8[0] + d > 255) || (b8[1] + d > 255) || (b8[2] + d > 255) || (b8[0] - d < 0) || (b8[1] - d < 0) || (b8[2] - d < 0);
	}

	static bool analyze_th(const color_rgba* pPixels, const block_stats& st, th_analysis& th)
	{
		if (st.m_sse_total <= 0)
			return false;

		// Covariance x16: C = 16*sum(p p^T) - S S^T
		int crr = 0, cgg = 0, cbb = 0, crg = 0, crb = 0, cgb = 0;
		for (uint32_t i = 0; i < 16; i++)
		{
			const int r = pPixels[i].r, g = pPixels[i].g, b = pPixels[i].b;
			crr += r * r; cgg += g * g; cbb += b * b; crg += r * g; crb += r * b; cgb += g * b;
		}

		const int sr = st.m_sum[0], sg = st.m_sum[1], sb = st.m_sum[2];
		const int64_t c00 = 16 * (int64_t)crr - (int64_t)sr * sr, c11 = 16 * (int64_t)cgg - (int64_t)sg * sg, c22 = 16 * (int64_t)cbb - (int64_t)sb * sb;
		const int64_t c01 = 16 * (int64_t)crg - (int64_t)sr * sg, c02 = 16 * (int64_t)crb - (int64_t)sr * sb, c12 = 16 * (int64_t)cgb - (int64_t)sg * sb;

		// Start vector: the covariance column with the largest diagonal entry. 3 power iteration matvecs, renormalized to <= 15 bits.
		int64_t vx, vy, vz;
		if ((c00 >= c11) && (c00 >= c22)) { vx = c00; vy = c01; vz = c02; }
		else if (c11 >= c22) { vx = c01; vy = c11; vz = c12; }
		else { vx = c02; vy = c12; vz = c22; }

		for (int it = 0; it < 4; it++)
		{
			const uint64_t m = basisu::maximum(abs64(vx), abs64(vy), abs64(vz));
			if (!m)
				return false;

			// Arithmetic shifts: deterministic
			const int sh = bit_length64(m) - 15;
			if (sh > 0)
			{
				vx >>= sh; vy >>= sh; vz >>= sh;
			}

			if (it == 3)
				break;

			const int64_t nx = c00 * vx + c01 * vy + c02 * vz, ny = c01 * vx + c11 * vy + c12 * vz, nz = c02 * vx + c12 * vy + c22 * vz;
			vx = nx; vy = ny; vz = nz;
		}

		// Integer axis (<= 11 bits) and projections
		const int iax = (int)(vx >> 4), iay = (int)(vy >> 4), iaz = (int)(vz >> 4);
		int proj[16];
		for (uint32_t i = 0; i < 16; i++)
			proj[i] = pPixels[i].r * iax + pPixels[i].g * iay + pPixels[i].b * iaz;

		// 2-means, starting from the projection of the mean
		int thresh = (int)floor_div64((int64_t)sr * iax + (int64_t)sg * iay + (int64_t)sb * iaz, 16);
		uint32_t mask = 0; // bit i: pixel i is in cluster 1
		for (int it = 0; it < 2; it++)
		{
			int64_t s0 = 0, s1 = 0;
			int n0 = 0, n1 = 0;
			uint32_t mk = 0;
			for (uint32_t i = 0; i < 16; i++)
			{
				if (proj[i] > thresh)
				{
					s1 += proj[i]; n1++; mk |= 1u << i;
				}
				else
				{
					s0 += proj[i]; n0++;
				}
			}
			if ((!n0) || (!n1))
				return false;

			mask = mk;
			if (!it)
				thresh = (int)floor_div64(s0 * n1 + s1 * n0, 2 * (int64_t)n0 * n1); // midpoint of the two cluster means
		}

		// Cluster means and base colors
		int n[2] = { 0, 0 }, sum[2][3] = { { 0, 0, 0 }, { 0, 0, 0 } };
		for (uint32_t i = 0; i < 16; i++)
		{
			const uint32_t c = (mask >> i) & 1;
			n[c]++;
			sum[c][0] += pPixels[i].r; sum[c][1] += pPixels[i].g; sum[c][2] += pPixels[i].b;
		}

		int hb8[2][3], t0_8[2][3];
		for (uint32_t c = 0; c < 2; c++)
		{
			int mean8[3];
			for (uint32_t ch = 0; ch < 3; ch++)
				mean8[ch] = round_div(sum[c][ch], n[c]);

			etc1f::corr_round_444(mean8[0], mean8[1], mean8[2], th.m_base_h[c][0], th.m_base_h[c][1], th.m_base_h[c][2]);

			for (uint32_t ch = 0; ch < 3; ch++)
			{
				th.m_base_t0[c][ch] = q4(mean8[ch]);
				hb8[c][ch] = etc1f::expand4(th.m_base_h[c][ch]);
				t0_8[c][ch] = etc1f::expand4(th.m_base_t0[c][ch]);
			}
		}

		// A/B pass against the H bases, plus each cluster's SSE against its own T single color
		int sumA[2] = { 0, 0 }, sumAbsB[2] = { 0, 0 }, sumA_t0[2] = { 0, 0 };
		for (uint32_t i = 0; i < 16; i++)
		{
			const uint32_t c = (mask >> i) & 1;
			const int dr = pPixels[i].r - hb8[c][0], dg = pPixels[i].g - hb8[c][1], db = pPixels[i].b - hb8[c][2];
			sumA[c] += dr * dr + dg * dg + db * db;
			sumAbsB[c] += iabs(dr + dg + db);

			const int tr = pPixels[i].r - t0_8[c][0], tg = pPixels[i].g - t0_8[c][1], tb = pPixels[i].b - t0_8[c][2];
			sumA_t0[c] += tr * tr + tg * tg + tb * tb;
		}

		th.m_d_h = best_distance(sumA[0] + sumA[1], sumAbsB[0] + sumAbsB[1], 16, 0, th.m_est_h);

		int est_t[2], d_t[2];
		for (int k = 0; k < 2; k++)
			d_t[k] = best_distance(sumA[k ^ 1], sumAbsB[k ^ 1], n[k ^ 1], sumA_t0[k], est_t[k]);

		th.m_tight = (est_t[0] <= est_t[1]) ? 0 : 1;
		th.m_est_t = est_t[th.m_tight];
		th.m_d_t = d_t[th.m_tight];
		th.m_d_t_other = d_t[th.m_tight ^ 1];

		th.m_sat_h = palette_saturates(hb8[0], g_th_dist[th.m_d_h]) || palette_saturates(hb8[1], g_th_dist[th.m_d_h]);
		th.m_sat_t = palette_saturates(hb8[th.m_tight ^ 1], g_th_dist[th.m_d_t]);

		return true;
	}

	// Exact pass: builds the T or H palette at distance index d_idx, gives every pixel the nearest of the 4 colors (pixels may cross
	// clusters), packs the block. Returns the SSE, or UINT32_MAX for the one unencodable case (H, equal packed bases, even distance index).
	static uint32_t finish_th(const color_rgba* pPixels, const th_analysis& th, bool t_mode, int tight, int d_idx, uint64_t& out_block)
	{
		const int d = g_th_dist[d_idx];
		int pal[4][3];
		const int* pC0;
		const int* pC1;

		if (t_mode)
		{
			pC0 = th.m_base_t0[tight];
			pC1 = th.m_base_h[tight ^ 1];
			for (uint32_t ch = 0; ch < 3; ch++)
			{
				const int c0 = etc1f::expand4(pC0[ch]), c1 = etc1f::expand4(pC1[ch]);
				pal[0][ch] = c0; pal[1][ch] = clamp255(c1 + d); pal[2][ch] = c1; pal[3][ch] = clamp255(c1 - d);
			}
		}
		else
		{
			pC0 = th.m_base_h[0];
			pC1 = th.m_base_h[1];
			const int p0 = (pC0[0] << 8) | (pC0[1] << 4) | pC0[2], p1 = (pC1[0] << 8) | (pC1[1] << 4) | pC1[2];
			if ((p0 == p1) && !(d_idx & 1))
				return UINT32_MAX;

			for (uint32_t ch = 0; ch < 3; ch++)
			{
				const int c0 = etc1f::expand4(pC0[ch]), c1 = etc1f::expand4(pC1[ch]);
				pal[0][ch] = clamp255(c0 + d); pal[1][ch] = clamp255(c0 - d); pal[2][ch] = clamp255(c1 + d); pal[3][ch] = clamp255(c1 - d);
			}
		}

		uint8_t sels[16];
		uint32_t sse = 0;
		for (uint32_t i = 0; i < 16; i++)
		{
			const int r = pPixels[i].r, g = pPixels[i].g, b = pPixels[i].b;
			int best_e = basisu::squarei(pal[0][0] - r) + basisu::squarei(pal[0][1] - g) + basisu::squarei(pal[0][2] - b), best_s = 0;
			for (int s = 1; s < 4; s++)
			{
				const int e = basisu::squarei(pal[s][0] - r) + basisu::squarei(pal[s][1] - g) + basisu::squarei(pal[s][2] - b);
				if (e < best_e)
				{
					best_e = e;
					best_s = s;
				}
			}
			sse += best_e;
			sels[i] = (uint8_t)best_s;
		}

		if (t_mode)
		{
			out_block = pack_t(pC0, pC1, d_idx, sels);
		}
		else
		{
			// The distance's low bit is (c0 packed >= c1 packed): swap the bases (and selectors 0,1 <-> 2,3) when needed
			const int p0 = (pC0[0] << 8) | (pC0[1] << 4) | pC0[2], p1 = (pC1[0] << 8) | (pC1[1] << 4) | pC1[2];
			if ((p0 >= p1) != ((d_idx & 1) != 0))
			{
				for (uint32_t i = 0; i < 16; i++)
					sels[i] ^= 2;
				out_block = pack_h(pC1, pC0, d_idx, sels);
			}
			else
			{
				out_block = pack_h(pC0, pC1, d_idx, sels);
			}
		}

		return sse;
	}

	// Exact fit at the analytic distance, plus its neighbors when the palette saturates (where the formula was only approximate).
	// H with equal packed bases can't signal an even distance index: retry with the parity flipped.
	static uint32_t fit_th(const color_rgba* pPixels, const th_analysis& th, bool t_mode, int tight, int d, bool saturated, uint64_t& out_block)
	{
		out_block = 0;
		uint32_t best = finish_th(pPixels, th, t_mode, tight, d, out_block);
		if (best == UINT32_MAX)
		{
			d ^= 1;
			best = finish_th(pPixels, th, t_mode, tight, d, out_block);
		}

		if (saturated)
		{
			for (int nd = d - 1; nd <= d + 1; nd += 2)
			{
				if ((nd < 0) || (nd > 7))
					continue;

				uint64_t blk = 0;
				const uint32_t e = finish_th(pPixels, th, t_mode, tight, nd, blk);
				if (e < best)
				{
					best = e;
					out_block = blk;
				}
			}
		}

		return best;
	}

	// Predicted etc1f SSE x4096
	static inline int64_t pred_etc1_sse_q(const pack_params& p, const block_stats& st, int luma_range)
	{
		const int64_t pred = (int64_t)p.m_pred_c0 + (int64_t)p.m_pred_sse * st.m_sse_total + (int64_t)p.m_pred_chroma * st.m_chroma_sse +
			(int64_t)p.m_pred_resid * st.m_planar_resid + (int64_t)p.m_pred_range2 * ((int64_t)luma_range * luma_range);
		return basisu::maximum<int64_t>(pred, 0);
	}

	// lhs <= k * pred, lhs in SSE units, k per mille, pred x4096
	static inline bool le_k_pred(int64_t lhs, int k_pm, int64_t pred_q) { return lhs * 1000 * 4096 <= (int64_t)k_pm * pred_q; }
	static inline bool lt_k_pred(int64_t lhs, int k_pm, int64_t pred_q) { return lhs * 1000 * 4096 < (int64_t)k_pm * pred_q; }

	//------------------------------------------------------------------------------------------------

#if BASISU_DEBUG_CHECKS
	// True if the 8 bytes are a plain ETC1 block: individual mode, or differential mode without any channel's base + delta leaving [0,31]
	// (which is how ETC2 signals T, H and planar). Debug builds only: pack_etc2()'s check of the caller's hint.
	static bool is_etc1_block(const uint8_t* pBlock)
	{
		if (!(pBlock[3] & 2))
			return true;

		for (uint32_t c = 0; c < 3; c++)
		{
			const int v = (pBlock[c] >> 3) + (((int)(pBlock[c] & 7) ^ 4) - 4); // base5 + sign extended delta3
			if ((v < 0) || (v > 31))
				return false;
		}
		return true;
	}
#endif

	// The cMode* of an 8-byte ETC2 RGB block: the channel whose base + delta overflows (see is_etc1_block()) selects T (red), H (green) or planar (blue).
	static uint32_t get_block_mode(const uint8_t* pBlock)
	{
		if (!(pBlock[3] & 2))
			return cModeETC1;

		for (uint32_t c = 0; c < 3; c++)
		{
			const int v = (pBlock[c] >> 3) + (((int)(pBlock[c] & 7) ^ 4) - 4);
			if ((v < 0) || (v > 31))
				return (c == 0) ? cModeT : ((c == 1) ? cModeH : cModePlanar);
		}
		return cModeETC1;
	}

	//------------------------------------------------------------------------------------------------
	// Solid blocks: the search for one non-gray color (pack_solid_no_hint() below).

	// The 8-bit value each solid table entry decodes to, per channel value v (0-255): built by init() from etc1f's tables (12.25 KB), for the
	// near-solid candidate (exact_mean_search()).
	static uint8_t g_solid_dec5[256][etc1f::NUM_SOLID_MODS][4];	// clamp(expand5(g_solid8_5_base[v][mod][sel]) + g_etc1_inten_tables[mod][sel])
	static uint8_t g_solid_dec4[256][etc1f::NUM_SOLID_MODS][4];	// the same for g_solid8_4_base (expand4)
	static uint8_t g_solid_decT[256][etc1f::NUM_SOLID_TH];		// clamp(expand4(g_solid8_th[v][k] >> 4) + the paint's offset), see write_solid()
#if BASISD_TRANSCODER_SIMD && !BASISD_IS_BIG_ENDIAN
	static int16_t g_etc1_inten_sel_order[8][4];				// g_etc1_inten_tables[t][{2, 3, 1, 0}] for SIMD etc1_block_sse
#endif

	// T single paint k's offset: k = 0 paint 0 (c0), else c1 + d (odd k) or c1 - d (even k) at distance index (k - 1) / 2
	static inline int solid_t_offset(uint32_t k) { return !k ? 0 : ((k & 1) ? g_th_dist[(k - 1) >> 1] : -g_th_dist[(k - 1) >> 1]); }

	// Called by basisu_transcoder_init(), after etc1f::init() (whose tables it reads).
	void init()
	{
#if BASISD_TRANSCODER_SIMD && !BASISD_IS_BIG_ENDIAN
		for (uint32_t t = 0; t < 8; t++)
		{
			g_etc1_inten_sel_order[t][0] = (int16_t)g_etc1_inten_tables[t][2];
			g_etc1_inten_sel_order[t][1] = (int16_t)g_etc1_inten_tables[t][3];
			g_etc1_inten_sel_order[t][2] = (int16_t)g_etc1_inten_tables[t][1];
			g_etc1_inten_sel_order[t][3] = (int16_t)g_etc1_inten_tables[t][0];
		}
#endif

		for (uint32_t v = 0; v < 256; v++)
		{
			for (uint32_t mod = 0; mod < etc1f::NUM_SOLID_MODS; mod++)
			{
				for (uint32_t sel = 0; sel < 4; sel++)
				{
					g_solid_dec5[v][mod][sel] = (uint8_t)clamp255(etc1f::dequant5(etc1f::g_solid8_5_base[v][mod][sel]) + g_etc1_inten_tables[mod][sel]);
					g_solid_dec4[v][mod][sel] = (uint8_t)clamp255(etc1f::dequant4(etc1f::g_solid8_4_base[v][mod][sel]) + g_etc1_inten_tables[mod][sel]);
				}
			}
			for (uint32_t k = 0; k < etc1f::NUM_SOLID_TH; k++)
				g_solid_decT[v][k] = (uint8_t)clamp255(etc1f::expand4(etc1f::g_solid8_th[v][k] >> 4) + solid_t_offset(k));
		}
	}

	// A solid block choice: every one decodes to 16 identical pixels.
	struct solid_pick
	{
		uint32_t m_mode;		// cModePlanar (O=H=V), cModeETC1 (single selector) or cModeT (single paint)
		uint32_t m_mod;			// ETC1: intensity table; T: k, see etc1f::g_solid8_th
		uint32_t m_sel;			// ETC1: selector index (g_etc1_inten_tables' column)
		bool m_444;				// ETC1: individual 444 (else differential 555 with a zero delta)
		bool m_searched;		// false: planar O=H=V was exact, nothing else was tried
	};

	// For the color (r,g,b): planar with O=H=V (6/7/6 rounding); if that isn't exact, the lowest RGB SSE of that plane, the single selector ETC1
	// blocks over etc1f's solid tables (555 with a zero delta or 444, its 4 intensity tables, but unweighted, unlike etc1f's own 2:4:1 search)
	// and the single paint T blocks (etc1f::g_solid8_th). Ties keep the earlier candidate.
	static void solid_search(int r, int g, int b, solid_pick& pk)
	{
		uint32_t best_err = (uint32_t)(basisu::squarei(expand6(q6(r)) - r) + basisu::squarei(expand7(q7(g)) - g) + basisu::squarei(expand6(q6(b)) - b));
		uint32_t mode = cModePlanar, best_mod = 0, best_sel = 0;
		bool best_444 = false;
		const bool searched = (best_err != 0);

		if (searched)
		{
			for (uint32_t mod = 0; mod < etc1f::NUM_SOLID_MODS; mod++)
			{
				for (uint32_t sel = 0; sel < 4; sel++)
				{
					const uint32_t err5 = etc1f::g_solid8_5_err[r][mod][sel] + etc1f::g_solid8_5_err[g][mod][sel] + etc1f::g_solid8_5_err[b][mod][sel];
					if (err5 < best_err)
					{
						best_err = err5;
						mode = cModeETC1;
						best_mod = mod;
						best_sel = sel;
						best_444 = false;
					}

					const uint32_t err4 = etc1f::g_solid8_4_err[r][mod][sel] + etc1f::g_solid8_4_err[g][mod][sel] + etc1f::g_solid8_4_err[b][mod][sel];
					if (err4 < best_err)
					{
						best_err = err4;
						mode = cModeETC1;
						best_mod = mod;
						best_sel = sel;
						best_444 = true;
					}
				}
			}

			for (uint32_t k = 0; k < etc1f::NUM_SOLID_TH; k++)
			{
				const uint32_t err = (etc1f::g_solid8_th[r][k] & 15) + (etc1f::g_solid8_th[g][k] & 15) + (etc1f::g_solid8_th[b][k] & 15);
				if (err < best_err)
				{
					best_err = err;
					mode = cModeT;
					best_mod = k;
				}
			}
		}

		pk.m_mode = mode;
		pk.m_mod = best_mod;
		pk.m_sel = best_sel;
		pk.m_444 = best_444;
		pk.m_searched = searched;
	}

	// Writes the block of a pick. ETC1/T: the base per channel is the solid table's for that channel's value (r, g or b); planar: the 6/7/6 rounding of r, g, b.
	static void write_solid(uint8_t* pBlock, int r, int g, int b, const solid_pick& pk)
	{
		if (pk.m_mode == cModePlanar)
		{
			const int o[3] = { q6(r), q7(g), q6(b) };
			store_block(pBlock, pack_planar(o, o, o));
		}
		else if (pk.m_mode == cModeETC1)
		{
			if (pk.m_444)
				etc1f::write_solid_etc1_block(pBlock, etc1f::g_solid8_4_base[r][pk.m_mod][pk.m_sel], etc1f::g_solid8_4_base[g][pk.m_mod][pk.m_sel],
					etc1f::g_solid8_4_base[b][pk.m_mod][pk.m_sel], true, pk.m_mod, pk.m_sel);
			else
				etc1f::write_solid_etc1_block(pBlock, etc1f::g_solid8_5_base[r][pk.m_mod][pk.m_sel], etc1f::g_solid8_5_base[g][pk.m_mod][pk.m_sel],
					etc1f::g_solid8_5_base[b][pk.m_mod][pk.m_sel], false, pk.m_mod, pk.m_sel);
		}
		else
		{
			// k = 0: c0 with paint 0; else c1 with paint 1 (c1 + d) or 3 (c1 - d) at distance index (k - 1) / 2. The unused base is 0.
			const uint32_t k = pk.m_mod;
			const int c[3] = { etc1f::g_solid8_th[r][k] >> 4, etc1f::g_solid8_th[g][k] >> 4, etc1f::g_solid8_th[b][k] >> 4 };
			const int zero[3] = { 0, 0, 0 };
			uint8_t sels[16];
			memset(sels, !k ? 0 : ((k & 1) ? 1 : 3), sizeof(sels));
			store_block(pBlock, !k ? pack_t(c, zero, 0, sels) : pack_t(zero, c, (int)((k - 1) >> 1), sels));
		}
	}

	// Solid block without a hint. Every candidate decodes to 16 identical pixels (a solid block is never encoded as a sloped plane):
	//   1. gray (r == g == b): etc1f's gray table (exact for every gray);
	//   2. the state's ETC2 slot (etc2f's own, never etc1f's) holds this color: its block;
	//   3. else solid_search(): planar O=H=V when that's exact, else the lowest RGB SSE of that plane and the single selector ETC1 and single
	//      paint T blocks.
	// The block is stored in the ETC2 slot only when the plane wasn't exact (the search ran, whichever candidate won): an exact plane is cheaper
	// to recompute than a memo, and storing it would evict a searched color (e.g. alternating colors, one of them exact planar, would never hit).
	static uint32_t pack_solid_no_hint(uint8_t* pBlock, int r, int g, int b, pack_etc1_etc2_state& state)
	{
		if ((r == g) && (g == b))
		{
			memcpy(pBlock, &etc1f::g_solid_grayscale_etc1_blocks[r][0], 8);
			return cModeETC1;
		}

		const uint32_t key = (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16);
		if (state.m_prev_solid_etc1_etc2_rgb == key)
		{
			memcpy(pBlock, &state.m_prev_solid_etc1_etc2_block, 8);
			return get_block_mode(pBlock);
		}

		solid_pick pk;
		solid_search(r, g, b, pk);
		write_solid(pBlock, r, g, b, pk);

		if (pk.m_searched)
		{
			state.m_prev_solid_etc1_etc2_rgb = key;
			memcpy(&state.m_prev_solid_etc1_etc2_block, pBlock, 8);
		}
		return pk.m_mode;
	}

#if BASISU_DEBUG_CHECKS
	// The color a pick's block decodes to (r | g << 8 | b << 16), for the r, g, b write_solid() gets (Debug builds' check of exact_mean_search())
	static uint32_t solid_pick_color(int r, int g, int b, const solid_pick& pk)
	{
		const int v[3] = { r, g, b };
		uint32_t dec = 0;
		for (uint32_t c = 0; c < 3; c++)
		{
			int x;
			if (pk.m_mode == cModePlanar)
				x = (c == 1) ? expand7(q7(v[c])) : expand6(q6(v[c]));
			else if (pk.m_mode == cModeETC1)
				x = clamp255((pk.m_444 ? etc1f::dequant4(etc1f::g_solid8_4_base[v[c]][pk.m_mod][pk.m_sel]) : etc1f::dequant5(etc1f::g_solid8_5_base[v[c]][pk.m_mod][pk.m_sel])) +
					g_etc1_inten_tables[pk.m_mod][pk.m_sel]);
			else
			{
				// T: see write_solid()
				x = clamp255(etc1f::expand4(etc1f::g_solid8_th[v[c]][pk.m_mod] >> 4) + solid_t_offset(pk.m_mod));
			}
			dec |= (uint32_t)x << (8 * c);
		}
		return dec;
	}
#endif

	// The near-solid candidate: over solid_search()'s families (planar O=H=V, single selector ETC1 555/444 with tables 0-3, single
	// paint T), the solid color with the lowest sum_ch (16 c - S)^2, i.e. nearest the exact mean S/16 rather than round(mean). For a target in
	// [lo, lo + 1] (lo = S >> 4) a family's best value is its table's value for lo or for lo + 1 (the tables hold the nearest value to each
	// integer). Same candidate order and ties as solid_search(); the search is skipped when the plane already reaches lb (the round(mean) score).
	// Returns the score; v[] gets, per channel, the value (lo or lo + 1) whose table entry write_solid()/solid_pick_color() must use.
	static uint32_t exact_mean_search(const int S[3], uint32_t lb, int v[3], solid_pick& pk)
	{
		int lo[3], hi[3];
		for (uint32_t c = 0; c < 3; c++)
		{
			lo[c] = S[c] >> 4;
			hi[c] = basisu::minimum(255, lo[c] + 1);
		}

		// Planar: per channel the nearer of lo's and hi's 6/7/6 levels
		uint32_t best = 0;
		for (uint32_t c = 0; c < 3; c++)
		{
			const int da = (c == 1) ? expand7(q7(lo[c])) : expand6(q6(lo[c])), db = (c == 1) ? expand7(q7(hi[c])) : expand6(q6(hi[c]));
			const uint32_t ea = (uint32_t)basisu::squarei(16 * da - S[c]), eb = (uint32_t)basisu::squarei(16 * db - S[c]);
			v[c] = (eb < ea) ? hi[c] : lo[c];
			best += basisu::minimum(ea, eb);
		}

		pk.m_mode = cModePlanar;
		pk.m_mod = 0;
		pk.m_sel = 0;
		pk.m_444 = false;
		pk.m_searched = (best > lb);
		if (!pk.m_searched)
			return best;

		auto ch_err = [&](uint32_t c, int dlo, int dhi) // the nearer of a family's values for lo and hi
		{
			return basisu::minimum((uint32_t)basisu::squarei(16 * dlo - S[c]), (uint32_t)basisu::squarei(16 * dhi - S[c]));
		};

		for (uint32_t mod = 0; mod < etc1f::NUM_SOLID_MODS; mod++)
		{
			for (uint32_t sel = 0; sel < 4; sel++)
			{
				const uint32_t err5 = ch_err(0, g_solid_dec5[lo[0]][mod][sel], g_solid_dec5[hi[0]][mod][sel]) + ch_err(1, g_solid_dec5[lo[1]][mod][sel], g_solid_dec5[hi[1]][mod][sel]) +
					ch_err(2, g_solid_dec5[lo[2]][mod][sel], g_solid_dec5[hi[2]][mod][sel]);
				if (err5 < best)
				{
					best = err5;
					pk.m_mode = cModeETC1;
					pk.m_mod = mod;
					pk.m_sel = sel;
					pk.m_444 = false;
				}

				const uint32_t err4 = ch_err(0, g_solid_dec4[lo[0]][mod][sel], g_solid_dec4[hi[0]][mod][sel]) + ch_err(1, g_solid_dec4[lo[1]][mod][sel], g_solid_dec4[hi[1]][mod][sel]) +
					ch_err(2, g_solid_dec4[lo[2]][mod][sel], g_solid_dec4[hi[2]][mod][sel]);
				if (err4 < best)
				{
					best = err4;
					pk.m_mode = cModeETC1;
					pk.m_mod = mod;
					pk.m_sel = sel;
					pk.m_444 = true;
				}
			}
		}

		for (uint32_t k = 0; k < etc1f::NUM_SOLID_TH; k++)
		{
			const uint32_t err = ch_err(0, g_solid_decT[lo[0]][k], g_solid_decT[hi[0]][k]) + ch_err(1, g_solid_decT[lo[1]][k], g_solid_decT[hi[1]][k]) +
				ch_err(2, g_solid_decT[lo[2]][k], g_solid_decT[hi[2]][k]);
			if (err < best)
			{
				best = err;
				pk.m_mode = cModeT;
				pk.m_mod = k;
			}
		}

		if (pk.m_mode != cModePlanar)
		{
			for (uint32_t c = 0; c < 3; c++)
			{
				int da, db;
				if (pk.m_mode == cModeT)
				{
					da = g_solid_decT[lo[c]][pk.m_mod];
					db = g_solid_decT[hi[c]][pk.m_mod];
				}
				else if (pk.m_444)
				{
					da = g_solid_dec4[lo[c]][pk.m_mod][pk.m_sel];
					db = g_solid_dec4[hi[c]][pk.m_mod][pk.m_sel];
				}
				else
				{
					da = g_solid_dec5[lo[c]][pk.m_mod][pk.m_sel];
					db = g_solid_dec5[hi[c]][pk.m_mod][pk.m_sel];
				}
				v[c] = (basisu::squarei(16 * db - S[c]) < basisu::squarei(16 * da - S[c])) ? hi[c] : lo[c];
			}
		}
		return best;
	}

	// Near-solid block (not solid; pBlock holds the ETC1 result, whose exact SSE is out_sse): one solid block for the block mean, kept only if
	// its exact SSE is strictly lower. A solid color c scores 16 * SSE = m_sse16 + sum_ch (16 c - S)^2 (S = the channel sum), so
	//   1. lower bound: no color beats round(mean) = (S + 8) >> 4 per channel; if even that isn't below 16 * out_sse, nothing is tried;
	//   2. a gray round(mean): etc1f's exact gray table block reaches the bound;
	//   3. else exact_mean_search(): the solid color nearest the exact (fractional) mean (the state isn't touched).
	// Returns the mode now in pBlock. pPixels is only read by Debug builds' checks of the written block.
	static uint32_t try_near_solid(uint8_t* pBlock, const color_rgba* pPixels, const block_stats& st, int out_sse)
	{
		int v[3];
		int lb16 = st.m_sse16;
		for (uint32_t c = 0; c < 3; c++)
		{
			v[c] = (st.m_sum[c] + 8) >> 4;
			lb16 += basisu::squarei(16 * v[c] - st.m_sum[c]);
		}

		const int out16 = 16 * out_sse;
		if (lb16 >= out16)
			return cModeETC1;

		if ((v[0] == v[1]) && (v[1] == v[2]))
		{
			memcpy(pBlock, &etc1f::g_solid_grayscale_etc1_blocks[v[0]][0], 8);
			return cModeETC1;
		}

		solid_pick pk;
		const uint32_t score = exact_mean_search(st.m_sum, (uint32_t)(lb16 - st.m_sse16), v, pk);
		const int e16 = st.m_sse16 + (int)score;
#if BASISU_DEBUG_CHECKS
		{
			// The decoded value tables against solid_pick_color()'s direct decode
			const uint32_t dec = solid_pick_color(v[0], v[1], v[2], pk);
			uint32_t chk = 0;
			for (uint32_t c = 0; c < 3; c++)
				chk += (uint32_t)basisu::squarei(16 * (int)((dec >> (8 * c)) & 255) - st.m_sum[c]);
			BASIST_ASSERT(chk == score);
			(void)chk;
		}
#endif
		if (e16 >= out16)
			return cModeETC1;

		write_solid(pBlock, v[0], v[1], v[2], pk);
#if BASISU_DEBUG_CHECKS
		// The written block's exact SSE is the scored one (ETC1 and planar blocks: decoded from the bytes, resp. from the 6/7/6 levels)
		if (pk.m_mode == cModeETC1)
		{
			BASIST_ASSERT(16 * (int)etc1_block_sse(pBlock, pPixels) == e16);
		}
		else if (pk.m_mode == cModePlanar)
		{
			const int o[3] = { q6(v[0]), q7(v[1]), q6(v[2]) };
			BASIST_ASSERT(16 * (int)planar_sse(o, o, o, pPixels) == e16);
			(void)o;
		}
#endif
		(void)pPixels;
		return pk.m_mode;
	}

	// pHint: nullptr (etc1f is the ETC1 candidate), or a plain ETC1 block (copied, may alias pBlock) that replaces etc1f, see pack_etc2(). It isn't
	// checked here.
	static uint32_t pack_etc2_internal(uint8_t* pBlock, const color_rgba* pPixels, pack_etc1_etc2_state& etc1_state, bool high_quality, const uint8_t* pHint)
	{
		const pack_params& p = high_quality ? g_hq_params : g_default_params;

		// With a hint its exact SSE is the ETC1 baseline: every planar/T/H candidate must beat it, so the output is never worse than the hint.
		uint8_t hint_blk[8];
		const bool have_hint = (pHint != nullptr);
		int hint_sse = -1;
		if (have_hint)
		{
			memcpy(hint_blk, pHint, 8);
			hint_sse = (int)etc1_block_sse(hint_blk, pPixels);
		}

		// Solid block: without a hint, see pack_solid_no_hint(). With one: planar O=H=V when its 6/7/6 rounding is close enough and strictly better
		// than the hint, else the hint.
		{
			const int r0 = pPixels[0].r, g0 = pPixels[0].g, b0 = pPixels[0].b;
			uint32_t i;
			for (i = 1; i < 16; i++)
				if ((pPixels[i].r != r0) || (pPixels[i].g != g0) || (pPixels[i].b != b0))
					break;

			if (i == 16)
			{
				if (!have_hint)
					return pack_solid_no_hint(pBlock, r0, g0, b0, etc1_state);

				if (p.m_solid_planar_max_sse >= 0)
				{
					const int qr = q6(r0), qg = q7(g0), qb = q6(b0);
					const int perr = basisu::squarei(expand6(qr) - r0) + basisu::squarei(expand7(qg) - g0) + basisu::squarei(expand6(qb) - b0);
					if ((perr <= p.m_solid_planar_max_sse) && (perr * 16 < hint_sse))
					{
						const int o[3] = { qr, qg, qb };
						store_block(pBlock, pack_planar(o, o, o));
						return cModePlanar;
					}
				}

				// The hint is kept. It isn't guaranteed to decode to one color even though the 16 input pixels are identical: e.g. the ETC1 hint
				// transcode_uastc_to_etc1() builds from a UASTC LDR 4x4 block that decodes to one color but isn't UASTC's solid mode (whose hint is
				// solid) can be non-solid in a few cases (measured: about one block in each of 8 of the study/bik files' UASTC versions, in
				// ETC1_RGB; etc2f replaces it with planar in 6 of them). That's acceptable: a kept hint
				// always has SSE <= 16 * perr <= 144 (m_solid_planar_max_sse is 1 << 30 in both presets, and perr <= 4 + 1 + 4 from the 6/7/6
				// rounding), i.e. RGB MSE <= 3, >= 43.3 dB against the solid input, so the output is never worse than constant planar, just not
				// perfectly flat. The no-hint path (pack_solid_no_hint()) always outputs solid.
				memcpy(pBlock, hint_blk, 8);
				return cModeETC1;
			}
		}

		block_stats st;
		compute_stats(pPixels, st);
		const int luma_range = (st.m_max_s - st.m_min_s) / 3;

		// The ETC1 candidate: the hint, or etc1f, run at most once and only when needed; its exact SSE is computed at most once, when a
		// verification needs it.
		bool have_etc1 = false;
		int etc1_sse = hint_sse;
		auto run_etc1 = [&]()
		{
			if (!have_etc1)
			{
				if (have_hint)
					memcpy(pBlock, hint_blk, 8);
				else
					etc1f::pack_etc1(pBlock, pPixels, etc1_state);
				have_etc1 = true;
			}
		};
		auto get_etc1_sse = [&]()
		{
			run_etc1();
			if (etc1_sse < 0)
				etc1_sse = (int)etc1_block_sse(pBlock, pPixels);
			return etc1_sse;
		};

		// Classify. Without a hint the ETC1 error is predicted from the statistics; with one it's known exactly (x4096, the predictor's units),
		// and every planar/T/H candidate is verified against it.
		const int64_t pred_q = have_hint ? ((int64_t)hint_sse << 12) : pred_etc1_sse_q(p, st, luma_range);
		bool want_planar = false, want_th = false, planar_verify = false, flat = false;

		if (st.m_sse_total <= p.m_flat_max_sse_total)
		{
			want_planar = true;
			planar_verify = have_hint;
			flat = true;
		}
		else if ((luma_range <= p.m_planar_max_luma_range) && (st.m_planar_resid <= p.m_planar_max_resid))
		{
			const int64_t lhs = st.m_planar_resid + p.m_planar_quant;
			// With a hint planar is always verified, so its gate only needs to drop planes that can't win (the residual + quantization estimate is
			// roughly a lower bound on the plane's SSE).
			want_planar = le_k_pred(lhs, have_hint ? basisu::maximum(p.m_planar_k, 1000) : p.m_planar_k, pred_q);
			planar_verify = want_planar && (p.m_planar_verify || have_hint);
		}

		// With a hint, T/H is also tried on a block whose plane lost the verification. (A hint forces every verification below on, whatever the
		// preset says.)
		if ((!want_planar) || (have_hint))
			want_th = (st.m_sse_total >= p.m_th_min_sse_total) && ((st.m_chroma_sse >= p.m_th_min_chroma) || (luma_range >= p.m_th_min_luma_range));

		// Planar
		if (want_planar)
		{
			int o[3], h[3], v[3];
			const bool clamped = fit_planar(st, o, h, v);

			// A steep gradient whose plane leaves [0,255] at the H/V corners (x=4 / y=4) bends where it's clamped, and the residual no longer
			// predicts the error: without verification, refuse planar. A super-flat plane is verified when its exact SSE is well above the
			// block's own SSE about the mean (m_flat_verify_k): 6/7/6 can miss a one-level ramp (v v v+1 v+1) that etc1f's 8-bit colors fit.
			// A clamped super-flat plane is still refused, so those blocks keep the ETC1 block (and the near-solid rule, which a verified plane
			// isn't compared against).
			bool take = true;
			if (planar_verify)
				take = (int)planar_sse(o, h, v, pPixels) < get_etc1_sse();
			else if (clamped)
				take = false;
			else if (flat)
			{
				const int e = (int)planar_sse(o, h, v, pPixels);
				if (e * 16 > p.m_flat_verify_k * st.m_sse_total)
					take = e < get_etc1_sse();
			}

			if (take)
			{
				store_block(pBlock, pack_planar(o, h, v));
				return cModePlanar;
			}
		}

		// T/H
		uint32_t mode = cModeETC1;
		th_analysis th;
		if ((want_th) && (analyze_th(pPixels, st, th)) && (lt_k_pred(basisu::minimum(th.m_est_t, th.m_est_h), p.m_th_k, pred_q)))
		{
			uint32_t best = UINT32_MAX;
			uint64_t best_blk = 0;

			if ((p.m_th_fit_both) || (th.m_est_t <= th.m_est_h))
			{
				uint64_t blk = 0;
				uint32_t e = fit_th(pPixels, th, true, th.m_tight, th.m_d_t, th.m_sat_t, blk);
				if (p.m_th_fit_both)
				{
					// The other T assignment too (its distance wasn't checked for saturation: always try the neighbors)
					uint64_t blk2 = 0;
					const uint32_t e2 = fit_th(pPixels, th, true, th.m_tight ^ 1, th.m_d_t_other, true, blk2);
					if (e2 < e)
					{
						e = e2;
						blk = blk2;
					}
				}
				if (e < best)
				{
					best = e;
					best_blk = blk;
					mode = cModeT;
				}
			}

			if ((p.m_th_fit_both) || (th.m_est_h < th.m_est_t))
			{
				uint64_t blk = 0;
				const uint32_t e = fit_th(pPixels, th, false, th.m_tight, th.m_d_h, th.m_sat_h, blk);
				if (e < best)
				{
					best = e;
					best_blk = blk;
					mode = cModeH;
				}
			}

			if ((mode != cModeETC1) && ((p.m_th_verify) || (have_hint)) && (best >= (uint32_t)get_etc1_sse()))
				mode = cModeETC1;

			if (mode != cModeETC1)
				store_block(pBlock, best_blk);
		}

		if (mode == cModeETC1)
		{
			run_etc1();

			if ((p.m_near_solid_max_sse > 0) && (st.m_sse_total <= p.m_near_solid_max_sse))
				mode = try_near_solid(pBlock, pPixels, st, get_etc1_sse());
		}

		return mode;
	}

#if BASISD_TRANSCODER_SIMD && !BASISD_IS_BIG_ENDIAN
#if BASISD_TRANSCODER_SSE
#include "basisu_etc2f_sse41.inl"
#elif BASISD_TRANSCODER_NEON
#include "basisu_etc2f_neon.inl"
#endif
#endif // BASISD_TRANSCODER_SIMD && !BASISD_IS_BIG_ENDIAN

	// The 4-argument pack_etc2() (no hint) is an inline wrapper in basisu_transcoder_internal.h.
	uint32_t pack_etc2(uint8_t* pBlock, const color_rgba* pPixels, pack_etc1_etc2_state& etc1_state, bool high_quality, const uint8_t* pETC1_hint)
	{
		// pETC1_hint MUST be a plain ETC1 block. It's only checked when BASISU_DEBUG_CHECKS is 1: a
		// non-ETC1 hint asserts (which aborts with the default BASIST_ASSERT); if the assert returns, the hint is ignored (the result is then the
		// same as without a hint). Release builds trust it as-is, for speed: a
		// non-ETC1 hint can give a wrong block there (memory safe, see etc1_block_sse()), never undefined behavior.
		// pETC1_hint may alias pBlock (e.g. a caller can write its ETC1 block to the output, then pass the output as the hint): the hint is only
		// read here and copied by pack_etc2_internal() before pBlock is written.
#if BASISU_DEBUG_CHECKS
		if ((pETC1_hint) && (!is_etc1_block(pETC1_hint)))
		{
			BASIST_ASSERT(false); // the caller's hint isn't a plain ETC1 block
			pETC1_hint = nullptr;
		}
#endif
#if BASISD_TRANSCODER_SIMD && !BASISD_IS_BIG_ENDIAN
		if (g_transcoder_use_simd)
		{
#if BASISD_TRANSCODER_SSE
			return pack_etc2_internal_sse41(pBlock, pPixels, etc1_state, high_quality, pETC1_hint);
#elif BASISD_TRANSCODER_NEON
			return pack_etc2_internal_neon(pBlock, pPixels, etc1_state, high_quality, pETC1_hint);
#endif
		}
#endif
		return pack_etc2_internal(pBlock, pPixels, etc1_state, high_quality, pETC1_hint);
	}

} // namespace etc2f
