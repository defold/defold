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

#include "test_ddf.h"

#include "ddf/ddf_struct.h"

static dmStructDDF::Struct::FieldsEntry* FindEntry(dmStructDDF::Struct* message, const char* key)
{
    for (uint32_t i = 0; i < message->m_Fields.m_Count; ++i)
    {
        if (strcmp(message->m_Fields[i].m_Key, key) == 0)
            return &message->m_Fields[i];
    }

    return 0;
}

void TestStructSimple(const char* msg, uint32_t msg_size)
{
    // Load
    dmStructDDF::Struct* message;
    dmDDF::Result e = dmDDF::LoadMessage((void*) msg, msg_size, &dmStructDDF_Struct_DESCRIPTOR, (void**)&message);
    ASSERT_EQ(dmDDF::RESULT_OK, e);

    dmStructDDF::Struct::FieldsEntry* hello = FindEntry(message, "hello");
    ASSERT_STREQ("world", hello->m_Value->m_Kind.m_String);

    dmStructDDF::Struct::FieldsEntry* number = FindEntry(message, "number");
    ASSERT_NEAR(1337.0, number->m_Value->m_Kind.m_Number, 0.001);

    dmStructDDF::Struct::FieldsEntry* boolean = FindEntry(message, "boolean");
    ASSERT_TRUE(boolean->m_Value->m_Kind.m_Bool);

    dmStructDDF::Struct::FieldsEntry* nothing = FindEntry(message, "nothing");
    ASSERT_EQ(dmStructDDF::NULL_VALUE, nothing->m_Value->m_Kind.m_Null);

    // Save
    std::string save_str;
    e = DDFSaveToString(message, &dmStructDDF_Struct_DESCRIPTOR, save_str);
    ASSERT_EQ(dmDDF::RESULT_OK, e);

    dmStructDDF::Struct* saved_message;
    e = dmDDF::LoadMessage((void*) save_str.c_str(), save_str.size(), &dmStructDDF_Struct_DESCRIPTOR, (void**)&saved_message);
    ASSERT_EQ(dmDDF::RESULT_OK, e);

    dmStructDDF::Struct::FieldsEntry* hello2 = FindEntry(saved_message, "hello");
    ASSERT_STREQ("world", hello2->m_Value->m_Kind.m_String);

    dmStructDDF::Struct::FieldsEntry* number2 = FindEntry(saved_message, "number");
    ASSERT_NEAR(1337.0, number2->m_Value->m_Kind.m_Number, 0.001);

    dmStructDDF::Struct::FieldsEntry* boolean2 = FindEntry(saved_message, "boolean");
    ASSERT_TRUE(boolean2->m_Value->m_Kind.m_Bool);

    dmStructDDF::Struct::FieldsEntry* nothing2 = FindEntry(saved_message, "nothing");
    ASSERT_EQ(dmStructDDF::NULL_VALUE, nothing2->m_Value->m_Kind.m_Null);

    dmDDF::FreeMessage(message);
    dmDDF::FreeMessage(saved_message);
}

