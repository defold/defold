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

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include <string.h>
#include "dlib/vmath.h"

const float epsilon = 0.0001f;

using namespace dmVMath;

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable:4996)
#endif

// Extensions using the old names must accept SDK pointers and compute the same lengths.
TEST(dmVMath, DeprecatedVectormathNames)
{
    Vector3 v(3, 4, 0);
    Vector4 color(v, 12);
    Vectormath::Aos::Vector3* position = &v;
    Vectormath::Aos::Vector4* slot_color = &color;
    Vectormath::Aos::Point3 point(*position);
    Vectormath::Aos::Quat rotation = Quat::identity();
    Vectormath::Aos::Matrix3 axes(rotation);
    Vectormath::Aos::Matrix4 transform(axes, Vector3(0));
    ASSERT_EQ(5.0f, Vectormath::Aos::length(*position));
    ASSERT_EQ(13.0f, Vectormath::Aos::length(*slot_color));
    ASSERT_EQ(0.0f, Length(transform * point - Vector4(v, 1)));
}

#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

// Empty float vectors must have no buffer, while a sized vector must own writable storage.
TEST(dmVMath, FloatVectorStorage)
{
    FloatVector empty;
    FloatVector zero(0);
    ASSERT_EQ(0, empty.size);
    ASSERT_EQ(0, zero.size);
    ASSERT_TRUE(empty.values == 0);
    ASSERT_TRUE(zero.values == 0);
    FloatVector v(3);
    ASSERT_EQ(3, v.size);
    ASSERT_TRUE(v.values != 0);
    v.values[0] = 1.0f;
    v.values[2] = 2.0f;
    ASSERT_EQ(3.0f, v.values[0] + v.values[2]);
}

// Engine buffers and DDF expect four floats per column, including three-component data.
TEST(dmVMath, StorageLayout)
{
    ASSERT_EQ(16u, sizeof(Vector3));
    ASSERT_EQ(16u, sizeof(Point3));
    ASSERT_EQ(16u, sizeof(Vector4));
    ASSERT_EQ(16u, sizeof(Quat));
    ASSERT_EQ(48u, sizeof(Matrix3));
    ASSERT_EQ(64u, sizeof(Matrix4));
    ASSERT_EQ(16u, alignof(Vector3));
    ASSERT_EQ(16u, alignof(Point3));
    ASSERT_EQ(16u, alignof(Vector4));
    ASSERT_EQ(16u, alignof(Quat));
    ASSERT_EQ(16u, alignof(Matrix3));
    ASSERT_EQ(16u, alignof(Matrix4));

    Matrix4 m(0);
    m.setElem(1, 2, 5).setCol3(Vector4(3, 4, 5, 6));
    m[2][1] = 7;
    m.setTranslation(Vector3(8, 9, 10));
    float data[16];
    memcpy(data, &m, sizeof(data));
    ASSERT_EQ(5.0f, data[6]);
    ASSERT_EQ(7.0f, data[9]);
    ASSERT_EQ(8.0f, data[12]);
    ASSERT_EQ(6.0f, data[15]);
    ASSERT_EQ(5.0f, Transpose(m)[2][1]);
    ASSERT_EQ(7.0f, m.getRow(1)[2]);
}

