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

#include <stdint.h>

#include <dlib/dstrings.h>
#include <dlib/hash.h>
#include <dlib/log.h>
#include <dlib/path.h>
#include <dlib/testutil.h>
#include <dlib/time.h>
#include <dmsdk/gameobject/res_collection.h>

#include "../gameobject.h"
#include "../gameobject_private.h"
#include "../gameobject_script.h"

#include <dmsdk/resource/resource.h>
#include "gameobject/gameobject_ddf.h"

using namespace dmVMath;

class CollectionTest : public jc_test_base_class
{
protected:
    void SetUp() override
    {
        m_UpdateContext.m_DT = 1.0f / 60.0f;

        dmResource::NewFactoryParams params;
        params.m_MaxResources = 16;
        params.m_Flags = RESOURCE_FACTORY_FLAGS_EMPTY;
        char path[DMPATH_MAX_PATH];
        m_Factory = dmResource::NewFactory(&params, dmTestUtil::MakeHostPath(path, sizeof(path), "build/src/gameobject/test/collection"));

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

        m_Collection = dmGameObject::NewCollection("testcollection", m_Factory, m_Register, dmGameObject::GetCollectionDefaultCapacity(m_Register), 0x0);

        dmResource::Result e;
        e = dmResource::RegisterType(m_Factory, "a", this, 0, ACreate, 0, ADestroy, 0);
        ASSERT_EQ(dmResource::RESULT_OK, e);

        HResourceType resource_type;
        dmGameObject::Result result;

        // A has component_user_data
        e = dmResource::GetTypeFromExtension(m_Factory, "a", &resource_type);
        ASSERT_EQ(dmResource::RESULT_OK, e);
        dmGameObject::ComponentType a_type;
        a_type.m_Name = "a";
        a_type.m_ResourceType = resource_type;
        a_type.m_Context = this;
        a_type.m_CreateFunction = AComponentCreate;
        a_type.m_DestroyFunction = AComponentDestroy;
        result = dmGameObject::RegisterComponentType(m_Register, a_type);
        dmGameObject::SetUpdateOrderPrio(m_Register, resource_type, 2);
        ASSERT_EQ(dmGameObject::RESULT_OK, result);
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

    // dmResource::Get API but with preloader instead
    dmResource::Result PreloaderGet(dmResource::HFactory factory, const char *ref, void** resource)
    {
        dmResource::HPreloader pr = dmResource::NewPreloader(m_Factory, ref);
        dmResource::Result r;
        for (uint32_t i=0;i<33;i++)
        {
            r = dmResource::UpdatePreloader(pr, 0, 0, 30*1000);
            if (r != dmResource::RESULT_PENDING)
                break;
            dmTime::Sleep(30000);
        }
        if (r == dmResource::RESULT_OK)
        {
            r = dmResource::Get(factory, ref, resource);
        }
        else
        {
            *resource = 0x0;
        }
        dmResource::DeletePreloader(pr);
        return r;
    }

    dmResource::Result GetCollectionResource(const char* ref, dmGameObject::CollectionResource** resource, dmGameObject::HCollection* collection)
    {
        *resource = 0;
        dmResource::Result result = dmResource::Get(m_Factory, ref, (void**)resource);
        *collection = dmGameObject::ResCollectionGetCollection(*resource);
        return result;
    }

    void SetCurrentScript(dmGameObject::HCollection collection, const char* path)
    {
        dmGameObject::HInstance owner = dmGameObject::GetInstanceFromIdentifier(collection, dmHashString64(path));
        ASSERT_NE(0, owner);
        dmGameObject::HComponent component;
        uint32_t component_type;
        ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(owner, dmHashString64("script"), &component_type, &component, 0));
        dmGameObject::ScriptInstance* script = (dmGameObject::ScriptInstance*)component;
        lua_State* L = dmScript::GetLuaState(m_ScriptContext);
        lua_rawgeti(L, LUA_REGISTRYINDEX, script->m_InstanceReference);
        dmScript::SetInstance(L);
    }

    void CheckScriptURLAfterFailedCollectionReload(bool initialize);

