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

#ifndef DMSDK_VMATH_H
#define DMSDK_VMATH_H

#include <dmsdk/dlib/deprecated.h>
#include <dmsdk/dlib/math.h>
#include <dmsdk/dlib/trig_lookup.h>

/*# Vector Math API documentation
 * Vectors, points, quaternions and column-major matrices. Angles are in radians
 * unless specified otherwise. Use getX(), setX(), etc. or zero-based indexing
 * to access components. Matrix indices are ordered [column][row].
 * Arithmetic uses four-lane SIMD where available and scalar math on Emscripten.
 * All types require 16-byte alignment, including those stored in raw buffers.
 * Use memcpy when reading or writing an unaligned byte stream.
 * The old Vectormath::Aos type names and length() are deprecated. Use
 * dmVMath types and dmVMath::Length() instead.
 *
 * @document
 * @name Vector Math
 * @namespace dmVMath
 * @language C++
 */
namespace dmVMath
{
    /*# 3-tuple
     * A 3D position. Converting to Vector4 sets w to 1, so a matrix translates the point.
     * @struct
     * @name Point3
     * @note 16 byte aligned
     * @note Always size of 4 float32
     * @examples
     * ```cpp
     * dmVMath::Point3 p = dmVMath::Point3(x, y, z); // Create new point
     * float length_squared = p.getX() * p.getX() + p.getY() * p.getY() + p.getZ() * p.getZ();
     * ```
     */
    struct Point3;

    /*# 3-tuple
     * A 3D direction. Converting to Vector4 sets w to 0, so translation has no effect.
     * @struct
     * @name Vector3
     * @note 16 byte aligned
     * @note Always size of 4 float32
     * @examples
     * ```cpp
     * dmVMath::Vector3 p = dmVMath::Vector3(x, y, z); // Create new vector
     * float length_squared = p.getX() * p.getX() + p.getY() * p.getY() + p.getZ() * p.getZ();
     * ```
     */
    struct Vector3;

    /*# 4-tuple
     * A 4-tuple
     * @struct
     * @name Vector4
     * @note 16 byte aligned
     * @note Always size of 4 float32
     * @examples
     * ```cpp
     * dmVMath::Vector4 p = dmVMath::Vector4(x, y, z, w); // Create new vector
     * float length_squared = p.getX() * p.getX() + p.getY() * p.getY() + p.getZ() * p.getZ() + p.getW() * p.getW();
     * ```
     */
    struct Vector4;

    /*# 4-tuple representing a rotation
     * For a unit rotation, `xyz` is the unit axis times the sine of the half angle
     * and `w` is the cosine of the half angle.
     * @struct
     * @name Quat
     * @note 16 byte aligned
     * @note Always size of 4 float32
     * @examples
     * ```cpp
     * dmVMath::Quat p = dmVMath::Quat(x, y, z, w);
     * ```
     */
    struct Quat;

    /*# 3x3 matrix
     * A 3x3 matrix
     * @struct
     * @name Matrix3
     * @note 16 byte aligned
     * @note Implemented as 3 x Vector3
     * @note Column major
     */
    struct Matrix3;

    /*# 4x4 matrix
     * A 4x4 matrix
     * @struct
     * @name Matrix4
     * @note 16 byte aligned
     * @note Implemented as 4 x Vector4
     * @note Column major
     */
    struct Matrix4;
} // namespace dmVMath

#include <dmsdk/dlib/vmath_types.hpp>

namespace dmVMath
{
    /*# construct a quaternion from an axis index and angle
     * @name QuatFromAngle
     * @param axis_index [type: uint32_t] index of the rotation axis
     * @param radians [type: float] angle of rotation in radians
     * @return q [type: Quat] quaternion describing the rotation
     */
    inline dmVMath::Quat QuatFromAngle(uint32_t axis_index, float radians)
    {
        dmVMath::Quat q(0, 0, 0, 1);
        float half_angle = 0.5f * radians;
        q.setElem(axis_index, dmTrigLookup::Sin(half_angle));
        q.setW(dmTrigLookup::Cos(half_angle));
        return q;
    }