// Named and indexed access must address the same lanes and preserve the homogeneous component.
TEST(dmVMath, ComponentAccess)
{
    Vector3 v;
    Point3 p;
    Vector4 h;
    Quat q;
    v.setX(1).setY(2).setZ(3);
    p.setX(4).setY(5).setZ(6);
    h.setX(7).setY(8).setZ(9).setW(10);
    q.setX(11).setY(12).setZ(13).setW(14);
    for (int i = 0; i < 3; ++i)
    {
        ASSERT_EQ(1.0f + i, v.getElem(i));
        ASSERT_EQ(4.0f + i, p.getElem(i));
        p.setElem(i, v[i]);
    }

    ASSERT_EQ(0.0f, v[3]);
    ASSERT_EQ(1.0f, p[3]);
    ASSERT_EQ(0.0f, LengthSqr(Vector3(p.getX(), p.getY(), p.getZ()) - v));
    for (int i = 0; i < 4; ++i)
    {
        ASSERT_EQ(7.0f + i, h.getElem(i));
        ASSERT_EQ(11.0f + i, q.getElem(i));
        h.setElem(i, q[i]);
    }

    ASSERT_EQ(0.0f, LengthSqr(Quat(h.getX(), h.getY(), h.getZ(), h.getW()) - q));
    ASSERT_EQ(0.0f, LengthSqr(Quat(h) - q));
    ASSERT_EQ(0.0f, LengthSqr(Vector4(q) - h));
}

// Serialized fourth lanes must not affect 3D math or turn directions into points.
TEST(dmVMath, HomogeneousCoordinates)
{
    Vector3 v(2, 3, 6);
    Point3 p(v);
    ASSERT_EQ(0.0f, v[3]);
    ASSERT_EQ(1.0f, p[3]);
    v[3] = 100.0f;
    p[3] = -10.0f;
    ASSERT_EQ(49.0f, LengthSqr(v));
    ASSERT_EQ(2.0f, MinElem(v));
    ASSERT_EQ(6.0f, MaxElem(v));
    ASSERT_EQ(0.0f, Vector4(v).getW());
    ASSERT_EQ(1.0f, Vector4(p).getW());
    ASSERT_EQ(0.0f, (p - Point3(0))[3]);
    ASSERT_EQ(1.0f, (p + v)[3]);
    ASSERT_EQ(0.0f, DivPerElem(v, v)[3]);
    ASSERT_EQ(49.0f, DistSqr(p, Point3(0)));

    Vector3 axis(-1, 4, -2);
    axis[3] = NAN;
    Vector3 normal = Cross(v, axis);
    ASSERT_EQ(0.0f, LengthSqr(normal - Vector3(-30, -2, 11)));
    ASSERT_EQ(0.0f, normal[3]);

    Matrix4 m = Matrix4::translation(Vector3(10, 20, 30));
    ASSERT_EQ(0.0f, LengthSqr(m * v - Vector4(2, 3, 6, 0)));
    ASSERT_EQ(0.0f, LengthSqr(m * p - Vector4(12, 23, 36, 1)));
}

// Exercise all lanes and keep cross product orientation and extrapolation consistent across backends.
TEST(dmVMath, VectorOperations)
{
    Vector3 a(2, -3, 4);
    Vector3 b(-5, 6, -7);
    ASSERT_EQ(-56.0f, Dot(a, b));
    ASSERT_EQ(0.0f, LengthSqr(Cross(a, b) - Vector3(-3, -6, -3)));
    ASSERT_EQ(0.0f, LengthSqr(MinPerElem(a, b) - Vector3(-5, -3, -7)));
    ASSERT_EQ(0.0f, LengthSqr(MaxPerElem(a, b) - Vector3(2, 6, 4)));
    ASSERT_NEAR(1.0f, Length(Normalize(a)), epsilon);
    ASSERT_NEAR(0.0f, Length(MulPerElem(a, RecipPerElem(a)) - Vector3(1)), epsilon);
    ASSERT_EQ(0.0f, LengthSqr(Lerp(2, a, b) - Vector3(-12, 15, -18)));
    Vector4 v(a, -2);
    ASSERT_EQ(1.0f, Sum(v));
    ASSERT_EQ(33.0f, LengthSqr(v));
    ASSERT_EQ(0.0f, LengthSqr(DivPerElem(v, Vector4(2, 3, 4, -1)) - Vector4(1, -1, 1, 2)));
    ASSERT_NEAR(0.0f, Length(Slerp(0.5f, Vector4::xAxis(), Vector4::wAxis()) - Normalize(Vector4(1, 0, 0, 1))), epsilon);
}

