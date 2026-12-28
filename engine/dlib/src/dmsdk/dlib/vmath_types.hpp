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

#ifndef DMSDK_VMATH_TYPES_HPP
#define DMSDK_VMATH_TYPES_HPP

#include <dmsdk/dlib/align.h>
#include <dmsdk/dlib/trig_lookup.h>
#include <dmsdk/dlib/simd_float.h>

// Storage, constructors and operators for the types documented in vmath.h.
// Columns and component indices are zero-based. Default construction leaves
// the components uninitialized except for the homogeneous lane of 3D types.
namespace dmVMath
{
    struct Point3;
    struct Quat;
    struct Matrix3;

    // Directions have w = 0. Translation applies only to points.
    struct DM_ALIGNED(16) Vector3
    {
    private:
        float m_Data[4];

    public:
        Vector3()
        {
            m_Data[3] = 0.0f;
        }

        Vector3(float x, float y, float z)
        {
            m_Data[0] = x;
            m_Data[1] = y;
            m_Data[2] = z;
            m_Data[3] = 0.0f;
        }

        explicit Vector3(float s)
        {
            m_Data[0] = m_Data[1] = m_Data[2] = s;
            m_Data[3] = 0.0f;
        }

        explicit Vector3(const Point3& p);

        float getX() const
        {
            return m_Data[0];
        }

        float getY() const
        {
            return m_Data[1];
        }

        float getZ() const
        {
            return m_Data[2];
        }

        float getElem(int i) const
        {
            return m_Data[i];
        }

        float operator[](int i) const
        {
            return m_Data[i];
        }

        float& operator[](int i)
        {
            return m_Data[i];
        }

        Vector3& setX(float x)
        {
            m_Data[0] = x;
            return *this;
        }

        Vector3& setY(float y)
        {
            m_Data[1] = y;
            return *this;
        }

        Vector3& setZ(float z)
        {
            m_Data[2] = z;
            return *this;
        }

        Vector3& setElem(int i, float value)
        {
            m_Data[i] = value;
            return *this;
        }

        static Vector3 xAxis()
        {
            return Vector3(1, 0, 0);
        }

        static Vector3 yAxis()
        {
            return Vector3(0, 1, 0);
        }

        static Vector3 zAxis()
        {
            return Vector3(0, 0, 1);
        }

    };

    // A point has w = 1. Subtracting points produces a direction.
    struct DM_ALIGNED(16) Point3
    {
    private:
        float m_Data[4];

    public:
        Point3()
        {
            m_Data[3] = 1.0f;
        }

        Point3(float x, float y, float z)
        {
            m_Data[0] = x;
            m_Data[1] = y;
            m_Data[2] = z;
            m_Data[3] = 1.0f;
        }

        explicit Point3(float s)
        {
            m_Data[0] = m_Data[1] = m_Data[2] = s;
            m_Data[3] = 1.0f;
        }

        explicit Point3(const Vector3& v)
        {
            m_Data[0] = v[0];
            m_Data[1] = v[1];
            m_Data[2] = v[2];
            m_Data[3] = 1.0f;
        }

        float getX() const
        {
            return m_Data[0];
        }

        float getY() const
        {
            return m_Data[1];
        }

        float getZ() const
        {
            return m_Data[2];
        }

        float getElem(int i) const
        {
            return m_Data[i];
        }

        float operator[](int i) const
        {
            return m_Data[i];
        }

        float& operator[](int i)
        {
            return m_Data[i];
        }

        Point3& setX(float x)
        {
            m_Data[0] = x;
            return *this;
        }

        Point3& setY(float y)
        {
            m_Data[1] = y;
            return *this;
        }

        Point3& setZ(float z)
        {
            m_Data[2] = z;
            return *this;
        }

        Point3& setElem(int i, float value)
        {
            m_Data[i] = value;
            return *this;
        }

    };

    // Explicit conversion from three components supplies the appropriate w.
    struct DM_ALIGNED(16) Vector4
    {
    private:
        float m_Data[4];

    public:
        Vector4()
        {
        }

        Vector4(float x, float y, float z, float w)
        {
            m_Data[0] = x;
            m_Data[1] = y;
            m_Data[2] = z;
            m_Data[3] = w;
        }

        explicit Vector4(float s)
        {
            m_Data[0] = m_Data[1] = m_Data[2] = s;
            m_Data[3] = s;
        }

        Vector4(const Vector3& v, float w)
        {
            setXYZ(v);
            m_Data[3] = w;
        }

        explicit Vector4(const Vector3& v)
        {
            setXYZ(v);
            m_Data[3] = 0.0f;
        }

        explicit Vector4(const Point3& p)
        {
            setXYZ(Vector3(p));
            m_Data[3] = 1.0f;
        }

