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

#include <dlib/dstrings.h>
#include <dlib/hash.h>
#include <dlib/log.h>
#include <dlib/message.h>
#include <dlib/path.h>
#include <dlib/sys.h>
#include <dlib/testutil.h>
#include <dlib/time.h>
#include <resource/resource.h>
#include "../gameobject.h"
#include "../gameobject_private.h"
#include "../gameobject_script.h"
#include "../script.h"
#include "gameobject/test/script/test_gameobject_script_ddf.h"
#include <gameobject/gameobject_ddf.h>
#include <gameobject/lua_ddf.h>

using namespace dmVMath;

class ScriptTest : public jc_test_base_class
{
protected:
    void SetUp() override
    {
        m_UpdateContext.m_DT = 1.0f / 60.0f;

        dmResource::NewFactoryParams params;
        params.m_MaxResources = 16;
        params.m_Flags = RESOURCE_FACTORY_FLAGS_RELOAD_SUPPORT;
        m_Path = "build/src/gameobject/test/script";

        char path[DMPATH_MAX_PATH];
        m_Factory = dmResource::NewFactory(&params, dmTestUtil::MakeHostPath(path, sizeof(path), m_Path));
        ASSERT_NE((dmResource::HFactory)0, m_Factory);

        dmScript::ContextParams script_context_params = {};
        script_context_params.m_Factory = m_Factory;
        m_ScriptContext = dmScript::NewContext(script_context_params);
        dmScript::Initialize(m_ScriptContext);

        m_Register = dmGameObject::NewRegister();
        dmGameObject::Initialize(m_Register, m_ScriptContext);
        m_ModuleContext.m_ScriptContexts.SetCapacity(1);
        m_ModuleContext.m_ScriptContexts.Push(m_ScriptContext);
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
        dmMessage::Result result = dmMessage::NewSocket("@system", &m_Socket);
        assert(result == dmMessage::RESULT_OK);
    }

    void TearDown() override
    {
        dmMessage::DeleteSocket(m_Socket);
        dmGameObject::DeleteCollection(m_Collection);
        dmGameObject::PostUpdate(m_Register);
        dmScript::Finalize(m_ScriptContext);
        dmScript::DeleteContext(m_ScriptContext);
        dmResource::DeleteFactory(m_Factory);
        dmGameObject::DeleteRegister(m_Register);
    }

public:

    dmGameObject::UpdateContext m_UpdateContext;
    dmGameObject::HRegister m_Register;
    dmGameObject::HCollection m_Collection;
    dmResource::HFactory m_Factory;
    dmMessage::HSocket m_Socket;
    dmScript::HContext m_ScriptContext;
    const char* m_Path;
    dmGameObject::ModuleContext m_ModuleContext;
    dmHashTable64<void*> m_Contexts;
};

static void SetCachedWorldTransform(dmGameObject::HCollection collection, dmGameObject::HInstance hinstance, const Matrix4& transform)
{
    dmGameObject::Collection* collection_ptr = dmGameObject::GetCollectionFromHandle(collection);
    dmGameObject::Instance* instance = dmGameObject::GetInstanceFromHandle(collection_ptr, hinstance);
    collection_ptr->m_WorldTransforms[instance->m_Index] = transform;
}

struct TestScript01Context
{
    dmGameObject::HRegister m_Register;
    bool m_Result;
};

static dmGameObject::CompScriptWorld* GetScriptWorld(dmGameObject::HCollection collection)
{
    uint32_t component_type_index = dmGameObject::GetComponentTypeIndex(collection, dmHashString64("scriptc"));
    return component_type_index == 0xffffffff
            ? 0
            : (dmGameObject::CompScriptWorld*)dmGameObject::GetWorld(collection, component_type_index);
}

TEST_F(ScriptTest, WorldStorageUsesConfiguredCapacity)
{
    dmGameObject::HCollection large_collection = dmGameObject::NewCollection("large_script_storage", m_Factory, m_Register, 100000, 0x0);
    ASSERT_NE(0, large_collection);
    dmGameObject::CompScriptWorld* script_world = GetScriptWorld(large_collection);
    ASSERT_NE((dmGameObject::CompScriptWorld*)0, script_world);
    ASSERT_EQ(100000U, script_world->m_Instances.Capacity());

    dmGameObject::DeleteCollection(large_collection);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Register));

    script_world = GetScriptWorld(m_Collection);
    ASSERT_NE((dmGameObject::CompScriptWorld*)0, script_world);
    ASSERT_EQ(1024U, script_world->m_Instances.Capacity());
    dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/go1.goc");
    ASSERT_NE(0, go);
    ASSERT_EQ(1U, script_world->m_Instances.Size());
    ASSERT_EQ(1024U, script_world->m_Instances.Capacity());
}

