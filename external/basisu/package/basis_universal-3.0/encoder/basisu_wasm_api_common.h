// File: basisu_wasm_api_common.h
#pragma once
#include "stdint.h"

#ifndef BU_WASM_EXPORT
#if defined(__wasm__)
	#if defined(__cplusplus)
		#define BU_WASM_EXPORT(name) __attribute__((export_name(name))) extern "C"
	#else
		#define BU_WASM_EXPORT(name) __attribute__((export_name(name)))
	#endif
#elif defined(_WIN32) || defined(__CYGWIN__)
	// Define BASISU_BUILD_SHARED_DLL (non-zero or empty) when building a Windows DLL, or
	// BASISU_USE_SHARED_DLL when linking against one; default (undefined or 0) stays plain
	// extern "C" so static libs and executables are unaffected.
	#if defined(BASISU_BUILD_SHARED_DLL) && ((0 - BASISU_BUILD_SHARED_DLL - 1) != -1)
		#define BU_INTERNAL_BUILD_SHARED_DLL 1
	#else
		#define BU_INTERNAL_BUILD_SHARED_DLL 0
	#endif
	#if defined(BASISU_USE_SHARED_DLL) && ((0 - BASISU_USE_SHARED_DLL - 1) != -1)
		#define BU_INTERNAL_USE_SHARED_DLL 1
	#else
		#define BU_INTERNAL_USE_SHARED_DLL 0
	#endif
	#if BU_INTERNAL_BUILD_SHARED_DLL && BU_INTERNAL_USE_SHARED_DLL
		#error "Define at most one of BASISU_BUILD_SHARED_DLL or BASISU_USE_SHARED_DLL"
	#elif BU_INTERNAL_BUILD_SHARED_DLL
		#if defined(__cplusplus)
			#define BU_WASM_EXPORT(name) extern "C" __declspec(dllexport)
		#else
			#define BU_WASM_EXPORT(name) __declspec(dllexport)
		#endif
	#elif BU_INTERNAL_USE_SHARED_DLL
		#if defined(__cplusplus)
			#define BU_WASM_EXPORT(name) extern "C" __declspec(dllimport)
		#else
			#define BU_WASM_EXPORT(name) __declspec(dllimport)
		#endif
	#elif defined(__cplusplus)
		#define BU_WASM_EXPORT(name) extern "C"
	#else
		#define BU_WASM_EXPORT(name)
	#endif
	#undef BU_INTERNAL_BUILD_SHARED_DLL
	#undef BU_INTERNAL_USE_SHARED_DLL
#elif (defined(__GNUC__) && (__GNUC__ >= 4)) || defined(__clang__)
	#if defined(__cplusplus)
		#define BU_WASM_EXPORT(name) extern "C" __attribute__((visibility("default")))
	#else
		#define BU_WASM_EXPORT(name) __attribute__((visibility("default")))
	#endif
#elif defined(__cplusplus)
	#define BU_WASM_EXPORT(name) extern "C"
#else
	#define BU_WASM_EXPORT(name)
#endif
#endif // BU_WASM_EXPORT

// wasm_bool_t is an alias for uint32_t
typedef uint32_t wasm_bool_t;

// Compression constants

#define BU_QUALITY_MIN 1
#define BU_QUALITY_MAX 100

#define BU_EFFORT_MIN 0
#define BU_EFFORT_MAX 10
#define BU_EFFORT_SUPER_FAST 0
#define BU_EFFORT_FAST 2
#define BU_EFFORT_NORMAL 5
#define BU_EFFORT_DEFAULT 2
#define BU_EFFORT_SLOW 8
#define BU_EFFORT_VERY_SLOW 10

#define BU_COMP_FLAGS_NONE  					(0u)
#define BU_COMP_FLAGS_USE_OPENCL       			(1u << 8 )
#define BU_COMP_FLAGS_THREADED         			(1u << 9 )
#define BU_COMP_FLAGS_DEBUG_OUTPUT     			(1u << 10)
#define BU_COMP_FLAGS_KTX2_OUTPUT      			(1u << 11)
#define BU_COMP_FLAGS_KTX2_UASTC_ZSTD  			(1u << 12)
#define BU_COMP_FLAGS_SRGB             			(1u << 13)
#define BU_COMP_FLAGS_GEN_MIPS_CLAMP   			(1u << 14)
#define BU_COMP_FLAGS_GEN_MIPS_WRAP    			(1u << 15)
#define BU_COMP_FLAGS_Y_FLIP           			(1u << 16)
#define BU_COMP_FLAGS_PRINT_STATS      			(1u << 18)
#define BU_COMP_FLAGS_PRINT_STATUS     			(1u << 19)
#define BU_COMP_FLAGS_DEBUG_IMAGES     			(1u << 20)
#define BU_COMP_FLAGS_REC2020          			(1u << 21)
#define BU_COMP_FLAGS_VALIDATE_OUTPUT  			(1u << 22)

#define BU_COMP_FLAGS_XUASTC_LDR_FULL_ARITH  	(0u)
#define BU_COMP_FLAGS_XUASTC_LDR_HYBRID       	(1u << 23)
#define BU_COMP_FLAGS_XUASTC_LDR_FULL_ZSTD    	(2u << 23)
#define BU_COMP_FLAGS_XUASTC_LDR_SYNTAX_SHIFT  	(23u)
#define BU_COMP_FLAGS_XUASTC_LDR_SYNTAX_MASK   	(3u)

#define BU_COMP_FLAGS_TEXTURE_TYPE_2D				(0u << 25)
#define BU_COMP_FLAGS_TEXTURE_TYPE_2D_ARRAY			(1u << 25)
#define BU_COMP_FLAGS_TEXTURE_TYPE_CUBEMAP_ARRAY	(2u << 25)
#define BU_COMP_FLAGS_TEXTURE_TYPE_VIDEO_FRAMES		(3u << 25)
#define BU_COMP_FLAGS_TEXTURE_TYPE_SHIFT			(25u)
#define BU_COMP_FLAGS_TEXTURE_TYPE_MASK				(3u)

