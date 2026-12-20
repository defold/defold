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

#include <stdio.h>
#include <string.h>

#if defined(__linux__)
#include <dirent.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "script.h"
#include "script/sys_ddf.h"
#include "test_script.h"

#include <testmain/testmain.h>
#include <ddf/ddf.h>
#include <dlib/log.h>
#include <dlib/message.h>
#include <dlib/socket.h>

class ScriptSysTest : public dmScriptTest::ScriptTest
{
};

TEST_F(ScriptSysTest, TestSys)
{
    int top = lua_gettop(L);

    ASSERT_TRUE(RunFile(L, "test_sys.luac"));

    lua_getglobal(L, "functions");
    ASSERT_EQ(LUA_TTABLE, lua_type(L, -1));
    lua_getfield(L, -1, "test_sys");
    ASSERT_EQ(LUA_TFUNCTION, lua_type(L, -1));
    int result = dmScript::PCall(L, 0, LUA_MULTRET);
    if (result == LUA_ERRRUN)
    {
        ASSERT_TRUE(false);
    }
    else
    {
        ASSERT_EQ(0, result);
    }
    lua_pop(L, 1);

    ASSERT_EQ(top, lua_gettop(L));
}

#if defined(__linux__)
// Verifies that a partially written save does not truncate or replace an existing file,
// guarding the temp-file-and-rename write used by sys.save on all platforms (#13909).
TEST_F(ScriptSysTest, SaveWriteFailurePreservesExistingFile)
{
    const char* filename = "save_write_failure.save";
    const char* original_contents = "existing-save-data";
    remove(filename);

    FILE* file = fopen(filename, "wb");
    ASSERT_TRUE(file != 0);
    ASSERT_EQ(strlen(original_contents), fwrite(original_contents, 1, strlen(original_contents), file));
    ASSERT_EQ(0, fclose(file));

    void (*previous_handler)(int) = signal(SIGXFSZ, SIG_IGN);
    ASSERT_TRUE(previous_handler != SIG_ERR);

    struct rlimit previous_limit;
    ASSERT_EQ(0, getrlimit(RLIMIT_FSIZE, &previous_limit));
    struct rlimit write_limit = previous_limit;
    write_limit.rlim_cur = 4096;
    ASSERT_EQ(0, setrlimit(RLIMIT_FSIZE, &write_limit));

    bool result = RunString(L,
                            "local data = {}\n"
                            "for i = 1, 1024 do data[i] = string.rep('x', 32) end\n"
                            "local ok = pcall(function() sys.save('save_write_failure.save', data) end)\n"
                            "assert(not ok, 'expected sys.save to fail')\n");

    int restore_result = setrlimit(RLIMIT_FSIZE, &previous_limit);
    signal(SIGXFSZ, previous_handler);
    ASSERT_EQ(0, restore_result);
    ASSERT_TRUE(result);

    file = fopen(filename, "rb");
    ASSERT_TRUE(file != 0);
    char contents[64] = {};
    size_t bytes_read = fread(contents, 1, sizeof(contents) - 1, file);
    ASSERT_EQ(0, fclose(file));
    ASSERT_EQ(strlen(original_contents), bytes_read);
    ASSERT_STREQ(original_contents, contents);

    remove(filename);
}

// Verifies that a failed rename over an existing directory removes the temporary save file,
// keeping the destination directory intact and preventing temporary files from being persisted (#13909).
TEST_F(ScriptSysTest, SaveRenameFailureRemovesTemporaryFile)
{
    const char* dirname = "save_rename_failure_dir";
    const char* marker_filename = "save_rename_failure_dir/marker";
    const char* marker_contents = "directory-marker";
    remove(marker_filename);
    rmdir(dirname);

    ASSERT_EQ(0, mkdir(dirname, 0700));
    FILE* file = fopen(marker_filename, "wb");
    ASSERT_TRUE(file != 0);
    ASSERT_EQ(strlen(marker_contents), fwrite(marker_contents, 1, strlen(marker_contents), file));
    ASSERT_EQ(0, fclose(file));

    bool result = RunString(L,
                            "local ok = pcall(function() sys.save('save_rename_failure_dir', { value = 1 }) end)\n"
                            "assert(not ok, 'expected sys.save to fail')\n");
    ASSERT_TRUE(result);

    file = fopen(marker_filename, "rb");
    ASSERT_TRUE(file != 0);
    char contents[64] = {};
    size_t bytes_read = fread(contents, 1, sizeof(contents) - 1, file);
    ASSERT_EQ(0, fclose(file));
    ASSERT_EQ(strlen(marker_contents), bytes_read);
    ASSERT_STREQ(marker_contents, contents);

    DIR* directory = opendir(".");
    ASSERT_TRUE(directory != 0);
    bool temporary_file_exists = false;
    while (struct dirent* entry = readdir(directory))
    {
        if (strstr(entry->d_name, ".defoldtmp_") != 0)
        {
            temporary_file_exists = true;
        }
    }

    ASSERT_EQ(0, closedir(directory));
    ASSERT_FALSE(temporary_file_exists);

    remove(marker_filename);
    rmdir(dirname);
}
#endif

static void CheckRebootArguments(dmMessage::Message* message, void* user_data)
{
    ASSERT_EQ((uintptr_t)dmSystemDDF::Reboot::m_DDFDescriptor, message->m_Descriptor);
    dmDDF::ResolvePointers(dmSystemDDF::Reboot::m_DDFDescriptor, message->m_Data);
    dmSystemDDF::Reboot* reboot = (dmSystemDDF::Reboot*)message->m_Data;
    ASSERT_STREQ("one", reboot->m_Arg1);
    ASSERT_STREQ("two", reboot->m_Arg2);
    ASSERT_STREQ("three", reboot->m_Arg3);
    ASSERT_STREQ("four", reboot->m_Arg4);
    ASSERT_STREQ("five", reboot->m_Arg5);
    ASSERT_STREQ("six", reboot->m_Arg6);
    ASSERT_STREQ("seven", reboot->m_Arg7);
    ASSERT_STREQ("game.projectc", reboot->m_Arg8);
    *(bool*)user_data = true;
}

// Verifies that all eight sys.reboot arguments reach the system message, guarding
// against losing debugger options or the project path after the sixth argument.
TEST_F(ScriptSysTest, RebootArguments)
{
    dmMessage::HSocket socket;
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::NewSocket("@system", &socket));
    ASSERT_TRUE(RunString(L, "sys.reboot('one', 'two', 'three', 'four', 'five', 'six', 'seven', 'game.projectc')"));
    bool received = false;
    ASSERT_EQ(1u, dmMessage::Dispatch(socket, CheckRebootArguments, &received));
    ASSERT_TRUE(received);
    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::DeleteSocket(socket));
}

extern "C" void dmExportedSymbols();

int main(int argc, char **argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();
    dmSocket::Initialize();
    jc_test_init(&argc, argv);
    int ret = jc_test_run_all();
    dmSocket::Finalize();
    return ret;
}
