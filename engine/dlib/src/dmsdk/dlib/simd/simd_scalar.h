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

#ifndef DM_SIMD_SCALAR_H
#define DM_SIMD_SCALAR_H
#include <stdint.h>
#include <string.h>

static inline dsimd_byte16_t SimdEqualBytes(dsimd_byte16_t a, dsimd_byte16_t b)
{
    dsimd_byte16_t result;
    unsigned i;
    for (i = 0; i < 16; ++i)
    {
        result.m[i] = a.m[i] == b.m[i] ? 255 : 0;
    }
    return result;
}
static inline dsimd_byte16_t SimdLessBytes(dsimd_byte16_t a, dsimd_byte16_t b)
{
    dsimd_byte16_t result;
    unsigned i;
    for (i = 0; i < 16; ++i)
    {
        result.m[i] = a.m[i] < b.m[i] ? 255 : 0;
    }
    return result;
}
static inline unsigned SimdFirstTrueByte(dsimd_byte16_t mask)
{
    unsigned i;
    for (i = 0; i < 16; ++i)
    {
        if (mask.m[i] & 128)
        {
            return i;
        }
    }
    return 16;
}

static inline void SimdLoadInterleavedU16x2(const void* source, dsimd_ushort8_t* a, dsimd_ushort8_t* b)
{
    uint16_t words[16];
    unsigned i;
    memcpy(words, source, sizeof(words));
    for (i = 0; i < 8; ++i)
    {
        a->m[i] = words[2 * i];
        b->m[i] = words[2 * i + 1];
    }
}
static inline void SimdLoadInterleavedBytes4(const void* source, dsimd_byte16_t* a, dsimd_byte16_t* b, dsimd_byte16_t* c, dsimd_byte16_t* d)
{
    const uint8_t* bytes = (const uint8_t*)source;
    dsimd_byte16_t av, bv, cv, dv;
    unsigned       i;
    for (i = 0; i < 16; ++i)
    {
        av.m[i] = bytes[4 * i];
        bv.m[i] = bytes[4 * i + 1];
        cv.m[i] = bytes[4 * i + 2];
        dv.m[i] = bytes[4 * i + 3];
    }
    *a = av;
    *b = bv;
    *c = cv;
    *d = dv;
}
static inline void SimdStoreInterleavedBytes4(void* destination, dsimd_byte16_t a, dsimd_byte16_t b, dsimd_byte16_t c, dsimd_byte16_t d)
{
    uint8_t* bytes = (uint8_t*)destination;
    unsigned i;
    for (i = 0; i < 16; ++i)
    {
        bytes[4 * i] = a.m[i];
        bytes[4 * i + 1] = b.m[i];
        bytes[4 * i + 2] = c.m[i];
        bytes[4 * i + 3] = d.m[i];
    }
}

