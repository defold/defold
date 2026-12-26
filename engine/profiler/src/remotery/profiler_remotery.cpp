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

#include <dmsdk/dlib/log.h>
#include <dlib/atomic.h>
#include <dlib/memory.h>
#include <dmsdk/dlib/configfile.h>
#include <dmsdk/dlib/spinlock.h>
#include <dmsdk/dlib/profile.h>
#include <extension.hpp>

#include "remotery/lib/Remotery.h"

namespace dmProfilerRemotery
{
    static Remotery*                g_Remotery = 0;
    static int32_atomic_t           g_ProfilerInitialized = 0;
    static bool                    g_ProfilerRegistered = false;
    static dmSpinlock::Spinlock     g_ProfilerLock;
    static rmtProperty*            g_DebugMemory = 0;
    // config options:
    static int                      g_ProfilerOptions_Port = 0;
    static int                      g_ProfilerOptions_SleepBetweenServerUpdates = 0;

    static bool IsInitialized()
    {
        return dmAtomicLoadAcquire32(&g_ProfilerInitialized) != 0 && g_Remotery != 0;
    }

#if defined(DM_MEMORY_SCOPES)
    // Remotery also allocates on its server thread. Enter its scope on the
    // allocating thread and preserve the configured allocator and its context.
    static rmtMallocPtr g_Malloc;
    static rmtReallocPtr g_Realloc;

#if defined(DM_MEMPROFILE_PORTABLE)
    static rmtFreePtr g_Free;

    static void ScopedFree(void* context, void* ptr)
    {
        dmMemory::RecordFree(ptr);
        g_Free(context, ptr);
    }

    static void* Reallocate(void* context, void* ptr, size_t size)
    {
        return g_Realloc(context, ptr, (rmtU32)size);
    }

#endif

    static void* ScopedMalloc(void* context, rmtU32 size)
    {
        DM_MEMORY_SCOPE("Profiler/Remotery");
        return dmMemory::RecordAllocation(g_Malloc(context, size), size);
    }

    static void* ScopedRealloc(void* context, void* ptr, rmtU32 size)
    {
        DM_MEMORY_SCOPE("Profiler/Remotery");
#if defined(DM_MEMPROFILE_PORTABLE)
        if (dmMemProfile::AreScopesEnabled())
        {
            return dmMemProfile::g_AllocationHooks->m_Reallocate(Reallocate, context, ptr, size);
        }

#endif
        return g_Realloc(context, ptr, size);
    }

    static void RestoreAllocator(rmtSettings* settings)
    {
        settings->malloc = g_Malloc;
        settings->realloc = g_Realloc;
#if defined(DM_MEMPROFILE_PORTABLE)
        settings->free = g_Free;
#endif
    }

#endif

    static void* CreateListener()
    {
        rmtSettings* settings = rmt_Settings();

        if (g_ProfilerOptions_Port != 0)
        {
            settings->port = (rmtU16)g_ProfilerOptions_Port;
        }
        if (g_ProfilerOptions_SleepBetweenServerUpdates > 0)
        {
            settings->msSleepBetweenServerUpdates = g_ProfilerOptions_SleepBetweenServerUpdates;
        }

        settings->sampletree_handler = 0;
        settings->sampletree_context = 0;
        settings->snapshot_callback = 0;
        settings->snapshot_context = 0;
        settings->reuse_open_port = true;
        settings->enableThreadSampler = false;

#if defined(DM_MEMORY_SCOPES)
        // The listener survives reboots, including changes to memory tracking.
        g_Malloc = settings->malloc;
        g_Realloc = settings->realloc;
        settings->malloc = ScopedMalloc;
        settings->realloc = ScopedRealloc;
#if defined(DM_MEMPROFILE_PORTABLE)
        g_Free = settings->free;
        settings->free = ScopedFree;
#endif
#endif
        rmtError result = rmt_CreateGlobalInstance(&g_Remotery);
        if (result != RMT_ERROR_NONE)
        {
#if defined(DM_MEMORY_SCOPES)
            RestoreAllocator(settings);
#endif
            dmLogError("Failed to initialize Remotery: %d", result);
            return 0;
        }

        rmt_SetCurrentThreadName("Main");

        dmSpinlock::Create(&g_ProfilerLock);
        dmAtomicStoreRelease32(&g_ProfilerInitialized, 1);

        dmLogInfo("Initialized Remotery (ws://127.0.0.1:%d/rmt)", settings->port);

        return &g_Remotery;
    }