    void ReloadWithMissingPrototype(const char* path)
    {
        void* data;
        uint32_t size;
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetRaw(m_Factory, "/failing_sub.collectionc", &data, &size));
        dmResource::Result result = dmResource::SetResource(m_Factory, dmHashString64(path), data, size);
        free(data);
        ASSERT_NE(dmResource::RESULT_OK, result);
    }

    dmResource::Result PreloaderGetCollectionResource(const char* ref, dmGameObject::CollectionResource** resource, dmGameObject::HCollection* collection)
    {
        *resource = 0;
        dmResource::Result result = PreloaderGet(m_Factory, ref, (void**)resource);
        *collection = dmGameObject::ResCollectionGetCollection(*resource);
        return result;
    }

    static dmResource::FResourceCreate    ACreate;
    static dmResource::FResourceDestroy   ADestroy;
    static dmGameObject::ComponentCreate  AComponentCreate;
    static dmGameObject::ComponentDestroy AComponentDestroy;

public:
    dmScript::HContext m_ScriptContext;
    dmGameObject::UpdateContext m_UpdateContext;
    dmGameObject::HRegister m_Register;
    dmGameObject::HCollection m_Collection;
    dmResource::HFactory m_Factory;
    dmGameObject::ModuleContext m_ModuleContext;
    dmHashTable64<void*> m_Contexts;
};

static dmResource::Result NullResourceCreate(const dmResource::ResourceCreateParams* params)
{
    ResourceDescriptorSetResource(params->m_Resource, (void*)1); // asserted for != 0 in dmResource
    return dmResource::RESULT_OK;
}

static dmResource::Result NullResourceDestroy(const dmResource::ResourceDestroyParams* params)
{
    return dmResource::RESULT_OK;
}

static dmGameObject::CreateResult TestComponentCreate(const dmGameObject::ComponentCreateParams& params)
{
    // Hard coded for the specific case "CreateCallback" below
    dmGameObject::HInstance instance = params.m_Instance;
    if (dmGameObject::GetIdentifier(instance) != dmHashString64("/go2")) {
        return dmGameObject::CREATE_RESULT_TOO_MANY_COMPONENTS;
    }
    if (dmGameObject::GetWorldPosition(instance).getX() != 2.0f) {
        return dmGameObject::CREATE_RESULT_UNKNOWN_ERROR;
    }
    if (dmGameObject::GetIdentifier(dmGameObject::GetParent(instance)) != dmHashString64("/go1")) {
        return dmGameObject::CREATE_RESULT_UNKNOWN_ERROR;
    }
    return dmGameObject::CREATE_RESULT_OK;
}

static dmGameObject::CreateResult TestComponentDestroy(const dmGameObject::ComponentDestroyParams& params)
{
    return dmGameObject::CREATE_RESULT_OK;
}

dmResource::FResourceCreate CollectionTest::ACreate              = NullResourceCreate;
dmResource::FResourceDestroy CollectionTest::ADestroy            = NullResourceDestroy;
dmGameObject::ComponentCreate CollectionTest::AComponentCreate   = TestComponentCreate;
dmGameObject::ComponentDestroy CollectionTest::AComponentDestroy = TestComponentDestroy;

static dmGameObject::Result Spawn(dmResource::HFactory factory, dmGameObject::HCollection collection, const char* path, const char* id_prefix, dmGameObject::InstancePropertyContainers *property_buffers,
        const Point3& position, const Quat& rotation, const Vector3& scale,
        dmGameObject::InstanceIdMap *instances)
{
    void *msg;
    uint32_t msg_size;
    dmResource::Result r = dmResource::GetRaw(factory, path, &msg, &msg_size);
    if (r != dmResource::RESULT_OK) {
        dmLogError("failed to load collection [%s]", path);
        return dmGameObject::RESULT_RESOURCE_ERROR;
    }

    dmGameObjectDDF::CollectionDesc* desc;
    dmDDF::Result e = dmDDF::LoadMessage<dmGameObjectDDF::CollectionDesc>(msg, msg_size, &desc);
    if (e != dmDDF::RESULT_OK)
    {
        dmLogError("Failed to parse collection [%s]", path);
        return dmGameObject::RESULT_RESOURCE_ERROR;
    }
    dmGameObject::Result result = dmGameObject::SpawnFromCollection(collection, desc, id_prefix, property_buffers, position, rotation, scale, instances);
    dmDDF::FreeMessage(desc);
    free(msg);
    return result;
}

