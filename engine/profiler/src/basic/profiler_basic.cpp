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

#include <dmsdk/dlib/configfile.h>
#include <dmsdk/extension/extension.h>
#include "../profiler_private.h"
#include "../profiler_report_private.h"

#include "dlib/array.h"
#include "dlib/atomic.h"
#include "dlib/hash.h"
#include "dlib/hashtable.h"
#include "dlib/log.h"
#include "dlib/math.h"
#include "dlib/mutex.h"
#include "dlib/thread.h"
#include "dlib/time.h"
#include "dlib/profile.h"

#include <assert.h>
#include <stdio.h>

struct Property
{
    const char*             m_Name;
    const char*             m_Description;
    uint32_t                m_NameHash;
    uint32_t                m_Flags;
    ProfileIdx              m_Parent;
    ProfileIdx              m_Sibling;
    ProfileIdx              m_FirstChild;
    ProfilePropertyValue    m_DefaultValue;
    ProfilePropertyType     m_Type;
};

struct PropertyData
{
    ProfilePropertyValue    m_Value;
    ProfilePropertyValue    m_PeakValue;
    uint8_t                 m_Used : 1;
};

struct Sample
{
    Sample*  m_Parent;
    Sample*  m_Sibling;
    Sample*  m_FirstChild;
    Sample*  m_LastIndexedChild; // Tail of the sibling list once indexed
    uint64_t m_Start;          // Start time for first sample (in microseconds)
    uint64_t m_TempStart;      // Start time for sub sample
    uint64_t m_Length;         // Elapsed time in microseconds
    uint64_t m_LengthChildren; // Elapsed time in children in microseconds
    uint32_t m_NameHash;       // faster access to name hash
    uint32_t m_CallCount;      // Number of times this scope was called
};

///////////////////////////////////////////////////////////////////////////////////////////////

// Properties are initialized at global scope, so we put them in a preallocated static array
// to avoid dynamic allocations or other setup issues
static int32_atomic_t g_PropertyInitialized = 0;
static const uint32_t g_MaxPropertyCount = 256;
static uint32_t       g_MaxSampleCount = 4096;
static const uint32_t g_SamplePageSize = 256;
static Property       g_Properties[g_MaxPropertyCount];
static PropertyData   g_PropertyData[g_MaxPropertyCount];
static bool           g_PeakTrackingEnabled = false; // Protected by g_Lock.

// At global scope as they can be set before the profiler is started.
// Changes while profiling must hold g_Lock, like the callback invocations.
static dmProfiler::FSampleTreeCallback   g_SampleTreeCallback = 0;
static void*                             g_SampleTreeCallbackCtx = 0;
static dmProfiler::FPropertyTreeCallback g_PropertyTreeCallback = 0;
static void*                             g_PropertyTreeCallbackCtx = 0;

// Synchronization
static dmThread::TlsKey       g_TlsKey = dmThread::AllocTls();
static int32_atomic_t         g_ThreadCount = 0;
static int32_atomic_t         g_ProfileInitialized = 0;
static dmMutex::HMutex        g_Lock = 0;

static struct ProfileContext* g_ProfileContext = 0;

///////////////////////////////////////////////////////////////////////////////////////////////
// UTILS

static inline uint32_t HashString32(const char* name)
{
    return dmHashBufferNoReverse32(name, strlen(name));
}

static inline bool IsValidIndex(ProfileIdx idx)
{
    return idx != PROFILE_PROPERTY_INVALID_IDX;
}

///////////////////////////////////////////////////////////////////////////////////////////////
// ThreadData

struct ChildSampleKey
{
    const Sample* m_Parent;
    uint32_t      m_NameHash;

    bool operator==(const ChildSampleKey& other) const
    {
        return m_Parent == other.m_Parent && m_NameHash == other.m_NameHash;
    }

    uint32_t operator%(uint32_t buckets) const
    {
        return (m_NameHash ^ (uint32_t)((uintptr_t)m_Parent >> 3)) % buckets;
    }

};

typedef dmHashTable<ChildSampleKey, Sample*> ChildIndex;
static const uint32_t g_ChildIndexThreshold = 16;

static void ResetThreadData(struct ThreadData* td);

// We use one instance of ThreadData per thread, keeping track of it's sample scopes
struct ThreadData
{
    Sample           m_Root;
    Sample*          m_CurrentSample;
    ChildIndex*      m_ChildIndex;
    dmArray<Sample*> m_SamplePages;
    uint32_t         m_SampleCount;
    uint32_t         m_MaxSampleCount;
    int32_t          m_ThreadId;
    uint32_t         m_SkippedScopeDepth;
    ProfileResult    m_SkippedScopeResult;

    ThreadData(int32_t thread_id)
        : m_ThreadId(thread_id)
    {
        memset(this, 0, sizeof(*this));
        m_Root.m_NameHash = HashString32("Root");
        // App reinitialization only changes the limit for newly profiled threads.
        m_MaxSampleCount = g_MaxSampleCount;

        ResetThreadData(this);
    }

    ~ThreadData()
    {
        delete m_ChildIndex;
        for (uint32_t i = 0; i < m_SamplePages.Size(); ++i)
        {
            delete[] m_SamplePages[i];
        }
    }
};

static Sample* AllocateNewSample(ThreadData* td)
{
    if (td->m_SampleCount == td->m_MaxSampleCount)
    {
        return 0;
    }

    uint32_t page = td->m_SampleCount / g_SamplePageSize;
    if (page == td->m_SamplePages.Size())
    {
        if (td->m_SamplePages.Full())
        {
            td->m_SamplePages.OffsetCapacity(4);
        }
        // Growing the page directory must not move samples referenced by the tree.
        uint32_t count = dmMath::Min(g_SamplePageSize, td->m_MaxSampleCount - td->m_SampleCount);
        td->m_SamplePages.Push(new Sample[count]);
    }

    Sample* sample = &td->m_SamplePages[page][td->m_SampleCount % g_SamplePageSize];
    ++td->m_SampleCount;
    return sample;
}

