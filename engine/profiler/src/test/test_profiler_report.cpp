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

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include <stdio.h>
#include <dlib/dlib.h>
#include <dlib/log.h>
#include <dlib/configfile.h>

#if defined(__APPLE__) || defined(__linux__)
#include <unistd.h>
#endif

// Simulate an unwritable filesystem at every report fallback location.
static uint32_t g_OpenAttempts = 0;
static FILE* ReportFopen(const char*, const char*)
{
    ++g_OpenAttempts;
    return 0;
}

#define fopen ReportFopen
#include "../profiler_report.cpp"
#undef fopen

#if defined(__APPLE__) || defined(__linux__)
class ProfilerReportOutputTest : public jc_test_base_class
{
    protected:
    dmConfigFile::HConfig m_Config;
    FILE*                 m_Output;
    int                   m_Stdout;

    void SetUp()
    {
        m_Config = 0;
        g_OpenAttempts = 0;
        m_Output = tmpfile();
        ASSERT_NE((FILE*)0, m_Output);
        fflush(stdout);
        m_Stdout = dup(fileno(stdout));
        ASSERT_GE(m_Stdout, 0);
        ASSERT_GE(dup2(fileno(m_Output), fileno(stdout)), 0);
        dLib::SetDebugMode(false);
    }

    void TearDown()
    {
        fflush(stdout);
        dup2(m_Stdout, fileno(stdout));
        close(m_Stdout);
        fclose(m_Output);
        dmConfigFile::Delete(m_Config);
        dLib::SetDebugMode(true);
    }

    void Report(const char* config)
    {
        ASSERT_EQ(dmConfigFile::RESULT_OK, dmConfigFile::LoadFromBuffer(config, strlen(config), 0, 0, &m_Config));
        dmProfiler::ProfilePropertyPeak peak = { "rmtp_Sprite", "# components", PROFILE_PROPERTY_TYPE_U32, {} };
        peak.m_Value.m_U32 = 73;
        dmProfiler::WritePropertyPeakReport(m_Config, &peak, 1);
        fflush(stdout);
        rewind(m_Output);
        char output[1024] = {};
        fread(output, 1, sizeof(output) - 1, m_Output);
        EXPECT_NE((char*)0, strstr(output, "Sprite peak 73, configured 128. Edit sprite.max_count in /game.project"));
    }

};

// Release console output must reach the native console without a log file, listener, or CSV open attempt.
TEST_F(ProfilerReportOutputTest, ConsoleWithoutFiles)
{
    Report("[profiler]\npeak_counters_output=console\n[sprite]\nmax_count=128\n");
    EXPECT_EQ(0U, g_OpenAttempts);
}

// Failing every CSV fallback must not suppress the explicitly requested console output.
TEST_F(ProfilerReportOutputTest, ConsoleSurvivesFileOpenFailure)
{
    Report("[profiler]\npeak_counters_output=both\n[project]\nlog_dir=.\n[sprite]\nmax_count=128\n");
    EXPECT_GT(g_OpenAttempts, 0U);
}
#endif

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
