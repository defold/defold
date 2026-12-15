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

#include "../script.h"
#include "../script_private.h"

#include <testmain/testmain.h>
#include "test_script.h"
#include "test/test_ddf.h"

class ScriptDDFTest : public dmScriptTest::ScriptTest
{
};

TEST_F(ScriptDDFTest, TransformToDDF)
{
    int top = lua_gettop(L);

    lua_newtable(L);
    dmScript::PushVector3(L, dmVMath::Vector3(1.0f, 2.0f, 3.0f));
    lua_setfield(L, -2, "position");
    dmScript::PushQuat(L, dmVMath::Quat(4.0f, 5.0f, 6.0f, 7.0f));
    lua_setfield(L, -2, "rotation");

    char* buf = new char[sizeof(TestScript::ScriptTestTransform)];

    uint32_t size = dmScript::CheckDDF(L, TestScript::ScriptTestTransform::m_DDFDescriptor, buf, sizeof(TestScript::ScriptTestTransform), -1);
    ASSERT_EQ(sizeof(TestScript::ScriptTestTransform), size);

    TestScript::ScriptTestTransform* transform = (TestScript::ScriptTestTransform*) buf;

    ASSERT_EQ(1.0f, transform->m_Position.getX());
    ASSERT_EQ(2.0f, transform->m_Position.getY());
    ASSERT_EQ(3.0f, transform->m_Position.getZ());
    ASSERT_EQ(4.0f, transform->m_Rotation.getX());
    ASSERT_EQ(5.0f, transform->m_Rotation.getY());
    ASSERT_EQ(6.0f, transform->m_Rotation.getZ());
    ASSERT_EQ(7.0f, transform->m_Rotation.getW());

    lua_pop(L, 1);

    ASSERT_EQ(top, lua_gettop(L));

    delete[] buf;
}

TEST_F(ScriptDDFTest, TransformToLua)
{
    int top = lua_gettop(L);

    TestScript::ScriptTestTransform* t = new TestScript::ScriptTestTransform;
    t->m_Position.setX(1.0f);
    t->m_Position.setY(2.0f);
    t->m_Position.setZ(3.0f);
    t->m_Rotation.setX(4.0f);
    t->m_Rotation.setY(5.0f);
    t->m_Rotation.setZ(6.0f);
    t->m_Rotation.setW(7.0f);

    dmScript::PushDDF(L, TestScript::ScriptTestTransform::m_DDFDescriptor, (const char*) t);

    ASSERT_EQ(LUA_TTABLE, lua_type(L, -1));
    lua_getfield(L, -1, "position");
    dmVMath::Vector3* position = dmScript::CheckVector3(L, -1);
    lua_getfield(L, -2, "rotation");
    dmVMath::Quat* rotation = dmScript::CheckQuat(L, -1);
    ASSERT_NE((void*)0x0, (void*)position);
    ASSERT_NE((void*)0x0, (void*)rotation);
    ASSERT_EQ(1.0f, position->getX());
    ASSERT_EQ(2.0f, position->getY());
    ASSERT_EQ(3.0f, position->getZ());
    ASSERT_EQ(4.0f, rotation->getX());
    ASSERT_EQ(5.0f, rotation->getY());
    ASSERT_EQ(6.0f, rotation->getZ());
    ASSERT_EQ(7.0f, rotation->getW());

    delete t;

    lua_pop(L, 3);

    ASSERT_EQ(top, lua_gettop(L));
}

TEST_F(ScriptDDFTest, MessageInMessageToDDF)
{
    int top = lua_gettop(L);

    lua_newtable(L);
    lua_pushinteger(L, 100);
    lua_setfield(L, -2, "uint_value");

    lua_pushinteger(L, 200);
    lua_setfield(L, -2, "int_value");

    lua_pushstring(L, "string_value");
    lua_setfield(L, -2, "string_value");

    dmScript::PushVector3(L, dmVMath::Vector3(1.0f, 2.0f, 3.0f));
    lua_setfield(L, -2, "vec3_value");

    dmScript::PushVector4(L, dmVMath::Vector4(1.0f, 2.0f, 3.0f, 4.0f));
    lua_setfield(L, -2, "vec4_value");

    dmScript::PushQuat(L, dmVMath::Quat(1.0f, 2.0f, 3.0f, 4.0f));
    lua_setfield(L, -2, "quat_value");

    dmVMath::Matrix4 m;
    for (uint32_t i = 0; i < 4; ++i)
        for (uint32_t j = 0; j < 4; ++j)
            m.setElem((float) i, (float) j, (float) (i * 4 + j));
    dmScript::PushMatrix4(L, m);
    lua_setfield(L, -2, "matrix4_value");

    lua_newtable(L);
    lua_pushinteger(L, 1); lua_setfield(L, -2, "uint_value");

    lua_setfield(L, -2, "sub_msg_value");

    lua_pushinteger(L, 1);
    lua_setfield(L, -2, "enum_value");

    lua_pushboolean(L, true);
    lua_setfield(L, -2, "bool_value");

    char* buf = new char[1024];

    uint32_t size = dmScript::CheckDDF(L, TestScript::Msg::m_DDFDescriptor, buf, 1024, -1);
    ASSERT_EQ(sizeof(TestScript::Msg) + strlen("string_value") + 1, size);

    TestScript::Msg* msg = (TestScript::Msg*) buf;

    msg->m_StringValue = (const char*) ((uintptr_t) msg->m_StringValue + (uintptr_t) msg);

    ASSERT_EQ(100U, msg->m_UintValue);
    ASSERT_EQ(200, msg->m_IntValue);
    ASSERT_STREQ("string_value", msg->m_StringValue);
    ASSERT_EQ(1.0f, msg->m_Vec3Value.getX());
    ASSERT_EQ(2.0f, msg->m_Vec3Value.getY());
    ASSERT_EQ(3.0f, msg->m_Vec3Value.getZ());
    ASSERT_EQ(1.0f, msg->m_Vec4Value.getX());
    ASSERT_EQ(2.0f, msg->m_Vec4Value.getY());
    ASSERT_EQ(3.0f, msg->m_Vec4Value.getZ());
    ASSERT_EQ(4.0f, msg->m_Vec4Value.getW());
    ASSERT_EQ(1.0f, msg->m_QuatValue.getX());
    ASSERT_EQ(2.0f, msg->m_QuatValue.getY());
    ASSERT_EQ(3.0f, msg->m_QuatValue.getZ());
    ASSERT_EQ(4.0f, msg->m_QuatValue.getW());
    for (uint32_t i = 0; i < 4; ++i)
        for (uint32_t j = 0; j < 4; ++j)
            ASSERT_EQ(i * 4 + j, msg->m_Matrix4Value.getElem(i, j));
    ASSERT_EQ(1U, msg->m_SubMsgValue.m_UintValue);
    ASSERT_EQ(TestScript::ENUM_VAL1, msg->m_EnumValue);
    ASSERT_EQ(true, msg->m_BoolValue);

    delete[] buf;

    lua_pop(L, 1);

    ASSERT_EQ(top, lua_gettop(L));
}