template <typename T>
static void CheckCompoundArithmetic(const T& a, const T& b)
{
    T value = a;
    value += b;
    ASSERT_EQ(0.0f, LengthSqr(value - (a + b)));
    value *= -2.0f;
    ASSERT_EQ(0.0f, LengthSqr(value - (-2.0f * (a + b))));
    value /= -2.0f;
    value -= a;
    ASSERT_EQ(0.0f, LengthSqr(value - b));
}

// In-place arithmetic must update every component, including quaternion w, and allow aliasing.
TEST(dmVMath, CompoundArithmetic)
{
    CheckCompoundArithmetic(Vector3(1, -2, 3), Vector3(3, 5, 1));
    CheckCompoundArithmetic(Vector4(1, -2, 3, 4), Vector4(3, 5, 1, -2));
    CheckCompoundArithmetic(Quat(1, -2, 3, 4), Quat(3, 5, 1, -2));
    Quat q(1, 2, 3, 4);
    q *= q;
    ASSERT_EQ(0.0f, LengthSqr(q - Quat(8, 16, 24, 2)));

    Point3 p(3, 2, 1);
    Vector3 offset(2, 4, 8);
    p += offset;
    ASSERT_EQ(0.0f, distSqr(p, Point3(5, 6, 9)));
    p -= Vector3(1);
    ASSERT_EQ(0.0f, distSqr(p, offset + Point3(2, 1, 0)));
    ASSERT_EQ(1.0f, p[3]);
}

// Legacy unqualified calls must resolve through argument-dependent lookup and preserve all lanes.
TEST(dmVMath, ComponentOperations)
{
    Vector3 a(2, -4, 8);
    Vector3 b(-1, 2, 4);
    ASSERT_EQ(84.0f, lengthSqr(a));
    ASSERT_EQ(-4.0f, minElem(a));
    ASSERT_EQ(8.0f, maxElem(a));
    ASSERT_EQ(0.0f, lengthSqr(AbsPerElem(a) - Vector3(2, 4, 8)));
    ASSERT_EQ(0.0f, lengthSqr(minPerElem(a, b) - Vector3(-1, -4, 4)));
    ASSERT_EQ(0.0f, lengthSqr(maxPerElem(a, b) - Vector3(2, 2, 8)));
    ASSERT_EQ(0.0f, lengthSqr(mulPerElem(a, recipPerElem(a)) - Vector3(1)));
    ASSERT_EQ(0.0f, distSqr(mulPerElem(Point3(a), Point3(b)), Point3(-2, -8, 32)));

    Vector4 v(a, -2);
    Vector4 w(b, 3);
    ASSERT_EQ(16.0f, dot(v, w));
    ASSERT_EQ(4.0f, sum(v));
    ASSERT_EQ(0.0f, lengthSqr(mulPerElem(v, w) - Vector4(-2, -8, 32, -6)));
    ASSERT_NEAR(1.0f, length(normalize(-v)), epsilon);
}

// Check extrapolation, unnormalized quaternion Lerp and coincident directions in Slerp.
TEST(dmVMath, Interpolation)
{
    Vector3 x = Vector3::xAxis();
    Vector3 y = Vector3::yAxis();
    ASSERT_EQ(0.0f, length(lerp(-1.0f, x, y) - Vector3(2, -1, 0)));
    ASSERT_NEAR(0.0f, length(Slerp(0.5f, x, y) - Normalize(x + y)), epsilon);
    ASSERT_EQ(0.0f, length(Slerp(0.5f, y, y) - y));
    ASSERT_EQ(0.0f, length(Slerp(0.5f, Vector4(y), Vector4(y)) - Vector4(y)));
    ASSERT_EQ(0.0f, length(lerp(2.0f, Vector4(x), Vector4::wAxis()) - Vector4(-1, 0, 0, 2)));
    Quat q = Lerp(0.25f, Quat(0), Quat(4));
    ASSERT_EQ(4.0f, norm(q));
    ASSERT_EQ(2.0f, length(q));
}

