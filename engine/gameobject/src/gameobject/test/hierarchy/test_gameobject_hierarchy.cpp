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

#include <algorithm>
#include <map>
#include <dlib/hash.h>
#include <dlib/message.h>
#include <dlib/dstrings.h>
#include <dlib/time.h>
#include <dlib/log.h>
#include <dlib/path.h>
#include <dlib/testutil.h>
#include <resource/resource.h>
#include "../gameobject.h"
#include "../gameobject_private.h"
#include "../gameobject_transform_private.h"
#include <gameobject/gameobject_ddf.h>

#define EPSILON 0.000001f

using namespace dmVMath;
using dmGameObject::SetBoneTransforms;

class HierarchyTest : public jc_test_base_class
{
protected:
    void SetUp() override
    {
        m_UpdateContext.m_DT = 1.0f / 60.0f;

        dmHashEnableReverseHash(true);

        dmResource::NewFactoryParams params;
        params.m_MaxResources = 16;
        params.m_Flags = RESOURCE_FACTORY_FLAGS_EMPTY;
        char path[DMPATH_MAX_PATH];
        m_Factory = dmResource::NewFactory(&params, dmTestUtil::MakeHostPath(path, sizeof(path), "build/src/gameobject/test/hierarchy"));
        dmScript::ContextParams script_context_params = {};
        m_ScriptContext = dmScript::NewContext(script_context_params);
        dmScript::Initialize(m_ScriptContext);
        m_Register = dmGameObject::NewRegister();
        dmGameObject::Initialize(m_Register, m_ScriptContext);

        m_Contexts.SetCapacity(7,16);
        m_Contexts.Put(dmHashString64("goc"), m_Register);
        m_Contexts.Put(dmHashString64("collectionc"), m_Register);
        m_Contexts.Put(dmHashString64("scriptc"), m_ScriptContext);
        m_Contexts.Put(dmHashString64("luac"), &m_ModuleContext);
        dmResource::RegisterTypes(m_Factory, &m_Contexts);

        dmGameObject::ComponentTypeCreateCtx component_create_ctx = {};
        component_create_ctx.m_Script = m_ScriptContext;
        component_create_ctx.m_Register = m_Register;
        component_create_ctx.m_Factory = m_Factory;
        dmGameObject::CreateRegisteredComponentTypes(&component_create_ctx);
        dmGameObject::SortComponentTypes(m_Register);

        m_Collection = dmGameObject::NewCollection("collection", m_Factory, m_Register, 1024, 0x0);
    }

    void TearDown() override
    {
        dmGameObject::DeleteCollection(m_Collection);
        dmGameObject::PostUpdate(m_Register);
        dmScript::Finalize(m_ScriptContext);
        dmScript::DeleteContext(m_ScriptContext);
        dmResource::DeleteFactory(m_Factory);
        dmGameObject::DeleteRegister(m_Register);
    }

public:

    dmScript::HContext m_ScriptContext;
    dmGameObject::UpdateContext m_UpdateContext;
    dmGameObject::HRegister m_Register;
    dmGameObject::HCollection m_Collection;
    dmResource::HFactory m_Factory;
    dmGameObject::ModuleContext m_ModuleContext;
    dmHashTable64<void*> m_Contexts;
};

static void SetCachedWorldTransform(dmGameObject::HCollection collection, dmGameObject::HInstance instance, const Matrix4& transform)
{
    dmGameObject::Collection* collection_ptr = dmGameObject::GetCollectionFromHandle(collection);
    dmGameObject::Instance* instance_ptr = dmGameObject::GetInstanceFromHandle(collection_ptr, instance);
    collection_ptr->m_WorldTransforms[instance_ptr->m_Index] = transform;
}

static void AssertWorldPosition(dmGameObject::HInstance instance, const Point3& expected)
{
    Point3 actual = dmGameObject::GetWorldPosition(instance);
    ASSERT_NEAR(expected.getX(), actual.getX(), EPSILON);
    ASSERT_NEAR(expected.getY(), actual.getY(), EPSILON);
    ASSERT_NEAR(expected.getZ(), actual.getZ(), EPSILON);
}

static void AssertWorldMatrix(dmGameObject::HInstance instance, const Matrix4& expected)
{
    const Matrix4& actual = dmGameObject::GetWorldMatrix(instance);
    for (uint32_t column = 0; column < 4; ++column)
    {
        for (uint32_t row = 0; row < 4; ++row)
        {
            float value = expected.getElem(column, row);
            float tolerance = 0.00005f * dmMath::Max(1.0f, fabsf(value));
            ASSERT_NEAR(value, actual.getElem(column, row), tolerance);
        }
    }
}

static void AssertPosition(dmGameObject::HInstance instance, const Point3& expected)
{
    Point3 actual = dmGameObject::GetPosition(instance);
    ASSERT_NEAR(expected.getX(), actual.getX(), EPSILON);
    ASSERT_NEAR(expected.getY(), actual.getY(), EPSILON);
    ASSERT_NEAR(expected.getZ(), actual.getZ(), EPSILON);
}

static void PostSetParentMessage(dmGameObject::HCollection collection, dmGameObject::HInstance child, dmGameObject::HInstance parent, bool keep_world_transform)
{
    dmGameObjectDDF::SetParent ddf = {};
    ddf.m_ParentId = parent ? dmGameObject::GetIdentifier(parent) : 0;
    ddf.m_KeepWorldTransform = keep_world_transform ? 1 : 0;

    dmMessage::URL receiver = {};
    receiver.m_Socket = dmGameObject::GetMessageSocket(collection);
    receiver.m_Path = dmGameObject::GetIdentifier(child);
    receiver.m_Fragment = 0;

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0x0, &receiver, dmGameObjectDDF::SetParent::m_DDFDescriptor->m_NameHash,
        0, (uintptr_t)dmGameObjectDDF::SetParent::m_DDFDescriptor, &ddf, sizeof(dmGameObjectDDF::SetParent), 0));
}

TEST_F(HierarchyTest, TestHierarchy1)
{
    for (int i = 0; i < 2; ++i)
    {
        dmGameObject::HInstance parent = dmGameObject::New(m_Collection, "/go.goc");
        dmGameObject::HInstance child = dmGameObject::New(m_Collection, "/go.goc");

        const float parent_rot = 3.14159265f / 4.0f;

        Point3 parent_pos(1, 2, 0);
        Point3 child_pos(4, 5, 0);

        Matrix4 parent_m = Matrix4::rotationZ(parent_rot);
        parent_m.setCol3(Vector4(parent_pos));

        Matrix4 child_m = Matrix4::identity();
        child_m.setCol3(Vector4(child_pos));

        dmGameObject::SetPosition(parent, parent_pos);
        dmGameObject::SetRotation(parent, Quat::rotationZ(parent_rot));
        dmGameObject::SetPosition(child, child_pos);

        ASSERT_EQ(0U, dmGameObject::GetDepth(child));
        ASSERT_EQ(0U, dmGameObject::GetDepth(parent));

        dmGameObject::SetParent(child, parent);

        ASSERT_EQ(0U, dmGameObject::GetChildCount(child));
        ASSERT_EQ(1U, dmGameObject::GetChildCount(parent));

        ASSERT_EQ(1U, dmGameObject::GetDepth(child));
        ASSERT_EQ(0U, dmGameObject::GetDepth(parent));

        bool ret;
        ret = dmGameObject::Update(m_Collection, &m_UpdateContext);
        ASSERT_TRUE(ret);
        ret = dmGameObject::PostUpdate(m_Collection);
        ASSERT_TRUE(ret);

        Point3 expected_child_pos = Point3((parent_m * child_pos).getXYZ());

        ASSERT_NEAR(0.0f, length(dmGameObject::GetWorldPosition(parent) - parent_pos), 0.001f);
        ASSERT_NEAR(0.0f, length(dmGameObject::GetWorldPosition(child) - expected_child_pos), 0.001f);

        if (i % 2 == 0)
        {
            dmGameObject::Delete(m_Collection, parent, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);
            ASSERT_EQ(0U, dmGameObject::GetDepth(child));
            ASSERT_EQ(0U, dmGameObject::GetChildCount(child));
            dmGameObject::Delete(m_Collection, child, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);
        }
        else
        {
            dmGameObject::Delete(m_Collection, child, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);
            ASSERT_EQ(0U, dmGameObject::GetDepth(parent));
            ASSERT_EQ(0U, dmGameObject::GetChildCount(parent));
            dmGameObject::Delete(m_Collection, parent, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);
        }
    }
}