    /*#
     * Converts a quaternion into euler angles (r0, r1, r2), based on YZX rotation order.
     * To handle gimbal lock (singularity at r1 ~ +/- 90 degrees), the cut off is at r0 = +/- 88.85 degrees, which snaps to +/- 90.
     * The provided quaternion is expected to be normalized.
     * The error is guaranteed to be less than +/- 0.02 degrees
     * @name QuatToEuler
     * @param q0 [type: float] first imaginary axis
     * @param q1 [type: float] second imaginary axis
     * @param q2 [type: float] third imaginary axis
     * @param q3 [type: float] real part
     * @return euler [type: Vector3] euler angles in degrees
     */
    inline dmVMath::Vector3 QuatToEuler(float q0, float q1, float q2, float q3)
    {
        // Early-out when the rotation axis is either X, Y or Z.
        // The reasons we make this distinction is that one-axis rotation is common (and cheaper), especially around Z in 2D games
        uint8_t mask = (q2 != 0.f) << 2 | (q1 != 0.f) << 1 | (q0 != 0.f);
        switch (mask) {
        case 0b000:
            return dmVMath::Vector3(0.0f, 0.0f, 0.0f);
        case 0b001:
        case 0b010:
        case 0b100:
            {
                dmVMath::Vector3 r(0.0f, 0.0f, 0.0f);
                // the sum of the values yields one value, as the others are 0
                r.setElem(mask >> 1, dmMath::RadToDeg(atan2f(q0 + q1 + q2, q3) * 2.0f));
                return r;
            }
        }
        // Implementation based on:
        // * http://en.wikipedia.org/wiki/Conversion_between_quaternions_and_Euler_angles
        // * http://www.euclideanspace.com/maths/geometry/rotations/conversions/quaternionToEuler/
        // * http://www.euclideanspace.com/maths/geometry/rotations/conversions/quaternionToEuler/Quaternions.pdf
        const float limit = 0.4999f; // gimbal lock limit, corresponds to 88.85 degrees
        float r0, r1, r2;
        float test = q0 * q1 + q2 * q3;
        if (test > limit)
        {
            r1 = 2.0f * atan2f(q0, q3);
            r2 = (float) M_PI_2;
            r0 = 0.0f;
        }
        else if (test < -limit)
        {
            r1 = -2.0f * atan2f(q0, q3);
            r2 = (float) -M_PI_2;
            r0 = 0.0f;
        }
        else
        {
            float sq0 = q0 * q0;
            float sq1 = q1 * q1;
            float sq2 = q2 * q2;
            r1 = atan2f(2.0f * q1 * q3 - 2.0f * q0 * q2, 1.0f - 2.0f * sq1 - 2.0f * sq2);
            r2 = asinf(2.0f * test);
            r0 = atan2f(2.0f * q0 * q3 - 2.0f * q1 * q2, 1.0f - 2.0f * sq0 - 2.0f * sq2);
        }
        return dmVMath::Vector3(dmMath::RadToDeg(r0), dmMath::RadToDeg(r1), dmMath::RadToDeg(r2));
    }

    /*#
     * Converts euler angles (x, y, z) in degrees into a quaternion
     * The error is guaranteed to be less than 0.001.
     * @name EulerToQuat
     * @param xyz [type: Vector3]  rotation (deg)
     * @result rot [type: Quat] Quat describing an equivalent rotation (231 (YZX) rotation sequence).
     */
    inline dmVMath::Quat EulerToQuat(dmVMath::Vector3 xyz)
    {
        const float half_rad_factor = dmMath::DegToRad(0.5f);
        // Early-out when the rotation axis is either X, Y or Z.
        // The reasons we make this distinction is that one-axis rotation is common (and cheaper), especially around Z in 2D games
        uint8_t mask = (xyz.getZ() != 0.f) << 2 | (xyz.getY() != 0.f) << 1 | (xyz.getX() != 0.f);
        switch (mask)
        {
            case 0b000:
            {
                return Quat::identity();
            }
            case 0b001:
            case 0b010:
            case 0b100:
            {
                // the sum of the angles yields one angle, as the others are 0
                return QuatFromAngle(mask >> 1, dmMath::DegToRad(xyz.getX() + xyz.getY() + xyz.getZ()));
            }
        }

        // Implementation based on:
        // http://ntrs.nasa.gov/archive/nasa/casi.ntrs.nasa.gov/19770024290.pdf
        // Rotation sequence: 231 (YZX)
        float t1 = xyz.getY() * half_rad_factor;
        float t2 = xyz.getZ() * half_rad_factor;
        float t3 = xyz.getX() * half_rad_factor;

        float c1 = dmTrigLookup::Cos(t1);
        float s1 = dmTrigLookup::Sin(t1);
        float c2 = dmTrigLookup::Cos(t2);
        float s2 = dmTrigLookup::Sin(t2);
        float c3 = dmTrigLookup::Cos(t3);
        float s3 = dmTrigLookup::Sin(t3);
        float c1_c2 = c1 * c2;
        float s2_s3 = s2 * s3;
        return Quat(s1 * s2 * c3 + s3 * c1_c2,
                    s1 * c2 * c3 + s2_s3 * c1,
                    -s1 * s3 * c2 + s2 * c1 * c3,
                    -s1 * s2_s3 + c1_c2 * c3);
    }

    /*# dot product between two vectors
     * @name Dot
     * @param a [type: Vector3] the first vector
     * @param b [type: Vector3] the second vector
     * @return dot_product [type: float] the dot product
     */
    inline float Dot(Vector3 a, Vector3 b)
    {
        return dot(a, b);
    }

    /*# dot product between two vectors
     * @name Dot
     * @param a [type: Vector4] the first vector
     * @param b [type: Vector4] the second vector
     * @return dot_product [type: float] the dot product
     */
    inline float Dot(Vector4 a, Vector4 b)
    {
        return dmSimd::SimdDot4(dmSimd::SimdLoad(&a), dmSimd::SimdLoad(&b));
    }