// Check quaternion composition, the short arc and the non-unit scale in q * v * conjugate(q).
TEST(dmVMath, QuaternionOperations)
{
    Vector3 v(1, 2, 3);
    Quat x = Quat::rotationX(0.75f);
    Quat y = Quat::rotationY(-0.25f);
    ASSERT_NEAR(0.0f, Length(Rotate(y * x, v) - Rotate(y, Rotate(x, v))), epsilon);
    ASSERT_NEAR(0.0f, Length(Rotate(y, v) - Matrix3(y) * v), epsilon);
    ASSERT_EQ(0.0f, LengthSqr(Rotate(Quat(0, 0, 0, 2), v) - v * 4));
    ASSERT_NEAR(0.0f, Length(Slerp(0.5f, -Quat::identity(), x) - Quat::rotationX(0.375f)), epsilon);
    ASSERT_NEAR(0.0f, Length(Slerp(0.5f, -y, y) - y), epsilon);
    ASSERT_NEAR(0.0f, Length(x * Conjugate(x) - Quat::identity()), epsilon);

    Vector3 axes[] = { Vector3::xAxis(), Vector3::yAxis(), Vector3::zAxis() };
    for (int i = 0; i < 3; ++i)
    {
        Quat rotation = Quat::rotation(3.1f, axes[i]);
        Quat restored = Quat(Matrix3(rotation));
        ASSERT_NEAR(1.0f, fabsf(Dot(rotation, restored)), epsilon);
    }
}

// Overwriting the linear transform must preserve the bottom row and the translation column.
TEST(dmVMath, MatrixColumns)
{
    Matrix3 m(2.0f);
    ASSERT_EQ(2.0f, m.getElem(1, 2));
    m.setCol0(Vector3(1, 2, 3)).setCol1(Vector3(4, 5, 6)).setCol2(Vector3(7, 8, 9));
    m.setElem(1, 2, -6);
    ASSERT_EQ(1.0f, m.getCol0().getX());
    ASSERT_EQ(-6.0f, m.getCol1().getZ());
    ASSERT_EQ(8.0f, m.getCol2().getY());
    ASSERT_EQ(-6.0f, transpose(m).getElem(2, 1));

    Matrix4 h;
    h.setCol0(Vector4(10)).setCol1(Vector4(11)).setCol2(Vector4(12)).setCol3(Vector4(13));
    h.setUpper3x3(m);
    for (int i = 0; i < 3; ++i)
    {
        ASSERT_EQ(0.0f, LengthSqr(h.getCol(i).getXYZ() - m.getCol(i)));
    }

    ASSERT_EQ(10.0f, h.getCol0().getW());
    ASSERT_EQ(11.0f, h.getCol1().getW());
    ASSERT_EQ(12.0f, h.getCol2().getW());
    ASSERT_EQ(0.0f, LengthSqr(h.getCol3() - Vector4(13)));
    ASSERT_EQ(-6.0f, transpose(h).getElem(2, 1));
}

// Setting a row must preserve the other rows, even when the source is a column of the same matrix.
TEST(dmVMath, MatrixRows)
{
    Matrix3 m = Matrix3::identity();
    m.setRow(0, Vector3(1, 2, 3)).setRow(1, Vector3(4, 5, 6));
    m.setRow(2, m[0]);
    ASSERT_EQ(0.0f, LengthSqr(m.getRow(0) - Vector3(1, 2, 3)));
    ASSERT_EQ(0.0f, LengthSqr(m.getRow(1) - Vector3(4, 5, 6)));
    ASSERT_EQ(0.0f, LengthSqr(m.getRow(2) - Vector3(1, 4, 0)));

    Matrix4 h = Matrix4::identity();
    h.setRow(0, Vector4(1, 2, 3, 4)).setRow(3, h[0]);
    ASSERT_EQ(0.0f, LengthSqr(h.getRow(0) - Vector4(1, 2, 3, 4)));
    ASSERT_EQ(0.0f, LengthSqr(h.getRow(3) - Vector4(1, 0, 0, 0)));
}

