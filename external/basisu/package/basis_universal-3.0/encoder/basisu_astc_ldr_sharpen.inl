// File: basisu_astc_ldr_sharpen.inl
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
// Included by basisu_astc_ldr_encode.cpp (inside namespace basisu::astc_ldr).
// Experimental linear-light luminance unsharp mask prefilter.

static inline float sharpen_srgb8_to_linear(uint8_t code)
{
	const float s = static_cast<float>(code) / 255.0f;
	const float lin = (s <= 0.04045f)
		? (s / 12.92f)
		: det_narrow_f32(std::pow(static_cast<double>((s + 0.055f) / 1.055f), 2.4));
	return (lin > 0.0f) ? ((lin < 1.0f) ? lin : 1.0f) : 0.0f;
}

static inline uint8_t sharpen_quantize_unit_to_u8_round_even(float s)
{
	const float code = (s > 0.0f) ? ((s < 1.0f) ? (255.0f * s) : 255.0f) : 0.0f;
	int lo = static_cast<int>(floorf(code));
	const float frac = code - static_cast<float>(lo);
	if ((frac > 0.5f) || ((frac == 0.5f) && ((lo & 1) != 0)))
		++lo;
	if (lo < 0)
		lo = 0;
	else if (lo > 255)
		lo = 255;
	return static_cast<uint8_t>(lo);
}

static inline uint8_t sharpen_linear_to_srgb8(float value)
{
	const float v = (value > 0.0f) ? ((value < 1.0f) ? value : 1.0f) : 0.0f;
	const float s = (v <= 0.0031308f)
		? (12.92f * v)
		: det_narrow_f32(1.055 * std::pow(static_cast<double>(v), 1.0 / 2.4) - 0.055);
	return sharpen_quantize_unit_to_u8_round_even(s);
}

static inline uint8_t sharpen_linear_to_linear8(float value)
{
	return sharpen_quantize_unit_to_u8_round_even(value);
}

static inline uint32_t sharpen_reflect_index(int64_t index, uint32_t size)
{
	if (size <= 1)
		return 0;
	const int64_t s = static_cast<int64_t>(size);
	const int64_t period = 2 * (s - 1);
	int64_t j = index % period;
	if (j < 0)
		j += period;
	return static_cast<uint32_t>((j < s) ? j : (period - j));
}

static bool sharpen_copy_image(const image& in, image& out)
{
	if (&in == &out)
		return true;

	const uint32_t width = in.get_width();
	const uint32_t height = in.get_height();
	if ((width == 0) || (height == 0))
	{
		out.clear();
		return true;
	}

	if (!out.try_alloc(width, height))
		return false;

	for (uint32_t y = 0; y < height; ++y)
		memcpy(&out(0, y), &in(0, y), static_cast<size_t>(width) * sizeof(color_rgba));

	return true;
}

