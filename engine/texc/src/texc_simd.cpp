// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

#include "texc_private.h"
#include <stdio.h>

namespace dmTexc
{
    // Keep a single list of backends in descending priority. A standalone resize
    // consumer must not reference the texture compiler's other operations.
#if defined(DM_TEXC_RESIZE_ONLY)
#define TEXC_KERNELS(version, isa) { version, 0, isa::ResizeRGBA8, 0, 0 }
#else
#define TEXC_KERNELS(version, isa) { version, isa::PreMultiplyAlpha, isa::ResizeRGBA8, isa::ConvertPreview, isa::ResizeRGBA32FPixels }
#endif

    static const SimdKernels* GetSimdKernels(dsimd_version_t version)
    {
        static const SimdKernels kernels[] = {
#if defined(DM_TEXC_HAS_AVX512)
            TEXC_KERNELS(DSIMD_VERSION_AVX512, AVX512),
#endif
#if defined(DM_TEXC_HAS_AVX2)
            TEXC_KERNELS(DSIMD_VERSION_AVX2, AVX2),
#endif
#if defined(DM_TEXC_HAS_SSE42)
            TEXC_KERNELS(DSIMD_VERSION_SSE42, SSE42),
#endif
#if defined(DM_TEXC_HAS_SSE3)
            TEXC_KERNELS(DSIMD_VERSION_SSE3, SSE3),
#endif
#if defined(DM_TEXC_HAS_NEON)
            TEXC_KERNELS(DSIMD_VERSION_NEON, NEON),
#endif
            TEXC_KERNELS(DSIMD_VERSION_SCALAR, Scalar)
        };
        const bool x86 = (version >= DSIMD_VERSION_SSE2 && version <= DSIMD_VERSION_SSE42) || version >= DSIMD_VERSION_AVX2;
        for (size_t i = 0; i + 1 < DM_ARRAY_SIZE(kernels); ++i)
        {
            const dsimd_version_t candidate = kernels[i].m_Version;
            if (candidate == version || (x86 && candidate != DSIMD_VERSION_NEON && candidate < version))
            {
                return &kernels[i];
            }
        }

        return &kernels[DM_ARRAY_SIZE(kernels) - 1];
    }

#undef TEXC_KERNELS

#if defined(DM_TEXC_RESIZE_ONLY)
    ResizeRGBA8Fn GetResizeRGBA8Fn(dsimd_version_t version)
    {
        return GetSimdKernels(version)->m_Resize;
    }

#else
    const SimdKernels* GetTexcKernels()
    {
        const SimdKernels* kernels = GetSimdKernels(SimdGetVersion());
        // dmLog may not be initialized during library loading.
        fprintf(stderr, "INFO:TEXC: Selected %s\n", SimdGetVersionName(kernels->m_Version));
        return kernels;
    }

#endif
} // namespace dmTexc