    /*# dot product between two quaternions
     * @name Dot
     * @param a [type: Quat] the first quaternion
     * @param b [type: Quat] the second quaternion
     * @return dot_product [type: float] the dot product
     */
    inline float Dot(Quat a, Quat b)
    {
        return dmSimd::SimdDot4(dmSimd::SimdLoad(&a), dmSimd::SimdLoad(&b));
    }

    /*# calculate squared length of a vector
     * @name LengthSqr
     * @param v [type: Vector3] the vector
     * @return length [type: float] the squared length
     */
    inline float LengthSqr(Vector3 v)
    {
        return Dot(v, v);
    }

    /*# calculate squared length of a vector
     * @name LengthSqr
     * @param v [type: Vector4] the vector
     * @return length [type: float] the squared length
     */
    inline float LengthSqr(Vector4 v)
    {
        return Dot(v, v);
    }

    /*# calculate squared length of a quaternion
     * @name LengthSqr
     * @param v [type: Quat] the vector
     * @return length [type: float] the squared length
     */
    inline float LengthSqr(Quat v)
    {
        return Dot(v, v);
    }

    /*# calculate length of a vector
     * @name Length
     * @param v [type: Vector3] the vector
     * @return length [type: float] the length
     */
    inline float Length(Vector3 v)
    {
        return sqrtf(LengthSqr(v));
    }

    /*# calculate length of a vector
     * @name Length
     * @param v [type: Vector4] the vector
     * @return length [type: float] the length
     */
    inline float Length(Vector4 v)
    {
        return sqrtf(LengthSqr(v));
    }

    /*# calculate length of a quaternion
     * @name Length
     * @param v [type: Quat] the quaternion
     * @return length [type: float] the length
     */
    inline float Length(Quat v)
    {
        return sqrtf(LengthSqr(v));
    }

    /*# normalize a vector to length 1
     * @name Normalize
     * @param v [type: Vector3] the vector
     * @return n [type: Vector3] the normalized vector
     */
    inline Vector3 Normalize(Vector3 v)
    {
        return normalize(v);
    }

    /*# normalize a vector to length 1
     * @name Normalize
     * @param v [type: Vector4] the vector
     * @return n [type: Vector4] the normalized vector
     */
    inline Vector4 Normalize(Vector4 v)
    {
        return v * (1.0f / Length(v));
    }

    /*# normalize a quaternion to length 1
     * @name Normalize
     * @param v [type: Quat] the quaternion
     * @return n [type: Quat] the normalized quaternion
     */
    inline Quat Normalize(Quat v)
    {
        return v * (1.0f / Length(v));
    }

    /*# linear interpolate between two vectors
     * @name Lerp
     * @param t [type: float] the unit time
     * @param a [type: Vector3] the start vector (t == 0)
     * @param b [type: Vector3] the end vector (t == 1)
     * @return v [type: Vector3] the result vector `v = a + (b - a) * t`
     * @note Does not clamp t to between 0 and 1
     * @examples
     * ```cpp
     * dmVMath::Vector3 v0 = dmVMath::Lerp(0.0f, a, b); // v0 == a
     * dmVMath::Vector3 v1 = dmVMath::Lerp(1.0f, a, b); // v1 == b
     * dmVMath::Vector3 v2 = dmVMath::Lerp(2.0f, a, b); // v2 == a + (b-a) * 2.0f
     * ```
     */
    inline Vector3 Lerp(float t, Vector3 a, Vector3 b)
    {
        return a + (b - a) * t;
    }

    /*# linear interpolate between two vectors
     * @name Lerp
     * @param t [type: float] the unit time
     * @param a [type: Vector4] the start vector (t == 0)
     * @param b [type: Vector4] the end vector (t == 1)
     * @return v [type: Vector4] the result vector `v = a + (b - a) * t`
     * @note Does not clamp t to between 0 and 1
     * @examples
     * ```cpp
     * dmVMath::Vector4 v0 = dmVMath::Lerp(0.0f, a, b); // v0 == a
     * dmVMath::Vector4 v1 = dmVMath::Lerp(1.0f, a, b); // v1 == b
     * dmVMath::Vector4 v2 = dmVMath::Lerp(2.0f, a, b); // v2 == a + (b-a) * 2.0f
     * ```
     */
    inline Vector4 Lerp(float t, Vector4 a, Vector4 b)
    {
        return a + (b - a) * t;
    }

    /*# Linear interpolation without normalization or clamping.
     * @name Lerp
     * @param t [type: float] interpolation factor
     * @param a [type: Quat] start
     * @param b [type: Quat] end
     * @return q [type: Quat] interpolated quaternion
     */
    inline Quat Lerp(float t, Quat a, Quat b)
    {
        return a + (b - a) * t;
    }

