// File: basisu_astc_hdr_4x4_rt_enc.inl
// Real-time ASTC HDR 4x4 block encoder, see basisu_astc_hdr_4x4_rt_enc.h.
// Included by basisu_transcoder.cpp inside namespace basist, after namespace astc_6x6_hdr, and only if BASISD_SUPPORT_UASTC_HDR and
// BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC are both 1. Reuses (doesn't modify) the transcoder's ASTC HDR code: decode_mode11_to_qlog12_ise20(),
// astc_6x6_hdr::fu32 and astc_helpers.
//
// Per block:
//   1. Sanitize the 16 RGB half texels, solid blocks -> HDR void extent.
//   2. Convert to qlog16, the space ASTC HDR interpolates in (endpoints are qlog12 << 4, linearly interpolated by the [0,64] weight, then
//      astc_helpers::qlog16_to_half()). PCA, endpoint packing and least squares are done there, where the decoder is exactly linear.
//   3. Initial endpoints: the extreme texels along the PCA axis, inset by 1/64 (as the offline encoder).
//   4. CEM 11 endpoint packing + submode selection (ported from the offline encoder's pack_astc_mode11_submode(), pack_astc_mode11_direct()
//      and its submode loop), then decode the endpoints: weights are always selected against what the GPU will actually interpolate.
//   5. Weight selection, scored in approximate MSLE (the offline encoder's metric): exact decoded 12-entry palette, BC6H-style chord projection
//      + midpoint search (as fast_encode_bc6h()'s assign_weights_4()), then +/-1 levels with the true metric.
//   6. Least squares passes (ported from the offline encoder), each kept only if the block error decreases.
//
// Future / unimplemented optimization ideas (for reference):
//   1. Integer LS + int64 covariance / drop PCA sqrtf (0 B LUTs, ~5-10% est. single-threaded, slightly non-bit-exact):
//      - Accumulate the 2x2 LS normal equations in integer (iz00, iz11 <= 65536, iz10 <= 16384, idet <= 2^30 < INT32_MAX)
//        and convert to float once (inv_det = 64.0f / (float)idet).
//      - Compute PCA covariance with rounded imean = (sum_p + 8) >> 4 and (int64_t)r * r (must cast before squaring:
//        |r| <= 59,519 overflows int32), keeping the asymmetric (0.9, 1.0, 0.7) seed, and normalize once at the end by
//        1.0f / max(|xr|, |xg|, |xb|) instead of sqrtf(). Requires cross-compiler/WASM determinism checks.
//   2. Low-variance / smooth-block fast path (~15-35% est. on smooth HDR textures, 0 B LUTs):
//      - Gate on max_c(h_max[c] - h_min[c]) <= thresh (immune to 1-pixel HDR specular outliers, unlike variance).
//      - Skip full PCA + LS + metric dot products: use 2 integer covariances against the dominant channel to preserve
//        anti-correlated gradient polarity, still route endpoints through encode_cem11_endpoints(..., false) (never
//        hardcode submode 7, which clamps saturated skies), and project weights directly in qlog16 via the already-linked
//        g_dequant_tables.get_weight_tab(BISE_12_LEVELS).m_val_to_ise[65]. Requires threshold tuning + outlier fuzzing.
//   3. Explicit SIMD vectorization (AVX2 / NEON / WASM SIMD128, ~1.5-2.5x est. per core):
//      - Currently 100% portable scalar C++; hand-vectorizing the 16-texel loops (assign_weights, texel_err,
//        half_to_metric, LS accumulation) is the largest remaining single-core lever, at the cost of ISA-specific paths.
//   4. Ultra-fast (ls=0, ref=0) preset:
//      - Measured at ~580 ns/blk x64 / ~611 ns/blk WASM SIMD (~1.5x faster than Normal ls=1/ref=0), trading ~1.5-1.9 dB
//        Log2 PSNR; not exposed as a preset since Normal (ls=1, ref=0) already hits the speed/quality sweet spot.

namespace astc_hdr_4x4_rt
{
	const uint32_t NUM_BLOCK_PIXELS = 16;
	const uint32_t NUM_WEIGHT_LEVELS = 12;
	const uint32_t CEM11_NUM_VALS = 6;

	// Endpoints in qlog16 are limited to the largest qlog12 value that doesn't decode to Inf (3967 -> 65216.0).
	const int MAX_ENDPOINT_Q16 = (int)(MAX_QLOG12 << 4);

	// The offline encoder skips CEM 11 submodes that would clamp by more than this.
	const int MAX_CLAMP_MAG_ACCEPT_THRESH = 32;

	const half_float RT_MAX_FINITE_HALF = 0x7BFF, RT_HALF_ONE = 0x3C00;

	// 12-level (BISE range 7) weights, by rank (linear order): dequantized [0,64] weight and ISE symbol. Same as
	// astc_helpers::g_dequant_tables.get_weight_tab(BISE_12_LEVELS) (the test harness checks this).
	static const uint8_t s_rank_to_w64[NUM_WEIGHT_LEVELS] = { 0, 5, 11, 17, 23, 28, 36, 41, 47, 53, 59, 64 };
	static const uint8_t s_rank_to_ise[NUM_WEIGHT_LEVELS] = { 0, 4, 8, 2, 6, 10, 11, 7, 3, 9, 5, 1 };

	//-----------------------------------------------------------------------------------------------------
	// Half/qlog helpers
	//-----------------------------------------------------------------------------------------------------

	static inline half_float sanitize_half(half_float h)
	{
		if (h & 0x8000)
			return 0;						// negative (incl. -0 and negative NaN's)
		if (h >= 0x7C00)
			return (h == 0x7C00) ? RT_MAX_FINITE_HALF : 0;	// +Inf -> max finite, NaN -> 0
		return h;
	}

	// Inverse of qlog16_to_half()'s mantissa mapping (same as the offline encoder's half_float_mantissa_to_qlog11()).
	// Branchless, division-free exact rewrite (identical to the /3, /4, /5 piecewise formula for all hm in [0..1023], 0 B LUT).
	// Keep branchless: nested if-branches here inlined into encode_block_core()'s 48-iteration qlog16 loop trigger
	// an LLVM 18/19 x86 RegisterCoalescer ICE under -ffp-contract=off (eliminated by commit 37be3a6d).
	static inline uint32_t half_mantissa_to_qlog11(uint32_t hm)
	{
		BASIST_ASSERT(hm < 1024);
		const uint32_t mul = (hm < 192u) ? (21846u * 8u) : ((hm < 704u) ? (2u << 16) : (13108u * 8u));
		const uint32_t add = (hm < 192u) ? (2u * 21846u) : ((hm < 704u) ? (128u << 16) : (2052u * 13108u));
		return (hm * mul + add) >> 16;
	}

	// Branchless exact equivalent of astc_helpers::qlog16_to_half() for all k in [0..65535] (0 B LUT).
	static inline half_float qlog16_to_half_fast(int k)
	{
		BASIST_ASSERT((k >= 0) && (k <= 0xFFFF));
		const uint32_t E = (uint32_t)k >> 11;
		const uint32_t M = (uint32_t)k & 0x7FFu;
		const uint32_t adj_lo = (M < 512u) ? (512u - M) : 0u;
		const uint32_t adj_hi = (M >= 1536u) ? (M - 1536u) : 0u;
		const uint32_t Mt = (4u * M + adj_lo + adj_hi) - 512u;
		const half_float h = (half_float)((E << 10) | (Mt >> 3));
		BASIST_ASSERT(h == astc_helpers::qlog16_to_half(k));
		return h;
	}

	// Positive finite half -> qlog16, lossless (qlog16_to_half(half_to_qlog16(h)) == h). Same as the offline encoder's half_to_qlog16().
	static inline int half_to_qlog16(half_float h)
	{
		BASIST_ASSERT(!(h & 0x8000) && (h < 0x7C00));
		const int q = (int)(((uint32_t)(h >> 10) << 11) | half_mantissa_to_qlog11(h & 0x3FF));
		BASIST_ASSERT(astc_helpers::qlog16_to_half(q) == h);
		return q;
	}

	// Exact linear value of a positive finite half, as an integer scaled by 2^24.
	static inline uint64_t half_to_fixed24(half_float h)
	{
		const uint32_t e = h >> 10, m = h & 1023;
		if (!e)
			return m;
		return (uint64_t)(m | 1024) << (e - 1);
	}

