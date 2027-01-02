// File: basisu_wasm_api.cpp - Simplified compression API for WASM WASI modules and Python native support.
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

// Also useable by plain C callers.
#include "basisu_comp.h"
#include "basisu_wasm_api.h"

using namespace basisu;

static inline uint64_t wasm_offset(void* p)
{
    return (uint64_t)(uintptr_t)p;
}

static inline uint8_t* wasm_ptr(uint64_t offset)
{
	return (uint8_t*)(uintptr_t)offset;
}

BU_WASM_EXPORT("bu_get_version")
uint32_t bu_get_version()
{
	return BASISU_LIB_VERSION;
}

BU_WASM_EXPORT("bu_enable_debug_printf")
void bu_enable_debug_printf(uint32_t flag)
{
	enable_debug_printf(flag != 0);
}

BU_WASM_EXPORT("bu_init")
void bu_init()
{
	// Global constructor sanity check: a workaround for WASI hosts that don't run C++ global constructors (always passes in native builds).
	if (!basisu_encoder_global_ctors_were_called())
	{
		fprintf(stderr, "bu_init: ERROR: C++ global constructors were not run! A WASI module must be built as a reactor (-mexec-model=reactor) and the host must call its _initialize export once before any other export, or the module must be entered via _start.\n");
		assert(0);
	}

	basisu_encoder_init(false, false);
}

BU_WASM_EXPORT("bu_get_known_flags")
uint64_t bu_get_known_flags()
{
	// basis_compress_internal() accepts every low bit (bits 0-7 level, 8-31 the cFlag* enum) and rejects unknown upper bits.
	return 0xFFFFFFFFULL | cFlagKnownUpperBits;
}

BU_WASM_EXPORT("bu_is_lrdo_supported")
wasm_bool_t bu_is_lrdo_supported(uint32_t basis_tex_format)
{
	if (basis_tex_format >= (uint32_t)basist::basis_tex_format::cTotalFormats)
		return false;

	const basist::basis_tex_format fmt = (basist::basis_tex_format)basis_tex_format;

	// XUBC7's RDO is always compiled in; XUASTC LDR's LRDO is build-optional, and so is plain ASTC LDR's LZ-RDO stage (it reuses XUASTC LDR's RDO code).
	if (basist::basis_tex_format_is_xubc7(fmt))
		return true;

	if ((basist::basis_tex_format_is_xuastc_ldr(fmt)) || (basist::basis_tex_format_is_astc_ldr(fmt)))
		return astc_ldr::is_xuastc_ldr_rdo_supported();

	return false;
}

// Memory alloc/free - stubs
BU_WASM_EXPORT("bu_alloc")
uint64_t bu_alloc(uint64_t size)
{
    // wasm32: a size that doesn't fit into size_t would be truncated by the cast below.
    if (!can_fit_into_size_t(size))
        return 0;

    void* p = malloc((size_t)size);
    return wasm_offset(p);
}

BU_WASM_EXPORT("bu_free")
void bu_free(uint64_t ofs)
{
    free(wasm_ptr(ofs));
}

const uint32_t COMP_PARAMS_MAGIC = 0x43504D50; // "CPMP"

struct comp_params
{
	uint32_t m_magic = COMP_PARAMS_MAGIC;

	comp_params() 
	{
		clear();
	}

	void clear()
	{
		assert(m_magic == COMP_PARAMS_MAGIC);

		m_comp_data.clear();
		m_images.clear();
		m_imagesf.clear();

		m_stats.clear();
		m_compute_stats = true;
		m_extra = basis_compress_extra_params();
		m_mip_filter = BU_MIP_FILTER_KAISER;

		m_last_error = BU_COMP_ERROR_SUCCESS;
	}

	uint8_vec m_comp_data;

	basisu::vector<image> m_images;
	basisu::vector<imagef> m_imagesf;

	image_stats m_stats;
	bool m_compute_stats; // BU_OPT_COMPUTE_STATS: fill m_stats in bu_compress_texture() (the extra transcode and PSNR pass)
	basis_compress_extra_params m_extra; // BU_OPT_NUM_THREADS, BU_OPT_SWIZZLE, BU_OPT_FORCE_ALPHA, the BU_OPT_MIP_* options, BU_OPT_ENSURE_DIV4_MODE, the key/values, user mip levels
	uint32_t m_mip_filter; // BU_OPT_MIP_FILTER (m_extra.m_mip_filter is its name)

