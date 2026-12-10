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

#include <string.h>
#include <jc_test/jc_test.h>
#include <dlib/transform.h>
#include <dlib/array.h>
#include <dlib/math.h>
#include <dlib/memory.h>
#include "../physics.h"
#include <box3d/box3d.h>

using namespace dmPhysics;
using namespace dmVMath;

struct Actor
{
    dmTransform::Transform m_Transform;
    Matrix4                m_WorldMatrix;
};
static void ReadPose(void* owner, dmTransform::Transform& transform)
{
    transform = ((Actor*)owner)->m_Transform;
}

static void WritePose(void* owner, const Point3& position, const Quat& rotation)
{
    Actor* actor = (Actor*)owner;
    actor->m_Transform.SetTranslation(Vector3(position));
    actor->m_Transform.SetRotation(rotation);
}

struct Hits
{
    void* m_Floor;
    void* m_Ball;
    int   m_Collisions;
    int   m_Contacts;
};
static bool Collision(void* a, uint16_t group_a, void* b, uint16_t group_b, void* context)
{
    Hits* hits = (Hits*)context;
    EXPECT_TRUE((a == hits->m_Floor && b == hits->m_Ball) || (b == hits->m_Floor && a == hits->m_Ball));
    ++hits->m_Collisions;
    return true;
}

static bool Contact(const ContactPoint& point, void* context)
{
    Hits* hits = (Hits*)context;
    EXPECT_GE(point.m_AppliedImpulse, 0.0f);
    ++hits->m_Contacts;
    return true;
}

static void Simulate(bool subscribe_floor, bool subscribe_ball, float impulse_limit)
{
    NewContextParams params;
    params.m_Scale = 0.5f;
    params.m_ContactImpulseLimit = impulse_limit;
    HContext3D context = NewContext3D(params);
    ASSERT_NE((HContext3D)0, context);
    NewWorldParams world_params;
    world_params.m_GetWorldTransformCallback = ReadPose;
    world_params.m_SetWorldTransformCallback = WritePose;
    HWorld3D world = NewWorld3D(context, world_params);
    ASSERT_NE((HWorld3D)0, world);

    Actor floor, ball;
    floor.m_Transform.SetIdentity();
    floor.m_Transform.SetScale(Vector3(10.0f, 1.0f, 10.0f));
    ball.m_Transform.SetIdentity();
    ball.m_Transform.SetTranslation(Vector3(2.0f, 4.0f, 0.0f));
    CollisionObjectData def;
    def.m_UserData = &floor;
    def.m_Type = COLLISION_OBJECT_TYPE_STATIC;
    def.m_Mass = 0.0f;
    def.m_EventContact = def.m_EventCollision = subscribe_floor;
    HCollisionShape3D box = NewBoxShape3D(context, Vector3(0.5f));
    HCollisionObject3D platform = NewCollisionObject3D(world, def, &box, 1);
    ASSERT_NE((HCollisionObject3D)0, platform);
    DeleteCollisionShape3D(box);
    def.m_UserData = &ball;
    def.m_Type = COLLISION_OBJECT_TYPE_DYNAMIC;
    def.m_Mass = 3.0f;
    def.m_Enabled = false;
    def.m_EventContact = def.m_EventCollision = subscribe_ball;
    HCollisionShape3D sphere = NewSphereShape3D(context, 0.5f);
    HCollisionObject3D projectile = NewCollisionObject3D(world, def, &sphere, 1);
    ASSERT_NE((HCollisionObject3D)0, projectile);
    DeleteCollisionShape3D(sphere);
    SetLinearVelocity3D(context, projectile, Vector3(0.0f, -1.0f, 0.0f));
    SetEnabled3D(world, projectile, true);
    ASSERT_NEAR(-1.0f, GetLinearVelocity3D(context, projectile).getY(), 0.0001f);
    ASSERT_NEAR(3.0f, GetMass3D(projectile), 0.001f);

    Hits hits = { &floor, &ball, 0, 0 };
    StepWorldContext step;
    step.m_DT = 1.0f / 30.0f;
    step.m_CollisionCallback = Collision;
    step.m_CollisionUserData = &hits;
    step.m_ContactPointCallback = Contact;
    step.m_ContactPointUserData = &hits;
    b3WorldId wid = *(b3WorldId*)GetWorldContext3D(world);
    ASSERT_EQ(1, b3World_GetWorkerCount(wid));
    int native_hits = 0;
    for (int i = 0; i < 90; ++i)
    {
        int previous_contacts = hits.m_Contacts;
        StepWorld3D(world, step);
        int step_hits = b3World_GetContactEvents(wid).hitCount;
        if (step_hits)
        {
            EXPECT_GT(hits.m_Contacts, previous_contacts);
        }

        native_hits += step_hits;
    }

    ASSERT_NEAR(1.0f, ball.m_Transform.GetTranslation().getY(), 0.035f);
    int expected = subscribe_floor || subscribe_ball ? 1 : 0;
    ASSERT_EQ(expected, native_hits);
    if (expected)
    {
        ASSERT_GT(hits.m_Collisions, impulse_limit == 0 ? 1 : 0);
        // A sphere has one contact point with the floor per reported step.
        ASSERT_EQ(hits.m_Collisions, hits.m_Contacts);
    }
    else
    {
        ASSERT_EQ(0, hits.m_Collisions);
        ASSERT_EQ(0, hits.m_Contacts);
    }

    b3BodyId id = *(b3BodyId*)GetCollisionObjectContext3D(projectile);
    DeleteCollisionObject3D(world, projectile);
    ASSERT_FALSE(b3Body_IsValid(id));
    DeleteCollisionObject3D(world, platform);
    DeleteWorld3D(context, world);
    ASSERT_FALSE(b3World_IsValid(wid));
    DeleteContext3D(context);
}

// A scaled floor stops the projectile and keeps reporting its active contact.
TEST(Box3D, ComponentContact)
{
    Simulate(false, true, 0);
}

// Two subscribing components produce one collision callback per touching pair and step.
TEST(Box3D, BothComponentsSubscribe)
{
    Simulate(true, true, 0);
}

// Turning both subscriptions off suppresses callbacks while preserving the physical collision.
TEST(Box3D, UnsubscribedContact)
{
    Simulate(false, false, 0);
}

// An impact resolved before the last solver substep still produces component callbacks.
TEST(Box3D, ImpactAboveImpulseLimit)
{
    Simulate(false, true, 1.0f);
}

