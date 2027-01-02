// basisu_idct_neon.h
// Optional AArch64 NEON weight grid IDCT, only used if BASISD_TRANSCODER_NEON is 1 and the caller permits SIMD (see basisu_transcoder_init()).
// Sums the separable outer product (column basis * row basis) of each nonzero coefficient using explicit non-FMA multiply + add,
// matching basisu_idct_sse41.h bit-for-bit (under -ffp-contract=off / /fp:precise).
// Must be included at namespace scope, after <arm_neon.h>/<arm64_neon.h>, basisu.h, and basisu_idct_simd_tables.h.

// Converts 4 IDCT outputs to final weight grid indices clamp((int)(v + mean + .5f), 0, 64), packed in the low 4 bytes.
static inline uint32_t idct_weight_indices_neon(float32x4_t v, float32x4_t mean, float32x4_t half)
{
	const int32x4_t ints = vcvtq_s32_f32(vaddq_f32(vaddq_f32(v, mean), half));
	const int16x4_t s16 = vqmovn_s32(ints);
	const uint8x8_t u8 = vmin_u8(vqmovun_s16(vcombine_s16(s16, s16)), vdup_n_u8(64));
	return vget_lane_u32(vreinterpret_u32_u8(u8), 0);
}

// Accumulates rows x (num_col_groups*4) outputs in registers. Outputs floats to pDst, or if WEIGHT_INDICES, final weight grid indices
// (see idct_weight_indices_neon()) as bytes to pDst_indices. Both have a row stride of cols, and stores may extend up to 3 elements past the end of the grid.
// col_recip must be idct_div_small_recip(num_cols).
template<uint32_t NUM_ROWS, uint32_t NUM_COL_GROUPS, bool WEIGHT_INDICES>
static inline void idct_2d_neon_sum(const uint8_t* pCoeff_idx, const float* pCoeff_vals, uint32_t num_coeffs, uint32_t num_cols, uint32_t col_recip,
	float* pDst, float mean_weight, uint8_t* pDst_indices)
{
	BASIST_ASSERT(col_recip == idct_div_small_recip(num_cols));

	const float* pRow_basis = g_idct_simd_basis[NUM_ROWS];
	const float* pCol_basis = g_idct_simd_basis[num_cols];

	float32x4_t acc[NUM_ROWS][NUM_COL_GROUPS];
	for (uint32_t r = 0; r < NUM_ROWS; r++)
		for (uint32_t g = 0; g < NUM_COL_GROUPS; g++)
			acc[r][g] = vdupq_n_f32(0.0f);

	for (uint32_t i = 0; i < num_coeffs; i++)
	{
		const uint32_t u = idct_div_small(pCoeff_idx[i], col_recip), v = pCoeff_idx[i] - u * num_cols;
		const float val = pCoeff_vals[i];

		float32x4_t col_basis[NUM_COL_GROUPS];
		for (uint32_t g = 0; g < NUM_COL_GROUPS; g++)
			col_basis[g] = vld1q_f32(pCol_basis + v * 12 + g * 4);

		for (uint32_t r = 0; r < NUM_ROWS; r++)
		{
			// Explicit non-FMA multiply + add for bit-exactness with SSE 4.1 (under -ffp-contract=off / /fp:precise).
			// Hoist vdupq_n_f32 outside g loop (avoids MSVC's vmulq_n_f32 expanding to vmov_n_f32 per group).
			const float32x4_t s = vdupq_n_f32(pRow_basis[u * 12 + r] * val);
			for (uint32_t g = 0; g < NUM_COL_GROUPS; g++)
			{
				const float32x4_t prod = vmulq_f32(s, col_basis[g]);
				acc[r][g] = vaddq_f32(acc[r][g], prod);
			}
		}
	}

	// Stores past the end of each row spill into the next row, which is written afterwards.
	if (WEIGHT_INDICES)
	{
		const float32x4_t mean = vdupq_n_f32(mean_weight), half = vdupq_n_f32(.5f);

		for (uint32_t r = 0; r < NUM_ROWS; r++)
		{
			for (uint32_t g = 0; g < NUM_COL_GROUPS; g++)
			{
				idct_store_u32(pDst_indices + r * num_cols + g * 4, idct_weight_indices_neon(acc[r][g], mean, half));
			}
		}
	}
	else
	{
		for (uint32_t r = 0; r < NUM_ROWS; r++)
			for (uint32_t g = 0; g < NUM_COL_GROUPS; g++)
				vst1q_f32(pDst + r * num_cols + g * 4, acc[r][g]);
	}
}