	// BU_COMP_ERROR_* result of the last bu_compress_texture() call
	uint32_t m_last_error;
};

// BU_COMP_ERROR_* are basis_compressor::error_code's values
static_assert(BU_COMP_ERROR_SUCCESS == (int)basis_compressor::cECSuccess, "BU_COMP_ERROR_* mismatch");
static_assert(BU_COMP_ERROR_FAILED_INITIALIZING == (int)basis_compressor::cECFailedInitializing, "BU_COMP_ERROR_* mismatch");
static_assert(BU_COMP_ERROR_FAILED_READING_SOURCE_IMAGES == (int)basis_compressor::cECFailedReadingSourceImages, "BU_COMP_ERROR_* mismatch");
static_assert(BU_COMP_ERROR_FAILED_VALIDATING == (int)basis_compressor::cECFailedValidating, "BU_COMP_ERROR_* mismatch");
static_assert(BU_COMP_ERROR_FAILED_ENCODE_UASTC == (int)basis_compressor::cECFailedEncodeUASTC, "BU_COMP_ERROR_* mismatch");
static_assert(BU_COMP_ERROR_FAILED_FRONTEND == (int)basis_compressor::cECFailedFrontEnd, "BU_COMP_ERROR_* mismatch");
static_assert(BU_COMP_ERROR_FAILED_FRONTEND_EXTRACT == (int)basis_compressor::cECFailedFrontendExtract, "BU_COMP_ERROR_* mismatch");
static_assert(BU_COMP_ERROR_FAILED_BACKEND == (int)basis_compressor::cECFailedBackend, "BU_COMP_ERROR_* mismatch");
static_assert(BU_COMP_ERROR_FAILED_CREATE_BASIS_FILE == (int)basis_compressor::cECFailedCreateBasisFile, "BU_COMP_ERROR_* mismatch");
static_assert(BU_COMP_ERROR_FAILED_WRITING_OUTPUT == (int)basis_compressor::cECFailedWritingOutput, "BU_COMP_ERROR_* mismatch");
static_assert(BU_COMP_ERROR_FAILED_UASTC_RDO_POST_PROCESS == (int)basis_compressor::cECFailedUASTCRDOPostProcess, "BU_COMP_ERROR_* mismatch");
static_assert(BU_COMP_ERROR_FAILED_CREATE_KTX2_FILE == (int)basis_compressor::cECFailedCreateKTX2File, "BU_COMP_ERROR_* mismatch");
static_assert(BU_COMP_ERROR_FAILED_INVALID_PARAMETERS == (int)basis_compressor::cECFailedInvalidParameters, "BU_COMP_ERROR_* mismatch");

// The BU_COMP_FLAGS_* bits >= 32 are the basis_compress_internal() cFlag* constants (basisu_comp.h)
static_assert(BU_COMP_FLAGS_XUASTC_LDR_NO_MODEL_PRIMING == cFlagXUASTCLDRNoModelPriming, "BU_COMP_FLAGS_* mismatch");
static_assert(BU_COMP_FLAGS_XUASTC_LDR_NO_STRIPES == cFlagXUASTCLDRNoStripes, "BU_COMP_FLAGS_* mismatch");
static_assert(BU_COMP_FLAGS_LRDO_LEVEL_SHIFT == cFlagLRDOLevelShift, "BU_COMP_FLAGS_* mismatch");
static_assert(BU_COMP_FLAGS_LRDO_LEVEL_MASK == cFlagLRDOLevelMask, "BU_COMP_FLAGS_* mismatch");
static_assert(BU_COMP_FLAGS_NORMAL_MAP == cFlagNormalMap, "BU_COMP_FLAGS_* mismatch");
static_assert(BU_COMP_FLAGS_XUBC7_EXACT_OPAQUE_ALPHA == cFlagXUBC7ExactOpaqueAlpha, "BU_COMP_FLAGS_* mismatch");

BU_WASM_EXPORT("bu_new_comp_params")
uint64_t bu_new_comp_params()
{
	comp_params* p = new comp_params;
	return wasm_offset(p);
}

BU_WASM_EXPORT("bu_delete_comp_params")
wasm_bool_t bu_delete_comp_params(uint64_t params_ofs)
{
	comp_params* p = (comp_params*)wasm_ptr(params_ofs);
	if (!p)
		return false;

	assert(p->m_magic == COMP_PARAMS_MAGIC);
	if (p->m_magic != COMP_PARAMS_MAGIC)
		return false;

	// A stale handle (deleted params) fails the magic check instead of passing it, while the memory isn't reused. Volatile: a plain store
	// right before delete is a dead store the compiler may remove.
	*static_cast<volatile uint32_t*>(&p->m_magic) = 0;
	delete p;

	return true;
}

