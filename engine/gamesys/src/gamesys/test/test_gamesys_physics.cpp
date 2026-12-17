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

#include <test_script.h>
#include <stddef.h>
#include <stdlib.h>
#include <dlib/dstrings.h>
#include <dlib/time.h>
#include <dlib/thread.h>
#include <gamesys/components/comp_collision_object.h>
#include <gamesys/physics_ddf.h>

#include "components/box2d/comp_collision_object_box2d.h"
#include "components/bullet3d/comp_collision_object_bullet3d.h"
#include "gamesys_private.h"
#include "scripts/bullet3d/script_bullet3d.h"
#include "test_gamesys.h"

#if defined(DM_PHYSICS_BOX2D_V3)
#include <physics/box2d/box2d_physics.h>
#else
#include <Box2D/Box2D.h>
#include <physics/box2d_defold/box2d_defold_physics.h>
#endif

using namespace dmVMath;

static void AssertLua(lua_State* L, const char* source)
{
    int result = luaL_dostring(L, source);
    if (result != 0)
    {
        dmLogError("Lua assertion failed: %s", lua_tostring(L, -1));
        lua_pop(L, 1);
    }
    ASSERT_EQ(0, result);
}

struct PhysicsCallbackTestInstance
{
    int      m_ContextTableRef;
    uint32_t m_UniqueScriptId;
};

static int GetPhysicsCallbackTestContextTableRef(lua_State* L)
{
    PhysicsCallbackTestInstance* instance = (PhysicsCallbackTestInstance*) lua_touserdata(L, 1);
    lua_pushnumber(L, instance->m_ContextTableRef);
    return 1;
}

static int GetPhysicsCallbackTestUniqueScriptId(lua_State* L)
{
    PhysicsCallbackTestInstance* instance = (PhysicsCallbackTestInstance*) lua_touserdata(L, 1);
    lua_pushinteger(L, instance->m_UniqueScriptId);
    return 1;
}

static int IsPhysicsCallbackTestInstanceValid(lua_State* L)
{
    lua_pushboolean(L, lua_touserdata(L, 1) != 0);
    return 1;
}

static const luaL_reg PHYSICS_CALLBACK_TEST_INSTANCE_METHODS[] =
{
    { 0, 0 }
};

static const luaL_reg PHYSICS_CALLBACK_TEST_INSTANCE_META[] =
{
    { dmScript::META_TABLE_IS_VALID, IsPhysicsCallbackTestInstanceValid },
    { dmScript::META_GET_INSTANCE_CONTEXT_TABLE_REF, GetPhysicsCallbackTestContextTableRef },
    { dmScript::META_GET_UNIQUE_SCRIPT_ID, GetPhysicsCallbackTestUniqueScriptId },
    { 0, 0 }
};

struct PhysicsTestCallback
{
    dmScript::LuaCallbackInfo* m_Callback;
    int                        m_InstanceRef;
    int                        m_ContextTableRef;
    int                        m_PreviousInstanceRef;
};

static PhysicsTestCallback CreatePhysicsTestCallback(lua_State* L, const char* function_name)
{
    dmScript::GetInstance(L);
    int previous_instance_ref = dmScript::Ref(L, LUA_REGISTRYINDEX);

    dmScript::RegisterUserType(L, "PhysicsCallbackTestInstance",
                               PHYSICS_CALLBACK_TEST_INSTANCE_METHODS,
                               PHYSICS_CALLBACK_TEST_INSTANCE_META);

    PhysicsCallbackTestInstance* instance = (PhysicsCallbackTestInstance*) lua_newuserdata(L, sizeof(PhysicsCallbackTestInstance));
    luaL_getmetatable(L, "PhysicsCallbackTestInstance");
    lua_setmetatable(L, -2);
    lua_newtable(L);
    instance->m_ContextTableRef = dmScript::Ref(L, LUA_REGISTRYINDEX);
    instance->m_UniqueScriptId = dmScript::GenerateUniqueScriptId();
    int instance_ref = dmScript::Ref(L, LUA_REGISTRYINDEX);

    lua_rawgeti(L, LUA_REGISTRYINDEX, instance_ref);
    dmScript::SetInstance(L);

    lua_getglobal(L, function_name);
    dmScript::LuaCallbackInfo* callback = dmScript::CreateCallback(L, -1);
    lua_pop(L, 1);

    PhysicsTestCallback result = { callback, instance_ref, instance->m_ContextTableRef, previous_instance_ref };
    return result;
}

static void DestroyPhysicsTestCallback(lua_State* L, PhysicsTestCallback* callback)
{
    dmScript::DestroyCallback(callback->m_Callback);
    dmScript::Unref(L, LUA_REGISTRYINDEX, callback->m_InstanceRef);
    dmScript::Unref(L, LUA_REGISTRYINDEX, callback->m_ContextTableRef);

    lua_rawgeti(L, LUA_REGISTRYINDEX, callback->m_PreviousInstanceRef);
    dmScript::SetInstance(L);
    dmScript::Unref(L, LUA_REGISTRYINDEX, callback->m_PreviousInstanceRef);
}

static void RunPhysicsScriptTest(dmResource::HFactory factory, dmGameObject::HCollection collection, dmGameObject::UpdateContext* update_context,
                                 dmScript::HContext script_context, const char* prototype_path, const char* instance_path)
{
    dmHashEnableReverseHash(true);
    lua_State* L = dmScript::GetLuaState(script_context);

    dmGameObject::HInstance go = Spawn(factory, collection, prototype_path, dmHashString64(instance_path), 0,
                                       Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    bool tests_done = false;
    uint32_t update_count = 0;
    // Bound script-driven tests so a missing tests_done signal fails instead of hanging.
    const uint32_t max_update_count = 60;
    while (!tests_done && update_count++ < max_update_count)
    {
        ASSERT_TRUE(dmGameObject::Update(collection, update_context));
        ASSERT_TRUE(dmGameObject::PostUpdate(collection));

        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }
    ASSERT_TRUE(tests_done);

    ASSERT_TRUE(dmGameObject::Final(collection));
}

/* Physics joints */
TEST_F(ComponentTest, JointTest)
{
    /* Setup:
    ** joint_test_a
    ** - [collisionobject] collision_object/joint_test_sphere.collisionobject
    ** - [script] collision_object/joint_test.script
    ** joint_test_b
    ** - [collisionobject] collision_object/joint_test_sphere.collisionobject
    ** joint_test_c
    ** - [collisionobject] collision_object/joint_test_static_floor.collisionobject
    */

    dmHashEnableReverseHash(true);
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    const char* path_joint_test_a = "/collision_object/joint_test_a.goc";
    const char* path_joint_test_b = "/collision_object/joint_test_b.goc";
    const char* path_joint_test_c = "/collision_object/joint_test_c.goc";

    dmhash_t hash_go_joint_test_a = dmHashString64("/joint_test_a");
    dmhash_t hash_go_joint_test_b = dmHashString64("/joint_test_b");
    dmhash_t hash_go_joint_test_c = dmHashString64("/joint_test_c");

    dmGameObject::HInstance go_c = Spawn(m_Factory, m_Collection, path_joint_test_c, hash_go_joint_test_c, 0, Point3(0, -100, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_c);

    dmGameObject::HInstance go_b = Spawn(m_Factory, m_Collection, path_joint_test_b, hash_go_joint_test_b, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_b);

    dmGameObject::HInstance go_a = Spawn(m_Factory, m_Collection, path_joint_test_a, hash_go_joint_test_a, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_a);

    // Iteration 1: Handle proxy enable and input acquire messages from input_consume_no.script
    bool tests_done = false;
    while (!tests_done)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

        // check if tests are done
        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));

}

TEST_F(ComponentTest, Box2DApiTest)
{
    RunPhysicsScriptTest(m_Factory, m_Collection, &m_UpdateContext, m_ScriptContext,
                         "/collision_object/box2d_test.goc", "/box2d_test");
}

TEST_F(ComponentTest, Box2DWorldApiTest)
{
    /* Intent: verify b2d.world query and cast wrappers.
    ** Setup: one scripted dynamic collision object creates an isolated shape.
    ** Expected: b2d.world overlap and cast wrappers identify that shape/fixture
    ** at the expected approximate hit position and fraction.
    */
    RunPhysicsScriptTest(m_Factory, m_Collection, &m_UpdateContext, m_ScriptContext,
                         "/collision_object/box2d_world_test.goc", "/box2d_world_test");
}

TEST_F(ComponentTest, Box2DShapeApiTest)
{
    /* Intent: verify shape-facing Box2D Lua wrappers.
    ** Setup: one scripted dynamic collision object owns the tested shape/fixture.
    ** Expected: v2 fixture shape helpers and v3 body/shape-id helpers round-trip
    ** properties, ownership and derived data, then report invalid handles after destroy.
    */
    RunPhysicsScriptTest(m_Factory, m_Collection, &m_UpdateContext, m_ScriptContext,
                         "/collision_object/box2d_shape_test.goc", "/box2d_shape_test");
}