	// Positive finite half -> nearest (in linear value, ties to the lower index) qlogN index, N in [7,8], clamped to the max usable value.
	// Table-free equivalent of the offline encoder's g_half_to_qlog7/g_half_to_qlog8 tables (2 x 32K entries), used by its direct mode
	// packing: the harness checks it against that table construction for every finite half.
	// qlog16_to_half() is monotonic and piecewise linear in the mantissa: find the largest qlog mantissa that still decodes to <= h, then pick
	// the nearer of that index and the next one up.
	static uint32_t half_to_qlog_nearest(half_float h, uint32_t bits)
	{
		BASIST_ASSERT((bits >= 7) && (bits <= 8));
		BASIST_ASSERT(!(h & 0x8000) && (h < 0x7C00));

		const uint32_t shift = 16 - bits;
		const uint32_t max_usable = (63488u >> shift) - 1; // qlog16 63488 is the first Inf

		const uint32_t E = h >> 10, t = (h & 1023) * 8 + 7; // t: the largest scaled mantissa that still decodes to <= h's mantissa

		// Largest 11-bit qlog mantissa M with Mt(M) <= t (Mt = 3M, 4M-512 or 5M-2048, see qlog16_to_half()).
		uint32_t M;
		if (t < 1536)
			M = t / 3;
		else if (t < 5632)
			M = (t + 512) >> 2;
		else
			M = (t + 2048) / 5;
		if (M > 2047)
			M = 2047;

		const uint32_t lo = ((E << 11) | M) >> shift;
		if (lo >= max_usable)
			return max_usable;

		const half_float dl = astc_helpers::qlog16_to_half((int)(lo << shift));
		if (dl == h)
			return lo;

		const half_float dh = astc_helpers::qlog16_to_half((int)((lo + 1) << shift));
		const uint64_t f = half_to_fixed24(h);
		return ((half_to_fixed24(dh) - f) < (f - half_to_fixed24(dl))) ? (lo + 1) : lo;
	}

	// qlog16 -> qlogN (same as the offline encoder's quant_qlog16(): rounds to nearest, exact ties down).
	static inline int quant_qlog16(int q16, uint32_t bits)
	{
		BASIST_ASSERT((bits >= 7) && (bits <= 12));
		BASIST_ASSERT((q16 >= 0) && (q16 <= 65535));

		const uint32_t shift = 16 - bits;
		const int e = (int)(((uint32_t)q16 + (1U << (shift - 1U)) - 1U) >> shift);
		return basisu::minimum<int>(e, (1 << bits) - 1);
	}

	static inline int get_max_qlog(uint32_t bits)
	{
		switch (bits)
		{
		case 7: return (int)MAX_QLOG7;
		case 8: return (int)MAX_QLOG8;
		case 9: return (int)MAX_QLOG9;
		case 10: return (int)MAX_QLOG10;
		case 11: return (int)MAX_QLOG11;
		case 12: return (int)MAX_QLOG12;
		default: break;
		}
		BASIST_ASSERT(0);
		return 0;
	}

	static inline int round_q16(float v)
	{
		// Clamp in float first, so an out of range (or NaN) value can never reach the float->int conversion.
		if (!(v > 0.0f))
			return 0;
		if (v >= 65535.0f)
			return 65535;
		return (int)(v + 0.5f);
	}

	// Positive finite half -> float. Normal halfs convert with a single shift+add (no float multiply); half denormals/zero use an exact
	// int->float multiply (avoiding float denormal microcode assists on x86). Bit-exact across all h in [0..0x7BFF].
	static inline float half_to_float_pos(half_float h)
	{
		BASIST_ASSERT(h < 0x7C00);
		if (h < 0x0400)
			return (float)h * (1.0f / 16777216.0f);
		astc_6x6_hdr::fu32 fi;
		fi.u = ((uint32_t)h << 13) + (112u << 23);
		return fi.f;
	}

	// Approximate log2(x + bias) from the float bit pattern: the offline encoder's q() metric (eval_selectors()), rescaled to log2 units.
	static inline float approx_log2_biased(float x, float bias)
	{
		astc_6x6_hdr::fu32 fi;
		fi.f = x + bias;
		return (float)((int32_t)fi.u - (int32_t)(127 << 23)) * (1.0f / 8388608.0f);
	}

	//-----------------------------------------------------------------------------------------------------
	// CEM 11 endpoint packing, ported from the offline encoder (encoder/basisu_astc_hdr_common.cpp: pack_astc_mode11_submode(), both
	// variants, and pack_astc_mode11_direct()). The bit layout and logic are unchanged: verify against decode_mode11_to_qlog12_ise20() if
	// anything here changes.
	// CEM 11 submodes trade the precision of the major component 'a' (9 + (submode >> 1) bits) against the range of the deltas b (major to
	// other high endpoint components), c (major high to low) and d (the other components).
	//-----------------------------------------------------------------------------------------------------
	static const uint8_t s_b_bits[8] = { 7, 8, 6, 7,  8, 6, 7, 6 };
	// Khronos ASTC spec Table 100: Mode 5 has 6 base bits + X2=c7, X3=c6 = 8 bits (43 payload bits, matching every other submode).
	static const uint8_t s_c_bits[8] = { 6, 6, 7, 7,  6, 8, 7, 7 };
	static const uint8_t s_d_bits[8] = { 7, 6, 7, 6,  5, 6, 5, 6 };

	static inline int get_bit(int src_val, int src_bit) { return (src_val >> src_bit) & 1; }
	static inline void pack_bit(int& dst, int dst_bit, int src_val, int src_bit = 0) { dst |= (get_bit(src_val, src_bit) << dst_bit); }

	static inline int compute_clamped_val(int v, int l, int h, bool& did_clamp, int& max_clamp_mag)
	{
		if (v < l)
		{
			max_clamp_mag = basisu::maximum<int>(max_clamp_mag, l - v);
			v = l;
			did_clamp = true;
		}
		else if (v > h)
		{
			max_clamp_mag = basisu::maximum<int>(max_clamp_mag, v - h);
			v = h;
			did_clamp = true;
		}
		return v;
	}

	// Precision-pair precomputed state shared between paired CEM 11 submodes (7/6, 5/4, 3/2, 1/0).
	struct cem11_pair_prep
	{
		int val_q_vh[2][3]; // quantized endpoints after highest_val swap (original channel order)
		int canon[2][3];    // val_q_vh after highest_comp swap (major component at [1][0])
		int raw_b0, raw_b1, raw_c;
		int raw_d0, raw_d1;
		uint32_t highest_comp;
		bool had_tie;
	};

	struct cem11_packed_params
	{
		int va, vb0, vb1, vc, vd0, vd1;
		uint32_t highest_comp;
	};