BU_WASM_EXPORT("bu_comp_params_get_comp_data_size")
uint64_t bu_comp_params_get_comp_data_size(uint64_t params_ofs)
{
	comp_params* pParams = (comp_params*)wasm_ptr(params_ofs);
	if (!pParams)
		return 0;

	assert(pParams->m_magic == COMP_PARAMS_MAGIC);
	if (pParams->m_magic != COMP_PARAMS_MAGIC)
		return 0;

	return pParams->m_comp_data.size();
}

BU_WASM_EXPORT("bu_comp_params_get_comp_data_ofs")
uint64_t bu_comp_params_get_comp_data_ofs(uint64_t params_ofs)
{
	comp_params* pParams = (comp_params*)wasm_ptr(params_ofs);
	if (!pParams)
		return 0;

	assert(pParams->m_magic == COMP_PARAMS_MAGIC);
	if (pParams->m_magic != COMP_PARAMS_MAGIC)
		return 0;

	return wasm_offset(pParams->m_comp_data.get_ptr());
}

BU_WASM_EXPORT("bu_comp_params_clear")
wasm_bool_t bu_comp_params_clear(uint64_t params_ofs)
{
	comp_params* pParams = (comp_params*)wasm_ptr(params_ofs);
	if (!pParams)
		return false;

	assert(pParams->m_magic == COMP_PARAMS_MAGIC);
	if (pParams->m_magic != COMP_PARAMS_MAGIC)
		return false;

	pParams->clear();

	return true;
}

// The comp params at params_ofs, or nullptr for a null or invalid handle (asserts in Debug builds).
static comp_params* get_comp_params(uint64_t params_ofs)
{
	comp_params* pParams = (comp_params*)wasm_ptr(params_ofs);
	if (!pParams)
		return nullptr;

	assert(pParams->m_magic == COMP_PARAMS_MAGIC);
	if (pParams->m_magic != COMP_PARAMS_MAGIC)
		return nullptr;

	return pParams;
}

// BU_MIP_FILTER_* -> the resampler's filter names (basisu_resample_filters.cpp)
static const char* const g_mip_filter_names[BU_MIP_FILTER_TOTAL] =
{
	"box", "tent", "bell", "b-spline", "mitchell", "blackman", "lanczos3", "lanczos4", "lanczos6", "lanczos12", "kaiser", "gaussian",
	"catmullrom", "quadratic_interp", "quadratic_approx", "quadratic_mix"
};

static uint32_t pack_swizzle(const uint8_t* pSwizzle)
{
	return pSwizzle[0] | (pSwizzle[1] << 8) | (pSwizzle[2] << 16) | ((uint32_t)pSwizzle[3] << 24);
}

BU_WASM_EXPORT("bu_comp_params_set_option_u32")
wasm_bool_t bu_comp_params_set_option_u32(uint64_t params_ofs, uint32_t option_id, uint32_t value)
{
	comp_params* pParams = get_comp_params(params_ofs);
	if (!pParams)
		return false;

	switch (option_id)
	{
	case BU_OPT_NUM_THREADS:
		pParams->m_extra.m_num_threads = value; // basis_compress_internal() clamps it to cMaxCompressThreads
		return true;
	case BU_OPT_COMPUTE_STATS:
		if (value > 1)
			return false;
		pParams->m_compute_stats = (value != 0);
		return true;
	case BU_OPT_SWIZZLE:
		for (uint32_t c = 0; c < 4; c++)
			if (((value >> (c * 8)) & 0xFF) > 3)
				return false;
		for (uint32_t c = 0; c < 4; c++)
			pParams->m_extra.m_swizzle[c] = (uint8_t)(value >> (c * 8));
		return true;
	case BU_OPT_FORCE_ALPHA:
		if (value > 1)
			return false;
		pParams->m_extra.m_force_alpha = (value != 0);
		return true;
	case BU_OPT_MIP_FILTER:
		if (value >= BU_MIP_FILTER_TOTAL)
			return false;
		pParams->m_mip_filter = value;
		pParams->m_extra.m_mip_filter = g_mip_filter_names[value];
		return true;
	case BU_OPT_MIP_SMALLEST_DIM:
		if ((value < 1) || (value > 16384))
			return false;
		pParams->m_extra.m_mip_smallest_dimension = value;
		return true;
	case BU_OPT_MIP_RENORMALIZE:
		if (value > 1)
			return false;
		pParams->m_extra.m_mip_renormalize = (value != 0);
		return true;
	case BU_OPT_MIP_FAST:
		if (value > 1)
			return false;
		pParams->m_extra.m_mip_fast = (value != 0);
		return true;
	case BU_OPT_ENSURE_DIV4_MODE:
		// BU_ENSURE_DIV4_NONE/_REPLICATE/_RESIZE/_POINT (= basisu::ensure_div4_mode's values)
		if (value > BU_ENSURE_DIV4_POINT)
			return false;
		pParams->m_extra.m_ensure_div4_mode = (ensure_div4_mode)value;
		return true;
	default:
		return false;
	}
}