        explicit Vector4(const Quat& q);

        float getX() const
        {
            return m_Data[0];
        }

        float getY() const
        {
            return m_Data[1];
        }

        float getZ() const
        {
            return m_Data[2];
        }

        float getW() const
        {
            return m_Data[3];
        }

        Vector3 getXYZ() const
        {
            return Vector3(m_Data[0], m_Data[1], m_Data[2]);
        }

        float getElem(int i) const
        {
            return m_Data[i];
        }

        float operator[](int i) const
        {
            return m_Data[i];
        }

        float& operator[](int i)
        {
            return m_Data[i];
        }

        Vector4& setX(float x)
        {
            m_Data[0] = x;
            return *this;
        }

        Vector4& setY(float y)
        {
            m_Data[1] = y;
            return *this;
        }

        Vector4& setZ(float z)
        {
            m_Data[2] = z;
            return *this;
        }

        Vector4& setW(float w)
        {
            m_Data[3] = w;
            return *this;
        }

        Vector4& setXYZ(const Vector3& v)
        {
            m_Data[0] = v[0];
            m_Data[1] = v[1];
            m_Data[2] = v[2];
            return *this;
        }

        Vector4& setElem(int i, float value)
        {
            m_Data[i] = value;
            return *this;
        }

        static Vector4 xAxis()
        {
            return Vector4(1, 0, 0, 0);
        }

        static Vector4 yAxis()
        {
            return Vector4(0, 1, 0, 0);
        }

        static Vector4 zAxis()
        {
            return Vector4(0, 0, 1, 0);
        }

        static Vector4 wAxis()
        {
            return Vector4(0, 0, 0, 1);
        }

    };

    // The real component is stored last. Rotation constructors take radians.
    struct DM_ALIGNED(16) Quat
    {
    private:
        float m_Data[4];

    public:
        Quat()
        {
        }

        Quat(float x, float y, float z, float w)
        {
            m_Data[0] = x;
            m_Data[1] = y;
            m_Data[2] = z;
            m_Data[3] = w;
        }

        explicit Quat(float s)
        {
            m_Data[0] = m_Data[1] = m_Data[2] = s;
            m_Data[3] = s;
        }

        Quat(const Vector3& v, float w)
        {
            setXYZ(v);
            m_Data[3] = w;
        }

        explicit Quat(const Vector4& v)
        {
            setXYZ(v.getXYZ());
            m_Data[3] = v[3];
        }

        explicit Quat(const Matrix3& rotation);

        float getX() const
        {
            return m_Data[0];
        }

        float getY() const
        {
            return m_Data[1];
        }

        float getZ() const
        {
            return m_Data[2];
        }

        float getW() const
        {
            return m_Data[3];
        }

        Vector3 getXYZ() const
        {
            return Vector3(m_Data[0], m_Data[1], m_Data[2]);
        }

        float getElem(int i) const
        {
            return m_Data[i];
        }

        float operator[](int i) const
        {
            return m_Data[i];
        }

        float& operator[](int i)
        {
            return m_Data[i];
        }

        Quat& setX(float x)
        {
            m_Data[0] = x;
            return *this;
        }

        Quat& setY(float y)
        {
            m_Data[1] = y;
            return *this;
        }

        Quat& setZ(float z)
        {
            m_Data[2] = z;
            return *this;
        }

        Quat& setW(float w)
        {
            m_Data[3] = w;
            return *this;
        }

        Quat& setXYZ(const Vector3& v)
        {
            m_Data[0] = v[0];
            m_Data[1] = v[1];
            m_Data[2] = v[2];
            return *this;
        }

        Quat& setElem(int i, float value)
        {
            m_Data[i] = value;
            return *this;
        }

        static Quat identity()
        {
            return Quat(0, 0, 0, 1);
        }

        static Quat rotationX(float radians);
        static Quat rotationY(float radians);
        static Quat rotationZ(float radians);
        // The axis and the two directions must be unit vectors.
        static Quat rotation(float radians, const Vector3& axis);
        static Quat rotation(const Vector3& from, const Vector3& to);
    };

    inline Vector3::Vector3(const Point3& p)
    {
        m_Data[0] = p[0];
        m_Data[1] = p[1];
        m_Data[2] = p[2];
        m_Data[3] = 0.0f;
    }

    inline Vector4::Vector4(const Quat& q)
    {
        setXYZ(q.getXYZ());
        m_Data[3] = q[3];
    }

    // Keep storage and writable component references independent of the SIMD
    // backend. DDF can supply arbitrary fourth lanes for three-component data.
    namespace detail
    {
        typedef dmSimd::dsimd_float4_t Float4;

        using dmSimd::detail::Shuffle;

        inline Float4 YZX(Float4 v)
        {
            return Shuffle<1, 2, 0, 3>(v);
        }