    namespace detail
    {
        // Use linear weights near zero angle to avoid dividing by a tiny sine.
        template <typename T>
        inline T Slerp(float t, const T& a, const T& b, float cosine)
        {
            if (cosine >= 0.999f)
            {
                return a * (1.0f - t) + b * t;
            }

            float angle = acosf(cosine);
            float inv_sin = 1.0f / sinf(angle);
            return a * (sinf((1.0f - t) * angle) * inv_sin) + b * (sinf(t * angle) * inv_sin);
        }

    }

    /*# spherical linear interpolate between two vectors
     * @name Slerp
     * @param t [type: float] the unit time
     * @param a [type: Vector3] the start vector (t == 0)
     * @param b [type: Vector3] the end vector (t == 1)
     * @return v [type: Vector3] the result vector
     * @note Does not clamp t to between 0 and 1
     * @note Unpredictable results if a and b point in opposite direction
     */
    inline Vector3 Slerp(float t, Vector3 a, Vector3 b)
    {
        return detail::Slerp(t, a, b, Dot(a, b));
    }

    /*# spherical linear interpolate between two vectors
     * @name Slerp
     * @param t [type: float] the unit time
     * @param a [type: Vector4] the start vector (t == 0)
     * @param b [type: Vector4] the end vector (t == 1)
     * @return v [type: Vector4] the result vector
     * @note Does not clamp t to between 0 and 1
     * @note Unpredictable results if a and b point in opposite direction
     */
    inline Vector4 Slerp(float t, Vector4 a, Vector4 b)
    {
        return detail::Slerp(t, a, b, Dot(a, b));
    }

    /*# spherical linear interpolate between two vectors
     * Interpolates along the shortest path between two quaternions
     * @name Slerp
     * @param t [type: float] the unit time
     * @param a [type: Quat] the start vector (t == 0)
     * @param b [type: Quat] the end vector (t == 1)
     * @return v [type: Quat] the result vector
     * @note Does not clamp t to between 0 and 1
     */
    inline Quat Slerp(float t, Quat a, Quat b)
    {
        float cosine = Dot(a, b);
        return cosine < 0.0f ? detail::Slerp(t, -a, b, -cosine) : detail::Slerp(t, a, b, cosine);
    }

    /*# divide two vectors per element
     * Divide two vectors per element: `Vector3(a.x/b.x, a.y/b.y, a.z/b.z)`
     * @name DivPerElem
     * @param a [type: Vector3] the operand
     * @param b [type: Vector3] the second operand
     * @return v [type: Vector3] the result vector
     */
    inline Vector3 DivPerElem(Vector3 a, Vector3 b)
    {
        // Do not divide the unused lane by zero.
        dmSimd::dsimd_float4_t divisor = dmSimd::SimdMake(b[0], b[1], b[2], 1.0f);
        return detail::ToVector3(dmSimd::SimdDiv(dmSimd::SimdLoad(&a), divisor));
    }

    /*# divide two vectors per element
     * Divide two vectors per element: `Vector4(a.x/b.x, a.y/b.y, a.z/b.z, a.w/b.w)`
     * @name DivPerElem
     * @param a [type: Vector4] the operand
     * @param b [type: Vector4] the second operand
     * @return v [type: Vector4] the result vector
     */
    inline Vector4 DivPerElem(Vector4 a, Vector4 b)
    {
        return detail::ToVector4(dmSimd::SimdDiv(dmSimd::SimdLoad(&a), dmSimd::SimdLoad(&b)));
    }

    /*# multiply two vectors per element
     * Multiply two vectors per element: `Vector3(a.x * b.x, a.y * b.y, a.z * b.z)`
     * @name MulPerElem
     * @param a [type: Vector3] the first vector
     * @param b [type: Vector3] the second vector
     * @return v [type: Vector3] the result vector
     */
    inline Vector3 MulPerElem(Vector3 a, Vector3 b)
    {
        return detail::ToVector3(dmSimd::SimdMul(dmSimd::SimdLoad(&a), dmSimd::SimdLoad(&b)));
    }

    /*# multiply two vectors per element
     * Multiply two vectors per element: `Vector4(a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w)`
     * @name MulPerElem
     * @param a [type: Vector4] the first vector
     * @param b [type: Vector4] the second vector
     * @return v [type: Vector4] the result vector
     */
    inline Vector4 MulPerElem(Vector4 a, Vector4 b)
    {
        return detail::ToVector4(dmSimd::SimdMul(dmSimd::SimdLoad(&a), dmSimd::SimdLoad(&b)));
    }

    /*# multiply two points per element
     * Multiply two points per element: `Point3(a.x * b.x, a.y * b.y, a.z * b.z)`
     * @name MulPerElem
     * @param a [type: Point3] the first point
     * @param b [type: Point3] the second point
     * @return v [type: Point3] the result point
     */
    inline Point3 MulPerElem(Point3 a, Point3 b)
    {
        return detail::ToPoint3(dmSimd::SimdMul(dmSimd::SimdLoad(&a), dmSimd::SimdLoad(&b)));
    }

