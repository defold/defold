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

#include "texc_resize.h"
#include <dlib/simd/simd_128.h>
#if DM_SIMD_X86_ISA == 256
#include <dlib/simd/simd_256.h>
#elif DM_SIMD_X86_ISA == 512
#include <dlib/simd/simd_512.h>
#endif

namespace dmTexc
{
#if DM_SIMD_X86_ISA == 3
    namespace SSE3
#elif DM_SIMD_X86_ISA == 42
    namespace SSE42
#elif DM_SIMD_X86_ISA == 256
    namespace AVX2
#elif DM_SIMD_X86_ISA == 512
    namespace AVX512
#elif defined(DM_SIMD_NEON)
    namespace NEON
#else
#error SIMD resizing requires a compiled texc SIMD backend
#endif
    {
        static void ConvertRow(const uint8_t* source, float* destination, uint32_t width)
        {
            dsimd_float4_t scale = Simd128Splat(1.0f / 255.0f);
            uint32_t       x = 0;
            for (; x + 4 <= width; x += 4)
            {
                dsimd_byte16_t  pixels = Simd128LoadBytes(source + x * 4);
                dsimd_ushort8_t low = Simd128WidenBytesLow(pixels);
                dsimd_ushort8_t high = Simd128WidenBytesHigh(pixels);
                Simd128Store(destination + x * 4, Simd128Mul(Simd128ConvertUintToFloat(Simd128WidenU16Low(low)), scale));
                Simd128Store(destination + x * 4 + 4, Simd128Mul(Simd128ConvertUintToFloat(Simd128WidenU16High(low)), scale));
                Simd128Store(destination + x * 4 + 8, Simd128Mul(Simd128ConvertUintToFloat(Simd128WidenU16Low(high)), scale));
                Simd128Store(destination + x * 4 + 12, Simd128Mul(Simd128ConvertUintToFloat(Simd128WidenU16High(high)), scale));
            }
            for (; x < width; ++x)
            {
                const uint8_t* pixel = source + x * 4;
                Simd128Store(destination + x * 4, Simd128Mul(Simd128Make(pixel[0], pixel[1], pixel[2], pixel[3]), scale));
            }
        }

        static void FilterHorizontal(const float* source, float* destination, uint32_t width, const ResizeAxis* axis)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                const ResizeSpan* span = &axis->m_Spans[x];
                dsimd_float4_t    sum = Simd128Splat(0.0f);
                for (uint32_t i = 0; i < span->m_Count; ++i)
                {
                    const ResizeTap* tap = &axis->m_Taps[span->m_Offset + i];
                    sum = Simd128MulAdd(Simd128Load(source + tap->m_Pixel * 4), Simd128Splat(tap->m_Weight), sum);
                }
                Simd128Store(destination + x * 4, sum);
            }
        }

        static dsimd_uint4_t Quantize(dsimd_float4_t value)
        {
            value = Simd128Min(Simd128Max(value, Simd128Splat(0.0f)), Simd128Splat(1.0f));
            value = Simd128MulAdd(value, Simd128Splat(255.0f), Simd128Splat(0.5f));
            // Integer sign bits are clear after clamping. The store/load is a bit cast
            // through the C API and optimizes to registers in the SIMD backends.
            uint32_t words[4];
            Simd128StoreInt(words, Simd128TruncateToInt(value));
            return Simd128LoadUint(words);
        }

        static void StoreRow(const float* source, uint8_t* destination, uint32_t width)
        {
            uint32_t x = 0;
            for (; x + 4 <= width; x += 4)
            {
                dsimd_uint4_t a = Quantize(Simd128Load(source + x * 4));
                dsimd_uint4_t b = Quantize(Simd128Load(source + x * 4 + 4));
                dsimd_uint4_t c = Quantize(Simd128Load(source + x * 4 + 8));
                dsimd_uint4_t d = Quantize(Simd128Load(source + x * 4 + 12));
                Simd128StoreBytes(destination + x * 4, Simd128PackBytes(Simd128PackU16(a, b), Simd128PackU16(c, d)));
            }
            for (; x < width; ++x)
            {
                uint32_t words[4];
                Simd128StoreUint(words, Quantize(Simd128Load(source + x * 4)));
                for (uint32_t c = 0; c < 4; ++c)
                    destination[x * 4 + c] = (uint8_t)words[c];
            }
        }

        static void AccumulateRow(const float* source, float* destination, size_t count, float weight, bool add)
        {
            dsimd_float4_t scale = Simd128Splat(weight);
#if DM_SIMD_X86_ISA == 512
            dsimd_float16_t vector_scale = Simd512Splat(weight);
#elif DM_SIMD_X86_ISA == 256
            dsimd_float8_t vector_scale = Simd256Splat(weight);
#endif
            size_t i = 0;
            if (add)
            {
#if DM_SIMD_X86_ISA == 512
                for (; i + 16 <= count; i += 16)
                {
                    Simd512Store(destination + i, Simd512Add(Simd512Mul(Simd512Load(source + i), vector_scale), Simd512Load(destination + i)));
                }

#elif DM_SIMD_X86_ISA == 256
                for (; i + 8 <= count; i += 8)
                {
                    Simd256Store(destination + i, Simd256Add(Simd256Mul(Simd256Load(source + i), vector_scale), Simd256Load(destination + i)));
                }

#endif
                for (; i < count; i += 4)
                {
                    Simd128Store(destination + i, Simd128MulAdd(Simd128Load(source + i), scale, Simd128Load(destination + i)));
                }
            }
            else
            {
#if DM_SIMD_X86_ISA == 512
                for (; i + 16 <= count; i += 16)
                {
                    Simd512Store(destination + i, Simd512Mul(Simd512Load(source + i), vector_scale));
                }

#elif DM_SIMD_X86_ISA == 256
                for (; i + 8 <= count; i += 8)
                {
                    Simd256Store(destination + i, Simd256Mul(Simd256Load(source + i), vector_scale));
                }

#endif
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