TEST_F(ComponentTest, Box2DChainApiTest)
{
    /* Intent: verify v3 chain userdata and segment-shape integration.
    ** Setup: one scripted static collision object creates v3 chains far from base geometry.
    ** Expected: v3 chain userdata, segment shapes, world casts and destroy invalidation
    ** behave consistently; v2 exposes no native chain userdata API.
    */
    RunPhysicsScriptTest(m_Factory, m_Collection, &m_UpdateContext, m_ScriptContext,
                         "/collision_object/box2d_chain_test.goc", "/box2d_chain_test");
}

class CollisionShapeScale3DTest : public Bullet3DComponentTest
{
    void SetUp() override
    {
        SetContentFolder("collision_object_3d");
        m_projectOptions.m_Scale = (float)atof(GetParam());
        ScriptBaseTest::SetUp();
    }
};

// Verify Lua shape reads/writes and native Bullet sizes at non-unit scales, guarding against #11636.
TEST_P(CollisionShapeScale3DTest, GetSetCollisionShape)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/collision_object_3d/get_set_shape_3d.goc",
                                      dmHashString64("/get_set_shape_3d"), 0, Point3(0, 0, 0),
                                      Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    uint32_t component_type = 0;
    dmGameObject::HComponent component = 0;
    dmGameObject::HComponentWorld component_world = 0;
    ASSERT_EQ(dmGameObject::RESULT_OK,
              dmGameObject::GetComponent(go, dmHashString64("collisionobject"), &component_type, &component, &component_world));
    btCollisionObject* object = (btCollisionObject*)dmGameSystem::CompCollisionObjectGetBullet3DCollisionObject(component);
    ASSERT_NE((void*)0, object);
    ASSERT_EQ(COMPOUND_SHAPE_PROXYTYPE, object->getCollisionShape()->getShapeType());
    btCompoundShape* compound = (btCompoundShape*)object->getCollisionShape();
    ASSERT_EQ(3, compound->getNumChildShapes());

    const float scale = m_projectOptions.m_Scale;
    btSphereShape* sphere = (btSphereShape*)compound->getChildShape(0);
    ASSERT_EQ(SPHERE_SHAPE_PROXYTYPE, sphere->getShapeType());
    ASSERT_NEAR(5.0f * scale, sphere->getRadius(), 0.00001f);
    btBoxShape* box = (btBoxShape*)compound->getChildShape(1);
    ASSERT_EQ(BOX_SHAPE_PROXYTYPE, box->getShapeType());
    ASSERT_NEAR(6.0f * scale, box->getHalfExtentsWithMargin().x(), 0.00001f);
    ASSERT_NEAR(9.0f * scale, box->getHalfExtentsWithMargin().y(), 0.00001f);
    ASSERT_NEAR(12.0f * scale, box->getHalfExtentsWithMargin().z(), 0.00001f);
    btCapsuleShape* capsule = (btCapsuleShape*)compound->getChildShape(2);
    ASSERT_EQ(CAPSULE_SHAPE_PROXYTYPE, capsule->getShapeType());
    ASSERT_NEAR(3.0f * scale, capsule->getRadius(), 0.00001f);
    ASSERT_NEAR(7.0f * scale, capsule->getHalfHeight(), 0.00001f);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

static const char* collision_shape_scales[] = {"1.0", "0.1", "0.01"};
INSTANTIATE_TEST_CASE_P(PhysicsScale, CollisionShapeScale3DTest, jc_test_values_in(collision_shape_scales));

TEST_F(Bullet3DComponentTest, Bullet3DApiTest)
{
    /* Intent: verify the native Bullet3D Lua wrappers against both rigid-body
    ** and trigger collision objects.
    ** Setup: one scripted dynamic body plus auxiliary dynamic, trigger, static,
    ** and kinematic collision objects.
    ** Expected: namespace/version/world queries, cross-API gravity, handle identity,
    ** rigid/trigger separation, transforms, material/CCD/activation state, velocities,
    ** damping, factors, gravity, sleep thresholds, forces, impulses and AABBs behave
    ** in Defold units at scale 0.1, and game-object deletion invalidates retained handles.
    ** Why: these wrappers cross Lua, Defold and Bullet ownership/unit boundaries,
    ** where a mismatch can silently corrupt simulation state or revive stale userdata.
    */
    dmGameObject::HInstance rigid_body = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_rigid_body.goc", dmHashString64("/bullet3d_rigid_body"), 0, Point3(10, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, rigid_body);

    dmGameObject::HInstance trigger = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_trigger.goc", dmHashString64("/bullet3d_trigger"), 0, Point3(20, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, trigger);

    dmGameObject::HInstance static_body = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_static.goc", dmHashString64("/bullet3d_static"), 0, Point3(200, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, static_body);

    dmGameObject::HInstance kinematic_body = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_kinematic.goc", dmHashString64("/bullet3d_kinematic"), 0, Point3(100, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, kinematic_body);

    RunPhysicsScriptTest(m_Factory, m_Collection, &m_UpdateContext, m_ScriptContext, "/collision_object/bullet3d_test.goc", "/bullet3d_test");
}

TEST_F(Bullet3DComponentTest, Bullet3DWorldQueryApiTest)
{
    /* Intent: verify every Bullet3D world query, including ray and shape casts,
    ** collision-filter accessors and result schemas.
    ** Setup: an isolated separated-child compound and convex hull, static unit
    ** boxes in two reciprocal filter groups, a trigger, a penetrating
    ** kinematic-box/static-box pair plus an incompatible overlapping B box,
    ** a movable box and a rotated AABB case.
    ** Expected: overlaps, immediately returned sorted/capped casts, primitive and
    ** hull sweeps, normalized contacts, enumeration, filtering, borrowed
    ** identity, scale-0.1 geometry and immediate transform queries match the API.
    ** Why: callers need deterministic Defold-unit results rather than Bullet's
    ** native ordering, scaling and broadphase implementation details.
    */
    dmGameObject::HInstance compound = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_query_compound.goc", dmHashString64("/bullet3d_query_compound"), 0, Point3(-50, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, compound);

    dmGameObject::HInstance hull = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_query_hull.goc", dmHashString64("/bullet3d_query_hull"), 0, Point3(-30, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, hull);

    dmGameObject::HInstance near_box = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_query_static.goc", dmHashString64("/bullet3d_query_near"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, near_box);

    dmGameObject::HInstance filtered_box = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_query_filtered.goc", dmHashString64("/bullet3d_query_filtered"), 0, Point3(5, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, filtered_box);

    dmGameObject::HInstance far_box = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_query_static.goc", dmHashString64("/bullet3d_query_far"), 0, Point3(10, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, far_box);

    dmGameObject::HInstance trigger = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_query_trigger.goc", dmHashString64("/bullet3d_query_trigger"), 0, Point3(15, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, trigger);

    dmGameObject::HInstance contact_filtered = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_query_filtered.goc", dmHashString64("/bullet3d_query_contact_filtered"), 0, Point3(28.5f, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, contact_filtered);

    dmGameObject::HInstance contact_a = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_query_kinematic.goc", dmHashString64("/bullet3d_query_contact_a"), 0, Point3(30, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, contact_a);

    dmGameObject::HInstance contact_b = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_query_static.goc", dmHashString64("/bullet3d_query_contact_b"), 0, Point3(31.5f, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, contact_b);

    dmGameObject::HInstance movable = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_query_static.goc", dmHashString64("/bullet3d_query_movable"), 0, Point3(50, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, movable);

    dmGameObject::HInstance rotated = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_query_static.goc", dmHashString64("/bullet3d_query_rotated"), 0, Point3(70, 0, 0), Quat(0, 0, 0.38268343f, 0.92387953f), Vector3(1, 1, 1));
    ASSERT_NE(0, rotated);

    RunPhysicsScriptTest(m_Factory, m_Collection, &m_UpdateContext, m_ScriptContext, "/collision_object/bullet3d_query_test.goc", "/bullet3d_query_test");
}

TEST_F(Bullet3DComponentTest, Bullet3DConstraintApiTest)
{
    /* Intent: verify every owned constraint type and its body/world lifetime.
    ** Setup: two awake dynamic bodies in zero gravity are linked one constraint
    ** at a time, then retained through body disable, re-enable and deletion.
    ** Expected: all creators expose stable identity/enumeration and common state,
    ** a point constraint changes separation, enabled state controls world membership,
    ** and explicit or cascaded destruction invalidates stale handles.
    ** Why: constraints outlive individual calls and must not retain dangling body
    ** or world references across component lifecycle changes.
    */
    dmGameObject::HInstance body_a = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_rigid_body.goc", dmHashString64("/bullet3d_constraint_a"), 0, Point3(-5, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, body_a);
    dmGameObject::HInstance body_b = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_rigid_body.goc", dmHashString64("/bullet3d_constraint_b"), 0, Point3(5, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, body_b);

    RunPhysicsScriptTest(m_Factory, m_Collection, &m_UpdateContext, m_ScriptContext, "/collision_object/bullet3d_constraint_test.goc", "/bullet3d_constraint_test");
}