static void ResetThreadData(ThreadData* td)
{
    // Reuse allocated pages after each completed tree.
    td->m_SampleCount = 0;
    td->m_Root.m_FirstChild = 0;
    td->m_Root.m_LastIndexedChild = 0;
    if (td->m_ChildIndex && !td->m_ChildIndex->Empty())
    {
        // The next tree can reuse the same sample addresses.
        td->m_ChildIndex->Clear();
    }

    td->m_CurrentSample = &td->m_Root;
    td->m_SkippedScopeDepth = 0;
}

///////////////////////////////////////////////////////////////////////////////////////////////
// PROFILE CONTEXT

static void DeleteThreadDataFn(void* context, const uint32_t* key, ThreadData** td)
{
    delete *td;
}

static void DeleteStringFn(void* context, const uint32_t* key, const char** str)
{
    free((void*)*str);
}

struct ProfileName
{
    const char* m_Name;
    uint32_t    m_LabelHash;
};

static void DeleteProfileNameFn(void* context, const uint32_t* key, ProfileName* name)
{
    free((void*)name->m_Name);
}

struct ProfileContext
{
    dmHashTable32<ProfileName>  m_Names;
    dmHashTable32<const char*> m_ThreadNames;
    dmHashTable32<ThreadData*> m_ThreadData;

    ProfileContext()
    {
    }

    ~ProfileContext()
    {
        m_ThreadData.Iterate(DeleteThreadDataFn, (void*)0);
        m_ThreadData.Clear();

        m_Names.Iterate(DeleteProfileNameFn, (void*)0);
        m_Names.Clear();

        m_ThreadNames.Iterate(DeleteStringFn, (void*)0);
        m_ThreadNames.Clear();
    }
};

static bool IsProfileInitialized()
{
    return dmAtomicLoadAcquire32(&g_ProfileInitialized) != 0;
}

///////////////////////////////////////////////////////////////////////////////////////////////

#define CHECK_INITIALIZED() \
    if (!IsProfileInitialized()) \
        return;

#define CHECK_INITIALIZED_RETVAL(RETVAL) \
    if (!IsProfileInitialized()) \
        return RETVAL;

///////////////////////////////////////////////////////////////////////////////////////////////

static const char* GetNameFromHash(uint32_t name_hash)
{
    CHECK_INITIALIZED_RETVAL("null");
    DM_MUTEX_SCOPED_LOCK(g_Lock);
    const ProfileName* name = g_ProfileContext->m_Names.Get(name_hash);
    return name != 0 ? name->m_Name : "null";
}

static uint32_t GetOrCacheNameHash(const char* name, uint32_t* pname_hash)
{
    if (pname_hash)
    {
        uint32_t name_hash = *pname_hash;
        if (!name_hash)
        {
            *pname_hash = HashString32(name);
        }
        return *pname_hash;
    }
    return HashString32(name); // No cache to store it in, so we have to recalculate each time
}

static uint32_t InternalizeName(const char* original, uint32_t* pname_hash)
{
    uint32_t name_hash = GetOrCacheNameHash(original, pname_hash);

    if (g_ProfileContext->m_Names.Full())
    {
        uint32_t cap = g_ProfileContext->m_Names.Capacity() + 64;
        g_ProfileContext->m_Names.SetCapacity((cap * 2) / 3, cap);
    }

    const ProfileName* existing = g_ProfileContext->m_Names.Get(name_hash);
    if (existing)
    {
        return name_hash;
    }

    ProfileName name;
    name.m_Name = strdup(original);
    // Scope IDs may contain the low bits of a cached 64-bit hash.
    name.m_LabelHash = HashString32(original);
    g_ProfileContext->m_Names.Put(name_hash, name);
    return name_hash;
}

///////////////////////////////////////
// PROPERTIES

static Property*     GetPropertyFromIdx(ProfileIdx idx);
static PropertyData* GetPropertyDataFromIdx(ProfileIdx idx);

// Invoked when first property is initialized
static void PropertyInitialize()
{
    if (dmAtomicIncrement32(&g_PropertyInitialized) != 0)
        return;

    memset(g_Properties, 0, sizeof(g_Properties));
    memset(g_PropertyData, 0, sizeof(g_PropertyData));

    g_Lock = dmMutex::New();

    g_Properties[0].m_Name = "Root";
    g_Properties[0].m_NameHash = dmHashString32(g_Properties[0].m_Name);
    g_Properties[0].m_Type = PROFILE_PROPERTY_TYPE_GROUP;
    g_Properties[0].m_Parent = PROFILE_PROPERTY_INVALID_IDX;
    g_Properties[0].m_FirstChild = PROFILE_PROPERTY_INVALID_IDX;
    g_Properties[0].m_Sibling = PROFILE_PROPERTY_INVALID_IDX;
    g_PropertyData[0].m_Used = 1; // used == 0, means we won't traverse it during display
}