TEST_F(ScriptDDFTest, MessageInMessageToLua)
{
    int top = lua_gettop(L);

    TestScript::Msg* g = new TestScript::Msg;
    g->m_UintValue = 1234;
    g->m_IntValue = 5678;
    g->m_StringValue = "foo";
    g->m_Vec3Value.setX(1.0f);
    g->m_Vec3Value.setY(2.0f);
    g->m_Vec3Value.setZ(3.0f);
    g->m_Vec4Value.setX(1.0f);
    g->m_Vec4Value.setY(2.0f);
    g->m_Vec4Value.setZ(3.0f);
    g->m_Vec4Value.setW(4.0f);
    g->m_SubMsgValue.m_UintValue = 1;
    g->m_EnumValue = TestScript::ENUM_VAL1;
    g->m_BoolValue = true;

    dmScript::PushDDF(L, TestScript::Msg::m_DDFDescriptor, (const char*) g);

    lua_getfield(L, -1, "uint_value"); ASSERT_EQ(1234, luaL_checkint(L, -1)); lua_pop(L, 1);
    lua_getfield(L, -1, "int_value"); ASSERT_EQ(5678, luaL_checkint(L, -1)); lua_pop(L, 1);
    lua_getfield(L, -1, "string_value"); ASSERT_STREQ("foo", luaL_checkstring(L, -1)); lua_pop(L, 1);

    lua_getfield(L, -1, "vec3_value");
    dmVMath::Vector3* v3 = dmScript::CheckVector3(L, -1);
    ASSERT_NE((void*)0x0, (void*)v3);
    ASSERT_EQ(1.0f, v3->getX());
    ASSERT_EQ(2.0f, v3->getY());
    ASSERT_EQ(3.0f, v3->getZ());
    lua_pop(L, 1);

    lua_getfield(L, -1, "vec4_value");
    dmVMath::Vector4* v4 = dmScript::CheckVector4(L, -1);
    ASSERT_NE((void*)0x0, (void*)v4);
    ASSERT_EQ(1.0f, v4->getX());
    ASSERT_EQ(2.0f, v4->getY());
    ASSERT_EQ(3.0f, v4->getZ());
    ASSERT_EQ(4.0f, v4->getW());
    lua_pop(L, 1);

    lua_getfield(L, -1, "sub_msg_value");
    lua_getfield(L, -1, "uint_value"); ASSERT_EQ(1, luaL_checkint(L, -1)); lua_pop(L, 1);
    lua_pop(L, 1);

    lua_getfield(L, -1, "enum_value"); ASSERT_EQ(TestScript::ENUM_VAL1, luaL_checkint(L, -1)); lua_pop(L, 1);

    lua_getfield(L, -1, "bool_value"); ASSERT_EQ(true, lua_toboolean(L, -1)); lua_pop(L, 1);

    lua_pop(L, 1);

    ASSERT_EQ(top, lua_gettop(L));

    delete g;
}

TEST_F(ScriptDDFTest, RepeatedFieldDDFFromLua)
{
    int top = lua_gettop(L);

    lua_newtable(L);
    lua_newtable(L);
    for (int i=0;i<10;i++)
    {
        lua_newtable(L);
        if (i & 1)
        {
            lua_pushstring(L, "theoptvalue");
            lua_setfield(L, -2, "string_optional");
        }
        lua_pushstring(L, "thereqvalue");
        lua_setfield(L, -2, "string_required");
        lua_rawseti(L, -2, i+1);
    }

    lua_setfield(L, -2, "items");

    char *buf = new char[1024];

    dmScript::CheckDDF(L, TestScript::RepeatedContainer::m_DDFDescriptor, buf, 1024, -1);
    TestScript::RepeatedContainer* msg = (TestScript::RepeatedContainer*) buf;
    ASSERT_EQ(msg->m_Items.m_Count, 10);

    lua_pop(L, 1);
    ASSERT_EQ(top, lua_gettop(L));

    delete[] buf;
}

static dmDDF::Result LoadWithOffsets(const void* source, const dmDDF::Descriptor* descriptor, void** buffer, uint32_t* size)
{
    dmArray<uint8_t> bytes;
    dmDDF::Result result = dmDDF::SaveMessageToArray(source, descriptor, bytes);
    if (result != dmDDF::RESULT_OK)
    {
        return result;
    }

    return dmDDF::LoadMessage(bytes.Begin(), bytes.Size(), descriptor, buffer, dmDDF::OPTION_OFFSET_POINTERS, size);
}

static void CheckMovedRepeatedMessages(const void* source, uint32_t size)
{
    char DM_ALIGNED(16) copy[256];
    ASSERT_GE(size, sizeof(TestScript::RepeatedContainer) + 2 * sizeof(TestScript::RepeatedItem));
    ASSERT_LE(size, sizeof(copy));
    memcpy(copy, source, size);
    const TestScript::RepeatedContainer* msg = (const TestScript::RepeatedContainer*)copy;
    const uintptr_t offset = (uintptr_t)msg->m_Items.m_Data;
    ASSERT_GE(offset, sizeof(*msg));
    ASSERT_LE(offset, size - 2 * sizeof(TestScript::RepeatedItem));

    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(TestScript::RepeatedContainer::m_DDFDescriptor, copy));
    ASSERT_EQ(2u, msg->m_Items.m_Count);
    ASSERT_EQ((uintptr_t)(copy + offset), (uintptr_t)msg->m_Items.m_Data);
    const char* expected[] = { "alpha", "beta" };
    for (uint32_t i = 0; i < 2; ++i)
    {
        const char* value = msg->m_Items.m_Data[i].m_StringRequired;
        ASSERT_GE((uintptr_t)value, (uintptr_t)copy);
        ASSERT_LT((uintptr_t)value, (uintptr_t)(copy + size));
        ASSERT_STREQ(expected[i], value);
    }
}