	static void pack_cem11_submode_bits(uint32_t submode, const cem11_packed_params& p, uint8_t* pEndpoints)
	{
		BASIST_ASSERT(submode <= 7);

		const int best_va = p.va, best_vb0 = p.vb0, best_vb1 = p.vb1, best_vc = p.vc, best_vd0 = p.vd0, best_vd1 = p.vd1;

		// Scatter the extra (submode dependent) high bits.
		int x0 = 0, x1 = 0, x2 = 0, x3 = 0, x4 = 0, x5 = 0;
		switch (submode)
		{
		case 0: x0 = get_bit(best_vb0, 6); x1 = get_bit(best_vb1, 6); x2 = get_bit(best_vd0, 6); x3 = get_bit(best_vd1, 6); x4 = get_bit(best_vd0, 5); x5 = get_bit(best_vd1, 5); break;
		case 1: x0 = get_bit(best_vb0, 6); x1 = get_bit(best_vb1, 6); x2 = get_bit(best_vb0, 7); x3 = get_bit(best_vb1, 7); x4 = get_bit(best_vd0, 5); x5 = get_bit(best_vd1, 5); break;
		case 2: x0 = get_bit(best_va, 9); x1 = get_bit(best_vc, 6); x2 = get_bit(best_vd0, 6); x3 = get_bit(best_vd1, 6); x4 = get_bit(best_vd0, 5); x5 = get_bit(best_vd1, 5); break;
		case 3: x0 = get_bit(best_vb0, 6); x1 = get_bit(best_vb1, 6); x2 = get_bit(best_va, 9); x3 = get_bit(best_vc, 6); x4 = get_bit(best_vd0, 5); x5 = get_bit(best_vd1, 5); break;
		case 4: x0 = get_bit(best_vb0, 6); x1 = get_bit(best_vb1, 6); x2 = get_bit(best_vb0, 7); x3 = get_bit(best_vb1, 7); x4 = get_bit(best_va, 9); x5 = get_bit(best_va, 10); break;
		case 5: x0 = get_bit(best_va, 9); x1 = get_bit(best_va, 10); x2 = get_bit(best_vc, 7); x3 = get_bit(best_vc, 6); x4 = get_bit(best_vd0, 5); x5 = get_bit(best_vd1, 5); break;
		case 6: x0 = get_bit(best_vb0, 6); x1 = get_bit(best_vb1, 6); x2 = get_bit(best_va, 11); x3 = get_bit(best_vc, 6); x4 = get_bit(best_va, 9); x5 = get_bit(best_va, 10); break;
		case 7: x0 = get_bit(best_va, 9); x1 = get_bit(best_va, 10); x2 = get_bit(best_va, 11); x3 = get_bit(best_vc, 6); x4 = get_bit(best_vd0, 5); x5 = get_bit(best_vd1, 5); break;
		default: break;
		}

		int v0 = 0, v1 = 0, v2 = 0, v3 = 0, v4 = 0, v5 = 0;

		// submode
		pack_bit(v1, 7, (int)submode, 0);
		pack_bit(v2, 7, (int)submode, 1);
		pack_bit(v3, 7, (int)submode, 2);

		// major component (0-2; 3 = direct mode)
		pack_bit(v4, 7, (int)p.highest_comp, 0);
		pack_bit(v5, 7, (int)p.highest_comp, 1);

		// bit 8 of va
		pack_bit(v1, 6, best_va, 8);

		// extra bits
		pack_bit(v2, 6, x0);
		pack_bit(v3, 6, x1);
		pack_bit(v4, 6, x2);
		pack_bit(v5, 6, x3);
		pack_bit(v4, 5, x4);
		pack_bit(v5, 5, x5);

		v0 = best_va & 0xFF;
		v1 |= (best_vc & 63);
		v2 |= (best_vb0 & 63);
		v3 |= (best_vb1 & 63);
		v4 |= (best_vd0 & 31);
		v5 |= (best_vd1 & 31);

		pEndpoints[0] = (uint8_t)v0;
		pEndpoints[1] = (uint8_t)v1;
		pEndpoints[2] = (uint8_t)v2;
		pEndpoints[3] = (uint8_t)v3;
		pEndpoints[4] = (uint8_t)v4;
		pEndpoints[5] = (uint8_t)v5;
	}

	// Evaluates CEM 11 submode clamping against precomputed pair state without bit-packing.
	// Returns false if rejected (clamped by more than MAX_CLAMP_MAG_ACCEPT_THRESH); otherwise fills out_params, decoded qlog12 endpoints te, and out_did_clamp.
	static bool try_cem11_submode(uint32_t submode, const cem11_pair_prep& prep, cem11_packed_params& out_params, int te[2][3], bool& out_did_clamp)
	{
		BASIST_ASSERT(submode <= 7);

		const uint32_t b_bits = s_b_bits[submode];
		const uint32_t c_bits = s_c_bits[submode];
		const uint32_t d_bits = s_d_bits[submode];

		const int max_b_val = (1 << b_bits) - 1;
		const int max_c_val = (1 << c_bits) - 1;

		const int min_d_val = -(1 << (d_bits - 1));
		const int max_d_val = -min_d_val - 1;
		const int shamt = (int)((submode >> 1) ^ 3u);

		// Fast path: pass 0 fits within this submode's delta ranges with zero clamping.
		if (((prep.raw_b0 | prep.raw_b1) <= max_b_val) && (prep.raw_c <= max_c_val) &&
			(((uint32_t)(prep.raw_d0 - min_d_val) | (uint32_t)(prep.raw_d1 - min_d_val)) <= (uint32_t)((1 << d_bits) - 1)))
		{
			out_params.va = prep.canon[1][0];
			out_params.vb0 = prep.raw_b0;
			out_params.vb1 = prep.raw_b1;
			out_params.vc = prep.raw_c;
			out_params.vd0 = prep.raw_d0;
			out_params.vd1 = prep.raw_d1;
			out_params.highest_comp = prep.highest_comp;
			out_did_clamp = false;

			for (uint32_t v = 0; v < 2; v++)
				for (uint32_t c = 0; c < 3; c++)
					te[v][c] = prep.val_q_vh[v][c] << shamt;

			return true;
		}

		int best_va = 0, best_vb0 = 0, best_vb1 = 0, best_vc = 0, best_vd0 = 0, best_vd1 = 0;
		bool best_did_clamp = true;
		uint32_t best_dist = UINT32_MAX;

		const int max_a_val = (1 << (9 + (submode >> 1))) - 1;

		// Pass 1 is only reached if there was a tie for the max and pass 0 clamped: try swapping L/H for a potential small gain.
		const uint32_t num_passes = prep.had_tie ? 2u : 1u;
		for (uint32_t pass = 0; pass < num_passes; pass++)
		{
			const int* pLo = prep.canon[pass];
			const int* pHi = prep.canon[pass ^ 1u];

			const int trial_va = pHi[0];

			bool did_clamp = false;
			int trial_max_clamp_mag = 0;

			const int trial_vb0 = compute_clamped_val(trial_va - pHi[1], 0, max_b_val, did_clamp, trial_max_clamp_mag);
			const int trial_vb1 = compute_clamped_val(trial_va - pHi[2], 0, max_b_val, did_clamp, trial_max_clamp_mag);
			const int trial_vc = compute_clamped_val(trial_va - pLo[0], 0, max_c_val, did_clamp, trial_max_clamp_mag);
			const int trial_vd0 = compute_clamped_val((trial_va - trial_vb0 - trial_vc) - pLo[1], min_d_val, max_d_val, did_clamp, trial_max_clamp_mag);
			const int trial_vd1 = compute_clamped_val((trial_va - trial_vb1 - trial_vc) - pLo[2], min_d_val, max_d_val, did_clamp, trial_max_clamp_mag);

			if ((did_clamp) && (trial_max_clamp_mag > MAX_CLAMP_MAG_ACCEPT_THRESH))
			{
				if ((!prep.had_tie) || (pass == 1))
					return false;
			}

			if ((!did_clamp) || (!prep.had_tie))
			{
				best_va = trial_va; best_vb0 = trial_vb0; best_vb1 = trial_vb1; best_vc = trial_vc; best_vd0 = trial_vd0; best_vd1 = trial_vd1;
				best_did_clamp = did_clamp;
				break;
			}

			// Tie + clamp: score by the distance between the reconstructed and desired values.
			// As in the offline code, an over-threshold pass 0 can win here and is returned as accepted (the clamp limit doesn't apply in
			// the tie case; see FT-HDR-MODE11-TIECLAMP-1 [tie+clamp path ignores the clamp limit] in pack_astc_mode11_submode()). Kept on purpose:
			// a strict limit, distance-only, and no limit at all were measured identical in quality on real images, and this keeps the port exact.
			const int r_e0 = basisu::clamp<int>(trial_va, 0, max_a_val);
			const int r_e1 = basisu::clamp<int>(trial_va - trial_vb0, 0, max_a_val);
			const int r_e2 = basisu::clamp<int>(trial_va - trial_vb1, 0, max_a_val);
			const int r_f0 = basisu::clamp<int>(trial_va - trial_vc, 0, max_a_val);
			const int r_f1 = basisu::clamp<int>(trial_va - trial_vb0 - trial_vc - trial_vd0, 0, max_a_val);
			const int r_f2 = basisu::clamp<int>(trial_va - trial_vb1 - trial_vc - trial_vd1, 0, max_a_val);

			const uint32_t total_dist =
				basisu::square<int>(r_e0 - pHi[0]) + basisu::square<int>(r_e1 - pHi[1]) + basisu::square<int>(r_e2 - pHi[2]) +
				basisu::square<int>(r_f0 - pLo[0]) + basisu::square<int>(r_f1 - pLo[1]) + basisu::square<int>(r_f2 - pLo[2]);

			if (total_dist < best_dist)
			{
				best_dist = total_dist;
				best_va = trial_va; best_vb0 = trial_vb0; best_vb1 = trial_vb1; best_vc = trial_vc; best_vd0 = trial_vd0; best_vd1 = trial_vd1;
				best_did_clamp = did_clamp;
			}
		}

		out_params.va = best_va;
		out_params.vb0 = best_vb0;
		out_params.vb1 = best_vb1;
		out_params.vc = best_vc;
		out_params.vd0 = best_vd0;
		out_params.vd1 = best_vd1;
		out_params.highest_comp = prep.highest_comp;
		out_did_clamp = best_did_clamp;

		// Reconstruct decoded qlog12 endpoints directly (identical to decode_mode11_to_qlog12_ise20(), verified in Debug).
		const int va = (int)((uint32_t)best_va << shamt);
		const int vb0 = (int)((uint32_t)best_vb0 << shamt);
		const int vb1 = (int)((uint32_t)best_vb1 << shamt);
		const int vc = (int)((uint32_t)best_vc << shamt);
		const int vd0 = (int)((uint32_t)best_vd0 << shamt);
		const int vd1 = (int)((uint32_t)best_vd1 << shamt);

		te[1][0] = basisu::clamp<int>(va, 0, 0xFFF);
		te[1][1] = basisu::clamp<int>(va - vb0, 0, 0xFFF);
		te[1][2] = basisu::clamp<int>(va - vb1, 0, 0xFFF);
		te[0][0] = basisu::clamp<int>(va - vc, 0, 0xFFF);
		te[0][1] = basisu::clamp<int>(va - vb0 - vc - vd0, 0, 0xFFF);
		te[0][2] = basisu::clamp<int>(va - vb1 - vc - vd1, 0, 0xFFF);

		if (prep.highest_comp)
		{
			std::swap(te[0][0], te[0][prep.highest_comp]);
			std::swap(te[1][0], te[1][prep.highest_comp]);
		}

		return true;
	}

