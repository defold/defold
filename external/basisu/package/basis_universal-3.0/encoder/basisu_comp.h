// basisu_comp.h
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
#include "basisu_frontend.h"
#include "basisu_backend.h"
#include "basisu_basis_file.h"
#include "../transcoder/basisu_transcoder.h"
#include "basisu_uastc_enc.h"
#include "basisu_uastc_hdr_4x4_enc.h"
#include "basisu_astc_hdr_6x6_enc.h"
#include "basisu_astc_ldr_encode.h"
#include "basisu_xbc7_encode.h"

#define BASISU_LIB_VERSION 300
#define BASISU_LIB_VERSION_STRING "3.00"

#ifndef BASISD_SUPPORT_KTX2
	#error BASISD_SUPPORT_KTX2 is undefined
#endif
#ifndef BASISD_SUPPORT_KTX2_ZSTD
	#error BASISD_SUPPORT_KTX2_ZSTD is undefined
#endif

#if !BASISD_SUPPORT_KTX2
	#error "BASISD_SUPPORT_KTX2 must be 1 (BASISD_SUPPORT_KTX2=0 is no longer supported)."
#endif

namespace basisu
{
	struct opencl_context;
	typedef opencl_context* opencl_context_ptr;
		
	// Allow block's color distance to increase by 1.5 while searching for an alternative nearby endpoint.
	const float BASISU_DEFAULT_ENDPOINT_RDO_THRESH = 1.5f; 
	
	// Allow block's color distance to increase by 1.25 while searching the selector history buffer for a close enough match.
	const float BASISU_DEFAULT_SELECTOR_RDO_THRESH = 1.25f; 

	const int BASISU_DEFAULT_QUALITY = 128;
	const float BASISU_DEFAULT_HYBRID_SEL_CB_QUALITY_THRESH = 2.0f;

	const uint32_t BASISU_MAX_IMAGE_DIMENSION = 16384;

	// 32-bit builds only (sizeof(void*) == 4: WASI and Emscripten wasm32, x86, -m32, 32-bit ARM): the max total source texels basis_compressor will compress, to avoid running out of the
	// address space mid-encode (the ASTC/XUASTC LDR encoders keep several KB per block - FT-ASTC-LDR-ENC-MEMORY-1). The higher limit is for
	// the simpler codecs (ETC1S, UASTC LDR 4x4, UASTC HDR 4x4, XUBC7) and for process_source_images(), which only prepares the images.
	// The count (get_final_level0_source_texels()): every source image's level 0 after any resampling/padding (the texels encoded at level 0).
	// read_source_images() checks it before it resamples, pads or makes its own working copies (file inputs: as each one is loaded), and again
	// at the end. basis_compressor::init() has already copied the caller's in-memory images (m_params = params) by then, so a caller that
	// may pass huge in-memory images should check first with check_32bit_source_texel_cap() (the Emscripten wrapper does, before init()).
	// The limits assume ~3.5-4 GB of usable address space (a 64-bit OS running a large-address-aware 32-bit exe). With less (a 32-bit Windows
	// OS, 32-bit ARM Linux at ~3 GB, wasm32 with Emscripten's default 2 GB maximum heap) an encode under the cap can still run out; mipmaps
	// (+33%) and per-thread memory aren't counted.
	const uint32_t BASISU_32BIT_MAX_SOURCE_TEXELS = 1024 * 1024 * 4;
	const uint32_t BASISU_32BIT_MAX_SOURCE_TEXELS_HIGHER_LIMIT = 1024 * 1024 * 12;

	// The original ETC1S specific (non-unified) quality level
	const uint32_t BASISU_QUALITY_MIN = 1; // note 0 is also technically valid in the code/API for ETC1S; the difference in quality is tiny (both result in very small codebooks)
	const uint32_t BASISU_QUALITY_MAX = 255;
		
	const uint32_t BASISU_MAX_ENDPOINT_CLUSTERS = basisu_frontend::cMaxEndpointClusters;
	const uint32_t BASISU_MAX_SELECTOR_CLUSTERS = basisu_frontend::cMaxSelectorClusters;

	// [1,100] are also the valid unified quality levels
	const uint32_t BASISU_XUASTC_QUALITY_MIN = 1;
	const uint32_t BASISU_XUASTC_QUALITY_MAX = 100;

	const uint32_t BASISU_MAX_SLICES = 0xFFFFFF;

	const int BASISU_RDO_UASTC_DICT_SIZE_DEFAULT = 4096; // 32768;
	const int BASISU_RDO_UASTC_DICT_SIZE_MIN = 64;
	const int BASISU_RDO_UASTC_DICT_SIZE_MAX = 65536;

	const float BASISU_XUASTC_LDR_DEFAULT_SHARPEN_AMOUNT = astc_ldr::SHARPEN_AMOUNT_DEF;
	const float BASISU_XUASTC_LDR_DEFAULT_SHARPEN_SIGMA = astc_ldr::SHARPEN_SIGMA_DEF;

	struct image_stats
	{
		image_stats()
		{
			clear();
		}

		void clear()
		{
			m_filename.clear();
			m_width = 0;
			m_height = 0;

			m_tex_format = texture_format::cInvalidTextureFormat;

			m_basis_rgb_avg_psnr = 0.0f;
			m_basis_rgba_avg_psnr = 0.0f;
			m_basis_a_avg_psnr = 0.0f;
			m_basis_luma_709_psnr = 0.0f;
			m_basis_luma_601_psnr = 0.0f;
			m_basis_luma_709_ssim = 0.0f;

			m_basis_rgb_avg_astc_hdr_log2_psnr = 0.0f;
			m_basis_rgb_avg_bc6h_psnr = 0.0f;
			m_basis_rgb_avg_bc6h_log2_psnr = 0.0f;

			m_bc7_rgb_avg_psnr = 0.0f;
			m_bc7_rgba_avg_psnr = 0.0f;
			m_bc7_a_avg_psnr = 0.0f;
			m_bc7_luma_709_psnr = 0.0f;
			m_bc7_luma_601_psnr = 0.0f;
			m_bc7_luma_709_ssim = 0.0f;
						
			m_best_etc1s_rgb_avg_psnr = 0.0f;
			m_best_etc1s_luma_709_psnr = 0.0f;
			m_best_etc1s_luma_601_psnr = 0.0f;
			m_best_etc1s_luma_709_ssim = 0.0f;

			m_hvs_metrics.clear();
			m_hvs_metrics_bc7.clear();

			m_opencl_failed = false;
		}

		std::string m_filename;
		uint32_t m_width;
		uint32_t m_height;

		// .basis/.ktx2 metrics
		
		// The texture_format the m_basis_* stats below were computed against: the transcoded ASTC HDR format for HDR,
		// or the transcoded ETC1S/UASTC/ASTC LDR format for LDR. (For XUBC7 this is the ASTC LDR transcode format, not
		// native BC7 - see the m_bc7_* stats for native BC7.) cInvalidTextureFormat if stats weren't computed.
		texture_format m_tex_format;

		// LDR formats: Transcoded ETC1S, UASTC LDR 4x4, or ASTC LDR 4x4-12x12 statistics
		// HDR formats: Transcoded ASTC HDR statistics
		// All ASTC based - so for XUBC7, these are transcoded statistics (not native BC7, see below)
		float m_basis_rgb_avg_psnr;   // LDR/HDR
		float m_basis_rgba_avg_psnr;  // not valid in HDR
		float m_basis_a_avg_psnr;     // not valid in HDR
		float m_basis_luma_709_psnr;  // not valid in HDR
		float m_basis_luma_601_psnr;  // not valid in HDR
		float m_basis_luma_709_ssim;  // not valid in HDR
		
		// HDR formats only: Transcoded ASTC HDR and BC6H statistics
		float m_basis_rgb_avg_astc_hdr_log2_psnr;	
		float m_basis_rgb_avg_bc6h_psnr;			
		float m_basis_rgb_avg_bc6h_log2_psnr;		

		// LDR formats: Transcoded BC7 statistics (native BC7 for XUBC7)
		float m_bc7_rgb_avg_psnr;
		float m_bc7_rgba_avg_psnr;
		float m_bc7_a_avg_psnr;
		float m_bc7_luma_709_psnr;
		float m_bc7_luma_601_psnr;
		float m_bc7_luma_709_ssim;

		psnr_hvs_metrics m_hvs_metrics;
		psnr_hvs_metrics m_hvs_metrics_bc7;
		
		// ETC1S only: Highest achievable quality ETC1S statistics, for development
		float m_best_etc1s_rgb_avg_psnr;
		float m_best_etc1s_luma_709_psnr;
		float m_best_etc1s_luma_601_psnr;
		float m_best_etc1s_luma_709_ssim;

		// true if OpenCL failed during compression
		bool m_opencl_failed;
	};

	enum class hdr_modes
	{
		// standard but constrained ASTC HDR 4x4 tex data that can be rapidly transcoded to BC6H
		cUASTC_HDR_4X4, 
		// standard RDO optimized or non-RDO (highest quality) ASTC HDR 6x6 tex data that can be rapidly re-encoded to BC6H
		cASTC_HDR_6X6,
		// a custom intermediate format based off ASTC HDR that can be rapidly decoded straight to ASTC HDR or re-encoded to BC6H
		cUASTC_HDR_6X6_INTERMEDIATE,
		cTotal
	};

	enum class xuastc_ldr_sharpen_mode
	{
		cDisabled = 0, // never sharpen mipmap levels before compression
		cOnlyLargestBlocks = 1, // only sharpen 10x8 or larger block sizes
		cAllBlockSizes = 2, // sharpen all block sizes

		cTotal
	};

	enum class xuastc_ldr_deblocking_mode
	{
		cDisabled = 0,				// no SCD, no deblocking filter, write no deblocking filter ID to ktx2/.basis file
		
		// cUseSCDAndFilteringOnlyLargestBlocks (the default) enables SCD + the deblocking filter (writes the deblocking filter ID to the ktx2/.basis file) on:
		// - block sizes with >= 80 texels (10x8 or larger), always (XUASTC LDR and ASTC LDR);
		// - block sizes with 40-64 texels (8x5, 8x6, 10x5, 10x6, 8x8) when the LRDO level in effect is > 20 (m_lrdo_level; 0 if LRDO isn't compiled in;
		//   XUASTC LDR and ASTC LDR), OR, XUASTC LDR only, the quality level is in [1,60) (m_quality_level); see
		//   basis_compressor::encode_slices_to_xuastc_or_astc_ldr().
		// Smaller block sizes (<= 36 texels, e.g. 6x6) never get it in this mode.
		cUseSCDAndFilteringOnlyLargestBlocks = 1,		// SCD+deblocking filter on 10x8 or larger block sizes, and on medium block sizes at higher LRDO levels (or, XUASTC LDR, lower quality levels) (default, see above)
		
		cUseSCDAndFilteringAllBlockSizes = 2,			// SCD+deblocking filter on all block sizes (not recommended, will overblur smaller blocks)

		cUseSCDNoFiltering = 3, // SCD enabled, but no filtering, all block sizes

		cNoSCDButEnableFilteringOnLargestBlocks = 4, // SCD disabled, but filtering enabled on larger block sizes, write a deblocking filter ID to ktx2/.basis file

		cNoSCDButEnableFilteringOnAllBlocks = 5, // SCD disabled, but filtering enabled on all block sizes, write a deblocking filter ID to ktx2/.basis file

		cTotal
	};

	enum class xuastc_ldr_astc_comp_selection
	{
		cAuto = 0,				// same as cASTCG (default)
		cBasisU,				// always available
		cASTCG,					// always available (portable SIMD ASTC LDR encoder)
		cASTCF,					// always available (fast ASTC LDR encoder)
		cBasisU_and_ASTCG,		// merge basisu+ASTCG
		cBasisU_and_ASTCF,		// merge basisu+ASTCF
		cUseAll,				// merge all available encoders (ASTCG+ASTCF+basisu)
		cASTCF_and_ASTCG,		// astcg + astcf, best per block, no basisu
		cAutoBasisUOrASTCF,		// legacy auto: automatically select between cBasisU (4x4 effort 0), cASTCF, or merging cBasisU+cASTCF by effort/block size/alpha (never uses ASTCG)
		cTotal
	};

	inline const char* xuastc_ldr_astc_comp_selection_to_str(xuastc_ldr_astc_comp_selection sel)
	{
		static_assert((uint32_t)xuastc_ldr_astc_comp_selection::cTotal == 9, "xuastc_ldr_astc_comp_selection changed: update xuastc_ldr_astc_comp_selection_to_str()");

		switch (sel)
		{
		case xuastc_ldr_astc_comp_selection::cAuto:
			return "cAuto (automatic: ASTCG portable SIMD ASTC LDR encoder)";
		case xuastc_ldr_astc_comp_selection::cBasisU:
			return "cBasisU (Basis Universal original ASTC LDR encoder)";
		case xuastc_ldr_astc_comp_selection::cASTCG:
			return "cASTCG (ASTCG portable SIMD ASTC LDR encoder)";
		case xuastc_ldr_astc_comp_selection::cASTCF:
			return "cASTCF (ASTCF fast ASTC LDR encoder)";
		case xuastc_ldr_astc_comp_selection::cBasisU_and_ASTCG:
			return "cBasisU_and_ASTCG (merge BasisU + ASTCG, best per block)";
		case xuastc_ldr_astc_comp_selection::cBasisU_and_ASTCF:
			return "cBasisU_and_ASTCF (merge BasisU + ASTCF, best per block)";
		case xuastc_ldr_astc_comp_selection::cUseAll:
			return "cUseAll (merge ASTCG + ASTCF + BasisU, best per block)";
		case xuastc_ldr_astc_comp_selection::cASTCF_and_ASTCG:
			return "cASTCF_and_ASTCG (merge ASTCG + ASTCF, best per block, no BasisU)";
		case xuastc_ldr_astc_comp_selection::cAutoBasisUOrASTCF:
			return "cAutoBasisUOrASTCF (legacy auto: BasisU 4x4 effort 0 / ASTCF / BasisU+ASTCF by effort, block size, and alpha; never ASTCG)";
		default:
			return "unknown";
		}
	}

