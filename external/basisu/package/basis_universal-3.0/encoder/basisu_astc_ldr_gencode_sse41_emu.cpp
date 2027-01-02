// File: basisu_astc_ldr_gencode_sse41_emu.cpp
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
// Dedicated portable scalar translation unit that compiles ALL 19 astcg 4-wide SSE4.1
// kernels (Batch S1 + S2 + S3) via the clean-room scalar emulation layer (basisu_sse41_emu.h).
//
// Compiled unconditionally on ALL platforms & architectures (x86, x64, ARM64, RISC-V, WASM,
// MSVC, GCC, Clang, -DBASISU_SSE=OFF) and NEVER includes <smmintrin.h> or <intrin.h>.
// Exports ONLY the 19 basisu::astcg::simd::scalar_emu_* entry points (zero exported _mm_* symbols,
// zero COMDAT / LTO / LTCG / ODR collisions), guaranteeing 0-ULP / 0-byte identity between
// scalar (-no_simd / -DBASISU_SSE=OFF) and hardware SSE4.1 / WASM SIMD128.

#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>

#include "basisu_astc_ldr_gencode_simd.h"
#include "basisu_sse41_emu.h"

namespace basisu
{
namespace astcg
{
namespace simd
{
	// Internal-linkage scalar edge-case fallbacks & tiny helpers (compiled before macro map).
	#include "basisu_astc_ldr_gencode_simd_helpers.inl"

	// Scoped macro remap -> compile verbatim 19 SSE4.1 kernels -> immediately undef all macros.
	#include "basisu_sse41_emu_map_begin.inl"
	#define ASTCG_SSE41_FN_ATTR ASTCG_SIMD_NOINLINE
	#define ASTCG_SSE41_FN(name) scalar_emu_##name
	#include "basisu_astc_ldr_gencode_sse41_kernels.inl"
	#undef ASTCG_SSE41_FN
	#undef ASTCG_SSE41_FN_ATTR
	#include "basisu_sse41_emu_map_end.inl"

} // namespace simd
} // namespace astcg
} // namespace basisu