// Removing a moved script must still find its slot after another script takes the old last slot.
TEST_F(ScriptTest, ScriptWorldIndexAfterSwapAndReuse)
{
    dmGameObject::CompScriptWorld* world = GetScriptWorld(m_Collection);
    dmGameObject::HInstance first = dmGameObject::New(m_Collection, "/null.goc");
    dmGameObject::HInstance middle = dmGameObject::New(m_Collection, "/null.goc");
    dmGameObject::HInstance last = dmGameObject::New(m_Collection, "/null.goc");
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_EQ(3u, world->m_Instances.Size());

    dmGameObject::Delete(m_Collection, middle, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_EQ(2u, world->m_Instances.Size());
    ASSERT_EQ(last, world->m_Instances[1]->m_Instance);
    ASSERT_EQ(1u, world->m_Instances[1]->m_WorldIndex);

    dmGameObject::HInstance replacement = dmGameObject::New(m_Collection, "/null.goc");
    ASSERT_EQ(3u, world->m_Instances.Size());
    dmGameObject::Delete(m_Collection, last, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_EQ(2u, world->m_Instances.Size());
    ASSERT_EQ(first, world->m_Instances[0]->m_Instance);
    ASSERT_EQ(replacement, world->m_Instances[1]->m_Instance);
    ASSERT_EQ(1u, world->m_Instances[1]->m_WorldIndex);

    dmGameObject::Delete(m_Collection, replacement, false);
    dmGameObject::Delete(m_Collection, first, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(world->m_Instances.Empty());
}

void TestScript01SystemDispatch(dmMessage::Message* message, void* user_ptr)
{
    TestGameObjectDDF::Factory* f = (TestGameObjectDDF::Factory*) message->m_Data;
    // NOTE: We relocate the string here (from offset to pointer)
    f->m_Prototype = (const char*) ((uintptr_t) f->m_Prototype + (uintptr_t) f);
    TestScript01Context* context = (TestScript01Context*)user_ptr;
    bool* dispatch_result = &context->m_Result;

    TestGameObjectDDF::FactoryResult result;
    result.m_Status = 1010;
    dmDDF::Descriptor* descriptor = TestGameObjectDDF::FactoryResult::m_DDFDescriptor;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(&message->m_Receiver, &message->m_Sender, dmHashString64(descriptor->m_Name), 0, (uintptr_t)descriptor, &result, sizeof(TestGameObjectDDF::FactoryResult), 0));

    *dispatch_result = f->m_Pos.getX() == 1.0 && f->m_Pos.getY() == 2.0 && f->m_Pos.getZ() == 3.0 && strcmp("test", f->m_Prototype) == 0;
}

void TestScript01CollectionDispatch(dmMessage::Message *message_object, void* user_ptr)
{

}

TEST_F(ScriptTest, TestScript01)
{
    dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/go1.goc");
    ASSERT_NE(0, go);

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, go, "my_object01"));

    TestGameObjectDDF::GlobalData global_data;
    global_data.m_UintValue = 12345;
    global_data.m_IntValue = -123;
    global_data.m_StringValue = "string_value";
    global_data.m_VecValue.setX(1.0f);
    global_data.m_VecValue.setY(2.0f);
    global_data.m_VecValue.setZ(3.0f);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    dmMessage::HSocket collection_socket = dmGameObject::GetMessageSocket(m_Collection);
    TestScript01Context context;
    context.m_Register = m_Register;
    context.m_Result = false;
    dmMessage::Dispatch(m_Socket, TestScript01SystemDispatch, &context);

    ASSERT_TRUE(context.m_Result);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    // Final dispatch to deallocate message data
    dmMessage::Dispatch(m_Socket, TestScript01SystemDispatch, &context);
    dmMessage::Dispatch(collection_socket, TestScript01CollectionDispatch, &context);

    dmGameObject::AcquireInputFocus(m_Collection, go);

    dmGameObject::InputAction action;
    action.m_ActionId = dmHashString64("test_action");
    action.m_Value = 1.0f;
    action.m_Pressed = 1;
    action.m_Released = 0;
    action.m_Repeated = 1;

    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &action, 1));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameObject::Delete(m_Collection, go, false);
}

// Hashed transform targets must update the named object without allocating
// temporary URLs; missing targets and slot reuse must still resolve by identifier.
TEST_F(ScriptTest, HashTransformTargetsAvoidTemporaryURLs)
{
    dmGameObject::HInstance caller = dmGameObject::New(m_Collection, "/null.goc");
    dmGameObject::HInstance target = dmGameObject::New(m_Collection, 0);
    ASSERT_NE(0, caller);
    ASSERT_NE(0, target);
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, caller, "caller"));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, target, "target"));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    dmGameObject::CompScriptWorld* world = GetScriptWorld(m_Collection);
    lua_rawgeti(L, LUA_REGISTRYINDEX, world->m_Instances[0]->m_InstanceReference);
    dmScript::SetInstance(L);
    const char* code =
        "if jit then jit.off() end\n"
        "local id = hash('target')\n"
        "local p, s, r = vmath.vector3(1, 2, 3), vmath.vector3(2, 3, 4), vmath.quat()\n"
        "go.set_position(p, id); go.set_scale(s, id); go.set_rotation(r, id)\n"
        "collectgarbage('collect'); collectgarbage('stop')\n"
        "local before = collectgarbage('count')\n"
        "for i = 1, 500 do\n"
        "    go.set_position(p, id); go.set_scale(s, id); go.set_rotation(r, id)\n"
        "end\n"
        "local allocated = collectgarbage('count') - before\n"
        "collectgarbage('restart')\n"
        "assert(allocated < 1, 'hashed setters allocated temporary data: ' .. allocated .. ' KiB')\n"
        "assert(go.get_position(id) == p and go.get_scale(id) == s and go.get_rotation(id) == r)\n"
        "assert(go.get_position() == vmath.vector3())\n";
    int result = luaL_dostring(L, code);
    if (result)
        dmLogError("%s", lua_tostring(L, -1));
    ASSERT_EQ(0, result);
    dmGameObject::Delete(m_Collection, target, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_EQ(0, luaL_dostring(L, "assert(not pcall(go.set_position, vmath.vector3(), hash('target')))"));

    target = dmGameObject::New(m_Collection, 0);
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, target, "target"));
    ASSERT_EQ(0, luaL_dostring(L, "go.set_position(vmath.vector3(4, 5, 6), hash('target'))"));
    ASSERT_NEAR(4.0f, dmGameObject::GetPosition(target).getX(), 0.000001f);
    ASSERT_NEAR(5.0f, dmGameObject::GetPosition(target).getY(), 0.000001f);
    ASSERT_NEAR(6.0f, dmGameObject::GetPosition(target).getZ(), 0.000001f);
}