	// basis_compressor_params::m_ensure_div4_mode and basis_compress_extra_params::m_ensure_div4_mode: what to do with a source image whose width or
	// height isn't divisible by 4 (see m_ensure_div4_mode). The values equal the C API's BU_ENSURE_DIV4_* values (basisu_wasm_api_common.h).
	// Note: distinct from basist::image_mip0_div4_mode (where cPointResample == 2 because the image transcoder has no filtered resize).
	enum class ensure_div4_mode : uint32_t
	{
		cNone = 0,			// leave the size alone (default)
		cReplicate = 1,		// enlarge by duplicating the right/bottom edge pixels (CLI -ensure_divisible_by_4_replicate)
		cResize = 2,		// resample to the next multiple of 4 per axis (CLI -ensure_divisible_by_4_resize)
		cPointResample = 3,	// enlarge to the next multiple of 4 per axis by point sampling / nearest-neighbor (CLI -ensure_divisible_by_4_point)

		cTotal
	};

	template<bool def>
	struct bool_param
	{
		bool_param() :
			m_value(def),
			m_changed(false)
		{
		}

		void clear()
		{
			m_value = def;
			m_changed = false;
		}

		operator bool() const
		{
			return m_value;
		}

		bool operator= (bool v)
		{
			m_value = v;
			m_changed = true;
			return m_value;
		}

		bool was_changed() const { return m_changed; }
		void set_changed(bool flag) { m_changed = flag; }

		bool m_value;
		bool m_changed;
	};

	template<typename T>
	struct param
	{
		param(T def, T min_v, T max_v) :
			m_value(def),
			m_def(def),
			m_min(min_v),
			m_max(max_v),
			m_changed(false)
		{
		}

		void clear()
		{
			m_value = m_def;
			m_changed = false;
		}

		operator T() const
		{
			return m_value;
		}

		T operator= (T v)
		{
			// TODO: For floating-point T (e.g., param<float>), clamp<T>() passes NaN through unclamped; guard std::isnan(v) -> m_def.
			m_value = clamp<T>(v, m_min, m_max);
			m_changed = true;
			return m_value;
		}

		T operator *= (T v)
		{
			m_value *= v;
			m_changed = true;
			return m_value;
		}

		bool was_changed() const { return m_changed; }
		void set_changed(bool flag) { m_changed = flag; }

		T m_value;
		T m_def;
		T m_min;
		T m_max;
		bool m_changed;
	};

	// True if fmt is a texture format the encoder can produce (and so a valid basis_compressor_params::set_format_mode() / basis_compress() mode).
	// An explicit whitelist (not a cTotalFormats range check): any format added to basist::basis_tex_format later (for example a format the
	// transcoder can only read from KTX2 files) is rejected here until it's classified.
	inline bool basis_tex_format_is_encodable(basist::basis_tex_format fmt)
	{
		// cBC1-cBC5/cBC7/cBC6H and cASTC_HDR_4x4/cASTC_HDR_5x4-cASTC_HDR_12x12 (KTX2-read-only formats) are deliberately not listed: the encoder can't produce them.
		static_assert((uint32_t)basist::basis_tex_format::cTotalFormats == 54, "basist::basis_tex_format changed: classify the new value(s) here");

		switch (fmt)
		{
		case basist::basis_tex_format::cETC1S:
		case basist::basis_tex_format::cUASTC_LDR_4x4:
		case basist::basis_tex_format::cUASTC_HDR_4x4:
		case basist::basis_tex_format::cASTC_HDR_6x6:
		case basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE:
		case basist::basis_tex_format::cXUASTC_LDR_4x4:
		case basist::basis_tex_format::cXUASTC_LDR_5x4:
		case basist::basis_tex_format::cXUASTC_LDR_5x5:
		case basist::basis_tex_format::cXUASTC_LDR_6x5:
		case basist::basis_tex_format::cXUASTC_LDR_6x6:
		case basist::basis_tex_format::cXUASTC_LDR_8x5:
		case basist::basis_tex_format::cXUASTC_LDR_8x6:
		case basist::basis_tex_format::cXUASTC_LDR_10x5:
		case basist::basis_tex_format::cXUASTC_LDR_10x6:
		case basist::basis_tex_format::cXUASTC_LDR_8x8:
		case basist::basis_tex_format::cXUASTC_LDR_10x8:
		case basist::basis_tex_format::cXUASTC_LDR_10x10:
		case basist::basis_tex_format::cXUASTC_LDR_12x10:
		case basist::basis_tex_format::cXUASTC_LDR_12x12:
		case basist::basis_tex_format::cASTC_LDR_4x4:
		case basist::basis_tex_format::cASTC_LDR_5x4:
		case basist::basis_tex_format::cASTC_LDR_5x5:
		case basist::basis_tex_format::cASTC_LDR_6x5:
		case basist::basis_tex_format::cASTC_LDR_6x6:
		case basist::basis_tex_format::cASTC_LDR_8x5:
		case basist::basis_tex_format::cASTC_LDR_8x6:
		case basist::basis_tex_format::cASTC_LDR_10x5:
		case basist::basis_tex_format::cASTC_LDR_10x6:
		case basist::basis_tex_format::cASTC_LDR_8x8:
		case basist::basis_tex_format::cASTC_LDR_10x8:
		case basist::basis_tex_format::cASTC_LDR_10x10:
		case basist::basis_tex_format::cASTC_LDR_12x10:
		case basist::basis_tex_format::cASTC_LDR_12x12:
		case basist::basis_tex_format::cXUBC7:
			return true;
		default:
			break;
		}

		return false;
	}

	// Low-level direct compressor parameters.
	// Also see basis_compress() below for a simplified C-style interface.
	struct basis_compressor_params
	{
		friend class basis_compressor;

		basis_compressor_params() :
			m_xuastc_or_astc_ldr_basis_tex_format(-1, -1, INT_MAX),
			// Note the ETC1S default compression/effort level is 2, not the command line default of 1.
			m_etc1s_compression_level((int)BASISU_DEFAULT_ETC1S_COMPRESSION_LEVEL, 0, (int)BASISU_MAX_ETC1S_COMPRESSION_LEVEL),
			m_selector_rdo_thresh(BASISU_DEFAULT_SELECTOR_RDO_THRESH, 0.0f, 1e+10f),
			m_endpoint_rdo_thresh(BASISU_DEFAULT_ENDPOINT_RDO_THRESH, 0.0f, 1e+10f),
			m_use_fast_metrics(-1, -1, 1),
			m_mip_scale(1.0f, .000125f, 4.0f),
			m_mip_smallest_dimension(1, 1, 16384),
			m_etc1s_max_endpoint_clusters(0),
			m_etc1s_max_selector_clusters(0),
			m_quality_level(-1),
			m_lrdo_level(0, 0, 100),
			m_lz_rdo_zstd_level(-1, INT_MIN, INT_MAX),
			m_pack_uastc_ldr_4x4_flags(cPackUASTCLevelDefault),
			m_rdo_uastc_ldr_4x4_quality_scalar(1.0f, 0.001f, 50.0f),
			m_rdo_uastc_ldr_4x4_dict_size(BASISU_RDO_UASTC_DICT_SIZE_DEFAULT, BASISU_RDO_UASTC_DICT_SIZE_MIN, BASISU_RDO_UASTC_DICT_SIZE_MAX),
			m_rdo_uastc_ldr_4x4_max_smooth_block_error_scale(UASTC_RDO_DEFAULT_SMOOTH_BLOCK_MAX_ERROR_SCALE, 1.0f, 300.0f),
			m_rdo_uastc_ldr_4x4_smooth_block_max_std_dev(UASTC_RDO_DEFAULT_MAX_SMOOTH_BLOCK_STD_DEV, .01f, 65536.0f),
			m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio(UASTC_RDO_DEFAULT_MAX_ALLOWED_RMS_INCREASE_RATIO, 1.0f, 100.0f),
			m_rdo_uastc_ldr_4x4_skip_block_rms_thresh(UASTC_RDO_DEFAULT_SKIP_BLOCK_RMS_THRESH, .01f, 100.0f),
			m_resample_width(0, 1, 16384),
			m_resample_height(0, 1, 16384),
			m_resample_factor(0.0f, .00125f, 100.0f),
			m_resample_filter_scale(1.0f, .000125f, 4.0f),
			m_ktx2_uastc_supercompression(basist::KTX2_SS_NONE),
			m_ktx2_zstd_supercompression_level(6, INT_MIN, INT_MAX),
			m_transcode_flags(0, 0, UINT32_MAX),
			m_ldr_hdr_upconversion_nit_multiplier(0.0f, 0.0f, basist::MAX_HALF_FLOAT),
			m_ldr_hdr_upconversion_black_bias(0.0f, 0.0f, 1.0f),
			m_xuastc_ldr_effort_level(astc_ldr::EFFORT_LEVEL_DEF, astc_ldr::EFFORT_LEVEL_MIN, astc_ldr::EFFORT_LEVEL_MAX),
			m_xuastc_ldr_syntax((int)basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd, (int)basist::astc_ldr_t::xuastc_ldr_syntax::cFullArith, (int)basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd),
			m_xuastc_ldr_deblocking_mode((int)xuastc_ldr_deblocking_mode::cUseSCDAndFilteringOnlyLargestBlocks, (int)xuastc_ldr_deblocking_mode::cDisabled, (int)xuastc_ldr_deblocking_mode::cTotal - 1),
			m_xuastc_ldr_num_deblocking_passes(256, 2, 256), // 256=automatic depending on XUASTC LDR effort level
			m_xuastc_ldr_max_stripes(astc_ldr::DEFAULT_MAX_STRIPES, 0, 16),
			m_xuastc_ldr_force_stripes(0, 0, 16),
			m_xuastc_ldr_sharpen_mode((int)xuastc_ldr_sharpen_mode::cDisabled, (int)xuastc_ldr_sharpen_mode::cDisabled, (int)xuastc_ldr_sharpen_mode::cAllBlockSizes),
			m_xuastc_ldr_sharpen_amount(BASISU_XUASTC_LDR_DEFAULT_SHARPEN_AMOUNT, 0.0f, astc_ldr::SHARPEN_AMOUNT_MAX),
			m_xuastc_ldr_sharpen_sigma(BASISU_XUASTC_LDR_DEFAULT_SHARPEN_SIGMA, astc_ldr::SHARPEN_SIGMA_MIN, astc_ldr::SHARPEN_SIGMA_MAX),
			m_xuastc_ldr_debug_block_x(-1, INT_MIN, INT_MAX), m_xuastc_ldr_debug_block_y(-1, INT_MIN, INT_MAX),
			m_xuastc_ldr_astc_comp_selection((int)xuastc_ldr_astc_comp_selection::cAuto, (int)xuastc_ldr_astc_comp_selection::cAuto, (int)xuastc_ldr_astc_comp_selection::cTotal - 1),
			m_xubc7_effort_level(xbc7::DEFAULT_EFFORT_LEVEL, 0, 10),
			m_xubc7_num_stripes(8, 1, 16),
			m_xubc7_encoder((int)xbc7::bc7_encoder_type::cBC7F, (int)xbc7::bc7_encoder_type::cBC7F, (int)xbc7::bc7_encoder_type::cBC7E_Scalar),
			m_xubc7_bc7e_scalar_level(xbc7::DEFAULT_BC7E_SCALAR_LEVEL, xbc7::BC7E_SCALAR_MIN_LEVEL, xbc7::BC7E_SCALAR_MAX_LEVEL),
			m_pJob_pool(nullptr)
		{
			clear();
		}

		void clear()
		{
			m_format_mode = basist::basis_tex_format::cETC1S;

			m_uastc.clear();
			m_hdr.clear();
			m_hdr_mode = hdr_modes::cUASTC_HDR_4X4;
			m_xuastc_or_astc_ldr_basis_tex_format = -1;

			m_use_opencl.clear();
			m_status_output.clear();

			m_source_filenames.clear();
			m_source_alpha_filenames.clear();

			m_source_images.clear();
			m_source_mipmap_images.clear();

			m_out_filename.clear();

			m_y_flip.clear();
			m_debug.clear();
			m_validate_etc1s.clear();
			m_debug_images.clear();
			m_perceptual.clear();
			m_no_selector_rdo.clear();
			m_selector_rdo_thresh.clear();
			m_read_source_images.clear();
			m_write_output_basis_or_ktx2_files.clear();
			m_etc1s_compression_level.clear();
			m_compute_stats.clear();
			m_psnr_hvs_m_stats.clear();
			m_print_stats.clear();
			m_use_fast_metrics.clear();
			m_verify_fast_metrics.clear();
			m_check_for_alpha.clear();
			m_force_alpha.clear();
			m_multithreading.clear();
			m_swizzle[0] = 0;
			m_swizzle[1] = 1;
			m_swizzle[2] = 2;
			m_swizzle[3] = 3;
			m_renormalize.clear();
			m_disable_hierarchical_endpoint_codebooks.clear();

			m_no_endpoint_rdo.clear();
			m_endpoint_rdo_thresh.clear();
						
			m_mip_gen.clear();
			m_mip_scale.clear();
			m_mip_filter = "kaiser";
			m_mip_scale = 1.0f;
			m_mip_srgb.clear();
			m_mip_premultiplied.clear();
			m_mip_renormalize.clear();
			m_mip_wrapping.clear();
			m_mip_fast.clear();
			m_mip_smallest_dimension.clear();

			m_etc1s_max_endpoint_clusters = 0;
			m_etc1s_max_selector_clusters = 0;
			m_quality_level = -1;
			m_lrdo_level.clear();
			m_lz_rdo_zstd_level.clear();
			m_astc_lzrdo_full_cands.clear();

			m_tex_type = basist::cBASISTexType2D;
			m_userdata0 = 0;
			m_userdata1 = 0;
			m_us_per_frame = 0;

			m_pack_uastc_ldr_4x4_flags = cPackUASTCLevelDefault;
			m_rdo_uastc_ldr_4x4.clear();
			m_rdo_uastc_ldr_4x4_quality_scalar.clear();
			m_rdo_uastc_ldr_4x4_max_smooth_block_error_scale.clear();
			m_rdo_uastc_ldr_4x4_smooth_block_max_std_dev.clear();
			m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio.clear();
			m_rdo_uastc_ldr_4x4_skip_block_rms_thresh.clear();
			m_rdo_uastc_ldr_4x4_favor_simpler_modes_in_rdo_mode.clear();
			m_rdo_uastc_ldr_4x4_multithreading.clear();

			m_resample_width.clear();
			m_resample_height.clear();
			m_resample_factor.clear();
			m_resample_filter = "tent";
			m_resample_filter_scale.clear();
			m_ensure_div4_mode = ensure_div4_mode::cNone;

			m_pGlobal_codebooks = nullptr;

			m_create_ktx2_file.clear();
			m_ktx2_uastc_supercompression = basist::KTX2_SS_NONE;
			m_key_values.clear();
			m_ktx2_zstd_supercompression_level.clear();
			m_ktx2_and_basis_srgb_transfer_function.clear();

			m_validate_output_data.clear();
			m_transcode_flags.clear();

			m_ldr_hdr_upconversion_srgb_to_linear.clear();

			m_hdr_favor_astc.clear();
			
			m_uastc_hdr_4x4_options.init();
			m_astc_hdr_6x6_options.clear();

			m_ldr_hdr_upconversion_nit_multiplier.clear();
			m_ldr_hdr_upconversion_black_bias.clear();

			m_xuastc_ldr_effort_level.clear();
			m_xuastc_ldr_use_dct.clear();
			m_xuastc_ldr_rdo_tuning.clear();
			m_xuastc_ldr_force_disable_subsets.clear();
			m_xuastc_ldr_force_disable_rgb_dual_plane.clear();
			m_xuastc_ldr_syntax.clear();

			m_xuastc_ldr_debug_block_x.clear();
			m_xuastc_ldr_debug_block_y.clear();
			
			// 4/26/2026: The default ASTC/XUASTC/XUBC7/DDS creation LDR channel weights are now 9,11,1 - this looks a lot better for photos vs. 1,1,1.
			// The challenge with this new default: developers compressing normal maps or non-sRGB content must now override these channel weights to 1,1,1,1.
			set_ldr_srgb_channel_weights(true);

			m_xuastc_ldr_blurring.clear();
			m_xuastc_ldr_astc_comp_selection.clear();
			m_xuastc_ldr_astcg_watchdog.clear();
			m_allow_non_deterministic.clear();
			m_xuastc_ldr_sharpen_mode.clear();
			m_xuastc_ldr_sharpen_amount.clear();
			m_xuastc_ldr_sharpen_sigma.clear();

			m_xuastc_ldr_deblocking_mode.clear();
			m_xuastc_ldr_num_deblocking_passes.clear();
			m_xuastc_ldr_heavy_subset_usage.clear();
			m_xuastc_ldr_self_validate.clear();
			m_xuastc_ldr_max_stripes.clear();
			m_xuastc_ldr_force_stripes.clear();
			m_xuastc_ldr_parallel_stripes.clear();
			m_xuastc_ldr_model_priming.clear();
			m_xuastc_ldr_tuned_zstd.clear();
			m_xuastc_ldr_dpcm_weight_refit.clear();

			m_xubc7_effort_level.clear();
			m_xubc7_num_stripes.clear();
			m_xubc7_encoder.clear();
			m_xubc7_bc7e_scalar_level.clear();
			m_xubc7_exact_opaque_alpha.clear();
									
			m_pJob_pool = nullptr;
		}
				