TEST_F(CollectionTest, Collection)
{
    for (int i = 0; i < 20; ++i)
    {
        // NOTE: Coll is local and not m_Collection in CollectionTest
        dmGameObject::CollectionResource* resource;
        dmGameObject::HCollection coll;
        dmResource::Result r;
        if (i < 10)
            r = GetCollectionResource("/test.collectionc", &resource, &coll);
        else
            r = PreloaderGetCollectionResource("/test.collectionc", &resource, &coll);
        ASSERT_EQ(dmResource::RESULT_OK, r);
        ASSERT_NE(0, coll);

        dmhash_t go01ident = dmHashString64("/go1");
        dmGameObject::HInstance go01 = dmGameObject::GetInstanceFromIdentifier(coll, go01ident);
        ASSERT_NE(0, go01);

        dmhash_t go02ident = dmHashString64("/go2");
        dmGameObject::HInstance go02 = dmGameObject::GetInstanceFromIdentifier(coll, go02ident);
        ASSERT_NE(0, go02);

        dmGameObject::Init(coll);
        dmGameObject::Update(coll, &m_UpdateContext);

        ASSERT_NE(go01, go02);

        dmResource::Release(m_Factory, resource);

        dmGameObject::PostUpdate(m_Register);
    }
}

TEST_F(CollectionTest, CollectionSpawning)
{
    // NOTE: Coll is local and not m_Collection in CollectionTest
    dmGameObject::CollectionResource* resource;
    dmGameObject::HCollection coll;

    dmResource::Result r = GetCollectionResource("/empty.collectionc", &resource, &coll);
    ASSERT_EQ(dmResource::RESULT_OK, r);
    ASSERT_NE(0, coll);

    dmGameObject::Init(coll);

    dmVMath::Point3 pos(0,0,0);
    dmVMath::Quat rot(0,0,0,1);
    dmVMath::Vector3 scale(1,1,1);

    bool ret;
    ret = dmGameObject::Update(coll, &m_UpdateContext);
    ASSERT_TRUE(ret);

    // spawn 5 collections with a autogenerated id
    for (int i=0;i!=5;i++)
    {
        dmGameObject::InstanceIdMap output;
        dmGameObject::InstancePropertyContainers props;

        dmGameObject::Result result = Spawn(m_Factory, coll, "/root1.collectionc", nullptr, &props, pos, rot, scale, &output);
        ASSERT_TRUE(result == dmGameObject::RESULT_OK);
        ASSERT_NE(output.Size(), 0u);

        ret = dmGameObject::Update(coll, &m_UpdateContext);
        ASSERT_TRUE(ret);

        ret = dmGameObject::Update(coll, &m_UpdateContext);
        ASSERT_TRUE(ret);
    }

    // spawn 5 collections with a custom id
    const char* prefix = "/custom";
    char buffer[32];
    for (int i=0;i!=5;i++)
    {
        dmGameObject::InstanceIdMap output;
        dmGameObject::InstancePropertyContainers props;
        dmSnPrintf(buffer, sizeof(buffer), "%s%d", prefix, i);
        dmGameObject::Result result = Spawn(m_Factory, coll, "/root1.collectionc", buffer, &props, pos, rot, scale, &output);
        ASSERT_TRUE(result == dmGameObject::RESULT_OK);
        ASSERT_NE(output.Size(), 0u);

        dmSnPrintf(buffer, sizeof(buffer), "%s%d/go1", prefix, i);
        ASSERT_EQ((uint64_t)*output.Get(dmHashString64("/go1")), (uint64_t)dmHashString64(buffer));
        dmSnPrintf(buffer, sizeof(buffer), "%s%d/go2", prefix, i);
        ASSERT_EQ((uint64_t)*output.Get(dmHashString64("/go2")), (uint64_t)dmHashString64(buffer));
        dmSnPrintf(buffer, sizeof(buffer), "%s%d/sub1/child", prefix, i);
        ASSERT_EQ((uint64_t)*output.Get(dmHashString64("/sub1/child")), (uint64_t)dmHashString64(buffer));

        ret = dmGameObject::Update(coll, &m_UpdateContext);
        ASSERT_TRUE(ret);

        ret = dmGameObject::Update(coll, &m_UpdateContext);
        ASSERT_TRUE(ret);
        output.Clear();
    }

    dmResource::Release(m_Factory, resource);
    dmGameObject::PostUpdate(m_Register);
}

