// basisu_deblock.inl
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
// Shared scanline + rolling-row / banded SIMD driver for XUASTC LDR / ASTC LDR software deblocking.
// Included ONCE from basisu_transcoder.cpp inside namespace basist under
// #if BASISD_SUPPORT_XUASTC && BASISD_TRANSCODER_SIMD && !BASISD_IS_BIG_ENDIAN,
// dispatched at runtime via get_deblock_simd_backend().
//
// Includes one ISA-specific row-kernel implementation:
//   - basisu_deblock_sse41.inl (SSE 4.1 & WASM SIMD128)
//   - basisu_deblock_neon.inl  (AArch64 NEON)
//
// Exact integer reciprocal arithmetic (verified bit-exact for all sums [0..765] and [0..1530]):
//   - Edge 3-tap:   (a + b + c + 1) / 3 == ((a + b + c) * 10923 + 16384) >> 15
//   - Corner 5-tap: min(255, (int)((float)(hl + 2*hc + hr + vu + vd) * (1.0f / 6.0f) + 0.5f))
//                   == (S + 3) / 6 == ((S * 5462) + 16384) >> 15
// In-place rolling 2-row buffer when &src_img == &target_img:
//   - Eliminates full-image temporary allocation and all interior pixel copies.
//   - Banded multi-threaded in-place snapshots only the 2 * (num_bands - 1) inter-band halo rows
//     plus per-band 2-row scratch in one combined heap buffer (zero scratch on worker stacks)
//     so every band writes strictly disjoint rows with zero data races.

#ifndef BASISD_DEBLOCK_NOINLINE
#if defined(_MSC_VER)
#define BASISD_DEBLOCK_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define BASISD_DEBLOCK_NOINLINE __attribute__((noinline))
#else
#define BASISD_DEBLOCK_NOINLINE
#endif
#endif

#ifndef BASIST_DEBLOCK_SIMD_DISPATCH_HOOK
#define BASIST_DEBLOCK_SIMD_DISPATCH_HOOK(is_banded, is_inplace) ((void)0)
#endif

#ifndef BASIST_DEBLOCK_ROW_SIMD_DISPATCH_HOOK
#define BASIST_DEBLOCK_ROW_SIMD_DISPATCH_HOOK(is_vert) ((void)0)
#endif

	static_assert(sizeof(color32) == 4U, "basisu_deblock.inl requires sizeof(color32) == 4");

	static BASISU_FORCE_INLINE void deblock_avg3_scalar_simd(
		const uint8_t* pA, const uint8_t* pB, const uint8_t* pC, uint8_t* pOut)
	{
		// Exact for all sums in [0, 765]: ((s + 1) / 3) == ((s * 10923 + 16384) >> 15), zero integer division.
		pOut[0] = (uint8_t)((((uint32_t)pA[0] + (uint32_t)pB[0] + (uint32_t)pC[0]) * 10923U + 16384U) >> 15);
		pOut[1] = (uint8_t)((((uint32_t)pA[1] + (uint32_t)pB[1] + (uint32_t)pC[1]) * 10923U + 16384U) >> 15);
		pOut[2] = (uint8_t)((((uint32_t)pA[2] + (uint32_t)pB[2] + (uint32_t)pC[2]) * 10923U + 16384U) >> 15);
		pOut[3] = (uint8_t)((((uint32_t)pA[3] + (uint32_t)pB[3] + (uint32_t)pC[3]) * 10923U + 16384U) >> 15);
	}

	static BASISU_FORCE_INLINE void deblock_corner_clamped_simd(
		const uint8_t* pRowU, const uint8_t* pRowC, const uint8_t* pRowD,
		uint8_t* pDst, uint32_t x, uint32_t W)
	{
		const size_t off_l = (size_t)((x > 0U) ? (x - 1U) : 0U) * 4U;
		const size_t off_c = (size_t)x * 4U;
		const size_t off_r = (size_t)((x + 1U < W) ? (x + 1U) : (W - 1U)) * 4U;

		const uint8_t* pHL = pRowC + off_l;
		const uint8_t* pHC = pRowC + off_c;
		const uint8_t* pHR = pRowC + off_r;
		const uint8_t* pVU = pRowU + off_c;
		const uint8_t* pVD = pRowD + off_c;
		uint8_t* pOut = pDst + off_c;

		// Exact for all sums in [0, 1530]: ((S + 3) / 6) == ((S * 5462 + 16384) >> 15), zero integer division.
		pOut[0] = (uint8_t)((((uint32_t)pHL[0] + 2U * (uint32_t)pHC[0] + (uint32_t)pHR[0] + (uint32_t)pVU[0] + (uint32_t)pVD[0]) * 5462U + 16384U) >> 15);
		pOut[1] = (uint8_t)((((uint32_t)pHL[1] + 2U * (uint32_t)pHC[1] + (uint32_t)pHR[1] + (uint32_t)pVU[1] + (uint32_t)pVD[1]) * 5462U + 16384U) >> 15);
		pOut[2] = (uint8_t)((((uint32_t)pHL[2] + 2U * (uint32_t)pHC[2] + (uint32_t)pHR[2] + (uint32_t)pVU[2] + (uint32_t)pVD[2]) * 5462U + 16384U) >> 15);
		pOut[3] = (uint8_t)((((uint32_t)pHL[3] + 2U * (uint32_t)pHC[3] + (uint32_t)pHR[3] + (uint32_t)pVU[3] + (uint32_t)pVD[3]) * 5462U + 16384U) >> 15);
	}

