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
#include <locale.h>
#include <testmain/testmain.h>
#include <dlib/dlib.h>
#include <dlib/dstrings.h>
#include <dlib/profile.h>
#include <dlib/testutil.h>
#include <script/sys_ddf.h>
#include "../engine.h"
#include "../engine_private.h"

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

extern "C" void dmExportedSymbols();

DM_PROPERTY_U32(rmtp_ReportCount, 0, PROFILE_PROPERTY_FRAME_RESET, "# report test", 0);
DM_PROPERTY_U64(rmtp_ReportU64, 0, PROFILE_PROPERTY_NONE, "large integer", 0);
DM_PROPERTY_S32(rmtp_ReportNegative, -10, PROFILE_PROPERTY_NONE, "negative default", 0);
DM_PROPERTY_F32(rmtp_ReportFloat, 0, PROFILE_PROPERTY_NONE, "float peak", 0);
DM_PROPERTY_F64(rmtp_ReportDouble, 0, PROFILE_PROPERTY_NONE, "double peak", 0);

class ProfileReportTest : public jc_test_base_class
{
protected:
    dmEngine::HEngine m_Engine;
    char m_ReportPath[512];
    char m_LogPath[512];

    void SetUp()
    {
        m_Engine = 0;
        dmTestUtil::MakeHostPath(m_ReportPath, sizeof(m_ReportPath), "build/src/test/instance_11229_profile.csv");
#if defined(DM_RELEASE)
        dmTestUtil::MakeHostPath(m_LogPath, sizeof(m_LogPath), "build/src/test/log.txt");
#else
        dmTestUtil::MakeHostPath(m_LogPath, sizeof(m_LogPath), "build/src/test/instance_11229_log.txt");
#endif
        remove(m_ReportPath);
        remove(m_LogPath);
        dmEngineInitialize();
        ASSERT_EQ(dmGraphics::RESULT_OK, dmGraphics::InstallAdapter());
    }

    void TearDown()
    {
        if (m_Engine)
            dmEngine::Delete(m_Engine);
        dmEngineFinalize();
        dLib::SetDebugMode(true);
        remove(m_ReportPath);
        remove(m_LogPath);
    }

    bool Start(int track_peaks = -1, const char* extra_config = 0)
    {
        char project_path[512];
        dmTestUtil::MakeHostPath(project_path, sizeof(project_path), CONTENT_ROOT "/game.projectc");
        char log_dir[512];
        dmTestUtil::MakeHostPath(log_dir, sizeof(log_dir), "build/src/test");
        char log_config[600];
        dmSnPrintf(log_config, sizeof(log_config), "--config=project.log_dir=%s", log_dir);
        char peak_config[64];
        dmSnPrintf(peak_config, sizeof(peak_config), "--config=profiler.track_peak_counters=%d", track_peaks);
        const char* argv[] = { "test_profile_report", "--config=dmengine.unload_builtins=0",
                               "--config=project.instance_index=11229", "--config=project.write_log_file=2",
                               "--config=network.http_cache_enabled=0", log_config, 0, 0, 0 };
        int argc = DM_ARRAY_SIZE(argv) - 3;
        if (track_peaks >= 0)
        {
            argv[argc++] = peak_config;
        }

        if (extra_config)
        {
            argv[argc++] = extra_config;
        }

        argv[argc++] = project_path;
        m_Engine = dmEngine::New(0);
        return dmEngine::Init(m_Engine, argc, (char**)argv, true);
    }

    void Stop(bool reboot = false)
    {
        if (reboot)
        {
            m_Engine->m_RunResult.m_Action = dmEngine::RunResult::REBOOT;
        }
        else
        {
            dmMessage::URL receiver;
            dmMessage::ResetURL(&receiver);
            receiver.m_Socket = m_Engine->m_SystemSocket;
            dmSystemDDF::Exit message = {};
            ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::PostDDF(&message, 0, &receiver, 0, 0, 0));
            dmEngine::Step(m_Engine);
            ASSERT_EQ(dmEngine::RunResult::EXIT, m_Engine->m_RunResult.m_Action);
        }

        dmEngine::Delete(m_Engine);
        m_Engine = 0;
    }

    void ReadFile(const char* path, char* buffer, uint32_t buffer_size)
    {
        FILE* file = fopen(path, "r");
        ASSERT_NE((FILE*)0, file);
        size_t size = fread(buffer, 1, buffer_size - 1, file);
        buffer[size] = 0;
        fclose(file);
    }

    void CheckReport(uint32_t peak)
    {
        char buffer[65536];
        ReadFile(m_ReportPath, buffer, sizeof(buffer));
        const char* header = "property,peak,configured_limit,limit_setting,description\n";
        ASSERT_EQ(0, strncmp(buffer, header, strlen(header)));
        char row[128];
        dmSnPrintf(row, sizeof(row), "\nReportCount,%u,,,# report test\n", peak);
        ASSERT_NE((char*)0, strstr(buffer, row));
    }

    void CheckLimit(const char* report, const char* name, const char* configured_limit, const char* limit_setting)
    {
        char prefix[128];
        dmSnPrintf(prefix, sizeof(prefix), "\n%s,", name);
        const char* row = strstr(report, prefix);
        ASSERT_NE((const char*)0, row);
        const char* fields = strchr(row + strlen(prefix), ',');
        ASSERT_NE((const char*)0, fields);
        char expected[128];
        dmSnPrintf(expected, sizeof(expected), ",%s,%s,", configured_limit, limit_setting);
        ASSERT_EQ(0, strncmp(fields, expected, strlen(expected)));
    }

    void CheckNoPeakLog()
    {
        char buffer[65536];
        ReadFile(m_LogPath, buffer, sizeof(buffer));
        ASSERT_EQ((char*)0, strstr(buffer, "ReportCount"));
    }

    void CheckNoReport()
    {
        FILE* file = fopen(m_ReportPath, "r");
        EXPECT_EQ((FILE*)0, file);
        if (file)
        {
            fclose(file);
        }

        CheckNoPeakLog();
    }
};