        inline Float4 ZXY(Float4 v)
        {
            return Shuffle<2, 0, 1, 3>(v);
        }

        inline Float4 Cross3(Float4 u, Float4 v)
        {
            Float4 zxy = dmSimd::SimdSub(dmSimd::SimdMul(u, YZX(v)), dmSimd::SimdMul(YZX(u), v));
            return YZX(zxy);
        }

        inline Vector3 ToVector3(dmSimd::dsimd_float4_t v)
        {
            Vector3 result;
            dmSimd::SimdStore(&result[0], v);
            result[3] = 0.0f;
            return result;
        }

        inline Point3 ToPoint3(dmSimd::dsimd_float4_t v)
        {
            return Point3(dmSimd::SimdLane(v, 0), dmSimd::SimdLane(v, 1), dmSimd::SimdLane(v, 2));
        }

        inline Vector4 ToVector4(dmSimd::dsimd_float4_t v)
        {
            Vector4 result;
            dmSimd::SimdStore(&result[0], v);
            return result;
        }

        inline Quat ToQuat(dmSimd::dsimd_float4_t v)
        {
            Quat result;
            dmSimd::SimdStore(&result[0], v);
            return result;
        }

    }

    inline Vector3 operator+(const Vector3& a, const Vector3& b)
    {
        return detail::ToVector3(dmSimd::SimdAdd(dmSimd::SimdLoad(&a), dmSimd::SimdLoad(&b)));
    }

    inline Vector3 operator-(const Vector3& a, const Vector3& b)
    {
        return detail::ToVector3(dmSimd::SimdSub(dmSimd::SimdLoad(&a), dmSimd::SimdLoad(&b)));
    }

    inline Vector3 operator*(const Vector3& a, float s)
    {
        return detail::ToVector3(dmSimd::SimdMul(dmSimd::SimdLoad(&a), dmSimd::SimdSplat(s)));
    }

    inline Vector3 operator/(const Vector3& a, float s)
    {
        return detail::ToVector3(dmSimd::SimdDiv(dmSimd::SimdLoad(&a), dmSimd::SimdSplat(s)));
    }

    inline Vector3 operator-(const Vector3& v)
    {
        return detail::ToVector3(dmSimd::SimdNeg(dmSimd::SimdLoad(&v)));
    }

    inline Vector3 operator*(float s, const Vector3& v)
    {
        return v * s;
    }

    inline Vector3& operator+=(Vector3& a, const Vector3& b)
    {
        return a = a + b;
    }

    inline Vector3& operator-=(Vector3& a, const Vector3& b)
    {
        return a = a - b;
    }

    inline Vector3& operator*=(Vector3& a, float b)
    {
        return a = a * b;
    }

    inline Vector3& operator/=(Vector3& a, float b)
    {
        return a = a / b;
    }

    inline Vector4 operator+(const Vector4& a, const Vector4& b)
    {
        return detail::ToVector4(dmSimd::SimdAdd(dmSimd::SimdLoad(&a), dmSimd::SimdLoad(&b)));
    }

    inline Vector4 operator-(const Vector4& a, const Vector4& b)
    {
        return detail::ToVector4(dmSimd::SimdSub(dmSimd::SimdLoad(&a), dmSimd::SimdLoad(&b)));
    }

    inline Vector4 operator*(const Vector4& a, float s)
    {
        return detail::ToVector4(dmSimd::SimdMul(dmSimd::SimdLoad(&a), dmSimd::SimdSplat(s)));
    }

    inline Vector4 operator/(const Vector4& a, float s)
    {
        return detail::ToVector4(dmSimd::SimdDiv(dmSimd::SimdLoad(&a), dmSimd::SimdSplat(s)));
    }

    inline Vector4 operator-(const Vector4& v)
    {
        return detail::ToVector4(dmSimd::SimdNeg(dmSimd::SimdLoad(&v)));
    }

    inline Vector4 operator*(float s, const Vector4& v)
    {
        return v * s;
    }

    inline Vector4& operator+=(Vector4& a, const Vector4& b)
    {
        return a = a + b;
    }

    inline Vector4& operator-=(Vector4& a, const Vector4& b)
    {
        return a = a - b;
    }

    inline Vector4& operator*=(Vector4& a, float b)
    {
        return a = a * b;
    }

    inline Vector4& operator/=(Vector4& a, float b)
    {
        return a = a / b;
    }

    inline Quat operator+(const Quat& a, const Quat& b)
    {
        return detail::ToQuat(dmSimd::SimdAdd(dmSimd::SimdLoad(&a), dmSimd::SimdLoad(&b)));
    }