// ASTC/XUASTC LDR deblocking control. By default block sizes with >= 80 texels (10x8 or larger) always get deblocking-aware encoding and the
// deblocking ID is written to the output file, and so do 40-64 texel block sizes (8x5, 8x6, 10x5, 10x6, 8x8) when the LRDO level in effect is > 20
// (XUASTC LDR and ASTC LDR; 0 if LRDO isn't compiled in, see bu_is_lrdo_supported()) or, XUASTC LDR only, the quality level is in [1,60); smaller
// block sizes never do.
#define BU_COMP_FLAGS_DISABLE_DEBLOCKING			(1u << 27) // disable all deblocking related features
#define BU_COMP_FLAGS_FORCE_DEBLOCKING				(1u << 28) // force deblocking-aware encoding on all block sizes

// XUBC7 only: selects the BC7 base encoder (and, for bc7e_scalar, its quality level), packed into a 3-bit field.
// Field value 0 = bc7f (the default fast real-time packer; no level). Values 1-7 = bc7e_scalar (slower, higher quality)
// at level 0-6 (i.e. bc7e_scalar level = field value - 1). Build a bc7e_scalar value as (unsigned: levels 3-6 set bit 31):
//   ((uint32_t)(level + 1) << BU_COMP_FLAGS_XUBC7_BASE_ENCODER_SHIFT)
#define BU_COMP_FLAGS_XUBC7_BASE_ENCODER_BC7F		(0u << 29)
#define BU_COMP_FLAGS_XUBC7_BASE_ENCODER_SHIFT		(29u)
#define BU_COMP_FLAGS_XUBC7_BASE_ENCODER_MASK		(7u)

// Flag bits >= 32: flags_and_quality is a uint64_t, so hold the flags in a uint64_t variable to use these (a uint32_t drops them).
// The upper 32 bits used to be ignored; now they carry these options, and the reserved bits 43-63 make bu_compress_texture() fail.
// XUASTC LDR only: by default, every level of a full arith or hybrid file with >= 3 blocks uses model priming, and large levels of every profile (full
// ZStd too) are split into stripes; such files can only be decoded by transcoders that support them. Full ZStd output is never primed.
// The default XUASTC LDR syntax is full arith (BU_COMP_FLAGS_XUASTC_LDR_FULL_ARITH), so to write a full arith or hybrid file that older (released)
// transcoders can decode, set BOTH bits; for a full ZStd file (BU_COMP_FLAGS_XUASTC_LDR_FULL_ZSTD) BU_COMP_FLAGS_XUASTC_LDR_NO_STRIPES is enough.
// BU_COMP_FLAGS_XUASTC_LDR_NO_STRIPES also applies to plain ASTC LDR 4x4-12x12: its LZ-RDO stage (LRDO level > 0) then codes each level as one strip.
// Build flags with unsigned types: a negative signed int (e.g. an XUBC7 bc7e_scalar base encoder field at levels 3-6, which sets bit 31, held in
// a plain int) sign-extends into bits 32-63 and is rejected (reserved bits, invalid LRDO level 127). From JavaScript, pass the 64-bit value as BigInt(flags >>> 0)
// (plus BigInt high bits as needed), not BigInt(flags) on a negative 32-bit Number.
#define BU_COMP_FLAGS_XUASTC_LDR_NO_MODEL_PRIMING	(1ULL << 32) // disable model priming (tool: -xuastc_no_model_priming)
#define BU_COMP_FLAGS_XUASTC_LDR_NO_STRIPES			(1ULL << 33) // disable stripes (tool: -xuastc_no_stripes)

// Bits 34-40: the unified LRDO level (tool: -lrdo), a 7-bit field, valid values 0-100 (0 = off, the default); 101-127 make bu_compress_texture() fail.
// Used by XUASTC LDR 4x4-12x12 and plain ASTC LDR 4x4-12x12 (the LZ-RDO stage: smaller output after Zstd, best with BU_COMP_FLAGS_KTX2_UASTC_ZSTD)
// (both only if the library was built with XUASTC LDR LRDO, BASISU_SUPPORT_XUASTC_LDR_LRDO=1; otherwise a nonzero level is ignored with a warning)
// and XUBC7; other formats ignore it. Build the bits with bu_comp_flags_lrdo_level(), or as
// ((uint64_t)level << BU_COMP_FLAGS_LRDO_LEVEL_SHIFT). From JavaScript: BigInt(level) << 34n.
#define BU_COMP_FLAGS_LRDO_LEVEL_SHIFT				(34u)
#define BU_COMP_FLAGS_LRDO_LEVEL_MASK				(0x7Fu)

// Returns the flags_and_quality bits for LRDO level lrdo_level (0-100; larger values are clamped to 100). OR the result into a uint64_t flags variable.
static inline uint64_t bu_comp_flags_lrdo_level(uint32_t lrdo_level)
{
	return (uint64_t)((lrdo_level > 100u) ? 100u : lrdo_level) << BU_COMP_FLAGS_LRDO_LEVEL_SHIFT;
}

// Bit 41: normal map / non-photographic data preset (tool: -normal_map, JS: setNormalMapPreset()), for normal maps, masks, roughness etc.: linear
// (as if BU_COMP_FLAGS_SRGB were off), no ETC1S endpoint/selector RDO, no XUASTC/ASTC LDR deblocking or sharpening. Doesn't renormalize normals.
// bu_compress_texture() fails if BU_COMP_FLAGS_SRGB or BU_COMP_FLAGS_FORCE_DEBLOCKING is also set. From JavaScript: 1n << 41n.
#define BU_COMP_FLAGS_NORMAL_MAP					(1ULL << 41)

