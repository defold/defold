// basisu_idct_scalar.h
// Pure-scalar sparse outer-product XUASTC LDR weight-grid IDCT, bit-for-bit identical to basisu_idct_sse41.h and basisu_idct_neon.h
// (under IEEE-754 binary32 RNE with FP contraction disabled: -ffp-contract=off / /fp:precise).
// Must be included at namespace scope, after basisu.h and basisu_idct_simd_tables.h.

// Exact match with idct_weight_indices_sse41() / idct_weight_indices_neon() for all inputs with (v + mean_weight) + 0.5f
// in [-2^31, 2^31) (the contract of cvttps_epi32_sse41()): computes clamp((int)((v + mean_weight) + 0.5f), 0, 64).
// Clamping in float before converting to int also keeps the scalar conversion UB-free on any out-of-range or NaN input.
static inline uint32_t idct_weight_index_scalar(float v, float mean_weight)
{
	float t = (v + mean_weight) + 0.5f;
	t = (t > 0.0f) ? t : 0.0f;
	t = (t < 64.0f) ? t : 64.0f;
	return (uint32_t)(int)t;
}

template<bool LOOKUP_QUANT>
static inline uint8_t idct_emit_weight_scalar(float v, float mean_weight, const uint8_t* pQuant_tab)
{
	const uint32_t idx = idct_weight_index_scalar(v, mean_weight);
	if constexpr (LOOKUP_QUANT)
		return pQuant_tab[idx];
	else
	{
		BASISU_NOTE_UNUSED(pQuant_tab);
		return (uint8_t)idx;
	}
}

// 2D IDCT from a list of nonzero coefficients (index = x + y * num_cols, in decode order) to raw floats.
// Bit-for-bit identical to idct_2d_sse41() / idct_2d_neon() (including +0.0f canonicalization — never emits -0.0f).
// Supports all num_rows, num_cols in [2, 12] (up to 12*12 = 144 elements) and writes exactly num_rows * num_cols floats.
static inline void idct_2d_scalar(const uint8_t* pCoeff_idx, const float* pCoeff_vals, uint32_t num_coeffs,
	float* pDst, uint32_t dst_size, uint32_t num_rows, uint32_t num_cols)
{
	BASIST_ASSERT((num_rows >= 2) && (num_rows <= 12));
	BASIST_ASSERT((num_cols >= 2) && (num_cols <= 12));
	BASIST_ASSERT((num_rows * num_cols) <= dst_size);
	BASIST_ASSERT(num_coeffs <= 144);
	BASISU_NOTE_UNUSED(dst_size);

	const uint32_t total = num_rows * num_cols;
	if (num_coeffs == 0)
	{
		memset(pDst, 0, total * sizeof(float));
		return;
	}

	const float* pRow_basis = g_idct_simd_basis[num_rows];
	const float* pCol_basis = g_idct_simd_basis[num_cols];
	const uint32_t col_recip = idct_div_small_recip(num_cols);

	if (num_coeffs == 1)
	{
		BASIST_ASSERT(pCoeff_idx[0] < total);
		const uint32_t u = idct_div_small(pCoeff_idx[0], col_recip);
		const uint32_t v = pCoeff_idx[0] - u * num_cols;
		const float val = pCoeff_vals[0];
		const float* pRow = pRow_basis + u * 12;
		const float* pCol = pCol_basis + v * 12;

		for (uint32_t r = 0; r < num_rows; r++, pDst += num_cols)
		{
			const float s = pRow[r] * val;
			for (uint32_t c = 0; c < num_cols; c++)
				pDst[c] = 0.0f + (s * pCol[c]);
		}
		return;
	}

	const float* row_ptrs[144];
	const float* col_ptrs[144];
	for (uint32_t i = 0; i < num_coeffs; i++)
	{
		BASIST_ASSERT(pCoeff_idx[i] < total);
		const uint32_t u = idct_div_small(pCoeff_idx[i], col_recip);
		const uint32_t v = pCoeff_idx[i] - u * num_cols;
		row_ptrs[i] = pRow_basis + u * 12;
		col_ptrs[i] = pCol_basis + v * 12;
	}

	const float* pRow0 = row_ptrs[0];
	const float* pCol0 = col_ptrs[0];
	const float val0 = pCoeff_vals[0];

	for (uint32_t r = 0; r < num_rows; r++, pDst += num_cols)
	{
		float acc[12];
		const float s0 = pRow0[r] * val0;
		for (uint32_t c = 0; c < num_cols; c++)
			acc[c] = 0.0f + (s0 * pCol0[c]);

		for (uint32_t i = 1; i < num_coeffs; i++)
		{
			const float s = row_ptrs[i][r] * pCoeff_vals[i];
			const float* pCol = col_ptrs[i];
			for (uint32_t c = 0; c < num_cols; c++)
				acc[c] = acc[c] + (s * pCol[c]);
		}

		for (uint32_t c = 0; c < num_cols; c++)
			pDst[c] = acc[c];
	}
}

