// File: basisu_astc_ldr_gencode_cpuid.cpp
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
// Isolated runtime CPU feature detection for astcg SIMD kernel selection.
#include "basisu_astc_ldr_gencode_cpuid.h"
#include "basisu_astc_ldr_gencode_simd.h"

#if defined(_MSC_VER) && (defined(_M_IX86) || (defined(_M_X64) && !defined(_M_ARM64EC)))
#include <intrin.h>
#include <immintrin.h>
#endif

namespace basisu
{
namespace astcg
{
#if (defined(__i386__) || defined(__x86_64__) || defined(_M_IX86) || defined(_M_X64)) && !defined(_M_ARM64EC) && !defined(__EMSCRIPTEN__) && !defined(__wasm__)
	static void query_cpuid(uint32_t leaf, uint32_t subleaf, uint32_t out_regs[4])
	{
#if defined(_MSC_VER)
		int regs[4] = { 0, 0, 0, 0 };
		__cpuidex(regs, (int)leaf, (int)subleaf);
		out_regs[0] = (uint32_t)regs[0];
		out_regs[1] = (uint32_t)regs[1];
		out_regs[2] = (uint32_t)regs[2];
		out_regs[3] = (uint32_t)regs[3];
#else
		uint32_t eax = leaf, ebx = 0, ecx = subleaf, edx = 0;
#if defined(__PIC__) && defined(__i386__)
		__asm__ volatile(
			"movl %%ebx, %%edi;"
			"cpuid;"
			"xchgl %%ebx, %%edi;"
			: "=D"(ebx), "+a"(eax), "+c"(ecx), "=d"(edx));
#else
		__asm__ volatile("cpuid" : "=b"(ebx), "+a"(eax), "+c"(ecx), "=d"(edx));
#endif
		out_regs[0] = eax;
		out_regs[1] = ebx;
		out_regs[2] = ecx;
		out_regs[3] = edx;
#endif
	}

#if BASISU_ASTCG_HAS_AVX2
	static uint64_t query_xgetbv0()
	{
#if defined(_MSC_VER)
		return (uint64_t)_xgetbv(0);
#else
		uint32_t eax = 0, edx = 0;
		__asm__ volatile("xgetbv" : "=a"(eax), "=d"(edx) : "c"(0));
		return ((uint64_t)edx << 32) | (uint64_t)eax;
#endif
	}
#endif
#endif