// Bit 42: XUBC7 only: exact opaque alpha (tool: -xubc7_exact_opaque_alpha, C++: basis_compressor_params::m_xubc7_exact_opaque_alpha, JS: setXUBC7ExactOpaqueAlpha()):
// every fully opaque 4x4 block decodes alpha 255 exactly (bc7f and bc7e_scalar). Off (the default), BC7 mode 6 may decode opaque alpha as 254 for
// slightly better RGB. Other formats ignore it. Libraries that predate it reject it (it was reserved), so check bu_get_known_flags(). From JavaScript: 1n << 42n.
#define BU_COMP_FLAGS_XUBC7_EXACT_OPAQUE_ALPHA		(1ULL << 42)

#define BU_COMP_FLAGS_VERBOSE (BU_COMP_FLAGS_DEBUG_OUTPUT | BU_COMP_FLAGS_PRINT_STATS | BU_COMP_FLAGS_PRINT_STATUS)

// Compression options (bu_comp_params_set_option_u32() / bu_comp_params_get_option_u32()): per comp params settings for the following
// bu_compress_texture() calls, each with a default that new params (and bu_comp_params_clear()) start with. New options get new ids; an id is
// never reused. BU_OPT_TOTAL is the number of ids (valid ids are 1 to BU_OPT_TOTAL - 1).
// BU_OPT_NUM_THREADS: with BU_COMP_FLAGS_THREADED, the number of threads to use; 0 (the default) = the hardware thread count (8 in threaded WASI
//   modules, which can't query it). Larger than 256 is clamped (16 in threaded WASI modules, whose thread stacks use linear memory). Single threaded WASI modules (basisu_module_st) can't create threads: no effect there.
// BU_OPT_COMPUTE_STATS: 1 (the default) = compute the quality statistics (BU_STAT_*: an extra transcode of the output and PSNR measurements);
//   0 = skip them (faster; bu_comp_params_get_stat() then returns 0.0). The compressed output is the same either way. Values: 0 or 1.
//   Computing the stats also validates the output (transcodes it back); with 0 that check only runs with BU_COMP_FLAGS_VALIDATE_OUTPUT.
// BU_OPT_SWIZZLE: the source channel of each output channel, one per byte, R in the low byte (the same packing as BT_RT_ENCODE_SWIZZLE_IDENTITY):
//   BU_SWIZZLE_IDENTITY (the default) = R,G,B,A. E.g. 0x00000000 = R,R,R,R (a grayscale source), 0x03000000 = R,R,R,A. Each byte must be 0-3.
//   HDR sources: RGB only (the output alpha is always 1.0).
// BU_OPT_FORCE_ALPHA: 1 = write alpha data even if every source alpha is 255 (ETC1S: an alpha slice); 0 (the default) = only if some alpha isn't.
//   No effect on HDR sources.
#define BU_OPT_NUM_THREADS						1
#define BU_OPT_COMPUTE_STATS					2
#define BU_OPT_SWIZZLE							3
#define BU_OPT_FORCE_ALPHA						4
// Mipmap generation (BU_COMP_FLAGS_GEN_MIPS_CLAMP / _WRAP):
// None of the BU_OPT_MIP_* options matter without a GEN_MIPS flag, or when mipmap levels are supplied (bu_comp_params_set_image_level_*()).
// BU_OPT_MIP_FILTER: the downsampling filter, BU_MIP_FILTER_* (default BU_MIP_FILTER_KAISER). HDR sources always use a box filter.
// BU_OPT_MIP_SMALLEST_DIM: generate levels down to this size (the largest dimension; 1-16384, default 1 = down to 1x1).
// BU_OPT_MIP_RENORMALIZE: 1 = renormalize each texel as a unit vector after filtering (normal maps; LDR sources only); 0 (the default).
// BU_OPT_MIP_FAST: 1 (the default) = each level is filtered from the previous one; 0 = each level from level 0 (slower, a little sharper).
#define BU_OPT_MIP_FILTER						5
#define BU_OPT_MIP_SMALLEST_DIM					6
#define BU_OPT_MIP_RENORMALIZE					7
#define BU_OPT_MIP_FAST							8
// BU_OPT_ENSURE_DIV4_MODE: make each source image's width and height divisible by 4, before compression (the output records the new size;
//   generated mips follow it). Some D3D10/11/12 devices need a BC texture's top mip level divisible by 4 (UnalignedBlockTexturesSupported = FALSE,
//   see https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_feature_data_d3d12_options8). An image that is already divisible
//   by 4 is untouched. Values (basisu::ensure_div4_mode):
//   - BU_ENSURE_DIV4_NONE (0, the default): off.
//   - BU_ENSURE_DIV4_REPLICATE (1): enlarge to the next multiple of 4 by duplicating the right/bottom edge pixels (on the right and at the end of
//     the stored rows). Not for tiling textures (the duplicated edge breaks the wrap): use BU_ENSURE_DIV4_RESIZE with
//     BU_COMP_FLAGS_GEN_MIPS_WRAP for those.
//   - BU_ENSURE_DIV4_RESIZE (2): resample to the next multiple of 4 on each axis independently (61x37 -> 64x40), with the tent filter (there's
//     no filter option here); LDR is filtered in linear light for sRGB data, HDR in linear float. Edges clamped, or wrapped with
//     BU_COMP_FLAGS_GEN_MIPS_WRAP (use it for tiling textures; it also turns on mipmap generation).
//   - BU_ENSURE_DIV4_POINT (3): enlarge to the next multiple of 4 on each axis independently (61x37 -> 64x40) using nearest-neighbor point
//     sampling (no filtering, exact texel copies for both LDR and HDR).
//   Images with supplied mipmap levels (bu_comp_params_set_image_level_*()) are left alone: a warning is printed if they aren't divisible by 4.
//   With status output (BU_COMP_FLAGS_PRINT_STATUS) each padded, resized, or point-resampled image prints one line.
//   Order: y flip (BU_COMP_FLAGS_Y_FLIP), then the padding, resize, or point-resampling, so the image always starts at texel (0,0) and V=0 is
//   the image's first row (its bottom row with the y flip).
//   Other values are rejected (bu_comp_params_set_option_u32() returns false, the value is unchanged). Older modules reject this id, value 2,
//   or value 3 (modules from before the resize or point-resample modes).
#define BU_OPT_ENSURE_DIV4_MODE					9
#define BU_OPT_TOTAL							10