// Enabling a factory-created body reads its game object's pose and preserves assigned velocities.
TEST(Box3D, BodyMotionBeforeEnable)
{
    NewContextParams params;
    params.m_Scale = 0.25f;
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldTransformCallback = ReadPose;
    HWorld3D world = NewWorld3D(context, world_params);
    Actor actor;
    actor.m_Transform.SetIdentity();
    CollisionObjectData def;
    def.m_UserData = &actor;
    def.m_Type = COLLISION_OBJECT_TYPE_DYNAMIC;
    def.m_Mass = 1.0f;
    def.m_Enabled = false;
    HCollisionShape3D sphere = NewSphereShape3D(context, 1.0f);
    HCollisionObject3D object = NewCollisionObject3D(world, def, &sphere, 1);
    b3BodyId id = *(b3BodyId*)GetCollisionObjectContext3D(object);

    const Vector3 position(2.0f, -4.0f, 8.0f);
    const Quat rotation = Quat::rotationY(0.7f);
    const Vector3 linear_velocity(-3.0f, 5.0f, 1.0f);
    const Vector3 angular_velocity(1.0f, 2.0f, -1.0f);
    actor.m_Transform.SetTranslation(position);
    actor.m_Transform.SetRotation(rotation);
    SetLinearVelocity3D(context, object, linear_velocity);
    SetAngularVelocity3D(context, object, angular_velocity);
    ASSERT_FALSE(b3Body_IsEnabled(id));
    ASSERT_NEAR(0.0f, Length(Vector3(GetWorldPosition3D(context, object))), 0.0001f);
    ASSERT_NEAR(1.0f, GetWorldRotation3D(context, object).getW(), 0.0001f);
    for (int enabled = 0; enabled <= 1; ++enabled)
    {
        SetEnabled3D(world, object, enabled != 0);
        ASSERT_NEAR(0.0f, Length(GetLinearVelocity3D(context, object) - linear_velocity), 0.0001f);
        ASSERT_NEAR(0.0f, Length(GetAngularVelocity3D(context, object) - angular_velocity), 0.0001f);
    }

    ASSERT_NEAR(0.0f, Length(Vector3(GetWorldPosition3D(context, object)) - position), 0.0001f);
    ASSERT_NEAR(1.0f, dot(GetWorldRotation3D(context, object), rotation), 0.0001f);
    ASSERT_TRUE(b3Body_IsAwake(id));
    SetEnabled3D(world, object, false);
    EXPECT_EQ(0.0f, Length(GetLinearVelocity3D(context, object)));
    EXPECT_EQ(0.0f, Length(GetAngularVelocity3D(context, object)));
    actor.m_Transform.SetTranslation(Vector3(5, 6, 7));
    SetLinearVelocity3D(context, object, Vector3(3, 0, 0));
    SetEnabled3D(world, object, true);
    EXPECT_NEAR(5.0f, GetWorldPosition3D(context, object).getX(), 0.0001f);
    EXPECT_NEAR(3.0f, GetLinearVelocity3D(context, object).getX(), 0.0001f);

    DeleteCollisionObject3D(world, object);
    DeleteCollisionShape3D(sphere);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// An authored rotation lock blocks angular velocity on every axis and can be released at runtime.
TEST(Box3D, AuthoredRotationLock)
{
    HContext3D context = NewContext3D(NewContextParams());
    HWorld3D world = NewWorld3D(context, NewWorldParams());
    HCollisionShape3D sphere = NewSphereShape3D(context, 1.0f);
    CollisionObjectData def;
    def.m_LockedRotation = true;
    HCollisionObject3D body = NewCollisionObject3D(world, def, &sphere, 1);
    const Vector3 angular(1, 2, 3);
    SetAngularVelocity3D(context, body, angular);
    EXPECT_EQ(0.0f, Length(GetAngularVelocity3D(context, body)));
    SetLockedRotation3D(body, false);
    SetAngularVelocity3D(context, body, angular);
    EXPECT_EQ(0.0f, Length(GetAngularVelocity3D(context, body) - angular));

    DeleteCollisionObject3D(world, body);
    DeleteCollisionShape3D(sphere);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// One configured helper participates in addition to the caller on a threaded platform.
TEST(Box3D, BackgroundWorkerCount)
{
    const char* argv[] = { "test_physics_box3d", "--config=box3d.worker_count=1" };
    NewContextParams params;
    ASSERT_EQ(dmConfigFile::RESULT_OK, dmConfigFile::LoadFromBuffer(0, 0, 2, argv, &params.m_Config));
    HContext3D context = NewContext3D(params);
    ASSERT_NE((HContext3D)0, context);
    HWorld3D world = NewWorld3D(context, NewWorldParams());
    ASSERT_NE((HWorld3D)0, world);

    b3WorldId wid = *(b3WorldId*)GetWorldContext3D(world);
#if !defined(DM_USE_SINGLE_THREAD) && (defined(_WIN32) || defined(__linux__) || defined(__APPLE__) || defined(__EMSCRIPTEN_PTHREADS__))
    ASSERT_EQ(2, b3World_GetWorkerCount(wid));
#else
    ASSERT_EQ(1, b3World_GetWorkerCount(wid));
#endif
    StepWorldContext step;
    step.m_DT = 1.0f / 30.0f;
    StepWorld3D(world, step);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
    dmConfigFile::Delete(params.m_Config);
}

static const Matrix4& ReadMatrix(void* owner, Quat& rotation)
{
    const Actor* actor = (const Actor*)owner;
    rotation = actor->m_Transform.GetRotation();
    return actor->m_WorldMatrix;
}

static void CheckHullVertices(HCollisionObject3D object, const Matrix4& transform, const float* vertices, int count, float physics_scale)
{
    b3BodyId body = *(b3BodyId*)GetCollisionObjectContext3D(object);
    b3ShapeId shape;
    ASSERT_EQ(1, b3Body_GetShapes(body, &shape, 1));
    const b3HullData* hull = b3Shape_GetHull(shape);
    ASSERT_EQ(count, hull->vertexCount);
    const b3Vec3* points = b3GetHullPoints(hull);
    for (int i = 0; i < count; ++i)
    {
        const float* v = vertices + 3 * i;
        Vector3 expected = (transform * Point3(v[0], v[1], v[2])).getXYZ() * physics_scale;
        bool found = false;
        for (int j = 0; j < count; ++j)
        {
            b3Pos point = b3Body_GetWorldPoint(body, points[j]);
            if (Length(Vector3(point.x, point.y, point.z) - expected) < 0.0001f)
            {
                found = true;
                break;
            }
        }

        EXPECT_TRUE(found);
    }
}

// Each instance of a shared hull follows its own world and local transforms, including shear and reflection.
TEST(Box3D, TransformedHullInstances)
{
    NewContextParams params;
    params.m_Scale = 0.25f;
    params.m_AllowDynamicTransforms = true;
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldMatrixCallback = ReadMatrix;
    HWorld3D world = NewWorld3D(context, world_params);
    const float vertices[] = { 2, 0, 0, 3, 0, 0, 2, 2, 0, 2, 0, 3 };
    HCollisionShape3D hull = NewConvexHullShape3D(context, vertices, 4);
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_KINEMATIC;
    def.m_Mass = 0.0f;
    Actor identity;
    identity.m_Transform.SetIdentity();
    identity.m_WorldMatrix = Matrix4::identity();
    def.m_UserData = &identity;
    HCollisionObject3D plain = NewCollisionObject3D(world, def, &hull, 1);
    ASSERT_NE((HCollisionObject3D)0, plain);

    Vector3 offset(0.5f, 0.25f, -1.0f);
    Quat rotation = Quat::rotationZ(0.6f);
    Matrix4 local(rotation, offset);
    Quat parent_rotation = Quat::rotationY(0.4f);
    Matrix4 parent(parent_rotation, Vector3(4, 5, 6));
    Matrix4 matrices[] = { parent* Matrix4::scale(Vector3(-2, 2, 3)),
                           parent* Matrix4::scale(Vector3(2, 1, 3)) * Matrix4::rotationZ(0.75f) };
    for (uint32_t i = 0; i < 2; ++i)
    {
        Actor actor;
        actor.m_Transform.SetIdentity();
        actor.m_Transform.SetRotation(i == 0 ? parent_rotation : parent_rotation * Quat::rotationZ(0.75f));
        actor.m_WorldMatrix = matrices[i];
        def.m_UserData = &actor;
        HCollisionObject3D instance = NewCollisionObject3D(world, def, &hull, &offset, &rotation, 1);
        ASSERT_NE((HCollisionObject3D)0, instance);
        CheckHullVertices(instance, actor.m_WorldMatrix * local, vertices, 4, params.m_Scale);

        actor.m_WorldMatrix = actor.m_WorldMatrix * Matrix4::scale(Vector3(1, 1, 2));
        StepWorldContext step;
        step.m_DT = 1.0f / 60.0f;
        StepWorld3D(world, step);
        CheckHullVertices(instance, actor.m_WorldMatrix * local, vertices, 4, params.m_Scale);
        CheckHullVertices(plain, identity.m_WorldMatrix, vertices, 4, params.m_Scale);
        DeleteCollisionObject3D(world, instance);
    }

    DeleteCollisionObject3D(world, plain);
    DeleteCollisionShape3D(hull);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// Resizing a shared sphere changes only that body's collision shape, including after a refresh.
TEST(Box3D, ResizeSharedSphere)
{
    HContext3D context = NewContext3D(NewContextParams());
    HWorld3D world = NewWorld3D(context, NewWorldParams());
    HCollisionShape3D sphere = NewSphereShape3D(context, 1.0f);
    CollisionObjectData def;
    HCollisionObject3D first = NewCollisionObject3D(world, def, &sphere, 1);
    HCollisionObject3D second = NewCollisionObject3D(world, def, &sphere, 1);
    DeleteCollisionShape3D(sphere);

    HCollisionShape3D owned;
    ASSERT_TRUE(MakeCollisionShapeOwned3D(first, 0, &owned));
    SetCollisionShapeRadius3D(world, owned, 2.0f);
    RefreshCollisionShape3D(world, first);
    RefreshCollisionShape3D(world, second);
    b3ShapeId id;
    ASSERT_EQ(1, b3Body_GetShapes(*(b3BodyId*)GetCollisionObjectContext3D(first), &id, 1));
    EXPECT_EQ(2.0f, b3Shape_GetSphere(id).radius);
    ASSERT_EQ(1, b3Body_GetShapes(*(b3BodyId*)GetCollisionObjectContext3D(second), &id, 1));
    EXPECT_EQ(1.0f, b3Shape_GetSphere(id).radius);
    HCollisionShape3D again;
    ASSERT_TRUE(MakeCollisionShapeOwned3D(first, 0, &again));
    EXPECT_EQ(owned, again);

    DeleteCollisionObject3D(world, first);
    DeleteCollisionObject3D(world, second);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// Nonuniform scale must use the smallest axis for round shapes and their local offsets.
TEST(Box3D, RoundShapesUseUniformScale)
{
    NewContextParams params;
    params.m_Scale = 0.25f;
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldMatrixCallback = ReadMatrix;
    HWorld3D world = NewWorld3D(context, world_params);
    Actor actor;
    actor.m_Transform.SetIdentity();
    actor.m_Transform.SetScale(Vector3(4, 3, 2));
    actor.m_WorldMatrix = dmTransform::ToMatrix4(actor.m_Transform);
    CollisionObjectData def;
    def.m_UserData = &actor;
    Vector3 offset(1, 2, 0);
    Quat rotation = Quat::rotationZ(dmMath::DegToRad(90.0f));
    HCollisionShape3D sphere = NewSphereShape3D(context, 2.0f);
    HCollisionShape3D capsule = NewCapsuleShape3D(context, 2.0f, 6.0f);
    HCollisionObject3D sphere_body = NewCollisionObject3D(world, def, &sphere, &offset, &rotation, 1);
    HCollisionObject3D capsule_body = NewCollisionObject3D(world, def, &capsule, &offset, &rotation, 1);
    ASSERT_NE((HCollisionObject3D)0, sphere_body);
    ASSERT_NE((HCollisionObject3D)0, capsule_body);

    b3ShapeId id;
    ASSERT_EQ(1, b3Body_GetShapes(*(b3BodyId*)GetCollisionObjectContext3D(sphere_body), &id, 1));
    b3Sphere sphere_instance = b3Shape_GetSphere(id);
    b3Vec3 center = { 0.5f, 1.0f, 0.0f };
    EXPECT_NEAR(1.0f, sphere_instance.radius, 0.0001f);
    EXPECT_NEAR(0.0f, b3Distance(center, sphere_instance.center), 0.0001f);
    ASSERT_EQ(1, b3Body_GetShapes(*(b3BodyId*)GetCollisionObjectContext3D(capsule_body), &id, 1));
    b3Capsule capsule_instance = b3Shape_GetCapsule(id);
    b3Vec3 center1 = { 2.0f, 1.0f, 0.0f };
    b3Vec3 center2 = { -1.0f, 1.0f, 0.0f };
    EXPECT_NEAR(1.0f, capsule_instance.radius, 0.0001f);
    EXPECT_NEAR(0.0f, b3Distance(center1, capsule_instance.center1), 0.0001f);
    EXPECT_NEAR(0.0f, b3Distance(center2, capsule_instance.center2), 0.0001f);

    DeleteCollisionObject3D(world, capsule_body);
    DeleteCollisionObject3D(world, sphere_body);
    DeleteCollisionShape3D(capsule);
    DeleteCollisionShape3D(sphere);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// A small source hull and its full-size equivalent occupy the same space after instance scaling.
TEST(Box3D, SmallSourceHull)
{
    NewContextParams params;
    params.m_Scale = 0.01f;
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldTransformCallback = ReadPose;
    HWorld3D world = NewWorld3D(context, world_params);
    const float vertices[] = { -0.1f, 0, 0, 0.1f, 0, 0, 0, 0.04f, 0, 0, 0, 0.08f };
    float full_size[DM_ARRAY_SIZE(vertices)];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(vertices); ++i)
    {
        full_size[i] = vertices[i] * 100.0f;
    }

    Actor actor;
    actor.m_Transform.SetIdentity();
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_STATIC;
    def.m_Mass = 0;
    def.m_UserData = &actor;
    for (int i = 0; i < 2; ++i)
    {
        const float* points = i == 0 ? vertices : full_size;
        actor.m_Transform.SetScale(Vector3(i == 0 ? 100.0f : 1.0f));
        HCollisionShape3D hull = NewConvexHullShape3D(context, points, 4);
        ASSERT_NE((HCollisionShape3D)0, hull);
        HCollisionObject3D object = NewCollisionObject3D(world, def, &hull, 1);
        ASSERT_NE((HCollisionObject3D)0, object);
        CheckHullVertices(object, Matrix4::identity(), full_size, 4, params.m_Scale);
        DeleteCollisionObject3D(world, object);
        DeleteCollisionShape3D(hull);
    }

    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// Flat hulls must fail at resource load, including planes with nonzero extents on every axis.
TEST(Box3D, CoplanarHull)
{
    const float offset = 524291.0f;
    const float e = 1.0f / (1U << 18);
    const struct
    {
        float    m_Scale;
        uint32_t m_Count;
        float    m_Vertices[18];
    } cases[] = {
        { 1.0f, 4, { 2, 0, 0, 2, 1, 0, 2, 0, 1, 2, 1, 1 } },
        { 1.0f, 4, { 0, 0, -2, 1, 0, -2, 0, 1, -2, 1, 1, -2 } },
        { 0.01f, 6, { 1, 0, 0, 1, 0, 0, 2, 0, 0, 3, 0, 0, 2, 0, 2, 1, 0, 3 } },
        { 0.01f, 6, { 1, 1, 0, 1, 1, 0, 2, 2, 0, 3, 3, 0, 2, 2, 2, 1, 1, 3 } },
        { 0.01f, 6, { 1, 2, 3, 1, 2, 3, 2, 2, 5, 3, 2, 7, 2, 4, -1, -1, -1, 8 } },
        // All four corners lie on x = offset + y + z. Scaling by 0.3f rounds them off that plane.
        { 0.3f, 4, { offset, 0, 0, offset + 2, 2, 0, offset + 4, 0, 4, offset + 6, 2, 4 } },
        // The last corner is the sum of the two edges. Its plane distance needs the product rounding residues.
        { 1.0f, 4, { 0, 0, 0, 1 + e, 1 - e, 1, 1 + e, -1, 1 - e, 2 + 2 * e, -e, 2 - e } },
    };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(cases); ++i)
    {
        NewContextParams params;
        params.m_Scale = cases[i].m_Scale;
        HContext3D context = NewContext3D(params);
        HCollisionShape3D hull = NewConvexHullShape3D(context, cases[i].m_Vertices, cases[i].m_Count);
        EXPECT_EQ((HCollisionShape3D)0, hull);
        if (hull)
        {
            DeleteCollisionShape3D(hull);
        }

        DeleteContext3D(context);
    }
}

static float HullRayFraction(HWorld3D world, const Point3& from, const Point3& to)
{
    RayCastRequest ray;
    ray.m_From = from;
    ray.m_To = to;
    dmArray<RayCastResponse> hits;
    RayCast3D(world, ray, hits);
    EXPECT_LE(hits.Size(), 1U);
    return hits.Empty() ? -1.0f : hits[0].m_Fraction;
}

static float VerticalHullRayFraction(HWorld3D world, float x, float half_length)
{
    return HullRayFraction(world, Point3(x, 0, half_length), Point3(x, 0, -half_length));
}

// A dense prism that exceeds Box3D's edge limit must fail before a collision resource can be replaced.
TEST(Box3D, DenseHullResource)
{
    NewContextParams params;
    params.m_Scale = 0.01f;
    HContext3D context = NewContext3D(params);
    const int sides[] = { 40, 48 };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sides); ++i)
    {
        float vertices[2 * 48 * 3];
        for (int j = 0; j < sides[i]; ++j)
        {
            float angle = 2.0f * B3_PI * j / sides[i];
            for (int k = 0; k < 2; ++k)
            {
                float* point = vertices + 3 * (k * sides[i] + j);
                point[0] = 100.0f * cosf(angle);
                point[1] = 100.0f * sinf(angle);
                point[2] = k ? 100.0f : -100.0f;
            }
        }

        for (int thin = 0; thin < 2; ++thin)
        {
            if (thin)
            {
                // A thin prism around Z = X cannot be checked by scaling its X, Y and Z extents alone.
                for (int j = 0; j < 2 * sides[i]; ++j)
                {
                    float* p = vertices + 3 * j;
                    p[2] = p[0] + (j < sides[i] ? -1.0f : 1.0f) / 1024.0f;
                }
            }

            HCollisionShape3D hull = NewConvexHullShape3D(context, vertices, 2 * sides[i]);
            EXPECT_EQ(sides[i] == 40, hull != 0);
            if (hull)
            {
                DeleteCollisionShape3D(hull);
            }
        }
    }

    DeleteContext3D(context);
}

static uint32_t g_HullAllocations;

static void* CountHullAllocation(size_t size, int alignment)
{
    ++g_HullAllocations;
    void* memory = 0;
    dmMemory::AlignedMalloc(&memory, alignment, size);
    return memory;
}

static void FreeHullAllocation(void* memory, size_t)
{
    dmMemory::AlignedFree(memory);
}

static void CheckOffOriginIdentityHull(float width)
{
    NewContextParams params;
    params.m_Scale = 0.1f;
    HContext3D context = NewContext3D(params);
    HWorld3D world = NewWorld3D(context, NewWorldParams());
    const float vertices[] = { 2, 0, 0, 2 + width, 0, 0, 2, 1, 0, 2, 0, 1 };
    HCollisionShape3D hull = NewConvexHullShape3D(context, vertices, 4);
    ASSERT_NE((HCollisionShape3D)0, hull);
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_STATIC;
    def.m_Mass = 0;
    HCollisionObject3D first = NewCollisionObject3D(world, def, &hull, 1);
    ASSERT_NE((HCollisionObject3D)0, first);
    HCollisionObject3D second = NewCollisionObject3D(world, def, &hull, 1);
    ASSERT_NE((HCollisionObject3D)0, second);
    DeleteCollisionObject3D(world, second);

    // Both native body slots are warm and the first body keeps the hull in the world's database.
    Vector3 translation(-0.0f, 0, 0);
    Quat rotation(0, 0, 0, -1);
    const uint32_t before = g_HullAllocations;
    second = NewCollisionObject3D(world, def, &hull, &translation, &rotation, 1);
    EXPECT_EQ(before, g_HullAllocations);
    ASSERT_NE((HCollisionObject3D)0, second);
    CheckHullVertices(second, Matrix4::identity(), vertices, 4, params.m_Scale);
    DeleteCollisionObject3D(world, second);
    DeleteCollisionObject3D(world, first);
    DeleteCollisionShape3D(hull);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// Spawning an identity instance of an off-origin hull must reuse the shape without a temporary native allocation.
TEST(Box3D, OffOriginIdentityHull)
{
    b3SetAllocator(CountHullAllocation, FreeHullAllocation);
    CheckOffOriginIdentityHull(2.0f);
    CheckOffOriginIdentityHull(16384.0f);
    b3SetAllocator(0, 0);
}

// A long, thin hull can be created at its final scale or resized to it on a live body.
TEST(Box3D, LongThinHullResize)
{
    NewContextParams params;
    params.m_Scale = 0.01f;
    params.m_AllowDynamicTransforms = true;
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldTransformCallback = ReadPose;
    HWorld3D world = NewWorld3D(context, world_params);
    const float vertices[] = { -50, -0.01f, -0.5f, 50, -0.01f, -0.5f, -50, 0.01f, -0.5f, 50, 0.01f, -0.5f,
                               -50, -0.01f, 0.5f, 50, -0.01f, 0.5f, -50, 0.01f, 0.5f, 50, 0.01f, 0.5f };
    HCollisionShape3D hull = NewConvexHullShape3D(context, vertices, 8);
    ASSERT_NE((HCollisionShape3D)0, hull);
    Actor actor;
    actor.m_Transform.SetIdentity();
    actor.m_Transform.SetScale(Vector3(1, 100, 100));
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_KINEMATIC;
    def.m_Mass = 0;
    def.m_UserData = &actor;
    HCollisionObject3D object = NewCollisionObject3D(world, def, &hull, 1);
    ASSERT_NE((HCollisionObject3D)0, object);

    EXPECT_EQ(-1.0f, VerticalHullRayFraction(world, 2500, 100));
    actor.m_Transform.SetScale(Vector3(100));
    StepWorldContext step;
    step.m_DT = 1.0f / 60.0f;
    StepWorld3D(world, step);
    EXPECT_NEAR(0.25f, VerticalHullRayFraction(world, 2500, 100), 0.0001f);

    DeleteCollisionObject3D(world, object);
    object = NewCollisionObject3D(world, def, &hull, 1);
    ASSERT_NE((HCollisionObject3D)0, object);
    // Rounding the Y divisor down would put this instance below Box3D's minimum scale.
    actor.m_Transform.SetScale(Vector3(100, 60, 50));
    StepWorld3D(world, step);
    EXPECT_NEAR(0.375f, VerticalHullRayFraction(world, 2500, 100), 0.0001f);

    DeleteCollisionObject3D(world, object);
    DeleteCollisionShape3D(hull);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// At unit extents the diagonal prism is just thick enough for Box3D to cook.
TEST(Box3D, DiagonalThinHullResize)
{
    NewContextParams params;
    params.m_Scale = 0.01f;
    params.m_AllowDynamicTransforms = true;
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldTransformCallback = ReadPose;
    HWorld3D world = NewWorld3D(context, world_params);

    const float outer = 0.55f + 0.0025f;
    const float inner = 0.55f - 0.0025f;
    const float vertices[] = { -outer, -inner, -0.5f, -inner, -outer, -0.5f, inner, outer, -0.5f, outer, inner, -0.5f,
                               -outer, -inner, 0.5f, -inner, -outer, 0.5f, inner, outer, 0.5f, outer, inner, 0.5f };
    HCollisionShape3D hull = NewConvexHullShape3D(context, vertices, 8);
    ASSERT_NE((HCollisionShape3D)0, hull);
    Actor actor;
    actor.m_Transform.SetIdentity();
    actor.m_Transform.SetScale(Vector3(10));
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_KINEMATIC;
    def.m_Mass = 0;
    def.m_UserData = &actor;
    HCollisionObject3D object = NewCollisionObject3D(world, def, &hull, 1);
    EXPECT_NE((HCollisionObject3D)0, object);
    if (object)
    {
        EXPECT_NEAR(0.4875f, VerticalHullRayFraction(world, 0, 200), 0.0001f);
        DeleteCollisionObject3D(world, object);
    }

    actor.m_Transform.SetScale(Vector3(200));
    object = NewCollisionObject3D(world, def, &hull, 1);
    ASSERT_NE((HCollisionObject3D)0, object);
    EXPECT_NEAR(0.25f, VerticalHullRayFraction(world, 0, 200), 0.0001f);

    actor.m_Transform.SetScale(Vector3(10));
    StepWorldContext step;
    step.m_DT = 1.0f / 60.0f;
    StepWorld3D(world, step);
    EXPECT_NEAR(0.4875f, VerticalHullRayFraction(world, 0, 200), 0.0001f);
    CheckHullVertices(object, dmTransform::ToMatrix4(actor.m_Transform), vertices, 8, params.m_Scale);
    DeleteCollisionObject3D(world, object);
    DeleteCollisionShape3D(hull);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

static void CheckOffOriginHullResize(HContext3D context, HWorld3D world, float left, float width, float scale, Quat rotation)
{
    const float right = left + width;
    const float vertices[] = { left, -0.5f, -0.5f, left, -0.5f, 0.5f, left, 0.5f, -0.5f, left, 0.5f, 0.5f,
                               right, -0.5f, -0.5f, right, -0.5f, 0.5f, right, 0.5f, -0.5f, right, 0.5f, 0.5f };
    HCollisionShape3D hull = NewConvexHullShape3D(context, vertices, 8);
    ASSERT_NE((HCollisionShape3D)0, hull);

    Vector3 offset = rotate(rotation, Vector3(-left, 0, 0));
    Actor actor;
    actor.m_Transform.SetIdentity();
    actor.m_Transform.SetScale(Vector3(scale));
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_KINEMATIC;
    def.m_Mass = 0;
    def.m_UserData = &actor;
    HCollisionObject3D object = NewCollisionObject3D(world, def, &hull, &offset, &rotation, 1);
    ASSERT_NE((HCollisionObject3D)0, object);

    const float edge = rotate(rotation, Vector3(width * scale, 0, 0)).getX();
    EXPECT_NEAR(0.25f, VerticalHullRayFraction(world, 0.97f * edge, scale), 0.0001f);
    EXPECT_EQ(-1.0f, VerticalHullRayFraction(world, 1.05f * edge, scale));
    actor.m_Transform.SetScale(Vector3(2 * scale));
    StepWorldContext step;
    step.m_DT = 1.0f / 60.0f;
    StepWorld3D(world, step);
    EXPECT_NEAR(0.25f, VerticalHullRayFraction(world, 0.97f * edge * 2, 2 * scale), 0.0001f);
    EXPECT_EQ(-1.0f, VerticalHullRayFraction(world, 1.05f * edge * 2, 2 * scale));

    DeleteCollisionObject3D(world, object);
    DeleteCollisionShape3D(hull);
}

// The outer edge stays in place on creation and resize, including when the attachment rotates its local origin.
TEST(Box3D, OffOriginHullResize)
{
    NewContextParams params;
    params.m_Scale = 0.01f;
    params.m_AllowDynamicTransforms = true;
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldTransformCallback = ReadPose;
    HWorld3D world = NewWorld3D(context, world_params);

    CheckOffOriginHullResize(context, world, 16384.0f, 5.0f / 512.0f, 100.0f, Quat::identity());
    CheckOffOriginHullResize(context, world, 999999.5f, 0.4375f, 32.0f, Quat(0, 0, 1, 0));
    // This one is thick enough for the first cook in physics units.
    CheckOffOriginHullResize(context, world, 500000.125f, 0.53125f, 100.0f, Quat::identity());

    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

struct HullResizePose
{
    Matrix4 m_WorldMatrix;
    float   m_HitFraction;
};

static void CheckHullCreationAndResize(const float* vertices, uint32_t count, float physics_scale, Vector3 offset,
                                       const HullResizePose& initial, const HullResizePose& resized, const Point3& ray_from, const Point3& ray_to)
{
    NewContextParams params;
    params.m_Scale = physics_scale;
    params.m_AllowDynamicTransforms = true;
    HContext3D context = NewContext3D(params);
    dmArray<float> source;
    source.EnsureSize(3 * count);
    memcpy(source.Begin(), vertices, source.Size() * sizeof(float));
    HCollisionShape3D hull = NewConvexHullShape3D(context, source.Begin(), count);
    memset(source.Begin(), 0, source.Size() * sizeof(float));
    EXPECT_NE((HCollisionShape3D)0, hull);
    if (!hull)
    {
        DeleteContext3D(context);
        return;
    }

    NewWorldParams world_params;
    world_params.m_GetWorldMatrixCallback = ReadMatrix;
    HWorld3D world = NewWorld3D(context, world_params);
    Actor actor;
    actor.m_Transform.SetIdentity();
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_KINEMATIC;
    def.m_Mass = 0;
    def.m_UserData = &actor;

    actor.m_WorldMatrix = resized.m_WorldMatrix;
    HCollisionObject3D object = NewCollisionObject3D(world, def, &hull, &offset, 0, 1);
    EXPECT_NE((HCollisionObject3D)0, object);
    if (object)
    {
        EXPECT_NEAR(resized.m_HitFraction, HullRayFraction(world, ray_from, ray_to), 0.0001f);
        DeleteCollisionObject3D(world, object);
    }

    actor.m_WorldMatrix = initial.m_WorldMatrix;
    object = NewCollisionObject3D(world, def, &hull, &offset, 0, 1);
    EXPECT_NE((HCollisionObject3D)0, object);
    if (object)
    {
        EXPECT_NEAR(initial.m_HitFraction, HullRayFraction(world, ray_from, ray_to), 0.0001f);
        actor.m_WorldMatrix = resized.m_WorldMatrix;
        StepWorldContext step;
        step.m_DT = 1.0f / 60.0f;
        StepWorld3D(world, step);
        EXPECT_NEAR(resized.m_HitFraction, HullRayFraction(world, ray_from, ray_to), 0.0001f);
        DeleteCollisionObject3D(world, object);
    }

    DeleteCollisionShape3D(hull);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

static void CheckScaledHullAtThicknessLimit(float z, float physics_scale, float xy_scale, float z_scale)
{
    const float vertices[] = { -25, -1, -z, -25, -1, z, -25, 1, -z, -25, 1, z,
                               25, -1, -z, 25, -1, z, 25, 1, -z, 25, 1, z };
    const HullResizePose initial = { Matrix4::scale(Vector3(xy_scale, xy_scale, 2 * z_scale)), 0.25f };
    const HullResizePose resized = { Matrix4::scale(Vector3(xy_scale, xy_scale, z_scale)), 0.375f };
    const float ray_height = 4 * z * z_scale;
    CheckHullCreationAndResize(vertices, 8, physics_scale, Vector3(0), initial, resized, Point3(0, 0, ray_height), Point3(0, 0, -ray_height));
}

// Fractional physics and instance scales must preserve a thin hull on creation and live resize.
TEST(Box3D, ScaledHullAtThicknessLimit)
{
    // The first case needs the authored vertices. The second succeeds only with the shared hull.
    CheckScaledHullAtThicknessLimit(0.006f, 0.1f, 1.5f, 6.25f);
    CheckScaledHullAtThicknessLimit(0.025f, 0.01f, 10.0f, 10.0f);
}

// Rounding the source vertices to physics units before a shear must not widen a thin prism beyond its thickness limit.
TEST(Box3D, ShearedHullAtFractionalPhysicsScale)
{
    const float z = 0.025f;
    const float vertices[] = { -1, -1, -z, -1, -1, z, 1, 1, -z, 1, 1, z,
                               24, -1, -z, 24, -1, z, 26, 1, -z, 26, 1, z };
    const Matrix4 shear(Vector4(3, 0, 0, 0), Vector4(-3, 3.0f / 32.0f, 0, 0), Vector4(0, 0, 1.5f, 0), Vector4(0, 0, 0, 1));
    const HullResizePose initial = { Matrix4::scale(Vector3(1, 1, 2)) * shear, 0.25f };
    const HullResizePose resized = { shear, 0.375f };
    CheckHullCreationAndResize(vertices, 8, 0.1f, Vector3(0), initial, resized, Point3(37.5f, 0, 0.15f), Point3(37.5f, 0, -0.15f));
}

// A sheared prism exactly at Box3D's minimum thickness must create and resize to its authored bounds.
TEST(Box3D, ShearedHullAtThicknessLimit)
{
    const float z = 1.0f / 512.0f;
    const float vertices[] = { -4, -4, -z, -4, -4, z, 3, 3, -z, 3, 3, z,
                               121, -4, -z, 121, -4, z, 128, 3, -z, 128, 3, z };
    // Subtracting Y from X gives a width of 125 and a minimum thickness of 0.125.
    const Matrix4 shear(Vector4(1, 0, 0, 0), Vector4(-1, 1, 0, 0), Vector4(0, 0, 32, 0), Vector4(0, 0, 0, 1));
    const HullResizePose initial = { Matrix4::scale(Vector3(1, 1, 2)) * shear, 0.25f };
    const HullResizePose resized = { shear, 0.375f };
    CheckHullCreationAndResize(vertices, 8, 1.0f, Vector3(0), initial, resized, Point3(62.5f, 0, 0.25f), Point3(62.5f, 0, -0.25f));
}

// Box3D can cook this sheared tetrahedron at its thickness limit only with the authored vertex order.
TEST(Box3D, HullRetryPreservesVertexOrder)
{
    const float vertices[] = { 0, 3, -1, 1, 1, 2, -1, 4, 0, 4, -4, -1 };
    const float z_scale = 0.0030000869f;
    const Matrix4 shear(Vector4(1, 0, 0, 0), Vector4(1, 1, 0, 0), Vector4(0, 0, z_scale, 0), Vector4(0, 0, 0, 1));
    const HullResizePose initial = { Matrix4::scale(Vector3(1, 1, 2)) * shear, 1.0f / 3.0f };
    const HullResizePose resized = { shear, 5.0f / 12.0f };
    CheckHullCreationAndResize(vertices, 4, 1.0f, Vector3(0), initial, resized, Point3(2, 1, 12 * z_scale), Point3(2, 1, -12 * z_scale));
}

// A sheared body must preserve an attachment offset smaller than one float step at the hull origin.
TEST(Box3D, ShearedHullAttachmentOffset)
{
    const float origin = 524288.0f;
    const float offset = 1.0f / 64.0f;
    const float vertices[] = { origin, origin, -0.5f, origin, origin, 0.5f, origin + 1, origin + 1, -0.5f, origin + 1, origin + 1, 0.5f,
                               origin + 1, origin, -0.5f, origin + 1, origin, 0.5f, origin + 2, origin + 1, -0.5f, origin + 2, origin + 1, 0.5f };
    const Matrix4 shear(Vector4(2, 0, 0, 0), Vector4(-2, 1, 0, 0), Vector4(0, 0, 1, 0), Vector4(0, -(origin + 0.5f), 0, 1));
    const HullResizePose initial = { shear, 1 - 2 * (1 + offset) / 8 };
    const HullResizePose resized = { Matrix4::scale(Vector3(2, 1, 1)) * shear, 1 - 4 * (1 + offset) / 8 };
    CheckHullCreationAndResize(vertices, 8, 1.0f, Vector3(offset, 0, 0), initial, resized, Point3(8, 0, 0), Point3(0, 0, 0));
}

// The instance-scale retry must preserve the edge of a translated thin prism on creation and live resize.
TEST(Box3D, OffOriginHullAtInstanceScale)
{
    const float left = 16384.0f;
    const float half_width = 1.0f / 512.0f;
    const float half_length = 400 * half_width;
    const float outer = half_length + half_width;
    const float inner = half_length - half_width;
    const float vertices[] = { left - outer, -inner, -0.5f, left - outer, -inner, 0.5f, left - inner, -outer, -0.5f, left - inner, -outer, 0.5f,
                               left + inner, outer, -0.5f, left + inner, outer, 0.5f, left + outer, inner, -0.5f, left + outer, inner, 0.5f };
    // At Y = 0 the ray enters at X = 2 * half_width times the instance scale.
    const HullResizePose initial = { Matrix4::scale(Vector3(128)), 0.75f };
    const HullResizePose resized = { Matrix4::scale(Vector3(256)), 0.5f };
    CheckHullCreationAndResize(vertices, 8, 0.01f, Vector3(-left, 0, 0), initial, resized, Point3(2, 0, 0), Point3(0, 0, 0));
}

// A point just off an oblique plane can give the hull full thickness after a nonuniform instance transform.
TEST(Box3D, NearlyCoplanarHull)
{
    HContext3D context = NewContext3D(NewContextParams());
    NewWorldParams world_params;
    world_params.m_GetWorldMatrixCallback = ReadMatrix;
    HWorld3D world = NewWorld3D(context, world_params);
    // Powers of two make the transformed tetrahedron exact in physics units.
    const float span = (float)(1U << 30);
    const float thickness = 1.0f / (1U << 28);
    const float vertices[] = { span, span, span, 2 * span, span, span, span, 2 * span, 2 * span, 0, 0, thickness };
    HCollisionShape3D hull = NewConvexHullShape3D(context, vertices, 4);
    ASSERT_NE((HCollisionShape3D)0, hull);

    Actor actor;
    actor.m_Transform.SetIdentity();
    actor.m_WorldMatrix = Matrix4(Vector4(1 / span, 0, 0, 0), Vector4(0, 1 / span, -1 / thickness, 0),
                                  Vector4(0, 0, 1 / thickness, 0), Vector4(0, 0, 0, 1));
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_STATIC;
    def.m_Mass = 0;
    def.m_UserData = &actor;
    HCollisionObject3D object = NewCollisionObject3D(world, def, &hull, 1);
    ASSERT_NE((HCollisionObject3D)0, object);
    const float expected[] = { 1, 1, 0, 2, 1, 0, 1, 2, 0, 0, 0, 1 };
    CheckHullVertices(object, Matrix4::identity(), expected, 4, 1.0f);

    DeleteCollisionObject3D(world, object);
    DeleteCollisionShape3D(hull);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// A thin oblique hull is built at instance scale and follows live scale changes after the resource is released.
TEST(Box3D, ThinHullAtInstanceScale)
{
    NewContextParams params;
    params.m_Scale = 0.01f;
    params.m_AllowDynamicTransforms = true;
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldTransformCallback = ReadPose;
    HWorld3D world = NewWorld3D(context, world_params);

    // The last point gives the hull thickness and is beyond the native limit on output vertices.
    const float corners[] = { -2, -2, 0, 2, 2, 0, 0, 0, 1, 0.006f, -0.006f, 0 };
    const uint32_t count = B3_MAX_HULL_VERTICES + 1;
    float vertices[3 * count] = {};
    memcpy(vertices, corners, 9 * sizeof(float));
    memcpy(vertices + 3 * (count - 1), corners + 9, 3 * sizeof(float));
    HCollisionShape3D hull = NewConvexHullShape3D(context, vertices, count);
    ASSERT_NE((HCollisionShape3D)0, hull);
    memset(vertices, 0, sizeof(vertices));

    Actor actor;
    actor.m_Transform.SetIdentity();
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_KINEMATIC;
    def.m_Mass = 0;
    def.m_UserData = &actor;
    EXPECT_EQ((HCollisionObject3D)0, NewCollisionObject3D(world, def, &hull, 1));

    actor.m_Transform.SetScale(Vector3(100, 100, 150));
    Vector3 translation(1, 2, 3);
    Quat rotation(0, 0, 1, 0);
    HCollisionObject3D object = NewCollisionObject3D(world, def, &hull, &translation, &rotation, 1);
    ASSERT_NE((HCollisionObject3D)0, object);
    DeleteCollisionShape3D(hull);
    Matrix4 local(rotation, translation);
    CheckHullVertices(object, dmTransform::ToMatrix4(actor.m_Transform) * local, corners, 4, params.m_Scale);
    actor.m_Transform.SetScale(Vector3(150, 150, 100));
    StepWorldContext step;
    step.m_DT = 1.0f / 60.0f;
    StepWorld3D(world, step);
    CheckHullVertices(object, dmTransform::ToMatrix4(actor.m_Transform) * local, corners, 4, params.m_Scale);

    DeleteCollisionObject3D(world, object);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// Replacing one shape in a symmetric compound preserves its center of mass and response to force.
TEST(Box3D, ReplaceCompoundShapeMass)
{
    HContext3D context = NewContext3D(NewContextParams());
    HWorld3D world = NewWorld3D(context, NewWorldParams());
    HCollisionShape3D shapes[] = { NewSphereShape3D(context, 1), NewSphereShape3D(context, 1) };
    Vector3 offsets[] = { Vector3(-2, 0, 0), Vector3(2, 0, 0) };
    CollisionObjectData def;
    HCollisionObject3D object = NewCollisionObject3D(world, def, shapes, offsets, 0, 2);
    b3BodyId id = *(b3BodyId*)GetCollisionObjectContext3D(object);
    HCollisionShape3D replacement = NewSphereShape3D(context, 1);
    ReplaceShape3D(context, shapes[0], replacement);
    EXPECT_NEAR(0.0f, b3Body_GetLocalCenter(id).x, 0.0001f);
    EXPECT_NEAR(def.m_Mass, GetMass3D(object), 0.0001f);
    ApplyForce3D(context, object, Vector3(0, 60, 0), Point3(0, 0, 0));
    StepWorldContext step;
    step.m_DT = 1.0f / 60.0f;
    StepWorld3D(world, step);
    EXPECT_NEAR(0.0f, Length(GetAngularVelocity3D(context, object)), 0.0001f);

    DeleteCollisionObject3D(world, object);
    DeleteCollisionShape3D(replacement);
    DeleteCollisionShape3D(shapes[0]);
    DeleteCollisionShape3D(shapes[1]);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// Small signed instance scales keep the authored hull dimensions on each axis.
TEST(Box3D, SmallHullScale)
{
    HContext3D context = NewContext3D(NewContextParams());
    NewWorldParams world_params;
    world_params.m_GetWorldTransformCallback = ReadPose;
    HWorld3D world = NewWorld3D(context, world_params);
    const float vertices[] = { 0, 0, 0, 1000, 0, 0, 0, 2, 0, 0, 0, 3 };
    HCollisionShape3D hull = NewConvexHullShape3D(context, vertices, 4);
    ASSERT_NE((HCollisionShape3D)0, hull);
    Actor actor;
    actor.m_Transform.SetIdentity();
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_STATIC;
    def.m_Mass = 0.0f;
    def.m_UserData = &actor;
    const float scales[] = { 0.001f, -0.001f };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(scales); ++i)
    {
        actor.m_Transform.SetScale(Vector3(scales[i], 1.0f, 1.0f));
        HCollisionObject3D object = NewCollisionObject3D(world, def, &hull, 1);
        ASSERT_NE((HCollisionObject3D)0, object);
        CheckHullVertices(object, dmTransform::ToMatrix4(actor.m_Transform), vertices, 4, 1.0f);
        DeleteCollisionObject3D(world, object);
    }

    DeleteCollisionShape3D(hull);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// Gravity moves a mirrored dynamic hull without changing its authored rotation on writeback.
TEST(Box3D, MirroredDynamicRotation)
{
    HContext3D context = NewContext3D(NewContextParams());
    NewWorldParams world_params;
    world_params.m_GetWorldMatrixCallback = ReadMatrix;
    world_params.m_SetWorldTransformCallback = WritePose;
    HWorld3D world = NewWorld3D(context, world_params);
    Actor actor;
    Quat rotation = Quat::rotationZ(dmMath::DegToRad(45.0f));
    actor.m_Transform.SetIdentity();
    actor.m_Transform.SetRotation(rotation);
    actor.m_Transform.SetScale(Vector3(-2, 1, 1));
    actor.m_WorldMatrix = dmTransform::ToMatrix4(actor.m_Transform);
    CollisionObjectData def;
    def.m_UserData = &actor;
    HCollisionShape3D box = NewBoxShape3D(context, Vector3(0.5f));
    HCollisionObject3D object = NewCollisionObject3D(world, def, &box, 1);
    ASSERT_NE((HCollisionObject3D)0, object);

    StepWorldContext step;
    step.m_DT = 1.0f / 60.0f;
    StepWorld3D(world, step);
    EXPECT_LT(actor.m_Transform.GetTranslation().getY(), 0.0f);
    EXPECT_NEAR(1.0f, fabsf(dot(rotation, actor.m_Transform.GetRotation())), 0.000001f);

    DeleteCollisionObject3D(world, object);
    DeleteCollisionShape3D(box);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

static void CountEnter(const TriggerEnter& event, void* count)
{
    ++*(int*)count;
}

static void CountExit(const TriggerExit& event, void* count)
{
    ++*(int*)count;
}

// An object overlapping two shapes of a trigger exits only after leaving the last shape.
TEST(Box3D, CompoundTrigger)
{
    NewContextParams params;
    params.m_TriggerOverlapCapacity = 1;
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldTransformCallback = ReadPose;
    HWorld3D world = NewWorld3D(context, world_params);
    Actor trigger, visitor;
    trigger.m_Transform.SetIdentity();
    visitor.m_Transform.SetIdentity();
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_TRIGGER;
    def.m_Mass = 0;
    def.m_UserData = &trigger;
    HCollisionShape3D sphere = NewSphereShape3D(context, 1.0f);
    HCollisionShape3D shapes[] = { sphere, sphere };
    Vector3 offsets[] = { Vector3(-1, 0, 0), Vector3(1, 0, 0) };
    HCollisionObject3D sensor = NewCollisionObject3D(world, def, shapes, offsets, 0, 2);
    def.m_Type = COLLISION_OBJECT_TYPE_STATIC;
    def.m_UserData = &visitor;
    HCollisionObject3D object = NewCollisionObject3D(world, def, &sphere, 1);
    int entered = 0, exited = 0;
    StepWorldContext step;
    step.m_DT = 1.0f / 60.0f;
    step.m_TriggerEnteredCallback = CountEnter;
    step.m_TriggerEnteredUserData = &entered;
    step.m_TriggerExitedCallback = CountExit;
    step.m_TriggerExitedUserData = &exited;
    StepWorld3D(world, step);
    EXPECT_EQ(1, entered);
    EXPECT_EQ(0, exited);
    trigger.m_Transform.SetTranslation(Vector3(1.5f, 0, 0));
    RefreshCollisionShape3D(world, sensor);
    StepWorld3D(world, step);
    EXPECT_EQ(1, entered);
    EXPECT_EQ(0, exited);
    trigger.m_Transform.SetTranslation(Vector3(4, 0, 0));
    StepWorld3D(world, step);
    EXPECT_EQ(1, entered);
    EXPECT_EQ(1, exited);

    DeleteCollisionObject3D(world, object);
    DeleteCollisionObject3D(world, sensor);
    DeleteCollisionShape3D(sphere);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

static bool MeshContact(const ContactPoint& point, void* count)
{
    EXPECT_NEAR(1.0f, point.m_Normal.getY(), 0.0001f);
    EXPECT_NEAR(0.25f, point.m_Distance, 0.0001f);
    EXPECT_NEAR(2.0f, point.m_PositionA.getY(), 0.0001f);
    EXPECT_NEAR(1.75f, point.m_PositionB.getY(), 0.0001f);
    ++*(int*)count;
    return true;
}

// Changing a kinematic pose always moves the body. Runtime rescaling requires the project setting.
TEST(Box3D, KinematicScaleSetting)
{
    for (int allow = 0; allow <= 1; ++allow)
    {
        NewContextParams params;
        params.m_AllowDynamicTransforms = allow;
        HContext3D context = NewContext3D(params);
        NewWorldParams world_params;
        world_params.m_GetWorldTransformCallback = ReadPose;
        HWorld3D world = NewWorld3D(context, world_params);
        Actor actor;
        actor.m_Transform.SetIdentity();
        actor.m_Transform.SetScale(Vector3(2));
        CollisionObjectData def;
        def.m_Type = COLLISION_OBJECT_TYPE_KINEMATIC;
        def.m_Mass = 0;
        def.m_UserData = &actor;
        HCollisionShape3D sphere = NewSphereShape3D(context, 1);
        HCollisionObject3D object = NewCollisionObject3D(world, def, &sphere, 1);
        b3BodyId id = *(b3BodyId*)GetCollisionObjectContext3D(object);
        StepWorldContext step;
        step.m_DT = 1.0f / 60.0f;
        for (int i = 0; i < 2; ++i)
        {
            if (i == 1)
            {
                SetEnabled3D(world, object, false);
            }

            float scale = 3.0f + i;
            actor.m_Transform.SetScale(Vector3(scale));
            actor.m_Transform.SetTranslation(Vector3(scale, 0, 0));
            SetEnabled3D(world, object, true);
            StepWorld3D(world, step);
            b3ShapeId shape;
            ASSERT_EQ(1, b3Body_GetShapes(id, &shape, 1));
            EXPECT_NEAR(allow ? scale : 2.0f, b3Shape_GetSphere(shape).radius, 0.0001f);
            EXPECT_NEAR(scale, GetWorldPosition3D(context, object).getX(), 0.0001f);
        }

        DeleteCollisionObject3D(world, object);
        DeleteCollisionShape3D(sphere);
        DeleteWorld3D(context, world);
        DeleteContext3D(context);
    }
}

// Differently scaled instances of one off-center triangle stay at their authored positions.
TEST(Box3D, SmallMeshScale)
{
    NewContextParams params;
    params.m_Scale = 0.01f;
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldTransformCallback = ReadPose;
    HWorld3D world = NewWorld3D(context, world_params);
    const float vertices[] = { 120, 0, -30, 150, 0, 30, 180, 0, -30 };
    const uint32_t indices[] = { 0, 1, 2 };
    HCollisionShape3D mesh = NewTriangleMeshShape3D(context, vertices, 3, indices, 3, COLLISION_OBJECT_TYPE_STATIC);
    const float scales[] = { 0.005f, 0.5f, 1.0f };
    Actor actors[DM_ARRAY_SIZE(scales)];
    HCollisionObject3D objects[DM_ARRAY_SIZE(scales)];
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_STATIC;
    def.m_Mass = 0;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(scales); ++i)
    {
        actors[i].m_Transform.SetIdentity();
        actors[i].m_Transform.SetScale(Vector3(scales[i], 1, 1));
        def.m_UserData = &actors[i];
        objects[i] = NewCollisionObject3D(world, def, &mesh, 1);
        ASSERT_NE((HCollisionObject3D)0, objects[i]);
    }

    DeleteCollisionShape3D(mesh);
    RefreshCollisionShape3D(world, objects[0]);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(scales); ++i)
    {
        float x = 150.0f * scales[i];
        RayCastRequest ray;
        ray.m_From = Point3(x, 10, 0);
        ray.m_To = Point3(x, -10, 0);
        dmArray<RayCastResponse> hits;
        RayCast3D(world, ray, hits);
        ASSERT_EQ(1U, hits.Size());
        EXPECT_EQ((void*)&actors[i], hits[0].m_CollisionObjectUserData);
        DeleteCollisionObject3D(world, objects[i]);
    }

    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// All-hits rays report each front-facing triangle of the same mesh in distance order.
TEST(Box3D, RayCastAllMeshTriangles)
{
    NewContextParams params;
    params.m_Scale = 0.25f;
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldTransformCallback = ReadPose;
    HWorld3D world = NewWorld3D(context, world_params);
    const float vertices[] = { -1, 0, -1, 0, 0, 1, 1, 0, -1,
                               -1, 1, -1, 0, 1, 1, 1, 1, -1,
                               -1, 2, -1, 0, 2, 1, 1, 2, -1, 2, 0, 1 };
    const uint32_t indices[] = { 0, 1, 2, 3, 5, 4, 6, 7, 8, 2, 1, 9 };
    HCollisionShape3D mesh = NewTriangleMeshShape3D(context, vertices, DM_ARRAY_SIZE(vertices) / 3, indices, DM_ARRAY_SIZE(indices), COLLISION_OBJECT_TYPE_STATIC);
    Actor actor;
    actor.m_Transform.SetIdentity();
    actor.m_Transform.SetTranslation(Vector3(10, 4, 0));
    actor.m_Transform.SetRotation(Quat(0, 0, 1, 0));
    actor.m_Transform.SetScale(Vector3(2, 3, 1));
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_STATIC;
    def.m_Mass = 0;
    def.m_UserData = &actor;
    HCollisionObject3D object = NewCollisionObject3D(world, def, &mesh, 1);
    RayCastRequest ray;
    ray.m_From = Point3(10, -5, 0);
    ray.m_To = Point3(10, 7, 0);
    ray.m_ReturnAllResults = false;
    dmArray<RayCastResponse> hits;
    RayCast3D(world, ray, hits);
    ASSERT_EQ(1U, hits.Size());
    EXPECT_NEAR(0.25f, hits[0].m_Fraction, 0.0001f);

    ray.m_ReturnAllResults = true;
    RayCast3D(world, ray, hits);
    ASSERT_EQ(2U, hits.Size());
    EXPECT_NEAR(0.25f, hits[0].m_Fraction, 0.0001f);
    EXPECT_NEAR(0.75f, hits[1].m_Fraction, 0.0001f);
    EXPECT_NEAR(4.0f, hits[1].m_Position.getY(), 0.0001f);
    EXPECT_NEAR(-1.0f, hits[1].m_Normal.getY(), 0.0001f);
    EXPECT_EQ((void*)&actor, hits[1].m_CollisionObjectUserData);
    EXPECT_EQ(def.m_Group, hits[1].m_CollisionObjectGroup);

    ray.m_To = hits[1].m_Position;
    RayCast3D(world, ray, hits);
    EXPECT_EQ(1U, hits.Size());

    // At x = 9 the ray hits the shared edge of two coplanar triangles.
    ray.m_From = Point3(9, -5, 0);
    ray.m_To = Point3(9, 7, 0);
    RayCast3D(world, ray, hits);
    ASSERT_EQ(3U, hits.Size());
    EXPECT_NEAR(0.75f, hits[1].m_Fraction, 0.0001f);
    EXPECT_NEAR(0.75f, hits[2].m_Fraction, 0.0001f);

    DeleteCollisionObject3D(world, object);
    DeleteCollisionShape3D(mesh);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// A thin triangle returns the same face normal as the closest hit and as an additional mesh hit.
TEST(Box3D, ThinMeshTriangleRayNormal)
{
    HContext3D context = NewContext3D(NewContextParams());
    HWorld3D world = NewWorld3D(context, NewWorldParams());
    // The thin triangle lies on x = z. A second triangle at x = 9 can be hit first.
    const float vertices[] = { 0, 0, 0, 10.1f, 10, 10.1f, 20.2f, 19.9999f, 20.2f,
                               9, 6, 6, 9, 10, 6, 9, 6, 10 };
    const uint32_t indices[] = { 0, 1, 2, 3, 4, 5 };
    HCollisionShape3D mesh = NewTriangleMeshShape3D(context, vertices, 6, indices, 6, COLLISION_OBJECT_TYPE_STATIC);
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_STATIC;
    def.m_Mass = 0;
    HCollisionObject3D object = NewCollisionObject3D(world, def, &mesh, 1);
    RayCastRequest ray;
    ray.m_From = Point3(8, 7.499975f, 7.575f);
    ray.m_To = Point3(5, 7.499975f, 7.575f);
    dmArray<RayCastResponse> hits;
    RayCast3D(world, ray, hits);
    ASSERT_EQ(1U, hits.Size());
    Vector3 normal = hits[0].m_Normal;

    ray.m_From.setX(10);
    ray.m_ReturnAllResults = true;
    RayCast3D(world, ray, hits);
    ASSERT_EQ(2U, hits.Size());
    EXPECT_NEAR(0.0f, Length(hits[1].m_Normal - normal), 0.00001f);

    DeleteCollisionObject3D(world, object);
    DeleteCollisionShape3D(mesh);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// A diagonal ray collects all crossed leaves of a mesh BVH and skips off-ray triangles.
TEST(Box3D, DiagonalRayAcrossMesh)
{
    HContext3D context = NewContext3D(NewContextParams());
    HWorld3D world = NewWorld3D(context, NewWorldParams());
    const uint32_t count = 32;
    float vertices[9 * count];
    uint32_t indices[3 * count];
    for (uint32_t i = 0; i < count; ++i)
    {
        float y = (float)i;
        float x = i % 2 == 0 ? y : y + 6.0f;
        float triangle[] = { x - 1, y, -1, x, y, 1, x + 1, y, -1 };
        memcpy(vertices + 9 * i, triangle, sizeof(triangle));
    }

    for (uint32_t i = 0; i < DM_ARRAY_SIZE(indices); ++i)
    {
        indices[i] = i;
    }

    HCollisionShape3D mesh = NewTriangleMeshShape3D(context, vertices, 3 * count, indices, 3 * count, COLLISION_OBJECT_TYPE_STATIC);
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_STATIC;
    def.m_Mass = 0;
    HCollisionObject3D object = NewCollisionObject3D(world, def, &mesh, 1);
    RayCastRequest ray;
    ray.m_ReturnAllResults = true;
    ray.m_From = Point3(count, count, 0);
    ray.m_To = Point3(-1, -1, 0);
    dmArray<RayCastResponse> hits;
    RayCast3D(world, ray, hits);
    ASSERT_EQ(count / 2, hits.Size());
    for (uint32_t i = 0; i < hits.Size(); ++i)
    {
        EXPECT_NEAR((float)(count - 2 * (i + 1)), hits[i].m_Position.getY(), 0.0001f);
    }

    DeleteCollisionObject3D(world, object);
    DeleteCollisionShape3D(mesh);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// A tiny source triangle remains available to a large instance at a small physics scale.
TEST(Box3D, SmallMeshTriangle)
{
    NewContextParams params;
    params.m_Scale = 0.01f;
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldTransformCallback = ReadPose;
    HWorld3D world = NewWorld3D(context, world_params);
    const float vertices[] = { -0.01f, 0, -0.01f, 0, 0, 0.01f, 0.01f, 0, -0.01f };
    const uint32_t indices[] = { 0, 1, 2 };
    HCollisionShape3D mesh = NewTriangleMeshShape3D(context, vertices, 3, indices, 3, COLLISION_OBJECT_TYPE_STATIC);
    ASSERT_NE((HCollisionShape3D)0, mesh);
    Actor actor;
    actor.m_Transform.SetIdentity();
    actor.m_Transform.SetScale(Vector3(100));
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_STATIC;
    def.m_Mass = 0;
    def.m_UserData = &actor;
    HCollisionObject3D object = NewCollisionObject3D(world, def, &mesh, 1);
    RayCastRequest ray;
    ray.m_From = Point3(0, 1, 0);
    ray.m_To = Point3(0, -1, 0);
    dmArray<RayCastResponse> hits;
    RayCast3D(world, ray, hits);
    EXPECT_EQ(1U, hits.Size());
    DeleteCollisionObject3D(world, object);
    DeleteCollisionShape3D(mesh);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// Mesh visitors enter and exit once per body, even for compound sensors with overlapping shapes.
TEST(Box3D, MeshTrigger)
{
    NewContextParams params;
    params.m_TriggerOverlapCapacity = 1;
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldTransformCallback = ReadPose;
    HWorld3D world = NewWorld3D(context, world_params);
    const float vertices[] = { -5, 0, -5, 0, 0, 5, 5, 0, -5 };
    const uint32_t indices[] = { 0, 1, 2 };
    HCollisionShape3D mesh = NewTriangleMeshShape3D(context, vertices, 3, indices, 3, COLLISION_OBJECT_TYPE_STATIC);
    Actor floor, trigger;
    floor.m_Transform.SetIdentity();
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_STATIC;
    def.m_Mass = 0;
    def.m_UserData = &floor;
    HCollisionObject3D platform = NewCollisionObject3D(world, def, &mesh, 1);
    DeleteCollisionShape3D(mesh);
    HCollisionShape3D shapes[] = { NewSphereShape3D(context, 0.5f), NewCapsuleShape3D(context, 0.5f, 1), NewBoxShape3D(context, Vector3(0.5f)) };
    def.m_Type = COLLISION_OBJECT_TYPE_TRIGGER;
    def.m_UserData = &trigger;
    StepWorldContext step;
    step.m_DT = 1.0f / 60.0f;
    step.m_TriggerEnteredCallback = CountEnter;
    step.m_TriggerExitedCallback = CountExit;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(shapes); ++i)
    {
        int entered = 0, exited = 0;
        step.m_TriggerEnteredUserData = &entered;
        step.m_TriggerExitedUserData = &exited;
        trigger.m_Transform.SetIdentity();
        // Inside the mesh bounds but outside the triangle.
        trigger.m_Transform.SetTranslation(Vector3(4, 0.2f, 4));
        HCollisionShape3D pair[] = { shapes[i], shapes[i] };
        HCollisionObject3D sensor = NewCollisionObject3D(world, def, pair, 2);
        StepWorld3D(world, step);
        EXPECT_EQ(0, entered);
        trigger.m_Transform.SetTranslation(Vector3(0, 0.2f, 0));
        StepWorld3D(world, step);
        StepWorld3D(world, step);
        EXPECT_EQ(1, entered);
        EXPECT_EQ(0, exited);
        trigger.m_Transform.SetTranslation(Vector3(4, 0.2f, 4));
        StepWorld3D(world, step);
        EXPECT_EQ(1, exited);
        DeleteCollisionObject3D(world, sensor);
        DeleteCollisionShape3D(shapes[i]);
    }

    DeleteCollisionObject3D(world, platform);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// Kinematic spheres and hulls report contacts against a transformed triangle mesh.
TEST(Box3D, KinematicMeshContact)
{
    NewContextParams params;
    params.m_Scale = 0.5f;
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldTransformCallback = ReadPose;
    HWorld3D world = NewWorld3D(context, world_params);
    Actor floor, actor;
    floor.m_Transform.SetIdentity();
    floor.m_Transform.SetTranslation(Vector3(4, 2, -3));
    floor.m_Transform.SetRotation(Quat::rotationY(0.4f));
    floor.m_Transform.SetScale(Vector3(2, 1, 1));
    actor.m_Transform.SetIdentity();
    actor.m_Transform.SetTranslation(Vector3(100, 2.25f, -3));
    const float vertices[] = { -2, 0, -2, 0, 0, 2, 2, 0, -2 };
    const uint32_t indices[] = { 0, 1, 2 };
    HCollisionShape3D mesh = NewTriangleMeshShape3D(context, vertices, 3, indices, 3, COLLISION_OBJECT_TYPE_STATIC);
    HCollisionShape3D sphere = NewSphereShape3D(context, 0.5f);
    CollisionObjectData def;
    def.m_Type = COLLISION_OBJECT_TYPE_STATIC;
    def.m_Mass = 0;
    def.m_UserData = &floor;
    def.m_EventCollision = false;
    HCollisionObject3D platform = NewCollisionObject3D(world, def, &mesh, 1);
    def.m_Type = COLLISION_OBJECT_TYPE_KINEMATIC;
    def.m_UserData = &actor;
    def.m_EventCollision = true;
    def.m_EventContact = false;
    HCollisionObject3D object = NewCollisionObject3D(world, def, &sphere, 1);
    int contacts = 0;
    StepWorldContext step;
    step.m_DT = 1.0f / 60.0f;
    step.m_ContactPointCallback = MeshContact;
    step.m_ContactPointUserData = &contacts;
    actor.m_Transform.SetTranslation(Vector3(4, 2.25f, -3));
    Quat rotation = Quat::rotationZ(dmMath::DegToRad(90.0f));
    actor.m_Transform.SetRotation(rotation);
    SetLinearVelocity3D(context, object, Vector3(10.0f, 0.0f, 0.0f));
    SetAngularVelocity3D(context, object, Vector3(0.0f, 1.0f, 0.0f));
    StepWorld3D(world, step);
    EXPECT_NEAR(4.0f, GetWorldPosition3D(context, object).getX(), 0.0001f);
    EXPECT_NEAR(1.0f, fabsf(dot(rotation, GetWorldRotation3D(context, object))), 0.000001f);
    EXPECT_EQ(1, contacts);
    StepWorld3D(world, step);
    EXPECT_EQ(2, contacts);
    rotation = Quat::rotationZ(dmMath::DegToRad(120.0f));
    actor.m_Transform.SetRotation(rotation);
    StepWorld3D(world, step);
    EXPECT_GT(GetAngularVelocity3D(context, object).getZ(), 1.0f);
    EXPECT_NEAR(rotation.getZ(), GetWorldRotation3D(context, object).getZ(), 0.00001f);
    StepWorld3D(world, step);
    EXPECT_NEAR(0.0f, GetAngularVelocity3D(context, object).getZ(), 0.0001f);
    EXPECT_EQ(4, contacts);

    // Only the floor requested contact points. Now deliver only the sphere's collision event.
    Hits hits = { &floor, &actor, 0, 0 };
    step.m_ContactPointCallback = 0;
    step.m_CollisionCallback = Collision;
    step.m_CollisionUserData = &hits;
    StepWorld3D(world, step);
    EXPECT_EQ(1, hits.m_Collisions);

    DeleteCollisionObject3D(world, object);
    DeleteCollisionShape3D(sphere);

    actor.m_Transform.SetRotation(Quat::identity());
    HCollisionShape3D box = NewBoxShape3D(context, Vector3(0.5f));
    object = NewCollisionObject3D(world, def, &box, 1);
    step.m_ContactPointCallback = Contact;
    step.m_ContactPointUserData = &hits;
    StepWorld3D(world, step);
    EXPECT_GT(hits.m_Contacts, 0);
    EXPECT_EQ(2, hits.m_Collisions);

    DeleteCollisionObject3D(world, object);
    DeleteCollisionShape3D(box);
    DeleteCollisionObject3D(world, platform);
    DeleteCollisionShape3D(mesh);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// Native extensions can simulate bodies with private user data in the same world as collision components.
TEST(Box3D, ExtensionOwnedBody)
{
    NewContextParams params;
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldTransformCallback = ReadPose;
    world_params.m_SetWorldTransformCallback = WritePose;
    HWorld3D world = NewWorld3D(context, world_params);
    b3WorldId id = *(b3WorldId*)GetWorldContext3D(world);
    int native_data = 42;
    b3BodyDef native_def = b3DefaultBodyDef();
    native_def.type = b3_dynamicBody;
    native_def.position.x = 1.5f;
    native_def.userData = &native_data;
    b3BodyId native_body = b3CreateBody(id, &native_def);
    b3ShapeDef native_shape = b3DefaultShapeDef();
    native_shape.userData = &native_data;
    b3Sphere geometry = { b3Vec3_zero, 1.0f };
    b3CreateSphereShape(native_body, &native_shape, &geometry);

    Actor actor;
    actor.m_Transform.SetIdentity();
    CollisionObjectData def;
    def.m_UserData = &actor;
    HCollisionShape3D sphere = NewSphereShape3D(context, 1.0f);
    HCollisionObject3D component = NewCollisionObject3D(world, def, &sphere, 1);
    Hits hits = { &actor, &native_data, 0, 0 };
    StepWorldContext step;
    step.m_DT = 1.0f / 60.0f;
    step.m_CollisionCallback = Collision;
    step.m_CollisionUserData = &hits;
    StepWorld3D(world, step);
    EXPECT_EQ(0, hits.m_Collisions);
    b3ContactData contact;
    ASSERT_EQ(1, b3Body_GetContactData(native_body, &contact, 1));
    RayCastRequest ray;
    ray.m_From = Point3(4, 0, 0);
    ray.m_To = Point3(-4, 0, 0);
    ray.m_ReturnAllResults = true;
    dmArray<RayCastResponse> results;
    RayCast3D(world, ray, results);
    ASSERT_EQ(1u, results.Size());
    EXPECT_EQ((void*)&actor, results[0].m_CollisionObjectUserData);
    EXPECT_EQ(42, native_data);
    DeleteCollisionObject3D(world, component);
    DeleteCollisionShape3D(sphere);
    DeleteWorld3D(context, world);
    DeleteContext3D(context);
}

// A yawed cylinder resting on a box keeps its face contacts on the next collision query.
TEST(Box3D, SharedPrismAxisFaceContact)
{
    b3BoxHull floor = b3MakeBoxHull(2.0f, 0.5f, 2.0f);
    b3HullData* cylinder = b3CreateCylinder(1.0f, 0.5f, -0.5f, 8);
    ASSERT_NE((b3HullData*)0, cylinder);
    b3Transform pose = { { 0.3f, 0.98f, -0.1f }, b3MakeQuatFromAxisAngle(b3Vec3_axisY, 0.37f) };
    b3LocalManifoldPoint points[4];
    b3LocalManifold manifold = {};
    manifold.points = points;
    b3SATCache cache = {};
    for (int i = 0; i < 2; ++i)
    {
        b3CollideHulls(&manifold, 4, &floor.base, cylinder, pose, &cache);
        EXPECT_EQ(4, manifold.pointCount);
        EXPECT_NEAR(1.0f, manifold.normal.y, 0.0001f);
        EXPECT_EQ(i, (int)cache.hit);
        for (int j = 0; j < manifold.pointCount; ++j)
        {
            EXPECT_NEAR(-0.02f, points[j].separation, 0.0001f);
        }
    }

    b3DestroyHull(cylinder);
}

// Two differently rotated hulls can meet on edges even when their body rotations match.
TEST(Box3D, DifferentPrismAxesEdgeContact)
{
    b3Transform rotation_y = b3Transform_identity;
    rotation_y.q = b3MakeQuatFromAxisAngle(b3Vec3_axisY, 0.25f * B3_PI);
    b3Transform rotation_z = b3Transform_identity;
    rotation_z.q = b3MakeQuatFromAxisAngle(b3Vec3_axisZ, 0.25f * B3_PI);
    b3BoxHull a = b3MakeTransformedBoxHull(0.5f, 0.5f, 0.5f, rotation_y);
    b3BoxHull b = b3MakeTransformedBoxHull(0.5f, 0.5f, 0.5f, rotation_z);
    b3Transform pose = b3Transform_identity;
    pose.p.x = 1.4f;

    b3LocalManifoldPoint points[4];
    b3LocalManifold manifold = {};
    manifold.points = points;
    b3SATCache cache = {};
    b3CollideHulls(&manifold, 4, &a.base, &b.base, pose, &cache);
    ASSERT_EQ(1, manifold.pointCount);
    EXPECT_EQ((int)b3_edgePairAxis, (int)cache.type);
    EXPECT_NEAR(1.0f, manifold.normal.x, 0.0001f);
    EXPECT_NEAR(1.4f - sqrtf(2.0f), points[0].separation, 0.0001f);
}