	void eval_x86_cpu_caps(const x86_cpuid_raw& raw, cpu_caps& out_caps)
	{
		out_caps.m_has_sse41  = false;
		out_caps.m_has_avx2   = false;
		out_caps.m_has_popcnt = false;
		out_caps.m_has_neon   = false;

		if (raw.m_max_basic_leaf < 1u)
			return;

		const uint32_t ecx1 = raw.m_leaf1_ecx;
		const uint32_t edx1 = raw.m_leaf1_edx;

		const bool has_sse     = (edx1 & (1u << 25)) != 0u;
		const bool has_sse2    = (edx1 & (1u << 26)) != 0u;
		const bool has_sse3    = (ecx1 & (1u << 0))  != 0u;
		const bool has_ssse3   = (ecx1 & (1u << 9))  != 0u;
		const bool has_sse41   = (ecx1 & (1u << 19)) != 0u;
		const bool has_sse42   = (ecx1 & (1u << 20)) != 0u;
		const bool has_movbe   = (ecx1 & (1u << 22)) != 0u;
		const bool has_popcnt  = (ecx1 & (1u << 23)) != 0u;
		const bool has_fma     = (ecx1 & (1u << 12)) != 0u;
		const bool has_osxsave = (ecx1 & (1u << 27)) != 0u;
		const bool has_avx     = (ecx1 & (1u << 28)) != 0u;
		const bool has_f16c    = (ecx1 & (1u << 29)) != 0u;

		out_caps.m_has_sse41  = has_sse && has_sse2 && has_sse3 && has_ssse3 && has_sse41;
		out_caps.m_has_popcnt = has_popcnt;

		const bool has_leaf7 = (raw.m_max_basic_leaf >= 7u);
		const bool has_bmi1  = has_leaf7 && ((raw.m_leaf7_ebx & (1u << 3)) != 0u);
		const bool has_avx2  = has_leaf7 && ((raw.m_leaf7_ebx & (1u << 5)) != 0u);
		const bool has_bmi2  = has_leaf7 && ((raw.m_leaf7_ebx & (1u << 8)) != 0u);

		const bool has_lzcnt = (raw.m_max_ext_leaf >= 0x80000001u) && ((raw.m_ext1_ecx & (1u << 5)) != 0u);
		const bool os_avx    = has_osxsave && ((raw.m_xcr0 & 0x6ULL) == 0x6ULL);

		// Gate AVX2 on the complete x86-64-v3 / MSVC /arch:AVX2 envelope (all present on every real AVX2 CPU,
		// preventing #UD crashes on BMI1/BMI2/MOVBE/F16C/FMA and silent LZCNT->BSR / TZCNT->BSF misexecution
		// on custom-masked VMs or hypervisors).
		out_caps.m_has_avx2 =
			out_caps.m_has_sse41 && has_sse42 && has_popcnt &&
			has_movbe && has_fma && has_f16c &&
			has_avx && has_avx2 && has_bmi1 && has_bmi2 && has_lzcnt &&
			os_avx;
	}

	void detect_cpu_caps(cpu_caps& out_caps)
	{
		out_caps.m_has_sse41  = false;
		out_caps.m_has_avx2   = false;
		out_caps.m_has_popcnt = false;
		out_caps.m_has_neon   = false;

#if defined(__EMSCRIPTEN__)
	#if BASISU_ASTCG_HAS_SSE41
		// Emscripten WASM SIMD translates SSE4.1 intrinsics to WASM SIMD128.
		out_caps.m_has_sse41 = true;
	#endif
#elif (defined(__i386__) || defined(__x86_64__) || defined(_M_IX86) || defined(_M_X64)) && !defined(_M_ARM64EC) && !defined(__wasm__)
		x86_cpuid_raw raw;
		uint32_t regs[4] = { 0, 0, 0, 0 };

		query_cpuid(0u, 0u, regs);
		raw.m_max_basic_leaf = regs[0];

		if (raw.m_max_basic_leaf >= 1u)
		{
			query_cpuid(1u, 0u, regs);
			raw.m_leaf1_ecx = regs[2];
			raw.m_leaf1_edx = regs[3];
		}

		if (raw.m_max_basic_leaf >= 7u)
		{
			query_cpuid(7u, 0u, regs);
			raw.m_leaf7_ebx = regs[1];
		}

		query_cpuid(0x80000000u, 0u, regs);
		raw.m_max_ext_leaf = regs[0];
		if (raw.m_max_ext_leaf >= 0x80000001u)
		{
			query_cpuid(0x80000001u, 0u, regs);
			raw.m_ext1_ecx = regs[2];
		}

	#if BASISU_ASTCG_HAS_AVX2
		const bool has_osxsave = (raw.m_max_basic_leaf >= 1u) && ((raw.m_leaf1_ecx & (1u << 27)) != 0u);
		if (has_osxsave)
			raw.m_xcr0 = query_xgetbv0();
	#endif

		eval_x86_cpu_caps(raw, out_caps);
	#if !BASISU_ASTCG_HAS_AVX2
		out_caps.m_has_avx2 = false;
	#endif
#elif BASISU_ASTCG_HAS_NEON
		// Advanced SIMD (NEON) is mandatory on AArch64 (ARMv8-A baseline).
		out_caps.m_has_neon = true;
#endif
	}

} // namespace astcg
} // namespace basisu