// Matrix arithmetic acts on every column, including translation and the homogeneous row.
TEST(dmVMath, MatrixArithmetic)
{
    Matrix3 m(Vector3(1, 2, 3), Vector3(4, 5, 6), Vector3(7, 8, 9));
    Matrix4 h(Vector4(1, 2, 3, 4), Vector4(5, 6, 7, 8), Vector4(9, 10, 11, 12), Vector4(13, 14, 15, 16));
    Matrix3 a = m;
    Matrix4 b = h;
    (a += a) *= -2.0f;
    (b += b) *= -2.0f;
    a -= m;
    b -= h;
    for (int i = 0; i < 3; ++i)
    {
        ASSERT_EQ(0.0f, LengthSqr(a[i] - m[i] * -5.0f));
        ASSERT_EQ(0.0f, LengthSqr((-m + 2.0f * m - m)[i]));
    }

    for (int i = 0; i < 4; ++i)
    {
        ASSERT_EQ(0.0f, LengthSqr(b[i] - h[i] * -5.0f));
        ASSERT_EQ(0.0f, LengthSqr((-h + 2.0f * h - h)[i]));
    }
}

// Three nonzero angles distinguish ZYX composition from the other Euler orders.
TEST(dmVMath, MatrixRotationZYX)
{
    Vector3 angles(0.3f, -0.7f, 1.2f);
    Matrix3 expected = Matrix3::rotationZ(angles[2]) * Matrix3::rotationY(angles[1]) * Matrix3::rotationX(angles[0]);
    Matrix3 m = Matrix3::rotationZYX(angles);
    Matrix4 h = Matrix4::rotationZYX(angles);
    for (int i = 0; i < 3; ++i)
    {
        ASSERT_NEAR(0.0f, Length(m[i] - expected[i]), epsilon);
        ASSERT_NEAR(0.0f, Length(h[i] - Vector4(expected[i])), epsilon);
    }

    ASSERT_EQ(0.0f, LengthSqr(h[3] - Vector4::wAxis()));
}

// Positive quarter turns about X, Y and Z must map each following basis axis to the next.
TEST(dmVMath, RotationConstructors)
{
    const float angle = dmMath::DegToRad(90.0f);
    Vector3 axes[] = { Vector3::xAxis(), Vector3::yAxis(), Vector3::zAxis() };
    Matrix3 rotations3[] = { Matrix3::rotationX(angle), Matrix3::rotationY(angle), Matrix3::rotationZ(angle) };
    Matrix4 rotations4[] = { Matrix4::rotationX(angle), Matrix4::rotationY(angle), Matrix4::rotationZ(angle) };
    for (int i = 0; i < 3; ++i)
    {
        Vector3 from = axes[(i + 1) % 3];
        Vector3 to = axes[(i + 2) % 3];
        Quat rotation = Quat::rotation(from, to);
        ASSERT_NEAR(0.0f, length(rotate(rotation, from) - to), epsilon);
        ASSERT_NEAR(0.0f, length(rotate(conj(rotation), to) - from), epsilon);
        ASSERT_NEAR(0.0f, length(rotations3[i] * from - to), epsilon);
        ASSERT_NEAR(0.0f, length(Matrix3::rotation(rotation) * from - to), epsilon);
        ASSERT_NEAR(0.0f, length(rotations4[i] * from - Vector4(to)), epsilon);
        ASSERT_NEAR(0.0f, length(Matrix4::rotation(rotation) * from - Vector4(to)), epsilon);
        ASSERT_NEAR(0.0f, length(Matrix4::rotation(angle, axes[i]) * from - Vector4(to)), epsilon);
        ASSERT_NEAR(0.0f, length(Matrix4(rotation, axes[i]) * Point3(from) - Vector4(to + axes[i], 1)), epsilon);
    }

    Quat halfway = slerp(0.5f, Quat::identity(), Quat::rotationZ(angle));
    ASSERT_NEAR(0.0f, length(rotate(halfway, axes[0]) - Normalize(axes[0] + axes[1])), epsilon);
}