static void UpdatePropertyPeak(Property* prop, PropertyData* data)
{
    if (!g_PeakTrackingEnabled)
    {
        return;
    }

    switch (prop->m_Type)
    {
        case PROFILE_PROPERTY_TYPE_BOOL:
        {
            data->m_PeakValue.m_Bool = dmMath::Max(data->m_Value.m_Bool, data->m_PeakValue.m_Bool);
            break;
        }
        case PROFILE_PROPERTY_TYPE_S32:
        {
            data->m_PeakValue.m_S32 = dmMath::Max(data->m_Value.m_S32, data->m_PeakValue.m_S32);
            break;
        }
        case PROFILE_PROPERTY_TYPE_U32:
        {
            data->m_PeakValue.m_U32 = dmMath::Max(data->m_Value.m_U32, data->m_PeakValue.m_U32);
            break;
        }
        case PROFILE_PROPERTY_TYPE_F32:
        {
            data->m_PeakValue.m_F32 = dmMath::Max(data->m_Value.m_F32, data->m_PeakValue.m_F32);
            break;
        }
        case PROFILE_PROPERTY_TYPE_S64:
        {
            data->m_PeakValue.m_S64 = dmMath::Max(data->m_Value.m_S64, data->m_PeakValue.m_S64);
            break;
        }
        case PROFILE_PROPERTY_TYPE_U64:
        {
            data->m_PeakValue.m_U64 = dmMath::Max(data->m_Value.m_U64, data->m_PeakValue.m_U64);
            break;
        }
        case PROFILE_PROPERTY_TYPE_F64:
        {
            data->m_PeakValue.m_F64 = dmMath::Max(data->m_Value.m_F64, data->m_PeakValue.m_F64);
            break;
        }
        default:
        {
            break;
        }
    }
}

// Each enabled run starts from defaults without retaining values from a previous game.
static void SetPeakTrackingEnabled(bool enabled)
{
    DM_MUTEX_SCOPED_LOCK(g_Lock);
    g_PeakTrackingEnabled = enabled;
    if (enabled)
    {
        for (uint32_t i = 0; i < g_MaxPropertyCount; ++i)
        {
            g_PropertyData[i].m_Value = g_Properties[i].m_DefaultValue;
            g_PropertyData[i].m_PeakValue = g_Properties[i].m_DefaultValue;
        }
    }
}

// Retain the completed run's peaks until app-finalize, even if another profiler finalized first.
static uint32_t GetPropertyPeaks(dmProfiler::ProfilePropertyPeak* peaks, uint32_t capacity)
{
    DM_MUTEX_SCOPED_LOCK(g_Lock);
    if (!g_PeakTrackingEnabled)
    {
        return 0;
    }

    uint32_t count = 0;
    for (uint32_t i = 0; i < g_MaxPropertyCount && count < capacity; ++i)
    {
        const Property* prop = &g_Properties[i];
        if (!prop->m_Name || prop->m_Type == PROFILE_PROPERTY_TYPE_GROUP)
        {
            continue;
        }

        dmProfiler::ProfilePropertyPeak* peak = &peaks[count++];
        peak->m_Name = prop->m_Name;
        peak->m_Desc = prop->m_Description;
        peak->m_Type = prop->m_Type;
        peak->m_Value = g_PropertyData[i].m_PeakValue;
    }

    return count;
}

static void ResetProperties(ProfileContext* ctx)
{
    for (uint32_t i = 0; i < g_MaxPropertyCount; ++i)
    {
        Property* prop = &g_Properties[i];
        PropertyData* data = &g_PropertyData[i];
        data->m_Used = prop->m_Type == PROFILE_PROPERTY_TYPE_GROUP ? 1 : 0;

        if ((prop->m_Flags & PROFILE_PROPERTY_FRAME_RESET) == PROFILE_PROPERTY_FRAME_RESET)
        {
            data->m_Value = prop->m_DefaultValue;
            UpdatePropertyPeak(prop, data);
        }
    }
}

// static void DebugProperties(int indent, Property* prop)
// {
//     Property* parent = GetPropertyFromIdx(prop->m_Parent);

//     for (int i = 0; i < indent; ++i)
//         printf("  ");
//     printf("Property: '%s'  parent: '%s'\n", prop->m_Name, parent ? parent->m_Name : "-");

//     ProfileIdx   idx = prop->m_FirstChild;
//     while (IsValidIndex(idx))
//     {
//         Property* child = GetPropertyFromIdx(idx);
//         assert(child != 0);
//         DebugProperties(indent + 1, child);

//         idx = child->m_Sibling;
//     }
// }

// static void DebugSamples(int indent, Sample* sample)
// {
//     for (int i = 0; i < indent; ++i)
//         printf("  ");
//     printf("'%s'  length: %.3f ms  #%u\n", GetNameFromHash(sample->m_NameHash), sample->m_Length / 1000.0f, sample->m_CallCount);

//     Sample* child = sample->m_FirstChild;
//     while (child)
//     {
//         DebugSamples(indent + 1, child);
//         child = child->m_Sibling;
//     }
// }

///////////////////////////////////////////////////////////////////////////////////////////////
// Threads

static int32_t GetThreadId()
{
    void* tls_data = (ThreadData*)dmThread::GetTlsValue(g_TlsKey);
    if (tls_data == 0)
    {
        // NOTE: We store thread_id + 1. Otherwise we can't differentiate between thread-id 0 and not initialized
        int32_t next_thread_id = dmAtomicIncrement32(&g_ThreadCount) + 1;
        tls_data = (void*)((uintptr_t)next_thread_id);
        dmThread::SetTlsValue(g_TlsKey, tls_data);
    }

    intptr_t thread_id = ((intptr_t)tls_data) - 1;
    assert(thread_id >= 0);
    return (int32_t)thread_id;
}

// The caller holds g_Lock.
static const char* GetThreadNameNoLock(int32_t thread_id)
{
    const char** pname = g_ProfileContext->m_ThreadNames.Get(thread_id);
    return pname != 0 ? *pname : "null";
}