	// qlog16 endpoints -> qlog(a_bits) values for pack_cem11_submode(), as the offline encoder's float pack_astc_mode11_submode() variant:
	// a varying channel whose endpoints quantize to the same value is nudged apart by one step each (so smooth gradients keep a non-zero span),
	// while constant channels (low_q16[c] == high_q16[c]) are left unnudged so they decode cleanly with zero swing.
	static void quant_cem11_submode_endpoints(uint32_t a_bits, const float low_q16[3], const float high_q16[3], int val_q[2][3])
	{
		const int max_a_val = (1 << a_bits) - 1;
		const int max_a_qlog = get_max_qlog(a_bits);

		for (uint32_t c = 0; c < 3; c++)
		{
			val_q[0][c] = quant_qlog16(round_q16(low_q16[c]), a_bits);
			val_q[1][c] = quant_qlog16(round_q16(high_q16[c]), a_bits);

			if ((val_q[0][c] == val_q[1][c]) && (low_q16[c] != high_q16[c]))
			{
				if (low_q16[c] < high_q16[c])
				{
					if (val_q[0][c])
						val_q[0][c]--;

					if (val_q[1][c] != max_a_val)
						val_q[1][c]++;
				}
				else
				{
					if (val_q[0][c] != max_a_val)
						val_q[0][c]++;

					if (val_q[1][c])
						val_q[1][c]--;
				}
			}

			val_q[0][c] = basisu::minimum<int>(val_q[0][c], max_a_qlog);
			val_q[1][c] = basisu::minimum<int>(val_q[1][c], max_a_qlog);
		}
	}

	// Quantizes and canonicalizes endpoints once per CEM 11 precision pair (submodes 7/6, 5/4, 3/2, 1/0).
	static void prep_cem11_pair(uint32_t a_bits, const float low_q16[3], const float high_q16[3], cem11_pair_prep& prep)
	{
		quant_cem11_submode_endpoints(a_bits, low_q16, high_q16, prep.val_q_vh);

		// The major component: the highest value across both endpoints.
		int highest_q = -1;
		uint32_t highest_val = 0, highest_comp = 0;
		for (uint32_t v = 0; v < 2; v++)
		{
			for (uint32_t c = 0; c < 3; c++)
			{
				BASIST_ASSERT((prep.val_q_vh[v][c] >= 0) && (prep.val_q_vh[v][c] <= get_max_qlog(a_bits)));

				if (prep.val_q_vh[v][c] > highest_q)
				{
					highest_q = prep.val_q_vh[v][c];
					highest_val = v;
					highest_comp = c;
				}
			}
		}

		prep.had_tie = (prep.val_q_vh[highest_val ^ 1u][highest_comp] == highest_q);
		prep.highest_comp = highest_comp;

		// The max must be in endpoint 1, component 0 (the decoder swaps the major component back using 2 bits).
		if (highest_val != 1u)
		{
			for (uint32_t c = 0; c < 3; c++)
				std::swap(prep.val_q_vh[0][c], prep.val_q_vh[1][c]);
		}

		memcpy(prep.canon, prep.val_q_vh, sizeof(prep.canon));
		if (highest_comp)
		{
			std::swap(prep.canon[0][0], prep.canon[0][highest_comp]);
			std::swap(prep.canon[1][0], prep.canon[1][highest_comp]);
		}

		const int va = prep.canon[1][0];
		prep.raw_b0 = va - prep.canon[1][1];
		prep.raw_b1 = va - prep.canon[1][2];
		prep.raw_c = va - prep.canon[0][0];
		prep.raw_d0 = (va - prep.raw_b0 - prep.raw_c) - prep.canon[0][1];
		prep.raw_d1 = (va - prep.raw_b1 - prep.raw_c) - prep.canon[0][2];
	}

	// CEM 11 "direct" mode (major component bits = 3): R and G as qlog8, B as qlog7. Can't clamp, but has low precision.
	static void pack_cem11_direct(uint8_t* pEndpoints, const float low_q16[3], const float high_q16[3])
	{
		const float* pL = low_q16;
		const float* pH = high_q16;

		// Keep the low endpoint generally less bright than the high one.
		if ((pL[0] + pL[1] + pL[2]) > (pH[0] + pH[1] + pH[2]))
			std::swap(pL, pH);

		for (uint32_t c = 0; c < 3; c++)
		{
			const uint32_t bits = (c == 2) ? 7 : 8;
			const int m = (c == 2) ? (int)MAX_QLOG7 : (int)MAX_QLOG8;

			// qlog16 -> half -> nearest qlog8/7 in linear value (the offline encoder's g_half_to_qlog8/7 tables)
			int l_q = (int)half_to_qlog_nearest(astc_helpers::qlog16_to_half(round_q16(pL[c])), bits);
			int h_q = (int)half_to_qlog_nearest(astc_helpers::qlog16_to_half(round_q16(pH[c])), bits);

			l_q = basisu::minimum<int>(l_q, m);
			h_q = basisu::minimum<int>(h_q, m);

			if ((l_q == h_q) && (pL[c] != pH[c]))
			{
				if (pL[c] < pH[c])
				{
					if (l_q)
						l_q--;

					if (h_q != m)
						h_q++;
				}
				else
				{
					if (h_q)
						h_q--;

					if (l_q != m)
						l_q++;
				}
			}

			if (c == 2)
			{
				// The blue values' MSB's are the major component select bits (both set = 3 = direct mode).
				l_q |= 128;
				h_q |= 128;
			}

			pEndpoints[2 * c + 0] = (uint8_t)l_q;
			pEndpoints[2 * c + 1] = (uint8_t)h_q;
		}
	}

	// Squared distance between decoded qlog12 endpoints (expanded to qlog16) and the desired qlog16 endpoints, allowing for the endpoint swap
	// CEM 11 may introduce. In double, as the offline encoder (squared_distance_d()).
	static inline double decoded_endpoint_dist(const int e[2][3], const float low_q16[3], const float high_q16[3])
	{
		double d0 = 0.0, d1 = 0.0;
		for (uint32_t c = 0; c < 3; c++)
		{
			const double e0 = (double)(e[0][c] << 4), e1 = (double)(e[1][c] << 4);
			d0 += (e0 - low_q16[c]) * (e0 - low_q16[c]) + (e1 - high_q16[c]) * (e1 - high_q16[c]);
			d1 += (e1 - low_q16[c]) * (e1 - low_q16[c]) + (e0 - high_q16[c]) * (e0 - high_q16[c]);
		}
		return basisu::minimum(d0, d1);
	}