    inline Quat operator-(const Quat& a, const Quat& b)
    {
        return detail::ToQuat(dmSimd::SimdSub(dmSimd::SimdLoad(&a), dmSimd::SimdLoad(&b)));
    }

    inline Quat operator*(const Quat& a, float s)
    {
        return detail::ToQuat(dmSimd::SimdMul(dmSimd::SimdLoad(&a), dmSimd::SimdSplat(s)));
    }

    inline Quat operator/(const Quat& a, float s)
    {
        return detail::ToQuat(dmSimd::SimdDiv(dmSimd::SimdLoad(&a), dmSimd::SimdSplat(s)));
    }

    inline Quat operator-(const Quat& v)
    {
        return detail::ToQuat(dmSimd::SimdNeg(dmSimd::SimdLoad(&v)));
    }

    inline Quat operator*(float s, const Quat& v)
    {
        return v * s;
    }

    inline Quat& operator+=(Quat& a, const Quat& b)
    {
        return a = a + b;
    }

    inline Quat& operator-=(Quat& a, const Quat& b)
    {
        return a = a - b;
    }

    inline Quat& operator*=(Quat& a, float b)
    {
        return a = a * b;
    }

    inline Quat& operator/=(Quat& a, float b)
    {
        return a = a / b;
    }

    inline Point3 operator+(const Point3& a, const Vector3& b)
    {
        return detail::ToPoint3(dmSimd::SimdAdd(dmSimd::SimdLoad(&a), dmSimd::SimdLoad(&b)));
    }

    inline Point3 operator-(const Point3& a, const Vector3& b)
    {
        return detail::ToPoint3(dmSimd::SimdSub(dmSimd::SimdLoad(&a), dmSimd::SimdLoad(&b)));
    }

    inline Vector3 operator-(const Point3& a, const Point3& b)
    {
        return Vector3(a) - Vector3(b);
    }

    inline Point3 operator+(const Vector3& v, const Point3& p)
    {
        return p + v;
    }

    inline Point3& operator+=(Point3& a, const Vector3& b)
    {
        return a = a + b;
    }

    inline Point3& operator-=(Point3& a, const Vector3& b)
    {
        return a = a - b;
    }

    // These three operations are also used by the rotation and view constructors.
    inline float dot(Vector3 a, Vector3 b)
    {
        return dmSimd::SimdDot3(dmSimd::SimdLoad(&a), dmSimd::SimdLoad(&b));
    }

    inline Vector3 normalize(Vector3 v)
    {
        // Keep the reduction and scaling together so loops can vectorize across vectors.
        float scale = 1.0f / sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        return Vector3(v[0] * scale, v[1] * scale, v[2] * scale);
    }

    inline Vector3 cross(Vector3 a, Vector3 b)
    {
        return detail::ToVector3(detail::Cross3(dmSimd::SimdLoad(&a), dmSimd::SimdLoad(&b)));
    }