TEST_F(Bullet3DComponentTest, Bullet3DNativeScaleConversionTest)
{
    /* Intent: verify scale-sensitive Lua inputs at the native Bullet boundary.
    ** Setup: one mass-one dynamic unit box is exposed to Lua as borrowed userdata
    ** while the fixture uses physics scale 0.1.
    ** Expected: position, contact/CCD distances, velocity, gravity, sleeping threshold,
    ** force and torque are stored in Bullet units using the required scale or scale squared.
    ** Why: applying the wrong conversion produces plausible but physically incorrect
    ** values that the higher-level Lua round-trip tests cannot detect.
    */
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_rigid_body.goc", dmHashString64("/bullet3d_native_scale"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    uint32_t                      component_type = 0;
    dmGameObject::HComponent      component = 0;
    dmGameObject::HComponentWorld component_world = 0;
    ASSERT_EQ(dmGameObject::RESULT_OK,
              dmGameObject::GetComponent(go, dmHashString64("collisionobject"), &component_type, &component, &component_world));

    btCollisionObject* collision_object = (btCollisionObject*)dmGameSystem::CompCollisionObjectGetBullet3DCollisionObject(component);
    ASSERT_NE((void*)0, collision_object);
    btRigidBody* rigid_body = btRigidBody::upcast(collision_object);
    ASSERT_NE((void*)0, rigid_body);

    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    dmGameSystem::PushBullet3DCollisionObject(L, collision_object, go);
    lua_setglobal(L, "bullet3d_native_scale_body");

    ASSERT_TRUE(dmScriptTest::RunString(L,
                                        "local body = bullet3d_native_scale_body\n"
                                        "bullet3d.collision_object.set_position(body, vmath.vector3(7, 8, 9))\n"
                                        "bullet3d.collision_object.set_contact_processing_threshold(body, 1.25)\n"
                                        "bullet3d.collision_object.set_ccd_motion_threshold(body, 0.75)\n"
                                        "bullet3d.collision_object.set_ccd_swept_sphere_radius(body, 0.5)\n"
                                        "bullet3d.rigid_body.set_linear_velocity(body, vmath.vector3(1, 2, 3))\n"
                                        "bullet3d.rigid_body.set_gravity(body, vmath.vector3(3, -4, 5))\n"
                                        "bullet3d.rigid_body.set_sleeping_thresholds(body, 2.5, 0.75)\n"
                                        "bullet3d.rigid_body.set_mass_properties(body, 2, vmath.vector3(2, 4, 8))"));

    const btVector3& origin = collision_object->getWorldTransform().getOrigin();
    ASSERT_NEAR(0.7f, origin.x(), 0.0001f);
    ASSERT_NEAR(0.8f, origin.y(), 0.0001f);
    ASSERT_NEAR(0.9f, origin.z(), 0.0001f);
    ASSERT_NEAR(0.125f, collision_object->getContactProcessingThreshold(), 0.0001f);
    ASSERT_NEAR(0.075f, collision_object->getCcdMotionThreshold(), 0.0001f);
    ASSERT_NEAR(0.05f, collision_object->getCcdSweptSphereRadius(), 0.0001f);
    ASSERT_NEAR(0.1f, rigid_body->getLinearVelocity().x(), 0.0001f);
    ASSERT_NEAR(0.2f, rigid_body->getLinearVelocity().y(), 0.0001f);
    ASSERT_NEAR(0.3f, rigid_body->getLinearVelocity().z(), 0.0001f);
    ASSERT_NEAR(0.3f, rigid_body->getGravity().x(), 0.0001f);
    ASSERT_NEAR(-0.4f, rigid_body->getGravity().y(), 0.0001f);
    ASSERT_NEAR(0.5f, rigid_body->getGravity().z(), 0.0001f);
    ASSERT_NEAR(0.25f, rigid_body->getLinearSleepingThreshold(), 0.0001f);
    ASSERT_NEAR(0.75f, rigid_body->getAngularSleepingThreshold(), 0.0001f);
    ASSERT_NEAR(0.02f, rigid_body->getInvInertiaDiagLocal().x() == 0.0f ? 0.0f : 1.0f / rigid_body->getInvInertiaDiagLocal().x(), 0.0001f);
    ASSERT_NEAR(0.04f, rigid_body->getInvInertiaDiagLocal().y() == 0.0f ? 0.0f : 1.0f / rigid_body->getInvInertiaDiagLocal().y(), 0.0001f);
    ASSERT_NEAR(0.08f, rigid_body->getInvInertiaDiagLocal().z() == 0.0f ? 0.0f : 1.0f / rigid_body->getInvInertiaDiagLocal().z(), 0.0001f);

    // The body is at (7, 8, 9), so this world-space force point preserves the
    // three-unit x-axis lever arm used by the native scale assertions below.
    ASSERT_TRUE(dmScriptTest::RunString(L,
                                        "local body = bullet3d_native_scale_body\n"
                                        "bullet3d.rigid_body.set_linear_velocity(body, vmath.vector3())\n"
                                        "bullet3d.rigid_body.clear_forces(body)\n"
                                        "bullet3d.rigid_body.apply_force(body, vmath.vector3(0, 2, 0),\n"
                                        "    vmath.vector3(10, 8, 9))\n"
                                        "bullet3d.rigid_body.apply_torque(body, vmath.vector3(0, 0, 4))\n"
                                        "bullet3d.rigid_body.apply_central_impulse(body, vmath.vector3(2, 4, 6))"));

    ASSERT_NEAR(0.0f, rigid_body->getTotalForce().x(), 0.0001f);
    ASSERT_NEAR(0.2f, rigid_body->getTotalForce().y(), 0.0001f);
    ASSERT_NEAR(0.0f, rigid_body->getTotalForce().z(), 0.0001f);
    ASSERT_NEAR(0.0f, rigid_body->getTotalTorque().x(), 0.0001f);
    ASSERT_NEAR(0.0f, rigid_body->getTotalTorque().y(), 0.0001f);
    ASSERT_NEAR(0.1f, rigid_body->getTotalTorque().z(), 0.0001f);
    ASSERT_NEAR(0.1f, rigid_body->getLinearVelocity().x(), 0.0001f);
    ASSERT_NEAR(0.2f, rigid_body->getLinearVelocity().y(), 0.0001f);
    ASSERT_NEAR(0.3f, rigid_body->getLinearVelocity().z(), 0.0001f);
}