TEST_F(ScriptTest, TestFailingScript02)
{
    // Test init failure

    // Avoid logging expected errors. Better solution?
    dmLogSetLevel(LOG_SEVERITY_FATAL);
    dmGameObject::New(m_Collection, "/go2.goc");
    bool result = dmGameObject::Init(m_Collection);
    dmLogSetLevel(LOG_SEVERITY_WARNING);
    EXPECT_FALSE(result);
    result = dmGameObject::Final(m_Collection);
    EXPECT_FALSE(result);
}

TEST_F(ScriptTest, TestFailingScript03)
{
    // Test update failure
    dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/go3.goc");
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    // Avoid logging expected errors. Better solution?
    dmLogSetLevel(LOG_SEVERITY_FATAL);
    ASSERT_FALSE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    dmLogSetLevel(LOG_SEVERITY_WARNING);
    dmGameObject::Delete(m_Collection, go, false);
}

TEST_F(ScriptTest, TestFailingScript04)
{
    // Test update failure, lua update-identifier used for something else than function callback
    dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/go4.goc");
    ASSERT_EQ(0, go);
}

TEST_F(ScriptTest, TestFailingScript05)
{
    // Test posting to missing component id
    dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/go5.goc");
    ASSERT_NE(0, go);
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, go, "go5"));
    ASSERT_FALSE(dmGameObject::Init(m_Collection));
    dmGameObject::Delete(m_Collection, go, false);
}

static void CreateScriptFile(const char* file_name, const char* contents)
{
    dmLuaDDF::LuaModule lua_module;
    memset(&lua_module, 0, sizeof(lua_module));
    lua_module.m_Source.m_Script.m_Data = (uint8_t*) contents;
    lua_module.m_Source.m_Script.m_Count = strlen(contents);
    lua_module.m_Source.m_Filename = file_name;
    dmDDF::Result r = dmDDF::SaveMessageToFile(&lua_module, dmLuaDDF::LuaModule::m_DDFDescriptor, file_name);
    assert(r == dmDDF::RESULT_OK);
}

TEST_F(ScriptTest, UpdateWithoutTransformChangeDoesNotRefreshWorldTransform)
{
    const char* go_resource_name = "/update_transform_cache_no_change.goc";

    dmGameObject::HInstance go = dmGameObject::New(m_Collection, go_resource_name);
    ASSERT_NE((dmGameObject::HInstance) 0, go);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_FALSE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);

    SetCachedWorldTransform(m_Collection, go, Matrix4::translation(Vector3(42, 43, 44)));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    Point3 world_position = dmGameObject::GetWorldPosition(go);
    ASSERT_EQ(42, world_position.getX());
    ASSERT_EQ(43, world_position.getY());
    ASSERT_EQ(44, world_position.getZ());

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameObject::Delete(m_Collection, go, false);
}

// A scheduled script can switch from update to fixed_update and late_update on reload.
TEST_F(ScriptTest, UpdatePhasesFollowReloadedScript)
{
    dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/update_transform_cache_no_change.goc");
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    const char* path = "/update_transform_cache_no_change.scriptc";
    const char* source =
        "function fixed_update(self, dt) self.counter = self.counter + 1 end\n"
        "function late_update(self, dt) go.set_position(vmath.vector3(self.counter, 0, 0)) end\n";
    dmLuaDDF::LuaModule module = {};
    module.m_Source.m_Filename = path;
    module.m_Source.m_Script.m_Data = (uint8_t*)source;
    module.m_Source.m_Script.m_Count = strlen(source);
    dmArray<uint8_t> data;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&module, dmLuaDDF::LuaModule::m_DDFDescriptor, data));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(path), data.Begin(), data.Size()));

    m_UpdateContext.m_FixedUpdateFrequency = 4;
    m_UpdateContext.m_DT = 0.25f;
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_EQ(2.0f, dmGameObject::GetPosition(go).getX());
}

TEST_F(ScriptTest, UpdateWithTransformChangeRefreshesWorldTransform)
{
    const char* go_resource_name = "/update_transform_cache_change.goc";

    dmGameObject::HInstance go = dmGameObject::New(m_Collection, go_resource_name);
    ASSERT_NE((dmGameObject::HInstance) 0, go);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    SetCachedWorldTransform(m_Collection, go, Matrix4::translation(Vector3(42, 43, 44)));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    Point3 world_position = dmGameObject::GetWorldPosition(go);
    ASSERT_EQ(1, world_position.getX());
    ASSERT_EQ(2, world_position.getY());
    ASSERT_EQ(3, world_position.getZ());

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameObject::Delete(m_Collection, go, false);
}

TEST_F(ScriptTest, MessageWithoutTransformChangeDoesNotRefreshWorldTransform)
{
    const char* go_resource_name = "/message_transform_cache_no_change.goc";

    dmGameObject::HInstance go = dmGameObject::New(m_Collection, go_resource_name);
    ASSERT_NE((dmGameObject::HInstance) 0, go);
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, go, "message_go"));

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_FALSE(dmGameObject::GetCollectionFromHandle(m_Collection)->m_DirtyTransforms);

    SetCachedWorldTransform(m_Collection, go, Matrix4::translation(Vector3(42, 43, 44)));

    dmMessage::URL receiver;
    receiver.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
    receiver.m_Path = dmGameObject::GetIdentifier(go);
    receiver.m_Fragment = dmHashString64("script");
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0x0, &receiver, dmHashString64("message"), 0, 0, 0x0, 0, 0));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    Point3 world_position = dmGameObject::GetWorldPosition(go);
    ASSERT_EQ(42, world_position.getX());
    ASSERT_EQ(43, world_position.getY());
    ASSERT_EQ(44, world_position.getZ());

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameObject::Delete(m_Collection, go, false);
}

