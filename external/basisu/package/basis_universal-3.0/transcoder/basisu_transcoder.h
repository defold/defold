// basisu_transcoder.h
// Copyright (C) 2019-2026 Binomial LLC. All Rights Reserved.
// Important: If compiling with gcc, be sure strict aliasing is disabled: -fno-strict-aliasing
// Requires C++17 (gcc/clang -std=c++17, MSVC /std:c++17). With the default BASISD_SUPPORT_KTX2_ZSTD=1, also compile zstd/zstddeclib.c (as C)
// and link it in; or define BASISD_SUPPORT_KTX2_ZSTD=0 to build without Zstd.
// Fast math (-ffast-math, -Ofast, -ffinite-math-only, /fp:fast) is unsupported (compile-time #error; define
// BASISU_ALLOW_UNSAFE_FP_MATH only to override for testing). Assumes default IEEE-754 round-to-nearest-even (FE_TONEAREST).
// Recommended for bit-exact scalar-vs-SIMD and cross-ISA output on FMA targets (ARM64/AArch64, RISC-V, or x86-64 with
// -mfma/-march=native): also pass -ffp-contract=off on GCC/Clang (omitting it preserves full quality, but output may not
// be bitwise exact vs. SIMD kernels and triggers a startup stderr warning unless -DBASISU_DETECT_FP_CONTRACTION=0 is defined;
// see Floating-point determinism below for MSVC /fp:precise, #pragma, and 32-bit x87 details).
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
// Also see basis_tex_format in basisu_file_headers.h (TODO: Perhaps move key definitions into here.)
#pragma once

// KTX2 support is always required: BASISD_SUPPORT_KTX2 must be 1 (BASISD_SUPPORT_KTX2=0 is no longer supported).
// Zstandard support remains optional via BASISD_SUPPORT_KTX2_ZSTD below (set BASISD_SUPPORT_KTX2_ZSTD to 0 to build without Zstd).
#ifndef BASISD_SUPPORT_KTX2
	#define BASISD_SUPPORT_KTX2 1
#endif
#if !BASISD_SUPPORT_KTX2
	#error "BASISD_SUPPORT_KTX2 must be 1 (BASISD_SUPPORT_KTX2=0 is no longer supported)"
#endif

// Set BASISD_SUPPORT_KTX2_ZSTD to 0 to disable Zstd usage and KTX2 UASTC Zstd supercompression support 
#ifndef BASISD_SUPPORT_KTX2_ZSTD
	#define BASISD_SUPPORT_KTX2_ZSTD 1
#endif

// Set BASISD_USE_EXTERNAL_ZSTD to 1 to include <zstd.h> from the system/external include path
// instead of the vendored zstd/zstd.h (or define BASISU_ZSTD_HEADER to a custom include token
// such as <zstd/zstd.h> or "my_zstd.h"). Requires Zstd >= 1.4.0.
#ifndef BASISD_USE_EXTERNAL_ZSTD
	#define BASISD_USE_EXTERNAL_ZSTD 0
#endif

// Optional JPEG/PNG/WebP/JPEG XL/QOI/TGA/BMP/GIF image input (image_transcoder, get_image_info(); see below). All default to 0 (off), and any combination may be enabled.
// BASISD_SUPPORT_IMAGE_DECODER_WUFFS: JPEG, PNG, WebP, QOI, TGA, BMP and GIF via Google's Wuffs (3rdparty/wuffs/). The app also compiles 3rdparty/wuffs/basisu_wuffs.cpp,
//   adds 3rdparty/wuffs to its include path, and uses the same BASISU_SUPPORT_WEBP value (default 1) in both translation units.
// BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG: JPEG via the system's libjpeg or libjpeg-turbo (same jpeglib.h API; not part of this repo, link one of them).
//   Needs a modern libjpeg (jpeg_mem_src()) and setjmp/longjmp, so it can't be enabled for WASI (Emscripten is fine).
// BASISD_SUPPORT_IMAGE_DECODER_LIBJXL: JPEG XL via libjxl >= 0.11.0 (its public jxl/decode.h API; not part of this repo: the app builds or obtains
//   libjxl itself and links jxl, jxl_cms and their dependencies; a static libjxl also needs JXL_STATIC_DEFINE). Not for WASI.
// All need BASISD_SUPPORT_XUASTC (the real-time encoders) and BASISD_SUPPORT_IMAGE_INPUT (below). None ever needs the encoder library.
#ifndef BASISD_SUPPORT_IMAGE_DECODER_WUFFS
	#define BASISD_SUPPORT_IMAGE_DECODER_WUFFS 0
#endif
#ifndef BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG
	#define BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG 0
#endif
#ifndef BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
	#define BASISD_SUPPORT_IMAGE_DECODER_LIBJXL 0
#endif
// ============================================================================================================
// Transcoder SIMD Control (Compile-Time Macros, Required Compiler Options, and Runtime Control)
// ============================================================================================================
// Currently SIMD-accelerated transcoder paths: XUASTC LDR weight-grid IDCT, XUBC7 4x4 fixed-point IDCT,
// ASTC LDR decoder & weight infill, XUASTC physical ASTC block packer, XUASTC/ASTC software deblocking,
// BC7-to-ASTC 4x4 transcoder, BC1 / BC4 / BC7F / ETC1F / ETC2F / EAC real-time encoders,
// image_transcoder (box/cr4) and hdr_image_transcoder (box) mipmap filters.
//
// Scalar/SIMD parity: All SIMD transcoder paths are 100% bit-exact with scalar across all backends
// (Scalar == SSE 4.1 == WASM SIMD == ARM64 NEON), including the XUASTC LDR weight-grid IDCT (see
// transcoder/basisu_idct_scalar.h and Floating-point determinism below).
//
// 1. Compile-time SIMD macros (auto-enabled in transcoder/basisu.h when undefined and predefined compiler macros
//    guarantee safe SIMD support; define to 0 to force scalar; every TU must use the same values — verified by
//    get_build_config_fingerprint()):
//    - x86 / x86-64 (SSE 4.1):
//        Auto-enabled when __SSE4_1__ is defined (GCC/Clang -msse4.1 / -march=native) or on MSVC cl.exe x86/x64
//        (which stays SSE2-baseline and falls back to scalar via runtime CPUID). Define BASISD_SUPPORT_SSE=0 to force
//        scalar (CMake: -DBASISU_SSE=OFF). Setting BASISD_SUPPORT_SSE=1 on GCC/Clang without -msse4.1 is a build error.
//    - WebAssembly (WASM SIMD 128-bit):
//        Auto-enabled with Emscripten -msimd128 -msse4.1 (uses SSE 4.1 intrinsic translation plus native
//        <wasm_simd128.h> kernels; no WASM_SIMD_COMPAT_SLOW needed). Define BASISD_SUPPORT_SSE=0 to force scalar.
//    - ARM64 / AArch64 (NEON — Apple Silicon, Linux AArch64, Windows native ARM64):
//        Auto-enabled on little-endian 64-bit ARM (__aarch64__ && __ARM_NEON, or MSVC _M_ARM64); 32-bit ARM,
//        big-endian AArch64, Windows ARM64EC (_M_ARM64EC), and WASM leave it off. Define BASISD_SUPPORT_NEON=0 to
//        force scalar (CMake: -DBASISU_NEON=OFF). (MSVC ARM64 uses <arm64_neon.h>.)
//    - Scalar-only (any platform):
//        Define BASISD_SUPPORT_SSE=0 and BASISD_SUPPORT_NEON=0 (or compile without -msse4.1 on GCC/Clang x86);
//        zero SIMD intrinsics are compiled.
//
//    Floating-point determinism (assumes default IEEE-754 FE_TONEAREST rounding; omitting -ffp-contract=off preserves
//    full quality, but output may not be bitwise exact vs. the SIMD kernels on rare float rounding boundaries such as
//    IDCT, bc7f, BC6H, and ASTC HDR 4x4, and emits a startup stderr warning unless -DBASISU_DETECT_FP_CONTRACTION=0):
//    - FMA targets (all ARM64/AArch64 and RISC-V builds, both scalar and NEON; x86-64 with -mfma / -march=native /
//      AVX2+FMA): pass -ffp-contract=off on GCC/Clang (or /clang:-ffp-contract=off on clang-cl). Do not rely on
//      #pragma STDC FP_CONTRACT OFF alone (GCC ignores it completely, and Clang's -ffp-contract=fast overrides it;
//      Clang's default -ffp-contract=on respects the pragma inside basisu_transcoder.cpp, but other TUs and
//      -ffp-contract=fast still need the CLI flag). Intel-hosted macOS Universal builds: -Xarch_arm64 -ffp-contract=off.
//      MSVC keeps /fp:precise by default, which already disables FMA contraction.
//    - 32-bit x86: 80-bit x87 scalar math (-mfpmath=387 or MSVC /arch:IA32) intentionally relaxes parity vs.
//      float32 SSE. Standalone 32-bit x86 GCC/Clang -msse4.1 builds should also pass -mfpmath=sse for strict
//      scalar/SSE parity (CMake adds it automatically with BASISU_SSE=ON).
//
//    Internal derived macros (defined in transcoder/basisu.h — do NOT define these directly):
//      BASISD_TRANSCODER_SSE41, BASISD_TRANSCODER_WASM_SIMD, BASISD_TRANSCODER_SSE, BASISD_TRANSCODER_NEON, BASISD_TRANSCODER_SIMD.
//
// 2. Runtime control (applies uniformly to SSE 4.1, WASM SIMD, and ARM64 NEON):
//    - basisu_transcoder_init(bool use_simd_if_available): there is NO 0-arg overload and NO default argument
//      (deliberately removed so every caller must explicitly choose). use_simd_if_available is only a hint/permission,
//      NOT a requirement: pass true (recommended) to allow SIMD whenever compiled in and supported by this CPU — if
//      unavailable, it initializes cleanly and silently uses plain C++ scalar code paths (not an error or warning;
//      BASISU_DEVEL_ERROR still logs when devel messages are enabled). Pass false to strictly force scalar C++ on ALL
//      platforms, including ARM64 NEON. (basisu_encoder_init() enables SIMD by default unless -no_simd/-no_sse.)
//    - basisu_transcoder_is_simd_available(): pure capability query (compiled-in + CPU supported); safe before init.
//    - basisu_transcoder_is_simd_enabled() / basisu_transcoder_get_simd_kind(): live state ("SSE 4.1",
//      "WASM SIMD", "NEON", or "none" when uninitialized or disabled).
// ============================================================================================================

#include "basisu_transcoder_internal.h"
#include "basisu_transcoder_uastc.h"
#include "basisu_file_headers.h"

// BASISD_SUPPORT_IMAGE_INPUT (default: BASISD_SUPPORT_XUASTC, so on by default): the image API below (image_transcoder etc.), independent of
// the decoders: with none, raw RGBA input (image_transcoder::init_rgba32()) still works and file input fails cleanly. It needs the real-time
// encoders (BASISD_SUPPORT_XUASTC), so it's off by default without them. Set it to 0 to compile the API out (CMake: -DBASISU_IMAGE_INPUT=OFF);
// the decoder macros above then must stay 0. Explicitly enabling it, or any decoder, with BASISD_SUPPORT_XUASTC=0 is an error.
#ifndef BASISD_SUPPORT_IMAGE_INPUT
	#if BASISD_SUPPORT_XUASTC
		#define BASISD_SUPPORT_IMAGE_INPUT 1
	#else
		#define BASISD_SUPPORT_IMAGE_INPUT 0
	#endif
#endif
#if !BASISD_SUPPORT_XUASTC && (BASISD_SUPPORT_IMAGE_DECODER_WUFFS || BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG || BASISD_SUPPORT_IMAGE_DECODER_LIBJXL)
	#error "BASISD_SUPPORT_IMAGE_DECODER_WUFFS/_LIBJPEG/_LIBJXL need BASISD_SUPPORT_XUASTC=1 (the image API uses the real-time encoders)"
#elif BASISD_SUPPORT_IMAGE_INPUT && !BASISD_SUPPORT_XUASTC
	#error "BASISD_SUPPORT_IMAGE_INPUT=1 needs BASISD_SUPPORT_XUASTC=1 (the real-time encoders): leave BASISD_SUPPORT_IMAGE_INPUT undefined (or 0) with BASISD_SUPPORT_XUASTC=0"
#elif !BASISD_SUPPORT_IMAGE_INPUT && (BASISD_SUPPORT_IMAGE_DECODER_WUFFS || BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG || BASISD_SUPPORT_IMAGE_DECODER_LIBJXL)
	#error "BASISD_SUPPORT_IMAGE_DECODER_WUFFS/_LIBJPEG/_LIBJXL need BASISD_SUPPORT_IMAGE_INPUT=1"
#endif
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG && defined(__wasi__)
	#error "BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG needs setjmp/longjmp, which WASI doesn't support: use BASISD_SUPPORT_IMAGE_DECODER_WUFFS for JPEG instead"
#endif
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJXL && defined(__wasi__)
	#error "BASISD_SUPPORT_IMAGE_DECODER_LIBJXL isn't supported for WASI"
#endif

// BASISD_SUPPORT_HDR_IMAGE_INPUT (on by default): the HDR image API below (hdr_image_transcoder: raw float/half pixels in, no decoders), independent of
// BASISD_SUPPORT_IMAGE_INPUT and BASISD_SUPPORT_XUASTC. It uses the transcoder's BC6H and ASTC HDR 4x4 encoders, so it's off by default if
// BASISD_SUPPORT_UASTC_HDR or BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC is defined to 0, and explicitly enabling it then is an error. Set it to 0 to compile
// the API out (CMake: -DBASISU_HDR_IMAGE_INPUT=OFF).
#if (defined(BASISD_SUPPORT_UASTC_HDR) && !BASISD_SUPPORT_UASTC_HDR) || (defined(BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC) && !BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC)
	#ifndef BASISD_SUPPORT_HDR_IMAGE_INPUT
		#define BASISD_SUPPORT_HDR_IMAGE_INPUT 0
	#elif BASISD_SUPPORT_HDR_IMAGE_INPUT
		#error "BASISD_SUPPORT_HDR_IMAGE_INPUT=1 needs BASISD_SUPPORT_UASTC_HDR=1 and BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC=1"
	#endif
#elif !defined(BASISD_SUPPORT_HDR_IMAGE_INPUT)
	#define BASISD_SUPPORT_HDR_IMAGE_INPUT 1
#endif

namespace basist
{
	const uint32_t BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION = 16384;
	const uint32_t BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD = 80; // in pixels/texels, 10x8 or larger

	// High-level composite texture formats supported by the transcoder.
	// Each of these texture formats directly correspond to OpenGL/D3D/Vulkan etc. texture formats.
	// Notes:
	// - If you specify a texture format that supports alpha, but the .basis file doesn't have alpha, the transcoder will automatically output a 
	// fully opaque (255) alpha channel.
	// - The PVRTC1 texture formats only support power of 2 dimension .basis files, but this may be relaxed in a future version.
	// - The PVRTC1 transcoders are real-time encoders, so don't expect the highest quality. We may add a slower encoder with improved quality.
	// - These enums must be kept in sync with Javascript code that calls the transcoder, and with the hand-copied numeric mirrors: the C API's BT_TF_* defines
	//   (encoder/basisu_wasm_api_common.h), Python's TranscoderTextureFormat (python/basisu_py/constants.py) and the JS BASIS_FORMAT tables (webgl/).
	enum class transcoder_texture_format
	{
		// Compressed formats

		// ETC1-2
		cTFETC1_RGB = 0,							// Opaque only, returns RGB or alpha data if cDecodeFlagsTranscodeAlphaDataToOpaqueFormats flag is specified
		cTFETC2_RGBA = 1,							// Opaque+alpha, ETC2_EAC_A8 block followed by an ETC2 RGB color block (planar/T/H/ETC1 modes from the full ETC2 encoder; plain ETC1 with cDecodeFlagsNoFullETC2Encoder,
													// and from ETC1S sources except blocks re-encoded by the cDecodeFlagsETC1SHighQualityChromaFiltering chroma filter), alpha channel will be opaque for opaque .basis files.
													// The color block is exactly cTFETC2_RGB's (same source, level and flags), unless cTFETC2_RGB transcodes alpha data.

		// BC1-5, BC7 (desktop, some mobile devices)
		cTFBC1_RGB = 2,								// Opaque only, no punchthrough alpha support yet, transcodes alpha slice if cDecodeFlagsTranscodeAlphaDataToOpaqueFormats flag is specified
		cTFBC3_RGBA = 3, 							// Opaque+alpha, BC4 followed by a BC1 block, alpha channel will be opaque for opaque .basis files
		cTFBC4_R = 4,								// One channel: R by default (.ktx2/.basis written by basisu: A if the file has alpha and cDecodeFlagsTranscodeAlphaDataToOpaqueFormats is set), or channel0
		cTFBC5_RG = 5,								// XY: Two BC4 blocks. Default R,A if a .ktx2/.basis file written by basisu has alpha, else R,G (before v3.0, opaque files gave G = 255). channel0/channel1 override
		cTFBC7_RGBA = 6,							// RGB or RGBA, mode 5 for ETC1S, modes (1,2,3,5,6,7) for UASTC

		// PVRTC1 4bpp (mobile, PowerVR devices)
		cTFPVRTC1_4_RGB = 8,						// Opaque only, RGB or alpha if cDecodeFlagsTranscodeAlphaDataToOpaqueFormats flag is specified, nearly lowest quality of any texture format.
		cTFPVRTC1_4_RGBA = 9,						// Opaque+alpha, most useful for simple opacity maps. If .basis file doesn't have alpha cTFPVRTC1_4_RGB will be used instead. Lowest quality of any supported texture format.

		// ASTC (mobile, some Intel CPU's, hopefully all desktop GPU's one day)
		cTFASTC_LDR_4x4_RGBA = 10,					// LDR. Opaque+alpha, ASTC 4x4, alpha channel will be opaque for opaque .basis files.
													// LDR: Transcoder uses RGB/RGBA/L/LA modes, void extent, and up to two ([0,47] and [0,255]) endpoint precisions.
													// The universal ASTC target, like BC7 on desktop: every XUASTC LDR and plain ASTC LDR file (any block size 4x4-12x12,
													// any decode flags, .basis or KTX2, every level/layer/face) can ALWAYS be transcoded to it (basis_is_format_supported()
													// is true), for engines that support nothing beyond ASTC 4x4 or can't use custom pixel shaders. It may not be the best choice:
													// - 4x4 sources: a passthrough (the native format), unless the caller passes cDecodeFlagsForceDeblockFiltering (decode, CPU
													//   deblock, real-time 4x4 re-encode). The file's DeblockFilterID key (.basis or KTX2) alone never turns this passthrough into a re-encode.
													// - NxN sources (N > 4): ALWAYS a decode and real-time 4x4 re-encode (bc7f::fast_pack_astc(), ~45 dB re-encode error), with
													//   (Its quality: on natural images typically 0.5-1.6 dB below the BC7 re-encode of the same pixels, up to ~2.5 dB
													//   on small mips and ~3 dB on hard synthetic content - the real-time ASTC 4x4 encoder itself, the same gap as
													//   ETC1S -> ASTC 4x4. It doesn't match BC7's quality: the real-time ASTC 4x4 encoder is bc7f in its ASTC
													//   mode, transcoded to ASTC 4x4, so it's always below or nearly equal to the BC7 encode of the same pixels.)
													//   the CPU deblocking filter in between when the normal deblocking policy says so (the file's DeblockFilterID key, .basis or KTX2,
													//   unless cDecodeFlagsForceDeblockFiltering / cDecodeFlagsNoDeblockFiltering override it; see basisu_transcoder::will_deblock()
													//   and ktx2_transcoder::will_deblock()), exactly like the deblocked BC7 path. ASTC 4x4 is 8 bpp: VRAM and bandwidth grow 1.25x
													//   (5x4) up to 9x (12x12) vs. the native ASTC NxN format, and the re-encode costs time (~1.1-1.5x the deblocked BC7 transcode, 5-20x the native passthrough) and some quality.
													//   The native ASTC NxN target (e.g. cTFASTC_LDR_12x12_RGBA, with shader deblocking) is the normal choice when the GPU and engine
													//   support it. A client that picks "the first supported format" in enum order would otherwise pick ASTC 4x4 for a 12x12 file.
													// - The deblocked 4x4 output matches the ktx2_studio 2D deblocking view exactly, apart from the ASTC 4x4 re-encode error
													//   (~45 dB); it roughly matches (~40-44 dB) the 3D sample shaders, which filter at 2/3 strength (falloff 1.5), RGB only, and in
													//   linear light on sRGB textures. cDecodeFlagsHighQuality has no effect on this re-encode (it always uses bc7f::cPackBC7FlagDefault),
													//   nor does cDecodeFlagsBC7ExactOpaqueAlpha. The output grid is ceil(w/4) x ceil(h/4) 16-byte blocks (size the buffer from the
													//   target format, e.g. basis_compute_transcoded_image_size_in_bytes(), not from the source's NxN block counts).

		// ATC (mobile, Adreno devices, this is a niche format)
		cTFATC_RGB = 11,							// Opaque, RGB or alpha if cDecodeFlagsTranscodeAlphaDataToOpaqueFormats flag is specified. ATI ATC (GL_ATC_RGB_AMD)
		cTFATC_RGBA = 12,							// Opaque+alpha, alpha channel will be opaque for opaque .basis files. ATI ATC (GL_ATC_RGBA_INTERPOLATED_ALPHA_AMD) 

		// FXT1 (desktop, Intel devices, this is a super obscure format)
		cTFFXT1_RGB = 17,							// Opaque only, uses exclusively CC_MIXED blocks. Notable for having a 8x4 block size. GL_3DFX_texture_compression_FXT1 is supported on Intel integrated GPU's (such as HD 630).
													// Punch-through alpha is relatively easy to support, but full alpha is harder. This format is only here for completeness so opaque-only is fine for now.
													// See the BASISU_USE_ORIGINAL_3DFX_FXT1_ENCODING macro in basisu_transcoder.cpp.

		cTFPVRTC2_4_RGB = 18,						// Opaque-only, almost BC1 quality, much faster to transcode and supports arbitrary texture dimensions (unlike PVRTC1 RGB).
		cTFPVRTC2_4_RGBA = 19,						// Opaque+alpha, slower to encode than cTFPVRTC2_4_RGB. Premultiplied alpha is highly recommended, otherwise the color channel can leak into the alpha channel on transparent blocks.

		cTFETC2_EAC_R11 = 20,						// R only (ETC2 EAC R11 unsigned)
		cTFETC2_EAC_RG11 = 21,						// RG only (ETC2 EAC RG11 unsigned). Channels as for cTFBC5_RG

		cTFBC6H = 22,								// HDR, RGB only, unsigned
		cTFASTC_HDR_4x4_RGBA = 23,					// HDR, RGBA (currently UASTC HDR 4x4 encoders are only RGB), unsigned

		// Uncompressed (raw pixel) formats
		// Note these uncompressed formats (RGBA32, 565, and 4444) can only be transcoded to from LDR input files (ETC1S or UASTC LDR).
		// ETC1S with cDecodeFlagsETC1SHighQualityChromaFiltering: RGBA32 is chroma filtered (its RGB; alpha is unchanged). RGB565, BGR565 and RGBA4444 never are.
		cTFRGBA32 = 13,								// 32bpp RGBA image stored in raster (not block) order in memory, R is first byte, A is last byte.
		cTFRGB565 = 14,								// 16bpp RGB image stored in raster (not block) order in memory, R at bit position 11
		cTFBGR565 = 15,								// 16bpp RGB image stored in raster (not block) order in memory, R at bit position 0
		cTFRGBA4444 = 16,							// 16bpp RGBA image stored in raster (not block) order in memory, R at bit position 12, A at bit position 0
		
		// Note these uncompressed formats (HALF and 9E5) can only be transcoded to from HDR input files (UASTC HDR 4x4, standard ASTC HDR 4x4 (KTX2), ASTC HDR 6x6, UASTC HDR 6x6i, or BC6H (KTX2 and DDS)).
		cTFRGB_HALF = 24,							// 48bpp RGB half (16-bits/component, 3 components)
		cTFRGBA_HALF = 25,							// 64bpp RGBA half (16-bits/component, 4 components) (A: the decoded ASTC alpha for the ASTC/UASTC HDR sources, 1.0 in every file basisu's encoders write (our HDR formats don't support alpha); 1.0 for BC6H sources)
		cTFRGB_9E5 = 26,							// 32bpp RGB 9E5 (shared exponent, positive only, see GL_EXT_texture_shared_exponent)

		cTFASTC_HDR_6x6_RGBA = 27,					// HDR, RGBA (currently our ASTC HDR 6x6 encodes are only RGB), unsigned

		
		// The remaining LDR ASTC block sizes, excluding 4x4 (which is above). There are 14 total valid ASTC LDR/HDR block sizes.
		cTFASTC_LDR_5x4_RGBA = 28,
		cTFASTC_LDR_5x5_RGBA = 29,
		cTFASTC_LDR_6x5_RGBA = 30,
		cTFASTC_LDR_6x6_RGBA = 31,
		cTFASTC_LDR_8x5_RGBA = 32,
		cTFASTC_LDR_8x6_RGBA = 33,
		cTFASTC_LDR_10x5_RGBA = 34,
		cTFASTC_LDR_10x6_RGBA = 35,
		cTFASTC_LDR_8x8_RGBA = 36,
		cTFASTC_LDR_10x8_RGBA = 37,
		cTFASTC_LDR_10x10_RGBA = 38,
		cTFASTC_LDR_12x10_RGBA = 39,
		cTFASTC_LDR_12x12_RGBA = 40,

		// ETC2 RGB, appended after the ASTC LDR block sizes (existing values never change).
		cTFETC2_RGB = 41,							// Opaque only, 8-byte ETC2 RGB block (GL_COMPRESSED_RGB8_ETC2): any ETC2 RGB mode (planar/T/H/ETC1) from the full ETC2 encoder; plain ETC1 with cDecodeFlagsNoFullETC2Encoder,
													// and from ETC1S sources except blocks re-encoded by the cDecodeFlagsETC1SHighQualityChromaFiltering chroma filter. RGB, or alpha data if cDecodeFlagsTranscodeAlphaDataToOpaqueFormats is specified.

		// ASTC HDR at the remaining 2D block sizes (HDR 4x4 is cTFASTC_HDR_4x4_RGBA, HDR 6x6 is cTFASTC_HDR_6x6_RGBA), appended (existing values never change).
		// HDR, RGBA, 16-byte ASTC blocks (GL_COMPRESSED_RGBA_ASTC_WxH_KHR with the HDR profile). Each is only the native (copy) target of the matching
		// standard ASTC HDR KTX2 file (basis_tex_format::cASTC_HDR_5x4-cASTC_HDR_12x12, KTX2-read-only); no other source format transcodes to them.
		// The order is the ASTC LDR order (by total # of samples).
		cTFASTC_HDR_5x4_RGBA = 42,
		cTFASTC_HDR_5x5_RGBA = 43,
		cTFASTC_HDR_6x5_RGBA = 44,
		cTFASTC_HDR_8x5_RGBA = 45,
		cTFASTC_HDR_8x6_RGBA = 46,
		cTFASTC_HDR_10x5_RGBA = 47,
		cTFASTC_HDR_10x6_RGBA = 48,
		cTFASTC_HDR_8x8_RGBA = 49,
		cTFASTC_HDR_10x8_RGBA = 50,
		cTFASTC_HDR_10x10_RGBA = 51,
		cTFASTC_HDR_12x10_RGBA = 52,
		cTFASTC_HDR_12x12_RGBA = 53,

		// BC2 (DXT2/DXT3), appended (existing values never change): explicit 4-bit-per-texel alpha (8 bytes) followed by a 4-color BC1 color block (8 bytes).
		// Real-time raster encode (basisu_rt_encode_image()) and image_transcoder target only (not a .basis/KTX2/DDS transcode target yet).
		cTFBC2_RGBA = 54,

		cTFTotalTextureFormats = 55,

		// ----- The following are old/legacy enums for compatibility with code compiled against previous versions
		cTFETC1 = cTFETC1_RGB,
		cTFETC2 = cTFETC2_RGBA,						// cTFETC2 is ETC2 RGBA (EAC alpha + color, 16 bytes); the opaque 8-byte format is cTFETC2_RGB
		cTFBC1 = cTFBC1_RGB,
		cTFBC2 = cTFBC2_RGBA,
		cTFBC3 = cTFBC3_RGBA,
		cTFBC4 = cTFBC4_R,
		cTFBC5 = cTFBC5_RG,

		// Previously, the caller had some control over which BC7 mode the transcoder output. We've simplified this due to UASTC LDR 4x4, which supports numerous modes.
		cTFBC7_M6_RGB = cTFBC7_RGBA,				// Legacy alias of cTFBC7_RGBA (RGB or RGBA; cDecodeFlagsTranscodeAlphaDataToOpaqueFormats doesn't apply to BC7)
		cTFBC7_M5_RGBA = cTFBC7_RGBA,				// Opaque+alpha, alpha channel will be opaque for opaque .basis files
		cTFBC7_M6_OPAQUE_ONLY = cTFBC7_RGBA,
		cTFBC7_M5 = cTFBC7_RGBA,
		cTFBC7_ALT = 7,

		cTFASTC_4x4 = cTFASTC_LDR_4x4_RGBA,

		cTFATC_RGBA_INTERPOLATED_ALPHA = cTFATC_RGBA,

		cTFASTC_4x4_RGBA = cTFASTC_LDR_4x4_RGBA
	};

	// For compressed texture formats, this returns the # of bytes per block. For uncompressed, it returns the # of bytes per pixel.
	// NOTE: Previously, this function was called basis_get_bytes_per_block(), and it always returned 16*bytes_per_pixel for uncompressed formats which was confusing.
	uint32_t basis_get_bytes_per_block_or_pixel(transcoder_texture_format fmt);

	// Returns the transcoder texture format's name in ASCII
	const char* basis_get_format_name(transcoder_texture_format fmt);

	// Returns basis texture format name in ASCII
	const char* basis_get_tex_format_name(basis_tex_format fmt);

	// Returns block format name in ASCII
	const char* basis_get_block_format_name(block_format fmt);

	// Returns true if the format supports an alpha channel.
	bool basis_transcoder_format_has_alpha(transcoder_texture_format fmt);

	// Returns true if the format is HDR.
	bool basis_transcoder_format_is_hdr(transcoder_texture_format fmt);