// Calls idct_2d_neon_sum() for the grid size.
template<bool WEIGHT_INDICES>
static inline void idct_2d_neon_dispatch(const uint8_t* pCoeff_idx, const float* pCoeff_vals, uint32_t num_coeffs, uint32_t num_rows, uint32_t num_cols, uint32_t col_recip,
	float* pDst, float mean_weight, uint8_t* pDst_indices)
{
	const uint32_t num_col_groups = (num_cols + 3) >> 2;

	switch (num_rows)
	{
	case 2:
		if (num_col_groups == 1) idct_2d_neon_sum<2, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else if (num_col_groups == 2) idct_2d_neon_sum<2, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_neon_sum<2, 3, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 3:
		if (num_col_groups == 1) idct_2d_neon_sum<3, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else if (num_col_groups == 2) idct_2d_neon_sum<3, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_neon_sum<3, 3, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 4:
		if (num_col_groups == 1) idct_2d_neon_sum<4, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else if (num_col_groups == 2) idct_2d_neon_sum<4, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_neon_sum<4, 3, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 5:
		if (num_col_groups == 1) idct_2d_neon_sum<5, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else if (num_col_groups == 2) idct_2d_neon_sum<5, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_neon_sum<5, 3, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 6:
		if (num_col_groups == 1) idct_2d_neon_sum<6, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else if (num_col_groups == 2) idct_2d_neon_sum<6, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_neon_sum<6, 3, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 7:
		if (num_col_groups == 1) idct_2d_neon_sum<7, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else if (num_col_groups == 2) idct_2d_neon_sum<7, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_neon_sum<7, 3, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 8:
		if (num_col_groups == 1) idct_2d_neon_sum<8, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_neon_sum<8, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 9:
		if (num_col_groups == 1) idct_2d_neon_sum<9, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_neon_sum<9, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 10:
		if (num_col_groups == 1) idct_2d_neon_sum<10, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_neon_sum<10, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 11:
		if (num_col_groups == 1) idct_2d_neon_sum<11, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_neon_sum<11, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 12:
		if (num_col_groups == 1) idct_2d_neon_sum<12, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_neon_sum<12, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	default:
		BASIST_ASSERT(0);
		break;
	}
}

// 2D IDCT from a list of nonzero coefficients (index = x + y * num_cols, in any order).
// pDst must have room for num_rows * num_cols + 3 floats (dst_size is pDst's size in floats).
static inline void idct_2d_neon(const uint8_t* pCoeff_idx, const float* pCoeff_vals, uint32_t num_coeffs, float* pDst, uint32_t dst_size, uint32_t num_rows, uint32_t num_cols)
{
	BASIST_IDCT_SIMD_DISPATCH_HOOK(basist::cIdctSimd_Idct2D);
	BASIST_ASSERT((num_rows >= 2) && (num_rows <= 12));
	BASIST_ASSERT((num_cols >= 2) && (num_cols <= 12));
	BASIST_ASSERT((num_rows * num_cols) <= 64);
	BASIST_ASSERT((num_rows * num_cols + 3) <= dst_size);
	BASISU_NOTE_UNUSED(dst_size);

	idct_2d_neon_dispatch<false>(pCoeff_idx, pCoeff_vals, num_coeffs, num_rows, num_cols, idct_div_small_recip(num_cols), pDst, 0.0f, nullptr);
}

// 2D IDCT directly to final weight grid indices: pDst[i] = clamp((int)(mean_weight + idct[i] + .5f), 0, 64), as bytes.
static inline void idct_2d_neon_weight_indices(const uint8_t* pCoeff_idx, const float* pCoeff_vals, uint32_t num_coeffs, float mean_weight,
	uint8_t* pDst, uint32_t dst_size, uint32_t num_rows, uint32_t num_cols, uint32_t num_cols_recip)
{
	BASIST_IDCT_SIMD_DISPATCH_HOOK(basist::cIdctSimd_Idct2DWeightIndices);
	BASIST_ASSERT((num_rows >= 2) && (num_rows <= 12));
	BASIST_ASSERT((num_cols >= 2) && (num_cols <= 12));
	BASIST_ASSERT((num_rows * num_cols) <= 64);
	BASIST_ASSERT((num_rows * num_cols + 3) <= dst_size);
	BASISU_NOTE_UNUSED(dst_size);

	idct_2d_neon_dispatch<true>(pCoeff_idx, pCoeff_vals, num_coeffs, num_rows, num_cols, num_cols_recip, nullptr, mean_weight, pDst);
}

