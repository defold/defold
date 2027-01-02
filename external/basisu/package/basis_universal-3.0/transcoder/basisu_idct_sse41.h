// basisu_idct_sse41.h
// Optional SSE 4.1 / WASM SIMD weight grid IDCT, only used if BASISD_TRANSCODER_SSE is 1 and g_transcoder_use_simd is enabled (see basisu_transcoder_init()).
// Also compiles to WASM SIMD using Emscripten's SSE intrinsic headers (-msimd128 -msse4.1).
// Sums the separable outer product (column basis * row basis) of each nonzero coefficient, which is fast because most coefficients are 0.
// Uses the same basis tables and exact sparse outer-product summation order as basisu_idct_scalar.h and basisu_idct_neon.h,
// so results are 0-ULP bit-identical to the scalar, ARM64 NEON, and WASM SIMD128 IDCTs across all IEEE-754 float32 inputs (including out-of-int32-range, Inf, and NaN).
// The IDCT only uses basic SSE operations (loads/stores, broadcasts, multiplies and adds), gated under BASISD_TRANSCODER_SSE and g_transcoder_use_simd.
// idct_final_weights_sse41() converts the IDCT's output to ASTC weight ISE symbols, with identical results to the scalar code.
// idct_2d_sse41_weight_indices() does the IDCT and the index conversion in one step, then idct_lookup_weights_sse41() finishes the conversion.
// The basis tables live in basisu_idct_simd_tables.h (shared with basisu_idct_neon.h). Must be included at namespace scope, after <smmintrin.h>,
// basisu.h (for assert and BASISU_NOTE_UNUSED), basisu_idct_simd_tables.h, and the definition of cvttps_epi32_sse41() (in basisu_transcoder.cpp).

// Converts 4 IDCT outputs to final weight grid indices clamp((int)(v + mean + .5f), 0, 64), in the low 4 bytes.
// packs_epi32 saturates to int16, packus_epi16 then clamps to [0,255], and min_epu8 clamps to [0,64].
static inline __m128i idct_weight_indices_sse41(__m128 v, __m128 mean, __m128 half)
{
	// Clamp from above to 64.0f (with 64.0f as the 1st operand so NaN stays NaN -> INT32_MIN -> 0)
	// so native SSE4.1 matches Scalar, NEON, and WASM SIMD128 even for out-of-int32-range corrupt/fuzzed streams.
#if !BASISD_TRANSCODER_WASM_SIMD
	const __m128 sum = _mm_min_ps(_mm_set1_ps(64.0f), _mm_add_ps(_mm_add_ps(v, mean), half));
	const __m128i ints = cvttps_epi32_sse41(sum);
#else
	const __m128i ints = cvttps_epi32_sse41(_mm_add_ps(_mm_add_ps(v, mean), half));
#endif
	return _mm_min_epu8(_mm_packus_epi16(_mm_packs_epi32(ints, ints), _mm_setzero_si128()), _mm_set1_epi8(64));
}