TEST_F(HierarchyTest, TestHierarchy2)
{
    // Test transform
    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child_child = dmGameObject::New(m_Collection, "/go.goc");

    const float parent_rot = 3.14159265f / 4.0f;
    const float child_rot = 3.14159265f / 5.0f;

    Point3 parent_pos(1, 1, 0);
    Point3 child_pos(0, 1, 0);
    Point3 child_child_pos(7, 2, 0);

    Matrix4 parent_m = Matrix4::rotationZ(parent_rot);
    parent_m.setCol3(Vector4(parent_pos));

    Matrix4 child_m = Matrix4::rotationZ(child_rot);
    child_m.setCol3(Vector4(child_pos));

    Matrix4 child_child_m = Matrix4::identity();
    child_child_m.setCol3(Vector4(child_child_pos));

    dmGameObject::SetPosition(parent, parent_pos);
    dmGameObject::SetRotation(parent, Quat::rotationZ(parent_rot));
    dmGameObject::SetPosition(child, child_pos);
    dmGameObject::SetRotation(child, Quat::rotationZ(child_rot));
    dmGameObject::SetPosition(child_child, child_child_pos);

    dmGameObject::SetParent(child, parent);
    dmGameObject::SetParent(child_child, child);

    ASSERT_EQ(1U, dmGameObject::GetChildCount(child));
    ASSERT_EQ(1U, dmGameObject::GetChildCount(parent));

    ASSERT_EQ(0U, dmGameObject::GetDepth(parent));
    ASSERT_EQ(1U, dmGameObject::GetDepth(child));
    ASSERT_EQ(2U, dmGameObject::GetDepth(child_child));

    bool ret;
    ret = dmGameObject::Update(m_Collection, &m_UpdateContext);
    ASSERT_TRUE(ret);

    Point3 expected_child_pos = Point3((parent_m * child_pos).getXYZ());
    Point3 expected_child_child_pos = Point3(((parent_m * child_m) * child_child_pos).getXYZ());
    Point3 expected_child_child_pos2 = Point3(((parent_m * child_m) * child_child_m).getCol3().getXYZ());

    ASSERT_NEAR(0.0f, length(dmGameObject::GetWorldPosition(parent) - parent_pos), 0.001f);
    ASSERT_NEAR(0.0f, length(dmGameObject::GetWorldPosition(child) - expected_child_pos), 0.001f);
    ASSERT_NEAR(0.0f, length(dmGameObject::GetWorldPosition(child_child) - expected_child_child_pos), 0.001f);
    ASSERT_NEAR(0.0f, length(dmGameObject::GetWorldPosition(child_child) - expected_child_child_pos2), 0.001f);

    dmGameObject::Delete(m_Collection, parent, false);
    dmGameObject::Delete(m_Collection, child, false);
    dmGameObject::Delete(m_Collection, child_child, false);
}

TEST_F(HierarchyTest, TestHierarchy3)
{
    // Test with siblings
    for (int i = 0; i < 3; ++i)
    {
        dmGameObject::HInstance parent = dmGameObject::New(m_Collection, "/go.goc");
        dmGameObject::HInstance child1 = dmGameObject::New(m_Collection, "/go.goc");
        dmGameObject::HInstance child2 = dmGameObject::New(m_Collection, "/go.goc");

        ASSERT_EQ(0U, dmGameObject::GetDepth(child1));
        ASSERT_EQ(0U, dmGameObject::GetDepth(child2));
        ASSERT_EQ(0U, dmGameObject::GetDepth(parent));

        ASSERT_EQ(0U, dmGameObject::GetChildCount(child1));
        ASSERT_EQ(0U, dmGameObject::GetChildCount(child2));
        ASSERT_EQ(0U, dmGameObject::GetChildCount(parent));

        dmGameObject::SetParent(child1, parent);

        ASSERT_EQ(0U, dmGameObject::GetChildCount(child1));
        ASSERT_EQ(0U, dmGameObject::GetChildCount(child2));
        ASSERT_EQ(1U, dmGameObject::GetChildCount(parent));

        dmGameObject::SetParent(child2, parent);

        ASSERT_EQ(0U, dmGameObject::GetChildCount(child1));
        ASSERT_EQ(0U, dmGameObject::GetChildCount(child2));
        ASSERT_EQ(2U, dmGameObject::GetChildCount(parent));

        ASSERT_EQ(1U, dmGameObject::GetDepth(child1));
        ASSERT_EQ(1U, dmGameObject::GetDepth(child2));
        ASSERT_EQ(0U, dmGameObject::GetDepth(parent));

        bool ret;
        ret = dmGameObject::Update(m_Collection, &m_UpdateContext);
        ASSERT_TRUE(ret);
        ret = dmGameObject::PostUpdate(m_Collection);
        ASSERT_TRUE(ret);

        // Test all possible delete orders in this configuration
        if (i == 0)
        {
            dmGameObject::Delete(m_Collection, parent, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);

            ASSERT_EQ(0U, dmGameObject::GetDepth(child1));
            ASSERT_EQ(0U, dmGameObject::GetDepth(child2));

            dmGameObject::Delete(m_Collection, child1, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);

            ASSERT_EQ(0U, dmGameObject::GetDepth(child2));

            dmGameObject::Delete(m_Collection, child2, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);
        }
        else if (i == 1)
        {
            dmGameObject::Delete(m_Collection, child1, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);

            ASSERT_EQ(1U, dmGameObject::GetChildCount(parent));
            ASSERT_EQ(0U, dmGameObject::GetDepth(parent));
            ASSERT_EQ(1U, dmGameObject::GetDepth(child2));

            dmGameObject::Delete(m_Collection, parent, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);

            ASSERT_EQ(0U, dmGameObject::GetDepth(child2));

            dmGameObject::Delete(m_Collection, child2, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);
        }
        else if (i == 2)
        {
            dmGameObject::Delete(m_Collection, child2, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);

            ASSERT_EQ(1U, dmGameObject::GetChildCount(parent));
            ASSERT_EQ(0U, dmGameObject::GetDepth(parent));
            ASSERT_EQ(1U, dmGameObject::GetDepth(child1));

            dmGameObject::Delete(m_Collection, parent, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);

            ASSERT_EQ(0U, dmGameObject::GetDepth(child1));

            dmGameObject::Delete(m_Collection, child1, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);
        }
        else
        {
            assert(false);
        }
    }
}

TEST_F(HierarchyTest, TestUpdateTransformsForInstance)
{
    // Build a simple three-level hierarchy: parent -> child -> grandchild
    dmGameObject::HInstance parent      = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child       = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance grandchild  = dmGameObject::New(m_Collection, "/go.goc");

    // Initial local transforms
    Point3 parent_pos(1, 2, 0);
    const float parent_angle = 0.25f;
    Quat   parent_rot = Quat::rotationZ(parent_angle);
    Point3 child_pos(3, 0, 0);
    const float child_angle = 0.5f;
    Quat   child_rot = Quat::rotationZ(child_angle);
    Point3 grandchild_pos(0, 4, 0);

    dmGameObject::SetPosition(parent, parent_pos);
    dmGameObject::SetRotation(parent, parent_rot);
    dmGameObject::SetPosition(child, child_pos);
    dmGameObject::SetRotation(child, child_rot);
    dmGameObject::SetPosition(grandchild, grandchild_pos);

    dmGameObject::SetParent(child, parent);
    dmGameObject::SetParent(grandchild, child);

    // Initialize world transforms
    bool ret = dmGameObject::Update(m_Collection, &m_UpdateContext);
    ASSERT_TRUE(ret);
    ret = dmGameObject::PostUpdate(m_Collection);
    ASSERT_TRUE(ret);

    // Capture original world positions
    Point3 grandchild_world_before  = dmGameObject::GetWorldPosition(grandchild);

    // Modify parent local transform mid-frame
    Point3 parent_pos_new(10, 0, 0);
    dmGameObject::SetPosition(parent, parent_pos_new);

    // Update transforms only for the child chain (parent -> child)
    dmGameObject::Collection* collection = dmGameObject::GetCollectionFromHandle(m_Collection);
    dmGameObject::UpdateTransformsForInstance(collection, dmGameObject::GetInstanceFromHandle(collection, child));

    // Manually compute expected child world using matrices
    Matrix4 parent_world = Matrix4::rotationZ(parent_angle);
    parent_world.setCol3(Vector4(parent_pos_new));
    Matrix4 child_local = Matrix4::rotationZ(child_angle);
    child_local.setCol3(Vector4(child_pos));
    Point3 expected_child_world = Point3((parent_world * child_local).getCol3().getXYZ());

    ASSERT_NEAR(0.0f, length(dmGameObject::GetWorldPosition(child) - expected_child_world), 0.001f);

    // Parent world should also be updated by the chain update
    ASSERT_NEAR(0.0f, length(dmGameObject::GetWorldPosition(parent) - parent_pos_new), 0.001f);

    // Grandchild should still have the old world transform (since descendants aren't updated)
    ASSERT_NEAR(0.0f, length(dmGameObject::GetWorldPosition(grandchild) - grandchild_world_before), 0.001f);

    // Now update grandchild specifically and verify it changes
    dmGameObject::UpdateTransformsForInstance(collection, dmGameObject::GetInstanceFromHandle(collection, grandchild));
    Point3 grandchild_world_after = dmGameObject::GetWorldPosition(grandchild);
    ASSERT_GT(length(grandchild_world_after - grandchild_world_before), 0.0001f);

    // Cleanup
    dmGameObject::Delete(m_Collection, parent, true);
    ret = dmGameObject::PostUpdate(m_Collection);
    ASSERT_TRUE(ret);
}