// Extension metadata containing separators, quotes, and newlines must remain valid CSV fields.
TEST_F(ProfileReportTest, EscapedMetadata)
{
    ASSERT_TRUE(Start(1));
    ProfileIdx property = ProfileRegisterPropertyU32("rmtp_Report,\"quoted\"\nname", "visible, queued\r\n\"quoted\"", 7, PROFILE_PROPERTY_NONE, 0);
    ProfilePropertyAddU32(property, 2);
    Stop();
    char report[65536];
    ReadFile(m_ReportPath, report, sizeof(report));
    ASSERT_NE((char*)0, strstr(report, "\n\"Report,\"\"quoted\"\"\nname\",9,,,\"visible, queued\r\n\"\"quoted\"\"\"\n"));
}

// CSV must preserve large integers and use decimal points and the existing 14-digit float formatter.
TEST_F(ProfileReportTest, NumericValuesAndLocale)
{
    ASSERT_TRUE(Start(1));
    DM_PROPERTY_SET_U64(rmtp_ReportU64, ((uint64_t)1 << 63) + 7);
    DM_PROPERTY_SET_F32(rmtp_ReportFloat, 1.5f);
    DM_PROPERTY_SET_F64(rmtp_ReportDouble, 1.2345678901234567);
    char* previous = strdup(setlocale(LC_NUMERIC, 0));
    // Exercise a comma locale when one is installed on the test host.
    const char* names[] = { "sv_SE.UTF-8", "sv_SE.utf8", "Swedish_Sweden.1252", "de_DE.UTF-8" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(names); ++i)
    {
        if (setlocale(LC_NUMERIC, names[i]) && strcmp(localeconv()->decimal_point, ",") == 0)
        {
            break;
        }
    }

    Stop();
    setlocale(LC_NUMERIC, previous);
    free(previous);
    char report[65536];
    ReadFile(m_ReportPath, report, sizeof(report));
    ASSERT_NE((char*)0, strstr(report, "\nReportU64,9223372036854775815,,,large integer\n"));
    ASSERT_NE((char*)0, strstr(report, "\nReportNegative,-10,,,negative default\n"));
    ASSERT_NE((char*)0, strstr(report, "\nReportFloat,1.5,,,float peak\n"));
    ASSERT_NE((char*)0, strstr(report, "\nReportDouble,1.2345678901235,,,double peak\n"));
}

// Console-only output must report peaks and settings without creating a CSV file.
TEST_F(ProfileReportTest, ConsoleOnly)
{
    ASSERT_TRUE(Start(1, "--config=profiler.peak_counters_output=console"));
    DM_PROPERTY_SET_U32(rmtp_ReportCount, 73);
    Stop();
    FILE* file = fopen(m_ReportPath, "r");
    EXPECT_EQ((FILE*)0, file);
    if (file)
    {
        fclose(file);
    }

    char log[65536];
    ReadFile(m_LogPath, log, sizeof(log));
    ASSERT_NE((char*)0, strstr(log, "ReportCount peak 73"));
    ASSERT_NE((char*)0, strstr(log, "configured 1024. Edit sprite.max_count in /game.project"));
    ASSERT_EQ((char*)0, strstr(log, "Wrote profile report"));
}

// Selecting both destinations must write the same peaks to CSV and the console.
TEST_F(ProfileReportTest, FileAndConsole)
{
    ASSERT_TRUE(Start(1, "--config=profiler.peak_counters_output=both"));
    DM_PROPERTY_SET_U32(rmtp_ReportCount, 73);
    Stop();
    CheckReport(73);
    char log[65536];
    ReadFile(m_LogPath, log, sizeof(log));
    ASSERT_NE((char*)0, strstr(log, "ReportCount peak 73"));
}

// Omitting the setting must leave peak collection, file output, and log output disabled.
TEST_F(ProfileReportTest, DisabledByDefault)
{
    ASSERT_TRUE(Start());
    DM_PROPERTY_ADD_U32(rmtp_ReportCount, 52);
    Stop();
    CheckNoReport();
}

// Reboot must reset tracking; a normal system exit must also report before profiler teardown.
TEST_F(ProfileReportTest, RebootAndExit)
{
    const int enabled[] = { 1, 0, 1 };
    const uint32_t peaks[] = { 52, 100, 7 };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(enabled); ++i)
    {
        remove(m_ReportPath);
        ASSERT_TRUE(Start(enabled[i]));
        DM_PROPERTY_ADD_U32(rmtp_ReportCount, peaks[i]);
        DM_PROPERTY_SET_U32(rmtp_ReportCount, 2);
        Stop(i + 1 < DM_ARRAY_SIZE(enabled));
        if (enabled[i])
        {
            CheckReport(peaks[i]);
            CheckNoPeakLog();
        }
        else
        {
            CheckNoReport();
        }
    }
}

// Limits must follow the loaded configuration across reboot, leaving unknown limits empty.
TEST_F(ProfileReportTest, ConfiguredLimits)
{
    const char* configs[] = { "--config=sprite.max_count=64", "--config=sprite.max_count=0", 0 };
    const char* limits[] = { "64", "0", "1024" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(configs); ++i)
    {
        ASSERT_TRUE(Start(1, configs[i]));
        Stop(true);
        char report[65536];
        ReadFile(m_ReportPath, report, sizeof(report));
        CheckLimit(report, "Sprite", limits[i], "sprite.max_count");
        CheckLimit(report, "ReportCount", "", "");
    }
}

int main(int argc, char** argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
