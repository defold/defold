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

#ifndef DM_MATH_H
#define DM_MATH_H

#if defined(_MSC_VER)
#define _USE_MATH_DEFINES
#endif
#include <math.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#if defined(_MSC_VER)
#undef _USE_MATH_DEFINES
#endif

#include <dmsdk/dlib/math.h>

/**
 * Collection of math functions.
 */
namespace dmMath
{
#define DM_RAND_MAX (0x7fff)
#define DM_RAND_MAX_RECIP (0.000030518509476f)

    /**
     * Pack a float into the 16-bit half-float representation shared by texture
     * conversion and pixel readback. The returned bits are in host byte order.
     */
    static inline uint16_t FloatToHalf(float value)
    {
        uint32_t bits;
        memcpy(&bits, &value, sizeof(bits));

        // IEEE-754 float32: 1 sign bit, 8 exponent bits, 23 mantissa bits.
        // IEEE-754 float16: 1 sign bit, 5 exponent bits, 10 mantissa bits.
        uint32_t sign = (bits >> 16) & 0x8000;
        int32_t  exponent = ((bits >> 23) & 0xff) - 127 + 15;
        uint32_t mantissa = bits & 0x7fffff;

        if (exponent <= 0)
        {
            // Values too small for a normalized half become subnormals, or zero
            // when the exponent is outside the representable subnormal range.
            if (exponent < -10)
            {
                return (uint16_t)sign;
            }

            mantissa = (mantissa | 0x800000) >> (1 - exponent);
            return (uint16_t)(sign | ((mantissa + 0x1000) >> 13));
        }

        if (exponent >= 31)
        {
            // Preserve infinities and NaNs as half-float special values.
            if (mantissa == 0)
            {
                return (uint16_t)(sign | 0x7c00);
            }

            return (uint16_t)(sign | 0x7c00 | (mantissa >> 13));
        }

        // Round the float32 mantissa from 23 to 10 bits. Use addition between
        // exponent and mantissa fields so rounding overflow carries into exponent.
        return (uint16_t)(sign | ((exponent << 10) + ((mantissa + 0x1000) >> 13)));
    }

    /**
     * Linear Bezier curve (linear interpolation):
     * B(t) = p0 + t(p1 - p0) = (1 - t)p0 + t * p1, t in [0,1]
     * @param t Interpolator, should be inside [0,1]
     * @param p0 First sample, interpolation start
     * @param p1 Second sample, interpolation target
     * @return B(t)
     */
    template<class T>
    const T LinearBezier(const float t, const T p0, const T p1)
    {
        return p0 + t * (p1 - p0);
    }

    /**
     * Quadratic Bezier curve (parabolic):
     * B(t) = (1 - t)^2 * p0 + 2(1 - t)t * p1 + t^2 * p2, t in [0,1]
     * @param t Interpolator, should be inside [0,1]
     * @param p0 First sample, interpolation start
     * @param p1 Second sample, direction of parabola arc
     * @param p2 Third sample, interpolation target
     * @return B(t)
     */
    template<class T>
    const T QuadraticBezier(const float t, const T p0, const T p1, const T p2)
    {
        float s = (1.0f - t);
        return s * s * p0 + 2 * s * t * p1 + t * t * p2;
    }

    /**
     * Cubic Bezier curve (cubic Hermite):
     * B(t) = (1-t)^3 * p0 + 3(1 - t)^2 * t * p1 + 3(1 - t) * t^2 * p2 + t^3 * p3, t in [0,1]
     * @param t Interpolator, should be inside [0,1]
     * @param p0 First sample, interpolation start
     * @param p1 Second sample, p0 -> p1 forms the tangent at p0
     * @param p2 Third sample, p2 -> p3 forms the tangent at p3
     * @param p3 Fourth sample, interpolation target
     * @return B(t)
     */
    template<class T>
    const T CubicBezier(const float t, const T p0, const T p1, const T p2, const T p3)
    {
        float s = (1.0f - t);
        return s * s * s * p0 + 3.0f * s * s * t * p1 + 3.0f * s * t * t * p2 + t * t * t * p3;
    }

    /**
     * Return a random number in the interval [0,DM_RAND_MAX].
     */
    inline uint32_t Rand(uint32_t* seed)
    {
        *seed = (214013 * *seed + 2531011);
        return (*seed >> 16) & DM_RAND_MAX;
    }

    /**
     * Return a random number in the interval [0,1].
     */
    inline float Rand01(uint32_t* seed)
    {
        return Rand(seed) * DM_RAND_MAX_RECIP;
    }

    /**
     * Return a random number in the interval [0,1).
     */
    inline float RandOpen01(uint32_t* seed)
    {
        return (Rand(seed)%DM_RAND_MAX) * DM_RAND_MAX_RECIP;
    }

    /**
     * Return a random number in the interval [-1,1].
     */
    inline float Rand11(uint32_t* seed)
    {
        return 2.0f * Rand01(seed) - 1.0f;
    }

}

#endif // DM_MATH_H