// Spawning preserves a placed /collection0/go1 and gives each new copy its own ID.
TEST_F(CollectionTest, SpawnWithPlacedCollection0)
{
    dmGameObject::HInstance placed = dmGameObject::New(m_Collection, nullptr);
    ASSERT_NE(0, placed);
    dmhash_t placed_id = dmHashString64("/collection0/go1");
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, placed, placed_id));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    const dmhash_t spawned_ids[] = { dmHashString64("/__collection0/go1"), dmHashString64("/__collection1/go1") };
    dmGameObject::InstancePropertyContainers properties;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(spawned_ids); ++i)
    {
        dmGameObject::InstanceIdMap ids;
        dmGameObject::Result result = Spawn(m_Factory, m_Collection, "/test.collectionc", nullptr, &properties,
                                            Point3(0, 0, 0), Quat::identity(), Vector3(1.0f), &ids);
        ASSERT_EQ(dmGameObject::RESULT_OK, result);
        const dmhash_t* spawned_id = ids.Get(dmHashString64("/go1"));
        ASSERT_TRUE(spawned_id != nullptr);
        ASSERT_EQ(spawned_ids[i], *spawned_id);
    }

    ASSERT_EQ(placed, dmGameObject::GetInstanceFromIdentifier(m_Collection, placed_id));
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(spawned_ids); ++i)
    {
        dmGameObject::HInstance spawned = dmGameObject::GetInstanceFromIdentifier(m_Collection, spawned_ids[i]);
        ASSERT_NE(0, spawned);
        ASSERT_NE(placed, spawned);
        ASSERT_EQ(spawned_ids[i], dmGameObject::GetIdentifier(spawned));
    }
}

TEST_F(CollectionTest, CollectionSpawningToFail)
{
    const uint32_t max = 100;

    dmGameObject::HCollection coll;
    coll = dmGameObject::NewCollection("TestCollection", m_Factory, m_Register, max, 0x0);
    dmGameObject::Init(coll);

    dmVMath::Point3 pos(0,0,0);
    dmVMath::Quat rot(0,0,0,1);
    dmVMath::Vector3 scale(1,1,1);

    // Spawn until failure
    bool filled = false;
    for (int i=0;i<50;i++)
    {
        dmGameObject::InstanceIdMap output;
        dmGameObject::InstancePropertyContainers props;
        dmGameObject::Result result = Spawn(m_Factory, coll, "/root1.collectionc", nullptr, &props, pos, rot, scale, &output);
        if (result != dmGameObject::RESULT_OK)
        {
            ASSERT_NE(i, 0);
            ASSERT_EQ(output.Size(), 0u);
            filled = true;
            break;
        }
        ASSERT_TRUE(result == dmGameObject::RESULT_OK);
        ASSERT_NE(output.Size(), 0u);
        bool ret = dmGameObject::Update(coll, &m_UpdateContext);
        ASSERT_TRUE(ret);
    }

    dmGameObject::DeleteCollection(coll);

    ASSERT_TRUE(filled);
    dmGameObject::PostUpdate(m_Register);

    ASSERT_TRUE(true);
}

