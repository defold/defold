// basisu_transcoder_internal.h - Universal texture format transcoder library.
// Copyright (C) 2019-2026 Binomial LLC. All Rights Reserved.
//
// Important: If compiling with gcc, be sure strict aliasing is disabled: -fno-strict-aliasing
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

#ifdef _MSC_VER
#pragma warning (disable: 4127) //  conditional expression is constant
#endif

// v1.50: Added UASTC HDR 4x4 support
// v1.60: Added RDO ASTC HDR 6x6 and intermediate support
// v1.65: Added ASTC LDR 4x4-12x12 and XUASTC LDR 4x4-12x12 (not publically released)
// v2.00: Added unified effort/quality options across all formats, fast direct transcoding of XUASTC 4x4/6x6/8x6 to BC7, adaptive deblocking, ZStd or arithmetic profiles, weight grid DCT
// v2.10: Khronos modifications to KTX2 file format for UASTC HDR 6x6i support for KTX-Software compatiblity (we're also modifying how XUASTC LDR files use KTX2 to be compatible)
// v2.50: SCD, in-loop deblocking, standardized deblocking operator astcf encoder, bc7->astc 4x4 transcoder, astc ldr 4x4 encoder using bc7f->transcoding, astc ldr encoder optimizations, XUBC7 format, DDS transcoding/unpacking/info support
// v3.00: threaded XUASTC LDR decoding, WASM SIMD support, BC4/BC5/EAC R11/RG11 transcode channel selection (channel0/channel1, -1 = auto (the default); explicit channels honoured incl. ETC1S); BC5/RG11 default R,A for basisu-written .ktx2/.basis files with alpha, else R,G
#define BASISD_LIB_VERSION 300
#define BASISD_VERSION_STRING "03.00"

#include "basisu.h"
#include "basisu_astc_helpers.h"

#ifndef BASISU_DEBUG_CHECKS
#error "BASISU_DEBUG_CHECKS must be defined before this point (include basisu.h first)"
#endif

#if BASISU_DEBUG_CHECKS
#define BASISD_BUILD_DEBUG
#else
#define BASISD_BUILD_RELEASE
#endif

#if defined(_MSC_VER) && !defined(__clang__) && ((defined(_M_X64) && !defined(_M_ARM64EC)) || defined(_M_IX86) || (defined(_M_ARM64) && !defined(_M_ARM64EC) && (_MSC_VER >= 1931)))
	#include <intrin.h>
#endif

#define BASISD_znew (z = 36969 * (z & 65535) + (z >> 16))

// PVRTC1 output requested for a non-power of 2 image: the format isn't available at that size, which isn't a parameter error, so the transcoders and
// the C API return false with a devel message and don't assert. (To treat it as a caller error with a Debug assert, define this as BASIST_ASSERT_CALLER_ERROR().)
#define BASISU_PVRTC1_NPOT_CALLER_ERROR() ((void)0)

namespace basisu
{
	extern bool g_debug_printf;
}

namespace basist
{
	// ============================================================================================================
	// Unified, architecture-optimal 16/32/64-bit population count helpers
	// ============================================================================================================
	// Runtime x86/x64 CPUID POPCNT flag (default false until basisu_transcoder_init() runs).
	// Safe to call popcount16/32/64() BEFORE basisu_transcoder_init(): baseline x86/x64 builds fall back to
	// branchless SWAR when false, while compile-time POPCNT targets (ARM64, WASM, -mpopcnt/-mavx/-mavx2) always
	// emit hardware instructions with zero runtime branch. Independent of use_simd_if_available (bit-identical).
	extern bool g_transcoder_has_popcnt;