// Compile-time NUM_COLS fused IDCT + quant-table lookup (or direct weight-index output when LOOKUP_QUANT is false).
// Row-outer loop keeps acc[NUM_COLS] (<= 12 floats) completely in registers with zero stack accumulator traffic.
// For NUM_COLS <= 4, processes 2 rows per iteration (<= 8 accumulators) to halve column-basis loads and loop overhead.
template<uint32_t NUM_COLS, bool TWO_ROWS, bool LOOKUP_QUANT>
static inline void idct_2d_scalar_sum_cols(
	const float* const* pRow_ptrs, const float* const* pCol_ptrs, const float* pCoeff_vals, uint32_t num_coeffs,
	float mean_weight, uint32_t num_rows, const uint8_t* pQuant_tab, uint8_t* pDst, uint32_t dst_stride)
{
	BASIST_ASSERT(num_coeffs >= 1);

	const float* pRow0 = pRow_ptrs[0];
	const float* pCol0 = pCol_ptrs[0];
	const float val0 = pCoeff_vals[0];

	uint32_t dst_ofs = 0;
	uint32_t r = 0;
	if constexpr (TWO_ROWS)
	{
		for (; (r + 1) < num_rows; r += 2)
		{
			float acc0[NUM_COLS];
			float acc1[NUM_COLS];

			const float s0_0 = pRow0[r] * val0;
			const float s0_1 = pRow0[r + 1] * val0;
			for (uint32_t c = 0; c < NUM_COLS; c++)
			{
				const float cb = pCol0[c];
				acc0[c] = s0_0 * cb;
				acc1[c] = s0_1 * cb;
			}

			for (uint32_t i = 1; i < num_coeffs; i++)
			{
				const float val = pCoeff_vals[i];
				const float* pR = pRow_ptrs[i];
				const float s0 = pR[r] * val;
				const float s1 = pR[r + 1] * val;
				const float* pCol = pCol_ptrs[i];

				for (uint32_t c = 0; c < NUM_COLS; c++)
				{
					const float cb = pCol[c];
					acc0[c] = acc0[c] + (s0 * cb);
					acc1[c] = acc1[c] + (s1 * cb);
				}
			}

			if (dst_stride == 1)
			{
				for (uint32_t c = 0; c < NUM_COLS; c++)
					pDst[dst_ofs + c] = idct_emit_weight_scalar<LOOKUP_QUANT>(acc0[c], mean_weight, pQuant_tab);
				dst_ofs += NUM_COLS;
				for (uint32_t c = 0; c < NUM_COLS; c++)
					pDst[dst_ofs + c] = idct_emit_weight_scalar<LOOKUP_QUANT>(acc1[c], mean_weight, pQuant_tab);
				dst_ofs += NUM_COLS;
			}
			else
			{
				for (uint32_t c = 0; c < NUM_COLS; c++, dst_ofs += dst_stride)
					pDst[dst_ofs] = idct_emit_weight_scalar<LOOKUP_QUANT>(acc0[c], mean_weight, pQuant_tab);
				for (uint32_t c = 0; c < NUM_COLS; c++, dst_ofs += dst_stride)
					pDst[dst_ofs] = idct_emit_weight_scalar<LOOKUP_QUANT>(acc1[c], mean_weight, pQuant_tab);
			}
		}
	}

	for (; r < num_rows; r++)
	{
		float acc[NUM_COLS];

		const float s0 = pRow0[r] * val0;
		for (uint32_t c = 0; c < NUM_COLS; c++)
			acc[c] = s0 * pCol0[c];

		for (uint32_t i = 1; i < num_coeffs; i++)
		{
			const float s = pRow_ptrs[i][r] * pCoeff_vals[i];
			const float* pCol = pCol_ptrs[i];

			for (uint32_t c = 0; c < NUM_COLS; c++)
				acc[c] = acc[c] + (s * pCol[c]);
		}

		if (dst_stride == 1)
		{
			for (uint32_t c = 0; c < NUM_COLS; c++)
				pDst[dst_ofs + c] = idct_emit_weight_scalar<LOOKUP_QUANT>(acc[c], mean_weight, pQuant_tab);
			dst_ofs += NUM_COLS;
		}
		else
		{
			for (uint32_t c = 0; c < NUM_COLS; c++, dst_ofs += dst_stride)
				pDst[dst_ofs] = idct_emit_weight_scalar<LOOKUP_QUANT>(acc[c], mean_weight, pQuant_tab);
		}
	}
}