// BU_OPT_ENSURE_DIV4_MODE values
#define BU_ENSURE_DIV4_NONE						0
#define BU_ENSURE_DIV4_REPLICATE				1
#define BU_ENSURE_DIV4_RESIZE					2
#define BU_ENSURE_DIV4_POINT					3

// BU_OPT_MIP_FILTER values (the encoder's resampler filters)
#define BU_MIP_FILTER_BOX						0
#define BU_MIP_FILTER_TENT						1
#define BU_MIP_FILTER_BELL						2
#define BU_MIP_FILTER_B_SPLINE					3
#define BU_MIP_FILTER_MITCHELL					4
#define BU_MIP_FILTER_BLACKMAN					5
#define BU_MIP_FILTER_LANCZOS3					6
#define BU_MIP_FILTER_LANCZOS4					7
#define BU_MIP_FILTER_LANCZOS6					8
#define BU_MIP_FILTER_LANCZOS12					9
#define BU_MIP_FILTER_KAISER					10
#define BU_MIP_FILTER_GAUSSIAN					11
#define BU_MIP_FILTER_CATMULLROM				12
#define BU_MIP_FILTER_QUADRATIC_INTERP			13
#define BU_MIP_FILTER_QUADRATIC_APPROX			14
#define BU_MIP_FILTER_QUADRATIC_MIX				15
#define BU_MIP_FILTER_TOTAL						16

#define BU_SWIZZLE_IDENTITY						0x03020100u

// bu_comp_params_get_error() result codes (the same values as basisu::basis_compressor::error_code)
#define BU_COMP_ERROR_SUCCESS						0  // success, or no bu_compress_texture() call yet
#define BU_COMP_ERROR_FAILED_INITIALIZING			1  // basis_compressor::init() failed (e.g. unsupported parameter combination)
#define BU_COMP_ERROR_FAILED_READING_SOURCE_IMAGES	2
#define BU_COMP_ERROR_FAILED_VALIDATING				3  // e.g. invalid mipmap/array/cubemap dimensions
#define BU_COMP_ERROR_FAILED_ENCODE_UASTC			4
#define BU_COMP_ERROR_FAILED_FRONTEND				5
#define BU_COMP_ERROR_FAILED_FRONTEND_EXTRACT		6
#define BU_COMP_ERROR_FAILED_BACKEND				7
#define BU_COMP_ERROR_FAILED_CREATE_BASIS_FILE		8
#define BU_COMP_ERROR_FAILED_WRITING_OUTPUT			9  // also: out of memory allocating the output
#define BU_COMP_ERROR_FAILED_UASTC_RDO_POST_PROCESS	10
#define BU_COMP_ERROR_FAILED_CREATE_KTX2_FILE		11
#define BU_COMP_ERROR_FAILED_INVALID_PARAMETERS		12 // invalid arguments or flags (e.g. reserved flag bits, LRDO level > 100, no source images)

// bu_comp_params_get_stat() stat_id values: quality statistics of the last successful bu_compress_texture() call, measured on the first image (mipmap level 0,
// first layer/face) after transcoding the output. "Transcoded" is ETC1S/UASTC LDR 4x4 for those formats, ASTC LDR for ASTC/XUASTC LDR and XUBC7, ASTC HDR for HDR.
// A stat that doesn't apply to the format is 0.
#define BU_STAT_VALID								0  // 1.0 if the stats below are valid (the last bu_compress_texture() succeeded), else 0.0
#define BU_STAT_RGB_AVG_PSNR						1  // transcoded RGB PSNR (LDR and HDR)
#define BU_STAT_RGBA_AVG_PSNR						2  // transcoded RGBA PSNR (LDR)
#define BU_STAT_A_AVG_PSNR							3  // transcoded alpha PSNR (LDR)
#define BU_STAT_LUMA_709_PSNR						4  // transcoded Rec. 709 luma PSNR (LDR)
#define BU_STAT_LUMA_601_PSNR						5  // transcoded Rec. 601 luma PSNR (LDR)
#define BU_STAT_HDR_ASTC_LOG2_PSNR					6  // HDR: transcoded ASTC HDR log2 RGB PSNR
#define BU_STAT_HDR_BC6H_PSNR						7  // HDR: transcoded BC6H RGB PSNR
#define BU_STAT_HDR_BC6H_LOG2_PSNR					8  // HDR: transcoded BC6H log2 RGB PSNR
#define BU_STAT_BC7_RGB_AVG_PSNR					9  // LDR: transcoded BC7 RGB PSNR (native BC7 for XUBC7)
#define BU_STAT_BC7_RGBA_AVG_PSNR					10 // LDR: transcoded BC7 RGBA PSNR
#define BU_STAT_BC7_A_AVG_PSNR						11 // LDR: transcoded BC7 alpha PSNR
#define BU_STAT_BC7_LUMA_709_PSNR					12 // LDR: transcoded BC7 Rec. 709 luma PSNR
#define BU_STAT_PSNR_HVS_M_Y						13 // LDR: transcoded PSNR-HVS-M of narrow range Rec. 601 Y (8-bit), 0 if not computed
#define BU_STAT_TOTAL								14