TEST_F(Bullet3DComponentTest, Bullet3DAngularSpringScaleConversionTest)
{
    /* Intent: verify spring coefficients at the native Bullet boundary.
    ** Setup: two dynamic bodies are connected by generic spring 6-DOF and
    ** hinge2 constraints while the fixture uses physics scale 0.1.
    ** Expected: linear coefficients remain unchanged, angular stiffness and hinge2
    ** angular damping use scale squared, and generic angular damping uses its inverse.
    ** Why: rotational torque and impulse scale squared, while generic damping
    ** also multiplies stiffness to produce a scale-independent angular velocity.
    */
    dmGameObject::HInstance go_a = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_rigid_body.goc", dmHashString64("/bullet3d_spring_scale_a"), 0, Point3(-1, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    dmGameObject::HInstance go_b = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_rigid_body.goc", dmHashString64("/bullet3d_spring_scale_b"), 0, Point3(1, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_a);
    ASSERT_NE(0, go_b);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    uint32_t                      component_type_a = 0;
    dmGameObject::HComponent      component_a = 0;
    dmGameObject::HComponentWorld component_world_a = 0;
    uint32_t                      component_type_b = 0;
    dmGameObject::HComponent      component_b = 0;
    dmGameObject::HComponentWorld component_world_b = 0;
    ASSERT_EQ(dmGameObject::RESULT_OK,
              dmGameObject::GetComponent(go_a, dmHashString64("collisionobject"), &component_type_a, &component_a, &component_world_a));
    ASSERT_EQ(dmGameObject::RESULT_OK,
              dmGameObject::GetComponent(go_b, dmHashString64("collisionobject"), &component_type_b, &component_b, &component_world_b));
    ASSERT_EQ(component_world_a, component_world_b);

    btCollisionObject* collision_object_a = (btCollisionObject*)dmGameSystem::CompCollisionObjectGetBullet3DCollisionObject(component_a);
    btCollisionObject* collision_object_b = (btCollisionObject*)dmGameSystem::CompCollisionObjectGetBullet3DCollisionObject(component_b);
    ASSERT_NE((void*)0, btRigidBody::upcast(collision_object_a));
    ASSERT_NE((void*)0, btRigidBody::upcast(collision_object_b));

    btDiscreteDynamicsWorld* world = (btDiscreteDynamicsWorld*)dmGameSystem::CompCollisionObjectGetBullet3DWorld(component_world_a);
    ASSERT_NE((void*)0, world);
    ASSERT_EQ(0, world->getNumConstraints());

    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    dmGameSystem::PushBullet3DCollisionObject(L, collision_object_a, go_a);
    lua_setglobal(L, "bullet3d_spring_scale_body_a");
    dmGameSystem::PushBullet3DCollisionObject(L, collision_object_b, go_b);
    lua_setglobal(L, "bullet3d_spring_scale_body_b");

    ASSERT_TRUE(dmScriptTest::RunString(L,
                                        "local body_a = bullet3d_spring_scale_body_a\n"
                                        "local body_b = bullet3d_spring_scale_body_b\n"
                                        "local frames = {\n"
                                        "    frame_a_position = vmath.vector3(),\n"
                                        "    frame_a_rotation = vmath.quat(),\n"
                                        "    frame_b_position = vmath.vector3(),\n"
                                        "    frame_b_rotation = vmath.quat(),\n"
                                        "}\n"
                                        "bullet3d_spring_scale_generic = bullet3d.constraint.create_generic_6dof_spring(body_a, body_b, frames)\n"
                                        "bullet3d_spring_scale_hinge2 = bullet3d.constraint.create_hinge2(body_a, body_b, {\n"
                                        "    anchor = vmath.vector3(),\n"
                                        "    axis1 = vmath.vector3(1, 0, 0),\n"
                                        "    axis2 = vmath.vector3(0, 1, 0),\n"
                                        "})"));

    ASSERT_EQ(2, world->getNumConstraints());
    ASSERT_EQ(D6_SPRING_CONSTRAINT_TYPE, world->getConstraint(0)->getConstraintType());
    ASSERT_EQ(D6_SPRING_2_CONSTRAINT_TYPE, world->getConstraint(1)->getConstraintType());

    btGeneric6DofSpringConstraint* generic = (btGeneric6DofSpringConstraint*)world->getConstraint(0);
    ASSERT_NEAR(1.0f, generic->getDamping(0), 0.0001f);
    ASSERT_NEAR(100.0f, generic->getDamping(3), 0.0001f);

    btHinge2Constraint* hinge2 = (btHinge2Constraint*)world->getConstraint(1);
    ASSERT_TRUE(dmScriptTest::RunString(L,
                                        "bullet3d.constraint.set_spring_stiffness(bullet3d_spring_scale_generic, 1, 4)\n"
                                        "bullet3d.constraint.set_spring_stiffness(bullet3d_spring_scale_generic, 4, 4)\n"
                                        "bullet3d.constraint.set_spring_damping(bullet3d_spring_scale_generic, 1, 0.5)\n"
                                        "bullet3d.constraint.set_spring_damping(bullet3d_spring_scale_generic, 4, 0.5)\n"
                                        "bullet3d.constraint.set_spring_stiffness(bullet3d_spring_scale_hinge2, 1, 6)\n"
                                        "bullet3d.constraint.set_spring_stiffness(bullet3d_spring_scale_hinge2, 4, 6)\n"
                                        "bullet3d.constraint.set_spring_damping(bullet3d_spring_scale_hinge2, 1, 0.75)\n"
                                        "bullet3d.constraint.set_spring_damping(bullet3d_spring_scale_hinge2, 4, 0.75)"));

    ASSERT_NEAR(4.0f, generic->getStiffness(0), 0.0001f);
    ASSERT_NEAR(0.04f, generic->getStiffness(3), 0.0001f);
    ASSERT_NEAR(0.5f, generic->getDamping(0), 0.0001f);
    ASSERT_NEAR(50.0f, generic->getDamping(3), 0.0001f);
    ASSERT_NEAR(2.0f, generic->getStiffness(3) * generic->getDamping(3), 0.0001f);

    ASSERT_NEAR(6.0f, hinge2->getTranslationalLimitMotor()->m_springStiffness[0], 0.0001f);
    ASSERT_NEAR(0.06f, hinge2->getRotationalLimitMotor(0)->m_springStiffness, 0.0001f);
    ASSERT_NEAR(0.75f, hinge2->getTranslationalLimitMotor()->m_springDamping[0], 0.0001f);
    ASSERT_NEAR(0.0075f, hinge2->getRotationalLimitMotor(0)->m_springDamping, 0.0001f);

    ASSERT_TRUE(dmScriptTest::RunString(L,
                                        "bullet3d.constraint.destroy(bullet3d_spring_scale_generic)\n"
                                        "bullet3d.constraint.destroy(bullet3d_spring_scale_hinge2)\n"
                                        "bullet3d_spring_scale_generic = nil\n"
                                        "bullet3d_spring_scale_hinge2 = nil\n"
                                        "bullet3d_spring_scale_body_a = nil\n"
                                        "bullet3d_spring_scale_body_b = nil"));
    ASSERT_EQ(0, world->getNumConstraints());
}

TEST_F(Bullet3DComponentTest, Bullet3DStaleIdentitiesDoNotRecycle)
{
    /* Intent: keep invalid Lua userdata invalid after more allocations than the
    ** previous 16-bit opaque-handle generation could represent.
    ** Expected: neither collision-object nor world userdata can revive while a
    ** later registration of the same native pointer is live.
    ** Why: generation wraparound must not turn stale Lua userdata into access to
    ** a different native object at a recycled address.
    */
    const uint32_t    previous_generation_count = 0xFFFE;
    lua_State*        L = dmScript::GetLuaState(m_ScriptContext);

    btCollisionObject collision_object;
    dmGameSystem::PushBullet3DCollisionObject(L, &collision_object, 0);
    lua_setglobal(L, "bullet3d_stale_collision_object");
    dmGameSystem::ScriptBullet3DInvalidateCollisionObject(&collision_object);

    bool collision_object_revived = false;
    for (uint32_t i = 0; i < previous_generation_count; ++i)
    {
        dmGameSystem::PushBullet3DCollisionObject(L, &collision_object, 0);
        lua_getglobal(L, "bullet3d_stale_collision_object");
        collision_object_revived |= dmGameSystem::IsBullet3DCollisionObjectValid(L, -1);
        lua_pop(L, 1);
        dmGameSystem::ScriptBullet3DInvalidateCollisionObject(&collision_object);
        lua_pop(L, 1);
    }
    ASSERT_FALSE(collision_object_revived);

    int world_storage = 0;
    dmGameSystem::PushBullet3DWorld(L, &world_storage, 0);
    lua_setglobal(L, "bullet3d_stale_world");
    dmGameSystem::ScriptBullet3DInvalidateWorld(&world_storage);

    bool world_revived = false;
    for (uint32_t i = 0; i < previous_generation_count; ++i)
    {
        dmGameSystem::PushBullet3DWorld(L, &world_storage, 0);
        lua_getglobal(L, "bullet3d_stale_world");
        world_revived |= dmGameSystem::IsBullet3DWorldValid(L, -1);
        lua_pop(L, 1);
        dmGameSystem::ScriptBullet3DInvalidateWorld(&world_storage);
        lua_pop(L, 1);
    }
    ASSERT_FALSE(world_revived);

    lua_pushnil(L);
    lua_setglobal(L, "bullet3d_stale_collision_object");
    lua_pushnil(L);
    lua_setglobal(L, "bullet3d_stale_world");
}