// Lua encodes the array and each element's strings relative to the original message root.
TEST_F(ScriptDDFTest, MoveRepeatedMessagesFromLua)
{
    char DM_ALIGNED(16) buffer[256];
    memset(buffer, 0, sizeof(buffer));
    ASSERT_EQ(0, luaL_dostring(L, "return {items = {{string_required = 'alpha'}, {string_required = 'beta'}}}"));
    uint32_t size = dmScript::CheckDDF(L, TestScript::RepeatedContainer::m_DDFDescriptor, buffer, sizeof(buffer), -1);
    lua_pop(L, 1);
    CheckMovedRepeatedMessages(buffer, size);
}

// The native loader must replace its temporary array address before the buffer is moved.
TEST_F(ScriptDDFTest, MoveRepeatedMessagesFromLoader)
{
    const dmDDF::Descriptor* descriptor = TestScript::RepeatedContainer::m_DDFDescriptor;
    TestScript::RepeatedItem items[2];
    items[0].m_StringOptional = "";
    items[0].m_StringRequired = "alpha";
    items[1].m_StringOptional = "";
    items[1].m_StringRequired = "beta";
    TestScript::RepeatedContainer source;
    source.m_Items.m_Count = 2;
    source.m_Items.m_Data = items;
    void* buffer = 0;
    uint32_t size = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, LoadWithOffsets(&source, descriptor, &buffer, &size));
    CheckMovedRepeatedMessages(buffer, size);
    dmDDF::FreeMessage(buffer);
}

static void CheckMovedChoices(const void* source, uint32_t size)
{
    char DM_ALIGNED(16) copy[128];
    ASSERT_LE(size, sizeof(copy));
    memcpy(copy, source, size);
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(TestScript::RepeatedChoices::m_DDFDescriptor, copy));
    const TestScript::RepeatedChoices* msg = (const TestScript::RepeatedChoices*)copy;
    ASSERT_EQ(2u, msg->m_Items.m_Count);
    ASSERT_EQ(1u, msg->m_Items[0].m_ValueOneOfIndex);
    ASSERT_EQ(7u, msg->m_Items[0].m_Value.m_Number);
    ASSERT_EQ(300u, msg->m_Items[1].m_ValueOneOfIndex);
    const char* text = msg->m_Items[1].m_Value.m_Text;
    ASSERT_GE((uintptr_t)text, (uintptr_t)copy);
    ASSERT_LE((uintptr_t)text, (uintptr_t)(copy + size - 4));
    ASSERT_STREQ("abc", text);
}

// Each Lua array element must retain its own selected member when the message moves.
TEST_F(ScriptDDFTest, MoveRepeatedChoicesFromLua)
{
    char DM_ALIGNED(16) buffer[128];
    memset(buffer, 0x55, sizeof(buffer));
    ASSERT_EQ(0, luaL_dostring(L, "return {items = {{number = 7}, {text = 'abc'}}}"));
    uint32_t size = dmScript::CheckDDF(L, TestScript::RepeatedChoices::m_DDFDescriptor, buffer, sizeof(buffer), -1);
    lua_pop(L, 1);
    CheckMovedChoices(buffer, size);
}

// Resolving an inactive string member must not overwrite the selected number in the same union.
TEST_F(ScriptDDFTest, MoveRepeatedChoicesFromLoader)
{
    const dmDDF::Descriptor* descriptor = TestScript::RepeatedChoices::m_DDFDescriptor;
    TestScript::MessageChoice items[2];
    items[0].m_ValueOneOfIndex = 1;
    items[0].m_Value.m_Number = 7;
    items[1].m_ValueOneOfIndex = 300;
    items[1].m_Value.m_Text = "abc";
    TestScript::RepeatedChoices source;
    source.m_Items.m_Count = 2;
    source.m_Items.m_Data = items;
    void* buffer = 0;
    uint32_t size = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, LoadWithOffsets(&source, descriptor, &buffer, &size));
    CheckMovedChoices(buffer, size);
    dmDDF::FreeMessage(buffer);
}

static void CheckMovedScores(const void* source, uint32_t size)
{
    char DM_ALIGNED(16) copy[256];
    ASSERT_LE(size, sizeof(copy));
    memcpy(copy, source, size);
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(TestScript::RepeatedScores::m_DDFDescriptor, copy));
    const TestScript::RepeatedScores* msg = (const TestScript::RepeatedScores*)copy;
    ASSERT_EQ(1u, msg->m_Players.m_Count);
    ASSERT_GE((uintptr_t)msg->m_Players.m_Data, (uintptr_t)copy);
    ASSERT_LE((uintptr_t)msg->m_Players.m_Data + sizeof(TestScript::RepeatedScores::Player), (uintptr_t)(copy + size));
    const TestScript::RepeatedScores::Player& player = msg->m_Players[0];
    ASSERT_EQ(2u, player.m_Scores.m_Count);
    ASSERT_GE((uintptr_t)player.m_Scores.m_Data, (uintptr_t)copy);
    ASSERT_LE((uintptr_t)player.m_Scores.m_Data + 2 * sizeof(uint32_t), (uintptr_t)(copy + size));
    ASSERT_EQ(4u, player.m_Scores[0]);
    ASSERT_EQ(9u, player.m_Scores[1]);
    ASSERT_EQ(2u, player.m_Labels.m_Count);
    ASSERT_GE((uintptr_t)player.m_Labels.m_Data, (uintptr_t)copy);
    ASSERT_LE((uintptr_t)player.m_Labels.m_Data + 2 * sizeof(const char*), (uintptr_t)(copy + size));
    const char* expected[] = { "first", "second" };
    for (uint32_t i = 0; i < player.m_Labels.m_Count; ++i)
    {
        const char* label = player.m_Labels[i];
        ASSERT_GE((uintptr_t)label, (uintptr_t)copy);
        ASSERT_LE((uintptr_t)label + strlen(expected[i]) + 1, (uintptr_t)(copy + size));
        ASSERT_STREQ(expected[i], label);
    }
}

// Numeric and string arrays inside a Lua-encoded repeated message must move with the root.
TEST_F(ScriptDDFTest, MoveRepeatedScoresFromLua)
{
    char DM_ALIGNED(16) buffer[256];
    ASSERT_EQ(0, luaL_dostring(L, "return {players = {{scores = {4, 9}, labels = {'first', 'second'}}}}"));
    uint32_t size = dmScript::CheckDDF(L, TestScript::RepeatedScores::m_DDFDescriptor, buffer, sizeof(buffer), -1);
    lua_pop(L, 1);
    CheckMovedScores(buffer, size);
}