BU_WASM_EXPORT("bu_comp_params_get_option_u32")
uint32_t bu_comp_params_get_option_u32(uint64_t params_ofs, uint32_t option_id)
{
	const comp_params* pParams = get_comp_params(params_ofs);
	if (!pParams)
		return 0;

	switch (option_id)
	{
	case BU_OPT_NUM_THREADS: return pParams->m_extra.m_num_threads;
	case BU_OPT_COMPUTE_STATS: return pParams->m_compute_stats ? 1 : 0;
	case BU_OPT_SWIZZLE: return pack_swizzle(pParams->m_extra.m_swizzle);
	case BU_OPT_FORCE_ALPHA: return pParams->m_extra.m_force_alpha ? 1 : 0;
	case BU_OPT_MIP_FILTER: return pParams->m_mip_filter;
	case BU_OPT_MIP_SMALLEST_DIM: return pParams->m_extra.m_mip_smallest_dimension;
	case BU_OPT_MIP_RENORMALIZE: return pParams->m_extra.m_mip_renormalize ? 1 : 0;
	case BU_OPT_MIP_FAST: return pParams->m_extra.m_mip_fast ? 1 : 0;
	case BU_OPT_ENSURE_DIV4_MODE: return (uint32_t)pParams->m_extra.m_ensure_div4_mode;
	default: return 0;
	}
}

BU_WASM_EXPORT("bu_comp_params_add_key_value")
wasm_bool_t bu_comp_params_add_key_value(uint64_t params_ofs, uint64_t key_ofs, uint32_t key_len, uint64_t value_ofs, uint32_t value_len)
{
	comp_params* pParams = get_comp_params(params_ofs);
	if ((!pParams) || (!key_ofs) || (!key_len) || (key_len > 255) || (value_len > 65536) || ((value_len) && (!value_ofs)))
		return false;

	const char* pKey = (const char*)wasm_ptr(key_ofs);
	if (memchr(pKey, 0, key_len))
		return false;
	const std::string key(pKey, key_len);
	if (basis_compress_is_reserved_key(key.c_str()))
		return false;

	uint8_vec value;
	if (value_len)
	{
		if (!value.try_resize(value_len))
			return false;
		memcpy(value.data(), wasm_ptr(value_ofs), value_len);
	}
	basist::add_key_value(pParams->m_extra.m_key_values, key, value);
	return true;
}

BU_WASM_EXPORT("bu_comp_params_clear_key_values")
wasm_bool_t bu_comp_params_clear_key_values(uint64_t params_ofs)
{
	comp_params* pParams = get_comp_params(params_ofs);
	if (!pParams)
		return false;
	pParams->m_extra.m_key_values.clear();
	return true;
}

BU_WASM_EXPORT("bu_comp_params_get_total_key_values")
uint32_t bu_comp_params_get_total_key_values(uint64_t params_ofs)
{
	const comp_params* pParams = get_comp_params(params_ofs);
	return pParams ? (uint32_t)pParams->m_extra.m_key_values.size() : 0;
}