// Accumulates rows x (num_col_groups*4) outputs in registers. Outputs floats to pDst, or if WEIGHT_INDICES, final weight grid indices
// (see idct_weight_indices_sse41()) as bytes to pDst_indices. Both have a row stride of cols, and stores may extend up to 3 elements past the end of the grid.
// col_recip must be idct_div_small_recip(num_cols).
template<uint32_t NUM_ROWS, uint32_t NUM_COL_GROUPS, bool WEIGHT_INDICES>
static inline void idct_2d_sse41_sum(const uint8_t* pCoeff_idx, const float* pCoeff_vals, uint32_t num_coeffs, uint32_t num_cols, uint32_t col_recip,
	float* pDst, float mean_weight, uint8_t* pDst_indices)
{
	BASIST_ASSERT(col_recip == idct_div_small_recip(num_cols));

	const float* pRow_basis = g_idct_simd_basis[NUM_ROWS];
	const float* pCol_basis = g_idct_simd_basis[num_cols];

	__m128 acc[NUM_ROWS][NUM_COL_GROUPS];
	for (uint32_t r = 0; r < NUM_ROWS; r++)
		for (uint32_t g = 0; g < NUM_COL_GROUPS; g++)
			acc[r][g] = _mm_setzero_ps();

	for (uint32_t i = 0; i < num_coeffs; i++)
	{
		const uint32_t u = idct_div_small(pCoeff_idx[i], col_recip), v = pCoeff_idx[i] - u * num_cols;
		const float val = pCoeff_vals[i];

		__m128 col_basis[NUM_COL_GROUPS];
		for (uint32_t g = 0; g < NUM_COL_GROUPS; g++)
			col_basis[g] = _mm_loadu_ps(pCol_basis + v * 12 + g * 4);

		for (uint32_t r = 0; r < NUM_ROWS; r++)
		{
			const __m128 s = _mm_set1_ps(pRow_basis[u * 12 + r] * val);
			for (uint32_t g = 0; g < NUM_COL_GROUPS; g++)
				acc[r][g] = _mm_add_ps(acc[r][g], _mm_mul_ps(s, col_basis[g]));
		}
	}

	// Stores past the end of each row spill into the next row, which is written afterwards.
	if (WEIGHT_INDICES)
	{
		const __m128 mean = _mm_set1_ps(mean_weight), half = _mm_set1_ps(.5f);

		for (uint32_t r = 0; r < NUM_ROWS; r++)
		{
			for (uint32_t g = 0; g < NUM_COL_GROUPS; g++)
			{
				idct_store_u32(pDst_indices + r * num_cols + g * 4, (uint32_t)_mm_cvtsi128_si32(idct_weight_indices_sse41(acc[r][g], mean, half)));
			}
		}
	}
	else
	{
		for (uint32_t r = 0; r < NUM_ROWS; r++)
			for (uint32_t g = 0; g < NUM_COL_GROUPS; g++)
				_mm_storeu_ps(pDst + r * num_cols + g * 4, acc[r][g]);
	}
}

// Calls idct_2d_sse41_sum() for the grid size.
template<bool WEIGHT_INDICES>
static inline void idct_2d_sse41_dispatch(const uint8_t* pCoeff_idx, const float* pCoeff_vals, uint32_t num_coeffs, uint32_t num_rows, uint32_t num_cols, uint32_t col_recip,
	float* pDst, float mean_weight, uint8_t* pDst_indices)
{
	const uint32_t num_col_groups = (num_cols + 3) >> 2;

	switch (num_rows)
	{
	case 2:
		if (num_col_groups == 1) idct_2d_sse41_sum<2, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else if (num_col_groups == 2) idct_2d_sse41_sum<2, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_sse41_sum<2, 3, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 3:
		if (num_col_groups == 1) idct_2d_sse41_sum<3, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else if (num_col_groups == 2) idct_2d_sse41_sum<3, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_sse41_sum<3, 3, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 4:
		if (num_col_groups == 1) idct_2d_sse41_sum<4, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else if (num_col_groups == 2) idct_2d_sse41_sum<4, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_sse41_sum<4, 3, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 5:
		if (num_col_groups == 1) idct_2d_sse41_sum<5, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else if (num_col_groups == 2) idct_2d_sse41_sum<5, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_sse41_sum<5, 3, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 6:
		if (num_col_groups == 1) idct_2d_sse41_sum<6, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else if (num_col_groups == 2) idct_2d_sse41_sum<6, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_sse41_sum<6, 3, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 7:
		if (num_col_groups == 1) idct_2d_sse41_sum<7, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else if (num_col_groups == 2) idct_2d_sse41_sum<7, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_sse41_sum<7, 3, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 8:
		if (num_col_groups == 1) idct_2d_sse41_sum<8, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_sse41_sum<8, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 9:
		if (num_col_groups == 1) idct_2d_sse41_sum<9, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_sse41_sum<9, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 10:
		if (num_col_groups == 1) idct_2d_sse41_sum<10, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_sse41_sum<10, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 11:
		if (num_col_groups == 1) idct_2d_sse41_sum<11, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_sse41_sum<11, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	case 12:
		if (num_col_groups == 1) idct_2d_sse41_sum<12, 1, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		else idct_2d_sse41_sum<12, 2, WEIGHT_INDICES>(pCoeff_idx, pCoeff_vals, num_coeffs, num_cols, col_recip, pDst, mean_weight, pDst_indices);
		break;
	default:
		BASIST_ASSERT(0);
		break;
	}
}