	// Returns true if the format is LDR.
	inline bool basis_transcoder_format_is_ldr(transcoder_texture_format fmt)
	{
		if ((uint32_t)fmt >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
			return false;
		return !basis_transcoder_format_is_hdr(fmt);
	}

	// Returns true if the format is an LDR or HDR ASTC format.
	bool basis_is_transcoder_texture_format_astc(transcoder_texture_format fmt);

	// Returns true if the format is an ASTC HDR format (any block size): cTFASTC_HDR_4x4_RGBA, cTFASTC_HDR_6x6_RGBA, or cTFASTC_HDR_5x4_RGBA-cTFASTC_HDR_12x12_RGBA.
	inline bool basis_transcoder_format_is_astc_hdr(transcoder_texture_format fmt)
	{
		return (fmt == transcoder_texture_format::cTFASTC_HDR_4x4_RGBA) || (fmt == transcoder_texture_format::cTFASTC_HDR_6x6_RGBA) ||
			(((uint32_t)fmt >= (uint32_t)transcoder_texture_format::cTFASTC_HDR_5x4_RGBA) && ((uint32_t)fmt <= (uint32_t)transcoder_texture_format::cTFASTC_HDR_12x12_RGBA));
	}

	// Returns the basisu::texture_format corresponding to the specified transcoder_texture_format.
	basisu::texture_format basis_get_basisu_texture_format(transcoder_texture_format fmt);

	// Returns the texture type's name in ASCII.
	const char* basis_get_texture_type_name(basis_texture_type tex_type);

	// Returns true if the transcoder texture type is an uncompressed (raw pixel) format.
	bool basis_transcoder_format_is_uncompressed(transcoder_texture_format tex_type);

	// Returns the # of bytes per pixel for uncompressed formats, or 0 for block texture formats.
	uint32_t basis_get_uncompressed_bytes_per_pixel(transcoder_texture_format fmt);

	// Returns the block width in texels for the specified texture format: 4 for most formats, 8 for FXT1, 4-12 for the ASTC LDR and HDR targets (their block size).
	uint32_t basis_get_block_width(transcoder_texture_format fmt);

	// Returns the block height in texels for the specified texture format: 4 for most formats (FXT1 included), 4-12 for the ASTC LDR and HDR targets (their block size).
	uint32_t basis_get_block_height(transcoder_texture_format fmt);
		
	// ASTC/XUASTC LDR formats only: Given a basis_tex_format (mode or codec), return the corresponding ASTC basisu::texture_format with the proper block size from 4x4-12x12.
	basisu::texture_format basis_get_texture_format_from_xuastc_or_astc_ldr_basis_tex_format(basis_tex_format fmt);
		
	// For any given basis_tex_format (mode or codec), return the LDR/HDR ASTC transcoder texture format with the proper block size.
	transcoder_texture_format basis_get_transcoder_texture_format_from_basis_tex_format(basis_tex_format fmt);
	// basis_get_transcoder_texture_format_from_xuastc_or_astc_ldr_basis_tex_format: same as basis_get_transcoder_texture_format_from_basis_tex_format (TODO: remove)
	transcoder_texture_format basis_get_transcoder_texture_format_from_xuastc_or_astc_ldr_basis_tex_format(basis_tex_format fmt);

	// Returns true if the specified format was enabled at compile time, and is supported for the specific basis/ktx2 texture format (ETC1S, UASTC, or UASTC HDR, or XUASTC LDR 4x4-12x12).
	// XUASTC LDR and plain ASTC LDR (every block size, 4x4-12x12): of the ASTC LDR targets, the source's own block size (the native format, a passthrough),
	// and ASTC LDR 4x4 (cTFASTC_LDR_4x4_RGBA), which is ALWAYS supported: like BC7, every ASTC LDR / XUASTC LDR file can be transcoded to it, whatever its
	// block size and decode flags, though for N > 4 it's a real-time re-encode and usually not the best choice (see cTFASTC_LDR_4x4_RGBA). Other ASTC
	// block sizes aren't supported (the block size can't change, except to 4x4).
	// Standard ASTC HDR (KTX2-read-only, basisu_lowlevel_astc_hdr_4x4_transcoder / basisu_lowlevel_astc_hdr_transcoder): cASTC_HDR_4x4 supports
	// cTFASTC_HDR_4x4_RGBA, BC6H, RGBA_HALF, RGB_HALF and RGB_9E5; cASTC_HDR_5x4-cASTC_HDR_12x12 support their own block size's cTFASTC_HDR_WxH_RGBA (the
	// native copy; no other ASTC block size), BC6H, RGBA_HALF, RGB_HALF and RGB_9E5. No other source format supports cTFASTC_HDR_5x4_RGBA-cTFASTC_HDR_12x12_RGBA.
	// For cASTC_HDR_5x4-cASTC_HDR_12x12 that's all: no LDR targets (as for every HDR source), and no ASTC HDR 4x4 or 6x6 target (there's no W x H to 4x4
	// or 6x6 re-encode). Every one of these answers is false when the ASTC HDR code is compiled out (BASISD_SUPPORT_UASTC_HDR=0). The answer doesn't depend
	// on decode flags: cDecodeFlagsHighQuality only changes the BC6H output, and HDR sources ignore the deblocking flags and the DeblockFilterID key.
	// For a KTX2 file, ktx2_transcoder::is_transcode_format_supported() adds the per-file checks: PVRTC1 requires power-of-2 dimensions
	// across all LDR KTX2 formats (4x4 block grid for ETC1S/UASTC LDR 4x4, level-0 pixel dimensions for XUASTC LDR/ASTC LDR/XUBC7/BC), and
	// when BASISD_SUPPORT_KTX2_ZSTD is 0, Zstd-supercompressed files and full-Zstd XUASTC LDR slices return false for every target.
	bool basis_is_format_supported(transcoder_texture_format tex_type, basis_tex_format fmt = basis_tex_format::cETC1S);

	// XUASTC LDR and ASTC LDR sources: returns true if transcoding src_fmt to tex_type with decode_flags applies the CPU deblocking filter, by the
	// low-level (container-less) policy of basisu_lowlevel_xuastc_ldr_transcoder, which has no file and so no DeblockFilterID key. For FILES use
	// basisu_transcoder::will_deblock() (.basis) or ktx2_transcoder::will_deblock() (KTX2): both follow the file's key, and only reach this policy with one
	// of the two flags set. The policy: cDecodeFlagsNoDeblockFiltering never deblocks; otherwise cDecodeFlagsForceDeblockFiltering, or (with neither
	// flag: container-less callers only) block sizes >= BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD texels (10x8 and larger), deblock. The native
	// ASTC NxN target (N > 4: a passthrough) is never deblocked (that's the shader's job); ASTC LDR 4x4 from a 4x4 source is deblocked (a decode,
	// deblock and 4x4 re-encode instead of the passthrough) only with cDecodeFlagsForceDeblockFiltering. False for every other source format, and for
	// pairs basis_is_format_supported() rejects. It's the transcoder's own predicate, so the two can't disagree.
	bool basis_will_deblock(transcoder_texture_format tex_type, basis_tex_format src_fmt, uint32_t decode_flags);

	// Returns the block width/height for the specified basis texture file format.
	uint32_t basis_tex_format_get_block_width(basis_tex_format fmt);
	uint32_t basis_tex_format_get_block_height(basis_tex_format fmt);
		
	bool basis_tex_format_is_hdr(basis_tex_format fmt);
	inline bool basis_tex_format_is_ldr(basis_tex_format fmt)
	{
		if ((uint32_t)fmt >= (uint32_t)basis_tex_format::cTotalFormats)
			return false;
		return !basis_tex_format_is_hdr(fmt);
	}
		
	// Validates that the output buffer is large enough to hold the entire transcoded texture.
	// For uncompressed texture formats, most input parameters are in pixels, not blocks. Returns false if orig_width or orig_height is 0 (a caller error).
	// Block formats: output_blocks_buf_size_in_blocks_or_pixels must be at least the image's total destination blocks, and with a non-zero
	// output_row_pitch_in_blocks_or_pixels at least (num_dst_blocks_y - 1) * pitch + num_dst_blocks_x (a buffer that covers the total blocks but
	// not that padded layout is a caller error: asserts in Debug builds). PVRTC1 is swizzled: its pitch must be 0 or num_dst_blocks_x (otherwise false, a caller error), and only its total blocks are checked.
	bool basis_validate_output_buffer_size(transcoder_texture_format target_format,
		uint32_t output_blocks_buf_size_in_blocks_or_pixels,
		uint32_t orig_width, uint32_t orig_height,
		uint32_t output_row_pitch_in_blocks_or_pixels,
		uint32_t output_rows_in_pixels);

	// Computes the size in bytes of a transcoded image or texture, taking into account the format's block width/height and any minimum size PVRTC1 requirements required by OpenGL.
	// (These PVRTC1 requirements are not ours, but OpenGL's.) For PVRTC1 levels smaller than 8x8 texels, the transcode functions that take an output buffer
	// size (the .basis, KTX2 and DDS transcode_image_level(), basisu_transcoder::transcode_slice() and the low-level transcode_image() functions) fill this
	// whole size when the buffer is at least this large (see pvrtc1_4_tile_small_level()). A buffer of only ceil(width/4)*ceil(height/4) blocks is also
	// accepted, but then only those blocks are written, as with the low-level transcoders' transcode_slice() functions (which take no buffer size).
	// Returns 0 if the size doesn't fit in 32 bits, or if orig_width or orig_height is 0 (a caller error).
	uint32_t basis_compute_transcoded_image_size_in_bytes(transcoder_texture_format target_format, uint32_t orig_width, uint32_t orig_height);

	class basisu_transcoder;

	// This struct holds all state used during transcoding. For video, it needs to persist between image transcodes (it holds the previous frame).
	// For threading you can use one state per thread. Call clear() before using a state with another video. (basisu_transcoder::transcode_image_level()
	// detects a state last used with another video - the file is identified by its buffer address and size, so detection is best effort - as a
	// caller error: Debug builds assert, then the state is cleared. For other files the state is only scratch and may be reused freely.)
	struct basisu_transcoder_state
	{
		struct block_preds
		{
			uint16_t m_endpoint_index;
			uint8_t m_pred_bits;
		};

		basisu::vector<block_preds> m_block_endpoint_preds[2];

		enum { cMaxPrevFrameLevels = 16 };
		basisu::vector<uint32_t> m_prev_frame_indices[2][cMaxPrevFrameLevels]; // [alpha_flag][level_index]

		// The .basis file data this state was last used with (see basisu_transcoder::transcode_image_level()).
		const void* m_pFile_data = nullptr;
		uint32_t m_file_data_size = 0;

		void clear()
		{
			for (uint32_t i = 0; i < 2; i++)
			{
				m_block_endpoint_preds[i].clear();

				for (uint32_t j = 0; j < cMaxPrevFrameLevels; j++)
					m_prev_frame_indices[i][j].clear();
			}

			m_pFile_data = nullptr;
			m_file_data_size = 0;
		}
	};

	// Low-level helper classes that do the actual transcoding.
	enum basisu_decode_flags
	{
		// PVRTC1: decode non-pow2 ETC1S texture level to the next larger power of 2 (not implemented yet, but we're going to support it). Ignored if the slice's dimensions are already a power of 2.
		cDecodeFlagsPVRTCDecodeToNextPow2 = 2,

		// When decoding to an opaque texture format, if the basis file has alpha, decode the alpha slice instead of the color slice to the output texture format.
		// This is primarily to allow decoding of textures with alpha to multiple ETC1 (or ETC2 RGB) textures (one for color, another for alpha).
		cDecodeFlagsTranscodeAlphaDataToOpaqueFormats = 4,

		// Forbid BC1 3 color blocks (color0 <= color1): BC1 output is then 4 color mode only, for every source format, losslessly (ETC1S's only
		// 3 color blocks are solid color ones, which are rewritten in 4 color mode). BC3's color half always uses it internally. Exception: a DDS
		// BC1 -> BC1 passthrough copies the stored blocks verbatim and ignores it.
		cDecodeFlagsBC1ForbidThreeColorBlocks = 8,

		// The output buffer contains alpha endpoint/selector indices. 
		// Used internally when decoding formats like ASTC that require both color and alpha data to be available when transcoding to the output format.
		cDecodeFlagsOutputHasAlphaIndices = 16,

		// Enable slower, but higher quality transcoding for some formats.
		// For ASTC/XUASTC->BC7, this enables partially analytical encoding vs. fully analytical (not for the ASTC/XUASTC -> ASTC LDR 4x4 re-encode: no effect there). For ETC2 RGBA and EAC R11/RG11 from XUASTC LDR,
		// ASTC LDR, XUBC7 and DDS sources it selects the higher quality EAC encoder (UASTC LDR 4x4: for EAC R11/RG11), and for ETC2 RGBA and ETC2 RGB
		// from those sources and UASTC LDR 4x4, etc2f's higher quality level.
		// No effect on ETC1S: ETC1S chroma filtering has its own flag, cDecodeFlagsETC1SHighQualityChromaFiltering (before 2026-11-26 this flag enabled it).
		// BC6H from ASTC HDR 6x6, UASTC HDR 6x6i, standard ASTC HDR 4x4-12x12 (KTX2) and hdr_image_transcoder: the real-time BC6H encoder tries 2-subset patterns too (this changes the
		// BC6H output; there's no guarantee it's better on every image). No effect on BC6H from UASTC HDR 4x4 (a direct transcode).
		// ASTC HDR 4x4 from hdr_image_transcoder and BC6H sources (DDS and KTX2): the real-time ASTC HDR 4x4 encoder uses 2 least-squares passes and weight refinement
		// instead of 1 pass with no weight refinement. No effect on ASTC HDR 4x4 from UASTC HDR 4x4 (a direct transcode).
		// HDR sources are never deblocked: they ignore cDecodeFlagsNoDeblockFiltering / cDecodeFlagsForceDeblockFiltering and the KTX2 DeblockFilterID key.
		cDecodeFlagsHighQuality = 32,

		// DEPRECATED and ignored: the transcoder never reads this bit, and it's never reused. It used to disable ETC1S->BC7 chroma filtering, which was
		// on by default. Renamed on purpose, so code still passing the old name gets a compile error.
		cDecodeFlagsDeprecatedNoETC1SChromaFiltering = 64, // was cDecodeFlagsNoETC1SChromaFiltering (renamed 2026-11-26 to break old callers; ignored; ETC1S chroma filtering is now opt-in: cDecodeFlagsETC1SHighQualityChromaFiltering)

		// Disable deblock filtering for XUASTC LDR/ASTC LDR transcoding to non-ASTC formats, and to ASTC LDR 4x4 from NxN (N > 4) sources (a re-encode,
		// see cTFASTC_LDR_4x4_RGBA). The native ASTC NxN target (a passthrough) is never deblocked.
		// Note: When the encoder assumes the deblocking post-filter, it writes a "DeblockFilterID" key value field into the file (.basis and KTX2 alike): by default
		// for block sizes of 10x8 and larger (block area >= BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD texels), and for 8x5, 8x6, 10x5, 10x6 and 8x8 when the LRDO
		// level is > 20 (XUASTC LDR), or the XUASTC LDR quality level is 1-59; compressor parameters (e.g. m_xuastc_ldr_deblocking_mode) change this. By default
		// (i.e. when neither this flag nor cDecodeFlagsForceDeblockFiltering is specified), the .basis and KTX2 transcoders use that field to decide if CPU
		// deblocking should occur during transcoding: the key deblocks, no key never deblocks. Specifying this flag, or cDecodeFlagsForceDeblockFiltering, causes
		// the transcoder to IGNORE the file's DeblockFilterID field and use the requested behavior instead.
		// (Exception: the key never deblocks a 4x4 source's native ASTC LDR 4x4 output, a passthrough; only cDecodeFlagsForceDeblockFiltering does.)
		// The low-level transcoders (no file, no key: basisu_lowlevel_xuastc_ldr_transcoder, basis_will_deblock()) instead deblock block sizes >= 10x8 by default.
		// To ask whether a transcode will deblock: basisu_transcoder::will_deblock() (.basis), ktx2_transcoder::will_deblock() (KTX2) or basis_will_deblock()
		// (the low-level transcoders).
		cDecodeFlagsNoDeblockFiltering = 128,

		// Always apply deblocking, even on files without a DeblockFilterID key, at any block size. Overrides the file's DeblockFilterID field (.basis or KTX2, see above).
		// ASTC LDR 4x4 output: from NxN (N > 4) sources the decoded image is deblocked before the 4x4 re-encode; from 4x4 sources this flag turns the
		// passthrough into a decode, deblock (the filter works on the 4x4 block grid too) and 4x4 re-encode. Other native ASTC targets ignore it.
		cDecodeFlagsForceDeblockFiltering = 512,

		// By default XUASTC LDR 4x4, 6x6, 8x6, 8x8 and 12x12 are directly transcoded to BC7 without always requiring a full ASTC block unpack and analytical BC7 encode. This is 1.4x up to 3x faster in WASM.
		// These fast paths are only used when not deblocking (12x12 is deblocked by default, see cDecodeFlagsNoDeblockFiltering).
		// This trade offs some quality. The largest transcoding speed gain is achieved when the source XUASTC data isn't dual plane and only uses 1 subset. Otherwise the actual perf. gain is variable.
		// To disable this optimization for all XUASTC block sizes and always use the fallback encoder, specify cDecodeFlagXUASTCLDRDisableFastBC7Transcoding (also automatically disabled when cDecodeFlagsBC7ExactOpaqueAlpha is set).
		cDecodeFlagXUASTCLDRDisableFastBC7Transcoding = 1024,

		// Opt in to multithreaded transcoding: allows this transcode to use the global job pool (see transcoder_job_pool and
		// basisu_transcoder_set_job_pool()). Ignored if no global job pool is set or for small levels / single-threaded formats.
		// Only pass if you follow the job pool contract (in particular, never opt in from inside a task running on the same pool).
		// See transcoder_job_pool and wiki: Transcoder-Module-Definitions-and-Classes.md ("Opt-in Multithreaded Transcoding: the Job Pool").
		cDecodeFlagsAllowJobPool = 2048,

		// ETC2 RGBA and ETC2 RGB output: encode the color (ETC2 RGBA: its color half) as plain ETC1 (etc1f; for UASTC LDR 4x4, the block from its ETC1
		// hints), not with the full ETC2 RGB encoder (etc2f: planar, T, H and ETC1 modes), which is the default when BASISD_SUPPORT_FULL_ETC2_ENCODER is 1.
		// Faster, lower quality (for UASTC never higher, since etc2f starts from the same hint block), and byte-identical to the output of transcoders
		// built without etc2f. With this flag ETC2 RGB output is byte-identical to ETC1 RGB output, for every source and flag set.
		// Affects XUASTC LDR, ASTC LDR 4x4-12x12, XUBC7, DDS and UASTC LDR 4x4 sources; ETC1S transcodes its own way (with cDecodeFlagsETC1SHighQualityChromaFiltering its
		// chroma filter re-encodes the blocks it filters with etc2f; this flag turns that ETC2 RGBA/RGB filtering off), and ETC1 output never
		// uses etc2f.
		cDecodeFlagsNoFullETC2Encoder = 4096,

		// BC7 output only: every fully opaque 4x4 block the transcoder (re-)encodes or transcodes to BC7 decodes alpha 255 exactly (default: pure quality,
		// BC7 mode 6/7 may decode opaque alpha as 254/251; costs ~0.1-0.2 dB RGB PSNR). Applies to these sources -> BC7:
		//   - UASTC LDR 4x4 (.basis and KTX2);
		//   - ASTC LDR 4x4-12x12 (KTX2 and .basis);
		//   - XUASTC LDR (KTX2 and .basis; automatically disables the fast direct BC7 paths so all blocks go through bc7f);
		//   - standard KTX2 and .DDS BC1-5 / uncompressed sources re-encoded to BC7.
		// No effect: BC7 -> BC7 and XUBC7 -> BC7 (copies; for XUBC7 use the encoder's exact opaque alpha option), ETC1S (own BC7 path),
		// HDR sources, and every non-BC7 target.
		cDecodeFlagsBC7ExactOpaqueAlpha = 8192,

		// ETC1S only: enable the adaptive chroma filter (smoother chroma across block edges, about +0.2-0.3 dB), which re-encodes the blocks it
		// filters. Off by default: without it ETC1S is never chroma filtered. It's the only switch for ETC1S chroma filtering (cDecodeFlagsHighQuality
		// has no effect on ETC1S, and cDecodeFlagsDeprecatedNoETC1SChromaFiltering is ignored), and it has no effect on any other source format.
		// Targets: BC7, BC1, BC3 (its color half) and ASTC LDR 4x4 (ASTC: only if the file has no alpha slices). Filtering costs about 2-5x the
		// transcode time for BC7/BC1/BC3 (3x on average), 3-10x for ASTC (4.6x).
		// ETC2 RGBA (its color half) and ETC2 RGB too, the filtered blocks re-encoded with etc2f (the full ETC2 RGB encoder, at its default level)
		// when etc2f is compiled in and cDecodeFlagsNoFullETC2Encoder isn't set (ETC2 RGB: the alpha slice transcoded with
		// cDecodeFlagsTranscodeAlphaDataToOpaqueFormats is never filtered, and is always exactly the ETC1 RGB output). ETC1 RGB is never filtered
		// (it's always pure ETC1).
		// Of the uncompressed formats, only RGBA32 is filtered (also with alpha slices; only R, G and B change, alpha is kept). The filtered pixels are
		// written directly, no re-encode (about +0.2-0.35 dB on Kodak, ~1 dB on kodim23; 1.7-2x the RGBA32 transcode time), and they're exactly the
		// pixels the BC1/BC3, ASTC and ETC2 re-encoders get. RGB565, BGR565 and RGBA4444 are never filtered.
		// With cDecodeFlagsAllowJobPool the filter post-pass may run multithreaded (see cDecodeFlagsAllowJobPool); the output is identical.
		// (Bits 1 and 256 are free but were used by removed flags, cDecodeFlagsPVRTCWrapAddressing and cDecodeFlagsStrongerDeblockFiltering, so this
		// flag took the next unused bit.)
		cDecodeFlagsETC1SHighQualityChromaFiltering = 16384
	};
	
	// ETC1S
	// transcode_slice() validates the output layout, and returns false (Debug: asserts, these are caller errors) if it's invalid: uncompressed formats need
	// a row pitch >= orig_width and rows >= orig_height (cropping below the original dimensions isn't supported; larger is fine), block formats (except PVRTC1) a
	// row pitch >= the output format's blocks per row and a block stride that's a multiple of its block size in bytes (BC7: exactly 16), num_blocks_x/y
	// must match orig_width/height, and the 32-bit output offsets must not overflow. transcode_image() validates the layout before writing anything.
	class basisu_lowlevel_etc1s_transcoder
	{
		friend class basisu_transcoder;

	public:
		basisu_lowlevel_etc1s_transcoder();

		void set_global_codebooks(const basisu_lowlevel_etc1s_transcoder* pGlobal_codebook) { m_pGlobal_codebook = pGlobal_codebook; }
		const basisu_lowlevel_etc1s_transcoder* get_global_codebooks() const { return m_pGlobal_codebook; }

		bool decode_palettes(
			uint32_t num_endpoints, const uint8_t* pEndpoints_data, uint32_t endpoints_data_size,
			uint32_t num_selectors, const uint8_t* pSelectors_data, uint32_t selectors_data_size);

		bool decode_tables(const uint8_t* pTable_data, uint32_t table_data_size);

		bool transcode_slice(void* pDst_blocks, uint32_t num_blocks_x, uint32_t num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, const bool is_video, const bool is_alpha_slice, const uint32_t level_index, const uint32_t orig_width, const uint32_t orig_height, uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr, bool astc_transcode_alpha = false, void* pAlpha_blocks = nullptr, uint32_t output_rows_in_pixels = 0, uint32_t decode_flags = 0,
			int channel0 = -1);

		// channel0 (BC4 and EAC R11 only, ignored by the other formats; since basisu v3.0): the source channel. A color slice: -1 (R) or 0-2 (R, G, B). An
		// alpha slice: -1 or 3 (its alpha). Other values fail: outside -1..3 is a caller error; a channel the slice doesn't store returns false (no assert).
		bool transcode_slice(void* pDst_blocks, uint32_t num_blocks_x, uint32_t num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, const basis_file_header& header, const basis_slice_desc& slice_desc, uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr, bool astc_transcode_alpha = false, void* pAlpha_blocks = nullptr, uint32_t output_rows_in_pixels = 0, uint32_t decode_flags = 0,
			int channel0 = -1)
		{
			return transcode_slice(pDst_blocks, num_blocks_x, num_blocks_y, pImage_data, image_data_size, fmt, output_block_or_pixel_stride_in_bytes, bc1_allow_threecolor_blocks,
				header.m_tex_type == cBASISTexTypeVideoFrames, (slice_desc.m_flags & cSliceDescFlagsHasAlpha) != 0, slice_desc.m_level_index,
				slice_desc.m_orig_width, slice_desc.m_orig_height, output_row_pitch_in_blocks_or_pixels, pState,
				astc_transcode_alpha,
				pAlpha_blocks,
				output_rows_in_pixels, decode_flags, channel0);
		}

		// Container independent transcoding
		// channel0/channel1 (since basisu v3.0): the source channel (0-2: the color slice's R, G or B; 3: the alpha slice) for the 1st/2nd output channel
		// of BC4, BC5, EAC R11 and EAC RG11, or -1 = auto (the default) (BC4/R11: the alpha slice if basis_file_has_alpha_slices and
		// cDecodeFlagsTranscodeAlphaDataToOpaqueFormats, else R; BC5/RG11: R and the alpha slice if basis_file_has_alpha_slices, else R and G). Values
		// outside -1..3 are a caller error, and 3 without alpha slices returns false. Other targets ignore them.
		// Video: only the slices a target reads advance their prev-frame state; keep each video on one target.
		bool transcode_image(
			transcoder_texture_format target_format,
			void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
			const uint8_t* pCompressed_data, uint32_t compressed_data_length,
			uint32_t num_blocks_x, uint32_t num_blocks_y, uint32_t orig_width, uint32_t orig_height, uint32_t level_index,
			uint64_t rgb_offset, uint32_t rgb_length, uint64_t alpha_offset, uint32_t alpha_length,
			uint32_t decode_flags = 0,
			bool basis_file_has_alpha_slices = false,
			bool is_video = false,
			uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr,
			uint32_t output_rows_in_pixels = 0,
			int channel0 = -1, int channel1 = -1);

		void clear()
		{
			m_local_endpoints.clear();
			m_local_selectors.clear();
			m_endpoint_pred_model.clear();
			m_delta_endpoint_model.clear();
			m_selector_model.clear();
			m_selector_history_buf_rle_model.clear();
			m_selector_history_buf_size = 0;
		}

		// Low-level methods
		typedef basisu::vector<endpoint> endpoint_vec;
		const endpoint_vec& get_endpoints() const { return m_local_endpoints; }

		typedef basisu::vector<selector> selector_vec;
		const selector_vec& get_selectors() const { return m_local_selectors; }
				
	private:
		bool decode_palettes_internal(
			uint32_t num_endpoints, const uint8_t* pEndpoints_data, uint32_t endpoints_data_size,
			uint32_t num_selectors, const uint8_t* pSelectors_data, uint32_t selectors_data_size);

		bool decode_tables_internal(const uint8_t* pTable_data, uint32_t table_data_size);

		// The public transcode_slice() plus an optional caller-owned buffer for the cDecodeFlagsETC1SHighQualityChromaFiltering chroma filter's per-block indices (nullptr: a
		// local one). transcode_image() allocates it before its first pass, so running out of memory can't leave an earlier pass (RGBA32's alpha) written.
		bool transcode_slice(void* pDst_blocks, uint32_t num_blocks_x, uint32_t num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, const bool is_video, const bool is_alpha_slice, const uint32_t level_index, const uint32_t orig_width, const uint32_t orig_height, uint32_t output_row_pitch_in_blocks_or_pixels,
			basisu_transcoder_state* pState, bool transcode_alpha, void* pAlpha_blocks, uint32_t output_rows_in_pixels, uint32_t decode_flags, int channel0, basisu::vector2D<uint32_t>* pChroma_block_indices);

		const basisu_lowlevel_etc1s_transcoder* m_pGlobal_codebook;

		endpoint_vec m_local_endpoints;
		selector_vec m_local_selectors;
				
		huffman_decoding_table m_endpoint_pred_model, m_delta_endpoint_model, m_selector_model, m_selector_history_buf_rle_model;

		uint32_t m_selector_history_buf_size;

		basisu_transcoder_state m_def_state;
	};
		
	// UASTC LDR 4x4
	// transcode_slice() validates the output layout, and returns false (Debug: asserts, these are caller errors) if it's invalid: uncompressed formats need
	// a row pitch >= orig_width and rows >= orig_height (cropping below the original dimensions isn't supported; larger is fine), block formats (except PVRTC1) a
	// row pitch >= num_blocks_x and a block stride that's a multiple of the output format's block size in bytes, num_blocks_x/y must match orig_width/height, and the 32-bit
	// output offsets must not overflow.
	// The output buffer must not overlap the source data (in-place transcoding isn't supported; with the job pool it would race, so such calls are transcoded serially).
	class basisu_lowlevel_uastc_ldr_4x4_transcoder
	{
		friend class basisu_transcoder;

	public:
		basisu_lowlevel_uastc_ldr_4x4_transcoder();

		// has_alpha: the FILE-level alpha flag (KTX2 DFD / .basis header), the same for every image and level: it picks the BC5/RG11 default 2nd channel.
		bool transcode_slice(void* pDst_blocks, uint32_t num_blocks_x, uint32_t num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, bool has_alpha, const uint32_t orig_width, const uint32_t orig_height, uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr, uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1, uint32_t decode_flags = 0);

		bool transcode_slice(void* pDst_blocks, uint32_t num_blocks_x, uint32_t num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, const basis_file_header& header, const basis_slice_desc& slice_desc, uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr, uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1, uint32_t decode_flags = 0)
		{
			return transcode_slice(pDst_blocks, num_blocks_x, num_blocks_y, pImage_data, image_data_size, fmt,
				output_block_or_pixel_stride_in_bytes, bc1_allow_threecolor_blocks, (header.m_flags & cBASISHeaderFlagHasAlphaSlices) != 0, slice_desc.m_orig_width, slice_desc.m_orig_height, output_row_pitch_in_blocks_or_pixels,
				pState, output_rows_in_pixels, channel0, channel1, decode_flags);
		}

		// Container independent transcoding
		// has_alpha: as for transcode_slice().
		bool transcode_image(
			transcoder_texture_format target_format,
			void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
			const uint8_t* pCompressed_data, uint32_t compressed_data_length,
			uint32_t num_blocks_x, uint32_t num_blocks_y, uint32_t orig_width, uint32_t orig_height, uint32_t level_index,
			uint64_t slice_offset, uint32_t slice_length,
			uint32_t decode_flags = 0,
			bool has_alpha = false,
			bool is_video = false,
			uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr,
			uint32_t output_rows_in_pixels = 0,
			int channel0 = -1, int channel1 = -1);
	};

#if BASISD_SUPPORT_XUASTC
	// XUASTC LDR 4x4-12x12 or ASTC LDR 4x4-12x12
	struct xuastc_decoded_image
	{
		uint32_t m_actual_block_width = 0, m_actual_block_height = 0, m_actual_width = 0, m_actual_height = 0;
		bool m_actual_has_alpha = false, m_uses_srgb_astc_decode_mode = false;
				
		// allow_parallel_decoding: if true, a striped level may be decoded with the global job pool (see transcoder_job_pool), so the block callback may be called
		// concurrently for disjoint blocks and must be thread safe. Only pass true if the caller opted in (cDecodeFlagsAllowJobPool). The default is serial.
		// Block callback contract (serial or parallel): within a stripe, blocks arrive in raster order, and every stripe's first block row is a multiple of
		// astc_ldr_t::xuastc_ldr_stripe_row_granularity(block_height), so a callback may keep per-stripe row-band state keyed by its stripe_index argument.
		bool decode(const uint8_t* pImage_data, uint32_t image_data_size, 
			astc_ldr_t::xuastc_decomp_image_init_callback_ptr pInit_callback, void* pInit_callback_data,
			astc_ldr_t::xuastc_decomp_image_block_callback_ptr pBlock_callback, void* pBlock_callback_data,
			bool allow_parallel_decoding = false)
		{
			const bool decomp_flag = astc_ldr_t::xuastc_ldr_decompress_image_allow_parallel(pImage_data, image_data_size, 
				m_actual_block_width, m_actual_block_height,
				m_actual_width, m_actual_height,
				m_actual_has_alpha, m_uses_srgb_astc_decode_mode, basisu::g_debug_printf, 
				pInit_callback, pInit_callback_data, 
				pBlock_callback, pBlock_callback_data,
				allow_parallel_decoding);

			return decomp_flag;
		}
				
		void clear()
		{
			m_actual_block_width = 0;
			m_actual_block_height = 0;
			m_actual_width = 0;
			m_actual_height = 0;
			m_actual_has_alpha = false;
			m_uses_srgb_astc_decode_mode = false;
		}
	};
#endif

	// This is both ASTC LDR 4x4-12x12 and XUASTC LDR 4x4-12x12.
	class basisu_lowlevel_xuastc_ldr_transcoder
	{
		friend class basisu_transcoder;

	public:
		basisu_lowlevel_xuastc_ldr_transcoder();

		// Transcodes a plain ASTC LDR or supercompressed XUASTC LDR slice. The output layout is validated up front, and invalid values return false:
		// - src_num_blocks_x/y must equal orig_width/orig_height divided by the source block size, rounded up.
		// - Compressed formats: output_block_or_pixel_stride_in_bytes must be a multiple of the format's block size in bytes (16 for ASTC, BC7, BC3, BC5, ETC2 RGBA,
		//   EAC RG11; 8 for ETC1, ETC2 RGB, BC1, BC4, EAC R11), and >= 8 for PVRTC1 (which ignores it). Except for PVRTC1 (swizzled, always written as tightly packed blocks, ignoring the pitch and stride):
		//   output_row_pitch_in_blocks_or_pixels (0 = blocks per row) must be >= the output format's blocks per row, and (output block rows * pitch * stride)
		//   must be <= 0xFFFFFFFF.
		// - Uncompressed formats: output_row_pitch_in_blocks_or_pixels (0 = orig_width) must be >= orig_width, output_rows_in_pixels (0 = orig_height)
		//   must be >= orig_height, both must be <= 0x7FFFFFFF, and pitch * rows must be <= 0xFFFFFFFF. The stride must equal the pixel size
		//   (4 for RGBA32, 2 for RGB565/BGR565/RGBA4444).
		// - ASTC output: fmt must be the source's own block size (a passthrough), or block_format::cASTC_LDR_4x4 from any source block size (from NxN, N > 4:
		//   a decode, optional deblock and real-time 4x4 re-encode; from 4x4: a passthrough unless cDecodeFlagsForceDeblockFiltering; see
		//   cTFASTC_LDR_4x4_RGBA). The ASTC 4x4 output is on the 4x4 grid (pitch and buffer from orig_width/height / 4, like BC7); src_num_blocks_x/y
		//   stay the source's NxN grid.
		// has_alpha: the FILE-level alpha flag (KTX2 DFD / .basis header), the same for every image and level: it picks the BC5/RG11 default 2nd channel.
		bool transcode_slice(basis_tex_format src_format, bool use_astc_srgb_decode_profile, void* pDst_blocks, uint32_t src_num_blocks_x, uint32_t src_num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, bool has_alpha, const uint32_t orig_width, const uint32_t orig_height, uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr, uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1, uint32_t decode_flags = 0);

		bool transcode_slice(basis_tex_format src_format, bool use_astc_srgb_decode_profile, void* pDst_blocks, uint32_t src_num_blocks_x, uint32_t src_num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, const basis_file_header& header, const basis_slice_desc& slice_desc, uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr, uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1, uint32_t decode_flags = 0)
		{
			return transcode_slice(src_format, use_astc_srgb_decode_profile, pDst_blocks, src_num_blocks_x, src_num_blocks_y, pImage_data, image_data_size, fmt,
				output_block_or_pixel_stride_in_bytes, bc1_allow_threecolor_blocks, (header.m_flags & cBASISHeaderFlagHasAlphaSlices) != 0, slice_desc.m_orig_width, slice_desc.m_orig_height, output_row_pitch_in_blocks_or_pixels,
				pState, output_rows_in_pixels, channel0, channel1, decode_flags);
		}

		// Container independent transcoding
		// has_alpha: as for transcode_slice().
		bool transcode_image(
			basis_tex_format src_format, bool use_astc_srgb_decode_profile,
			transcoder_texture_format target_format,
			void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
			const uint8_t* pCompressed_data, uint32_t compressed_data_length,
			uint32_t src_num_blocks_x, uint32_t src_num_blocks_y, uint32_t orig_width, uint32_t orig_height, uint32_t level_index,
			uint64_t slice_offset, uint32_t slice_length,
			uint32_t decode_flags = 0,
			bool has_alpha = false,
			bool is_video = false,
			uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr,
			uint32_t output_rows_in_pixels = 0,
			int channel0 = -1, int channel1 = -1);
	};

	class basisu_lowlevel_xubc7_transcoder
	{
		friend class basisu_transcoder;

	public:
		basisu_lowlevel_xubc7_transcoder();

		// has_alpha: the FILE-level alpha flag (KTX2 DFD / .basis header), the same for every image and level: it picks the BC5/RG11 default 2nd channel.
		bool transcode_slice(basis_tex_format src_tex_format, void* pDst_blocks, uint32_t src_num_blocks_x, uint32_t src_num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, bool has_alpha, const uint32_t orig_width, const uint32_t orig_height, uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr, uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1, uint32_t decode_flags = 0);

		bool transcode_slice(basis_tex_format src_tex_format, void* pDst_blocks, uint32_t src_num_blocks_x, uint32_t src_num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, const basis_file_header& header, const basis_slice_desc& slice_desc, uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr, uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1, uint32_t decode_flags = 0)
		{
			return transcode_slice(src_tex_format, pDst_blocks, src_num_blocks_x, src_num_blocks_y, pImage_data, image_data_size, fmt,
				output_block_or_pixel_stride_in_bytes, bc1_allow_threecolor_blocks, (header.m_flags & cBASISHeaderFlagHasAlphaSlices) != 0, slice_desc.m_orig_width, slice_desc.m_orig_height, output_row_pitch_in_blocks_or_pixels,
				pState, output_rows_in_pixels, channel0, channel1, decode_flags);
		}

		// Container independent transcoding
		// has_alpha: as for transcode_slice().
		bool transcode_image(
			basis_tex_format src_tex_format, 
			transcoder_texture_format target_format,
			void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
			const uint8_t* pCompressed_data, uint32_t compressed_data_length,
			uint32_t src_num_blocks_x, uint32_t src_num_blocks_y, uint32_t orig_width, uint32_t orig_height, uint32_t level_index,
			uint64_t slice_offset, uint32_t slice_length,
			uint32_t decode_flags = 0,
			bool has_alpha = false,
			bool is_video = false,
			uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr,
			uint32_t output_rows_in_pixels = 0,
			int channel0 = -1, int channel1 = -1);
	};

	// UASTC HDR 4x4
	// transcode_slice() validates the output layout like basisu_lowlevel_etc1s_transcoder::transcode_slice() (returns false, Debug: asserts).
	class basisu_lowlevel_uastc_hdr_4x4_transcoder
	{
		friend class basisu_transcoder;

	public:
		basisu_lowlevel_uastc_hdr_4x4_transcoder();

		bool transcode_slice(void* pDst_blocks, uint32_t num_blocks_x, uint32_t num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, bool has_alpha, const uint32_t orig_width, const uint32_t orig_height, uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr, uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1, uint32_t decode_flags = 0);

		bool transcode_slice(void* pDst_blocks, uint32_t num_blocks_x, uint32_t num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, const basis_file_header& header, const basis_slice_desc& slice_desc, uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr, uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1, uint32_t decode_flags = 0)
		{
			return transcode_slice(pDst_blocks, num_blocks_x, num_blocks_y, pImage_data, image_data_size, fmt,
				output_block_or_pixel_stride_in_bytes, bc1_allow_threecolor_blocks, (header.m_flags & cBASISHeaderFlagHasAlphaSlices) != 0, slice_desc.m_orig_width, slice_desc.m_orig_height, output_row_pitch_in_blocks_or_pixels,
				pState, output_rows_in_pixels, channel0, channel1, decode_flags);
		}

		// Container independent transcoding
		bool transcode_image(
			transcoder_texture_format target_format,
			void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
			const uint8_t* pCompressed_data, uint32_t compressed_data_length,
			uint32_t num_blocks_x, uint32_t num_blocks_y, uint32_t orig_width, uint32_t orig_height, uint32_t level_index,
			uint64_t slice_offset, uint32_t slice_length,
			uint32_t decode_flags = 0,
			bool has_alpha = false,
			bool is_video = false,
			uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr,
			uint32_t output_rows_in_pixels = 0,
			int channel0 = -1, int channel1 = -1);
	};

	// Standard ASTC HDR 4x4 (KTX2-read-only basis_tex_format::cASTC_HDR_4x4: vkFormat ASTC_4x4_SFLOAT_BLOCK with the plain ASTC DFD color model). Any
	// valid ASTC 4x4 block (HDR or LDR endpoint modes, void extents, partitions, dual plane).
	// Targets: the ASTC HDR 4x4 copy (byte-for-byte, never validated), RGB_9E5, RGBA_HALF and RGB_HALF (decoded with astc_helpers, the same code as UASTC HDR 4x4:
	// these targets are forwarded to basisu_lowlevel_uastc_hdr_4x4_transcoder), and BC6H: each block is decoded and re-encoded with the real-time BC6H encoder
	// (cDecodeFlagsHighQuality: it also tries 2-subset patterns; this changes the output, with no guarantee it's better on every image). BC6H is unsigned, so an HDR void-extent color with a sign bit (negative or -0.0) is clamped to +0 there.
	// Alpha: these files may carry alpha (e.g. HDR alpha endpoint modes). The copy and RGBA_HALF keep the decoded alpha as-is (it isn't forced to 1.0); BC6H,
	// RGB_HALF and RGB_9E5 have no alpha channel, so it's dropped there (by design). get_has_alpha() returns false for these files: it's only a hint.
	// An invalid block fails the transcode (returns false), except for the copy. transcode_slice() validates the output layout like
	// basisu_lowlevel_etc1s_transcoder::transcode_slice() (returns false, Debug: asserts); BC6H writes one block per source block, and respects the block stride.
	class basisu_lowlevel_astc_hdr_4x4_transcoder
	{
		friend class basisu_transcoder;

	public:
		basisu_lowlevel_astc_hdr_4x4_transcoder();

		bool transcode_slice(void* pDst_blocks, uint32_t num_blocks_x, uint32_t num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, bool has_alpha, const uint32_t orig_width, const uint32_t orig_height, uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr, uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1, uint32_t decode_flags = 0);

		// Container independent transcoding
		bool transcode_image(
			transcoder_texture_format target_format,
			void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
			const uint8_t* pCompressed_data, uint32_t compressed_data_length,
			uint32_t num_blocks_x, uint32_t num_blocks_y, uint32_t orig_width, uint32_t orig_height, uint32_t level_index,
			uint64_t slice_offset, uint32_t slice_length,
			uint32_t decode_flags = 0,
			bool has_alpha = false,
			bool is_video = false,
			uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr,
			uint32_t output_rows_in_pixels = 0,
			int channel0 = -1, int channel1 = -1);
	};

	// ASTC HDR 6x6
	// transcode_slice() validates the output layout like basisu_lowlevel_etc1s_transcoder::transcode_slice() (returns false, Debug: asserts). num_blocks_x/y
	// are 6x6 source blocks; BC6H's row pitch is in 4x4 BC6H blocks, and its block stride must be 16.
	class basisu_lowlevel_astc_hdr_6x6_transcoder
	{
		friend class basisu_transcoder;

	public:
		basisu_lowlevel_astc_hdr_6x6_transcoder();

		bool transcode_slice(void* pDst_blocks, uint32_t num_blocks_x, uint32_t num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, bool has_alpha, const uint32_t orig_width, const uint32_t orig_height, uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr, uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1, uint32_t decode_flags = 0);

		bool transcode_slice(void* pDst_blocks, uint32_t num_blocks_x, uint32_t num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, const basis_file_header& header, const basis_slice_desc& slice_desc, uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr, uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1, uint32_t decode_flags = 0)
		{
			return transcode_slice(pDst_blocks, num_blocks_x, num_blocks_y, pImage_data, image_data_size, fmt,
				output_block_or_pixel_stride_in_bytes, bc1_allow_threecolor_blocks, (header.m_flags & cBASISHeaderFlagHasAlphaSlices) != 0, slice_desc.m_orig_width, slice_desc.m_orig_height, output_row_pitch_in_blocks_or_pixels,
				pState, output_rows_in_pixels, channel0, channel1, decode_flags);
		}

		// Container independent transcoding
		bool transcode_image(
			transcoder_texture_format target_format,
			void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
			const uint8_t* pCompressed_data, uint32_t compressed_data_length,
			uint32_t num_blocks_x, uint32_t num_blocks_y, uint32_t orig_width, uint32_t orig_height, uint32_t level_index,
			uint64_t slice_offset, uint32_t slice_length,
			uint32_t decode_flags = 0,
			bool has_alpha = false,
			bool is_video = false,
			uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr,
			uint32_t output_rows_in_pixels = 0,
			int channel0 = -1, int channel1 = -1);
	};

	// Standard ASTC HDR at the other 12 2D block sizes: 5x4, 5x5, 6x5, 8x5, 8x6, 10x5, 10x6, 8x8, 10x8, 10x10, 12x10 and 12x12 (the KTX2-read-only
	// basis_tex_format::cASTC_HDR_5x4-cASTC_HDR_12x12: vkFormat ASTC_WxH_SFLOAT_BLOCK with the plain ASTC DFD color model 162). Stateless: the source format
	// (its block size) is a parameter. ASTC HDR 4x4 (basisu_lowlevel_astc_hdr_4x4_transcoder), ASTC HDR 6x6 (basisu_lowlevel_astc_hdr_6x6_transcoder) and
	// every other source format are caller errors here (return false). Any valid ASTC block of that size (HDR or LDR endpoint modes, void extents,
	// partitions, dual plane).
	// Targets (all other targets are caller errors):
	// - The native copy (cTFASTC_HDR_WxH_RGBA of the source's own block size, block_format::cASTC_HDR_WxH): the blocks byte-for-byte, never validated, serial.
	// - RGBA_HALF, RGB_HALF and RGB_9E5: each block is decoded with astc_helpers (W x H texels), clipped to the output's row pitch and rows like ASTC HDR 6x6.
	//   The halfs keep every bit of the decode (sign bits too); RGB_9E5 packs a negative channel as 0.
	// - BC6H (4x4 BC6H blocks; the row pitch is in BC6H blocks, and the block stride, a multiple of 16, is honoured): the decoded image is re-encoded with
	//   the real-time BC6H encoder (cDecodeFlagsHighQuality: it also tries 2-subset patterns, a different output, no guarantee it's better on every image). Each source block is
	//   decoded once and each BC6H block encoded once (bands of 4/gcd(H,4) source block rows, walked in tiles of 4/gcd(W,4) source blocks, no heap).
	//   BC6H is unsigned, so a decoded half with the sign bit set (only an HDR void extent can have one: negative or -0.0) is clamped to +0 there.
	//   Edge rule, per axis (the ASTC HDR 6x6 / UASTC HDR 6x6i rule): a BC6H texel past the DECODED extent (num_blocks_x * W texels wide, num_blocks_y * H
	//   tall) takes the last decoded texel on that axis: x = min(x, num_blocks_x * W - 1), y = min(y, num_blocks_y * H - 1). Texels between the image's
	//   real size and the decoded extent are the decoded (padding) texels, not a clamp to the image size. It applies to an image width w (likewise
	//   height h and H) exactly when 4 * ceil(w / 4) > ceil(w / W) * W, so only on an axis whose block dimension is 5, 6 or 10, never on a 4, 8 or 12
	//   axis: W = 5 at widths 5, 9-10, 13-15, 25, 29-30, 33-35, ... (period 20); W = 6 at 5-6, 17-18, 29-30, ... (period 12); W = 10 at 9-10, 29-30,
	//   49-50, ... (period 20).
	// An invalid block (reserved or illegal encoding, a NaN/Inf HDR void extent, a weight grid larger than the block, more than 64 weights) fails every
	// decoded target cleanly (returns false, no assert); the copy still succeeds.
	// Alpha: the copy and RGBA_HALF keep the decoded alpha as-is; BC6H, RGB_HALF and RGB_9E5 drop it (get_has_alpha() is false for these files: a hint).
	// Deblocking: none. Every HDR source ignores cDecodeFlagsForceDeblockFiltering / cDecodeFlagsNoDeblockFiltering and the KTX2 DeblockFilterID key.
	// cDecodeFlagsAllowJobPool: BC6H, RGB_9E5, RGBA_HALF and RGB_HALF are threaded in bands of source block rows (see transcoder_job_pool); byte-identical.
	// transcode_slice() validates the output layout like basisu_lowlevel_etc1s_transcoder::transcode_slice() (returns false, Debug: asserts); num_blocks_x/y
	// are W x H source blocks. Not exposed through the Emscripten wrappers' low-level transcode_uastc_image2() (like ASTC HDR 4x4).
	class basisu_lowlevel_astc_hdr_transcoder
	{
	public:
		basisu_lowlevel_astc_hdr_transcoder();

		bool transcode_slice(basis_tex_format src_format, void* pDst_blocks, uint32_t num_blocks_x, uint32_t num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, bool has_alpha, const uint32_t orig_width, const uint32_t orig_height, uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr, uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1, uint32_t decode_flags = 0);

		// Container independent transcoding
		bool transcode_image(
			basis_tex_format src_format,
			transcoder_texture_format target_format,
			void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
			const uint8_t* pCompressed_data, uint32_t compressed_data_length,
			uint32_t num_blocks_x, uint32_t num_blocks_y, uint32_t orig_width, uint32_t orig_height, uint32_t level_index,
			uint64_t slice_offset, uint32_t slice_length,
			uint32_t decode_flags = 0,
			bool has_alpha = false,
			bool is_video = false,
			uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr,
			uint32_t output_rows_in_pixels = 0,
			int channel0 = -1, int channel1 = -1);
	};

	// UASTC HDR 6x6 intermediate
	// transcode_slice() validates the output layout like basisu_lowlevel_etc1s_transcoder::transcode_slice() (returns false, Debug: asserts). num_blocks_x/y
	// are 6x6 source blocks; BC6H's row pitch is in 4x4 BC6H blocks, and its block stride must be 16.
	class basisu_lowlevel_uastc_hdr_6x6_intermediate_transcoder
	{
		friend class basisu_transcoder;

	public:
		basisu_lowlevel_uastc_hdr_6x6_intermediate_transcoder();

		bool transcode_slice(void* pDst_blocks, uint32_t num_blocks_x, uint32_t num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, bool has_alpha, const uint32_t orig_width, const uint32_t orig_height, uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr, uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1, uint32_t decode_flags = 0);

		bool transcode_slice(void* pDst_blocks, uint32_t num_blocks_x, uint32_t num_blocks_y, const uint8_t* pImage_data, uint32_t image_data_size, block_format fmt,
			uint32_t output_block_or_pixel_stride_in_bytes, bool bc1_allow_threecolor_blocks, const basis_file_header& header, const basis_slice_desc& slice_desc, uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr, uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1, uint32_t decode_flags = 0)
		{
			return transcode_slice(pDst_blocks, num_blocks_x, num_blocks_y, pImage_data, image_data_size, fmt,
				output_block_or_pixel_stride_in_bytes, bc1_allow_threecolor_blocks, (header.m_flags & cBASISHeaderFlagHasAlphaSlices) != 0, slice_desc.m_orig_width, slice_desc.m_orig_height, output_row_pitch_in_blocks_or_pixels,
				pState, output_rows_in_pixels, channel0, channel1, decode_flags);
		}

		// Container independent transcoding
		bool transcode_image(
			transcoder_texture_format target_format,
			void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
			const uint8_t* pCompressed_data, uint32_t compressed_data_length,
			uint32_t num_blocks_x, uint32_t num_blocks_y, uint32_t orig_width, uint32_t orig_height, uint32_t level_index,
			uint64_t slice_offset, uint32_t slice_length,
			uint32_t decode_flags = 0,
			bool has_alpha = false,
			bool is_video = false,
			uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			basisu_transcoder_state* pState = nullptr,
			uint32_t output_rows_in_pixels = 0,
			int channel0 = -1, int channel1 = -1);
	};

	struct basisu_slice_info
	{
		// The image's ACTUAL dimensions in texels.
		uint32_t m_orig_width;
		uint32_t m_orig_height;

		// The texture's dimensions in texels - always a multiple of the texture's underlying block size (4x4-12x12).
		uint32_t m_width;
		uint32_t m_height;

		uint32_t m_num_blocks_x;
		uint32_t m_num_blocks_y;
		uint32_t m_total_blocks;

		uint32_t m_block_width;
		uint32_t m_block_height;

		uint32_t m_compressed_size;

		uint32_t m_slice_index;	// the slice index in the .basis file
		uint32_t m_image_index;	// the source image index originally provided to the encoder
		uint32_t m_level_index;	// the mipmap level within this image

		uint32_t m_unpacked_slice_crc16;

		bool m_alpha_flag;		// true if the slice has alpha data. ETC1S: an alpha slice. Other formats: files written since basisu v3.0 set it on every slice when the file has alpha
		bool m_iframe_flag;		// true if the slice is an I-Frame
	};

	typedef basisu::vector<basisu_slice_info> basisu_slice_info_vec;

	struct basisu_image_info
	{
		uint32_t m_image_index;
		uint32_t m_total_levels;

		// The image's actual/unpadded dimensions in texels.
		uint32_t m_orig_width;
		uint32_t m_orig_height;
				
		// The texture's physical/padded dimensions in texels - always a multiple of the texture's underlying block size (4x4-12x12).
		uint32_t m_width;
		uint32_t m_height;

		uint32_t m_block_width;
		uint32_t m_block_height;

		uint32_t m_num_blocks_x;
		uint32_t m_num_blocks_y;
		uint32_t m_total_blocks;

		uint32_t m_first_slice_index;

		bool m_alpha_flag;		// true if the image has alpha data. ETC1S: the file has alpha slices. Other formats: the slice's flag (file-level in files written since basisu v3.0)
		bool m_iframe_flag;		// true if the image is an I-Frame
	};

	struct basisu_image_level_info
	{
		uint32_t m_image_index;
		uint32_t m_level_index;

		// The image's actual/unpadded dimensions in texels.
		uint32_t m_orig_width;
		uint32_t m_orig_height;

		// The texture's physical/padded dimensions in texels - always a multiple of the texture's underlying block size (4x4-12x12).
		uint32_t m_width;
		uint32_t m_height;

		uint32_t m_block_width;
		uint32_t m_block_height;

		uint32_t m_num_blocks_x;
		uint32_t m_num_blocks_y;
		uint32_t m_total_blocks;

		uint32_t m_first_slice_index;

		uint32_t m_rgb_file_ofs;
		uint32_t m_rgb_file_len;
		uint32_t m_alpha_file_ofs;
		uint32_t m_alpha_file_len;

		bool m_alpha_flag;		// true if the image has alpha data. ETC1S: the file has alpha slices. Other formats: the slice's flag (file-level in files written since basisu v3.0)
		bool m_iframe_flag;		// true if the image is an I-Frame
	};

	struct basisu_file_info
	{
		uint32_t m_version;
		uint32_t m_total_header_size;

		uint32_t m_total_selectors;
		// will be 0 for UASTC or if the file uses global codebooks
		uint32_t m_selector_codebook_ofs;
		uint32_t m_selector_codebook_size;

		uint32_t m_total_endpoints;
		// will be 0 for UASTC or if the file uses global codebooks
		uint32_t m_endpoint_codebook_ofs;
		uint32_t m_endpoint_codebook_size;

		uint32_t m_tables_ofs;
		uint32_t m_tables_size;

		uint32_t m_slices_size;

		basis_texture_type m_tex_type;
		uint32_t m_us_per_frame;

		// Low-level slice information (1 slice per image for color-only basis files, 2 for alpha basis files)
		basisu_slice_info_vec m_slice_info;

		uint32_t m_total_images;	 // total # of images
		basisu::vector<uint32_t> m_image_mipmap_levels; // the # of mipmap levels for each image

		uint32_t m_userdata0;
		uint32_t m_userdata1;

		basis_tex_format m_tex_format; // ETC1S, UASTC, etc.

		uint32_t m_block_width;
		uint32_t m_block_height;

		bool m_y_flipped;				// true if the image was Y flipped
		bool m_srgb;					// true if the image is sRGB, false if linear
		bool m_etc1s;					// true if the file is ETC1S
		bool m_has_alpha_slices;		// true if the texture has alpha slices (for ETC1S: even slices RGB, odd slices alpha)
	};

// "x.xx" ASCII string value - always written to output .basis file
#define BASISU_LIB_VERSION_KEY_NAME "BasisULibVers"

// ASCII string numeric value - only for HDR (matches what we've used for KTX2 for a while)
// Written locale independently (KTX2: like "%f" in the "C" locale, e.g. "100.000000"; .basis: like "%g", e.g. "100" or "1e+06"),
// read with parse_decimal_float().
#define BASISU_LDR_UPCONVERSION_SCALE_KEY_NAME "LDRUpconversionMultiplier"

	// Locale independent parser for an ASCII decimal number key value such as BASISU_LDR_UPCONVERSION_SCALE_KEY_NAME's:
	// [+-]digits[.digits][(e|E)[+-]digits], at least one mantissa digit, '.' as the only decimal separator, no spaces or other text.
	// The string ends at the first NUL or after str_len bytes. Never reads the C locale, allocates or asserts, so any bytes are safe input.
	// Returns false (result = 0) if the text isn't such a number or its value doesn't fit in a float; NaN/infinity text is rejected.
	bool parse_decimal_float(const char* pStr, size_t str_len, float& result);

// ASCII string numeric value - only for HDR (matches what we've used for KTX2 for a while)
#define BASISU_LDR_UPCONVERSION_SRGB_TO_LIN_KEY_NAME "LDRUpconversionSRGBToLinear"

// filter ID index is an ASCII string containing a single decimal integer, currently only "1" is supported
#define BASISU_DEBLOCK_FILTER_ID_NAME "DeblockFilterID"

// 8 byte struct - only for HDR - exactly matches what KTX2 uses.
#define BASISU_HDR_MAP_RANGE_KEY_NAME "KTXmapRange"
	struct basisu_map_range
	{
		basisu::packed_uint<4> m_scale;
		basisu::packed_uint<4> m_offset;
	};

	// Key value field data.
	struct key_value
	{
		// The key field is UTF8 and always zero terminated. 
		// In memory we always append a zero terminator to the key.
		basisu::uint8_vec m_key;

		// The value may be empty. In the KTX2 file it consists of raw bytes which may or may not be zero terminated. 
		// In memory we always append a zero terminator to the value.
		basisu::uint8_vec m_value;

		bool operator< (const key_value& rhs) const { return strcmp((const char*)m_key.data(), (const char*)rhs.m_key.data()) < 0; }
	};
	typedef basisu::vector<key_value> key_value_vec;

	// The most key/value entries a .basis or KTX2 file may have (owner decision 2026-11-26: a sane cap, far above any real file). The readers
	// reject a file with more as malformed (no assert), and the encoder never writes more: it fails (a caller error) when the caller's keys plus
	// its own (for KTX2 without supercompression, including a slot always kept for its alignment padding key) would exceed it.
	const uint32_t BASISU_MAX_KEY_VALUE_ENTRIES = 4096;

	// Replaces if the key already exists
	inline void add_key_value(key_value_vec& key_values, const std::string& key, const std::string& val)
	{
		BASIST_ASSERT(key.size());

		basist::key_value* p = nullptr;

		// Try to find an existing key
		for (size_t i = 0; i < key_values.size(); i++)
		{
			if (strcmp((const char*)key_values[i].m_key.data(), key.c_str()) == 0)
			{
				p = &key_values[i];
				break;
			}
		}

		if (!p)
			p = key_values.enlarge(1);

		p->m_key.resize(0);
		p->m_value.resize(0);

		p->m_key.resize(key.size() + 1);
		memcpy(p->m_key.data(), key.c_str(), key.size());

		p->m_value.resize(val.size() + 1);
		if (val.size())
			memcpy(p->m_value.data(), val.c_str(), val.size());
	}

	// Replaces if the key already exists
	inline void add_key_value(key_value_vec& key_values, const std::string& key, const basisu::uint8_vec &val)
	{
		BASIST_ASSERT(key.size());

		basist::key_value* p = nullptr;

		// Try to find an existing key
		for (size_t i = 0; i < key_values.size(); i++)
		{
			if (strcmp((const char*)key_values[i].m_key.data(), key.c_str()) == 0)
			{
				p = &key_values[i];
				break;
			}
		}

		if (!p)
			p = key_values.enlarge(1);

		p->m_key.resize(0);
	
		p->m_key.resize(key.size() + 1);
		memcpy(p->m_key.data(), key.c_str(), key.size());

		p->m_value = val;
	}

	// Tries to find key_name in key_values (checks all keys). Returns nullptr or pointer to key_value struct in the array.
	inline const key_value* find_key_value(const key_value_vec& key_values, const std::string& key_name)
	{
		for (uint32_t i = 0; i < key_values.size(); i++)
			if (strcmp((const char*)key_values[i].m_key.data(), key_name.c_str()) == 0)
				return &key_values[i];

		return nullptr;
	}

	// High-level transcoder class which accepts .basis file data and allows the caller to query information about the file and transcode image levels to various texture formats.
	// If you're just starting out this is the class you care about (or see the KTX2 transcoder below).
	class basisu_transcoder
	{
		basisu_transcoder(basisu_transcoder&);
		basisu_transcoder& operator= (const basisu_transcoder&);

	public:
		basisu_transcoder();

		// Validates the .basis file. This computes a crc16 over the entire file, so it's slow.
		bool validate_file_checksums(const void* pData, uint32_t data_size, bool full_validation) const;

		// Quick header validation - no file crc16 checks. Also checks the key/value ("extended") section, if present (including its own crc16, which
		// covers only that small section): a present but malformed section makes the file invalid (no section is fine).
		bool validate_header(const void* pData, uint32_t data_size) const;

		basis_texture_type get_texture_type(const void* pData, uint32_t data_size) const;
		bool get_userdata(const void* pData, uint32_t data_size, uint32_t& userdata0, uint32_t& userdata1) const;

		// Returns the total number of images in the basis file (always 1 or more).
		// Note that the number of mipmap levels for each image may differ, and that images may have different resolutions.
		uint32_t get_total_images(const void* pData, uint32_t data_size) const;

		basis_tex_format get_basis_tex_format(const void* pData, uint32_t data_size) const;

		// Returns the number of mipmap levels in an image.
		uint32_t get_total_image_levels(const void* pData, uint32_t data_size, uint32_t image_index) const;

		// Returns basic information about an image. Note that orig_width/orig_height may not be a multiple of 4.
		bool get_image_level_desc(const void* pData, uint32_t data_size, uint32_t image_index, uint32_t level_index, uint32_t& orig_width, uint32_t& orig_height, uint32_t& total_blocks) const;

		// Returns information about the specified image.
		bool get_image_info(const void* pData, uint32_t data_size, basisu_image_info& image_info, uint32_t image_index) const;

		// Returns information about the specified image's mipmap level.
		bool get_image_level_info(const void* pData, uint32_t data_size, basisu_image_level_info& level_info, uint32_t image_index, uint32_t level_index) const;

		// Get a description of the basis file and low-level information about each slice.
		bool get_file_info(const void* pData, uint32_t data_size, basisu_file_info& file_info) const;
				
		// Retrieves key-value data from basis file. Key-value support was added to v2.20. No key/value ("extended") section: true, no entries.
		// False (and no entries) if the section is present but malformed (bad offset/size, signature, CRC-16 (unless crc_checking is false), entries,
		// or bytes after the last entry): such a file is invalid, and validate_header(), get_file_info() and start_transcoding() reject it.
		bool get_key_values(const void* pData, uint32_t data_size, key_value_vec& key_values, bool crc_checking = true) const;

		// XUASTC LDR and ASTC LDR files: sets deblocking_filter_index to the file's deblocking filter key-index value (BASISU_DEBLOCK_FILTER_ID_NAME), parsed
		// exactly like ktx2_transcoder::get_deblocking_filter_index(): 1 if the key's value is "1", else 0 (no key, or no key/value section); 0 for other
		// formats. Returns false (index 0) if the file is invalid: a bad header, or a key/value section that is present but malformed (see get_key_values();
		// start_transcoding() rejects such a file, as ktx2_transcoder::init() rejects a malformed KVD).
		bool get_deblocking_filter_index(const void* pData, uint32_t data_size, uint32_t& deblocking_filter_index) const;

		// XUASTC LDR and ASTC LDR files: returns true if transcode_image_level() to fmt with decode_flags applies the CPU deblocking filter. The same
		// predicate as ktx2_transcoder::will_deblock() and the transcoder itself: with neither deblocking flag the file's DeblockFilterID key decides (no key:
		// no deblocking; the key never deblocks a 4x4 file's native ASTC LDR 4x4 output, a passthrough: only cDecodeFlagsForceDeblockFiltering deblocks it),
		// then basis_will_deblock(). Doesn't need start_transcoding(). False for other formats and for invalid files (a bad header, or a malformed
		// key/value section: get_deblocking_filter_index() returns false), which can't be transcoded at all.
		bool will_deblock(const void* pData, uint32_t data_size, transcoder_texture_format fmt, uint32_t decode_flags) const;

		// start_transcoding() must be called before calling transcode_slice() or transcode_image_level().
		// For ETC1S files, this call decompresses the selector/endpoint codebooks, so ideally you would only call this once per .basis file (not each image/mipmap level).
		// If it fails, the transcoder isn't ready to transcode anything (including a file an earlier call succeeded on) until a later call succeeds.
		// It fails on a file whose key/value ("extended") section is present but malformed (any format; see get_key_values()), as KTX2 rejects a malformed KVD.
		bool start_transcoding(const void* pData, uint32_t data_size);

		bool stop_transcoding();

		// Returns true if start_transcoding() has been called.
		bool get_ready_to_transcode() const { return m_ready_to_transcode; }

		// transcode_image_level() decodes a single mipmap level from the .basis file to any of the supported output texture formats.
		// It'll first find the slice(s) to transcode, then call transcode_slice() one or two times to decode both the color and alpha texture data (or RG texture data from two slices for BC5).
		// If the .basis file doesn't have alpha slices, the output alpha blocks will be set to fully opaque (all 255's).
		// Currently, to decode to PVRTC1 the basis texture's dimensions in pixels must be a power of 2, due to PVRTC1 format requirements. 
		// output_blocks_buf_size_in_blocks_or_pixels should be at least the image level's total_blocks (num_blocks_x * num_blocks_y), or the total number of output pixels if fmt==cTFRGBA32 etc.
		// PVRTC1: pass the output buffer's real size. For levels smaller than 8x8 texels, a buffer of at least basis_compute_transcoded_image_size_in_bytes() / 8 blocks
		// gets the GL-sized 2x2 block minimum filled (see pvrtc1_4_tile_small_level()). After a successful PVRTC1 transcode, any part of the buffer past the
		// blocks written is zeroed.
		// output_row_pitch_in_blocks_or_pixels: Number of blocks or pixels per row. If 0, the transcoder uses the slice's num_blocks_x or orig_width (NOT num_blocks_x * 4). PVRTC1 (swizzled, so a row pitch can't be honored): must be 0 or the level's blocks per row, otherwise a caller error (previously ignored).
		// Block formats with a non-default pitch: the caller must provide a buffer covering the full padded layout ((num_dst_blocks_y - 1) * pitch + num_dst_blocks_x destination-format blocks).
		// A smaller buffer returns false before anything is written (one that covers the total blocks but not the padded layout is a caller error: asserts in Debug builds).
		// output_rows_in_pixels: Ignored unless fmt is uncompressed (cRGBA32, etc.). The total number of output rows in the output buffer. If 0, the transcoder assumes the slice's orig_height (NOT num_blocks_y * 4).
		// All formats: invalid output layouts return false (see their low-level transcode_slice()). Cropping isn't supported: the output must cover
		// the image's original dimensions (a larger row pitch / more rows are fine). Compressed formats
		// (except PVRTC1) need a row pitch >= the level's blocks per row; uncompressed formats need a row pitch >= the width and output_rows_in_pixels >= the height.
		// Notes: 
		// - basisu_transcoder_init() must have been called first to initialize the transcoder lookup tables before calling this function.
		// - This method assumes the output texture buffer is readable. In some cases to handle alpha, the transcoder will write temporary data to the output texture in
		// a first pass, which will be read in a second pass.
		// - channel0/channel1: as for ktx2_transcoder::transcode_image_level() (source RGBA channel 0-3 for BC4, BC5, EAC R11 and EAC RG11, or -1 = auto (the default); other values
		//   are a caller error for those targets). ETC1S (since basisu v3.0): 0-2 read the color slice, 3 the alpha slice (fails without alpha slices). Ignored for HDR.
		bool transcode_image_level(
			const void* pData, uint32_t data_size,
			uint32_t image_index, uint32_t level_index,
			void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
			transcoder_texture_format fmt,
			uint32_t decode_flags = 0, uint32_t output_row_pitch_in_blocks_or_pixels = 0, basisu_transcoder_state* pState = nullptr, uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1) const;

		// Finds the basis slice corresponding to the specified image/level/alpha params, or -1 if the slice can't be found.
		int find_slice(const void* pData, uint32_t data_size, uint32_t image_index, uint32_t level_index, bool alpha_data) const;

		// transcode_slice() decodes a single slice from the .basis file. It's a low-level API - most likely you want to use transcode_image_level().
		// This is a low-level API, and will be needed to be called multiple times to decode some texture formats (like BC3, BC5, or ETC2).
		// output_blocks_buf_size_in_blocks_or_pixels is used to make sure the output buffer is large enough.
		// output_blocks_buf_size_in_blocks_or_pixels should be at least the image level's total_blocks (num_blocks_x * num_blocks_y), or the total number of output pixels if fmt==cTFRGBA32.
		// PVRTC1: pass the output buffer's real size. For levels smaller than 8x8 texels, a buffer of at least basis_compute_transcoded_image_size_in_bytes() / 8 blocks
		// gets the GL-sized 2x2 block minimum filled (see pvrtc1_4_tile_small_level()), so up to that many blocks are written; the rest isn't touched.
		// output_block_stride_in_bytes: Number of bytes between each output block.
		// output_row_pitch_in_blocks_or_pixels: Number of blocks or pixels per row. If 0, the transcoder uses the slice's num_blocks_x or orig_width (NOT num_blocks_x * 4). PVRTC1 (swizzled, so a row pitch can't be honored): must be 0 or the level's blocks per row, otherwise a caller error (previously ignored).
		// Block formats with a non-default pitch: the caller must provide a buffer covering the full padded layout ((num_dst_blocks_y - 1) * pitch + num_dst_blocks_x destination-format blocks).
		// A smaller buffer returns false before anything is written (one that covers the total blocks but not the padded layout is a caller error: asserts in Debug builds).
		// output_rows_in_pixels: Ignored unless fmt is cRGBA32. The total number of output rows in the output buffer. If 0, the transcoder assumes the slice's orig_height (NOT num_blocks_y * 4).
		// All formats: invalid output layouts return false (see their low-level transcode_slice() for the requirements).
		// Notes:
		// - basisu_transcoder_init() must have been called first to initialize the transcoder lookup tables before calling this function.
		bool transcode_slice(const void* pData, uint32_t data_size, uint32_t slice_index,
			void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
			block_format fmt, uint32_t output_block_stride_in_bytes, uint32_t decode_flags = 0, uint32_t output_row_pitch_in_blocks_or_pixels = 0, basisu_transcoder_state* pState = nullptr, void* pAlpha_blocks = nullptr,
			uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1) const;

		static void write_opaque_alpha_blocks(
			uint32_t num_blocks_x, uint32_t num_blocks_y,
			void* pOutput_blocks, block_format fmt,
			uint32_t block_stride_in_bytes, uint32_t output_row_pitch_in_blocks_or_pixels);

		void set_global_codebooks(const basisu_lowlevel_etc1s_transcoder* pGlobal_codebook) { m_lowlevel_etc1s_decoder.set_global_codebooks(pGlobal_codebook); }
		const basisu_lowlevel_etc1s_transcoder* get_global_codebooks() const { return m_lowlevel_etc1s_decoder.get_global_codebooks(); }

		const basisu_lowlevel_etc1s_transcoder& get_lowlevel_etc1s_decoder() const { return m_lowlevel_etc1s_decoder; }
		basisu_lowlevel_etc1s_transcoder& get_lowlevel_etc1s_decoder() { return m_lowlevel_etc1s_decoder; }

		const basisu_lowlevel_uastc_ldr_4x4_transcoder& get_lowlevel_uastc_decoder() const { return m_lowlevel_uastc_ldr_4x4_decoder; }
		basisu_lowlevel_uastc_ldr_4x4_transcoder& get_lowlevel_uastc_decoder() { return m_lowlevel_uastc_ldr_4x4_decoder; }

	private:
		mutable basisu_lowlevel_etc1s_transcoder m_lowlevel_etc1s_decoder;
		mutable basisu_lowlevel_uastc_ldr_4x4_transcoder m_lowlevel_uastc_ldr_4x4_decoder;
		mutable basisu_lowlevel_xuastc_ldr_transcoder m_lowlevel_xuastc_ldr_decoder;
		mutable basisu_lowlevel_xubc7_transcoder m_lowlevel_xubc7_decoder;
		mutable basisu_lowlevel_uastc_hdr_4x4_transcoder m_lowlevel_uastc_4x4_hdr_decoder;
		mutable basisu_lowlevel_astc_hdr_6x6_transcoder m_lowlevel_astc_6x6_hdr_decoder;
		mutable basisu_lowlevel_uastc_hdr_6x6_intermediate_transcoder m_lowlevel_astc_6x6_hdr_intermediate_decoder;

		bool m_ready_to_transcode;

		// The DeblockFilterID key of the file passed to the last successful start_transcoding() (get_deblocking_filter_index()).
		uint32_t m_deblocking_filter_index;

		int find_first_slice_index(const void* pData, uint32_t data_size, uint32_t image_index, uint32_t level_index) const;

		bool validate_header_quick(const void* pData, uint32_t data_size) const;

		// The one key/value section parser (see the .cpp): pKey_values == nullptr only checks the section (no allocations).
		bool parse_key_values(const void* pData, uint32_t data_size, key_value_vec* pKey_values, bool crc_checking) const;
	};

	// basisu_transcoder_init(bool use_simd_if_available) MUST be called before a .basis/KTX2 file can be transcoded.
	//
	// IMPORTANT: The zero-argument basisu_transcoder_init() overload (and any default argument) was deliberately
	// removed on purpose — do NOT re-add it. Every caller/developer is forced at compile time to explicitly choose
	// whether to permit optional SIMD code paths (SSE 4.1, WASM SIMD, or ARM64 NEON).
	//
	// use_simd_if_available is ONLY a hint/permission, NOT a requirement:
	// - If true (recommended): permits the transcoder to use its compiled-in SIMD backend if supported on this
	//   platform/CPU (checked via basisu_transcoder_is_simd_available()). Passing true when SIMD was not compiled in
	//   or is not supported by the current CPU is NOT an error or warning — initialization completes cleanly and
	//   falls back to plain C++ scalar code paths.
	// - If false: strictly disables ALL optional transcoder SIMD code paths (SSE 4.1, WASM SIMD, AND ARM64 NEON);
	//   the transcoder uses plain C++ scalar fallbacks everywhere, basisu_transcoder_is_simd_enabled() returns false,
	//   and basisu_transcoder_get_simd_kind() returns "none".
	//
	// Typical usage: basisu_transcoder_init(true) (or basisu_transcoder_init(false) to force scalar).
	// Only the first call to basisu_transcoder_init() has any effect (basisu_encoder_init() also calls it).
	// Assumes default IEEE-754 round-to-nearest-even (FE_TONEAREST) rounding mode; non-default rounding modes are unsupported.
	//
	// See the "Transcoder SIMD Control" header comment above for compile-time flags (-msse4.1 baseline,
	// -ffp-contract=off on FMA targets, and -mfpmath=sse on 32-bit x86) and scalar/SIMD parity rules.
	void basisu_transcoder_init(bool use_simd_if_available);

	// Returns true if basisu_transcoder_init() has completed. Safe to call at any time (before or after init).
	bool basisu_transcoder_is_initialized();

	// Global constructor sanity check (a workaround for WASI hosts that don't run C++ global constructors): returns true if the transcoder's C++
	// global constructors (dynamic initializers) have run. Always true in native builds. False if e.g. a WASI command module's exports are called
	// without running _start: such a module must be built as a reactor (-mexec-model=reactor) and the host must call _initialize once first.
	bool basisu_transcoder_global_ctors_were_called();

	// Bitmask flags returned by basisu_fp_semantics_check().
	enum basisu_fp_problem_flags : uint32_t
	{
		cFPProblemReassociation = 1u << 0, // (1 + 2^70) - 2^70 != 0 (-fassociative-math / -ffast-math)
		cFPProblemNoNaNs        = 1u << 1, // quiet NaN / Inf checks broken (-ffinite-math-only / -ffast-math / /fp:fast)
		cFPProblemFastMathMacro = 1u << 2, // compiler announced fast/unsafe FP via predefined macro
		cFPProblemSignedZero    = 1u << 3, // (-0.0f) + (+0.0f) != +0.0f (-fno-signed-zeros / -ffast-math / /fp:fast)
		cFPProblemReciprocal    = 1u << 4, // 41.0f / 41.0f != 1.0f or 1.0f / 3.0f != 0x3eaaaaabU (-freciprocal-math / -mrecip)
		cFPProblemFtzDaz        = 1u << 5, // subnormals flushed to zero at runtime (crtfastmath.o or MXCSR/FPCR FTZ/DAZ)
		cFPProblemFPContraction = 1u << 6, // a*b+c contracted to FMA (only checked when BASISU_DETECT_FP_CONTRACTION != 0)
		cFPProblemRoundingMode  = 1u << 7  // non-default IEEE-754 rounding mode active (expected FE_TONEAREST)
	};

	// Floating point semantics sanity check: returns 0 if basisu_transcoder.cpp's floating point code behaves like strict IEEE-754 math,
	// otherwise a nonzero bitmask of basisu_fp_problem_flags. basisu_transcoder_init() calls it once and prints a stderr warning
	// (if only FMA contraction is active; silence with -DBASISU_DETECT_FP_CONTRACTION=0) or error (if fast-math / FTZ-DAZ /
	// non-default rounding mode is active) while continuing execution. Quiet (zero output) on compliant builds.
	uint32_t basisu_fp_semantics_check();

	// Pure capability query: returns true if an optional transcoder SIMD backend was compiled in AND is supported on this platform/CPU:
	// - x86/x64 (BASISD_SUPPORT_SSE=1): CPU supports SSE through SSE 4.1 (checked via CPUID).
	// - Emscripten WASM SIMD (BASISD_SUPPORT_SSE=1 with -msimd128): always true.
	// - Little-endian AArch64 (BASISD_SUPPORT_NEON=1, not ARM64EC): always true (AdvSIMD/NEON is mandatory on AArch64).
	// Otherwise returns false.
	// Safe to call at any time, any number of times — BOTH before and after basisu_transcoder_init() — and unaffected by
	// whether basisu_transcoder_init(false) disabled SIMD at runtime (use basisu_transcoder_is_simd_enabled() to query active state).
	bool basisu_transcoder_is_simd_available();

	// Returns true if basisu_transcoder_init() has run AND an optional transcoder SIMD backend (SSE 4.1, WASM SIMD, or ARM64 NEON)
	// is actively enabled. Returns false before basisu_transcoder_init(), or if basisu_transcoder_init(false) disabled SIMD, or if
	// no supported SIMD backend is available. Safe to call from any thread after init.
	bool basisu_transcoder_is_simd_enabled();

	// Returns the active transcoder SIMD backend: "SSE 4.1", "WASM SIMD", "NEON", or "none".
	// Returns "none" before basisu_transcoder_init(), when basisu_transcoder_init(false) disabled SIMD, or when no supported SIMD
	// backend is available. Never returns null. Safe to call from any thread after init.
	const char* basisu_transcoder_get_simd_kind();

	// XUASTC LDR, XUBC7, plain ASTC LDR, UASTC LDR 4x4 and ETC1S HQ chroma filter opt-in threaded transcoding (see transcoder_job_pool): mipmap levels with <= this many source blocks (blocks_x * blocks_y) are always transcoded
	// single threaded, because they're obviously too small to be worth any tasks. To override it, define it when compiling basisu_transcoder.cpp (e.g. on the command line).
	// This may later become a runtime global API that the application can configure.
#ifndef BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS
	#define BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS 64
#endif

	// XUASTC LDR opt-in threaded deblocking: the minimum number of deblocking filter blocks per job pool task (each task filters a band of filter block rows).
	// Levels that would have fewer than 2 bands are filtered serially. To override it, define it when compiling basisu_transcoder.cpp (e.g. on the command line).
	// This may later become a runtime global API that the application can configure.
#ifndef BASISU_XUASTC_LDR_MIN_DEBLOCK_BLOCKS_PER_BAND
	#define BASISU_XUASTC_LDR_MIN_DEBLOCK_BLOCKS_PER_BAND 256
#endif

	// Plain ASTC LDR (4x4-12x12) opt-in threaded transcoding to non-ASTC targets: the minimum number of SOURCE ASTC blocks used to size each job pool task's
	// band (each task unpacks, decodes and transcodes a band of whole source block rows; the last band may be smaller). Levels that would have fewer than 2 bands
	// are transcoded serially. To override it, define it when compiling basisu_transcoder.cpp (e.g. on the command line). This may later become a runtime global
	// API that the application can configure. Threaded levels use somewhat more memory than serial (non-4x4 source blocks: one row buffer per running band
	// instead of one in total), and running out of memory on the threaded path fails the transcode (no serial fallback).
	// Measured (Release, 16-core/32-thread x64, runs pinned to 12 logical CPUs, so the 16-thread runs were oversubscribed; basisu job_pool; 6 alternating rounds
	// x 3 runs, mean of the fastest 80%): 2048x2048 and 4096x4096 4x4, 8x6, 10x5 and 12x12 levels to BC7/ETC1/RGBA32/PVRTC1 run x1.96 / x3.69 / x6.72 / x9.09
	// faster (geomean) with 2 / 4 / 8 / 16 threads at 512, within 0.5% of the best value tried (64-1024). With 64, 128 or 256, some small levels were 5-20%
	// SLOWER than serial (e.g. 128x128 8x6/10x5, ~340-350 source blocks, to RGBA32/PVRTC1, the cheapest targets); with 512 and 1024 none were (all mip levels
	// of 65-4096 source blocks, every thread count).
#ifndef BASISU_ASTC_LDR_MIN_DECODE_BLOCKS_PER_BAND
	#define BASISU_ASTC_LDR_MIN_DECODE_BLOCKS_PER_BAND 512
#endif

	// UASTC LDR 4x4 opt-in threaded transcoding (every target except PVRTC1): the minimum number of UASTC blocks used to size each job pool task's band (each
	// task transcodes a band of whole block rows; the last band may be smaller). Levels that would have fewer than 2 bands are transcoded serially. UASTC blocks
	// are much cheaper to transcode than plain ASTC blocks, so this is larger than BASISU_ASTC_LDR_MIN_DECODE_BLOCKS_PER_BAND. To override it, define it when
	// compiling basisu_transcoder.cpp (e.g. on the command line). This may later become a runtime global API that the application can configure. Threading
	// only needs one status byte per band; running out of memory on the threaded path fails the transcode (no serial fallback).
	// Measured (Release, 16-core/32-thread x64, runs pinned to 12 logical CPUs, so the 16-thread runs were oversubscribed; basisu job_pool; 6 alternating rounds,
	// mean of the fastest 80%): 2048x2048 and 4096x4096 levels to BC7/ASTC 4x4/ETC1/ETC2/BC1 (+HQ)/BC3/BC5/EAC RG11/RGBA32 run x1.97 / x3.88 / x7.38 / x10.0
	// faster (geomean) with 2 / 4 / 8 / 16 threads at 2048, within 1% of the best value tried (512-8192; 8192: 2-4% slower). With 512, small levels were up
	// to 60% SLOWER than serial (128x128, 1024 blocks in 2 bands, to RGBA32/ASTC 4x4, the cheapest targets); with 2048 no level of 65-16384 blocks was slower
	// (every thread count; the largest ratio was 1.015). 1024 showed no threading slowdown either, but leaves less margin. A KTX2 level's Zstd decompression
	// stays serial (e.g. ~19 ms of a 4096x4096 level's first transcode).
#ifndef BASISU_UASTC_LDR_MIN_BLOCKS_PER_BAND
	#define BASISU_UASTC_LDR_MIN_BLOCKS_PER_BAND 2048
#endif

	// UASTC HDR 4x4, standard ASTC HDR 4x4-12x12 (KTX2) and ASTC HDR 6x6 opt-in threaded transcoding (BC6H, RGB_9E5, RGBA_HALF and RGB_HALF output; the ASTC HDR copy
	// stays single threaded): the minimum number of source blocks used to size each job pool task's band of whole source block rows (~4 bands per thread, the
	// same split as UASTC LDR 4x4's, KEEP IN SYNC). BASISU_UASTC_HDR_4X4_MIN_BLOCKS_PER_BAND: UASTC HDR 4x4 and standard ASTC HDR 4x4;
	// BASISU_ASTC_HDR_6X6_MIN_BLOCKS_PER_BAND: ASTC HDR 6x6; BASISU_ASTC_HDR_WXH_SMALL_MIN_BLOCKS_PER_BAND: standard ASTC HDR blocks of fewer than 32 texels
	// (5x4, 5x5, 6x5); BASISU_ASTC_HDR_WXH_MIN_BLOCKS_PER_BAND: the other standard ASTC HDR sizes (8x5-12x12). BC6H rounds each band
	// up to a multiple of 4/gcd(H,4) source block rows (H: the source block height; 6x6 2, since it encodes 2x2 groups of source blocks; 5 rows 4), so bands
	// hold whole BC6H block rows.
	// Levels that would have fewer than 2 bands are transcoded serially. To override them, define them when compiling basisu_transcoder.cpp (e.g. on the
	// command line). The output is byte-identical to a single threaded transcode. A KTX2 level's Zstd decompression stays serial.
	// Measured (Release; a synthetic 2048x2048 HDR image with its full mip chain, every threaded target and BC6H also with cDecodeFlagsHighQuality from 6x6,
	// pools of 2/4/7 threads, medians of 15 alternating serial/threaded runs, minimums 0-8192): Ryzen 9 9950X (Zen 5) under WSL2, gcc -O3, pinned to 7 logical
	// CPUs, and Apple M1 (4P+4E), Apple clang -O3. Large levels ran ~1.9x / ~3.8x / ~4.4-6.3x faster with 2 / 4 / 7 threads (both formats, both machines).
	// UASTC HDR 4x4 (cheap per block, e.g. ~115 us for a 128x128 level to BC6H on the 9950X): with 512 or less, the 128x128 level (1024 blocks, 2 bands) got
	// SLOWER than serial to BC6H on the 9950X (0.86-0.95x); with 1024 no threaded level was slower there (worst 1.55x), and the M1 was fine down to 256 (worst
	// 1.45x). 2048 (the UASTC LDR 4x4 value) doubles that margin: worst threaded level 1.50x (9950X) / 1.79x (M1). ASTC HDR 6x6 (a 6x6 decode per block, plus
	// a BC6H encode for BC6H): with 0 the 64x64 levels got slower on the 9950X (0.17-0.5x); 256 had no slower level (worst 1.26x, 128x128), and the M1 never got
	// slower even with 0. 512 (plain ASTC LDR's value) leaves margin: worst 1.59x (9950X).
#ifndef BASISU_UASTC_HDR_4X4_MIN_BLOCKS_PER_BAND
	#define BASISU_UASTC_HDR_4X4_MIN_BLOCKS_PER_BAND 2048
#endif
#ifndef BASISU_ASTC_HDR_6X6_MIN_BLOCKS_PER_BAND
	#define BASISU_ASTC_HDR_6X6_MIN_BLOCKS_PER_BAND 512
#endif
	// Standard ASTC HDR 5x4-12x12 (KTX2): the band minimum is chosen by block size, because the per block work grows with the texel count.
	// Measured (2026-11-13) in two runs on the same otherwise idle Ryzen 9 9950X (WSL2, gcc 13.3 -O3 -DNDEBUG, a mutex/condition variable std::thread
	// pool; level 0 of astcenc 5.7.1 -cH -medium encodes of memorial.exr tiled to 64x64 ... 1024x1024; BC6H, BC6H HQ and RGBA_HALF; medians of 3
	// repeats): 5x4, 6x5, 8x8, 10x10 and 12x12 with minimums 128/256/512/1024/2048 and pools of 2/4/8/16 threads, then 6x5, 8x5, 8x6, 10x5, 10x6, 8x8,
	// 10x8 and 12x10 with 128/192/256/512 and pools of 4 and 16 threads. (5x5 wasn't measured: it shares the small-block rule by texel count.)
	// With 512, 8x8 and larger blocks were up to ~3x slower than with 128 (12x12 256x256 to BC6H, 16 threads: 512 left it serial at 3.07 ms, 128 ran
	// it in 0.91 ms), and 128 was the best value tried for every block size from 8x5 (40 texels) to 12x12 (geometric mean over the image sizes and
	// targets within 1-8% of the per-case best; 256: 12-38%). Its worst case: 12x10 128x128 (11x13 blocks, 2 uneven bands of 12 + 1 block rows) to
	// RGBA_HALF ran 1.1x slower than serial with 16 threads (0.23 vs 0.21 ms) and 1.15x with 4. Blocks under 32 texels (5x4, 5x5, 6x5): with 128,
	// 64x64 levels (143-208 blocks, 2 bands) got up to 1.8x SLOWER than serial (e.g. 6x5 to BC6H, 16 threads: 0.141 vs 0.112 ms); with 256 no level
	// was more than 2% slower than serial, and its geometric mean was within 5-15% of the per-case best. With these values every level of 64x64 or
	// smaller is transcoded serially.
#ifndef BASISU_ASTC_HDR_WXH_MIN_BLOCKS_PER_BAND
	#define BASISU_ASTC_HDR_WXH_MIN_BLOCKS_PER_BAND 128
#endif
#ifndef BASISU_ASTC_HDR_WXH_SMALL_MIN_BLOCKS_PER_BAND
	#define BASISU_ASTC_HDR_WXH_SMALL_MIN_BLOCKS_PER_BAND 256
#endif

	// hdr_image_transcoder opt-in threading, a simple heuristic for every format: levels of fewer than BASISU_HDR_IMAGE_MIN_THREADED_BLOCKS 4x4 blocks are
	// encoded serially, the others in bands of whole block rows, ~4 per thread, sized from a minimum of BASISU_HDR_IMAGE_MIN_BLOCKS_PER_BAND blocks (the last
	// band may be smaller). Levels of BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS blocks or fewer, or that give fewer than 2 bands, are always serial.
	// To override them, define them when compiling basisu_transcoder.cpp. Measured 2026-12-13 (gcc 15 -O3, basisu's job_pool, Ryzen 9
	// 9950X and Core Ultra 7 270K Plus, 36x36-512x512 levels): no threaded level was slower than serial. Bands of 256-512 blocks were, up to 4.8x on the 270K
	// Plus: the few, big bands wait for workers that were asleep.
#ifndef BASISU_HDR_IMAGE_MIN_THREADED_BLOCKS
	#define BASISU_HDR_IMAGE_MIN_THREADED_BLOCKS 1024
#endif
#ifndef BASISU_HDR_IMAGE_MIN_BLOCKS_PER_BAND
	#define BASISU_HDR_IMAGE_MIN_BLOCKS_PER_BAND 64
#endif

	// DDS and KTX2 BC6H -> ASTC HDR 4x4 opt-in threading (cDecodeFlagsAllowJobPool), the same simple heuristic as hdr_image_transcoder's above:
	// levels of fewer than BASISU_BC6H_TO_ASTC_HDR_MIN_THREADED_BLOCKS 4x4 blocks are transcoded serially, the others in bands of whole block rows,
	// ~4 per thread, sized from a minimum of BASISU_BC6H_TO_ASTC_HDR_MIN_BLOCKS_PER_BAND blocks (the last band may be smaller). Levels of
	// BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS blocks or fewer, or that give fewer than 2 bands, are always serial. To override them,
	// define them when compiling basisu_transcoder.cpp.
#ifndef BASISU_BC6H_TO_ASTC_HDR_MIN_THREADED_BLOCKS
	#define BASISU_BC6H_TO_ASTC_HDR_MIN_THREADED_BLOCKS 1024
#endif
#ifndef BASISU_BC6H_TO_ASTC_HDR_MIN_BLOCKS_PER_BAND
	#define BASISU_BC6H_TO_ASTC_HDR_MIN_BLOCKS_PER_BAND 64
#endif

	// ETC1S cDecodeFlagsETC1SHighQualityChromaFiltering chroma filter post-pass, opt-in threading (BC7, BC1, BC3's color half, opaque ASTC LDR 4x4, ETC2 RGBA's color half, ETC2
	// RGB and RGBA32/RGB32): the minimum number of 4x4 blocks used to size each job pool task's band (each task filters a band of whole block rows of the already
	// fully decoded slice; the last band may be smaller). Levels that would have fewer than 2 bands are filtered serially. To override it, define it when
	// compiling basisu_transcoder.cpp (e.g. on the command line). This may later become a runtime global API that the application can configure.
	// The banding is the same as UASTC LDR 4x4's (~4 bands per thread, KEEP IN SYNC), and the default equals the XUASTC LDR banded 4x4 encode's 1024 blocks
	// per band (the post-pass is a per-block 4x4 re-encode too). Measured (gcc -O3, Ryzen 9 9950X 16-core/32-thread, WSL2, a mutex/condition variable
	// std::thread pool; medians of 61 runs; the mips of a 2048x2048 kodim mosaic, to BC7/BC1/BC3/ASTC 4x4/ETC2 RGBA/RGBA32): with 256 or 512, small levels
	// got SLOWER than serial (RGBA32, the cheapest re-encode: 128x128 at 0.64-0.99x, 256x256 with 8-16 threads at 0.65-1.03x); with 1024 no level was
	// slower (128x128 = 1024 blocks is serial; 256x256 gets 4 bands and runs 1.15-2.35x faster), and 1024x1024 and larger levels were within ~15% of the
	// best value tried (256-2048) at every thread count. With 2048, 256x256 gets only 2 bands (1.08-1.6x).
#ifndef BASISU_ETC1S_CHROMA_FILTER_MIN_BLOCKS_PER_BAND
	#define BASISU_ETC1S_CHROMA_FILTER_MIN_BLOCKS_PER_BAND 1024
#endif

	// basisu_rt_encode_image() / basisu_rt_encode_image_etc1_rgb_a() opt-in threading (rt_encode_params::m_allow_job_pool), the same simple heuristic as
	// hdr_image_transcoder's above: images of fewer than BASISU_RT_ENCODE_MIN_THREADED_BLOCKS 4x4 blocks are encoded serially, the others in bands of whole
	// block rows, ~4 per thread, sized from a minimum of BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND blocks (the last band may be smaller). Images of
	// BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS blocks or fewer, or that give fewer than 2 bands, are always serial. To override them, define them when
	// compiling basisu_transcoder.cpp. Measured 2026-12-13 (gcc 15 -O3, basisu's job_pool with 8 and all threads, Ryzen 9 9950X and Core Ultra 7 270K Plus,
	// 64x64-4096x4096 images to BC7/BC1/ETC2 RGBA/ASTC 4x4): no threaded image was slower than serial. With the old 1024-block bands, images of 1089-3750 blocks
	// were, up to 2.9x: the few, big bands wait for workers that were asleep.
#ifndef BASISU_RT_ENCODE_MIN_THREADED_BLOCKS
	#define BASISU_RT_ENCODE_MIN_THREADED_BLOCKS 1024
#endif
#ifndef BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND
	#define BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND 64
#endif

	// XUASTC LDR opt-in threaded transcoding of striped Zstd-profile levels: the minimum decompressed size (bytes, the Zstd frame's content size) of a Zstd
	// side stream that gets its own job pool task in the level's parallel Zstd decompression phase; smaller streams are decompressed on the calling thread
	// (reusing one ZSTD_DCtx) while the pool runs the others. 0 = every non-empty stream; 2048 (default) batches tiny side streams inline without hurting
	// 512^2-2048^2 parallelism (measured across M6 and 9950X, 4-8 threads; >=16384 regresses 512^2/1024^2); 0xFFFFFFFF = none (serial Zstd phase).
	// To override it, define it when compiling basisu_transcoder.cpp (e.g. on the command line).
#ifndef BASISU_XUASTC_LDR_MIN_PARALLEL_ZSTD_FRAME_BYTES
	#define BASISU_XUASTC_LDR_MIN_PARALLEL_ZSTD_FRAME_BYTES 2048
#endif

	// XUBC7 opt-in threaded transcoding: the minimum decompressed size (bytes) of a Zstd blob that gets its own job pool task in the level's parallel Zstd
	// decompression phase (xbc7::image_unpacker::init()); smaller blobs are decompressed on the calling thread (reusing one ZSTD_DCtx) while the pool runs the
	// others. 0 = every Zstd blob; 32768 (default) keeps <=256^2 inline (avoiding task-dispatch overhead and the 16 KB single-big-blob cliff on 256^2 Q70) while
	// parallelizing 512^2-2048^2 (cutting 512^2 Q100 transcode time by 7-23% across Apple M6 and Ryzen 9 9950X, 4-8 threads); 0xFFFFFFFF = none (serial Zstd phase).
	// To override it, define it when compiling basisu_transcoder.cpp (e.g. on the command line).
#ifndef BASISU_XUBC7_MIN_PARALLEL_ZSTD_BLOB_BYTES
	#define BASISU_XUBC7_MIN_PARALLEL_ZSTD_BLOB_BYTES 32768
#endif

	// XUASTC LDR model priming self-check (default 1, enabled during development). The first model priming in a process (encoder or decoder) primes a complete
	// model set, hashes its coding state and compares it to a golden hash, so a compiler, platform or FP mode that primed the arith models differently (they
	// must be bit-identical everywhere) is caught in every build type. On a mismatch priming fails closed: the encoder fails instead of writing primed
	// models, the decoder rejects primed levels, and Debug builds also assert. The failure is printed to stderr unconditionally (not only in devel builds):
	// it's a build defect that must be loud. It costs ~0.04-0.15 ms once per process natively (~0.2-0.4 ms in WASM) and a few KB of code. It may be disabled
	// (0) for release builds later: then no self-check code is compiled in and priming always proceeds. To change it, define it when compiling
	// basisu_transcoder.cpp and the encoder.
#ifndef BASISU_XUASTC_LDR_PRIMING_SELF_CHECK
	#define BASISU_XUASTC_LDR_PRIMING_SELF_CHECK 1
#endif

	// Application-implemented job pool for opt-in multithreaded transcoding.
	//
	// Opt-in: a call uses the pool only if a global pool is set via basisu_transcoder_set_job_pool() AND
	// the caller opts in via cDecodeFlagsAllowJobPool (or rt_encode_params::m_allow_job_pool for
	// basisu_rt_encode_image*()). Otherwise execution is single threaded (the default). Threaded output is
	// byte-identical to single threaded output (given matching FP environments; see below).
	//
	// Threaded paths (large levels only; levels <= BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS and
	// other formats, including UASTC HDR 6x6i, stay single threaded): XUASTC LDR, XUBC7, plain ASTC LDR,
	// UASTC LDR 4x4 (except PVRTC1), ETC1S with cDecodeFlagsETC1SHighQualityChromaFiltering (filter pass),
	// UASTC/ASTC HDR (to BC6H/RGB_9E5/RGBA_HALF/RGB_HALF), DDS/KTX2 BC6H->ASTC HDR 4x4,
	// basisu_rt_encode_image*(), image_transcoder (decode/encode; never init()/get_image_info()), and
	// hdr_image_transcoder. For per-format splitting, thresholds, and a reference pool implementation, see
	// the BASISU_*_MIN_* macros above and wiki: Transcoder-Module-Definitions-and-Classes.md
	// ("Opt-in Multithreaded Transcoding: the Job Pool").
	//
	// Contract:
	// - Groups & lifecycle: each transcode uses only its own group (begin_group() -> queue_task() ->
	//   wait_group()). job_group_handle is opaque (any value, including nullptr, is valid). For every
	//   begin_group(), the transcoder calls wait_group(h) exactly once -- including for empty groups and on
	//   every error path -- and never reuses h afterward (pools may free per-group state in wait_group()).
	//   wait_group() on an empty group must return immediately. The transcoder never returns with tasks
	//   still outstanding.
	// - Execution & wait guarantee: queue_task() cannot fail and must run pTask(pData, task_index) exactly
	//   once. task_index is opaque; pData stays valid until the task completes. Tasks may execute in ANY
	//   order and by any strategy: parallel or serial, async (starting before or after queue_task()
	//   returns), inline in queue_task(), on workers, or stolen on the wait_group() thread (e.g. LIFO,
	//   including other groups' tasks); a purely serial pool is valid. The ONLY guarantee required: when
	//   wait_group(h) returns, every task queued into h has completed (over-waiting on the whole pool is
	//   allowed). Tasks never wait on other tasks, have no ordering dependencies, and do not assume a
	//   worker thread.
	// - Threads & FP environment: get_total_threads() must return >= 1, INCLUDING the calling thread (it
	//   is a hint: returning 1 disables queueing). Pool threads must use the same (default) floating-point
	//   environment as calling threads (e.g. x87 precision control on 32-bit x86, SSE FTZ/DAZ) so float
	//   banded work stays byte-identical to serial output.
	// - Concurrency & nesting: pool methods may be called concurrently from different threads for distinct
	//   groups (concurrent opt-in transcodes are allowed). NEVER opt in (cDecodeFlagsAllowJobPool /
	//   m_allow_job_pool) from inside a task running on the same pool. Note: the encoder library's
	//   basisu::transcoder_job_pool_adapter is internal-only and does NOT support concurrent opt-in
	//   transcodes; write your own subclass.
	// - Exceptions: neither transcoder tasks nor any pool method may throw.
	// - Global pool: see basisu_transcoder_set_job_pool() below (must happen-before opt-in calls and stay
	//   unchanged and alive while any opt-in call is in flight).
	// - Callbacks: when threading is used, astc_ldr_t::xuastc_decomp_image_block_callback_ptr may be called
	//   concurrently for disjoint (bx, by) blocks (must be thread-safe and write only its own block). The
	//   init callback runs once, serially, before any block callback.
	class transcoder_job_pool
	{
	public:
		typedef void* job_group_handle;
		typedef void (*job_task_func_ptr)(void* pData, uint32_t task_index);

		virtual ~transcoder_job_pool() { }

		virtual uint32_t get_total_threads() const = 0; // Total threads running tasks, including caller (>= 1; 1 = serial).
		virtual job_group_handle begin_group() = 0;     // Starts a task group; returned handle is opaque (nullptr ok).
		virtual void queue_task(job_group_handle h, job_task_func_ptr pTask, void* pData, uint32_t task_index) = 0; // Cannot fail/throw; runs pTask(pData, task_index) once.
		virtual void wait_group(job_group_handle h) = 0; // Returns once all tasks queued into h have completed (immediate if empty).
	};

	// Sets the global job pool for opt-in transcodes (nullptr = none, default).
	// NOT thread-safe: never call concurrently with itself or while any opt-in transcode
	// (cDecodeFlagsAllowJobPool or rt_encode_params::m_allow_job_pool) is in flight on any thread (only
	// opt-in calls read it, possibly multiple times per call). Set before opt-in transcodes (happens-before)
	// and clear to nullptr after all have completed, before destroying the pool.
	void basisu_transcoder_set_job_pool(transcoder_job_pool* pPool);
	// Returns the global job pool set by basisu_transcoder_set_job_pool(), or nullptr.
	transcoder_job_pool* basisu_transcoder_get_job_pool();
		
	enum debug_flags_t
	{
		cDebugFlagVisCRs = 1,
		cDebugFlagVisBC1Sels = 2,
		cDebugFlagVisBC1Endpoints = 4
	};
	uint32_t get_debug_flags();
	void set_debug_flags(uint32_t f);

	// Information about a single 2D texture "image" in a KTX2 file (also used by the DDS transcoder).
	struct ktx2_image_level_info
	{
		// The mipmap level index (0=largest), texture array layer index, and cubemap face index of the image.
		uint32_t m_level_index;
		uint32_t m_layer_index;
		uint32_t m_face_index;

		// The image's ACTUAL (or the original source image's) width/height in pixels, which may not be divisible by the block size (4-12 pixels).
		uint32_t m_orig_width;
		uint32_t m_orig_height;

		// The image's physical width/height, which will always be divisible by the format's block size (4-12 pixels).
		uint32_t m_width;
		uint32_t m_height;

		// The texture's dimensions in 4x4-12x12 texel blocks.
		uint32_t m_num_blocks_x;
		uint32_t m_num_blocks_y;

		// The format's block width/height (4-12).
		uint32_t m_block_width;
		uint32_t m_block_height;

		// The total number of blocks
		uint32_t m_total_blocks;

		// true if the file has alpha data (the file-level flag: KTX2 DFD, or DDS format; the same for every level/layer/face)
		bool m_alpha_flag;

		// true if the image is an I-Frame. Non-ETC1S KTX2 videos report true for every frame (independent frames), while ETC1S reports true for I-frames and false for P-frames (valid after start_transcoding()).
		bool m_iframe_flag;
	};

	// ------------------------------------------------------------------------------------------------------
	// Optional .KTX2 file format support
	// KTX2 reading optionally requires miniz or Zstd decompressors for supercompressed UASTC files.
	// ------------------------------------------------------------------------------------------------------

	// The exact byte size of one 2D image (one layer of one face) of KTX2 mip level level_index, and of the whole level (all layers and faces), as
	// KTX 2.0 section 3.9.7 (levels[p].byteLength / uncompressedByteLength) and section 2's levelImages structure define it: num_blocks_x =
	// max(1, ceil(floor(width / 2^p) / block_width)), the same for y, times bytes_per_block; rows are tightly packed (no row padding). For an
	// uncompressed format pass a 1x1 block and the texel size in bytes. Only 2D levels: 3D textures (pixelDepth > 0) aren't supported, so
	// there are no z slices. layer_count is the header's layerCount (0, not an array, counts as 1 layer); face_count is 1 or 6.
	// min_blocks: the format's minimum block grid in x and y, 1 for every format except PVRTC1 (2: the "extra restrictions" of the Khronos Data
	// Format Specification's PVRTC chapter that section 3.9.7 points to; KTX-Software's minBlocksX/Y, and what basisu_pack writes).
	// 64-bit math with overflow checks. Returns false (sizes 0) for a zero dimension, block size, byte count, face count or min_blocks,
	// level_index >= 32, or an overflow. Used by ktx2_transcoder::init() and basisu_unpack's KTX2 reader, so both check level sizes the same way.
	bool ktx2_get_level_data_size(uint32_t width, uint32_t height, uint32_t layer_count, uint32_t face_count, uint32_t level_index,
		uint32_t block_width, uint32_t block_height, uint32_t bytes_per_block, uint32_t min_blocks, uint64_t& image_size_in_bytes, uint64_t& level_size_in_bytes);

#if BASISD_SUPPORT_KTX2
#pragma pack(push)
#pragma pack(1)
	struct ktx2_header
	{
		uint8_t m_identifier[12];
		basisu::packed_uint<4> m_vk_format;
		basisu::packed_uint<4> m_type_size;
		basisu::packed_uint<4> m_pixel_width;
		basisu::packed_uint<4> m_pixel_height;
		basisu::packed_uint<4> m_pixel_depth;
		basisu::packed_uint<4> m_layer_count;
		basisu::packed_uint<4> m_face_count;
		basisu::packed_uint<4> m_level_count;
		basisu::packed_uint<4> m_supercompression_scheme;
		basisu::packed_uint<4> m_dfd_byte_offset;
		basisu::packed_uint<4> m_dfd_byte_length;
		basisu::packed_uint<4> m_kvd_byte_offset;
		basisu::packed_uint<4> m_kvd_byte_length;
		basisu::packed_uint<8> m_sgd_byte_offset;
		basisu::packed_uint<8> m_sgd_byte_length;
	};

	struct ktx2_level_index
	{
		basisu::packed_uint<8> m_byte_offset;
		basisu::packed_uint<8> m_byte_length;
		basisu::packed_uint<8> m_uncompressed_byte_length;
	};

	struct ktx2_etc1s_global_data_header
	{
		basisu::packed_uint<2> m_endpoint_count;
		basisu::packed_uint<2> m_selector_count;
		basisu::packed_uint<4> m_endpoints_byte_length;
		basisu::packed_uint<4> m_selectors_byte_length;
		basisu::packed_uint<4> m_tables_byte_length;
		basisu::packed_uint<4> m_extended_byte_length;
	};

	struct ktx2_etc1s_image_desc
	{
		basisu::packed_uint<4> m_image_flags;
		basisu::packed_uint<4> m_rgb_slice_byte_offset;
		basisu::packed_uint<4> m_rgb_slice_byte_length;
		basisu::packed_uint<4> m_alpha_slice_byte_offset;
		basisu::packed_uint<4> m_alpha_slice_byte_length;
	};

	// The initial v1.6 release (for backwards compatibility only with our older .KTX2 files)
	struct ktx2_slice_offset_len_desc_orig
	{
		basisu::packed_uint<4> m_slice_byte_offset; // byte offset relative to the KTX2 mipmap level
		basisu::packed_uint<4> m_slice_byte_length;
	};

	// The Khronos KTX2 spec standard
	struct ktx2_slice_offset_len_desc_std
	{
		basisu::packed_uint<4> m_slice_byte_offset; // byte offset relative to the KTX2 mipmap level
		basisu::packed_uint<4> m_slice_byte_length;
		basisu::packed_uint<4> m_profile; // codec specific
	};

	struct ktx2_animdata
	{
		basisu::packed_uint<4> m_duration;
		basisu::packed_uint<4> m_timescale;
		basisu::packed_uint<4> m_loopcount;
	};
#pragma pack(pop)

	const uint32_t KTX2_VK_FORMAT_UNDEFINED = 0;
	
	// These are standard Vulkan texture VkFormat ID's, see https://registry.khronos.org/vulkan/specs/1.3-extensions/man/html/VkFormat.html
	const uint32_t KTX2_FORMAT_ASTC_4x4_SFLOAT_BLOCK = 1000066000;
	const uint32_t KTX2_FORMAT_ASTC_5x4_SFLOAT_BLOCK = 1000066001;
	const uint32_t KTX2_FORMAT_ASTC_5x5_SFLOAT_BLOCK = 1000066002;
	const uint32_t KTX2_FORMAT_ASTC_6x5_SFLOAT_BLOCK = 1000066003;
	const uint32_t KTX2_FORMAT_ASTC_6x6_SFLOAT_BLOCK = 1000066004;
	const uint32_t KTX2_FORMAT_ASTC_8x5_SFLOAT_BLOCK = 1000066005;
	const uint32_t KTX2_FORMAT_ASTC_8x6_SFLOAT_BLOCK = 1000066006;
	const uint32_t KTX2_FORMAT_ASTC_8x8_SFLOAT_BLOCK = 1000066007;
	const uint32_t KTX2_FORMAT_ASTC_10x5_SFLOAT_BLOCK = 1000066008;
	const uint32_t KTX2_FORMAT_ASTC_10x6_SFLOAT_BLOCK = 1000066009;
	const uint32_t KTX2_FORMAT_ASTC_10x8_SFLOAT_BLOCK = 1000066010;
	const uint32_t KTX2_FORMAT_ASTC_10x10_SFLOAT_BLOCK = 1000066011;
	const uint32_t KTX2_FORMAT_ASTC_12x10_SFLOAT_BLOCK = 1000066012;
	const uint32_t KTX2_FORMAT_ASTC_12x12_SFLOAT_BLOCK = 1000066013;

	const uint32_t KTX2_FORMAT_ASTC_4x4_UNORM_BLOCK = 157, KTX2_FORMAT_ASTC_4x4_SRGB_BLOCK = 158;
	const uint32_t KTX2_FORMAT_ASTC_5x4_UNORM_BLOCK = 159, KTX2_FORMAT_ASTC_5x4_SRGB_BLOCK = 160;
	const uint32_t KTX2_FORMAT_ASTC_5x5_UNORM_BLOCK = 161, KTX2_FORMAT_ASTC_5x5_SRGB_BLOCK = 162;
	const uint32_t KTX2_FORMAT_ASTC_6x5_UNORM_BLOCK = 163, KTX2_FORMAT_ASTC_6x5_SRGB_BLOCK = 164;
	const uint32_t KTX2_FORMAT_ASTC_6x6_UNORM_BLOCK = 165, KTX2_FORMAT_ASTC_6x6_SRGB_BLOCK = 166;
	const uint32_t KTX2_FORMAT_ASTC_8x5_UNORM_BLOCK = 167, KTX2_FORMAT_ASTC_8x5_SRGB_BLOCK = 168;
	const uint32_t KTX2_FORMAT_ASTC_8x6_UNORM_BLOCK = 169, KTX2_FORMAT_ASTC_8x6_SRGB_BLOCK = 170;
	const uint32_t KTX2_FORMAT_ASTC_10x5_UNORM_BLOCK = 173, KTX2_FORMAT_ASTC_10x5_SRGB_BLOCK = 174;
	const uint32_t KTX2_FORMAT_ASTC_10x6_UNORM_BLOCK = 175, KTX2_FORMAT_ASTC_10x6_SRGB_BLOCK = 176;
	const uint32_t KTX2_FORMAT_ASTC_8x8_UNORM_BLOCK = 171, KTX2_FORMAT_ASTC_8x8_SRGB_BLOCK = 172;  // note the ASTC block size order is off in the vkFormat definitions
	const uint32_t KTX2_FORMAT_ASTC_10x8_UNORM_BLOCK = 177, KTX2_FORMAT_ASTC_10x8_SRGB_BLOCK = 178;
	const uint32_t KTX2_FORMAT_ASTC_10x10_UNORM_BLOCK = 179, KTX2_FORMAT_ASTC_10x10_SRGB_BLOCK = 180;
	const uint32_t KTX2_FORMAT_ASTC_12x10_UNORM_BLOCK = 181, KTX2_FORMAT_ASTC_12x10_SRGB_BLOCK = 182;
	const uint32_t KTX2_FORMAT_ASTC_12x12_UNORM_BLOCK = 183, KTX2_FORMAT_ASTC_12x12_SRGB_BLOCK = 184;

	const uint32_t KTX2_KDF_DF_MODEL_ASTC = 162; // 0xA2
	const uint32_t KTX2_KDF_DF_MODEL_ETC1S = 163; // 0xA3
	const uint32_t KTX2_KDF_DF_MODEL_UASTC_LDR_4X4 = 166; // 0xA6
	const uint32_t KTX2_KDF_DF_MODEL_UASTC_HDR_4X4 = 167; // 0xA7
	const uint32_t KTX2_KDF_DF_MODEL_UASTC_HDR_6X6_INTERMEDIATE = 168; // 0xA8, TODO - coordinate with Khronos on this
	const uint32_t KTX2_KDF_DF_MODEL_XUASTC_LDR_INTERMEDIATE = 169; // 0xA9, TODO - coordinate with Khronos on this
	const uint32_t KTX2_KDF_DF_MODEL_XUBC7 = 170; // 0xAA, TODO - coordinate with Khronos on this
	
	const uint32_t KTX2_IMAGE_IS_P_FRAME = 2;
	const uint32_t KTX2_UASTC_BLOCK_SIZE = 16; // also the block size for UASTC_HDR
	const uint32_t KTX2_MAX_SUPPORTED_LEVEL_COUNT = 16; // this is an implementation specific constraint and can be increased
	const uint32_t KTX2_MAX_SUPPORTED_LAYER_COUNT = 65535; // this is an implementation specific constraint and can be increased

	// The KTX2 transfer functions supported by KTX2
	const uint32_t KTX2_KHR_DF_TRANSFER_LINEAR = 1;
	const uint32_t KTX2_KHR_DF_TRANSFER_SRGB = 2;

	enum ktx2_supercompression
	{
		KTX2_SS_NONE = 0,
		KTX2_SS_BASISLZ = 1, // actually ETC1S
		KTX2_SS_ZSTANDARD = 2,
		KTX2_SS_DEFLATE = 3, // currently unsupported by us
		KTX2_SS_UASTC_HDR_6x6I = 4, // UASTC HDR 6x6i (picked by Khronos, in KTX-Software as of 2/19/2026)
		KTX2_SS_XUASTC_LDR = 5, // XUASTC LDR 4x4-12x12 (coordinate with Khronos, not in KTX-Software yet as of 2/19/2026)
		KTX2_SS_XUBC7 = 6 // XUBC7 (coordinate with Khronos, not in KTX-Software yet as of 2/19/2026)
	};

	extern const uint8_t g_ktx2_file_identifier[12];

	enum ktx2_df_channel_id
	{
		KTX2_DF_CHANNEL_ETC1S_RGB = 0U,
		KTX2_DF_CHANNEL_ETC1S_RRR = 3U,
		KTX2_DF_CHANNEL_ETC1S_GGG = 4U,
		KTX2_DF_CHANNEL_ETC1S_AAA = 15U,

		KTX2_DF_CHANNEL_UASTC_DATA = 0U,
		KTX2_DF_CHANNEL_UASTC_RGB = 0U,
		KTX2_DF_CHANNEL_UASTC_RGBA = 3U,
		KTX2_DF_CHANNEL_UASTC_RRR = 4U,
		KTX2_DF_CHANNEL_UASTC_RRRG = 5U,
		KTX2_DF_CHANNEL_UASTC_RG = 6U,
	};

	inline const char* ktx2_get_etc1s_df_channel_id_str(ktx2_df_channel_id id)
	{
		switch (id)
		{
		case KTX2_DF_CHANNEL_ETC1S_RGB: return "RGB";
		case KTX2_DF_CHANNEL_ETC1S_RRR: return "RRR";
		case KTX2_DF_CHANNEL_ETC1S_GGG: return "GGG";
		case KTX2_DF_CHANNEL_ETC1S_AAA: return "AAA";
		default: break;
		}
		return "?";
	}

	inline const char* ktx2_get_uastc_df_channel_id_str(ktx2_df_channel_id id)
	{
		switch (id)
		{
		case KTX2_DF_CHANNEL_UASTC_RGB: return "RGB";
		case KTX2_DF_CHANNEL_UASTC_RGBA: return "RGBA";
		case KTX2_DF_CHANNEL_UASTC_RRR: return "RRR";
		case KTX2_DF_CHANNEL_UASTC_RRRG: return "RRRG";
		case KTX2_DF_CHANNEL_UASTC_RG: return "RG";
		default: break;
		}
		return "?";
	}

	// Fixed underlying type: get_dfd_color_primaries() returns the DFD's raw byte (0-255) unvalidated, which is outside this enum's value range otherwise (UB).
	enum ktx2_df_color_primaries : uint32_t
	{
		KTX2_DF_PRIMARIES_UNSPECIFIED = 0,
		KTX2_DF_PRIMARIES_BT709 = 1,
		KTX2_DF_PRIMARIES_SRGB = 1,
		KTX2_DF_PRIMARIES_BT601_EBU = 2,
		KTX2_DF_PRIMARIES_BT601_SMPTE = 3,
		KTX2_DF_PRIMARIES_BT2020 = 4,
		KTX2_DF_PRIMARIES_CIEXYZ = 5,
		KTX2_DF_PRIMARIES_ACES = 6,
		KTX2_DF_PRIMARIES_ACESCC = 7,
		KTX2_DF_PRIMARIES_NTSC1953 = 8,
		KTX2_DF_PRIMARIES_PAL525 = 9,
		KTX2_DF_PRIMARIES_DISPLAYP3 = 10,
		KTX2_DF_PRIMARIES_ADOBERGB = 11
	};

	inline const char* ktx2_get_df_color_primaries_str(ktx2_df_color_primaries p)
	{
		switch (p)
		{
		case KTX2_DF_PRIMARIES_UNSPECIFIED: return "UNSPECIFIED";
		case KTX2_DF_PRIMARIES_BT709: return "BT709";
		case KTX2_DF_PRIMARIES_BT601_EBU: return "EBU"; 
		case KTX2_DF_PRIMARIES_BT601_SMPTE: return "SMPTE";
		case KTX2_DF_PRIMARIES_BT2020: return "BT2020";
		case KTX2_DF_PRIMARIES_CIEXYZ: return "CIEXYZ";
		case KTX2_DF_PRIMARIES_ACES: return "ACES";
		case KTX2_DF_PRIMARIES_ACESCC: return "ACESCC"; 
		case KTX2_DF_PRIMARIES_NTSC1953: return "NTSC1953";
		case KTX2_DF_PRIMARIES_PAL525: return "PAL525";
		case KTX2_DF_PRIMARIES_DISPLAYP3: return "DISPLAYP3";
		case KTX2_DF_PRIMARIES_ADOBERGB: return "ADOBERGB";
		default: break;
		}
		return "?";
	}	

	// ktx2_image_level_info is defined above (shared by both the KTX2 and DDS transcoders).
		
	// Thread-specific ETC1S/supercompressed UASTC transcoder state. (If you're not doing multithreading transcoding you can ignore this.)
	// A state caches data of the file it was last used with (e.g. a decompressed Zstd level, keyed by the level index): call clear() before using it with another file.
	// (For Zstd and video files, transcode_image_level() detects a state last used with another file - identified by its buffer address and size, so
	// best effort - as a caller error: Debug builds assert, then the state is cleared so the transcode is still correct.)
	struct ktx2_transcoder_state
	{
		basist::basisu_transcoder_state m_transcoder_state;
		basisu::uint8_vec m_level_uncomp_data;
		int m_uncomp_data_level_index;

		// The file data (ktx2_transcoder::get_data()/get_data_size()) this state was last used with.
		const uint8_t* m_pFile_data;
		uint32_t m_file_data_size;

		// Starts out cleared: otherwise m_uncomp_data_level_index is uninitialized (or 0 when value-initialized, e.g. "new ktx2_transcoder_state()"), and
		// level 0 of a Zstd supercompressed file would be read from the empty buffer instead of being decompressed.
		ktx2_transcoder_state() { clear(); }

		void clear()
		{
			m_transcoder_state.clear();
			m_level_uncomp_data.clear();
			m_uncomp_data_level_index = -1;
			m_pFile_data = nullptr;
			m_file_data_size = 0;
		}
	};
		
	// This class is quite similar to basisu_transcoder. It treats KTX2 files as a simple container for ETC1S/UASTC texture data.
	// It does not support 1D or 3D textures.
	// It only supports 2D and cubemap textures, with or without mipmaps, texture arrays of 2D/cubemap textures, and texture video files. 
	// It only supports our codec formats: ETC1S, UASTC LDR 4x4, UASTC HDR 4x4, etc.
	// DFD (Data Format Descriptor) parsing is purposely as simple as possible. 
	// If you need to know how to interpret the texture channels you'll need to parse the DFD yourself after calling get_dfd().
	class ktx2_transcoder
	{
	public:
		ktx2_transcoder();

		// Frees all allocations, resets object.
		void clear();

		// init() parses the KTX2 header, level index array, DFD, and key values, but nothing else.
		// Importantly, it does not parse or decompress the ETC1S global supercompressed data, so some things (like which frames are I/P-Frames) won't be available until start_transcoding() is called.
		// This method holds a pointer to the file data until clear() is called.
		// It rejects any file that breaks a KTX 2.0 rule it can check (malformed files are errors, not tolerated). On failure the object is
		// cleared, as after clear(): every other method then refuses to work (returns false/0) until a later init() succeeds.
		bool init(const void* pData, uint32_t data_size);

		// Returns the data/size passed to init().
		const uint8_t* get_data() const { return m_pData; }
		uint32_t get_data_size() const { return m_data_size; }

		// Returns the KTX2 header. Valid after init().
		const ktx2_header& get_header() const { return m_header; }

		// Returns the KTX2 level index array. There will be one entry for each mipmap level. Valid after init().
		const basisu::vector<ktx2_level_index>& get_level_index() const { return m_levels; }

		// Returns the texture's width in texels. Always non-zero, might not be divisible by the block size. Valid after init().
		uint32_t get_width() const { return m_header.m_pixel_width; }

		// Returns the texture's height in texels. Always non-zero, might not be divisible by the block size. Valid after init().
		uint32_t get_height() const { return m_header.m_pixel_height; }

		// Returns the texture's number of mipmap levels. Always returns 1 or higher. Valid after init().
		uint32_t get_levels() const { return m_header.m_level_count; }

		// Returns the number of faces. Returns 1 for 2D textures and or 6 for cubemaps. Valid after init().
		uint32_t get_faces() const { return m_header.m_face_count; }

		// Returns 0 or the number of layers in the texture array or texture video. Valid after init().
		uint32_t get_layers() const { return m_header.m_layer_count; }

		// Returns cETC1S, cUASTC4x4, cUASTC_HDR_4x4, cASTC_HDR_6x6, cUASTC_HDR_6x6_INTERMEDIATE, etc. Valid after init().
		// KTX2-read-only formats: cBC1-cBC5/cBC7/cBC6H (standard BC files) and cASTC_HDR_4x4 (standard ASTC HDR 4x4 files, DFD color model ASTC).
		// cASTC_HDR_5x4-cASTC_HDR_12x12 (standard ASTC HDR at the other 2D block sizes) are KTX2-read-only too: is_hdr() is true for them, is_hdr_4x4()
		// and is_hdr_6x6() are false (use get_block_width()/get_block_height(), or basis_tex_format_is_std_astc_hdr()).
		basist::basis_tex_format get_basis_tex_format() const { return m_format; }

		// ETC1S LDR 4x4
		bool is_etc1s() const { return get_basis_tex_format() == basist::basis_tex_format::cETC1S; }

		// UASTC LDR 4x4 (only)
		bool is_uastc() const { return get_basis_tex_format() == basist::basis_tex_format::cUASTC_LDR_4x4; }
				
		// True for any HDR format (UASTC HDR 4x4, ASTC HDR 4x4-12x12, UASTC HDR 6x6 intermediate, or BC6H).
		bool is_hdr() const
		{
			return basis_tex_format_is_hdr(get_basis_tex_format());
		}

		bool is_ldr() const
		{
			return !is_hdr();
		}

		// is UASTC HDR 4x4 (which is also standard ASTC HDR 4x4 data) or standard ASTC HDR 4x4 (KTX2-read-only cASTC_HDR_4x4). Both have the same
		// targets (ASTC HDR 4x4, BC6H, RGBA/RGB half, RGB 9E5); use get_basis_tex_format() to tell them apart.
		bool is_hdr_4x4() const
		{
			return (get_basis_tex_format() == basist::basis_tex_format::cUASTC_HDR_4x4) || (get_basis_tex_format() == basist::basis_tex_format::cASTC_HDR_4x4);
		}

		// is ASTC HDR 6x6 or UASTC HDR 6x6 intermediate (only)
		bool is_hdr_6x6() const
		{
			return (get_basis_tex_format() == basist::basis_tex_format::cASTC_HDR_6x6) || (get_basis_tex_format() == basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE);
		}
				
		// is ASTC LDR 4x4-12x12 (only)
		bool is_astc_ldr() const { return basis_tex_format_is_astc_ldr(get_basis_tex_format()); }

		// is XUASTC LDR 4x4-12x12 (only)
		bool is_xuastc_ldr() const { return basis_tex_format_is_xuastc_ldr(get_basis_tex_format()); }

		bool is_xubc7() const { return basis_tex_format_is_xubc7(get_basis_tex_format()); }

		// Standard (non-Basis) BC1-5/BC7/BC6H KTX2 file (vkFormat BC1_RGB/BC1_RGBA/BC2/BC3/BC4/BC5/BC7 UNORM or SRGB, or BC6H UFLOAT;
		// get_basis_tex_format() returns cBC1-cBC5, cBC7 or cBC6H). BC6H is HDR (is_hdr()). See basisu_ktx2_bc_transcoder.inl. Its targets are the
		// same as dds_transcoder's for the same BC data.
		bool is_bc() const { return basis_tex_format_is_bc(get_basis_tex_format()); }

		// The header's vkFormat (0 = VK_FORMAT_UNDEFINED, used by the Basis supercompressed formats). Valid after init().
		uint32_t get_vk_format() const { return m_header.m_vk_format; }

		// Is fmt a supported target for this file? Like basis_is_format_supported(fmt, get_basis_tex_format()), plus checks that need the file:
		// PVRTC1 needs power-of-2 dimensions (4x4 block grid for ETC1S/UASTC LDR 4x4; pixel dims for XUASTC LDR/ASTC LDR/XUBC7/BC); and in a build
		// without Zstd (BASISD_SUPPORT_KTX2_ZSTD 0), Zstd-supercompressed files and full-Zstd XUASTC LDR slices are unsupported.
		// Quiet (no assert) for out-of-range fmt once initialized; calling before a successful init() is a caller error (Debug asserts, returns false).
		bool is_transcode_format_supported(transcoder_texture_format fmt) const;

		uint32_t get_block_width() const { return basis_tex_format_get_block_width(get_basis_tex_format()); }
		uint32_t get_block_height() const { return basis_tex_format_get_block_height(get_basis_tex_format()); }

		// For the formats whose KTX2 level data is plain blocks (UASTC LDR 4x4, UASTC HDR 4x4, standard ASTC HDR 4x4-12x12, ASTC HDR 6x6, ASTC LDR 4x4-12x12: 16 bytes; BC1/BC4: 8 bytes, BC2/BC3/BC5/BC7: 16 bytes): computes the exact size in bytes
		// of one 2D image (one layer/face) of the level, and of the level's entire uncompressed data (all layers and faces), from the header. Valid after init().
		// Returns false for the other formats (their level data is in one of our own supercompressed formats).
		bool get_level_raw_block_data_size(uint32_t level_index, uint64_t& image_size_in_bytes, uint64_t& level_size_in_bytes) const;

		// Returns true if the ETC1S file has two planes (typically RGBA, or RRRG), or true if the UASTC file has alpha data. Valid after init().
		// WARNING: this is a header hint, not a scan of the texel data. For UASTC LDR 4x4, XUASTC LDR, XUBC7 and standard ASTC LDR 4x4-12x12 it only
		// checks the DFD's first sample channelId (KHR_DF_CHANNEL_UASTC_RGBA/RRRG = alpha, KTX2_DF_CHANNEL_UASTC_RGBA here). Our encoder writes that
		// channelId for files with alpha, but other writers may not: the KTX2 spec requires channelId KHR_DF_CHANNEL_ASTC_DATA (0) for standard ASTC,
		// so a standard ASTC LDR file from another tool (e.g. KTX-Software) reports 0 here even when its blocks contain real alpha. Don't rely on this alone to
		// pick an opaque target (BC1, ETC1/ETC2 RGB, PVRTC1 RGB) for standard ASTC LDR files, or you may lose their alpha. (The transcoded data itself
		// keeps alpha for every alpha-capable target regardless of this value; it only matters with cDecodeFlagsTranscodeAlphaDataToOpaqueFormats.)
		uint32_t get_has_alpha() const { return m_has_alpha; }

		// Returns the entire Data Format Descriptor (DFD) from the KTX2 file. Valid after init().
		// See https://www.khronos.org/registry/DataFormat/specs/1.3/dataformat.1.3.html#_the_khronos_data_format_descriptor_overview
		const basisu::uint8_vec& get_dfd() const { return m_dfd; }

		// Some basic DFD accessors. Valid after init().
		uint32_t get_dfd_color_model() const { return m_dfd_color_model; }

		// Returns the DFD color primary.
		// We do not validate the color primaries, so the returned value may not be in the ktx2_df_color_primaries enum.
		ktx2_df_color_primaries get_dfd_color_primaries() const { return m_dfd_color_prims; }
		
		// Returns KTX2_KHR_DF_TRANSFER_LINEAR or KTX2_KHR_DF_TRANSFER_SRGB.
		uint32_t get_dfd_transfer_func() const { return m_dfd_transfer_func; }

		bool is_srgb() const { return (get_dfd_transfer_func() == KTX2_KHR_DF_TRANSFER_SRGB); }

		uint32_t get_dfd_flags() const { return m_dfd_flags; }

		// Returns 1 (ETC1S/UASTC) or 2 (ETC1S with an internal alpha channel).
		uint32_t get_dfd_total_samples() const { return m_dfd_samples;	}
		
		// Returns the channel mapping for each DFD "sample". UASTC always has 1 sample, ETC1S can have one or two. 
		// Note the returned value SHOULD be one of the ktx2_df_channel_id enums, but we don't validate that. 
		// It's up to the caller to decide what to do if the value isn't in the enum.
		ktx2_df_channel_id get_dfd_channel_id0() const { return m_dfd_chan0; }
		ktx2_df_channel_id get_dfd_channel_id1() const { return m_dfd_chan1; }
				
		// Returns the array of key-value entries. This may be empty. Valid after init().
		// The order of key values fields in this array exactly matches the order they were stored in the file. The keys are supposed to be sorted by their Unicode code points.
		const key_value_vec& get_key_values() const { return m_key_values; }

		const basisu::uint8_vec *find_key(const std::string& key_name) const;

		// Low-level ETC1S specific accessors

		// Returns the ETC1S global supercompression data header, which is only valid after start_transcoding() is called.
		const ktx2_etc1s_global_data_header& get_etc1s_header() const { return m_etc1s_header; }

		// Returns the array of ETC1S image descriptors, which is only valid after get_etc1s_image_descs() is called.
		const basisu::vector<ktx2_etc1s_image_desc>& get_etc1s_image_descs() const { return m_etc1s_image_descs; }

		const basisu::vector<ktx2_slice_offset_len_desc_orig>& get_slice_offset_len_descs() const { return m_slice_offset_len_descs; }

		// Must have called start_transcoding() first, on an ETC1S file. Out of range indices are a caller error (Debug builds assert); returns 0.
		uint32_t get_etc1s_image_descs_image_flags(uint32_t level_index, uint32_t layer_index, uint32_t face_index) const;

		// is_video() is only valid after start_transcoding() is called.
		// For ETC1S data, if this returns true you must currently transcode the file from first to last frame, in order, without skipping any frames.
		bool is_video() const { return m_is_video; }
		
		// Defaults to 0, only non-zero if the key existed in the source KTX2 file.
		float get_ldr_hdr_upconversion_nit_multiplier() const { return m_ldr_hdr_upconversion_nit_multiplier; }

		// Returns the value of the deblocking filter key-index value (BASISU_DEBLOCK_FILTER_ID_NAME), or 0 if the key didn't exist.
		uint32_t get_deblocking_filter_index() const { return m_deblocking_filter_index; }

		// XUASTC LDR and ASTC LDR files: returns true if transcode_image_level() to fmt with decode_flags applies the CPU deblocking filter (e.g. to tell a
		// deblocked ASTC LDR 4x4 re-encode from a plain re-encode or a passthrough, or to offer CPU deblocking without a trial transcode). The same
		// predicate the transcoder uses: with neither deblocking flag the file's DeblockFilterID decides (except for a 4x4 file's native ASTC LDR 4x4 output, a
		// passthrough: only cDecodeFlagsForceDeblockFiltering deblocks it), then basis_will_deblock(). Valid after init() (calling before a
		// successful init() is a caller error: Debug asserts, returns false); false for other or unsupported formats.
		bool will_deblock(transcoder_texture_format fmt, uint32_t decode_flags) const;

		// Resolves the source RGBA channel index(es) (0=R, 1=G, 2=B, 3=A) that transcode_image_level() will encode into a 1-channel
		// (cTFBC4_R, cTFETC2_EAC_R11: out_channel0 in 0..3, out_channel1 = -1) or 2-channel (cTFBC5_RG, cTFETC2_EAC_RG11: both in 0..3) target.
		// Always initializes out_channel0 = -1 and out_channel1 = -1 first. Valid after init() (calling before a successful init(), or passing
		// channel0/channel1 outside -1..3 for those targets, is a caller error: Debug asserts, returns false). Returns false quietly for
		// non-1/2-channel or unsupported targets (including HDR KTX2), and for ETC1S files without alpha slices when channel 3 is requested.
		// For 1-channel targets, channel1 is ignored and out_channel1 is set to -1.
		bool get_transcode_channels(transcoder_texture_format fmt, uint32_t decode_flags, int& out_channel0, int& out_channel1, int channel0 = -1, int channel1 = -1) const;
				
		// start_transcoding() MUST be called before calling transcode_image_level().
		// This method decompresses the ETC1S global endpoint/selector codebooks, which is not free, so try to avoid calling it excessively.
		bool start_transcoding();
								
		// get_image_level_info() be called after init(), but the m_iframe_flag's won't be valid until start_transcoding() is called.
		// You can call this method before calling transcode_image_level() to retrieve basic information about the mipmap level's dimensions, etc.
		bool get_image_level_info(ktx2_image_level_info& level_info, uint32_t level_index, uint32_t layer_index, uint32_t face_index) const;

		// get_image_level_num_stripes() returns the number of stripes of one image (mipmap level, array layer, cubemap face): 1 if the image isn't split into
		// stripes (a legacy blob or a 1-stripe container), else 2-16.
		// Only XUASTC LDR images, in all three profiles (arithmetic, hybrid and Zstd; the encoder decides per level), and XUBC7 images can be striped; every other
		// format always returns 1. A striped image's stripe container is validated (not its blocks) before its count is returned.
		// XUBC7: the level header's stripe count (1-16; tiny-mip levels and levels written with 1 stripe: 1). The level's blob directory, header, commands and
		// seek table sizes and the total size of the blobs the decoder reads are validated like the decoder's init() does (only the 7-byte header blob
		// is read; the level's streams aren't decompressed).
		// An arithmetic or hybrid profile level with primed models (the encoder's default for both, for levels with 3 or more blocks) is always stored in the stripe container,
		// but a level that isn't split is a 1-stripe container: it returns 1, like an unstriped level. If pPrimed_models isn't nullptr, it receives true if the image's arith models are
		// primed (a container with the primed models flag), else false (also on any error).
		// A count > 1 means transcode_image_level() can decode the image's stripes in parallel if you pass cDecodeFlagsAllowJobPool and a global job pool with > 1 thread
		// is set (see transcoder_job_pool). It doesn't guarantee the image's block data is valid. Tiny levels (<= BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS
		// source blocks, default 64) are still transcoded single threaded.
		// Call it after init(). For XUASTC LDR and XUBC7 files start_transcoding() must also have been called first (it reads the per-image data offsets), otherwise it returns 1.
		// Returns 1 on any error (init() not called, invalid indices, corrupt data, an obsolete or invalid stripe container). init() not called and invalid
		// indices are caller errors (Debug builds assert). If pValid isn't nullptr, it receives
		// false on any error, else true, so a caller can tell such an image from an unstriped one.
		// If pPriming_applies isn't nullptr, it receives true if model priming applies to the image: an XUASTC LDR arithmetic or hybrid profile level (striped or
		// not; *pPrimed_models then says whether its models are primed). It receives false for a full Zstd profile level (no arith models), every other format (XUBC7 included),
		// a build without XUASTC support, and on any error. (A legacy level whose syntax byte isn't 0-5 is corrupt, which only transcoding detects: like the
		// arith/hybrid levels it receives true, with *pPrimed_models false.)
		uint32_t get_image_level_num_stripes(uint32_t level_index, uint32_t layer_index, uint32_t face_index, bool* pPrimed_models = nullptr, bool* pValid = nullptr,
			bool* pPriming_applies = nullptr) const;

		// transcode_image_level() transcodes a single 2D texture or cubemap face from the KTX2 file.
		// Internally it uses the same low-level transcode API's as basisu_transcoder::transcode_image_level().
		// Block formats with a non-default output_row_pitch_in_blocks_or_pixels: the caller must provide a buffer covering the full padded layout
		// ((num_dst_blocks_y - 1) * pitch + num_dst_blocks_x destination-format blocks). A smaller buffer returns false before anything is written
		// (one that covers the total blocks but not the padded layout is a caller error: asserts in Debug builds).
		// If the file is UASTC and is supercompressed with Zstandard, and the file is a texture array or cubemap, it's highly recommended that each mipmap level is 
		// completely transcoded before switching to another level. Every time the mipmap level is changed all supercompressed level data must be decompressed using Zstandard as a single unit.
		// Currently ETC1S videos must always be transcoded from first to last frame (or KTX2 "layer"), in order, with no skipping of frames.
		// By default this method is not thread safe unless you specify a pointer to a user allocated thread-specific transcoder_state struct.
		// PVRTC1: pass the output buffer's real size in output_blocks_buf_size_in_blocks_or_pixels. For levels smaller than 8x8 texels, a buffer of at least
		// basis_compute_transcoded_image_size_in_bytes() / 8 blocks gets the GL-sized 2x2 block minimum filled (see pvrtc1_4_tile_small_level()). After a successful
		// PVRTC1 transcode, any part of the buffer past the blocks written is zeroed.
		// channel0/channel1: source RGBA channel (0-3) for the 1st/2nd output channel of BC4, BC5, EAC R11 and EAC RG11, or -1 (each independently) for the default.
		// Other values are a caller error for those 4 targets (other targets ignore them). Defaults: BC4/R11 use 0 (R), or 3 (A) if the file has alpha and
		// cDecodeFlagsTranscodeAlphaDataToOpaqueFormats is set; BC5/RG11 use R,A if the file has alpha (KTX2 DFD / ETC1S alpha slices), else R,G (since basisu v3.0;
		// opaque files gave A: 255 for ETC1S, the decoded A otherwise). Explicit channels override. Standard ASTC LDR KTX2 files from other tools never report alpha (the standard DFD
		// channel), so they default to R,G: pass 0,3 if their alpha holds the second channel. ETC1S (since basisu v3.0) honours explicit channels too: 0-2 read the color slice, 3 the alpha slice (returns
		// false without alpha slices). Ignored for HDR.
		bool transcode_image_level(
			uint32_t level_index, uint32_t layer_index, uint32_t face_index,
			void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
			basist::transcoder_texture_format fmt,
			uint32_t decode_flags = 0, uint32_t output_row_pitch_in_blocks_or_pixels = 0, uint32_t output_rows_in_pixels = 0, int channel0 = -1, int channel1 = -1,
			ktx2_transcoder_state *pState = nullptr);
				
	private:
		const uint8_t* m_pData;
		uint32_t m_data_size;

		ktx2_header m_header;
		basisu::vector<ktx2_level_index> m_levels;
		basisu::uint8_vec m_dfd;
		key_value_vec m_key_values;
		
		ktx2_etc1s_global_data_header m_etc1s_header;
		basisu::vector<ktx2_etc1s_image_desc> m_etc1s_image_descs;
		basisu::vector<ktx2_slice_offset_len_desc_orig> m_slice_offset_len_descs;

		basist::basis_tex_format m_format;
					
		uint32_t m_dfd_color_model;
		ktx2_df_color_primaries m_dfd_color_prims;
		
		// KTX2_KHR_DF_TRANSFER_LINEAR vs. KTX2_KHR_DF_TRANSFER_SRGB (for XUASTC LDR: which profile was used during encoding)
		uint32_t m_dfd_transfer_func; 

		uint32_t m_dfd_flags;
		uint32_t m_dfd_samples;
		ktx2_df_channel_id m_dfd_chan0, m_dfd_chan1;

		uint32_t m_deblocking_filter_index;
								
		basist::basisu_lowlevel_etc1s_transcoder m_etc1s_transcoder;
		basist::basisu_lowlevel_uastc_ldr_4x4_transcoder m_uastc_ldr_transcoder;
		basist::basisu_lowlevel_xuastc_ldr_transcoder m_xuastc_ldr_transcoder;
		basist::basisu_lowlevel_xubc7_transcoder m_xubc7_transcoder;
		basist::basisu_lowlevel_uastc_hdr_4x4_transcoder m_uastc_hdr_transcoder;
		basist::basisu_lowlevel_astc_hdr_6x6_transcoder m_astc_hdr_6x6_transcoder;
		basist::basisu_lowlevel_uastc_hdr_6x6_intermediate_transcoder m_astc_hdr_6x6_intermediate_transcoder;
				
		ktx2_transcoder_state m_def_transcoder_state;

		bool m_has_alpha;
		bool m_is_video;
		float m_ldr_hdr_upconversion_nit_multiplier;

		// BC1-5/BC7/BC6H files: start_transcoding() succeeded (it's required, like for the other formats).
		bool m_bc_started;

		// init()'s body. init() clears the object when this fails, so a failed init() leaves nothing behind for the other methods to use.
		bool init_internal(const void* pData, uint32_t data_size);

		// init(): the file layout rules (KTX 2.0 sections 2, 3.8.1, 3.9, 3.10, 3.12.1, 3.13 and Appendix C) checked once the format is known.
		bool check_layout() const;

		// BC1-5/BC7/BC6H files (defined in basisu_ktx2_bc_transcoder.inl).
		bool init_bc(const uint8_t* pDFD, uint32_t block_width, uint32_t block_height);
		bool transcode_bc_image_level(const uint8_t* pSrc, uint32_t level_width, uint32_t level_height,
			void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels, transcoder_texture_format fmt,
			uint32_t decode_flags, uint32_t output_row_pitch_in_blocks_or_pixels, uint32_t output_rows_in_pixels, int channel0, int channel1) const;

		bool decompress_level_data(uint32_t level_index, basisu::uint8_vec& uncomp_data);
		bool read_slice_offset_len_global_data(bool read_std_structs);
		bool decompress_etc1s_global_data();
		bool read_key_values();
	};
#endif // BASISD_SUPPORT_KTX2

	// Returns true if the transcoder was compiled with KTX2 support.
	bool basisu_transcoder_supports_ktx2();

	// Returns true if the transcoder was compiled with Zstandard support.
	bool basisu_transcoder_supports_ktx2_zstd();

	// ==============================================================================================
	// Plain BC1/BC3/BC4/BC5 (DXT1/DXT5/BC4/BC5) block UNPACKERS ("bcu" == BC Unpack) and the DDS
	// reader/transcoder (dds_transcoder). Both are implemented in basisu_dds_transcoder.inl, which is
	// included at the end of basisu_transcoder.cpp.
	// ==============================================================================================

	class color_rgba; // fully defined in basisu_transcoder_internal.h

	// Plain, vendor-neutral block unpackers (used by dds_transcoder, and by the encoder's unpack_block()).
	// These let the transcoder decode plain BC1-5 source blocks with no dependency on the encoder library.
	namespace bcu
	{
		// Returns true if the block used 3-color punchthrough alpha mode (BC1 only). Pass force_4color=true for a
		// BC2/BC3 color block: those are ALWAYS decoded in 4-color mode (the color0<=color1 punchthrough switch is a
		// BC1-only feature, per the D3D/S3TC specs & DirectXTex/bcdec/Mesa).
		bool unpack_bc1(const void* pBlock_bits, color_rgba* pPixels, bool set_alpha, bool force_4color = false);
		void unpack_bc4(const void* pBlock_bits, uint8_t* pPixels, uint32_t stride);
		// BC3 = a BC4 alpha block + a BC1-layout color block decoded ALWAYS in 4-color mode (never punchthrough).
		// Always succeeds (no punchthrough/failure path), hence void.
		void unpack_bc3(const void* pBlock_bits, color_rgba* pPixels);
		// BC2 = 8 bytes explicit 4-bit-per-texel alpha + a BC1-layout color block (always 4-color, like BC3).
		void unpack_bc2(const void* pBlock_bits, color_rgba* pPixels);
		void unpack_bc5(const void* pBlock_bits, color_rgba* pPixels); // writes R,G
		// Full BC6H decoder (all 14 modes, unsigned or signed): writes 16 RGB texels as half floats (no alpha), 3 halfs
		// per texel, rows dest_pitch_in_halfs apart. Returns false for a reserved mode, whose texels are set to 0.
		// Requires BASISD_SUPPORT_UASTC_HDR (returns false if BASISD_SUPPORT_UASTC_HDR is 0).
		bool unpack_bc6h(const void* pSrc_block, void* pDst_block, bool is_signed, uint32_t dest_pitch_in_halfs = 4 * 3);
	} // namespace bcu

	// Standalone Microsoft DDS (DirectDraw Surface) DX9/DX10 reader + KTX2-style transcoder.
	//
	// Supported SOURCE formats (DX9 FourCC and DX10 DXGI):
	//   BC1 (DXT1), BC2 (DXT2/DXT3), BC3 (DXT4/DXT5), BC4 (ATI1/BC4U), BC5 (ATI2/DXN), BC7 (DX10 only).
	//   Uncompressed (decoded via a generic channel-mask / byte-swizzle decoder):
	//     16-bit: 565, 1555, 4444 (and the matching DX10 B5G6R5 / B5G5R5A1 / B4G4R4A4);
	//     24-bit: R8G8B8 / B8G8R8;
	//     32-bit: R8G8B8A8 / A8B8G8R8, A8R8G8B8 (BGRA, swizzled), X8R8G8B8 (BGRX -> opaque);
	//     8/16-bit byte: R8 -> (R,0,0,255), R8G8 -> (R,G,0,255), A8 -> (0,0,0,A), L8 -> (L,L,L,255), A8L8 -> (L,L,L,A).
	//   HDR: BC6H unsigned (DX10 DXGI BC6H_UF16 only). is_hdr() returns true for these.
	// Supported transcode TARGET formats (transcode_image_level / is_transcode_format_supported):
	//   LDR sources: ETC1, ETC2_RGB, ETC2_RGBA, EAC R11/RG11, BC1, BC3, BC4, BC5, BC7, ASTC LDR 4x4, PVRTC1 4bpp (RGB/RGBA,
	//   power-of-2 only), and uncompressed RGBA32 / RGB565 / BGR565 / RGBA4444. (If target == the contained
	//   format and the byte layout matches, it's a passthrough copy; otherwise decode->repack.)
	//   HDR (BC6H) sources: BC6H (passthrough copy), ASTC HDR 4x4 (each block decoded to half floats, clamped to
	//   65216.0 = astc_hdr_4x4_rt::MAX_ENCODABLE_VALUE since BC6H reaches 65504.0, then re-encoded by the real-time
	//   ASTC HDR 4x4 encoder), and uncompressed RGB_HALF / RGBA_HALF (alpha always 1.0) / RGB_9E5 (like KTX2 HDR
	//   sources).
	//   LDR and HDR targets don't mix: an LDR source can't be transcoded to an HDR target, or vice versa.
	//   NOTE on BC1: DECODING a BC1 source is fully supported, with or without punchthrough alpha (and a stored-BC1
	//   source passes through to a BC1 target verbatim). The limitation is ONLY real-time ENCODING to BC1: the
	//   current encoder emits opaque (4-color) blocks only -- no punchthrough alpha yet. (Planned for a future release.)
	// Supported texture types: 2D, 2D+mips, cubemap(+mips), texture array(+mips), cubemap array(+mips).
	// Rejected (clean failure at init): 1D, volume/3D, signed or typeless BC6H (BC6H_SF16, BC6H_TYPELESS),
	//   float/other DXGI/D3DFMT, partial cubemaps.
	//   NOTE on BC2 (DXT2/DXT3): DECODE-ONLY in dds_transcoder. A BC2 source decodes correctly (explicit 4-bit
	//   alpha + 4-color BC1 color), and while cTFBC2_RGBA exists for basisu_rt_encode_image() / image_transcoder,
	//   cTFBC2_RGBA is not a dds_transcoder transcode target: get_format() still reports cTFBC3_RGBA as a
	//   closest-match hint and a BC2 source NEVER passes through verbatim (BC2 alpha != BC3 alpha) -- it always
	//   decode->repacks. get_dds_format() still reports the exact cBC2.
	//
	// Note on sRGB: is_srgb() is a best-effort colorspace guess (DDS only signals sRGB on DX10/DXGI files,
	// via the _UNORM vs _UNORM_SRGB format variants; DX9 carries no signaling). Policy: assume sRGB (true)
	// UNLESS the format is known linear -> false. Known-linear = a DX10 color format explicitly stored as
	// the _UNORM (non-_SRGB) variant, or BC4/BC5 (single/two-channel data, always linear). Everything without
	// a reliable signal (all DX9 sources; DX10 16-bit color formats with no _SRGB variant) defaults to true,
	// the safer guess for the common sRGB-albedo case. Note this means the same BC format can report different
	// is_srgb() per container (DX10 BC1_UNORM=false vs DX9 DXT1=true) -- by design. See the full rationale in
	// basisu_dds_transcoder.inl (search "sRGB flag policy"). is_srgb() never affects the decoded pixel values
	// produced here -- it's a reported hint only (though callers like basisu's -unpack may propagate it into
	// the output file's transfer-function metadata).
	//
	// The API mirrors basist::ktx2_transcoder: init() -> start_transcoding() -> get_*() ->
	// get_image_level_info() -> transcode_image_level(). init() parses the header(s), detects the
	// format, and pre-computes & validates every (layer, face, level) byte offset/size against the
	// file size. The parser is hardened against corrupt/malformed/truncated input (all reads bounds
	// checked; any inconsistency -> init() returns false, no UB).

	// The EXACT low-level pixel format physically stored in a .DDS file, as reported by
	// dds_transcoder::get_dds_format(). Unlike get_format() (the closest-matching transcoder_texture_format
	// used for transcoding), this names the actual stored layout. DX9 (FourCC/D3DFMT) and DX10 (DXGI) sources
	// that store identical bytes map to the same value here. Use basisu::get_dds_format_string() for a name.
	// (Namespace-scope rather than nested in dds_transcoder so the light encoder header basisu_gpu_texture.h
	// can forward-declare it without pulling in the full transcoder header.)
	enum class dds_format
	{
		cInvalid = 0,
		// Compressed 4x4 block formats
		cBC1,			// DXT1
		cBC2,			// DXT2 / DXT3 (explicit 4-bit alpha)
		cBC3,			// DXT4 / DXT5
		cBC4,			// ATI1 / BC4U
		cBC5,			// ATI2 / BC5U / DXN / 3Dc
		cBC7,
		// Uncompressed 16-bit
		cR5G6B5,
		cA1R5G5B5,
		cX1R5G5B5,
		cA4R4G4B4,
		cX4R4G4B4,
		// Uncompressed 24-bit
		cR8G8B8,		// D3DFMT_R8G8B8 (B,G,R in memory)
		cB8G8R8,		// R,G,B in memory
		// Uncompressed 32-bit
		cA8R8G8B8,		// BGRA in memory
		cX8R8G8B8,		// BGRX in memory (opaque)
		cA8B8G8R8,		// RGBA in memory
		cX8B8G8R8,		// RGBX in memory (opaque)
		// Byte-oriented single/dual-channel + luminance/alpha. Decoded to RGBA8 with the GPU/D3D convention:
		cR8,			// DXGI R8_UNORM        -> (R,0,0,255)   (single red, like BC4)
		cR8G8,			// DXGI R8G8_UNORM      -> (R,G,0,255)   (two-channel red-green, like BC5)
		cA8,			// DXGI A8_UNORM / D3DFMT_A8 -> (0,0,0,A) (alpha only)
		cL8,			// D3DFMT_L8 (DDPF_LUMINANCE)      -> (L,L,L,255)
		cA8L8,			// D3DFMT_A8L8 (DDPF_LUMINANCE|ALPHA) -> (L,L,L,A)
		// HDR compressed 4x4 block formats (appended, so the earlier values stay stable for the JS bindings)
		cBC6H,			// DXGI BC6H_UF16 (unsigned)
		cTotalDDSFormats
	};

	// Returns true ONLY for the uncompressed dds_format values (the 16/24/32-bit channel-mask layouts).
	// Returns false for the compressed block formats (BC1/3/4/5/7), cInvalid, and the count sentinel.
	inline bool basis_is_dds_format_uncompressed(dds_format fmt)
	{
		switch (fmt)
		{
		case dds_format::cR5G6B5:
		case dds_format::cA1R5G5B5:
		case dds_format::cX1R5G5B5:
		case dds_format::cA4R4G4B4:
		case dds_format::cX4R4G4B4:
		case dds_format::cR8G8B8:
		case dds_format::cB8G8R8:
		case dds_format::cA8R8G8B8:
		case dds_format::cX8R8G8B8:
		case dds_format::cA8B8G8R8:
		case dds_format::cX8B8G8R8:
		case dds_format::cR8:
		case dds_format::cR8G8:
		case dds_format::cA8:
		case dds_format::cL8:
		case dds_format::cA8L8:
			return true;
		default:
			return false;
		}
	}

	// Per-channel decode parameters for the uncompressed path, precomputed once in dds_transcoder::init() so the per-pixel
	// decode doesn't recompute anything from the mask. m_shift is the mask's trailing-zero count and m_channel_bits is its
	// pop_count (masks are contiguous, enforced by the accepted-layout whitelist); m_channel_bits == 0 means the channel is
	// absent and decodes to opaque 255 (the generic mask path uses these two). m_byte_offset drives the byte-aligned fast
	// path: >= 0 = byte index of a clean 8-bit channel within each pixel; -1 = not byte-aligned (fall back to the generic
	// mask path); -2 = channel absent (alpha -> opaque). A 0 mask yields m_channel_bits 0 and m_byte_offset -2.
	struct dds_uncompressed_channel
	{
		uint32_t m_mask;
		uint32_t m_shift;
		uint32_t m_channel_bits;
		int m_byte_offset;
	};

	class dds_transcoder
	{
	public:
		dds_transcoder();

		void clear();

		// Parse the DDS header(s), detect/validate the format and layout, and pre-compute every
		// (layer,face,level) slice offset+size. Returns false on any malformed/unsupported input.
		// pData must remain valid for the lifetime of transcode calls (we borrow it, like ktx2_transcoder).
		bool init(const void* pData, uint32_t data_size);

		// Mirrors ktx2_transcoder::start_transcoding(). For DDS there are no per-file tables to unpack,
		// so this just verifies init() succeeded. Safe to call repeatedly. (basisu_transcoder_init() must still
		// have been called once: the decode->repack paths use its real-time encoders' tables.)
		bool start_transcoding();

		bool is_valid() const { return m_init_succeeded; }

		// --- KTX2-style geometry/format accessors (valid after init) ---
		uint32_t get_width() const { return m_width; }
		uint32_t get_height() const { return m_height; }
		uint32_t get_levels() const { return m_levels; }		// mipmap levels (>=1)
		uint32_t get_layers() const { return m_layers; }		// array elements; 0 == not an array (ktx2 convention)
		uint32_t get_faces() const { return m_faces; }			// 6 == cubemap, else 1
		bool get_is_cubemap() const { return m_faces == 6; }

		// Format-level alpha presence (this is NOT a scan of the pixel data -- init() never reads texels).
		// BC2, BC3, BC7, BC1/DXT1, and any uncompressed layout with a nonzero alpha mask report 1; BC4, BC5, BC6H and the
		// opaque X8.../X.R...-style layouts report 0. NOTE on BC1/DXT1: it reports 1 because BC1 can carry per-block
		// 1-bit "punchthrough" alpha (we decode it, and DXGI treats BC1_UNORM as a 4-component format). That alpha is
		// per-block and not signaled in the header, so we report it conservatively rather than scanning every block --
		// an opaque BC1 simply decodes alpha = 255. (Return type is uint32_t to mirror ktx2_transcoder.)
		uint32_t get_has_alpha() const { return m_has_alpha; }
		bool is_srgb() const { return m_is_srgb; }

		// The format physically contained in the DDS, expressed as a transcoder_texture_format
		// (e.g. cTFBC7_RGBA, cTFBC1_RGB, cTFRGBA32). This is what a passthrough transcode emits.
		transcoder_texture_format get_format() const { return m_format; }

		// What's physically stored in the file (compressed block kind, or generic uncompressed).
		enum class source_kind
		{
			cInvalid,
			cBC1, cBC2, cBC3, cBC4, cBC5, cBC7,	// compressed 4x4 blocks
			cUncompressed,					// 16- or 32-bpp, decoded via the channel masks
			cBC6H							// HDR compressed 4x4 blocks, unsigned (appended to keep the earlier values stable)
		};
		source_kind get_source_kind() const { return m_src_kind; }

		// True for an HDR source (BC6H). HDR sources only transcode to HDR targets (BC6H, ASTC HDR 4x4, RGB/RGBA_HALF, RGB_9E5).
		bool is_hdr() const { return m_src_kind == source_kind::cBC6H; }

		// The exact physical format stored in the file (more specific than get_format() / get_source_kind();
		// e.g. distinguishes A8R8G8B8 vs X8R8G8B8 vs A8B8G8R8, R5G6B5 vs A1R5G5B5, etc). Valid after init().
		dds_format get_dds_format() const { return m_dds_format; }

		// Per-(level,layer,face) info, same struct ktx2_transcoder uses.
		bool get_image_level_info(ktx2_image_level_info& level_info, uint32_t level_index, uint32_t layer_index, uint32_t face_index) const;

		// True if this DDS's contents can be transcoded to fmt (passthrough, decode-to-uncompressed,
		// or decode+repack). An HDR (BC6H) source only supports HDR targets, and an LDR source only LDR targets.
		// Valid after init() (calling before a successful init() is a caller error: Debug asserts, returns false).
		bool is_transcode_format_supported(transcoder_texture_format fmt) const;

		// Transcode one image (level,layer,face) to fmt. If fmt == the contained format it's a straight
		// block copy (passthrough); otherwise each 4x4 block is unpacked (to RGBA8 for LDR sources, to RGB
		// half floats for BC6H) and repacked to fmt. channel0/channel1 only affect LDR targets; for HDR targets
		// only cDecodeFlagsHighQuality (slower/higher quality) and cDecodeFlagsAllowJobPool (opt-in banded multithreading on large levels)
		// apply (both to BC6H -> ASTC HDR 4x4 real-time encoding), and a passthrough ignores decode_flags (e.g. cDecodeFlagsBC1ForbidThreeColorBlocks). channel0/channel1 work as in ktx2_transcoder::transcode_image_level(),
		// except the BC4/R11 default is always 0 (R): cDecodeFlagsTranscodeAlphaDataToOpaqueFormats isn't consulted. BC5/RG11 always default to 0 and 1 (R and G): DDS has no alpha-aware default.
		// pOutput_blocks / sizes / pitch semantics are like ktx2_transcoder::transcode_image_level()'s, except (see the contract above
		// dds_transcoder::transcode_image_level() in basisu_dds_transcoder.inl): an uncompressed dest may be smaller than the image (clipped),
		// the buffer is bounds-checked against the extent written (a passthrough copy needs the full pitch * rows), PVRTC1 needs a tight
		// pitch (0 or num_blocks_x), and for PVRTC1 only the level's own blocks are written, plus the GL-sized 2x2 block minimum for levels
		// smaller than 8x8 texels if the buffer holds it (see pvrtc1_4_tile_small_level()); after a successful PVRTC1 transcode any rest of a
		// larger buffer is zeroed (like ktx2_transcoder).
		// NOTE: the LDR non-passthrough (decode->repack) path requires BASISD_SUPPORT_XUASTC; in a build with it
		// disabled, only passthrough (fmt == contained format) succeeds and every other LDR target returns false.
		// The HDR (BC6H source) decode->repack path requires BASISD_SUPPORT_UASTC_HDR instead (plus
		// BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC for ASTC HDR 4x4); a BC6H -> BC6H passthrough always works.
		bool transcode_image_level(
			uint32_t level_index, uint32_t layer_index, uint32_t face_index,
			void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
			transcoder_texture_format fmt,
			uint32_t decode_flags = 0,
			uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			uint32_t output_rows_in_pixels = 0,
			int channel0 = -1, int channel1 = -1);

		// ---- Advanced: direct access to the raw stored slice data ----
		// For callers that want to read/process the stored bytes themselves instead of going through
		// transcode_image_level(). One descriptor per physical image (level,layer,face): its byte range within the
		// file data passed to init() (also available via get_data()), plus the slice geometry.
		struct slice_desc
		{
			uint64_t m_ofs;			// byte offset into the init() data (see get_data())
			uint32_t m_size;		// byte size of this slice's stored data
			uint32_t m_width, m_height;				// original (unpadded) texel dimensions of this mip
			uint32_t m_num_blocks_x, m_num_blocks_y;	// 4x4-block grid = ceil(dim/4) (relevant for compressed sources)
			uint32_t m_row_pitch;	// uncompressed: bytes per row (>= width*bpp; honors DDSD_PITCH/DWORD padding). 0/unused for compressed.
		};

		// The borrowed file data passed to init() (valid for the transcoder's lifetime). A slice's raw bytes are
		// [get_data() + desc.m_ofs, get_data() + desc.m_ofs + desc.m_size).
		const uint8_t* get_data() const { return m_pData; }
		uint32_t get_data_size() const { return m_data_size; }

		// Number of physical image slices = (layers?:1) * faces * levels.
		uint32_t get_total_slices() const { return m_slices.size_u32(); }

		// Fetch the descriptor for one (level,layer,face). Returns false (out untouched) if not inited or any index
		// is out of range (caller errors: Debug builds assert). Lets a caller locate and handle a slice's stored data directly.
		bool get_slice_desc(slice_desc& out, uint32_t level_index, uint32_t layer_index, uint32_t face_index) const;

	private:
		const uint8_t* m_pData;			// borrowed file bytes
		uint32_t m_data_size;

		bool m_init_succeeded;

		uint32_t m_width, m_height;
		uint32_t m_levels;				// mip levels, >=1
		uint32_t m_layers;				// array element count; 0 if not an array
		uint32_t m_faces;				// 6 if cubemap else 1
		bool m_has_alpha;
		bool m_is_srgb;

		transcoder_texture_format m_format;		// contained format, as a transcoder_texture_format
		uint32_t m_block_width, m_block_height;	// 4,4 for BC*, else 1,1
		uint32_t m_bytes_per_block_or_pixel;	// 8/16 for BC*; uncompressed bytes/pixel: 1 (R8/A8/L8), 2 (16bpp/R8G8), 3 (24bpp RGB), 4 (32bpp)

		source_kind m_src_kind;
		dds_format m_dds_format;		// exact physical format (set by init())

		// Uncompressed source description (valid when m_src_kind == cUncompressed). Every uncompressed
		// DX9 and DX10 format is reduced to a bit count + per-channel masks and decoded generically
		// (mask -> shift/width -> scale to 8 bits; a missing alpha mask => opaque). DX9 supplies these
		// directly; DX10 DXGI formats synthesize them.
		uint32_t m_rgb_bit_count;				// bits/pixel of the uncompressed source: 8, 16, 24, or 32
		// Per-channel mask + precomputed shift/bit-width + fast-path byte offset for the uncompressed decode, indexed
		// [0]=R [1]=G [2]=B [3]=A. All four fields are set once in init() (masks are image-constant). See dds_uncompressed_channel.
		dds_uncompressed_channel m_uncomp_channels[4];
		// True only when the uncompressed layout is exactly R8G8B8A8 in memory, i.e. a passthrough to
		// cTFRGBA32 is a straight memcpy. Any other uncompressed layout (BGRA, X8, all 16-bpp) must
		// decode->repack even to its "own" format, since there is no matching BGRA/16bpp transcoder format.
		bool m_uncompressed_is_canonical_rgba8;
		// True when the uncompressed layout is 24/32-bit with EVERY channel on a clean byte boundary (alpha may be
		// absent) -- the decode fast path reads each channel as a direct byte. Any sub-byte channel (565/1555/4444,
		// or an odd mask) clears this and forces the generic per-pixel mask decode. Computed once in init().
		bool m_uncompressed_byte_aligned;

		// Byte-swizzle decode tables: one unified model for EVERY byte-aligned uncompressed layout -- RGBA/BGRA/RGBX/
		// BGRX, 24-bit RGB/BGR, and the single/dual-channel + luminance/alpha formats R8/R8G8/A8/L8/A8L8. Each output
		// channel is built as  out[c] = (src_pixel_byte[m_swizzle[c]] & m_and_mask[c]) | m_or_mask[c]  -- i.e. a
		// passthrough source byte (and=0xFF, or=0), a forced 0 (and=0, or=0), or a forced 255 (and=0, or=0xFF); the
		// swizzle also expresses BGRA reordering and luminance replication (R=G=B all index the same byte). Built once
		// in init(); used only when m_uncompressed_byte_aligned. Sub-byte layouts (565/1555/4444) use the mask path.
		uint8_t m_swizzle[4], m_and_mask[4], m_or_mask[4];

		// One descriptor per physical image (layer*face*level). slice_desc is defined in the public section above
		// (exposed for advanced direct data access via get_slice_desc()).
		basisu::vector<slice_desc> m_slices;	// indexed by slice_index(level,layer,face)

		uint32_t slice_index(uint32_t level, uint32_t layer, uint32_t face) const
		{
			// Disk order: array element (layer) major, then face, then mip (matches the Microsoft DDS layout).
			// The public accessors validate these against the bounds before calling; the asserts catch internal misuse.
			const uint32_t eff_layers = m_layers ? m_layers : 1;
			(void)eff_layers;
			BASIST_ASSERT(level < m_levels);
			BASIST_ASSERT(layer < eff_layers);
			BASIST_ASSERT(face < m_faces);
			const uint32_t idx = (layer * m_faces + face) * m_levels + level;
			BASIST_ASSERT(idx < m_slices.size());
			return idx;
		}

		// Decodes source 4x4 block (bx,by) of a slice into 16 RGBA texels (uncompressed fast/generic paths + BC1/3/4/5/7),
		// reading m_src_kind / m_bytes_per_block_or_pixel / m_uncomp_channels from the instance. Only defined (and only
		// called) when BASISD_SUPPORT_XUASTC is enabled -- the decode->repack path that uses it requires that decoder set.
		void decode_source_block(const uint8_t* pSrc, uint32_t slice_w, uint32_t slice_h, uint32_t nbx, uint32_t row_pitch,
			uint32_t bx, uint32_t by, color32* pTexels) const;

		// The BC6H decode->repack path of transcode_image_level() (targets ASTC HDR 4x4, RGB/RGBA_HALF, RGB_9E5; a BC6H target is a
		// passthrough and never gets here). Requires BASISD_SUPPORT_UASTC_HDR (and BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC for ASTC).
		bool transcode_bc6h_image_level(const slice_desc& sd, void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
			transcoder_texture_format fmt, uint32_t decode_flags, uint32_t output_row_pitch_in_blocks_or_pixels, uint32_t output_rows_in_pixels) const;
	};


	// ==============================================================================================
	// Real-time raster LDR -> GPU 4x4 block encoding (rt_encode). Implemented in basisu_rt_encode.inl (included at the end of
	// basisu_transcoder.cpp). It packs an 8-bit raster image with the transcoder's existing real-time 4x4 encoders (encode_bc1(), encode_bc4(),
	// bc7f, etc1f, etc2f and the EAC encoders), the same ones the transcoder uses for XUASTC LDR, ASTC LDR, XUBC7 and DDS sources. It needs
	// BASISD_SUPPORT_XUASTC (otherwise every target is unsupported) and basisu_transcoder_init().
	// Pipeline, per texel: num_comps (1-4) -> RGBA (gray: g,g,g,255; gray+alpha: g,g,g,a; RGB: r,g,b,255; RGBA: as is), then the swizzle,
	// out[i] = rgba[m_swizzle[i]] (m_swizzle[i] 4: the constant 0, 5: the constant 255), then the target packs these channels of out:
	//   BC1, ETC1 RGB, ETC2 RGB: RGB (A is ignored; BC1 always writes 4 color blocks).
	//   BC2, BC3, BC7, ASTC LDR 4x4, ETC2 RGBA: RGBA (BC2: explicit 4-bit alpha at byte 0, BC1 color half at byte 8; BC3, ETC2 RGBA: A in the BC4/EAC half at byte 0, RGB in the color half at byte 8).
	//   BC4, EAC R11: R.
	//   BC5, EAC RG11: R and G (X/R = R, Y/G = G at byte 8). With the default swizzle, 2-component (gray, alpha) input to BC5 and EAC RG11
	//     stores gray and alpha. Any swizzle entry you set, even to its identity value, makes the swizzle explicit: unset entries then mean
	//     their own channel (0,1,2,3). To pack R and A from 3- or 4-component input (e.g. an RG-in-R,A texture), use the swizzle 0,3,2,3.
	//   basisu_rt_encode_image_etc1_rgb_a(): two separate ETC1 textures, one with R,G,B and one with A (as gray, A,A,A).
	// Images that aren't a multiple of 4 texels wide or tall are padded by replicating the last column/row (a clamped fetch, no copy). The output is
	// ceil(width/4) x ceil(height/4) blocks in raster order, block rows dst_row_pitch_in_blocks blocks apart (0 = tight): the layout
	// transcode_image_level() writes.
	// Colorspace: these encoders minimize the error of the 8-bit values as given, so the bytes are the same for sRGB and linear data; the app picks the
	// GPU format (e.g. BC7 UNORM or UNORM_SRGB). ASTC LDR 4x4 output, like all of the transcoder's ASTC LDR output, assumes sRGB decoding is off.
	// Threading is OFF by default: the image is encoded on the calling thread, and no job pool is needed. Opt in with m_allow_job_pool (the same rules as
	// cDecodeFlagsAllowJobPool, see transcoder_job_pool): the image is then encoded in parallel bands of block rows, with byte-identical output.
	// Mipmaps: encode each level with its own call.
	// ==============================================================================================

	// Per-entry sentinel for rt_encode_params::m_swizzle[].
	enum : uint8_t { cRTSwizzleDefault = 0xFF };

	struct rt_encode_params
	{
		uint8_t m_swizzle[4];			// output channel i = RGBA-expanded input channel m_swizzle[i], each 0-3, 4 = the constant 0, 5 = the constant 255, or
										// cRTSwizzleDefault (0xFF) (6..0xFE: caller error). Default: all cRTSwizzleDefault.
										// With the default swizzle, 2-component (gray, alpha) input to BC5 and EAC RG11 stores gray and alpha. Any swizzle entry you set,
										// even to its identity value, makes the swizzle explicit: unset entries then mean their own channel (0,1,2,3).

		uint32_t m_bc1_flags;			// BC1, BC2's color half, and BC3's color half: 0 (default), cEncodeBC1HighQuality or cEncodeBC1HigherQuality (basisu_transcoder_uastc.h).
										// Any other bit (e.g. cEncodeBC1UseSelectors) is a caller error.
		uint32_t m_bc7f_flags;			// BC7: bc7f::cPackBC7Flag* (basisu_transcoder_internal.h). Default bc7f::cPackBC7FlagDefault (0 if BASISD_SUPPORT_XUASTC is 0). Only known bits; cPackBC7FlagUse3SubsetsRGB
										// needs cPackBC7FlagUse2SubsetsRGB, cPackBC7FlagNonAnalyticalRGB(A) needs cPackBC7FlagPartiallyAnalyticalRGB(A) (else a caller error). 0 is valid: no optional mode,
										// p-bit optimization or trivial path, so solid blocks (all 16 pixels identical) are mode 5 and every other block is mode 6 (opaque ones with p-bits 1: alpha 255).
		uint32_t m_astc_bc7f_flags;		// ASTC LDR 4x4: the bc7f flags bc7f::fast_pack_astc() uses (it always adds cPackBC7FlagASTCCompatible), same rules as m_bc7f_flags.
										// Default bc7f::cPackBC7FlagDefault (== fast_pack_astc()'s own default set, which 0 also selects; 0 if BASISD_SUPPORT_XUASTC is 0).
		bool m_bc7_exact_opaque_alpha;	// BC7: every opaque block (all 16 alphas 255) decodes alpha 255 exactly (ORs bc7f::cPackBC7FlagExactOpaqueAlpha into
										// m_bc7f_flags). Default false, pure quality: bc7f's presets let mode 6 pick its p-bits for RGB, so opaque alpha may decode as 254.
										// Costs about 0.1-0.2 dB RGB PSNR; not slower.
		bool m_etc2_high_quality;		// ETC2 RGB, and ETC2 RGBA's color half: etc2f's higher quality (slower) level. Default false.
		bool m_eac_high_quality;		// ETC2 RGBA's alpha half, EAC R11 and RG11: the 16-table EAC encoder instead of the 4-table one (slower). Default false.
		bool m_full_etc2;				// ETC2 RGB, and ETC2 RGBA's color half: etc2f (true, default: planar, T, H or ETC1 blocks) or plain ETC1 from etc1f (false: like
										// cDecodeFlagsNoFullETC2Encoder, ETC2 RGB output then equals ETC1 RGB output). No effect if BASISD_SUPPORT_FULL_ETC2_ENCODER is 0 (always etc1f).

		bool m_allow_job_pool;			// Opt-in threading (default false: serial, on the calling thread). If true AND a global job pool with > 1 thread
										// is set (basisu_transcoder_set_job_pool()) AND the image has more than BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS
										// blocks, at least BASISU_RT_ENCODE_MIN_THREADED_BLOCKS, AND it splits into >= 2 bands (BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND), the image is encoded in parallel bands
										// of block rows (~4 per thread). Never set it from inside a task running on the same pool, and don't change the global
										// pool during the call (see transcoder_job_pool).

		rt_encode_params() { clear(); }

		// Sets the defaults above (m_swizzle[0..3] = cRTSwizzleDefault).
		void clear();

		// hq: m_bc1_flags = cEncodeBC1HighQuality, m_bc7f_flags = cPackBC7FlagDefaultPartiallyAnalytical, m_etc2_high_quality = m_eac_high_quality = true
		// (the transcoder's cDecodeFlagsHighQuality choices). !hq: their defaults. Leaves the swizzle, m_astc_bc7f_flags, m_bc7_exact_opaque_alpha, m_full_etc2 and m_allow_job_pool
		// unchanged (ASTC: cPackBC7FlagDefaultPartiallyAnalytical measured ~0.5 dB LOWER PSNR than the default).
		void set_high_quality(bool hq);
	};

	// Resolves rt_encode_params::m_swizzle for a given input component count and target format into 4 channel indices.
	// If all four entries are cRTSwizzleDefault, num_comps == 2, and fmt is cTFBC5_RG or cTFETC2_EAC_RG11,
	// outputs { 0, 3, 2, 3 } (gray, alpha). Otherwise each cRTSwizzleDefault entry resolves to its own index (0,1,2,3)
	// and any other entry is copied unchanged (invalid values 6..0xFE are preserved so callers/validation can reject them).
	void rt_encode_resolve_swizzle(const rt_encode_params& p, uint32_t num_comps, transcoder_texture_format fmt, uint8_t out[4]);

	// True if basisu_rt_encode_image() supports fmt in this build: cTFBC1_RGB, cTFBC2_RGBA, cTFBC3_RGBA, cTFBC4_R, cTFBC5_RG, cTFBC7_RGBA, cTFETC1_RGB, cTFETC2_RGB,
	// cTFETC2_RGBA, cTFASTC_LDR_4x4_RGBA, cTFETC2_EAC_R11 and cTFETC2_EAC_RG11 (all false if BASISD_SUPPORT_XUASTC is 0). A quiet query, never a caller
	// error (out of range values return false). Safe to call before basisu_transcoder_init().
	bool basisu_rt_encode_is_format_supported(transcoder_texture_format fmt);

	// Encodes a width x height raster image to fmt (see above).
	// pSrc_pixels: num_comps (1-4) bytes per texel (R,G,B,A order in memory; 1 = gray, 2 = gray, alpha; with the default swizzle, 2-component (gray, alpha)
	// input to BC5 and EAC RG11 stores gray and alpha — see rt_encode_params::m_swizzle), rows src_row_pitch_in_bytes apart
	// (0 = width * num_comps). pDst_blocks: dst_buf_size_in_blocks blocks of basis_get_bytes_per_block_or_pixel(fmt) bytes (8 or 16); it needs
	// (ceil(height/4) - 1) * pitch + ceil(width/4) blocks, where pitch = dst_row_pitch_in_blocks (0 = ceil(width/4)). For a tight layout,
	// basis_compute_transcoded_image_size_in_bytes(fmt, width, height) is that size in bytes. Only the output blocks are written: the bytes between
	// the block rows of a padded pitch, and the rest of the buffer, are untouched. The source and the output must not overlap.
	// Returns false on a caller error (Debug builds assert; the output is untouched): fmt not supported (basisu_rt_encode_is_format_supported()), a null
	// pointer, width or height 0, num_comps not 1-4, a swizzle value not in 0-5 or cRTSwizzleDefault (0xFF) (4 = constant 0, 5 = constant 255), an invalid m_bc1_flags/m_bc7f_flags/m_astc_bc7f_flags, a source pitch below
	// width * num_comps, a nonzero dst_row_pitch_in_blocks below ceil(width/4), a too small output buffer, sizes that don't fit size_t, or
	// basisu_transcoder_init() not called. Everything is validated before the first write; after that it can't fail.
	bool basisu_rt_encode_image(
		const void* pSrc_pixels, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t src_row_pitch_in_bytes,
		void* pDst_blocks, uint32_t dst_buf_size_in_blocks,
		transcoder_texture_format fmt,
		const rt_encode_params& params,
		uint32_t dst_row_pitch_in_blocks = 0);

	// "Two ETC1s": two separate cTFETC1_RGB textures from one image (after the swizzle), in one pass over the source. pDst_rgb_blocks gets R,G,B and
	// pDst_alpha_blocks gets A as gray (A,A,A), e.g. for an ETC1 color texture plus an ETC1 alpha texture. Each plane has basisu_rt_encode_image()'s
	// cTFETC1_RGB layout, size rules and pitch (8-byte blocks), and the two planes' spans (from each one's first to its last byte written) must not
	// overlap (a caller error; so the planes can't interleave their block rows in one buffer). Byte-identical to basisu_rt_encode_image(cTFETC1_RGB) with the swizzle s0,s1,s2,s3 for the RGB plane, and with the swizzle
	// s3,s3,s3,s3 for the A plane. Same caller errors as basisu_rt_encode_image() (fmt is always supported if cTFETC1_RGB is).
	bool basisu_rt_encode_image_etc1_rgb_a(
		const void* pSrc_pixels, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t src_row_pitch_in_bytes,
		void* pDst_rgb_blocks, uint32_t dst_rgb_buf_size_in_blocks,
		void* pDst_alpha_blocks, uint32_t dst_alpha_buf_size_in_blocks,
		const rt_encode_params& params,
		uint32_t dst_row_pitch_in_blocks = 0);

#if BASISD_SUPPORT_IMAGE_INPUT || BASISD_SUPPORT_HDR_IMAGE_INPUT
	// ---- Mipmap chain types shared by the image APIs (image_transcoder and hdr_image_transcoder below; the helpers: basisu_image_common.inl).
	enum { cImageMaxMipLevels = 16 };	// 16384 x 16384 (BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION) has 15 levels

	// Mip 0's divisible-by-4 fix-up (D3D11/12 need block-aligned top levels). Only when the width or height isn't a multiple of 4; else the identity.
	enum class image_mip0_div4_mode
	{
		cNone,			// mip 0 is the image's size
		cReplicate,		// mip 0 is padded up to multiples of 4 by repeating the last column/row (the texels the block encoders see anyway)
		cPointResample	// mip 0 is point resampled up to multiples of 4: texel x = source floor((x + 0.5) * W / W4), the same for y (no blur)
	};

	struct image_mip_level_info
	{
		uint32_t m_width, m_height;					// texels (level 0: after the div4 fix-up)
		uint32_t m_num_blocks_x, m_num_blocks_y;	// ceil(/ 4), uncompressed formats too (informational)
		uint32_t m_size_in_blocks_or_pixels;		// what the level's destination must hold, in transcode_image_level()'s unit (PVRTC1: the 2x2 block minimum)
		uint32_t m_size_in_bytes;					// the same in bytes (== basis_compute_transcoded_image_size_in_bytes())
	};

	struct image_mip_chain_info
	{
		uint32_t m_total_levels;								// 1..cImageMaxMipLevels
		uint64_t m_total_size_in_bytes;							// all levels
		image_mip_level_info m_levels[cImageMaxMipLevels];		// [0, m_total_levels); the rest zeroed

		image_mip_chain_info() { clear(); }
		void clear();
	};

	// One level's destination. Tight (m_row_pitch_in_blocks_or_pixels 0): at least the level's m_size_in_blocks_or_pixels.
	// With a row pitch (blocks per row, or pixels per row for uncompressed formats; e.g. for Vulkan buffer copies): at least the row, at most twice
	// the largest supported width (32768 pixels or 8192 blocks); PVRTC1 only 0 or the row. The buffer must hold (rows - 1) * pitch + row. Each row's
	// bytes equal the tight output; the padding is never written.
	struct image_mip_level_dst
	{
		void* m_pData;
		uint32_t m_size_in_blocks_or_pixels;
		uint32_t m_row_pitch_in_blocks_or_pixels = 0;	// 0 = tight
	};
#endif

#if BASISD_SUPPORT_IMAGE_INPUT
	// ==============================================================================================
	// Optional JPEG / PNG / WebP / JPEG XL / QOI / TGA / BMP / GIF image input (implemented in basisu_image_transcoder.inl, included at the end of basisu_transcoder.cpp).
	// An adapter between third-party image decoders and the real-time encoders: a single-level LDR image is decoded and encoded to any of the
	// XUASTC LDR transcode targets plus BC2 (BC1/2/3/4/5/7, ASTC LDR 4x4, ETC1, ETC2 RGB/RGBA, EAC R11/RG11, PVRTC1 4bpp RGB/RGBA, RGBA32, RGB565, BGR565, RGBA4444).
	// Block formats are encoded with basisu_rt_encode_image(), the uncompressed formats with the same per-block packing the DDS transcoder uses.
	// The file format is never parsed here: the decoder libraries do that through their public APIs, and their accept/reject decisions are final.
	// Inputs: JPEG (Wuffs, or libjpeg/libjpeg-turbo, which decodes in streamed groups or steps of rows: libjpeg_decode_method), PNG and WebP (Wuffs; lossy and lossless, with alpha),
	// QOI, TGA, BMP and GIF (Wuffs), JPEG XL (libjxl, see below), and raw 8-bit RGBA pixels from the caller (image_format::cRGBA32,
	// image_transcoder::init_rgba32(), see below).
	// libjpeg: JPEGs with more than 256 scans are rejected (a many-scan progressive file is a CPU DoS; valid files have far fewer).
	// The caller states the input format: it's never detected. JPEG, PNG, WebP, QOI, TGA, BMP and GIF: sRGB is always reported (ICC profiles, gamma and EXIF orientation are
	// ignored; Wuffs doesn't report QOI's colorspace byte, so a linear QOI file still reports sRGB).
	// QOI, TGA, BMP, GIF: image_info comes from Wuffs' image config; m_has_alpha is false only if Wuffs reports the first frame opaque (per-format details: wiki).
	// Animated GIF: the first frame only. Pixels the first frame doesn't cover (APNG, GIF) get the background color Wuffs reports for it (GIF: transparent
	// black; PNG: opaque black, or transparent black for a pixel format with alpha, palette or 16 bits); a not fully opaque one makes m_has_alpha true.
	// To get an image's decoded pixels, transcode it to cTFRGBA32 (there's no separate decode call).
	//
	// JPEG XL (image_format::cJXL, BASISD_SUPPORT_IMAGE_DECODER_LIBJXL), LDR only for now:
	//  - Whole image: libjxl decodes the whole image (RGBA, 4 bytes per pixel, plus libjxl's own memory, which a progressive file can make several
	//    times larger) before the first output byte is written; then it takes the same path as a Wuffs image (swizzle, Y flip, mip chain, every target).
	//    A failed decode (corrupt or truncated file, out of memory) returns false with the output untouched. libjxl's accept/reject is final; data
	//    after the image (e.g. metadata boxes) is ignored. Memory: like libjpeg, libjxl manages its own memory; the bound here is the JPEG XL size
	//    limit, BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION (below, default 8192). Read get_image_info() first (dimensions, components) and decide.
	//  - Color: lossy (XYB) images are decoded to 8-bit sRGB by libjxl (wide-gamut lossy images are converted to sRGB, no CMS needed).
	//    Lossless/modular images: the samples as stored, like PNG (ICC profiles and primaries ignored); samples above 8 bits are rounded to 8 bits.
	//    image_info::m_is_srgb is true, except for a lossless image whose original transfer function is linear (then false: pick a linear (UNORM)
	//    target); a lossy image tagged linear is decoded to sRGB and reports true.
	//  - Orientation (the file's EXIF-style orientation field) is applied: image_info reports the upright size (width and height swapped for 5-8),
	//    and y_flip flips the upright image.
	//  - The first frame of an animation (coalesced, as libjxl renders it); multi-layer stills are coalesced into one image; spot colors are rendered.
	//  - Alpha is passed through as stored: a premultiplied file stays premultiplied (image_info::m_alpha_premultiplied). Other extra channels are ignored.
	//  - Gray decodes to R=G=B. JPEG-recompression files decode to pixels (no JPEG reconstruction). CMYK (a black extra channel) is rejected, and
	//    so are images with more than 8 extra channels (alpha counts as one), both as soon as libjxl reports the basic info.
	//  - HDR JPEG XL (float samples, a PQ or HLG transfer function, or linear samples of more than 8 bits; lossy or lossless) isn't supported yet:
	//    get_image_info() and init() succeed with image_info::m_is_hdr true (so callers can tell), is_transcode_format_supported() is false for every
	//    target, and transcode_image_level() / get_mip_chain_info() / transcode_mip_chain() on it return false. That's the file's content, not a
	//    caller error (no assert). Check is_hdr() first. A float image whose color space is only an ICC profile (no color encoding enum) is rejected: get_image_info() and init()
	//    return false (its transfer function can't be known without parsing the profile). An integer (not float) image whose color space is only an
	//    ICC profile isn't detected as HDR even if the profile is PQ or HLG: it decodes as LDR, rounded to 8 bits (ICC profiles are ignored).
	//  - Threading: with cDecodeFlagsAllowJobPool (and a global job pool), libjxl's decode runs on the job pool too (byte-identical output).
	//  - The jpeg_decoder argument is ignored for cJXL (any valid value). libjxl_decode_method doesn't exist: the libjpeg_method argument is ignored.
	// ==============================================================================================


	// libjpeg_decode_method::cGroups: the most decoded image rows (in bytes, width * components per row) it holds at
	// once. Each group of rows is encoded with one basisu_rt_encode_image() call, so this also sets how much work each (possibly multithreaded) call gets.
	// (cStreaming uses BASISU_IMAGE_TRANSCODER_STREAM_MIN_BLOCKS_PER_STEP and BASISU_IMAGE_TRANSCODER_MAX_STREAM_BYTES instead.)
#ifndef BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES
	#define BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES (64U * 1024U * 1024U)
#endif

	// libjpeg_decode_method::cStreaming's compile-time tuning knobs (not options: every value writes the same bytes). Measured on idle 8K-16K JPEG
	// benchmarks.
	// The least blocks per step: a step is max(1, ceil(this / blocks per row)) block rows (at most the image's), encoded by one basisu_rt_encode_image()
	// call (on the calling thread, or as one job pool task). 4096: single threaded streaming is as fast as groups or up to ~2% faster
	// (1024 was 3-11% slower at 8192 wide).
#ifndef BASISU_IMAGE_TRANSCODER_STREAM_MIN_BLOCKS_PER_STEP
	#define BASISU_IMAGE_TRANSCODER_STREAM_MIN_BLOCKS_PER_STEP 4096
#endif
	// Multithreaded streaming: steps (tasks) per thread in each of its two row buffers, T threads (incl. the calling thread) x this steps per buffer, within
	// BASISU_IMAGE_TRANSCODER_MAX_STREAM_BYTES. 8: 4-16 were within ~1% of each other, 1 clearly slower. With 4+ threads a buffer is also capped at
	// max(2T, ceil(the image's steps / 4)) steps, so mid-size images get about 4 buffers and their decode overlaps the encode.
#ifndef BASISU_IMAGE_TRANSCODER_STREAM_STEPS_PER_THREAD
	#define BASISU_IMAGE_TRANSCODER_STREAM_STEPS_PER_THREAD 8
#endif
	// Multithreaded streaming: the most decoded rows (bytes, width * components per row) its two row buffers hold together.
#ifndef BASISU_IMAGE_TRANSCODER_MAX_STREAM_BYTES
	#define BASISU_IMAGE_TRANSCODER_MAX_STREAM_BYTES (32U * 1024U * 1024U)
#endif
	// JPEG XL only: the largest width and height accepted (larger files: get_image_info() and init() return false, info cleared). Default 8192,
	// because libjxl's working memory grows with the image (measured with libjxl 0.11.2 through basisu_image: about 1.1 GB peak for an 8192x8192
	// lossless RGBA file, about 4.3 GB at 16384x16384). Define a larger value (at most BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION) to accept bigger
	// files. JPEG, PNG and WebP are limited by BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION (16384) as before.
#ifndef BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION
	#define BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION 8192
#endif
	static_assert(((uint64_t)(BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION) >= 1) && ((uint64_t)(BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION) <= BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION),
		"BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION must be in [1, BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION]");

	static_assert(((uint64_t)(BASISU_IMAGE_TRANSCODER_STREAM_MIN_BLOCKS_PER_STEP) >= 1) && ((uint64_t)(BASISU_IMAGE_TRANSCODER_STREAM_MIN_BLOCKS_PER_STEP) <= (1ULL << 20)),
		"BASISU_IMAGE_TRANSCODER_STREAM_MIN_BLOCKS_PER_STEP must be in [1, 1 << 20]");
	static_assert(((uint64_t)(BASISU_IMAGE_TRANSCODER_STREAM_STEPS_PER_THREAD) >= 1) && ((uint64_t)(BASISU_IMAGE_TRANSCODER_STREAM_STEPS_PER_THREAD) <= 64),
		"BASISU_IMAGE_TRANSCODER_STREAM_STEPS_PER_THREAD must be in [1, 64]");
	static_assert(((uint64_t)(BASISU_IMAGE_TRANSCODER_MAX_STREAM_BYTES) >= 8192) && ((uint64_t)(BASISU_IMAGE_TRANSCODER_MAX_STREAM_BYTES) <= 0x7FFFFFFFULL),
		"BASISU_IMAGE_TRANSCODER_MAX_STREAM_BYTES must be in [8192, 0x7FFFFFFF]");

	// Adding a value: append it (never renumber; the JS bindings and the C++ tools use these numbers), bump cImageFormatTotal below, and register it in
	// webgl/transcoder/basis_wrappers.cpp (the js_image_format mirror and the image_format enum binding).
	enum class image_format
	{
		cInvalid,
		cJPEG,
		cPNG,	// the first frame of an APNG
		cWebP,	// lossy and lossless; needs BASISU_SUPPORT_WEBP (default 1)
		cJXL,	// JPEG XL via libjxl; needs BASISD_SUPPORT_IMAGE_DECODER_LIBJXL (see above)
		cRGBA32 = 5,	// raw 8-bit RGBA pixels (R first in memory) from the caller: image_transcoder::init_rgba32() only (no decoder; in every build with
					// the image API). Not a file format: get_image_info() and init() with it are caller errors (Debug assert, false); is_image_input_supported() is true.
		cQOI = 6,	// QOI, TGA, BMP and GIF: Wuffs (see above)
		cTGA = 7,
		cBMP = 8,
		cGIF = 9	// the first frame of an animated GIF
	};
	const uint32_t cImageFormatTotal = (uint32_t)image_format::cGIF + 1;	// one past the last image_format value: bump it with the enum

	// Which JPEG decoder to use. PNG, WebP, QOI, TGA, BMP and GIF always use Wuffs, JPEG XL always libjxl (the jpeg_decoder argument is ignored for cJXL).
	enum class jpeg_decoder
	{
		cAuto,		// libjpeg/libjpeg-turbo if compiled in (it streams), else Wuffs
		cWuffs,
		cLibJPEG,	// libjpeg or libjpeg-turbo (whichever the app links)
		cLibJXL,	// only reported (image_info::m_decoder of a JPEG XL image); as an argument it's valid but ignored for cJXL, and not a JPEG decoder
					// (cJPEG with cLibJXL: unsupported, a quiet false)
		cNone		// only reported (image_info::m_decoder of raw cRGBA32 input: no decoder). Never a valid argument (out of range: a caller error).
	};
	// The valid jpeg_decoder arguments are [0, cImageJPEGDecoderArgTotal) (cAuto..cLibJXL). Adding a decoder: bump this, and mirror it in
	// webgl/transcoder/basis_wrappers.cpp.
	const uint32_t cImageJPEGDecoderArgTotal = (uint32_t)jpeg_decoder::cLibJXL + 1;

	// How the libjpeg/libjpeg-turbo JPEG path decodes and encodes (image_transcoder::transcode_image_level()). Ignored by the Wuffs decoders (JPEG via Wuffs,
	// PNG, WebP) and libjxl (JPEG XL). Every method writes byte-identical output; they differ only in speed and temporary memory. With y_flip it is validated (an invalid value
	// is still a caller error) but not honored: every method takes the same whole-image path.
	enum class libjpeg_decode_method
	{
		cAuto,		// the default: cStreaming (less memory, far less single threaded; with the job pool much faster on large images), except cGroups
					// for a block format with the job pool (2+ threads) whose image fits one multithreaded streaming buffer (or one step) and has fewer
					// than twice as many steps as groups' rt_encode bands: nothing would overlap the decode there, and groups bands the encode more
					// finely
		cStreaming,	// steps of block rows are encoded as they are decoded; with the job pool, decoding overlaps the encode (double buffered)
		cGroups		// groups of up to BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES of rows, one basisu_rt_encode_image() call per group
	};

	// image_transcoder swizzle values besides the source channels 0-3 (R,G,B,A). cImageSwizzleDefault: "this output channel's default source", i.e.
	// output channel i reads source channel i (use it instead of a bare -1). cImageSwizzleZero / cImageSwizzleOne: the constants 0 and 255.
	enum { cImageSwizzleDefault = -1, cImageSwizzleZero = 4, cImageSwizzleOne = 5 };

	struct image_info
	{
		image_format m_format;
		jpeg_decoder m_decoder;		// the decoder that reported it (cWuffs, cLibJPEG or cLibJXL; cNone for raw cRGBA32 input)
		uint32_t m_width, m_height;	// JPEG XL: the upright size (after the orientation)
		uint32_t m_num_comps;		// 1 = gray, 2 = gray + alpha, 3 = RGB, 4 = RGB + alpha, from the decoder's own report (raw cRGBA32: always 4)
		bool m_has_alpha;			// m_num_comps == 2 or 4. Conservative: the decoder may report alpha for an image whose pixels are all opaque.
									// Raw cRGBA32 input: EXACT instead, from one scan of the pixels (any A != 255), so it can be false with m_num_comps 4.
									// Describes the file: for a swizzled image use image_transcoder::get_swizzled_has_alpha().
		bool m_is_srgb;				// true (JPEG, PNG, WebP, QOI, TGA, BMP, GIF: no color metadata is read), except a lossless JPEG XL image whose original transfer function
									// is linear (false); lossy JPEG XL images are decoded to sRGB (true). Raw cRGBA32: init_rgba32()'s srgb argument.
		bool m_is_hdr;				// JPEG XL only: an HDR image (not supported yet: no target is supported; m_num_comps 3, m_has_alpha false). Else false.
		bool m_alpha_premultiplied;	// JPEG XL only: the file's alpha is premultiplied (decoded as stored, not converted). Else false (straight alpha).

		image_info() { clear(); }
		void clear();
	};

	// True if fmt (with dec, for JPEG) is compiled into this build (cRGBA32: always true; dec is otherwise unused for it and cJXL). Quiet for any fmt;
	// an out-of-range dec (cNone included) is a caller error (Debug assert, false) for every fmt, cRGBA32 too, as it is for get_image_info() and init(). (Which libjpeg / libjxl was compiled in: get_image_libjpeg_version() /
	// get_image_libjxl_version(), declared below in every build.)
	bool is_image_input_supported(image_format fmt, jpeg_decoder dec = jpeg_decoder::cAuto);

	// Reads only the image header (no pixel decode). Returns false (info cleared) for unsupported or malformed input, a decoder that isn't compiled in,
	// or an image larger than BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION (JPEG XL: BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION, default 8192). Doesn't need basisu_transcoder_init().
	bool get_image_info(const void* pData, uint32_t data_size, image_format fmt, image_info& info, jpeg_decoder dec = jpeg_decoder::cAuto);

	// ---- The mipmap chain ("3D API": image_transcoder::get_mip_chain_info() + transcode_mip_chain()). The single-level transcode_image_level() is
	// separate and unchanged. The shared types (cImageMaxMipLevels, image_mip0_div4_mode, image_mip_level_info, image_mip_chain_info, image_mip_level_dst) are above.

	// image_mip_params::m_srgb_mask: bit i set = output channel i (0-3 = R,G,B,A, AFTER the swizzle) is sRGB encoded and is averaged in linear light.
	enum { cImageMipSRGBMaskNone = 0, cImageMipSRGBMaskRGB = 7, cImageMipSRGBMaskRGBA = 15 };

	// How each level below mip 0 is made from the previous (8-bit) level. Every filter gives the same level sizes (w[k + 1] = max(1, w[k] / 2), the same
	// for h), works per channel with straight alpha, filters sRGB channels (m_srgb_mask) in 16-bit linear, and is integer only (the same bytes on every
	// platform). The separable one (cCR4) centers output x at source 2x + 0.5 (between texels 2x and 2x + 1, like the box's 2x2), reads past
	// the edges with clamp-to-edge addressing, sums unrounded in int32, rounds once, and clamps (its negative lobes overshoot). Unlike the box, it
	// doesn't fold an odd size's leftover last column (row) into the last output: it's reached only by that output's outer tap, so it gets a small
	// weight: -1/16. A 1-wide or 1-high axis is passed through (the weights sum to one).
	// A solid image stays solid with every filter.
	enum class image_mip_filter
	{
		cBox = 0,	// the default: the 2x2 box (3 taps for an odd last column/row), see transcode_mip_chain(). The softer of the two, no ringing.
					// The cheapest (SIMD for linear channels).
		cCR4 = 1	// 4 taps, Catmull-Rom [-1 9 9 -1] / 16 (source texels 2x - 1 .. 2x + 2). Visibly crisper than the box but lets through MORE
					// aliasing than the box: moire and shimmer on fine texture. About 2x the box's arithmetic (optional SIMD: see transcode_mip_chain()).
	};

	// Applied to every level below mip 0, after its filter (m_filter).
	enum class image_mip_fixup
	{
		cNone,
		cNormalizeXYZ	// tangent-space normal map: R,G,B (after the swizzle) are X,Y,Z in [-1, 1] (0 = -1, 255 = +1), renormalized to unit length
						// (integer only; vectors shorter than 1/16 are left as the filtered value). A is untouched. "Output only": the next level is
						// made from the un-normalized level. Normal maps should use mask bits 0-2 clear (linear); set bits are honored literally
						// (the values are converted to linear, averaged, renormalized and converted back), which is almost certainly a mistake.
	};

	struct image_mip_params
	{
		transcoder_texture_format m_fmt;	// any format image_transcoder::is_transcode_format_supported() accepts (default cTFRGBA32)
		uint32_t m_decode_flags;			// as transcode_image_level(), applied per level (default 0)
		int m_swizzle[4];					// as transcode_image_level(): cImageSwizzleDefault (-1), 0-3, cImageSwizzleZero, cImageSwizzleOne (default -1 x 4)
		bool m_y_flip;						// vertical flip of the swizzled image at its native size, before the div4 fix-up: row y = source row H - 1 - y (default false)
		image_mip0_div4_mode m_div4_mode;	// default cNone
		uint32_t m_smallest_dimension;		// >= 1 (default 1): levels are added while max(width, height) > this (basisu's -mip_smallest rule)
		uint32_t m_max_levels;				// the most levels incl. mip 0; 0 (default) = no limit, 1 = mip 0 only
		uint32_t m_srgb_mask;				// 0-15 (default cImageMipSRGBMaskRGB: R,G,B sRGB, A linear)
		image_mip_fixup m_fixup;			// default cNone
		image_mip_filter m_filter;			// default cBox

		image_mip_params() { clear(); }
		void clear();
	};

	class image_transcoder
	{
	public:
		image_transcoder();

		void clear();

		// Reads the header (as get_image_info()).
		// IMPORTANT: pData is BORROWED, not copied. The file bytes must stay valid and unchanged until you're done with this image_transcoder
		// (every transcode call; until clear(), the next init*() or destruction).
		bool init(const void* pData, uint32_t data_size, image_format fmt, jpeg_decoder dec = jpeg_decoder::cAuto);

		// Raw input: the caller's 8-bit RGBA pixels (R,G,B,A in memory, straight alpha), rows row_pitch_in_pixels apart (0 = width). Works in every
		// image-API build (no decoder needed); output is byte-identical to a decoded file with the same pixels.
		// IMPORTANT: the pixels are BORROWED, not copied. The buffer must stay valid and unchanged until you're done with this image_transcoder
		// (every transcode call; until clear(), the next init*() or destruction). Changing it afterwards is not detected (has_alpha is computed
		// at init, and the output would no longer match it). (JS ImageFile.fromRGBA32() copies.)
		// get_info(): cRGBA32, decoder cNone, 4 comps, m_has_alpha exact (any A != 255), m_is_srgb = srgb.
		// Caller errors (Debug assert, false): null pixels, zero or > 16384 width/height, nonzero pitch < width, or (32-bit) a pixel extent that overflows size_t.
		bool init_rgba32(const void* pPixels, uint32_t width, uint32_t height, uint32_t row_pitch_in_pixels = 0, bool srgb = true);

		// No per-file tables: returns whether init() succeeded (mirrors dds_transcoder / ktx2_transcoder).
		bool start_transcoding();

		bool is_valid() const { return m_init_succeeded; }

		const image_info& get_info() const { return m_info; }
		uint32_t get_width() const { return m_info.m_width; }
		uint32_t get_height() const { return m_info.m_height; }
		uint32_t get_levels() const { return 1; }	// the file's single level (for a generated mipmap chain see get_mip_chain_info())
		uint32_t get_has_alpha() const { return m_info.m_has_alpha; }	// the file's alpha (see get_swizzled_has_alpha())
		bool is_srgb() const { return m_info.m_is_srgb; }
		bool is_hdr() const { return m_info.m_is_hdr; }	// HDR JPEG XL (not supported yet: no target is supported); valid after init()
		bool is_alpha_premultiplied() const { return m_info.m_alpha_premultiplied; }	// JPEG XL only: the decoded alpha is premultiplied

		// Does the image swizzled by (swizzle_r, swizzle_g, swizzle_b, swizzle_a) have alpha (see transcode_image_level() for the swizzle)? True if its
		// alpha comes from R, G or B, or is cImageSwizzleZero (all transparent); false for cImageSwizzleOne (opaque); if it comes from A (the default),
		// get_has_alpha() (as conservative: the decoder's report, not a pixel scan). With the identity it equals get_has_alpha(). transcode_image_level()'s alpha-to-opaque flag uses exactly this. Doesn't need basisu_transcoder_init().
		// Caller errors (Debug assert, returns false): the object isn't initialized (init() wasn't called or failed), a value outside [-1, 5]. So
		// false also means "invalid call": check is_valid() and the indices first if that matters.
		bool get_swizzled_has_alpha(
			int swizzle_r = cImageSwizzleDefault, int swizzle_g = cImageSwizzleDefault,
			int swizzle_b = cImageSwizzleDefault, int swizzle_a = cImageSwizzleDefault) const;

		// True for every format listed above (PVRTC1 also needs power of 2 dimensions, checked by transcode_image_level()).
		// Valid after init() (calling before a successful init() is a caller error: Debug asserts, returns false).
		bool is_transcode_format_supported(transcoder_texture_format fmt) const;

		// Decodes the image and encodes it to fmt. The image is decoded inside every call (nothing is cached between calls).
		// Output layout, sizes and pitch: as dds_transcoder::transcode_image_level() (an uncompressed dest may be smaller than the image (clipped) or larger:
		// a wider dest also gets up to 3 edge-replicated pixels past the image's width in each row, as the DDS transcoder;
		// block formats: pitch in blocks >= the blocks per row; PVRTC1: power of 2 dimensions, tight pitch, the 2x2 block minimum below 8x8, the rest of a
		// larger buffer is zeroed). Everything is validated before the first decode or write: a caller error returns false (Debug asserts) with the output untouched.
		// decode_flags: cDecodeFlagsHighQuality, cDecodeFlagsNoFullETC2Encoder, cDecodeFlagsBC7ExactOpaqueAlpha, cDecodeFlagsAllowJobPool (opt-in threading, see
		// transcoder_job_pool), and cDecodeFlagsTranscodeAlphaDataToOpaqueFormats (only when the swizzled image has alpha, get_swizzled_has_alpha(),
		// and only for ETC1, ETC2 RGB and PVRTC1 RGB: they encode the swizzled A instead of RGB; for ETC2 RGB the blocks can differ slightly from the other
		// transcoders' alpha-to-opaque output, which first encodes ETC1 as a hint). Other flags are ignored. basisu_transcoder_init() must have been called.
		// Swizzle (swizzle_r, swizzle_g, swizzle_b, swizzle_a): the source channel (0-3 = R,G,B,A) each output channel R,G,B,A reads, a constant
		// (cImageSwizzleZero: 0, cImageSwizzleOne: 255; e.g. -1,-1,-1,cImageSwizzleOne forces opaque), or cImageSwizzleDefault (-1: output channel i
		// reads source channel i; exactly the same as passing i, for every format). Pipeline, per texel:
		// decode -> expand to RGBA (gray: g,g,g,255; gray + alpha: g,g,g,a; RGB: r,g,b,255) -> swizzle (V[i] = RGBA[swizzle i]) -> Y flip
		// (y_flip only) -> everything else happens on the swizzled (and flipped) image V: the format stores its channels of V (BC4/EAC R11: V.r;
		// BC5/EAC RG11: V.r, V.g; the RGB formats V.rgb; the others V.rgba), and alpha-to-opaque reads V.a. Slots a format doesn't store are ignored
		// (after the range check). Any index may repeat, and every index is valid for every image (A of an image without alpha reads 255). The identity
		// (all default, 0,1,2,3, or any mix of the two) costs nothing. A value outside [-1, 5], in any slot and for any format, is a caller error.
		// Pixels outside a GIF's or APNG's smaller first frame get the background color Wuffs reports (see get_image_info()), then are swizzled like any other pixel.
		// Memory: Wuffs and libjxl decode the whole image (RGBA, plus the decoder's own memory: Wuffs' work buffer, libjxl's buffers). libjpeg streams rows, by libjpeg_method: groups hold up to
		// BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES of rows; streaming single threaded holds one step (BASISU_IMAGE_TRANSCODER_STREAM_MIN_BLOCKS_PER_STEP blocks,
		// at least one block row: under 394 KB), multithreaded two buffers of steps, together at most BASISU_IMAGE_TRANSCODER_MAX_STREAM_BYTES (with
		// 4+ threads also about a quarter of the image each; the cap is never below 2T steps, T the pool's threads); auto (the default) streams, except
		// groups for a block format with the job pool whose image fits one streaming buffer and has fewer than twice as many steps as groups' bands (at
		// the default byte budgets it holds the whole image either way). Progressive
		// JPEGs add libjpeg's own coefficient arrays (about 2 bytes per sample, kept until the end); PVRTC1 adds the whole image (4 bytes per texel).
		// y_flip: the memory cost above doesn't apply to libjpeg: it holds the whole decoded image, width x height x components (1 gray, 3 color) bytes,
		// e.g. about 805 MB for a 16384 x 16384 RGB JPEG, not bounded by BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES / _MAX_STREAM_BYTES. Wuffs holds the whole
		// RGBA image with or without the flip.
		// If the decoder fails partway (a corrupt file, found while streaming with libjpeg), false is returned and the output contents are undefined
		// (with any method; the partly written output may differ between methods, the return value never does). With y_flip, false always means the
		// output is untouched.
		// libjpeg_method: how the libjpeg path decodes and encodes (see libjpeg_decode_method; every method writes the same bytes). Ignored by Wuffs and libjxl. A value
		// other than the enumerators is a caller error. With y_flip it is still validated, but not honored.
		// y_flip: flips the image vertically (row y of the result is row height - 1 - y of the swizzled image), right after the swizzle and before
		// everything else (e.g. for a bottom-left texture origin, as in OpenGL). The flipped image is the source of every later step: the padding of a
		// partial last block row (height not a multiple of 4) repeats the flipped image's last row (= the original's row 0), and a clipped uncompressed
		// dest gets the first rows of the flipped image (flip before clip). With y_flip the whole image is decoded into memory first, for every decoder
		// (libjpeg too: it doesn't stream), and completely, before the first output byte is written. Off (the default): no measurable cost, today's code.
		bool transcode_image_level(
			void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
			transcoder_texture_format fmt,
			uint32_t decode_flags = 0,
			uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			uint32_t output_rows_in_pixels = 0,
			int swizzle_r = cImageSwizzleDefault, int swizzle_g = cImageSwizzleDefault,
			int swizzle_b = cImageSwizzleDefault, int swizzle_a = cImageSwizzleDefault,
			libjpeg_decode_method libjpeg_method = libjpeg_decode_method::cAuto,
			bool y_flip = false) const;

		// ---- The mipmap chain ("3D API"). A separate pipeline from transcode_image_level(), which stays the lean single-level (streaming) path.
		// Pipeline (the output is byte-identical to it, for every format, decoder and thread count):
		//   decode the whole image -> expand to RGBA -> swizzle (as transcode_image_level()) -> optional Y flip (at the native size) -> optional mip-0
		//   divisible-by-4 fix-up (m_div4_mode) = level 0 -> encode -> level k + 1 = filter (m_filter) of the 8-bit level k -> optional fix-up -> encode -> ...
		// Level sizes: w[k + 1] = max(1, w[k] / 2), the same for h. The cr4 filter: see image_mip_filter. The box filter (the default) averages
		// the 2x2 texels at (2x, 2y); for an odd width (height) the last output column (row) also takes the leftover column (row): 3 taps, equal weights (3x3 at an odd x odd corner); a 1-wide (1-high) level averages
		// along the other axis only. Average = (sum + n / 2) / n (integer), per channel, straight alpha (never alpha-weighted). sRGB channels
		// (m_srgb_mask) are converted to 16-bit linear (a 256-entry table), averaged, and converted back exactly rounded (the count of the 255 linear
		// thresholds <= the value: a 4096-entry bucket table built by basisu_transcoder_init() plus one compare); linear channels are averaged as stored.
		// Optional SIMD (byte-identical): the linear channels of the 2x2 boxes (sRGB channels stay scalar) and cCR4's filtering (every channel; sRGB
		// channels are converted to and from 16-bit linear in scalar code). Enabled when basisu_transcoder_init(true) activates SSE 4.1 / WASM SIMD
		// (BASISD_SUPPORT_SSE=1) or AArch64 NEON (BASISD_SUPPORT_NEON=1).
		// Each level is made from the previous 8-bit level (no wider working buffers: the rounding error can compound a little over many levels; for
		// the best mips use a pre-built KTX2/DDS chain). A solid image gives solid levels of the same color (with m_fixup cNone). Single threaded
		// downsample; the encode of each level threads as transcode_image_level() does (cDecodeFlagsAllowJobPool). Level 0 with m_div4_mode cNone equals transcode_image_level() with the same format, flags, swizzle and y_flip, byte for byte;
		// level k equals transcode_image_level() of an image holding the level's RGBA8 texels (= the cTFRGBA32 chain's level k).
		// Memory: the whole RGBA image (4 bytes per level-0 texel) plus one RGBA level-1-sized buffer (1 byte per level-0 texel) reused for every lower
		// level (+1 more with cNormalizeXYZ; cCR4 adds 8 bytes per level-0 column,
		// or 48 with any sRGB channel); PVRTC1 adds one padded
		// image per level below 0 (about 1.3 bytes per level-0 texel; level 0 too if it isn't a multiple of 4 in both dimensions). The div4 fix-up briefly holds the old and the new image. libjpeg_decode_method doesn't apply (the whole
		// image is always decoded); the decoders' own memory comes on top during the decode.

		// Pure arithmetic (no decode, no allocation; doesn't need basisu_transcoder_init()): validates params as transcode_mip_chain() does and fills info.
		// False (info cleared): a caller error (Debug assert: not initialized, unsupported m_fmt, a swizzle value outside [-1, 5], an enum outside its
		// enumerators, m_srgb_mask > 15, m_smallest_dimension 0), or PVRTC1 with a non-power-of-2 level 0 (after the div4 fix-up; no assert).
		bool get_mip_chain_info(const image_mip_params& params, image_mip_chain_info& info) const;

		// Writes every level of the chain: pLevels[k] gets level k (tight: exactly its m_size_in_bytes; with a row pitch, only each row's bytes at
		// its pitch, the padding never written; the rest of a larger buffer is untouched).
		// num_levels must equal get_mip_chain_info()'s m_total_levels. Caller errors (Debug assert, false, nothing written): every one of
		// get_mip_chain_info()'s, basisu_transcoder_init() not called, a null pLevels or level pointer, a wrong num_levels, an invalid row pitch or a
		// level buffer too small for it (see image_mip_level_dst), two level buffers that overlap. False with nothing written also for: PVRTC1
		// non-power-of-2, a corrupt file, out of memory in this path's own allocations (the file is decoded completely and every buffer allocated
		// before the first write) or in level 0's parallel PVRTC1 encode. So false = nothing written, or the library's normal out-of-memory abort (the
		// serial PVRTC1 encoder's own allocation: without the job pool, as in transcode_image_level(), or for a level below 0 whose parallel encode ran
		// out of memory).
		bool transcode_mip_chain(const image_mip_params& params, const image_mip_level_dst* pLevels, uint32_t num_levels) const;

	private:
		const uint8_t* m_pData;			// the file, or init_rgba32()'s pixels
		uint32_t m_data_size;			// the file's size (0 for init_rgba32())
		uint32_t m_raw_pitch;			// init_rgba32(): the row pitch in pixels (0 otherwise)
		image_info m_info;
		bool m_init_succeeded;
	};
#endif // BASISD_SUPPORT_IMAGE_INPUT

#if BASISD_SUPPORT_HDR_IMAGE_INPUT
	// ==============================================================================================
	// HDR image input (implemented in basisu_hdr_image_transcoder.inl, included near the end of basisu_transcoder.cpp): raw 32-bit float or half-float
	// RGB(A) pixels, encoded in real time to cTFBC6H (unsigned), cTFASTC_HDR_4x4_RGBA, cTFRGB_HALF, cTFRGBA_HALF or cTFRGB_9E5, optionally with a
	// mipmap chain. The HDR counterpart of image_transcoder, with the same method names and conventions.
	// Raw pixels only: nothing here reads a file format (the app decodes its .exr, .hdr etc. itself). The values are linear light, and are stored as they are
	// (no exposure, tone mapping or color conversion).
	//
	// Pipeline: sanitize each R,G,B sample to [0, 65504] -> optional Y flip -> optional mip-0 divisible-by-4 fix-up = level 0; level k + 1 = 2x2 box of
	// level k (in float); each level is encoded, clamped to the format's own maximum (hdr_image_get_max_value()).
	// Sanitize: NaN, negative values and -0 become 0; values above 65504 (the largest finite half), +Inf included, become 65504.
	// Every format here is unsigned and has no alpha: the input's A is never read (it may be anything), and cTFRGBA_HALF's and ASTC's A is always 1.0.
	// ==============================================================================================

	// The per-format maximum encodable values (the encode-time clamps).
	const uint32_t cHDRImageMaxHalfBits = MAX_HALF_FLOAT_AS_INT_BITS;				// cTFRGB_HALF, cTFRGBA_HALF, cTFBC6H; also the input's clamp
	const float cHDRImageMaxHalf = 65504.0f;										// the same as a float (MAX_HALF_FLOAT)
	const float cHDRImageMaxRGB9E5 = (float)astc_helpers::MAX_RGB9E5;				// cTFRGB_9E5: 65408
	const uint32_t cHDRImageMaxASTCHDR4x4Bits = 0x7BF6;								// cTFASTC_HDR_4x4_RGBA, as a half (astc_hdr_4x4_rt::MAX_ENCODABLE_HALF)
	const float cHDRImageMaxASTCHDR4x4 = 65216.0f;									// the same as a float (astc_hdr_4x4_rt::MAX_ENCODABLE_VALUE)

	// The largest value fmt can hold: brighter input is clamped to it. (ASTC HDR 4x4: an upper bound. High-contrast blocks top out a little lower, see
	// basisu_astc_hdr_4x4_rt_enc.h.) Also the "is this format supported?" query: 0, quietly, for any other fmt. Doesn't need an object or basisu_transcoder_init().
	float hdr_image_get_max_value(transcoder_texture_format fmt);

	enum class hdr_image_pixel_type
	{
		cFloat32 = 0,
		cHalf = 1
	};

	struct hdr_image_mip_params
	{
		transcoder_texture_format m_fmt;	// any format hdr_image_transcoder::is_transcode_format_supported() accepts (default cTFRGBA_HALF)
		uint32_t m_decode_flags;			// as hdr_image_transcoder::transcode_image_level(), applied per level (default 0)
		bool m_y_flip;						// vertical flip of the image at its native size, before the div4 fix-up: row y = source row H - 1 - y (default false)
		image_mip0_div4_mode m_div4_mode;	// default cNone
		uint32_t m_smallest_dimension;		// >= 1 (default 1): levels are added while max(width, height) > this (basisu's -mip_smallest rule)
		uint32_t m_max_levels;				// the most levels incl. mip 0; 0 (default) = no limit, 1 = mip 0 only

		hdr_image_mip_params() { clear(); }
		void clear();
	};

	class hdr_image_transcoder
	{
	public:
		hdr_image_transcoder();

		void clear();

		// Raw input: 32-bit float or half pixels, num_comps 3 (RGB) or 4 (RGBA, A is ignored) samples each, rows row_pitch_in_pixels apart (0 = width).
		// IMPORTANT: the pixels are BORROWED, not copied. The buffer must stay valid and unchanged until you're done with this hdr_image_transcoder (every
		// transcode call; until clear(), the next init*() or destruction), and no output buffer may overlap it.
		// Doesn't need basisu_transcoder_init(). The pixels aren't read before a transcode, and the padding between rows never is.
		// Caller errors (Debug assert, false): null pixels, zero or > 16384 width/height, num_comps not 3 or 4, nonzero pitch < width, or (32-bit) a pixel
		// extent that overflows size_t. A failed init clears the object: if it was valid, it no longer is.
		bool init_float32(const float* pPixels, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t row_pitch_in_pixels = 0);
		bool init_half(const half_float* pPixels, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t row_pitch_in_pixels = 0);

		bool is_valid() const { return m_init_succeeded; }
		uint32_t get_width() const { return m_width; }
		uint32_t get_height() const { return m_height; }
		uint32_t get_num_comps() const { return m_num_comps; }
		hdr_image_pixel_type get_pixel_type() const { return m_pixel_type; }

		// True for the five formats listed above once init_*() succeeded. Quiet for any fmt after init_*(); calling before a successful init_*() is a caller error (Debug asserts, returns false).
		bool is_transcode_format_supported(transcoder_texture_format fmt) const;

		// ---- A single level

		// The size of transcode_image_level()'s tight output in bytes (divide by basis_get_bytes_per_block_or_pixel() for its blocks or pixels). Equals
		// get_mip_chain_info()'s level 0 size, and basis_compute_transcoded_image_size_in_bytes() of the (div4 padded) size.
		// 0: a caller error (Debug assert), as get_mip_chain_info()'s. Doesn't need basisu_transcoder_init().
		uint32_t get_image_level_size_in_bytes(transcoder_texture_format fmt, image_mip0_div4_mode div4_mode = image_mip0_div4_mode::cNone) const;

		// Encodes the image to fmt: exactly level 0 of transcode_mip_chain() with the same format, flags, div4_mode and y_flip, byte for byte.
		// output_blocks_buf_size_in_blocks_or_pixels and output_row_pitch_in_blocks_or_pixels (0 = tight): as image_mip_level_dst. The padding is never written.
		// output_rows_in_pixels: 0, or the dest's rows, at least the level's height after the div4 fix-up, for block formats too
		// (it's only checked: unlike image_transcoder, nothing is clipped).
		// decode_flags: cDecodeFlagsHighQuality (BC6H: also tries 2-subset blocks; ASTC HDR 4x4: 2 least-squares passes + weight refinement; slower) and cDecodeFlagsAllowJobPool (opt-in threading, see
		// transcoder_job_pool; the output is the same at any thread count). Other flags are ignored.
		// div4_mode, y_flip: see transcode_mip_chain(). y_flip is last, as image_transcoder's. There are no swizzle arguments, and div4_mode
		// is a scoped enum, so an image_transcoder call with swizzles doesn't compile here.
		// Caller errors (Debug assert, false, nothing written): transcode_mip_chain()'s, or output_rows_in_pixels nonzero and too small.
		// basisu_transcoder_init() must have been called. Allocates nothing.
		bool transcode_image_level(
			void* pOutput_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
			transcoder_texture_format fmt,
			uint32_t decode_flags = 0,
			uint32_t output_row_pitch_in_blocks_or_pixels = 0,
			uint32_t output_rows_in_pixels = 0,
			image_mip0_div4_mode div4_mode = image_mip0_div4_mode::cNone,
			bool y_flip = false) const;

		// ---- The mipmap chain
		// Level sizes: w[k + 1] = max(1, w[k] / 2), the same for h. The box averages the 2x2 texels at (2x, 2y); for an odd width (height) the last output
		// column (row) also takes the leftover one: 3 taps, equal weights; a 1-wide (1-high) level averages along the other axis only. Each level is made from
		// the previous one in float (sums in double), so a solid image gives solid levels of exactly the same color.
		// Optional SIMD (bit-exact): plain 2x2 box rows (level 0->1 from float32/half RGB/RGBA without div4 resize, and subsequent packed float RGB levels;
		// odd edges and div4-resized level 0 stay scalar). Enabled when basisu_transcoder_init(true) activates SSE 4.1 / WASM SIMD (BASISD_SUPPORT_SSE=1)
		// or AArch64 NEON (BASISD_SUPPORT_NEON=1).
		// Y flip: row y of the result is row H - 1 - y of the image (e.g. for a bottom-left texture origin, as in OpenGL). The flipped image is the
		// source of every later step, so the cReplicate fix-up and the padding of a partial last block row repeat its last row (the original's row 0).
		// Memory: one float RGB level-1-sized buffer (about 3 bytes per level-0 texel, 6 if the image is 1 texel wide or high); level 0 is encoded directly from the caller's pixels.

		// Pure arithmetic (no allocation; doesn't need basisu_transcoder_init()): validates params as transcode_mip_chain() does and fills info.
		// False (info cleared) is a caller error (Debug assert): not initialized, unsupported m_fmt, an invalid m_div4_mode, or m_smallest_dimension 0.
		bool get_mip_chain_info(const hdr_image_mip_params& params, image_mip_chain_info& info) const;

		// Writes every level of the chain: pLevels[k] gets level k (tight: exactly its m_size_in_bytes; with a row pitch, only each row's bytes at
		// its pitch, the padding never written; the rest of a larger buffer is untouched).
		// num_levels must equal get_mip_chain_info()'s m_total_levels. Caller errors (Debug assert, false, nothing written): every one of
		// get_mip_chain_info()'s, basisu_transcoder_init() not called, a null pLevels or level pointer, a wrong num_levels, an invalid row pitch or a
		// level buffer too small for it (see image_mip_level_dst), two level buffers that overlap. False with nothing written also for out of memory.
		// The one exception: if the ASTC HDR 4x4 encoder failed internally (it never should: Debug assert), false is returned and the output is undefined.
		// The object isn't modified, so several threads may transcode from one object at the same time.
		bool transcode_mip_chain(const hdr_image_mip_params& params, const image_mip_level_dst* pLevels, uint32_t num_levels) const;

	private:
		const void* m_pPixels;
		uint32_t m_width, m_height, m_num_comps;
		uint32_t m_row_pitch;			// in pixels, >= m_width
		hdr_image_pixel_type m_pixel_type;
		bool m_init_succeeded;

		bool init(const void* pPixels, hdr_image_pixel_type pixel_type, uint32_t width, uint32_t height, uint32_t num_comps, uint32_t row_pitch_in_pixels);
		const char* validate(const hdr_image_mip_params& params, image_mip_chain_info& info) const;
		bool transcode(const hdr_image_mip_params& params, const image_mip_level_dst* pLevels, uint32_t num_levels, uint32_t output_rows_in_pixels, const char* pWho) const;
	};
#endif // BASISD_SUPPORT_HDR_IMAGE_INPUT

	// Image input: identifies the libjpeg this build was compiled against (its jpeglib.h, at compile time): "libjpeg-turbo <version>"
	// (e.g. "libjpeg-turbo 3.2.1"), or "libjpeg <major>.<minor>" for IJG libjpeg (e.g. "libjpeg 9.6" for 9f). "" when
	// BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG is 0, including builds without any image input. Declared in every build; never null.
	const char* get_image_libjpeg_version();

	// Image input: identifies the libjxl this build was compiled against (its jxl/version.h, at compile time), e.g. "libjxl 0.13.0". "" when
	// BASISD_SUPPORT_IMAGE_DECODER_LIBJXL is 0, including builds without any image input. Declared in every build; never null.
	const char* get_image_libjxl_version();

	// The transcoder build configuration this translation unit sees (feature macros, and the sizes of the main classes), so two builds of the
	// transcoder that must agree can be compared: e.g. basisu_api_test's own copy vs. the library's (basisu::get_lib_transcoder_config_fingerprint()).
	// Static (internal linkage) and meant to be evaluated at compile time in each TU, so each TU gets its own value even in unoptimized builds.
	// The per-target BASISD_SUPPORT_* defaults live in basisu_transcoder.cpp and derive only from fingerprinted macros or the toolchain, so
	// only an explicit 0 (-D...=0) is a difference here. BASISD_SUPPORT_IMAGE_INPUT and BASISD_SUPPORT_HDR_IMAGE_INPUT (defaulted above) are fingerprinted as seen; bit 26
	// fingerprints effective BASISD_TRANSCODER_NEON (defined in basisu.h), and bit 28 fingerprints BASISU_DEBUG_CHECKS. Not covered: behavior-only macros
	// (BASISD_IS_BIG_ENDIAN, BASISD_USE_UNALIGNED_WORD_READS, the BASISU_XUASTC_LDR_* thresholds, BASISU_VECTOR_FORCE_CHECKING).
	static constexpr uint64_t get_build_config_fingerprint()
	{
		static_assert(sizeof(basisu_transcoder) < (1U << 18), "the fingerprint's basisu_transcoder size field is 18 bits");
#if BASISD_SUPPORT_KTX2
		static_assert(sizeof(ktx2_transcoder) < (1U << 17), "the fingerprint's ktx2_transcoder size field is 17 bits");
#endif
		return (uint64_t)BASISD_SUPPORT_KTX2 | ((uint64_t)BASISD_SUPPORT_KTX2_ZSTD << 1) | ((uint64_t)BASISD_SUPPORT_XUASTC << 2) | ((uint64_t)BASISD_SUPPORT_SSE << 3)
#if defined(BASISD_SUPPORT_DXT1) && !BASISD_SUPPORT_DXT1
			| (1ull << 4)
#endif
#if defined(BASISD_SUPPORT_DXT5A) && !BASISD_SUPPORT_DXT5A
			| (1ull << 5)
#endif
#if defined(BASISD_SUPPORT_BC7) && !BASISD_SUPPORT_BC7
			| (1ull << 6)
#endif
#if defined(BASISD_SUPPORT_BC7_MODE5) && !BASISD_SUPPORT_BC7_MODE5
			| (1ull << 7)
#endif
#if defined(BASISD_SUPPORT_PVRTC1) && !BASISD_SUPPORT_PVRTC1
			| (1ull << 8)
#endif
#if defined(BASISD_SUPPORT_ETC2_EAC_A8) && !BASISD_SUPPORT_ETC2_EAC_A8
			| (1ull << 9)
#endif
#if defined(BASISD_SUPPORT_UASTC) && !BASISD_SUPPORT_UASTC
			| (1ull << 10)
#endif
#if defined(BASISD_SUPPORT_ASTC) && !BASISD_SUPPORT_ASTC
			| (1ull << 11)
#endif
#if defined(BASISD_SUPPORT_ATC) && !BASISD_SUPPORT_ATC
			| (1ull << 12)
#endif
#if defined(BASISD_SUPPORT_ETC2_EAC_RG11) && !BASISD_SUPPORT_ETC2_EAC_RG11
			| (1ull << 13)
#endif
#if defined(BASISD_SUPPORT_ASTC_HIGHER_OPAQUE_QUALITY) && !BASISD_SUPPORT_ASTC_HIGHER_OPAQUE_QUALITY
			| (1ull << 14)
#endif
#if defined(BASISD_SUPPORT_FXT1) && !BASISD_SUPPORT_FXT1
			| (1ull << 15)
#endif
#if defined(BASISD_SUPPORT_PVRTC2) && !BASISD_SUPPORT_PVRTC2
			| (1ull << 16)
#endif
#if defined(BASISD_SUPPORT_UASTC_HDR) && !BASISD_SUPPORT_UASTC_HDR
			| (1ull << 17)
#endif
#if defined(BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC) && !BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC
			| (1ull << 18)
#endif
#if defined(BASISD_ENABLE_DEBUG_FLAGS) && BASISD_ENABLE_DEBUG_FLAGS
			| (1ull << 19)
#endif
#if defined(BASISU_NO_HEADER_OR_DATA_CRC16_CHECKS) && BASISU_NO_HEADER_OR_DATA_CRC16_CHECKS
			| (1ull << 20)
#endif
#if defined(BASISD_SUPPORT_FULL_ETC2_ENCODER) && !BASISD_SUPPORT_FULL_ETC2_ENCODER
			| (1ull << 21)
#endif
#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS
			| (1ull << 22)
#endif
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG
			| (1ull << 23)
#endif
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
			| (1ull << 24)
#endif
			| ((uint64_t)BASISD_SUPPORT_IMAGE_INPUT << 25)
#if BASISD_TRANSCODER_NEON
			| (1ull << 26)
#endif
			| ((uint64_t)BASISD_SUPPORT_HDR_IMAGE_INPUT << 27)
#if BASISU_DEBUG_CHECKS
			| (1ull << 28)
#endif
			| ((uint64_t)sizeof(basisu_transcoder) << 29)
#if BASISD_SUPPORT_KTX2
			| ((uint64_t)sizeof(ktx2_transcoder) << 47)
#endif
			;
	}

} // namespace basist