TEST_F(CollectionTest, CollectionSpawningResults)
{
    // NOTE: Coll is local and not m_Collection in CollectionTest
    dmGameObject::CollectionResource* resource;
    dmGameObject::HCollection coll;

    dmResource::Result r = GetCollectionResource("/empty.collectionc", &resource, &coll);
    ASSERT_EQ(dmResource::RESULT_OK, r);
    ASSERT_NE(0, coll);

    dmGameObject::Init(coll);

    dmVMath::Point3 pos(0,0,0);
    dmVMath::Quat rot(0,0,0,1);
    dmVMath::Vector3 scale(1,1,1);

    bool ret;
    ret = dmGameObject::Update(coll, &m_UpdateContext);
    ASSERT_TRUE(ret);

    dmGameObject::InstanceIdMap output;
    dmGameObject::InstancePropertyContainers props;

    // RESULT_IDENTIFIER_INVALID: custom prefix without leading slash
    dmGameObject::Result result = Spawn(m_Factory, coll, "/root1.collectionc", "custom", &props, pos, rot, scale, &output);
    ASSERT_TRUE(result == dmGameObject::RESULT_IDENTIFIER_INVALID);
    ASSERT_EQ(output.Size(), 0u);

    // RESULT_IDENTIFIER_IN_USE: duplicate id (prefix)
    result = Spawn(m_Factory, coll, "/root1.collectionc", "/custom", &props, pos, rot, scale, &output);
    ASSERT_TRUE(result == dmGameObject::RESULT_OK);
    ASSERT_NE(output.Size(), 0u);
    output.Clear();
    result = Spawn(m_Factory, coll, "/root1.collectionc", "/custom", &props, pos, rot, scale, &output);
    ASSERT_TRUE(result == dmGameObject::RESULT_IDENTIFIER_IN_USE);
    ASSERT_EQ(output.Size(), 0u);
    
    dmResource::Release(m_Factory, resource);
    dmGameObject::PostUpdate(m_Register);
}

TEST_F(CollectionTest, PostCollection)
{
    for (int i = 0; i < 10; ++i)
    {
        dmResource::Result r;
        dmGameObject::CollectionResource* resource1;
        dmGameObject::HCollection coll1;
        r = GetCollectionResource("/post1.collectionc", &resource1, &coll1);
        ASSERT_EQ(dmResource::RESULT_OK, r);
        ASSERT_NE(0, coll1);

        dmGameObject::CollectionResource* resource2;
        dmGameObject::HCollection coll2;
        r = GetCollectionResource("/post2.collectionc", &resource2, &coll2);
        ASSERT_EQ(dmResource::RESULT_OK, r);
        ASSERT_NE(0, coll2);
        ASSERT_NE(resource1, resource2);

        bool ret;
        dmGameObject::Init(coll1);
        dmGameObject::Init(coll2);

        ret = dmGameObject::Update(coll1, &m_UpdateContext);
        ASSERT_TRUE(ret);
        ret = dmGameObject::Update(coll2, &m_UpdateContext);
        ASSERT_TRUE(ret);

        dmResource::Release(m_Factory, resource1);
        dmResource::Release(m_Factory, resource2);

        dmGameObject::PostUpdate(m_Register);
    }
}

TEST_F(CollectionTest, CollectionFail)
{
    dmLogSetLevel(LOG_SEVERITY_FATAL);
    for (int i = 0; i < 20; ++i)
    {
        // NOTE: Coll is local and not collection in CollectionTest
        dmGameObject::CollectionResource* resource;
        dmGameObject::HCollection coll;
        dmResource::Result r;

        // Test both with normal loading and preloading
        if (i < 10)
            r = GetCollectionResource("/failing_sub.collectionc", &resource, &coll);
        else
            r = PreloaderGetCollectionResource("/failing_sub.collectionc", &resource, &coll);

        ASSERT_NE(dmResource::RESULT_OK, r);
        dmGameObject::PostUpdate(m_Register);
    }
    dmLogSetLevel(LOG_SEVERITY_WARNING);
}

TEST_F(CollectionTest, CollectionComponentFail)
{
    dmLogSetLevel(LOG_SEVERITY_FATAL);
    for (int i = 0; i < 4; ++i)
    {
        // NOTE: Coll is local and not collection in CollectionTest
        dmGameObject::CollectionResource* resource;
        dmGameObject::HCollection coll;
        dmResource::Result r;
        // Test both with normal loading and preloading
        if (i < 2)
            r = GetCollectionResource("/failing_component.collectionc", &resource, &coll);
        else
            r = PreloaderGetCollectionResource("/failing_component.collectionc", &resource, &coll);

        ASSERT_EQ(dmResource::RESULT_TOO_MANY_COMPONENTS, r);
        dmGameObject::PostUpdate(m_Register);
    }
    dmLogSetLevel(LOG_SEVERITY_WARNING);
}