// 2D IDCT from a list of nonzero coefficients (index = x + y * num_cols, in any order).
// pDst must have room for num_rows * num_cols + 3 floats (dst_size is pDst's size in floats).
static inline void idct_2d_sse41(const uint8_t* pCoeff_idx, const float* pCoeff_vals, uint32_t num_coeffs, float* pDst, uint32_t dst_size, uint32_t num_rows, uint32_t num_cols)
{
	BASIST_IDCT_SIMD_DISPATCH_HOOK(basist::cIdctSimd_Idct2D);
	BASIST_ASSERT((num_rows >= 2) && (num_rows <= 12));
	BASIST_ASSERT((num_cols >= 2) && (num_cols <= 12));
	BASIST_ASSERT((num_rows * num_cols) <= 64);
	BASIST_ASSERT((num_rows * num_cols + 3) <= dst_size);
	BASISU_NOTE_UNUSED(dst_size);

	idct_2d_sse41_dispatch<false>(pCoeff_idx, pCoeff_vals, num_coeffs, num_rows, num_cols, idct_div_small_recip(num_cols), pDst, 0.0f, nullptr);
}

// 2D IDCT directly to final weight grid indices: pDst[i] = clamp((int)(mean_weight + idct[i] + .5f), 0, 64), as bytes.
// Identical results to idct_2d_sse41() followed by the index conversion in idct_final_weights_sse41() (same float operations, in the same order).
// pDst must have room for num_rows * num_cols + 3 bytes (dst_size is pDst's size in bytes). num_cols_recip must be idct_div_small_recip(num_cols)
// (passed in because the caller already has it, avoiding a divide per call).
static inline void idct_2d_sse41_weight_indices(const uint8_t* pCoeff_idx, const float* pCoeff_vals, uint32_t num_coeffs, float mean_weight,
	uint8_t* pDst, uint32_t dst_size, uint32_t num_rows, uint32_t num_cols, uint32_t num_cols_recip)
{
	BASIST_IDCT_SIMD_DISPATCH_HOOK(basist::cIdctSimd_Idct2DWeightIndices);
	BASIST_ASSERT((num_rows >= 2) && (num_rows <= 12));
	BASIST_ASSERT((num_cols >= 2) && (num_cols <= 12));
	BASIST_ASSERT((num_rows * num_cols) <= 64);
	BASIST_ASSERT((num_rows * num_cols + 3) <= dst_size);
	BASISU_NOTE_UNUSED(dst_size);

	idct_2d_sse41_dispatch<true>(pCoeff_idx, pCoeff_vals, num_coeffs, num_rows, num_cols, num_cols_recip, nullptr, mean_weight, pDst);
}