	// Encodes qlog16 endpoints to 6 CEM 11 values (256 levels), selecting the submode as the offline encoder's submode loop does (submode 7 down
	// to direct mode, skipping clamps > MAX_CLAMP_MAG_ACCEPT_THRESH, keeping the lowest decoded endpoint distance). Outputs the decoded qlog12
	// endpoints the GPU will interpolate (possibly swapped vs. the inputs). Returns the submode used (-1 = direct).
	static int encode_cem11_endpoints(const float low_q16_in[3], const float high_q16_in[3], uint8_t* pEndpoints, int e[2][3], bool full_search)
	{
		float low_q16[3], high_q16[3];
		for (uint32_t c = 0; c < 3; c++)
		{
			low_q16[c] = basisu::clamp<float>(low_q16_in[c], 0.0f, (float)MAX_ENDPOINT_Q16);
			high_q16[c] = basisu::clamp<float>(high_q16_in[c], 0.0f, (float)MAX_ENDPOINT_Q16);
		}

		int best_submode = -2;
		double best_dist = 1e+300;
		cem11_packed_params best_params = {};
		cem11_pair_prep pair_prep = {};

		for (int submode = 7; submode >= -1; submode--)
		{
			uint8_t trial_direct_ep[CEM11_NUM_VALS];
			cem11_packed_params trial_params = {};
			int te[2][3];
			bool did_clamp = false;

			if (submode == -1)
			{
				pack_cem11_direct(trial_direct_ep, low_q16, high_q16);
				decode_mode11_to_qlog12_ise20(trial_direct_ep, te);
			}
			else
			{
				// Submodes 7/6, 5/4, 3/2 and 1/0 share the same 'a' precision, major component, swaps, and raw pass-0 deltas.
				if (submode & 1)
					prep_cem11_pair(9u + ((uint32_t)submode >> 1), low_q16, high_q16, pair_prep);

				if (!try_cem11_submode((uint32_t)submode, pair_prep, trial_params, te, did_clamp))
					continue;

#if BASISU_DEBUG_CHECKS
				{
					uint8_t check_ep[CEM11_NUM_VALS];
					pack_cem11_submode_bits((uint32_t)submode, trial_params, check_ep);
					int check_te[2][3];
					decode_mode11_to_qlog12_ise20(check_ep, check_te);
					BASIST_ASSERT(memcmp(te, check_te, sizeof(te)) == 0);
				}
#endif
			}

			// First accepted candidate that did not clamp exits immediately when !full_search; decoded_endpoint_dist() is not needed.
			if ((best_submode == -2) && (!did_clamp) && (!full_search))
			{
				best_submode = submode;
				if (submode >= 0)
					best_params = trial_params;
				else
					memcpy(pEndpoints, trial_direct_ep, CEM11_NUM_VALS);
				memcpy(e, te, sizeof(te));
				break;
			}

			// Submodes sharing the 'a' precision often decode to identical endpoints: an exact tie, keep the earlier one. (Comparing the recomputed
			// distance instead isn't reliable under x87 excess precision, where a register value can compare below the same value stored.)
			const bool same_as_best = (best_submode >= -1) && !memcmp(te, e, sizeof(te));
			if (!same_as_best)
			{
				const double dist = decoded_endpoint_dist(te, low_q16, high_q16);
				if ((dist < best_dist) || (best_submode == -2))
				{
					best_dist = dist;
					best_submode = submode;
					if (submode >= 0)
						best_params = trial_params;
					else
						memcpy(pEndpoints, trial_direct_ep, CEM11_NUM_VALS);
					memcpy(e, te, sizeof(te));
				}
			}

			if ((!full_search) && (!did_clamp))
				break;
		}

		// Direct mode can't clamp (and the first candidate always counts), so there's always one.
		BASIST_ASSERT(best_submode >= -1);

		// Bit-pack the winning CEM 11 submode once (direct mode already wrote pEndpoints).
		if (best_submode >= 0)
			pack_cem11_submode_bits((uint32_t)best_submode, best_params, pEndpoints);

#if BASISU_DEBUG_CHECKS
		{
			int check_e[2][3];
			decode_mode11_to_qlog12_ise20(pEndpoints, check_e);
			BASIST_ASSERT(memcmp(e, check_e, sizeof(check_e)) == 0);
		}
#endif

		// Every decodable value is <= va <= the submode's max usable qlog (direct: qlog8/7 maxes), so no endpoint decodes to Inf.
		for (uint32_t i = 0; i < 2; i++)
			for (uint32_t c = 0; c < 3; c++)
				BASIST_ASSERT((e[i][c] >= 0) && (e[i][c] <= (int)MAX_QLOG12));

		return best_submode;
	}

	//-----------------------------------------------------------------------------------------------------
	// Weight selection + error, in approximate MSLE (see the header)
	//-----------------------------------------------------------------------------------------------------

	struct block_ctx
	{
		float m_log_bias;
		float m_cw[3];							// channel weights
		float m_texel[NUM_BLOCK_PIXELS][3];		// texels in metric space: approx log2(x + bias)
	};

	static inline float half_to_metric(half_float h, float log_bias)
	{
		return approx_log2_biased(half_to_float_pos(h), log_bias);
	}

	static inline float texel_err(const block_ctx& ctx, uint32_t i, float pr, float pg, float pb)
	{
		const float* pT = ctx.m_texel[i];
		const float dr = pr - pT[0], dg = pg - pT[1], db = pb - pT[2];
		return ctx.m_cw[0] * dr * dr + ctx.m_cw[1] * dg * dg + ctx.m_cw[2] * db * db;
	}

	static inline uint32_t find_rank_monotonic(float d, const float mids[NUM_WEIGHT_LEVELS - 1])
	{
		// Exact 4-compare branchless binary search over the 11 sorted midpoints (identical to counting d >= mids[k]).
		uint32_t r = (uint32_t)(d >= mids[5]) * 6u;
		r += (uint32_t)(d >= mids[r + 2]) * 3u;
		r += (uint32_t)(d >= mids[r]) + (uint32_t)(d >= mids[r + 1]);

#if BASISU_DEBUG_CHECKS
		{
			uint32_t ref_r = 0;
			for (uint32_t k = 0; k < NUM_WEIGHT_LEVELS - 1; k++)
				ref_r += (uint32_t)(d >= mids[k]);
			BASIST_ASSERT(r == ref_r);
			BASISU_NOTE_UNUSED(ref_r);
		}
#endif
		return r;
	}