// Applies the linear-light luminance unsharp mask prefilter to `in`, writing into `out`.
// - If `is_srgb` is true: converts RGB sRGB -> linear light, blurs Rec. 709 luminance with a
//   separable Gaussian of std dev `sigma` (reflect-without-repeat at borders), adds the shared
//   headroom-clamped delta `strength * (Y - blurredY)` to all three linear RGB channels, and
//   converts linear -> sRGB with round-to-even quantization.
// - If `is_srgb` is false: skips the sRGB <-> linear transfer functions and operates directly
//   on normalized linear [0, 1] RGB values.
// - Alpha is always copied unchanged byte-for-byte from `in`.
// - Safe for in-place calls (`&in == &out`), empty images (0x0), 1x1 / 1xN / Nx1 / odd / large
//   dimensions, and non-finite or non-positive `strength` / `sigma` (clean bypass copy).
static bool sharpen_unsharp_luminance(const image& in, image& out, float strength, float sigma, bool is_srgb)
{
	const uint32_t width = in.get_width();
	const uint32_t height = in.get_height();

	if ((width == 0) || (height == 0))
	{
		if (&in != &out)
			out.clear();
		return true;
	}

	if (!std::isfinite(strength) || (strength <= 0.0f) || !std::isfinite(sigma) || (sigma <= 0.0f))
		return sharpen_copy_image(in, out);

	strength = basisu::minimum(strength, SHARPEN_AMOUNT_MAX);
	sigma = basisu::clamp<float>(sigma, SHARPEN_SIGMA_MIN, SHARPEN_SIGMA_MAX);

	const uint64_t total_pixels_u64 = static_cast<uint64_t>(width) * static_cast<uint64_t>(height);
	if ((total_pixels_u64 > UINT32_MAX) || (total_pixels_u64 > (SIZE_MAX / sizeof(float))))
		return false;
	const size_t total_pixels = static_cast<size_t>(total_pixels_u64);

	static constexpr int SHARPEN_MAX_RADIUS = 48; // ceil(3 * SHARPEN_SIGMA_MAX) = ceil(3 * 16) = 48
	static_assert(SHARPEN_SIGMA_MAX <= 16.0f, "SHARPEN_MAX_RADIUS must cover ceil(3 * SHARPEN_SIGMA_MAX)");
	static constexpr int SHARPEN_MAX_TAPS = 2 * SHARPEN_MAX_RADIUS + 1;

	const int radius = basisu::clamp<int>(static_cast<int>(ceilf(3.0f * sigma)), 1, SHARPEN_MAX_RADIUS);
	const int taps = 2 * radius + 1;

	float kernel[SHARPEN_MAX_TAPS];
	const float two_sigma_sq = 2.0f * sigma * sigma;
	float kernel_sum = 0.0f;
	for (int i = -radius; i <= radius; ++i)
	{
		// Evaluate exp() in double and narrow to float for correctly-rounded cross-libm kernel weights.
		const float w = det_narrow_f32(std::exp(-static_cast<double>(i * i) / static_cast<double>(two_sigma_sq)));
		kernel[i + radius] = w;
		kernel_sum += w;
	}

	if (!(kernel_sum > 0.0f) || !std::isfinite(kernel_sum))
		return sharpen_copy_image(in, out);

	for (int k = 0; k < taps; ++k)
		kernel[k] /= kernel_sum;

	basisu::vector<float> horizontal;
	basisu::vector<float> row_lum;
	if (!horizontal.try_resize(total_pixels) || !row_lum.try_resize(static_cast<size_t>(width)))
		return false;

	if (&in != &out)
	{
		if (!out.try_alloc(width, height))
			return false;
	}

	float byte_to_linear[256];
	if (is_srgb)
	{
		for (int c = 0; c < 256; ++c)
			byte_to_linear[c] = sharpen_srgb8_to_linear(static_cast<uint8_t>(c));
	}
	else
	{
		for (int c = 0; c < 256; ++c)
			byte_to_linear[c] = static_cast<float>(c) / 255.0f;
	}
	byte_to_linear[0] = 0.0f;
	byte_to_linear[255] = 1.0f;

	// Pass 1: per-row luminance extraction + horizontal Gaussian blur
	const int64_t r_i64 = static_cast<int64_t>(radius);
	const bool has_interior = (width > static_cast<uint32_t>(2 * radius));
	const uint32_t interior_begin = has_interior ? static_cast<uint32_t>(radius) : width;
	const uint32_t interior_end = has_interior ? (width - static_cast<uint32_t>(radius)) : width;

	for (uint32_t y = 0; y < height; ++y)
	{
		const color_rgba* pSrc_row = &in(0, y);
		float* pLum = row_lum.data();

		for (uint32_t x = 0; x < width; ++x)
		{
			const color_rgba& p = pSrc_row[x];
			pLum[x] = 0.2126f * byte_to_linear[p.r] + 0.7152f * byte_to_linear[p.g] + 0.0722f * byte_to_linear[p.b];
		}

		float* pHoriz_row = horizontal.data() + static_cast<size_t>(y) * static_cast<size_t>(width);

		// Left border (or entire row if width <= 2 * radius)
		for (uint32_t x = 0; x < interior_begin; ++x)
		{
			float blur = 0.0f;
			const int64_t base = static_cast<int64_t>(x) - r_i64;
			for (int k = 0; k < taps; ++k)
			{
				const uint32_t sx = sharpen_reflect_index(base + static_cast<int64_t>(k), width);
				blur += kernel[k] * pLum[sx];
			}
			pHoriz_row[x] = blur;
		}

		// Interior (no border reflection needed)
		for (uint32_t x = interior_begin; x < interior_end; ++x)
		{
			float blur = 0.0f;
			const float* pTap = pLum + (x - static_cast<uint32_t>(radius));
			for (int k = 0; k < taps; ++k)
				blur += kernel[k] * pTap[k];
			pHoriz_row[x] = blur;
		}

		// Right border
		for (uint32_t x = interior_end; x < width; ++x)
		{
			float blur = 0.0f;
			const int64_t base = static_cast<int64_t>(x) - r_i64;
			for (int k = 0; k < taps; ++k)
			{
				const uint32_t sx = sharpen_reflect_index(base + static_cast<int64_t>(k), width);
				blur += kernel[k] * pLum[sx];
			}
			pHoriz_row[x] = blur;
		}
	}

	// Pass 2: vertical Gaussian blur + headroom-clamped shared delta + output quantization
	const float* row_ptrs[SHARPEN_MAX_TAPS];

	for (uint32_t y = 0; y < height; ++y)
	{
		const int64_t base_y = static_cast<int64_t>(y) - r_i64;
		for (int k = 0; k < taps; ++k)
		{
			const uint32_t sy = sharpen_reflect_index(base_y + static_cast<int64_t>(k), height);
			row_ptrs[k] = horizontal.data() + static_cast<size_t>(sy) * static_cast<size_t>(width);
		}

		const color_rgba* pSrc_row = &in(0, y);
		color_rgba* pDst_row = &out(0, y);

		if (is_srgb)
		{
			for (uint32_t x = 0; x < width; ++x)
			{
				float blur = 0.0f;
				for (int k = 0; k < taps; ++k)
					blur += kernel[k] * row_ptrs[k][x];

				const color_rgba src_px = pSrc_row[x];
				const float pr = byte_to_linear[src_px.r];
				const float pg = byte_to_linear[src_px.g];
				const float pb = byte_to_linear[src_px.b];

				const float lum = 0.2126f * pr + 0.7152f * pg + 0.0722f * pb;
				const float min_c = basisu::minimum(pr, basisu::minimum(pg, pb));
				const float max_c = basisu::maximum(pr, basisu::maximum(pg, pb));

				float delta = strength * (lum - blur);
				const float lo_delta = -min_c;
				const float hi_delta = 1.0f - max_c;
				if (delta < lo_delta)
					delta = lo_delta;
				else if (delta > hi_delta)
					delta = hi_delta;
				else if (!std::isfinite(delta))
					delta = 0.0f;

				pDst_row[x] = color_rgba(
					sharpen_linear_to_srgb8(pr + delta),
					sharpen_linear_to_srgb8(pg + delta),
					sharpen_linear_to_srgb8(pb + delta),
					src_px.a);
			}
		}
		else
		{
			for (uint32_t x = 0; x < width; ++x)
			{
				float blur = 0.0f;
				for (int k = 0; k < taps; ++k)
					blur += kernel[k] * row_ptrs[k][x];

				const color_rgba src_px = pSrc_row[x];
				const float pr = byte_to_linear[src_px.r];
				const float pg = byte_to_linear[src_px.g];
				const float pb = byte_to_linear[src_px.b];

				const float lum = 0.2126f * pr + 0.7152f * pg + 0.0722f * pb;
				const float min_c = basisu::minimum(pr, basisu::minimum(pg, pb));
				const float max_c = basisu::maximum(pr, basisu::maximum(pg, pb));

				float delta = strength * (lum - blur);
				const float lo_delta = -min_c;
				const float hi_delta = 1.0f - max_c;
				if (delta < lo_delta)
					delta = lo_delta;
				else if (delta > hi_delta)
					delta = hi_delta;
				else if (!std::isfinite(delta))
					delta = 0.0f;

				pDst_row[x] = color_rgba(
					sharpen_linear_to_linear8(pr + delta),
					sharpen_linear_to_linear8(pg + delta),
					sharpen_linear_to_linear8(pb + delta),
					src_px.a);
			}
		}
	}

	return true;
}