#if BASISD_TRANSCODER_SSE
#include "basisu_deblock_sse41.inl"
#elif BASISD_TRANSCODER_NEON
#include "basisu_deblock_neon.inl"
#endif

	// In-place band filter over block rows [by_begin, by_end) using 2-row scratch buffers pTmp0/pTmp1 (each W * 4 bytes).
	// pTopHalo: original row (by_begin * fbh - 1) if by_begin > 0, else original row 0.
	// pBotHalo: original row (by_end * fbh) if by_end * fbh < H, else nullptr.
	static void deblock_band_inplace_simd(
		uint32_t fbw, uint32_t fbh,
		uint8_t* pImg, uint32_t W, uint32_t H,
		uint32_t by_begin, uint32_t by_end,
		const uint8_t* pTopHalo, const uint8_t* pBotHalo,
		uint8_t* pTmp0, uint8_t* pTmp1)
	{
		BASIST_ASSERT((fbw >= 3U) && (fbh >= 3U));
		BASIST_ASSERT((W > 0U) && (H > 0U));
		BASIST_ASSERT(by_begin < by_end);

		const size_t row_bytes = (size_t)W * 4U;
		const uint64_t y_band_start64 = (uint64_t)by_begin * (uint64_t)fbh;
		if (y_band_start64 >= (uint64_t)H)
			return;
		const uint32_t y_band_start = (uint32_t)y_band_start64;
		const uint64_t y_band_end64 = (uint64_t)by_end * (uint64_t)fbh;
		const uint32_t y_band_end = (y_band_end64 < (uint64_t)H) ? (uint32_t)y_band_end64 : H;

		// Filter the band's first row (ly == 0 of by_begin).
		// Row (y_band_start + 1) has ly == 1 < fbh - 1 (interior), so overwriting row y_band_start immediately is safe.
		{
			uint8_t* pRowC = pImg + (size_t)y_band_start * row_bytes;
			const uint8_t* pRowD = (y_band_start + 1U < H) ? (pRowC + row_bytes) : pRowC;
			deblock_horiz_seam_row_simd(pTopHalo, pRowC, pRowD, pTmp0, W, fbw);
			memcpy(pRowC, pTmp0, row_bytes);
		}

		for (uint32_t by = by_begin; by < by_end; by++)
		{
			const uint64_t y_top64 = (uint64_t)by * (uint64_t)fbh;
			if (y_top64 >= (uint64_t)H)
				break;
			const uint32_t y_top = (uint32_t)y_top64;

			if ((fbh - 1U) >= (H - y_top))
			{
				// Partial last block row: all remaining scanlines [y_top + 1, H - 1] are interior rows.
				for (uint32_t y = y_top + 1U; y < H; y++)
				{
					uint8_t* pRow = pImg + (size_t)y * row_bytes;
					deblock_vert_seams_row_simd(pRow, pRow, W, fbw);
				}
				break;
			}

			const uint32_t y_bottom = y_top + (fbh - 1U);

			// Strictly interior rows [y_top + 1, y_bottom - 2]: patch vertical seams directly in-place.
			for (uint32_t y = y_top + 1U; y + 1U < y_bottom; y++)
			{
				uint8_t* pRow = pImg + (size_t)y * row_bytes;
				deblock_vert_seams_row_simd(pRow, pRow, W, fbw);
			}

			// Boundary cluster: y_last_int (y_bottom - 1), y_bottom, and optional y_next_top (y_bottom + 1).
			// Compute filtered horizontal-seam rows from untouched originals BEFORE modifying y_last_int or y_bottom.
			const uint32_t y_last_int = y_bottom - 1U;
			const uint32_t y_next_top = y_bottom + 1U;

			uint8_t* pRowLastInt = pImg + (size_t)y_last_int * row_bytes;
			uint8_t* pRowBottom = pImg + (size_t)y_bottom * row_bytes;

			const uint8_t* pRowBelowBottom;
			if (y_next_top < y_band_end)
				pRowBelowBottom = pImg + (size_t)y_next_top * row_bytes;
			else if (y_next_top < H)
			{
				BASIST_ASSERT(pBotHalo != nullptr);
				pRowBelowBottom = pBotHalo;
			}
			else
				pRowBelowBottom = pRowBottom;

			deblock_horiz_seam_row_simd(pRowLastInt, pRowBottom, pRowBelowBottom, pTmp0, W, fbw);

			const bool has_next_top = (y_next_top < y_band_end);
			if (has_next_top)
			{
				const uint8_t* pRowNextTop = pImg + (size_t)y_next_top * row_bytes;
				const uint8_t* pRowBelowNextTop = (y_next_top + 1U < H) ? (pRowNextTop + row_bytes) : pRowNextTop;
				deblock_horiz_seam_row_simd(pRowBottom, pRowNextTop, pRowBelowNextTop, pTmp1, W, fbw);
			}

			// Patch vertical seams of y_last_int in-place, then commit the filtered horizontal-seam rows.
			deblock_vert_seams_row_simd(pRowLastInt, pRowLastInt, W, fbw);
			memcpy(pRowBottom, pTmp0, row_bytes);
			if (has_next_top)
				memcpy(pImg + (size_t)y_next_top * row_bytes, pTmp1, row_bytes);
		}
	}

	// Out-of-place band filter over block rows [by_begin, by_end) from non-aliasing pSrc into pDst.
	static void deblock_band_outofplace_simd(
		uint32_t fbw, uint32_t fbh,
		const uint8_t* pSrc, uint8_t* pDst, uint32_t W, uint32_t H,
		uint32_t by_begin, uint32_t by_end)
	{
		BASIST_ASSERT((fbw >= 3U) && (fbh >= 3U));
		BASIST_ASSERT((W > 0U) && (H > 0U));
		BASIST_ASSERT(pSrc != pDst);

		const size_t row_bytes = (size_t)W * 4U;

		for (uint32_t by = by_begin; by < by_end; by++)
		{
			const uint64_t y_top64 = (uint64_t)by * (uint64_t)fbh;
			if (y_top64 >= (uint64_t)H)
				break;
			const uint32_t y_top = (uint32_t)y_top64;
			const bool has_bottom = ((fbh - 1U) < (H - y_top));
			const uint32_t y_int_end = has_bottom ? (y_top + (fbh - 1U)) : H;

			// Top horizontal seam row (ly == 0)
			{
				const uint8_t* pRowU = pSrc + (size_t)((y_top > 0U) ? (y_top - 1U) : 0U) * row_bytes;
				const uint8_t* pRowC = pSrc + (size_t)y_top * row_bytes;
				const uint8_t* pRowD = pSrc + (size_t)((y_top + 1U < H) ? (y_top + 1U) : (H - 1U)) * row_bytes;
				deblock_horiz_seam_row_simd(pRowU, pRowC, pRowD, pDst + (size_t)y_top * row_bytes, W, fbw);
			}

			// Interior rows [y_top + 1, y_int_end - 1]
			for (uint32_t y = y_top + 1U; y < y_int_end; y++)
			{
				const uint8_t* pSrcRow = pSrc + (size_t)y * row_bytes;
				uint8_t* pDstRow = pDst + (size_t)y * row_bytes;
				memcpy(pDstRow, pSrcRow, row_bytes);
				deblock_vert_seams_row_simd(pSrcRow, pDstRow, W, fbw);
			}

			// Bottom horizontal seam row (ly == fbh - 1) if in-bounds
			if (has_bottom)
			{
				const uint32_t y_bottom = y_int_end;
				const uint8_t* pRowU = pSrc + (size_t)(y_bottom - 1U) * row_bytes;
				const uint8_t* pRowC = pSrc + (size_t)y_bottom * row_bytes;
				const uint8_t* pRowD = pSrc + (size_t)((y_bottom + 1U < H) ? (y_bottom + 1U) : (H - 1U)) * row_bytes;
				deblock_horiz_seam_row_simd(pRowU, pRowC, pRowD, pDst + (size_t)y_bottom * row_bytes, W, fbw);
			}
		}
	}

	static BASISD_DEBLOCK_NOINLINE bool xuastc_deblock_filter_simd(
		uint32_t fbw, uint32_t fbh,
		const basisu::vector2D<color32>& src_img,
		basisu::vector2D<color32>& target_img)
	{
		const bool is_inplace = (&src_img == &target_img);

		const uint32_t W = src_img.get_width();
		const uint32_t H = src_img.get_height();
		if (!xuastc_deblock_validate_dims(fbw, fbh, W, H))
			return false;
		if ((W == 0U) || (H == 0U))
		{
			if (!is_inplace)
			{
				if (!target_img.try_resize(W, H))
					return false;
			}
			return true;
		}

		const uint32_t num_blocks_y = (uint32_t)(((uint64_t)H + (uint64_t)fbh - 1ULL) / (uint64_t)fbh);

		if (is_inplace)
		{
			// 4 KiB stack fast-path (well below MSVC /analyze C6262 16 KiB frame limit); never form OOB stack pointers.
			static constexpr uint32_t kDeblockStackMaxW = 512U;
			alignas(16) uint8_t stack_tmp[kDeblockStackMaxW * 2U * 4U];
			basisu::vector<uint8_t> heap_tmp;
			uint8_t* pTmp0 = nullptr;
			uint8_t* pTmp1 = nullptr;

			if (W <= kDeblockStackMaxW)
			{
				pTmp0 = stack_tmp;
				pTmp1 = stack_tmp + (size_t)W * 4U;
			}
			else
			{
				const uint64_t tmp_bytes = (uint64_t)W * 8ULL;
				if (!basisu::can_fit_into_size_t(tmp_bytes) || !heap_tmp.try_resize((size_t)tmp_bytes))
					return false;
				pTmp0 = heap_tmp.data();
				pTmp1 = pTmp0 + (size_t)W * 4U;
			}

			uint8_t* pImg = reinterpret_cast<uint8_t*>(target_img.get_ptr());
			BASIST_DEBLOCK_SIMD_DISPATCH_HOOK(false, true);
			deblock_band_inplace_simd(fbw, fbh, pImg, W, H, 0U, num_blocks_y, pImg, nullptr, pTmp0, pTmp1);
			return true;
		}

		basisu::vector2D<color32> dst_img;
		if (!dst_img.try_resize(W, H))
			return false;

		BASIST_DEBLOCK_SIMD_DISPATCH_HOOK(false, false);
		deblock_band_outofplace_simd(
			fbw, fbh,
			reinterpret_cast<const uint8_t*>(src_img.get_ptr()),
			reinterpret_cast<uint8_t*>(dst_img.get_ptr()),
			W, H, 0U, num_blocks_y);
		target_img.swap(dst_img);
		return true;
	}

	struct xuastc_deblock_band_simd_task_data
	{
		uint32_t m_fbw, m_fbh;
		uint32_t m_width, m_height;
		uint32_t m_num_blocks_y;
		uint32_t m_block_rows_per_band;
		uint32_t m_num_bands;
		const uint8_t* m_pSrc;
		uint8_t* m_pDst;
		const uint8_t* m_pHalo_rows;   // 2 * (num_bands - 1) rows for in-place banded mode
		uint8_t* m_pBand_scratch;      // num_bands * 2 * W * 4 bytes (zero scratch on worker stacks)
	};

	static BASISD_DEBLOCK_NOINLINE void xuastc_deblock_filter_band_inplace_simd_task(void* pData, uint32_t band_index)
	{
		const xuastc_deblock_band_simd_task_data& d = *(const xuastc_deblock_band_simd_task_data*)pData;

		const uint32_t by_begin = band_index * d.m_block_rows_per_band;
		const uint32_t by_end = basisu::minimum<uint32_t>(by_begin + d.m_block_rows_per_band, d.m_num_blocks_y);
		const size_t row_bytes = (size_t)d.m_width * 4U;

		BASIST_ASSERT(d.m_pBand_scratch != nullptr);
		uint8_t* pTmp0 = d.m_pBand_scratch + (size_t)band_index * 2U * row_bytes;
		uint8_t* pTmp1 = pTmp0 + row_bytes;

		const uint8_t* pTopHalo = (band_index > 0U) ? (d.m_pHalo_rows + (size_t)(2U * (band_index - 1U)) * row_bytes) : d.m_pDst;
		const uint8_t* pBotHalo = (band_index + 1U < d.m_num_bands) ? (d.m_pHalo_rows + (size_t)(2U * band_index + 1U) * row_bytes) : nullptr;

		deblock_band_inplace_simd(d.m_fbw, d.m_fbh, d.m_pDst, d.m_width, d.m_height, by_begin, by_end, pTopHalo, pBotHalo, pTmp0, pTmp1);
	}

	static BASISD_DEBLOCK_NOINLINE void xuastc_deblock_filter_band_outofplace_simd_task(void* pData, uint32_t band_index)
	{
		const xuastc_deblock_band_simd_task_data& d = *(const xuastc_deblock_band_simd_task_data*)pData;

		const uint32_t by_begin = band_index * d.m_block_rows_per_band;
		const uint32_t by_end = basisu::minimum<uint32_t>(by_begin + d.m_block_rows_per_band, d.m_num_blocks_y);

		deblock_band_outofplace_simd(d.m_fbw, d.m_fbh, d.m_pSrc, d.m_pDst, d.m_width, d.m_height, by_begin, by_end);
	}

	static BASISD_DEBLOCK_NOINLINE bool xuastc_deblock_filter_banded_simd(
		uint32_t fbw, uint32_t fbh,
		const basisu::vector2D<color32>& src_img,
		basisu::vector2D<color32>& target_img,
		transcoder_job_pool* pJob_pool, uint32_t block_rows_per_band)
	{
		const bool is_inplace = (&src_img == &target_img);
		const uint32_t W = src_img.get_width();
		const uint32_t H = src_img.get_height();
		if (!xuastc_deblock_validate_dims(fbw, fbh, W, H))
			return false;
		if ((W == 0U) || (H == 0U))
		{
			if (!is_inplace)
			{
				if (!target_img.try_resize(W, H))
					return false;
			}
			return true;
		}

		const uint32_t num_blocks_y = (uint32_t)(((uint64_t)H + (uint64_t)fbh - 1ULL) / (uint64_t)fbh);
		const uint32_t num_bands = (uint32_t)(((uint64_t)num_blocks_y + (uint64_t)block_rows_per_band - 1ULL) / (uint64_t)block_rows_per_band);
		if (num_bands <= 1U)
			return xuastc_deblock_filter_simd(fbw, fbh, src_img, target_img);

		xuastc_deblock_band_simd_task_data task_data;
		task_data.m_fbw = fbw;
		task_data.m_fbh = fbh;
		task_data.m_width = W;
		task_data.m_height = H;
		task_data.m_num_blocks_y = num_blocks_y;
		task_data.m_block_rows_per_band = block_rows_per_band;
		task_data.m_num_bands = num_bands;
		task_data.m_pHalo_rows = nullptr;
		task_data.m_pBand_scratch = nullptr;

		if (is_inplace)
		{
			// Single combined heap allocation: 2*(num_bands - 1) inter-band halo rows + 2*num_bands per-band scratch rows.
			// Keeps worker stacks free of large buffers (critical for 64 KiB WASM/pthreads worker stacks and MSVC /analyze C6262).
			const uint64_t row_bytes64 = (uint64_t)W * 4ULL;
			const uint64_t halo_rows_count = (uint64_t)(num_bands - 1U) * 2ULL;
			const uint64_t total_rows = halo_rows_count + (uint64_t)num_bands * 2ULL;
			if ((row_bytes64 == 0ULL) || (total_rows > (UINT64_MAX / row_bytes64)))
				return false;
			const uint64_t total_bytes = total_rows * row_bytes64;
			basisu::vector<uint8_t> halo_and_scratch;
			if (!basisu::can_fit_into_size_t(total_bytes) || !halo_and_scratch.try_resize((size_t)total_bytes))
				return false;

			const size_t row_bytes = (size_t)row_bytes64;
			uint8_t* pImg = reinterpret_cast<uint8_t*>(target_img.get_ptr());
			uint8_t* pHalo = halo_and_scratch.data();
			uint8_t* pScratch = pHalo + (size_t)(halo_rows_count * row_bytes64);

			for (uint32_t s = 0U; s + 1U < num_bands; s++)
			{
				const uint32_t y_split = (s + 1U) * block_rows_per_band * fbh;
				BASIST_ASSERT((y_split >= 1U) && (y_split < H));
				memcpy(pHalo + (size_t)(2U * s) * row_bytes, pImg + (size_t)(y_split - 1U) * row_bytes, row_bytes);
				memcpy(pHalo + (size_t)(2U * s + 1U) * row_bytes, pImg + (size_t)y_split * row_bytes, row_bytes);
			}

			task_data.m_pSrc = pImg;
			task_data.m_pDst = pImg;
			task_data.m_pHalo_rows = pHalo;
			task_data.m_pBand_scratch = pScratch;

			BASIST_DEBLOCK_SIMD_DISPATCH_HOOK(true, true);
			astc_ldr_t::run_tasks(pJob_pool, num_bands, xuastc_deblock_filter_band_inplace_simd_task, &task_data);
			return true;
		}

		basisu::vector2D<color32> dst_img;
		if (!dst_img.try_resize(W, H))
			return false;

		task_data.m_pSrc = reinterpret_cast<const uint8_t*>(src_img.get_ptr());
		task_data.m_pDst = reinterpret_cast<uint8_t*>(dst_img.get_ptr());

		BASIST_DEBLOCK_SIMD_DISPATCH_HOOK(true, false);
		astc_ldr_t::run_tasks(pJob_pool, num_bands, xuastc_deblock_filter_band_outofplace_simd_task, &task_data);
		target_img.swap(dst_img);
		return true;
	}

#undef BASISD_DEBLOCK_NOINLINE