// basist::basis_tex_format: the supported .ktx2 (and .basis) file format types
#define BTF_ETC1S 0
#define BTF_UASTC_LDR_4X4 1
#define BTF_UASTC_HDR_4X4 2
#define BTF_ASTC_HDR_6X6 3
#define BTF_UASTC_HDR_6X6 4
#define BTF_XUASTC_LDR_4X4 5
#define BTF_XUASTC_LDR_5X4 6
#define BTF_XUASTC_LDR_5X5 7
#define BTF_XUASTC_LDR_6X5 8
#define BTF_XUASTC_LDR_6X6 9
#define BTF_XUASTC_LDR_8X5 10
#define BTF_XUASTC_LDR_8X6 11
#define BTF_XUASTC_LDR_10X5 12
#define BTF_XUASTC_LDR_10X6 13
#define BTF_XUASTC_LDR_8X8 14
#define BTF_XUASTC_LDR_10X8 15
#define BTF_XUASTC_LDR_10X10 16
#define BTF_XUASTC_LDR_12X10 17
#define BTF_XUASTC_LDR_12X12 18
#define BTF_ASTC_LDR_4X4 19
#define BTF_ASTC_LDR_5X4 20
#define BTF_ASTC_LDR_5X5 21
#define BTF_ASTC_LDR_6X5 22
#define BTF_ASTC_LDR_6X6 23
#define BTF_ASTC_LDR_8X5 24
#define BTF_ASTC_LDR_8X6 25
#define BTF_ASTC_LDR_10X5 26
#define BTF_ASTC_LDR_10X6 27
#define BTF_ASTC_LDR_8X8 28
#define BTF_ASTC_LDR_10X8 29
#define BTF_ASTC_LDR_10X10 30
#define BTF_ASTC_LDR_12X10 31
#define BTF_ASTC_LDR_12X12 32
#define BTF_XUBC7 33
// Standard BC1-5/BC7/BC6H KTX2 files (KTX2-read-only: never valid for .basis files or bu_compress_texture(), the encoder can't produce them).
// BTF_BC6H is HDR (BC6H UFLOAT).
#define BTF_BC1 34
#define BTF_BC2 35
#define BTF_BC3 36
#define BTF_BC4 37
#define BTF_BC5 38
#define BTF_BC7 39
#define BTF_BC6H 40
// Standard ASTC HDR 4x4 KTX2 files (vkFormat ASTC_4x4_SFLOAT_BLOCK, DFD color model ASTC; not UASTC HDR 4x4, which is BTF_UASTC_HDR_4X4):
// KTX2-read-only like the BC formats above. HDR.
#define BTF_ASTC_HDR_4X4 41
// Standard ASTC HDR KTX2 files at the other 2D block sizes (vkFormat ASTC_WxH_SFLOAT_BLOCK, DFD color model ASTC; ASTC HDR 6x6 is BTF_ASTC_HDR_6X6):
// KTX2-read-only like BTF_ASTC_HDR_4X4. HDR. The order is the ASTC LDR order (by total # of samples).
#define BTF_ASTC_HDR_5X4 42
#define BTF_ASTC_HDR_5X5 43
#define BTF_ASTC_HDR_6X5 44
#define BTF_ASTC_HDR_8X5 45
#define BTF_ASTC_HDR_8X6 46
#define BTF_ASTC_HDR_10X5 47
#define BTF_ASTC_HDR_10X6 48
#define BTF_ASTC_HDR_8X8 49
#define BTF_ASTC_HDR_10X8 50
#define BTF_ASTC_HDR_10X10 51
#define BTF_ASTC_HDR_12X10 52
#define BTF_ASTC_HDR_12X12 53
#define BTF_TOTAL_FORMATS 54

// Transcoding constants

// basist::transcoder_texture_format: the supported transcode GPU texture formats (BT_TF_ETC2_RGBA is ETC2 RGBA; the opaque 8-byte ETC2 RGB is
// BT_TF_ETC2_RGB, appended at 41). basisu_wasm_transcoder_api.cpp static_asserts these against the enum.
#define BT_TF_ETC1_RGB 0
#define BT_TF_ETC2_RGBA 1
#define BT_TF_BC1_RGB 2
#define BT_TF_BC3_RGBA 3
#define BT_TF_BC4_R 4
#define BT_TF_BC5_RG 5
#define BT_TF_BC7_RGBA 6
#define BT_TF_PVRTC1_4_RGB 8
#define BT_TF_PVRTC1_4_RGBA 9
#define BT_TF_ASTC_LDR_4X4_RGBA 10
#define BT_TF_ATC_RGB 11
#define BT_TF_ATC_RGBA 12
#define BT_TF_FXT1_RGB 17
#define BT_TF_PVRTC2_4_RGB 18
#define BT_TF_PVRTC2_4_RGBA 19
#define BT_TF_ETC2_EAC_R11 20
#define BT_TF_ETC2_EAC_RG11 21
#define BT_TF_BC6H 22
#define BT_TF_ASTC_HDR_4X4_RGBA 23
#define BT_TF_RGBA32 13
#define BT_TF_RGB565 14
#define BT_TF_BGR565 15
#define BT_TF_RGBA4444 16
#define BT_TF_RGB_HALF 24
#define BT_TF_RGBA_HALF 25
#define BT_TF_RGB_9E5 26
#define BT_TF_ASTC_HDR_6X6_RGBA 27
#define BT_TF_ASTC_LDR_5X4_RGBA 28
#define BT_TF_ASTC_LDR_5X5_RGBA 29
#define BT_TF_ASTC_LDR_6X5_RGBA 30
#define BT_TF_ASTC_LDR_6X6_RGBA 31
#define BT_TF_ASTC_LDR_8X5_RGBA 32
#define BT_TF_ASTC_LDR_8X6_RGBA 33
#define BT_TF_ASTC_LDR_10X5_RGBA 34
#define BT_TF_ASTC_LDR_10X6_RGBA 35
#define BT_TF_ASTC_LDR_8X8_RGBA 36
#define BT_TF_ASTC_LDR_10X8_RGBA 37
#define BT_TF_ASTC_LDR_10X10_RGBA 38
#define BT_TF_ASTC_LDR_12X10_RGBA 39
#define BT_TF_ASTC_LDR_12X12_RGBA 40
#define BT_TF_ETC2_RGB 41
// ASTC HDR at the other 2D block sizes (HDR 4x4/6x6 are above): each is only the native (copy) target of the matching BTF_ASTC_HDR_WxH file.
#define BT_TF_ASTC_HDR_5X4_RGBA 42
#define BT_TF_ASTC_HDR_5X5_RGBA 43
#define BT_TF_ASTC_HDR_6X5_RGBA 44
#define BT_TF_ASTC_HDR_8X5_RGBA 45
#define BT_TF_ASTC_HDR_8X6_RGBA 46
#define BT_TF_ASTC_HDR_10X5_RGBA 47
#define BT_TF_ASTC_HDR_10X6_RGBA 48
#define BT_TF_ASTC_HDR_8X8_RGBA 49
#define BT_TF_ASTC_HDR_10X8_RGBA 50
#define BT_TF_ASTC_HDR_10X10_RGBA 51
#define BT_TF_ASTC_HDR_12X10_RGBA 52
#define BT_TF_ASTC_HDR_12X12_RGBA 53
// BC2 (DXT2/DXT3: explicit 4-bit alpha + 4-color BC1 color): real-time raster encode / image_transcoder target only (not a .basis/KTX2/DDS transcode target yet).
#define BT_TF_BC2_RGBA 54
#define BT_TF_TOTAL_TEXTURE_FORMATS 55