    /*# abs value per element
     * Return absolute value per element: `Vector3(abs(v.x), abs(v.y), abs(v.z))`
     * @name AbsPerElem
     * @param v [type: Vector3] the vector
     * @return r [type: Vector3] the result vector
     */
    inline Vector3 AbsPerElem(Vector3 v)
    {
        return detail::ToVector3(dmSimd::SimdAbs(dmSimd::SimdLoad(&v)));
    }

    /*# Component-wise reciprocal of a vector.
     * @name RecipPerElem
     * @param v [type: Vector3] input vector
     * @return r [type: Vector3] reciprocals
     */
    inline Vector3 RecipPerElem(Vector3 v)
    {
        return DivPerElem(Vector3(1), v);
    }

    /*# Smallest component of a vector.
     * @name MinElem
     * @param v [type: Vector3] input vector
     * @return value [type: float] minimum of x, y and z
     */
    inline float MinElem(Vector3 v)
    {
        return dmMath::Min(dmMath::Min(v[0], v[1]), v[2]);
    }

    /*# Largest component of a vector.
     * @name MaxElem
     * @param v [type: Vector3] input vector
     * @return value [type: float] maximum of x, y and z
     */
    inline float MaxElem(Vector3 v)
    {
        return dmMath::Max(dmMath::Max(v[0], v[1]), v[2]);
    }

    /*# Minimum of corresponding components.
     * @name MinPerElem
     * @param a [type: Vector3] first vector
     * @param b [type: Vector3] second vector
     * @return v [type: Vector3] component minima
     */
    inline Vector3 MinPerElem(Vector3 a, Vector3 b)
    {
        return Vector3(dmMath::Min(a[0], b[0]), dmMath::Min(a[1], b[1]), dmMath::Min(a[2], b[2]));
    }

    /*# Maximum of corresponding components.
     * @name MaxPerElem
     * @param a [type: Vector3] first vector
     * @param b [type: Vector3] second vector
     * @return v [type: Vector3] component maxima
     */
    inline Vector3 MaxPerElem(Vector3 a, Vector3 b)
    {
        return Vector3(dmMath::Max(a[0], b[0]), dmMath::Max(a[1], b[1]), dmMath::Max(a[2], b[2]));
    }

    /*# Sum the components of a vector.
     * @name Sum
     * @param v [type: Vector4] input vector
     * @return value [type: float] sum of x, y, z and w
     */
    inline float Sum(Vector4 v)
    {
        return v[0] + v[1] + v[2] + v[3];
    }

    /*# Squared distance between points.
     * @name DistSqr
     * @param a [type: Point3] first point
     * @param b [type: Point3] second point
     * @return distance [type: float] squared distance
     */
    inline float DistSqr(Point3 a, Point3 b)
    {
        return LengthSqr(a - b);
    }

    /*# cross product between two vectors
     * @name Cross
     * @param a [type: Vector3] the operand
     * @param b [type: Vector3] the second operand
     * @return v [type: Vector3] the result vector
     */
    inline Vector3 Cross(Vector3 a, Vector3 b)
    {
        return cross(a, b);
    }

    /*# conjugate of quaternion
     * Returns the conjugate of the quaternion: `(-x, -y, -z, w)`
     * @name Conjugate
     * @param v [type: Quat] the quaternion
     * @return r [type: Quat] the result
     */
    inline Quat Conjugate(Quat v)
    {
        return Quat(-v.getXYZ(), v.getW());
    }

    /*# rotate vector using quaternion
     * @name Rotate
     * @param q [type: Quat] the rotation
     * @param v [type: Vector3] the vector
     * @return r [type: Vector3] the rotated vector
     */
    inline Vector3 Rotate(Quat q, Vector3 v)
    {
        // Expand q * (v, 0) * conjugate(q), including the scale of non-unit q.
        float x = q[0], y = q[1], z = q[2], w = q[3];
        float a = w * v[0] + y * v[2] - z * v[1];
        float b = w * v[1] + z * v[0] - x * v[2];
        float c = w * v[2] + x * v[1] - y * v[0];
        float d = x * v[0] + y * v[1] + z * v[2];
        return Vector3(w * a + d * x + y * c - z * b,
                       w * b + d * y + z * a - x * c,
                       w * c + d * z + x * b - y * a);
    }

    /*# transpose matrix
     * @name Transpose
     * @param m [type: Matrix3] the matrix
     * @return r [type: Matrix3] the transposed matrix
     */
    inline Matrix3 Transpose(Matrix3 m)
    {
        return Matrix3(m.getRow(0), m.getRow(1), m.getRow(2));
    }