// Direct position writes and explicit Euler setters must remain valid through reparenting and
// deletion, and a reused transform slot must start with identity and no parent.
TEST_F(HierarchyTest, TransformPropertyPointersSurviveHierarchyChanges)
{
    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, 0);
    dmGameObject::HInstance child = dmGameObject::New(m_Collection, 0);
    dmGameObject::HInstance grandchild = dmGameObject::New(m_Collection, 0);
    dmGameObject::SetPosition(parent, Point3(10, 0, 0));
    dmGameObject::SetScale(parent, Vector3(2, 3, 4));
    dmGameObject::SetPosition(child, Point3(1, 0, 0));
    dmGameObject::SetPosition(grandchild, Point3(1, 0, 0));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(child, parent));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(grandchild, child));

    dmGameObject::PropertyOptions options;
    dmGameObject::PropertyDesc position;
    dmGameObject::PropertyDesc euler;
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(child, 0, dmHashString64("position"), options, position));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(child, 0, dmHashString64("euler"), options, euler));
    float* position_ptr = position.m_ValuePtr;
    ASSERT_NE((float*)0, position_ptr);
    ASSERT_EQ((float*)0, euler.m_ValuePtr);

    position_ptr[0] = 4;
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(child, 0, dmHashString64("euler.z"), options, dmGameObject::PropertyVar(90.0f)));
    dmGameObject::UpdateTransforms(m_Collection);
    AssertWorldPosition(child, Point3(18, 0, 0));
    AssertWorldPosition(grandchild, Point3(18, 3, 0));

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(child, 0));
    dmGameObject::UpdateTransforms(m_Collection);
    AssertWorldPosition(child, Point3(4, 0, 0));
    AssertWorldPosition(grandchild, Point3(4, 1, 0));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(child, parent));
    dmGameObject::UpdateTransforms(m_Collection);
    AssertWorldPosition(grandchild, Point3(18, 3, 0));

    dmGameObject::PropertyDesc current;
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(child, 0, dmHashString64("position"), options, current));
    ASSERT_EQ(position_ptr, current.m_ValuePtr);
    dmGameObject::Collection* collection = dmGameObject::GetCollectionFromHandle(m_Collection);
    uint32_t slot = dmGameObject::GetInstanceFromHandle(collection, child)->m_Index;
    dmGameObject::Delete(m_Collection, child, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::UpdateTransforms(m_Collection);
    AssertWorldPosition(grandchild, Point3(12, 0, 0));

    dmGameObject::HInstance replacement = dmGameObject::New(m_Collection, 0);
    ASSERT_EQ(slot, dmGameObject::GetInstanceFromHandle(collection, replacement)->m_Index);
    dmGameObject::UpdateTransforms(m_Collection);
    AssertWorldPosition(replacement, Point3(0, 0, 0));
    ASSERT_EQ((dmGameObject::HInstance)0, dmGameObject::GetParent(replacement));
    ASSERT_NEAR(1.0f, dmGameObject::GetRotation(replacement).getW(), EPSILON);
    ASSERT_NEAR(1.0f, dmGameObject::GetScale(replacement).getX(), EPSILON);
}

// Parents allocated after their children must still update first, including after a
// same-depth reparent that keeps the traversal order valid.
TEST_F(HierarchyTest, TransformOrderUpdatesParentsFirst)
{
    dmGameObject::HInstance grandchild = dmGameObject::New(m_Collection, 0);
    dmGameObject::HInstance child = dmGameObject::New(m_Collection, 0);
    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, 0);
    dmGameObject::HInstance other_parent = dmGameObject::New(m_Collection, 0);
    dmGameObject::SetPosition(parent, Point3(10, 0, 0));
    dmGameObject::SetRotation(parent, Quat::rotationZ(3.14159265f / 2.0f));
    dmGameObject::SetScale(parent, Vector3(2, 2, 2));
    dmGameObject::SetPosition(other_parent, Point3(100, 0, 0));
    dmGameObject::SetPosition(child, Point3(1, 0, 0));
    dmGameObject::SetPosition(grandchild, Point3(2, 0, 0));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(grandchild, child));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(child, parent));

    dmGameObject::UpdateTransforms(m_Collection);
    AssertWorldPosition(child, Point3(10, 2, 0));
    AssertWorldPosition(grandchild, Point3(10, 6, 0));

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(child, other_parent));
    dmGameObject::UpdateTransforms(m_Collection);
    AssertWorldPosition(child, Point3(101, 0, 0));
    AssertWorldPosition(grandchild, Point3(103, 0, 0));

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(grandchild, parent));
    dmGameObject::UpdateTransforms(m_Collection);
    AssertWorldPosition(grandchild, Point3(10, 4, 0));
}

// Deleting a middle node and reusing its slot must preserve the traversal;
// scene inspection must also see new roots before the next transform update.
TEST_F(HierarchyTest, TransformOrderSurvivesDeletionAndSlotReuse)
{
    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, 0);
    dmGameObject::HInstance child = dmGameObject::New(m_Collection, 0);
    dmGameObject::HInstance grandchild = dmGameObject::New(m_Collection, 0);
    dmGameObject::SetPosition(parent, Point3(10, 0, 0));
    dmGameObject::SetPosition(child, Point3(1, 0, 0));
    dmGameObject::SetPosition(grandchild, Point3(2, 0, 0));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(child, parent));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(grandchild, child));
    dmGameObject::UpdateTransforms(m_Collection);
    AssertWorldPosition(grandchild, Point3(13, 0, 0));

    dmGameObject::Collection* collection = dmGameObject::GetCollectionFromHandle(m_Collection);
    uint32_t slot = dmGameObject::GetInstanceFromHandle(collection, child)->m_Index;
    dmGameObject::Delete(m_Collection, child, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::HInstance replacement = dmGameObject::New(m_Collection, 0);
    ASSERT_EQ(slot, dmGameObject::GetInstanceFromHandle(collection, replacement)->m_Index);
    dmGameObject::SetPosition(replacement, Point3(100, 0, 0));

    dmGameObject::SceneNode root;
    ASSERT_TRUE(dmGameObject::TraverseGetRoot(m_Register, &root));
    dmGameObject::SceneNodeIterator it = dmGameObject::TraverseIterateChildren(&root);
    uint32_t roots = 0;
    while (dmGameObject::TraverseIterateNext(&it))
    {
        ASSERT_TRUE(it.m_Node.m_Instance == parent || it.m_Node.m_Instance == replacement);
        ++roots;
    }
    ASSERT_EQ(2U, roots);
    dmGameObject::UpdateTransforms(m_Collection);
    AssertWorldPosition(grandchild, Point3(12, 0, 0));
    AssertWorldPosition(replacement, Point3(100, 0, 0));

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(parent, replacement));
    dmGameObject::UpdateTransforms(m_Collection);
    AssertWorldPosition(grandchild, Point3(112, 0, 0));
    dmGameObject::Delete(m_Collection, replacement, true);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::UpdateTransforms(m_Collection);
    for (uint32_t level = 0; level < dmGameObject::MAX_HIERARCHICAL_DEPTH; ++level)
        ASSERT_EQ(0U, collection->m_LevelIndices[level].Size());
}

// Equal owner slots in two collections must read their respective transforms.
// Resolving a deleted collection for a later pass must fail.
TEST_F(HierarchyTest, ComponentWorldMatrixUsesCallbackCollection)
{
    dmGameObject::HCollection other = dmGameObject::NewCollection("other", m_Factory, m_Register, 1024, 0);
    ASSERT_NE((dmGameObject::HCollection)0, other);
    dmGameObject::HGameObject first = dmGameObject::New(m_Collection, 0);
    dmGameObject::HGameObject second = dmGameObject::New(other, 0);
    ASSERT_NE((dmGameObject::HGameObject)0, first);
    ASSERT_NE((dmGameObject::HGameObject)0, second);
    ASSERT_EQ(dmGameObject::GetInstanceFromHandle(first)->m_Index, dmGameObject::GetInstanceFromHandle(second)->m_Index);
    dmGameObject::SetPosition(first, Point3(2, 0, 0));
    dmGameObject::SetPosition(second, Point3(7, 0, 0));
    dmGameObject::UpdateTransforms(m_Collection);
    dmGameObject::UpdateTransforms(other);

    const dmGameObject::Collection* a = dmGameObject::GetComponentCollection(m_Collection);
    const dmGameObject::Collection* b = dmGameObject::GetComponentCollection(other);
    ASSERT_NE((const dmGameObject::Collection*)0, a);
    ASSERT_NE((const dmGameObject::Collection*)0, b);
    ASSERT_EQ(2.0f, dmGameObject::GetComponentWorldMatrix(a, first).getTranslation().getX());
    ASSERT_EQ(7.0f, dmGameObject::GetComponentWorldMatrix(b, second).getTranslation().getX());

    dmGameObject::DeleteCollection(other);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Register));
    ASSERT_EQ((const dmGameObject::Collection*)0, dmGameObject::GetComponentCollection(other));
}