TEST_F(CollectionTest, CollectionInCollection)
{
    for (int i = 0; i < 20; ++i)
    {
        // NOTE: Coll is local and not collection in CollectionTest
        dmGameObject::CollectionResource* resource;
        dmGameObject::HCollection coll;
        dmResource::Result r;

        if (i < 10)
            r = GetCollectionResource("/root1.collectionc", &resource, &coll);
        else
            r = PreloaderGetCollectionResource("/root1.collectionc", &resource, &coll);

        ASSERT_EQ(dmResource::RESULT_OK, r);
        ASSERT_NE(0, coll);

        dmhash_t go01ident = dmHashString64("/go1");
        dmGameObject::HInstance go01 = dmGameObject::GetInstanceFromIdentifier(coll, go01ident);
        ASSERT_NE(0, go01);
        ASSERT_NEAR(dmGameObject::GetPosition(go01).getX(), 123.0f, 0.0000f);

        dmhash_t go02ident = dmHashString64("/go2");
        dmGameObject::HInstance go02 = dmGameObject::GetInstanceFromIdentifier(coll, go02ident);
        ASSERT_NE(0, go02);
        ASSERT_NEAR(dmGameObject::GetPosition(go02).getX(), 456.0f, 0.0000f);

        ASSERT_NE(go01, go02);

        ASSERT_TRUE(dmGameObject::Update(coll, &m_UpdateContext));

        dmhash_t parent_sub1_ident = dmHashString64("/sub1/parent");
        dmGameObject::HInstance parent_sub1 = dmGameObject::GetInstanceFromIdentifier(coll, parent_sub1_ident);
        ASSERT_NE(0, parent_sub1);

        dmhash_t child_sub1_ident = dmHashString64("/sub1/child");
        dmGameObject::HInstance child_sub1 = dmGameObject::GetInstanceFromIdentifier(coll, child_sub1_ident);
        ASSERT_NE(0, child_sub1);

        dmhash_t parent_sub2_ident = dmHashString64("/sub2/parent");
        dmGameObject::HInstance parent_sub2 = dmGameObject::GetInstanceFromIdentifier(coll, parent_sub2_ident);
        ASSERT_NE(0, parent_sub2);

        dmhash_t child_sub2_ident = dmHashString64("/sub2/child");
        dmGameObject::HInstance child_sub2 = dmGameObject::GetInstanceFromIdentifier(coll, child_sub2_ident);
        ASSERT_NE(0, child_sub2);

        // Relative identifiers
        ASSERT_EQ(dmHashString64("/a"), dmGameObject::GetAbsoluteIdentifier(go01, "a"));
        ASSERT_EQ(dmHashString64("/a"), dmGameObject::GetAbsoluteIdentifier(go02, "a"));
        ASSERT_EQ(dmHashString64("/sub1/a"), dmGameObject::GetAbsoluteIdentifier(parent_sub1, "a"));
        ASSERT_EQ(dmHashString64("/sub2/a"), dmGameObject::GetAbsoluteIdentifier(parent_sub2, "a"));
        ASSERT_EQ(dmHashString64("/sub1/a"), dmGameObject::GetAbsoluteIdentifier(parent_sub1, "/sub1/a"));
        ASSERT_EQ(dmHashString64("/sub2/a"), dmGameObject::GetAbsoluteIdentifier(parent_sub2, "/sub2/a"));

        bool ret = dmGameObject::Update(coll, &m_UpdateContext);
        ASSERT_TRUE(ret);

        dmResource::Release(m_Factory, resource);

        dmGameObject::PostUpdate(m_Register);
    }
}