// Converts final weight grid indices [0,64] to ASTC weight ISE symbols, 16 at a time: pDst[i * dst_stride] = pQuant_tab[pIndices[i]].
// Uses AArch64 64-byte TBL (vqtbl4q_u8) + 1 select for index 64. For dst_stride != 1, scatters via temp[64] to avoid OOB on dual-plane plane_index == 1.
static inline void idct_lookup_weights_neon(const uint8_t* pIndices, uint32_t indices_size, uint32_t total, const uint8_t* pQuant_tab, uint32_t quant_tab_size,
	uint8_t* pDst, uint32_t dst_size, uint32_t dst_stride)
{
	BASIST_IDCT_SIMD_DISPATCH_HOOK(basist::cIdctSimd_LookupWeights);
	BASIST_ASSERT((total >= 4) && (total <= 64));
	BASIST_ASSERT(((total + 15) & ~15u) <= indices_size);
	BASISU_NOTE_UNUSED(indices_size);
	BASIST_ASSERT(quant_tab_size == 65);
	BASIST_ASSERT((dst_stride >= 1) && (((total - 1) * dst_stride + 1) <= dst_size));
	BASISU_NOTE_UNUSED(quant_tab_size);
	BASISU_NOTE_UNUSED(dst_size);

	// Portable across all AArch64 GCC (including 8.0-9.3 where vld1q_u8_x4 was missing), Clang, and MSVC ARM64.
	const uint8x16x4_t tab = {{ vld1q_u8(pQuant_tab), vld1q_u8(pQuant_tab + 16), vld1q_u8(pQuant_tab + 32), vld1q_u8(pQuant_tab + 48) }};
	const uint8x16_t tab64 = vdupq_n_u8(pQuant_tab[64]);
	const uint8x16_t c64 = vdupq_n_u8(64);

	uint8_t temp[64];

	for (uint32_t ofs = 0; ofs < total; ofs += 16)
	{
		const uint8x16_t vals = vld1q_u8(pIndices + ofs);
		BASIST_ASSERT(vmaxvq_u8(vals) <= 64);

		uint8x16_t res = vbslq_u8(vceqq_u8(vals, c64), tab64, vqtbl4q_u8(tab, vals));

		if (dst_stride != 1)
			vst1q_u8(temp + ofs, res);
		else if ((ofs + 16) <= total)
			vst1q_u8(pDst + ofs, res);
		else
		{
			const uint32_t num_left = total - ofs;
			uint8_t* p = pDst + ofs;

			if (num_left & 8)
			{
				vst1_u8(p, vget_low_u8(res));
				res = vextq_u8(res, res, 8);
				p += 8;
			}

			if (num_left & 4)
			{
				idct_store_u32(p, vgetq_lane_u32(vreinterpretq_u32_u8(res), 0));
				res = vextq_u8(res, res, 4);
				p += 4;
			}

			if (num_left & 2)
			{
				const uint32_t v = vgetq_lane_u32(vreinterpretq_u32_u8(res), 0);
				p[0] = (uint8_t)v;
				p[1] = (uint8_t)(v >> 8);
				res = vextq_u8(res, res, 2);
				p += 2;
			}

			if (num_left & 1)
				*p = vgetq_lane_u8(res, 0);
		}
	}

	if (dst_stride != 1)
	{
		for (uint32_t i = 0; i < total; i++)
			pDst[i * dst_stride] = temp[i];
	}
}

// Converts IDCT outputs to ASTC weight ISE symbols, 16 at a time: pDst[i * dst_stride] = pQuant_tab[clamp((int)(mean_weight + pIDCT[i] + .5f), 0, 64)].
static inline void idct_final_weights_neon(const float* pIDCT, uint32_t total, float mean_weight, const uint8_t* pQuant_tab, uint32_t quant_tab_size,
	uint8_t* pDst, uint32_t dst_size, uint32_t dst_stride)
{
	BASIST_IDCT_SIMD_DISPATCH_HOOK(basist::cIdctSimd_FinalWeights);
	BASIST_ASSERT((total >= 4) && (total <= 64));

	const float32x4_t mean = vdupq_n_f32(mean_weight), half = vdupq_n_f32(.5f);
	const uint32_t total_full_groups = total >> 2;

	float tail[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	for (uint32_t i = total_full_groups * 4; i < total; i++)
		tail[i & 3] = pIDCT[i];

	uint8_t indices[64];
	memset(indices, 0, sizeof(indices));

	for (uint32_t g = 0; g < ((total + 3) >> 2); g++)
	{
		idct_store_u32(indices + g * 4, idct_weight_indices_neon(vld1q_f32((g < total_full_groups) ? (pIDCT + g * 4) : tail), mean, half));
	}

	idct_lookup_weights_neon(indices, (uint32_t)sizeof(indices), total, pQuant_tab, quant_tab_size, pDst, dst_size, dst_stride);
}
