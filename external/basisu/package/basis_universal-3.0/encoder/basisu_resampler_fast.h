// basisu_resampler_fast.h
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
#pragma once
#include "basisu_resampler.h"

namespace basisu
{
	// Pure 2D in-memory fast packed-RGBA (float4) separable image resampler.
	//
	// Shares Resampler::make_clist() so filter weights, boundary folding, and X-Y vs Y-X pass ordering are
	// 100% identical to the classic scalar Resampler oracle, while vectorizing all 4 channels in lockstep
	// across SSE 4.1, ARM64 NEON, and WASM SIMD128 (preserving exact left-to-right tap summation order for
	// 100% bit-exact parity with classic Resampler).
	//
	// Because the full source image is already in memory, X-first passes use a tiny bounded rolling row cache
	// (eliminating the O(src_h) full-image buffering previously required by BOUNDARY_WRAP), and Y-first HDR
	// passes read source rows directly with zero intermediate row cache.

	// Resamples an 8-bit RGBA image in memory (3 or 4 components starting at component 0; when num_comps == 3,
	// the destination alpha byte is preserved untouched).
	// When srgb == false, input bytes are always converted directly via (float)v * (1.0f / 255.0f) in both SIMD
	// and scalar paths and all LUT pointers may be nullptr (linear_to_srgb_lut_size is ignored).
	// When srgb == true, RGB uses pSrgb_to_linear_lut and pLinear_to_srgb_lut (linear_to_srgb_lut_size >= 2),
	// and alpha uses pU8_to_linear_lut only when num_comps == 4 (pU8_to_linear_lut may be nullptr when num_comps == 3).
	Resampler::Status fast_resample_rgba8(
		const uint8_t *pSrc_rgba8, uint32_t src_w, uint32_t src_h, uint32_t src_row_pitch_pixels,
		uint8_t *pDst_rgba8, uint32_t dst_w, uint32_t dst_h, uint32_t dst_row_pitch_pixels,
		bool srgb, const char *pFilter_name,
		float filter_scale_x, float filter_scale_y,
		Resampler::Boundary_Op boundary_op,
		uint32_t num_comps,
		const float *pSrgb_to_linear_lut,
		const float *pU8_to_linear_lut,
		const uint8_t *pLinear_to_srgb_lut, int linear_to_srgb_lut_size);

	// Resamples a 32-bit float RGBA image in memory (3 or 4 components starting at component 0; when num_comps == 3,
	// the destination alpha float is preserved untouched). Does not clamp output values (matching imagef resample).
	Resampler::Status fast_resample_rgba_f32(
		const float *pSrc_rgba, uint32_t src_w, uint32_t src_h, uint32_t src_row_pitch_pixels,
		float *pDst_rgba, uint32_t dst_w, uint32_t dst_h, uint32_t dst_row_pitch_pixels,
		const char *pFilter_name,
		float filter_scale_x, float filter_scale_y,
		Resampler::Boundary_Op boundary_op,
		uint32_t num_comps);

	// Runtime SIMD control & dispatch counters (for verifying SIMD vs scalar parity across SSE4.1/NEON/WASM128).
	void fast_resampler_set_simd_enabled(bool enabled);
	bool fast_resampler_get_simd_toggle();
	bool fast_resampler_get_simd_enabled();
	bool fast_resampler_has_compiled_simd();
	void fast_resampler_reset_simd_dispatch_counters();
	void fast_resampler_get_simd_dispatch_counters(uint64_t &x_calls, uint64_t &y_calls, uint64_t &io_calls);

} // namespace basisu