// The native loader must store offsets for the inner arrays as well as the outer array.
TEST_F(ScriptDDFTest, MoveRepeatedScoresFromLoader)
{
    uint32_t scores[] = { 4, 9 };
    const char* labels[] = { "first", "second" };
    TestScript::RepeatedScores::Player player;
    player.m_Scores.m_Count = 2;
    player.m_Scores.m_Data = scores;
    player.m_Labels.m_Count = 2;
    player.m_Labels.m_Data = labels;
    TestScript::RepeatedScores source;
    source.m_Players.m_Count = 1;
    source.m_Players.m_Data = &player;
    void* buffer = 0;
    uint32_t size = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, LoadWithOffsets(&source, TestScript::RepeatedScores::m_DDFDescriptor, &buffer, &size));
    CheckMovedScores(buffer, size);
    dmDDF::FreeMessage(buffer);
}

// An empty array contains no child to visit, even if its offset is nonzero.
TEST_F(ScriptDDFTest, ResolveEmptyRepeatedMessages)
{
    const dmDDF::Descriptor* descriptor = TestScript::RepeatedContainer::m_DDFDescriptor;
    char DM_ALIGNED(16) buffer[64];
    memset(buffer, 0, sizeof(buffer));
    ASSERT_EQ(0, luaL_dostring(L, "return {items = {}}"));
    dmScript::CheckDDF(L, descriptor, buffer, sizeof(buffer), -1);
    lua_pop(L, 1);
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(descriptor, buffer));
    const TestScript::RepeatedContainer* msg = (const TestScript::RepeatedContainer*)buffer;
    ASSERT_EQ(0u, msg->m_Items.m_Count);
    ASSERT_EQ((uintptr_t)0, (uintptr_t)msg->m_Items.m_Data);
}

// An empty native array must have a null offset before the move and a null pointer after resolution.
TEST_F(ScriptDDFTest, MoveEmptyRepeatedMessagesFromLoader)
{
    const dmDDF::Descriptor* descriptor = TestScript::RepeatedContainer::m_DDFDescriptor;
    void* buffer = 0;
    uint32_t size = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessage("", 0, descriptor, &buffer, dmDDF::OPTION_OFFSET_POINTERS, &size));
    char DM_ALIGNED(16) copy[64];
    ASSERT_LE(size, sizeof(copy));
    memcpy(copy, buffer, size);
    dmDDF::FreeMessage(buffer);

    const TestScript::RepeatedContainer* msg = (const TestScript::RepeatedContainer*)copy;
    ASSERT_EQ(0u, msg->m_Items.m_Count);
    ASSERT_EQ((uintptr_t)0, (uintptr_t)msg->m_Items.m_Data);
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(descriptor, copy));
    ASSERT_EQ(0u, msg->m_Items.m_Count);
    ASSERT_EQ((uintptr_t)0, (uintptr_t)msg->m_Items.m_Data);
}

TEST_F(ScriptDDFTest, RepeatedFieldDDFToLua)
{
    TestScript::RepeatedContainer* msg = new TestScript::RepeatedContainer;
    TestScript::RepeatedItem* items = new TestScript::RepeatedItem[2];
    msg->m_Items.m_Count = 2;
    msg->m_Items.m_Data = items;

    items[0].m_StringOptional = "opt0";
    items[0].m_StringRequired = "req0";
    items[1].m_StringOptional = 0;
    items[1].m_StringRequired = "req1";

    // first iteration tests with PushDDF with real pointers, second time around with offsets
    dmScript::PushDDF(L, TestScript::RepeatedContainer::m_DDFDescriptor, (const char*) msg, false);
    for (int i=0;i<2;i++)
    {
        lua_getfield(L, -1, "items");
        ASSERT_EQ(false, lua_isnil(L, -1));

        lua_rawgeti(L, -1, 1);
        lua_getfield(L, -1, "string_required");
        ASSERT_EQ(0, strcmp(lua_tostring(L, -1), "req0"));
        lua_pop(L, 1);
        lua_getfield(L, -1, "string_optional");
        ASSERT_EQ(0, strcmp(lua_tostring(L, -1), "opt0"));
        lua_pop(L, 2);

        lua_rawgeti(L, -1, 2);
        lua_getfield(L, -1, "string_required");
        ASSERT_EQ(0, strcmp(lua_tostring(L, -1), "req1"));
        lua_pop(L, 1);
        lua_getfield(L, -1, "string_optional");
        ASSERT_EQ(true, lua_isnil(L, -1) || !strcmp(lua_tostring(L, -1), ""));
        lua_pop(L, 3);

        if (i == 0)
        {
            char* buf = new char[512];
            dmScript::CheckDDF(L, TestScript::RepeatedContainer::m_DDFDescriptor, buf, 512, -1);
            lua_pop(L, 1);
            dmScript::PushDDF(L, TestScript::RepeatedContainer::m_DDFDescriptor, (const char*) buf, true);
            delete[] buf;
        }
    }

    lua_pop(L, 1);


    delete[] items;
    delete msg;
}

TEST_F(ScriptDDFTest, DefaultValueToDDF)
{
     int top = lua_gettop(L);

    lua_newtable(L);

    char* buf = new char[1024];

    uint32_t size = dmScript::CheckDDF(L, TestScript::DefaultValue::m_DDFDescriptor, buf, 1024, -1);
    (void) size;

    TestScript::DefaultValue* msg = (TestScript::DefaultValue*) buf;

    msg->m_StringValue = (const char*) ((uintptr_t) msg->m_StringValue + (uintptr_t) msg);

    ASSERT_EQ(10U, msg->m_UintValue);
    ASSERT_STREQ("test", msg->m_StringValue);
    ASSERT_EQ(0.0f, msg->m_QuatValue.getX());
    ASSERT_EQ(0.0f, msg->m_QuatValue.getY());
    ASSERT_EQ(0.0f, msg->m_QuatValue.getZ());
    ASSERT_EQ(1.0f, msg->m_QuatValue.getW());
    ASSERT_EQ(1, msg->m_EnumValue);
    ASSERT_EQ(true, msg->m_BoolValue);

    delete[] buf;

    lua_pop(L, 1);

    ASSERT_EQ(top, lua_gettop(L));
}

