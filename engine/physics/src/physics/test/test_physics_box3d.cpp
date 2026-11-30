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

#include <jc_test/jc_test.h>
#include <dlib/transform.h>
#include <dlib/array.h>
#include <dlib/math.h>
#include "../physics.h"
#include "../box3d/physics_box3d.h"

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

static void Simulate(bool subscribe_floor, bool subscribe_ball, bool component_events)
{
    NewContextParams params;
    params.m_Scale = 0.5f;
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
    SetBox3DComponentEvents(wid, component_events);
    int native_hits = 0;
    for (int i = 0; i < 90; ++i)
    {
        StepWorld3D(world, step);
        native_hits += b3World_GetContactEvents(wid).hitCount;
    }

    ASSERT_NEAR(1.0f, ball.m_Transform.GetTranslation().getY(), 0.035f);
    int expected = subscribe_floor || subscribe_ball ? 1 : 0;
    ASSERT_EQ(expected, native_hits);
    if (component_events && expected)
    {
        ASSERT_GT(hits.m_Collisions, 1);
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
    Simulate(false, true, true);
}

// Two subscribing components produce one collision callback per touching pair and step.
TEST(Box3D, BothComponentsSubscribe)
{
    Simulate(true, true, true);
}

// Turning both subscriptions off suppresses callbacks while preserving the physical collision.
TEST(Box3D, UnsubscribedContact)
{
    Simulate(false, false, true);
}

// A native observer still receives the hit after component event delivery is disabled.
TEST(Box3D, NativeEventsOnly)
{
    Simulate(true, true, false);
}

// Factory-created bodies retain their assigned motion through enable and update their game object.
TEST(Box3D, BodyMotionBeforeEnable)
{
    NewContextParams params;
    params.m_Scale = 0.25f;
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldTransformCallback = ReadPose;
    world_params.m_SetWorldTransformCallback = WritePose;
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
    SetBox3DAwake(id, false);

    const Vector3 position(2.0f, -4.0f, 8.0f);
    const Quat rotation = Quat::rotationY(0.7f);
    const Vector3 linear_velocity(-3.0f, 5.0f, 1.0f);
    const Vector3 angular_velocity(1.0f, 2.0f, -1.0f);
    b3Pos native_position = { position.getX() * params.m_Scale, position.getY() * params.m_Scale, position.getZ() * params.m_Scale };
    SetBox3DTransform(id, native_position, b3MakeQuatFromAxisAngle(b3Vec3_axisY, 0.7f));
    SetLinearVelocity3D(context, object, linear_velocity);
    SetAngularVelocity3D(context, object, angular_velocity);
    ASSERT_FALSE(b3Body_IsEnabled(id));
    ASSERT_NEAR(0.0f, Length(actor.m_Transform.GetTranslation() - position), 0.0001f);
    ASSERT_NEAR(1.0f, dot(actor.m_Transform.GetRotation(), rotation), 0.0001f);
    for (int enabled = 0; enabled <= 1; ++enabled)
    {
        SetEnabled3D(world, object, enabled != 0);
        ASSERT_NEAR(0.0f, Length(Vector3(GetWorldPosition3D(context, object)) - position), 0.0001f);
        ASSERT_NEAR(1.0f, dot(GetWorldRotation3D(context, object), rotation), 0.0001f);
        ASSERT_NEAR(0.0f, Length(GetLinearVelocity3D(context, object) - linear_velocity), 0.0001f);
        ASSERT_NEAR(0.0f, Length(GetAngularVelocity3D(context, object) - angular_velocity), 0.0001f);
    }

    ASSERT_TRUE(b3Body_IsAwake(id));
    SetEnabled3D(world, object, false);
    EXPECT_EQ(0.0f, Length(GetLinearVelocity3D(context, object)));
    EXPECT_EQ(0.0f, Length(GetAngularVelocity3D(context, object)));
    actor.m_Transform.SetTranslation(Vector3(5, 6, 7));
    SetBox3DAwake(id, false);
    SetLinearVelocity3D(context, object, Vector3(3, 0, 0));
    SetEnabled3D(world, object, true);
    EXPECT_NEAR(5.0f, GetWorldPosition3D(context, object).getX(), 0.0001f);
    EXPECT_NEAR(3.0f, GetLinearVelocity3D(context, object).getX(), 0.0001f);

    DeleteCollisionObject3D(world, object);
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
    HContext3D context = NewContext3D(params);
    NewWorldParams world_params;
    world_params.m_GetWorldMatrixCallback = ReadMatrix;
    HWorld3D world = NewWorld3D(context, world_params);
    const float vertices[] = { 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 3 };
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

// A kinematic sphere reaches the mesh on a teleport and follows subsequent authored rotations.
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
    DeleteCollisionObject3D(world, platform);
    DeleteCollisionShape3D(sphere);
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