void TestStructNested(const char* msg, uint32_t msg_size)
{
    // Load
    dmStructDDF::Struct* message;
    dmDDF::Result e = dmDDF::LoadMessage((void*) msg, msg_size, &dmStructDDF_Struct_DESCRIPTOR, (void**)&message);
    ASSERT_EQ(dmDDF::RESULT_OK, e);

    dmStructDDF::Struct::FieldsEntry* user = FindEntry(message, "user");

    dmStructDDF::Struct::FieldsEntry* field_id = FindEntry(&user->m_Value->m_Kind.m_Struct, "id");
    ASSERT_NEAR(123.0, field_id->m_Value->m_Kind.m_Number, 0.001);

    dmStructDDF::Struct::FieldsEntry* field_name = FindEntry(&user->m_Value->m_Kind.m_Struct, "name");
    ASSERT_STREQ("Mr.X", field_name->m_Value->m_Kind.m_String);

    // Save
    std::string save_str;
    e = DDFSaveToString(message, &dmStructDDF_Struct_DESCRIPTOR, save_str);
    ASSERT_EQ(dmDDF::RESULT_OK, e);

    dmStructDDF::Struct* saved_message;
    e = dmDDF::LoadMessage((void*) save_str.c_str(), save_str.size(), &dmStructDDF_Struct_DESCRIPTOR, (void**)&saved_message);
    ASSERT_EQ(dmDDF::RESULT_OK, e);

    dmStructDDF::Struct::FieldsEntry* user2 = FindEntry(saved_message, "user");

    dmStructDDF::Struct::FieldsEntry* field_id_2 = FindEntry(&user2->m_Value->m_Kind.m_Struct, "id");
    ASSERT_NEAR(123.0, field_id_2->m_Value->m_Kind.m_Number, 0.001);

    dmStructDDF::Struct::FieldsEntry* field_name_2 = FindEntry(&user2->m_Value->m_Kind.m_Struct, "name");
    ASSERT_STREQ("Mr.X", field_name_2->m_Value->m_Kind.m_String);

    // A pointer-backed map value must remain valid after moving an offset-loaded message.
    dmStructDDF::Struct* offset_message = 0;
    uint32_t loaded_size = 0;
    e = dmDDF::LoadMessage(msg, msg_size, &dmStructDDF_Struct_DESCRIPTOR,
                           (void**)&offset_message, dmDDF::OPTION_OFFSET_POINTERS, &loaded_size);
    ASSERT_EQ(dmDDF::RESULT_OK, e);
    ASSERT_LE(loaded_size, 1024u);
    char DM_ALIGNED(16) moved[1024];
    const dmStructDDF::Struct::FieldsEntry* offset_entries =
        (const dmStructDDF::Struct::FieldsEntry*)((char*)offset_message + (uintptr_t)offset_message->m_Fields.m_Data);
    ASSERT_EQ(1u, offset_message->m_Fields.m_Count);
    ASSERT_LT((uintptr_t)offset_entries[0].m_Value, loaded_size);
    memcpy(moved, offset_message, loaded_size);
    dmDDF::FreeMessage(offset_message);
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::ResolvePointers(&dmStructDDF_Struct_DESCRIPTOR, moved));
    dmStructDDF::Struct::FieldsEntry* moved_user = FindEntry((dmStructDDF::Struct*)moved, "user");
    ASSERT_NE((void*)0, moved_user);
    dmStructDDF::Struct::FieldsEntry* moved_id = FindEntry(&moved_user->m_Value->m_Kind.m_Struct, "id");
    ASSERT_NE((void*)0, moved_id);
    ASSERT_NEAR(123.0, moved_id->m_Value->m_Kind.m_Number, 0.001);
    dmStructDDF::Struct::FieldsEntry* moved_name = FindEntry(&moved_user->m_Value->m_Kind.m_Struct, "name");
    ASSERT_NE((void*)0, moved_name);
    ASSERT_STREQ("Mr.X", moved_name->m_Value->m_Kind.m_String);

    dmDDF::FreeMessage(message);
    dmDDF::FreeMessage(saved_message);
}