TEST_F(ScriptTest, MessageWithTransformChangeRefreshesWorldTransform)
{
    const char* go_resource_name = "/message_transform_cache_change.goc";

    dmGameObject::HInstance go = dmGameObject::New(m_Collection, go_resource_name);
    ASSERT_NE((dmGameObject::HInstance) 0, go);
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, go, "message_transform_go"));

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    SetCachedWorldTransform(m_Collection, go, Matrix4::translation(Vector3(42, 43, 44)));

    dmMessage::URL receiver;
    receiver.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
    receiver.m_Path = dmGameObject::GetIdentifier(go);
    receiver.m_Fragment = dmHashString64("script");
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(0x0, &receiver, dmHashString64("message"), 0, 0, 0x0, 0, 0));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    Point3 world_position = dmGameObject::GetWorldPosition(go);
    ASSERT_EQ(1, world_position.getX());
    ASSERT_EQ(2, world_position.getY());
    ASSERT_EQ(3, world_position.getZ());

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameObject::Delete(m_Collection, go, false);
}

TEST_F(ScriptTest, TestReload)
{
    const char* script_resource_name = "/__test__.scriptc";
    char script_file_name[512];
    dmTestUtil::MakeHostPathf(script_file_name, sizeof(script_file_name), "%s%s", m_Path, script_resource_name);

    const char* go_resource_name = "/__go__.goc";
    char go_file_name[512];
    dmTestUtil::MakeHostPathf(go_file_name, sizeof(go_file_name), "%s%s", m_Path, go_resource_name);

    dmGameObjectDDF::PrototypeDesc prototype;
    memset(&prototype, 0, sizeof(prototype));
    prototype.m_Components.m_Count = 1;
    dmGameObjectDDF::ComponentDesc component_desc;
    memset(&component_desc, 0, sizeof(component_desc));
    component_desc.m_Id = "script";
    component_desc.m_Component = script_resource_name;
    prototype.m_Components.m_Data = &component_desc;

    // NOTE: +1 to remove /
    dmDDF::Result ddf_r = dmDDF::SaveMessageToFile(&prototype, dmGameObjectDDF::PrototypeDesc::m_DDFDescriptor, go_file_name);
    ASSERT_EQ(dmDDF::RESULT_OK, ddf_r);

    // NOTE: +1 to remove /
    CreateScriptFile(script_file_name,
               "function update(self)\n"
               "    go.set_position(vmath.vector3(1,2,3))\n"
               "end\n");

    dmGameObject::HInstance go;
    go = dmGameObject::New(m_Collection, go_resource_name);
    ASSERT_NE((dmGameObject::HInstance) 0, go);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::Update(m_Collection, &m_UpdateContext);
    Point3 p1 = dmGameObject::GetPosition(go);
    ASSERT_EQ(1, p1.getX());
    ASSERT_EQ(2, p1.getY());
    ASSERT_EQ(3, p1.getZ());

    dmTime::Sleep(1000000); // TODO: Currently seconds time resolution in modification time

    // NOTE: +1 to remove /
    CreateScriptFile(script_file_name,
               "function update(self)\n"
               "    go.set_position(vmath.vector3(10,20,30))\n"
               "end\n");

    dmResource::Result rr = dmResource::ReloadResource(m_Factory, script_resource_name, 0);
    ASSERT_EQ(dmResource::RESULT_OK, rr);

    dmGameObject::Update(m_Collection, &m_UpdateContext);
    Point3 p2 = dmGameObject::GetPosition(go);
    ASSERT_EQ(10, p2.getX());
    ASSERT_EQ(20, p2.getY());
    ASSERT_EQ(30, p2.getZ());

    dmSys::Unlink(script_file_name);
    rr = dmResource::ReloadResource(m_Factory, script_resource_name, 0);
    ASSERT_EQ(dmResource::RESULT_RESOURCE_NOT_FOUND, rr);

    dmSys::Unlink(go_file_name);
}

TEST_F(ScriptTest, Null)
{
    dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/null.goc");
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::AcquireInputFocus(m_Collection, go);

    dmGameObject::InputAction action;
    action.m_ActionId = dmHashString64("test_action");
    action.m_Value = 1.0f;
    action.m_Pressed = 1;
    action.m_Released = 0;
    action.m_Repeated = 1;

    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &action, 1));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameObject::Delete(m_Collection, go, false);
}

TEST_F(ScriptTest, TestModule)
{
    dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/main.goc");
    ASSERT_NE(0, go);
    dmGameObject::Init(m_Collection);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameObject::Delete(m_Collection, go, false);
}

TEST_F(ScriptTest, TestReloadModule)
{
    const char* script_resource_name = "/test_reload_mod.luac";
    char script_file_name[512];
    dmTestUtil::MakeHostPathf(script_file_name, sizeof(script_file_name), "%s%s", m_Path, script_resource_name);

    // NOTE: +1 to remove /
    CreateScriptFile(script_file_name,
               "function test_reload_mod_func()\n"
               "    return 1010\n"
               "end\n");

    dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/reload.goc");
    ASSERT_NE(0, go);
    dmGameObject::Init(m_Collection);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    // NOTE: +1 to remove /
    CreateScriptFile(script_file_name,
               "function test_reload_mod_func()\n"
               "    return 2020\n"
               "end\n");

    dmTime::Sleep(1000000); // TODO: Currently seconds time resolution in modification time
    dmResource::Result rr = dmResource::ReloadResource(m_Factory, script_resource_name, 0);
    ASSERT_EQ(dmResource::RESULT_OK, rr);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameObject::Delete(m_Collection, go, false);
    dmSys::Unlink(script_file_name);
}