static inline dsimd_uint4_t SimdAddUint(dsimd_uint4_t a, dsimd_uint4_t b)
{
    dsimd_uint4_t r;
    unsigned      i;
    for (i = 0; i < 4; ++i)
        r.m[i] = a.m[i] + b.m[i];
    return r;
}
static inline dsimd_uint4_t SimdSubUint(dsimd_uint4_t a, dsimd_uint4_t b)
{
    dsimd_uint4_t r;
    unsigned      i;
    for (i = 0; i < 4; ++i)
        r.m[i] = a.m[i] - b.m[i];
    return r;
}
static inline dsimd_uint4_t SimdMulUint(dsimd_uint4_t a, dsimd_uint4_t b)
{
    dsimd_uint4_t r;
    unsigned      i;
    for (i = 0; i < 4; ++i)
        r.m[i] = a.m[i] * b.m[i];
    return r;
}
static inline dsimd_uint4_t SimdAndUint(dsimd_uint4_t a, dsimd_uint4_t b)
{
    dsimd_uint4_t r;
    unsigned      i;
    for (i = 0; i < 4; ++i)
        r.m[i] = a.m[i] & b.m[i];
    return r;
}
static inline dsimd_uint4_t SimdOrUint(dsimd_uint4_t a, dsimd_uint4_t b)
{
    dsimd_uint4_t r;
    unsigned      i;
    for (i = 0; i < 4; ++i)
        r.m[i] = a.m[i] | b.m[i];
    return r;
}
static inline dsimd_uint4_t SimdXorUint(dsimd_uint4_t a, dsimd_uint4_t b)
{
    dsimd_uint4_t r;
    unsigned      i;
    for (i = 0; i < 4; ++i)
        r.m[i] = a.m[i] ^ b.m[i];
    return r;
}
static inline dsimd_uint4_t SimdEqualUint(dsimd_uint4_t a, dsimd_uint4_t b)
{
    dsimd_uint4_t r;
    unsigned      i;
    for (i = 0; i < 4; ++i)
        r.m[i] = a.m[i] == b.m[i] ? UINT32_MAX : 0;
    return r;
}
static inline dsimd_uint4_t SimdLessUint(dsimd_uint4_t a, dsimd_uint4_t b)
{
    dsimd_uint4_t r;
    unsigned      i;
    for (i = 0; i < 4; ++i)
        r.m[i] = a.m[i] < b.m[i] ? UINT32_MAX : 0;
    return r;
}
static inline dsimd_uint4_t SimdSelectUint(dsimd_uint4_t mask, dsimd_uint4_t yes, dsimd_uint4_t no)
{
    dsimd_uint4_t r;
    unsigned      i;
    for (i = 0; i < 4; ++i)
        r.m[i] = (mask.m[i] & yes.m[i]) | (~mask.m[i] & no.m[i]);
    return r;
}
static inline dsimd_uint4_t SimdShiftLeftUint(dsimd_uint4_t value, unsigned count)
{
    dsimd_uint4_t r;
    unsigned      i;
    for (i = 0; i < 4; ++i)
        r.m[i] = count < 32 ? value.m[i] << count : 0;
    return r;
}
static inline dsimd_uint4_t SimdShiftRightUint(dsimd_uint4_t value, unsigned count)
{
    dsimd_uint4_t r;
    unsigned      i;
    for (i = 0; i < 4; ++i)
        r.m[i] = count < 32 ? value.m[i] >> count : 0;
    return r;
}
static inline dsimd_uint4_t SimdShiftRightUintEach(dsimd_uint4_t value, dsimd_uint4_t counts)
{
    dsimd_uint4_t r;
    unsigned      i;
    for (i = 0; i < 4; ++i)
        r.m[i] = counts.m[i] < 32 ? value.m[i] >> counts.m[i] : 0;
    return r;
}
static inline dsimd_uint4_t SimdEqual(dsimd_float4_t a, dsimd_float4_t b)
{
    dsimd_uint4_t r;
    unsigned      i;
    for (i = 0; i < 4; ++i)
        r.m[i] = a.m[i] == b.m[i] ? UINT32_MAX : 0;
    return r;
}
static inline dsimd_uint4_t SimdLess(dsimd_float4_t a, dsimd_float4_t b)
{
    dsimd_uint4_t r;
    unsigned      i;
    for (i = 0; i < 4; ++i)
        r.m[i] = a.m[i] < b.m[i] ? UINT32_MAX : 0;
    return r;
}
static inline unsigned SimdMaskBits(dsimd_uint4_t mask)
{
    return (mask.m[0] >> 31) | ((mask.m[1] >> 31) << 1) | ((mask.m[2] >> 31) << 2) | ((mask.m[3] >> 31) << 3);
}
static inline dsimd_int4_t SimdTruncateToInt(dsimd_float4_t value)
{
    dsimd_int4_t r;
    unsigned     i;
    for (i = 0; i < 4; ++i)
        r.m[i] = (int32_t)value.m[i];
    return r;
}
static inline dsimd_float4_t SimdConvertIntToFloat(dsimd_int4_t value)
{
    dsimd_float4_t r;
    unsigned       i;
    for (i = 0; i < 4; ++i)
        r.m[i] = (float)value.m[i];
    return r;
}
static inline dsimd_ushort8_t SimdAddU16(dsimd_ushort8_t a, dsimd_ushort8_t b)
{
    dsimd_ushort8_t r;
    unsigned        i;
    for (i = 0; i < 8; ++i)
        r.m[i] = (uint16_t)((uint32_t)a.m[i] + b.m[i]);
    return r;
}
static inline dsimd_ushort8_t SimdSubU16(dsimd_ushort8_t a, dsimd_ushort8_t b)
{
    dsimd_ushort8_t r;
    unsigned        i;
    for (i = 0; i < 8; ++i)
        r.m[i] = (uint16_t)((uint32_t)a.m[i] - b.m[i]);
    return r;
}
static inline dsimd_ushort8_t SimdAndU16(dsimd_ushort8_t a, dsimd_ushort8_t b)
{
    dsimd_ushort8_t result;
    unsigned        i;
    for (i = 0; i < 8; ++i)
        result.m[i] = a.m[i] & b.m[i];
    return result;
}
static inline dsimd_ushort8_t SimdOrU16(dsimd_ushort8_t a, dsimd_ushort8_t b)
{
    dsimd_ushort8_t result;
    unsigned        i;
    for (i = 0; i < 8; ++i)
        result.m[i] = a.m[i] | b.m[i];
    return result;
}
static inline dsimd_ushort8_t SimdMulU16(dsimd_ushort8_t a, dsimd_ushort8_t b)
{
    dsimd_ushort8_t r;
    unsigned        i;
    for (i = 0; i < 8; ++i)
        r.m[i] = (uint16_t)((uint32_t)a.m[i] * b.m[i]);
    return r;
}
static inline dsimd_ushort8_t SimdMulHighU16(dsimd_ushort8_t a, dsimd_ushort8_t b)
{
    dsimd_ushort8_t result;
    unsigned        i;
    for (i = 0; i < 8; ++i)
        result.m[i] = (uint16_t)(((uint32_t)a.m[i] * b.m[i]) >> 16);
    return result;
}
static inline dsimd_ushort8_t SimdShiftLeftU16(dsimd_ushort8_t value, unsigned count)
{
    dsimd_ushort8_t r;
    unsigned        i;
    for (i = 0; i < 8; ++i)
        r.m[i] = count < 16 ? (uint16_t)((uint32_t)value.m[i] << count) : 0;
    return r;
}
static inline dsimd_ushort8_t SimdShiftRightU16(dsimd_ushort8_t value, unsigned count)
{
    dsimd_ushort8_t r;
    unsigned        i;
    for (i = 0; i < 8; ++i)
        r.m[i] = count < 16 ? (uint16_t)((uint32_t)value.m[i] >> count) : 0;
    return r;
}
static inline dsimd_byte16_t SimdShuffleBytes(dsimd_byte16_t value, dsimd_byte16_t indices)
{
    dsimd_byte16_t r;
    unsigned       i;
    for (i = 0; i < 16; ++i)
        r.m[i] = indices.m[i] < 16 ? value.m[indices.m[i]] : 0;
    return r;
}
static inline dsimd_byte16_t SimdZipBytesLow(dsimd_byte16_t a, dsimd_byte16_t b)
{
    dsimd_byte16_t r;
    unsigned       i;
    for (i = 0; i < 8; ++i)
    {
        r.m[2 * i] = a.m[i + 0];
        r.m[2 * i + 1] = b.m[i + 0];
    }
    return r;
}
static inline dsimd_ushort8_t SimdWidenBytesLow(dsimd_byte16_t value)
{
    dsimd_ushort8_t r;
    unsigned        i;
    for (i = 0; i < 8; ++i)
        r.m[i] = value.m[i + 0];
    return r;
}
static inline dsimd_byte16_t SimdZipBytesHigh(dsimd_byte16_t a, dsimd_byte16_t b)
{
    dsimd_byte16_t r;
    unsigned       i;
    for (i = 0; i < 8; ++i)
    {
        r.m[2 * i] = a.m[i + 8];
        r.m[2 * i + 1] = b.m[i + 8];
    }
    return r;
}
static inline dsimd_ushort8_t SimdWidenBytesHigh(dsimd_byte16_t value)
{
    dsimd_ushort8_t r;
    unsigned        i;
    for (i = 0; i < 8; ++i)
        r.m[i] = value.m[i + 8];
    return r;
}
static inline dsimd_uint4_t SimdWidenU16Low(dsimd_ushort8_t value)
{
    dsimd_uint4_t r;
    unsigned      i;
    for (i = 0; i < 4; ++i)
        r.m[i] = value.m[i + 0];
    return r;
}
static inline dsimd_uint4_t SimdWidenU16High(dsimd_ushort8_t value)
{
    dsimd_uint4_t r;
    unsigned      i;
    for (i = 0; i < 4; ++i)
        r.m[i] = value.m[i + 4];
    return r;
}
static inline dsimd_byte16_t SimdPackBytes(dsimd_ushort8_t low, dsimd_ushort8_t high)
{
    dsimd_byte16_t r;
    unsigned       i;
    for (i = 0; i < 8; ++i)
    {
        r.m[i] = (uint8_t)(low.m[i] > 255 ? 255 : low.m[i]);
        r.m[i + 8] = (uint8_t)(high.m[i] > 255 ? 255 : high.m[i]);
    }
    return r;
}
static inline dsimd_ushort8_t SimdPackU16(dsimd_uint4_t low, dsimd_uint4_t high)
{
    dsimd_ushort8_t r;
    unsigned        i;
    for (i = 0; i < 4; ++i)
    {
        r.m[i] = (uint16_t)(low.m[i] > 65535 ? 65535 : low.m[i]);
        r.m[i + 4] = (uint16_t)(high.m[i] > 65535 ? 65535 : high.m[i]);
    }
    return r;
}