void TestStructList(const char* msg, uint32_t msg_size)
{
    // Load
    dmStructDDF::Struct* message;
    dmDDF::Result e = dmDDF::LoadMessage((void*) msg, msg_size, &dmStructDDF_Struct_DESCRIPTOR, (void**)&message);
    ASSERT_EQ(dmDDF::RESULT_OK, e);

    dmStructDDF::Struct::FieldsEntry* values = FindEntry(message, "values");
    dmStructDDF::ListValue* list = values->m_Value->m_Kind.m_List;

    ASSERT_EQ(3, list->m_Values.m_Count);
    ASSERT_NEAR(1.0, list->m_Values[0].m_Kind.m_Number, 0.001);
    ASSERT_STREQ("two", list->m_Values[1].m_Kind.m_String);
    ASSERT_FALSE(list->m_Values[2].m_Kind.m_Bool);

    // Save
    std::string save_str;
    e = DDFSaveToString(message, &dmStructDDF_Struct_DESCRIPTOR, save_str);
    ASSERT_EQ(dmDDF::RESULT_OK, e);

    dmStructDDF::Struct* saved_message;
    e = dmDDF::LoadMessage((void*) save_str.c_str(), save_str.size(), &dmStructDDF_Struct_DESCRIPTOR, (void**)&saved_message);
    ASSERT_EQ(dmDDF::RESULT_OK, e);

    dmStructDDF::Struct::FieldsEntry* values2 = FindEntry(saved_message, "values");
    dmStructDDF::ListValue* list2 = values2->m_Value->m_Kind.m_List;

    ASSERT_EQ(3, list2->m_Values.m_Count);
    ASSERT_NEAR(1.0, list2->m_Values[0].m_Kind.m_Number, 0.001);
    ASSERT_STREQ("two", list2->m_Values[1].m_Kind.m_String);
    ASSERT_FALSE(list2->m_Values[2].m_Kind.m_Bool);

    dmDDF::FreeMessage(saved_message);
    dmDDF::FreeMessage(message);
}

void TestStructJSON(const char* msg, uint32_t msg_size)
{
    // Load
    dmStructDDF::Struct* message;
    dmDDF::Result e = dmDDF::LoadMessage((void*) msg, msg_size, &dmStructDDF_Struct_DESCRIPTOR, (void**)&message);
    ASSERT_EQ(dmDDF::RESULT_OK, e);

    dmStructDDF::Struct::FieldsEntry* name = FindEntry(message, "name");
    ASSERT_STREQ("engine", name->m_Value->m_Kind.m_String);

    dmStructDDF::Struct::FieldsEntry* version = FindEntry(message, "version");
    ASSERT_NEAR(3.0, version->m_Value->m_Kind.m_Number, 0.001);

    dmStructDDF::Struct::FieldsEntry* features = FindEntry(message, "features");
    ASSERT_EQ(2, features->m_Value->m_Kind.m_List->m_Values.m_Count);

    dmStructDDF::Struct::FieldsEntry* config = FindEntry(message, "config");
    ASSERT_TRUE(config->m_Value->m_Kind.m_Struct.m_Fields[0].m_Value->m_Kind.m_Bool);

    dmStructDDF::Struct::FieldsEntry* debug = FindEntry(&config->m_Value->m_Kind.m_Struct, "debug");
    ASSERT_TRUE(debug->m_Value->m_Kind.m_Bool);

    // Save
    std::string save_str;
    e = DDFSaveToString(message, &dmStructDDF_Struct_DESCRIPTOR, save_str);
    ASSERT_EQ(dmDDF::RESULT_OK, e);

    dmStructDDF::Struct* saved_message;
    e = dmDDF::LoadMessage((void*) save_str.c_str(), save_str.size(), &dmStructDDF_Struct_DESCRIPTOR, (void**)&saved_message);
    ASSERT_EQ(dmDDF::RESULT_OK, e);

    dmStructDDF::Struct::FieldsEntry* name2 = FindEntry(saved_message, "name");
    ASSERT_STREQ("engine", name2->m_Value->m_Kind.m_String);

    dmStructDDF::Struct::FieldsEntry* version2 = FindEntry(saved_message, "version");
    ASSERT_NEAR(3.0, version2->m_Value->m_Kind.m_Number, 0.001);

    dmStructDDF::Struct::FieldsEntry* features2 = FindEntry(saved_message, "features");
    ASSERT_EQ(2, features2->m_Value->m_Kind.m_List->m_Values.m_Count);

    dmStructDDF::Struct::FieldsEntry* config2 = FindEntry(saved_message, "config");
    ASSERT_TRUE(config2->m_Value->m_Kind.m_Struct.m_Fields[0].m_Value->m_Kind.m_Bool);

    dmStructDDF::Struct::FieldsEntry* debug2 = FindEntry(&config2->m_Value->m_Kind.m_Struct, "debug");
    ASSERT_TRUE(debug2->m_Value->m_Kind.m_Bool);

    dmDDF::FreeMessage(saved_message);
    dmDDF::FreeMessage(message);
}