TEST_F(ScriptDDFTest, OptionalNoDefaultValueToDDF)
{
    int top = lua_gettop(L);

    lua_newtable(L);

    char* buf = new char[1024];

    uint32_t size = dmScript::CheckDDF(L, TestScript::OptionalNoDefaultValue::m_DDFDescriptor, buf, 1024, -1);
    (void) size;

    TestScript::OptionalNoDefaultValue* msg = (TestScript::OptionalNoDefaultValue*) buf;

    msg->m_StringValue = (const char*) ((uintptr_t) msg->m_StringValue + (uintptr_t) msg);

    ASSERT_EQ(0U, msg->m_UintValue);
    ASSERT_STREQ("", msg->m_StringValue);
    ASSERT_EQ(0, msg->m_EnumValue);

    delete[] buf;

    lua_pop(L, 1);

    ASSERT_EQ(top, lua_gettop(L));
}

// An omitted table must encode the same scalar, string and nested defaults as an explicit empty table.
TEST_F(ScriptDDFTest, OmittedTableDefaults)
{
    const dmDDF::Descriptor* descriptors[] = {
        TestScript::DefaultValue::m_DDFDescriptor,
        TestScript::OptionalNoDefaultValue::m_DDFDescriptor
    };
    char DM_ALIGNED(16) expected[128];
    char DM_ALIGNED(16) actual[128];
    int top = lua_gettop(L);
    lua_newtable(L);

    for (uint32_t i = 0; i < sizeof(descriptors) / sizeof(descriptors[0]); ++i)
    {
        memset(expected, 0xcc, sizeof(expected));
        memset(actual, 0xcc, sizeof(actual));
        uint32_t expected_size = dmScript::CheckDDF(L, descriptors[i], expected, sizeof(expected), -1);
        uint32_t actual_size = dmScript::CheckDDFDefaults(L, descriptors[i], actual, sizeof(actual));
        ASSERT_EQ(expected_size, actual_size);
        ASSERT_EQ(0, memcmp(expected, actual, expected_size));
    }

    lua_pop(L, 1);
    ASSERT_EQ(top, lua_gettop(L));
}

static void CheckOmittedChildDefaults(lua_State* L, char* buffer, uint32_t size)
{
    const dmDDF::Descriptor* descriptor = TestScript::NestedDefaults::m_DDFDescriptor;
    const TestScript::NestedDefaults* message = (const TestScript::NestedDefaults*)buffer;
    const uint8_t empty[sizeof(message->m_Child.m_Empty)] = {};
    ASSERT_EQ(0, memcmp(empty, &message->m_Child.m_Empty, sizeof(empty)));
    ASSERT_EQ(0u, message->m_Child.m_Flag);
    ASSERT_EQ((void*)0, message->m_Child.m_Pointer);
    ASSERT_EQ(0u, message->m_Child.m_Values.m_Count);
    ASSERT_EQ((uintptr_t)0, (uintptr_t)message->m_Child.m_Values.m_Data);
    ASSERT_GE((uintptr_t)message->m_Child.m_Name, sizeof(*message));
    ASSERT_LT((uintptr_t)message->m_Child.m_Name, size);
    ASSERT_GE((uintptr_t)message->m_Child.m_Leaf.m_Title, sizeof(*message));
    ASSERT_LT((uintptr_t)message->m_Child.m_Leaf.m_Title, size);

    dmScript::PushDDF(L, descriptor, buffer, true);
    lua_getfield(L, -1, "child");
    ASSERT_TRUE(lua_istable(L, -1));
    lua_getfield(L, -1, "pointer");
    ASSERT_TRUE(lua_isnil(L, -1));
    lua_pop(L, 3);

    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(descriptor, buffer));
    ASSERT_EQ((void*)0, message->m_Child.m_Pointer);
    ASSERT_STREQ("", message->m_Child.m_Name);
    ASSERT_STREQ("abc", message->m_Child.m_Leaf.m_Title);
}

// An omitted payload must initialize inline defaults and leave the nested pointer absent.
TEST_F(ScriptDDFTest, OmittedChildDefaults)
{
    char DM_ALIGNED(16) buffer[128];
    memset(buffer, 0x55, sizeof(buffer));
    uint32_t size = dmScript::CheckDDFDefaults(L, TestScript::NestedDefaults::m_DDFDescriptor, buffer, sizeof(buffer));
    CheckOmittedChildDefaults(L, buffer, size);
}

// An explicit empty Lua table must supply the same values in nonzero storage.
TEST_F(ScriptDDFTest, EmptyTableChildDefaults)
{
    char DM_ALIGNED(16) buffer[128];
    memset(buffer, 0x55, sizeof(buffer));
    lua_newtable(L);
    uint32_t size = dmScript::CheckDDF(L, TestScript::NestedDefaults::m_DDFDescriptor, buffer, sizeof(buffer), -1);
    lua_pop(L, 1);
    CheckOmittedChildDefaults(L, buffer, size);
}

// An omitted forward-declared child must decode as absent without reading the pointer slot as a message.
TEST_F(ScriptDDFTest, OmittedPointerChildToLua)
{
    const dmDDF::Descriptor* descriptor = TestScript::PointerDefaultEnvelope::m_DDFDescriptor;
    char DM_ALIGNED(16) buffer[128];
    memset(buffer, 0x55, sizeof(buffer));
    ASSERT_EQ(0, luaL_dostring(L, "return {id = 65}"));
    dmScript::CheckDDF(L, descriptor, buffer, sizeof(buffer), -1);
    lua_pop(L, 1);

    dmScript::PushDDF(L, descriptor, buffer, true);
    lua_getfield(L, -1, "id");
    ASSERT_EQ(65, lua_tointeger(L, -1));
    lua_pop(L, 1);
    lua_getfield(L, -1, "child");
    ASSERT_TRUE(lua_isnil(L, -1));
    lua_pop(L, 2);

    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(descriptor, buffer));
    dmScript::PushDDF(L, descriptor, buffer, false);
    lua_getfield(L, -1, "child");
    ASSERT_TRUE(lua_isnil(L, -1));
    lua_pop(L, 2);
}

// Native loading must leave an omitted forward-declared child absent after relocation.
TEST_F(ScriptDDFTest, NativeOmittedPointerChild)
{
    const uint8_t encoded[] = { 0x08, 0x41 };
    const dmDDF::Descriptor* descriptor = TestScript::PointerDefaultEnvelope::m_DDFDescriptor;
    void* loaded = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessage(encoded, sizeof(encoded), descriptor, &loaded));
    const TestScript::PointerDefaultEnvelope* message = (const TestScript::PointerDefaultEnvelope*)loaded;
    ASSERT_EQ((void*)0, message->m_Child);
    dmDDF::FreeMessage(loaded);

    uint32_t size = 0;
    loaded = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessage(encoded, sizeof(encoded), descriptor, &loaded,
                                                   dmDDF::OPTION_OFFSET_POINTERS, &size));
    ASSERT_LE(size, 128u);
    char DM_ALIGNED(16) moved[128];
    memcpy(moved, loaded, size);
    dmDDF::FreeMessage(loaded);
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(descriptor, moved));
    message = (const TestScript::PointerDefaultEnvelope*)moved;
    ASSERT_EQ(65u, message->m_Id);
    ASSERT_EQ((void*)0, message->m_Child);
}

