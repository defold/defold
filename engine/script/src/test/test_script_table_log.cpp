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

#include <stdlib.h>

#include <testmain/testmain.h>
#include <dlib/dstrings.h>

#include "../script.h"
#include "../script_private.h"
#include "test_script.h"

class PushTableLoggerTest : public jc_test_base_class
{
protected:
    void SetUp() override
    {
        m_Result[PUSH_TABLE_LOGGER_CAPACITY] = '\0';
    }

    char m_Result[PUSH_TABLE_LOGGER_STR_SIZE];
    dmScript::PushTableLogger m_Logger;

};

TEST_F(PushTableLoggerTest, EmptyLog)
{
    ASSERT_EQ(0x0, m_Logger.m_Log[0]);
    ASSERT_EQ(0, m_Logger.m_Size);
    ASSERT_EQ(0, m_Logger.m_Cursor);

    PushTableLogPrint(m_Logger, m_Result);
    ASSERT_STREQ("", m_Result);
}

TEST_F(PushTableLoggerTest, AddCharAndPrint)
{
    PushTableLogPrint(m_Logger, m_Result);
    ASSERT_STREQ("", m_Result);

    PushTableLogChar(m_Logger, 'A');
    PushTableLogPrint(m_Logger, m_Result);
    ASSERT_STREQ("A", m_Result);
    ASSERT_EQ(1, m_Logger.m_Size);

    PushTableLogChar(m_Logger, 'B');
    PushTableLogPrint(m_Logger, m_Result);
    ASSERT_STREQ("AB", m_Result);
    ASSERT_EQ(2, m_Logger.m_Size);

    const char tmp[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    int i = 0;

    // Fill until 1 char left of capacity
    // "AB" + 1 empty char = 3
    for (; i < PUSH_TABLE_LOGGER_CAPACITY-3; i++)
    {
        PushTableLogChar(m_Logger, tmp[i%sizeof(tmp)]);
    }
    PushTableLogPrint(m_Logger, m_Result);
    ASSERT_EQ(PUSH_TABLE_LOGGER_CAPACITY-1, m_Logger.m_Size);
    ASSERT_EQ(0x0, m_Result[PUSH_TABLE_LOGGER_CAPACITY-1]);

    // Add one more char (fills capacity)
    char first_char = m_Result[0];
    PushTableLogChar(m_Logger, '+');
    PushTableLogPrint(m_Logger, m_Result);
    ASSERT_EQ(PUSH_TABLE_LOGGER_CAPACITY, m_Logger.m_Size);
    ASSERT_EQ('+', m_Result[PUSH_TABLE_LOGGER_CAPACITY-1]);
    ASSERT_EQ(first_char, m_Result[0]);

    // Add one more char, will throw out first char (replaced with second in line).
    char second_char = m_Result[1];
    PushTableLogChar(m_Logger, '-');
    PushTableLogPrint(m_Logger, m_Result);
    ASSERT_EQ(PUSH_TABLE_LOGGER_CAPACITY, m_Logger.m_Size);
    ASSERT_EQ('-', m_Result[PUSH_TABLE_LOGGER_CAPACITY-1]);
    ASSERT_EQ(second_char, m_Result[0]);
}

TEST_F(PushTableLoggerTest, AddStringAndPrint)
{
    PushTableLogPrint(m_Logger, m_Result);
    ASSERT_STREQ("", m_Result);

    PushTableLogString(m_Logger, "A");
    PushTableLogPrint(m_Logger, m_Result);
    ASSERT_STREQ("A", m_Result);

    PushTableLogString(m_Logger, "BCDE");
    PushTableLogPrint(m_Logger, m_Result);
    ASSERT_STREQ("ABCDE", m_Result);
}

// Count tracing must retain the signed decimal representation across ring-buffer wraps.
TEST_F(PushTableLoggerTest, CountMatchesFormattedTrace)
{
    dmScript::PushTableLogger expected;
    const uint32_t counts[] = { 0, 1, 9, 10, 99, 100, 1000, 0x7fffffffU, 0x80000000U, 0xffffffffU };
    uint32_t random = 42;
    for (uint32_t i = 0; i < 10000; ++i)
    {
        random = random * 1664525U + 1013904223U;
        uint32_t count = i < DM_ARRAY_SIZE(counts) ? counts[i] : random;
        char text[16];
        dmSnPrintf(text, sizeof(text), "{%d|", (int32_t)count);
        PushTableLogString(expected, text);
        PushTableLogCount(m_Logger, count);
        ASSERT_EQ(expected.m_Size, m_Logger.m_Size);
        ASSERT_EQ(expected.m_Cursor, m_Logger.m_Cursor);
        // Check both the formatted count and the earlier characters that still fit in the log.
        ASSERT_EQ(0, memcmp(expected.m_Log, m_Logger.m_Log, sizeof(expected.m_Log)));
    }
}

static const char g_GuardStr[] = "GUARD";
static const size_t g_GuardStrSize = sizeof(g_GuardStr);

static bool CheckGuardBytes(const char* buf)
{
    return (memcmp(buf, g_GuardStr, sizeof(g_GuardStr)) == 0);
}

TEST_F(PushTableLoggerTest, OOB)
{

    char oob_test_wrap[PUSH_TABLE_LOGGER_STR_SIZE+g_GuardStrSize+g_GuardStrSize];
    char* guard_start = oob_test_wrap;
    char* guard_end = oob_test_wrap+PUSH_TABLE_LOGGER_STR_SIZE+g_GuardStrSize;

    // write guard string to beginning and end of result buffer wrap
    memcpy(guard_start, g_GuardStr, g_GuardStrSize);
    memcpy(guard_end, g_GuardStr, g_GuardStrSize);

    ASSERT_TRUE(CheckGuardBytes(guard_start));
    ASSERT_TRUE(CheckGuardBytes(guard_end));

    for (int i = 0; i < PUSH_TABLE_LOGGER_CAPACITY*2; ++i)
    {
        PushTableLogChar(m_Logger, 'X');
        ASSERT_TRUE(CheckGuardBytes(guard_start));
        ASSERT_TRUE(CheckGuardBytes(guard_end));
    }
}

int main(int argc, char **argv)
{
    TestMainPlatformInit();
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