static ThreadData* GetOrCreateThreadData(ProfileContext* ctx, int32_t thread_id)
{
    ThreadData** pdata = ctx->m_ThreadData.Get(thread_id);
    if (pdata)
        return *pdata;

    ThreadData* td = new ThreadData(thread_id);

    if (ctx->m_ThreadData.Full())
    {
        uint32_t cap = ctx->m_ThreadData.Capacity() + 16;
        ctx->m_ThreadData.SetCapacity((cap * 2) / 3, cap);
    }
    ctx->m_ThreadData.Put(thread_id, td);
    return td;
}

///////////////////////////////////////////////////////////////////////////////////////////////

static void IndexChild(ChildIndex* index, Sample* sample)
{
    if (index->Full())
    {
        uint32_t cap = index->Capacity();
        index->SetCapacity(cap ? cap * 2 : 32);
    }

    ChildSampleKey key = { sample->m_Parent, sample->m_NameHash };
    index->Put(key, sample);
}

static Sample* AllocateSample(ThreadData* td, uint32_t name_hash)
{
    Sample* parent = td->m_CurrentSample;
    Sample* sample = parent->m_FirstChild;
    if (!sample || sample->m_NameHash != name_hash)
    {
        Sample* last_child = parent->m_LastIndexedChild;
        uint32_t child_count = 0;
        if (last_child)
        {
            ChildSampleKey key = { parent, name_hash };
            Sample** existing = td->m_ChildIndex->Get(key);
            sample = existing ? *existing : 0;
        }
        else
        {
            while (sample && sample->m_NameHash != name_hash)
            {
                last_child = sample;
                sample = sample->m_Sibling;
                ++child_count;
            }
        }

        if (!sample)
        {
            sample = AllocateNewSample(td);
            if (!sample)
            {
                return 0;
            }

            memset(sample, 0, sizeof(Sample));
            sample->m_NameHash = name_hash;
            sample->m_Parent = parent;
            if (last_child)
            {
                last_child->m_Sibling = sample;
            }
            else
            {
                parent->m_FirstChild = sample;
            }

            // Keep the sibling order for traversal when a wide list starts using the index.
            if (parent->m_LastIndexedChild)
            {
                IndexChild(td->m_ChildIndex, sample);
                parent->m_LastIndexedChild = sample;
            }
            else if (child_count == g_ChildIndexThreshold)
            {
                if (!td->m_ChildIndex)
                {
                    td->m_ChildIndex = new ChildIndex;
                }

                for (Sample* child = parent->m_FirstChild; child; child = child->m_Sibling)
                {
                    IndexChild(td->m_ChildIndex, child);
                }

                parent->m_LastIndexedChild = sample;
            }
        }
    }

    sample->m_CallCount++;
    td->m_CurrentSample = sample;
    return sample;
}

namespace dmProfiler
{
    void SetSampleTreeCallback(void* ctx, FSampleTreeCallback callback)
    {
        // The lock is optional before initialization, when no samples can be emitted.
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_Lock);
        g_SampleTreeCallback = callback;
        g_SampleTreeCallbackCtx = ctx;
    }

    void SetPropertyTreeCallback(void* ctx, FPropertyTreeCallback callback)
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_Lock);
        g_PropertyTreeCallback = callback;
        g_PropertyTreeCallbackCtx = ctx;
    }

    SampleIterator::SampleIterator()
        : m_Sample(0)
        , m_IteratorImpl(0)
    {
    }

    SampleIterator::~SampleIterator()
    {
    }

    SampleIterator* SampleIterateChildren(HSample hsample, SampleIterator* iter)
    {
        Sample* sample = (Sample*)hsample;
        iter->m_Sample = 0;
        iter->m_IteratorImpl = (void*)sample->m_FirstChild;
        return iter;
    }

    bool SampleIterateNext(SampleIterator* iter)
    {
        Sample* sample = (Sample*)iter->m_IteratorImpl;
        if (!sample)
            return false;

        iter->m_Sample = sample;
        iter->m_IteratorImpl = sample->m_Sibling;
        return true;
    }

    uint32_t SampleGetNameHash(HSample hsample)
    {
        CHECK_INITIALIZED_RETVAL(0);
        DM_MUTEX_SCOPED_LOCK(g_Lock);
        Sample* sample = (Sample*)hsample;
        const ProfileName* name = g_ProfileContext->m_Names.Get(sample->m_NameHash);
        static const uint32_t null_name_hash = HashString32("null");
        return name != 0 ? name->m_LabelHash : null_name_hash;
    }

    const char* SampleGetName(HSample hsample)
    {
        Sample* sample = (Sample*)hsample;
        return GetNameFromHash(sample->m_NameHash);
    }

    uint64_t SampleGetStart(HSample hsample)
    {
        Sample* sample = (Sample*)hsample;
        return sample->m_Start;
    }

    uint64_t SampleGetTime(HSample hsample)
    {
        Sample* sample = (Sample*)hsample;
        return sample->m_Length;
    }

    uint64_t SampleGetSelfTime(HSample hsample)
    {
        Sample* sample = (Sample*)hsample;
        return dmMath::Max((uint64_t)0, sample->m_Length - sample->m_LengthChildren);
    }

    uint32_t SampleGetCallCount(HSample hsample)
    {
        Sample* sample = (Sample*)hsample;
        return sample->m_CallCount;
    }

    uint32_t SampleGetColor(HSample hsample)
    {
        return 0;
    }

    // *******************************************************************

    PropertyIterator::PropertyIterator()
        : m_Property(0)
        , m_IteratorImpl(0)
    {
    }

    PropertyIterator::~PropertyIterator()
    {
    }