// Repeated depth changes and slot reuse must preserve all world matrices, including
// when entries cross several depth boundaries in a single hierarchy operation.
TEST_F(HierarchyTest, TransformOrderMatchesReferenceDuringChurn)
{
    const uint32_t count = 32;
    dmGameObject::HInstance instances[count];
    for (uint32_t i = count; i > 0; --i)
        instances[i - 1] = dmGameObject::New(m_Collection, 0);
    for (uint32_t i = 1; i < count; ++i)
        ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(instances[i], instances[i - 1]));

    dmGameObject::Collection* collection = dmGameObject::GetCollectionFromHandle(m_Collection);
    uint32_t random = 12345;
    for (uint32_t frame = 0; frame < 128; ++frame)
    {
        random = random * 1664525 + 1013904223;
        uint32_t child = 1 + random % (count - 1);
        if (frame % 4 == 0)
        {
            dmGameObject::Delete(m_Collection, instances[child], false);
            ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
            instances[child] = dmGameObject::New(m_Collection, 0);
        }
        random = random * 1664525 + 1013904223;
        uint32_t parent = random % (child + 1);
        ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(instances[child], parent == child ? 0 : instances[parent]));

        Matrix4 expected[count];
        for (uint32_t i = 0; i < count; ++i)
        {
            Point3 position(0.01f * i, 0.02f * frame, 0.03f * i);
            Quat rotation = Quat::rotationZ(0.03f * i + 0.001f * frame);
            Vector3 scale(1.01f, 0.99f, 1.0f);
            dmGameObject::SetPosition(instances[i], position);
            dmGameObject::SetRotation(instances[i], rotation);
            dmGameObject::SetScale(instances[i], scale);
            Matrix4 local = Matrix4::translation(Vector3(position)) * Matrix4::rotation(rotation) * Matrix4::scale(scale);
            dmGameObject::HInstance parent_instance = dmGameObject::GetParent(instances[i]);
            expected[i] = local;
            if (parent_instance)
            {
                uint32_t parent_index = 0;
                while (parent_index < i && instances[parent_index] != parent_instance)
                    ++parent_index;
                ASSERT_LT(parent_index, i);
                expected[i] = expected[parent_index] * local;
            }
        }
        dmGameObject::UpdateTransforms(m_Collection);
        const dmGameObject::Collection* component_collection = dmGameObject::GetComponentCollection(m_Collection);
        ASSERT_EQ(collection, component_collection);
        for (uint32_t i = 0; i < count; ++i)
        {
            dmGameObject::Instance* instance = dmGameObject::GetInstanceFromHandle(collection, instances[i]);
            const Matrix4& actual = dmGameObject::GetWorldMatrix(collection, instance);
            const Matrix4& component_world = dmGameObject::GetComponentWorldMatrix(component_collection, instances[i]);
            ASSERT_EQ(0, memcmp(&actual, &component_world, sizeof(actual)));
            for (uint32_t column = 0; column < 4; ++column)
            {
                for (uint32_t row = 0; row < 4; ++row)
                    ASSERT_NEAR(expected[i].getElem(column, row), actual.getElem(column, row), 0.001f);
            }
        }
    }
}

// A rotated child under non-uniform scale produces shear; descendants must use
// that full affine basis instead of a world TRS approximation.
TEST_F(HierarchyTest, WorldTransformsPreserveShear)
{
    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, 0);
    dmGameObject::HInstance child = dmGameObject::New(m_Collection, 0);
    dmGameObject::HInstance grandchild = dmGameObject::New(m_Collection, 0);
    dmGameObject::SetScale(parent, Vector3(2, 1, 1));
    dmGameObject::SetRotation(child, Quat::rotationZ(3.14159265f / 4.0f));
    dmGameObject::SetPosition(grandchild, Point3(1, 0, 0));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(child, parent));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(grandchild, child));
    dmGameObject::UpdateTransforms(m_Collection);

    Matrix4 child_world = Matrix4::scale(Vector3(2, 1, 1)) * Matrix4::rotationZ(3.14159265f / 4.0f);
    AssertWorldMatrix(child, child_world);
    AssertWorldMatrix(grandchild, child_world * Matrix4::translation(Vector3(1, 0, 0)));
    AssertWorldPosition(grandchild, Point3(2.0f * M_SQRT1_2, M_SQRT1_2, 0));
    ASSERT_NEAR(-1.5f, dot(child_world.getCol0(), child_world.getCol1()), EPSILON);
}

// Both bulk and ancestor-chain updates must match general matrix multiplication
// across mixed-axis rotations, shear, negative scale, and singular zero scale.
TEST_F(HierarchyTest, WorldTransformsMatchMatrixReference)
{
    const uint32_t count = 5;
    dmGameObject::HInstance instances[count];
    for (uint32_t i = 0; i < count; ++i)
    {
        instances[i] = dmGameObject::New(m_Collection, 0);
        if (i)
            ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(instances[i], instances[i - 1]));
    }
    const Vector3 scales[] = {
        Vector3(2, 1, 1), Vector3(1, -2, 0.5f), Vector3(0, 2, -1),
        Vector3(1.01f, 0.99f, 1.02f), Vector3(0.01f, 10, 0.5f), Vector3(0.8f, 1.5f, 1.1f)
    };
    dmGameObject::Collection* collection = dmGameObject::GetCollectionFromHandle(m_Collection);
    for (uint32_t frame = 0; frame < 64; ++frame)
    {
        Matrix4 expected[count];
        for (uint32_t i = 0; i < count; ++i)
        {
            Vector3 position(0.25f * i, -0.1f * frame, 0.03f * (i + frame));
            Quat rotation = Quat::rotationX(0.05f * frame) * Quat::rotationY(0.1f * i) * Quat::rotationZ(0.07f * (frame + i));
            Vector3 scale = scales[(frame + i) % (sizeof(scales) / sizeof(scales[0]))];
            dmGameObject::SetPosition(instances[i], Point3(position));
            dmGameObject::SetRotation(instances[i], rotation);
            dmGameObject::SetScale(instances[i], scale);
            Matrix4 local = Matrix4::translation(position) * Matrix4::rotation(rotation) * Matrix4::scale(scale);
            expected[i] = i ? expected[i - 1] * local : local;
        }
        if (frame & 1)
            dmGameObject::UpdateTransformsForInstance(collection, dmGameObject::GetInstanceFromHandle(collection, instances[count - 1]));
        else
            dmGameObject::UpdateTransforms(m_Collection);
        for (uint32_t i = 0; i < count; ++i)
            AssertWorldMatrix(instances[i], expected[i]);
    }
}

// An instance refresh must commit pending Euler data before producing its world matrix.
TEST_F(HierarchyTest, InstanceRefreshCommitsPendingRotation)
{
    dmGameObject::HInstance go = dmGameObject::New(m_Collection, 0);
    dmGameObject::Collection* collection = dmGameObject::GetCollectionFromHandle(m_Collection);
    dmGameObject::Instance* instance = dmGameObject::GetInstanceFromHandle(collection, go);
    dmGameObject::EulerRotation* euler = dmGameObject::GetEulerRotation(collection, instance, true);
    euler->m_Value.setZ(90);
    dmGameObject::MarkEulerRotationPending(&collection->m_EulerRotations, euler);

    dmGameObject::UpdateTransformsForInstance(collection, instance);
    ASSERT_NEAR(M_SQRT1_2, dmGameObject::GetRotation(go).getZ(), 0.0001f);
    ASSERT_NEAR(M_SQRT1_2, dmGameObject::GetRotation(go).getW(), 0.0001f);
    Vector4 x_axis = dmGameObject::GetWorldMatrix(go).getCol0();
    ASSERT_NEAR(0.0f, x_axis.getX(), 0.0001f);
    ASSERT_NEAR(1.0f, x_axis.getY(), 0.0001f);
}

// Batched Euler animation writeback leaves objects without changed Euler tracks untouched.
TEST_F(HierarchyTest, EulerWritebackSkipsUnmarkedSlots)
{
    const uint32_t count = 49;
    dmGameObject::HInstance objects[count];
    Quat untouched = dmVMath::EulerToQuat(Vector3(45, 0, 0));
    Quat committed = dmVMath::EulerToQuat(Vector3(0, 0, 90));
    for (uint32_t i = 0; i < count; ++i)
    {
        objects[i] = dmGameObject::New(m_Collection, 0);
        dmGameObject::SetRotation(objects[i], untouched);
        if (i == 0 || i == 15 || i == 16 || i == 48)
        {
            dmGameObject::PropertyVar target(Vector3(0, 0, 90));
            ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::Animate(m_Collection, objects[i], 0,
                dmHashString64("euler"), dmGameObject::PLAYBACK_ONCE_FORWARD, target,
                dmEasing::Curve(dmEasing::TYPE_LINEAR), 0, 0, 0, 0, 0));
        }
    }
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    for (uint32_t i = 0; i < count; ++i)
    {
        Quat expected = (i == 0 || i == 15 || i == 16 || i == 48) ? committed : untouched;
        Quat actual = dmGameObject::GetRotation(objects[i]);
        for (uint32_t axis = 0; axis < 4; ++axis)
            ASSERT_NEAR(expected.getElem(axis), actual.getElem(axis), 0.0001f);
    }
    dmGameObject::SetRotation(objects[0], untouched);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    for (uint32_t axis = 0; axis < 4; ++axis)
        ASSERT_NEAR(untouched.getElem(axis), dmGameObject::GetRotation(objects[0]).getElem(axis), 0.0001f);
}

