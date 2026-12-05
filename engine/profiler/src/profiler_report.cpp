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

#include "profiler.h"

#include <stdio.h>
#include <string.h>

#include <dlib/array.h>
#include <dlib/dstrings.h>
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

    static const ProfilePropertyLimit* GetProfilePropertyLimit(const char* name)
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

        for (uint32_t i = 0; i < DM_ARRAY_SIZE(limits); ++i)
        {
            if (strcmp(name, limits[i].m_PropertyName) == 0)
            {
                return &limits[i];
            }
        }

        return 0;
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

    void WritePropertyPeakReport(dmConfigFile::HConfig config)
    {
        ProfilePropertyPeak peaks[PROFILER_MAX_NUM_PROPERTIES];
        uint32_t count = ProfileGetPropertyPeaks(peaks, DM_ARRAY_SIZE(peaks));
        if (count == 0)
        {
            return;
        }

        char path[DMPATH_MAX_PATH] = {};
        FILE* file = OpenProfileReport(config, path, sizeof(path));
        if (!file)
        {
            dmLogWarning("Could not open a file for the profile report");
            return;
        }

        fprintf(file, "property,peak,configured_limit,limit_setting,description\n");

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
                    dmSnPrintf(value, sizeof(value), "%.9g", peak->m_Value.m_F32);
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
                    dmSnPrintf(value, sizeof(value), "%.17g", peak->m_Value.m_F64);
                    break;
                }
                default:
                {
                    continue;
                }
            }

            char configured_limit[32] = "";
            const char* limit_setting = "";
            const ProfilePropertyLimit* limit = GetProfilePropertyLimit(peak->m_Name);
            if (limit)
            {
                // Compiled projects include defaults. Leave missing or invalid limits empty.
                int32_t limit_value = dmConfigFile::GetInt(config, limit->m_Setting, -1);
                if (limit_value >= 0)
                {
                    limit_setting = limit->m_Setting;
                    dmSnPrintf(configured_limit, sizeof(configured_limit), "%d", limit_value);
                }
            }

            const char* name = peak->m_Name;
            if (strncmp(name, "rmtp_", 5) == 0)
            {
                name += 5;
            }

            const char* desc = peak->m_Desc ? peak->m_Desc : "";
            fprintf(file, "%s,%s,%s,%s,%s\n", name, value, configured_limit, limit_setting, desc);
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