    inline Quat operator*(const Quat& a, const Quat& b)
    {
        // Keep the Hamilton product component-wise for auto-vectorization across quaternions.
        return Quat(a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
                    a[3] * b[1] + a[1] * b[3] + a[2] * b[0] - a[0] * b[2],
                    a[3] * b[2] + a[2] * b[3] + a[0] * b[1] - a[1] * b[0],
                    a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]);
    }

    inline Quat& operator*=(Quat& a, const Quat& b)
    {
        return a = a * b;
    }

    inline Quat Quat::rotation(float radians, const Vector3& axis)
    {
        float half = 0.5f * radians;
        return Quat(axis * sinf(half), cosf(half));
    }

    inline Quat Quat::rotationX(float radians)
    {
        return rotation(radians, Vector3::xAxis());
    }

    inline Quat Quat::rotationY(float radians)
    {
        return rotation(radians, Vector3::yAxis());
    }

    inline Quat Quat::rotationZ(float radians)
    {
        return rotation(radians, Vector3::zAxis());
    }

    inline Quat Quat::rotation(const Vector3& from, const Vector3& to)
    {
        float twice_cos = sqrtf(2.0f * (1.0f + dot(from, to)));
        return Quat(cross(from, to) * (1.0f / twice_cos), 0.5f * twice_cos);
    }

    // Three column vectors with a stride of four floats.
    struct Matrix3
    {
    private:
        Vector3 m_Columns[3];

    public:
        Matrix3()
        {
        }

        Matrix3(const Vector3& c0, const Vector3& c1, const Vector3& c2)
        {
            m_Columns[0] = c0;
            m_Columns[1] = c1;
            m_Columns[2] = c2;
        }

        explicit Matrix3(float s)
        {
            m_Columns[0] = m_Columns[1] = m_Columns[2] = Vector3(s);
        }

        explicit Matrix3(const Quat& q);

        Vector3& operator[](int column)
        {
            return m_Columns[column];
        }

        const Vector3& operator[](int column) const
        {
            return m_Columns[column];
        }

        float getElem(int column, int row) const
        {
            return m_Columns[column][row];
        }

        Matrix3& setElem(int column, int row, float value)
        {
            m_Columns[column][row] = value;
            return *this;
        }

        Vector3 getRow(int row) const
        {
            return Vector3(m_Columns[0][row], m_Columns[1][row], m_Columns[2][row]);
        }

        Matrix3& setRow(int row, const Vector3& v)
        {
            const Vector3 values = v;
            m_Columns[0][row] = values[0];
            m_Columns[1][row] = values[1];
            m_Columns[2][row] = values[2];
            return *this;
        }

        Vector3 getCol(int column) const
        {
            return m_Columns[column];
        }

        Vector3 getCol0() const
        {
            return m_Columns[0];
        }

        Vector3 getCol1() const
        {
            return m_Columns[1];
        }

        Vector3 getCol2() const
        {
            return m_Columns[2];
        }

        Matrix3& setCol(int column, const Vector3& v)
        {
            m_Columns[column] = v;
            return *this;
        }

        Matrix3& setCol0(const Vector3& v)
        {
            return setCol(0, v);
        }

        Matrix3& setCol1(const Vector3& v)
        {
            return setCol(1, v);
        }

        Matrix3& setCol2(const Vector3& v)
        {
            return setCol(2, v);
        }

        static Matrix3 identity()
        {
            return Matrix3(Vector3::xAxis(), Vector3::yAxis(), Vector3::zAxis());
        }

        static Matrix3 rotationX(float radians);
        static Matrix3 rotationY(float radians);
        static Matrix3 rotationZ(float radians);
        static Matrix3 rotationZYX(const Vector3& radians_xyz);
        static Matrix3 rotation(float radians, const Vector3& axis);
        static Matrix3 rotation(const Quat& q)
        {
            return Matrix3(q);
        }

        static Matrix3 scale(const Vector3& v);
    };

    // Four column vectors. Translation occupies xyz of the last column.
    struct Matrix4
    {
    private:
        Vector4 m_Columns[4];

    public:
        Matrix4()
        {
        }

        Matrix4(const Vector4& c0, const Vector4& c1, const Vector4& c2, const Vector4& c3)
        {
            m_Columns[0] = c0;
            m_Columns[1] = c1;
            m_Columns[2] = c2;
            m_Columns[3] = c3;
        }

        explicit Matrix4(float s)
        {
            m_Columns[0] = m_Columns[1] = m_Columns[2] = m_Columns[3] = Vector4(s);
        }

        Matrix4(const Matrix3& m, const Vector3& translation);
        Matrix4(const Quat& q, const Vector3& translation);

        Vector4& operator[](int column)
        {
            return m_Columns[column];
        }

        const Vector4& operator[](int column) const
        {
            return m_Columns[column];
        }

        float getElem(int column, int row) const
        {
            return m_Columns[column][row];
        }

        Matrix4& setElem(int column, int row, float value)
        {
            m_Columns[column][row] = value;
            return *this;
        }

        Vector4 getRow(int row) const
        {
            return Vector4(m_Columns[0][row], m_Columns[1][row], m_Columns[2][row], m_Columns[3][row]);
        }

        Matrix4& setRow(int row, const Vector4& v)
        {
            const Vector4 values = v;
            m_Columns[0][row] = values[0];
            m_Columns[1][row] = values[1];
            m_Columns[2][row] = values[2];
            m_Columns[3][row] = values[3];
            return *this;
        }

        Vector4 getCol(int column) const
        {
            return m_Columns[column];
        }

        Vector4 getCol0() const
        {
            return m_Columns[0];
        }

        Vector4 getCol1() const
        {
            return m_Columns[1];
        }

        Vector4 getCol2() const
        {
            return m_Columns[2];
        }

        Vector4 getCol3() const
        {
            return m_Columns[3];
        }

        Matrix4& setCol(int column, const Vector4& v)
        {
            m_Columns[column] = v;
            return *this;
        }

        Matrix4& setCol0(const Vector4& v)
        {
            return setCol(0, v);
        }

        Matrix4& setCol1(const Vector4& v)
        {
            return setCol(1, v);
        }

        Matrix4& setCol2(const Vector4& v)
        {
            return setCol(2, v);
        }

        Matrix4& setCol3(const Vector4& v)
        {
            return setCol(3, v);
        }

        Vector3 getTranslation() const
        {
            return m_Columns[3].getXYZ();
        }

        Matrix4& setTranslation(const Vector3& v)
        {
            m_Columns[3].setXYZ(v);
            return *this;
        }

        Matrix3 getUpper3x3() const
        {
            return Matrix3(m_Columns[0].getXYZ(), m_Columns[1].getXYZ(), m_Columns[2].getXYZ());
        }

        Matrix4& setUpper3x3(const Matrix3& m);

        static Matrix4 identity()
        {
            return Matrix4(Vector4::xAxis(), Vector4::yAxis(), Vector4::zAxis(), Vector4::wAxis());
        }

        static Matrix4 rotationX(float radians);
        static Matrix4 rotationY(float radians);
        static Matrix4 rotationZ(float radians);
        static Matrix4 rotationZYX(const Vector3& radians_xyz);
        static Matrix4 rotation(float radians, const Vector3& axis);
        static Matrix4 rotation(const Quat& q)
        {
            return Matrix4(q, Vector3(0));
        }

        static Matrix4 scale(const Vector3& v);
        static Matrix4 translation(const Vector3& v);
        // Right-handed view and OpenGL projections with NDC depth in [-1, 1].
        static Matrix4 lookAt(const Point3& eye, const Point3& target, const Vector3& up);
        static Matrix4 perspective(float fovy, float aspect, float z_near, float z_far);
        static Matrix4 frustum(float left, float right, float bottom, float top, float z_near, float z_far);
        static Matrix4 orthographic(float left, float right, float bottom, float top, float z_near, float z_far);
    };

    inline Matrix3::Matrix3(const Quat& q)
    {
        // Compute xy, yz, zx together, then add/subtract zw, xw, yw for
        // the two off-diagonals. All six products carry a factor of two.
        dmSimd::dsimd_float4_t u = dmSimd::SimdLoad(&q);
        dmSimd::dsimd_float4_t doubled = dmSimd::SimdAdd(u, u);
        dmSimd::dsimd_float4_t products = dmSimd::SimdMul(doubled, detail::YZX(u));
        dmSimd::dsimd_float4_t axis = dmSimd::SimdMul(detail::ZXY(doubled), dmSimd::SimdSplat(q[3]));
        dmSimd::dsimd_float4_t squares = dmSimd::SimdMul(doubled, u);
        dmSimd::dsimd_float4_t diagonal = dmSimd::SimdSub(dmSimd::SimdSplat(1), detail::YZX(squares));
        Vector3 plus = detail::ToVector3(dmSimd::SimdAdd(products, axis));
        Vector3 minus = detail::ToVector3(dmSimd::SimdSub(products, axis));
        Vector3 diag = detail::ToVector3(dmSimd::SimdSub(diagonal, detail::ZXY(squares)));
        m_Columns[0] = Vector3(diag[0], plus[0], minus[2]);
        m_Columns[1] = Vector3(minus[0], diag[1], plus[1]);
        m_Columns[2] = Vector3(plus[2], minus[1], diag[2]);
    }

    inline Quat::Quat(const Matrix3& m)
    {
        float trace = m[0][0] + m[1][1] + m[2][2];
        if (trace >= 0.0f)
        {
            float s = sqrtf(1.0f + trace);
            float k = 0.5f / s;
            setXYZ(Vector3(m[1][2] - m[2][1], m[2][0] - m[0][2], m[0][1] - m[1][0]) * k);
            setW(0.5f * s);
            return;
        }

        // Near a half turn, use the largest diagonal to avoid division by a small w.
        int i = m[1][1] > m[0][0] ? 1 : 0;
        if (m[2][2] > m[i][i])
        {
            i = 2;
        }

        int j = (i + 1) % 3;
        int k = (i + 2) % 3;
        float s = sqrtf(1.0f + m[i][i] - m[j][j] - m[k][k]);
        float scale = 0.5f / s;
        m_Data[i] = 0.5f * s;
        m_Data[j] = (m[i][j] + m[j][i]) * scale;
        m_Data[k] = (m[i][k] + m[k][i]) * scale;
        m_Data[3] = (m[j][k] - m[k][j]) * scale;
    }

    inline Matrix3 Matrix3::rotationX(float radians)
    {
        float s = sinf(radians), c = cosf(radians);
        return Matrix3(Vector3::xAxis(), Vector3(0, c, s), Vector3(0, -s, c));
    }

    inline Matrix3 Matrix3::rotationY(float radians)
    {
        float s = sinf(radians), c = cosf(radians);
        return Matrix3(Vector3(c, 0, -s), Vector3::yAxis(), Vector3(s, 0, c));
    }

    inline Matrix3 Matrix3::rotationZ(float radians)
    {
        float s = sinf(radians), c = cosf(radians);
        return Matrix3(Vector3(c, s, 0), Vector3(-s, c, 0), Vector3::zAxis());
    }

    inline Matrix3 Matrix3::rotationZYX(const Vector3& radians_xyz)
    {
        float sx = sinf(radians_xyz[0]), cx = cosf(radians_xyz[0]);
        float sy = sinf(radians_xyz[1]), cy = cosf(radians_xyz[1]);
        float sz = sinf(radians_xyz[2]), cz = cosf(radians_xyz[2]);
        float zx = cz * sy, zy = sz * sy;
        return Matrix3(Vector3(cz * cy, sz * cy, -sy),
                       Vector3(zx * sx - sz * cx, zy * sx + cz * cx, cy * sx),
                       Vector3(zx * cx + sz * sx, zy * cx - cz * sx, cy * cx));
    }

    inline Matrix3 Matrix3::rotation(float radians, const Vector3& axis)
    {
        float s = sinf(radians), c = cosf(radians);
        Vector3 u = axis * (1.0f - c);
        Vector3 v = axis * s;
        return Matrix3(u * axis[0] + Vector3(c, v[2], -v[1]),
                       u * axis[1] + Vector3(-v[2], c, v[0]),
                       u * axis[2] + Vector3(v[1], -v[0], c));
    }

    inline Matrix3 Matrix3::scale(const Vector3& v)
    {
        return Matrix3(Vector3(v[0], 0, 0), Vector3(0, v[1], 0), Vector3(0, 0, v[2]));
    }

    inline Matrix4::Matrix4(const Matrix3& m, const Vector3& translation)
    {
        m_Columns[0] = Vector4(m[0]);
        m_Columns[1] = Vector4(m[1]);
        m_Columns[2] = Vector4(m[2]);
        m_Columns[3] = Vector4(translation, 1);
    }

    inline Matrix4::Matrix4(const Quat& q, const Vector3& translation)
    {
        *this = Matrix4(Matrix3(q), translation);
    }

    inline Matrix4& Matrix4::setUpper3x3(const Matrix3& m)
    {
        m_Columns[0].setXYZ(m[0]);
        m_Columns[1].setXYZ(m[1]);
        m_Columns[2].setXYZ(m[2]);
        return *this;
    }

    inline Matrix4 Matrix4::rotationX(float radians)
    {
        return Matrix4(Matrix3::rotationX(radians), Vector3(0));
    }

    inline Matrix4 Matrix4::rotationY(float radians)
    {
        return Matrix4(Matrix3::rotationY(radians), Vector3(0));
    }

    inline Matrix4 Matrix4::rotationZ(float radians)
    {
        return Matrix4(Matrix3::rotationZ(radians), Vector3(0));
    }

    inline Matrix4 Matrix4::rotationZYX(const Vector3& radians_xyz)
    {
        return Matrix4(Matrix3::rotationZYX(radians_xyz), Vector3(0));
    }

    inline Matrix4 Matrix4::rotation(float radians, const Vector3& axis)
    {
        return Matrix4(Matrix3::rotation(radians, axis), Vector3(0));
    }

    inline Matrix4 Matrix4::scale(const Vector3& v)
    {
        return Matrix4(Matrix3::scale(v), Vector3(0));
    }

    inline Matrix4 Matrix4::translation(const Vector3& v)
    {
        return Matrix4(Matrix3::identity(), v);
    }

    inline Matrix4 Matrix4::perspective(float fovy, float aspect, float z_near, float z_far)
    {
        float f = tanf((float)M_PI_2 - 0.5f * fovy);
        float depth = 1.0f / (z_near - z_far);
        return Matrix4(Vector4(f / aspect, 0, 0, 0),
                       Vector4(0, f, 0, 0),
                       Vector4(0, 0, (z_near + z_far) * depth, -1),
                       Vector4(0, 0, 2 * z_near * z_far * depth, 0));
    }

    inline Matrix4 Matrix4::frustum(float left, float right, float bottom, float top, float z_near, float z_far)
    {
        float width = 1.0f / (right - left);
        float height = 1.0f / (top - bottom);
        float depth = 1.0f / (z_near - z_far);
        return Matrix4(Vector4(2 * z_near * width, 0, 0, 0),
                       Vector4(0, 2 * z_near * height, 0, 0),
                       Vector4((right + left) * width, (top + bottom) * height, (z_near + z_far) * depth, -1),
                       Vector4(0, 0, 2 * z_near * z_far * depth, 0));
    }

    inline Matrix4 Matrix4::orthographic(float left, float right, float bottom, float top, float z_near, float z_far)
    {
        float width = 1.0f / (right - left);
        float height = 1.0f / (top - bottom);
        float depth = 1.0f / (z_near - z_far);
        return Matrix4(Vector4(2 * width, 0, 0, 0),
                       Vector4(0, 2 * height, 0, 0),
                       Vector4(0, 0, 2 * depth, 0),
                       Vector4(-(right + left) * width, -(top + bottom) * height, (z_near + z_far) * depth, 1));
    }

    inline Matrix3 operator+(const Matrix3& a, const Matrix3& b)
    {
        return Matrix3(a[0] + b[0], a[1] + b[1], a[2] + b[2]);
    }

    inline Matrix3 operator-(const Matrix3& a, const Matrix3& b)
    {
        return Matrix3(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
    }

    inline Matrix3 operator-(const Matrix3& m)
    {
        return Matrix3(-m[0], -m[1], -m[2]);
    }

    inline Vector3 operator*(const Matrix3& m, const Vector3& v)
    {
        return m[0] * v[0] + m[1] * v[1] + m[2] * v[2];
    }

    inline Matrix3 operator*(const Matrix3& a, const Matrix3& b)
    {
        return Matrix3(a * b[0], a * b[1], a * b[2]);
    }

    inline Matrix3 operator*(const Matrix3& m, float s)
    {
        return Matrix3(m[0] * s, m[1] * s, m[2] * s);
    }

    inline Matrix3 operator*(float s, const Matrix3& m)
    {
        return m * s;
    }

    inline Matrix3& operator+=(Matrix3& a, const Matrix3& b)
    {
        return a = a + b;
    }

    inline Matrix3& operator-=(Matrix3& a, const Matrix3& b)
    {
        return a = a - b;
    }

    inline Matrix3& operator*=(Matrix3& a, const Matrix3& b)
    {
        return a = a * b;
    }

    inline Matrix3& operator*=(Matrix3& a, float s)
    {
        return a = a * s;
    }

    inline Matrix4 operator+(const Matrix4& a, const Matrix4& b)
    {
        return Matrix4(a[0] + b[0], a[1] + b[1], a[2] + b[2], a[3] + b[3]);
    }

    inline Matrix4 operator-(const Matrix4& a, const Matrix4& b)
    {
        return Matrix4(a[0] - b[0], a[1] - b[1], a[2] - b[2], a[3] - b[3]);
    }

    inline Matrix4 operator-(const Matrix4& m)
    {
        return Matrix4(-m[0], -m[1], -m[2], -m[3]);
    }

    inline Vector4 operator*(const Matrix4& m, const Vector3& v)
    {
        dmSimd::dsimd_float4_t result = dmSimd::SimdMul(dmSimd::SimdLoad(&m[0]), dmSimd::SimdSplat(v[0]));
        result = dmSimd::SimdMulAdd(dmSimd::SimdLoad(&m[1]), dmSimd::SimdSplat(v[1]), result);
        result = dmSimd::SimdMulAdd(dmSimd::SimdLoad(&m[2]), dmSimd::SimdSplat(v[2]), result);
        return detail::ToVector4(result);
    }

    inline Vector4 operator*(const Matrix4& m, const Point3& p)
    {
        return m * Vector3(p) + m[3];
    }

    inline Vector4 operator*(const Matrix4& m, const Vector4& v)
    {
        Vector4 xyz = m * v.getXYZ();
        return detail::ToVector4(dmSimd::SimdMulAdd(dmSimd::SimdLoad(&m[3]), dmSimd::SimdSplat(v[3]), dmSimd::SimdLoad(&xyz)));
    }

    inline Matrix4 operator*(const Matrix4& a, const Matrix4& b)
    {
        return Matrix4(a * b[0], a * b[1], a * b[2], a * b[3]);
    }

    inline Matrix4 operator*(const Matrix4& m, float s)
    {
        return Matrix4(m[0] * s, m[1] * s, m[2] * s, m[3] * s);
    }

    inline Matrix4 operator*(float s, const Matrix4& m)
    {
        return m * s;
    }

    inline Matrix4& operator+=(Matrix4& a, const Matrix4& b)
    {
        return a = a + b;
    }

    inline Matrix4& operator-=(Matrix4& a, const Matrix4& b)
    {
        return a = a - b;
    }

    inline Matrix4& operator*=(Matrix4& a, const Matrix4& b)
    {
        return a = a * b;
    }

    inline Matrix4& operator*=(Matrix4& a, float s)
    {
        return a = a * s;
    }

    inline Matrix4 Matrix4::lookAt(const Point3& eye, const Point3& target, const Vector3& up)
    {
        Vector3 z = normalize(eye - target);
        Vector3 x = normalize(cross(normalize(up), z));
        Vector3 y = cross(z, x);
        Vector3 p(eye);
        return Matrix4(Vector4(x[0], y[0], z[0], 0),
                       Vector4(x[1], y[1], z[1], 0),
                       Vector4(x[2], y[2], z[2], 0),
                       Vector4(-dot(x, p), -dot(y, p), -dot(z, p), 1));
    }

} // namespace dmVMath

#endif // DMSDK_VMATH_TYPES_HPP
