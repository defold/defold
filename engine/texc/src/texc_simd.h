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

#ifndef DM_TEXC_SIMD_H
#define DM_TEXC_SIMD_H

#include <dlib/simd/simd.h>
#include <stddef.h>

namespace dmTexc
{
    // Each table lists compiled backends in descending order, ending with scalar.
    template <typename T, size_t N>
    static const T& SelectSimdKernels(const T (& kernels)[N])
    {
        const dsimd_version_t version = SimdGetVersion();
        const bool x86 = (version >= DSIMD_VERSION_SSE2 && version <= DSIMD_VERSION_SSE42) || version >= DSIMD_VERSION_AVX2;
        for (size_t i = 0; i + 1 < N; ++i)
        {
            const dsimd_version_t candidate = kernels[i].m_Version;
            if (candidate == version || (x86 && candidate != DSIMD_VERSION_NEON && candidate < version))
            {
                return kernels[i];
            }
        }

        return kernels[N - 1];
    }

} // namespace dmTexc

#endif // DM_TEXC_SIMD_H