TEST_F(HierarchyTest, TransformChangesMarkCollectionDirty)
{
    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child = dmGameObject::New(m_Collection, "/go.goc");

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_FALSE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);

    dmGameObject::SetPosition(parent, Point3(1, 2, 3));
    ASSERT_TRUE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);
    dmGameObject::UpdateTransforms(dmGameObject::GetCollectionFromHandle(m_Collection));
    ASSERT_FALSE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);

    dmGameObject::SetRotation(parent, Quat::rotationZ(0.5f));
    ASSERT_TRUE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);
    dmGameObject::UpdateTransforms(dmGameObject::GetCollectionFromHandle(m_Collection));
    ASSERT_FALSE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);

    dmGameObject::SetScale(parent, Vector3(2, 3, 4));
    ASSERT_TRUE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);
    dmGameObject::UpdateTransforms(dmGameObject::GetCollectionFromHandle(m_Collection));
    ASSERT_FALSE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetPropertyFromVector3(parent, 0, dmHashString64("position"), Vector3(4, 5, 6)));
    ASSERT_TRUE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);
    dmGameObject::UpdateTransforms(dmGameObject::GetCollectionFromHandle(m_Collection));
    ASSERT_FALSE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetPropertyFromQuat(parent, 0, dmHashString64("rotation"), Quat::rotationZ(0.25f)));
    ASSERT_TRUE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);
    dmGameObject::UpdateTransforms(dmGameObject::GetCollectionFromHandle(m_Collection));
    ASSERT_FALSE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetPropertyFromVector3(parent, 0, dmHashString64("euler"), Vector3(0, 0, 45)));
    ASSERT_TRUE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);
    dmGameObject::UpdateTransforms(dmGameObject::GetCollectionFromHandle(m_Collection));
    ASSERT_FALSE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetPropertyFromVector3(parent, 0, dmHashString64("scale"), Vector3(2, 2, 2)));
    ASSERT_TRUE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);
    dmGameObject::UpdateTransforms(dmGameObject::GetCollectionFromHandle(m_Collection));
    ASSERT_FALSE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(child, parent));
    ASSERT_TRUE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);
    dmGameObject::UpdateTransforms(dmGameObject::GetCollectionFromHandle(m_Collection));
    ASSERT_FALSE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);

    dmGameObject::SetBone(child, true);
    dmTransform::Transform component_transform;
    component_transform.SetIdentity();
    dmTransform::Transform bone_transform;
    bone_transform.SetIdentity();
    bone_transform.SetTranslation(Vector3(7, 8, 9));
    ASSERT_EQ(1u, dmGameObject::SetBoneTransforms(child, component_transform, &bone_transform, 1));
    ASSERT_TRUE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);

    dmGameObject::Delete(m_Collection, parent, true);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
}

TEST_F(HierarchyTest, DeleteWithReparentMarksCollectionDirty)
{
    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::SetParent(child, parent);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_FALSE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);

    dmGameObject::Delete(m_Collection, parent, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);
    ASSERT_EQ((dmGameObject::HInstance) 0, dmGameObject::GetParent(child));

    dmGameObject::Delete(m_Collection, child, false);
}

TEST_F(HierarchyTest, DeleteWithReparentUpdatesPromotedSubtree)
{
    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance grandchild = dmGameObject::New(m_Collection, "/go.goc");

    dmGameObject::SetPosition(parent, Point3(10, 0, 0));
    dmGameObject::SetPosition(child, Point3(1, 0, 0));
    dmGameObject::SetPosition(grandchild, Point3(2, 0, 0));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(child, parent));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(grandchild, child));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    SetCachedWorldTransform(m_Collection, child, Matrix4::translation(Vector3(100, 100, 100)));
    SetCachedWorldTransform(m_Collection, grandchild, Matrix4::translation(Vector3(200, 200, 200)));

    dmGameObject::Delete(m_Collection, parent, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);
    ASSERT_EQ((dmGameObject::HInstance) 0, dmGameObject::GetParent(child));

    dmGameObject::UpdateTransforms(dmGameObject::GetCollectionFromHandle(m_Collection));
    AssertWorldPosition(child, Point3(1, 0, 0));
    AssertWorldPosition(grandchild, Point3(3, 0, 0));

    dmGameObject::Delete(m_Collection, child, true);
}

TEST_F(HierarchyTest, DirtyCollectionRefreshesAllWorldTransforms)
{
    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child = dmGameObject::New(m_Collection, "/go.goc");

    dmGameObject::SetPosition(parent, Point3(10, 0, 0));
    dmGameObject::SetPosition(child, Point3(1, 0, 0));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(child, parent));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    SetCachedWorldTransform(m_Collection, parent, Matrix4::translation(Vector3(100, 100, 100)));
    SetCachedWorldTransform(m_Collection, child, Matrix4::translation(Vector3(200, 200, 200)));
    dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms = 1;

    dmGameObject::UpdateTransforms(dmGameObject::GetCollectionFromHandle(m_Collection));
    AssertWorldPosition(parent, Point3(10, 0, 0));
    AssertWorldPosition(child, Point3(11, 0, 0));
}

TEST_F(HierarchyTest, FailedSetParentMessageDoesNotModifyTransform)
{
    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child = dmGameObject::New(m_Collection, "/go.goc");
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, parent, "parent"));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, child, "child"));

    dmGameObject::SetPosition(parent, Point3(10, 0, 0));
    dmGameObject::SetPosition(child, Point3(1, 0, 0));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(child, parent));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_FALSE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);

    Point3 parent_position_before = dmGameObject::GetPosition(parent);
    Point3 parent_world_before = dmGameObject::GetWorldPosition(parent);
    Point3 child_world_before = dmGameObject::GetWorldPosition(child);

    PostSetParentMessage(m_Collection, parent, child, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_EQ((dmGameObject::HInstance) 0, dmGameObject::GetParent(parent));
    ASSERT_EQ(parent, dmGameObject::GetParent(child));
    AssertPosition(parent, parent_position_before);
    AssertWorldPosition(parent, parent_world_before);
    AssertWorldPosition(child, child_world_before);
    ASSERT_FALSE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);

    PostSetParentMessage(m_Collection, parent, child, true);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_EQ((dmGameObject::HInstance) 0, dmGameObject::GetParent(parent));
    ASSERT_EQ(parent, dmGameObject::GetParent(child));
    AssertPosition(parent, parent_position_before);
    AssertWorldPosition(parent, parent_world_before);
    AssertWorldPosition(child, child_world_before);
    ASSERT_FALSE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);

    dmGameObject::Delete(m_Collection, parent, true);
}

TEST_F(HierarchyTest, TestHierarchy4)
{
    // Test RESULT_MAXIMUM_HIEARCHICAL_DEPTH

    static const uint32_t max_levels = dmGameObject::MAX_HIERARCHICAL_DEPTH+1;

    dmGameObject::HInstance instances[max_levels];
    for (uint32_t i = 0; i < max_levels; ++i)
    {
        instances[i] = dmGameObject::New(m_Collection, "/go.goc");
    }

    dmGameObject::Result r;
    for (uint32_t i = 1; i < max_levels-1; ++i)
    {
        r = dmGameObject::SetParent(instances[i], instances[i-1]);
        ASSERT_EQ(dmGameObject::RESULT_OK, r);
    }
    r = dmGameObject::SetParent(instances[max_levels-1], instances[max_levels-2]);
    ASSERT_EQ(dmGameObject::RESULT_MAXIMUM_HIEARCHICAL_DEPTH, r);

    ASSERT_EQ(0U, dmGameObject::GetChildCount(instances[max_levels-2]));

    for (uint32_t i = 0; i < max_levels; ++i)
    {
        dmGameObject::Delete(m_Collection, instances[i], false);
    }
}

TEST_F(HierarchyTest, TestHierarchy5)
{
    // Test parent subtree

    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child1 = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child2 = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child3 = dmGameObject::New(m_Collection, "/go.goc");

    dmGameObject::SetParent(child1, parent);
    dmGameObject::SetParent(child3, child2);

    dmGameObject::SetParent(child2, child1);

    ASSERT_EQ(parent, dmGameObject::GetParent(child1));
    ASSERT_EQ(child1, dmGameObject::GetParent(child2));
    ASSERT_EQ(child2, dmGameObject::GetParent(child3));

    dmGameObject::Delete(m_Collection, parent, false);
    dmGameObject::Delete(m_Collection, child1, false);
    dmGameObject::Delete(m_Collection, child2, false);
    dmGameObject::Delete(m_Collection, child3, false);
}