template<bool LOOKUP_QUANT>
static inline void idct_2d_scalar_fused_ptrs(
	const float* const* pRow_ptrs, const float* const* pCol_ptrs, const float* pCoeff_vals, uint32_t num_coeffs,
	float mean_weight, uint32_t num_rows, uint32_t num_cols, const uint8_t* pQuant_tab, uint8_t* pDst, uint32_t dst_stride)
{
	BASIST_ASSERT((num_rows >= 2) && (num_rows <= 12));
	BASIST_ASSERT((num_cols >= 2) && (num_cols <= 12));
	BASIST_ASSERT(dst_stride >= 1);

	const uint32_t total = num_rows * num_cols;
	if (num_coeffs == 0)
	{
		const uint8_t sym = idct_emit_weight_scalar<LOOKUP_QUANT>(0.0f, mean_weight, pQuant_tab);
		if (dst_stride == 1)
			memset(pDst, sym, total);
		else
		{
			for (uint32_t i = 0; i < total; i++)
				pDst[i * dst_stride] = sym;
		}
		return;
	}

	if (num_coeffs == 1)
	{
		const float* pRow = pRow_ptrs[0];
		const float* pCol = pCol_ptrs[0];
		const float val = pCoeff_vals[0];

		if (dst_stride == 1)
		{
			for (uint32_t r = 0; r < num_rows; r++, pDst += num_cols)
			{
				const float s = pRow[r] * val;
				for (uint32_t c = 0; c < num_cols; c++)
					pDst[c] = idct_emit_weight_scalar<LOOKUP_QUANT>(s * pCol[c], mean_weight, pQuant_tab);
			}
		}
		else
		{
			uint32_t dst_ofs = 0;
			for (uint32_t r = 0; r < num_rows; r++)
			{
				const float s = pRow[r] * val;
				for (uint32_t c = 0; c < num_cols; c++, dst_ofs += dst_stride)
					pDst[dst_ofs] = idct_emit_weight_scalar<LOOKUP_QUANT>(s * pCol[c], mean_weight, pQuant_tab);
			}
		}
		return;
	}

	if (num_coeffs == 2)
	{
		const float* pRow0 = pRow_ptrs[0];
		const float* pCol0 = pCol_ptrs[0];
		const float val0 = pCoeff_vals[0];
		const float* pRow1 = pRow_ptrs[1];
		const float* pCol1 = pCol_ptrs[1];
		const float val1 = pCoeff_vals[1];

		if (dst_stride == 1)
		{
			for (uint32_t r = 0; r < num_rows; r++, pDst += num_cols)
			{
				const float s0 = pRow0[r] * val0;
				const float s1 = pRow1[r] * val1;
				for (uint32_t c = 0; c < num_cols; c++)
					pDst[c] = idct_emit_weight_scalar<LOOKUP_QUANT>((s0 * pCol0[c]) + (s1 * pCol1[c]), mean_weight, pQuant_tab);
			}
		}
		else
		{
			uint32_t dst_ofs = 0;
			for (uint32_t r = 0; r < num_rows; r++)
			{
				const float s0 = pRow0[r] * val0;
				const float s1 = pRow1[r] * val1;
				for (uint32_t c = 0; c < num_cols; c++, dst_ofs += dst_stride)
					pDst[dst_ofs] = idct_emit_weight_scalar<LOOKUP_QUANT>((s0 * pCol0[c]) + (s1 * pCol1[c]), mean_weight, pQuant_tab);
			}
		}
		return;
	}

	switch (num_cols)
	{
	case 2: idct_2d_scalar_sum_cols<2, true, LOOKUP_QUANT>(pRow_ptrs, pCol_ptrs, pCoeff_vals, num_coeffs, mean_weight, num_rows, pQuant_tab, pDst, dst_stride); break;
	case 3: idct_2d_scalar_sum_cols<3, true, LOOKUP_QUANT>(pRow_ptrs, pCol_ptrs, pCoeff_vals, num_coeffs, mean_weight, num_rows, pQuant_tab, pDst, dst_stride); break;
	case 4: idct_2d_scalar_sum_cols<4, true, LOOKUP_QUANT>(pRow_ptrs, pCol_ptrs, pCoeff_vals, num_coeffs, mean_weight, num_rows, pQuant_tab, pDst, dst_stride); break;
	case 5: idct_2d_scalar_sum_cols<5, false, LOOKUP_QUANT>(pRow_ptrs, pCol_ptrs, pCoeff_vals, num_coeffs, mean_weight, num_rows, pQuant_tab, pDst, dst_stride); break;
	case 6: idct_2d_scalar_sum_cols<6, false, LOOKUP_QUANT>(pRow_ptrs, pCol_ptrs, pCoeff_vals, num_coeffs, mean_weight, num_rows, pQuant_tab, pDst, dst_stride); break;
	case 7: idct_2d_scalar_sum_cols<7, false, LOOKUP_QUANT>(pRow_ptrs, pCol_ptrs, pCoeff_vals, num_coeffs, mean_weight, num_rows, pQuant_tab, pDst, dst_stride); break;
	case 8: idct_2d_scalar_sum_cols<8, false, LOOKUP_QUANT>(pRow_ptrs, pCol_ptrs, pCoeff_vals, num_coeffs, mean_weight, num_rows, pQuant_tab, pDst, dst_stride); break;
	case 9: idct_2d_scalar_sum_cols<9, false, LOOKUP_QUANT>(pRow_ptrs, pCol_ptrs, pCoeff_vals, num_coeffs, mean_weight, num_rows, pQuant_tab, pDst, dst_stride); break;
	case 10: idct_2d_scalar_sum_cols<10, false, LOOKUP_QUANT>(pRow_ptrs, pCol_ptrs, pCoeff_vals, num_coeffs, mean_weight, num_rows, pQuant_tab, pDst, dst_stride); break;
	case 11: idct_2d_scalar_sum_cols<11, false, LOOKUP_QUANT>(pRow_ptrs, pCol_ptrs, pCoeff_vals, num_coeffs, mean_weight, num_rows, pQuant_tab, pDst, dst_stride); break;
	default: idct_2d_scalar_sum_cols<12, false, LOOKUP_QUANT>(pRow_ptrs, pCol_ptrs, pCoeff_vals, num_coeffs, mean_weight, num_rows, pQuant_tab, pDst, dst_stride); break;
	}
}