	// Selects each texel's weight level against the decoded endpoints e[][] and returns the block error. pRanks[] receives levels by rank.
	static double assign_weights(const block_ctx& ctx, const int e[2][3], uint8_t* pRanks, bool refine)
	{
		// The exact decoded palette (as astc_helpers::decode_block()), in metric space. SoA layout pal[c][rank].
		float pal[3][NUM_WEIGHT_LEVELS];
		for (uint32_t c = 0; c < 3; c++)
		{
			const int E0 = e[0][c] << 4, E1 = e[1][c] << 4;
			if (E0 == E1)
			{
				half_float hv = qlog16_to_half_fast(E0);
				if (hv >= 0x7C00)
					hv = RT_MAX_FINITE_HALF; // as the decoder (can't happen with endpoints <= MAX_QLOG12)
				const float v = half_to_metric(hv, ctx.m_log_bias);
				for (uint32_t r = 0; r < NUM_WEIGHT_LEVELS; r++)
					pal[c][r] = v;
			}
			else
			{
				const int base = E0 * 64 + 32;
				const int diff = E1 - E0;
				for (uint32_t r = 0; r < NUM_WEIGHT_LEVELS; r++)
				{
					const int q = (int)((uint32_t)(base + diff * (int)s_rank_to_w64[r]) >> 6);
					BASIST_ASSERT(q == (int)astc_helpers::weight_interpolate((uint32_t)E0, (uint32_t)E1, s_rank_to_w64[r]));
					half_float hv = qlog16_to_half_fast(q);
					if (hv >= 0x7C00)
						hv = RT_MAX_FINITE_HALF; // as the decoder (can't happen with endpoints <= MAX_QLOG12)

					pal[c][r] = half_to_metric(hv, ctx.m_log_bias);
				}
			}
		}

		// Project the palette and texels onto the palette's chord, with the channel weights folded into the direction.
		const float dir[3] = {
			(pal[0][NUM_WEIGHT_LEVELS - 1] - pal[0][0]) * ctx.m_cw[0],
			(pal[1][NUM_WEIGHT_LEVELS - 1] - pal[1][0]) * ctx.m_cw[1],
			(pal[2][NUM_WEIGHT_LEVELS - 1] - pal[2][0]) * ctx.m_cw[2] };

		float dots[NUM_WEIGHT_LEVELS];
		for (uint32_t r = 0; r < NUM_WEIGHT_LEVELS; r++)
			dots[r] = pal[0][r] * dir[0] + pal[1][r] * dir[1] + pal[2][r] * dir[2];

		double total_err = 0.0;

		if (!(dots[NUM_WEIGHT_LEVELS - 1] - dots[0] > 0.0f))
		{
			// Degenerate chord (both ends decode to the same color): every level decodes alike, so check them all.
			for (uint32_t i = 0; i < NUM_BLOCK_PIXELS; i++)
			{
				uint32_t best_r = 0;
				float best_err = texel_err(ctx, i, pal[0][0], pal[1][0], pal[2][0]);
				for (uint32_t r = 1; r < NUM_WEIGHT_LEVELS; r++)
				{
					const float err = texel_err(ctx, i, pal[0][r], pal[1][r], pal[2][r]);
					if (err < best_err) { best_err = err; best_r = r; }
				}
				pRanks[i] = (uint8_t)best_r;
				total_err += best_err;
			}
			return total_err;
		}

		float mids[NUM_WEIGHT_LEVELS - 1];
		bool monotonic = true;
		for (uint32_t r = 0; r < NUM_WEIGHT_LEVELS - 1; r++)
		{
			mids[r] = (dots[r] + dots[r + 1]) * 0.5f;
			if (!(dots[r] <= dots[r + 1]) || !(mids[r] == mids[r]))
			{
				monotonic = false;
				break;
			}
		}

		if (monotonic)
		{
			if (refine)
			{
				for (uint32_t i = 0; i < NUM_BLOCK_PIXELS; i++)
				{
					const float* pT = ctx.m_texel[i];
					const float d = pT[0] * dir[0] + pT[1] * dir[1] + pT[2] * dir[2];

					uint32_t r = find_rank_monotonic(d, mids);
					float best_err = texel_err(ctx, i, pal[0][r], pal[1][r], pal[2][r]);

					// The projection is approximate (curved palette): try the neighbors with the true metric.
					const uint32_t r0 = r;
					if (r0 > 0)
					{
						const float err = texel_err(ctx, i, pal[0][r0 - 1], pal[1][r0 - 1], pal[2][r0 - 1]);
						if (err < best_err) { best_err = err; r = r0 - 1; }
					}
					if (r0 < (NUM_WEIGHT_LEVELS - 1))
					{
						const float err = texel_err(ctx, i, pal[0][r0 + 1], pal[1][r0 + 1], pal[2][r0 + 1]);
						if (err < best_err) { best_err = err; r = r0 + 1; }
					}

					pRanks[i] = (uint8_t)r;
					total_err += best_err;
				}
			}
			else
			{
				for (uint32_t i = 0; i < NUM_BLOCK_PIXELS; i++)
				{
					const float* pT = ctx.m_texel[i];
					const float d = pT[0] * dir[0] + pT[1] * dir[1] + pT[2] * dir[2];

					const uint32_t r = find_rank_monotonic(d, mids);
					pRanks[i] = (uint8_t)r;
					total_err += texel_err(ctx, i, pal[0][r], pal[1][r], pal[2][r]);
				}
			}
		}
		else
		{
			for (uint32_t i = 0; i < NUM_BLOCK_PIXELS; i++)
			{
				const float* pT = ctx.m_texel[i];
				const float d = pT[0] * dir[0] + pT[1] * dir[1] + pT[2] * dir[2];

				// Defensive only: in exact arithmetic the projected palette is monotonic (each channel's palette is monotonic in rank, and the
				// direction has the matching sign per channel), so only float rounding could get here. Nearest projected entry, as fast_encode_bc6h().
				uint32_t r = 0;
				float best_d = fabsf(d - dots[0]);
				for (uint32_t k = 1; k < NUM_WEIGHT_LEVELS; k++)
				{
					const float dd = fabsf(d - dots[k]);
					if (dd < best_d) { best_d = dd; r = k; }
				}

				float best_err = texel_err(ctx, i, pal[0][r], pal[1][r], pal[2][r]);

				if (refine)
				{
					// The projection is approximate (curved palette): try the neighbors with the true metric.
					const uint32_t r0 = r;
					if (r0 > 0)
					{
						const float err = texel_err(ctx, i, pal[0][r0 - 1], pal[1][r0 - 1], pal[2][r0 - 1]);
						if (err < best_err) { best_err = err; r = r0 - 1; }
					}
					if (r0 < (NUM_WEIGHT_LEVELS - 1))
					{
						const float err = texel_err(ctx, i, pal[0][r0 + 1], pal[1][r0 + 1], pal[2][r0 + 1]);
						if (err < best_err) { best_err = err; r = r0 + 1; }
					}
				}

				pRanks[i] = (uint8_t)r;
				total_err += best_err;
			}
		}

		return total_err;
	}

	//-----------------------------------------------------------------------------------------------------
	// Least squares, ported from the offline encoder's compute_least_squares_endpoints_rgb(): with the weights fixed, solve per channel for the
	// endpoints in qlog16 (exact, as the decoder is linear there). Channels with no extent keep the texel value. If an endpoint lands outside
	// the encodable range, it's moved along the endpoint line onto the texels' bounding box instead of being clamped per channel.
	// Deliberate differences vs. the offline code: the range checked is [0, MAX_ENDPOINT_Q16] (offline: [0, 65504], a half max used as a qlog16
	// bound), and the move is bounded to the full segment toward the opposite endpoint (offline: an unbounded ray toward the midpoint).
	//-----------------------------------------------------------------------------------------------------
	static bool compute_ls_endpoints(const int p[NUM_BLOCK_PIXELS][3], const uint8_t* pRanks, const int box_min[3], const int box_max[3], float low_q16[3], float high_q16[3])
	{
		float z00 = 0.0f, z10 = 0.0f, z11 = 0.0f;
		float q00[3] = { 0, 0, 0 }, t[3] = { 0, 0, 0 };

		for (uint32_t i = 0; i < NUM_BLOCK_PIXELS; i++)
		{
			const float w = (float)s_rank_to_w64[pRanks[i]] * (1.0f / 64.0f);

			z00 += w * w;
			z10 += (1.0f - w) * w;
			z11 += (1.0f - w) * (1.0f - w);

			for (uint32_t c = 0; c < 3; c++)
			{
				q00[c] += w * (float)p[i][c];
				t[c] += (float)p[i][c];
			}
		}

		float det = z00 * z11 - z10 * z10;
		if (det == 0.0f)
			return false;

		det = 1.0f / det;

		const float iz00 = z11 * det, iz01 = -z10 * det, iz10 = -z10 * det, iz11 = z00 * det;

		for (uint32_t c = 0; c < 3; c++)
		{
			const float q10 = t[c] - q00[c];

			// (The offline encoder names these the other way around; the ordering here matches the low/high endpoint usage.)
			high_q16[c] = iz00 * q00[c] + iz01 * q10;
			low_q16[c] = iz10 * q00[c] + iz11 * q10;

			if (box_min[c] == box_max[c])
			{
				low_q16[c] = (float)box_min[c];
				high_q16[c] = (float)box_max[c];
			}
		}

		// If an endpoint is outside [0, MAX_ENDPOINT_Q16]^3, move it toward the endpoints' midpoint until it's inside the texels' bounding box.
		float mid[3];
		for (uint32_t c = 0; c < 3; c++)
			mid[c] = (low_q16[c] + high_q16[c]) * 0.5f;

		for (uint32_t k = 0; k < 2; k++)
		{
			float* pE = k ? high_q16 : low_q16;

			bool inside = true;
			for (uint32_t c = 0; c < 3; c++)
				if ((pE[c] < 0.0f) || (pE[c] > (float)MAX_ENDPOINT_Q16))
					inside = false;
			if (inside)
				continue;

			// Segment pE + s * (mid - pE), s in [0, 2] (full segment to the opposite endpoint): find the first s inside the box (slab test).
			float s_enter = 0.0f, s_exit = 2.0f;
			bool hit = true;
			for (uint32_t c = 0; c < 3; c++)
			{
				const float o = pE[c], d = mid[c] - pE[c];
				const float lo = (float)box_min[c], hi = (float)box_max[c];

				if (fabsf(d) < 1e-6f)
				{
					if ((o < lo) || (o > hi))
					{
						hit = false;
						break;
					}
				}
				else
				{
					float s0 = (lo - o) / d, s1 = (hi - o) / d;
					if (s0 > s1)
						std::swap(s0, s1);
					s_enter = basisu::maximum(s_enter, s0);
					s_exit = basisu::minimum(s_exit, s1);
				}
			}

			if (hit && (s_enter <= s_exit))
			{
				for (uint32_t c = 0; c < 3; c++)
					pE[c] = pE[c] + s_enter * (mid[c] - pE[c]);
			}
		}

		for (uint32_t c = 0; c < 3; c++)
		{
			low_q16[c] = basisu::clamp<float>(low_q16[c], 0.0f, (float)MAX_ENDPOINT_Q16);
			high_q16[c] = basisu::clamp<float>(high_q16[c], 0.0f, (float)MAX_ENDPOINT_Q16);
		}

		return true;
	}