// Caller wants to give us a LDR/SDR 32bpp RGBA mipmap level (4 bytes per pixel)
BU_WASM_EXPORT("bu_comp_params_set_image_rgba32")
wasm_bool_t bu_comp_params_set_image_rgba32(
	uint64_t params_ofs,
	uint32_t image_index,
	uint64_t img_data_ofs,
	uint32_t width, uint32_t height,
	uint32_t pitch_in_bytes)
{
	if ((!width) || (!height) || (!pitch_in_bytes))
		return false;

	comp_params* pParams = (comp_params*)wasm_ptr(params_ofs);
	if (!pParams)
		return false;

	assert(pParams->m_magic == COMP_PARAMS_MAGIC);
	if (pParams->m_magic != COMP_PARAMS_MAGIC)
		return false;
		
	const uint8_t* pImage = wasm_ptr(img_data_ofs);
	if (!pImage)
		return false;

	const uint32_t bytes_per_pixel = sizeof(color_rgba);

	// The compressor rejects larger images anyway. This also keeps width * bytes_per_pixel and the image's pixel count well within 32 bits.
	if ((width > basist::BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION) || (height > basist::BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION))
		return false;

	if (image_index >= BASISU_MAX_SLICES)
	{
		assert(0);
		return false;
	}

	if (pitch_in_bytes < width * bytes_per_pixel)
		return false;

	// The caller's pitch is unbounded, so compute the source image's span (and the destination image's size) in 64 bits, and make sure both fit
	// into size_t (wasm32).
	if (!can_fit_into_size_t((uint64_t)(height - 1) * pitch_in_bytes + width * bytes_per_pixel))
	{
		assert(0);
		return false;
	}

	if (!can_fit_into_size_t((uint64_t)width * height * bytes_per_pixel))
		return false;

	// Build the image locally, so a failure leaves the params unchanged.
	basisu::image dst_img;

	if (!dst_img.try_alloc(width, height))
		return false;
		
	if (pitch_in_bytes == width * bytes_per_pixel)
	{
		memcpy(dst_img.get_ptr(), pImage, (size_t)pitch_in_bytes * height);
	}
	else
	{
		for (uint32_t y = 0; y < height; y++)
		{
			const uint8_t* pSrc_row = pImage + (size_t)y * pitch_in_bytes;
			
			uint8_t* pDst_row = (uint8_t *)&dst_img(0, y);

			memcpy(pDst_row, pSrc_row, width * bytes_per_pixel);
		} // y
	}

	if (image_index >= pParams->m_images.size())
	{
		if (!pParams->m_images.try_resize(image_index + 1))
			return false;
	}

	pParams->m_images[image_index].swap(dst_img);

	return true;
}

// Caller wants to give us a float RGBA mipmap level (4*4=16 bytes per pixel)
BU_WASM_EXPORT("bu_comp_params_set_image_float_rgba")
wasm_bool_t bu_comp_params_set_image_float_rgba(
	uint64_t params_ofs,
	uint32_t image_index,
	uint64_t img_data_ofs,
	uint32_t width, uint32_t height,
	uint32_t pitch_in_bytes)
{
	if ((!width) || (!height) || (!pitch_in_bytes))
		return false;

	comp_params* pParams = (comp_params*)wasm_ptr(params_ofs);
	if (!pParams)
		return false;

	assert(pParams->m_magic == COMP_PARAMS_MAGIC);
	if (pParams->m_magic != COMP_PARAMS_MAGIC)
		return false;

	const uint8_t* pImage = wasm_ptr(img_data_ofs);
	if (!pImage)
		return false;

	const uint32_t bytes_per_pixel = sizeof(float) * 4;

	// The compressor rejects larger images anyway. This also keeps width * bytes_per_pixel and the image's pixel count well within 32 bits.
	if ((width > basist::BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION) || (height > basist::BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION))
		return false;

	if (image_index >= BASISU_MAX_SLICES)
	{
		assert(0);
		return false;
	}

	if (pitch_in_bytes < width * bytes_per_pixel)
		return false;

	// The caller's pitch is unbounded, so compute the source image's span (and the destination image's size) in 64 bits, and make sure both fit
	// into size_t (wasm32).
	if (!can_fit_into_size_t((uint64_t)(height - 1) * pitch_in_bytes + width * bytes_per_pixel))
	{
		assert(0);
		return false;
	}

	if (!can_fit_into_size_t((uint64_t)width * height * bytes_per_pixel))
		return false;

	// Build the image locally, so a failure leaves the params unchanged.
	basisu::imagef dst_img;

	if (!dst_img.try_alloc(width, height))
		return false;

	if (pitch_in_bytes == width * bytes_per_pixel)
	{
		memcpy((void *)dst_img.get_ptr(), (const void *)pImage, (size_t)pitch_in_bytes * height);
	}
	else
	{
		for (uint32_t y = 0; y < height; y++)
		{
			const uint8_t* pSrc_row = pImage + (size_t)y * pitch_in_bytes;

			uint8_t* pDst_row = (uint8_t*)&dst_img(0, y);

			memcpy(pDst_row, pSrc_row, width * bytes_per_pixel);
		} // y
	}

	if (image_index >= pParams->m_imagesf.size())
	{
		if (!pParams->m_imagesf.try_resize(image_index + 1))
			return false;
	}

	pParams->m_imagesf[image_index].swap(dst_img);

	return true;
}