// 2D IDCT directly to final weight grid indices [0, 64] as bytes, matching idct_2d_sse41_weight_indices() / idct_2d_neon_weight_indices() bit-for-bit.
// Writes exactly num_rows * num_cols bytes (no +3 byte spill).
static inline void idct_2d_scalar_weight_indices(const uint8_t* pCoeff_idx, const float* pCoeff_vals, uint32_t num_coeffs, float mean_weight,
	uint8_t* pDst, uint32_t dst_size, uint32_t num_rows, uint32_t num_cols, uint32_t num_cols_recip)
{
	const uint32_t total = num_rows * num_cols;
	BASIST_ASSERT((num_rows >= 2) && (num_rows <= 12));
	BASIST_ASSERT((num_cols >= 2) && (num_cols <= 12));
	BASIST_ASSERT(total <= dst_size);
	BASIST_ASSERT(num_coeffs <= 144);
	BASIST_ASSERT(num_cols_recip == idct_div_small_recip(num_cols));
	BASISU_NOTE_UNUSED(dst_size);
	BASISU_NOTE_UNUSED(total);

	const float* pRow_basis = g_idct_simd_basis[num_rows];
	const float* pCol_basis = g_idct_simd_basis[num_cols];

	const float* row_ptrs[144];
	const float* col_ptrs[144];
	for (uint32_t i = 0; i < num_coeffs; i++)
	{
		BASIST_ASSERT(pCoeff_idx[i] < total);
		const uint32_t u = idct_div_small(pCoeff_idx[i], num_cols_recip);
		const uint32_t v = pCoeff_idx[i] - u * num_cols;
		row_ptrs[i] = pRow_basis + u * 12;
		col_ptrs[i] = pCol_basis + v * 12;
	}

	idct_2d_scalar_fused_ptrs<false>(row_ptrs, col_ptrs, pCoeff_vals, num_coeffs, mean_weight, num_rows, num_cols, nullptr, pDst, 1);
}