// Appending scale must leave translation intact while scalar multiplication scales the last column too.
TEST(dmVMath, MatrixScale)
{
    Vector3 scale(2, 4, -1);
    Matrix4 m = Matrix4::translation(Vector3(1, 2, 3));
    Matrix4 scaled = appendScale(m, scale);
    m *= Matrix4::scale(scale);
    ASSERT_EQ(-8.0f, determinant(m));
    Point3 p(3, -1, 2);
    Vector4 result(7, -2, 1, 1);
    ASSERT_EQ(0.0f, length(m * p - result));
    ASSERT_EQ(0.0f, length(scaled * p - result));
    ASSERT_EQ(0.0f, length(inverse(m) * result - Vector4(p)));
    ASSERT_EQ(0.0f, length(affineInverse(m) * result - Vector4(p)));
    ASSERT_EQ(0.0f, length(inverse(Matrix3::scale(scale)) * Vector3(6, -4, -2) - Vector3(p)));
    m *= 2.0f;
    ASSERT_EQ(0.0f, length(m * p - 2.0f * result));
    ASSERT_EQ(0.0f, length((0.5f * m) * p - result));
}

// The near and far corners must map to opposite corners of the OpenGL clip volume.
TEST(dmVMath, ProjectionBounds)
{
    Matrix4 perspective = Matrix4::perspective(dmMath::DegToRad(90.0f), 2, 1, 8);
    Matrix4 ortho = Matrix4::orthographic(-2, 6, -1, 3, 1, 8);
    ASSERT_NEAR(0.0f, length(perspective * Point3(-2, -1, -1) - Vector4(-1, -1, -1, 1)), epsilon);
    ASSERT_NEAR(0.0f, length(perspective * Point3(16, 8, -8) - Vector4(8, 8, 8, 8)), epsilon);
    ASSERT_NEAR(0.0f, length(ortho * Point3(-2, -1, -1) - Vector4(-1, -1, -1, 1)), epsilon);
    ASSERT_NEAR(0.0f, length(ortho * Point3(6, 3, -8) - Vector4(1)), epsilon);
}

// General inversion must handle perspective terms, while the affine path must retain shear and scale.
TEST(dmVMath, MatrixInverses)
{
    // Nonzero entries in all four blocks exercise both inputs to each shuffle.
    Matrix4 dense(Vector4(1, 2, -3, 4), Vector4(2, -1, 3, 1), Vector4(4, 3, 2, -2), Vector4(-3, 1, 1, 2));
    ASSERT_EQ(-358.0f, Determinant(dense));
    Matrix4 affine(Vector4(2, 0, 0, 0), Vector4(1, -3, 0, 0), Vector4(4, 5, 2, 0), Vector4(7, 8, 9, 1));
    ASSERT_EQ(-12.0f, Determinant(affine));
    Matrix3 linear = affine.getUpper3x3();
    Vector3 v(2, -3, 1);
    ASSERT_NEAR(0.0f, Length(Inverse(linear) * (linear * v) - v), epsilon);

    Matrix4 view = Matrix4::lookAt(Point3(2, -1, 3), Point3(1, 2, 1), Vector3::yAxis());
    ASSERT_NEAR(0.0f, Length(view * Point3(2, -1, 3) - Vector4::wAxis()), epsilon);
    Matrix4 m = Matrix4::frustum(-1, 2, -3, 4, 1, 10) * view;
    Matrix4 inverse = Inverse(m);
    Matrix4 products[] = { m * inverse, inverse * m, dense * Inverse(dense), affine * AffineInverse(affine), view * OrthoInverse(view) };
    for (uint32_t i = 0; i < sizeof(products) / sizeof(products[0]); ++i)
    {
        for (int col = 0; col < 4; ++col)
        {
            ASSERT_NEAR(0.0f, Length(products[i][col] - Matrix4::identity()[col]), epsilon);
        }
    }
}