TEST_F(HierarchyTest, TestHierarchy6)
{
    // Test invalid reparent.
    // Test that the child node is not present in the upward trace from parent

    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child1 = dmGameObject::New(m_Collection, "/go.goc");

    // parent -> child1
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(child1, parent));

    ASSERT_EQ(parent, dmGameObject::GetParent(child1));

    // child1 -> parent
    ASSERT_EQ(dmGameObject::RESULT_INVALID_OPERATION, dmGameObject::SetParent(parent, child1));

    ASSERT_EQ(parent, dmGameObject::GetParent(child1));

    dmGameObject::Delete(m_Collection, parent, false);
    dmGameObject::Delete(m_Collection, child1, false);
}

TEST_F(HierarchyTest, TestHierarchy7)
{
    // Test remove interior node

    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child1 = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child2 = dmGameObject::New(m_Collection, "/go.goc");

    dmGameObject::SetParent(child1, parent);
    dmGameObject::SetParent(child2, child1);

    ASSERT_EQ(parent, dmGameObject::GetParent(child1));
    ASSERT_EQ(child1, dmGameObject::GetParent(child2));

    dmGameObject::Delete(m_Collection, child1, false);
    bool ret = dmGameObject::PostUpdate(m_Collection);
    ASSERT_TRUE(ret);
    ASSERT_EQ(parent, dmGameObject::GetParent(child2));
    ASSERT_TRUE(dmGameObject::IsChildOf(child2, parent));

    dmGameObject::Delete(m_Collection, parent, false);
    dmGameObject::Delete(m_Collection, child2, false);
}

TEST_F(HierarchyTest, TestHierarchy8)
{
    /*
        A1
      B2  C2
     D3

     Rearrange tree to:

        A1
          C2
            B2
              D3
     */

    for (int i = 0; i < 2; ++i)
    {
        dmGameObject::HInstance a1 = dmGameObject::New(m_Collection, "/go.goc");
        dmGameObject::HInstance b2 = dmGameObject::New(m_Collection, "/go.goc");
        dmGameObject::HInstance c2 = dmGameObject::New(m_Collection, "/go.goc");
        dmGameObject::HInstance d3 = dmGameObject::New(m_Collection, "/go.goc");

        ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(d3, b2));
        ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(b2, a1));
        ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(c2, a1));

        ASSERT_EQ(a1, dmGameObject::GetParent(b2));
        ASSERT_EQ(a1, dmGameObject::GetParent(c2));
        ASSERT_EQ(b2, dmGameObject::GetParent(d3));

        bool ret;
        ret = dmGameObject::Update(m_Collection, &m_UpdateContext);
        ASSERT_TRUE(ret);
        ret = dmGameObject::PostUpdate(m_Collection);
        ASSERT_TRUE(ret);

        ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetParent(b2, c2));

        ASSERT_EQ(a1, dmGameObject::GetParent(c2));
        ASSERT_EQ(c2, dmGameObject::GetParent(b2));
        ASSERT_EQ(b2, dmGameObject::GetParent(d3));

        ASSERT_EQ(1U, dmGameObject::GetChildCount(a1));
        ASSERT_EQ(1U, dmGameObject::GetChildCount(c2));
        ASSERT_EQ(1U, dmGameObject::GetChildCount(b2));
        ASSERT_EQ(0U, dmGameObject::GetChildCount(d3));

        ASSERT_EQ(0U, dmGameObject::GetDepth(a1));
        ASSERT_EQ(1U, dmGameObject::GetDepth(c2));
        ASSERT_EQ(2U, dmGameObject::GetDepth(b2));
        ASSERT_EQ(3U, dmGameObject::GetDepth(d3));

        ASSERT_TRUE(dmGameObject::IsChildOf(c2, a1));
        ASSERT_TRUE(dmGameObject::IsChildOf(b2, c2));
        ASSERT_TRUE(dmGameObject::IsChildOf(d3, b2));

        if (i == 0)
        {
            ASSERT_EQ(0U, dmGameObject::GetDepth(a1));
            dmGameObject::Delete(m_Collection, a1, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);

            ASSERT_EQ(0U, dmGameObject::GetDepth(c2));
            dmGameObject::Delete(m_Collection, c2, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);

            ASSERT_EQ(0U, dmGameObject::GetDepth(b2));
            dmGameObject::Delete(m_Collection, b2, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);

            ASSERT_EQ(0U, dmGameObject::GetDepth(d3));
            dmGameObject::Delete(m_Collection, d3, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);
        }
        else
        {
            ASSERT_EQ(0U, dmGameObject::GetDepth(a1));
            ASSERT_EQ(3U, dmGameObject::GetDepth(d3));
            dmGameObject::Delete(m_Collection, a1, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);

            ASSERT_EQ(1U, dmGameObject::GetDepth(b2));
            ASSERT_EQ(2U, dmGameObject::GetDepth(d3));
            dmGameObject::Delete(m_Collection, b2, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);
            ASSERT_EQ(c2, dmGameObject::GetParent(d3));
            ASSERT_TRUE(dmGameObject::IsChildOf(d3, c2));

            ASSERT_EQ(0U, dmGameObject::GetDepth(c2));
            ASSERT_EQ(1U, dmGameObject::GetDepth(d3));
            dmGameObject::Delete(m_Collection, c2, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);

            ASSERT_EQ(0U, dmGameObject::GetDepth(d3));
            dmGameObject::Delete(m_Collection, d3, false);
            ret = dmGameObject::PostUpdate(m_Collection);
            ASSERT_TRUE(ret);
        }
    }
}

TEST_F(HierarchyTest, TestHierarchy9)
{
    // Test unparent

    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child1 = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child2 = dmGameObject::New(m_Collection, "/go.goc");

    dmGameObject::SetParent(child1, parent);
    dmGameObject::SetParent(child2, child1);

    ASSERT_EQ(parent, dmGameObject::GetParent(child1));
    ASSERT_EQ(child1, dmGameObject::GetParent(child2));

    ASSERT_EQ(1U, dmGameObject::GetDepth(child1));
    ASSERT_EQ(2U, dmGameObject::GetDepth(child2));

    dmGameObject::SetParent(child1, 0);

    ASSERT_EQ(0, dmGameObject::GetParent(child1));
    ASSERT_EQ(child1, dmGameObject::GetParent(child2));

    ASSERT_EQ(0U, dmGameObject::GetDepth(child1));
    ASSERT_EQ(1U, dmGameObject::GetDepth(child2));

    dmGameObject::Delete(m_Collection, parent, false);
    dmGameObject::Delete(m_Collection, child1, false);
    dmGameObject::Delete(m_Collection, child2, false);
}

TEST_F(HierarchyTest, TestMultiReparent)
{
    // Test unparent

    dmGameObject::HInstance parent1 = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance parent2 = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child1 = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child2 = dmGameObject::New(m_Collection, "/go.goc");

    dmGameObject::SetParent(child1, parent1);
    dmGameObject::SetParent(child2, parent1);

    ASSERT_EQ(parent1, dmGameObject::GetParent(child1));
    ASSERT_EQ(parent1, dmGameObject::GetParent(child2));

    dmGameObject::SetParent(child2, parent2);

    ASSERT_EQ(parent2, dmGameObject::GetParent(child2));
    ASSERT_EQ(parent1, dmGameObject::GetParent(child1));

    dmGameObject::Delete(m_Collection, parent1, false);
    dmGameObject::Delete(m_Collection, parent2, false);
    dmGameObject::Delete(m_Collection, child1, false);
    dmGameObject::Delete(m_Collection, child2, false);
}

TEST_F(HierarchyTest, TestHierarchyScale)
{
    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child = dmGameObject::New(m_Collection, "/go.goc");

    const float scale = 2.0f;

    dmGameObject::SetScale(parent, scale);
    dmGameObject::SetPosition(child, Point3(1.0f, 0.0f, 0.0f));

    dmGameObject::SetParent(child, parent);

    dmTransform::Transform world = dmGameObject::GetWorldTransform(child);

    // Needs update to obtain new world transform
    ASSERT_NE(scale, world.GetTranslation().getX());
    ASSERT_NE(scale, world.GetUniformScale());

    bool ret = dmGameObject::Update(m_Collection, &m_UpdateContext);
    ASSERT_TRUE(ret);

    // New world transform updated
    world = dmGameObject::GetWorldTransform(child);
    ASSERT_EQ(scale, world.GetTranslation().getX());
    ASSERT_EQ(scale, world.GetUniformScale());

    // Unparent to verify the scale is reset
    dmGameObject::SetParent(child, 0);

    ret = dmGameObject::Update(m_Collection, &m_UpdateContext);
    ASSERT_TRUE(ret);

    // New world transform updated
    world = dmGameObject::GetWorldTransform(child);
    ASSERT_NE(scale, world.GetTranslation().getX());
    ASSERT_NE(scale, world.GetUniformScale());

    dmGameObject::Delete(m_Collection, child, false);
    dmGameObject::Delete(m_Collection, parent, false);
}