// basist::basisu_decode_flags: Transcode decode flags (bt_ktx2_transcode_image_level decode_flags parameter, logically OR'd)
#define BT_DECODE_FLAGS_PVRTC_DECODE_TO_NEXT_POW2 2
#define BT_DECODE_FLAGS_TRANSCODE_ALPHA_DATA_TO_OPAQUE_FORMATS 4
#define BT_DECODE_FLAGS_BC1_FORBID_THREE_COLOR_BLOCKS 8
#define BT_DECODE_FLAGS_OUTPUT_HAS_ALPHA_INDICES 16
#define BT_DECODE_FLAGS_HIGH_QUALITY 32
#define BT_DECODE_FLAGS_DEPRECATED_NO_ETC1S_CHROMA_FILTERING 64 // was BT_DECODE_FLAGS_NO_ETC1S_CHROMA_FILTERING (renamed 2026-11-26 to break old callers; ignored; ETC1S chroma filtering is now opt-in: BT_DECODE_FLAGS_ETC1S_HIGH_QUALITY_CHROMA_FILTERING)
#define BT_DECODE_FLAGS_NO_DEBLOCK_FILTERING 128
#define BT_DECODE_FLAGS_FORCE_DEBLOCK_FILTERING 512
#define BT_DECODE_FLAGS_XUASTC_LDR_DISABLE_FAST_BC7_TRANSCODING 1024
// BT_DECODE_FLAGS_ALLOW_JOB_POOL: this transcode may use the global job pool set with bt_set_job_pool_threads() (or by a native host through
// basist::basisu_transcoder_set_job_pool()); without a pool the flag has no effect and transcoding is single threaded.
#define BT_DECODE_FLAGS_ALLOW_JOB_POOL 2048
// ETC2 RGB and ETC2 RGBA: encode the color (ETC2 RGBA: its color half) as plain ETC1 instead of full ETC2 RGB (planar/T/H), see
// basist::cDecodeFlagsNoFullETC2Encoder (ETC2 RGB output then equals ETC1 RGB's)
#define BT_DECODE_FLAGS_NO_FULL_ETC2_ENCODER 4096
// BC7 from UASTC LDR 4x4 / XUASTC LDR / ASTC LDR (and DDS/KTX2 sources re-encoded to BC7): opaque blocks decode alpha 255 exactly (default: pure
// quality, opaque alpha may decode as 254/251), see basist::cDecodeFlagsBC7ExactOpaqueAlpha. For XUASTC LDR this automatically disables the fast
// direct BC7 paths.
#define BT_DECODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA 8192
// ETC1S only: the adaptive chroma filter (re-encodes the filtered blocks), see basist::cDecodeFlagsETC1SHighQualityChromaFiltering. Off by default.
#define BT_DECODE_FLAGS_ETC1S_HIGH_QUALITY_CHROMA_FILTERING 16384