	//-----------------------------------------------------------------------------------------------------
	// Block encoder
	//-----------------------------------------------------------------------------------------------------
	struct encoded_block_core
	{
		bool m_solid;
		half_float m_solid_rgb[3];
		uint8_t m_ep[CEM11_NUM_VALS];
		uint8_t m_ise_w[NUM_BLOCK_PIXELS];
	};

	static bool encode_block_core(const half_float* pPixels, encoded_block_core& out, const encoder_params& params, encoder_block_info* pInfo)
	{
		BASIST_ASSERT(astc_helpers::g_dequant_tables.m_initialized_flag);

		// API misuse checks (the metric needs bias in (0, 1e+30f) and weights in [0, 1e+30f))
		BASIST_ASSERT(pPixels);
		BASIST_ASSERT((params.m_msle_log_bias > 0.0f) && (params.m_msle_log_bias < 1e+30f));
		BASIST_ASSERT((params.m_msle_channel_weights[0] >= 0.0f) && (params.m_msle_channel_weights[0] < 1e+30f) &&
			(params.m_msle_channel_weights[1] >= 0.0f) && (params.m_msle_channel_weights[1] < 1e+30f) &&
			(params.m_msle_channel_weights[2] >= 0.0f) && (params.m_msle_channel_weights[2] < 1e+30f));

		if (pInfo)
		{
			pInfo->m_error = 0.0;
			pInfo->m_submode = -2;
			pInfo->m_ls_passes_kept = 0;
			pInfo->m_solid = false;
		}

		// Sanitize + solid check
		half_float h[NUM_BLOCK_PIXELS][3];
		bool solid = true;
		for (uint32_t i = 0; i < NUM_BLOCK_PIXELS; i++)
		{
			for (uint32_t c = 0; c < 3; c++)
			{
				h[i][c] = sanitize_half(pPixels[i * 3 + c]);
				if (h[i][c] != h[0][c])
					solid = false;
			}
		}

		if (solid)
		{
			// HDR void extent stores the halfs directly (lossless).
			out.m_solid = true;
			out.m_solid_rgb[0] = h[0][0];
			out.m_solid_rgb[1] = h[0][1];
			out.m_solid_rgb[2] = h[0][2];

			if (pInfo)
				pInfo->m_solid = true;
			return true;
		}

		// qlog16 texels, mean, bounding box
		int p[NUM_BLOCK_PIXELS][3];
		int box_min[3] = { INT32_MAX, INT32_MAX, INT32_MAX }, box_max[3] = { 0, 0, 0 };
		float mean[3] = { 0, 0, 0 };
		for (uint32_t i = 0; i < NUM_BLOCK_PIXELS; i++)
		{
			for (uint32_t c = 0; c < 3; c++)
			{
				const int q = half_to_qlog16(h[i][c]);
				p[i][c] = q;
				mean[c] += (float)q;
				box_min[c] = basisu::minimum(box_min[c], q);
				box_max[c] = basisu::maximum(box_max[c], q);
			}
		}
		for (uint32_t c = 0; c < 3; c++)
			mean[c] *= (1.0f / (float)NUM_BLOCK_PIXELS);

		// PCA axis (as the offline encoder's calc_rgb_pca())
		float cov[6] = { 0, 0, 0, 0, 0, 0 };
		for (uint32_t i = 0; i < NUM_BLOCK_PIXELS; i++)
		{
			const float r = (float)p[i][0] - mean[0], g = (float)p[i][1] - mean[1], b = (float)p[i][2] - mean[2];
			cov[0] += r * r; cov[1] += r * g; cov[2] += r * b;
			cov[3] += g * g; cov[4] += g * b;
			cov[5] += b * b;
		}

		float xr = .9f, xg = 1.0f, xb = .7f;
		for (uint32_t iter = 0; iter < 3; iter++)
		{
			float r = xr * cov[0] + xg * cov[1] + xb * cov[2];
			float g = xr * cov[1] + xg * cov[3] + xb * cov[4];
			float b = xr * cov[2] + xg * cov[4] + xb * cov[5];

			float m = basisu::maximum(fabsf(r), fabsf(g), fabsf(b));
			if (m > 1e-10f)
			{
				m = 1.0f / m;
				r *= m; g *= m; b *= m;
			}

			xr = r; xg = g; xb = b;
		}

		float axis[3] = { 0.0f, 0.0f, 0.0f };
		const float len = xr * xr + xg * xg + xb * xb;
		if (len >= 1e-10f)
		{
			const float inv_len = 1.0f / sqrtf(len);
			axis[0] = xr * inv_len; axis[1] = xg * inv_len; axis[2] = xb * inv_len;
		}
		else
		{
			// Power iteration stalled (e.g. variance orthogonal to the initial seed): pick the max-variance coordinate axis
			// (guaranteed strictly positive for every non-solid block).
			const float diag[3] = { cov[0], cov[3], cov[5] };
			uint32_t best_c = 0;
			if (diag[1] > diag[best_c]) best_c = 1;
			if (diag[2] > diag[best_c]) best_c = 2;
			axis[best_c] = 1.0f;
		}

		// Initial endpoints: the extreme texels along the axis, inset by 1/64 (as the offline encoder)
		uint32_t low_idx = 0, high_idx = 0;
		float l = 1e+30f, hgh = -1e+30f;
		for (uint32_t i = 0; i < NUM_BLOCK_PIXELS; i++)
		{
			const float kd = ((float)p[i][0] - mean[0]) * axis[0] + ((float)p[i][1] - mean[1]) * axis[1] + ((float)p[i][2] - mean[2]) * axis[2];
			if (kd < l) { l = kd; low_idx = i; }
			if (kd > hgh) { hgh = kd; high_idx = i; }
		}

		if (low_idx == high_idx)
		{
			uint32_t best_c = 0;
			int best_span = box_max[0] - box_min[0];
			for (uint32_t c = 1; c < 3; c++)
			{
				const int span = box_max[c] - box_min[c];
				if (span > best_span) { best_span = span; best_c = c; }
			}
			int lo_v = p[0][best_c], hi_v = p[0][best_c];
			low_idx = 0; high_idx = 0;
			for (uint32_t i = 1; i < NUM_BLOCK_PIXELS; i++)
			{
				const int v = p[i][best_c];
				if (v < lo_v) { lo_v = v; low_idx = i; }
				if (v > hi_v) { hi_v = v; high_idx = i; }
			}
			BASIST_ASSERT(low_idx != high_idx);
		}

		float low_q16[3], high_q16[3];
		for (uint32_t c = 0; c < 3; c++)
		{
			const float lo = (float)p[low_idx][c], hi = (float)p[high_idx][c];
			low_q16[c] = lo + (hi - lo) * (1.0f / 64.0f);
			high_q16[c] = lo + (hi - lo) * (63.0f / 64.0f);
		}

		// Texels in metric space (also track per-channel bounds for the exact void-extent lower-bound guard)
		block_ctx ctx;
		ctx.m_log_bias = params.m_msle_log_bias;
		for (uint32_t c = 0; c < 3; c++)
			ctx.m_cw[c] = params.m_msle_channel_weights[c];
		float m_min[3], m_max[3];
		for (uint32_t c = 0; c < 3; c++)
		{
			const float v = half_to_metric(h[0][c], ctx.m_log_bias);
			ctx.m_texel[0][c] = v;
			m_min[c] = v;
			m_max[c] = v;
		}
		for (uint32_t i = 1; i < NUM_BLOCK_PIXELS; i++)
		{
			for (uint32_t c = 0; c < 3; c++)
			{
				const float v = half_to_metric(h[i][c], ctx.m_log_bias);
				ctx.m_texel[i][c] = v;
				m_min[c] = basisu::minimum(m_min[c], v);
				m_max[c] = basisu::maximum(m_max[c], v);
			}
		}

		uint8_t best_ep[CEM11_NUM_VALS], best_ranks[NUM_BLOCK_PIXELS];
		int e[2][3];
		int best_submode = encode_cem11_endpoints(low_q16, high_q16, best_ep, e, params.m_full_submode_search);
		double best_err = assign_weights(ctx, e, best_ranks, params.m_refine_weights);

		// Least squares passes
		uint32_t ls_kept = 0;
		for (uint32_t pass = 0; (pass < params.m_num_ls_passes) && (best_err > 0.0); pass++)
		{
			float ls_low[3], ls_high[3];
			if (!compute_ls_endpoints(p, best_ranks, box_min, box_max, ls_low, ls_high))
				break;

			uint8_t trial_ep[CEM11_NUM_VALS], trial_ranks[NUM_BLOCK_PIXELS];
			int te[2][3];
			const int trial_submode = encode_cem11_endpoints(ls_low, ls_high, trial_ep, te, params.m_full_submode_search);

			// If LS quantized back to the exact same decoded endpoints, assign_weights() would produce identical error and break anyway.
			if (!memcmp(te, e, sizeof(te)))
				break;

			const double trial_err = assign_weights(ctx, te, trial_ranks, params.m_refine_weights);

			if (trial_err >= best_err)
				break;

			best_err = trial_err;
			best_submode = trial_submode;
			memcpy(best_ep, trial_ep, sizeof(best_ep));
			memcpy(best_ranks, trial_ranks, sizeof(best_ranks));
			memcpy(e, te, sizeof(e));
			ls_kept++;
		}

		// Near-solid HDR void-extent fallback: guarantees no block is ever worse than a constant mean block.
		// Lower bound: for any constant s, (s - m_min)^2 + (s - m_max)^2 >= 0.5 * (m_max - m_min)^2 per channel (0.49 margin absorbs float32 rounding).
		const double d0 = (double)m_max[0] - (double)m_min[0];
		const double d1 = (double)m_max[1] - (double)m_min[1];
		const double d2 = (double)m_max[2] - (double)m_min[2];
		const double solid_lb = 0.49 * ((double)ctx.m_cw[0] * d0 * d0 + (double)ctx.m_cw[1] * d1 * d1 + (double)ctx.m_cw[2] * d2 * d2);
		if ((best_err > 0.0) && (solid_lb < basisu::maximum(best_err, 1e-35)))
		{
			half_float solid_h[3];
			float solid_metric[3];
			for (uint32_t c = 0; c < 3; c++)
			{
				solid_h[c] = basisu::minimum<half_float>(qlog16_to_half_fast(round_q16(mean[c])), RT_MAX_FINITE_HALF);
				solid_metric[c] = half_to_metric(solid_h[c], ctx.m_log_bias);
			}

			double solid_err = 0.0;
			for (uint32_t i = 0; i < NUM_BLOCK_PIXELS; i++)
				solid_err += texel_err(ctx, i, solid_metric[0], solid_metric[1], solid_metric[2]);

			if (solid_err < best_err)
			{
				out.m_solid = true;
				out.m_solid_rgb[0] = solid_h[0];
				out.m_solid_rgb[1] = solid_h[1];
				out.m_solid_rgb[2] = solid_h[2];

				if (pInfo)
				{
					pInfo->m_error = solid_err;
					pInfo->m_submode = -2;
					pInfo->m_ls_passes_kept = 0;
					pInfo->m_solid = true;
				}
				return true;
			}
		}
#if BASISU_DEBUG_CHECKS
		else if (best_err > 0.0)
		{
			half_float solid_h[3];
			float solid_metric[3];
			for (uint32_t c = 0; c < 3; c++)
			{
				solid_h[c] = basisu::minimum<half_float>(qlog16_to_half_fast(round_q16(mean[c])), RT_MAX_FINITE_HALF);
				solid_metric[c] = half_to_metric(solid_h[c], ctx.m_log_bias);
			}

			double solid_err = 0.0;
			for (uint32_t i = 0; i < NUM_BLOCK_PIXELS; i++)
				solid_err += texel_err(ctx, i, solid_metric[0], solid_metric[1], solid_metric[2]);
			BASIST_ASSERT(solid_err >= best_err);
			BASISU_NOTE_UNUSED(solid_err);
		}
#endif

		out.m_solid = false;

		// At 256 levels the endpoint ISE symbol == the CEM 11 byte value.
		memcpy(out.m_ep, best_ep, CEM11_NUM_VALS);

		for (uint32_t i = 0; i < NUM_BLOCK_PIXELS; i++)
			out.m_ise_w[i] = s_rank_to_ise[best_ranks[i]];

		if (pInfo)
		{
			pInfo->m_error = best_err;
			pInfo->m_submode = best_submode;
			pInfo->m_ls_passes_kept = ls_kept;
		}

		return true;
	}