// Copies a width x height image of T texels (pitch_in_bytes apart) into dst; false for an invalid size, pitch or pointer (dst unchanged then).
template<typename IMG>
static bool copy_source_image(uint64_t img_data_ofs, uint32_t width, uint32_t height, uint32_t pitch_in_bytes, uint32_t bytes_per_pixel, IMG& dst)
{
	const uint8_t* pImage = wasm_ptr(img_data_ofs);
	if ((!pImage) || (!width) || (!height) || (!pitch_in_bytes))
		return false;
	if ((width > basist::BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION) || (height > basist::BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION))
		return false;
	if (pitch_in_bytes < width * bytes_per_pixel)
		return false;
	if ((!can_fit_into_size_t((uint64_t)(height - 1) * pitch_in_bytes + width * bytes_per_pixel)) || (!can_fit_into_size_t((uint64_t)width * height * bytes_per_pixel)))
		return false;
	IMG img;
	if (!img.try_alloc(width, height))
		return false;
	for (uint32_t y = 0; y < height; y++)
		memcpy((uint8_t*)&img(0, y), pImage + (size_t)y * pitch_in_bytes, width * bytes_per_pixel);
	dst.swap(img);
	return true;
}

// Stores level level_index (1+) of source image image_index into mips[image_index][level_index - 1], growing the lists as needed.
template<typename IMG>
static bool set_image_level(basisu::vector< basisu::vector<IMG> >& mips, uint32_t image_index, uint32_t level_index,
	uint64_t img_data_ofs, uint32_t width, uint32_t height, uint32_t pitch_in_bytes, uint32_t bytes_per_pixel)
{
	if ((image_index >= BASISU_MAX_SLICES) || (!level_index) || (level_index > 15))
		return false;
	IMG img;
	if (!copy_source_image(img_data_ofs, width, height, pitch_in_bytes, bytes_per_pixel, img))
		return false;
	if ((image_index >= mips.size()) && (!mips.try_resize(image_index + 1)))
		return false;
	if ((level_index > mips[image_index].size()) && (!mips[image_index].try_resize(level_index)))
		return false;
	mips[image_index][level_index - 1].swap(img);
	return true;
}

BU_WASM_EXPORT("bu_comp_params_set_image_level_rgba32")
wasm_bool_t bu_comp_params_set_image_level_rgba32(uint64_t params_ofs, uint32_t image_index, uint32_t level_index, uint64_t img_data_ofs,
	uint32_t width, uint32_t height, uint32_t pitch_in_bytes)
{
	comp_params* pParams = get_comp_params(params_ofs);
	return pParams && set_image_level(pParams->m_extra.m_mip_images, image_index, level_index, img_data_ofs, width, height, pitch_in_bytes, sizeof(color_rgba));
}

BU_WASM_EXPORT("bu_comp_params_set_image_level_float_rgba")
wasm_bool_t bu_comp_params_set_image_level_float_rgba(uint64_t params_ofs, uint32_t image_index, uint32_t level_index, uint64_t img_data_ofs,
	uint32_t width, uint32_t height, uint32_t pitch_in_bytes)
{
	comp_params* pParams = get_comp_params(params_ofs);
	return pParams && set_image_level(pParams->m_extra.m_mip_images_hdr, image_index, level_index, img_data_ofs, width, height, pitch_in_bytes, sizeof(float) * 4);
}