    /*# transpose matrix
     * @name Transpose
     * @param m [type: Matrix4] the matrix
     * @return r [type: Matrix4] the transposed matrix
     */
    inline Matrix4 Transpose(Matrix4 m)
    {
        dmSimd::dsimd_float4_t a = dmSimd::SimdLoad(&m[0]), b = dmSimd::SimdLoad(&m[1]);
        dmSimd::dsimd_float4_t c = dmSimd::SimdLoad(&m[2]), d = dmSimd::SimdLoad(&m[3]);
        dmSimd::SimdTranspose(&a, &b, &c, &d);
        return Matrix4(detail::ToVector4(a), detail::ToVector4(b), detail::ToVector4(c), detail::ToVector4(d));
    }

    namespace detail
    {
        // The three cross products give the cofactor rows. Transposing with a
        // zero fourth row gives inverse columns with w = 0 for affine transforms.
        inline void Inverse3(dmSimd::dsimd_float4_t* a, dmSimd::dsimd_float4_t* b, dmSimd::dsimd_float4_t* c)
        {
            dmSimd::dsimd_float4_t x = Cross3(*b, *c);
            dmSimd::dsimd_float4_t y = Cross3(*c, *a);
            dmSimd::dsimd_float4_t z = Cross3(*a, *b);
            dmSimd::dsimd_float4_t scale = dmSimd::SimdSplat(1.0f / dmSimd::SimdDot3(*a, x));
            dmSimd::dsimd_float4_t zero = dmSimd::SimdSplat(0);
            dmSimd::SimdTranspose(&x, &y, &z, &zero);
            *a = dmSimd::SimdMul(x, scale);
            *b = dmSimd::SimdMul(y, scale);
            *c = dmSimd::SimdMul(z, scale);
        }

    }

    /*# inverse matrix
     * @name Inverse
     * @param m [type: Matrix3] the matrix
     * @return r [type: Matrix3] the inverse matrix
     */
    inline Matrix3 Inverse(Matrix3 m)
    {
        dmSimd::dsimd_float4_t x = dmSimd::SimdLoad(&m[0]);
        dmSimd::dsimd_float4_t y = dmSimd::SimdLoad(&m[1]);
        dmSimd::dsimd_float4_t z = dmSimd::SimdLoad(&m[2]);
        detail::Inverse3(&x, &y, &z);
        return Matrix3(detail::ToVector3(x), detail::ToVector3(y), detail::ToVector3(z));
    }

    namespace detail
    {
        // Partition the transpose into four 2x2 blocks, each in row order.
        // The block adjugate needs only one division, even when individual
        // blocks are singular. See the derivation at
        // https://lxjk.github.io/2017/09/03/Fast-4x4-Matrix-Inverse-with-SSE-SIMD-Explained.html
        struct Matrix4Blocks
        {
            Float4 m_A, m_B, m_C, m_D;
            Float4 m_Minors; // det(A), det(B), det(C), det(D)
            Float4 m_P;      // adj(A) * B
            Float4 m_Q;      // adj(D) * C
        };

        inline Float4 LeftAdjugateProduct(Float4 a, Float4 b)
        {
            Float4 positive = dmSimd::SimdMul(Shuffle<3, 3, 0, 0>(a), b);
            Float4 negative = dmSimd::SimdMul(Shuffle<1, 1, 2, 2>(a), Shuffle<2, 3, 0, 1>(b));
            return dmSimd::SimdSub(positive, negative);
        }

        inline Float4 RightAdjugateProduct(Float4 a, Float4 b)
        {
            Float4 positive = dmSimd::SimdMul(a, Shuffle<3, 0, 3, 0>(b));
            Float4 negative = dmSimd::SimdMul(Shuffle<1, 0, 3, 2>(a), Shuffle<2, 1, 2, 1>(b));
            return dmSimd::SimdSub(positive, negative);
        }

        inline Float4 BlockProduct(Float4 a, Float4 b)
        {
            // Round both products before adding, including on FMA-capable CPUs.
            Float4 left = dmSimd::SimdMul(Shuffle<0, 0, 2, 2>(a), Shuffle<0, 1, 0, 1>(b));
            Float4 right = dmSimd::SimdMul(Shuffle<1, 1, 3, 3>(a), Shuffle<2, 3, 2, 3>(b));
            return dmSimd::SimdAdd(left, right);
        }