static void ModuleWithDependency(dmArray<uint8_t>& data, const char* path, const char* dependency)
{
    const char* source = "return {}";
    dmLuaDDF::LuaModule module = {};
    module.m_Source.m_Script.m_Data = (uint8_t*)source;
    module.m_Source.m_Script.m_Count = strlen(source);
    module.m_Source.m_Filename = path;
    module.m_Resources.m_Data = &dependency;
    module.m_Resources.m_Count = dependency ? 1 : 0;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&module, dmLuaDDF::LuaModule::m_DDFDescriptor, data));
}

// Lua recreation replaces hint-only dependency edges even when no script context holds the module.
TEST_F(ScriptTest, RecreateModuleDependencies)
{
    const char* paths[] = { "/reload_parent.luac", "/reload_previous.luac", "/reload_next.luac" };
    dmArray<uint8_t> data[3];
    void* resources[3];
    for (uint32_t i = 0; i < 3; ++i)
    {
        ModuleWithDependency(data[i], paths[i], i == 0 ? paths[1] : 0);
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::AddFile(m_Factory, paths[i], data[i].Size(), data[i].Begin()));
    }
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, paths[1], &resources[1]));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, paths[2], &resources[2]));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, paths[0], &resources[0]));
    dmArray<uint8_t> replacement;
    ModuleWithDependency(replacement, paths[0], paths[2]);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(paths[0]), replacement.Begin(), replacement.Size()));
    ModuleWithDependency(replacement, paths[1], paths[0]);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(paths[1]), replacement.Begin(), replacement.Size()));
    ModuleWithDependency(replacement, paths[2], paths[0]);
    ASSERT_EQ(dmResource::RESULT_RESOURCE_LOOP_ERROR, dmResource::SetResource(m_Factory, dmHashString64(paths[2]), replacement.Begin(), replacement.Size()));
    for (uint32_t i = 0; i < 3; ++i)
    {
        dmResource::Release(m_Factory, resources[i]);
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::RemoveFile(m_Factory, paths[i]));
    }
}

// Go targets use the assigned owner ID both before and after script init caches its URL.
TEST_F(ScriptTest, TestURL)
{
    dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/url.goc");
    ASSERT_NE(0, go);

    uint32_t component_type;
    dmGameObject::HComponent component;
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(go, dmHashString64("script"), &component_type, &component, 0));
    dmGameObject::ScriptInstance* script = (dmGameObject::ScriptInstance*)component;
    ASSERT_EQ(dmScript::SCRIPT_INSTANCE_TYPE_GAMEOBJECT, script->m_ScriptInstance.m_Type);
    ASSERT_EQ(0, dmScript::GetURL(&script->m_ScriptInstance).m_Socket);
    const dmMessage::URL initial_url = dmGameObject::GetComponentURL(m_Collection, go, script->m_ComponentIndex);
    ASSERT_EQ(dmGameObject::GetMessageSocket(m_Collection), initial_url.m_Socket);
    ASSERT_EQ(dmGameObject::UNNAMED_IDENTIFIER, initial_url.m_Path);
    ASSERT_EQ(dmHashString64("script"), initial_url.m_Fragment);

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, go, "test_id"));

    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    lua_rawgeti(L, LUA_REGISTRYINDEX, script->m_InstanceReference);
    dmScript::SetInstance(L);
    dmScript::URLResolveParams params;
    ASSERT_EQ(go, dmGameObject::PushScriptInstance(L, &params, 0));
    ASSERT_EQ(script, lua_touserdata(L, -1));
    lua_pop(L, 1);
    ASSERT_EQ(dmGameObject::GetIdentifier(go), params.m_Sender.m_Path);
    ASSERT_EQ(0, luaL_dostring(L, "assert(msg.url() == msg.url('collection:test_id#script'))\n"
                               "assert(go.exists() and go.exists('#script') and go.exists('test_id'))"));
    lua_pushnil(L);
    dmScript::SetInstance(L);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const dmMessage::URL& url = dmScript::GetURL(&script->m_ScriptInstance);
    ASSERT_EQ(dmGameObject::GetMessageSocket(m_Collection), url.m_Socket);
    ASSERT_EQ(dmGameObject::GetIdentifier(go), url.m_Path);
    ASSERT_EQ(dmHashString64("script"), url.m_Fragment);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
}

// An unnamed script caches its URL at init and resolves its new socket if the collection reattaches after final.
TEST_F(ScriptTest, FinalizedUnnamedScriptUsesReattachedSocket)
{
    ASSERT_NE(0, dmGameObject::New(m_Collection, "/null.goc"));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    const dmGameObject::ScriptInstance* script = GetScriptWorld(m_Collection)->m_Instances[0];
    const dmMessage::URL& url = dmScript::GetURL(&script->m_ScriptInstance);
    ASSERT_EQ(dmGameObject::GetMessageSocket(m_Collection), url.m_Socket);
    ASSERT_EQ(dmGameObject::UNNAMED_IDENTIFIER, url.m_Path);
    ASSERT_EQ(dmHashString64("script"), url.m_Fragment);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    dmGameObject::Collection* collection = dmGameObject::GetCollectionFromHandle(m_Collection);
    dmGameObject::DetachCollection(collection, false);
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::AttachCollection(collection, "reattached"));

    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    lua_rawgeti(L, LUA_REGISTRYINDEX, script->m_InstanceReference);
    dmScript::SetInstance(L);
    EXPECT_EQ(0, luaL_dostring(L, "assert(msg.url() == msg.url('reattached:__unnamed__#script'))"));
    lua_pushnil(L);
    dmScript::SetInstance(L);
}