    static void DestroyListener(void* listener)
    {
        (void)listener;

        {
            DM_SPINLOCK_SCOPED_LOCK(g_ProfilerLock);
            dmAtomicStoreRelease32(&g_ProfilerInitialized, 0);
            g_DebugMemory = 0;

            if (g_Remotery)
            {
                rmt_DestroyGlobalInstance(g_Remotery);
#if defined(DM_MEMORY_SCOPES)
                RestoreAllocator(rmt_Settings());
#endif
                g_Remotery = 0;
            }
        }

        dmSpinlock::Destroy(&g_ProfilerLock);
    }

    static ProfileResult SetThreadName(void*, const char* name)
    {
        if (!IsInitialized())
            return PROFILE_RESULT_NOT_INITIALIZED;
        DM_SPINLOCK_SCOPED_LOCK(g_ProfilerLock);
        rmt_SetCurrentThreadName(name);
        return PROFILE_RESULT_OK;
    }

    static ProfileResult FrameBegin(void*)
    {
        return PROFILE_RESULT_OK;
    }

    static ProfileResult FrameEnd(void*)
    {
        if (!IsInitialized())
        {
            return PROFILE_RESULT_NOT_INITIALIZED;
        }

        // Remotery appends properties on first write. Move Debug only when new roots follow it.
        if (g_DebugMemory && g_DebugMemory->nextSibling)
        {
            rmtProperty* heap = g_DebugMemory->parent;
            rmtProperty** link = &heap->firstChild;
            while (*link != g_DebugMemory)
            {
                link = &(*link)->nextSibling;
            }

            *link = g_DebugMemory->nextSibling;
            g_DebugMemory->nextSibling = 0;
            heap->lastChild->nextSibling = g_DebugMemory;
            heap->lastChild = g_DebugMemory;
        }

        rmt_PropertySnapshotAll();
        rmt_PropertyFrameResetAll();
        return PROFILE_RESULT_OK;
    }

    static ProfileResult LogText(void*, const char* text)
    {
        if (!IsInitialized())
        {
            return PROFILE_RESULT_NOT_INITIALIZED;
        }

        rmt_LogText(text);
        return PROFILE_RESULT_OK;
    }

    static ProfileResult ScopeBegin(void* ctx, const char* name, uint64_t name_hash)
    {
        if (!IsInitialized())
        {
            return PROFILE_RESULT_NOT_INITIALIZED;
        }
        // By passing in 0 here, it will have to hash the string each time
        _rmt_BeginCPUSample(name, RMTSF_Aggregate, 0);
        return PROFILE_RESULT_OK;
    }

    static ProfileResult ScopeEnd(void* ctx, const char* name, uint64_t name_hash)
    {
        if (!IsInitialized())
        {
            return PROFILE_RESULT_NOT_INITIALIZED;
        }
        rmt_EndCPUSample();
        return PROFILE_RESULT_OK;
    }

} // namespace dmProfilerRemotery

static rmtProperty g_Properties[PROFILER_MAX_NUM_PROPERTIES];

static rmtProperty* GetPropertyFromIdx(ProfileIdx idx)
{
    return idx < PROFILER_MAX_NUM_PROPERTIES ? &g_Properties[idx] : 0;
}

#define ALLOC_PROP_AND_CHECK() \
    rmtProperty* prop = GetPropertyFromIdx(idx); \
    if (!prop) \
        return;

#define GET_PROP_AND_CHECK(IDX) \
    if (!ProfileIsInitialized()) \
        return; \
    rmtProperty* prop = GetPropertyFromIdx(IDX); \
    if (!prop) \
        return;

static void SetupProperty(rmtProperty* prop, const char* name, const char* desc, uint32_t flags, ProfileIdx parentidx)
{
    memset(prop, 0, sizeof(rmtProperty));
    prop->initialised    = RMT_FALSE;
    prop->flags          = (flags == PROFILE_PROPERTY_FRAME_RESET) ? RMT_PropertyFlags_FrameReset : RMT_PropertyFlags_NoFlags;
    prop->name           = name;
    prop->description    = desc;
    prop->parent         = GetPropertyFromIdx(parentidx);
    if (strcmp(name, "Debug") == 0 && prop->parent && prop->parent->name && strcmp(prop->parent->name, "rmtp_Tracked") == 0)
    {
        dmProfilerRemotery::g_DebugMemory = prop;
    }
}

