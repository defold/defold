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
#include <string.h>

namespace dmTexc
{
#if defined(DM_TEXC_TEST_REFERENCE)
    namespace Reference
#else
    namespace Scalar
#endif
    {
        static void ConvertRow(const uint8_t* source, float* destination, uint32_t width)
        {
            for (size_t i = 0; i < (size_t)width * 4; ++i)
            {
                destination[i] = source[i] * (1.0f / 255.0f);
            }
        }

        static void FilterHorizontal(const float* source, float* destination, uint32_t width, const ResizeAxis* axis)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                const ResizeSpan* span = &axis->m_Spans[x];
                float             sum[4] = { 0, 0, 0, 0 };
                for (uint32_t i = 0; i < span->m_Count; ++i)
                {
                    const ResizeTap* tap = &axis->m_Taps[span->m_Offset + i];
                    for (uint32_t c = 0; c < 4; ++c)
                    {
                        sum[c] += source[(size_t)tap->m_Pixel * 4 + c] * tap->m_Weight;
                    }
                }

                memcpy(destination + (size_t)x * 4, sum, sizeof(sum));
            }
        }

        static void AccumulateRow(const float* source, float* destination, size_t count, float weight, bool add)
        {
            if (add)
            {
                for (size_t i = 0; i < count; ++i)
                {
                    destination[i] += source[i] * weight;
                }
            }
            else
            {
                for (size_t i = 0; i < count; ++i)
                {
                    destination[i] = source[i] * weight;
                }
            }
        }

        static void StoreRow(const float* source, uint8_t* destination, uint32_t width)
        {
            for (size_t i = 0; i < (size_t)width * 4; ++i)
            {
                float value = source[i];
                value = value < 0.0f ? 0.0f : value;
                value = value > 1.0f ? 1.0f : value;
                destination[i] = (uint8_t)(value * 255.0f + 0.5f);
            }
        }

        bool ResizeRGBA8(const uint8_t* source, uint32_t source_width, uint32_t source_height, uint8_t* destination, uint32_t width, uint32_t height)
        {
            static const ResizeKernels kernels = { ConvertRow, FilterHorizontal, AccumulateRow, StoreRow };
            return ResizeRGBA8WithKernels(source, source_width, source_height, destination, width, height, &kernels);
        }

    }
} // namespace dmTexc
