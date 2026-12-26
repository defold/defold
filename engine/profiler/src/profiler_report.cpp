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

#include "profiler_report_private.h"

#include <float.h>
#include <stdio.h>
#include <string.h>

#include <dlib/array.h>
#include <dlib/dlib.h>
#include <dlib/dstrings.h>
#include <dlib/hash.h>
#include <dlib/hashtable.h>
#include <dlib/json_number.h>
#include <dlib/log.h>
#include <dlib/path.h>
#include <dlib/sys.h>

namespace dmProfiler
{
    struct ProfilePropertyLimit
    {
        const char* m_PropertyName;
        const char* m_Setting;
    };

    static void GetProfilePropertyLimits(dmHashTable64<const char*>* settings)
    {
        // These are configuration references, not caps on counters aggregated across worlds.
        static const ProfilePropertyLimit limits[] = {
            { "rmtp_CollectionFactory",       "collectionfactory.max_count" },
            { "rmtp_CollectionProxy",         "collection_proxy.max_count" },
            { "rmtp_CollectionProxyEnabled",  "collection_proxy.max_count" },
            { "rmtp_CollectionProxyLoaded",   "collection_proxy.max_count" },
            { "rmtp_CollisionObjectBox2D",    "physics.max_collision_object_count" },
            { "rmtp_CollisionObjectBullet3D", "physics.max_collision_object_count" },
            { "rmtp_DrawCalls",               "graphics.max_draw_calls" },
            { "rmtp_Factory",                 "factory.max_count" },
            { "rmtp_FontCharacterCount",      "graphics.max_characters" },
            { "rmtp_GOInstances",             "collection.max_instances" },
            { "rmtp_Gui",                     "gui.max_count" },
            { "rmtp_GuiActiveAnimations",     "gui.max_animation_count" },
            { "rmtp_GuiAnimations",           "gui.max_animation_count" },
            { "rmtp_GuiParticlefx",           "gui.max_particlefx_count" },
            { "rmtp_InstanceCount",           "sound.max_sound_instances" },
            { "rmtp_Label",                   "label.max_count" },
            { "rmtp_Mesh",                    "mesh.max_count" },
            { "rmtp_Model",                   "model.max_count" },
            { "rmtp_ParticleFx",              "particle_fx.max_count" },
            { "rmtp_Resource",                "resource.max_resources" },
            { "rmtp_Sound",                   "sound.max_component_count" },
            { "rmtp_SoundDataCount",          "sound.max_sound_data" },
            { "rmtp_SoundPlaying",            "sound.max_sound_instances" },
            { "rmtp_Sprite",                  "sprite.max_count" },
            { "rmtp_Tilemap",                 "tilemap.max_count" },
            { "rmtp_TilemapTileCount",        "tilemap.max_tile_count" },
        };

        settings->SetCapacity(DM_ARRAY_SIZE(limits) * 2, DM_ARRAY_SIZE(limits));
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(limits); ++i)
        {
            settings->Put(dmHashString64(limits[i].m_PropertyName), limits[i].m_Setting);
        }
    }

    static void WriteCsvField(FILE* file, const char* text)
    {
        bool quoted = strpbrk(text, ",\"\r\n") != 0;
        if (quoted)
        {
            fputc('"', file);
        }

        for (; *text; ++text)
        {
            if (*text == '"')
            {
                fputc('"', file);
            }

            fputc(*text, file);
        }

        if (quoted)
        {
            fputc('"', file);
        }
    }

    static void FormatFloat(double value, char* text)
    {
        // JSON's number writer only accepts finite values.
        if (value != value)
        {
            strcpy(text, "nan");
        }
        else if (value > DBL_MAX || value < -DBL_MAX)
        {
            strcpy(text, value < 0 ? "-inf" : "inf");
        }
        else
        {
            uint32_t size = dmJson::WriteNumber(value, text);
            text[size] = 0;
        }
    }

    static void WriteConsolePeak(const char* name, const char* value, const char* configured_limit, const char* limit_setting)
    {
        char text[dmLog::MAX_STRING_SIZE];
        const char* prefix = "INFO:PROFILER: ";
        if (*limit_setting)
        {
            dmSnPrintf(text, sizeof(text), "%s%s peak %s, configured %s. Edit %s in /game.project", prefix, name, value, configured_limit, limit_setting);
        }
        else
        {
            dmSnPrintf(text, sizeof(text), "%s%s peak %s", prefix, name, value);
        }

        dmLogInfo("%s", text + strlen(prefix));
        if (!dLib::IsDebugMode())
        {
            // Release logging omits the native console, even when a log file or listener exists.
            dmStrlCat(text, "\n", sizeof(text));
            dmLog::DoLogPlatform(LOG_SEVERITY_INFO, text, strlen(text));
        }
    }

    static FILE* OpenProfileReport(dmConfigFile::HConfig config, char* path, uint32_t path_size)
    {
        char file_name[64] = "profile.csv";
        int instance_index = dmConfigFile::GetInt(config, "project.instance_index", 0);
        if (instance_index > 0)
        {
            dmSnPrintf(file_name, sizeof(file_name), "instance_%d_profile.csv", instance_index);
        }

        // Use the same locations and fallback order as log.txt.
        const char* log_dir = dmConfigFile::GetString(config, "project.log_dir", 0);
        if (log_dir)
        {
            dmPath::Concat(log_dir, file_name, path, path_size);
            FILE* file = fopen(path, "w");
            if (file)
            {
                return file;
            }
        }

        char directory[DMPATH_MAX_PATH];
        if (dmSys::GetLogPath(directory, sizeof(directory)) == dmSys::RESULT_OK)
        {
            dmPath::Concat(directory, file_name, path, path_size);
            FILE* file = fopen(path, "w");
            if (file)
            {
                return file;
            }
        }

        const char* application = dmConfigFile::GetString(config, "project.title_as_file_name", "defoldlogs");
        if (dmSys::GetApplicationSupportPath(application, directory, sizeof(directory)) == dmSys::RESULT_OK)
        {
            dmPath::Concat(directory, file_name, path, path_size);
            return fopen(path, "w");
        }

        return 0;
    }

    void WritePropertyPeakReport(dmConfigFile::HConfig config, const ProfilePropertyPeak* peaks, uint32_t count)
    {
        if (count == 0)
        {
            return;
        }

        const char* output = dmConfigFile::GetString(config, "profiler.peak_counters_output", "none");
        bool to_console = strcmp(output, "console") == 0 || strcmp(output, "both") == 0;
        bool to_file = strcmp(output, "file") == 0 || strcmp(output, "both") == 0;
        char path[DMPATH_MAX_PATH] = {};
        FILE* file = to_file ? OpenProfileReport(config, path, sizeof(path)) : 0;
        if (to_file && !file)
        {
            dmLogWarning("Failed to open a file for the profile report.");
        }

        if (!file && !to_console)
        {
            return;
        }

        if (file)
        {
            fprintf(file, "property,peak,configured_limit,limit_setting,description\n");
        }

        dmHashTable64<const char*> settings;
        GetProfilePropertyLimits(&settings);

        for (uint32_t i = 0; i < count; ++i)
        {
            const ProfilePropertyPeak* peak = &peaks[i];
            char value[64];
            switch (peak->m_Type)
            {
                case PROFILE_PROPERTY_TYPE_BOOL:
                {
                    dmSnPrintf(value, sizeof(value), "%s", peak->m_Value.m_Bool ? "true" : "false");
                    break;
                }
                case PROFILE_PROPERTY_TYPE_S32:
                {
                    dmSnPrintf(value, sizeof(value), "%d", peak->m_Value.m_S32);
                    break;
                }
                case PROFILE_PROPERTY_TYPE_U32:
                {
                    dmSnPrintf(value, sizeof(value), "%u", peak->m_Value.m_U32);
                    break;
                }
                case PROFILE_PROPERTY_TYPE_F32:
                {
                    FormatFloat(peak->m_Value.m_F32, value);
                    break;
                }
                case PROFILE_PROPERTY_TYPE_S64:
                {
                    dmSnPrintf(value, sizeof(value), "%lld", (long long)peak->m_Value.m_S64);
                    break;
                }
                case PROFILE_PROPERTY_TYPE_U64:
                {
                    dmSnPrintf(value, sizeof(value), "%llu", (unsigned long long)peak->m_Value.m_U64);
                    break;
                }
                case PROFILE_PROPERTY_TYPE_F64:
                {
                    FormatFloat(peak->m_Value.m_F64, value);
                    break;
                }
                default:
                {
                    continue;
                }
            }

            char configured_limit[32] = "";
            const char* limit_setting = "";
            const char** setting = settings.Get(dmHashString64(peak->m_Name));
            if (setting)
            {
                // Compiled projects include defaults. Leave missing or invalid limits empty.
                int32_t limit_value = dmConfigFile::GetInt(config, *setting, -1);
                if (limit_value >= 0)
                {
                    limit_setting = *setting;
                    dmSnPrintf(configured_limit, sizeof(configured_limit), "%d", limit_value);
                }
            }

            const char* name = peak->m_Name;
            if (strncmp(name, "rmtp_", 5) == 0)
            {
                name += 5;
            }

            if (file)
            {
                const char* desc = peak->m_Desc ? peak->m_Desc : "";
                WriteCsvField(file, name);
                fprintf(file, ",%s,%s,", value, configured_limit);
                WriteCsvField(file, limit_setting);
                fputc(',', file);
                WriteCsvField(file, desc);
                fputc('\n', file);
            }

            if (to_console)
            {
                WriteConsolePeak(name, value, configured_limit, limit_setting);
            }
        }

        if (!file)
        {
            return;
        }

        bool failed = ferror(file) != 0;
        if (fclose(file) != 0)
        {
            failed = true;
        }

        if (failed)
        {
            dmLogWarning("Failed to write profile report to '%s'", path);
        }
        else
        {
            dmLogInfo("Wrote profile report to '%s'", path);
        }
    }

} // dmProfiler
