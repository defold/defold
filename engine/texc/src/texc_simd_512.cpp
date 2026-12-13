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

#include "texc_resize_simd.h"
#include <dlib/simd/simd_512.h>

namespace dmTexc
{
    namespace AVX512
    {
        static void AccumulateRow(const float* source, float* destination, size_t count, float weight, bool add)
        {
            dsimd_float16_t vector_scale = Simd512Splat(weight);
            dsimd_float4_t     scale = Simd128Splat(weight);
            const size_t lanes = sizeof(dsimd_float16_t) / sizeof(float);
            size_t i = 0;
            if (add)
            {
                for (; i + lanes <= count; i += lanes)
                {
                    Simd512Store(destination + i, Simd512Add(Simd512Mul(Simd512Load(source + i), vector_scale), Simd512Load(destination + i)));
                }

                for (; i < count; i += 4)
                {
                    Simd128Store(destination + i, Simd128MulAdd(Simd128Load(source + i), scale, Simd128Load(destination + i)));
                }
            }
            else
            {
                for (; i + lanes <= count; i += lanes)
                {
                    Simd512Store(destination + i, Simd512Mul(Simd512Load(source + i), vector_scale));
                }

                for (; i < count; i += 4)
                {
                    Simd128Store(destination + i, Simd128Mul(Simd128Load(source + i), scale));
                }
            }
        }

        bool ResizeRGBA8(const uint8_t* source, uint32_t source_width, uint32_t source_height, uint8_t* destination, uint32_t width, uint32_t height)
        {
            static const ResizeKernels kernels = { ConvertRow, FilterHorizontal, AccumulateRow, StoreRow };
            return ResizeRGBA8WithKernels(source, source_width, source_height, destination, width, height, &kernels);
        }

    }
} // namespace dmTexc