		// Configures the compressor's mode by setting the proper parameters (which were preserved for backwards compatibility with old code).
		// This is the preferred way of controlling which codec mode the compressor will select.
		// Returns false if mode isn't a format the encoder can produce (a caller error): nothing is changed in that case.
		bool set_format_mode(basist::basis_tex_format mode)
		{
			if (!basis_tex_format_is_encodable(mode))
			{
				// Not a format the encoder can produce (caller error): leave the parameters unchanged.
				BASISU_ASSERT_CALLER_ERROR();
				return false;
			}

			switch (mode)
			{
			case basist::basis_tex_format::cETC1S:
			{
				// ETC1S
				m_xuastc_or_astc_ldr_basis_tex_format = -1;
				m_hdr = false;
				m_uastc = false;
				m_hdr_mode = hdr_modes::cUASTC_HDR_4X4; // doesn't matter
				break;
			}
			case basist::basis_tex_format::cUASTC_LDR_4x4:
			{
				// UASTC LDR 4x4
				m_xuastc_or_astc_ldr_basis_tex_format = -1;
				m_hdr = false;
				m_uastc = true;
				m_hdr_mode = hdr_modes::cUASTC_HDR_4X4; // doesn't matter
				break;
			}
			case basist::basis_tex_format::cUASTC_HDR_4x4:
			{
				// UASTC HDR 4x4
				m_xuastc_or_astc_ldr_basis_tex_format = -1;
				m_hdr = true;
				m_uastc = true;
				m_hdr_mode = hdr_modes::cUASTC_HDR_4X4;
				break;
			}
			case basist::basis_tex_format::cASTC_HDR_6x6:
			{
				// ASTC HDR 6x6
				m_xuastc_or_astc_ldr_basis_tex_format = -1;
				m_hdr = true;
				m_uastc = true;
				m_hdr_mode = hdr_modes::cASTC_HDR_6X6;
				break;
			}
			case basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE:
			{
				// UASTC HDR 6x6
				m_xuastc_or_astc_ldr_basis_tex_format = -1;
				m_hdr = true;
				m_uastc = true;
				m_hdr_mode = hdr_modes::cUASTC_HDR_6X6_INTERMEDIATE;
				break;
			}
			case basist::basis_tex_format::cXUASTC_LDR_4x4:
			case basist::basis_tex_format::cXUASTC_LDR_5x4:
			case basist::basis_tex_format::cXUASTC_LDR_5x5:
			case basist::basis_tex_format::cXUASTC_LDR_6x5:
			case basist::basis_tex_format::cXUASTC_LDR_6x6:
			case basist::basis_tex_format::cXUASTC_LDR_8x5:
			case basist::basis_tex_format::cXUASTC_LDR_8x6:
			case basist::basis_tex_format::cXUASTC_LDR_10x5:
			case basist::basis_tex_format::cXUASTC_LDR_10x6:
			case basist::basis_tex_format::cXUASTC_LDR_8x8:
			case basist::basis_tex_format::cXUASTC_LDR_10x8:
			case basist::basis_tex_format::cXUASTC_LDR_10x10:
			case basist::basis_tex_format::cXUASTC_LDR_12x10:
			case basist::basis_tex_format::cXUASTC_LDR_12x12:
			case basist::basis_tex_format::cASTC_LDR_4x4:
			case basist::basis_tex_format::cASTC_LDR_5x4:
			case basist::basis_tex_format::cASTC_LDR_5x5:
			case basist::basis_tex_format::cASTC_LDR_6x5:
			case basist::basis_tex_format::cASTC_LDR_6x6:
			case basist::basis_tex_format::cASTC_LDR_8x5:
			case basist::basis_tex_format::cASTC_LDR_8x6:
			case basist::basis_tex_format::cASTC_LDR_10x5:
			case basist::basis_tex_format::cASTC_LDR_10x6:
			case basist::basis_tex_format::cASTC_LDR_8x8:
			case basist::basis_tex_format::cASTC_LDR_10x8:
			case basist::basis_tex_format::cASTC_LDR_10x10:
			case basist::basis_tex_format::cASTC_LDR_12x10:
			case basist::basis_tex_format::cASTC_LDR_12x12:
			{
				// ASTC LDR 4x4-12x12 or XUASTC LDR 4x4-12x12
				m_xuastc_or_astc_ldr_basis_tex_format = (int)mode;
				m_hdr = false;
				m_uastc = true;
				m_hdr_mode = hdr_modes::cUASTC_HDR_4X4; // doesn't matter
				break;
			}
			case basist::basis_tex_format::cXUBC7:
			{
				// XUBC7
				m_xuastc_or_astc_ldr_basis_tex_format = -1;
				m_hdr = false;
				m_uastc = true;
				m_hdr_mode = hdr_modes::cUASTC_HDR_4X4; // doesn't matter
				break;
			}
			default:
				// Unreachable: basis_tex_format_is_encodable() and this switch must list the same formats.
				BASISU_ASSERT(0);
				return false;
			}

			m_format_mode = mode;
			return true;
		}

		// Like set_format_mode() but also sets the effort and quality parameters appropriately for the selected mode.
		// "Effort" (perf. vs. highest achievable quality) and "quality" (quality vs. bitrate) parameters are now mode dependent.
		// Effort ranges from [0,10] and quality ranges from [1,100], unless they are -1 in which case you get the codec's default settings.
		bool set_format_mode_and_effort(basist::basis_tex_format mode, int effort = -1, bool set_defaults = true);
		bool set_format_mode_and_quality_effort(basist::basis_tex_format mode, int quality = -1, int effort = -1, bool set_defaults = true);

		// Sets all the sRGB-related options (m_perceptual, m_mip_srgb, m_ktx2_and_basis_srgb_transfer_function) to the specified value.
		// If m_perceptual is true, the encoder assumes the input is sRGB photographic-like data and optimizes for perceptual quality. If false, the encoder assumes the input is linear data and optimizes for PSNR.
		// For ASTC/XUASTC LDR and XUBC7, also see the channel weights below (m_ldr_channel_weights) and the set_ldr_srgb_channel_weights(bool srgb_flag) helper method. The channel weights default to 9,11,1,11 (perceptual).
		void set_srgb_options(bool srgb_flag)
		{
			m_perceptual = srgb_flag;
			m_mip_srgb = srgb_flag;
			m_ktx2_and_basis_srgb_transfer_function = srgb_flag;
		}
		
		// Simpler helpers - I wish this was easier, but backwards API compat is also valuable.
		bool is_etc1s() const
		{
			return !m_uastc;
		}

		bool is_uastc_ldr_4x4() const
		{
			return m_uastc && !m_hdr && (m_xuastc_or_astc_ldr_basis_tex_format == -1);
		}

		bool is_uastc_hdr_4x4() const
		{
			return m_uastc && m_hdr && (m_hdr_mode == hdr_modes::cUASTC_HDR_4X4);
		}

		bool is_xubc7() const
		{
			return m_uastc && (m_format_mode == basist::basis_tex_format::cXUBC7);
		}
												
		// By default we generate LDR ETC1S data. 
		// Ideally call set_format_mode() above instead of directly manipulating the below fields. These individual parameters are for backwards API compatibility. 
		//   - If m_uastc is false you get ETC1S (the default).
		//   - If m_format_mode==cXUBC7, we generate XUBC7 data (lossy or lossless supercompressed 8bpp)
		//   - If m_uastc is true, and m_hdr is not true, and m_xuastc_or_astc_ldr_basis_tex_format==-1, we generate UASTC 4x4 LDR data (8bpp with or without RDO). 
		//   - If m_uastc is true, and m_hdr is not true, and m_xuastc_or_astc_ldr_basis_tex_format!=-1, we generate XUASTC 4x4-12x12 or ASTC 4x4-12x12 LDR data, controlled by m_xuastc_or_astc_ldr_basis_tex_format.
		//   - If m_uastc is true and m_hdr is true, we generate 4x4 or 6x6 HDR data, controlled by m_hdr_mode.
				
		// True to generate UASTC .basis/.KTX2 file data, otherwise ETC1S.
		// Should be true for any non-ETC1S format (UASTC 4x4 LDR, UASTC 4x4 HDR, RDO ASTC 6x6 HDR, UASTC 6x6 HDR, or ASTC/XUASTC LDR 4x4-12x12).
		// Note: Ideally call set_format_mode() or set_format_mode_and_quality_effort() above instead. 
		// Many of these individual parameters are for backwards API compatibility.
		bool_param<false> m_uastc;

		// Set m_hdr to true to switch to UASTC HDR mode. m_hdr_mode then controls which format is output.
		// m_hdr_mode then controls which format is output (4x4, 6x6, or 6x6 intermediate).
		// Note: Ideally call set_format_mode() instead. This is for backwards API compatibility.
		bool_param<false> m_hdr;
				
		// If m_hdr is true, this specifies which mode we operate in (currently UASTC 4x4 HDR or ASTC 6x6 HDR). Defaults to UASTC 4x4 HDR for backwards compatibility.
		// Note: Ideally call set_format_mode() instead. This is for backwards API compatibility.
		hdr_modes m_hdr_mode;

		// If not -1: Generate XUASTC or ASTC LDR 4x4-12x12 files in the specified basis_tex_format (which also sets the ASTC block size). If -1 (the default), don't generate XUASTC/ASTC LDR files.
		// m_uastc must also be set to true if this is not -1.
		// Note: Ideally call set_format_mode() instead.
		param<int> m_xuastc_or_astc_ldr_basis_tex_format; // enum basis_tex_format
		
		// True to enable OpenCL if it's available. The compressor will fall back to CPU encoding if something goes wrong.
		bool_param<false> m_use_opencl;

		// If m_read_source_images is true, m_source_filenames (and optionally m_source_alpha_filenames) contains the filenames of PNG etc. images to read. 
		// Otherwise, the compressor processes the images in m_source_images or m_source_images_hdr.
		basisu::vector<std::string> m_source_filenames;
		basisu::vector<std::string> m_source_alpha_filenames;
		
		// An array of 2D LDR/SDR source images.
		basisu::vector<image> m_source_images;
		
		// An array of 2D HDR source images.
		basisu::vector<imagef> m_source_images_hdr;
				
		// Stores mipmaps starting from level 1. Level 0 is still stored in m_source_images, as usual.
		// If m_source_mipmaps isn't empty, automatic mipmap generation isn't done. m_source_mipmaps.size() MUST equal m_source_images.size() or the compressor returns an error.
		// These levels get level 0's source processing: m_renormalize, m_y_flip, the swizzle (m_swizzle), and with m_check_for_alpha off their
		// alpha is forced to 255. Resampling (m_resample_width/height, m_resample_factor) only resizes level 0, so it fails with supplied levels.
		// A DDS source file's mipmap levels are loaded into these vectors too.
		// Each image's chain must be a real mip chain of its own level 0 (w0 x h0): level l is exactly max(1, w0 >> l) x max(1, h0 >> l), and no
		// level follows 1x1. The compressor checks this for every texture type and container before compressing (cECFailedValidating otherwise).
		basisu::vector< basisu::vector<image> > m_source_mipmap_images;

		basisu::vector< basisu::vector<imagef> > m_source_mipmap_images_hdr;
						
		// Filename of the output basis/ktx2 file
		std::string m_out_filename;

		// The params are done this way so we can detect when the user has explictly changed them.

		// Flip images across Y axis (bottom-left origin). KTX2 output records it as KTXorientation "ru" (not for cubemaps, whose faces KTX2
		// requires to be "rd"); .basis output sets cBASISHeaderFlagYFlipped.
		bool_param<false> m_y_flip;

		// If true, the compressor will print basis status to stdout during compression.
		bool_param<true> m_status_output;
		
		// Output debug information during compression
		bool_param<false> m_debug;
		
		// Low-level ETC1S data validation during encoding (slower/development).
		bool_param<false> m_validate_etc1s;
		
		// m_debug_images is pretty slow
		bool_param<false> m_debug_images;