#define CHECK_HPROPERTY(HPROP) \
    uint32_t        idx  = (uint32_t)(uintptr_t)HPROP; \
    PropertyData*   data = GetPropertyDataFromIdx(idx); \
    Property*       prop = GetPropertyFromIdx(idx); \
    (void)data; (void)prop;

    PropertyIterator* PropertyIterateChildren(HProperty hproperty, PropertyIterator* iter)
    {
        CHECK_HPROPERTY(hproperty);
        iter->m_Property = 0;
        iter->m_IteratorImpl = (void*)(uintptr_t)PROFILE_PROPERTY_INVALID_IDX;
        if (data->m_Used)
        {
            iter->m_IteratorImpl = (void*)(uintptr_t)prop->m_FirstChild;
        }
        return iter;
    }

    bool PropertyIterateNext(PropertyIterator* iter)
    {
        ProfileIdx idx = (ProfileIdx)(uintptr_t)iter->m_IteratorImpl;
        if (!IsValidIndex(idx))
            return false;

        Property* prop = GetPropertyFromIdx(idx);
        iter->m_Property = (void*)(uintptr_t)idx;
        iter->m_IteratorImpl = (void*)(uintptr_t)prop->m_Sibling;
        return true;
    }

    // Property accessors

    uint32_t PropertyGetNameHash(HProperty hproperty)
    {
        CHECK_HPROPERTY(hproperty)
        return prop->m_NameHash;
    }

    const char* PropertyGetName(HProperty hproperty)
    {
        CHECK_HPROPERTY(hproperty)
        return prop->m_Name;
    }

    const char* PropertyGetDesc(HProperty hproperty)
    {
        CHECK_HPROPERTY(hproperty)
        return prop->m_Description;
    }

    ProfilePropertyType PropertyGetType(HProperty hproperty)
    {
        CHECK_HPROPERTY(hproperty)
        return prop->m_Type;
    }

    ProfilePropertyValue PropertyGetValue(HProperty hproperty)
    {
        CHECK_HPROPERTY(hproperty)
        return data->m_Value;
    }

    // *******************************************************************

} // namespace dmProfiler

// ***************************************************************************************************************
// Listener api

static ProfileResult SetThreadName(void* ctx, const char* name)
{
    (void)ctx;
    PropertyInitialize();
    CHECK_INITIALIZED_RETVAL(PROFILE_RESULT_NOT_INITIALIZED);
    DM_MUTEX_SCOPED_LOCK(g_Lock);
    int32_t      thread_id = GetThreadId();
    const char** existing = g_ProfileContext->m_ThreadNames.Get(thread_id);
    if (existing)
    {
        free((void*)*existing);
    }

    if (g_ProfileContext->m_ThreadNames.Full())
    {
        uint32_t cap = g_ProfileContext->m_ThreadNames.Capacity() + 32;
        g_ProfileContext->m_ThreadNames.SetCapacity((cap * 2) / 3, cap);
    }
    g_ProfileContext->m_ThreadNames.Put(thread_id, strdup(name));
    return PROFILE_RESULT_OK;
}

static ProfileResult ThreadExited(void* ctx)
{
    (void)ctx;
    void* data = dmThread::GetTlsValue(g_TlsKey);
    if (!data)
    {
        return PROFILE_RESULT_OK;
    }
    dmThread::SetTlsValue(g_TlsKey, 0);

    DM_MUTEX_SCOPED_LOCK(g_Lock);
    int32_t thread_id = (int32_t)((uintptr_t)data - 1);
    ThreadData** td = g_ProfileContext->m_ThreadData.Get(thread_id);
    if (td)
    {
        delete *td;
        g_ProfileContext->m_ThreadData.Erase(thread_id);
    }

    const char** name = g_ProfileContext->m_ThreadNames.Get(thread_id);
    if (name)
    {
        free((void*)*name);
        g_ProfileContext->m_ThreadNames.Erase(thread_id);
    }
    return PROFILE_RESULT_OK;
}

static void* CreateListener()
{
    assert(!IsProfileInitialized());
    g_ProfileContext = new ProfileContext;

    g_PeakTrackingEnabled = false;
    dmAtomicIncrement32(&g_ProfileInitialized);

    SetThreadName(g_ProfileContext, "Main");

    return (void*)g_ProfileContext;
}

static void DestroyListener(void* listener)
{
    CHECK_INITIALIZED();
    {
        DM_MUTEX_SCOPED_LOCK(g_Lock);
        dmAtomicDecrement32(&g_ProfileInitialized);

        delete g_ProfileContext;
        g_ProfileContext = 0;
    }
}

static ProfileResult FrameBegin(void* ctx)
{
    (void)ctx;
    CHECK_INITIALIZED_RETVAL(PROFILE_RESULT_NOT_INITIALIZED);
    DM_MUTEX_SCOPED_LOCK(g_Lock);
    return PROFILE_RESULT_OK;
}

static ProfileResult FrameEnd(void* ctx)
{
    (void)ctx;
    CHECK_INITIALIZED_RETVAL(PROFILE_RESULT_NOT_INITIALIZED);
    DM_MUTEX_SCOPED_LOCK(g_Lock);

    // For each top property
    if (g_PropertyTreeCallback)
        g_PropertyTreeCallback(g_PropertyTreeCallbackCtx, 0); // 0 being the root index

    ResetProperties(g_ProfileContext);
    return PROFILE_RESULT_OK;
}