// bt_rt_encode_image() / bt_rt_encode_image_etc1_rgb_a() rt_flags (real-time raster encoding, basist::basisu_rt_encode_image(); logically OR'd):
// BT_RT_ENCODE_FLAGS_HIGH_QUALITY: rt_encode_params::set_high_quality(true) (BC1 HQ, BC7 partially analytical, etc2f HQ, 16-table EAC; not ASTC).
#define BT_RT_ENCODE_FLAGS_HIGH_QUALITY 1
// BT_RT_ENCODE_FLAGS_NO_FULL_ETC2_ENCODER: ETC2 RGB and ETC2 RGBA's color as plain ETC1 (rt_encode_params::m_full_etc2 = false).
#define BT_RT_ENCODE_FLAGS_NO_FULL_ETC2_ENCODER 2
// BT_RT_ENCODE_FLAGS_ALLOW_JOB_POOL: rt_encode_params::m_allow_job_pool: like BT_DECODE_FLAGS_ALLOW_JOB_POOL, this encode may use the job pool set with
// bt_set_job_pool_threads(); without one it's single threaded.
#define BT_RT_ENCODE_FLAGS_ALLOW_JOB_POOL 4
// BT_RT_ENCODE_FLAGS_BC1_HIGHER_QUALITY: BC1, BC2's color half, and BC3's color half with cEncodeBC1HigherQuality (slower; replaces the HIGH_QUALITY flag's BC1 setting).
#define BT_RT_ENCODE_FLAGS_BC1_HIGHER_QUALITY 8
// BT_RT_ENCODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA: rt_encode_params::m_bc7_exact_opaque_alpha (BC7: opaque blocks decode alpha 255 exactly; off by default,
// pure quality, where bc7f's mode 6 may decode opaque alpha as 254).
#define BT_RT_ENCODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA 16
// The swizzle argument: output channel i = RGBA-expanded input channel ((swizzle >> (i * 8)) & 0xFF), each 0-3 or 0xFF (default).
// Pass BT_RT_ENCODE_SWIZZLE_DEFAULT (0xFFFFFFFF) for the default, or BT_RT_ENCODE_SWIZZLE_IDENTITY (0x03020100) for explicit R,G,B,A.
// With the default swizzle, 2-component (gray, alpha) input to BC5 and EAC RG11 stores gray and alpha. Any swizzle entry you set, even to its
// identity value, makes the swizzle explicit: unset entries then mean their own channel (0,1,2,3). E.g. 0x03020300 packs R,A from 3- or 4-component input.
// Note: 0 is NOT the default or identity, it's R,R,R,R: pass BT_RT_ENCODE_SWIZZLE_DEFAULT or BT_RT_ENCODE_SWIZZLE_IDENTITY.
#define BT_RT_ENCODE_SWIZZLE_IDENTITY 0x03020100
#define BT_RT_ENCODE_SWIZZLE_DEFAULT 0xFFFFFFFF
// The bc7f_flags / astc_bc7f_flags presets (basist::bc7f::cPackBC7FlagDefault* in transcoder/basisu_transcoder_internal.h; the individual bits are
// the cPackBC7Flag* values there). 0 selects the default (BT_RT_ENCODE_BC7F_DEFAULT, or for BC7 with BT_RT_ENCODE_FLAGS_HIGH_QUALITY
// BT_RT_ENCODE_BC7F_DEFAULT_PARTIALLY_ANALYTICAL), so bc7f's flags value 0 itself can't be requested through this API.
#define BT_RT_ENCODE_BC7F_DEFAULT_FASTEST 128
#define BT_RT_ENCODE_BC7F_DEFAULT_FASTER 176
#define BT_RT_ENCODE_BC7F_DEFAULT_FAST 179
#define BT_RT_ENCODE_BC7F_DEFAULT 255
#define BT_RT_ENCODE_BC7F_DEFAULT_PARTIALLY_ANALYTICAL 1023