		// ETC1S compression effort level, from 0 to BASISU_MAX_ETC1S_COMPRESSION_LEVEL (higher is slower). 
		// This parameter controls numerous internal encoding speed vs. compression efficiency/performance tradeoffs.
		// Note this is NOT the same as the ETC1S quality level, and most users shouldn't change this.
		param<int> m_etc1s_compression_level;
						
		// Use perceptual sRGB colorspace metrics instead of linear.
		// Note: You probably also want to set m_ktx2_srgb_transfer_func to match.
		// Prefer calling set_srgb_options() instead, so all the sRGB-related/perceptual encoding related options are set together and consistently.
		bool_param<true> m_perceptual;

		// Disable selector RDO, for faster compression but larger files
		bool_param<false> m_no_selector_rdo;
		param<float> m_selector_rdo_thresh;

		bool_param<false> m_no_endpoint_rdo;
		param<float> m_endpoint_rdo_thresh;

		// Read source images from m_source_filenames/m_source_alpha_filenames
		bool_param<false> m_read_source_images;

		// Write the output basis/ktx2 file to disk using m_out_filename
		bool_param<false> m_write_output_basis_or_ktx2_files;
								
		// Compute and display image metrics 
		bool_param<false> m_compute_stats;
		bool_param<false> m_psnr_hvs_m_stats;

		// Print stats to stdout, if m_compute_stats is true.
		bool_param<true> m_print_stats;

		// Tri-state override for fast LDR PSNR / PSNR-HVS metrics (0-ULP on standard IEEE-754 float32 builds;
		// see encoder/basisu_metrics_fast.h for Win32 x86 HVS-M / x87 / FMA caveats):
		// -1 = follow global default (basisu_get_use_fast_metrics(), initialized from BASISU_DEFAULT_USE_FAST_METRICS, default 1),
		//  0 = force untouched reference oracle, 1 = force fast SIMD/scalar path (strictly single-threaded).
		// Applies to final slice/codec stats as well as internal ASTC LDR / XUBC7 debug metric prints.
		param<int> m_use_fast_metrics;

		// Optional live verification (also triggered if global basisu_get_verify_fast_metrics() is true):
		// on LDR encodes when m_compute_stats is true, run BOTH untouched oracle and fast metrics and fail
		// process() with cECFailedWritingOutput (logging via error_printf) on any unexpected mismatch
		// (0-ULP strict on standard IEEE-754 float32 builds; Win32 x86/x87/FMA aware). Ignored for HDR.
		bool_param<false> m_verify_fast_metrics;
		
		// Check to see if any input image has an alpha channel, if so then the output basis/ktx2 file will have alpha channels. If false: all image source alpha is slammed to 255.
		bool_param<true> m_check_for_alpha;
		
		// Always put alpha slices in the output basis/ktx2 file, even when the input doesn't have alpha
		bool_param<false> m_force_alpha; 

		// True to enable multithreading in various compressors. 
		// Note currently, some compressors (like ASTC/XUASTC LDR) will utilize threading anyway if the job pool is more than one thread.
		bool_param<true> m_multithreading;
		
		// Split the R channel to RGB and the G channel to alpha, then write a basis/ktx2 file with alpha channels
		uint8_t m_swizzle[4];

		// Renormalize the INPUT normal map's normals (LDR only; RGB = XYZ): level 0 of every source image, and any supplied mipmap levels
		// (m_source_mipmap_images, or a DDS file's mip chain), before the swizzle. Fixes source normals that aren't unit length. See also
		// m_mip_renormalize, which renormalizes generated mipmap levels.
		// Level 0 is renormalized once, after all resampling (m_resample_width/height, m_resample_factor, m_ensure_div4_mode), which changes
		// normal lengths: source prep is y-flip, resampling/padding, renormalize, swizzle, alpha.
		bool_param<false> m_renormalize;

		// If true the front end will not use 2 level endpoint codebook searching, for slightly higher quality but much slower execution.
		// Note some m_etc1s_compression_level's disable this automatically.
		bool_param<false> m_disable_hierarchical_endpoint_codebooks;
						
		// mipmap generation parameters. They only affect generated mipmap levels, with one exception: m_mip_wrapping also sets the edge mode of
		// m_ensure_div4_mode's cResize resize (and of every resampling pass done with cResize on). Without cResize, source resampling
		// (m_resample_width/height, m_resample_factor) uses m_resample_filter and m_resample_filter_scale and always clamps.
		bool_param<false> m_mip_gen;
		param<float> m_mip_scale;
		std::string m_mip_filter;
		bool_param<true> m_mip_srgb;			// 4/26/2026: defaulting this to true to match the defaults for m_perceptual and m_ktx2_and_basis_srgb_transfer_function
		bool_param<true> m_mip_premultiplied;	// not currently supported
		bool_param<false> m_mip_renormalize;	// renormalize each GENERATED mipmap level (averaging unit normals shortens them); no effect on supplied levels. LDR only. The levels are made from the swizzled level 0, so with a non-identity m_swizzle the swizzled RGB is renormalized (a warning is printed)
		bool_param<false> m_mip_wrapping;	// false (default) = clamp addressing at the image borders; true = wrap (tiling textures). Also used by the m_ensure_div4_mode cResize resize. CLI -mip_wrap / -mip_clamp. The simplified C API sets it from cFlagGenMipsWrap/cFlagGenMipsClamp.
		bool_param<true> m_mip_fast;
		param<int> m_mip_smallest_dimension;
						
		// ETC1S codebook size (quality) control. 
		// If m_quality_level (previously named m_etc1s_quality_level) != -1, it controls the quality level. It ranges from [1,255] or [BASISU_QUALITY_MIN, BASISU_QUALITY_MAX].
		// Otherwise m_etc1s_max_endpoint_clusters/m_etc1s_max_selector_clusters control the codebook sizes directly: set both to [1,BASISU_MAX_ENDPOINT_CLUSTERS]
		// and [1,BASISU_MAX_SELECTOR_CLUSTERS]. If both are 0 (the default), quality level BASISU_DEFAULT_QUALITY (128) is used, like the basisu command line tool.
		// Setting only one of them, or one outside its range, while m_quality_level is -1 is an error.
		uint32_t m_etc1s_max_endpoint_clusters;
		uint32_t m_etc1s_max_selector_clusters;

		// Quality level (bitrate vs. distortion tradeoff) control for ETC1S or XUASTC LDR 4x4-12x12. 
		// ETC1S: [1,255] or [BASISU_QUALITY_MIN, BASISU_QUALITY_MAX] controls quality vs. bitrate. If -1 (the default), m_etc1s_max_endpoint_clusters and m_etc1s_max_selector_clusters
		// control the codebook sizes directly if both are set; if neither is set (both 0, the default), quality level BASISU_DEFAULT_QUALITY (128) is used.
		// XUASTC LDR: Must not be -1 for DCT.
		// XUBC7: -1 or 100=no DCT, [1,99]=DCT
		int m_quality_level; 

		// LRDO level: the codec-independent lossy RDO (rate-distortion optimization) level, [0,100] in integer steps, 0 = off (the default), higher = smaller
		// files with more distortion, 100 = strongest. One parameter for every codec with lossy RDO (like m_quality_level for quality); formats without
		// LRDO ignore it. Currently used by:
		// - XUASTC LDR 4x4-12x12: the lossy RDO supercompressor, all profiles (m_xuastc_ldr_syntax = cFullArith, cHybridArithZStd or cFullZStd). Only
		//   available if the encoder was compiled with BASISU_SUPPORT_XUASTC_LDR_LRDO=1 (see astc_ldr::is_xuastc_ldr_rdo_supported()); otherwise a nonzero
		//   level is ignored with a warning.
		//   Low-level tuning: m_xuastc_ldr_rdo_tuning.
		// - ASTC LDR 4x4-12x12 (plain ASTC): the LZ-RDO stage, which rewrites the ASTC blocks so the file compresses smaller with Zstd (KTX2 Zstd
		//   supercompression; its rate model assumes the Zstd level picked by m_lz_rdo_zstd_level). It shares XUASTC LDR's RDO code and tuning, so it has
		//   the same BASISU_SUPPORT_XUASTC_LDR_LRDO=1 requirement and warning.
		// - XUBC7: the XUBC7 RDO (xbc7::pack_options::set_rdo_level()), always available.
		// Command line tool: -lrdo N
		param<int> m_lrdo_level;

		// Plain ASTC LDR LZ-RDO (m_lrdo_level > 0): the Zstd level its rate model assumes (that level's min match and window). -1 (the default) = follow
		// the file: m_ktx2_zstd_supercompression_level for Zstd-supercompressed KTX2 output (m_create_ktx2_file with KTX2_SS_ZSTANDARD), else 6 (no Zstd
		// in the file: the stage still runs and models level 6, as the output may be compressed later with Zstd or Deflate). >= 0 = use this level
		// (ZSTD_compress()'s meaning: 0 = 3, > 22 = 22); for callers that apply their own Zstd to an uncompressed output (e.g. basisu_pack's KTX2 writer
		// at -ktx2_zstandard_level). Values below -1 are invalid (negative Zstd levels can't be modeled through this field):
		// with plain ASTC LDR and m_lrdo_level > 0 (LRDO compiled in), process() then fails with cECFailedInvalidParameters (Debug builds assert first). Ignored by other formats.
		// Command line tool: none (basisu follows the file's level).
		param<int> m_lz_rdo_zstd_level;

		// Plain ASTC LDR LZ-RDO (m_lrdo_level > 0) with the astcg encoder selected (m_xuastc_ldr_astc_comp_selection auto or any mode with astcg):
		// also offer full 2D ASTC LDR blocks from astcg (outside the XUASTC LDR subset too) as whole-block candidates (default: true). Ignored otherwise.
		// Command line tool: -astc_lzrdo_full_cands / -astc_lzrdo_no_full_cands.
		bool_param<true> m_astc_lzrdo_full_cands;
		
		// m_tex_type, m_userdata0, m_userdata1, m_framerate - These fields go directly into the .basis file header.
		basist::basis_texture_type m_tex_type;
		uint32_t m_userdata0;
		uint32_t m_userdata1;
		uint32_t m_us_per_frame;

		// UASTC LDR 4x4 parameters
		// cPackUASTCLevelDefault, etc.
		uint32_t m_pack_uastc_ldr_4x4_flags;
		bool_param<false> m_rdo_uastc_ldr_4x4;
		param<float> m_rdo_uastc_ldr_4x4_quality_scalar; // RDO lambda for UASTC 4x4 LDR
		param<int> m_rdo_uastc_ldr_4x4_dict_size;
		param<float> m_rdo_uastc_ldr_4x4_max_smooth_block_error_scale;
		param<float> m_rdo_uastc_ldr_4x4_smooth_block_max_std_dev;
		// Max allowed RMS error increase ratio per block during UASTC LDR 4x4 RDO post-processing.
		// Range [1.0, 100.0] (1.0=no increase allowed, 1.05=5% increase allowed, etc.); default UASTC_RDO_DEFAULT_MAX_ALLOWED_RMS_INCREASE_RATIO (10.0).
		param<float> m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio;
		// Blocks with RMS error at or above this threshold are completely skipped by UASTC LDR 4x4 RDO post-processing.
		// Range [0.01, 100.0]; default UASTC_RDO_DEFAULT_SKIP_BLOCK_RMS_THRESH (8.0).
		param<float> m_rdo_uastc_ldr_4x4_skip_block_rms_thresh;
		// When true (default) and m_rdo_uastc_ldr_4x4 is enabled, passes cPackUASTCFavorSimplerModes to favor simpler UASTC modes for better LZ compressibility.
		// Command line tool: -uastc_rdo_f disables this.
		bool_param<true> m_rdo_uastc_ldr_4x4_favor_simpler_modes_in_rdo_mode;
		bool_param<true> m_rdo_uastc_ldr_4x4_multithreading;

		// Resample input texture after loading (level 0 only: fails with supplied mipmap levels, m_source_mipmap_images or a DDS file's mips).
		// With status output, one "Resampled source image N ... from WxH to WxH: ..." line per image says what was done (the filter, its scale,
		// edges, colorspace, channels, -renorm, the swizzle); combined with m_ensure_div4_mode, when that changes the size, it's the one "Resized ..." / "Resampled and padded ..." line instead (one line per changed image).
		// m_resample_factor 0 or below is clamped to its minimum (resampling ON, a tiny image): the CLIs reject it; 0 never means off here.
		param<int> m_resample_width;
		param<int> m_resample_height;
		param<float> m_resample_factor;

		// The filter used by resampling (m_resample_width/height, m_resample_factor, m_ensure_div4_mode's cResize): a basisu_resample_filters.cpp filter name (case-sensitive;
		// an unknown name fails init()/process(): see find_resample_filter(), get_resample_filter_names()), and its kernel scale (0.000125-4.0,
		// < 1.0 sharper, > 1.0 blurrier; a scale too narrow for a resize falls back to 1.0, with one warning per output file, see image_resample()).
		// Defaults: "tent" (bilinear when enlarging, a triangle-weighted average when shrinking) and 1.0. m_resample_width/height and
		// m_resample_factor always clamp the edges, whatever m_mip_wrapping says, unless cResize is on: then every resampling pass follows
		// m_mip_wrapping (default clamp).
		// No other m_mip_* setting plays a part.
		// LDR: filtered in linear light for sRGB data (m_perceptual), on plain values otherwise; alpha is filtered straight (not premultiplied).
		// "box" gives the LDR output of older versions, which always used box (nearest neighbour when enlarging), except with m_renormalize or
		// a swizzle: older versions renormalized and swizzled before resampling, now resampling comes first.
		// HDR (incl. LDR upconverted to HDR): always "tent" with m_resample_filter_scale. If m_resample_filter is something else, it's ignored
		// with one warning per basis_compressor run (one output file; stdout; its text names the CLI option, -resample_filter) when an
		// HDR image is resampled.
		std::string m_resample_filter;
		param<float> m_resample_filter_scale;