static ProfileResult ScopeBegin(void* ctx, const char* name, uint64_t name_hash)
{
    (void)ctx;
    CHECK_INITIALIZED_RETVAL(PROFILE_RESULT_NOT_INITIALIZED);
    DM_MUTEX_SCOPED_LOCK(g_Lock);

    ThreadData* td = GetOrCreateThreadData(g_ProfileContext, GetThreadId());
    if (td->m_SkippedScopeDepth != 0)
    {
        ++td->m_SkippedScopeDepth;
        return td->m_SkippedScopeResult;
    }

    // Decide whether to record at the root so a callback change cannot leave
    // the stack with a mixture of recorded and skipped scopes.
    if (!g_SampleTreeCallback && td->m_CurrentSample == &td->m_Root)
    {
        td->m_SkippedScopeDepth = 1;
        td->m_SkippedScopeResult = PROFILE_RESULT_OK;
        return PROFILE_RESULT_OK;
    }

    uint64_t tstart = dmTime::GetMonotonicTime();
    uint32_t sample_name_hash = GetOrCacheNameHash(name, (uint32_t*)&name_hash);
    Sample* sample = AllocateSample(td, sample_name_hash); // Adds it to the thread data
    if (!sample)
    {
        // Once the sample pool is exhausted we skip nested scopes until the stack is balanced
        // again, instead of linking a shared sentinel node into the sample tree.
        td->m_SkippedScopeDepth = 1;
        td->m_SkippedScopeResult = PROFILE_RESULT_OUT_OF_SAMPLES;
        return PROFILE_RESULT_OUT_OF_SAMPLES;
    }

    InternalizeName(name, &sample_name_hash);

    if (sample->m_CallCount > 1) // we want to preserve the real start of this sample
        sample->m_TempStart = tstart;
    else
        sample->m_Start = tstart;

    return PROFILE_RESULT_OK;
}

static ProfileResult ScopeEnd(void* ctx, const char* name, uint64_t name_hash)
{
    (void)ctx;
    CHECK_INITIALIZED_RETVAL(PROFILE_RESULT_NOT_INITIALIZED);
    DM_MUTEX_SCOPED_LOCK(g_Lock);

    ThreadData* td = GetOrCreateThreadData(g_ProfileContext, GetThreadId());
    if (td->m_SkippedScopeDepth != 0)
    {
        --td->m_SkippedScopeDepth;
        return PROFILE_RESULT_OK;
    }

    uint64_t    end = dmTime::GetMonotonicTime();

    Sample*     sample = td->m_CurrentSample;

    uint64_t    length = 0;
    if (sample->m_CallCount > 1)
        length = dmMath::Max(end - sample->m_TempStart, (uint64_t)0);
    else
        length = dmMath::Max(end - sample->m_Start, (uint64_t)0);

    sample->m_Length += (uint32_t)length;

    if (sample->m_Parent)
    {
        sample->m_Parent->m_LengthChildren += length;
    }

    td->m_CurrentSample = sample->m_Parent;
    assert(td->m_CurrentSample != 0);

    if (td->m_CurrentSample == &td->m_Root)
    {
        // We've closed a top scope (there may be several) on this thread and are ready to present the info
        if (g_SampleTreeCallback)
        {
            // TODO: ability to show the other threads
            // Note: the rest of the threads make their own calls to this callback
            int32_t     thread_id = GetThreadId();
            ThreadData* td = GetOrCreateThreadData(g_ProfileContext, thread_id);
            td->m_Root.m_Length = td->m_Root.m_LengthChildren;
            Sample* sibling = td->m_Root.m_FirstChild;
            while (sibling)
            {
                g_SampleTreeCallback(g_SampleTreeCallbackCtx, GetThreadNameNoLock(thread_id), sibling);
                sibling = sibling->m_Sibling;
            }
        }

        ResetThreadData(td);
    }

    return PROFILE_RESULT_OK;
}

// ***************************************************************************************************************
// Properties

static Property* AllocateProperty(ProfileIdx idx)
{
    DM_MUTEX_SCOPED_LOCK(g_Lock);
    if (idx >= g_MaxPropertyCount)
        return 0;
    return &g_Properties[idx];
}

static Property* GetPropertyFromIdx(ProfileIdx idx)
{
    if (!IsValidIndex(idx))
        return 0;
    DM_MUTEX_SCOPED_LOCK(g_Lock);
    return &g_Properties[idx];
}

static PropertyData* GetPropertyDataFromIdx(ProfileIdx idx)
{
    if (!IsValidIndex(idx))
        return 0;
    if (idx >= g_MaxPropertyCount)
        return 0;
    return &g_PropertyData[idx];
}

#define ALLOC_PROP_AND_CHECK() \
    PropertyInitialize(); \
    DM_MUTEX_SCOPED_LOCK(g_Lock); \
    Property* prop = AllocateProperty(idx); \
    if (!prop) \
        return

#define GET_PROPDATA_AND_CHECK(IDX) \
    if (!IsProfileInitialized()) \
        return; \
    DM_MUTEX_SCOPED_LOCK(g_Lock); \
    PropertyData* data = GetPropertyDataFromIdx(IDX); \
    if (!data) \
        return;

static void SetupProperty(Property* prop, ProfileIdx idx, const char* name, const char* desc, uint32_t flags, ProfileIdx parentidx)
{
    memset(prop, 0, sizeof(Property));
    prop->m_Flags = flags;
    prop->m_Name = name;
    prop->m_NameHash = dmHashString32(name);
    prop->m_Description = desc;
    prop->m_FirstChild = PROFILE_PROPERTY_INVALID_IDX;
    prop->m_Sibling = PROFILE_PROPERTY_INVALID_IDX;
    prop->m_Parent = parentidx;

    // TODO: append them last so that they'll render in the same order they were registered
    Property* parent = GetPropertyFromIdx(prop->m_Parent);
    if (parent)
    {
        prop->m_Sibling = parent->m_FirstChild;
        parent->m_FirstChild = idx;
    }
    if (prop->m_Parent == 0)
    {
        assert(idx != 0);
    }
}