static int LuaLookupScriptComponent(lua_State* L)
{
    dmGameObject::HCollection collection = luaL_checkinteger(L, 2);
    dmGameObject::HComponent component;
    dmGameObject::GetComponentFromLua(L, 1, collection, "scriptc", &component, 0, 0);
    return 0;
}

// A Lua caller cannot use an explicitly supplied collection to access another collection's component.
TEST_F(ScriptTest, GetComponentFromLuaRejectsForeignCollection)
{
    dmGameObject::HCollection other = dmGameObject::NewCollection("other", m_Factory, m_Register, 4, 0);
    dmGameObject::HInstance caller = dmGameObject::New(m_Collection, "/null.goc");
    dmGameObject::HInstance target = dmGameObject::New(other, "/null.goc");
    ASSERT_NE(0, caller);
    ASSERT_NE(0, target);
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, caller, "/caller"));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(other, target, "/target"));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(dmGameObject::Init(other));

    dmMessage::URL receiver = dmGameObject::GetComponentURL(other, target, 0);
    ASSERT_EQ(dmGameObject::COMPONENT_LOOKUP_OK, dmGameObject::GetComponentFromURL(other, receiver, "scriptc", 0, 0, 0));

    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    lua_rawgeti(L, LUA_REGISTRYINDEX, GetScriptWorld(m_Collection)->m_Instances[0]->m_InstanceReference);
    dmScript::SetInstance(L);
    lua_pushcfunction(L, LuaLookupScriptComponent);
    dmScript::PushURL(L, receiver);
    lua_pushinteger(L, other);
    ASSERT_EQ(LUA_ERRRUN, lua_pcall(L, 2, 0, 0));
    ASSERT_STREQ("function called can only access instances within the same collection.", lua_tostring(L, -1));
    lua_pop(L, 1);
    lua_pushnil(L);
    dmScript::SetInstance(L);
    dmGameObject::DeleteCollection(other);
}

TEST_F(ScriptTest, TestURLNilId)
{
    dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/url_nil_id.goc");
    ASSERT_NE(0, go);

    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, go, "test_id"));

    ASSERT_FALSE(dmGameObject::Init(m_Collection));
}

#define REF_VALUE "__ref_value"

int TestRef(lua_State* L)
{
    lua_getglobal(L, REF_VALUE);
    int* ref = (int*)lua_touserdata(L, -1);
    dmScript::GetInstance(L);
    *ref = dmScript::Ref(L, LUA_REGISTRYINDEX);
    lua_pop(L, 1);
    return 0;
}

TEST_F(ScriptTest, TestInstanceCallback)
{
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    lua_register(L, "test_ref", TestRef);

    int ref = LUA_NOREF;

    lua_pushlightuserdata(L, &ref);
    lua_setglobal(L, REF_VALUE);

    dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/instance_ref.goc");
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    ASSERT_NE(ref, LUA_NOREF);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    dmScript::SetInstance(L);
    ASSERT_TRUE(dmScript::IsInstanceValid(L));

    // Verify that the original GO lookup and the typed overload resolve the same instance,
    // while an unrelated script instance type is rejected.
    dmScript::GetInstance(L);
    uint32_t script_instance_type_hash = dmScript::GetUserType(L, -1);
    lua_pop(L, 1);

    ASSERT_EQ(go, dmGameObject::GetInstanceFromLua(L));
    ASSERT_EQ(go, dmGameObject::GetInstanceFromLua(L, script_instance_type_hash));
    ASSERT_EQ((dmGameObject::HInstance)0, dmGameObject::GetInstanceFromLua(L, dmHashString32("incorrect_type")));

    ASSERT_EQ(m_Collection, dmGameObject::GetCollection(dmGameObject::GetInstanceFromLua(L)));

    dmGameObject::Delete(m_Collection, go, false);

    dmGameObject::PostUpdate(m_Collection);

    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    dmScript::SetInstance(L);
    ASSERT_FALSE(dmScript::IsInstanceValid(L));
}

#undef REF_VALUE

// Makes sure we get to test the component indices and payloads properly DEF-2979
TEST_F(ScriptTest, TestScriptMany)
{
    dmHashEnableReverseHash(true); // while debugging

    dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/many.goc");
    ASSERT_NE(0, go);

    char name[64];
    uint16_t component_index;
    dmhash_t component_id;
    const uint32_t num_components = 300;
    for( uint32_t i = 0; i < num_components; ++i)
    {
        dmSnPrintf(name, sizeof(name), "script%d", i);
        dmhash_t id = dmHashString64(name);
        ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponentIndex(go, id, &component_index));
        ASSERT_EQ(i, component_index);

        ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponentId(go, component_index, &component_id));
        ASSERT_EQ(id, component_id);
    }
    dmSnPrintf(name, sizeof(name), "script%d", num_components);
    ASSERT_EQ(dmGameObject::RESULT_COMPONENT_NOT_FOUND, dmGameObject::GetComponentIndex(go, dmHashString64(name), &component_index));
    ASSERT_EQ(dmGameObject::RESULT_COMPONENT_NOT_FOUND, dmGameObject::GetComponentId(go, num_components, &component_id));

    dmGameObject::Init(m_Collection);

    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    DM_LUA_STACK_CHECK(L, 0);

    for( uint32_t i = 0; i < num_components; ++i)
    {

        if (i == 0) { // a.script
            lua_getglobal(L, "globalvar_a");
            int value = lua_tointeger(L, -1);
            lua_pop(L, 1);
            ASSERT_EQ(1, value);

            lua_getglobal(L, "globalvar_a_name");
            dmhash_t name = dmScript::CheckHash(L, -1);
            lua_pop(L, 1);
            ASSERT_EQ(dmHashString64("script0"), name);
        }
        else if (i == 256) { // b.script
            lua_getglobal(L, "globalvar_b");
            int value = lua_tointeger(L, -1);
            lua_pop(L, 1);
            ASSERT_EQ(20, value);

            lua_getglobal(L, "globalvar_b_name");
            dmhash_t name = dmScript::CheckHash(L, -1);
            lua_pop(L, 1);
            ASSERT_EQ(dmHashString64("script256"), name);
        }
    }

    dmGameObject::Delete(m_Collection, go, false);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmGameObject::Delete(m_Collection, go, false);
}