// Converts final weight grid indices [0,64] to ASTC weight ISE symbols, 16 at a time: pDst[i * dst_stride] = pQuant_tab[pIndices[i]]
// pQuant_tab must have 65 entries. Reads whole 16 byte chunks: pIndices must have (total + 15) & ~15 readable, initialized bytes (indices_size is
// its size in bytes). The results for the bytes past total are discarded, but they must also be valid indices <= 64 (e.g. zero padding), which
// debug builds check. This avoids a partial chunk copy, which is slow (a store forwarding stall). Only writes total bytes to pDst (dst_size is
// pDst's size in bytes).
static inline void idct_lookup_weights_sse41(const uint8_t* pIndices, uint32_t indices_size, uint32_t total, const uint8_t* pQuant_tab, uint32_t quant_tab_size,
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

	const __m128i tab0 = _mm_loadu_si128((const __m128i*)(pQuant_tab + 0));
	const __m128i tab1 = _mm_loadu_si128((const __m128i*)(pQuant_tab + 16));
	const __m128i tab2 = _mm_loadu_si128((const __m128i*)(pQuant_tab + 32));
	const __m128i tab3 = _mm_loadu_si128((const __m128i*)(pQuant_tab + 48));
	const __m128i tab64 = _mm_set1_epi8((char)pQuant_tab[64]);

	uint8_t temp[64];

	for (uint32_t ofs = 0; ofs < total; ofs += 16)
	{
		const __m128i vals = _mm_loadu_si128((const __m128i*)(pIndices + ofs));

		// All indices must be <= 64 (unsigned)
		BASIST_ASSERT(_mm_movemask_epi8(_mm_cmpeq_epi8(_mm_min_epu8(vals, _mm_set1_epi8(64)), vals)) == 0xFFFF);

		// 65 entry byte table lookup: shuffle_epi8 only uses the low 4 bits of each index (bit 7 is always clear here)
		const __m128i hi = _mm_and_si128(_mm_srli_epi16(vals, 4), _mm_set1_epi8(15));

		__m128i res = _mm_and_si128(_mm_cmpeq_epi8(hi, _mm_setzero_si128()), _mm_shuffle_epi8(tab0, vals));
		res = _mm_or_si128(res, _mm_and_si128(_mm_cmpeq_epi8(hi, _mm_set1_epi8(1)), _mm_shuffle_epi8(tab1, vals)));
		res = _mm_or_si128(res, _mm_and_si128(_mm_cmpeq_epi8(hi, _mm_set1_epi8(2)), _mm_shuffle_epi8(tab2, vals)));
		res = _mm_or_si128(res, _mm_and_si128(_mm_cmpeq_epi8(hi, _mm_set1_epi8(3)), _mm_shuffle_epi8(tab3, vals)));
		res = _mm_or_si128(res, _mm_and_si128(_mm_cmpeq_epi8(hi, _mm_set1_epi8(4)), tab64));

		if (dst_stride != 1)
			_mm_storeu_si128((__m128i*)(temp + ofs), res);
		else if ((ofs + 16) <= total)
			_mm_storeu_si128((__m128i*)(pDst + ofs), res);
		else
		{
			// Partial final chunk: write exactly total - ofs bytes from the register in 8/4/2/1 byte pieces, shifting the written lanes out.
			// (A byte loop here becomes a variable size memcpy() call.)
			const uint32_t num_left = total - ofs;
			uint8_t* p = pDst + ofs;

			if (num_left & 8)
			{
				_mm_storel_epi64((__m128i*)p, res);
				res = _mm_srli_si128(res, 8);
				p += 8;
			}

			if (num_left & 4)
			{
				idct_store_u32(p, (uint32_t)_mm_cvtsi128_si32(res));
				res = _mm_srli_si128(res, 4);
				p += 4;
			}

			if (num_left & 2)
			{
				const uint32_t v = (uint32_t)_mm_cvtsi128_si32(res);
				p[0] = (uint8_t)v;
				p[1] = (uint8_t)(v >> 8);
				res = _mm_srli_si128(res, 2);
				p += 2;
			}

			if (num_left & 1)
				*p = (uint8_t)_mm_cvtsi128_si32(res);
		}
	}

	if (dst_stride != 1)
	{
		for (uint32_t i = 0; i < total; i++)
			pDst[i * dst_stride] = temp[i];
	}
}

// Converts IDCT outputs to ASTC weight ISE symbols, 16 at a time: pDst[i * dst_stride] = pQuant_tab[clamp((int)(mean_weight + pIDCT[i] + .5f), 0, 64)]
// Identical results to the scalar code in decode_block_weights(), as long as the scalar code uses SSE float math (not x87 extended precision).
// pQuant_tab must have 65 entries. Only reads total floats from pIDCT, and only writes total bytes to pDst (dst_size is pDst's size in bytes).
static inline void idct_final_weights_sse41(const float* pIDCT, uint32_t total, float mean_weight, const uint8_t* pQuant_tab, uint32_t quant_tab_size,
	uint8_t* pDst, uint32_t dst_size, uint32_t dst_stride)
{
	BASIST_IDCT_SIMD_DISPATCH_HOOK(basist::cIdctSimd_FinalWeights);
	BASIST_ASSERT((total >= 4) && (total <= 64));

	const __m128 mean = _mm_set1_ps(mean_weight), half = _mm_set1_ps(.5f);
	const uint32_t total_full_groups = total >> 2;

	// Final partial group of 4 floats, if any, padded with 0's (so no floats past total are read)
	float tail[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	for (uint32_t i = total_full_groups * 4; i < total; i++)
		tail[i & 3] = pIDCT[i];

	// Zeroed, because idct_lookup_weights_sse41() reads whole 16 byte chunks
	uint8_t indices[64];
	memset(indices, 0, sizeof(indices));

	for (uint32_t g = 0; g < ((total + 3) >> 2); g++)
	{
		idct_store_u32(indices + g * 4, (uint32_t)_mm_cvtsi128_si32(idct_weight_indices_sse41(_mm_loadu_ps((g < total_full_groups) ? (pIDCT + g * 4) : tail), mean, half)));
	}

	idct_lookup_weights_sse41(indices, (uint32_t)sizeof(indices), total, pQuant_tab, quant_tab_size, pDst, dst_size, dst_stride);
}