// A 4x4 matrix can be invertible even when all four 2x2 blocks are singular.
TEST(dmVMath, InverseWithSingularBlocks)
{
    Matrix4 m(Vector4(0, 0, 2, 0), Vector4(4, 0, 0, 0), Vector4(0, 0, 0, 0.5f), Vector4(0, 1, 0, 0));
    ASSERT_EQ(-4.0f, Determinant(m));
    Matrix4 expected(Vector4(0, 0.25f, 0, 0), Vector4(0, 0, 0, 1), Vector4(0.5f, 0, 0, 0), Vector4(0, 0, 2, 0));
    Matrix4 inverse = Inverse(m);
    for (int col = 0; col < 4; ++col)
    {
        ASSERT_EQ(0.0f, LengthSqr(expected[col] - inverse[col]));
    }
}

TEST(dmVMath, QuatFromAngle)
{
    Quat q;
    Quat q1 = Quat::rotation(1, Vector3::xAxis());

    q = dmVMath::QuatFromAngle(0, 1);
    ASSERT_NEAR(0, dot(q - q1, q - q1), epsilon);

}

// At either YZX singularity the converter must keep the rotation while fixing X at zero.
TEST(dmVMath, EulerSingularities)
{
    for (int sign = -1; sign <= 1; sign += 2)
    {
        Quat q(sign * 0.5f, 0.5f, sign * 0.5f, 0.5f);
        Vector3 euler = QuatToEuler(q.getX(), q.getY(), q.getZ(), q.getW());
        ASSERT_NEAR(0.0f, Length(euler - Vector3(0, 90, sign * 90)), epsilon);
        ASSERT_NEAR(1.0f, fabsf(Dot(q, EulerToQuat(euler))), epsilon);
    }
}

TEST(dmMath, TestQuatToEuler)
{
    const float epsilon = 0.015f;
    Vector3 euler;

    // Identity rotation
    euler = dmVMath::QuatToEuler(0.0f, 0.0f, 0.0f, 1.0f);
    ASSERT_EQ(0.0f, euler.getX());
    ASSERT_EQ(0.0f, euler.getY());
    ASSERT_EQ(0.0f, euler.getZ());

    // different degrees around different single axis
    const float half_rad_factor = dmMath::DegToRad(0.5f);
    for (uint32_t i = 0; i < 3; ++i)
    {
        for (float a = -355.0f; a < 360.0f; a += 5.0f)
        {
            float sa2 = sin(a * half_rad_factor);
            float ca2 = cos(a * half_rad_factor);
            float v[] = {0.0f, 0.0f, 0.0f};
            v[i] = sa2;
            euler = dmVMath::QuatToEuler(v[0], v[1], v[2], ca2);
            float expected_i = a;
            float expected_i_1 = 0.0f;
            float expected_i_n_1 = 0.0f;
            ASSERT_NEAR(expected_i, euler.getElem(i), epsilon);
            ASSERT_NEAR(expected_i_1, euler.getElem((i + 1) % 3), epsilon);
            ASSERT_NEAR(expected_i_n_1, euler.getElem((i + 2) % 3), epsilon);
            Quat exp_q = dmVMath::EulerToQuat(euler);
            ASSERT_NEAR(exp_q.getX(), v[0], epsilon);
            ASSERT_NEAR(exp_q.getY(), v[1], epsilon);
            ASSERT_NEAR(exp_q.getZ(), v[2], epsilon);
            ASSERT_NEAR(exp_q.getW(), ca2, epsilon);
        }
    }

    // rotation sequence consistency
    Matrix3 ref_mat;
    ref_mat = Matrix3::identity();
    Vector3 expected(90.0f, 22.5f, 45.0f);
    ref_mat *= Matrix3::rotation(dmMath::DegToRad(expected.getY()), Vector3(0.0f, 1.0f, 0.0f));
    ref_mat *= Matrix3::rotation(dmMath::DegToRad(expected.getZ()), Vector3(0.0f, 0.0f, 1.0f));
    ref_mat *= Matrix3::rotation(dmMath::DegToRad(expected.getX()), Vector3(1.0f, 0.0f, 0.0f));
    Quat q(ref_mat);
    q = normalize(q);
    euler = dmVMath::QuatToEuler(q.getX(), q.getY(), q.getZ(), q.getW());
    ASSERT_NEAR(expected.getX(), euler.getX(), epsilon);
    ASSERT_NEAR(expected.getY(), euler.getY(), epsilon);
    ASSERT_NEAR(expected.getZ(), euler.getZ(), epsilon);
}

