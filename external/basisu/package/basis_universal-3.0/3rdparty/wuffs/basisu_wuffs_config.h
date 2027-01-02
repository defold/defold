// basisu_wuffs_config.h
// Wuffs (wuffs-v0.4.c) configuration, shared by basisu's LDR image loader (encoder/basisu_enc.cpp) and the transcoder's optional image
// input (transcoder/basisu_image_transcoder.inl). Included before wuffs-v0.4.c by 3rdparty/wuffs/basisu_wuffs.cpp (the implementation)
// and by those two (declarations only), so the declarations always match the compiled implementation. Do not include it anywhere else.
// BASISU_SUPPORT_WEBP and BASISD_SUPPORT_IMAGE_DECODER_WUFFS must have the same values in every translation unit that includes this header.
#pragma once

// Only the modules the PNG, TGA, JPEG, QOI and (optionally) WebP (lossless + lossy VP8) decoders need, plus BMP and GIF when the transcoder's image
// input uses Wuffs (below). The base module is limited to its core, interfaces and pixel conversion sub-modules (no floatconv/intconv/utf8/magic).
#define WUFFS_CONFIG__MODULES
#define WUFFS_CONFIG__MODULE__BASE__CORE
#define WUFFS_CONFIG__MODULE__BASE__INTERFACES
#define WUFFS_CONFIG__MODULE__BASE__PIXCONV
#define WUFFS_CONFIG__MODULE__ADLER32
#define WUFFS_CONFIG__MODULE__CRC32
#define WUFFS_CONFIG__MODULE__DEFLATE
#define WUFFS_CONFIG__MODULE__ZLIB
#define WUFFS_CONFIG__MODULE__PNG
#define WUFFS_CONFIG__MODULE__JPEG
#define WUFFS_CONFIG__MODULE__TARGA
#define WUFFS_CONFIG__MODULE__QOI
// BMP and GIF: only the transcoder's image input reads them (the encoder's loader doesn't), so only with BASISD_SUPPORT_IMAGE_DECODER_WUFFS
// (CMake defines it for every translation unit of the target, like BASISU_SUPPORT_WEBP).
#if defined(BASISD_SUPPORT_IMAGE_DECODER_WUFFS) && BASISD_SUPPORT_IMAGE_DECODER_WUFFS
#define WUFFS_CONFIG__MODULE__BMP
#define WUFFS_CONFIG__MODULE__GIF
#define WUFFS_CONFIG__MODULE__LZW	// GIF's LZW decoder
#endif
// WebP is optional: BASISU_SUPPORT_WEBP, default 1 (the same default as basisu_enc.h).
#ifndef BASISU_SUPPORT_WEBP
#define BASISU_SUPPORT_WEBP 1
#endif
#if BASISU_SUPPORT_WEBP
#define WUFFS_CONFIG__MODULE__VP8
#define WUFFS_CONFIG__MODULE__WEBP
#endif

// We only ever ask for 8-bit RGBA: compile out every other destination pixel format's swizzlers.
#define WUFFS_CONFIG__DST_PIXEL_FORMAT__ENABLE_ALLOWLIST
#define WUFFS_CONFIG__DST_PIXEL_FORMAT__ALLOW_RGBA_NONPREMUL

// No SIMD in Wuffs: portable scalar code only, on every compiler/arch. This also removes Wuffs' cpuid and
// __attribute__((target)) dispatch and its MSVC "/arch:AVX2" #pragma message.
#define WUFFS_CONFIG__AVOID_CPU_ARCH