static void ProfileCreatePropertyGroup(void* ctx, const char* name, const char* desc, ProfileIdx idx, ProfileIdx parent)
{
    ALLOC_PROP_AND_CHECK();
    SetupProperty(prop, idx, name, desc, 0, parent);
    prop->m_Type = PROFILE_PROPERTY_TYPE_GROUP;
}

static void ProfileCreatePropertyBool(void* ctx, const char* name, const char* desc, int value, uint32_t flags, ProfileIdx idx, ProfileIdx parent)
{
    ALLOC_PROP_AND_CHECK();
    SetupProperty(prop, idx, name, desc, flags, parent);
    prop->m_DefaultValue.m_Bool = (bool)value;
    prop->m_Type = PROFILE_PROPERTY_TYPE_BOOL;
    g_PropertyData[idx].m_Value = prop->m_DefaultValue;
    g_PropertyData[idx].m_PeakValue = prop->m_DefaultValue;
}

static void ProfileCreatePropertyS32(void* ctx, const char* name, const char* desc, int32_t value, uint32_t flags, ProfileIdx idx, ProfileIdx parent)
{
    ALLOC_PROP_AND_CHECK();
    SetupProperty(prop, idx, name, desc, flags, parent);
    prop->m_DefaultValue.m_S32 = value;
    prop->m_Type = PROFILE_PROPERTY_TYPE_S32;
    g_PropertyData[idx].m_Value = prop->m_DefaultValue;
    g_PropertyData[idx].m_PeakValue = prop->m_DefaultValue;
}

static void ProfileCreatePropertyU32(void* ctx, const char* name, const char* desc, uint32_t value, uint32_t flags, ProfileIdx idx, ProfileIdx parent)
{
    ALLOC_PROP_AND_CHECK();
    SetupProperty(prop, idx, name, desc, flags, parent);
    prop->m_DefaultValue.m_U32 = value;
    prop->m_Type = PROFILE_PROPERTY_TYPE_U32;
    g_PropertyData[idx].m_Value = prop->m_DefaultValue;
    g_PropertyData[idx].m_PeakValue = prop->m_DefaultValue;
}

static void ProfileCreatePropertyF32(void* ctx, const char* name, const char* desc, float value, uint32_t flags, ProfileIdx idx, ProfileIdx     parent)
{
    ALLOC_PROP_AND_CHECK();
    SetupProperty(prop, idx, name, desc, flags, parent);
    prop->m_DefaultValue.m_F32 = value;
    prop->m_Type = PROFILE_PROPERTY_TYPE_F32;
    g_PropertyData[idx].m_Value = prop->m_DefaultValue;
    g_PropertyData[idx].m_PeakValue = prop->m_DefaultValue;
}

static void ProfileCreatePropertyS64(void* ctx, const char* name, const char* desc, int64_t value, uint32_t flags, ProfileIdx idx, ProfileIdx parent)
{
    ALLOC_PROP_AND_CHECK();
    SetupProperty(prop, idx, name, desc, flags, parent);
    prop->m_DefaultValue.m_S64 = value;
    prop->m_Type = PROFILE_PROPERTY_TYPE_S64;
    g_PropertyData[idx].m_Value = prop->m_DefaultValue;
    g_PropertyData[idx].m_PeakValue = prop->m_DefaultValue;
}

static void ProfileCreatePropertyU64(void* ctx, const char* name, const char* desc, uint64_t value, uint32_t flags, ProfileIdx idx, ProfileIdx parent)
{
    ALLOC_PROP_AND_CHECK();
    SetupProperty(prop, idx, name, desc, flags, parent);
    prop->m_DefaultValue.m_U64 = value;
    prop->m_Type = PROFILE_PROPERTY_TYPE_U64;
    g_PropertyData[idx].m_Value = prop->m_DefaultValue;
    g_PropertyData[idx].m_PeakValue = prop->m_DefaultValue;
}

static void ProfileCreatePropertyF64(void* ctx, const char* name, const char* desc, double value, uint32_t flags, ProfileIdx idx, ProfileIdx parent)
{
    ALLOC_PROP_AND_CHECK();
    SetupProperty(prop, idx, name, desc, flags, parent);
    prop->m_DefaultValue.m_F64 = value;
    prop->m_Type = PROFILE_PROPERTY_TYPE_F64;
    g_PropertyData[idx].m_Value = prop->m_DefaultValue;
    g_PropertyData[idx].m_PeakValue = prop->m_DefaultValue;
}

static void ProfilePropertySetBool(void* ctx, ProfileIdx idx, int v)
{
    (void)ctx;
    GET_PROPDATA_AND_CHECK(idx);
    data->m_Value.m_Bool = v;
    data->m_Used = 1;
    UpdatePropertyPeak(&g_Properties[idx], data);
}

static void ProfilePropertySetS32(void* ctx, ProfileIdx idx, int32_t v)
{
    (void)ctx;
    GET_PROPDATA_AND_CHECK(idx);
    data->m_Value.m_S32 = v;
    data->m_Used = 1;
    UpdatePropertyPeak(&g_Properties[idx], data);
}

static void ProfilePropertySetU32(void* ctx, ProfileIdx idx, uint32_t v)
{
    (void)ctx;
    GET_PROPDATA_AND_CHECK(idx);
    data->m_Value.m_U32 = v;
    data->m_Used = 1;
    UpdatePropertyPeak(&g_Properties[idx], data);
}

static void ProfilePropertySetF32(void* ctx, ProfileIdx idx, float v)
{
    (void)ctx;
    GET_PROPDATA_AND_CHECK(idx);
    data->m_Value.m_F32 = v;
    data->m_Used = 1;
    UpdatePropertyPeak(&g_Properties[idx], data);
}

