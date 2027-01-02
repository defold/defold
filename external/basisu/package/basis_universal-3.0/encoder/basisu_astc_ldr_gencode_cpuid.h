// File: basisu_astc_ldr_gencode_cpuid.h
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
// Kept in its own translation unit so basisu_astc_ldr_gencode.cpp never invokes CPUID/XGETBV directly.
#pragma once

#include <stdint.h>

namespace basisu
{
namespace astcg
{
	struct cpu_caps
	{
		bool m_has_sse41  = false;
		bool m_has_avx2   = false;
		bool m_has_popcnt = false;
		bool m_has_neon   = false;
	};

	// Raw x86/x64 CPUID + XCR0 register snapshot for pure bit-evaluation (enables deterministic unit testing).
	struct x86_cpuid_raw
	{
		uint32_t m_max_basic_leaf = 0;
		uint32_t m_leaf1_ecx      = 0;
		uint32_t m_leaf1_edx      = 0;
		uint32_t m_leaf7_ebx      = 0;
		uint32_t m_max_ext_leaf   = 0;
		uint32_t m_ext1_ecx       = 0;
		uint64_t m_xcr0           = 0;
	};

	// Pure evaluator mapping raw x86 CPUID + XCR0 registers to cpu_caps.
	// Gates m_has_avx2 on the full x86-64-v3 / MSVC /arch:AVX2 envelope (SSE..SSE4.2, POPCNT, MOVBE, FMA,
	// OSXSAVE, AVX, F16C, BMI1, AVX2, BMI2, LZCNT, and XCR0 XMM+YMM state).
	void eval_x86_cpu_caps(const x86_cpuid_raw& raw, cpu_caps& out_caps);

	// Queries runtime CPU capabilities (CPUID + OSXSAVE + XGETBV on x86/x64, compile-time mandatory AArch64 NEON,
	// WASM SIMD on Emscripten, false everywhere else). Pure read-only probe with zero encoder dependencies.
	void detect_cpu_caps(cpu_caps& out_caps);

} // namespace astcg
} // namespace basisu