// A nested script must resolve the path before a fragment against its own collection prefix.
// Only go.exists may look up a target in another collection.
TEST_F(CollectionTest, ScriptTargetURLs)
{
    dmGameObject::CollectionResource* resource;
    dmGameObject::HCollection collection;
    ASSERT_EQ(dmResource::RESULT_OK, GetCollectionResource("/root1.collectionc", &resource, &collection));
    ASSERT_TRUE(dmGameObject::Init(collection));

    dmGameObject::HInstance external = dmGameObject::New(m_Collection, 0);
    ASSERT_NE(0, external);
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, external, "/external"));

    SetCurrentScript(collection, "/sub1/parent");
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    const char* code =
        "assert(go.exists('child#script') and go.exists('/sub2/child#script'))\n"
        "assert(go.get_parent('child') == go.get_id())\n"
        "go.set('child', 'position.x', 42)\n"
        "assert(go.get(hash('/sub1/child'), 'position.x') == 42)\n"
        "assert(go.get('/sub2/child', 'position.x') ~= 42)\n"
        "assert(not pcall(go.get, 'child#missing', 'position.x'))\n"
        "assert(not pcall(go.get_position, vmath.vector3()))\n"
        "local external = 'testcollection:/external'\n"
        "assert(go.exists(external) and go.exists(msg.url(external)))\n"
        "assert(not pcall(go.get_position, external))";
    int result = luaL_dostring(L, code);
    if (result != 0)
    {
        dmLogError("%s", lua_tostring(L, -1));
    }

    lua_pushnil(L);
    dmScript::SetInstance(L);
    dmResource::Release(m_Factory, resource);
    ASSERT_EQ(0, result);
}

void CollectionTest::CheckScriptURLAfterFailedCollectionReload(bool initialize)
{
    const char* path = "/root1.collectionc";
    dmGameObject::CollectionResource* resource;
    dmGameObject::HCollection collection;
    ASSERT_EQ(dmResource::RESULT_OK, GetCollectionResource(path, &resource, &collection));
    if (initialize)
    {
        ASSERT_TRUE(dmGameObject::Init(collection));
    }

    ReloadWithMissingPrototype(path);
    ASSERT_EQ(collection, dmGameObject::ResCollectionGetCollection(resource));

    SetCurrentScript(collection, "/sub1/parent");
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    EXPECT_EQ(0, luaL_dostring(L, "assert(msg.url() == msg.url('sub:/sub1/parent#script'))"));
    EXPECT_EQ(0, luaL_dostring(L, "assert(go.exists('child') and go.get_position('child'))"));
    lua_pushnil(L);
    dmScript::SetInstance(L);
    dmResource::Release(m_Factory, resource);
}

// A reinitialized script must use the reattached collection for its sender and relative go.* targets.
TEST_F(CollectionTest, ScriptURLAfterFailedCollectionReload)
{
    CheckScriptURLAfterFailedCollectionReload(true);
}

// A script whose collection reattaches before its first init must resolve against the new socket.
TEST_F(CollectionTest, ScriptURLAfterFailedCollectionReloadBeforeInit)
{
    CheckScriptURLAfterFailedCollectionReload(false);
}

// Spawn initializes the script before the collection. A failed reload must update its cached sender socket.
TEST_F(CollectionTest, SpawnedScriptURLAfterFailedCollectionReload)
{
    const char* path = "/empty.collectionc";
    dmGameObject::CollectionResource* resource;
    dmGameObject::HCollection collection;
    ASSERT_EQ(dmResource::RESULT_OK, GetCollectionResource(path, &resource, &collection));
    dmGameObject::HPrototype prototype;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/child.goc", (void**)&prototype));
    dmGameObject::HInstance child = dmGameObject::Spawn(collection, prototype, "/child.goc", dmHashString64("/child"), 0, Point3(0), Quat::identity(), Vector3(1));
    dmResource::Release(m_Factory, prototype);
    ASSERT_NE((dmGameObject::HInstance)0, child);

    ReloadWithMissingPrototype(path);
    ASSERT_EQ(collection, dmGameObject::ResCollectionGetCollection(resource));
    SetCurrentScript(collection, "/child");
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    EXPECT_EQ(0, luaL_dostring(L, "assert(msg.url() == msg.url('sub:/child#script'))"));
    EXPECT_EQ(0, luaL_dostring(L, "assert(go.exists('.'))"));
    EXPECT_EQ(0, luaL_dostring(L, "msg.post('#', 'probe')"));
    lua_pushnil(L);
    dmScript::SetInstance(L);
    dmResource::Release(m_Factory, resource);
}