// A supplied forward-declared child must decode through its stored offset and resolved pointer.
TEST_F(ScriptDDFTest, SuppliedPointerChildToLua)
{
    const dmDDF::Descriptor* descriptor = TestScript::PointerDefaultEnvelope::m_DDFDescriptor;
    char DM_ALIGNED(16) buffer[128];
    memset(buffer, 0x55, sizeof(buffer));
    ASSERT_EQ(0, luaL_dostring(L, "return {id = 65, child = {title = 'xyz'}}"));
    dmScript::CheckDDF(L, descriptor, buffer, sizeof(buffer), -1);
    lua_pop(L, 1);

    dmScript::PushDDF(L, descriptor, buffer, true);
    lua_getfield(L, -1, "child");
    lua_getfield(L, -1, "title");
    ASSERT_STREQ("xyz", lua_tostring(L, -1));
    lua_pop(L, 3);

    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(descriptor, buffer));
    dmScript::PushDDF(L, descriptor, buffer, false);
    lua_getfield(L, -1, "child");
    lua_getfield(L, -1, "title");
    ASSERT_STREQ("xyz", lua_tostring(L, -1));
    lua_pop(L, 3);
}

static int CheckEmptyRequiredGrandchild(lua_State* L)
{
    char* buffer = (char*)lua_touserdata(L, 1);
    if (luaL_dostring(L, "return {child = {}}"))
    {
        return lua_error(L);
    }

    dmScript::CheckDDF(L, TestScript::RequiredGrandchildDefaults::m_DDFDescriptor, buffer, 128, -1);
    return 0;
}

// An omitted optional child must initialize a required inline grandchild's default.
// Supplying the child still requires its grandchild field.
TEST_F(ScriptDDFTest, OmittedRequiredGrandchildDefault)
{
    const dmDDF::Descriptor* descriptor = TestScript::RequiredGrandchildDefaults::m_DDFDescriptor;
    char DM_ALIGNED(16) buffer[128];
    memset(buffer, 0x55, sizeof(buffer));
    uint32_t size = dmScript::CheckDDFDefaults(L, descriptor, buffer, sizeof(buffer));
    ASSERT_GT(size, descriptor->m_Size);
    const TestScript::RequiredGrandchildDefaults* message = (const TestScript::RequiredGrandchildDefaults*)buffer;
    ASSERT_GE((uintptr_t)message->m_Child.m_Leaf.m_Title, descriptor->m_Size);
    ASSERT_LT((uintptr_t)message->m_Child.m_Leaf.m_Title, size);
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(descriptor, buffer));
    ASSERT_STREQ("abc", message->m_Child.m_Leaf.m_Title);

    ASSERT_NE(0, lua_cpcall(L, CheckEmptyRequiredGrandchild, buffer));
    ASSERT_TRUE(strstr(lua_tostring(L, -1), "Field leaf not specified in table") != 0);
    lua_pop(L, 1);
}

// A string default in an omitted submessage must decode relative to the root message.
TEST_F(ScriptDDFTest, NestedStringDefaultToLua)
{
    const dmDDF::Descriptor* descriptor = TestScript::DefaultValue::m_DDFDescriptor;
    char DM_ALIGNED(16) buffer[128];
    memset(buffer, 0, sizeof(buffer));
    dmScript::CheckDDFDefaults(L, descriptor, buffer, sizeof(buffer));
    dmScript::PushDDF(L, descriptor, buffer, true);
    lua_getfield(L, -1, "nested");
    lua_getfield(L, -1, "string_value");
    ASSERT_STREQ("nested default", lua_tostring(L, -1));
    lua_pop(L, 3);
}

// Native receivers must resolve an omitted submessage's string default from the root of the message.
TEST_F(ScriptDDFTest, ResolveNestedStringDefault)
{
    const dmDDF::Descriptor* descriptor = TestScript::DefaultValue::m_DDFDescriptor;
    char DM_ALIGNED(16) buffer[128];
    memset(buffer, 0, sizeof(buffer));
    dmScript::CheckDDFDefaults(L, descriptor, buffer, sizeof(buffer));
    const TestScript::DefaultValue* message = (const TestScript::DefaultValue*)buffer;
    const uintptr_t string_offset = (uintptr_t)message->m_Nested.m_StringValue;

    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(descriptor, buffer));
    ASSERT_EQ((uintptr_t)buffer + string_offset, (uintptr_t)message->m_Nested.m_StringValue);
    ASSERT_STREQ("nested default", message->m_Nested.m_StringValue);
}

// Lua and native receivers must resolve a repeated string array in a non-leading child from the message root.
TEST_F(ScriptDDFTest, NestedRepeatedStrings)
{
    const dmDDF::Descriptor* descriptor = TestScript::NestedStrings::m_DDFDescriptor;
    char DM_ALIGNED(16) buffer[128];
    memset(buffer, 0, sizeof(buffer));
    ASSERT_EQ(0, luaL_dostring(L, "return {id = 1, child = {names = {'alpha', 'beta'}}}"));
    dmScript::CheckDDF(L, descriptor, buffer, sizeof(buffer), -1);
    lua_pop(L, 1);

    dmScript::PushDDF(L, descriptor, buffer, true);
    lua_getfield(L, -1, "child");
    lua_getfield(L, -1, "names");
    ASSERT_EQ(2u, lua_objlen(L, -1));
    lua_rawgeti(L, -1, 1);
    lua_rawgeti(L, -2, 2);
    ASSERT_STREQ("alpha", lua_tostring(L, -2));
    ASSERT_STREQ("beta", lua_tostring(L, -1));
    lua_pop(L, 5);

    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(descriptor, buffer));
    const TestScript::NestedStrings* message = (const TestScript::NestedStrings*)buffer;
    ASSERT_EQ(2u, message->m_Child.m_Names.m_Count);
    ASSERT_STREQ("alpha", message->m_Child.m_Names.m_Data[0]);
    ASSERT_STREQ("beta", message->m_Child.m_Names.m_Data[1]);
}