		// Make each source image's width and height divisible by 4 (level 0, after any resampling), before compression. The enlarged image IS the
		// texture: the output files (.basis, .ktx2, .dds) record the new size, and generated mips follow it. For D3D10/11/12 devices that need a
		// block-compressed (BC) texture's top mip level to be divisible by 4 (D3D12_FEATURE_DATA_D3D12_OPTIONS8::UnalignedBlockTexturesSupported
		// = FALSE, see https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_feature_data_d3d12_options8). An image that is
		// already divisible by 4 is untouched. Default ensure_div4_mode::cNone; cTotal or above fails init()/process() (a caller error).
		// - cReplicate (CLI -ensure_divisible_by_4_replicate): enlarge by duplicating the right/bottom edge pixels (on the right and at the end of
		//   the stored rows, so the image starts at texel (0,0) and V=0 is its first row: its bottom row with m_y_flip). Not for tiling
		//   textures (the duplicated edge breaks the wrap): use cResize with m_mip_wrapping for those. Prints one "Enlarged ..." line per
		//   image with status output ("from" is the size before any resampling; after a resample it's one "Resampled and padded ..." line
		//   that describes the resample too).
		// - cResize (CLI -ensure_divisible_by_4_resize): resample to D = (S + 3) & ~3 on each axis independently (61x37 -> 64x40; a non-square
		//   cube face becomes square: 61x62 -> 64x64; small images stretch the most: 5 -> 8 is +60%), with m_resample_filter and
		//   m_resample_filter_scale (default tent): LDR in linear light for sRGB data (m_perceptual), HDR always tent. The edges follow
		//   m_mip_wrapping: clamped by default, wrapped with m_mip_wrapping = true (CLI -mip_wrap; use it for tiling textures). With
		//   m_renormalize (LDR) the image is renormalized afterwards. Combined with m_resample_width/height or m_resample_factor it's ONE pass
		//   straight to the resample size rounded up to multiples of 4 (the size limit is applied first; 16384 is a multiple of 4); that pass
		//   follows m_mip_wrapping too, also when the resample size is already divisible by 4 (then it's a "Resampled ..." line). Prints one
		//   "Resized ..." line per resized image with status output.
		// - cPointResample (CLI -ensure_divisible_by_4_point): enlarge to D = (S + 3) & ~3 on each axis independently using nearest-neighbor
		//   point sampling (exact 64-bit integer texel-center mapping matching basist::image_mip0_div4_mode::cPointResample), for both LDR and HDR.
		//   Copies raw source texels with zero filtering, zero blur/ringing, and zero color-space conversion; spreads the 1-3 duplicated columns/rows
		//   across the image rather than clustering them at the right/bottom border. Independent of m_resample_filter, m_resample_filter_scale, and
		//   m_mip_wrapping. Prints one "Enlarged ..." line per image with status output (or "Resampled and point-resampled ..." after -resample).
		// Images with supplied mipmap levels (m_source_mipmap_images, a DDS file's mips) are never changed: they get a warning (stdout) if they
		// aren't divisible by 4. Order: m_y_flip, then resampling and the resize, then the padding or point-resampling, then m_renormalize and the swizzle.
		ensure_div4_mode m_ensure_div4_mode = ensure_div4_mode::cNone;

		// ETC1S global codebook control
		const basist::basisu_lowlevel_etc1s_transcoder *m_pGlobal_codebooks;

		// .basis or .KTX2 key value fields. Each key: at least 1 byte plus its zero terminator (m_key's last byte), no other zero byte; a value may hold
		// any bytes. A key given twice with the same value is written once; the same key with different values (or a bad key) fails process(), a
		// caller error (basisu::check_and_dedup_key_values(), KTX 2.0 section 3.11). Keys made only of 0x7F bytes are reserved for the KTX2
		// writer's alignment padding key: with KTX2 output process() fails (cECFailedCreateKTX2File) on one (basis_compress_is_ktx2_padding_key()).
		// KTX2 sorts the keys by Unicode code point; its writer's
		// KTXwriter, KTXorientation and LDR upconversion keys replace entries of the same name, and an HDR KTXmapRange here must equal the writer's.
		// A file may have at most basist::BASISU_MAX_KEY_VALUE_ENTRIES (4096) entries, including the ones the encoder adds itself (BasisULibVers,
		// KTXwriter, KTXorientation, DeblockFilterID, the HDR keys, and for KTX2 without supercompression one slot kept for the padding key), so
		// the caller's limit is a few entries lower (e.g. 4094 for plain UASTC LDR 4x4 KTX2); more fails process(), a caller error.
		basist::key_value_vec m_key_values;

		// KTX2 specific parameters.
		// Internally, the compressor always creates a .basis file then it converts that losslessly to KTX2.
		bool_param<false> m_create_ktx2_file;
		basist::ktx2_supercompression m_ktx2_uastc_supercompression;
		param<int> m_ktx2_zstd_supercompression_level;
		
		// Note: The default for this parameter (which used to be "m_ktx2_srgb_transfer_func") used to be false, now setting this to true and renaming to m_ktx2_and_basis_srgb_transfer_function.
		// Also see m_perceptual and m_mip_srgb, which should in most uses be the same.
		// This also controls the XUASTC LDR ASTC decode profile (linear vs. sRGB) in the simulated decoder block. 
		// For XUASTC LDR, it's also still used when generating .basis files vs. .KTX2.
		bool_param<true> m_ktx2_and_basis_srgb_transfer_function; // false = linear transfer function, true = sRGB transfer function

		// HDR codec specific options
		uastc_hdr_4x4_codec_options m_uastc_hdr_4x4_options;
		astc_6x6_hdr::astc_hdr_6x6_global_config m_astc_hdr_6x6_options; // also UASTC HDR 6x6i

		// True to try transcoding the generated output after compression to a few formats.
		bool_param<false> m_validate_output_data;
		
		// The flags to use while transcoding if m_validate_output_data (basist::basisu_decode_flags; these transcodes also produce the transcoded
		// BC7 quality stats).
		// ETC1S chroma filtering: the transcoder's adaptive ETC1S chroma filter (smoother chroma across block edges) is only used when
		// basist::cDecodeFlagsETC1SHighQualityChromaFiltering is set (off by default; basist::cDecodeFlagsHighQuality has no effect on ETC1S). It
		// covers ETC1S -> BC7, BC1, BC3 and ASTC LDR 4x4 (ASTC only for files without alpha slices). Without that flag nothing is chroma filtered;
		// ETC1S -> BC7 used to be filtered by default, so ETC1S BC7 stats computed without it are the unfiltered output's.
		// basist::cDecodeFlagsDeprecatedNoETC1SChromaFiltering (was cDecodeFlagsNoETC1SChromaFiltering) is deprecated and ignored.
		// ETC2 RGBA and ETC2 RGB (not its alpha slice) are also chroma filtered with that flag when the transcoder has etc2f (and
		// basist::cDecodeFlagsNoFullETC2Encoder isn't set), and so is uncompressed RGBA32, the only uncompressed format filtered (RGB565,
		// BGR565 and RGBA4444 never are).
		param<uint32_t> m_transcode_flags;

		// LDR->HDR upconversion parameters.
		// 
		// If true, LDR images (such as PNG) will be converted to normalized [0,1] linear light (via a sRGB->Linear conversion), or absolute luminance (nits or candelas per meter squared), and then processed as HDR. 
		// Otherwise, LDR images are assumed to already be in linear light (i.e. they don't use the sRGB transfer function).
		bool_param<true> m_ldr_hdr_upconversion_srgb_to_linear;
		
		// m_ldr_hdr_upconversion_nit_multiplier is only used when loading SDR/LDR images and compressing to an HDR output format.
		// By default m_ldr_hdr_upconversion_nit_multiplier is 0. It's an override for the default, which is now 100.0 nits (LDR_TO_HDR_NITS).
		// UASTC HDR 4x4: The default multiplier of 1.0 was previously used in this codec's original release. Note this encoder isn't dependent on absolute nits, unlike the ASTC 6x6 HDR encoder.
		// RDO ASTC HDR 6x6/UASTC HDR 6x6i: These encoders expect inputs in absolute nits, so the LDR upconversion luminance multiplier default will be 100 nits. (Most SDR monitors were/are 80-100 nits or so.)
		param<float> m_ldr_hdr_upconversion_nit_multiplier;

		// The optional sRGB space bias to use during LDR->HDR upconversion. Should be between [0,.49] or so. Only applied on black (0.0) color components.
		// Defaults to no bias (0.0f).
		param<float> m_ldr_hdr_upconversion_black_bias;

		// If true, ASTC HDR quality is favored more than BC6H quality by the dual target encoder. Otherwise it's a rough balance.
		// UASTC HDR 4x4
		bool_param<false> m_hdr_favor_astc;

		// XUASTC LDR 4x4-12x12 specific options
		
		// XUASTC LDR specific effort level. Prefer calling set_format_mode_and_effort() or set_format_mode_and_quality_effort() instead of setting this directly.
		param<int> m_xuastc_ldr_effort_level;
						
		// Enable or disable Weight Grid DCT. Set the DCT quality above using m_quality_level: [1,100]
		// Prefer calling set_format_mode_and_effort() or set_format_mode_and_quality_effort() instead of setting this directly.
		bool_param<false> m_xuastc_ldr_use_dct;

		// XUASTC LDR LRDO low-level tuning (the level is m_lrdo_level; defaults = the measured values; see astc_ldr::xuastc_ldr_rdo_tuning). Ignored when LRDO isn't compiled in.
		astc_ldr::xuastc_ldr_rdo_tuning m_xuastc_ldr_rdo_tuning;
		
		// Disable 2-3 subset usage in all effort levels, faster encoding, faster transcoding to BC7, but lower quality).
		bool_param<false> m_xuastc_ldr_force_disable_subsets; 
		
		// Disable RGB dual plane usage (still can use dual plane on alpha blocks), for faster transcoding to BC7 but lower quality.
		bool_param<false> m_xuastc_ldr_force_disable_rgb_dual_plane; 

		// Entropy coding syntax: Default is basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd (fastest transcoding but lower ratio).
		param<int> m_xuastc_ldr_syntax; 

		// ASTC/XUASTC/XUBC7 weights - these per-channel weights are also used when encoding .DDS files
		// Each component channel weight must be >= 1 (no 0 weights allowed). 
		// Important: Default channel weights are 9,11,1,11. 
		// For best photo quality, especially on the largest block sizes, the RGB weights should be set to roughly 9,11,1, and alpha set to ~G, so 11.
		// For non-photographic, non-sRGB or linear (normal map) content, this should be set to 1,1,1,1.
		uint32_t m_ldr_channel_weights[4]; 

		// Set ASTC/XUASTC/XUBC7 LDR linear or Rec 709-like channel weights. On larger ASTC/XUASTC LDR block sizes, 709-like weights make a noticeable difference in quality.
		void set_ldr_srgb_channel_weights(bool srgb_flag)
		{
			if (srgb_flag)
			{
				// 9,11,1,11
				m_ldr_channel_weights[0] = 9;
				m_ldr_channel_weights[1] = 11;
				m_ldr_channel_weights[2] = 1;
				m_ldr_channel_weights[3] = 11;
			}
			else
			{
				m_ldr_channel_weights[0] = 1;
				m_ldr_channel_weights[1] = 1;
				m_ldr_channel_weights[2] = 1;
				m_ldr_channel_weights[3] = 1;
			}
		}
		
		// Previous method to set the channel weights for ASTC/XUASTC - but now these channel weights drive other codecs like XUBC7, too.
		void set_xuastc_ldr_srgb_channel_weights(bool srgb_flag)
		{
			set_ldr_srgb_channel_weights(srgb_flag);
		}

		// Enable prefiltering (slight H and/or V axis blurring) during encoding: much slower, but higher quality especially on larger block sizes with DCT enabled.
		bool_param<false> m_xuastc_ldr_blurring; 
				
		// See xuastc_ldr_deblocking_mode - controls SCD (stochastic coordinate descent) and whether or not a deblocking filter is applied during encoding
		param<int> m_xuastc_ldr_deblocking_mode;
				
		// Controls the # of SCD passes [2,256], 256=automatic depending on effort (the default)
		param<uint32_t> m_xuastc_ldr_num_deblocking_passes;

		// If true, low DCT quality factor quality is greatly improved - at the cost of slower encoding and higher bitrate. Experimental.
		bool_param<false> m_xuastc_ldr_heavy_subset_usage;

		// If true (the default, like XUBC7), the XUASTC LDR encoder decodes each level it codes back through the transcoder and verifies the level header and every block
		// round-trip (astc_ldr_encode_config::m_self_validate). A mismatch fails compression. Separate from m_validate_output_data. Cheap (~0.25-1.3% of encode time, about twice that for striped levels); the output is unchanged.
		bool_param<true> m_xuastc_ldr_self_validate;

		// The max # of independently decodable stripes per XUASTC LDR level [0,16] (astc_ldr_encode_config::m_max_stripes), default
		// astc_ldr::DEFAULT_MAX_STRIPES (8). 0 or 1 disables striping (even with m_xuastc_ldr_force_stripes). Only large enough levels are striped, in all three
		// profiles (full arith, hybrid and full ZStd). Striped levels need a transcoder that supports them; with striping disabled, full ZStd files are
		// written as before stripes existed (older transcoders decode them; full arith and hybrid files also need m_xuastc_ldr_model_priming = false).
		param<uint32_t> m_xuastc_ldr_max_stripes;

		// If non-zero, overrides the automatic count from m_xuastc_ldr_max_stripes: every level m_xuastc_ldr_max_stripes applies to uses up to this many stripes [0,16] (clamped per level; astc_ldr_encode_config::m_force_stripes).
		// Levels with <= 64 blocks are never split (1 stripe). Ignored if m_xuastc_ldr_max_stripes < 2 (striping disabled).
		param<uint32_t> m_xuastc_ldr_force_stripes;

		// If true (the default), the stripes of each striped XUASTC LDR level (all three profiles), the Zstd profile's per-level Zstd frames, and the strips of
		// plain ASTC LDR's LZ-RDO stage are coded in parallel on the compressor's job pool (astc_ldr_encode_config::m_parallel_stripes; needs more than one
		// thread). false codes them one after another (a development/debugging option, tool: -xuastc_serial_stripes). The output is identical either way.
		bool_param<true> m_xuastc_ldr_parallel_stripes;

		// If true (the default), every level of a full arith or hybrid XUASTC LDR file starts its arith models from a built-in prior
		// (astc_ldr_encode_config::m_model_priming):
		// smaller files (most of all striped and small levels). Priming can change how the encoder codes some blocks (its DCT-vs-DPCM and reuse choices are
		// priced), but the decoded image is identical, up to the known SIMD vs. scalar IDCT rounding difference (exact on the SIMD transcoder paths, which
		// basisu -unpack and the encoder's self-validation use). Such files need a transcoder with model priming support (except levels with
		// fewer than 3 blocks, which stay unprimed). false: unprimed models (legacy blobs, and unprimed containers for levels split into stripes; for files
		// released transcoders can decode, also disable striping). Full ZStd files are never primed.
		bool_param<true> m_xuastc_ldr_model_priming;