BU_WASM_EXPORT("bu_compress_texture")
wasm_bool_t bu_compress_texture(
	uint64_t params_ofs,
	uint32_t desired_basis_tex_format, // basis_tex_format
	int quality_level, int effort_level,
	uint64_t flags_and_quality, float low_level_uastc_rdo_or_dct_quality)
{
	//enable_debug_printf((flags_and_quality & cFlagDebug) != 0);

	comp_params* pParams = (comp_params*)wasm_ptr(params_ofs);
	if (!pParams)
		return false;

	assert(pParams->m_magic == COMP_PARAMS_MAGIC);
	if (pParams->m_magic != COMP_PARAMS_MAGIC)
		return false;

	pParams->m_comp_data.clear();
	pParams->m_stats.clear(); // so a failed call leaves no stale stats behind

	// Until the compressor says otherwise, a failure is an invalid argument.
	pParams->m_last_error = BU_COMP_ERROR_FAILED_INVALID_PARAMETERS;

	// Only formats the encoder can produce (not a cTotalFormats range check: a format the transcoder can only read is rejected too).
	if ((desired_basis_tex_format >= (uint32_t)basist::basis_tex_format::cTotalFormats) || (!basisu::basis_tex_format_is_encodable((basist::basis_tex_format)desired_basis_tex_format)))
		return false;

	if (!pParams->m_images.size() && !pParams->m_imagesf.size())
		return false;
	if (pParams->m_images.size() && pParams->m_imagesf.size())
		return false;

	size_t comp_size = 0;
	basis_compressor::error_code ec = basis_compressor::cECFailedInvalidParameters;
	
	void* pComp_data = basis_compress_internal(
		(basist::basis_tex_format)desired_basis_tex_format,
		pParams->m_images.size() ? &pParams->m_images : nullptr,
		pParams->m_imagesf.size() ? &pParams->m_imagesf : nullptr,
		flags_and_quality, // all 64 bits: bits 32-33 are BU_COMP_FLAGS_XUASTC_LDR_NO_MODEL_PRIMING/NO_STRIPES, 34-40 the LRDO level, 41 BU_COMP_FLAGS_NORMAL_MAP, 42 BU_COMP_FLAGS_XUBC7_EXACT_OPAQUE_ALPHA, 43-63 are rejected
		low_level_uastc_rdo_or_dct_quality,
		&comp_size,
		pParams->m_compute_stats ? &pParams->m_stats : nullptr, // nullptr: basis_compress_internal() skips the stats pass (m_compute_stats = false)
		quality_level,
		effort_level,
		&ec,
		&pParams->m_extra);

	if (!pComp_data)
	{
		pParams->m_last_error = (uint32_t)ec;
		return false;
	}

	if (!pParams->m_comp_data.try_resize(comp_size))
	{
		basis_free_data(pComp_data);
		pParams->m_stats.clear(); // the compression succeeded but this call fails: BU_STAT_VALID must be 0
		pParams->m_last_error = BU_COMP_ERROR_FAILED_WRITING_OUTPUT;
		return false;
	}
	
	memcpy(pParams->m_comp_data.get_ptr(), pComp_data, comp_size);

	basis_free_data(pComp_data);

	pParams->m_last_error = BU_COMP_ERROR_SUCCESS;

	return true;
}

BU_WASM_EXPORT("bu_comp_params_get_error")
uint32_t bu_comp_params_get_error(uint64_t params_ofs)
{
	comp_params* pParams = (comp_params*)wasm_ptr(params_ofs);
	if (!pParams)
		return BU_COMP_ERROR_FAILED_INVALID_PARAMETERS;

	assert(pParams->m_magic == COMP_PARAMS_MAGIC);
	if (pParams->m_magic != COMP_PARAMS_MAGIC)
		return BU_COMP_ERROR_FAILED_INVALID_PARAMETERS;

	return pParams->m_last_error;
}

// Indexed by BU_COMP_ERROR_* code.
static const char* const s_comp_error_strings[] =
{
	"BU_COMP_ERROR_SUCCESS: success (or no bu_compress_texture() call yet)",
	"BU_COMP_ERROR_FAILED_INITIALIZING: the compressor failed to initialize (e.g. an unsupported parameter combination)",
	"BU_COMP_ERROR_FAILED_READING_SOURCE_IMAGES: failed reading the source images",
	"BU_COMP_ERROR_FAILED_VALIDATING: the source images failed validation (e.g. invalid mipmap, array or cubemap dimensions)",
	"BU_COMP_ERROR_FAILED_ENCODE_UASTC: UASTC encoding failed",
	"BU_COMP_ERROR_FAILED_FRONTEND: the ETC1S frontend failed",
	"BU_COMP_ERROR_FAILED_FRONTEND_EXTRACT: the ETC1S frontend failed extracting its data",
	"BU_COMP_ERROR_FAILED_BACKEND: the ETC1S backend failed",
	"BU_COMP_ERROR_FAILED_CREATE_BASIS_FILE: failed creating the .basis file",
	"BU_COMP_ERROR_FAILED_WRITING_OUTPUT: failed writing the output (or out of memory allocating it)",
	"BU_COMP_ERROR_FAILED_UASTC_RDO_POST_PROCESS: UASTC RDO post-processing failed",
	"BU_COMP_ERROR_FAILED_CREATE_KTX2_FILE: failed creating the KTX2 file",
	"BU_COMP_ERROR_FAILED_INVALID_PARAMETERS: invalid arguments or flags (e.g. reserved flag bits set, LRDO level > 100, no source images)",
};
static_assert(sizeof(s_comp_error_strings) / sizeof(s_comp_error_strings[0]) == BU_COMP_ERROR_FAILED_INVALID_PARAMETERS + 1, "s_comp_error_strings must have one entry per BU_COMP_ERROR_* code");

