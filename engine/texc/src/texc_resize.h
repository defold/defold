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

#ifndef DM_TEXC_RESIZE_H
#define DM_TEXC_RESIZE_H

#include <stddef.h>
#include <stdint.h>

namespace dmTexc
{
    // Match the dimension range accepted by the BasisU resampler.
    static const uint32_t MAX_RESIZE_DIMENSION = 16384;

    // Caller owns non-overlapping RGBA8 buffers. Returns false for invalid dimensions or allocation failure.
    bool ResizeRGBA8(const uint8_t* source, uint32_t source_width, uint32_t source_height, uint8_t* destination, uint32_t width, uint32_t height);

    struct ResizeTap
    {
        float    m_Weight;
        uint32_t m_Pixel;
    };

    struct ResizeSpan
    {
        uint32_t m_Offset;
        uint32_t m_Count;
    };

    struct ResizeAxis
    {
        ResizeSpan* m_Spans;
        ResizeTap*  m_Taps;
        uint32_t    m_TapCount;
        uint32_t    m_CacheRows;
    };

    // Backend callbacks process complete rows. SIMD registers never cross object-file boundaries.
    struct ResizeKernels
    {
        void (*m_ConvertRow)(const uint8_t*, float*, uint32_t);
        void (*m_FilterHorizontal)(const float*, float*, uint32_t, const ResizeAxis*);
        void (*m_AccumulateRow)(const float*, float*, size_t, float, bool);
        void (*m_StoreRow)(const float*, uint8_t*, uint32_t);
    };

    // Owns coefficients and scratch storage; callers own non-overlapping input/output RGBA8 buffers.
    // Returns false for invalid dimensions or allocation failure.
    bool ResizeRGBA8WithKernels(const uint8_t*, uint32_t, uint32_t, uint8_t*, uint32_t, uint32_t, const ResizeKernels*);

    typedef bool (*ResizeRGBA8Fn)(const uint8_t*, uint32_t, uint32_t, uint8_t*, uint32_t, uint32_t);

    namespace Scalar
    {
        bool ResizeRGBA8(const uint8_t*, uint32_t, uint32_t, uint8_t*, uint32_t, uint32_t);
    }
    namespace SSE3
    {
        bool ResizeRGBA8(const uint8_t*, uint32_t, uint32_t, uint8_t*, uint32_t, uint32_t);
    }
    namespace SSE42
    {
        bool ResizeRGBA8(const uint8_t*, uint32_t, uint32_t, uint8_t*, uint32_t, uint32_t);
    }
    namespace AVX2
    {
        bool ResizeRGBA8(const uint8_t*, uint32_t, uint32_t, uint8_t*, uint32_t, uint32_t);
    }
    namespace AVX512
    {
        bool ResizeRGBA8(const uint8_t*, uint32_t, uint32_t, uint8_t*, uint32_t, uint32_t);
    }
    namespace NEON
    {
        bool ResizeRGBA8(const uint8_t*, uint32_t, uint32_t, uint8_t*, uint32_t, uint32_t);
    }
} // namespace dmTexc

#endif // DM_TEXC_RESIZE_H