	static void populate_log_block(const encoded_block_core& core, astc_helpers::log_astc_block& log_blk)
	{
		log_blk.clear();

		if (core.m_solid)
		{
			log_blk.m_solid_color_flag_hdr = true;
			log_blk.m_solid_color[0] = core.m_solid_rgb[0];
			log_blk.m_solid_color[1] = core.m_solid_rgb[1];
			log_blk.m_solid_color[2] = core.m_solid_rgb[2];
			log_blk.m_solid_color[3] = RT_HALF_ONE;
			return;
		}

		log_blk.m_grid_width = 4;
		log_blk.m_grid_height = 4;
		log_blk.m_dual_plane = false;
		log_blk.m_weight_ise_range = (uint8_t)astc_helpers::BISE_12_LEVELS;
		log_blk.m_endpoint_ise_range = (uint8_t)astc_helpers::BISE_256_LEVELS;
		log_blk.m_num_partitions = 1;
		log_blk.m_partition_id = 0;
		log_blk.m_color_endpoint_modes[0] = 11;

		memcpy(log_blk.m_endpoints, core.m_ep, CEM11_NUM_VALS);
		memcpy(log_blk.m_weights, core.m_ise_w, NUM_BLOCK_PIXELS);
	}

	bool encode_block(const half_float* pPixels, astc_helpers::log_astc_block& log_blk, const encoder_params& params, encoder_block_info* pInfo)
	{
		encoded_block_core core;
		if (!encode_block_core(pPixels, core, params, pInfo))
			return false;

		populate_log_block(core, log_blk);
		return true;
	}

	bool encode_block(const half_float* pPixels, astc_helpers::astc_block& phys_blk, const encoder_params& params, encoder_block_info* pInfo)
	{
		encoded_block_core core;
		if (!encode_block_core(pPixels, core, params, pInfo))
			return false;

		if (core.m_solid)
		{
			astc_helpers::pack_void_extent_hdr(phys_blk, core.m_solid_rgb[0], core.m_solid_rgb[1], core.m_solid_rgb[2], RT_HALF_ONE);
		}
		else
		{
			// Direct fixed-format 128-bit ASTC HDR 4x4 packer (1 subset, single-plane, CEM 11, BISE_12_LEVELS weights, BISE_256_LEVELS endpoints):
			//   bits [16..0]   : config_bits = 0x251 (W=4, H=4, Dp=0, range=7), num_partitions-1 = 0, CEM = 11 -> 0x16251
			//   bits [64..17]  : 48-bit raw CEM 11 endpoints
			//   bits [127..70] : 58-bit reversed 12-level BISE weights (3 full trit groups + partial 4th group where g_astc_trit_encode[t] == t for t in [0..2])
			const uint64_t ep48 =
				(uint64_t)core.m_ep[0] |
				((uint64_t)core.m_ep[1] << 8) |
				((uint64_t)core.m_ep[2] << 16) |
				((uint64_t)core.m_ep[3] << 24) |
				((uint64_t)core.m_ep[4] << 32) |
				((uint64_t)core.m_ep[5] << 40);

			const uint64_t lo = 0x16251ULL | (ep48 << 17);
			uint64_t hi = ep48 >> 47;

			BASIST_ASSERT(core.m_ise_w[15] < NUM_WEIGHT_LEVELS);
			const uint64_t weight_lo =
				astc_helpers::astc_encode_trit_group(&core.m_ise_w[0], 2) |
				(astc_helpers::astc_encode_trit_group(&core.m_ise_w[5], 2) << 18) |
				(astc_helpers::astc_encode_trit_group(&core.m_ise_w[10], 2) << 36) |
				((uint64_t)core.m_ise_w[15] << 54);

			hi |= astc_helpers::rev_qword(weight_lo);

			// Assumes little-endian host layout (bit k of the 128-bit ASTC block is bit (k & 31) of m_vals[k >> 5]), matching pack_astc_block().
			phys_blk.m_vals[0] = (uint32_t)lo;
			phys_blk.m_vals[1] = (uint32_t)(lo >> 32);
			phys_blk.m_vals[2] = (uint32_t)hi;
			phys_blk.m_vals[3] = (uint32_t)(hi >> 32);
		}

#if BASISU_DEBUG_CHECKS
		{
			astc_helpers::log_astc_block check_log;
			populate_log_block(core, check_log);
			astc_helpers::astc_block check_phys;
			const bool check_status = astc_helpers::pack_astc_block(check_phys, check_log);
			BASIST_ASSERT(check_status);
			BASIST_ASSERT(memcmp(&phys_blk, &check_phys, sizeof(phys_blk)) == 0);
			BASISU_NOTE_UNUSED(check_status);
		}
#endif

		return true;
	}

} // namespace astc_hdr_4x4_rt