static void ProfileCreatePropertyGroup(void*, const char* name, const char* desc, ProfileIdx idx, ProfileIdx parent)
{
    ALLOC_PROP_AND_CHECK();
    SetupProperty(prop, name, desc, RMT_PropertyFlags_NoFlags, parent);
    prop->type = RMT_PropertyType_rmtGroup;
}

static void ProfileCreatePropertyBool(void*, const char* name, const char* desc, int value, uint32_t flags, ProfileIdx idx, ProfileIdx parent)
{
    ALLOC_PROP_AND_CHECK();
    SetupProperty(prop, name, desc, flags, parent);
    prop->type           = RMT_PropertyType_rmtBool;
    prop->value          = rmtPropertyValue::MakeBool((rmtBool)value);
    prop->lastFrameValue = prop->value;
    prop->defaultValue   = prop->value;
}

static void ProfileCreatePropertyS32(void*, const char* name, const char* desc, int32_t value, uint32_t flags, ProfileIdx idx, ProfileIdx parent)
{
    ALLOC_PROP_AND_CHECK();
    SetupProperty(prop, name, desc, flags, parent);
    prop->type           = RMT_PropertyType_rmtS32;
    prop->value          = rmtPropertyValue::MakeS32(value);
    prop->lastFrameValue = prop->value;
    prop->defaultValue   = prop->value;
}

static void ProfileCreatePropertyU32(void*, const char* name, const char* desc, uint32_t value, uint32_t flags, ProfileIdx idx, ProfileIdx parent)
{
    ALLOC_PROP_AND_CHECK();
    SetupProperty(prop, name, desc, flags, parent);
    prop->type           = RMT_PropertyType_rmtU32;
    prop->value          = rmtPropertyValue::MakeU32(value);
    prop->lastFrameValue = prop->value;
    prop->defaultValue   = prop->value;
}

static void ProfileCreatePropertyF32(void*, const char* name, const char* desc, float value, uint32_t flags, ProfileIdx idx, ProfileIdx parent)
{
    ALLOC_PROP_AND_CHECK();
    SetupProperty(prop, name, desc, flags, parent);
    prop->type           = RMT_PropertyType_rmtF32;
    prop->value          = rmtPropertyValue::MakeF32(value);
    prop->lastFrameValue = prop->value;
    prop->defaultValue   = prop->value;
}

static void ProfileCreatePropertyS64(void*, const char* name, const char* desc, int64_t value, uint32_t flags, ProfileIdx idx, ProfileIdx parent)
{
    ALLOC_PROP_AND_CHECK();
    SetupProperty(prop, name, desc, flags, parent);
    prop->type           = RMT_PropertyType_rmtS64;
    prop->value          = rmtPropertyValue::MakeS64(value);
    prop->lastFrameValue = prop->value;
    prop->defaultValue   = prop->value;
}

static void ProfileCreatePropertyU64(void*, const char* name, const char* desc, uint64_t value, uint32_t flags, ProfileIdx idx, ProfileIdx parent)
{
    ALLOC_PROP_AND_CHECK();
    SetupProperty(prop, name, desc, flags, parent);
    prop->type           = RMT_PropertyType_rmtU64;
    prop->value          = rmtPropertyValue::MakeU64(value);
    prop->lastFrameValue = prop->value;
    prop->defaultValue   = prop->value;
}

static void ProfileCreatePropertyF64(void*, const char* name, const char* desc, double value, uint32_t flags, ProfileIdx idx, ProfileIdx parent)
{
    ALLOC_PROP_AND_CHECK();
    SetupProperty(prop, name, desc, flags, parent);
    prop->type           = RMT_PropertyType_rmtF64;
    prop->value          = rmtPropertyValue::MakeF64(value);
    prop->lastFrameValue = prop->value;
    prop->defaultValue   = prop->value;
}

// See _rmt_PropertySet
static void ProfilePropertySetBool(void*, ProfileIdx idx, int v)
{
    GET_PROP_AND_CHECK(idx);
    prop->value.Bool = (rmtBool)v;
    _rmt_PropertySetValue(prop);
}

static void ProfilePropertySetS32(void*, ProfileIdx idx, int32_t v)
{
    GET_PROP_AND_CHECK(idx);
    prop->value.S32 = v;
    _rmt_PropertySetValue(prop);
}