// The native writer and reader must preserve the full field number of a oneof member above 255.
TEST_F(ScriptDDFTest, CopyOneOf)
{
    TestScript::MessageChoice source;
    source.m_ValueOneOfIndex = 300;
    source.m_Value.m_Text = "abc";
    void* copy = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::CopyMessage(&source, TestScript::MessageChoice::m_DDFDescriptor, &copy));
    const TestScript::MessageChoice* message = (const TestScript::MessageChoice*)copy;
    EXPECT_EQ(300u, message->m_ValueOneOfIndex);
    EXPECT_STREQ("abc", message->m_Value.m_Text);
    dmDDF::FreeMessage(copy);
}

// Lua must see only the selected alternative, including when a nested oneof is omitted in reused storage.
TEST_F(ScriptDDFTest, NestedOneOfToLua)
{
    const dmDDF::Descriptor* descriptor = TestScript::ChoiceContainer::m_DDFDescriptor;
    char DM_ALIGNED(16) buffer[128];
    memset(buffer, 0x55, sizeof(buffer));
    ASSERT_EQ(0, luaL_dostring(L, "return {choice = {text = 'abc'}}"));
    dmScript::CheckDDF(L, descriptor, buffer, sizeof(buffer), -1);
    lua_pop(L, 1);

    dmScript::PushDDF(L, descriptor, buffer, true);
    lua_getfield(L, -1, "choice");
    lua_getfield(L, -1, "text");
    ASSERT_STREQ("abc", lua_tostring(L, -1));
    lua_pop(L, 1);
    lua_getfield(L, -1, "number");
    ASSERT_TRUE(lua_isnil(L, -1));
    lua_pop(L, 1);
    lua_getfield(L, -1, "child");
    ASSERT_TRUE(lua_isnil(L, -1));
    lua_pop(L, 3);

    ASSERT_EQ(descriptor->m_Size, dmScript::CheckDDFDefaults(L, descriptor, buffer, sizeof(buffer)));
    const TestScript::ChoiceContainer* message = (const TestScript::ChoiceContainer*)buffer;
    ASSERT_EQ(0u, message->m_Choice.m_ValueOneOfIndex);
    dmScript::PushDDF(L, descriptor, buffer, true);
    lua_getfield(L, -1, "choice");
    lua_pushnil(L);
    ASSERT_EQ(0, lua_next(L, -2));
    lua_pop(L, 2);
}

struct LuaDDFBufferOverflowParam
{
    char*    m_Buf;
    uint32_t m_BufferSize;
};

struct PointerChoiceEncodeParam
{
    char*    m_Buffer;
    uint32_t m_Capacity;
};

static int EncodePointerChoice(lua_State* L)
{
    PointerChoiceEncodeParam* param = (PointerChoiceEncodeParam*)lua_touserdata(L, 1);
    if (luaL_dostring(L, "return {entries = {{key = 'hello', value = {number = 7}}}}"))
    {
        return lua_error(L);
    }
    dmScript::CheckDDF(L, TestScript::PointerChoiceContainer::m_DDFDescriptor, param->m_Buffer, param->m_Capacity, -1);
    return 0;
}

// A forward-declared oneof child must fit inside the supplied buffer without overwriting its key.
TEST_F(ScriptDDFTest, PointerChoiceStaysWithinCapacity)
{
    char DM_ALIGNED(16) buffer[128];
    memset(buffer, 0x55, sizeof(buffer));
    PointerChoiceEncodeParam param = { buffer, 39 };
    ASSERT_NE(0, lua_cpcall(L, EncodePointerChoice, &param));
    lua_pop(L, 1);
    ASSERT_EQ(0x55, (uint8_t)buffer[39]);

    param.m_Capacity = sizeof(buffer);
    ASSERT_EQ(0, lua_cpcall(L, EncodePointerChoice, &param));
    const TestScript::PointerChoiceContainer* message = (const TestScript::PointerChoiceContainer*)buffer;
    ASSERT_EQ(1u, message->m_Entries.m_Count);
    const TestScript::PointerEntry* entry = (const TestScript::PointerEntry*)(buffer + (uintptr_t)message->m_Entries.m_Data);
    ASSERT_STREQ("hello", buffer + (uintptr_t)entry->m_Key);
    const TestScript::PointerChoice* choice = (const TestScript::PointerChoice*)(buffer + (uintptr_t)entry->m_Value);
    ASSERT_EQ(1u, choice->m_KindOneOfIndex);
    ASSERT_EQ(7u, choice->m_Kind.m_Number);

    dmScript::PushDDF(L, TestScript::PointerChoiceContainer::m_DDFDescriptor, buffer, true);
    lua_getfield(L, -1, "entries");
    lua_rawgeti(L, -1, 1);
    lua_getfield(L, -1, "value");
    lua_getfield(L, -1, "number");
    ASSERT_EQ(7, lua_tointeger(L, -1));
    lua_pop(L, 5);
}

// A singular pointer-backed child must decode before and after offset resolution.
TEST_F(ScriptDDFTest, PointerChoiceDecodeAfterResolve)
{
    const dmDDF::Descriptor* descriptor = TestScript::PointerEntry::m_DDFDescriptor;
    char DM_ALIGNED(16) buffer[128];
    memset(buffer, 0x55, sizeof(buffer));
    ASSERT_EQ(0, luaL_dostring(L, "return {key = 'hello', value = {number = 7}}"));
    dmScript::CheckDDF(L, descriptor, buffer, sizeof(buffer), -1);
    lua_pop(L, 1);

    dmScript::PushDDF(L, descriptor, buffer, true);
    lua_getfield(L, -1, "value");
    lua_getfield(L, -1, "number");
    ASSERT_EQ(7, lua_tointeger(L, -1));
    lua_pop(L, 3);

    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(descriptor, buffer));
    dmScript::PushDDF(L, descriptor, buffer, false);
    lua_getfield(L, -1, "value");
    lua_getfield(L, -1, "number");
    ASSERT_EQ(7, lua_tointeger(L, -1));
    lua_pop(L, 3);
}