TEST_F(HierarchyTest, TestHierarchyNonUniformScale)
{
    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child = dmGameObject::New(m_Collection, "/go.goc");

    const Vector3 scale(4,5,6);
    dmGameObject::SetScale(parent, scale);
    dmGameObject::SetPosition(child, Point3(7.0f, 8.0f, 9.0f));
    dmGameObject::SetParent(child, parent);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    dmTransform::Transform world = dmGameObject::GetWorldTransform(child);
    ASSERT_EQ(world.GetScale().getX(), scale.getX());
    ASSERT_EQ(world.GetScale().getY(), scale.getY());
    ASSERT_EQ(world.GetScale().getZ(), scale.getZ());

    dmGameObject::Delete(m_Collection, child, false);
    dmGameObject::Delete(m_Collection, parent, false);
}

TEST_F(HierarchyTest, TestHierarchyInheritScale)
{
    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child = dmGameObject::New(m_Collection, "/go.goc");

    const float scale = 2.0f;

    dmGameObject::SetScale(parent, scale);
    dmGameObject::SetPosition(child, Point3(1.0f, 0.0f, 0.0f));

    dmGameObject::SetParent(child, parent);

    dmTransform::Transform world = dmGameObject::GetWorldTransform(child);

    // Needs update to obtain new world transform
    ASSERT_NE(scale, world.GetTranslation().getX());
    ASSERT_NE(scale, world.GetUniformScale());

    bool ret = dmGameObject::Update(m_Collection, &m_UpdateContext);
    ASSERT_TRUE(ret);

    // New world transform updated
    world = dmGameObject::GetWorldTransform(child);
    ASSERT_EQ(scale, world.GetTranslation().getX());
    ASSERT_EQ(scale, world.GetUniformScale());

    ret = dmGameObject::Update(m_Collection, &m_UpdateContext);
    ASSERT_TRUE(ret);

    world = dmGameObject::GetWorldTransform(child);
    ASSERT_EQ(scale, world.GetTranslation().getX());
    ASSERT_EQ(scale, world.GetUniformScale());

    dmGameObject::Delete(m_Collection, child, false);
    dmGameObject::Delete(m_Collection, parent, false);
}

// Test depth-first order
TEST_F(HierarchyTest, TestHierarchyBonesOrder)
{
    dmGameObject::HInstance root = dmGameObject::New(m_Collection, 0x0);

    const uint32_t instance_count = 7;
    dmGameObject::HInstance instances[instance_count];
    uint32_t parent_indices[instance_count] = {~0u, 0u, 1u, 1u, 0u, 4u, 4u};
    dmTransform::Transform transforms[instance_count];
    for (uint32_t i = 0; i < instance_count; ++i)
    {
        instances[i] = dmGameObject::New(m_Collection, 0x0);
        dmGameObject::SetBone(instances[i], true);
        transforms[i].SetIdentity();
        transforms[i].SetTranslation(Vector3((float)i + 1, (float)i + 2, (float)i + 3));
    }
    for (uint32_t i = 0; i < instance_count; ++i)
    {
        uint32_t index = instance_count - 1 - i;
        dmGameObject::HInstance parent = root;
        if (parent_indices[index] != ~0u)
            parent = instances[parent_indices[index]];
        dmGameObject::SetParent(instances[index], parent);
    }

    dmTransform::Transform component_transform;
    component_transform.SetIdentity();
    ASSERT_EQ(instance_count, SetBoneTransforms(instances[0], component_transform, transforms, instance_count));

    for (uint32_t i = 0; i < instance_count; ++i)
    {
        ASSERT_NEAR((float)i + 1.f, dmGameObject::GetPosition(instances[i]).getX(), EPSILON);
        ASSERT_NEAR((float)i + 2.f, dmGameObject::GetPosition(instances[i]).getY(), EPSILON);
        ASSERT_NEAR((float)i + 3.f, dmGameObject::GetPosition(instances[i]).getZ(), EPSILON);
    }

    component_transform.SetTranslation(Vector3(100.0f, 100.0f, 100.0f));
    ASSERT_EQ(instance_count, SetBoneTransforms(instances[0], component_transform, transforms, instance_count));

    ASSERT_NEAR((float)101.f, dmGameObject::GetPosition(instances[0]).getX(), EPSILON);
    ASSERT_NEAR((float)102.f, dmGameObject::GetPosition(instances[0]).getY(), EPSILON);
    ASSERT_NEAR((float)103.f, dmGameObject::GetPosition(instances[0]).getZ(), EPSILON);

    for (uint32_t i = 1; i < instance_count; ++i)
    {
        ASSERT_NEAR((float)i + 1, dmGameObject::GetPosition(instances[i]).getX(), EPSILON);
        ASSERT_NEAR((float)i + 2, dmGameObject::GetPosition(instances[i]).getY(), EPSILON);
        ASSERT_NEAR((float)i + 3, dmGameObject::GetPosition(instances[i]).getZ(), EPSILON);
    }

    for (uint32_t i = 0; i < instance_count; ++i)
    {
        dmGameObject::Delete(m_Collection, instances[i], false);
    }
    dmGameObject::Delete(m_Collection, root, false);
}

TEST_F(HierarchyTest, TestHierarchyBonesMulti)
{
    dmGameObject::HInstance root = dmGameObject::New(m_Collection, "/go.goc");

    // First hierarchy that will be transformed by SetBoneTransforms
    dmGameObject::HInstance p1 = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::SetBone(p1, true);
    dmGameObject::SetParent(p1, root);
    dmGameObject::HInstance c1 = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::SetBone(c1, true);
    dmGameObject::SetParent(c1, p1);
    dmGameObject::SetPosition(c1, Point3(1.0f, 0.0f, 0.0f));

    // Second hierarchy, attached to the first, that should not be moved with SetBoneTransforms
    dmGameObject::HInstance root2 = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::SetParent(root2, c1);
    dmGameObject::HInstance p2 = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::SetParent(p2, root2);
    dmGameObject::HInstance c2 = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::SetBone(c2, true);
    dmGameObject::SetParent(c2, p2);

    dmTransform::Transform t[2];
    t[0].SetIdentity();
    t[1].SetIdentity();
    t[1].SetTranslation(Vector3(2.0f, 0.0f, 0.0f));

    bool ret = dmGameObject::Update(m_Collection, &m_UpdateContext);
    ASSERT_TRUE(ret);

    dmTransform::Transform world = dmGameObject::GetWorldTransform(c2);

    ASSERT_NEAR(1.0f, world.GetTranslation().getX(), EPSILON);

    dmTransform::Transform component_transform;
    component_transform.SetIdentity();
    ASSERT_EQ(2u, SetBoneTransforms(p1, component_transform, t, 2));

    ret = dmGameObject::Update(m_Collection, &m_UpdateContext);
    ASSERT_TRUE(ret);

    world = dmGameObject::GetWorldTransform(c2);

    ASSERT_NEAR(2.0f, world.GetTranslation().getX(), EPSILON);
    ASSERT_NEAR(0.0f, dmGameObject::GetPosition(c2).getX(), EPSILON);

    dmGameObject::Delete(m_Collection, root, false);
    dmGameObject::Delete(m_Collection, p1, false);
    dmGameObject::Delete(m_Collection, c1, false);
    dmGameObject::Delete(m_Collection, root2, false);
    dmGameObject::Delete(m_Collection, p2, false);
    dmGameObject::Delete(m_Collection, c2, false);
}

TEST_F(HierarchyTest, TestTransformGettersFromScript)
{
    dmGameObject::HInstance controller = dmGameObject::New(m_Collection, "/transform.goc");
    dmGameObject::HInstance parent     = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child      = dmGameObject::New(m_Collection, "/go.goc");

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, controller, "controller"));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, parent, "parent"));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, child, "child"));

    dmGameObject::SetPosition(parent, Point3(12,4,2));
    dmGameObject::SetPosition(child, Point3(-12,-4,-2));

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    // Test 0: go.get_world_position(child)
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    dmGameObject::SetScale(parent, Vector3(100, 99, 1));
    dmGameObject::SetScale(child,  Vector3(1.0/100.0, 1.0/99.0, 1.0));

    // Test 1: go.get_world_scale(child)
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    const float rot_90_deg = 3.14159265f / 2.0f;

    dmGameObject::SetRotation(parent, Quat::rotationZ(rot_90_deg));
    dmGameObject::SetRotation(child, Quat::rotationZ(-rot_90_deg));

    // Test 2: go.get_world_rotation(child)
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    // Test 3: go.get_world_transform(child)
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    dmGameObject::Delete(m_Collection, controller, false);
    dmGameObject::Delete(m_Collection, parent, false);
    dmGameObject::Delete(m_Collection, child, false);
}

