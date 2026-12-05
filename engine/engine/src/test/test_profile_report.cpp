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
#include <testmain/testmain.h>
#include <dlib/dlib.h>
#include <dlib/dstrings.h>
#include <dlib/profile.h>
#include <dlib/testutil.h>
#include "../engine.h"
#include "../engine_private.h"

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

extern "C" void dmExportedSymbols();

DM_PROPERTY_U32(rmtp_ReportCount, 0, PROFILE_PROPERTY_FRAME_RESET, "# report test", 0);
DM_PROPERTY_U64(rmtp_ReportU64, 0, PROFILE_PROPERTY_NONE, "large integer", 0);
DM_PROPERTY_S32(rmtp_ReportNegative, -10, PROFILE_PROPERTY_NONE, "negative default", 0);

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
        dmTestUtil::MakeHostPath(m_LogPath, sizeof(m_LogPath), "build/src/test/instance_11229_log.txt");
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
                               "--config=project.instance_index=11229", "--config=project.write_log_file=1",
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

    void Stop()
    {
        dmEngine::Delete(m_Engine);
        m_Engine = 0;
    }

    void ReadReport(const char* path, char* buffer, uint32_t buffer_size)
    {
        FILE* file = fopen(path, "r");
        ASSERT_NE((FILE*)0, file);
        size_t size = fread(buffer, 1, buffer_size - 1, file);
        buffer[size] = 0;
        fclose(file);
    }

    void CheckReport(const char* path, uint32_t peak)
    {
        char buffer[65536];
        ReadReport(path, buffer, sizeof(buffer));
        const char* header = "property,peak,configured_limit,limit_setting,description\n";
        ASSERT_EQ(0, strncmp(buffer, header, strlen(header)));
        char row[128];
        dmSnPrintf(row, sizeof(row), "\nReportCount,%u,,,# report test\n", peak);
        ASSERT_NE((char*)0, strstr(buffer, row));
        ASSERT_NE((char*)0, strstr(buffer, "\nReportU64,9223372036854775815,,,large integer\n"));
        ASSERT_NE((char*)0, strstr(buffer, "\nReportNegative,-10,,,negative default\n"));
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
        FILE* file = fopen(m_LogPath, "r");
        ASSERT_NE((FILE*)0, file);
        char buffer[65536];
        size_t size = fread(buffer, 1, sizeof(buffer) - 1, file);
        buffer[size] = 0;
        fclose(file);
        ASSERT_EQ((char*)0, strstr(buffer, "property,peak,configured_limit,limit_setting,description"));
        ASSERT_EQ((char*)0, strstr(buffer, "ReportCount"));
        ASSERT_EQ((char*)0, strstr(buffer, "ReportU64"));
        ASSERT_EQ((char*)0, strstr(buffer, "ReportNegative"));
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
        ProfilePropertyPeak peaks[PROFILER_MAX_NUM_PROPERTIES];
        ASSERT_EQ(0U, ProfileGetPropertyPeaks(peaks, DM_ARRAY_SIZE(peaks)));
    }
};

// Enabled runs must write CSV peaks only to the file without carrying peaks across reboot.
TEST_F(ProfileReportTest, ShutdownAndReboot)
{
    // Reboot creates a new engine without reinitializing the shared profiler.
    const uint32_t peaks[] = {52, 7};
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(peaks); ++i)
    {
        ASSERT_TRUE(Start(1));
        dmEngine::Step(m_Engine);
        HProfile frame = ProfileFrameBegin();
        DM_PROPERTY_ADD_U32(rmtp_ReportCount, peaks[i]);
        DM_PROPERTY_SET_U32(rmtp_ReportCount, 2);
        DM_PROPERTY_SET_U64(rmtp_ReportU64, ((uint64_t)1 << 63) + 7);
        ProfileFrameEnd(frame);
        Stop();
        CheckReport(m_ReportPath, peaks[i]);
        CheckNoPeakLog();
    }
}

// An enabled setting must still suppress reports when the engine starts in release mode.
TEST_F(ProfileReportTest, DisabledInReleaseMode)
{
    dLib::SetDebugMode(false);
    ASSERT_TRUE(Start(1));
    Stop();
    FILE* file = fopen(m_ReportPath, "r");
    EXPECT_EQ((FILE*)0, file);
    if (file)
        fclose(file);
}

// Omitting the setting must leave peak collection, file output, and log output disabled.
TEST_F(ProfileReportTest, DisabledByDefault)
{
    ASSERT_TRUE(Start());
    DM_PROPERTY_ADD_U32(rmtp_ReportCount, 52);
    Stop();
    CheckNoReport();
}

// An explicit zero must suppress collection and report file output.
TEST_F(ProfileReportTest, ExplicitlyDisabled)
{
    ASSERT_TRUE(Start(0));
    DM_PROPERTY_ADD_U32(rmtp_ReportCount, 52);
    Stop();
    CheckNoReport();
}

// Reboot must apply the new setting and discard peaks from enabled and disabled prior runs.
TEST_F(ProfileReportTest, RebootChangesTracking)
{
    const int enabled[] = { 1, 0, 1 };
    const uint32_t peaks[] = { 52, 100, 7 };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(enabled); ++i)
    {
        remove(m_ReportPath);
        ASSERT_TRUE(Start(enabled[i]));
        DM_PROPERTY_ADD_U32(rmtp_ReportCount, peaks[i]);
        DM_PROPERTY_SET_U64(rmtp_ReportU64, ((uint64_t)1 << 63) + 7);
        Stop();
        if (enabled[i])
        {
            CheckReport(m_ReportPath, peaks[i]);
            CheckNoPeakLog();
        }
        else
        {
            CheckNoReport();
        }
    }
}

// Known limits must use compiled project values, including build-time defaults, leaving unrelated properties unmapped.
TEST_F(ProfileReportTest, ConfiguredLimits)
{
    ASSERT_TRUE(Start(1));
    Stop();
    char report[65536];
    ReadReport(m_ReportPath, report, sizeof(report));
    CheckLimit(report, "Sprite", "1024", "sprite.max_count");
    CheckLimit(report, "Model", "128", "model.max_count");
    CheckLimit(report, "CollectionProxy", "60", "collection_proxy.max_count");
    CheckLimit(report, "DrawCalls", "1024", "graphics.max_draw_calls");
    CheckLimit(report, "FontCharacterCount", "8192", "graphics.max_characters");
    CheckLimit(report, "Resource", "1024", "resource.max_resources");
    CheckLimit(report, "SoundPlaying", "256", "sound.max_sound_instances");
    CheckLimit(report, "GuiActiveAnimations", "1024", "gui.max_animation_count");
    CheckLimit(report, "SpriteVertexCount", "", "");
    CheckLimit(report, "LuaMem", "", "");
    CheckLimit(report, "GuiNodes", "", "");
    CheckLimit(report, "ParticlesAlive", "", "");
}

// Reboot must apply current command-line limits, including zero, without retaining earlier overrides.
TEST_F(ProfileReportTest, ConfiguredLimitsAcrossReboot)
{
    const char* configs[] = { "--config=sprite.max_count=64", "--config=sprite.max_count=0", 0 };
    const char* limits[] = { "64", "0", "1024" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(configs); ++i)
    {
        ASSERT_TRUE(Start(1, configs[i]));
        Stop();
        char report[65536];
        ReadReport(m_ReportPath, report, sizeof(report));
        CheckLimit(report, "Sprite", limits[i], "sprite.max_count");
    }
}

int main(int argc, char** argv)
{
    dmExportedSymbols();
    TestMainPlatformInit();
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