        inline float BlockDeterminant(const Matrix4& m, Matrix4Blocks* blocks)
        {
            Float4 c0 = dmSimd::SimdLoad(&m[0]), c1 = dmSimd::SimdLoad(&m[1]);
            Float4 c2 = dmSimd::SimdLoad(&m[2]), c3 = dmSimd::SimdLoad(&m[3]);
            blocks->m_A = Shuffle<0, 1, 0, 1>(c0, c1);
            blocks->m_B = Shuffle<2, 3, 2, 3>(c0, c1);
            blocks->m_C = Shuffle<0, 1, 0, 1>(c2, c3);
            blocks->m_D = Shuffle<2, 3, 2, 3>(c2, c3);
            Float4 ab = dmSimd::SimdMul(c0, Shuffle<1, 0, 3, 2>(c1));
            Float4 cd = dmSimd::SimdMul(c2, Shuffle<1, 0, 3, 2>(c3));
            blocks->m_Minors = dmSimd::SimdSub(Shuffle<0, 2, 0, 2>(ab, cd), Shuffle<1, 3, 1, 3>(ab, cd));
            blocks->m_P = LeftAdjugateProduct(blocks->m_A, blocks->m_B);
            blocks->m_Q = LeftAdjugateProduct(blocks->m_D, blocks->m_C);

            // det(M) = det(A) det(D) + det(B) det(C) - tr(PQ).
            // Sum the trace in the same order on every backend.
            Float4 pairs = dmSimd::SimdMul(blocks->m_Minors, Shuffle<3, 2, 1, 0>(blocks->m_Minors));
            Float4 terms = dmSimd::SimdMul(blocks->m_P, Shuffle<0, 2, 1, 3>(blocks->m_Q));
            float trace = (dmSimd::SimdLane(terms, 0) + dmSimd::SimdLane(terms, 1)) +
                          (dmSimd::SimdLane(terms, 2) + dmSimd::SimdLane(terms, 3));
            return (dmSimd::SimdLane(pairs, 0) + dmSimd::SimdLane(pairs, 1)) - trace;
        }

    }

    /*# Determinant of a 4x4 matrix.
     * @name Determinant
     * @param m [type: Matrix4] the matrix
     * @return determinant [type: float] determinant
     */
    inline float Determinant(const Matrix4& m)
    {
        detail::Matrix4Blocks blocks;
        return detail::BlockDeterminant(m, &blocks);
    }

    /*# inverse matrix
     * @name Inverse
     * @param m [type: Matrix4] the matrix
     * @return r [type: Matrix4] the inverse matrix
     */
    inline Matrix4 Inverse(const Matrix4& m)
    {
        using namespace detail;
        Matrix4Blocks b;
        float det = BlockDeterminant(m, &b);
        Float4 x = dmSimd::SimdSub(dmSimd::SimdMul(b.m_A, Shuffle<3, 3, 3, 3>(b.m_Minors)), BlockProduct(b.m_B, b.m_Q));
        Float4 y = dmSimd::SimdSub(dmSimd::SimdMul(b.m_C, Shuffle<1, 1, 1, 1>(b.m_Minors)), RightAdjugateProduct(b.m_D, b.m_P));
        Float4 z = dmSimd::SimdSub(dmSimd::SimdMul(b.m_B, Shuffle<2, 2, 2, 2>(b.m_Minors)), RightAdjugateProduct(b.m_A, b.m_Q));
        Float4 w = dmSimd::SimdSub(dmSimd::SimdMul(b.m_D, Shuffle<0, 0, 0, 0>(b.m_Minors)), BlockProduct(b.m_C, b.m_P));

        // Form the four adjugates by negating the off-diagonal entries while
        // scaling and swapping the diagonals when assembling the output columns.
        Float4 scale = dmSimd::SimdXor(dmSimd::SimdSplat(1.0f / det), dmSimd::SimdMake(0.0f, -0.0f, -0.0f, 0.0f));
        x = dmSimd::SimdMul(x, scale);
        y = dmSimd::SimdMul(y, scale);
        z = dmSimd::SimdMul(z, scale);
        w = dmSimd::SimdMul(w, scale);
        return Matrix4(ToVector4(Shuffle<3, 1, 3, 1>(x, y)),
                       ToVector4(Shuffle<2, 0, 2, 0>(x, y)),
                       ToVector4(Shuffle<3, 1, 3, 1>(z, w)),
                       ToVector4(Shuffle<2, 0, 2, 0>(z, w)));
    }

    /*# Invert an affine matrix, including non-uniform scale and shear.
     * @name AffineInverse
     * @param m [type: Matrix4] matrix with bottom row (0, 0, 0, 1)
     * @return r [type: Matrix4] inverse matrix
     */
    inline Matrix4 AffineInverse(const Matrix4& m)
    {
        dmSimd::dsimd_float4_t x = dmSimd::SimdLoad(&m[0]);
        dmSimd::dsimd_float4_t y = dmSimd::SimdLoad(&m[1]);
        dmSimd::dsimd_float4_t z = dmSimd::SimdLoad(&m[2]);
        detail::Inverse3(&x, &y, &z);
        Matrix4 result(detail::ToVector4(x), detail::ToVector4(y), detail::ToVector4(z), Vector4::wAxis());
        result[3] = result * Vector4(-m.getTranslation(), 1);
        return result;
    }

    /*#
     * Compute the inverse of a 4x4 matrix, which is expected to be an affine matrix with an orthogonal upper-left 3x3 submatrix
     * @name OrthoInverse
     * @param m [type: Matrix4] the matrix
     * @return r [type: Matrix4] the inverse matrix
     */
    inline Matrix4 OrthoInverse(Matrix4 m)
    {
        Matrix3 inverse = Transpose(m.getUpper3x3());
        return Matrix4(inverse, -(inverse * m.getTranslation()));
    }