// The unprefixed names of the BT_TF_*, BT_DECODE_FLAGS_* and BT_RT_ENCODE_* constants above (the names before the BT_ prefix was
// added), kept as aliases so existing code builds unchanged. New code should use the BT_ names. Define BT_NO_UNPREFIXED_NAMES before
// including the C API headers to leave these out (e.g. when TF_* or DECODE_FLAGS_* collide with another library's names).
#ifndef BT_NO_UNPREFIXED_NAMES
#define TF_ETC1_RGB BT_TF_ETC1_RGB
#define TF_ETC2_RGBA BT_TF_ETC2_RGBA
#define TF_BC1_RGB BT_TF_BC1_RGB
#define TF_BC3_RGBA BT_TF_BC3_RGBA
#define TF_BC4_R BT_TF_BC4_R
#define TF_BC5_RG BT_TF_BC5_RG
#define TF_BC7_RGBA BT_TF_BC7_RGBA
#define TF_PVRTC1_4_RGB BT_TF_PVRTC1_4_RGB
#define TF_PVRTC1_4_RGBA BT_TF_PVRTC1_4_RGBA
#define TF_ASTC_LDR_4X4_RGBA BT_TF_ASTC_LDR_4X4_RGBA
#define TF_ATC_RGB BT_TF_ATC_RGB
#define TF_ATC_RGBA BT_TF_ATC_RGBA
#define TF_FXT1_RGB BT_TF_FXT1_RGB
#define TF_PVRTC2_4_RGB BT_TF_PVRTC2_4_RGB
#define TF_PVRTC2_4_RGBA BT_TF_PVRTC2_4_RGBA
#define TF_ETC2_EAC_R11 BT_TF_ETC2_EAC_R11
#define TF_ETC2_EAC_RG11 BT_TF_ETC2_EAC_RG11
#define TF_BC6H BT_TF_BC6H
#define TF_ASTC_HDR_4X4_RGBA BT_TF_ASTC_HDR_4X4_RGBA
#define TF_RGBA32 BT_TF_RGBA32
#define TF_RGB565 BT_TF_RGB565
#define TF_BGR565 BT_TF_BGR565
#define TF_RGBA4444 BT_TF_RGBA4444
#define TF_RGB_HALF BT_TF_RGB_HALF
#define TF_RGBA_HALF BT_TF_RGBA_HALF
#define TF_RGB_9E5 BT_TF_RGB_9E5
#define TF_ASTC_HDR_6X6_RGBA BT_TF_ASTC_HDR_6X6_RGBA
#define TF_ASTC_LDR_5X4_RGBA BT_TF_ASTC_LDR_5X4_RGBA
#define TF_ASTC_LDR_5X5_RGBA BT_TF_ASTC_LDR_5X5_RGBA
#define TF_ASTC_LDR_6X5_RGBA BT_TF_ASTC_LDR_6X5_RGBA
#define TF_ASTC_LDR_6X6_RGBA BT_TF_ASTC_LDR_6X6_RGBA
#define TF_ASTC_LDR_8X5_RGBA BT_TF_ASTC_LDR_8X5_RGBA
#define TF_ASTC_LDR_8X6_RGBA BT_TF_ASTC_LDR_8X6_RGBA
#define TF_ASTC_LDR_10X5_RGBA BT_TF_ASTC_LDR_10X5_RGBA
#define TF_ASTC_LDR_10X6_RGBA BT_TF_ASTC_LDR_10X6_RGBA
#define TF_ASTC_LDR_8X8_RGBA BT_TF_ASTC_LDR_8X8_RGBA
#define TF_ASTC_LDR_10X8_RGBA BT_TF_ASTC_LDR_10X8_RGBA
#define TF_ASTC_LDR_10X10_RGBA BT_TF_ASTC_LDR_10X10_RGBA
#define TF_ASTC_LDR_12X10_RGBA BT_TF_ASTC_LDR_12X10_RGBA
#define TF_ASTC_LDR_12X12_RGBA BT_TF_ASTC_LDR_12X12_RGBA
#define TF_ETC2_RGB BT_TF_ETC2_RGB
#define TF_ASTC_HDR_5X4_RGBA BT_TF_ASTC_HDR_5X4_RGBA
#define TF_ASTC_HDR_5X5_RGBA BT_TF_ASTC_HDR_5X5_RGBA
#define TF_ASTC_HDR_6X5_RGBA BT_TF_ASTC_HDR_6X5_RGBA
#define TF_ASTC_HDR_8X5_RGBA BT_TF_ASTC_HDR_8X5_RGBA
#define TF_ASTC_HDR_8X6_RGBA BT_TF_ASTC_HDR_8X6_RGBA
#define TF_ASTC_HDR_10X5_RGBA BT_TF_ASTC_HDR_10X5_RGBA
#define TF_ASTC_HDR_10X6_RGBA BT_TF_ASTC_HDR_10X6_RGBA
#define TF_ASTC_HDR_8X8_RGBA BT_TF_ASTC_HDR_8X8_RGBA
#define TF_ASTC_HDR_10X8_RGBA BT_TF_ASTC_HDR_10X8_RGBA
#define TF_ASTC_HDR_10X10_RGBA BT_TF_ASTC_HDR_10X10_RGBA
#define TF_ASTC_HDR_12X10_RGBA BT_TF_ASTC_HDR_12X10_RGBA
#define TF_ASTC_HDR_12X12_RGBA BT_TF_ASTC_HDR_12X12_RGBA
#define TF_BC2_RGBA BT_TF_BC2_RGBA
#define TF_TOTAL_TEXTURE_FORMATS BT_TF_TOTAL_TEXTURE_FORMATS
#define DECODE_FLAGS_PVRTC_DECODE_TO_NEXT_POW2 BT_DECODE_FLAGS_PVRTC_DECODE_TO_NEXT_POW2
#define DECODE_FLAGS_TRANSCODE_ALPHA_DATA_TO_OPAQUE_FORMATS BT_DECODE_FLAGS_TRANSCODE_ALPHA_DATA_TO_OPAQUE_FORMATS
#define DECODE_FLAGS_BC1_FORBID_THREE_COLOR_BLOCKS BT_DECODE_FLAGS_BC1_FORBID_THREE_COLOR_BLOCKS
#define DECODE_FLAGS_OUTPUT_HAS_ALPHA_INDICES BT_DECODE_FLAGS_OUTPUT_HAS_ALPHA_INDICES
#define DECODE_FLAGS_HIGH_QUALITY BT_DECODE_FLAGS_HIGH_QUALITY
#define DECODE_FLAGS_DEPRECATED_NO_ETC1S_CHROMA_FILTERING BT_DECODE_FLAGS_DEPRECATED_NO_ETC1S_CHROMA_FILTERING // was DECODE_FLAGS_NO_ETC1S_CHROMA_FILTERING (renamed 2026-11-26 to break old callers; ignored)
#define DECODE_FLAGS_NO_DEBLOCK_FILTERING BT_DECODE_FLAGS_NO_DEBLOCK_FILTERING
#define DECODE_FLAGS_FORCE_DEBLOCK_FILTERING BT_DECODE_FLAGS_FORCE_DEBLOCK_FILTERING
#define DECODE_FLAGS_XUASTC_LDR_DISABLE_FAST_BC7_TRANSCODING BT_DECODE_FLAGS_XUASTC_LDR_DISABLE_FAST_BC7_TRANSCODING
#define DECODE_FLAGS_ALLOW_JOB_POOL BT_DECODE_FLAGS_ALLOW_JOB_POOL
#define DECODE_FLAGS_NO_FULL_ETC2_ENCODER BT_DECODE_FLAGS_NO_FULL_ETC2_ENCODER
#define DECODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA BT_DECODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA
#define DECODE_FLAGS_ETC1S_HIGH_QUALITY_CHROMA_FILTERING BT_DECODE_FLAGS_ETC1S_HIGH_QUALITY_CHROMA_FILTERING
#define RT_ENCODE_FLAGS_HIGH_QUALITY BT_RT_ENCODE_FLAGS_HIGH_QUALITY
#define RT_ENCODE_FLAGS_NO_FULL_ETC2_ENCODER BT_RT_ENCODE_FLAGS_NO_FULL_ETC2_ENCODER
#define RT_ENCODE_FLAGS_ALLOW_JOB_POOL BT_RT_ENCODE_FLAGS_ALLOW_JOB_POOL
#define RT_ENCODE_FLAGS_BC1_HIGHER_QUALITY BT_RT_ENCODE_FLAGS_BC1_HIGHER_QUALITY
#define RT_ENCODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA BT_RT_ENCODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA
#define RT_ENCODE_SWIZZLE_IDENTITY BT_RT_ENCODE_SWIZZLE_IDENTITY
#define RT_ENCODE_SWIZZLE_DEFAULT BT_RT_ENCODE_SWIZZLE_DEFAULT
#define RT_ENCODE_BC7F_DEFAULT_FASTEST BT_RT_ENCODE_BC7F_DEFAULT_FASTEST
#define RT_ENCODE_BC7F_DEFAULT_FASTER BT_RT_ENCODE_BC7F_DEFAULT_FASTER
#define RT_ENCODE_BC7F_DEFAULT_FAST BT_RT_ENCODE_BC7F_DEFAULT_FAST
#define RT_ENCODE_BC7F_DEFAULT BT_RT_ENCODE_BC7F_DEFAULT
#define RT_ENCODE_BC7F_DEFAULT_PARTIALLY_ANALYTICAL BT_RT_ENCODE_BC7F_DEFAULT_PARTIALLY_ANALYTICAL
#endif // BT_NO_UNPREFIXED_NAMES