static inline dsimd_float4_t SimdConvertUintToFloat(dsimd_uint4_t value)
{
    dsimd_float4_t result;
    unsigned       i;
    for (i = 0; i < 4; ++i)
        result.m[i] = (float)value.m[i];
    return result;
}

static inline dsimd_ushort8_t SimdNarrowU16(dsimd_uint4_t low, dsimd_uint4_t high)
{
    dsimd_ushort8_t result;
    unsigned        i;
    for (i = 0; i < 4; ++i)
    {
        result.m[i] = (uint16_t)low.m[i];
        result.m[i + 4] = (uint16_t)high.m[i];
    }
    return result;
}
static inline dsimd_byte16_t SimdPackSignedBytes(dsimd_ushort8_t low, dsimd_ushort8_t high)
{
    dsimd_byte16_t result;
    unsigned       i;
    for (i = 0; i < 16; ++i)
    {
        uint16_t bits = i < 8 ? low.m[i] : high.m[i - 8];
        int32_t  value = (int32_t)(bits & 0x7fff) - (int32_t)(bits & 0x8000);
        result.m[i] = (uint8_t)(value < 0 ? 0 : value > 255 ? 255 :
                                                              value);
    }
    return result;
}

static inline dsimd_float4_t SimdLoadS16ToFloat(const void* source)
{
    int16_t samples[4];
    memcpy(samples, source, sizeof(samples));
    return SimdMake((float)samples[0], (float)samples[1], (float)samples[2], (float)samples[3]);
}

static inline dsimd_float4_t SimdLoadS8ToS16Float(const void* source)
{
    int8_t samples[4];
    memcpy(samples, source, sizeof(samples));
    return SimdMake((float)(samples[0] * 256 + (uint8_t)samples[0]), (float)(samples[1] * 256 + (uint8_t)samples[1]),
                    (float)(samples[2] * 256 + (uint8_t)samples[2]), (float)(samples[3] * 256 + (uint8_t)samples[3]));
}

static inline void SimdStoreInterleavedS16(void* destination, dsimd_float4_t left, dsimd_float4_t right)
{
    int16_t samples[8];
    unsigned i;
    for (i = 0; i < 4; ++i)
    {
        float l = SimdLane(left, i), r = SimdLane(right, i);
        samples[2 * i] = (int16_t)(l < -32768.0f ? -32768.0f : l > 32767.0f ? 32767.0f : l);
        samples[2 * i + 1] = (int16_t)(r < -32768.0f ? -32768.0f : r > 32767.0f ? 32767.0f : r);
    }

    memcpy(destination, samples, sizeof(samples));
}

#endif // DM_SIMD_SCALAR_H