	// Portable branchless SWAR population counts (always safe, zero HW dependencies).
	// popcount16_swar() counts set bits in the low 16 bits of x (upper 16 bits are ignored).
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount16_swar(uint32_t x) noexcept
	{
		x &= 0xFFFFu;
		x = x - ((x >> 1) & 0x5555u);
		x = (x & 0x3333u) + ((x >> 2) & 0x3333u);
		x = (x + (x >> 4)) & 0x0F0Fu;
		return (x + (x >> 8)) & 0x1Fu;
	}

	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount32_swar(uint32_t x) noexcept
	{
		x = x - ((x >> 1) & 0x55555555u);
		x = (x & 0x33333333u) + ((x >> 2) & 0x33333333u);
		return (((x + (x >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24;
	}

	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount64_swar(uint64_t x) noexcept
	{
		x = x - ((x >> 1) & 0x5555555555555555ULL);
		x = (x & 0x3333333333333333ULL) + ((x >> 2) & 0x3333333333333333ULL);
		return static_cast<uint32_t>((((x + (x >> 4)) & 0x0F0F0F0F0F0F0F0FULL) * 0x0101010101010101ULL) >> 56);
	}

	// Internal compile-time mode classification:
	//   2 = compile-time guaranteed hardware POPCNT (zero runtime branch)
	//   1 = runtime CPUID-gated x86/x64 hardware POPCNT (checks g_transcoder_has_popcnt)
	//   0 = portable branchless SWAR only
#if (defined(__clang__) || defined(__GNUC__)) && ( \
	(defined(__aarch64__) && !defined(__EMSCRIPTEN__) && !defined(__wasm__)) || \
	defined(__wasm__) || defined(__EMSCRIPTEN__) || \
	(!defined(__EMSCRIPTEN__) && !defined(__wasm__) && !defined(_M_ARM64EC) && (defined(__i386__) || defined(__x86_64__)) && defined(__POPCNT__)))
	#define BASISD_POPCNT_MODE 2
	[[maybe_unused]] static BASISU_FORCE_INLINE bool has_hw_popcnt() noexcept { return true; }
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount16_hw(uint32_t x) noexcept { return static_cast<uint32_t>(__builtin_popcount(x & 0xFFFFu)); }
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount32_hw(uint32_t x) noexcept { return static_cast<uint32_t>(__builtin_popcount(x)); }
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount64_hw(uint64_t x) noexcept { return static_cast<uint32_t>(__builtin_popcountll(static_cast<unsigned long long>(x))); }

#elif defined(_MSC_VER) && !defined(__clang__) && defined(_M_ARM64) && !defined(_M_ARM64EC) && (_MSC_VER >= 1931)
	#define BASISD_POPCNT_MODE 2
	[[maybe_unused]] static BASISU_FORCE_INLINE bool has_hw_popcnt() noexcept { return true; }
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount16_hw(uint32_t x) noexcept { return static_cast<uint32_t>(_CountOneBits(static_cast<unsigned long>(x & 0xFFFFu))); }
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount32_hw(uint32_t x) noexcept { return static_cast<uint32_t>(_CountOneBits(static_cast<unsigned long>(x))); }
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount64_hw(uint64_t x) noexcept { return static_cast<uint32_t>(_CountOneBits64(static_cast<unsigned __int64>(x))); }

#elif defined(_MSC_VER) && !defined(__clang__) && defined(_M_X64) && !defined(_M_ARM64EC)
	#if defined(__POPCNT__) || defined(__AVX2__)
		#define BASISD_POPCNT_MODE 2
		[[maybe_unused]] static BASISU_FORCE_INLINE bool has_hw_popcnt() noexcept { return true; }
	#else
		#define BASISD_POPCNT_MODE 1
		[[maybe_unused]] static BASISU_FORCE_INLINE bool has_hw_popcnt() noexcept { return g_transcoder_has_popcnt; }
	#endif
	// Precondition: call *_hw only when has_hw_popcnt() is true. Uses 32-bit __popcnt (not __popcnt16) to avoid partial-register stalls.
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount16_hw(uint32_t x) noexcept { return static_cast<uint32_t>(__popcnt(x & 0xFFFFu)); }
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount32_hw(uint32_t x) noexcept { return static_cast<uint32_t>(__popcnt(x)); }
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount64_hw(uint64_t x) noexcept { return static_cast<uint32_t>(__popcnt64(x)); }

#elif defined(_MSC_VER) && !defined(__clang__) && defined(_M_IX86)
	#if defined(__POPCNT__) || defined(__AVX2__)
		#define BASISD_POPCNT_MODE 2
		[[maybe_unused]] static BASISU_FORCE_INLINE bool has_hw_popcnt() noexcept { return true; }
	#else
		#define BASISD_POPCNT_MODE 1
		[[maybe_unused]] static BASISU_FORCE_INLINE bool has_hw_popcnt() noexcept { return g_transcoder_has_popcnt; }
	#endif
	// Precondition: call *_hw only when has_hw_popcnt() is true. Uses 32-bit __popcnt (not __popcnt16) to avoid partial-register stalls.
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount16_hw(uint32_t x) noexcept { return static_cast<uint32_t>(__popcnt(x & 0xFFFFu)); }
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount32_hw(uint32_t x) noexcept { return static_cast<uint32_t>(__popcnt(x)); }
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount64_hw(uint64_t x) noexcept
	{
		return static_cast<uint32_t>(__popcnt(static_cast<uint32_t>(x)) + __popcnt(static_cast<uint32_t>(x >> 32)));
	}

#elif (defined(__clang__) || defined(__GNUC__)) && !defined(__EMSCRIPTEN__) && !defined(__wasm__) && !defined(_M_ARM64EC) && defined(__x86_64__)
	#define BASISD_POPCNT_MODE 1
	[[maybe_unused]] static BASISU_FORCE_INLINE bool has_hw_popcnt() noexcept { return g_transcoder_has_popcnt; }
	// Precondition: call *_hw only when has_hw_popcnt() is true.
	// volatile prevents the optimizer from speculatively hoisting popcnt across the runtime CPUID check.
	// Dual-dialect syntax ({AT&T|Intel}) works under both default AT&T and -masm=intel.
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount16_hw(uint32_t x) noexcept
	{
		uint32_t r;
		const uint32_t v = x & 0xFFFFu;
		__asm__ volatile("{popcntl %1, %0|popcnt %0, %1}" : "=r"(r) : "rm"(v) : "cc");
		return r;
	}
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount32_hw(uint32_t x) noexcept
	{
		uint32_t r;
		__asm__ volatile("{popcntl %1, %0|popcnt %0, %1}" : "=r"(r) : "rm"(x) : "cc");
		return r;
	}
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount64_hw(uint64_t x) noexcept
	{
		uint64_t r;
		__asm__ volatile("{popcntq %1, %0|popcnt %0, %1}" : "=r"(r) : "rm"(x) : "cc");
		return static_cast<uint32_t>(r);
	}

#elif (defined(__clang__) || defined(__GNUC__)) && !defined(__EMSCRIPTEN__) && !defined(__wasm__) && !defined(_M_ARM64EC) && defined(__i386__)
	#define BASISD_POPCNT_MODE 1
	[[maybe_unused]] static BASISU_FORCE_INLINE bool has_hw_popcnt() noexcept { return g_transcoder_has_popcnt; }
	// Precondition: call *_hw only when has_hw_popcnt() is true.
	// volatile prevents the optimizer from speculatively hoisting popcnt across the runtime CPUID check.
	// Dual-dialect syntax ({AT&T|Intel}) works under both default AT&T and -masm=intel.
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount16_hw(uint32_t x) noexcept
	{
		uint32_t r;
		const uint32_t v = x & 0xFFFFu;
		__asm__ volatile("{popcntl %1, %0|popcnt %0, %1}" : "=r"(r) : "rm"(v) : "cc");
		return r;
	}
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount32_hw(uint32_t x) noexcept
	{
		uint32_t r;
		__asm__ volatile("{popcntl %1, %0|popcnt %0, %1}" : "=r"(r) : "rm"(x) : "cc");
		return r;
	}
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount64_hw(uint64_t x) noexcept
	{
		uint32_t lo, hi;
		const uint32_t xlo = static_cast<uint32_t>(x);
		const uint32_t xhi = static_cast<uint32_t>(x >> 32);
		__asm__ volatile("{popcntl %1, %0|popcnt %0, %1}" : "=r"(lo) : "rm"(xlo) : "cc");
		__asm__ volatile("{popcntl %1, %0|popcnt %0, %1}" : "=r"(hi) : "rm"(xhi) : "cc");
		return lo + hi;
	}

#else
	#define BASISD_POPCNT_MODE 0
	[[maybe_unused]] static BASISU_FORCE_INLINE bool has_hw_popcnt() noexcept { return false; }
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount16_hw(uint32_t x) noexcept { return popcount16_swar(x); }
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount32_hw(uint32_t x) noexcept { return popcount32_swar(x); }
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount64_hw(uint64_t x) noexcept { return popcount64_swar(x); }
#endif

	// Zero-overhead hot-loop popcount dispatch:
	//   basist::with_popcount_ops([&](auto pop) { ... pop.pop16(x) / pop.pop32(x) / pop.pop64(x) ... });
	// Branches once before entering the loop in runtime CPUID mode (MODE 1), and instantiates only the
	// active backend with zero runtime branch or code bloat in compile-time HW (MODE 2) and SWAR (MODE 0) modes.
	struct popcount_hw_ops
	{
		static BASISU_FORCE_INLINE uint32_t pop16(uint32_t x) noexcept { return popcount16_hw(x); }
		static BASISU_FORCE_INLINE uint32_t pop32(uint32_t x) noexcept { return popcount32_hw(x); }
		static BASISU_FORCE_INLINE uint32_t pop64(uint64_t x) noexcept { return popcount64_hw(x); }
	};

	struct popcount_swar_ops
	{
		static BASISU_FORCE_INLINE uint32_t pop16(uint32_t x) noexcept { return popcount16_swar(x); }
		static BASISU_FORCE_INLINE uint32_t pop32(uint32_t x) noexcept { return popcount32_swar(x); }
		static BASISU_FORCE_INLINE uint32_t pop64(uint64_t x) noexcept { return popcount64_swar(x); }
	};

#if defined(_MSC_VER) && !defined(__clang__) && (BASISD_POPCNT_MODE == 1)
	// Prevent MSVC /O2 / /GL from if-converting or speculatively hoisting __popcnt/__popcnt64
	// above the runtime g_transcoder_has_popcnt check on pre-POPCNT CPUs.
	[[maybe_unused]] static inline __declspec(noinline) uint32_t popcount16_hw_guarded(uint32_t x) noexcept { return popcount16_hw(x); }
	[[maybe_unused]] static inline __declspec(noinline) uint32_t popcount32_hw_guarded(uint32_t x) noexcept { return popcount32_hw(x); }
	[[maybe_unused]] static inline __declspec(noinline) uint32_t popcount64_hw_guarded(uint64_t x) noexcept { return popcount64_hw(x); }

	template <typename Fn>
	[[maybe_unused]] static inline __declspec(noinline) auto invoke_popcount_hw_ops(Fn& fn)
	{
		return fn(popcount_hw_ops{});
	}
#endif

	template <typename Fn>
	[[maybe_unused]] static BASISU_FORCE_INLINE auto with_popcount_ops(Fn&& fn)
	{
#if BASISD_POPCNT_MODE == 2
		return fn(popcount_hw_ops{});
#elif BASISD_POPCNT_MODE == 1
	#if defined(_MSC_VER) && !defined(__clang__)
		if (g_transcoder_has_popcnt)
			return invoke_popcount_hw_ops(fn);
		return fn(popcount_swar_ops{});
	#else
		if (g_transcoder_has_popcnt)
			return fn(popcount_hw_ops{});
		return fn(popcount_swar_ops{});
	#endif
#else
		return fn(popcount_swar_ops{});
#endif
	}

	// Everyday population count helpers (low 16 bits for popcount16; full width for popcount32/64).
	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount16(uint32_t x) noexcept
	{
#if BASISD_POPCNT_MODE == 2
		return popcount16_hw(x);
#elif BASISD_POPCNT_MODE == 1
	#if defined(_MSC_VER) && !defined(__clang__)
		if (g_transcoder_has_popcnt)
			return popcount16_hw_guarded(x);
		return popcount16_swar(x);
	#else
		return g_transcoder_has_popcnt ? popcount16_hw(x) : popcount16_swar(x);
	#endif
#else
		return popcount16_swar(x);
#endif
	}

	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount32(uint32_t x) noexcept
	{
#if BASISD_POPCNT_MODE == 2
		return popcount32_hw(x);
#elif BASISD_POPCNT_MODE == 1
	#if defined(_MSC_VER) && !defined(__clang__)
		if (g_transcoder_has_popcnt)
			return popcount32_hw_guarded(x);
		return popcount32_swar(x);
	#else
		return g_transcoder_has_popcnt ? popcount32_hw(x) : popcount32_swar(x);
	#endif
#else
		return popcount32_swar(x);
#endif
	}

	[[maybe_unused]] static BASISU_FORCE_INLINE uint32_t popcount64(uint64_t x) noexcept
	{
#if BASISD_POPCNT_MODE == 2
		return popcount64_hw(x);
#elif BASISD_POPCNT_MODE == 1
	#if defined(_MSC_VER) && !defined(__clang__)
		if (g_transcoder_has_popcnt)
			return popcount64_hw_guarded(x);
		return popcount64_swar(x);
	#else
		return g_transcoder_has_popcnt ? popcount64_hw(x) : popcount64_swar(x);
	#endif
#else
		return popcount64_swar(x);
#endif
	}

	// Low-level formats directly supported by the transcoder (other supported texture formats are combinations of these low-level block formats).
	// You probably don't care about these enum's unless you are going pretty low-level and calling the transcoder to decode individual slices.
	enum class block_format
	{
		cETC1,								// ETC1S RGB 
		cETC2_RGBA,							// full ETC2 EAC RGBA8 block
		cBC1,								// DXT1 RGB 
		cBC3,								// BC4 block followed by a four color BC1 block
		cBC4,								// DXT5A (alpha block only)
		cBC5,								// two BC4 blocks
		cPVRTC1_4_RGB,						// opaque-only PVRTC1 4bpp
		cPVRTC1_4_RGBA,						// PVRTC1 4bpp RGBA
		cBC7,								// Full BC7 block, any mode
		cBC7_M5_COLOR,						// RGB BC7 mode 5 color (writes an opaque mode 5 block)
		cBC7_M5_ALPHA,						// alpha portion of BC7 mode 5 (cBC7_M5_COLOR output data must have been written to the output buffer first to set the mode/rot fields etc.)
		cETC2_EAC_A8,						// alpha block of ETC2 EAC (first 8 bytes of the 16-bit ETC2 EAC RGBA format)
		cASTC_LDR_4x4,						// ASTC LDR 4x4 (either color-only or color+alpha). Note that the transcoder always currently assumes sRGB decode mode is not enabled when outputting ASTC LDR for ETC1S/UASTC LDR 4x4.
											// data. If you use a sRGB ASTC format you'll get ~1 LSB of additional error, because of the different way ASTC decoders scale 8-bit endpoints to 16-bits during unpacking.
		
		cATC_RGB,
		cATC_RGBA_INTERPOLATED_ALPHA,
		cFXT1_RGB,							// Opaque-only, has oddball 8x4 pixel block size

		cPVRTC2_4_RGB,
		cPVRTC2_4_RGBA,

		cETC2_EAC_R11,
		cETC2_EAC_RG11,
												
		cIndices,							// Used internally: Write 16-bit endpoint and selector indices directly to output (output block must be at least 32-bits)

		cRGB32,								// Writes RGB components to 32bpp output pixels
		cRGBA32,							// Writes RGB255 components to 32bpp output pixels
		cA32,								// Writes alpha component to 32bpp output pixels
				
		cRGB565,
		cBGR565,
		
		cRGBA4444_COLOR,
		cRGBA4444_ALPHA,
		cRGBA4444_COLOR_OPAQUE,
		cRGBA4444,
		cRGBA_HALF,
		cRGB_HALF,
		cRGB_9E5,

		cUASTC_4x4,							// LDR, universal
		cUASTC_HDR_4x4,						// HDR, transcodes only to 4x4 HDR ASTC, BC6H, or uncompressed
		cBC6H,
		
		cASTC_HDR_4x4,
		cASTC_HDR_6x6,

		// The remaining ASTC LDR block sizes.
		cASTC_LDR_5x4,
		cASTC_LDR_5x5,
		cASTC_LDR_6x5,
		cASTC_LDR_6x6,
		cASTC_LDR_8x5,
		cASTC_LDR_8x6,
		cASTC_LDR_10x5,
		cASTC_LDR_10x6,
		cASTC_LDR_8x8,
		cASTC_LDR_10x8,
		cASTC_LDR_10x10,
		cASTC_LDR_12x10,
		cASTC_LDR_12x12,

		// 8-byte ETC2 RGB block, any mode (etc2f); the ETC1S transcode_slice() accepts it as an alias of cETC1 (same bytes, no chroma filter).
		// Appended, so no existing value changes.
		cETC2_RGB,

		// The remaining ASTC HDR block sizes (HDR 4x4 and 6x6 are above): the standard ASTC HDR KTX2 copy targets. Appended, so no existing value changes.
		cASTC_HDR_5x4,
		cASTC_HDR_5x5,
		cASTC_HDR_6x5,
		cASTC_HDR_8x5,
		cASTC_HDR_8x6,
		cASTC_HDR_10x5,
		cASTC_HDR_10x6,
		cASTC_HDR_8x8,
		cASTC_HDR_10x8,
		cASTC_HDR_10x10,
		cASTC_HDR_12x10,
		cASTC_HDR_12x12,
										
		cTotalBlockFormats
	};

	// The default (-1) source channel for the 2nd output channel of BC5 and EAC RG11 when transcoding .ktx2/.basis Basis-family files (ETC1S,
	// UASTC LDR 4x4, XUASTC LDR, ASTC LDR, XUBC7): A (3) if the FILE has alpha, else G (1). So BC5/RG11 default to R,A for files with alpha
	// (as before basisu v3.0, e.g. rrrg normal maps) and R,G for opaque ones (previously R,A: 255 for ETC1S, the decoded A otherwise). file_has_alpha must be the FILE-level flag
	// (ETC1S: alpha slices; others: the KTX2 DFD / .basis cBASISHeaderFlagHasAlphaSlices), never a per-image or per-slice one, so every image,
	// layer and mip of a file resolves the same way. Every such site calls this, so the default policy lives here only. Any other value is
	// returned unchanged (the range checks reject values outside -1..3). Not used by transcode_4x4_block() (rt_encode, DDS, standard BC KTX2),
	// which keep their own defaults.
	inline int basisu_resolve_rg_channel1(int channel1, bool file_has_alpha)
	{
		return (channel1 == -1) ? (file_has_alpha ? 3 : 1) : channel1;
	}

	inline bool block_format_is_hdr(block_format fmt)
	{
		switch (fmt)
		{
		case block_format::cRGBA_HALF:
		case block_format::cRGB_HALF:
		case block_format::cRGB_9E5:
		case block_format::cUASTC_HDR_4x4:
		case block_format::cBC6H:
		case block_format::cASTC_HDR_4x4:
		case block_format::cASTC_HDR_6x6:
		case block_format::cASTC_HDR_5x4:
		case block_format::cASTC_HDR_5x5:
		case block_format::cASTC_HDR_6x5:
		case block_format::cASTC_HDR_8x5:
		case block_format::cASTC_HDR_8x6:
		case block_format::cASTC_HDR_10x5:
		case block_format::cASTC_HDR_10x6:
		case block_format::cASTC_HDR_8x8:
		case block_format::cASTC_HDR_10x8:
		case block_format::cASTC_HDR_10x10:
		case block_format::cASTC_HDR_12x10:
		case block_format::cASTC_HDR_12x12:
			return true;
		default:
			break;
		}

		return false;
	}

	// LDR or HDR ASTC?
	inline bool block_format_is_astc(block_format fmt)
	{
		switch (fmt)
		{
		case block_format::cASTC_LDR_4x4:
		case block_format::cASTC_LDR_5x4:
		case block_format::cASTC_LDR_5x5:
		case block_format::cASTC_LDR_6x5:
		case block_format::cASTC_LDR_6x6:
		case block_format::cASTC_LDR_8x5:
		case block_format::cASTC_LDR_8x6:
		case block_format::cASTC_LDR_10x5:
		case block_format::cASTC_LDR_10x6:
		case block_format::cASTC_LDR_8x8:
		case block_format::cASTC_LDR_10x8:
		case block_format::cASTC_LDR_10x10:
		case block_format::cASTC_LDR_12x10:
		case block_format::cASTC_LDR_12x12:
		case block_format::cASTC_HDR_4x4:
		case block_format::cASTC_HDR_6x6:
		case block_format::cASTC_HDR_5x4:
		case block_format::cASTC_HDR_5x5:
		case block_format::cASTC_HDR_6x5:
		case block_format::cASTC_HDR_8x5:
		case block_format::cASTC_HDR_8x6:
		case block_format::cASTC_HDR_10x5:
		case block_format::cASTC_HDR_10x6:
		case block_format::cASTC_HDR_8x8:
		case block_format::cASTC_HDR_10x8:
		case block_format::cASTC_HDR_10x10:
		case block_format::cASTC_HDR_12x10:
		case block_format::cASTC_HDR_12x12:
			return true;
		default:
			break;
		}

		return false;
	}

	inline uint32_t get_block_width(block_format fmt)
	{
		switch (fmt)
		{
		case block_format::cFXT1_RGB:
			return 8;
		case block_format::cASTC_HDR_6x6:
			return 6;

		case block_format::cASTC_LDR_5x4: return 5;
		case block_format::cASTC_LDR_5x5: return 5;
		case block_format::cASTC_LDR_6x5: return 6;
		case block_format::cASTC_LDR_6x6: return 6;
		case block_format::cASTC_LDR_8x5: return 8;
		case block_format::cASTC_LDR_8x6: return 8;
		case block_format::cASTC_LDR_10x5: return 10;
		case block_format::cASTC_LDR_10x6: return 10;
		case block_format::cASTC_LDR_8x8: return 8;
		case block_format::cASTC_LDR_10x8: return 10;
		case block_format::cASTC_LDR_10x10: return 10;
		case block_format::cASTC_LDR_12x10: return 12;
		case block_format::cASTC_LDR_12x12: return 12;

		case block_format::cASTC_HDR_5x4: return 5;
		case block_format::cASTC_HDR_5x5: return 5;
		case block_format::cASTC_HDR_6x5: return 6;
		case block_format::cASTC_HDR_8x5: return 8;
		case block_format::cASTC_HDR_8x6: return 8;
		case block_format::cASTC_HDR_10x5: return 10;
		case block_format::cASTC_HDR_10x6: return 10;
		case block_format::cASTC_HDR_8x8: return 8;
		case block_format::cASTC_HDR_10x8: return 10;
		case block_format::cASTC_HDR_10x10: return 10;
		case block_format::cASTC_HDR_12x10: return 12;
		case block_format::cASTC_HDR_12x12: return 12;

		default:
			break;
		}
		return 4;
	}

	inline uint32_t get_block_height(block_format fmt)
	{
		switch (fmt)
		{
		case block_format::cASTC_HDR_6x6:
			return 6;
					
		case block_format::cASTC_LDR_5x5: return 5;
		case block_format::cASTC_LDR_6x5: return 5;
		case block_format::cASTC_LDR_6x6: return 6;
		case block_format::cASTC_LDR_8x5: return 5;
		case block_format::cASTC_LDR_8x6: return 6;
		case block_format::cASTC_LDR_10x5: return 5;
		case block_format::cASTC_LDR_10x6: return 6;
		case block_format::cASTC_LDR_8x8: return 8;
		case block_format::cASTC_LDR_10x8: return 8;
		case block_format::cASTC_LDR_10x10: return 10;
		case block_format::cASTC_LDR_12x10: return 10;
		case block_format::cASTC_LDR_12x12: return 12;

		case block_format::cASTC_HDR_5x5: return 5;
		case block_format::cASTC_HDR_6x5: return 5;
		case block_format::cASTC_HDR_8x5: return 5;
		case block_format::cASTC_HDR_8x6: return 6;
		case block_format::cASTC_HDR_10x5: return 5;
		case block_format::cASTC_HDR_10x6: return 6;
		case block_format::cASTC_HDR_8x8: return 8;
		case block_format::cASTC_HDR_10x8: return 8;
		case block_format::cASTC_HDR_10x10: return 10;
		case block_format::cASTC_HDR_12x10: return 10;
		case block_format::cASTC_HDR_12x12: return 12;

		default:
			break;
		}
		return 4;
	}

	struct bc7_block
	{
		uint64_t m_qwords[2];
	};

	struct bc1_block
	{
		enum { cTotalEndpointBytes = 2, cTotalSelectorBytes = 4 };

		uint8_t m_low_color[cTotalEndpointBytes];
		uint8_t m_high_color[cTotalEndpointBytes];
		uint8_t m_selectors[cTotalSelectorBytes];

		inline uint32_t get_high_color() const { return m_high_color[0] | (m_high_color[1] << 8U); }
		inline uint32_t get_low_color() const { return m_low_color[0] | (m_low_color[1] << 8U); }

		static void unpack_color(uint32_t c, uint32_t& r, uint32_t& g, uint32_t& b)
		{
			r = (c >> 11) & 31;
			g = (c >> 5) & 63;
			b = c & 31;

			r = (r << 3) | (r >> 2);
			g = (g << 2) | (g >> 4);
			b = (b << 3) | (b >> 2);
		}

		inline uint32_t get_selector(uint32_t x, uint32_t y) const { BASIST_ASSERT((x < 4U) && (y < 4U)); return (m_selectors[y] >> (x * 2)) & 3; }
	};

	const int COLOR5_PAL0_PREV_HI = 9, COLOR5_PAL0_DELTA_LO = -9, COLOR5_PAL0_DELTA_HI = 31;
	const int COLOR5_PAL1_PREV_HI = 21, COLOR5_PAL1_DELTA_LO = -21, COLOR5_PAL1_DELTA_HI = 21;
	const int COLOR5_PAL2_PREV_HI = 31, COLOR5_PAL2_DELTA_LO = -31, COLOR5_PAL2_DELTA_HI = 9;
	const int COLOR5_PAL_MIN_DELTA_B_RUNLEN = 3, COLOR5_PAL_DELTA_5_RUNLEN_VLC_BITS = 3;

	const uint32_t ENDPOINT_PRED_TOTAL_SYMBOLS = (4 * 4 * 4 * 4) + 1;
	const uint32_t ENDPOINT_PRED_REPEAT_LAST_SYMBOL = ENDPOINT_PRED_TOTAL_SYMBOLS - 1;
	const uint32_t ENDPOINT_PRED_MIN_REPEAT_COUNT = 3;
	const uint32_t ENDPOINT_PRED_COUNT_VLC_BITS = 4;

	const uint32_t NUM_ENDPOINT_PREDS = 3;// BASISU_ARRAY_SIZE(g_endpoint_preds);
	const uint32_t CR_ENDPOINT_PRED_INDEX = NUM_ENDPOINT_PREDS - 1;
	const uint32_t NO_ENDPOINT_PRED_INDEX = 3;//NUM_ENDPOINT_PREDS;
	const uint32_t MAX_SELECTOR_HISTORY_BUF_SIZE = 64;
	const uint32_t SELECTOR_HISTORY_BUF_RLE_COUNT_THRESH = 3;
	const uint32_t SELECTOR_HISTORY_BUF_RLE_COUNT_BITS = 6;
	const uint32_t SELECTOR_HISTORY_BUF_RLE_COUNT_TOTAL = (1 << SELECTOR_HISTORY_BUF_RLE_COUNT_BITS);
		
	uint16_t crc16(const void *r, size_t size, uint16_t crc);

	uint32_t hash_hsieh(const uint8_t* pBuf, size_t len);

	template <typename Key>
	struct bit_hasher
	{
		inline std::size_t operator()(const Key& k) const
		{
			return hash_hsieh(reinterpret_cast<const uint8_t*>(&k), sizeof(k));
		}
	};

	struct string_hasher
	{
		inline std::size_t operator()(const std::string& k) const
		{
			size_t l = k.size();
			if (!l)
				return 0;
			return hash_hsieh(reinterpret_cast<const uint8_t*>(k.c_str()), l);
		}
	};

	class huffman_decoding_table
	{
		friend class bitwise_decoder;

	public:
		huffman_decoding_table()
		{
		}

		void clear()
		{
			basisu::clear_vector(m_code_sizes);
			basisu::clear_vector(m_lookup);
			basisu::clear_vector(m_tree);
		}

		bool init(uint32_t total_syms, const uint8_t *pCode_sizes, uint32_t fast_lookup_bits = basisu::cHuffmanFastLookupBits)
		{
			if (!total_syms)
			{
				clear();
				return true;
			}

			m_code_sizes.resize(total_syms);
			memcpy(&m_code_sizes[0], pCode_sizes, total_syms);

			const uint32_t huffman_fast_lookup_size = 1 << fast_lookup_bits;

			m_lookup.resize(0);
			m_lookup.resize(huffman_fast_lookup_size);

			m_tree.resize(0);
			m_tree.resize(total_syms * 2);

			uint32_t syms_using_codesize[basisu::cHuffmanMaxSupportedInternalCodeSize + 1];
			basisu::clear_obj(syms_using_codesize);
			for (uint32_t i = 0; i < total_syms; i++)
			{
				if (pCode_sizes[i] > basisu::cHuffmanMaxSupportedInternalCodeSize)
					return false;
				syms_using_codesize[pCode_sizes[i]]++;
			}

			uint32_t next_code[basisu::cHuffmanMaxSupportedInternalCodeSize + 1];
			next_code[0] = next_code[1] = 0;

			uint32_t used_syms = 0, total = 0;
			for (uint32_t i = 1; i < basisu::cHuffmanMaxSupportedInternalCodeSize; i++)
			{
				used_syms += syms_using_codesize[i];
				next_code[i + 1] = (total = ((total + syms_using_codesize[i]) << 1));
			}

			if (((1U << basisu::cHuffmanMaxSupportedInternalCodeSize) != total) && (used_syms != 1U))
				return false;

			// Each tree node is a pair of m_tree entries (one per branch), so always grow m_tree by whole nodes. If only a single symbol is used (which is valid)
			// the code is incomplete, so decode_huffman() can follow a branch that no symbol uses. Those entries are 0, so they safely decode to symbol 0.
			int tree_next = -1;
			for (int sym_index = 0; sym_index < (int)total_syms; ++sym_index)
			{
				uint32_t rev_code = 0, l, cur_code, code_size = pCode_sizes[sym_index];
				if (!code_size)
					continue;

				cur_code = next_code[code_size]++;

				for (l = code_size; l > 0; l--, cur_code >>= 1)
					rev_code = (rev_code << 1) | (cur_code & 1);

				if (code_size <= fast_lookup_bits)
				{
					uint32_t k = (code_size << 16) | sym_index;
					while (rev_code < huffman_fast_lookup_size)
					{
						if (m_lookup[rev_code] != 0)
						{
							// Supplied codesizes can't create a valid prefix code.
							return false;
						}

						m_lookup[rev_code] = k;
						rev_code += (1 << code_size);
					}
					continue;
				}

				int tree_cur;
				if (0 == (tree_cur = m_lookup[rev_code & (huffman_fast_lookup_size - 1)]))
				{
					const uint32_t idx = rev_code & (huffman_fast_lookup_size - 1);
					if (m_lookup[idx] != 0)
					{
						// Supplied codesizes can't create a valid prefix code.
						return false;
					}

					m_lookup[idx] = tree_next;
					tree_cur = tree_next;
					tree_next -= 2;
				}

				if (tree_cur >= 0)
				{
					// Supplied codesizes can't create a valid prefix code.
					return false;
				}

				rev_code >>= (fast_lookup_bits - 1);

				for (int j = code_size; j > ((int)fast_lookup_bits + 1); j--)
				{
					tree_cur -= ((rev_code >>= 1) & 1);

					const int idx = -tree_cur - 1;
					if (idx < 0)
						return false;
					else if (idx >= (int)m_tree.size())
						m_tree.resize((idx | 1) + 1);
										
					if (!m_tree[idx])
					{
						m_tree[idx] = (int16_t)tree_next;
						tree_cur = tree_next;
						tree_next -= 2;
					}
					else
					{
						tree_cur = m_tree[idx];
						if (tree_cur >= 0)
						{
							// Supplied codesizes can't create a valid prefix code.
							return false;
						}
					}
				}

				tree_cur -= ((rev_code >>= 1) & 1);

				const int idx = -tree_cur - 1;
				if (idx < 0)
					return false;
				else if (idx >= (int)m_tree.size())
					m_tree.resize((idx | 1) + 1);

				if (m_tree[idx] != 0)
				{
					// Supplied codesizes can't create a valid prefix code.
					return false;
				}

				m_tree[idx] = (int16_t)sym_index;
			}

			// Sanity check: both branches of every allocated node must be inside m_tree, or decode_huffman() could read past its end. This should never fail.
			if ((int)m_tree.size() < (-tree_next - 1))
			{
				BASIST_ASSERT(0);
				return false;
			}

			return true;
		}

		const basisu::uint8_vec &get_code_sizes() const { return m_code_sizes; }
		const basisu::int_vec &get_lookup() const { return m_lookup; }
		const basisu::int16_vec &get_tree() const { return m_tree; }

		bool is_valid() const { return m_code_sizes.size() > 0; }

	private:
		basisu::uint8_vec m_code_sizes;
		basisu::int_vec m_lookup;
		basisu::int16_vec m_tree;
	};

	// Force-inline tiny hot bit-reader methods (matches BASISD_ARITH_FORCE_INLINE) so GCC does not stop inlining them inside large XUASTC decode loops.
#ifndef BASISD_BIT_FORCE_INLINE
#if defined(_MSC_VER)
	#define BASISD_BIT_FORCE_INLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
	#define BASISD_BIT_FORCE_INLINE inline __attribute__((always_inline))
#else
	#define BASISD_BIT_FORCE_INLINE inline
#endif
#endif

	class bitwise_decoder
	{
	public:
		bitwise_decoder() :
			m_buf_size(0),
			m_pBuf(nullptr),
			m_pBuf_start(nullptr),
			m_pBuf_end(nullptr),
			m_bit_buf(0),
			m_bit_buf_size(0)
		{
		}

		void clear()
		{
			m_buf_size = 0;
			m_pBuf = nullptr;
			m_pBuf_start = nullptr;
			m_pBuf_end = nullptr;
			m_bit_buf = 0;
			m_bit_buf_size = 0;
		}

		bool init(const uint8_t *pBuf, uint32_t buf_size)
		{
			if ((!pBuf) && (buf_size))
				return false;

			m_buf_size = buf_size;
			m_pBuf = pBuf;
			m_pBuf_start = pBuf;
			m_pBuf_end = pBuf + buf_size;
			m_bit_buf = 0;
			m_bit_buf_size = 0;
			return true;
		}

		void stop()
		{
		}
				
		BASISD_BIT_FORCE_INLINE uint32_t peek_bits(uint32_t num_bits)
		{
			if (!num_bits)
				return 0;

			BASIST_ASSERT(num_bits <= 25);

			while (m_bit_buf_size < num_bits)
			{
				uint32_t c = 0;
				if (m_pBuf < m_pBuf_end)
					c = *m_pBuf++;

				m_bit_buf |= (c << m_bit_buf_size);
				m_bit_buf_size += 8;
				BASIST_ASSERT(m_bit_buf_size <= 32);
			}

			return m_bit_buf & ((1 << num_bits) - 1);
		}

		BASISD_BIT_FORCE_INLINE void remove_bits(uint32_t num_bits)
		{
			BASIST_ASSERT(m_bit_buf_size >= num_bits);

			m_bit_buf >>= num_bits;
			m_bit_buf_size -= num_bits;
		}

		BASISD_BIT_FORCE_INLINE uint32_t get_bits(uint32_t num_bits)
		{
			if (num_bits > 25)
			{
				BASIST_ASSERT(num_bits <= 32);

				const uint32_t bits0 = peek_bits(25);
				m_bit_buf >>= 25;
				m_bit_buf_size -= 25;
				num_bits -= 25;

				const uint32_t bits = peek_bits(num_bits);
				m_bit_buf >>= num_bits;
				m_bit_buf_size -= num_bits;

				return bits0 | (bits << 25);
			}

			const uint32_t bits = peek_bits(num_bits);

			m_bit_buf >>= num_bits;
			m_bit_buf_size -= num_bits;

			return bits;
		}

		uint32_t decode_truncated_binary(uint32_t n)
		{
			BASIST_ASSERT(n >= 2);

			const uint32_t k = basisu::floor_log2i(n);
			const uint32_t u = (1 << (k + 1)) - n;

			uint32_t result = get_bits(k);

			if (result >= u)
				result = ((result << 1) | get_bits(1)) - u;

			return result;
		}

		uint32_t decode_rice(uint32_t m)
		{
			BASIST_ASSERT(m);

			uint32_t q = 0;
			for (;;)
			{
				uint32_t k = peek_bits(16);
				
				uint32_t l = 0;
				while (k & 1)
				{
					l++;
					k >>= 1;
				}
				
				q += l;

				remove_bits(l);

				if (l < 16)
					break;
			}

			return (q << m) + (get_bits(m + 1) >> 1);
		}

		inline uint32_t decode_vlc(uint32_t chunk_bits)
		{
			BASIST_ASSERT(chunk_bits);

			const uint32_t chunk_size = 1 << chunk_bits;
			const uint32_t chunk_mask = chunk_size - 1;
					
			uint32_t v = 0;
			uint32_t ofs = 0;

			for ( ; ; )
			{
				uint32_t s = get_bits(chunk_bits + 1);
				v |= ((s & chunk_mask) << ofs);
				ofs += chunk_bits;

				if ((s & chunk_size) == 0)
					break;
				
				if (ofs >= 32)
				{
					// Invalid code (too many chunks): the stream is corrupted. Return UINT32_MAX, callers range check the result.
					return UINT32_MAX;
				}
			}

			return v;
		}

		inline uint32_t decode_huffman(const huffman_decoding_table &ct, int fast_lookup_bits = basisu::cHuffmanFastLookupBits)
		{
			BASIST_ASSERT(ct.m_code_sizes.size());

			const uint32_t huffman_fast_lookup_size = 1 << fast_lookup_bits;
						
			while (m_bit_buf_size < 16)
			{
				uint32_t c = 0;
				if (m_pBuf < m_pBuf_end)
					c = *m_pBuf++;

				m_bit_buf |= (c << m_bit_buf_size);
				m_bit_buf_size += 8;
				BASIST_ASSERT(m_bit_buf_size <= 32);
			}
						
			int code_len;

			int sym;
			if ((sym = ct.m_lookup[m_bit_buf & (huffman_fast_lookup_size - 1)]) >= 0)
			{
				code_len = sym >> 16;
				sym &= 0xFFFF;
			}
			else
			{
				code_len = fast_lookup_bits;
				do
				{
					const uint32_t tree_idx = (uint32_t)~sym + ((m_bit_buf >> code_len++) & 1); // ~sym = -sym - 1
					if (tree_idx >= ct.m_tree.size())
					{
						// Should never happen, because init() only accepts tables where every node is inside m_tree. Always checked, even in release.
						BASIST_ASSERT(0);
						sym = 0;
						break;
					}

					sym = ct.m_tree[tree_idx];
				} while (sym < 0);
			}

			m_bit_buf >>= code_len;
			m_bit_buf_size -= code_len;

			return sym;
		}

		bool read_huffman_table(huffman_decoding_table &ct)
		{
			ct.clear();

			const uint32_t total_used_syms = get_bits(basisu::cHuffmanMaxSymsLog2);

			if (!total_used_syms)
				return true;
			if (total_used_syms > basisu::cHuffmanMaxSyms)
				return false;

			uint8_t code_length_code_sizes[basisu::cHuffmanTotalCodelengthCodes];
			basisu::clear_obj(code_length_code_sizes);

			const uint32_t num_codelength_codes = get_bits(5);
			if ((num_codelength_codes < 1) || (num_codelength_codes > basisu::cHuffmanTotalCodelengthCodes))
				return false;

			for (uint32_t i = 0; i < num_codelength_codes; i++)
				code_length_code_sizes[basisu::g_huffman_sorted_codelength_codes[i]] = static_cast<uint8_t>(get_bits(3));

			huffman_decoding_table code_length_table;
			if (!code_length_table.init(basisu::cHuffmanTotalCodelengthCodes, code_length_code_sizes))
				return false;

			if (!code_length_table.is_valid())
				return false;

			basisu::uint8_vec code_sizes(total_used_syms);

			uint32_t cur = 0;
			while (cur < total_used_syms)
			{
				int c = decode_huffman(code_length_table);

				if (c <= 16)
					code_sizes[cur++] = static_cast<uint8_t>(c);
				else if (c == basisu::cHuffmanSmallZeroRunCode)
					cur += get_bits(basisu::cHuffmanSmallZeroRunExtraBits) + basisu::cHuffmanSmallZeroRunSizeMin;
				else if (c == basisu::cHuffmanBigZeroRunCode)
					cur += get_bits(basisu::cHuffmanBigZeroRunExtraBits) + basisu::cHuffmanBigZeroRunSizeMin;
				else
				{
					if (!cur)
						return false;

					uint32_t l;
					if (c == basisu::cHuffmanSmallRepeatCode)
						l = get_bits(basisu::cHuffmanSmallRepeatExtraBits) + basisu::cHuffmanSmallRepeatSizeMin;
					else
						l = get_bits(basisu::cHuffmanBigRepeatExtraBits) + basisu::cHuffmanBigRepeatSizeMin;

					const uint8_t prev = code_sizes[cur - 1];
					if (prev == 0)
						return false;
					do
					{
						if (cur >= total_used_syms)
							return false;
						code_sizes[cur++] = prev;
					} while (--l > 0);
				}
			}

			if (cur != total_used_syms)
				return false;

			return ct.init(total_used_syms, &code_sizes[0]);
		}

		size_t get_bits_remaining() const
		{
			size_t total_bytes_remaining = m_pBuf_end - m_pBuf;
			return total_bytes_remaining * 8 + m_bit_buf_size;
		}

		// true if every byte has been fetched (bytes are fetched one at a time, only when the bits are needed)
		bool at_end() const { return m_pBuf == m_pBuf_end; }

	private:
		uint32_t m_buf_size;
		const uint8_t *m_pBuf;
		const uint8_t *m_pBuf_start;
		const uint8_t *m_pBuf_end;

		uint32_t m_bit_buf;
		uint32_t m_bit_buf_size;
	};

	class simplified_bitwise_decoder
	{
	public:
		simplified_bitwise_decoder() :
			m_pBuf(nullptr),
			m_pBuf_end(nullptr),
			m_bit_buf(0),
			m_overrun(false)
		{
		}

		void clear()
		{
			m_pBuf = nullptr;
			m_pBuf_end = nullptr;
			m_bit_buf = 0;
			m_overrun = false;
		}

		bool init(const uint8_t* pBuf, size_t buf_size)
		{
			if ((!pBuf) && (buf_size))
				return false;

			m_pBuf = pBuf;
			m_pBuf_end = pBuf + buf_size;
			m_bit_buf = 1;
			m_overrun = false;
			return true;
		}

		// Returns the next byte, or 0 (and sets m_overrun) if the data is exhausted or empty: reading past the end means the input is corrupt.
		BASISD_BIT_FORCE_INLINE uint32_t get_next_byte()
		{
			if (m_pBuf < m_pBuf_end)
				return *m_pBuf++;

			m_overrun = true;
			return 0;
		}

		// true if anything was read past the end of the data (corrupt input)
		bool overrun() const { return m_overrun; }

		// true if every byte has been fetched (a bit decoder fetches a byte when it reads the first code in it)
		bool at_end() const { return m_pBuf == m_pBuf_end; }

		bool init(const basisu::uint8_vec& buf)
		{
			return init(buf.data(), buf.size());
		}

		// num_bits must be 1, 2, 4 or 8 and codes cannot cross bytes
		BASISD_BIT_FORCE_INLINE uint32_t get_bits(uint32_t num_bits)
		{
			if (m_bit_buf <= 1)
				m_bit_buf = 256 | get_next_byte();

			const uint32_t mask = (1 << num_bits) - 1;
			const uint32_t res = m_bit_buf & mask;
			m_bit_buf >>= num_bits;
			BASIST_ASSERT(m_bit_buf >= 1);

			return res;
		}

		BASISD_BIT_FORCE_INLINE uint32_t get_bits1()
		{
			if (m_bit_buf <= 1)
				m_bit_buf = 256 | get_next_byte();
			const uint32_t res = m_bit_buf & 1;
			m_bit_buf >>= 1;
			BASIST_ASSERT(m_bit_buf >= 1);
			return res;
		}

		BASISD_BIT_FORCE_INLINE uint32_t get_bits2()
		{
			if (m_bit_buf <= 1)
				m_bit_buf = 256 | get_next_byte();
			const uint32_t res = m_bit_buf & 3;
			m_bit_buf >>= 2;
			BASIST_ASSERT(m_bit_buf >= 1);
			return res;
		}

		BASISD_BIT_FORCE_INLINE uint32_t get_bits4()
		{
			if (m_bit_buf <= 1)
				m_bit_buf = 256 | get_next_byte();
			const uint32_t res = m_bit_buf & 15;
			m_bit_buf >>= 4;
			BASIST_ASSERT(m_bit_buf >= 1);
			return res;
		}

		// No bitbuffer, can only ever retrieve bytes correctly.
		BASISD_BIT_FORCE_INLINE uint32_t get_bits8()
		{
			return get_next_byte();
		}

		const uint8_t* m_pBuf;
		const uint8_t* m_pBuf_end;
		uint32_t m_bit_buf;
		bool m_overrun;
	};

	inline uint32_t basisd_rand(uint32_t seed)
	{
		if (!seed)
			seed++;
		uint32_t z = seed;
		BASISD_znew;
		return z;
	}

	// Returns random number in [0,limit). Max limit is 0xFFFF.
	inline uint32_t basisd_urand(uint32_t& seed, uint32_t limit)
	{
		seed = basisd_rand(seed);
		return (((seed ^ (seed >> 16)) & 0xFFFF) * limit) >> 16;
	}

	class approx_move_to_front
	{
	public:
		approx_move_to_front(uint32_t n)
		{
			init(n);
		}

		void init(uint32_t n)
		{
			m_values.resize(n);
			m_rover = n / 2;
		}

		const basisu::int_vec& get_values() const { return m_values; }
		basisu::int_vec& get_values() { return m_values; }

		uint32_t size() const { return (uint32_t)m_values.size(); }

		const int& operator[] (uint32_t index) const { return m_values[index]; }
		int operator[] (uint32_t index) { return m_values[index]; }

		void add(int new_value)
		{
			m_values[m_rover++] = new_value;
			if (m_rover == m_values.size())
				m_rover = (uint32_t)m_values.size() / 2;
		}

		void use(uint32_t index)
		{
			if (index)
			{
				//std::swap(m_values[index / 2], m_values[index]);
				int x = m_values[index / 2];
				int y = m_values[index];
				m_values[index / 2] = y;
				m_values[index] = x;
			}
		}

		// returns -1 if not found
		int find(int value) const
		{
			for (uint32_t i = 0; i < m_values.size(); i++)
				if (m_values[i] == value)
					return i;
			return -1;
		}

		void reset()
		{
			const uint32_t n = (uint32_t)m_values.size();

			m_values.clear();

			init(n);
		}

	private:
		basisu::int_vec m_values;
		uint32_t m_rover;
	};

	struct decoder_etc_block;
	
	inline uint8_t clamp255(int32_t i)
	{
		return (uint8_t)((i & 0xFFFFFF00U) ? (~(i >> 31)) : i);
	}

	enum eNoClamp
	{
		cNoClamp = 0
	};

	struct color32
	{
		union
		{
			struct
			{
				uint8_t r;
				uint8_t g;
				uint8_t b;
				uint8_t a;
			};

			uint8_t c[4];
			
			uint32_t m;
		};

		color32() = default;

		// both constructors are no clamping now (not this classes original intention - optimization)
		color32(uint32_t vr, uint32_t vg, uint32_t vb, uint32_t va) { set(vr, vg, vb, va); }
		color32(eNoClamp unused, uint32_t vr, uint32_t vg, uint32_t vb, uint32_t va) { (void)unused; set_noclamp_rgba(vr, vg, vb, va); }

		// no clamping
		void set(uint32_t vr, uint32_t vg, uint32_t vb, uint32_t va) { c[0] = static_cast<uint8_t>(vr); c[1] = static_cast<uint8_t>(vg); c[2] = static_cast<uint8_t>(vb); c[3] = static_cast<uint8_t>(va); }

		void set_noclamp_rgb(uint32_t vr, uint32_t vg, uint32_t vb) { c[0] = static_cast<uint8_t>(vr); c[1] = static_cast<uint8_t>(vg); c[2] = static_cast<uint8_t>(vb); }
		void set_noclamp_rgba(uint32_t vr, uint32_t vg, uint32_t vb, uint32_t va) { set(vr, vg, vb, va); }

		// clamped to [0,255]
		void set_clamped(int vr, int vg, int vb, int va) { c[0] = clamp255(vr); c[1] = clamp255(vg); c[2] = clamp255(vb); c[3] = clamp255(va); }

		uint8_t operator[] (uint32_t idx) const { BASIST_ASSERT(idx < 4); return c[idx]; }
		uint8_t &operator[] (uint32_t idx) { BASIST_ASSERT(idx < 4); return c[idx]; }

		bool operator== (const color32&rhs) const { return m == rhs.m; }

		static color32 comp_min(const color32& a, const color32& b) { return color32(cNoClamp, basisu::minimum(a[0], b[0]), basisu::minimum(a[1], b[1]), basisu::minimum(a[2], b[2]), basisu::minimum(a[3], b[3])); }
		static color32 comp_max(const color32& a, const color32& b) { return color32(cNoClamp, basisu::maximum(a[0], b[0]), basisu::maximum(a[1], b[1]), basisu::maximum(a[2], b[2]), basisu::maximum(a[3], b[3])); }
	};

	struct endpoint
	{
		color32 m_color5;
		uint8_t m_inten5;
		bool operator== (const endpoint& rhs) const
		{
			return (m_color5.r == rhs.m_color5.r) && (m_color5.g == rhs.m_color5.g) && (m_color5.b == rhs.m_color5.b) && (m_inten5 == rhs.m_inten5);
		}
		bool operator!= (const endpoint& rhs) const { return !(*this == rhs); }
	};

	// This duplicates key functionality in the encoder library's color_rgba class. Porting and retesting code that uses it to color32 is impractical.
	class color_rgba
	{
	public:
		union
		{
			uint8_t m_comps[4];

			struct
			{
				uint8_t r;
				uint8_t g;
				uint8_t b;
				uint8_t a;
			};
		};

		inline color_rgba()
		{
			static_assert(sizeof(*this) == 4, "sizeof(*this) != 4");
			static_assert(sizeof(*this) == sizeof(color32), "sizeof(*this) != sizeof(basist::color32)");
		}

		inline color_rgba(const color32& other) :
			r(other.r),
			g(other.g),
			b(other.b),
			a(other.a)
		{
		}

		color_rgba& operator= (const basist::color32& rhs)
		{
			r = rhs.r;
			g = rhs.g;
			b = rhs.b;
			a = rhs.a;
			return *this;
		}

		inline color_rgba(int y)
		{
			set(y);
		}

		inline color_rgba(int y, int na)
		{
			set(y, na);
		}

		inline color_rgba(int sr, int sg, int sb, int sa)
		{
			set(sr, sg, sb, sa);
		}

		inline color_rgba(eNoClamp, int sr, int sg, int sb, int sa)
		{
			set_noclamp_rgba((uint8_t)sr, (uint8_t)sg, (uint8_t)sb, (uint8_t)sa);
		}

		inline color_rgba& set_noclamp_y(int y)
		{
			m_comps[0] = (uint8_t)y;
			m_comps[1] = (uint8_t)y;
			m_comps[2] = (uint8_t)y;
			m_comps[3] = (uint8_t)255;
			return *this;
		}

		inline color_rgba& set_noclamp_rgba(int sr, int sg, int sb, int sa)
		{
			m_comps[0] = (uint8_t)sr;
			m_comps[1] = (uint8_t)sg;
			m_comps[2] = (uint8_t)sb;
			m_comps[3] = (uint8_t)sa;
			return *this;
		}

		inline color_rgba& set(int y)
		{
			m_comps[0] = static_cast<uint8_t>(basisu::clamp<int>(y, 0, 255));
			m_comps[1] = m_comps[0];
			m_comps[2] = m_comps[0];
			m_comps[3] = 255;
			return *this;
		}

		inline color_rgba& set(int y, int na)
		{
			m_comps[0] = static_cast<uint8_t>(basisu::clamp<int>(y, 0, 255));
			m_comps[1] = m_comps[0];
			m_comps[2] = m_comps[0];
			m_comps[3] = static_cast<uint8_t>(basisu::clamp<int>(na, 0, 255));
			return *this;
		}

		inline color_rgba& set(int sr, int sg, int sb, int sa)
		{
			m_comps[0] = static_cast<uint8_t>(basisu::clamp<int>(sr, 0, 255));
			m_comps[1] = static_cast<uint8_t>(basisu::clamp<int>(sg, 0, 255));
			m_comps[2] = static_cast<uint8_t>(basisu::clamp<int>(sb, 0, 255));
			m_comps[3] = static_cast<uint8_t>(basisu::clamp<int>(sa, 0, 255));
			return *this;
		}

		inline color_rgba& set_rgb(int sr, int sg, int sb)
		{
			m_comps[0] = static_cast<uint8_t>(basisu::clamp<int>(sr, 0, 255));
			m_comps[1] = static_cast<uint8_t>(basisu::clamp<int>(sg, 0, 255));
			m_comps[2] = static_cast<uint8_t>(basisu::clamp<int>(sb, 0, 255));
			return *this;
		}

		inline color_rgba& set_rgb(const color_rgba& other)
		{
			r = other.r;
			g = other.g;
			b = other.b;
			return *this;
		}

		inline const uint8_t& operator[] (uint32_t index) const { BASIST_ASSERT(index < 4); return m_comps[index]; }
		inline uint8_t& operator[] (uint32_t index) { BASIST_ASSERT(index < 4); return m_comps[index]; }

		inline void clear()
		{
			m_comps[0] = 0;
			m_comps[1] = 0;
			m_comps[2] = 0;
			m_comps[3] = 0;
		}

		inline bool operator== (const color_rgba& rhs) const
		{
			if (m_comps[0] != rhs.m_comps[0]) return false;
			if (m_comps[1] != rhs.m_comps[1]) return false;
			if (m_comps[2] != rhs.m_comps[2]) return false;
			if (m_comps[3] != rhs.m_comps[3]) return false;
			return true;
		}

		inline bool operator!= (const color_rgba& rhs) const
		{
			return !(*this == rhs);
		}

		inline bool operator<(const color_rgba& rhs) const
		{
			for (int i = 0; i < 4; i++)
			{
				if (m_comps[i] < rhs.m_comps[i])
					return true;
				else if (m_comps[i] != rhs.m_comps[i])
					return false;
			}
			return false;
		}

		inline color32 get_color32() const
		{
			return color32(r, g, b, a);
		}

		inline int get_709_luma() const { return (13938U * m_comps[0] + 46869U * m_comps[1] + 4729U * m_comps[2] + 32768U) >> 16U; }
	};

	struct selector
	{
		// Plain selectors (2-bits per value)
		uint8_t m_selectors[4];

		// ETC1 selectors
		uint8_t m_bytes[4];

		uint8_t m_lo_selector, m_hi_selector;
		uint8_t m_num_unique_selectors;
		bool operator== (const selector& rhs) const
		{
			return (m_selectors[0] == rhs.m_selectors[0]) &&
				(m_selectors[1] == rhs.m_selectors[1]) &&
				(m_selectors[2] == rhs.m_selectors[2]) &&
				(m_selectors[3] == rhs.m_selectors[3]);
		}
		bool operator!= (const selector& rhs) const
		{
			return !(*this == rhs);
		}

		void init_flags()
		{
			uint32_t hist[4] = { 0, 0, 0, 0 };
			for (uint32_t y = 0; y < 4; y++)
			{
				for (uint32_t x = 0; x < 4; x++)
				{
					uint32_t s = get_selector(x, y);
					hist[s]++;
				}
			}

			m_lo_selector = 3;
			m_hi_selector = 0;
			m_num_unique_selectors = 0;

			for (uint32_t i = 0; i < 4; i++)
			{
				if (hist[i])
				{
					m_num_unique_selectors++;
					if (i < m_lo_selector) m_lo_selector = static_cast<uint8_t>(i);
					if (i > m_hi_selector) m_hi_selector = static_cast<uint8_t>(i);
				}
			}
		}

		// Returned selector value ranges from 0-3 and is a direct index into g_etc1_inten_tables.
		inline uint32_t get_selector(uint32_t x, uint32_t y) const
		{
			BASIST_ASSERT((x < 4) && (y < 4));
			return (m_selectors[y] >> (x * 2)) & 3;
		}

		void set_selector(uint32_t x, uint32_t y, uint32_t val)
		{
			static const uint8_t s_selector_index_to_etc1[4] = { 3, 2, 0, 1 };

			BASIST_ASSERT((x | y | val) < 4);

			m_selectors[y] &= ~(3 << (x * 2));
			m_selectors[y] |= (val << (x * 2));

			const uint32_t etc1_bit_index = x * 4 + y;

			uint8_t *p = &m_bytes[3 - (etc1_bit_index >> 3)];

			const uint32_t byte_bit_ofs = etc1_bit_index & 7;
			const uint32_t mask = 1 << byte_bit_ofs;

			const uint32_t etc1_val = s_selector_index_to_etc1[val];

			const uint32_t lsb = etc1_val & 1;
			const uint32_t msb = etc1_val >> 1;

			p[0] &= ~mask;
			p[0] |= (lsb << byte_bit_ofs);

			p[-2] &= ~mask;
			p[-2] |= (msb << byte_bit_ofs);
		}
	};

	bool basis_block_format_is_uncompressed(block_format tex_type);

	//------------------------------------

	typedef uint16_t half_float;

	const double MIN_DENORM_HALF_FLOAT = 0.000000059604645; // smallest positive subnormal number
	const double MIN_HALF_FLOAT = 0.00006103515625; // smallest positive normal number
	const double MAX_HALF_FLOAT = 65504.0; // largest normal number
	const uint32_t MAX_HALF_FLOAT_AS_INT_BITS = 0x7BFF; // the half float rep for 65504.0

	inline uint32_t get_bits(uint32_t val, int low, int high)
	{
		const int num_bits = (high - low) + 1;
		BASIST_ASSERT((num_bits >= 1) && (num_bits <= 32));

		val >>= low;
		if (num_bits != 32)
			val &= ((1u << num_bits) - 1);

		return val;
	}

	inline bool is_half_inf_or_nan(half_float v)
	{
		return get_bits(v, 10, 14) == 31;
	}

	inline bool is_half_denorm(half_float v)
	{
		int e = (v >> 10) & 31;
		return !e;
	}

	inline int get_half_exp(half_float v)
	{
		int e = ((v >> 10) & 31);
		return e ? (e - 15) : -14;
	}

	inline int get_half_mantissa(half_float v)
	{
		if (is_half_denorm(v))
			return v & 0x3FF;
		return (v & 0x3FF) | 0x400;
	}

	inline float get_half_mantissaf(half_float v)
	{
		return ((float)get_half_mantissa(v)) / 1024.0f;
	}

	inline int get_half_sign(half_float v)
	{
		return v ? ((v & 0x8000) ? -1 : 1) : 0;
	}

	inline bool half_is_signed(half_float v)
	{
		return (v & 0x8000) != 0;
	}

#if 0
	int hexp = get_half_exp(Cf);
	float hman = get_half_mantissaf(Cf);
	int hsign = get_half_sign(Cf);
	float k = powf(2.0f, hexp) * hman * hsign;
	if (is_half_inf_or_nan(Cf))
		k = std::numeric_limits<float>::quiet_NaN();
#endif

	half_float float_to_half(float val);

	// Note: on 32-bit x87 builds a signaling-NaN half can come back as a quiet-NaN float (the float return goes through the x87 FPU). Fine: NaNs are avoided throughout.
	inline float half_to_float(half_float hval)
	{
		union { float f; uint32_t u; } x = { 0 };

		uint32_t s = ((uint32_t)hval >> 15) & 1;
		uint32_t e = ((uint32_t)hval >> 10) & 0x1F;
		uint32_t m = (uint32_t)hval & 0x3FF;

		if (!e)
		{
			if (!m)
			{
				// +- 0
				x.u = s << 31;
				return x.f;
			}
			else
			{
				// denormalized
				while (!(m & 0x00000400))
				{
					m <<= 1;
					--e;
				}

				++e;
				m &= ~0x00000400;
			}
		}
		else if (e == 31)
		{
			if (m == 0)
			{
				// +/- INF
				x.u = (s << 31) | 0x7f800000;
				return x.f;
			}
			else
			{
				// +/- NaN
				x.u = (s << 31) | 0x7f800000 | (m << 13);
				return x.f;
			}
		}

		e = e + (127 - 15);
		m = m << 13;

		BASIST_ASSERT(s <= 1);
		BASIST_ASSERT(m <= 0x7FFFFF);
		BASIST_ASSERT(e <= 255);

		x.u = m | (e << 23) | (s << 31);
		return x.f;
	}

	// Originally from bc6h_enc.h

	void bc6h_enc_init();

	const uint32_t MAX_BLOG16_VAL = 0xFFFF;

	// BC6H internals
	const uint32_t NUM_BC6H_MODES = 14;
	const uint32_t BC6H_LAST_MODE_INDEX = 13;
	const uint32_t BC6H_FIRST_1SUBSET_MODE_INDEX = 10; // in the MS docs, this is "mode 11" (where the first mode is 1), 60 bits for endpoints (10.10, 10.10, 10.10), 63 bits for weights
	const uint32_t TOTAL_BC6H_PARTITION_PATTERNS = 32;

	extern const uint8_t g_bc6h_mode_sig_bits[NUM_BC6H_MODES][4]; // base, r, g, b

	struct bc6h_bit_layout
	{
		int8_t m_comp; // R=0,G=1,B=2,D=3 (D=partition index)
		int8_t m_index; // 0-3, 0-1 Low/High subset 1, 2-3 Low/High subset 2, -1=partition index (d)
		int8_t m_last_bit;
		int8_t m_first_bit; // may be -1 if a single bit, may be >m_last_bit if reversed
	};

	const uint32_t MAX_BC6H_LAYOUT_INDEX = 25;
	extern const bc6h_bit_layout g_bc6h_bit_layouts[NUM_BC6H_MODES][MAX_BC6H_LAYOUT_INDEX];

	extern const uint8_t g_bc6h_2subset_patterns[TOTAL_BC6H_PARTITION_PATTERNS][4][4]; // [y][x]

	extern const uint8_t g_bc6h_weight3[8];
	extern const uint8_t g_bc6h_weight4[16];

	extern const int8_t g_bc6h_mode_lookup[32];
		
	// Converts b16 to half float
	inline half_float bc6h_blog16_to_half(uint32_t comp)
	{
		BASIST_ASSERT(comp <= 0xFFFF);

		// scale the magnitude by 31/64
		comp = (comp * 31u) >> 6u;
		return (half_float)comp;
	}

	const uint32_t MAX_BC6H_HALF_FLOAT_AS_UINT = 0x7BFF;

	// Inverts bc6h_blog16_to_half().
	// Returns the nearest blog16 given a half value. 
	inline uint32_t bc6h_half_to_blog16(half_float h)
	{
		BASIST_ASSERT(h <= MAX_BC6H_HALF_FLOAT_AS_UINT);
		return (h * 64 + 30) / 31;
	}

	// Suboptimal, but very close.
	inline uint32_t bc6h_half_to_blog(half_float h, uint32_t num_bits)
	{
		BASIST_ASSERT(h <= MAX_BC6H_HALF_FLOAT_AS_UINT);
		return (h * 64 + 30) / (31 * (1 << (16 - num_bits)));
	}

	struct bc6h_block
	{
		uint8_t m_bytes[16];
	};

	void bc6h_enc_block_mode10(bc6h_block* pPacked_block, const half_float pEndpoints[3][2], const uint8_t* pWeights);
	void bc6h_enc_block_1subset_4bit_weights(bc6h_block* pPacked_block, const half_float pEndpoints[3][2], const uint8_t* pWeights);
	void bc6h_enc_block_1subset_mode9_3bit_weights(bc6h_block* pPacked_block, const half_float pEndpoints[3][2], const uint8_t* pWeights);
	void bc6h_enc_block_1subset_3bit_weights(bc6h_block* pPacked_block, const half_float pEndpoints[3][2], const uint8_t* pWeights);
	void bc6h_enc_block_2subset_mode9_3bit_weights(bc6h_block* pPacked_block, uint32_t common_part_index, const half_float pEndpoints[2][3][2], const uint8_t* pWeights); // pEndpoints[subset][comp][lh_index]
	void bc6h_enc_block_2subset_3bit_weights(bc6h_block* pPacked_block, uint32_t common_part_index, const half_float pEndpoints[2][3][2], const uint8_t* pWeights); // pEndpoints[subset][comp][lh_index]
	bool bc6h_enc_block_solid_color(bc6h_block* pPacked_block, const half_float pColor[3]);

	struct bc6h_logical_block
	{
		uint32_t m_mode;
		uint32_t m_partition_pattern;	// must be 0 if 1 subset
		uint32_t m_endpoints[3][4];		// [comp][subset*2+lh_index] - must be already properly packed
		uint8_t m_weights[16];			// weights must be of the proper size, taking into account skipped MSB's which must be 0

		void clear()
		{
			basisu::clear_obj(*this);
		}
	};

	void pack_bc6h_block(bc6h_block& dst_blk, bc6h_logical_block& log_blk);
		
	namespace bc7_mode_5_encoder
	{
		void encode_bc7_mode_5_block(void* pDst_block, color32* pPixels, bool hq_mode);
	}

	namespace astc_6x6_hdr
	{
		extern uint8_t g_quantize_tables_preserve2[21 - 1][256]; // astc_helpers::TOTAL_ISE_RANGES=21
		extern uint8_t g_quantize_tables_preserve3[21 - 1][256];
	} // namespace astc_6x6_hdr

#if BASISD_SUPPORT_XUASTC
	namespace astc_ldr_t
	{
		const uint32_t ARITH_HEADER_MARKER = 0x01;
		const uint32_t ARITH_HEADER_MARKER_BITS = 5;

		const uint32_t FULL_ZSTD_HEADER_MARKER = 0x01;
		const uint32_t FULL_ZSTD_HEADER_MARKER_BITS = 5;

		const uint32_t FINAL_SYNC_MARKER = 0xAF;
		const uint32_t FINAL_SYNC_MARKER_BITS = 8;

		const uint32_t cMaxConfigReuseNeighbors = 3;

#pragma pack(push, 1)
		struct xuastc_ldr_arith_header
		{
			uint8_t m_flags;
			basisu::packed_uint<4> m_arith_bytes_len;
			basisu::packed_uint<4> m_mean0_bits_len;
			basisu::packed_uint<4> m_mean1_bytes_len;
			basisu::packed_uint<4> m_run_bytes_len;
			basisu::packed_uint<4> m_coeff_bytes_len;
			basisu::packed_uint<4> m_sign_bits_len;
			basisu::packed_uint<4> m_weight2_bits_len; // 2-bit weights (4 per byte), up to BISE_4_LEVELS
			basisu::packed_uint<4> m_weight3_bits_len; // 3-bit weights (2 per byte), up to BISE_8_LEVELS
			basisu::packed_uint<4> m_weight4_bits_len; // 4-bit weights (2 per byte), up to BISE_16_LEVELS
			basisu::packed_uint<4> m_weight8_bytes_len; // 8-bit weights (1 per byte), up to BISE_32_LEVELS
			basisu::packed_uint<4> m_unused;			// Future expansion
		};

		struct xuastc_ldr_full_zstd_header
		{
			uint8_t m_flags;

			// Control
			basisu::packed_uint<4> m_raw_bits_len; // uncompressed
			basisu::packed_uint<4> m_mode_bytes_len;
			basisu::packed_uint<4> m_solid_dpcm_bytes_len;
			
			// Endpoint DPCM
			basisu::packed_uint<4> m_endpoint_dpcm_reuse_indices_len;
			basisu::packed_uint<4> m_use_bc_bits_len;
			basisu::packed_uint<4> m_endpoint_dpcm_3bit_len;
			basisu::packed_uint<4> m_endpoint_dpcm_4bit_len;
			basisu::packed_uint<4> m_endpoint_dpcm_5bit_len;
			basisu::packed_uint<4> m_endpoint_dpcm_6bit_len;
			basisu::packed_uint<4> m_endpoint_dpcm_7bit_len;
			basisu::packed_uint<4> m_endpoint_dpcm_8bit_len;

			// Weight grid DCT
			basisu::packed_uint<4> m_mean0_bits_len;
			basisu::packed_uint<4> m_mean1_bytes_len;
			basisu::packed_uint<4> m_run_bytes_len;
			basisu::packed_uint<4> m_coeff_bytes_len;
			basisu::packed_uint<4> m_sign_bits_len;
			
			// Weight DPCM
			basisu::packed_uint<4> m_weight2_bits_len; // 2-bit weights (4 per byte), up to BISE_4_LEVELS
			basisu::packed_uint<4> m_weight3_bits_len; // 3-bit weights stored in nibbles (2 per byte), up to BISE_8_LEVELS
			basisu::packed_uint<4> m_weight4_bits_len; // 4-bit weights (2 per byte), up to BISE_16_LEVELS
			basisu::packed_uint<4> m_weight8_bytes_len; // 8-bit weights (1 per byte), up to BISE_32_LEVELS

			basisu::packed_uint<4> m_unused;			// Future expansion
		};

		// Striped XUASTC LDR level (byte 0 = XUASTC_LDR_STRIPED_ARITH_SYNTAX, byte 1 = XUASTC_LDR_STRIPES_MAGIC): the level's block rows are split into
		// 1..XUASTC_LDR_MAX_STRIPES horizontal stripes, each coded independently (a stripe's first block row is coded like the image's top row), so stripes
		// can be decoded in parallel.
		// Layout: xuastc_ldr_stripes_header, num_stripes xuastc_ldr_stripe_desc's, then the stripe blobs concatenated in row order. Each stripe blob is a
		// complete legacy full arith blob (syntax byte 0, the arith header with the FULL image dimensions, the arith data) coding block rows
		// [first_row, first_row + m_num_block_rows). Every stripe except the last has a non-zero multiple of xuastc_ldr_stripe_row_granularity() block rows.
		// Compact form: with XUASTC_LDR_STRIPES_FLAG_PRIMED_MODELS and m_num_stripes == 1 there is NO stripe table: the 4-byte header is followed directly by
		// the single stripe blob, which runs to the end of the level data (> 0 bytes) and codes every block row. Containers with 2 or more stripes (primed or
		// not) always have the table. The table form rejects any truncation (the stripe sizes must exactly fill the data); the compact form has no length, so
		// like a legacy blob it relies on the arith stream's final sync marker (and the KTX2 level size) to detect a truncated level.
		// Flags byte:
		// - bit 0 (XUASTC_LDR_STRIPES_FLAG_PRIMED_MODELS): every stripe's arith models start from the global prior (prior set 0, see
		//   arith::xuastc_ldr_prime_models()) instead of from flat counts. The container may then have 1..XUASTC_LDR_MAX_STRIPES stripes: a 1-stripe
		//   container (always the compact form above) is how a level that isn't split gets primed models. Bit 0 clear: flat (unprimed) models, like a legacy blob's, and 2..XUASTC_LDR_MAX_STRIPES stripes.
		// - bits 1-7: reserved, must be 0 (decoders reject unknown bits). Planned use: selecting one of several prior sets (with bit 0 set), so a later version can
		//   add priors without a layout change.
		// A level without the container is a legacy blob (flat models). Hybrid levels may use the striped hybrid container (XUASTC_LDR_STRIPED_HYBRID_SYNTAX,
		// below), full ZStd levels the striped full ZStd container (XUASTC_LDR_STRIPED_ZSTD_SYNTAX, below).
		const uint32_t XUASTC_LDR_STRIPED_ARITH_SYNTAX = 3; // level byte 0 (after the legacy 0/1/2; 4 = the striped hybrid container, 5 = the striped full ZStd container)
		// Level byte 1. Released decoders (no container support, no syntax byte check) decode syntax byte 3 like a full arith blob, so they read byte 1 as
		// the start of the arith data, whose first 5 bits must be ARITH_HEADER_MARKER (1): with byte 1 = 0x54 they always get 10 instead and fail cleanly
		// ("Unexpected header marker"); any byte 1 outside [0x07, 0x0F] has that property. Unreleased development decoders reject syntax byte 3 earlier
		// ("syntax 3 not supported yet") or, if they know the container, reject the magic.
		const uint32_t XUASTC_LDR_STRIPES_MAGIC = 0x54;
		// The magic of an obsolete, never released development version of this container: deliberately rejected (such files must be re-encoded).
		const uint32_t XUASTC_LDR_STRIPES_MAGIC_OLD_DEV = 0x53;
		const uint32_t XUASTC_LDR_MAX_STRIPES = 16;
		const uint32_t XUASTC_LDR_STRIPES_FLAG_PRIMED_MODELS = 1; // flags bit 0
		const uint32_t XUASTC_LDR_STRIPES_KNOWN_FLAGS = XUASTC_LDR_STRIPES_FLAG_PRIMED_MODELS; // any other flags bit is invalid

		// Striped hybrid level (byte 0 = XUASTC_LDR_STRIPED_HYBRID_SYNTAX, byte 1 = XUASTC_LDR_STRIPES_MAGIC): stripes as above, but the hybrid profile's 9 side
		// streams are shared by all stripes: each Zstd side stream is ONE Zstd frame for the whole level, holding every stripe's data in stripe order. Layout
		// (all integers little endian basisu::packed_uint's):
		//   xuastc_ldr_stripes_header;
		//   9 x u32: the side sections' byte sizes, in the legacy hybrid blob's section order (mean0, mean1, run, coeff, sign, weight2, weight3, weight4,
		//     weight8, see xuastc_ldr_arith_header); 0 = empty;
		//   num_stripes xuastc_ldr_stripe_desc's: m_byte_len = the stripe's arith section size (>= arith::ArithMinExpectedDataBufSize);
		//   (num_stripes - 1) x 9 x u32: for stripes 1..num_stripes-1 (stripe-major), for each side stream k, the byte offset of the stripe's data in the
		//     DECOMPRESSED stream k (stripe 0 starts at 0, the last stripe ends at the stream's end); non-decreasing, and <= the decompressed size;
		//   the stripes' arith sections, in row order (bare: no syntax byte; each starts with the full level header, like a syntax 3 stripe blob's);
		//   the 9 side sections: one Zstd frame each (empty if the stream is empty), except the sign bits, which are stored raw.
		// Every stripe starts each side stream on a byte boundary and must consume its sub-span of every side stream exactly (decoders reject anything else).
		// Flags: as for the striped arith container. Bit 0 (XUASTC_LDR_STRIPES_FLAG_PRIMED_MODELS): every stripe's arith models start from the global prior,
		// minus the weight-side models hybrid never uses (raw weight DPCM, DCT run length/magnitude/mean: they're in the side streams), and the container may
		// have 1 stripe, which is always the compact form: the 4-byte header, the 9 side section sizes, the single stripe's arith section (the rest of the data
		// before the side sections; it codes every block row), the 9 side sections; no stripe table, no offsets. Bit 0 clear: 2..XUASTC_LDR_MAX_STRIPES stripes
		// with the stripe table (an unprimed level that isn't split is a legacy hybrid blob).
		const uint32_t XUASTC_LDR_STRIPED_HYBRID_SYNTAX = 4;
		const uint32_t XUASTC_LDR_HYBRID_NUM_SIDE_SECTIONS = 9;

		// Striped full ZStd level (byte 0 = XUASTC_LDR_STRIPED_ZSTD_SYNTAX, byte 1 = XUASTC_LDR_STRIPES_MAGIC): stripes as above, and the full ZStd profile's 19
		// side streams are shared by all stripes like the hybrid container's (each Zstd side stream is ONE Zstd frame for the whole level, holding every stripe's
		// data in stripe order). No flags byte (the profile has no models to prime; its flags are 0) and no 1-stripe form (a full ZStd level that isn't split is
		// a legacy full ZStd blob). Layout (all integers little endian):
		//   u8 syntax (XUASTC_LDR_STRIPED_ZSTD_SYNTAX), u8 magic (XUASTC_LDR_STRIPES_MAGIC), u8 num_stripes [2, XUASTC_LDR_MAX_STRIPES] (3 bytes);
		//   19 x u32: the side sections' byte sizes, in a legacy full ZStd blob's section order after raw_bits (mode, solid DPCM, endpoint DPCM reuse indices,
		//     use_bc bits, endpoint DPCM 3..8 bit, mean0, mean1, run, coeff, sign, weight2, weight3, weight4, weight8; see xuastc_ldr_full_zstd_header); 0 = empty;
		//   num_stripes xuastc_ldr_stripe_desc's: m_byte_len = the stripe's raw_bits section size;
		//   the offset table: for stripes 0..num_stripes-2 (stripe-major), for each side stream k whose section size is non-zero (in order), the stripe's byte
		//     count in the DECOMPRESSED stream k, as an unsigned LEB128 varint: 7 bits per byte, low group first, bit 7 set = another byte follows; at most 5
		//     bytes, value <= UINT32_MAX, minimal (the last byte is non-zero unless the varint is the single byte 0, so a 5-byte varint's last byte is in
		//     [1, 15]). A stream with an empty section has no entries (every stripe's count is 0). The last stripe gets the rest of each stream (>= 0 bytes);
		//   the stripes' raw_bits sections, in row order: each is exactly what a legacy full ZStd blob's raw_bits section would be for the stripe's rows (the
		//     full level header, the blocks' raw bits, the final sync marker; flushed to a byte);
		//   the 19 side sections: one Zstd frame each (empty if the stream is empty), except the sign bits, which are stored raw.
		// Every stripe starts each side stream on a byte boundary and must consume its raw_bits section (every byte fetched) and its sub-span of every side
		// stream exactly (decoders reject anything else).
		const uint32_t XUASTC_LDR_STRIPED_ZSTD_SYNTAX = 5;
		// The full ZStd profile's side streams: a legacy full ZStd blob's sections 1..19 (all but raw_bits, in xuastc_ldr_full_zstd_header order).
		const uint32_t XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS = 19;
		const uint32_t XUASTC_LDR_STRIPED_MAX_SIDE_SECTIONS = XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS; // the most side sections of any syntax

		// The three striped syntaxes are one layout family (xuastc_ldr_striped_syntax_desc): header, K side section sizes, the stripe table, the side stream
		// offset table, the stripes' primary sections, the K side sections. Syntax 3 is the K = 0 member; syntax 5 the member without a flags byte, with
		// varint offsets and raw_bits primary sections.
		// What a stripe's primary section holds (xuastc_ldr_striped_syntax_desc::m_primary_kind):
		const uint32_t XUASTC_LDR_STRIPED_PRIMARY_ARITH = 0;		// an arith section (syntax 3: after the stripe blob's syntax byte, syntax 4: bare)
		const uint32_t XUASTC_LDR_STRIPED_PRIMARY_RAW_BITS = 1;	// a full ZStd raw_bits section (syntax 5)

		// One row of the striped container family's syntax table (see xuastc_ldr_get_striped_syntax_desc()).
		struct xuastc_ldr_striped_syntax_desc
		{
			uint8_t m_syntax;			// level byte 0
			uint8_t m_num_side;			// K: side sections after the stripes' primary sections (<= XUASTC_LDR_STRIPED_MAX_SIDE_SECTIONS)
			uint8_t m_primary_prefix;	// bytes before the arith section in a stripe's primary section: 1 if every stripe is a legacy full arith blob (syntax byte cFullArith), else 0
			uint8_t m_allowed_flags;	// the container flags bits (XUASTC_LDR_STRIPES_FLAG_*) this syntax may set
			uint8_t m_has_flags;		// 1: the header has the flags byte (xuastc_ldr_stripes_header, 4 bytes); 0: it doesn't (3 bytes) and the flags are 0
			uint8_t m_varint_offsets;	// 0: (num_stripes - 1) x K u32 side stream start offsets; 1: varint byte counts of the non-empty side streams (syntax 5)
			uint8_t m_primary_kind;		// XUASTC_LDR_STRIPED_PRIMARY_ARITH or XUASTC_LDR_STRIPED_PRIMARY_RAW_BITS
			uint32_t m_zstd_side_mask;	// bit k set: side section k is one Zstd frame; clear: raw bytes
		};
		static_assert(XUASTC_LDR_STRIPED_MAX_SIDE_SECTIONS <= 32, "xuastc_ldr_striped_syntax_desc::m_zstd_side_mask has one bit per side section");

		// Returns the syntax table row of a striped container's syntax byte (XUASTC_LDR_STRIPED_ARITH_SYNTAX, XUASTC_LDR_STRIPED_HYBRID_SYNTAX or
		// XUASTC_LDR_STRIPED_ZSTD_SYNTAX), else nullptr (a legacy blob's 0/1/2, anything else).
		const xuastc_ldr_striped_syntax_desc* xuastc_ldr_get_striped_syntax_desc(uint32_t syntax);

		struct xuastc_ldr_stripes_header
		{
			uint8_t m_syntax;		// XUASTC_LDR_STRIPED_ARITH_SYNTAX or XUASTC_LDR_STRIPED_HYBRID_SYNTAX (XUASTC_LDR_STRIPED_ZSTD_SYNTAX: only the first 3 bytes, no m_flags)
			uint8_t m_magic;		// XUASTC_LDR_STRIPES_MAGIC
			uint8_t m_num_stripes;	// [1, XUASTC_LDR_MAX_STRIPES] if m_flags has XUASTC_LDR_STRIPES_FLAG_PRIMED_MODELS, else [2, XUASTC_LDR_MAX_STRIPES]
			uint8_t m_flags;		// XUASTC_LDR_STRIPES_FLAG_* (only XUASTC_LDR_STRIPES_KNOWN_FLAGS may be set)
		};

		struct xuastc_ldr_stripe_desc
		{
			basisu::packed_uint<4> m_byte_len;			// size of this stripe's primary section (syntax 3: its blob, syntax 4: its arith section, syntax 5: its raw_bits section), > 0
			basisu::packed_uint<2> m_num_block_rows;	// > 0
		};
		static_assert(sizeof(xuastc_ldr_stripes_header) == 4, "xuastc_ldr_stripes_header must be 4 bytes");
		static_assert(sizeof(xuastc_ldr_stripe_desc) == 6, "xuastc_ldr_stripe_desc must be 6 bytes");
#pragma pack(pop)

		// The stripe seam rule's row granularity R = 4 / gcd(block_height, 4): block heights 4/8/12 -> 1, 6/10 -> 2, 5 -> 4. Stripe edges then fall on
		// 4-texel boundaries.
		inline uint32_t xuastc_ldr_stripe_row_granularity(uint32_t block_height)
		{
			return (block_height & 1) ? 4 : ((block_height & 2) ? 2 : 1);
		}

		const uint32_t DCT_RUN_LEN_EOB_SYM_INDEX = 64;
		const uint32_t DCT_MAX_ARITH_COEFF_MAG = 255;
		
		const uint32_t DCT_MEAN_LEVELS0 = 9, DCT_MEAN_LEVELS1 = 33;
		
		const uint32_t PART_HASH_BITS = 6u;
		const uint32_t PART_HASH_SIZE = 1u << PART_HASH_BITS;

		const uint32_t TM_HASH_BITS = 7u;
		const uint32_t TM_HASH_SIZE = 1u << TM_HASH_BITS;
				
		typedef basisu::vector<float> fvec;

		extern const uint16_t g_total_unique_patterns[astc_helpers::NUM_ASTC_BLOCK_SIZES][2];
		uint32_t get_total_unique_patterns(uint32_t astc_block_size_index, uint32_t num_parts);
		extern const uint16_t* g_unique_index_to_astc_part_seed[2][astc_helpers::NUM_ASTC_BLOCK_SIZES]; // [num_parts][astc_block_size_index]
		uint16_t unique_pat_index_to_part_seed(uint32_t astc_block_size_index, uint32_t num_parts, uint32_t unique_pat_index);
						
		void init();

		color_rgba blue_contract_enc(color_rgba orig, bool& did_clamp, int encoded_b);
		color_rgba blue_contract_dec(int enc_r, int enc_g, int enc_b, int enc_a);
								
		struct astc_block_grid_config
		{
			uint16_t m_block_width, m_block_height;
			uint16_t m_grid_width, m_grid_height;

			astc_block_grid_config() {}

			astc_block_grid_config(uint32_t block_width, uint32_t block_height, uint32_t grid_width, uint32_t grid_height)
			{
				static_assert(sizeof(*this) == sizeof(uint16_t) * 4, "bad struct size");

				BASIST_ASSERT((block_width >= 4) && (block_width <= 12));
				BASIST_ASSERT((block_height >= 4) && (block_height <= 12));
				m_block_width = (uint16_t)block_width;
				m_block_height = (uint16_t)block_height;

				BASIST_ASSERT((grid_width >= 2) && (grid_width <= block_width));
				BASIST_ASSERT((grid_height >= 2) && (grid_height <= block_height));
				m_grid_width = (uint16_t)grid_width;
				m_grid_height = (uint16_t)grid_height;
			}

			bool operator==(const astc_block_grid_config& other) const
			{
				return (m_block_width == other.m_block_width) && (m_block_height == other.m_block_height) &&
					(m_grid_width == other.m_grid_width) && (m_grid_height == other.m_grid_height);
			}
		};

						
		void decode_endpoints_ise20(uint32_t cem_index, const uint8_t* pEndpoint_vals, color32& l, color32& h);
		void decode_endpoints(uint32_t cem_index, const uint8_t* pEndpoint_vals, uint32_t endpoint_ise_index, color32& l, color32& h, float* pScale = nullptr);

		void decode_endpoints_ise20(uint32_t cem_index, const uint8_t* pEndpoint_vals, color_rgba& l, color_rgba& h);
		void decode_endpoints(uint32_t cem_index, const uint8_t* pEndpoint_vals, uint32_t endpoint_ise_index, color_rgba& l, color_rgba& h, float* pScale = nullptr);

		class dct2f
		{
			enum { cMaxSize = 12 };

		public:
			// Exact IEEE-754 float32 precomputed 8x8 DCT-II basis tables (288 bytes total: 32 B + 256 B):
			//   s_dct8_a[0]    = sqrtf(1.0f / 8.0f), s_dct8_a[1..7] = sqrtf(2.0f / 8.0f)
			//   s_dct8_c[u][x] = correctly-rounded float32 cos((float(pi) * float((2*x+1)*u)) / 16.0f)
			// Shared by dct2f::init(8, 8) and encoder/basisu_metrics_fast.cpp for cross-OS/cross-libm determinism.
			static constexpr float s_dct8_a[8] =
			{
				0.353553385f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f
			};

			static constexpr float s_dct8_c[8][8] =
			{
				{ 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f },
				{ 0.980785251f, 0.831469595f, 0.555570185f, 0.195090234f, -0.195090324f, -0.555570364f, -0.831469655f, -0.98078531f },
				{ 0.923879504f, 0.382683426f, -0.382683516f, -0.923879623f, -0.923879504f, -0.382683128f, 0.382683605f, 0.923879564f },
				{ 0.831469595f, -0.195090324f, -0.98078531f, -0.555570006f, 0.555570424f, 0.980785251f, 0.19509007f, -0.831469774f },
				{ 0.707106769f, -0.707106769f, -0.70710665f, 0.707107008f, 0.707106769f, -0.707107246f, -0.707106531f, 0.707106829f },
				{ 0.555570185f, -0.98078531f, 0.195090413f, 0.831469357f, -0.831469774f, -0.195090219f, 0.98078531f, -0.555570841f },
				{ 0.382683426f, -0.923879504f, 0.923879564f, -0.382683903f, -0.382682979f, 0.923879325f, -0.923879743f, 0.382683903f },
				{ 0.195090234f, -0.555570006f, 0.831469357f, -0.980785191f, 0.980785429f, -0.831469595f, 0.555571139f, -0.195091546f }
			};

			static_assert(sizeof(s_dct8_a) == 32u, "s_dct8_a must be 32 bytes (8 floats)");
			static_assert(sizeof(s_dct8_c) == 256u, "s_dct8_c must be 256 bytes (8x8 floats)");

			dct2f() : m_rows(0u), m_cols(0u) {}

			// call with grid_height/grid_width (INVERTED)
			bool init(uint32_t rows, uint32_t cols);
			
			uint32_t rows() const { return m_rows; }
			uint32_t cols() const { return m_cols; }

			void forward(const float* pSrc, float* pDst, fvec& work) const;
			
			void inverse(const float* pSrc, float* pDst, fvec& work) const;
			
			// check variants use a less optimized implementation, used for sanity checking
			void inverse_check(const float* pSrc, float* pDst, fvec& work) const;
			
			void forward(const float* pSrc, uint32_t src_stride,
				float* pDst, uint32_t dst_stride, fvec& work) const;

			void forward(const float* pSrc, uint32_t src_stride,
				float* pDst, uint32_t dst_stride, float* pWork) const;
			
			void inverse(const float* pSrc, uint32_t src_stride,
				float* pDst, uint32_t dst_stride, fvec& work) const;
			
			void inverse_check(const float* pSrc, uint32_t src_stride,
				float* pDst, uint32_t dst_stride, fvec& work) const;

		private:
			uint32_t m_rows, m_cols;
			fvec m_c_col;   // [u*m_rows + x]
			fvec m_c_row;   // [v*m_cols + y]
			fvec m_a_col;   // alpha(u)
			fvec m_a_row;   // alpha(v)
		};

		struct dct_syms
		{
			dct_syms()
			{
				clear();
			}

			void clear()
			{
				m_dc_sym = 0;
				m_num_dc_levels = 0;
				m_coeffs.resize(0);
				m_max_coeff_mag = 0;
				m_max_zigzag_index = 0;
			}

			uint32_t m_dc_sym;
			uint32_t m_num_dc_levels;

			struct coeff
			{
				uint16_t m_num_zeros;
				int16_t m_coeff; // or INT16_MAX if invalid

				coeff() {}
				coeff(uint16_t num_zeros, int16_t coeff_val) : m_num_zeros(num_zeros), m_coeff(coeff_val) {}
			};

			//basisu::static_vector<coeff, 65> m_coeffs;
			basisu::vector<coeff> m_coeffs;

			uint32_t m_max_coeff_mag;
			uint32_t m_max_zigzag_index;
		};
				
		struct grid_dim_key
		{
			int m_grid_width;
			int m_grid_height;

			grid_dim_key() {}

			grid_dim_key(int w, int h) : m_grid_width(w), m_grid_height(h) {}

			bool operator== (const grid_dim_key& rhs) const
			{
				return (m_grid_width == rhs.m_grid_width) && (m_grid_height == rhs.m_grid_height);
			}
		};

		struct grid_dim_value
		{
			basisu::int_vec m_zigzag;
			dct2f m_dct;
		};

		typedef basisu::hash_map<grid_dim_key, grid_dim_value, bit_hasher<grid_dim_key> > grid_dim_hash_map;
				
		const float DEADZONE_ALPHA = .5f;
		const float SCALED_WEIGHT_BASE_CODING_SCALE = .5f; // typically ~5 bits [0,32], or 3 [0,8]

		struct sample_quant_table_state
		{
			float m_q, m_sx, m_sy, m_level_scale;

			void init(float q,
				uint32_t block_width, uint32_t block_height,
				float level_scale)
			{
				m_q = q;
				m_level_scale = level_scale;

				const int Bx = block_width, By = block_height;

				m_sx = (float)8.0f / (float)Bx;
				m_sy = (float)8.0f / (float)By;
			}
		};

		class grid_weight_dct
		{
		public:
			grid_weight_dct() :
				m_block_width(0),
				m_block_height(0)
			{
				basisu::clear_obj(m_quant_base_tab);
				basisu::clear_obj(m_grid_dim_lut);
			}

			grid_weight_dct(const grid_weight_dct&) = delete;
			grid_weight_dct& operator=(const grid_weight_dct&) = delete;

			void init(uint32_t block_width, uint32_t block_height);
			
			static uint32_t get_num_weight_dc_levels(uint32_t weight_ise_range)
			{
				float scaled_weight_coding_scale = SCALED_WEIGHT_BASE_CODING_SCALE;
				if (weight_ise_range <= astc_helpers::BISE_8_LEVELS)
					scaled_weight_coding_scale = 1.0f / 8.0f;

				return (uint32_t)(64.0f * scaled_weight_coding_scale) + 1;
			}

			bool decode_block_weights(
				float q, uint32_t plane_index, // plane of weights to decode and IDCT from syms
				astc_helpers::log_astc_block& log_blk, // must be initialized except for the plane weights which are decoded
				fvec& dct_work, // thread local
				const dct_syms& syms,
				float precomputed_span_len = -1.0f) const;

			// Pure-scalar fused sparse outer-product variant of decode_block_weights().
			// Bit-for-bit identical to decode_block_weights_simd() (SSE 4.1 / WASM SIMD / ARM64 NEON).
			bool decode_block_weights_scalar(
				float q, uint32_t plane_index, // plane of weights to decode and IDCT from syms
				astc_helpers::log_astc_block& log_blk, // must be initialized except for the plane weights which are decoded
				const dct_syms& syms,
				float precomputed_span_len = -1.0f) const;

#if BASISD_TRANSCODER_SIMD
			// SIMD (SSE 4.1/WASM SIMD/ARM64 NEON) variant of decode_block_weights().
			// Only call this if the caller permitted SIMD in basisu_transcoder_init().
			bool decode_block_weights_simd(
				float q, uint32_t plane_index, // plane of weights to decode and IDCT from syms
				astc_helpers::log_astc_block& log_blk, // must be initialized except for the plane weights which are decoded
				const dct_syms& syms,
				float precomputed_span_len = -1.0f) const;
#endif
						
			uint32_t m_block_width, m_block_height;

			// Bilinearly sampled JPEG baseline luma quant table values for this block size, [x + y * MAX_BLOCK_DIM] (see sample_quant_table()).
			float m_quant_base_tab[astc_helpers::MAX_BLOCK_DIM * astc_helpers::MAX_BLOCK_DIM];

			grid_dim_hash_map m_grid_dim_key_vals;

			// Direct O(1) lookup table into m_grid_dim_key_vals, indexed by [grid_width][grid_height] (nullptr if invalid for this block size).
			// Populated after all inserts in init() complete; m_grid_dim_key_vals is never mutated afterwards.
			const grid_dim_value* m_grid_dim_lut[astc_helpers::MAX_BLOCK_DIM + 1][astc_helpers::MAX_BLOCK_DIM + 1];

			inline const grid_dim_value* find_grid_dim_val(uint32_t grid_width, uint32_t grid_height) const
			{
				const grid_dim_value* pVal = ((grid_width <= astc_helpers::MAX_BLOCK_DIM) && (grid_height <= astc_helpers::MAX_BLOCK_DIM))
					? m_grid_dim_lut[grid_width][grid_height]
					: nullptr;

#if BASISU_DEBUG_CHECKS
				{
					auto it = m_grid_dim_key_vals.find(grid_dim_key((int)grid_width, (int)grid_height));
					BASIST_ASSERT((it == m_grid_dim_key_vals.end()) ? (pVal == nullptr) : (pVal == &it->second));
					BASISU_NOTE_UNUSED(it);
				}
#endif

				return pVal;
			}
						
			// Adaptively compensate for weight level quantization noise being fed into the DCT. 
			// The more coursely the weight levels are quantized, the more noise injected, and the more noise will be spread between multiple AC coefficients.
			// This will cause some previously 0 coefficients to increase in mag, but they're likely noise. So carefully nudge the quant step size to compensate.
			static float scale_quant_steps(int Q_astc, float gamma = 0.1f /*.13f*/, float clamp_max = 2.0f)
			{
				BASIST_ASSERT(Q_astc >= 2);
				float factor = 63.0f / (Q_astc - 1);
				float scaled = basisu::det_powf(factor, gamma);
				scaled = basisu::clamp<float>(scaled, 1.0f, clamp_max);
				return scaled;
			}

			float compute_level_scale(float q, float span_len, uint32_t grid_width, uint32_t grid_height, uint32_t weight_ise_range) const;

			int sample_quant_table(sample_quant_table_state& state, uint32_t x, uint32_t y) const;

			// Same result as sample_quant_table(), but uses the precomputed m_quant_base_tab[] instead of bilinearly sampling the JPEG quant table.
			// With x87 extended precision (e.g. 32-bit builds without SSE float math), sample_quant_table() keeps its intermediates at extended
			// precision, so very rarely (right at a rounding boundary) the two can differ by 1 quant step. The decoded weights don't affect later
			// blocks, so like a minor IDCT difference this only very slightly changes a block's weights.
			inline int sample_quant_table_precomputed(sample_quant_table_state& state, uint32_t x, uint32_t y) const
			{
				BASIST_ASSERT((x || y) && (x < astc_helpers::MAX_BLOCK_DIM) && (y < astc_helpers::MAX_BLOCK_DIM));

				int quant_scale = 1;
				if (state.m_q < 100.0f)
				{
					quant_scale = (int)(m_quant_base_tab[x + y * astc_helpers::MAX_BLOCK_DIM] * state.m_level_scale + 0.5f);
					quant_scale = basisu::maximum<int>(1, quant_scale);
				}

#if BASISU_DEBUG_CHECKS
				BASIST_ASSERT(basisu::iabs(quant_scale - sample_quant_table(state, x, y)) <= 1);
#endif
				return quant_scale;
			}

			void compute_quant_table(float q,
				uint32_t grid_width, uint32_t grid_height,
				float level_scale, int* dct_quant_tab) const;
			
			float get_max_span_len(const astc_helpers::log_astc_block& log_blk, uint32_t plane_index) const;
			void get_max_span_lens(const astc_helpers::log_astc_block& log_blk, float span_lens[2]) const;
			
			inline int quantize_deadzone(float d, int L, float alpha, uint32_t x, uint32_t y) const
			{
				BASIST_ASSERT((x < m_block_width) && (y < m_block_height));

				if (((x == 1) && (y == 0)) ||
					((x == 0) && (y == 1)))
				{
					return (int)std::round(d / (float)L);
				}

				// L = quant step, alpha in [0,1.2] (typical 0.7-0.85)
				if (L <= 0) 
					return 0;

				float s = fabsf(d);
				float tau = alpha * float(L);                 // half-width of the zero band

				if (s <= tau) 
					return 0;                       // inside dead-zone towards zero

				// Quantize the residual outside the dead-zone with mid-tread rounding
				float qf = (s - tau) / float(L);
				int   q = (int)floorf(qf + 0.5f);            // ties-nearest
				return (d < 0.0f) ? -q : q;
			}

			inline float dequant_deadzone(int q, int L, float alpha, uint32_t x, uint32_t y) const
			{
				BASIST_ASSERT((x < m_block_width) && (y < m_block_height));

				if (((x == 1) && (y == 0)) ||
					((x == 0) && (y == 1)))
				{
					return (float)q * (float)L;
				}

				if (q == 0 || L <= 0) 
					return 0.0f;

				float tau = alpha * float(L);
				float mag = tau + float(abs(q)) * float(L);   // center of the (nonzero) bin
				return (q < 0) ? -mag : mag;
			}
		};

		struct trial_mode
		{
			uint32_t m_grid_width;
			uint32_t m_grid_height;
			uint32_t m_cem;
			int m_ccs_index;
			uint32_t m_endpoint_ise_range;
			uint32_t m_weight_ise_range;
			uint32_t m_num_parts;

			bool operator==(const trial_mode& other) const
			{
#define BU_COMP(a) if (a != other.a) return false;
				BU_COMP(m_grid_width);
				BU_COMP(m_grid_height);
				BU_COMP(m_cem);
				BU_COMP(m_ccs_index);
				BU_COMP(m_endpoint_ise_range);
				BU_COMP(m_weight_ise_range);
				BU_COMP(m_num_parts);
#undef BU_COMP
				return true;
			}

			bool operator<(const trial_mode& rhs) const
			{
#define BU_COMP(a) if (a < rhs.a) return true; else if (a > rhs.a) return false;
				BU_COMP(m_grid_width);
				BU_COMP(m_grid_height);
				BU_COMP(m_cem);
				BU_COMP(m_ccs_index);
				BU_COMP(m_endpoint_ise_range);
				BU_COMP(m_weight_ise_range);
				BU_COMP(m_num_parts);
#undef BU_COMP
				return false;
			}

			operator size_t() const
			{
				size_t h = 0xABC1F419;
#define BU_FIELD(a) do { h ^= hash_hsieh(reinterpret_cast<const uint8_t *>(&a), sizeof(a)); } while(0)
				BU_FIELD(m_grid_width);
				BU_FIELD(m_grid_height);
				BU_FIELD(m_cem);
				BU_FIELD(m_ccs_index);
				BU_FIELD(m_endpoint_ise_range);
				BU_FIELD(m_weight_ise_range);
				BU_FIELD(m_num_parts);
#undef BU_FIELD
				return h;
			}
		};

		// Organize trial modes for faster initial mode triaging.
		const uint32_t OTM_NUM_CEMS = 14; // 0-13 (13=highest valid LDR CEM)
		const uint32_t OTM_NUM_SUBSETS = 3; // 1-3
		const uint32_t OTM_NUM_CCS = 5; // -1 to 3
		const uint32_t OTM_NUM_GRID_SIZES = 2; // 0=small or 1=large (grid_w>=block_w-1 and grid_h>=block_h-1)
		const uint32_t OTM_NUM_GRID_ANISOS = 3; // 0=W=H, 1=W>H, 2=W<H
				
		inline uint32_t calc_grid_size_val(uint32_t grid_width, uint32_t grid_height, uint32_t block_width, uint32_t block_height)
		{
			return (grid_width >= (block_width - 1)) && (grid_height >= (block_height - 1));
		}

		inline uint32_t calc_grid_aniso_val(uint32_t gw, uint32_t gh, uint32_t bw, uint32_t bh)
		{
			BASIST_ASSERT((gw > 0) && (gh > 0));
			BASIST_ASSERT((bw > 0) && (bh > 0));
			BASIST_ASSERT((gw <= 12) && (gh <= 12) && (bw <= 12) && (bh <= 12));
			BASIST_ASSERT((gw <= bw) && (gh <= bh));
						
#if 0
			// Prev. code:
			uint32_t grid_aniso = 0;
			if (tm.m_grid_width != tm.m_grid_height) // not optimal for non-square block sizes
			{
				const float grid_x_fract = (float)tm.m_grid_width / (float)block_width;
				const float grid_y_fract = (float)tm.m_grid_height / (float)block_height;
				if (grid_x_fract >= grid_y_fract)
					grid_aniso = 1;
				else if (grid_x_fract < grid_y_fract)
					grid_aniso = 2;
			}
#endif
			// Compare gw/bw vs. gh/bh using integer math:
			// gw*bh >= gh*bw  -> X-dominant (1), else Y-dominant (2)
			const uint32_t lhs = gw * bh;
			const uint32_t rhs = gh * bw;

			// Equal (isotropic), X=Y
			if (lhs == rhs)
				return 0;

			// Anisotropic - 1=X, 2=Y
			return (lhs >= rhs) ? 1 : 2;
		}

		struct grouped_trial_modes
		{
			basisu::uint_vec m_tm_groups[OTM_NUM_CEMS][OTM_NUM_SUBSETS][OTM_NUM_CCS][OTM_NUM_GRID_SIZES][OTM_NUM_GRID_ANISOS]; // indices of encoder trial modes in each bucket

			void clear()
			{
				for (uint32_t cem_iter = 0; cem_iter < OTM_NUM_CEMS; cem_iter++)
					for (uint32_t subsets_iter = 0; subsets_iter < OTM_NUM_SUBSETS; subsets_iter++)
						for (uint32_t ccs_iter = 0; ccs_iter < OTM_NUM_CCS; ccs_iter++)
							for (uint32_t grid_sizes_iter = 0; grid_sizes_iter < OTM_NUM_GRID_SIZES; grid_sizes_iter++)
								for (uint32_t grid_anisos_iter = 0; grid_anisos_iter < OTM_NUM_GRID_ANISOS; grid_anisos_iter++)
									m_tm_groups[cem_iter][subsets_iter][ccs_iter][grid_sizes_iter][grid_anisos_iter].clear();
			}

			void add(uint32_t block_width, uint32_t block_height,
				const trial_mode& tm, uint32_t tm_index)
			{
				const uint32_t cem_index = tm.m_cem;
				BASIST_ASSERT(cem_index < OTM_NUM_CEMS);

				const uint32_t subset_index = tm.m_num_parts - 1;
				BASIST_ASSERT(subset_index < OTM_NUM_SUBSETS);

				const uint32_t ccs_index = tm.m_ccs_index + 1;
				BASIST_ASSERT(ccs_index < OTM_NUM_CCS);

				const uint32_t grid_size = (tm.m_grid_width >= (block_width - 1)) && (tm.m_grid_height >= (block_height - 1));
				const uint32_t grid_aniso = calc_grid_aniso_val(tm.m_grid_width, tm.m_grid_height, block_width, block_height);

				basisu::uint_vec& v = m_tm_groups[cem_index][subset_index][ccs_index][grid_size][grid_aniso];
				if (!v.capacity())
					v.reserve(64);

				v.push_back(tm_index);
			}

			uint32_t count_used_groups() const
			{
				uint32_t n = 0;

				for (uint32_t cem_iter = 0; cem_iter < OTM_NUM_CEMS; cem_iter++)
					for (uint32_t subsets_iter = 0; subsets_iter < OTM_NUM_SUBSETS; subsets_iter++)
						for (uint32_t ccs_iter = 0; ccs_iter < OTM_NUM_CCS; ccs_iter++)
							for (uint32_t grid_sizes_iter = 0; grid_sizes_iter < OTM_NUM_GRID_SIZES; grid_sizes_iter++)
								for (uint32_t grid_anisos_iter = 0; grid_anisos_iter < OTM_NUM_GRID_ANISOS; grid_anisos_iter++)
								{
									if (m_tm_groups[cem_iter][subsets_iter][ccs_iter][grid_sizes_iter][grid_anisos_iter].size())
										n++;
								}
				return n;
			}
		};

		extern grouped_trial_modes g_grouped_encoder_trial_modes[astc_helpers::cTOTAL_BLOCK_SIZES];

		inline const basisu::uint_vec& get_tm_candidates(const grouped_trial_modes& grouped_enc_trial_modes,
			uint32_t cem_index, uint32_t subset_index, uint32_t ccs_index, uint32_t grid_size, uint32_t grid_aniso)
		{
			BASIST_ASSERT(cem_index < OTM_NUM_CEMS);
			BASIST_ASSERT(subset_index < OTM_NUM_SUBSETS);
			BASIST_ASSERT(ccs_index < OTM_NUM_CCS);
			BASIST_ASSERT(grid_size < OTM_NUM_GRID_SIZES);
			BASIST_ASSERT(grid_aniso < OTM_NUM_GRID_ANISOS);

			const basisu::uint_vec& modes = grouped_enc_trial_modes.m_tm_groups[cem_index][subset_index][ccs_index][grid_size][grid_aniso];
			return modes;
		}

		const uint32_t CFG_PACK_GRID_BITS = 7;
		const uint32_t CFG_PACK_CEM_BITS = 3;
		const uint32_t CFG_PACK_CCS_BITS = 3;
		const uint32_t CFG_PACK_SUBSETS_BITS = 2;
		const uint32_t CFG_PACK_WISE_BITS = 4;
		const uint32_t CFG_PACK_EISE_BITS = 5;

		extern const int s_unique_ldr_index_to_astc_cem[6];

		enum class xuastc_mode
		{
			cMODE_SOLID = 0,
			cMODE_RAW = 1,

			// Full cfg, partition ID, and all endpoint value reuse.
			cMODE_REUSE_CFG_ENDPOINTS_LEFT = 2,
			cMODE_REUSE_CFG_ENDPOINTS_UP = 3,
			cMODE_REUSE_CFG_ENDPOINTS_DIAG = 4,

			cMODE_RUN = 5,

			cMODE_TOTAL,
		};

		enum class xuastc_zstd_mode
		{
			// len=1 bits
			cMODE_RAW = 0b0,

			// len=2 bits
			cMODE_RUN = 0b01,

			// len=4 bits
			cMODE_SOLID = 0b0011,
			cMODE_REUSE_CFG_ENDPOINTS_LEFT = 0b0111, 
			cMODE_REUSE_CFG_ENDPOINTS_UP = 0b1011,   
			cMODE_REUSE_CFG_ENDPOINTS_DIAG = 0b1111  
		};

		const uint32_t XUASTC_LDR_MODE_BYTE_IS_BASE_OFS_FLAG = 1 << 3;
		const uint32_t XUASTC_LDR_MODE_BYTE_PART_HASH_HIT = 1 << 4;
		const uint32_t XUASTC_LDR_MODE_BYTE_DPCM_ENDPOINTS_FLAG = 1 << 5;
		const uint32_t XUASTC_LDR_MODE_BYTE_TM_HASH_HIT_FLAG = 1 << 6;
		const uint32_t XUASTC_LDR_MODE_BYTE_USE_DCT = 1 << 7;

		enum class xuastc_ldr_syntax
		{
			cFullArith = 0,
			cHybridArithZStd = 1,
			cFullZStd = 2,

			cTotal
		};

		void create_encoder_trial_modes_table(uint32_t block_width, uint32_t block_height,
			basisu::vector<trial_mode>& encoder_trial_modes, grouped_trial_modes& grouped_encoder_trial_modes,
			bool print_debug_info, bool print_modes);

		extern basisu::vector<trial_mode> g_encoder_trial_modes[astc_helpers::cTOTAL_BLOCK_SIZES];

#if 0
		// Which ASTC block packer the XUASTC LDR->ASTC transcoder uses (the outputs are identical). A runtime switch so one build can A/B test and profile both.
		enum xuastc_ldr_pack_mode
		{
			cXUASTCLDRPackReference = 0,			// astc_helpers::pack_astc_block()
			cXUASTCLDRPackStreamlined = 1,			// basist::astc_pack_block_xuastc_ldr() (fast scalar/SIMD packer)
			cXUASTCLDRPackLegacyStreamlined = 2		// astc_helpers::pack_astc_block_xuastc_ldr()
		};

		extern uint32_t g_xuastc_ldr_pack_mode;
#endif
				
		inline uint32_t part_hash_index(uint32_t x)
		{
			// fib hash
			return (x * 2654435769u) & (PART_HASH_SIZE - 1);
		}

		// Full ZStd syntax only
		inline uint32_t tm_hash_index(uint32_t x)
		{
			// fib hash
			return (x * 2654435769u) & (TM_HASH_SIZE - 1);
		}

		// TODO: Some fields are unused during transcoding.
		struct prev_block_state
		{
			bool m_was_solid_color;
			bool m_used_weight_dct;
			bool m_first_endpoint_uses_bc;
			bool m_reused_full_cfg;
			bool m_used_part_hash;

			int m_tm_index; // -1 if invalid (solid color block)
			uint32_t m_base_cem_index; // doesn't include base+ofs
			uint32_t m_subset_index, m_ccs_index, m_grid_size, m_grid_aniso;

			prev_block_state()
			{
				clear();
			}

			void clear()
			{
				basisu::clear_obj(*this);
			}
		};

		struct prev_block_state_full_zstd
		{
			int m_tm_index; // -1 if invalid (solid color block)
			
			bool was_solid_color() const { return m_tm_index < 0; }

			prev_block_state_full_zstd()
			{
				clear();
			}

			void clear()
			{
				basisu::clear_obj(*this);
			}
		};

		inline uint32_t cem_to_ldrcem_index(uint32_t cem)
		{
			switch (cem)
			{
			case astc_helpers::CEM_LDR_LUM_DIRECT: return 0;
			case astc_helpers::CEM_LDR_LUM_ALPHA_DIRECT: return 1;
			case astc_helpers::CEM_LDR_RGB_BASE_SCALE: return 2;
			case astc_helpers::CEM_LDR_RGB_DIRECT: return 3;
			case astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET: return 4;
			case astc_helpers::CEM_LDR_RGB_BASE_SCALE_PLUS_TWO_A: return 5;
			case astc_helpers::CEM_LDR_RGBA_DIRECT: return 6;
			case astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET: return 7;
			default:
				BASIST_ASSERT(0);
				break;
			}

			return 0;
		}

		bool requantize_ise_endpoints(uint32_t cem,
			uint32_t src_ise_endpoint_range, const uint8_t* pSrc_endpoints,
			uint32_t dst_ise_endpoint_range, uint8_t* pDst_endpoints);
				
		bool pack_base_offset(
			uint32_t cem_index, uint32_t dst_ise_endpoint_range, uint8_t* pPacked_endpoints,
			const color_rgba& l, const color_rgba& h,
			bool use_blue_contraction, bool auto_disable_blue_contraction_if_clamped,
			bool& blue_contraction_clamped_flag, bool& base_ofs_clamped_flag, bool& endpoints_swapped);

		bool convert_endpoints_across_cems(
			uint32_t prev_cem, uint32_t prev_endpoint_ise_range, const uint8_t* pPrev_endpoints,
			uint32_t dst_cem, uint32_t dst_endpoint_ise_range, uint8_t* pDst_endpoints,
			bool always_repack,
			bool use_blue_contraction, bool auto_disable_blue_contraction_if_clamped,
			bool& blue_contraction_clamped_flag, bool& base_ofs_clamped_flag);

		uint32_t get_total_unique_patterns(uint32_t astc_block_size_index, uint32_t num_parts);
		//uint16_t unique_pat_index_to_part_seed(uint32_t astc_block_size_index, uint32_t num_parts, uint32_t unique_pat_index);

		// num_stripes: the level's number of stripes (1 = not striped). stripe_index: the stripe the block belongs to, in [0, num_stripes) (0 if not striped).
		// The init callback is called once, before any block callback, so a back end can set up per-stripe state there. Block callbacks may be called
		// concurrently for disjoint blocks ONLY through xuastc_ldr_decompress_image_allow_parallel(..., true) (see basist::transcoder_job_pool); every other
		// entry point calls them serially, in raster order.
		typedef bool (*xuastc_decomp_image_init_callback_ptr)(uint32_t num_blocks_x, uint32_t num_blocks_y, uint32_t block_width, uint32_t block_height, bool srgb_decode_profile, float dct_q, bool has_alpha, uint32_t num_stripes, void* pData);
		typedef bool (*xuastc_decomp_image_block_callback_ptr)(uint32_t bx, uint32_t by, const astc_helpers::log_astc_block& log_blk, uint32_t stripe_index, uint32_t num_stripes, void* pData);
				
		bool xuastc_ldr_decompress_image(
			const uint8_t* pComp_data, size_t comp_data_size,
			uint32_t& astc_block_width, uint32_t& astc_block_height,
			uint32_t& actual_width, uint32_t& actual_height, bool& has_alpha, bool& uses_srgb_astc_decode_mode,
			bool debug_output,
			xuastc_decomp_image_init_callback_ptr pInit_callback, void *pInit_callback_data,
			xuastc_decomp_image_block_callback_ptr pBlock_callback, void *pBlock_callback_data);

		// Same as xuastc_ldr_decompress_image() (which is always serial), plus opt-in threading: if allow_parallel_decoding is true, a global job pool is set
		// (basist::basisu_transcoder_set_job_pool()) with get_total_threads() > 1, and the level is striped, the stripes are decoded in parallel (one task per
		// stripe), so the block callback may be called concurrently for disjoint blocks and must be thread safe. The init callback is still called once, serially, first.
		// Only pass true if the caller opted in (cDecodeFlagsAllowJobPool) and follows the job pool contract; never from inside a task running on the same pool.
		bool xuastc_ldr_decompress_image_allow_parallel(
			const uint8_t* pComp_data, size_t comp_data_size,
			uint32_t& astc_block_width, uint32_t& astc_block_height,
			uint32_t& actual_width, uint32_t& actual_height, bool& has_alpha, bool& uses_srgb_astc_decode_mode,
			bool debug_output,
			xuastc_decomp_image_init_callback_ptr pInit_callback, void *pInit_callback_data,
			xuastc_decomp_image_block_callback_ptr pBlock_callback, void *pBlock_callback_data,
			bool allow_parallel_decoding);

		// Decodes only block rows [first_block_row, first_block_row + num_block_rows) (clamped to the image); rows above first_block_row are unavailable, like the image top.
		// The block callback is called once per decoded block, in raster order. Legacy blobs only (syntax byte 0/1/2): a striped container (XUASTC_LDR_STRIPED_ARITH_SYNTAX,
		// XUASTC_LDR_STRIPED_HYBRID_SYNTAX, XUASTC_LDR_STRIPED_ZSTD_SYNTAX) is rejected, only xuastc_ldr_decompress_image() decodes it (it decodes legacy blobs as (0, UINT32_MAX)).
		// stripe_index/num_stripes are passed through to the callbacks (0/1 for a non-striped level); stripe_index must be < num_stripes.
		// stripe_flags: the flags byte of the striped container the blob is a stripe of (XUASTC_LDR_STRIPES_FLAG_*), 0 for a legacy blob. With
		// XUASTC_LDR_STRIPES_FLAG_PRIMED_MODELS the blob must be full arith (syntax byte 0). Unknown bits are rejected.
		bool xuastc_ldr_decompress_image_block_rows(
			const uint8_t* pComp_data_all, size_t comp_data_size_all,
			uint32_t& astc_block_width, uint32_t& astc_block_height,
			uint32_t& actual_width, uint32_t& actual_height, bool& has_alpha, bool& uses_srgb_astc_decode_mode,
			bool debug_output,
			xuastc_decomp_image_init_callback_ptr pInit_callback, void *pInit_callback_data,
			xuastc_decomp_image_block_callback_ptr pBlock_callback, void *pBlock_callback_data,
			uint32_t first_block_row, uint32_t num_block_rows,
			uint32_t stripe_index, uint32_t num_stripes,
			uint32_t stripe_flags);

		// Decodes block rows of ONE stripe of a striped hybrid level (XUASTC_LDR_STRIPED_HYBRID_SYNTAX) from its parts, exactly as the striped decoder decodes it:
		// the stripe's bare arith section (no syntax byte) and its sub-spans of the 9 DECOMPRESSED side streams (pSide_data[k]/side_len[k], k in the container's
		// side section order; nullptr is valid for an empty span), each of which must be consumed exactly. For the encoder's per-stripe self-validation.
		// The other params are as xuastc_ldr_decompress_image_block_rows()'s; stripe_flags must be valid for the striped hybrid container.
		bool xuastc_ldr_decompress_hybrid_stripe_rows(
			const uint8_t* pArith_data, size_t arith_data_size,
			const uint8_t* const pSide_data[], const size_t side_len[],
			uint32_t& astc_block_width, uint32_t& astc_block_height,
			uint32_t& actual_width, uint32_t& actual_height, bool& has_alpha, bool& uses_srgb_astc_decode_mode,
			bool debug_output,
			xuastc_decomp_image_init_callback_ptr pInit_callback, void *pInit_callback_data,
			xuastc_decomp_image_block_callback_ptr pBlock_callback, void *pBlock_callback_data,
			uint32_t first_block_row, uint32_t num_block_rows,
			uint32_t stripe_index, uint32_t num_stripes,
			uint32_t stripe_flags);

		// Decodes block rows of ONE stripe of a striped full ZStd level (XUASTC_LDR_STRIPED_ZSTD_SYNTAX) from its parts, exactly as the striped decoder decodes it:
		// the stripe's raw_bits section and its sub-spans of the 19 DECOMPRESSED side streams (pSide_data[k]/side_len[k], k in the container's side section
		// order; nullptr is valid for an empty span); raw_bits and each span must be consumed exactly. For the encoder's per-stripe self-validation.
		// The other params are as xuastc_ldr_decompress_image_block_rows()'s (syntax 5 has no stripe flags).
		bool xuastc_ldr_decompress_zstd_stripe_rows(
			const uint8_t* pRaw_bits, size_t raw_bits_size,
			const uint8_t* const pSide_data[], const size_t side_len[],
			uint32_t& astc_block_width, uint32_t& astc_block_height,
			uint32_t& actual_width, uint32_t& actual_height, bool& has_alpha, bool& uses_srgb_astc_decode_mode,
			bool debug_output,
			xuastc_decomp_image_init_callback_ptr pInit_callback, void *pInit_callback_data,
			xuastc_decomp_image_block_callback_ptr pBlock_callback, void *pBlock_callback_data,
			uint32_t first_block_row, uint32_t num_block_rows,
			uint32_t stripe_index, uint32_t num_stripes);

		// Returns the number of stripes of a whole XUASTC LDR level blob (the data xuastc_ldr_decompress_image() takes): 1 if it isn't striped (legacy full arith,
		// hybrid or full Zstd; not validated), or 1..XUASTC_LDR_MAX_STRIPES for a striped arith, hybrid or full Zstd container (1 only with primed models), which is validated
		// exactly like the striped decoder does before decoding (container, stripe table, every stripe's level header, row counts, seam rule, the side sections'
		// claimed sizes and offsets; no blocks are decoded, nothing is decompressed).
		// Returns 0 if the data is empty or the striped container is invalid. If pStripe_flags isn't nullptr, it receives the container's flags byte
		// (XUASTC_LDR_STRIPES_FLAG_*; 0 for a legacy blob or on error).
		uint32_t xuastc_ldr_get_num_stripes(const uint8_t* pComp_data, size_t comp_data_size, uint32_t* pStripe_flags = nullptr);
		
	} // namespace astc_ldr_t

	namespace arith_fastbits_f32
	{
		enum { TABLE_BITS = 8 };               // 256..1024 entries typical (8..10)
		enum { TABLE_SIZE = 1 << TABLE_BITS };
		enum { MANT_BITS = 23 };
		enum { FRAC_BITS = (int)MANT_BITS - (int)TABLE_BITS }; // int casts: arithmetic between two different (unnamed) enums is deprecated in C++20
		enum { FRAC_MASK = (1u << FRAC_BITS) - 1u };

		extern bool g_initialized;
		extern float g_lut_edge[TABLE_SIZE + 1]; // samples at m = 1 + i/TABLE_SIZE (for linear)

		inline void init()
		{
			if (g_initialized)
				return;

			// Evaluate log() in double and narrow to float so the one-time LUT is identically rounded across all libms.
			const double inv_ln2 = 1.44269504088896340736; // 1/ln(2)

			for (int i = 0; i <= TABLE_SIZE; ++i)
			{
				const float m = 1.0f + float(i) / float(TABLE_SIZE); // m in [1,2]
				g_lut_edge[i] = basisu::det_narrow_f32(std::log(static_cast<double>(m)) * inv_ln2); // log2(m)
			}

			g_initialized = true;
		}

		inline void unpack(float p, int& e_unbiased, uint32_t& mant)
		{
			// kill any denorms
			if (p < FLT_MIN)
				p = 0;

			union { float f; uint32_t u; } x;
			x.f = p;
			e_unbiased = int((x.u >> 23) & 0xFF) - 127;
			mant = (x.u & 0x7FFFFFu); // 23-bit mantissa
		}

		// Returns estimated bits given probability p, approximates -log2f(p).
		inline float bits_from_prob_linear(float p)
		{
			BASIST_ASSERT((p > 0.0f) && (p <= 1.0f));
			if (!g_initialized)
				init();

			int e; uint32_t mant;
			unpack(p, e, mant);

			uint32_t idx = mant >> FRAC_BITS;            // 0..TABLE_SIZE-1
			uint32_t frac = mant & FRAC_MASK;             // low FRAC_BITS
			const float inv_scale = 1.0f / float(1u << FRAC_BITS);
			float t = float(frac) * inv_scale;                 // [0,1)

			float y0 = g_lut_edge[idx];
			float y1 = g_lut_edge[idx + 1];
			float log2m = y0 + t * (y1 - y0);

			return -(float(e) + log2m);
		}

	} // namespace arith_fastbits_f32

	// Inlining control for the arithmetic decoder hot path (decode_sym() etc.): forcing it inline into the XUASTC LDR decoder lets the compiler keep the
	// decoder state (value/length/buffer pointer) in registers/WASM locals instead of reloading and storing it through memory on every symbol.
#if defined(_MSC_VER)
	#define BASISD_ARITH_FORCE_INLINE __forceinline
	#define BASISD_ARITH_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
	#define BASISD_ARITH_FORCE_INLINE inline __attribute__((always_inline))
	#define BASISD_ARITH_NOINLINE __attribute__((noinline))
#else
	#define BASISD_ARITH_FORCE_INLINE inline
	#define BASISD_ARITH_NOINLINE
#endif

	namespace arith
	{
		// A simple range coder
		const uint32_t ArithMaxSyms = 2048;
		const uint32_t DMLenShift = 15u;
		const uint32_t DMMaxCount = 1u << DMLenShift;
		const uint32_t BMLenShift = 13u;
		const uint32_t BMMaxCount = 1u << BMLenShift;
		const uint32_t ArithMinLen = 1u << 24u;
		const uint32_t ArithMaxLen = UINT32_MAX;
		const uint32_t ArithMinExpectedDataBufSize = 5;

		// Decoder lookup tables (derived from FastAC's decoder tables): data models with more than ArithDecTableMinSyms symbols keep a table mapping the
		// top bits of the scaled decode value to a narrow range of candidate symbols, so decode_sym() doesn't need a full binary search.
		// false = always use the original binary search (A/B testing). Either way the decoded output is identical.
		// TODO: Profile switch
		const bool ArithUseDecTables = true;
		const uint32_t ArithDecTableMinSyms = 16;
		const uint32_t ArithDecTableStale = 0x80000000u; // set in a model's decoder table shift entry when the table must be rebuilt before use
		const uint32_t ArithDecTableMinBlocks = 128; // the XUASTC decoder doesn't use the decoder tables on images with fewer blocks (small mips: building the tables doesn't pay off)

		// One FNV-1a 64 step per byte of v (little endian, so the hash is the same on every platform). Used by the model priming self-check.
		inline uint64_t fnv1a_u32(uint64_t h, uint32_t v)
		{
			for (uint32_t i = 0; i < 4; i++)
			{
				h ^= (v >> (i * 8)) & 0xFF;
				h *= 1099511628211ull;
			}
			return h;
		}

		class arith_bit_model
		{
		public:
			arith_bit_model()
			{
				reset();
			}

			void init()
			{
				reset();
			}

			void reset()
			{
				m_bit0_count = 1;
				m_bit_count = 2;
				m_bit0_prob = 1U << (BMLenShift - 1);
				m_update_interval = 4;
				m_bits_until_update = 4;
			}

			// Model priming (see xuastc_ldr_prime_models()): starts from c0 zeros and c1 ones (each >= 1, c0 + c1 < BMMaxCount) instead of 1:1.
			// The first update still comes after 4 bits, like reset()'s.
			void prime(uint32_t c0, uint32_t c1)
			{
				BASIST_ASSERT((c0 >= 1) && (c1 >= 1) && ((c0 + c1) < BMMaxCount));

				reset();

				m_bit0_count = c0;
				m_bit_count = c0 + c1;

				const uint32_t scale = 0x80000000U / m_bit_count;
				m_bit0_prob = (m_bit0_count * scale) >> (31 - BMLenShift);
			}

			// FNV-1a 64 of the model's complete state (the model priming self-check).
			uint64_t hash_state(uint64_t h) const
			{
				h = fnv1a_u32(h, m_bit0_prob);
				h = fnv1a_u32(h, m_bit0_count);
				h = fnv1a_u32(h, m_bit_count);
				h = fnv1a_u32(h, (uint32_t)m_bits_until_update);
				return fnv1a_u32(h, m_update_interval);
			}

			float get_price(bool bit) const
			{
				const float prob_0 = (float)m_bit0_prob / (float)BMMaxCount;
				const float prob = bit ? (1.0f - prob_0) : prob_0;
				const float bits = arith_fastbits_f32::bits_from_prob_linear(prob);
#if BASISU_DEBUG_CHECKS
				BASIST_ASSERT(fabsf(bits - (-basisu::det_log2f(prob))) < .00125f); // basic sanity check
#endif
				return bits;
			}

			void update()
			{
				BASIST_ASSERT(m_bit_count >= 2);
				BASIST_ASSERT(m_bit0_count < m_bit_count);

				if (m_bit_count >= BMMaxCount)
				{
					BASIST_ASSERT(m_bit_count && m_bit0_count);

					m_bit_count = (m_bit_count + 1) >> 1;
					m_bit0_count = (m_bit0_count + 1) >> 1;

					if (m_bit0_count == m_bit_count)
						++m_bit_count;

					BASIST_ASSERT(m_bit0_count < m_bit_count);
				}

				const uint32_t scale = 0x80000000U / m_bit_count;
				m_bit0_prob = (m_bit0_count * scale) >> (31 - BMLenShift);

				m_update_interval = basisu::clamp<uint32_t>((5 * m_update_interval) >> 2, 4u, 128);

				m_bits_until_update = m_update_interval;
			}

			void print_prices(const char* pDesc)
			{
				if (pDesc)
					printf("arith_data_model bit prices for model %s:\n", pDesc);
				for (uint32_t i = 0; i < 2; i++)
					printf("%u: %3.3f bits\n", i, get_price(i));
				printf("\n");
			}

		private:
			friend class arith_enc;
			friend class arith_dec;

			uint32_t m_bit0_prob;	// snapshot made at last update

			uint32_t m_bit0_count;	// live
			uint32_t m_bit_count;	// live

			int m_bits_until_update;
			uint32_t m_update_interval;
		};

		enum { cARITH_GAMMA_MAX_TAIL_CTX = 4, cARITH_GAMMA_MAX_PREFIX_CTX = 3 };
		struct arith_gamma_contexts
		{
			arith_bit_model m_ctx_prefix[cARITH_GAMMA_MAX_PREFIX_CTX]; // for unary continue prefix
			arith_bit_model m_ctx_tail[cARITH_GAMMA_MAX_TAIL_CTX];     // for binary suffix bits
		};

		class arith_data_model
		{
		public:
			arith_data_model() :
				m_num_data_syms(0),
				m_total_sym_freq(0),
				m_update_interval(0),
				m_num_syms_until_next_update(0)
			{
			}

			arith_data_model(uint32_t num_syms, bool faster_update = false) :
				m_num_data_syms(0),
				m_total_sym_freq(0),
				m_update_interval(0),
				m_num_syms_until_next_update(0)
			{
				init(num_syms, faster_update);
			}

			void clear()
			{
				m_cum_sym_freqs.clear();
				m_sym_freqs.clear();

				m_num_data_syms = 0;
				m_total_sym_freq = 0;
				m_update_interval = 0;
				m_num_syms_until_next_update = 0;
			}

			void init(uint32_t num_syms, bool faster_update = false)
			{
				BASIST_ASSERT((num_syms >= 2) && (num_syms <= ArithMaxSyms));

				m_num_data_syms = num_syms;

				m_sym_freqs.resize(num_syms);

				// Optional decoder table, after the num_syms + 1 cum freqs: [num_syms + 1] = shift, [num_syms + 2, num_syms + 2 + (1 << table_bits)] = table
				uint32_t table_bits = 0;
				if ((ArithUseDecTables) && (num_syms > ArithDecTableMinSyms))
				{
					table_bits = 3;
					while (num_syms > (1u << table_bits))
						table_bits++;
					BASIST_ASSERT(table_bits <= 11);
				}

				m_cum_sym_freqs.resize(table_bits ? (num_syms + 2 + (1u << table_bits) + 1) : (num_syms + 1));

				if (table_bits)
					m_cum_sym_freqs[num_syms + 1] = (DMLenShift - table_bits) | ArithDecTableStale;

				reset(faster_update);
			}

			void reset(bool faster_update = false)
			{
				if (!m_num_data_syms)
					return;

				m_sym_freqs.set_all(1);
				m_total_sym_freq = m_num_data_syms;

				m_update_interval = m_num_data_syms;
				m_num_syms_until_next_update = 0;

				update(false);

				if (faster_update)
				{
					m_update_interval = basisu::clamp<uint32_t>((m_num_data_syms + 7) / 8, 4u, (m_num_data_syms + 6) << 3);
					m_num_syms_until_next_update = m_update_interval;
				}
			}

			// Model priming (see xuastc_ldr_prime_models()), on an init()'ed model: replaces the flat initial counts by pCounts[] (get_num_data_syms() entries,
			// each in [1, DMMaxCount / 4]: the prior's weights already scaled to its strength, once per process at init). The update schedule stays init()'s
			// (the first update after 1.25 x the alphabet size, or faster_update's 1/8).
			void prime(const uint16_t* pCounts)
			{
				BASIST_ASSERT(m_num_data_syms);

				m_total_sym_freq = 0;
				for (uint32_t i = 0; i < m_num_data_syms; i++)
				{
					BASIST_ASSERT((pCounts[i] >= 1) && (pCounts[i] <= (DMMaxCount / 4)));
					m_sym_freqs[i] = pCounts[i];
					m_total_sym_freq += pCounts[i];
				}

				// update() rebuilds the cumulative frequencies from the primed counts, but also advances the update schedule: keep reset()'s.
				const uint32_t update_interval = m_update_interval;
				const int num_syms_until_next_update = m_num_syms_until_next_update;

				update(false);

				m_update_interval = update_interval;
				m_num_syms_until_next_update = num_syms_until_next_update;
			}

			void update(bool enc_flag)
			{
				BASIST_ASSERT(m_num_data_syms);
				BASISU_NOTE_UNUSED(enc_flag);

				if (!m_num_data_syms)
					return;

				while (m_total_sym_freq >= DMMaxCount)
				{
					m_total_sym_freq = 0;

					for (uint32_t n = 0; n < m_num_data_syms; n++)
					{
						m_sym_freqs[n] = (m_sym_freqs[n] + 1u) >> 1u;
						m_total_sym_freq += m_sym_freqs[n];
					}
				}

				const uint32_t scale = 0x80000000U / m_total_sym_freq;

				uint32_t sum = 0;
				for (uint32_t i = 0; i < m_num_data_syms; ++i)
				{
					BASIST_ASSERT(((uint64_t)scale * sum) <= UINT32_MAX);
					m_cum_sym_freqs[i] = (scale * sum) >> (31 - DMLenShift);
					sum += m_sym_freqs[i];
				}
				BASIST_ASSERT(sum == m_total_sym_freq);

				m_cum_sym_freqs[m_num_data_syms] = DMMaxCount;

				// The decoder table (if any) is rebuilt lazily, only when the decoder next uses this model: many models are never used, and the encoder never uses the table.
				if (m_cum_sym_freqs.size_u32() > (m_num_data_syms + 1))
					m_cum_sym_freqs[m_num_data_syms + 1] |= ArithDecTableStale;

				m_update_interval = basisu::clamp<uint32_t>((5 * m_update_interval) >> 2, 4u, (m_num_data_syms + 6) << 3);

				m_num_syms_until_next_update = m_update_interval;
			}

			float get_price(uint32_t sym_index) const
			{
				BASIST_ASSERT(sym_index < m_num_data_syms);

				if (sym_index >= m_num_data_syms)
					return 0.0f;

				const float prob = (float)(m_cum_sym_freqs[sym_index + 1] - m_cum_sym_freqs[sym_index]) / (float)DMMaxCount;

				const float bits = arith_fastbits_f32::bits_from_prob_linear(prob);
#if BASISU_DEBUG_CHECKS
				BASIST_ASSERT(fabsf(bits - (-basisu::det_log2f(prob))) < .00125f); // basic sanity check
#endif
				return bits;
			}

			void print_prices(const char* pDesc)
			{
				if (pDesc)
					printf("arith_data_model bit prices for model %s:\n", pDesc);
				for (uint32_t i = 0; i < m_num_data_syms; i++)
					printf("%u: %3.3f bits\n", i, get_price(i));
				printf("\n");
			}

			uint32_t get_num_data_syms() const { return m_num_data_syms; }

			// FNV-1a 64 of the model's complete coding state (the model priming self-check): counts, total, the n + 1 cumulative frequencies and the update
			// schedule. Not the decoder lookup table or its shift/stale entry: they're a decoding speed-up, not coding state.
			uint64_t hash_state(uint64_t h) const
			{
				h = fnv1a_u32(h, m_num_data_syms);
				for (uint32_t i = 0; i < m_num_data_syms; i++)
					h = fnv1a_u32(h, m_sym_freqs[i]);
				h = fnv1a_u32(h, m_total_sym_freq);
				const uint32_t num_cum = basisu::minimum<uint32_t>(m_cum_sym_freqs.size_u32(), m_num_data_syms + 1);
				for (uint32_t i = 0; i < num_cum; i++)
					h = fnv1a_u32(h, m_cum_sym_freqs[i]);
				h = fnv1a_u32(h, m_update_interval);
				return fnv1a_u32(h, (uint32_t)m_num_syms_until_next_update);
			}

		private:
			friend class arith_enc;
			friend class arith_dec;

			uint32_t m_num_data_syms;

			basisu::uint_vec m_sym_freqs;		// live histogram
			uint32_t m_total_sym_freq; // always live vs. m_sym_freqs

			basisu::uint_vec m_cum_sym_freqs; // has 1 extra entry, snapshot from last update (followed by the optional decoder table, see init())

			uint32_t m_update_interval;
			int m_num_syms_until_next_update;

			uint32_t get_last_sym_index() const { return m_num_data_syms - 1; }

			// table[w] = largest i < num_syms with cum[i] <= (w << shift); the last entry is num_syms - 1
			BASISD_ARITH_NOINLINE void update_dec_table()
			{
				const uint32_t shift = m_cum_sym_freqs[m_num_data_syms + 1] & ~ArithDecTableStale;
				const uint32_t table_size = m_cum_sym_freqs.size_u32() - (m_num_data_syms + 3);
				BASIST_ASSERT((shift < DMLenShift) && (table_size == (1u << (DMLenShift - shift))));

				uint32_t* pTable = &m_cum_sym_freqs[m_num_data_syms + 2];

				uint32_t s = 0;
				for (uint32_t w = 0; w < table_size; w++)
				{
					const uint32_t thresh = w << shift;
					while (((s + 1) < m_num_data_syms) && (m_cum_sym_freqs[s + 1] <= thresh))
						s++;
					pTable[w] = s;
				}

				pTable[table_size] = m_num_data_syms - 1;

				m_cum_sym_freqs[m_num_data_syms + 1] = shift; // no longer stale
			}
		};

		class arith_enc
		{
		public:
			arith_enc()
			{
				clear();
			}

			void clear()
			{
				m_data_buf.clear();

				m_base = 0;
				m_length = ArithMaxLen;
			}

			void init(size_t reserve_size)
			{
				m_data_buf.reserve(reserve_size);
				m_data_buf.resize(0);

				m_base = 0;
				m_length = ArithMaxLen;

				// Place 8-bit marker at beginning. 
				// This virtually always guarantees no backwards carries can be lost at the very beginning of the stream. (Should be impossible with this design.)
				// It always pushes out 1 0 byte at the very beginning to absorb future carries.
				// Caller does this now, we send a tiny header anyway
				//put_bits(0x1, 8);
				//BASIST_ASSERT(m_data_buf[0] != 0xFF);
			}

			void put_bit(uint32_t bit)
			{
				m_length >>= 1;

				if (bit)
				{
					const uint32_t orig_base = m_base;

					m_base += m_length;

					if (orig_base > m_base)
						prop_carry();
				}

				if (m_length < ArithMinLen)
					renorm();
			}

			enum { cMaxPutBitsLen = 20 };
			void put_bits(uint32_t val, uint32_t num_bits)
			{
				BASIST_ASSERT(num_bits && (num_bits <= cMaxPutBitsLen));
				BASIST_ASSERT(val < (1u << num_bits));

				m_length >>= num_bits;

				const uint32_t orig_base = m_base;

				m_base += val * m_length;

				if (orig_base > m_base)
					prop_carry();

				if (m_length < ArithMinLen)
					renorm();
			}

			// returns # of bits actually written
			inline uint32_t put_truncated_binary(uint32_t v, uint32_t n)
			{
				BASIST_ASSERT((n >= 2) && (v < n));

				uint32_t k = basisu::floor_log2i(n);
				uint32_t u = (1 << (k + 1)) - n;

				if (v < u)
				{
					put_bits(v, k);
					return k;
				}

				uint32_t x = v + u;
				BASIST_ASSERT((x >> 1) >= u);

				put_bits(x >> 1, k);
				put_bits(x & 1, 1);
				return k + 1;
			}

			static inline uint32_t get_truncated_binary_bits(uint32_t v, uint32_t n)
			{
				BASIST_ASSERT((n >= 2) && (v < n));

				uint32_t k = basisu::floor_log2i(n);
				uint32_t u = (1 << (k + 1)) - n;

				if (v < u)
					return k;

#if BASISU_DEBUG_CHECKS
				uint32_t x = v + u;
				BASIST_ASSERT((x >> 1) >= u);
#endif

				return k + 1;
			}

			inline uint32_t put_rice(uint32_t v, uint32_t m)
			{
				BASIST_ASSERT(m);

				uint32_t q = v >> m, r = v & ((1 << m) - 1);

				// rice coding sanity check
				BASIST_ASSERT(q <= 64);

				uint32_t total_bits = q;

				// TODO: put_bits the pattern inverted in bit order
				while (q)
				{
					put_bit(1);
					q--;
				}

				put_bit(0);

				put_bits(r, m);

				total_bits += (m + 1);

				return total_bits;
			}

			static inline uint32_t get_rice_price(uint32_t v, uint32_t m)
			{
				BASIST_ASSERT(m);

				uint32_t q = v >> m;

				// rice coding sanity check
				BASIST_ASSERT(q <= 64);

				uint32_t total_bits = q + 1 + m;

				return total_bits;
			}

			inline void put_gamma(uint32_t n, arith_gamma_contexts& ctxs)
			{
				BASIST_ASSERT(n);
				if (!n)
					return;

				const int k = basisu::floor_log2i(n);
				if (k > 16)
				{
					BASIST_ASSERT(0);
					return;
				}

				// prefix: k times '1' then a '0'
				for (int i = 0; i < k; ++i)
					encode(1, ctxs.m_ctx_prefix[basisu::minimum<int>(i, cARITH_GAMMA_MAX_PREFIX_CTX - 1)]);

				encode(0, ctxs.m_ctx_prefix[basisu::minimum(k, cARITH_GAMMA_MAX_PREFIX_CTX - 1)]);

				// suffix: the k low bits of n
				for (int i = k - 1; i >= 0; --i)
				{
					uint32_t bit = (n >> i) & 1u;
					encode(bit, ctxs.m_ctx_tail[basisu::minimum<int>(i, cARITH_GAMMA_MAX_TAIL_CTX - 1)]);
				}
			}

			inline float put_gamma_and_return_price(uint32_t n, arith_gamma_contexts& ctxs)
			{
				BASIST_ASSERT(n);
				if (!n)
					return 0.0f;

				const int k = basisu::floor_log2i(n);
				if (k > 16)
				{
					BASIST_ASSERT(0);
					return 0.0f;
				}

				float total_price = 0.0f;

				// prefix: k times '1' then a '0'
				for (int i = 0; i < k; ++i)
				{
					total_price += ctxs.m_ctx_prefix[basisu::minimum<int>(i, cARITH_GAMMA_MAX_PREFIX_CTX - 1)].get_price(1);
					encode(1, ctxs.m_ctx_prefix[basisu::minimum<int>(i, cARITH_GAMMA_MAX_PREFIX_CTX - 1)]);
				}

				total_price += ctxs.m_ctx_prefix[basisu::minimum(k, cARITH_GAMMA_MAX_PREFIX_CTX - 1)].get_price(0);
				encode(0, ctxs.m_ctx_prefix[basisu::minimum(k, cARITH_GAMMA_MAX_PREFIX_CTX - 1)]);

				// suffix: the k low bits of n
				for (int i = k - 1; i >= 0; --i)
				{
					uint32_t bit = (n >> i) & 1u;
					total_price += ctxs.m_ctx_tail[basisu::minimum<int>(i, cARITH_GAMMA_MAX_TAIL_CTX - 1)].get_price(bit);
					encode(bit, ctxs.m_ctx_tail[basisu::minimum<int>(i, cARITH_GAMMA_MAX_TAIL_CTX - 1)]);
				}

				return total_price;
			}

			// prediced price, won't be accurate if a binary arith model decides to update in between
			inline float get_gamma_price(uint32_t n, const arith_gamma_contexts& ctxs)
			{
				BASIST_ASSERT(n);
				if (!n)
					return 0.0f;

				const int k = basisu::floor_log2i(n);
				if (k > 16)
				{
					BASIST_ASSERT(0);
					return 0.0f;
				}

				float total_price = 0.0f;

				// prefix: k times '1' then a '0'
				for (int i = 0; i < k; ++i)
					total_price += ctxs.m_ctx_prefix[basisu::minimum<int>(i, cARITH_GAMMA_MAX_PREFIX_CTX - 1)].get_price(1);

				total_price += ctxs.m_ctx_prefix[basisu::minimum(k, cARITH_GAMMA_MAX_PREFIX_CTX - 1)].get_price(0);

				// suffix: the k low bits of n
				for (int i = k - 1; i >= 0; --i)
				{
					uint32_t bit = (n >> i) & 1u;
					total_price += ctxs.m_ctx_tail[basisu::minimum<int>(i, cARITH_GAMMA_MAX_TAIL_CTX - 1)].get_price(bit);
				}

				return total_price;
			}

			void encode(uint32_t bit, arith_bit_model& dm)
			{
				uint32_t x = dm.m_bit0_prob * (m_length >> BMLenShift);

				if (!bit)
				{
					m_length = x;
					++dm.m_bit0_count;
				}
				else
				{
					const uint32_t orig_base = m_base;
					m_base += x;
					m_length -= x;

					if (orig_base > m_base)
						prop_carry();
				}
				++dm.m_bit_count;

				if (m_length < ArithMinLen)
					renorm();

				if (--dm.m_bits_until_update <= 0)
					dm.update();
			}

			float encode_and_return_price(uint32_t bit, arith_bit_model& dm)
			{
				const float price = dm.get_price(bit);
				encode(bit, dm);
				return price;
			}

			void encode(uint32_t sym, arith_data_model& dm)
			{
				BASIST_ASSERT(sym < dm.m_num_data_syms);

				const uint32_t orig_base = m_base;

				if (sym == dm.get_last_sym_index())
				{
					uint32_t x = dm.m_cum_sym_freqs[sym] * (m_length >> DMLenShift);
					m_base += x;
					m_length -= x;
				}
				else
				{
					m_length >>= DMLenShift;
					uint32_t x = dm.m_cum_sym_freqs[sym] * m_length;
					m_base += x;
					m_length = dm.m_cum_sym_freqs[sym + 1] * m_length - x;
				}

				if (orig_base > m_base)
					prop_carry();

				if (m_length < ArithMinLen)
					renorm();

				++dm.m_sym_freqs[sym];
				++dm.m_total_sym_freq;

				if (--dm.m_num_syms_until_next_update <= 0)
					dm.update(true);
			}

			float encode_and_return_price(uint32_t sym, arith_data_model& dm)
			{
				const float price = dm.get_price(sym);
				encode(sym, dm);
				return price;
			}

			void flush()
			{
				const uint32_t orig_base = m_base;

				if (m_length <= (2 * ArithMinLen))
				{
					m_base += ArithMinLen >> 1;
					m_length = ArithMinLen >> 9;
				}
				else
				{
					m_base += ArithMinLen;
					m_length = ArithMinLen >> 1;
				}

				if (orig_base > m_base)
					prop_carry();

				renorm();

				// Pad output to min 5 bytes - quite conservative; we're typically compressing large streams so the overhead shouldn't matter.
				if (m_data_buf.size() < ArithMinExpectedDataBufSize)
					m_data_buf.resize(ArithMinExpectedDataBufSize);
			}

			basisu::uint8_vec& get_data_buf() { return m_data_buf; }
			const basisu::uint8_vec& get_data_buf() const { return m_data_buf; }

		private:
			basisu::uint8_vec m_data_buf;
			uint32_t m_base, m_length;

			inline void prop_carry()
			{
				int64_t ofs = m_data_buf.size() - 1;

				for (; (ofs >= 0) && (m_data_buf[(size_t)ofs] == 0xFF); --ofs)
					m_data_buf[(size_t)ofs] = 0;

				if (ofs >= 0)
					++m_data_buf[(size_t)ofs];
			}

			inline void renorm()
			{
				BASIST_ASSERT(m_length < ArithMinLen);
				do
				{
					m_data_buf.push_back((uint8_t)(m_base >> 24u));
					m_base <<= 8u;
					m_length <<= 8u;
				} while (m_length < ArithMinLen);
			}
		};

		class arith_dec
		{
		public:
			arith_dec()
			{
				clear();
			}

			void clear()
			{
				m_pData_buf = nullptr;
				m_pData_buf_last_byte = nullptr;
				m_pData_buf_cur = nullptr;
				m_data_buf_size = 0;

				m_value = 0;
				m_length = 0;
				m_corrupt = false;
				m_zero_byte = 0;

				set_use_dec_tables(ArithUseDecTables);
			}

			// false = decode_sym() always uses the binary search, so no model's decoder table gets built (they're built lazily on first use)
			void set_use_dec_tables(bool flag) { m_dec_table_min_extra = flag ? 1u : UINT32_MAX; }

			// true if decode_rice() found an invalid code: the input is corrupt.
			// NOTE: currently nothing checks this, and decode_rice() isn't reached when transcoding. If a path that calls decode_rice()
			// on corrupt input is ever enabled, it must check corrupt() and fail.
			bool corrupt() const { return m_corrupt; }

			bool init(const uint8_t* pBuf, size_t buf_size)
			{
				if (buf_size < ArithMinExpectedDataBufSize)
				{
					BASISU_DEVEL_ERROR("arith_dec::init: buffer too small\n");
					return false;
				}

				m_pData_buf = pBuf;
				m_pData_buf_last_byte = pBuf + buf_size - 1;
				m_pData_buf_cur = m_pData_buf + 4;
				m_data_buf_size = buf_size;

				m_value = ((uint32_t)(pBuf[0]) << 24u) | ((uint32_t)(pBuf[1]) << 16u) | ((uint32_t)(pBuf[2]) << 8u) | (uint32_t)(pBuf[3]);
				m_length = ArithMaxLen;
				m_corrupt = false;

				// Check for the 8-bit marker we always place at the beginning of the stream.
				//uint32_t marker = get_bits(8);
				//if (marker != 0x1)
				//	return false;

				return true;
			}

			BASISD_ARITH_FORCE_INLINE uint32_t get_bit()
			{
				BASIST_ASSERT(m_data_buf_size);

				m_length >>= 1;

				uint32_t bit = (m_value >= m_length);

				if (bit)
					m_value -= m_length;

				renorm_01();

				return bit;
			}

			enum { cMaxGetBitsLen = 20 };

			BASISD_ARITH_FORCE_INLINE uint32_t get_bits(uint32_t num_bits)
			{
				BASIST_ASSERT(m_data_buf_size);

				if ((num_bits < 1) || (num_bits > cMaxGetBitsLen))
				{
					BASIST_ASSERT(0);
					return 0;
				}

				m_length >>= num_bits;
				BASIST_ASSERT(m_length);

				const uint32_t v = m_value / m_length;

				m_value -= m_length * v;

				if (m_length < ArithMinLen)
					renorm();

				return v;
			}

			BASISD_ARITH_FORCE_INLINE uint32_t decode_truncated_binary(uint32_t n)
			{
				BASIST_ASSERT(n >= 2);

				const uint32_t k = basisu::floor_log2i(n);
				const uint32_t u = (1 << (k + 1)) - n;

				uint32_t result = get_bits(k);

				if (result >= u)
					result = ((result << 1) | get_bits(1)) - u;

				return result;
			}

			// Not used by the transcoder at the moment (see corrupt()).
			uint32_t decode_rice(uint32_t m)
			{
				BASIST_ASSERT(m);

				uint32_t q = 0;
				for (;;)
				{
					uint32_t k = get_bit();
					if (!k)
						break;

					q++;
					if (q > 64)
					{
						// corrupt input: returns 0 and sets m_corrupt
						m_corrupt = true;
						return 0;
					}
				}

				return (q << m) + get_bits(m);
			}

			BASISD_ARITH_FORCE_INLINE uint32_t decode_bit(arith_bit_model& dm)
			{
				BASIST_ASSERT(m_data_buf_size);

				uint32_t x = dm.m_bit0_prob * (m_length >> BMLenShift);
				uint32_t bit = (m_value >= x);

				if (bit == 0)
				{
					m_length = x;
					++dm.m_bit0_count;
				}
				else
				{
					m_value -= x;
					m_length -= x;
				}
				++dm.m_bit_count;

				renorm_01();

				if (--dm.m_bits_until_update <= 0)
					dm.update();

				return bit;
			}

			BASISD_ARITH_FORCE_INLINE uint32_t decode_gamma(arith_gamma_contexts& ctxs)
			{
				int k = 0;
				while (decode_bit(ctxs.m_ctx_prefix[basisu::minimum<int>(k, cARITH_GAMMA_MAX_PREFIX_CTX - 1)]))
				{
					++k;

					if (k > 16)
					{
						// corrupt input: the caller treats a 0 result as invalid
						return 0;
					}
				}

				int n = 1 << k;
				for (int i = k - 1; i >= 0; --i)
				{
					uint32_t bit = decode_bit(ctxs.m_ctx_tail[basisu::minimum<int>(i, cARITH_GAMMA_MAX_TAIL_CTX - 1)]);
					n |= (bit << i);
				}

				return n;
			}

			BASISD_ARITH_FORCE_INLINE uint32_t decode_sym(arith_data_model& dm)
			{
				BASIST_ASSERT(m_data_buf_size);
				BASIST_ASSERT(dm.m_num_data_syms);

				// One compare: the cum freqs vector is num_syms + 1 long without a decoder table (difference 1), and at least num_syms + 35 long with one
				// (see arith_data_model::init()), so "> 1" means the model has a table, and m_dec_table_min_extra == UINT32_MAX never uses it.
				BASIST_ASSERT(dm.m_cum_sym_freqs.size_u32() >= (dm.m_num_data_syms + 1));
				BASIST_ASSERT((m_dec_table_min_extra == 1u) || (m_dec_table_min_extra == UINT32_MAX));
				BASIST_ASSERT(((dm.m_cum_sym_freqs.size_u32() - dm.m_num_data_syms) > m_dec_table_min_extra) ==
					((m_dec_table_min_extra == 1u) && (dm.m_cum_sym_freqs.size_u32() > (dm.m_num_data_syms + 1))));

				if ((dm.m_cum_sym_freqs.size_u32() - dm.m_num_data_syms) > m_dec_table_min_extra)
					return decode_sym_table(dm);

				uint32_t x = 0, y = m_length;
				uint32_t low_idx = 0;

				const uint32_t num_syms = dm.m_num_data_syms;
				if (num_syms <= 8)
				{
					// Small alphabet: count the boundaries l * cum[i] <= value (branch-free; the loop count is fixed per model, so per call site).
					// Same symbol as the binary search: cum[] is strictly increasing, so the count is the largest i with l * cum[i] <= value.
					const uint32_t* pCum = dm.m_cum_sym_freqs.get_ptr();
					const uint32_t l = m_length >> DMLenShift;
					const uint32_t v = m_value;

					uint32_t s = 0;
					for (uint32_t i = 1; i < num_syms; i++)
						s += (l * pCum[i] <= v) ? 1u : 0u;

					low_idx = s;
					x = l * pCum[s];
					// The last symbol's range ends at m_length, not at l * cum[num_syms] == l << DMLenShift: add the remainder by mask, not by a branch
					// (the last symbol is common, e.g. the -1 DPCM residual, so a branch here mispredicts). cum[s + 1] is always a real entry (s + 1 <= num_syms).
					y = l * pCum[s + 1] + ((m_length & (DMMaxCount - 1)) & (0u - (uint32_t)((s + 1) == num_syms)));
				}
				else if (num_syms <= 16)
				{
					// 9..16 symbols (e.g. the 10/12/16-level raw weight and endpoint DPCM models): one binary search step (probe num_syms - 8, in [1, 8])
					// leaves 8 candidates s..s + 7 (all < num_syms), then count their boundaries like the small alphabet path. No data dependent branch: the
					// search's compare outcomes are the coded data, so a branchy search mispredicts about every other step (and whether a compiler emits
					// cmov for it varies from build to build). Same symbol as the general binary search below (the largest i with l * cum[i] <= value).
					const uint32_t* pCum = dm.m_cum_sym_freqs.get_ptr();
					const uint32_t l = m_length >> DMLenShift;
					const uint32_t v = m_value;

					uint32_t s = (num_syms - 8) & (0u - (uint32_t)(l * pCum[num_syms - 8] <= v));
					const uint32_t* pC = pCum + s;
					uint32_t c = 0;
					for (uint32_t i = 1; i < 8; i++)
						c += (l * pC[i] <= v) ? 1u : 0u;
					s += c;

					low_idx = s;
					x = l * pCum[s];
					y = l * pCum[s + 1] + ((m_length & (DMMaxCount - 1)) & (0u - (uint32_t)((s + 1) == num_syms))); // as above
				}
				else
				{
					// > 16 symbols without a decoder table (decoder tables disabled: small images, or set_use_dec_tables(false))
					m_length >>= DMLenShift;

					uint32_t hi_idx = num_syms;
					uint32_t mid_idx = hi_idx >> 1;

					do
					{
						uint32_t z = m_length * dm.m_cum_sym_freqs[mid_idx];

						if (z > m_value)
						{
							hi_idx = mid_idx;
							y = z;
						}
						else
						{
							low_idx = mid_idx;
							x = z;
						}
						mid_idx = (low_idx + hi_idx) >> 1;

					} while (mid_idx != low_idx);
				}

				m_value -= x;
				m_length = y - x;

				renorm_01();

				++dm.m_sym_freqs[low_idx];
				++dm.m_total_sym_freq;

				if (--dm.m_num_syms_until_next_update <= 0)
					dm.update(false);

				return low_idx;
			}

		private:
			// decode_sym() using the model's decoder table, decodes exactly the same symbols as the binary search.
			BASISD_ARITH_FORCE_INLINE uint32_t decode_sym_table(arith_data_model& dm)
			{
				const uint32_t num_syms = dm.m_num_data_syms;
				const uint32_t* pCum = dm.m_cum_sym_freqs.get_ptr(); // num_syms + 1 entries, pCum[0] == 0, strictly increasing, pCum[num_syms] == DMMaxCount
				const uint32_t* pTable = pCum + num_syms + 2;

				uint32_t shift = pCum[num_syms + 1];
				BASIST_ASSERT(((shift & ~ArithDecTableStale) < DMLenShift) && (dm.m_cum_sym_freqs.size_u32() == (num_syms + 3 + (1u << (DMLenShift - (shift & ~ArithDecTableStale))))));
				if (shift & ArithDecTableStale)
				{
					// First use since init() or the last update(): rebuild the table (in place, pCum/pTable stay valid)
					dm.update_dec_table();
					shift = pCum[num_syms + 1];
					BASIST_ASSERT(!(shift & ArithDecTableStale));
				}

				const uint32_t full_length = m_length;
				const uint32_t l = m_length >> DMLenShift; // >= 512, because m_length >= ArithMinLen
				BASIST_ASSERT(l);

				// l * pCum[i] <= m_value  <=>  pCum[i] <= m_value / l
				// A corrupt stream can have m_value >= m_length, so clamp: pCum[i] <= DMMaxCount - 1 for all i < num_syms, so this doesn't change the result.
				const uint32_t dv = basisu::minimum<uint32_t>(m_value / l, DMMaxCount - 1);

				const uint32_t w = dv >> shift; // < table size
				BASIST_ASSERT((num_syms + 2 + w + 1) < dm.m_cum_sym_freqs.size_u32());

				// sym = largest i in [lo, hi - 1] with pCum[i] <= dv
				uint32_t lo = pTable[w], hi = pTable[w + 1] + 1;
				BASIST_ASSERT((lo < hi) && (hi <= num_syms));

				uint32_t sym, x, y;

				if ((hi - lo) <= 2)
				{
					// 92-95% of lookups: 1 or 2 candidates, resolved without a (poorly predicted) branch. pCum[lo + 1] is always a real entry (lo + 1 <= num_syms),
					// and pCum[lo + 1] > dv whenever hi == lo + 1 (pCum[hi] > dv by the table's construction, pCum[num_syms] == DMMaxCount > dv), so c1 needs no mask.
					// pCum[lo + 2] is in bounds (the table follows the cum freqs) and is only selected when c1 == 1, i.e. lo + 2 <= num_syms.
					const uint32_t cu0 = pCum[lo], cu1 = pCum[lo + 1], cu2 = pCum[lo + 2];
					const uint32_t c1 = (cu1 <= dv) ? 1u : 0u;

					sym = lo + c1;

					const uint32_t p0 = l * cu0, p1 = l * cu1, p2 = l * cu2;
					const uint32_t q1 = ((lo + 1) == num_syms) ? full_length : p1;
					const uint32_t q2 = ((lo + 2) == num_syms) ? full_length : p2;

					x = p0 + ((p1 - p0) & (0u - c1));
					y = q1 + ((q2 - q1) & (0u - c1));
				}
				else
				{
					while ((hi - lo) > 1)
					{
						const uint32_t mid = (lo + hi) >> 1;
						if (pCum[mid] > dv)
							hi = mid;
						else
							lo = mid;
					}

					sym = lo;

					x = l * pCum[sym];
					y = ((sym + 1) < num_syms) ? (l * pCum[sym + 1]) : full_length;
				}
				BASIST_ASSERT((pCum[sym] <= dv) && (((sym + 1) == num_syms) || (pCum[sym + 1] > dv)));

				m_value -= x;
				m_length = y - x;

				renorm_01();

				++dm.m_sym_freqs[sym];
				++dm.m_total_sym_freq;

				if (--dm.m_num_syms_until_next_update <= 0)
					dm.update(false);

				return sym;
			}

			const uint8_t* m_pData_buf;
			const uint8_t* m_pData_buf_last_byte;
			const uint8_t* m_pData_buf_cur;
			size_t m_data_buf_size;

			uint32_t m_value, m_length;

			uint32_t m_dec_table_min_extra; // 1 = use the models' decoder tables, UINT32_MAX = don't (set_use_dec_tables())

			bool m_corrupt; // see corrupt()

			uint8_t m_zero_byte; // always 0: what renorm reads past the end of the buffer (see renorm_01())

			// Renormalization after decode_sym()/decode_bit()/get_bit(): the range needs 0 or 1 new bytes in > 99.5% of calls (2 bytes only after a symbol
			// with p < 2^-8, and only get_bits() can need 3), and the byte to shift in doesn't depend on the symbol just decoded. So this reads that byte
			// unconditionally and shifts by 0 or 8 bits without a branch: no branch mispredicts (~30% of symbols renormalize, unpredictably). The rare
			// 2+ byte case finishes in the byte loop. Exactly equivalent to "if (m_length < ArithMinLen) renorm();".
			BASISD_ARITH_FORCE_INLINE void renorm_01()
			{
				const uint32_t r = (m_length < ArithMinLen) ? 1u : 0u;
				const uint32_t in_buf = (m_pData_buf_cur <= m_pData_buf_last_byte) ? 1u : 0u;
				const uint8_t* pNext = in_buf ? m_pData_buf_cur : &m_zero_byte; // past the end: reads 0, like renorm()
				const uint32_t next_byte = *pNext;
				const uint32_t sh = r << 3;

				m_value = (m_value << sh) | (next_byte & (0u - r));
				m_length <<= sh;
				m_pData_buf_cur += (r & in_buf); // like renorm(), never advances past the end of the buffer

				if (m_length < ArithMinLen)
					renorm();
			}

			inline void renorm()
			{
				do
				{
					const uint32_t next_byte = (m_pData_buf_cur > m_pData_buf_last_byte) ? 0 : *m_pData_buf_cur++;

					m_value = (m_value << 8u) | next_byte;

				} while ((m_length <<= 8u) < ArithMinLen);
			}
		};

		// XUASTC LDR model priming (striped container flag astc_ldr_t::XUASTC_LDR_STRIPES_FLAG_PRIMED_MODELS): the encoder and the decoder both call
		// xuastc_ldr_prime_models() on every stripe's freshly init()'ed models, so they always start from the same state. It gives each model below a prior
		// (a code-generated global prior, "prior set 0": two-sided geometric shapes for the DPCM residuals, a power law for the DCT magnitudes, geometric
		// run lengths plus an EOB mass, a bell for the DCT mean, small weight tables for the rest), with a per family strength (the prior's total pseudo-count,
		// 16..1024). Only the initial counts change: the models keep their usual update schedule. Integer only: the models must be bit-identical on every
		// platform, compiler and FP mode. Models without a prior (the submode, partition hash, raw endpoint and run length gamma models) are left as they are.

		// See BASISU_XUASTC_LDR_PRIMING_SELF_CHECK (basisu_transcoder.h) for the priming self-check.

		// The models xuastc_ldr_prime_models() primes: each pointer is the model (or the first of the array of models) the coder uses. Data models with 0 symbols
		// (never init()'ed) are skipped: a hybrid stripe's decoder doesn't init() the weight-side models (raw weight DPCM, DCT mean), so they stay unprimed and
		// unused (hybrid codes weights in its side streams). Every other data model must have the alphabet size the primed counts were built for at init
		// (g_prior_hash_families), or priming fails. The array sizes are mirrored in g_prior_families and g_prior_hash_families (basisu_transcoder.cpp), which
		// static_assert against the same constants.
		struct xuastc_ldr_prior_models
		{
			arith_data_model* m_pMode;				// [1] block mode (xuastc_mode)
			arith_data_model* m_pSolid_dpcm;		// [4] solid color DPCM (R, G, B, A)
			arith_data_model* m_pEndpoint_dpcm;		// [astc_helpers::TOTAL_ENDPOINT_ISE_RANGES] endpoint DPCM residuals
			arith_data_model* m_pWeight_dpcm;		// [astc_helpers::TOTAL_WEIGHT_ISE_RANGES] weight DPCM residuals (the "raw weight" models)
			arith_data_model* m_pCEM;				// [8] base CEM index
			arith_data_model* m_pSubset;			// [astc_ldr_t::OTM_NUM_SUBSETS] subset count
			arith_data_model* m_pCCS;				// [astc_ldr_t::OTM_NUM_CCS] dual plane channel
			arith_data_model* m_pGrid_size;			// [astc_ldr_t::OTM_NUM_GRID_SIZES]
			arith_data_model* m_pGrid_aniso;		// [astc_ldr_t::OTM_NUM_GRID_ANISOS]
			arith_data_model* m_pDCT_run_len;		// [1] DCT run length (64 = EOB)
			arith_data_model* m_pDCT_coeff_mag;		// [1] DCT AC magnitude - 1
			arith_data_model* m_pDCT_mean;			// [2] DCT DC (DCT_MEAN_LEVELS0/1 levels)
			arith_data_model* m_pEndpoint_reuse_delta; // [1]
			arith_data_model* m_pConfig_reuse;		// [4]
			arith_bit_model* m_pIs_base_ofs;		// [1]
			arith_bit_model* m_pUse_dpcm_endpoints;	// [1]
			arith_bit_model* m_pUse_dct;			// [4]
			arith_bit_model* m_pEndpoints_use_bc;	// [4]
			arith_bit_model* m_pUse_part_hash;		// [4]
		};

		// INTEGER ONLY (the encoder and every decoder must prime bit-identically on every platform, compiler and FP mode). The primed counts are built once
		// per process by basisu_transcoder_init() (which basisu_encoder_init() also calls). Returns false (and primes nothing) if they weren't built yet (an
		// init-order bug: Debug builds also assert) or if the priming self-check failed (BASISU_XUASTC_LDR_PRIMING_SELF_CHECK). (It also returns false,
		// after priming some models, if a model's alphabet size doesn't match the table: an internal error.) On false, the models must not be used.
		bool xuastc_ldr_prime_models(const xuastc_ldr_prior_models& models);

		// Only defined if BASISU_XUASTC_LDR_PRIMING_SELF_CHECK (basisu_transcoder.h) is 1: primes a complete model set, hashes its coding state (FNV-1a 64) and
		// compares it to the golden hash, once per process (the result is cached in an atomic). Returns true if they match. On a mismatch it prints the
		// computed hash to stderr (and asserts in Debug builds). Before init (the primed counts aren't built yet) it returns false and caches nothing.
		bool xuastc_ldr_prime_models_self_check();

	} // namespace arith
#endif // BASISD_SUPPORT_XUASTC

#if BASISD_SUPPORT_XUASTC
	namespace bc7u
	{
		int determine_bc7_mode(const void* pBlock);
		int determine_bc7_mode_4_index_mode(const void* pBlock);
		int determine_bc7_mode_4_or_5_rotation(const void* pBlock);
		bool unpack_bc7_mode6(const void* pBlock_bits, color_rgba* pPixels);
		bool unpack_bc7(const void* pBlock, color_rgba* pPixels);

		extern uint8_t g_weight_quant[3][65]; // [2-4][0-64] - maps [0,64] normalized weight to nearest quantized value

		void init_weight_quant();

		// A logical BC7 block directly corresponds to the data packed into each physical block.
		// Unpacking from physical and then packing back to physical is always 100% lossless.
		struct log_bc7_block
		{
			int8_t m_mode; // 0-7, -1=invalid

			uint8_t m_num_partitions; // 1-3 subsets
			uint8_t m_pattern_bits; // 0, 4 or 6
			uint8_t m_pattern_index; // 0-15 (mode 0) or 0-63 (modes 1-3)

			uint8_t m_num_planes; // 1-2
			uint8_t m_dp_rotation_index; // 0-3 for mode 4/5, 0 for other modes

			// For dual plane (mode 4-5): normally weight plane 0 is for RGB (vector plane) and weight plane 1 is for A (scalar plane), but for mode 4 this can be inverted.
			// This is the vector plane's weight plane (BEFORE final component rotation/swapping).
			// Could also be called "m_dp_rgb_vector_weight_plane_index".
			uint8_t m_mode4_index_selector; // 0 or 1 for mode 4 (which weight plane's weights has RGB, the other plane has alpha), otherwise always 0

			uint8_t m_endpoint_bits[2]; // [rgb or a], 0 or [4,7] - note for mode 4/5 (dual plane) this is BEFORE the component rotation/swapping at the end of decoding
			uint8_t m_endpoints[3][2][4]; // [subset][l or h][component]

			// For mode 4: weight plane 0 is always 2-bits, plane 1 is 3-bits. For mode 5, both are always 2-bits. This allocation is per-mode and is not affected by the mode 4 index selector bit.
			// For mode 4: m_mode4_index_selector is the index of the vector plane. For mode 5, plane 0=vector, plane 1=scalar.
			uint8_t m_weight_bits[2]; // [plane], [2,4] - note for mode 4 this are always fixed to 2,3 (i.e. m_mode4_index_selector determines which plane contains the RGB weights)
			uint8_t m_weights[2][16]; // [plane][texel_index]

			uint8_t m_num_pbits; // 0-6, total p-bits for all subsets
			bool m_shared_pbits; // true: p-bits shared per endpoint pair, false: unique p-bit per endpoint
			uint8_t m_pbits[6];

			bool is_valid() const { return m_mode >= 0; }

			bool is_dual_plane() const { return m_num_planes == 2; }

			uint32_t get_num_weight_vals(uint32_t plane_index) const { BASIST_ASSERT(plane_index < 2); return 1u << m_weight_bits[plane_index]; }

			uint32_t get_num_endpoint_vals(uint32_t rgb_or_a_index) const { BASIST_ASSERT(rgb_or_a_index < 2); return 1u << m_endpoint_bits[rgb_or_a_index]; }

			uint32_t get_vector_weight_plane_index() const
			{
				return m_mode4_index_selector;
			}

			uint32_t get_scalar_weight_plane_index() const
			{
				return 1 - m_mode4_index_selector;
			}

			// returns the color channel separately interpolated on the scalar plane (not necessarily plane 1!)
			int get_color_component_selector() const
			{
				if (!is_dual_plane())
					return -1;
				else
					return (m_dp_rotation_index + 3) & 3;
			} 

			// For endpoint channel c (NOT decoded texel channel c): which weight plane will be used to interpolate it at the endpoint level
			uint32_t get_endpoint_channel_weight_plane(uint32_t c) const
			{
				BASIST_ASSERT(c <= 3);

				// always 0 in SP
				if (!is_dual_plane())
					return 0;

				// scalar plane index is always endpoint channel 3 (alpha): until the final mode 4/5 channel rotation/swap
				if (c == 3)
					return 1 - m_mode4_index_selector; 

				return m_mode4_index_selector; // vector plane index
			}
		
			// For each fully decoded pixel: Returns the weight plane index [0,1] that is used for decoded pixel channel c [0,3], taking into account mode 4/5 channel rotation and the mode 4 index selector bit
			uint32_t get_decoded_channel_weight_plane(uint32_t c) const
			{
				BASIST_ASSERT(c <= 3);

				// always 0 in SP
				if (!is_dual_plane())
					return 0; 

				// determine which channel uses the other scalar plane
				const uint32_t ccs_index = (m_dp_rotation_index + 3) & 3;

				if (c != ccs_index)
					return m_mode4_index_selector; // vector plane index

				return 1 - m_mode4_index_selector; // scalar plane index
			}
			
			bool has_alpha() const { return m_endpoint_bits[1] != 0; }

			// this is the # of endpoint comps
			uint32_t get_num_comps() const { return m_endpoint_bits[1] ? 4 : 3; }

			uint32_t get_num_pbits_per_subset() const { return m_num_pbits ? (m_shared_pbits ? 1 : 2) : 0; }

			void clear()
			{
				memset(this, 0, sizeof(*this));
			}
		};

		struct phys_bc7_block
		{
			uint8_t m_bytes[16];
		};

		bool unpack_bc7(const void* pPhys_block, log_bc7_block& log_blk);

		void unpack_endpoints(const log_bc7_block& log_blk, color_rgba pEndpoints[2], uint32_t subset); // returns raw endpoints (note for dual plane 1 component may be swapped with a, which is handled during decoding)

		struct endpoint_format
		{
			uint8_t m_num_rgb_bits;
			uint8_t m_num_a_bits;
			uint8_t m_num_pbits; // p-bits per-subset: 0, 1 (shared) or 2 (unique)
		};

		extern const endpoint_format g_endpoint_formats[8];

		// dequantizes a BC7 weight to a normalized [0,64] value; w should be in the range [0, 2^num_weight_bits - 1]
		int dequant_weight(uint32_t w, uint32_t num_weight_bits);
				
		// quantizes a normalized [0,64] weight to nearest quantized BC7 weight value
		// val should range from [0,64] (it's silently clamped)
		// num_weight_bits should be [2,4]
		inline uint8_t quant_weight(int val, uint32_t num_weight_bits)
		{
			BASIST_ASSERT((num_weight_bits >= 2) && (num_weight_bits <= 4));
			BASIST_ASSERT(g_weight_quant[2][64]);
			
			val = basisu::clamp<int>(val, 0, 64);

			return g_weight_quant[num_weight_bits - 2][val];
		}

		void init_log_blk(log_bc7_block& log_blk, uint32_t mode);

		void create_solid_blk(log_bc7_block& log_blk, const color_rgba& c);

		bool is_solid_blk(const log_bc7_block& log_blk);

		bool validate_log_blk(const log_bc7_block& log_blk);

		void pack_endpoints(
			uint32_t mode_index,
			const color_rgba pSrc_endpoints[2], // always 8-bits (unpacked)
			color_rgba pDst_endpoints[2], uint8_t pDst_pbits[2]); // BC7 packed with optional shared or unique p-bits, not this does not take into account any mode 4/5 channel swapping with A

		void endpoint_dpcm(
			bool decode_flag,
			const log_bc7_block& predictor_log_blk, uint32_t predictor_subset_index, // the logical block we are predicting from
			log_bc7_block& log_blk, uint32_t subset_index, // the logical block which has the endpoint we want to code/decode
			uint8_t* pResiduals, uint32_t& num_residuals, uint8_t* pBits, uint32_t& num_pbits); // the DPCM encoded values, in RR, GG, BB, AA order, pResiduals[] is always modified!

		void set_endpoints(log_bc7_block& log_blk, uint32_t subset, const color_rgba pEndpoints[2], const uint8_t pbits[2]); // must be packed

		bool unpack_bc7(const log_bc7_block& log_blk, color_rgba* pPixels);

		bool unpack_bc7_texel(const log_bc7_block& log_blk, color_rgba& pixel, uint32_t x, uint32_t y);

		uint32_t get_texel_subset(log_bc7_block& log_blk, uint32_t x, uint32_t y);

		void canonicalize_endpoints(log_bc7_block& log_blk);
		
		// note the packing code may swap endpoints if needed to pack the weights, which is lossless for decoding to pixels
		bool pack_bc7(const log_bc7_block& log_blk, void* pPhys_block);

		bool compare_block_configs(const log_bc7_block& a, const log_bc7_block& b, bool compare_partition_index = true); // true if a's mode/config matches b's (everything EXCEPT endpoint/pbits/weight)
		
		bool compare_block_endpoints(const log_bc7_block& a, const log_bc7_block& b); 

		bool compare_block_pbits(const log_bc7_block& a, const log_bc7_block& b);

		bool compare_block_weights(const log_bc7_block& a, const log_bc7_block& b);

		bool compare_block_full(const log_bc7_block& a, const log_bc7_block& b);

	} // namespace bc7u

	namespace bc7f 
	{
		enum
		{
			// Low-level BC7 encoder configuration flags.
			cPackBC7FlagUse2SubsetsRGB = 1, // use mode 1/3 for RGB blocks
			cPackBC7FlagUse2SubsetsRGBA = 2, // use mode 7 for RGBA blocks

			cPackBC7FlagUse3SubsetsRGB = 4, // also use mode 0/2, cPackBC7FlagUse2SubsetsRGB MUST be enabled too

			cPackBC7FlagUseDualPlaneRGB = 8, // enable mode 4/5 usage for RGB blocks
			cPackBC7FlagUseDualPlaneRGBA = 16, // enable mode 4/5 usage for RGBA blocks

			cPackBC7FlagPBitOpt = 32, // enable to disable usage of fixed p-bits on some modes; slower
			cPackBC7FlagPBitOptMode6 = 64, // enable to disable usage of fixed p-bits on mode 6, alpha on fully opaque blocks may be 254 however (see cPackBC7FlagExactOpaqueAlpha); slower

			cPackBC7FlagUseTrivialMode6 = 128, // enable trivial fast mode 6 encoder on blocks with very low variances (highly recommended)

			cPackBC7FlagPartiallyAnalyticalRGB = 256, // partially analytical mode for RGB blocks, slower but higher quality, computes actual SSE's on complex blocks to resolve which mode to use vs. predictions
			cPackBC7FlagPartiallyAnalyticalRGBA = 512, // partially analytical mode for RGBA blocks, slower but higher quality, computes actual SSE's on complex blocks to resolve which mode to use vs. predictions

			// Non-analytical is really still partially analytical on the mode pairs (0 vs. 2, 1 vs 3, 4 vs. 5).
			cPackBC7FlagNonAnalyticalRGB = 1024, // very slow/brute force, totally abuses the encoder, MUST use with cPackBC7FlagPartiallyAnalyticalRGB flag
			cPackBC7FlagNonAnalyticalRGBA = 2048, // very slow/brute force, totally abuses the encoder, MUST use with cPackBC7FlagPartiallyAnalyticalRGBA flag

			cPackBC7FlagASTCCompatible = 4096, // disallow 2/3 partition patterns not in common with ASTC LDR 4x4

			cPackBC7FlagDisableRGBDualPlane = 8192, // don't use RGB dual plane channels (but A is OK)

			// Opaque in, opaque out: every opaque input block (all 16 alphas 255) decodes with alpha 255 exactly. Mode 6 shares each endpoint's p-bit between
			// RGB and A, so cPackBC7FlagPBitOptMode6's p-bits (chosen for RGB) can decode A as 254: with this flag, mode 6 in the RGB functions uses p-bits 1
			// instead (the partially analytical RGB path adds a refit pass to recover some of the RGB quality). fast_pack_bc7_rgba_*() hand opaque blocks to the
			// RGB functions, as fast_pack_bc7_auto_rgba() does (their own mode 6 and mode 7 can decode opaque alpha below 255). Blocks with alpha given to
			// fast_pack_bc7_auto_rgba() / fast_pack_bc7_rgba_*() are unchanged. For fast_pack_bc7_auto_rgba(), fast_pack_bc7_auto_rgb() and
			// fast_pack_bc7_rgb_*() it's a no-op without cPackBC7FlagPBitOptMode6 (mode 6's p-bits are then always 1). Off in every preset below. Taken by
			// the fast_pack_bc7_*() pixel encoders, transcode_4x4_block()'s BC7 output and fast_pack_astc()'s bc7f_override_flags (which pass it to them);
			// the transcoder's direct XUASTC/ASTC LDR to BC7 paths don't take bc7f flags (FT-BC7-OPAQUE-ALPHA254-1).
			cPackBC7FlagExactOpaqueAlpha = 16384,

			// Default to use first:

			// Decent analytical BC7 defaults
			cPackBC7FlagDefaultFastest = cPackBC7FlagUseTrivialMode6, // very weak particularly on alpha: RGB/RGBA solid blocks are mode 5, all others mode 6 (the modes flags 0 picks too)

			// Mode 6 with pbits for RGB, Modes 4,5,6 for alpha.
			cPackBC7FlagDefaultFaster = cPackBC7FlagPBitOpt | cPackBC7FlagUseDualPlaneRGBA | cPackBC7FlagUseTrivialMode6,

			cPackBC7FlagDefaultFast = cPackBC7FlagUse2SubsetsRGB | cPackBC7FlagUse2SubsetsRGBA | cPackBC7FlagUseDualPlaneRGBA |
				cPackBC7FlagPBitOpt | cPackBC7FlagUseTrivialMode6,

			// Reasonable defaults, but not highest quality but fast
			cPackBC7FlagDefault = (cPackBC7FlagUse2SubsetsRGB | cPackBC7FlagUse2SubsetsRGBA | cPackBC7FlagUse3SubsetsRGB) |
				(cPackBC7FlagUseDualPlaneRGB | cPackBC7FlagUseDualPlaneRGBA) |
				(cPackBC7FlagPBitOpt | cPackBC7FlagPBitOptMode6) |
				cPackBC7FlagUseTrivialMode6,

			// Default partially analytical BC7 defaults (slower)
			cPackBC7FlagDefaultPartiallyAnalytical = cPackBC7FlagDefault | (cPackBC7FlagPartiallyAnalyticalRGB | cPackBC7FlagPartiallyAnalyticalRGBA),

			// Default non-analytical BC7 defaults (very slow). In reality the encoder is still analytical on the mode pairs, but at the highest level is non-analytical.
			cPackBC7FlagDefaultNonAnalytical = (cPackBC7FlagDefaultPartiallyAnalytical | (cPackBC7FlagNonAnalyticalRGB | cPackBC7FlagNonAnalyticalRGBA)) & ~cPackBC7FlagUseTrivialMode6
		};

		void init();
		
		// Asumes block has NO ALPHA.
		void fast_pack_bc7_rgb_analytical(uint8_t* pBlock, const color_rgba* pPixels, uint32_t flags);
		uint32_t fast_pack_bc7_rgb_partial_analytical(uint8_t* pBlock, const color_rgba* pPixels, uint32_t flags);

		// Assumes block HAS ALPHA: Importantly, note if the block doesn't actually have alpha, this isn't what you want because it won't utilize the 2-3 subset RGB configs.
		// (With cPackBC7FlagExactOpaqueAlpha, an opaque block is passed to the RGB function fast_pack_bc7_auto_rgba() would pick instead: the result is its
		// block, and fast_pack_bc7_rgba_partial_analytical() returns its RGBA SSE.)
		void fast_pack_bc7_rgba_analytical(uint8_t* pBlock, const color_rgba* pPixels, uint32_t flags);
		uint32_t fast_pack_bc7_rgba_partial_analytical(uint8_t* pBlock, const color_rgba* pPixels, uint32_t flags);
		
		// Automatically determines if the block has alpha and dispatches to the appropriate function (RGB vs. RGBA).
		// basisu::create_bc7_debug_images() can be used to print and visualize BC7 config statistics.
		uint32_t fast_pack_bc7_auto_rgba(uint8_t* pBlock, const color_rgba* pPixels, uint32_t flags);

		// For opaque blocks (alpha 255): no alpha detection, dispatches to the RGB functions by cPackBC7FlagPartiallyAnalyticalRGB. Every mode they pick
		// decodes alpha 255, except mode 6 with cPackBC7FlagPBitOptMode6 and without cPackBC7FlagExactOpaqueAlpha (may decode it as 254). Alpha isn't
		// ignored: if it isn't 255, the solid and dual plane (mode 4/5) paths carry it into the output.
		uint32_t fast_pack_bc7_auto_rgb(uint8_t* pBlock, const color_rgba* pPixels, uint32_t flags);

		void print_perf_stats();

		bool fast_pack_astc(astc_helpers::log_astc_block& log_blk, const color_rgba* pPixels, uint32_t bc7f_override_flags = 0);
		bool fast_pack_astc(const basist::bc7_block& phys_bc7_block, astc_helpers::log_astc_block& log_blk, const color_rgba* pPixels); // pPixels may be nullptr
		bool fast_pack_astc(void* pASTC_block, const color_rgba* pPixels, uint32_t bc7f_override_flags = 0);

		bool fast_pack_astc(astc_helpers::log_astc_block& log_astc_blk, const basist::bc7_block& phys_bc7_block, uint32_t bc7f_override_flags = 0);
		bool fast_pack_astc(void* pASTC_block, const basist::bc7_block& phys_bc7_block, uint32_t bc7f_override_flags = 0);
		bool fast_pack_astc(void* pASTC_block, const bc7u::log_bc7_block& log_bc7_blk, uint32_t bc7f_override_flags = 0);
				
		uint32_t calc_sse(const uint8_t* pBlock, const color_rgba* pPixels);

		// Per-kernel IDs passed to BASIST_BC7F_SIMD_DISPATCH_HOOK(kernel_id) (zero-cost no-op in production;
		// overridden in basisu_api_test to verify every BC7F SIMD kernel is dispatched and honors runtime SIMD toggle).
		enum bc7f_simd_kernel_id : uint32_t
		{
			cBC7FSimd_StatsIcovRGB = 0,
			cBC7FSimd_StatsIcovRGB_A,
			cBC7FSimd_StatsIcovRGBA,
			cBC7FSimd_ProjectMinMax,
			cBC7FSimd_EvalWeights16RGBA,
			cBC7FSimd_EvalWeights16_1D,
			cBC7FSimd_LS1D_16,
			cBC7FSimd_LS3D_16,
			cBC7FSimd_LS4D_16,
			cBC7FSimdKernelCount
		};

		// Per-kernel IDs passed to BASIST_BC7_ASTC_SIMD_DISPATCH_HOOK(kernel_id) (zero-cost no-op in production;
		// overridden in basisu_api_test to verify every BC7 -> ASTC LDR 4x4 SIMD leaf kernel is dispatched and honors runtime SIMD toggle).
		enum bc7_astc_simd_kernel_id : uint32_t
		{
			cBC7ASTCSimd_EvalDeq64 = 0,
			cBC7ASTCSimd_Mode6RGBAWeights,
			cBC7ASTCSimd_Count
		};

	} // namespace bc7f

	// Solid block memo of etc1f and etc2f (one per thread, band or stripe). A pure memo of the previous solid block's encoding, so separate
	// copies give identical output. Two independent slots, each keyed by the color of the solid block it holds (r | (g << 8) | (b << 16), cEmptyKey = empty):
	// - the ETC1 slot (m_prev_solid_etc1_*): etc1f's pack_etc1_solid() only (non-gray solid blocks, and near-flat blocks with equal subblock
	//   means: keyed by the mean). It only ever holds plain ETC1 blocks, and etc1f (pack_etc1(),
	//   pack_etc1_grayscale(), so every cTFETC1_RGB output) never reads the other slot.
	// - the ETC2 slot (m_prev_solid_etc1_etc2_*): etc2f's last no-hint solid block that needed the search (not gray, not exact planar: planar, T or ETC1), read and written only by etc2f.
	struct pack_etc1_etc2_state
	{
		enum : uint32_t { cEmptyKey = UINT32_MAX };

		uint64_t m_prev_solid_etc1_block;
		uint64_t m_prev_solid_etc1_etc2_block;

		uint32_t m_prev_solid_etc1_rgb;
		uint32_t m_prev_solid_etc1_etc2_rgb;

		pack_etc1_etc2_state()
		{
			clear();
		}

		void clear()
		{
			m_prev_solid_etc1_block = 0;
			m_prev_solid_etc1_etc2_block = 0;
			m_prev_solid_etc1_rgb = cEmptyKey;
			m_prev_solid_etc1_etc2_rgb = cEmptyKey;
		}
	};

	namespace etc1f
	{
		void init();

		void corr_round_555(int R, int G, int B, int& qR, int& qG, int& qB);
		void corr_round_444(int R, int G, int B, int& qR, int& qG, int& qB);

		void pack_etc1_solid(uint8_t* pBlock, const color_rgba& color, pack_etc1_etc2_state& state, bool init_flag = false);
		void pack_etc1_solid_subblocks(uint8_t* pBlock, const color_rgba* pPixels, const color_rgba subblock_means[2], uint32_t flip);

		void pack_etc1(uint8_t* pBlock, const color_rgba* pPixels, pack_etc1_etc2_state& state);

		void pack_etc1_grayscale_solid_subblocks(uint8_t* pBlock, const uint8_t* pPixels, const uint8_t subblock_means[2], uint32_t flip);
		void pack_etc1_grayscale(uint8_t* pBlock, const uint8_t* pPixels, pack_etc1_etc2_state& state);

	} // namespace etc1f

	// Full ETC2 RGB real-time encoder (basisu_etc2f.inl). The 5-argument pack_etc2() is only defined if BASISD_SUPPORT_FULL_ETC2_ENCODER is 1 (the default, see
	// basisu_transcoder.cpp), otherwise calling it is a link error. Requires basisu_transcoder_init() (it uses etc1f's and its own init-time tables). No mutable global state.
	namespace etc2f
	{
		enum
		{
			cModeETC1 = 0,		// the ETC1 block (individual or differential): etc1f's, a solid block's (etc2f's own search or etc1f's gray table), or the caller's hint
			cModePlanar = 1,
			cModeT = 2,
			cModeH = 3
		};

		// Encodes 16 pixels (pPixels[y*4+x], alpha ignored) to an 8-byte ETC2 RGB block (ETC2 RGB output, ETC2 RGBA's color half) and returns the
		// cMode* written. etc1_state is the solid block memo (etc2f's ETC2 slot, and etc1f's ETC1 slot via pack_etc1()). Without a hint a solid
		// block (16 equal RGB pixels) is always encoded as a solid block (with one: planar O=H=V if strictly better than the hint, else the hint,
		// which may not decode to one color).
		// high_quality: fits both T and H, verifies planar against etc1f, looser gates (slower).
		// pETC1_hint is optional. nullptr: etc1f runs and is the ETC1 candidate (non-solid blocks). Otherwise a caller-supplied ETC1 block for these pixels (e.g. a better
		// offline-encoded one) replaces etc1f: it's the ETC1 candidate, its exact SSE (RGB vs pPixels, alpha ignored) replaces the predicted etc1f
		// error in the mode decision, and every planar/T/H candidate is verified against it, so the result's SSE is never higher than the hint's
		// (etc1_state is then unused). pETC1_hint may alias pBlock (pETC1_hint == pBlock is fine). pETC1_hint MUST be a plain ETC1 block (individual mode, or differential with every
		// channel's base5 + delta3 in [0,31]): that is checked only when BASISU_DEBUG_CHECKS is 1 (the hint is then ignored). Release builds
		// trust it (no check, for speed), and a non-ETC1 hint there can give a wrong block (never undefined behavior).
		uint32_t pack_etc2(uint8_t* pBlock, const color_rgba* pPixels, pack_etc1_etc2_state& etc1_state, bool high_quality, const uint8_t* pETC1_hint);

		inline uint32_t pack_etc2(uint8_t* pBlock, const color_rgba* pPixels, pack_etc1_etc2_state& etc1_state, bool high_quality)
		{
			return pack_etc2(pBlock, pPixels, etc1_state, high_quality, nullptr);
		}

		// Builds etc2f's init-time tables (from etc1f's): called by basisu_transcoder_init(), after etc1f::init(). Same availability as pack_etc2().
		void init();

	} // namespace etc2f
#endif // BASISD_SUPPORT_XUASTC

#if !defined(BASISD_SUPPORT_UASTC) || BASISD_SUPPORT_UASTC
	// Real-time 4x4 ETC2 EAC (A8/R11/RG11) block encoders (pDst_block may be arbitrarily aligned).
	void pack_eac(void* pDst_block, const uint8_t* pPixels, uint32_t stride);
	void pack_eac_high_quality(void* pDst_block, const uint8_t* pPixels, uint32_t stride);
#endif

	// Private/internal XUASTC LDR transcoding helpers

	// XUASTC LDR formats only
	enum class transcoder_texture_format;
	block_format xuastc_get_block_format(transcoder_texture_format tex_fmt);

#if BASISD_SUPPORT_XUASTC
	// Low-quality, but fast, PVRTC1 RGB/RGBA encoder. Power of 2 texture dimensions required.
	// Note: Not yet part of our public API: this API may change! 
	void encode_pvrtc1(
		block_format fmt, void* pDst_blocks,
		const basisu::vector2D<color32>& temp_image,
		uint32_t dst_num_blocks_x, uint32_t dst_num_blocks_y, bool from_alpha);
		
	bool transcode_4x4_block(
		block_format fmt, // desired output block format
		uint32_t block_x, uint32_t block_y, // 4x4 block being processed
		void* pDst_blocks, // base pointer to output buffer/bitmap
		uint8_t* pDst_block_u8, // pointer to output block/or first pixel to write
		const color32* block_pixels, // pointer to 4x4 (16) 32bpp RGBA pixels
		uint32_t output_block_or_pixel_stride_in_bytes, uint32_t output_row_pitch_in_blocks_or_pixels, uint32_t output_rows_in_pixels, // output buffer dimensions
		int channel0, int channel1, // channels to process, used by some block formats
		bool high_quality, bool from_alpha,	// Flags specific to certain block formats
		bool full_etc2, // ETC2 RGBA's color half and ETC2 RGB: encode with etc2f (true, if BASISD_SUPPORT_FULL_ETC2_ENCODER) or etc1f (false, see cDecodeFlagsNoFullETC2Encoder)
		uint32_t bc7f_flags, // Real-time bc7f BC7 encoder flags, see bc7f::cPackBC7FlagDefault etc.
		pack_etc1_etc2_state& etc1_pack_state,  // etc1f/etc2f thread local state (solid block memo)
		int has_alpha = -1); // has_alpha = -1 unknown, 0=definitely no (a all 255's), 1=potentially yes
#endif // BASISD_SUPPORT_XUASTC

	struct bc7_mode_5
	{
		union
		{
			struct
			{
				uint64_t m_mode : 6;
				uint64_t m_rot : 2;

				uint64_t m_r0 : 7;
				uint64_t m_r1 : 7;
				uint64_t m_g0 : 7;
				uint64_t m_g1 : 7;
				uint64_t m_b0 : 7;
				uint64_t m_b1 : 7;
				uint64_t m_a0 : 8;
				uint64_t m_a1_0 : 6;

			} m_lo;

			uint64_t m_lo_bits;
		};

		union
		{
			struct
			{
				uint64_t m_a1_1 : 2;

				// bit 2
				uint64_t m_c00 : 1;
				uint64_t m_c10 : 2;
				uint64_t m_c20 : 2;
				uint64_t m_c30 : 2;

				uint64_t m_c01 : 2;
				uint64_t m_c11 : 2;
				uint64_t m_c21 : 2;
				uint64_t m_c31 : 2;

				uint64_t m_c02 : 2;
				uint64_t m_c12 : 2;
				uint64_t m_c22 : 2;
				uint64_t m_c32 : 2;

				uint64_t m_c03 : 2;
				uint64_t m_c13 : 2;
				uint64_t m_c23 : 2;
				uint64_t m_c33 : 2;

				// bit 33
				uint64_t m_a00 : 1;
				uint64_t m_a10 : 2;
				uint64_t m_a20 : 2;
				uint64_t m_a30 : 2;

				uint64_t m_a01 : 2;
				uint64_t m_a11 : 2;
				uint64_t m_a21 : 2;
				uint64_t m_a31 : 2;

				uint64_t m_a02 : 2;
				uint64_t m_a12 : 2;
				uint64_t m_a22 : 2;
				uint64_t m_a32 : 2;

				uint64_t m_a03 : 2;
				uint64_t m_a13 : 2;
				uint64_t m_a23 : 2;
				uint64_t m_a33 : 2;

			} m_hi;

			uint64_t m_hi_bits;
		};
	};

	// ---------------- Fixed-point math helpers ----------------
	// Moved here from encoder/basisu_math.h (was namespace bu_math) so the
	// transcoder + XBC7 decode path can use them. Pure integer Q(31-FRAC).FRAC;
	// no encoder dependencies. The self-test still lives in basisu_math.h.
	namespace fixed_detail
	{
		constexpr int clz64(uint64_t x)   // x != 0
		{
#if (defined(__GNUC__) || defined(__clang__)) && !defined(FIXED_PORTABLE_CLZ)
			return __builtin_clzll(x);
#else
			// Portable constexpr binary search (6 compares). Used by MSVC on
			// x86 / x64 / ARM / ARM64: the _BitScanReverse intrinsics are not
			// usable in constexpr, and C++17 has no is_constant_evaluated() to
			// split compile-time from runtime, so one standard-C++ path serves
			// both. (If you move to /std:c++20 you could route the runtime path
			// through the intrinsics; the gain is minor next to the divide.)
			int n = 0;
			if (x <= 0x00000000FFFFFFFFull) { n += 32; x <<= 32; }
			if (x <= 0x0000FFFFFFFFFFFFull) { n += 16; x <<= 16; }
			if (x <= 0x00FFFFFFFFFFFFFFull) { n += 8; x <<= 8; }
			if (x <= 0x0FFFFFFFFFFFFFFFull) { n += 4; x <<= 4; }
			if (x <= 0x3FFFFFFFFFFFFFFFull) { n += 2; x <<= 2; }
			if (x <= 0x7FFFFFFFFFFFFFFFull) { n += 1; }
			return n;
#endif
		}

		constexpr uint64_t isqrt_floor(uint64_t x)   // exact floor(sqrt(x))
		{
			if (x == 0) return 0;
			uint64_t r = 0;
			uint64_t bit = uint64_t(1) << ((63 - clz64(x)) & ~1);
			while (bit) {
				const uint64_t t = r + bit;
				const uint64_t mask = uint64_t(0) - uint64_t(x >= t);
				x -= t & mask;
				r = (r >> 1) + (bit & mask);
				bit >>= 2;
			}
			return r;
		}

		// Seed table for sqrt_fast: entry i ~ sqrt((i + 0.5) * 2^57) for the
		// normalized argument X in [2^62, 2^64), indexed by its top 7 bits.
		// Index = X >> 57, and X >= 2^62 means the index is always >= 32, so
		// entries [0, 31] are unreachable; they stay zero-initialized, which
		// fails loudly (divide by zero in the Newton step) if the normalization
		// is ever broken. Burning 32 slots beats a subtract in the hot path.
		// FRAC_BITS-independent, built at compile time from the exact isqrt.
		struct sqrt_lut_t { uint32_t e[128]; };
		constexpr sqrt_lut_t make_sqrt_lut()
		{
			sqrt_lut_t l{};
			for (int i = 32; i < 128; i++)   // X >= 2^62 -> index >= 32
				l.e[i] = uint32_t(2 * isqrt_floor(uint64_t(2 * i + 1) << 54));
			return l;
		}
		inline constexpr sqrt_lut_t SQRT_LUT = make_sqrt_lut();
	}

	// C++17 fixed-point number, Q(31-FRAC_BITS).FRAC_BITS signed format.
	// Fully constexpr: constants can be built at compile time, e.g.
	//   constexpr auto PI = fixed<16>::from_float(3.14159265f);
	// Rounding convention everywhere: round half away from zero
	// (matches the original round_to_int / operator* behaviour).
	//
	// Debug builds (NDEBUG not defined) assert on:
	//   - arithmetic overflow of the int32_t result (+, -, *, /, scaling,
	//     from_int, from_float/double, ceil, <<)
	//   - division by zero (fixed or integer divisor)
	//   - out-of-range shift counts
	//   - INT32_MIN passed to operator-() or abs()
	// In constexpr evaluation a failed assert is a compile error.
	// With NDEBUG the asserts vanish and the preconditions are the
	// caller's responsibility, unchecked.
	//
	// Portability assumptions (hold on all mainstream targets:
	// x86/x64, ARM, RISC-V, WASM):
	//   - >> on negative signed values is an arithmetic shift
	//     (implementation-defined in C++17, guaranteed in C++20).
	//   - Two's complement representation (floor/ceil/frac bit masks rely on it;
	//     guaranteed in C++20).
	template<int FRAC_BITS>
	struct fixed
	{
		static_assert(FRAC_BITS > 0 && FRAC_BITS < 31, "FRAC_BITS must be in [1, 30]");

		int32_t v;

		static constexpr int32_t ONE = int32_t(1) << FRAC_BITS;

		// ---- construction -------------------------------------------------

		constexpr fixed() : v(0) {}

		static constexpr fixed from_raw(int32_t raw) { return fixed(raw, raw_tag{}); }

		static constexpr fixed from_int(int32_t x)
		{
			// x * ONE instead of x << FRAC_BITS: shifting negatives is UB until
			// C++20, and the multiply compiles to the same shift anyway.
			return fixed(checked32(int64_t(x) * ONE), raw_tag{});
		}

		// Compile-time capable: float/double arithmetic and the float->int
		// conversion are valid in constexpr as long as the value fits.
		static constexpr fixed from_float(float f) { return from_double(double(f)); }

		// For fixed constants that should be readable as decimal values while
		// still using the raw integer as the source of truth. Debug builds
		// repack the float to raw fixed-point and verify it matches the supplied
		// raw value; release builds ignore the float argument.
		static constexpr fixed from_float_and_raw(float f, int32_t raw)
		{
#if BASISU_DEBUG_CHECKS
			const int32_t repacked_raw = from_float(f).v;
			BASIST_ASSERT(repacked_raw == raw && "fixed: raw constant does not match float value");
			BASISU_NOTE_UNUSED(repacked_raw);
#else
			(void)f;
#endif
			return from_raw(raw);
		}

		static constexpr fixed from_double(double d)
		{
			const double scaled = d * double(ONE) + (d >= 0.0 ? 0.5 : -0.5);
			BASIST_ASSERT(scaled >= double(INT32_MIN) && scaled <= double(INT32_MAX) &&
				"fixed: from_float/from_double out of range");
			return fixed(int32_t(scaled), raw_tag{});
		}

		// ---- conversion out ------------------------------------------------

		constexpr float  to_float()  const { return float(v) / float(ONE); }
		constexpr double to_double() const { return double(v) / double(ONE); }

		constexpr int32_t to_int() const                  // truncate toward -inf
		{
			return v >> FRAC_BITS;
		}

		constexpr int32_t trunc_to_int() const            // truncate toward 0
		{
			// C++ integer division truncates toward zero; defined for negatives
			// and INT32_MIN-safe (no negation involved).
			return v / ONE;
		}

		constexpr int32_t round_to_int() const            // round half away from 0
		{
			// Widen before negating: -v overflows for v == INT32_MIN.
			const int64_t w = v;
			return w >= 0
				? int32_t((w + (ONE >> 1)) >> FRAC_BITS)
				: -int32_t(((-w) + (ONE >> 1)) >> FRAC_BITS);
		}

		// Multiply by b and round the mathematical product to the nearest
		// integer (half away from zero), computed entirely in 64 bits with NO
		// fixed-point intermediate. Use this when (*this * b) exceeds the fixed
		// range but the rounded INTEGER result is what's wanted anyway (e.g.
		// quantization tables at very low quality: base * level_scale can reach
		// ~41700 at q=1, far past Q15.16, while the int result is fine).
		//
		// Total for fixed16_16: the Q(2*FRAC) product of any two raws is
		// <= 2^62 (fits int64), and the rounded integer of two Q15.16 values is
		// <= 2^30 (fits int32). For low-FRAC formats the int result can exceed
		// int32, so it narrows through checked32 like everything else.
		constexpr int32_t mul_round_to_int(fixed b) const
		{
			const int64_t p = int64_t(v) * int64_t(b.v);   // Q(2*FRAC_BITS), exact
			return checked32(rounded_rshift(p, 2 * FRAC_BITS));
		}

		// ---- arithmetic ----------------------------------------------------

		constexpr fixed operator+(fixed b) const
		{
			return from_raw(checked32(int64_t(v) + int64_t(b.v)));
		}

		constexpr fixed operator-(fixed b) const
		{
			return from_raw(checked32(int64_t(v) - int64_t(b.v)));
		}

		constexpr fixed operator-() const
		{
			BASIST_ASSERT(v != INT32_MIN && "fixed: negating INT32_MIN");
			return from_raw(-v);
		}

		constexpr fixed operator+() const { return *this; }

		constexpr fixed operator*(fixed b) const
		{
			return from_raw(checked32(rounded_rshift(int64_t(v) * int64_t(b.v), FRAC_BITS)));
		}

		constexpr fixed operator/(fixed b) const
		{
			BASIST_ASSERT(b.v != 0 && "fixed: division by zero");
			// Compute with one extra bit so we can round half away from zero.
			// Multiply instead of left-shifting v: shifting a negative value is
			// UB until C++20. |v| * 2^(FRAC_BITS+1) <= 2^62, fits in int64.
			const int64_t q = (int64_t(v) * (int64_t(1) << (FRAC_BITS + 1))) / int64_t(b.v);
			return from_raw(checked32(rounded_rshift(q, 1)));
		}

		// Cheap scaling by plain integers (no shift/precision loss on multiply).
		constexpr fixed operator*(int32_t s) const
		{
			return from_raw(checked32(int64_t(v) * int64_t(s)));
		}

		constexpr fixed operator/(int32_t s) const
		{
			BASIST_ASSERT(s != 0 && "fixed: division by zero");
			return from_raw(rounded_div(v, s));
		}

		friend constexpr fixed operator*(int32_t s, fixed a) { return a * s; }

		// ---- wide accumulate pattern -------------------------------------------
		// For dot products / filters: sum mul_wide() products in an int64_t, then
		// convert back with ONE rounding via from_sum. Far faster than rounding
		// every multiply (vectorizes), same accuracy in practice.
		constexpr int64_t mul_wide(fixed b) const { return int64_t(v) * int64_t(b.v); }

		static constexpr fixed from_sum(int64_t s)      // s in Q(2*FRAC_BITS)
		{
			// |s| must stay below ~2^62 (any sum whose result fits int32 does, by
			// a wide margin); the rounding add itself would overflow int64 beyond.
			return from_raw(checked32(rounded_rshift(s, FRAC_BITS)));
		}

		// a + (b - a)*t, rounded; diff and product computed in 64-bit so any
		// representable a, b are safe. Exact at t=0 and t=1. t in [0,1] is always
		// safe; extrapolation is fine while (b-a)*t fits in int64.
		static constexpr fixed lerp(fixed a, fixed b, fixed t)
		{
			return from_raw(checked32(a.v + rounded_rshift((int64_t(b.v) - a.v) * t.v, FRAC_BITS)));
		}

		// ---- fast (truncating) variants ---------------------------------------
		// Skip the round-half-away-from-zero work: one multiply + one shift (or
		// one divide). Result differs from the rounding versions by at most 1 ulp.
		// Note the truncation directions differ, as is conventional:
		//   mul_fast truncates toward -inf (arithmetic shift),
		//   div_fast truncates toward zero (C++ integer division).

		constexpr fixed mul_fast(fixed b) const
		{
			return from_raw(checked32((int64_t(v) * int64_t(b.v)) >> FRAC_BITS));
		}

		constexpr fixed div_fast(fixed b) const
		{
			BASIST_ASSERT(b.v != 0 && "fixed: division by zero");
			return from_raw(checked32((int64_t(v) * ONE) / int64_t(b.v)));
		}

		constexpr fixed div_fast(int32_t s) const
		{
			BASIST_ASSERT(s != 0 && "fixed: division by zero");
			// the one input pair where 32-bit division itself overflows (UB/trap)
			BASIST_ASSERT(!(v == INT32_MIN && s == -1) && "fixed: overflow");
			return from_raw(v / s);
		}

		// Multiply instead of <<: left-shifting a negative value is UB until C++20.
		constexpr fixed operator<<(int s) const
		{
			BASIST_ASSERT(s >= 0 && s < 31 && "fixed: shift count out of range");
			return from_raw(checked32(int64_t(v) * (int64_t(1) << s)));
		}

		constexpr fixed operator>>(int s) const
		{
			BASIST_ASSERT(s >= 0 && s < 32 && "fixed: shift count out of range");
			return from_raw(v >> s);
		}

		// ---- compound assignment --------------------------------------------

		constexpr fixed& operator+=(fixed b) { *this = *this + b; return *this; }
		constexpr fixed& operator-=(fixed b) { *this = *this - b; return *this; }
		constexpr fixed& operator*=(fixed b) { *this = *this * b; return *this; }
		constexpr fixed& operator/=(fixed b) { *this = *this / b; return *this; }
		constexpr fixed& operator*=(int32_t s) { *this = *this * s; return *this; }
		constexpr fixed& operator/=(int32_t s) { *this = *this / s; return *this; }
		constexpr fixed& operator<<=(int s) { *this = *this << s; return *this; }
		constexpr fixed& operator>>=(int s) { *this = *this >> s; return *this; }

		// ---- comparison ------------------------------------------------------

		constexpr bool operator==(fixed b) const { return v == b.v; }
		constexpr bool operator!=(fixed b) const { return v != b.v; }
		constexpr bool operator< (fixed b) const { return v < b.v; }
		constexpr bool operator<=(fixed b) const { return v <= b.v; }
		constexpr bool operator> (fixed b) const { return v > b.v; }
		constexpr bool operator>=(fixed b) const { return v >= b.v; }

		// ---- misc helpers ------------------------------------------------------

		constexpr fixed abs() const
		{
			BASIST_ASSERT(v != INT32_MIN && "fixed: abs(INT32_MIN)");
			return v >= 0 ? *this : from_raw(-v);
		}

		constexpr fixed floor() const { return from_raw(v & ~(ONE - 1)); }

		constexpr fixed ceil() const
		{
			return from_raw(checked32((int64_t(v) + (ONE - 1)) & ~int64_t(ONE - 1)));
		}

		// nearest integer, half away from zero, kept as fixed point
		// (the fixed-valued analog of round_to_int, like floor()/ceil())
		constexpr fixed round() const
		{
			return from_raw(checked32(int64_t(round_to_int()) * ONE));
		}

		// integer part, toward zero, kept as fixed point (analog of trunc_to_int).
		// Magnitude never grows, so no overflow check needed; INT32_MIN-safe.
		constexpr fixed trunc() const { return from_raw((v / ONE) * ONE); }

		constexpr fixed frac() const { return from_raw(v & (ONE - 1)); }   // always >= 0

		// Deterministic square root, round-to-nearest, max error 1/2 ulp.
		// Pure integer shift-subtract on sqrt(v * 2^FRAC_BITS): identical results
		// on every platform/compiler, no FPU. v must be >= 0.
		constexpr fixed sqrt() const
		{
			BASIST_ASSERT(v >= 0 && "fixed: sqrt of negative");
			const uint64_t x = uint64_t(uint32_t(v)) << FRAC_BITS;
			const uint64_t f = fixed_detail::isqrt_floor(x);
			// round to nearest: remainder x - f^2 > f means nearer to f+1
			return from_raw(checked32(int64_t(f + (x - f * f > f))));
		}

		// Approximate square root: LUT seed + one Newton-Raphson step.
		// Pure integer, deterministic, constexpr, ~15x faster than sqrt().
		// Relative error <= ~2^-15 (~0.003%) plus ~1 ulp of output quantization
		// (which dominates for results near zero). Slight upward bias
		// (Newton converges from above). v must be >= 0.
		constexpr fixed sqrt_fast() const
		{
			BASIST_ASSERT(v >= 0 && "fixed: sqrt of negative");
			const uint64_t x = uint64_t(uint32_t(v)) << FRAC_BITS;
			if (x == 0) return fixed();
			// normalize by an even shift: X = x << t in [2^62, 2^64)
			const int t = fixed_detail::clz64(x) & ~1;
			const uint64_t X = x << t;
			// ~7-bit seed from the table, one Newton step -> ~15 bits relative
			const uint64_t r0 = fixed_detail::SQRT_LUT.e[X >> 57];
			const uint64_t r1 = (r0 + X / r0) >> 1;
			// sqrt(x) = sqrt(X) >> (t/2), rounded
			const int s = t >> 1;
			const uint64_t half = s ? (uint64_t(1) << (s - 1)) : 0;
			return from_raw(checked32(int64_t((r1 + half) >> s)));
		}

	private:
		struct raw_tag {};
		constexpr fixed(int32_t raw, raw_tag) : v(raw) {}

		// Asserts that a widened intermediate fits back into int32_t.
		static constexpr int32_t checked32(int64_t x)
		{
			BASIST_ASSERT(x >= INT32_MIN && x <= INT32_MAX && "fixed: overflow");
			return int32_t(x);
		}

		// (x + half) >> bits, rounding half away from zero, valid for negatives.
		// Returns int64 so the caller can range-check before narrowing.
		static constexpr int64_t rounded_rshift(int64_t x, int bits)
		{
			const int64_t half = int64_t(1) << (bits - 1);
			return x >= 0
				? ((x + half) >> bits)
				: -(((-x) + half) >> bits);
		}

		static constexpr int32_t rounded_div(int64_t num, int64_t den)
		{
			// round half away from zero for any sign combination
			const int64_t half = den >= 0 ? den / 2 : -den / 2;
			const bool neg = (num < 0) != (den < 0);
			const int64_t n = num < 0 ? -num : num;
			const int64_t d = den < 0 ? -den : den;
			const int64_t q = (n + half) / d;
			// checked: INT32_MIN / -1 is the one quotient that doesn't fit back
			return checked32(neg ? -q : q);
		}
	};

	// Common instantiations
	using fixed24_8 = fixed<8>;		// Q23.8
	using fixed22_10 = fixed<10>;   // Q21.10
	using fixed16_16 = fixed<16>;   // Q15.16
	using fixed8_24 = fixed<24>;	// Q7.24

#define BU_F16_16(x) basist::fixed16_16::from_float(x)

	// Per-kernel IDs passed to BASIST_ASTC_DEC_SIMD_DISPATCH_HOOK(kernel_id) (zero-cost no-op in production;
	// overridden in basisu_api_test to verify every ASTC decoder SIMD kernel is dispatched and honors runtime SIMD toggle).
	enum astc_dec_simd_kernel_id : uint32_t
	{
		cASTCDecKernelUpsample = 0,
		cASTCDecKernelDequantUpsample1P = 1,
		cASTCDecKernelDecodeBlock = 2,
		cASTCDecKernelCount = 3
	};

	// Per-kernel IDs passed to BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(kernel_id) (zero-cost no-op in production;
	// overridden in basisu_api_test to verify every astc_pack SIMD kernel is dispatched and honors runtime SIMD toggle).
	// Note: n=3 weight packing is SIMD on SSE 4.1 only (WASM SIMD128 and ARM64 NEON use scalar BISE + 128-bit rev128).
	enum astc_pack_simd_kernel_id : uint32_t
	{
		cASTCPackSimd_N1 = 0,
		cASTCPackSimd_N2,
		cASTCPackSimd_N3,
		cASTCPackSimd_N4,
		cASTCPackSimd_OtherRev128,
		cASTCPackSimd_Count
	};

	// Per-kernel IDs passed to BASIST_MIP_SIMD_DISPATCH_HOOK(kernel_id) (zero-cost no-op in production;
	// overridden in basisu_api_test to verify every mipmap box/CR4 SIMD kernel is dispatched and honors runtime SIMD toggle).
	enum mip_simd_kernel_id : uint32_t
	{
		cMipSimd_Box2x2x4 = 0,
		cMipSimd_CR4Vert8,
		cMipSimd_CR4Horiz8,
		cMipSimd_CR4Vert16,
		cMipSimd_CR4Horiz16,
		cMipSimd_Count
	};

	// Per-kernel IDs passed to BASIST_HDR_MIP_SIMD_DISPATCH_HOOK(kernel_id) (zero-cost no-op in production;
	// overridden in basisu_api_test to verify every HDR mipmap box SIMD kernel is dispatched and honors runtime SIMD toggle).
	enum hdr_mip_simd_kernel_id : uint32_t
	{
		cHdrMipSimd_RGB_Box2x2x2 = 0,
		cHdrMipSimd_L0_F32_RGB_Box2x2x2,
		cHdrMipSimd_L0_F32_RGBA_Box2x2x2,
		cHdrMipSimd_L0_F16_RGB_Box2x2x2,
		cHdrMipSimd_L0_F16_RGBA_Box2x2x2,
		cHdrMipSimd_Count
	};

	// Per-kernel IDs passed to BASIST_IDCT_SIMD_DISPATCH_HOOK(kernel_id) (zero-cost no-op in production;
	// overridden in basisu_api_test to verify every XUASTC weight-grid IDCT SIMD leaf kernel is dispatched).
	enum idct_simd_kernel_id : uint32_t
	{
		cIdctSimd_Idct2D = 0,
		cIdctSimd_Idct2DWeightIndices,
		cIdctSimd_LookupWeights,
		cIdctSimd_FinalWeights,
		cIdctSimd_Count
	};

	// Per-kernel IDs passed to BASIST_XBC7_IDCT_SIMD_DISPATCH_HOOK(kernel_id) (zero-cost no-op in production;
	// overridden in basisu_api_test to verify XUBC7 4x4 fixed-point IDCT SIMD leaf kernels are dispatched and honor runtime SIMD toggle).
	enum xbc7_idct_simd_kernel_id : uint32_t
	{
		cXbc7IdctSimd_Idct4x4 = 0,
		cXbc7IdctSimd_Idct4x4ToWeights,
		cXbc7IdctSimd_Count
	};

	// Per-kernel IDs passed to BASIST_ETC1F_SIMD_DISPATCH_HOOK(kernel_id) (zero-cost no-op in production;
	// overridden in basisu_api_test to verify every etc1f SIMD leaf kernel is dispatched and honors runtime SIMD toggle).
	//   0 = cETC1FSimd_PackETC1Fast:            RGB non-skewed / direct-pack SIMD leaf path
	//   1 = cETC1FSimd_PackETC1Skewed:          RGB skewed / near-diff SSE-guarded challenger SIMD leaf path
	//   2 = cETC1FSimd_PackETC1Solid:           Single-color RGB solid 32-entry SIMD search (non-gray memo miss only)
	//   3 = cETC1FSimd_PackETC1SolidSubblocks:  RGB near-flat two-subblock SIMD search
	//   4 = cETC1FSimd_PackETC1Grayscale:       Grayscale SIMD encoder leaf path (direct or via chroma gate)
	//   5 = cETC1FSimd_PackETC1GraySolidSubblocks: Grayscale near-flat two-subblock SIMD search
	namespace etc1f
	{
		enum etc1f_simd_kernel_id : uint32_t
		{
			cETC1FSimd_PackETC1Fast = 0,
			cETC1FSimd_PackETC1Skewed,
			cETC1FSimd_PackETC1Solid,
			cETC1FSimd_PackETC1SolidSubblocks,
			cETC1FSimd_PackETC1Grayscale,
			cETC1FSimd_PackETC1GraySolidSubblocks,
			cETC1FSimd_Count
		};
	} // namespace etc1f

	// Per-kernel IDs passed to BASIST_EAC_SIMD_DISPATCH_HOOK(kernel_id) (zero-cost no-op in production;
	// overridden in basisu_api_test to verify every EAC SIMD leaf kernel is dispatched and honors runtime SIMD toggle).
	//   0 = cEACSimd_EvalBatchSSE:  Squared-error-only candidate batch evaluator (SSE = sum of squared errors)
	//   1 = cEACSimd_EvalBatchLS:   Candidate batch evaluator + exact LS base update
	//   2 = cEACSimd_EmitWinning:   Winning block selector quantization & 48-bit column-major pack
	//   3 = cEACSimd_EvalJointLS:   Exact clamped 16-pixel squared error + joint 2x2 integer LS (base, mul) update (EAC_HQ Stage 4)
	enum eac_simd_kernel_id : uint32_t
	{
		cEACSimd_EvalBatchSSE = 0,
		cEACSimd_EvalBatchLS,
		cEACSimd_EmitWinning,
		cEACSimd_EvalJointLS,
		cEACSimd_Count
	};

	// Per-kernel IDs passed to BASIST_ETC2F_SIMD_DISPATCH_HOOK(kernel_id) (zero-cost no-op in production;
	// overridden in basisu_api_test to verify every etc2f SIMD leaf kernel is dispatched and honors runtime SIMD toggle).
	//   0 = cETC2FSimd_ComputeStats:     Single-pass block statistics & plane moments SIMD kernel
	//   1 = cETC2FSimd_ETC1BlockSSE:     Plain ETC1 block exact RGB SSE SIMD kernel (hinted & verification paths)
	//   2 = cETC2FSimd_PlanarSSE:        Quantized 6/7/6 planar block exact RGB SSE SIMD kernel
	//   3 = cETC2FSimd_AnalyzeTH:        T/H covariance, projections, 2-means, and analytic A/B SIMD kernel
	//   4 = cETC2FSimd_FinishTH:         T/H exact 4-color nearest-palette SSE & selector-packing SIMD kernel
	//   5 = cETC2FSimd_SolidSearch:      Non-gray solid block 49-candidate (planar/ETC1/T) SIMD search
	//   6 = cETC2FSimd_ExactMeanSearch:  Near-solid exact-mean 49-candidate SIMD search (high_quality)
	namespace etc2f
	{
		enum etc2f_simd_kernel_id : uint32_t
		{
			cETC2FSimd_ComputeStats = 0,
			cETC2FSimd_ETC1BlockSSE,
			cETC2FSimd_PlanarSSE,
			cETC2FSimd_AnalyzeTH,
			cETC2FSimd_FinishTH,
			cETC2FSimd_SolidSearch,
			cETC2FSimd_ExactMeanSearch,
			cETC2FSimd_Count
		};
	} // namespace etc2f

#if BASISD_SUPPORT_XUASTC
	// Bit-exact SIMD-accelerated XUASTC LDR weight infill & block decode dispatch helpers
	// (implemented in transcoder/basisu_transcoder.cpp via basisu_astc_dec_{sse41,neon}.inl;
	//  basisu_astc_helpers.h stays untouched as the scalar golden reference).
	// Preconditions (matching astc_helpers::decode_block_xuastc_ldr / upsample_weight_grid_xuastc_ldr):
	// - log_blk must be a validated XUASTC LDR logical block (!m_error_flag, !m_solid_color_flag_hdr,
	//   is_block_xuastc_ldr(log_blk), valid block/grid dims, valid ISE ranges & active endpoint/weight symbols).
	// - SIMD weight-dequant paths may speculatively load rounded 16-byte chunks strictly within m_weights[64]
	//   (unused tail lanes are ignored); untrusted/malformed streams must be validated at the public transcoder boundary.
	void astc_dec_upsample_weight_grid(
		uint32_t bx, uint32_t by,
		uint32_t wx, uint32_t wy,
		const uint8_t* pSrc0, uint8_t* pDst0,
		const uint8_t* pSrc1 = nullptr, uint8_t* pDst1 = nullptr);

	void astc_dec_dequant_and_upsample_single_plane(
		const astc_helpers::log_astc_block& log_blk,
		uint8_t* pDst_weights,
		uint32_t block_width,
		uint32_t block_height);

	bool astc_dec_decode_block_xuastc_ldr(
		const astc_helpers::log_astc_block& log_blk,
		void* pPixels,
		uint32_t blk_width,
		uint32_t blk_height,
		astc_helpers::decode_mode dec_mode,
		const uint8_t* pUpsampled_weights_to_use = nullptr,
		uint32_t start_x = 0,
		uint32_t start_y = 0,
		uint32_t end_x = 0,
		uint32_t end_y = 0);

	// Bit-exact fast scalar (64-bit/SWAR) + SIMD (SSE 4.1 / WASM SIMD128 / ARM64 NEON)
	// XUASTC LDR logical -> physical 128-bit ASTC block packer. Honors g_transcoder_use_simd.
	// Preconditions: valid ISE symbols in m_weights[0..count-1] and m_endpoints[0..num_ep-1];
	// SIMD paths may speculatively read unused tail bytes within m_weights[64] (masked off before use).
	bool astc_pack_block_xuastc_ldr(astc_helpers::astc_block& phys_block, const astc_helpers::log_astc_block& log_blk);

	class transcoder_job_pool;

	// Bit-exact SIMD-accelerated XUASTC LDR / ASTC LDR software deblocking helpers
	// (implemented in transcoder/basisu_transcoder.cpp via basisu_deblock.inl + basisu_deblock_{sse41,neon}.inl).
	enum deblock_simd_backend
	{
		cDeblockScalar = 0,
		cDeblockSSE41 = 1,
		cDeblockWasmSIMD = 2,
		cDeblockNEON = 3
	};

	deblock_simd_backend get_deblock_simd_backend();

	// Preconditions (validated by xuastc_deblock_validate_dims(), returning false without modifying target_img if violated):
	//   - fbw and fbh must be in [3, 1024] (kXUASTCDeblockMaxBlockDim = 1024).
	//   - src_img width and height must be <= INT_MAX / 2.
	bool xuastc_deblock_filter_scalar(
		uint32_t fbw, uint32_t fbh,
		const basisu::vector2D<color32>& src_img,
		basisu::vector2D<color32>& target_img);

	bool xuastc_deblock_filter_banded_scalar(
		uint32_t fbw, uint32_t fbh,
		const basisu::vector2D<color32>& src_img,
		basisu::vector2D<color32>& target_img,
		transcoder_job_pool* pJob_pool, uint32_t block_rows_per_band);

	bool xuastc_deblock_filter(
		uint32_t fbw, uint32_t fbh,
		const basisu::vector2D<color32>& src_img,
		basisu::vector2D<color32>& target_img);

	bool xuastc_deblock_filter_banded(
		uint32_t fbw, uint32_t fbh,
		const basisu::vector2D<color32>& src_img,
		basisu::vector2D<color32>& target_img,
		transcoder_job_pool* pJob_pool, uint32_t block_rows_per_band);
#endif

	// Quiescent / single-threaded testing hook to temporarily toggle transcoder SIMD dispatch
	// (e.g. to verify in-process SIMD == Scalar parity). Never call concurrently with transcoding.
	// Respects init-time use_simd_if_available (never re-enables SIMD if initialized with -no_simd).
	// Returns the previous SIMD enabled state (always false when SIMD is not compiled in or disallowed at init).
	bool basisu_transcoder_set_use_simd_for_testing(bool enable);
} // namespace basist