TEST_F(Bullet3DComponentTest, Bullet3DCollisionObjectHandleInvalidatedOnResourceReload)
{
    /* Intent: exercise the native collision-object invalidation callback during
    ** same-generation collision resource recreation.
    ** Setup: a script retains its world and rigid-body handles while C++ reloads
    ** only the collision-object resource and verifies that the owning GO generation
    ** does not change.
    ** Expected: the old body handle becomes invalid and rejects access, the world
    ** remains valid, and a fresh body lookup returns a distinct valid handle whose
    ** post-reload disable/re-enable callbacks remove and restore world membership.
    ** Why: resource recreation can reuse the same game-object generation while
    ** replacing its native body, so generation checks alone cannot prevent stale access.
    */
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_lifetime_test.goc", dmHashString64("/bullet3d_lifetime_reload"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    lua_getglobal(L, "bullet3d_lifetime_ready");
    ASSERT_TRUE(lua_toboolean(L, -1));
    lua_pop(L, 1);

    uint32_t generation = dmGameObject::GetInstanceGeneration(go);
    ASSERT_EQ(dmResource::RESULT_OK,
              dmResource::ReloadResource(m_Factory, "/collision_object/bullet3d_body.collisionobjectc", 0));
    ASSERT_EQ(generation, dmGameObject::GetInstanceGeneration(go));

    lua_pushboolean(L, 1);
    lua_setglobal(L, "bullet3d_lifetime_reload_complete");
    bool tests_done = false;
    uint32_t update_count = 0;
    while (!tests_done && update_count++ < 10)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }
    ASSERT_TRUE(tests_done);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(Bullet3DComponentTest, Bullet3DHandlesInvalidatedOnCollectionTeardown)
{
    /* Intent: exercise cross-world query ownership guards and native collision-object
    ** and world invalidation callbacks while the Bullet3D script library is active.
    ** Setup: one primary-collection body and a secondary-collection script retain
    ** their body/world handles while C++ explicitly destroys only the secondary.
    ** Expected: primary-world contact queries reject the foreign body in either pair
    ** position; destruction selectively invalidates both secondary handles, world
    ** queries and filter accessors, while equivalent primary handles remain usable.
    ** Why: cross-collection handles must neither enter the wrong Bullet world nor
    ** become use-after-free access after their owning collection is destroyed.
    */
    dmGameObject::HCollection collection = dmGameObject::NewCollection("bullet3d_lifetime_collection",
                                                                       m_Factory,
                                                                       m_Register,
                                                                       32,
                                                                       0x0);
    ASSERT_NE(0, collection);

    dmGameObject::HInstance go = Spawn(m_Factory, collection, "/collision_object/bullet3d_lifetime_test.goc", dmHashString64("/bullet3d_lifetime_teardown"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(collection));

    dmGameObject::HInstance primary_go = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_query_static.goc", dmHashString64("/bullet3d_lifetime_primary"), 0, Point3(100, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, primary_go);

    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    lua_getglobal(L, "bullet3d_lifetime_ready");
    ASSERT_TRUE(lua_toboolean(L, -1));
    lua_pop(L, 1);

    uint32_t                      primary_component_type_index = dmGameObject::GetComponentTypeIndex(m_Collection, dmGameSystem::COLLISION_OBJECT_EXT_HASH);
    dmGameObject::HComponentWorld primary_component_world = dmGameObject::GetWorld(m_Collection, primary_component_type_index);
    ASSERT_NE((void*)0, primary_component_world);
    void* primary_world = dmGameSystem::CompCollisionObjectGetBullet3DWorld(primary_component_world);
    ASSERT_NE((void*)0, primary_world);
    dmGameSystem::PushBullet3DWorld(L, primary_world, primary_component_world);
    lua_setglobal(L, "bullet3d_primary_world");

    uint32_t                      primary_body_component_type = 0;
    dmGameObject::HComponent      primary_body_component = 0;
    dmGameObject::HComponentWorld primary_body_component_world = 0;
    ASSERT_EQ(dmGameObject::RESULT_OK,
              dmGameObject::GetComponent(primary_go, dmHashString64("collisionobject"), &primary_body_component_type, &primary_body_component, &primary_body_component_world));
    btCollisionObject* primary_body = (btCollisionObject*)dmGameSystem::CompCollisionObjectGetBullet3DCollisionObject(primary_body_component);
    ASSERT_NE((void*)0, primary_body);
    dmGameSystem::PushBullet3DCollisionObject(L, primary_body, primary_go);
    lua_setglobal(L, "bullet3d_primary_body");

    ASSERT_TRUE(dmScriptTest::RunString(L,
                                        "assert(bullet3d.world.is_valid(bullet3d_primary_world))\n"
                                        "assert(bullet3d.world.is_valid(bullet3d_lifetime_world))\n"
                                        "assert(bullet3d_primary_world ~= bullet3d_lifetime_world)\n"
                                        "assert(bullet3d.collision_object.is_valid(bullet3d_lifetime_body))\n"
                                        "assert(bullet3d.rigid_body.is_valid(bullet3d_lifetime_body))\n"
                                        "assert(bullet3d.collision_object.is_valid(bullet3d_primary_body))\n"
                                        "assert(not pcall(bullet3d.world.contact_test, bullet3d_primary_world, bullet3d_lifetime_body))\n"
                                        "assert(not pcall(bullet3d.world.contact_pair_test, bullet3d_primary_world, bullet3d_lifetime_body, bullet3d_primary_body))\n"
                                        "assert(not pcall(bullet3d.world.contact_pair_test, bullet3d_primary_world, bullet3d_primary_body, bullet3d_lifetime_body))"));

    dmGameObject::DeleteCollection(collection);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Register));

    ASSERT_TRUE(dmScriptTest::RunString(L,
                                        "assert(bullet3d.world.is_valid(bullet3d_primary_world))\n"
                                        "assert(pcall(bullet3d.world.get_gravity, bullet3d_primary_world))\n"
                                        "assert(pcall(bullet3d.world.overlap_point, bullet3d_primary_world, vmath.vector3()))\n"
                                        "assert(not bullet3d.world.is_valid(bullet3d_lifetime_world))\n"
                                        "assert(not bullet3d.collision_object.is_valid(bullet3d_lifetime_body))\n"
                                        "assert(not bullet3d.rigid_body.is_valid(bullet3d_lifetime_body))\n"
                                        "assert(not pcall(bullet3d.world.get_gravity, bullet3d_lifetime_world))\n"
                                        "assert(not pcall(bullet3d.world.overlap_point, bullet3d_lifetime_world, vmath.vector3()))\n"
                                        "assert(not pcall(bullet3d.collision_object.get_collision_filter_group, bullet3d_lifetime_body))\n"
                                        "assert(not pcall(bullet3d.collision_object.get_collision_filter_mask, bullet3d_lifetime_body))\n"
                                        "assert(not pcall(bullet3d.rigid_body.get_mass, bullet3d_lifetime_body))"));
}

/* Physics listener */
TEST_F(ComponentTest, PhysicsListenerTest)
{
    /* Setup:
    ** callback_object
    ** - [collisionobject] collision_object/callback_object.collisionobject
    ** - [script] collision_object/callback_object.script
    ** callback_trigger
    ** - [collisionobject] collision_object/callback_trigger.collisionobject
    */

    dmHashEnableReverseHash(true);
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    const char* path_test_object = "/collision_object/callback_object.goc";
    const char* path_test_trigger = "/collision_object/callback_trigger.goc";

    dmhash_t hash_go_object = dmHashString64("/test_object");
    dmhash_t hash_go_trigger = dmHashString64("/test_trigger");

    dmGameObject::HInstance go_b = Spawn(m_Factory, m_Collection, path_test_object, hash_go_object, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_b);

    dmGameObject::HInstance go_a = Spawn(m_Factory, m_Collection, path_test_trigger, hash_go_trigger, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_a);

    bool tests_done = false;
    while (!tests_done)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

        // check if tests are done
        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));

}