// Moving an offset-loaded message must preserve both a selected pointer child and an absent one.
TEST_F(ScriptDDFTest, NativePointerChoiceDecodeAfterMove)
{
    const uint8_t encoded[] = { 0x0a, 0x05, 'h', 'e', 'l', 'l', 'o', 0x12, 0x02, 0x08, 0x07 };
    const dmDDF::Descriptor* descriptor = TestScript::PointerEntry::m_DDFDescriptor;
    void* loaded = 0;
    uint32_t size = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessage(encoded, sizeof(encoded), descriptor, &loaded,
                                                   dmDDF::OPTION_OFFSET_POINTERS, &size));
    ASSERT_LE(size, 128u);
    const TestScript::PointerEntry* entry = (const TestScript::PointerEntry*)loaded;
    const uintptr_t child_offset = (uintptr_t)entry->m_Value;
    char DM_ALIGNED(16) moved[128];
    memcpy(moved, loaded, size);
    dmDDF::FreeMessage(loaded);
    ASSERT_GE(child_offset, descriptor->m_Size);
    ASSERT_LT(child_offset, size);

    dmScript::PushDDF(L, descriptor, moved, true);
    lua_getfield(L, -1, "value");
    lua_getfield(L, -1, "number");
    ASSERT_EQ(7, lua_tointeger(L, -1));
    lua_pop(L, 3);

    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(descriptor, moved));
    entry = (const TestScript::PointerEntry*)moved;
    ASSERT_STREQ("hello", entry->m_Key);
    ASSERT_EQ((uintptr_t)(moved + child_offset), (uintptr_t)entry->m_Value);
    ASSERT_EQ(1u, entry->m_Value->m_KindOneOfIndex);
    ASSERT_EQ(7u, entry->m_Value->m_Kind.m_Number);

    const uint8_t without_child[] = { 0x0a, 0x01, 'A' };
    loaded = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::LoadMessage(without_child, sizeof(without_child), descriptor, &loaded,
                                                   dmDDF::OPTION_OFFSET_POINTERS, &size));
    ASSERT_LE(size, 128u);
    memcpy(moved, loaded, size);
    dmDDF::FreeMessage(loaded);
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(descriptor, moved));
    entry = (const TestScript::PointerEntry*)moved;
    ASSERT_STREQ("A", entry->m_Key);
    ASSERT_EQ((void*)0, entry->m_Value);
}

// Reusing a buffer must clear a oneof nested below two omitted optional messages.
TEST_F(ScriptDDFTest, ClearDeepOmittedChoice)
{
    const dmDDF::Descriptor* descriptor = TestScript::ChoiceEnvelope::m_DDFDescriptor;
    char DM_ALIGNED(16) buffer[128];
    memset(buffer, 0x55, sizeof(buffer));
    ASSERT_EQ(0, luaL_dostring(L, "return {content = {container = {choice = {number = 7}}}}"));
    dmScript::CheckDDF(L, descriptor, buffer, sizeof(buffer), -1);
    lua_pop(L, 1);
    TestScript::ChoiceEnvelope* message = (TestScript::ChoiceEnvelope*)buffer;
    ASSERT_EQ(1u, message->m_Content.m_Container.m_Choice.m_ValueOneOfIndex);
    dmScript::CheckDDFDefaults(L, descriptor, buffer, sizeof(buffer));
    ASSERT_EQ(0u, message->m_Content.m_Container.m_Choice.m_ValueOneOfIndex);
}

static int ProtectedLuaDDFBufferOverflow(lua_State *L)
{
    LuaDDFBufferOverflowParam* p = (LuaDDFBufferOverflowParam*) lua_touserdata(L, 1);

    lua_newtable(L);
    lua_pushinteger(L, 100);
    lua_setfield(L, -2, "uint_value");

    lua_pushstring(L, "string_value");
    lua_setfield(L, -2, "string_value");

    uint32_t buffer_size = dmScript::CheckDDF(L, TestScript::LuaDDFBufferOverflow::m_DDFDescriptor, p->m_Buf, p->m_BufferSize, -1);
    assert(buffer_size == sizeof(TestScript::LuaDDFBufferOverflow) + strlen("string_value") + 1);
    return 0;
}

TEST_F(ScriptDDFTest, LuaDDFBufferOverflowToDDF)
{
    int top = lua_gettop(L);

    uint32_t expected_size = sizeof(TestScript::LuaDDFBufferOverflow) + strlen("string_value") + 1;

    for (uint32_t i = 0; i < 512; ++i)
    {
        char* buf = new char[i];

        LuaDDFBufferOverflowParam p;
        p.m_Buf = buf;
        p.m_BufferSize = i;

        int ret = lua_cpcall(L, &ProtectedLuaDDFBufferOverflow, &p);
        if (i >= expected_size)
            ASSERT_EQ(0, ret);
        else
        {
            ASSERT_NE(0, ret);
            lua_pop(L, 1);
        }

        delete[] buf;
    }

    ASSERT_EQ(top, lua_gettop(L));
}

TEST_F(ScriptDDFTest, Uint64ToDDF)
{
    int top = lua_gettop(L);

    struct Test
    {
        uint32_t m_Size;
        char* m_Buffer;
        static void CheckDDF(lua_State* L, Test* test)
        {
            test->m_Size = dmScript::CheckDDF(L, TestScript::Uint64Msg::m_DDFDescriptor, test->m_Buffer, sizeof(TestScript::Uint64Msg), -1);
        }

        static int TestString(lua_State* L)
        {
            Test* test = static_cast<Test*>(lua_touserdata(L, 1));
            lua_newtable(L);
            lua_pushstring(L, "test");
            lua_setfield(L, -2, "uint64_value");
            CheckDDF(L, test);
            return 0;
        }
        static int TestNumber(lua_State* L)
        {
            Test* test = static_cast<Test*>(lua_touserdata(L, 1));
            lua_newtable(L);
            lua_pushnumber(L, 1);
            lua_setfield(L, -2, "uint64_value");
            CheckDDF(L, test);
            return 0;
        }
        static int TestHash(lua_State* L)
        {
            Test* test = static_cast<Test*>(lua_touserdata(L, 1));
            lua_newtable(L);
            dmScript::PushHash(L, (dmhash_t)1);
            lua_setfield(L, -2, "uint64_value");
            CheckDDF(L, test);
            return 0;
        }
    };

    Test test;
    test.m_Size = 0;
    test.m_Buffer = new char[sizeof(TestScript::Uint64Msg)];

    int res = lua_cpcall(L, Test::TestString, &test);
    ASSERT_NE(0, res);
    ASSERT_TRUE((bool) lua_isstring(L, -1));
    lua_pop(L, 1);

    res = lua_cpcall(L, Test::TestNumber, &test);
    ASSERT_NE(0, res);
    ASSERT_TRUE((bool) lua_isstring(L, -1));
    lua_pop(L, 1);

    res = lua_cpcall(L, Test::TestHash, &test);
    ASSERT_EQ(0, res);
    ASSERT_EQ(sizeof(TestScript::Uint64Msg), test.m_Size);

    ASSERT_EQ(top, lua_gettop(L));

    delete[] test.m_Buffer;
}

extern "C" void dmExportedSymbols();

int main(int argc, char **argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