		// If true (the default), the Zstd streams of hybrid and full ZStd XUASTC LDR files (the hybrid side streams, the full ZStd profile's streams) are
		// compressed with a minimum match length of 6 (ZSTD_c_minMatch; astc_ldr_encode_config::m_tuned_zstd): smaller (about 1.4-2.2% of the Zstd bytes
		// at level 9, 0.45% at level 19) and faster to compress. Standard Zstd frames: the transcoder (any version) and the decoded image are unchanged.
		// false: zstd's default settings for the level (the output of earlier encoders), for experimentation. Full arith files are unaffected.
		bool_param<true> m_xuastc_ldr_tuned_zstd;

		// If true (the default), the XUASTC LDR profiles refit the weights of the blocks they code with DPCM (astc_ldr_encode_config::m_dpcm_weight_refit;
		// quality < 100 and no LRDO only): the weights are polished from the weight DCT round-trip weights against the block's pixels, since no DCT is sent
		// for these blocks. Hybrid and full ZStd: the blocks their fixed weight DCT/DPCM rule sends to DPCM; full arith: the refit weights are priced in its
		// per-block DCT vs DPCM decision. Higher PSNR at about the same size; encoder only (the transcoder and the format are unchanged). false: the output
		// of earlier encoders, for A/B testing. LRDO (m_xuastc_ldr_rdo_level > 0) is unaffected.
		bool_param<true> m_xuastc_ldr_dpcm_weight_refit;
				
		// Sharpening mode, amount, and Gaussian blur sigma (experimental). Sharpening applies a linear-light luminance unsharp mask
		// to ALL levels including mip 0 before compression (sRGB inputs are converted to linear light and back; linear inputs operate directly on normalized linear RGB; alpha is preserved unchanged).
		// Note the encoder's internal metrics are computed against the post-sharpened images, but the top-level compressor stats (m_compute_stats) compare against the original unsharpened source images, so reported PSNR will read lower when sharpening is enabled.
		// By default sharpening is disabled.
		param<int> m_xuastc_ldr_sharpen_mode; // enum class xuastc_ldr_sharpen_mode, default is cDisabled
		param<float> m_xuastc_ldr_sharpen_amount; // [0,10], defaults to BASISU_XUASTC_LDR_DEFAULT_SHARPEN_AMOUNT (1.5) - multiplier on (Y - blurredY); higher = sharper, more likely to introduce artifacts.
		param<float> m_xuastc_ldr_sharpen_sigma; // [0.1,16.0], defaults to BASISU_XUASTC_LDR_DEFAULT_SHARPEN_SIGMA (1.5) - Gaussian blur standard deviation in pixels.

		param<int> m_xuastc_ldr_debug_block_x, m_xuastc_ldr_debug_block_y;

		// Selects which ASTC LDR block encoder(s) to use (auto = astcg, basisu, astcg, astcf, astcf+astcg, legacy auto basisu/astcf, or merged combinations - all always available and fully supported).
		// Note: For plain ASTC LDR output at LRDO 0 with SCD disabled, any mode selecting astcg (including cAuto and cASTCF_and_ASTCG) uses astcg in full 2D ASTC LDR mode
		// (no basisu/astcf whole-image merge; astcg->astcf watchdog remains on by default and disableable via m_xuastc_ldr_astcg_watchdog).
		param<int> m_xuastc_ldr_astc_comp_selection; // enum class xuastc_ldr_astc_comp_selection

		// Enable ASTCG->ASTCF watchdog fallback for invalid or degraded ASTCG blocks (default: true).
		bool_param<true> m_xuastc_ldr_astcg_watchdog;

		// Permit faster non-deterministic (not cross-ISA bit-exact) encoder backends when available (default: false).
		// By default, Basis Universal uses deterministic 4-wide paths across SSE4.1, NEON, WASM SIMD128, and
		// 4-wide SSE4.1-emulated scalar (-no_simd / non-SIMD builds).
		// When true, allows astcg (both ASTC LDR and XUASTC LDR) to use 8-wide AVX2 on AVX2 CPUs (when SIMD is enabled)
		// or legacy 1-wide scalar (cSimdISAScalar1x) when running in scalar/-no_simd mode.
		// NOTE: Enabling this permits outputs that are NOT bit-exact across different CPUs/ISAs or vs. -no_simd.
		bool_param<false> m_allow_non_deterministic;

		// XUBC7
		param<int> m_xubc7_effort_level; // [0,10]
		param<int> m_xubc7_num_stripes; // [1,16], desired # of encode stripes (decode parallelism vs size)
		param<int> m_xubc7_encoder; // xbc7::bc7_encoder_type: 0=bc7f (default), 1=bc7e_scalar
		param<int> m_xubc7_bc7e_scalar_level; // bc7e_scalar quality level, clamped to [BC7E_SCALAR_MIN_LEVEL, BC7E_SCALAR_MAX_LEVEL]
		// bc7f and bc7e_scalar: every opaque source block (all 16 alphas 255) decodes alpha 255 exactly (ORs bc7f::cPackBC7FlagExactOpaqueAlpha into
		// both xbc7::pack_options::m_bc7_pack_flags and m_bc7_pack_flags_alt; bc7e_scalar then uses m_opaque_settings.m_exact_opaque_alpha). Default
		// false, pure quality: mode 6 may decode opaque alpha as 254. Doesn't change the KTX2 DFD alpha/opaque signal.
		bool_param<false> m_xubc7_exact_opaque_alpha;
																		
		// Job pool, MUST not be nullptr;
		job_pool *m_pJob_pool;

		// Returns the current format mode as set by set_format_mode() above.
		// Because of backwards API compatibility we don't use this directly yet, it's just here to aid the transition to the new API.
		basist::basis_tex_format get_format_mode() const { return m_format_mode; }

	private:
		// This is set by set_format_mode() above. For backwards API compat we don't use it directly, it's just here to aid the transition to the new API.
		basist::basis_tex_format m_format_mode;
	};

	// The source texel cap's helpers (BASISU_32BIT_MAX_SOURCE_TEXELS), shared by basis_compressor::read_source_images() and the Emscripten
	// wrapper, so both count the same way. They compute on any build; basis_compressor applies the cap only when sizeof(void*) == 4.
	// 
	// The texels source image image_index (src_w x src_h, as loaded; HDR if p.m_hdr) will be encoded with at level 0: the -resample/-resample_factor target
	// (clamped to BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION), then m_ensure_div4_mode replicate/resize rounding up to multiples of 4 (never for
	// an image with supplied mipmap levels in m_source_mipmap_images[_hdr]). 0 for a size read_source_images() rejects with its own error
	// (zero, or over BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION without resampling).
	uint64_t get_final_level0_source_texels(const basis_compressor_params& p, uint32_t image_index, uint32_t src_w, uint32_t src_h);
	
	// The sum of the final level 0 texels over the in-memory source images (m_source_images and m_source_images_hdr; init() accepts only
	// one of the two non-empty).
	uint64_t get_final_level0_source_texels_total(const basis_compressor_params& p);
	
	// BASISU_32BIT_MAX_SOURCE_TEXELS_HIGHER_LIMIT for prepare_only (process_source_images()) and ETC1S/UASTC LDR 4x4/UASTC HDR 4x4/XUBC7,
	// else BASISU_32BIT_MAX_SOURCE_TEXELS. The format is resolved as init() and pick_format_mode() will (HDR in-memory images or .EXR/.HDR
	// files switch to the m_hdr_mode HDR format), so before init() it gives the compressor's own limit. Exception: a .DDS file holding
	// HDR data is only detected when it's read (in process()), so for one the result before init() reflects the LDR selection.
	uint32_t get_32bit_source_texel_limit(const basis_compressor_params& p, bool prepare_only);
	
	// Prints the cap's error (error_printf). partial: total is the count so far (more images follow), printed as "at least".
	void print_32bit_source_texel_cap_error(const basis_compressor_params& p, bool prepare_only, uint64_t total, bool partial);
	
	// The in-memory source images (no m_read_source_images) against the cap: false (error printed) if over it. Cheap (sizes only), and
	// nothing is copied, so call it before basis_compressor::init() to avoid copying oversized images. Checks on any build.
	bool check_32bit_source_texel_cap(const basis_compressor_params& p, bool prepare_only);

	// Important: basisu_encoder_init() MUST be called first before using this class.
	class basis_compressor
	{
		BASISU_NO_EQUALS_OR_COPY_CONSTRUCT(basis_compressor);

	public:
		basis_compressor();
		~basis_compressor();

		// Note it *should* be possible to call init() multiple times with different inputs, but this scenario isn't well tested. Ideally, create 1 object, compress, then delete it.
		bool init(const basis_compressor_params &params);
		
		enum error_code
		{
			cECSuccess = 0,
			cECFailedInitializing,
			cECFailedReadingSourceImages,
			cECFailedValidating,
			cECFailedEncodeUASTC,
			cECFailedFrontEnd,
			cECFailedFrontendExtract,
			cECFailedBackend,
			cECFailedCreateBasisFile,
			cECFailedWritingOutput,
			cECFailedUASTCRDOPostProcess,
			cECFailedCreateKTX2File,
			cECFailedInvalidParameters
		};

		error_code process();

		// Special-purpose alternative to process(): runs ONLY the source image loading/preparation prefix of the
		// pipeline (read DDS sources, pick the format mode, read/prepare source images incl. mipmap generation and
		// texture array/cubemap layout, then validate), and STOPS before any block extraction, encoding, or file output.
		// init() MUST have been called first (identical contract to process()). To control LDR vs HDR preparation, set
		// the format mode in the params BEFORE init() via set_format_mode(): use set_format_mode(cXUBC7) for the LDR path
		// or set_format_mode(cUASTC_HDR_4x4) for the HDR path, so the existing format-driven loading/preparation code
		// does something sane on this alternative path. After success, inspect the prepared slices/metadata via the
		// getters below (get_slice_images()/get_slice_images_hdr()/get_slice_descs()/get_params()/etc.).
		// NOTE: get_params() reflects the params AFTER pick_format_mode() has resolved/normalized them (e.g. m_hdr,
		// m_uastc, the picked format), not necessarily what was passed to init(); use get_fmt_mode() for the resolved format.
		// Like process(), this may only be called once per init() (see m_has_been_processed); to retry after a failure, call init() again.
		error_code process_source_images();

		// The output .basis file will always be valid of process() succeeded.
		const uint8_vec &get_output_basis_file() const { return m_output_basis_file; }
		
		// The output .ktx2 file will only be valid if m_create_ktx2_file was true and process() succeeded.
		const uint8_vec& get_output_ktx2_file() const { return m_output_ktx2_file; }

		const basisu::vector<image_stats> &get_stats() const { return m_stats; }

		// Sum of all slice orig pixels. Intended for statistics display.
		uint64_t get_total_slice_orig_texels() const { return m_total_slice_orig_texels; }

		uint64_t get_basis_file_size() const { return m_basis_file_size; }
		double get_basis_bits_per_texel() const { return m_basis_bits_per_texel; }

		uint64_t get_ktx2_file_size() const { return m_ktx2_file_size; }
		double get_ktx2_bits_per_texel() const { return m_ktx2_bits_per_texel; }
		
		bool get_any_source_image_has_alpha() const { return m_any_source_image_has_alpha; }

		bool get_opencl_failed() const { return m_opencl_failed; }

		// Accessors for the prepared source image data. These are valid after a successful process_source_images()
		// (or process()) call, and remain valid for the lifetime of this object. The slice images are expanded if
		// necessary (duplicating cols/rows) to account for block dimensions.
		const basisu::vector<image> &get_slice_images() const { return m_slice_images; }
		const basisu::vector<imagef> &get_slice_images_hdr() const { return m_slice_images_hdr; }
		const basisu_backend_slice_desc_vec &get_slice_descs() const { return m_slice_descs; }
		const basis_compressor_params &get_params() const { return m_params; }
		// Finalized during HDR source image reading (only changed from the default 1.0f when the HDR input had to be
		// scaled down to fit into half floats); stays 1.0f on the LDR path.
		float get_hdr_image_scale() const { return m_hdr_image_scale; }
		float get_ldr_to_hdr_upconversion_nit_multiplier() const { return m_ldr_to_hdr_upconversion_nit_multiplier; }
		bool get_upconverted_any_ldr_images() const { return m_upconverted_any_ldr_images; }

		// The resolved output format mode and its block dimensions, as chosen by pick_format_mode() (these reflect the
		// actual codec/format that the source images were prepared for, which may differ from get_params().get_format_mode()).
		basist::basis_tex_format get_fmt_mode() const { return m_fmt_mode; }
		uint32_t get_fmt_mode_block_width() const { return m_fmt_mode_block_width; }
		uint32_t get_fmt_mode_block_height() const { return m_fmt_mode_block_height; }

		// Total number of (block-dimensioned) blocks across all prepared slices.
		uint32_t get_total_blocks() const { return m_total_blocks; }

	private:
		basis_compressor_params m_params;
				
		opencl_context_ptr m_pOpenCL_context;

		// the output mode/codec
		basist::basis_tex_format m_fmt_mode; 
		
		// the output mode/codec's block width/height
		uint32_t m_fmt_mode_block_width; 
		uint32_t m_fmt_mode_block_height;
		
		// Note these images are expanded if necessary (duplicating cols/rows) to account for block dimensions.
		basisu::vector<image> m_slice_images;
		basisu::vector<imagef> m_slice_images_hdr;

		basisu::vector<image_stats> m_stats;

		uint64_t m_total_slice_orig_texels;

		uint64_t m_basis_file_size;
		double m_basis_bits_per_texel;

		uint64_t m_ktx2_file_size;
		double m_ktx2_bits_per_texel;
						
		basisu_backend_slice_desc_vec m_slice_descs;

		uint32_t m_total_blocks;
		
		basisu_frontend m_frontend;

		// These are 4x4 blocks.
		pixel_block_vec m_source_blocks;
		pixel_block_hdr_vec m_source_blocks_hdr;

		basisu::vector<gpu_image> m_frontend_output_textures;

		basisu::vector<gpu_image> m_best_etc1s_images;
		basisu::vector<image> m_best_etc1s_images_unpacked;

		basisu_backend m_backend;

		basisu_file m_basis_file;

		basisu::vector<gpu_image> m_decoded_output_textures;			// BC6H in HDR mode
		basisu::vector<image> m_decoded_output_textures_unpacked;
		
		basisu::vector<gpu_image> m_decoded_output_textures_bc7;
		basisu::vector<image> m_decoded_output_textures_unpacked_bc7;

		basisu::vector<imagef> m_decoded_output_textures_bc6h_hdr_unpacked;	// BC6H in HDR mode

		basisu::vector<gpu_image> m_decoded_output_textures_astc_hdr;
		basisu::vector<imagef> m_decoded_output_textures_astc_hdr_unpacked;