static void ProfilePropertySetU32(void*, ProfileIdx idx, uint32_t v)
{
    GET_PROP_AND_CHECK(idx);
    prop->value.U32 = v;
    _rmt_PropertySetValue(prop);
}

static void ProfilePropertySetF32(void*, ProfileIdx idx, float v)
{
    GET_PROP_AND_CHECK(idx);
    prop->value.F32 = v;
    _rmt_PropertySetValue(prop);
}

static void ProfilePropertySetS64(void*, ProfileIdx idx, int64_t v)
{
    GET_PROP_AND_CHECK(idx);
    prop->value.S64 = v;
    _rmt_PropertySetValue(prop);
}

static void ProfilePropertySetU64(void*, ProfileIdx idx, uint64_t v)
{
    GET_PROP_AND_CHECK(idx);
    prop->value.U64 = v;
    _rmt_PropertySetValue(prop);
}
static void ProfilePropertySetF64(void*, ProfileIdx idx, double v)
{
    GET_PROP_AND_CHECK(idx);
    prop->value.F64 = v;
    _rmt_PropertySetValue(prop);
}

// See _rmt_PropertyAdd
static void ProfilePropertyAddS32(void*, ProfileIdx idx, int32_t v)
{
    GET_PROP_AND_CHECK(idx);
    prop->value.S32 += v;
    rmtPropertyValue delta_value = rmtPropertyValue::MakeS32(v);
    _rmt_PropertyAddValue(prop, delta_value);
}

static void ProfilePropertyAddU32(void*, ProfileIdx idx, uint32_t v)
{
    GET_PROP_AND_CHECK(idx);
    prop->value.U32 += v;
    rmtPropertyValue delta_value = rmtPropertyValue::MakeU32(v);
    _rmt_PropertyAddValue(prop, delta_value);
}

static void ProfilePropertyAddF32(void*, ProfileIdx idx, float v)
{
    GET_PROP_AND_CHECK(idx);
    prop->value.F32 += v;
    rmtPropertyValue delta_value = rmtPropertyValue::MakeF32(v);
    _rmt_PropertyAddValue(prop, delta_value);
}

static void ProfilePropertyAddS64(void*, ProfileIdx idx, int64_t v)
{
    GET_PROP_AND_CHECK(idx);
    prop->value.S64 += v;
    rmtPropertyValue delta_value = rmtPropertyValue::MakeS64(v);
    _rmt_PropertyAddValue(prop, delta_value);
}

static void ProfilePropertyAddU64(void*, ProfileIdx idx, uint64_t v)
{
    GET_PROP_AND_CHECK(idx);
    prop->value.U64 += v;
    rmtPropertyValue delta_value = rmtPropertyValue::MakeU64(v);
    _rmt_PropertyAddValue(prop, delta_value);
}

static void ProfilePropertyAddF64(void*, ProfileIdx idx, double v)
{
    GET_PROP_AND_CHECK(idx);
    prop->value.F64 += v;
    rmtPropertyValue delta_value = rmtPropertyValue::MakeF64(v);
    _rmt_PropertyAddValue(prop, delta_value);
}

// See rmt_PropertyReset
static void ProfilePropertyReset(void*, ProfileIdx idx)
{
    GET_PROP_AND_CHECK(idx);
    if (prop->type == RMT_PropertyType_rmtGroup && strcmp(prop->name, "rmtp_Memory") == 0)
    {
        // Remotery links a property on its first write. Keep each subtree intact
        // and let the next project reattach only the totals it actually reports.
        while (prop->firstChild)
        {
            rmtProperty* child = prop->firstChild;
            prop->firstChild = child->nextSibling;
            child->nextSibling = 0;
            child->initialised = RMT_FALSE;
        }

        prop->lastChild = 0;
        return;
    }

    prop->value = prop->defaultValue;
    _rmt_PropertySetValue(prop);
}

// The name must fit in ProfileListener::m_Name, including its terminator.
static const char* g_ProfilerName = "Remotery";
static ProfileListener g_Listener = {};