BU_WASM_EXPORT("bu_get_error_string")
uint32_t bu_get_error_string(uint32_t error_code, uint64_t dst_mem_ofs, uint32_t dst_size)
{
	// An unknown code isn't a caller error (no assert): code printing an error message mustn't trip an assert.
	const char* pStr = (error_code < sizeof(s_comp_error_strings) / sizeof(s_comp_error_strings[0])) ? s_comp_error_strings[error_code] : "unknown error";
	const uint32_t len = (uint32_t)strlen(pStr);

	if (!dst_size)
		return len;

	char* pDst = (char*)wasm_ptr(dst_mem_ofs);
	if (!pDst)
	{
		BASISU_ASSERT_CALLER_ERROR();
		return len;
	}

	// Always 0-terminated, truncated to dst_size - 1 characters if needed.
	const uint32_t n = minimum<uint32_t>(len, dst_size - 1);
	memcpy(pDst, pStr, n);
	pDst[n] = '\0';

	return len;
}

BU_WASM_EXPORT("bu_comp_params_get_stat")
float bu_comp_params_get_stat(uint64_t params_ofs, uint32_t stat_id)
{
	comp_params* pParams = (comp_params*)wasm_ptr(params_ofs);
	if (!pParams)
		return 0.0f;

	assert(pParams->m_magic == COMP_PARAMS_MAGIC);
	if (pParams->m_magic != COMP_PARAMS_MAGIC)
		return 0.0f;

	const image_stats& s = pParams->m_stats;

	// bu_compress_texture() clears the stats first, and basis_compress_internal() only fills them in on success.
	const bool valid = (s.m_tex_format != texture_format::cInvalidTextureFormat);
	if (stat_id == BU_STAT_VALID)
		return valid ? 1.0f : 0.0f;

	if (!valid)
		return 0.0f;

	switch (stat_id)
	{
	case BU_STAT_RGB_AVG_PSNR: return s.m_basis_rgb_avg_psnr;
	case BU_STAT_RGBA_AVG_PSNR: return s.m_basis_rgba_avg_psnr;
	case BU_STAT_A_AVG_PSNR: return s.m_basis_a_avg_psnr;
	case BU_STAT_LUMA_709_PSNR: return s.m_basis_luma_709_psnr;
	case BU_STAT_LUMA_601_PSNR: return s.m_basis_luma_601_psnr;
	case BU_STAT_HDR_ASTC_LOG2_PSNR: return s.m_basis_rgb_avg_astc_hdr_log2_psnr;
	case BU_STAT_HDR_BC6H_PSNR: return s.m_basis_rgb_avg_bc6h_psnr;
	case BU_STAT_HDR_BC6H_LOG2_PSNR: return s.m_basis_rgb_avg_bc6h_log2_psnr;
	case BU_STAT_BC7_RGB_AVG_PSNR: return s.m_bc7_rgb_avg_psnr;
	case BU_STAT_BC7_RGBA_AVG_PSNR: return s.m_bc7_rgba_avg_psnr;
	case BU_STAT_BC7_A_AVG_PSNR: return s.m_bc7_a_avg_psnr;
	case BU_STAT_BC7_LUMA_709_PSNR: return s.m_bc7_luma_709_psnr;
	case BU_STAT_PSNR_HVS_M_Y: return s.m_hvs_metrics.m_valid ? (float)s.m_hvs_metrics.m_y_601_8bit.m_psnr_hvsm : 0.0f;
	default: break;
	}

	return 0.0f;
}