		uint8_vec m_output_basis_file;
		uint8_vec m_output_ktx2_file;
		
		basisu::vector<gpu_image> m_uastc_slice_textures;
		basisu_backend_output m_uastc_backend_output;

		// The amount the HDR input has to be scaled up in case it had to be rescaled to fit into half floats.
		float m_hdr_image_scale; 
		
		// The upconversion multiplier used to load LDR images in HDR mode.
		float m_ldr_to_hdr_upconversion_nit_multiplier;
				
		// True if any loaded source images were LDR and upconverted to HDR.
		bool m_upconverted_any_ldr_images;

		bool m_any_source_image_has_alpha;

		// The narrow -mip_scale retry warning (generate_mipmaps()) was printed: once per output file.
		bool m_warned_mip_scale_retry;

		// The -mip_renorm + swizzle warning (generate_mipmaps()) was printed: once per output file.
		bool m_warned_mip_renorm_swizzle;

		// m_params.m_hdr and m_uastc as init() received them, before check_for_hdr_inputs() (and later read_dds_source_images()) switch to HDR
		// for HDR inputs, and whether the caller set m_hdr (set_format_mode() does, for every format; the untouched default ETC1S doesn't).
		// pick_format_mode() uses them for the "HDR source image(s)" warning when the caller selected ETC1S or UASTC LDR 4x4.
		bool m_init_hdr;
		bool m_init_hdr_was_changed;
		bool m_init_uastc;

		// pick_format_mode() picked XUBC7 (LDR only) but HDR inputs had switched m_hdr on: read_source_images() fails with an error naming it.
		bool m_xubc7_with_hdr_inputs;

		bool m_opencl_failed;

		// True once process() or process_source_images() has been called for the current init(). Guards against
		// calling either more than once per init() (which is unsupported and would re-run/corrupt the front pipeline).
		// Reset by init().
		bool m_has_been_processed;

		// True when the current run is process_source_images() (prepare only, no encode): read_source_images()'s 32-bit texel cap then uses
		// BASISU_32BIT_MAX_SOURCE_TEXELS_HIGHER_LIMIT. Set by process()/process_source_images().
		bool m_prepare_source_images_only;

		// The .DDS input filenames read_dds_source_images() loaded (one per source image), kept only so read_source_images() messages can name
		// the file: read_dds_source_images() clears m_params.m_source_filenames. Reset by init().
		basisu::vector<std::string> m_dds_source_filenames;

		void check_for_hdr_inputs();
		bool sanity_check_input_params();
		// ETC1S codebook size settings (m_quality_level, m_etc1s_max_endpoint_clusters, m_etc1s_max_selector_clusters): fails with an error on an
		// invalid combination, and if apply_default is true, sets m_params.m_quality_level to BASISU_DEFAULT_QUALITY when none of them was set.
		bool check_etc1s_codebook_params(bool apply_default);
		// scale_max_used_val: the max used RGB value over ALL of the texture's HDR source images and supplied mip levels (computed once by
		// read_source_images(), so a single scale, m_hdr_image_scale, covers the whole file), or < 0 to only sanitize (resample results and
		// generated mips: averages of already scaled data can't exceed the limit). Never changes m_hdr_image_scale.
		void clean_hdr_image(imagef& src_img, float scale_max_used_val);
		bool read_dds_source_images();
		bool read_source_images();
		bool extract_source_blocks();
		bool process_frontend();
		bool extract_frontend_texture_data();
		bool process_backend();
		bool create_basis_file_and_transcode();
		bool write_hdr_debug_images(const char* pBasename, const imagef& img, uint32_t width, uint32_t height);
		bool write_output_files_and_compute_stats();
		error_code encode_slices_to_astc_6x6_hdr();
		error_code encode_slices_to_uastc_4x4_hdr();
		error_code encode_slices_to_xubc7();
		error_code encode_slices_to_uastc_4x4_ldr();
		error_code encode_slices_to_xuastc_or_astc_ldr();
		bool generate_mipmaps(const imagef& img, basisu::vector<imagef>& mips, bool has_alpha);
		bool generate_mipmaps(const image &img, basisu::vector<image> &mips, bool has_alpha);
		template<typename T> void warn_mip_scale_retry(float used_scale, const char* pFilter, uint32_t level, const T& src, const T& dst);
		bool validate_texture_type_constraints();
		bool validate_ktx2_constraints();
		bool get_dfd(uint8_vec& dfd, const basist::ktx2_header& hdr);
		bool create_ktx2_file();
		bool pick_format_mode();

		uint32_t get_block_width() const { return m_fmt_mode_block_width; }
		uint32_t get_block_height() const { return m_fmt_mode_block_height; }
	};
				
	// Alternative simple C-style wrapper API around the basis_compressor class. 
	// Note: these are C++ functions (basisu::vector arguments, overloads), not a C ABI. For a plain C ABI (also used by the WASM/WASI modules and
	// Python), see the bu_* functions in basisu_wasm_api.h, which wrap basis_compress_internal().
	// This doesn't expose every encoder feature, but it's enough to get going.
	// Important: basisu_encoder_init() MUST be called first before calling these functions.
	//
	// Input parameters:
	//   source_images: Array of "image" objects, one per mipmap level, largest mipmap level first.
	// OR
	//   pImageRGBA: pointer to a 32-bpp RGBx or RGBA raster image, R first in memory, A last. Top scanline first in memory.
	//   width/height/pitch_in_pixels: dimensions of pImageRGBA
	//   
	// flags_and_quality: Combination of the below flags logically OR'd with the ETC1S or UASTC quality or effort level. It's a uint64_t: the cFlag* enum
	//    bits use the low 32 bits, bits 32-33 are the 64-bit constants after the enum (cFlagXUASTCLDRNoModelPriming, cFlagXUASTCLDRNoStripes), and
	//    bits 34-40 are the LRDO level field (cFlagLRDOLevelShift/cFlagLRDOLevelMask, build it with basis_lrdo_level_to_flags()), bit 41 is cFlagNormalMap,
	//    bit 42 is cFlagXUBC7ExactOpaqueAlpha. Bits 43-63 are reserved: the call fails (returns nullptr) if any of them is set. To use bits >= 32, hold the flags in a uint64_t variable
	//    (a uint32_t variable silently drops them).
	//    Build flags with unsigned types: a negative signed int (e.g. an XUBC7 bc7e_scalar base encoder field at levels 3-6, which sets bit 31, computed
	//    or stored as a plain int) sign-extends into bits 32-63, and the call then fails on the reserved bits (and the invalid LRDO level 127).
	//    (Before flags_and_quality was widened to 64 bits, the upper bits were simply dropped.) The cFlag* enum is unsigned, so expressions that OR in a cFlag* are unsigned.
	//    Note: basis_compress2() variants below accept the new-style "quality_level" (0-100) and "effort_level" (0-10) parameters instead of packing them into flags_and_quality.
	//	  In ETC1S mode, the lower 8-bits are the ETC1S quality level which ranges from [1,255] (higher=better quality/larger files)
	//	  In UASTC LDR 4x4 mode, the lower 8-bits are the UASTC LDR/HDR pack or effort level (see cPackUASTCLevelFastest to cPackUASTCLevelVerySlow). Fastest/lowest quality is 0, so be sure to set it correctly. Valid values are [0,4] for both LDR/HDR.
	//    In UASTC HDR 4x4 mode, the lower 8-bits are the codec's effort level. Valid range is [uastc_hdr_4x4_codec_options::cMinLevel, uastc_hdr_4x4_codec_options::cMaxLevel]. Higher=better quality, but slower.
	//    In RDO ASTC HDR 6x6/UASTC HDR 6x6 mode, the lower 8-bits are the codec's effort level. Valid range is [0,astc_6x6_hdr::ASTC_HDR_6X6_MAX_USER_COMP_LEVEL]. Higher levels=better quality, but slower.
	//    In XUASTC/ASTC LDR 4x4-12x12/XUBC7 mode, the lower 8-bits are the compressor's effort level from [0,10] (astc_ldr_t::EFFORT_LEVEL_MIN, astc_ldr_t::EFFORT_LEVEL_MAX). If you don't set it, you'll get lowest effort (lowest quality, worst ratio).
	// 
	// float uastc_rdo_or_dct_quality:
	//    UASTC LDR 4x4 RDO quality level: RDO lambda setting - 0=no change/highest quality. Higher values lower quality but increase compressibility, initially try .5-1.5.
	//    RDO ASTC 6x6 HDR/UASTC 6x6 HDR: RDO lambda setting. 0=no change/highest quality. Higher values lower quality but increase compressibility, initially try 250-2000 (HDR) or 1000-10000 (LDR/SDR inputs upconverted to HDR). 
	//	  In XUASTC/ASTC/XUBC7 LDR 4x4-12x12 mode, this is the [1,100] weight grid DCT quality level.
	// 
	// pSize: Returns the output data's compressed size in bytes
	// 
	// Return value is the compressed .basis or .ktx2 file data, or nullptr on failure. Must call basis_free() to free it.
	enum : uint32_t // unsigned, so OR'ing these flags never produces a negative int that would sign-extend into the uint64_t flags_and_quality
	{
		cFlagUseOpenCL = 1 << 8,		// use OpenCL if available
		cFlagThreaded = 1 << 9,			// use multiple threads for compression
		cFlagDebug = 1 << 10,			// enable debug output

		cFlagKTX2 = 1 << 11,			// generate a KTX2 file
		cFlagKTX2UASTCSuperCompression = 1 << 12, // use KTX2 Zstd supercompression on non-supercompressed formats that support it.

		cFlagSRGB = 1 << 13,			// input texture is sRGB, use perceptual colorspace metrics, also use sRGB filtering during mipmap gen, set 9,11,1,11 channel ASTC/XUASTC weights, and also sets KTX2/.basis output transfer func to sRGB. Otherwise assume linear input.
		cFlagGenMipsClamp = 1 << 14,	// generate mipmaps with clamp addressing
		cFlagGenMipsWrap = 1 << 15,		// generate mipmaps with wrap addressing
		
		cFlagYFlip = 1 << 16,			// flip source image on Y axis before compression
		
		// Note 11/18/2025: cFlagUASTCRDO flag is now ignored. Now if uastc_rdo_or_dct_quality>0 in UASTC LDR 4x4 mode, you automatically get RDO.
		//cFlagUASTCRDO = 1 << 17,		// use RDO postprocessing when generating UASTC LDR 4x4 files (must set uastc_rdo_or_dct_quality to the quality scalar) 
		
		cFlagPrintStats = 1 << 18,		// print image stats to stdout
		cFlagPrintStatus = 1 << 19,		// print status to stdout
		
		cFlagDebugImages = 1 << 20,		// enable debug image generation (for development, slower)

		cFlagREC2020 = 1 << 21,			// treat input as REC 2020 vs. the default 709 (for codecs that support this, currently UASTC HDR and ASTC 6x6), bit is always placed into KTX2 DFD
		
		cFlagValidateOutput = 1 << 22,	// transcode the output after encoding for testing
				
		// XUASTC LDR profile: full arith, hybrid or full zstd (see basist::astc_ldr_t::xuastc_ldr_syntax)
		cFlagXUASTCLDRSyntaxFullArith	= 0 << 23,
		cFlagXUASTCLDRSyntaxHybrid		= 1 << 23,
		cFlagXUASTCLDRSyntaxFullZStd	= 2 << 23,
		
		cFlagXUASTCLDRSyntaxShift		= 23,
		cFlagXUASTCLDRSyntaxMask		= 3,
		
		// Texture Type: 2D, 2D Array, Cubemap Array, or Texture Video (see enum basis_texture_type). Defaults to plain 2D.
		cFlagTextureType2D				= 0 << 25,
		cFlagTextureType2DArray			= 1 << 25,
		cFlagTextureTypeCubemapArray	= 2 << 25,
		cFlagTextureTypeVideoFrames		= 3 << 25,

		cFlagTextureTypeShift			= 25,
		cFlagTextureTypeMask			= 3,

		// ASTC/XUASTC LDR deblocking. By default (xuastc_ldr_deblocking_mode::cUseSCDAndFilteringOnlyLargestBlocks) block sizes with >= 80 texels (10x8 or larger)
		// always get deblocking aware encoding (SCD) and the deblocking ID written to the output file, and so do XUASTC LDR 40-64 texel block sizes (8x5, 8x6,
		// 10x5, 10x6, 8x8) when the LRDO level in effect is > 20 (0 if XUASTC LDR LRDO isn't compiled in) or the quality level is in [1,60);
		// smaller block sizes never do.
		cFlagDisableDeblocking			= 1 << 27, // disables all deblocking related features (no SCD, no deblocking ID in the output file)
		cFlagForceDeblocking			= 1 << 28, // ASTC/XUASTC LDR: force deblocking aware encoding on all block sizes, write deblocking ID to the output file

		// XUBC7 only: selects the BC7 base encoder and (for bc7e_scalar) its quality level, packed into a 3-bit field
		// in bits 29-31. Field value 0 = bc7f (the default fast real-time packer; no level).
		// Values 1-7 = bc7e_scalar (slower, higher quality) at level 0-6 (i.e. bc7e_scalar level = field value - 1).
		// Packed as a single field because these were the last 3 free bits of the low 32 and bc7f needs no level; build the bc7e_scalar
		// value as ((uint32_t)(level + 1) << cFlagXUBC7BaseEncoderShift) (unsigned: levels 3-6 set bit 31).
		cFlagXUBC7BaseEncoderShift		= 29,
		cFlagXUBC7BaseEncoderMask		= 7
	};

	// Flag bits >= 32 can't live in the uint32_t enum above, so they're 64-bit constants. Callers must hold flags in a uint64_t variable to use them.
	// XUASTC LDR only: by default, every level of a full arith or hybrid XUASTC LDR file with >= 3 blocks uses model priming, and large levels of every
	// profile (full ZStd too) are split into stripes. Files with primed or striped levels can only be decoded by transcoders that support them. Full ZStd
	// output is never primed, and other formats ignore these bits, except plain ASTC LDR 4x4-12x12: its LZ-RDO stage's strips follow the XUASTC LDR
	// stripe count, so the no-stripes bit also makes it code each level as one strip. This API's default XUASTC LDR syntax is full arith (cFlagXUASTCLDRSyntaxFullArith = 0), so
	// to write a full arith or hybrid file that older (released) transcoders can decode, set BOTH bits; for a full ZStd file the no-stripes bit is enough.
	static const uint64_t cFlagXUASTCLDRNoModelPriming		= 1ULL << 32; // disable model priming (m_xuastc_ldr_model_priming = false; tool: -xuastc_no_model_priming)
	static const uint64_t cFlagXUASTCLDRNoStripes			= 1ULL << 33; // disable stripes (m_xuastc_ldr_max_stripes = 0; tool: -xuastc_no_stripes)