static void ProfilePropertySetS64(void* ctx, ProfileIdx idx, int64_t v)
{
    (void)ctx;
    GET_PROPDATA_AND_CHECK(idx);
    data->m_Value.m_S64 = v;
    data->m_Used = 1;
    UpdatePropertyPeak(&g_Properties[idx], data);
}

static void ProfilePropertySetU64(void* ctx, ProfileIdx idx, uint64_t v)
{
    (void)ctx;
    GET_PROPDATA_AND_CHECK(idx);
    data->m_Value.m_U64 = v;
    data->m_Used = 1;
    UpdatePropertyPeak(&g_Properties[idx], data);
}

static void ProfilePropertySetF64(void* ctx, ProfileIdx idx, double v)
{
    (void)ctx;
    GET_PROPDATA_AND_CHECK(idx);
    data->m_Value.m_F64 = v;
    data->m_Used = 1;
    UpdatePropertyPeak(&g_Properties[idx], data);
}

static void ProfilePropertyAddS32(void* ctx, ProfileIdx idx, int32_t v)
{
    GET_PROPDATA_AND_CHECK(idx);
    data->m_Value.m_S32 += v;
    data->m_Used = 1;
    UpdatePropertyPeak(&g_Properties[idx], data);
}

static void ProfilePropertyAddU32(void* ctx, ProfileIdx idx, uint32_t v)
{
    GET_PROPDATA_AND_CHECK(idx);
    data->m_Value.m_U32 += v;
    data->m_Used = 1;
    UpdatePropertyPeak(&g_Properties[idx], data);
}

static void ProfilePropertyAddF32(void* ctx, ProfileIdx idx, float v)
{
    GET_PROPDATA_AND_CHECK(idx);
    data->m_Value.m_F32 += v;
    data->m_Used = 1;
    UpdatePropertyPeak(&g_Properties[idx], data);
}

static void ProfilePropertyAddS64(void* ctx, ProfileIdx idx, int64_t v)
{
    GET_PROPDATA_AND_CHECK(idx);
    data->m_Value.m_S64 += v;
    data->m_Used = 1;
    UpdatePropertyPeak(&g_Properties[idx], data);
}

static void ProfilePropertyAddU64(void* ctx, ProfileIdx idx, uint64_t v)
{
    GET_PROPDATA_AND_CHECK(idx);
    data->m_Value.m_U64 += v;
    data->m_Used = 1;
    UpdatePropertyPeak(&g_Properties[idx], data);
}

static void ProfilePropertyAddF64(void* ctx, ProfileIdx idx, double v)
{
    GET_PROPDATA_AND_CHECK(idx);
    data->m_Value.m_F64 += v;
    data->m_Used = 1;
    UpdatePropertyPeak(&g_Properties[idx], data);
}

static void ProfilePropertyReset(void* ctx, ProfileIdx idx)
{
    (void)ctx;
    GET_PROPDATA_AND_CHECK(idx);
    Property* prop = GetPropertyFromIdx(idx);
    data->m_Value = prop->m_DefaultValue;
    UpdatePropertyPeak(prop, data);
    data->m_Used = prop->m_Type == PROFILE_PROPERTY_TYPE_GROUP ? 1 : 0;
}

static const char* g_ProfilerName = "ProfilerBasic";
static ProfileListener g_Listener = {};

struct ProfileListenerInitializer
{
    ProfileListenerInitializer()
    {
        g_Listener.m_Create = CreateListener;
        g_Listener.m_Destroy = DestroyListener;
        g_Listener.m_SetThreadName = SetThreadName;
        g_Listener.m_ThreadExited = ThreadExited;

        g_Listener.m_FrameBegin = FrameBegin;
        g_Listener.m_FrameEnd = FrameEnd;
        g_Listener.m_ScopeBegin = ScopeBegin;
        g_Listener.m_ScopeEnd = ScopeEnd;

        g_Listener.m_LogText = 0;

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

static dmExtension::Result ProfilerBasic_AppInitialize(dmExtension::AppParams* params)
{
    // Reading an invalid value can log a warning and re-enter the profiler.
    uint32_t max_sample_count = dmConfigFile::GetInt(params->m_ConfigFile, "profiler.max_sample_count", g_MaxSampleCount);
    {
        // The profiler can still be collecting samples during an engine reboot.
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_Lock);
        g_MaxSampleCount = max_sample_count;
    }

    if (!IsProfileInitialized())
    {
        ProfileRegisterProfiler(g_ProfilerName, &g_Listener);
    }

    bool track_peaks = dmConfigFile::GetInt(params->m_ConfigFile, "profiler.track_peak_counters", 0) != 0;
    SetPeakTrackingEnabled(track_peaks);
    return dmExtension::RESULT_OK;
}

static dmExtension::Result ProfilerBasic_AppFinalize(dmExtension::AppParams* params)
{
    dmProfiler::ProfilePropertyPeak peaks[g_MaxPropertyCount];
    uint32_t count = GetPropertyPeaks(peaks, DM_ARRAY_SIZE(peaks));
    dmProfiler::WritePropertyPeakReport(params->m_ConfigFile, peaks, count);
    SetPeakTrackingEnabled(false);
    if (dmExtension::AppParamsGetAppExitCode(params) == dmExtension::APP_EXIT_CODE_EXIT)
    {
        // Unregistering only removes the listener. The other profiler's app-finalize may run later.
        DestroyListener(g_ProfileContext);
        ProfileUnregisterProfiler(g_ProfilerName);
    }

    return dmExtension::RESULT_OK;
}

static dmExtension::Result RegisterExtension(dmExtension::HExtension extension)
{
    dmExtension::SetAppInitializeFn(extension, ProfilerBasic_AppInitialize);
    dmExtension::SetAppFinalizeFn(extension, ProfilerBasic_AppFinalize);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(ProfilerBasic, RegisterExtension, 0);