    /*# post multiply scale
     * @name AppendScale
     * @param m [type: Matrix4] the matrix
     * @param v [type: Vector3] the scale vector
     * @return r [type: Matrix4] the scaled matrix
     */
    inline Matrix4 AppendScale(Matrix4 m, Vector3 v)
    {
        return Matrix4(m[0] * v[0], m[1] * v[1], m[2] * v[2], m[3]);
    }

    // Keep unqualified calls from existing engine and extension code working via ADL.
    inline float dot(Vector4 a, Vector4 b)
    {
        return Dot(a, b);
    }

    inline float dot(Quat a, Quat b)
    {
        return Dot(a, b);
    }

    inline float length(Vector3 v)
    {
        return Length(v);
    }

    inline float length(Vector4 v)
    {
        return Length(v);
    }

    inline float length(Quat q)
    {
        return Length(q);
    }

    inline float lengthSqr(Vector3 v)
    {
        return LengthSqr(v);
    }

    inline float lengthSqr(Vector4 v)
    {
        return LengthSqr(v);
    }

    inline float norm(Quat q)
    {
        return LengthSqr(q);
    }

    inline float distSqr(Point3 a, Point3 b)
    {
        return DistSqr(a, b);
    }

    inline Vector4 normalize(Vector4 v)
    {
        return Normalize(v);
    }

    inline Quat normalize(Quat q)
    {
        return Normalize(q);
    }

    inline Vector3 lerp(float t, Vector3 a, Vector3 b)
    {
        return Lerp(t, a, b);
    }

    inline Vector4 lerp(float t, Vector4 a, Vector4 b)
    {
        return Lerp(t, a, b);
    }

    inline Quat slerp(float t, Quat a, Quat b)
    {
        return Slerp(t, a, b);
    }

    inline Quat conj(Quat q)
    {
        return Conjugate(q);
    }

    inline Vector3 rotate(Quat q, Vector3 v)
    {
        return Rotate(q, v);
    }

    inline Vector3 mulPerElem(Vector3 a, Vector3 b)
    {
        return MulPerElem(a, b);
    }

    inline Vector4 mulPerElem(Vector4 a, Vector4 b)
    {
        return MulPerElem(a, b);
    }

    inline Point3 mulPerElem(Point3 a, Point3 b)
    {
        return MulPerElem(a, b);
    }

    inline Vector3 recipPerElem(Vector3 v)
    {
        return RecipPerElem(v);
    }

    inline Vector3 minPerElem(Vector3 a, Vector3 b)
    {
        return MinPerElem(a, b);
    }

    inline Vector3 maxPerElem(Vector3 a, Vector3 b)
    {
        return MaxPerElem(a, b);
    }

    inline float minElem(Vector3 v)
    {
        return MinElem(v);
    }

    inline float maxElem(Vector3 v)
    {
        return MaxElem(v);
    }

    inline float sum(Vector4 v)
    {
        return Sum(v);
    }

    inline float determinant(const Matrix4& m)
    {
        return Determinant(m);
    }

    inline Matrix3 inverse(const Matrix3& m)
    {
        return Inverse(m);
    }

    inline Matrix4 inverse(const Matrix4& m)
    {
        return Inverse(m);
    }

    inline Matrix4 affineInverse(const Matrix4& m)
    {
        return AffineInverse(m);
    }

    inline Matrix3 transpose(const Matrix3& m)
    {
        return Transpose(m);
    }

    inline Matrix4 transpose(const Matrix4& m)
    {
        return Transpose(m);
    }

    inline Matrix4 appendScale(const Matrix4& m, Vector3 v)
    {
        return AppendScale(m, v);
    }

} // dmVMath

// Older extensions obtained Vectormath::Aos through this header. Keep the
// aliases compatible with SDK pointers returned by functions like dmScript::CheckVector3.
namespace Vectormath
{
    namespace Legacy
    {
        namespace Aos
        {
            DM_DEPRECATED("Use dmVMath::Vector3 instead") typedef dmVMath::Vector3 Vector3;
            DM_DEPRECATED("Use dmVMath::Vector4 instead") typedef dmVMath::Vector4 Vector4;
            DM_DEPRECATED("Use dmVMath::Point3 instead") typedef dmVMath::Point3   Point3;
            DM_DEPRECATED("Use dmVMath::Quat instead") typedef dmVMath::Quat       Quat;
            DM_DEPRECATED("Use dmVMath::Matrix3 instead") typedef dmVMath::Matrix3 Matrix3;
            DM_DEPRECATED("Use dmVMath::Matrix4 instead") typedef dmVMath::Matrix4 Matrix4;

            // For unqualified calls, ADL still prefers dmVMath's non-template overloads.
            template <typename T>
            DM_DEPRECATED("Use dmVMath::Length instead")
            inline float length(const T& v)
            {
                return dmVMath::Length(v);
            }

        }
    }

    // Let extensions that supply their own Vectormath headers define Aos themselves.
    using namespace Legacy;
}

#endif // DMSDK_VMATH_H