TEST_F(CollectionTest, CollectionInCollectionChildFail)
{
    dmLogSetLevel(LOG_SEVERITY_FATAL);
    for (int i = 0; i < 20; ++i)
    {
        // NOTE: Coll is local and not collection in CollectionTest
        dmGameObject::CollectionResource* resource;
        dmGameObject::HCollection coll;
        dmResource::Result r;
        if (i < 10)
            r = GetCollectionResource("root2.collectionc", &resource, &coll);
        else
            r = PreloaderGetCollectionResource("root2.collection", &resource, &coll);
        ASSERT_NE(dmResource::RESULT_OK, r);
    }
    dmLogSetLevel(LOG_SEVERITY_WARNING);
}

TEST_F(CollectionTest, DefaultValues)
{
    dmGameObject::CollectionResource* resource;
    dmGameObject::HCollection hcollection;
    dmResource::Result r = GetCollectionResource("/defaults.collectionc", &resource, &hcollection);
    ASSERT_EQ(dmResource::RESULT_OK, r);
    dmGameObject::Collection* collection = dmGameObject::GetCollectionFromHandle(hcollection);
    uint32_t instance_count = collection->m_LevelIndices[0].Size();
    ASSERT_EQ(2U, instance_count);
    for (uint32_t i = 0; i < instance_count; ++i)
    {
        dmGameObject::HInstance instance = dmGameObject::GetInstanceHandle(collection, collection->m_Instances[collection->m_LevelIndices[0][i]]);
        ASSERT_NE(0, instance);
        dmVMath::Point3 p = dmGameObject::GetPosition(instance);
        ASSERT_EQ(0.0f, p.getX());
        ASSERT_EQ(0.0f, p.getY());
        ASSERT_EQ(0.0f, p.getZ());
        dmVMath::Quat r = dmGameObject::GetRotation(instance);
        ASSERT_EQ(0.0f, r.getX());
        ASSERT_EQ(0.0f, r.getY());
        ASSERT_EQ(0.0f, r.getZ());
        ASSERT_EQ(1.0f, r.getW());
    }
    dmResource::Release(m_Factory, resource);

    dmGameObject::PostUpdate(m_Register);
}

TEST_F(CollectionTest, CollectionCapacity)
{
    for (int i = 0; i < 2; ++i)
    {
        dmGameObject::CollectionResource* resource;
        dmGameObject::HCollection coll;
        dmResource::Result r;
        if (i < 1)
            r = GetCollectionResource("/test.collectionc", &resource, &coll);
        else
            r = PreloaderGetCollectionResource("/test.collectionc", &resource, &coll);
        ASSERT_EQ(dmResource::RESULT_OK, r);
        ASSERT_NE(0, coll);

        dmhash_t go01ident = dmHashString64("/go1");
        dmGameObject::HInstance go01 = dmGameObject::GetInstanceFromIdentifier(coll, go01ident);
        ASSERT_NE(0, go01);
        dmhash_t go02ident = dmHashString64("/go2");
        dmGameObject::HInstance go02 = dmGameObject::GetInstanceFromIdentifier(coll, go02ident);
        ASSERT_NE(0, go02);

        dmGameObject::Init(coll);
        dmGameObject::Update(coll, &m_UpdateContext);
        ASSERT_NE(go01, go02);

        dmResource::Release(m_Factory, resource);
        dmGameObject::PostUpdate(m_Register);
    }

    dmGameObject::SetCollectionDefaultCapacity(m_Register, 1);
    for (int i = 0; i < 2; ++i)
    {
        dmGameObject::CollectionResource* resource;
        dmGameObject::HCollection coll;
        dmResource::Result r;
        if (i < 1)
            r = GetCollectionResource("/test.collectionc", &resource, &coll);
        else
            r = PreloaderGetCollectionResource("/test.collectionc", &resource, &coll);
        ASSERT_NE(dmResource::RESULT_OK, r);
        ASSERT_EQ(0, coll);

        dmGameObject::PostUpdate(m_Register);
    }
}


TEST_F(CollectionTest, CreateCallback)
{
    dmGameObject::CollectionResource* resource;
    dmGameObject::HCollection coll;
    dmResource::Result r = GetCollectionResource("/test_create.collectionc", &resource, &coll);
    ASSERT_EQ(dmResource::RESULT_OK, r);
    ASSERT_NE(0, coll);

    dmResource::Release(m_Factory, resource);

    dmGameObject::PostUpdate(m_Register);
}