int TestSetInstanceContext(lua_State* L)
{
    if(!dmScript::IsInstanceValid(L))
    {
        return 0;
    }

    lua_pushstring(L, "__my_context_value");
    lua_pushnumber(L, 81233);
    if(!dmScript::SetInstanceContextValue(L))
    {
        return 0;
    }

    return 0;
}

int TestGetInstanceContext(lua_State* L)
{
    if(!dmScript::IsInstanceValid(L))
    {
        return 0;
    }

    lua_pushstring(L, "__my_context_value");
    dmScript::GetInstanceContextValue(L);
    if (lua_isnil(L, -1))
    {
        lua_pop(L, 1);
        return 0;
    }
    lua_Number number = lua_tonumber(L, -1);
    lua_pop(L, 1);
    if (81233 != number)
    {
        return 0;
    }

    lua_pushboolean(L, 1);
    lua_setglobal(L, "INSTANCE_CONTEXT_SUCCESFUL");

    return 0;
}

TEST_F(ScriptTest, TestInstanceContext)
{
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    lua_register(L, "test_set_instance_context", TestSetInstanceContext);
    lua_register(L, "test_get_instance_context", TestGetInstanceContext);

    lua_pushboolean(L, 0);
    lua_setglobal(L, "INSTANCE_CONTEXT_SUCCESFUL");

    dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/instance_context.goc");
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    lua_getglobal(L, "INSTANCE_CONTEXT_SUCCESFUL");
    ASSERT_EQ(0, lua_toboolean(L, -1));
    lua_pop(L, 1);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    lua_getglobal(L, "INSTANCE_CONTEXT_SUCCESFUL");
    ASSERT_EQ(1, lua_toboolean(L, -1));
    lua_pop(L, 1);

    dmGameObject::Delete(m_Collection, go, false);

    dmGameObject::PostUpdate(m_Collection);
}


// Check local and foreign addresses, including an object found only in the addressed collection.
TEST_F(ScriptTest, TestExists)
{
    dmGameObject::HCollection other = dmGameObject::NewCollection("other", m_Factory, m_Register, 4, 0);
    ASSERT_NE((dmGameObject::HCollection)0, other);
    dmGameObject::HInstance foreign = dmGameObject::New(other, 0);
    ASSERT_NE(0, foreign);
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(other, foreign, "/foreign"));

    dmGameObject::HInstance go_null = dmGameObject::New(m_Collection, "/null.goc");
    ASSERT_NE(0, go_null);
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, go_null, "a"));

    dmGameObject::HInstance go_exists = dmGameObject::New(m_Collection, "/exists.goc");
    ASSERT_NE(0, go_exists);
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, go_exists, "b"));

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::DeleteCollection(other);
}

static void RunWorldToLocalPositionTest(
    ScriptTest* t,
    const Matrix4& target_world,
    const Vector3& world_input,
    const Vector3& expected_local)
{
    lua_State* L = dmScript::GetLuaState(t->m_ScriptContext);

    dmScript::PushVector3(L, world_input);
    lua_setglobal(L, "WORLD_POS_INPUT");
    lua_pushnumber(L, expected_local.getX()); lua_setglobal(L, "EXPECTED_X");
    lua_pushnumber(L, expected_local.getY()); lua_setglobal(L, "EXPECTED_Y");
    lua_pushnumber(L, expected_local.getZ()); lua_setglobal(L, "EXPECTED_Z");

    dmGameObject::HInstance tester = dmGameObject::New(t->m_Collection, "/world_to_local_pos.goc");
    ASSERT_NE((dmGameObject::HInstance)0, tester);

    dmGameObject::HInstance target = dmGameObject::New(t->m_Collection, "/null.goc");
    ASSERT_NE((dmGameObject::HInstance)0, target);
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(t->m_Collection, target, "target"));

    ASSERT_TRUE(dmGameObject::Init(t->m_Collection));

    SetCachedWorldTransform(t->m_Collection, target, target_world);

    ASSERT_TRUE(dmGameObject::Update(t->m_Collection, &t->m_UpdateContext));

    ASSERT_TRUE(dmGameObject::Final(t->m_Collection));
    dmGameObject::Delete(t->m_Collection, tester, false);
    dmGameObject::Delete(t->m_Collection, target, false);
}

// World point coincides with the target origin: local result must be (0,0,0).
TEST_F(ScriptTest, WorldToLocalPosition_PointAtTargetOrigin)
{
    Vector3 target_pos(10.0f, 5.0f, -3.0f);
    RunWorldToLocalPositionTest(this,
        Matrix4::translation(target_pos),
        target_pos,         // world_input == target world origin
        Vector3(0, 0, 0));  // expected local
}

// World point offset from target along X: local result must reflect that pure offset.
TEST_F(ScriptTest, WorldToLocalPosition_OffsetAlongX)
{
    Vector3 target_pos(10.0f, 0.0f, 0.0f);
    Vector3 world_input(25.0f, 0.0f, 0.0f);
    RunWorldToLocalPositionTest(this,
        Matrix4::translation(target_pos),
        world_input,
        Vector3(15.0f, 0.0f, 0.0f)); // 25 - 10 = 15 in local X
}