	// Bits 34-40: the unified LRDO level (basis_compressor_params::m_lrdo_level; tool: -lrdo), a 7-bit field, valid values 0-100 (0 = off, the default).
	// Values 101-127 make the call fail (return nullptr). Used by XUASTC LDR 4x4-12x12 and plain ASTC LDR 4x4-12x12 (its LZ-RDO stage: smaller Zstd-compressed
	// output, best with cFlagKTX2 | cFlagKTX2UASTCSuperCompression) (both only if XUASTC LDR LRDO is compiled in, BASISU_SUPPORT_XUASTC_LDR_LRDO=1; otherwise a
	// nonzero level is ignored with a warning) and XUBC7 (always compiled in); other formats ignore it. Build the bits with basis_lrdo_level_to_flags().
	static const uint32_t cFlagLRDOLevelShift				= 34;
	static const uint32_t cFlagLRDOLevelMask				= 0x7F;
	static const uint64_t cFlagLRDOLevelBits				= (uint64_t)cFlagLRDOLevelMask << cFlagLRDOLevelShift;

	// Bit 41: normal map / non-photographic data preset (tool: -normal_map, JS: setNormalMapPreset()), for normal maps, masks, roughness etc. The same
	// settings as -normal_map: linear (all the cFlagSRGB options off: linear metrics, channel weights, mipmap filtering and transfer function), no ETC1S
	// endpoint/selector RDO (m_no_endpoint_rdo, m_no_selector_rdo), no XUASTC/ASTC LDR deblocking or sharpening. Formats those don't apply to only get
	// the linear part. Doesn't renormalize normals (m_renormalize). Contradicts cFlagSRGB and cFlagForceDeblocking: the call fails if either is also set.
	static const uint64_t cFlagNormalMap					= 1ULL << 41;

	// Bit 42: XUBC7 only: exact opaque alpha (basis_compressor_params::m_xubc7_exact_opaque_alpha; tool: -xubc7_exact_opaque_alpha). Every fully opaque
	// 4x4 block decodes alpha 255 exactly (bc7f and bc7e_scalar). Off (the default), BC7 mode 6 may decode opaque alpha as 254 for slightly better RGB.
	// Other formats ignore it. Older libraries reject it (it was a reserved bit), so a caller can't silently lose it.
	static const uint64_t cFlagXUBC7ExactOpaqueAlpha		= 1ULL << 42;

	// The known flag bits >= 32. Bits 43-63 are reserved: basis_compress()/basis_compress2() fail (return nullptr) if any of them is set.
	static const uint64_t cFlagKnownUpperBits				= cFlagXUASTCLDRNoModelPriming | cFlagXUASTCLDRNoStripes | cFlagLRDOLevelBits | cFlagNormalMap | cFlagXUBC7ExactOpaqueAlpha;

	// Returns the flags_and_quality bits for LRDO level lrdo_level (0-100; larger values are clamped to 100). OR the result into flags_and_quality (a uint64_t).
	inline uint64_t basis_lrdo_level_to_flags(uint32_t lrdo_level)
	{
		return (uint64_t)minimum<uint32_t>(lrdo_level, 100) << cFlagLRDOLevelShift;
	}

	void* basis_compress_internal(
		basist::basis_tex_format mode,
		const basisu::vector<image>* pSource_images,
		const basisu::vector<imagef>* pSource_images_hdr,
		uint64_t flags_and_quality, float uastc_rdo_or_dct_quality,
		size_t* pSize,
		image_stats* pStats,
		int quality_level = -1, int effort_level = -1);

	// Same as above, plus pError_code: if not nullptr, *pError_code receives the result: basis_compressor::cECSuccess on success, otherwise
	// cECFailedInvalidParameters (invalid arguments or flags, checked before the compressor is created), cECFailedInitializing (basis_compressor::init()
	// failed), basis_compressor::process()'s error code, or cECFailedWritingOutput (the output buffer couldn't be allocated).
	// pExtra (may be nullptr: all defaults): the options that don't fit flags_and_quality (the C API's BU_OPT_* options and key/values).
	const uint32_t cMaxCompressThreads = 256;
	const uint32_t cMaxCompressThreadsWASI = 16; // threaded WASI builds: see basis_compress_extra_params::m_num_threads
	struct basis_compress_extra_params
	{
		// With cFlagThreaded, the number of threads to use (0 = the default, get_num_hardware_threads(): the hardware thread count, 8 in threaded
		// WASI builds); larger values are clamped to cMaxCompressThreads (cMaxCompressThreadsWASI in threaded WASI builds, whose thread stacks
		// come out of linear memory). Ignored without cFlagThreaded (single threaded).
		uint32_t m_num_threads = 0;

		// basis_compressor_params::m_swizzle: output channel c comes from source channel m_swizzle[c] (0-3; 0,1,2,3 = identity). Values > 3 fail.
		// HDR sources: RGB only (the output alpha is always 1.0), and m_force_alpha has no effect.
		uint8_t m_swizzle[4] = { 0, 1, 2, 3 };

		// basis_compressor_params::m_force_alpha: write alpha data even if every source alpha is 255 (ETC1S: an alpha slice).
		bool m_force_alpha = false;

		// Mipmap generation (cFlagGenMipsClamp/cFlagGenMipsWrap): basis_compressor_params::m_mip_filter (a basisu_resample_filters.cpp filter name;
		// empty = the default, "kaiser"; an unknown name fails), m_mip_smallest_dimension (1-16384: generate levels down to this size),
		// m_mip_renormalize (renormalize each texel as a normal: normal maps) and m_mip_fast (each level from the previous one instead of level 0).
		// HDR sources are always filtered with "box", and never renormalized. None of these matter without mipmap generation, or with
		// user-supplied levels (m_mip_images), and none affect m_ensure_div4_mode's resize (tent), except the wrap/clamp choice: cFlagGenMipsWrap
		// also wraps the resize's edges (otherwise clamped; the flag also turns on mipmap generation).
		std::string m_mip_filter;
		uint32_t m_mip_smallest_dimension = 1;
		bool m_mip_renormalize = false;
		bool m_mip_fast = true;

		// User-supplied mipmap levels 1+ per source image (an array layer, cubemap face or video frame; for 2D, the single image):
		// m_mip_images[image][level - 1] (HDR: m_mip_images_hdr). If not empty, it must have one entry per source image, each with the same number
		// of levels, each level exactly max(1, width >> level) x max(1, height >> level) of its level 0, ending at 1x1 at the latest (no levels past
		// it); mipmap generation is then off. Y flip (cFlagYFlip) and the swizzle apply to them like to level 0. For a 2D
		// texture this can't be combined with the older way of passing levels as extra source images.
		basisu::vector< basisu::vector<image> > m_mip_images;
		basisu::vector< basisu::vector<imagef> > m_mip_images_hdr;

		// basis_compressor_params::m_key_values: extra key/value pairs for the output file (KTX2 and .basis). Each key must be 1-255 bytes plus a
		// zero terminator with no other zero byte, and not reserved (basis_compress_is_reserved_key()): otherwise the call fails. A key given twice
		// with the same value is written once; the same key with different values fails the call (basisu::check_and_dedup_key_values()).
		basist::key_value_vec m_key_values;

		// basis_compressor_params::m_ensure_div4_mode: make each source image's width and height divisible by 4, before compression (the output
		// records the new size). For D3D10/11/12 devices that need a BC texture's top mip level divisible by 4 (UnalignedBlockTexturesSupported =
		// FALSE, see https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_feature_data_d3d12_options8). Default cNone.
		// cReplicate duplicates the right/bottom edge pixels (not for tiling textures); cResize resamples to the next multiple of 4 per axis with
		// the tent filter (basis_compressor_params' default m_resample_filter/m_resample_filter_scale; no filter choice here), HDR tent too;
		// edges clamped, or wrapped with cFlagGenMipsWrap (tiling textures; it also turns on mipmap generation); cPointResample enlarges to the
		// next multiple of 4 per axis using nearest-neighbor point sampling (no filtering, both LDR and HDR). Images with user-supplied
		// mipmap levels (m_mip_images, or the 2D extra-images form) are left alone: they get a warning if they aren't divisible by 4. cTotal
		// or above fails the call (cECFailedInvalidParameters).
		// (The basis_compress()/basis_compress2() overloads take no extra params: use basis_compress_internal() or the C API.)
		// Order: y flip (cFlagYFlip), then the resize, padding, or point-resampling, so the image always starts
		// at texel (0,0) and V=0 is the image's first row (its bottom row with the y flip).
		ensure_div4_mode m_ensure_div4_mode = ensure_div4_mode::cNone;
	};

	// True for key names the library writes itself or KTX2 reserves: the "KTX"/"ktx" prefix (KTX2 spec), BASISU_LIB_VERSION_KEY_NAME,
	// BASISU_DEBLOCK_FILTER_ID_NAME, "LDRUpconversionMultiplier", "LDRUpconversionSRGBToLinear", and any key made only of 0x7F bytes (the KTX2
	// writer's alignment padding key, see basis_compress_is_ktx2_padding_key()).
	bool basis_compress_is_reserved_key(const char* pKey);

	// True if pKey is made only of 0x7F bytes (and isn't empty): the KTX2 writer's alignment padding key (without supercompression it may add a
	// key of 2, 6 or 14 0x7F bytes with a 1-byte 0 value so the mipmap levels start 16-byte aligned). Such keys are reserved:
	// basis_compress_is_reserved_key() includes them, and basis_compressor::process() fails (cECFailedCreateKTX2File) when a KTX2 file is written
	// with one in basis_compressor_params::m_key_values, whatever the key/value data's size.
	bool basis_compress_is_ktx2_padding_key(const char* pKey);

	void* basis_compress_internal(
		basist::basis_tex_format mode,
		const basisu::vector<image>* pSource_images,
		const basisu::vector<imagef>* pSource_images_hdr,
		uint64_t flags_and_quality, float uastc_rdo_or_dct_quality,
		size_t* pSize,
		image_stats* pStats,
		int quality_level, int effort_level,
		basis_compressor::error_code* pError_code,
		const basis_compress_extra_params* pExtra = nullptr);

	// This function accepts an array of source images. 
	// If more than one image is provided, it's assumed the images form a mipmap pyramid and automatic mipmap generation is disabled.
	// Returns a pointer to the compressed .basis or .ktx2 file data. *pSize is the size of the compressed data. 
	// Important: The returned block MUST be manually freed using basis_free_data().
	// basisu_encoder_init() MUST be called first!
	// LDR version.
	void* basis_compress(
		basist::basis_tex_format mode,
		const basisu::vector<image> &source_images,
		uint64_t flags_and_quality, float uastc_rdo_or_dct_quality,
		size_t* pSize,
		image_stats* pStats = nullptr);

	// HDR-only version.
	// Important: The returned block MUST be manually freed using basis_free_data().
	void* basis_compress(
		basist::basis_tex_format mode,
		const basisu::vector<imagef>& source_images_hdr,
		uint64_t flags_and_quality, float uastc_rdo_or_dct_quality,
		size_t* pSize,
		image_stats* pStats = nullptr);

	// This function only accepts a single LDR source image. It's just a wrapper for basis_compress() above.
	// Important: The returned block MUST be manually freed using basis_free_data().
	void* basis_compress(
		basist::basis_tex_format mode,
		const uint8_t* pImageRGBA, uint32_t width, uint32_t height, uint32_t pitch_in_pixels,
		uint64_t flags_and_quality, float uastc_rdo_or_dct_quality,
		size_t* pSize,
		image_stats* pStats = nullptr);

	// basis_compress2() variants accept the new unified quality_level and effort_level parameters instead of the old flags/float uastc_rdo_or_dct_quality parameter.
	// quality_level must be [0,100], effort_level [0,10].
	void* basis_compress2(
		basist::basis_tex_format mode,
		const basisu::vector<image>& source_images,
		uint64_t flags_and_quality, int quality_level, int effort_level,
		size_t* pSize,
		image_stats* pStats = nullptr);

	void* basis_compress2(
		basist::basis_tex_format mode,
		const basisu::vector<imagef>& source_images_hdr,
		uint64_t flags_and_quality, int quality_level, int effort_level,
		size_t* pSize,
		image_stats* pStats = nullptr);

	void* basis_compress2(
		basist::basis_tex_format mode,
		const uint8_t* pImageRGBA, uint32_t width, uint32_t height, uint32_t pitch_in_pixels,
		uint64_t flags_and_quality, int quality_level, int effort_level,
		size_t* pSize,
		image_stats* pStats = nullptr);

	// Frees the dynamically allocated file data returned by basis_compress().
	// This MUST be called on the pointer returned by basis_compress() when you're done with it.
	void basis_free_data(void* p);

	// Runs a short benchmark using synthetic image data to time OpenCL encoding vs. CPU encoding, with multithreading enabled.
	// Returns true if opencl is worth using on this system, otherwise false.
	// If pOpenCL_failed is not null, it will be set to true if OpenCL encoding failed *on this particular machine/driver/BasisU version* and the encoder falled back to CPU encoding.
	// basisu_encoder_init() MUST be called first. If OpenCL support wasn't enabled this always returns false.
	bool basis_benchmark_etc1s_opencl(bool *pOpenCL_failed = nullptr);

	// Parallel compression API
	struct parallel_results
	{
		double m_total_time;
		basis_compressor::error_code m_error_code;
		uint8_vec m_basis_file;
		uint8_vec m_ktx2_file;
		basisu::vector<image_stats> m_stats;
		double m_basis_bits_per_texel;
		bool m_any_source_image_has_alpha;

		parallel_results() 
		{
			clear();
		}

		void clear()
		{
			m_total_time = 0.0f;
			m_error_code = basis_compressor::cECFailedInitializing;
			m_basis_file.clear();
			m_ktx2_file.clear();
			m_stats.clear();
			m_basis_bits_per_texel = 0.0f;
			m_any_source_image_has_alpha = false;
		}
	};
		
	// Compresses an array of input textures across total_threads threads using the basis_compressor class.
	// Compressing multiple textures at a time is substantially more efficient than just compressing one at a time.
	// total_threads must be >= 1.
	bool basis_parallel_compress(
		uint32_t total_threads,
		const basisu::vector<basis_compressor_params> &params_vec,
		basisu::vector< parallel_results > &results_vec);
		
} // namespace basisu