// Verifies that with use_fixed_timestep the physics.set_event_listener() callback runs once per fixed step,
// inside the fixed update. Guards against batched events being delivered only after update() (#10917).
TEST_F(ComponentTest, PhysicsListenerFixedTimestepTest)
{
    m_PhysicsContextBox2D.m_BaseContext.m_UseFixedTimestep = true;
    m_UpdateContext.m_FixedUpdateFrequency = 60;
    m_UpdateContext.m_DT = 3.5f / 60.0f;

    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmGameObject::HInstance go_b = Spawn(m_Factory, m_Collection, "/collision_object/callback_fixed_object.goc", dmHashString64("/test_object"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_b);

    dmGameObject::HInstance go_a = Spawn(m_Factory, m_Collection, "/collision_object/callback_trigger.goc", dmHashString64("/test_trigger"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_a);

    bool tests_done = false;
    for (int i = 0; i < 100 && !tests_done; ++i)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }
    ASSERT_TRUE(tests_done);

    lua_getglobal(L, "fixed_steps");
    int fixed_steps = (int)lua_tointeger(L, -1);
    lua_getglobal(L, "callbacks");
    int callbacks = (int)lua_tointeger(L, -1);
    lua_getglobal(L, "callbacks_outside_fixed_update");
    int callbacks_outside_fixed_update = (int)lua_tointeger(L, -1);
    lua_getglobal(L, "steps_with_multiple_callbacks");
    int steps_with_multiple_callbacks = (int)lua_tointeger(L, -1);
    lua_pop(L, 4);

    ASSERT_EQ(0, callbacks_outside_fixed_update);
    ASSERT_EQ(0, steps_with_multiple_callbacks);
    ASSERT_EQ(fixed_steps, callbacks);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

class PhysicsWorkerListenerTest : public ScriptBaseTest
{
    const char* GetContentFolder() const override
    {
        return "collision_object";
    }

    void SetUp() override
    {
        m_projectOptions.m_PhysicsWorkerCount = (uint32_t)atoi(GetParam());
        m_projectOptions.m_TriggerOverlapCapacity = 1;
        ScriptBaseTest::SetUp();
        if (jc_test_get_fixture()->fatal)
        {
            return;
        }

        m_PhysicsContextBox2D.m_BaseContext.m_UseFixedTimestep = true;
        m_UpdateContext.m_FixedUpdateFrequency = 30;
        m_UpdateContext.m_DT = 1.0f / 30.0f;

        dmGameObject::HInstance floor = Spawn(m_Factory, m_Collection, "/collision_object/bullet3d_static.goc", dmHashString64("/floor"), 0, Point3(0, -9.99f, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
        ASSERT_NE((dmGameObject::HInstance)0, floor);

#if defined(DM_PHYSICS_BOX2D_V3)
        uint32_t component_type = 0;
        dmGameObject::HComponent component = 0;
        dmGameObject::HComponentWorld component_world = 0;
        ASSERT_EQ(dmGameObject::RESULT_OK,
                  dmGameObject::GetComponent(floor, dmHashString64("collisionobject"), &component_type, &component, &component_world));
        b2WorldId world = *(b2WorldId*)dmGameSystem::CompCollisionObjectGetBox2DWorld(component_world);
        uint32_t expected_workers = 1;
#if defined(_WIN32) || defined(__linux__) || defined(__APPLE__)
        if (dmThread::PlatformHasThreadSupport())
        {
            expected_workers += m_projectOptions.m_PhysicsWorkerCount;
        }

#endif
        ASSERT_EQ(expected_workers, (uint32_t)b2World_GetWorkerCount(world));
#endif
    }

    protected:
    void SpawnListener()
    {
        ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/collision_object/body.goc", dmHashString64("/body")));
        ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/collision_object/body.goc", dmHashString64("/query_target"), 0, Point3(100, 100, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1)));
        ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/collision_object/callback_workers.goc", dmHashString64("/listener")));
    }
};

#if defined(DM_PHYSICS_BOX2D_V3)
// Queued messages must follow Box2D contact events and allow on_message to change the next physics step.
TEST_P(PhysicsWorkerListenerTest, BufferedContactMessages)
{
    RunPhysicsScriptTest(m_Factory, m_Collection, &m_UpdateContext, m_ScriptContext,
                         "/collision_object/callback_messages.goc", "/body");
}

// Verify real worker-backed steps flush Lua events before the next fixed tick, and listener mutations
// are immediately queryable and affect the following tick, including two physics ticks per game update.
// Native handle lookups and post-step notifications must keep the buffered contacts available to the listener.
TEST_P(PhysicsWorkerListenerTest, FixedTicksWithMutationAndRaycast)
{
    SpawnListener();
    m_UpdateContext.m_DT = 2.0f / 30.0f;
    dmPhysics::HWorld2D physics_world = m_PhysicsContextBox2D.m_Context->m_Worlds[0];
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    for (uint32_t frame = 0; frame < 3; ++frame)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_GT(physics_world->m_TouchingContacts.Size(), 0u);
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        lua_getglobal(L, "worker_callbacks");
        ASSERT_EQ(2 * (frame + 1), (uint32_t)lua_tointeger(L, -1));
        lua_pop(L, 1);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}
#endif

#if !defined(DM_PHYSICS_BOX2D_V3)
static int CountTouchingContacts(b2Body* body)
{
    int touching = 0;
    for (b2ContactEdge* edge = body->GetContactList(); edge; edge = edge->next)
    {
        if (edge->contact->IsTouching())
        {
            ++touching;
        }
    }

    return touching;
}

#endif

// Native shapes on a Defold body must not send contact points or trigger events using the body's user data.
TEST_P(PhysicsWorkerListenerTest, NativeShapesOnDefoldBody)
{
    SpawnListener();
    // Only the two extra circles on this body touch the floor. The listener expects just /body and /floor.
    dmGameObject::HInstance visitor = Spawn(m_Factory, m_Collection, "/collision_object/body.goc", dmHashString64("/visitor"), 0,
                                            Point3(30, 40, 0), Quat::identity(), Vector3(1));
    ASSERT_NE((dmGameObject::HInstance)0, visitor);
    uint32_t component_type = 0;
    dmGameObject::HComponent component = 0;
    dmGameObject::HComponentWorld component_world = 0;
    ASSERT_EQ(dmGameObject::RESULT_OK,
              dmGameObject::GetComponent(visitor, dmHashString64("body-co"), &component_type, &component, &component_world));
    dmPhysics::HWorld2D physics_world = m_PhysicsContextBox2D.m_Context->m_Worlds[0];
    const float scale = physics_world->m_Context->m_Scale;
#if defined(DM_PHYSICS_BOX2D_V3)
    b2BodyId body = ((dmPhysics::Body*)dmGameSystem::CompCollisionObjectGetBox2DBody(component))->m_BodyId;
    b2Circle circle = { { 0.0f, -39.5f * scale }, scale };
    b2ShapeDef def = b2DefaultShapeDef();
    def.density = 0.0f;
    def.enableSensorEvents = true;
    b2ShapeId solid = b2CreateCircleShape(body, &def, &circle);
    def.isSensor = true;
    b2ShapeId sensor = b2CreateCircleShape(body, &def, &circle);
#else
    b2Body* body = (b2Body*)dmGameSystem::CompCollisionObjectGetBox2DBody(component);
    b2CircleShape circle;
    circle.m_p.Set(0.0f, -39.5f * scale);
    circle.m_radius = scale;
    b2Fixture* solid = body->CreateFixture(&circle, 0.0f);
    b2Fixture* sensor = body->CreateFixture(&circle, 0.0f);
    sensor->SetSensor(true);
#endif

    EXPECT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    EXPECT_TRUE(dmGameObject::PostUpdate(m_Collection));
#if defined(DM_PHYSICS_BOX2D_V3)
    b2ContactData contact;
    b2ShapeId overlap;
    EXPECT_EQ(1, b2Shape_GetContactData(solid, &contact, 1));
    EXPECT_EQ(1, b2Shape_GetSensorData(sensor, &overlap, 1));
#else
    EXPECT_EQ(2, CountTouchingContacts(body));
    // The fixtures borrow the stack-allocated circle.
    body->DestroyFixture(sensor);
    body->DestroyFixture(solid);
#endif
    EXPECT_EQ(0u, physics_world->m_TriggerOverlaps.m_OverlapCache.Size());
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    lua_getglobal(L, "worker_callbacks");
    EXPECT_EQ(1, lua_tointeger(L, -1));
    lua_pop(L, 1);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Native bodies with null user data must not crash or interrupt the Lua listener's Defold contacts.
TEST_P(PhysicsWorkerListenerTest, NativeContactsStayInBox2D)
{
    SpawnListener();
    // The native dynamic circle touches both the native static circle and the Defold floor.
    dmPhysics::HWorld2D physics_world = m_PhysicsContextBox2D.m_Context->m_Worlds[0];
    const float scale = physics_world->m_Context->m_Scale;
#if defined(DM_PHYSICS_BOX2D_V3)
    b2WorldId world = physics_world->m_WorldId;
    b2BodyDef body_def = b2DefaultBodyDef();
    body_def.position.x = 30.0f * scale;
    b2BodyId native_static = b2CreateBody(world, &body_def);
    b2ShapeDef shape_def = b2DefaultShapeDef();
    shape_def.enableContactEvents = true;
    shape_def.enableSensorEvents = true;
    b2Circle circle = { { 0.0f, 0.0f }, scale };
    b2CreateCircleShape(native_static, &shape_def, &circle);
    body_def.type = b2_dynamicBody;
    body_def.position.y = 0.5f * scale;
    b2BodyId native_dynamic = b2CreateBody(world, &body_def);
    b2CreateCircleShape(native_dynamic, &shape_def, &circle);
    shape_def.isSensor = true;
    b2CreateCircleShape(native_static, &shape_def, &circle);
#else
    b2World& world = physics_world->m_World;
    b2BodyDef body_def;
    body_def.position.x = 30.0f * scale;
    b2Body* native_static = world.CreateBody(&body_def);
    b2CircleShape circle;
    circle.m_radius = scale;
    native_static->CreateFixture(&circle, 0.0f);
    body_def.type = b2_dynamicBody;
    body_def.position.y = 0.5f * scale;
    b2Body* native_dynamic = world.CreateBody(&body_def);
    native_dynamic->CreateFixture(&circle, 1.0f);
    native_static->CreateFixture(&circle, 0.0f)->SetSensor(true);
#endif

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    AssertLua(L, "assert(worker_callbacks == 1)");

    // A native overlap must not take up a slot needed by a Defold trigger.
    ASSERT_EQ(0u, physics_world->m_TriggerOverlaps.m_OverlapCache.Size());

    // Separate the native bodies to exercise trigger exit as well as entry.
    body_def.position.y = 10.0f * scale;
#if defined(DM_PHYSICS_BOX2D_V3)
    ASSERT_EQ(3, b2World_GetContactEvents(world).beginCount);
    ASSERT_GT(b2World_GetSensorEvents(world).beginCount, 0);
    b2Body_SetTransform(native_dynamic, body_def.position, b2Rot_identity);
#else
    // Box2D 2 includes the sensor in the body's contact list.
    ASSERT_EQ(3, CountTouchingContacts(native_dynamic));
    native_dynamic->SetTransform(body_def.position, 0.0f);
#endif
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    AssertLua(L, "assert(worker_callbacks == 2)");

#if defined(DM_PHYSICS_BOX2D_V3)
    ASSERT_GT(b2World_GetSensorEvents(world).endCount, 0);
    b2DestroyBody(native_dynamic);
    b2DestroyBody(native_static);
#else
    world.DestroyBody(native_dynamic);
    world.DestroyBody(native_static);
#endif
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

#if defined(DM_PHYSICS_BOX2D_V3)
static const char* physics_worker_counts[] = { "0", "3" };
#else
static const char* physics_worker_counts[] = { "0" };
#endif
INSTANTIATE_TEST_CASE_P(Workers, PhysicsWorkerListenerTest, jc_test_values_in(physics_worker_counts));

TEST_F(ComponentTest, PhysicsDDFDecoderTest)
{
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmPhysicsDDF::CollisionResponse collision = {};
    collision.m_OtherId = dmHashString64("other");
    collision.m_Group = dmHashString64("group");
    collision.m_OtherPosition = Point3(1.0f, 2.0f, 3.0f);
    collision.m_OtherGroup = dmHashString64("other_group");
    collision.m_OwnGroup = dmHashString64("own_group");
    dmScript::PushDDF(L, dmPhysicsDDF::CollisionResponse::m_DDFDescriptor, (const char*)&collision, false);
    lua_setglobal(L, "decoded_collision");

    dmPhysicsDDF::ContactPointResponse contact = {};
    contact.m_Position = Point3(4.0f, 5.0f, 6.0f);
    contact.m_Normal = Vector3(0.0f, 1.0f, 0.0f);
    contact.m_RelativeVelocity = Vector3(7.0f, 8.0f, 9.0f);
    contact.m_Distance = 0.25f;
    contact.m_AppliedImpulse = 2.0f;
    contact.m_LifeTime = 3.0f;
    contact.m_Mass = 4.0f;
    contact.m_OtherMass = 5.0f;
    contact.m_OtherId = dmHashString64("other");
    contact.m_OtherPosition = Point3(10.0f, 11.0f, 12.0f);
    contact.m_Group = dmHashString64("group");
    contact.m_OtherGroup = dmHashString64("other_group");
    contact.m_OwnGroup = dmHashString64("own_group");
    dmScript::PushDDF(L, dmPhysicsDDF::ContactPointResponse::m_DDFDescriptor, (const char*)&contact, false);
    lua_setglobal(L, "decoded_contact");

    dmPhysicsDDF::TriggerResponse trigger = {};
    trigger.m_OtherId = dmHashString64("other");
    trigger.m_Enter = true;
    trigger.m_Group = dmHashString64("group");
    trigger.m_OtherGroup = dmHashString64("other_group");
    trigger.m_OwnGroup = dmHashString64("own_group");
    dmScript::PushDDF(L, dmPhysicsDDF::TriggerResponse::m_DDFDescriptor, (const char*)&trigger, false);
    lua_setglobal(L, "decoded_trigger");

    dmPhysicsDDF::RayCastResponse ray = {};
    ray.m_Fraction = 0.5f;
    ray.m_Position = Point3(13.0f, 14.0f, 15.0f);
    ray.m_Normal = Vector3(0.0f, 0.0f, 1.0f);
    ray.m_Id = dmHashString64("other");
    ray.m_Group = dmHashString64("group");
    ray.m_RequestId = 17;
    dmScript::PushDDF(L, dmPhysicsDDF::RayCastResponse::m_DDFDescriptor, (const char*)&ray, false);
    lua_setglobal(L, "decoded_ray");

    dmPhysicsDDF::RayCastMissed missed = {};
    missed.m_RequestId = 18;
    dmScript::PushDDF(L, dmPhysicsDDF::RayCastMissed::m_DDFDescriptor, (const char*)&missed, false);
    lua_setglobal(L, "decoded_missed");

    dmPhysicsDDF::VelocityResponse velocity = {};
    velocity.m_LinearVelocity = Vector3(1.0f, 2.0f, 3.0f);
    velocity.m_AngularVelocity = Vector3(4.0f, 5.0f, 6.0f);
    dmScript::PushDDF(L, dmPhysicsDDF::VelocityResponse::m_DDFDescriptor, (const char*)&velocity, false);
    lua_setglobal(L, "decoded_velocity");

    AssertLua(L,
        "assert(decoded_collision.other_id == hash('other'))\n"
        "assert(decoded_collision.group == hash('group'))\n"
        "assert(decoded_collision.other_position == vmath.vector3(1, 2, 3))\n"
        "assert(decoded_collision.other_group == hash('other_group'))\n"
        "assert(decoded_collision.own_group == hash('own_group'))\n"
        "assert(decoded_contact.position == vmath.vector3(4, 5, 6))\n"
        "assert(decoded_contact.normal == vmath.vector3(0, 1, 0))\n"
        "assert(decoded_contact.relative_velocity == vmath.vector3(7, 8, 9))\n"
        "assert(decoded_contact.distance == 0.25)\n"
        "assert(decoded_contact.applied_impulse == 2)\n"
        "assert(decoded_contact.life_time == 3)\n"
        "assert(decoded_contact.mass == 4)\n"
        "assert(decoded_contact.other_mass == 5)\n"
        "assert(decoded_contact.other_id == hash('other'))\n"
        "assert(decoded_contact.other_position == vmath.vector3(10, 11, 12))\n"
        "assert(decoded_contact.group == hash('group'))\n"
        "assert(decoded_contact.other_group == hash('other_group'))\n"
        "assert(decoded_contact.own_group == hash('own_group'))\n"
        "assert(decoded_trigger.other_id == hash('other') and decoded_trigger.enter)\n"
        "assert(decoded_trigger.group == hash('group'))\n"
        "assert(decoded_trigger.other_group == hash('other_group'))\n"
        "assert(decoded_trigger.own_group == hash('own_group'))\n"
        "assert(decoded_ray.fraction == 0.5)\n"
        "assert(decoded_ray.position == vmath.vector3(13, 14, 15))\n"
        "assert(decoded_ray.normal == vmath.vector3(0, 0, 1))\n"
        "assert(decoded_ray.id == hash('other') and decoded_ray.group == hash('group'))\n"
        "assert(decoded_ray.request_id == 17 and decoded_missed.request_id == 18)\n"
        "assert(decoded_velocity.linear_velocity == vmath.vector3(1, 2, 3))\n"
        "assert(decoded_velocity.angular_velocity == vmath.vector3(4, 5, 6))\n");

    lua_pushnil(L); lua_setglobal(L, "decoded_collision");
    lua_pushnil(L); lua_setglobal(L, "decoded_contact");
    lua_pushnil(L); lua_setglobal(L, "decoded_trigger");
    lua_pushnil(L); lua_setglobal(L, "decoded_ray");
    lua_pushnil(L); lua_setglobal(L, "decoded_missed");
    lua_pushnil(L); lua_setglobal(L, "decoded_velocity");
}

TEST_F(ComponentTest, PhysicsBatchedEventDecoderTest)
{
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    AssertLua(L,
        "function capture_physics_events(self, events)\n"
        "    decoded_physics_events = events\n"
        "end\n");

    PhysicsTestCallback callback = CreatePhysicsTestCallback(L, "capture_physics_events");
    ASSERT_NE((dmScript::LuaCallbackInfo*) 0, callback.m_Callback);

    struct PhysicsEventBatchPayload
    {
        alignas(16) dmPhysicsDDF::CollisionEvent    m_Collision;
        alignas(16) dmPhysicsDDF::ContactPointEvent m_Contact;
        alignas(16) dmPhysicsDDF::TriggerEvent      m_Trigger;
        alignas(16) dmPhysicsDDF::RayCastResponse   m_RayCastResponse;
        alignas(16) dmPhysicsDDF::RayCastMissed     m_RayCastMissed;
    } payload = {};

    payload.m_Collision.m_A.m_Position = Point3(1.0f, 2.0f, 3.0f);
    payload.m_Collision.m_A.m_Id = dmHashString64("collision_a");
    payload.m_Collision.m_A.m_Group = dmHashString64("group_a");
    payload.m_Collision.m_B.m_Position = Point3(4.0f, 5.0f, 6.0f);
    payload.m_Collision.m_B.m_Id = dmHashString64("collision_b");
    payload.m_Collision.m_B.m_Group = dmHashString64("group_b");

    payload.m_Contact.m_A.m_Position = Point3(7.0f, 8.0f, 9.0f);
    payload.m_Contact.m_A.m_InstancePosition = Point3(10.0f, 11.0f, 12.0f);
    payload.m_Contact.m_A.m_Normal = Vector3(0.0f, 1.0f, 0.0f);
    payload.m_Contact.m_A.m_RelativeVelocity = Vector3(1.0f, 2.0f, 3.0f);
    payload.m_Contact.m_A.m_Mass = 1.25f;
    payload.m_Contact.m_A.m_Id = dmHashString64("contact_a");
    payload.m_Contact.m_A.m_Group = dmHashString64("group_a");
    payload.m_Contact.m_B.m_Position = Point3(13.0f, 14.0f, 15.0f);
    payload.m_Contact.m_B.m_InstancePosition = Point3(16.0f, 17.0f, 18.0f);
    payload.m_Contact.m_B.m_Normal = Vector3(0.0f, -1.0f, 0.0f);
    payload.m_Contact.m_B.m_RelativeVelocity = Vector3(-1.0f, -2.0f, -3.0f);
    payload.m_Contact.m_B.m_Mass = 2.5f;
    payload.m_Contact.m_B.m_Id = dmHashString64("contact_b");
    payload.m_Contact.m_B.m_Group = dmHashString64("group_b");
    payload.m_Contact.m_Distance = 0.25f;
    payload.m_Contact.m_AppliedImpulse = 3.5f;

    payload.m_Trigger.m_Enter = true;
    payload.m_Trigger.m_A.m_Id = dmHashString64("trigger_a");
    payload.m_Trigger.m_A.m_Group = dmHashString64("group_a");
    payload.m_Trigger.m_B.m_Id = dmHashString64("trigger_b");
    payload.m_Trigger.m_B.m_Group = dmHashString64("group_b");

    payload.m_RayCastResponse.m_Fraction = 0.75f;
    payload.m_RayCastResponse.m_Position = Point3(19.0f, 20.0f, 21.0f);
    payload.m_RayCastResponse.m_Normal = Vector3(0.0f, 0.0f, 1.0f);
    payload.m_RayCastResponse.m_Id = dmHashString64("ray_id");
    payload.m_RayCastResponse.m_Group = dmHashString64("ray_group");
    payload.m_RayCastResponse.m_RequestId = 42;
    payload.m_RayCastMissed.m_RequestId = 43;

    dmGameSystem::PhysicsMessage messages[] =
    {
        { (uint32_t) offsetof(PhysicsEventBatchPayload, m_Collision),       dmGameSystem::PHYSICS_MESSAGE_TYPE_COLLISION },
        { (uint32_t) offsetof(PhysicsEventBatchPayload, m_Contact),         dmGameSystem::PHYSICS_MESSAGE_TYPE_CONTACT_POINT },
        { (uint32_t) offsetof(PhysicsEventBatchPayload, m_Trigger),         dmGameSystem::PHYSICS_MESSAGE_TYPE_TRIGGER },
        { (uint32_t) offsetof(PhysicsEventBatchPayload, m_RayCastResponse), dmGameSystem::PHYSICS_MESSAGE_TYPE_RAY_CAST_RESPONSE },
        { (uint32_t) offsetof(PhysicsEventBatchPayload, m_RayCastMissed),   dmGameSystem::PHYSICS_MESSAGE_TYPE_RAY_CAST_MISSED },
    };

    dmGameSystem::RunBatchedEventCallback(callback.m_Callback, DM_ARRAY_SIZE(messages), messages, (const uint8_t*) &payload);

    AssertLua(L,
        "local events = decoded_physics_events\n"
        "assert(#events == 5)\n"
        "assert(events[1].type == hash('collision_event'))\n"
        "assert(events[1].a.position == vmath.vector3(1, 2, 3))\n"
        "assert(events[1].a.id == hash('collision_a') and events[1].a.group == hash('group_a'))\n"
        "assert(events[1].b.position == vmath.vector3(4, 5, 6))\n"
        "assert(events[1].b.id == hash('collision_b') and events[1].b.group == hash('group_b'))\n"
        "assert(events[2].type == hash('contact_point_event'))\n"
        "assert(events[2].a.position == vmath.vector3(7, 8, 9))\n"
        "assert(events[2].a.instance_position == vmath.vector3(10, 11, 12))\n"
        "assert(events[2].a.normal == vmath.vector3(0, 1, 0))\n"
        "assert(events[2].a.relative_velocity == vmath.vector3(1, 2, 3))\n"
        "assert(events[2].a.mass == 1.25)\n"
        "assert(events[2].a.id == hash('contact_a') and events[2].a.group == hash('group_a'))\n"
        "assert(events[2].b.position == vmath.vector3(13, 14, 15))\n"
        "assert(events[2].b.instance_position == vmath.vector3(16, 17, 18))\n"
        "assert(events[2].b.normal == vmath.vector3(0, -1, 0))\n"
        "assert(events[2].b.relative_velocity == vmath.vector3(-1, -2, -3))\n"
        "assert(events[2].b.mass == 2.5)\n"
        "assert(events[2].b.id == hash('contact_b') and events[2].b.group == hash('group_b'))\n"
        "assert(events[2].distance == 0.25 and events[2].applied_impulse == 3.5)\n"
        "assert(events[3].type == hash('trigger_event') and events[3].enter)\n"
        "assert(events[3].a.id == hash('trigger_a') and events[3].a.group == hash('group_a'))\n"
        "assert(events[3].b.id == hash('trigger_b') and events[3].b.group == hash('group_b'))\n"
        "assert(events[4].type == hash('ray_cast_response'))\n"
        "assert(events[4].fraction == 0.75)\n"
        "assert(events[4].position == vmath.vector3(19, 20, 21))\n"
        "assert(events[4].normal == vmath.vector3(0, 0, 1))\n"
        "assert(events[4].id == hash('ray_id') and events[4].group == hash('ray_group'))\n"
        "assert(events[4].request_id == 42)\n"
        "assert(events[5].type == hash('ray_cast_missed') and events[5].request_id == 43)\n");

    lua_pushnil(L); lua_setglobal(L, "decoded_physics_events");
    lua_pushnil(L); lua_setglobal(L, "capture_physics_events");
    DestroyPhysicsTestCallback(L, &callback);
}

// Retained event tables remain independent across batches, including repeated hashes and more groups than the batch cache holds.
TEST_F(ComponentTest, PhysicsBatchedEventRetentionTest)
{
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    AssertLua(L,
        "physics_batches = {}\n"
        "function retain_physics_events(self, events)\n"
        "    physics_batches[#physics_batches + 1] = events\n"
        "end\n");
    PhysicsTestCallback callback = CreatePhysicsTestCallback(L, "retain_physics_events");
    dmPhysicsDDF::CollisionEvent events[24] = {};
    dmGameSystem::PhysicsMessage messages[DM_ARRAY_SIZE(events)];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(events); ++i)
    {
        char group[32];
        dmSnPrintf(group, sizeof(group), "group_%u", i);
        events[i].m_A.m_Group = dmHashString64(group);
        events[i].m_B.m_Group = dmHashString64("group_0");
        events[i].m_A.m_Id = dmHashString64("object_a");
        events[i].m_B.m_Id = dmHashString64("object_b");
        messages[i].m_Offset = i * sizeof(events[0]);
        messages[i].m_Type = dmGameSystem::PHYSICS_MESSAGE_TYPE_COLLISION;
    }
    int top = lua_gettop(L);
    for (uint32_t batch = 1; batch <= 2; ++batch)
    {
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(events); ++i)
            events[i].m_A.m_Position = Point3((float)batch, (float)i, 0.0f);
        dmGameSystem::RunBatchedEventCallback(callback.m_Callback, DM_ARRAY_SIZE(messages), messages, (const uint8_t*)events);
        ASSERT_EQ(top, lua_gettop(L));
        lua_gc(L, LUA_GCCOLLECT, 0);
    }
    AssertLua(L,
        "for batch, events in ipairs(physics_batches) do\n"
        "    assert(#events == 24)\n"
        "    for i, event in ipairs(events) do\n"
        "        assert(event.type == hash('collision_event'))\n"
        "        assert(event.a.id == hash('object_a') and event.b.id == hash('object_b'))\n"
        "        assert(event.a.group == hash('group_' .. (i - 1)))\n"
        "        assert(event.b.group == hash('group_0'))\n"
        "        assert(event.a.position == vmath.vector3(batch, i - 1, 0))\n"
        "    end\n"
        "end\n"
        "physics_batches[1][1].a.position.x = 99\n"
        "assert(physics_batches[1][2].a.position.x == 1)\n"
        "assert(physics_batches[2][1].a.position.x == 2)\n"
        "physics_batches = nil\n"
        "retain_physics_events = nil\n");
    DestroyPhysicsTestCallback(L, &callback);
}

// Hash bucket collisions, including zero and matching low bits, must preserve retained IDs across batches and GC.
TEST_F(ComponentTest, PhysicsBatchedEventIdCacheTest)
{
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    AssertLua(L,
              "retained_id_batches = {}\n"
              "function retain_id_batch(self, events)\n"
              "    retained_id_batches[#retained_id_batches + 1] = events\n"
              "end\n");
    PhysicsTestCallback callback = CreatePhysicsTestCallback(L, "retain_id_batch");
    const uint32_t event_count = 300;
    dmPhysicsDDF::CollisionEvent events[event_count] = {};
    dmGameSystem::PhysicsMessage messages[event_count];
    int top = lua_gettop(L);
    for (uint32_t batch = 0; batch < 2; ++batch)
    {
        for (uint32_t i = 0; i < event_count; ++i)
        {
            // Every ID shares the low 32 bits; both sides repeat it before eviction.
            events[i].m_A.m_Id = (dmhash_t)(batch * event_count + i) << 32;
            events[i].m_B.m_Id = events[i].m_A.m_Id;
            messages[i].m_Offset = i * sizeof(events[0]);
            messages[i].m_Type = dmGameSystem::PHYSICS_MESSAGE_TYPE_COLLISION;
        }
        dmGameSystem::RunBatchedEventCallback(callback.m_Callback, event_count, messages, (const uint8_t*)events);
        ASSERT_EQ(top, lua_gettop(L));
        lua_gc(L, LUA_GCCOLLECT, 0);
    }
    lua_getglobal(L, "retained_id_batches");
    for (uint32_t batch = 0; batch < 2; ++batch)
    {
        lua_rawgeti(L, -1, batch + 1);
        for (uint32_t i = 0; i < event_count; ++i)
        {
            lua_rawgeti(L, -1, i + 1);
            const char* sides[] = { "a", "b" };
            for (uint32_t side = 0; side < 2; ++side)
            {
                lua_getfield(L, -1, sides[side]);
                lua_getfield(L, -1, "id");
                ASSERT_EQ((dmhash_t)(batch * event_count + i) << 32, dmScript::CheckHash(L, -1));
                lua_pop(L, 2);
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    AssertLua(L, "retained_id_batches = nil; retain_id_batch = nil");
    DestroyPhysicsTestCallback(L, &callback);
}

/* Update mass for physics collision object */
TEST_F(ComponentTest, PhysicsUpdateMassTest)
{
    /* Setup:
    ** mass_object
    ** - [collisionobject] collision_object/mass_object.collisionobject
    ** - [script] collision_object/mass_object.script
    */

    dmHashEnableReverseHash(true);
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    const char* path_test_object = "/collision_object/mass_object.goc";

    dmhash_t hash_go_object = dmHashString64("/test_object");

    dmGameObject::HInstance go_b = Spawn(m_Factory, m_Collection, path_test_object, hash_go_object, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go_b);

    bool tests_done = false;
    while (!tests_done)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

        // check if tests are done
        lua_getglobal(L, "tests_done");
        tests_done = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

extern "C" void dmExportedSymbols();

int main(int argc, char **argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();

    dmLog::LogParams params;
    dmLog::LogInitialize(&params);

    dmHashEnableReverseHash(true);
    // Enable message descriptor translation when sending messages
    dmDDF::RegisterAllTypes();

    jc_test_init(&argc, argv);
    int result = jc_test_run_all();
    dmLog::LogFinalize();
    return result;
}