struct ProfileListenerInitializer
{
    ProfileListenerInitializer()
    {
        g_Listener.m_Create = dmProfilerRemotery::CreateListener;
        g_Listener.m_Destroy = dmProfilerRemotery::DestroyListener;
        g_Listener.m_SetThreadName = dmProfilerRemotery::SetThreadName;

        g_Listener.m_FrameBegin = dmProfilerRemotery::FrameBegin;
        g_Listener.m_FrameEnd = dmProfilerRemotery::FrameEnd;
        g_Listener.m_ScopeBegin = dmProfilerRemotery::ScopeBegin;
        g_Listener.m_ScopeEnd = dmProfilerRemotery::ScopeEnd;

        g_Listener.m_LogText = dmProfilerRemotery::LogText;

        g_Listener.m_CreatePropertyGroup = ProfileCreatePropertyGroup;
        g_Listener.m_CreatePropertyBool = ProfileCreatePropertyBool;
        g_Listener.m_CreatePropertyS32 = ProfileCreatePropertyS32;
        g_Listener.m_CreatePropertyU32 = ProfileCreatePropertyU32;
        g_Listener.m_CreatePropertyF32 = ProfileCreatePropertyF32;
        g_Listener.m_CreatePropertyS64 = ProfileCreatePropertyS64;
        g_Listener.m_CreatePropertyU64 = ProfileCreatePropertyU64;
        g_Listener.m_CreatePropertyF64 = ProfileCreatePropertyF64;

        g_Listener.m_PropertySetBool = ProfilePropertySetBool;
        g_Listener.m_PropertySetS32 = ProfilePropertySetS32;
        g_Listener.m_PropertySetU32 = ProfilePropertySetU32;
        g_Listener.m_PropertySetF32 = ProfilePropertySetF32;
        g_Listener.m_PropertySetS64 = ProfilePropertySetS64;
        g_Listener.m_PropertySetU64 = ProfilePropertySetU64;
        g_Listener.m_PropertySetF64 = ProfilePropertySetF64;
        g_Listener.m_PropertyAddS32 = ProfilePropertyAddS32;
        g_Listener.m_PropertyAddU32 = ProfilePropertyAddU32;
        g_Listener.m_PropertyAddF32 = ProfilePropertyAddF32;
        g_Listener.m_PropertyAddS64 = ProfilePropertyAddS64;
        g_Listener.m_PropertyAddU64 = ProfilePropertyAddU64;
        g_Listener.m_PropertyAddF64 = ProfilePropertyAddF64;
        g_Listener.m_PropertyReset = ProfilePropertyReset;
    }
};

static ProfileListenerInitializer g_ProfileListenerInitializer;

static dmExtension::Result ProfilerRemotery_AppInitialize(dmExtension::AppParams* params)
{
    using namespace dmProfilerRemotery;

    int server_sleep = dmConfigFile::GetInt(params->m_ConfigFile, "profiler.sleep_between_server_updates", 0);
    g_ProfilerOptions_Port                      = dmConfigFile::GetInt(params->m_ConfigFile, "profiler.remotery_port", 0);
    g_ProfilerOptions_SleepBetweenServerUpdates = dmConfigFile::GetInt(params->m_ConfigFile, "profiler.remotery_sleep_between_server_updates", server_sleep);

    // Registration survives reboot even if Remotery could not start.
    if (!g_ProfilerRegistered)
    {
        ProfileRegisterProfiler(g_ProfilerName, &g_Listener);
        g_ProfilerRegistered = true;
    }
    return dmExtension::RESULT_OK;
}

static dmExtension::Result ProfilerRemotery_AppFinalize(dmExtension::AppParams* params)
{
    if (dmExtension::AppParamsGetAppExitCode(params) == dmExtension::APP_EXIT_CODE_EXIT)
    {
        // Detach before freeing samples so workers can finish their scopes during shutdown.
        ProfileUnregisterProfiler(g_ProfilerName);
        if (dmProfilerRemotery::IsInitialized())
        {
            dmProfilerRemotery::DestroyListener(g_Listener.m_Ctx);
        }

        dmProfilerRemotery::g_ProfilerRegistered = false;
    }
    return dmExtension::RESULT_OK;
}

static dmExtension::Result RegisterExtension(dmExtension::HExtension extension)
{
    dmExtension::SetAppInitializeFn(extension, ProfilerRemotery_AppInitialize);
    dmExtension::SetAppFinalizeFn(extension, ProfilerRemotery_AppFinalize);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_SCOPED_EXTENSION(ProfilerRemotery, RegisterExtension, 0, "Profiler/Remotery");