TEST_F(HierarchyTest, TestHierarchyFromScript)
{
    dmGameObject::HInstance controller = dmGameObject::New(m_Collection, "/parenting.goc");
    dmGameObject::HInstance parent     = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child      = dmGameObject::New(m_Collection, "/go.goc");

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, controller, "controller"));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, parent, "parent"));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, child, "child"));

    Point3 parent_pos(12, 4, 2);
    Point3 child_pos(-12, -4, -2);

    dmGameObject::SetPosition(parent, parent_pos);
    dmGameObject::SetPosition(child, child_pos);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    // Test 0: go.set_parent(child,parent) - set parent
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ASSERT_EQ(parent, dmGameObject::GetParent(child));
    ASSERT_NEAR(0.0f, dmGameObject::GetWorldPosition(child).getX(), EPSILON);
    ASSERT_NEAR(0.0f, dmGameObject::GetWorldPosition(child).getY(), EPSILON);
    ASSERT_NEAR(0.0f, dmGameObject::GetWorldPosition(child).getZ(), EPSILON);

    // Test 1: go.set_parent(child) - detaching
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ASSERT_EQ(0, dmGameObject::GetParent(child));
    ASSERT_NEAR(-12.0f, dmGameObject::GetWorldPosition(child).getX(), EPSILON);
    ASSERT_NEAR( -4.0f, dmGameObject::GetWorldPosition(child).getY(), EPSILON);
    ASSERT_NEAR( -2.0f, dmGameObject::GetWorldPosition(child).getZ(), EPSILON);

    // Test 2: go.set_parent(child,parent,true) - set parent and maintain world pos
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ASSERT_EQ(parent, dmGameObject::GetParent(child));
    ASSERT_NEAR(-12.0f, dmGameObject::GetWorldPosition(child).getX(), EPSILON);
    ASSERT_NEAR( -4.0f, dmGameObject::GetWorldPosition(child).getY(), EPSILON);
    ASSERT_NEAR( -2.0f, dmGameObject::GetWorldPosition(child).getZ(), EPSILON);

    // Test 3: go.set_parent(child,not_found) - unknown id should fail
    ASSERT_FALSE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    // Test 4: go.set_parent() - default args should detach object that owns script
    dmGameObject::SetParent(controller, parent);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_EQ(0, dmGameObject::GetParent(controller));

    dmGameObject::Delete(m_Collection, controller, false);
    dmGameObject::Delete(m_Collection, parent, false);
    dmGameObject::Delete(m_Collection, child, false);
}

TEST_F(HierarchyTest, TestEmptyInstance)
{
    dmGameObject::HInstance go = dmGameObject::New(m_Collection, 0x0);

    ASSERT_NE(0, go);

    ASSERT_EQ(dmGameObject::UNNAMED_IDENTIFIER, dmGameObject::GetIdentifier(go));

    dmGameObject::Result r;
    r = dmGameObject::SetIdentifier(m_Collection, go, "go");
    ASSERT_EQ(dmGameObject::RESULT_OK, r);
    ASSERT_NE(dmGameObject::UNNAMED_IDENTIFIER, dmGameObject::GetIdentifier(go));

    bool ret = dmGameObject::Update(m_Collection, &m_UpdateContext);
    ASSERT_TRUE(ret);

    dmGameObject::Delete(m_Collection, go, false);
}

struct TestHierarchyCtx
{
    int num_collections;
    int num_gameobjects;
    int num_components;
    int num_subcomponents;
};

static void PrintIndent(int indent, char* buffer, size_t buffer_size)
{
    const int indent_size = 4;
    for (int i = 0; i < indent*indent_size && i < buffer_size; ++i)
        buffer[i] = ' ';
    buffer[indent*indent_size] = 0;
}

static void PrintProperty(dmGameObject::SceneNodeProperty* property, int indent)
{
    char buffer[64];
    PrintIndent(indent, buffer, sizeof(buffer));

    printf("%s'%s': ", buffer, dmHashReverseSafe64(property->m_NameHash));
    switch(property->m_Type)
    {
    case dmGameObject::SCENE_NODE_PROPERTY_TYPE_HASH:
        {
            const void* rev_hash = dmHashReverse64(property->m_Value.m_Hash, 0);
            if (rev_hash)
                printf("%s", (const char*)rev_hash);
            else
                printf("%016llX", (unsigned long long)property->m_Value.m_Hash);
        }
        break;
    case dmGameObject::SCENE_NODE_PROPERTY_TYPE_NUMBER: printf("%f", property->m_Value.m_Number); break;
    case dmGameObject::SCENE_NODE_PROPERTY_TYPE_BOOLEAN: printf("%d", property->m_Value.m_Bool?1:0); break;
    case dmGameObject::SCENE_NODE_PROPERTY_TYPE_VECTOR3: printf("%f, %f, %f", property->m_Value.m_V4[0], property->m_Value.m_V4[1], property->m_Value.m_V4[2]); break;
    case dmGameObject::SCENE_NODE_PROPERTY_TYPE_VECTOR4: printf("%f, %f, %f, %f", property->m_Value.m_V4[0], property->m_Value.m_V4[1], property->m_Value.m_V4[2], property->m_Value.m_V4[3]); break;
    case dmGameObject::SCENE_NODE_PROPERTY_TYPE_QUAT: printf("%f, %f, %f, %f", property->m_Value.m_V4[0], property->m_Value.m_V4[1], property->m_Value.m_V4[2], property->m_Value.m_V4[3]); break;
    case dmGameObject::SCENE_NODE_PROPERTY_TYPE_URL: printf("%s", property->m_Value.m_URL); break;
    default: break;
    }
    printf("\n");
}

static void TraverseHierarchy(dmGameObject::SceneNode* node, TestHierarchyCtx* ctx, int indent)
{
    switch(node->m_Type)
    {
    case dmGameObject::SCENE_NODE_TYPE_COLLECTION:      ctx->num_collections++; break;
    case dmGameObject::SCENE_NODE_TYPE_GAMEOBJECT:      ctx->num_gameobjects++; break;
    case dmGameObject::SCENE_NODE_TYPE_COMPONENT:       ctx->num_components++; break;
    case dmGameObject::SCENE_NODE_TYPE_SUBCOMPONENT:    ctx->num_subcomponents++; break;
    }

    char buffer[64];
    PrintIndent(indent, buffer, sizeof(buffer));

    dmGameObject::SceneNodePropertyIterator pit = TraverseIterateProperties(node);
    while(dmGameObject::TraverseIteratePropertiesNext(&pit))
    {
        PrintProperty( &pit.m_Property, indent );
    }

    dmGameObject::SceneNodeIterator it = dmGameObject::TraverseIterateChildren(node);
    while(dmGameObject::TraverseIterateNext(&it))
    {
        TraverseHierarchy( &it.m_Node, ctx, indent+1 );
    }
}

static void SetProperties(dmGameObject::HInstance instance)
{
    dmGameObject::Collection* collection_ptr = dmGameObject::GetCollectionFromHandle(dmGameObject::GetCollection(instance));
    dmGameObject::Instance* instance_ptr = dmGameObject::GetInstanceFromHandle(collection_ptr, instance);
    dmGameObject::Prototype* prototype = dmGameObject::GetPrototype(collection_ptr, instance_ptr);
    dmGameObject::Prototype::Component* components = prototype->m_Components;
    uint32_t count = prototype->m_ComponentCount;
    uint32_t component_instance_data_index = 0;
    dmGameObject::ComponentSetPropertiesParams params;
    params.m_Instance = instance;
    params.m_PropertySet.m_GetPropertyCallback = 0;
    params.m_PropertySet.m_FreeUserDataCallback = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        dmGameObject::ComponentType* type = components[i].m_Type;
        if (type->m_SetPropertiesFunction != 0x0)
        {
            uintptr_t* component_instance_data = &instance_ptr->m_ComponentInstanceUserData[component_instance_data_index];
            params.m_UserData = component_instance_data;
            type->m_SetPropertiesFunction(params);
        }
        if (components[i].m_Type->m_InstanceHasUserData)
            ++component_instance_data_index;
    }
}

// Testing the debug inspection api
TEST_F(HierarchyTest, TestIterateHierarchy)
{
    dmGameObject::HInstance parent = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child1 = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child2 = dmGameObject::New(m_Collection, "/go.goc");
    dmGameObject::HInstance child3 = dmGameObject::New(m_Collection, "/go.goc");
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, parent, "parent"));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, child1, "child1"));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, child2, "child2"));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, child3, "child3"));

    // parent
    // +--child1
    //   +--child2
    //     +--child3
    dmGameObject::SetParent(child1, parent);
    dmGameObject::SetParent(child3, child2);
    dmGameObject::SetParent(child2, child1);

    dmGameObject::SetPosition(child1, Point3(1,2,3));
    dmGameObject::SetPosition(child3, Point3(2,2,2));

    SetProperties(parent);
    SetProperties(child1);
    SetProperties(child2);
    SetProperties(child3);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    bool ret = dmGameObject::Update(m_Collection, &m_UpdateContext);
    ASSERT_TRUE(ret);

    dmGameObject::SceneNode root;
    if (!dmGameObject::TraverseGetRoot(m_Register, &root))
        return;

    TestHierarchyCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    printf("\n");
    TraverseHierarchy(&root, &ctx, 0);

    ASSERT_EQ(1, ctx.num_collections);
    ASSERT_EQ(4, ctx.num_gameobjects);
    ASSERT_EQ(4, ctx.num_components);
    ASSERT_EQ(0, ctx.num_subcomponents);

    dmGameObject::Delete(m_Collection, parent, false);
    dmGameObject::Delete(m_Collection, child1, false);
    dmGameObject::Delete(m_Collection, child2, false);
    dmGameObject::Delete(m_Collection, child3, false);

}

#undef EPSILON