static void RunWorldToLocalTransformTest(
    ScriptTest* t,
    const Matrix4& target_world,
    const Matrix4& world_input,
    const Vector3& expected_local_translation)
{
    lua_State* L = dmScript::GetLuaState(t->m_ScriptContext);

    dmScript::PushMatrix4(L, world_input);
    lua_setglobal(L, "WORLD_TRANSFORM_INPUT");
    lua_pushnumber(L, expected_local_translation.getX()); lua_setglobal(L, "EXPECTED_TX");
    lua_pushnumber(L, expected_local_translation.getY()); lua_setglobal(L, "EXPECTED_TY");
    lua_pushnumber(L, expected_local_translation.getZ()); lua_setglobal(L, "EXPECTED_TZ");

    dmGameObject::HInstance tester = dmGameObject::New(t->m_Collection, "/world_to_local_transform.goc");
    ASSERT_NE((dmGameObject::HInstance)0, tester);

    dmGameObject::HInstance target = dmGameObject::New(t->m_Collection, "/null.goc");
    ASSERT_NE((dmGameObject::HInstance)0, target);
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(t->m_Collection, target, "target"));

    ASSERT_TRUE(dmGameObject::Init(t->m_Collection));

    SetCachedWorldTransform(t->m_Collection, target, target_world);

    ASSERT_TRUE(dmGameObject::Update(t->m_Collection, &t->m_UpdateContext));

    ASSERT_TRUE(dmGameObject::Final(t->m_Collection));
    dmGameObject::Delete(t->m_Collection, tester, false);
    dmGameObject::Delete(t->m_Collection, target, false);
}

// Input transform at same position as target: local translation must be (0,0,0).
TEST_F(ScriptTest, WorldToLocalTransform_IdentityRelativeTransform)
{
    Vector3 pos(10.0f, 5.0f, -3.0f);
    RunWorldToLocalTransformTest(this,
        Matrix4::translation(pos),
        Matrix4::translation(pos),
        Vector3(0.0f, 0.0f, 0.0f));
}

// Input transform offset from target along X: local translation must reflect that offset.
TEST_F(ScriptTest, WorldToLocalTransform_OffsetAlongX)
{
    Vector3 target_pos(10.0f, 0.0f, 0.0f);
    Vector3 input_pos(25.0f, 0.0f, 0.0f);
    RunWorldToLocalTransformTest(this,
        Matrix4::translation(target_pos),
        Matrix4::translation(input_pos),
        Vector3(15.0f, 0.0f, 0.0f)); // 25 - 10 = 15 in local X
}

// --- Tests derived from forum report ---
// https://forum.defold.com/t/trouble-with-go-world-to-local-position-seems-to-be-adding-positions-together/80333
//
// The old broken implementation multiplied world_transform * go_transform (forward),
// which effectively *added* positions instead of subtracting them.
// e.g. click at (268.5, 264.5), object at (250, 250) → got (518.5, 514.5) instead of (18.5, 14.5).

// Reproduces the exact numbers from the first forum reporter.
// Object at (250, 250), click at (268.5, 264.5) → local offset must be (18.5, 14.5), not the sum (518.5, 514.5).
TEST_F(ScriptTest, WorldToLocalPosition_ForumReport_ClickOffset)
{
    RunWorldToLocalPositionTest(this,
        Matrix4::translation(Vector3(250.0f, 250.0f, 0.0f)),
        Vector3(268.5f, 264.5f, 0.0f),
        Vector3(18.5f, 14.5f, 0.0f));
}

// Reproduces the second reporter's case: object's own world position → local must be (0,0,0), not (2,0,0).
TEST_F(ScriptTest, WorldToLocalPosition_ForumReport_OwnPositionIsZero)
{
    Vector3 obj_world_pos(2.0f, 0.0f, 0.0f);
    RunWorldToLocalPositionTest(this,
        Matrix4::translation(obj_world_pos),
        obj_world_pos,
        Vector3(0.0f, 0.0f, 0.0f));
}

// Verifies that a 45-degree rotation is correctly accounted for in the inverse.
// Object at (10,10) rotated 45 deg CCW around Z.
// World point that corresponds to local (3,4) computed as: world = T + R * local.
TEST_F(ScriptTest, WorldToLocalPosition_ForumReport_45DegRotation)
{
    Matrix4 rot = Matrix4::rotationZ(M_PI * 0.25f);
    Matrix4 target_world = Matrix4::translation(Vector3(10.0f, 10.0f, 0.0f)) * rot;

    // world = (10,10) + R(45) * (3,4): verified numerically as (9.2929, 14.9497)
    RunWorldToLocalPositionTest(this,
        target_world,
        Vector3(9.292893f, 14.949747f, 0.0f),
        Vector3(3.0f, 4.0f, 0.0f));
}

// Verifies that a 90-degree rotation is correctly accounted for in the inverse.
// Object at (10,10) rotated 90 deg around Z. World point directly above object in world space
// maps to a point along local X after inverse-rotating.
TEST_F(ScriptTest, WorldToLocalPosition_ForumReport_WithRotation)
{
    // 90 deg CCW around Z: local X -> world Y, local Y -> -world X
    Matrix4 rot = Matrix4::rotationZ(M_PI * 0.5f);
    Matrix4 target_world = Matrix4::translation(Vector3(10.0f, 10.0f, 0.0f)) * rot;

    // A point 5 units along world Y from the object origin.
    // R(90 CCW) maps local X -> world Y, so inverse maps world Y -> local X: result is +5 on local X.
    Vector3 world_input(10.0f, 15.0f, 0.0f);
    RunWorldToLocalPositionTest(this,
        target_world,
        world_input,
        Vector3(5.0f, 0.0f, 0.0f));
}
