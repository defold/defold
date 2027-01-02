// basisu_wuffs.cpp
// Compiles Google's Wuffs (https://github.com/google/wuffs, 3rdparty/wuffs/wuffs-v0.4.c), the single implementation shared by basisu's
// LDR image loader (encoder/basisu_enc.cpp) and the transcoder's optional image input (transcoder/basisu_image_transcoder.inl,
// BASISD_SUPPORT_IMAGE_DECODER_WUFFS). Self-contained: it needs no encoder or transcoder headers, so a transcoder-only app can
// compile it next to basisu_transcoder.cpp.
// wuffs-v0.4.c is not an upstream release: it's release/c/wuffs-v0.4.c regenerated from upstream 4be865da with google/wuffs PR #208
// ("std/deflate: accept an empty H-D table", not yet merged upstream) applied; version label "0.4.0-alpha.12.viewer-pr208". Re-vendor
// a release once the PR lands upstream. Local 1-line UBSan fix in wuffs_private_impl__swizzle_transparent_black_src (guard memset with if (n)
// to avoid UB memset(NULL, 0, 0) when dst_len/n == 0).
// Wuffs: Copyright 2017 The Wuffs Authors. Dual-licensed Apache-2.0 OR MIT; basis_universal uses it under the Apache License,
// Version 2.0 (LICENSES/Apache-2.0.txt, .reuse/dep5).
// Wuffs' C code is generated, so its warnings are silenced here, in this translation unit only.
#include "basisu_wuffs_config.h"
#define WUFFS_IMPLEMENTATION

#if defined(_MSC_VER) && !defined(__clang__)
#pragma warning(push, 0)
#elif defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#if defined(__clang__)
#pragma clang diagnostic ignored "-Weverything"
#else
#pragma GCC diagnostic ignored "-Wpragmas"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wtype-limits"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wclass-memaccess"
#pragma GCC diagnostic ignored "-Wcast-function-type"
#endif
#endif

#include "wuffs-v0.4.c"

#if defined(_MSC_VER) && !defined(__clang__)
#pragma warning(pop)
#elif defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