TEST(dmMath, TestEulerToQuat)
{
    const float epsilon = 0.015f;

    // Identity rotation
    Vector3 zero(0.0f, 0.0f, 0.0f);
    Quat id = dmVMath::EulerToQuat(zero);
    ASSERT_EQ(0.0f, id.getX());
    ASSERT_EQ(0.0f, id.getY());
    ASSERT_EQ(0.0f, id.getZ());
    ASSERT_EQ(1.0f, id.getW());

    // different degrees around different single axis
    const float half_rad_factor = dmMath::DegToRad(0.5f);
    for (uint32_t i = 0; i < 3; ++i)
    {
        for (float a = -355.f; a < 360.0f; a += 5.0f)
        {
            Vector3 v(0.0f, 0.0f, 0.0f);
            v.setElem(i, a);
            Quat q = dmVMath::EulerToQuat(v);
            Quat expected(0.0f, 0.0f, 0.0f, cos(a * half_rad_factor));
            expected.setElem(i, sin(a * half_rad_factor));
            ASSERT_NEAR(expected.getX(), q.getX(), epsilon);
            ASSERT_NEAR(expected.getY(), q.getY(), epsilon);
            ASSERT_NEAR(expected.getZ(), q.getZ(), epsilon);
            ASSERT_NEAR(expected.getW(), q.getW(), epsilon);
            Vector3 exp_euler = dmVMath::QuatToEuler(q.getX(), q.getY(), q.getZ(), q.getW());
            ASSERT_NEAR(exp_euler.getX(), v[0], epsilon);
            ASSERT_NEAR(exp_euler.getY(), v[1], epsilon);
            ASSERT_NEAR(exp_euler.getZ(), v[2], epsilon);
        }
    }

    // rotation sequence consistency
    Matrix3 ref_mat;
    ref_mat = Matrix3::identity();
    Vector3 expected(90.0f, 22.5f, 45.0f);
    ref_mat *= Matrix3::rotation(dmMath::DegToRad(expected.getY()), Vector3(0.0f, 1.0f, 0.0f));
    ref_mat *= Matrix3::rotation(dmMath::DegToRad(expected.getZ()), Vector3(0.0f, 0.0f, 1.0f));
    ref_mat *= Matrix3::rotation(dmMath::DegToRad(expected.getX()), Vector3(1.0f, 0.0f, 0.0f));
    Quat q(ref_mat);
    Quat quat = dmVMath::EulerToQuat(expected);
    ASSERT_NEAR(quat.getX(), q.getX(), epsilon);
    ASSERT_NEAR(quat.getY(), q.getY(), epsilon);
    ASSERT_NEAR(quat.getZ(), q.getZ(), epsilon);
    ASSERT_NEAR(quat.getW(), q.getW(), epsilon);
}

int main(int argc, char **argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
