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

#include "profile.h"
#include <stdio.h>
#include <stdio.h> // vsnprintf
#include <stdarg.h> // va_start et al

#include <dlib/atomic.h>
#include <dlib/array.h>
#include <dlib/dstrings.h>
#include <dlib/log.h>
#include <dlib/mutex.h>
#include <dlib/thread.h>

struct ProfileProperty
{
    const char*             m_Name;
    const char*             m_Desc;
    ProfilePropertyValue    m_DefaultValue;
    uint64_t                m_NameHash;
    ProfileIdx              m_Idx;
    ProfileIdx              m_ParentIdx;
    ProfileIdx              m_FirstChild;
    ProfileIdx              m_Sibling;
    uint32_t                m_Flags;
    ProfilePropertyType     m_Type;
};

// *************************************************************************************************
// State
static int32_atomic_t   g_ProfileInitialized = 0;
static ProfileListener* g_ProfileListeners = 0;
// Thread entry/exit can overlap profiler shutdown, so keep the dispatch lock
// until process termination.
static dmMutex::HMutex  g_ProfileLock = 0;

struct ListenerRegistration
{
    ProfileListener*             m_Listener;
    ListenerRegistration*        m_Next;
    ProfilePropertySetU32BatchFn m_PropertySetU32Batch;
    uint64_t                     m_Epoch;
    uint32_t                     m_PropertyDispatchDepth;
    bool                         m_Unregistered;
};

struct ScopeStack
{
    dmArray<uint64_t> m_BeginEpochs;
};

// Registration epochs identify the listener set available to each open scope.
// Each thread owns its stack. Thread exit or ProfileFinalize on that thread releases it.
static ListenerRegistration* g_ListenerRegistrations = 0;
static uint64_t              g_ListenerEpoch = 0;
static dmThread::TlsKey      g_ScopeStackTlsKey = 0;
static int32_atomic_t        g_ScopeStackTlsAllocated = 0;

// Properties are initialized at global scope, so we put them in a preallocated static array
// to avoid dynamic allocations or other setup issues
static int32_atomic_t   g_PropertyInitialized = 0;
static uint32_t         g_ProfilePropertyCount = 1; // 0 is root!
static ProfileProperty  g_ProfileProperties[PROFILER_MAX_NUM_PROPERTIES];

// *************************************************************************************************
// Helpers

static bool IsProfileInitialized()
{
    return dmAtomicLoadAcquire32(&g_ProfileInitialized) != 0;
}

static void CreateRegisteredProperties();
static void PropertyInitialize();

static ScopeStack* GetScopeStack()
{
    if (!dmAtomicLoadAcquire32(&g_ScopeStackTlsAllocated))
    {
        return 0;
    }

    return (ScopeStack*)dmThread::GetTlsValue(g_ScopeStackTlsKey);
}

static ScopeStack* GetOrCreateScopeStack()
{
    ScopeStack* stack = GetScopeStack();
    if (!stack)
    {
        stack = new ScopeStack;
        dmThread::SetTlsValue(g_ScopeStackTlsKey, stack);
    }

    return stack;
}

static void DeleteScopeStack()
{
    ScopeStack* stack = GetScopeStack();
    if (stack)
    {
        dmThread::SetTlsValue(g_ScopeStackTlsKey, 0);
        delete stack;
    }
}

static uint64_t GetListenerEpoch(ProfileListener* listener)
{
    for (ListenerRegistration* registration = g_ListenerRegistrations; registration; registration = registration->m_Next)
    {
        if (registration->m_Listener == listener)
        {
            return registration->m_Epoch;
        }
    }

    assert(0);
    return ~(uint64_t)0;
}

// A callback may unregister itself and other listeners. Keep its record linked
// until it returns so m_Next follows any removals, including in nested batches.
static bool EndPropertyDispatch(ListenerRegistration* registration)
{
    --registration->m_PropertyDispatchDepth;
    if (!registration->m_Unregistered)
    {
        return true;
    }

    if (registration->m_PropertyDispatchDepth == 0)
    {
        ListenerRegistration** link = &g_ListenerRegistrations;
        while (*link != registration)
        {
            link = &(*link)->m_Next;
        }

        *link = registration->m_Next;
        delete registration;
    }

    return false;
}

// *************************************************************************************************
// C api

// *************************************************************************************************
// Listeners

static void CreateListener(ProfileListener* profiler)
{
    profiler->m_Ctx = 0;
    if (profiler->m_Create)
    {
        profiler->m_Ctx = profiler->m_Create();
    }
    profiler->m_Disabled = profiler->m_Ctx == 0;
}

static void CreateProperty(ProfileListener* profiler, ProfileProperty* prop)
{
    #define CREATE_TYPE(STRTYPE) if (profiler->m_CreateProperty ## STRTYPE ) profiler->m_CreateProperty ## STRTYPE (profiler->m_Ctx, prop->m_Name, prop->m_Desc, prop->m_DefaultValue.m_ ## STRTYPE, prop->m_Flags, prop->m_Idx, prop->m_ParentIdx)

    switch(prop->m_Type)
    {
    case PROFILE_PROPERTY_TYPE_GROUP:   if (profiler->m_CreatePropertyGroup) profiler->m_CreatePropertyGroup(profiler->m_Ctx, prop->m_Name, prop->m_Desc, prop->m_Idx, prop->m_ParentIdx); break;
    case PROFILE_PROPERTY_TYPE_U32:     CREATE_TYPE(U32); break;
    case PROFILE_PROPERTY_TYPE_S32:     CREATE_TYPE(S32); break;
    case PROFILE_PROPERTY_TYPE_F32:     CREATE_TYPE(F32); break;
    case PROFILE_PROPERTY_TYPE_U64:     CREATE_TYPE(U64); break;
    case PROFILE_PROPERTY_TYPE_S64:     CREATE_TYPE(S64); break;
    case PROFILE_PROPERTY_TYPE_F64:     CREATE_TYPE(F64); break;
    case PROFILE_PROPERTY_TYPE_BOOL:    CREATE_TYPE(Bool); break;
    }

    #undef CREATE_TYPE
}

static void CreateListenerProperties(ProfileListener* profiler, ListenerRegistration* registration)
{
    for (uint32_t i = 0; i < g_ProfilePropertyCount; ++i)
    {
        if (registration && registration->m_Unregistered)
        {
            return;
        }

        ProfileProperty* prop = &g_ProfileProperties[i];
        CreateProperty(profiler, prop);
    }
}

void ProfileRegisterProfiler(const char* name, ProfileListener* profiler)
{
    ProfileRegisterProfiler(name, profiler, 0);
}

void ProfileRegisterProfiler(const char* name, ProfileListener* profiler, ProfilePropertySetU32BatchFn set_u32_batch)
{
    {
        // Check for duplicates
        ProfileListener* p = g_ProfileListeners;
        while (p)
        {
            // A registered listener may have failed to initialize, or its name
            // may have been truncated. Never link the same listener twice.
            if (p == profiler)
                return;

            // Names are identified by the prefix retained in m_Name.
            if (strncmp(name, p->m_Name, sizeof(p->m_Name) - 1) == 0)
            {
                dmLogError("Profiler '%s' already registered", name);
                return;
            }
            p = p->m_Next;
        }
    }

    bool initialized = IsProfileInitialized();
    profiler->m_Ctx = 0;
    ListenerRegistration* registration = new ListenerRegistration;
    registration->m_Listener = profiler;
    registration->m_PropertySetU32Batch = set_u32_batch;
    registration->m_Epoch = 0;
    registration->m_PropertyDispatchDepth = 0;
    registration->m_Unregistered = false;

    // Backend callback: do not hold g_ProfileLock here
    if (initialized)
    {
        CreateListener(profiler);
    }

    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_ProfileLock);

        dmSnPrintf(profiler->m_Name, sizeof(profiler->m_Name), "%s", name);
        profiler->m_Next = g_ProfileListeners;

        // Publish as disabled so the listener cannot receive property callbacks
        // before the existing property table has been replayed
        if (initialized)
        {
            profiler->m_Disabled = true;
        }

        g_ProfileListeners = profiler;
        registration->m_Next = g_ListenerRegistrations;
        g_ListenerRegistrations = registration;

        if (initialized && profiler->m_Ctx != 0)
        {
            ++registration->m_PropertyDispatchDepth;
            CreateListenerProperties(profiler, registration);
            if (!EndPropertyDispatch(registration))
            {
                return;
            }
        }

        // Property replay can begin scopes while this listener is disabled.
        registration->m_Epoch = ++g_ListenerEpoch;
        if (initialized && profiler->m_Ctx != 0)
        {
            profiler->m_Disabled = false;
        }
    }

    dmLogDebug("Registered profiler '%s'", profiler->m_Name);
}

void ProfileUnregisterProfiler(const char* name)
{
    DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_ProfileLock);
    ProfileListener* prev = 0;
    for (ProfileListener* p = g_ProfileListeners; p; p = p->m_Next)
    {
        if (strncmp(name, p->m_Name, sizeof(p->m_Name) - 1) == 0)
        {
            if (prev)
            {
                prev->m_Next = p->m_Next;
            }
            else
            {
                g_ProfileListeners = p->m_Next; // it was the first one in the list
            }

            ListenerRegistration** registration = &g_ListenerRegistrations;
            while (*registration && (*registration)->m_Listener != p)
            {
                registration = &(*registration)->m_Next;
            }

            assert(*registration);
            ListenerRegistration* removed = *registration;
            if (removed->m_PropertyDispatchDepth)
            {
                removed->m_Unregistered = true;
            }
            else
            {
                *registration = removed->m_Next;
                delete removed;
            }

            return;
        }
        prev = p;
    }
}

#define DO_LOOP_NOARGS(_FUNC)                                           \
    for (ProfileListener* p = g_ProfileListeners; p!=0; p = p->m_Next)  \
    {                                                                   \
        if (p->m_Disabled) continue;                                    \
        if (p->m_ ## _FUNC)                                             \
        {                                                               \
            p->m_ ## _FUNC(p->m_Ctx);                                   \
        }                                                               \
    }

#define DO_LOOP(_FUNC, ...)                                             \
    for (ProfileListener* p = g_ProfileListeners; p!=0; p = p->m_Next)  \
    {                                                                   \
        if (p->m_Disabled) continue;                                    \
        if (p->m_ ## _FUNC)                                             \
        {                                                               \
            p->m_ ## _FUNC(p->m_Ctx, __VA_ARGS__);                      \
        }                                                               \
    }

#define CHECK_INITIALIZED_RETVAL(_RETVAL)                               \
    if (!IsProfileInitialized())                                        \
        return _RETVAL;

#define DO_LOOP_NOARGS_RETVAL(_FUNC)                                    \
    do                                                                  \
    {                                                                   \
        ProfileResult result = PROFILE_RESULT_OK;                       \
        for (ProfileListener* p = g_ProfileListeners; p != 0; p = p->m_Next) \
        {                                                               \
            if (p->m_Disabled) continue;                                \
            if (p->m_ ## _FUNC)                                         \
            {                                                           \
                ProfileResult listener_result = p->m_ ## _FUNC(p->m_Ctx); \
                if (listener_result != PROFILE_RESULT_OK)                           \
                    result = listener_result;                           \
            }                                                           \
        }                                                               \
        return result;                                                  \
    } while (0)

#define DO_LOOP_RETVAL(_FUNC, ...)                                      \
    do                                                                  \
    {                                                                   \
        ProfileResult result = PROFILE_RESULT_OK;                       \
        for (ProfileListener* p = g_ProfileListeners; p != 0; p = p->m_Next) \
        {                                                               \
            if (p->m_Disabled) continue;                                \
            if (p->m_ ## _FUNC)                                         \
            {                                                           \
                ProfileResult listener_result = p->m_ ## _FUNC(p->m_Ctx, __VA_ARGS__); \
                if (listener_result != PROFILE_RESULT_OK)                           \
                    result = listener_result;                           \
            }                                                           \
        }                                                               \
        return result;                                                  \
    } while (0)


// *****************************************************************************************
// Initialize / Finalize

bool ProfileIsInitialized()
{
    return IsProfileInitialized();
}

void ProfileInitialize()
{
    assert(!IsProfileInitialized());

    PropertyInitialize();

    for (ProfileListener* p = g_ProfileListeners; p; p = p->m_Next)
    {
        CreateListener(p);
    }

    {
        DM_MUTEX_SCOPED_LOCK(g_ProfileLock);
        ++g_ListenerEpoch;
        for (ListenerRegistration* registration = g_ListenerRegistrations; registration; registration = registration->m_Next)
        {
            registration->m_Epoch = g_ListenerEpoch;
        }

        dmAtomicIncrement32(&g_ProfileInitialized);
    }

    CreateRegisteredProperties();
}

void ProfileFinalize()
{
    dmAtomicDecrement32(&g_ProfileInitialized);

    {
        DM_MUTEX_SCOPED_LOCK(g_ProfileLock);
        DO_LOOP_NOARGS(Destroy);
    }

    DeleteScopeStack();
    dmAtomicDecrement32(&g_PropertyInitialized);
}

// *****************************************************************************************
// Frames and scopes

HProfile ProfileFrameBegin()
{
    HProfile result = 0;
    for (ProfileListener* p = g_ProfileListeners; p; p = p->m_Next)
    {
        if (p->m_FrameBegin)
        {
            p->m_FrameBegin(p->m_Ctx);
            result = 1;
        }
    }
    return result;
}

ProfileResult ProfileFrameEnd(HProfile profile)
{
    if (!profile)
        return PROFILE_RESULT_OK;

    CHECK_INITIALIZED_RETVAL(PROFILE_RESULT_NOT_INITIALIZED);
    DM_MUTEX_SCOPED_LOCK(g_ProfileLock);

    DO_LOOP_NOARGS_RETVAL(FrameEnd);
}

ProfileResult ProfileScopeBegin(const char* name, uint64_t* name_hash)
{
    CHECK_INITIALIZED_RETVAL(PROFILE_RESULT_NOT_INITIALIZED);
    DM_MUTEX_SCOPED_LOCK(g_ProfileLock);
    CHECK_INITIALIZED_RETVAL(PROFILE_RESULT_NOT_INITIALIZED);
    if (name_hash && !*name_hash)
    {
        *name_hash = dmHashString64(name);
    }

    ScopeStack* stack = GetOrCreateScopeStack();
    if (stack->m_BeginEpochs.Full())
    {
        uint32_t capacity = stack->m_BeginEpochs.Capacity();
        stack->m_BeginEpochs.SetCapacity(capacity ? capacity * 2 : 16);
    }

    stack->m_BeginEpochs.Push(g_ListenerEpoch);

    DO_LOOP_RETVAL(ScopeBegin, name, name_hash ? *name_hash : 0);
}

ProfileResult ProfileScopeEnd(const char* name, uint64_t name_hash)
{
    ScopeStack* stack = GetScopeStack();
    if (!IsProfileInitialized())
    {
        if (stack && !stack->m_BeginEpochs.Empty())
        {
            stack->m_BeginEpochs.Pop();
        }

        return PROFILE_RESULT_NOT_INITIALIZED;
    }

    DM_MUTEX_SCOPED_LOCK(g_ProfileLock);
    if (!IsProfileInitialized())
    {
        if (stack && !stack->m_BeginEpochs.Empty())
        {
            stack->m_BeginEpochs.Pop();
        }

        return PROFILE_RESULT_NOT_INITIALIZED;
    }

    // A scope opened before initialization has no recorded begin to dispatch.
    if (!stack || stack->m_BeginEpochs.Empty())
    {
        return PROFILE_RESULT_NOT_INITIALIZED;
    }

    uint64_t begin_epoch = stack->m_BeginEpochs.Back();
    stack->m_BeginEpochs.Pop();

    ProfileResult result = PROFILE_RESULT_OK;
    for (ProfileListener* p = g_ProfileListeners; p; p = p->m_Next)
    {
        if (p->m_Disabled || !p->m_ScopeEnd)
        {
            continue;
        }

        // End-only listeners retain their existing dispatch behavior.
        // A newly registered or recreated listener with a begin callback did not see this begin.
        if (p->m_ScopeBegin && begin_epoch != g_ListenerEpoch && GetListenerEpoch(p) > begin_epoch)
        {
            continue;
        }

        ProfileResult listener_result = p->m_ScopeEnd(p->m_Ctx, name, name_hash);
        if (listener_result != PROFILE_RESULT_OK)
        {
            result = listener_result;
        }
    }

    return result;
}

ProfileResult ProfileSetThreadName(const char* name)
{
    CHECK_INITIALIZED_RETVAL(PROFILE_RESULT_NOT_INITIALIZED);
    DM_MUTEX_SCOPED_LOCK(g_ProfileLock);
    CHECK_INITIALIZED_RETVAL(PROFILE_RESULT_NOT_INITIALIZED);

    DO_LOOP_RETVAL(SetThreadName, name);
}

ProfileResult ProfileThreadEntered(const char* name)
{
    return ProfileSetThreadName(name);
}

ProfileResult ProfileThreadExited()
{
    if (!IsProfileInitialized())
    {
        DeleteScopeStack();
        return PROFILE_RESULT_NOT_INITIALIZED;
    }

    DM_MUTEX_SCOPED_LOCK(g_ProfileLock);

    ProfileResult result = PROFILE_RESULT_NOT_INITIALIZED;
    if (IsProfileInitialized())
    {
        result = PROFILE_RESULT_OK;
        for (ProfileListener* p = g_ProfileListeners; p; p = p->m_Next)
        {
            if (p->m_Disabled || !p->m_ThreadExited)
            {
                continue;
            }

            ProfileResult listener_result = p->m_ThreadExited(p->m_Ctx);
            if (listener_result != PROFILE_RESULT_OK)
            {
                result = listener_result;
            }
        }
    }

    DeleteScopeStack();
    return result;
}

ProfileResult ProfileLogText(const char* format, ...)
{
    CHECK_INITIALIZED_RETVAL(PROFILE_RESULT_NOT_INITIALIZED);
    DM_MUTEX_SCOPED_LOCK(g_ProfileLock);

    char buffer[DM_PROFILE_TEXT_LENGTH];

    va_list lst;
    va_start(lst, format);
    int n = vsnprintf(buffer, DM_PROFILE_TEXT_LENGTH, format, lst);
    if (n < 0)
    {
        buffer[DM_PROFILE_TEXT_LENGTH-1] = '\0';
    }
    va_end(lst);

    DO_LOOP_RETVAL(LogText, buffer);
}

// *****************************************************************************************
// Properties

static void CreateProperty(ProfileProperty* prop)
{
    for (ProfileListener* p = g_ProfileListeners; p!=0; p = p->m_Next)
    {
        CreateProperty(p, prop);
    }
}

static void CreateRegisteredProperties()
{
    DM_MUTEX_SCOPED_LOCK(g_ProfileLock);

    for (ProfileListener* p = g_ProfileListeners; p!=0; p = p->m_Next)
    {
        CreateListenerProperties(p, 0);
    }
}

// Invoked when first property is initialized
static void PropertyInitialize()
{
    if (dmAtomicIncrement32(&g_PropertyInitialized) != 0)
    {
        return;
    }

    if (!g_ProfileLock)
    {
        g_ProfileLock = dmMutex::New();
    }

    if (!dmAtomicLoadAcquire32(&g_ScopeStackTlsAllocated))
    {
        g_ScopeStackTlsKey = dmThread::AllocTls();
        dmAtomicStoreRelease32(&g_ScopeStackTlsAllocated, 1);
    }

    g_ProfileProperties[0].m_Name = "Root";
    g_ProfileProperties[0].m_NameHash = dmHashString32(g_ProfileProperties[0].m_Name);
    g_ProfileProperties[0].m_Type = PROFILE_PROPERTY_TYPE_GROUP;
    g_ProfileProperties[0].m_ParentIdx = PROFILE_PROPERTY_INVALID_IDX;
    g_ProfilePropertyCount = 1;
}

static inline bool IsValidIndex(ProfileIdx idx)
{
    return idx != PROFILE_PROPERTY_INVALID_IDX;
}

static ProfileProperty* GetPropertyFromIdx(ProfileIdx idx)
{
    if (!IsValidIndex(idx))
        return 0;
    return &g_ProfileProperties[idx];
}

static ProfileProperty* AllocateProperty(ProfileIdx* idx, ProfileIdx parentidx)
{
    DM_MUTEX_SCOPED_LOCK(g_ProfileLock);
    if (parentidx >= g_ProfilePropertyCount || g_ProfilePropertyCount >= PROFILER_MAX_NUM_PROPERTIES)
    {
        return 0;
    }

    *idx = g_ProfilePropertyCount++;
    return &g_ProfileProperties[*idx];
}

static void RegisterProperty(ProfileProperty* prop, ProfileIdx idx, const char* name, const char* desc, uint32_t flags, ProfileIdx parentidx)
{
    memset(prop, 0, sizeof(ProfileProperty));
    prop->m_Name        = name;
    prop->m_Desc        = desc;
    prop->m_Flags       = flags;
    prop->m_Idx         = idx; // perhaps a little redundant but nice when debugging the property
    prop->m_ParentIdx   = parentidx;
    prop->m_NameHash    = dmHashString64(name);
    prop->m_FirstChild  = PROFILE_PROPERTY_INVALID_IDX;
    prop->m_Sibling     = PROFILE_PROPERTY_INVALID_IDX;

    // If this fails, then we've messed up the dependencies.
    // We must register the parent first. See ALLOC_PROP_AND_CHECK()
    assert(idx > parentidx);

    ProfileProperty* parent = GetPropertyFromIdx(prop->m_ParentIdx);
    if (parent)
    {
        prop->m_Sibling = parent->m_FirstChild;
        parent->m_FirstChild = idx;
    }
}

// This macro also resolves the parentfn() -> parentidx,
// which allows us to create each parent before its children.
#define ALLOC_PROP_AND_CHECK(_PARENTFN)                     \
    PropertyInitialize();                                   \
    ProfileIdx parentidx = (_PARENTFN) ? *(_PARENTFN)() : 0;\
    ProfileIdx idx; \
    ProfileProperty* prop = AllocateProperty(&idx, parentidx); \
    if (!prop) \
        return PROFILE_PROPERTY_INVALID_IDX;


ProfileIdx ProfileRegisterPropertyGroup(const char* name, const char* desc, ProfileIdx* (*parentfn)())
{
    ALLOC_PROP_AND_CHECK(parentfn);
    RegisterProperty(prop, idx, name, desc, 0, parentidx);
    prop->m_Type = PROFILE_PROPERTY_TYPE_GROUP;
    if (IsProfileInitialized())
        CreateProperty(prop);
    return idx;
}

ProfileIdx ProfileRegisterPropertyBool(const char* name, const char* desc, int value, uint32_t flags, ProfileIdx* (*parentfn)())
{
    ALLOC_PROP_AND_CHECK(parentfn);
    RegisterProperty(prop, idx, name, desc, flags, parentidx);
    prop->m_DefaultValue.m_Bool = (bool)value;
    prop->m_Type = PROFILE_PROPERTY_TYPE_BOOL;
    if (IsProfileInitialized())
        CreateProperty(prop);
    return idx;
}

ProfileIdx ProfileRegisterPropertyS32(const char* name, const char* desc, int32_t value, uint32_t flags, ProfileIdx* (*parentfn)())
{
    ALLOC_PROP_AND_CHECK(parentfn);
    RegisterProperty(prop, idx, name, desc, flags, parentidx);
    prop->m_DefaultValue.m_S32 = value;
    prop->m_Type = PROFILE_PROPERTY_TYPE_S32;
    if (IsProfileInitialized())
        CreateProperty(prop);
    return idx;
}

ProfileIdx ProfileRegisterPropertyU32(const char* name, const char* desc, uint32_t value, uint32_t flags, ProfileIdx* (*parentfn)())
{
    return ProfileCreatePropertyU32(name, desc, value, flags, parentfn ? *parentfn() : 0);
}

ProfileIdx ProfileCreatePropertyU32(const char* name, const char* desc, uint32_t value, uint32_t flags, ProfileIdx parentidx)
{
    PropertyInitialize();
    ProfileIdx idx;
    ProfileProperty* prop = AllocateProperty(&idx, parentidx);
    if (!prop)
    {
        return PROFILE_PROPERTY_INVALID_IDX;
    }

    RegisterProperty(prop, idx, name, desc, flags, parentidx);
    prop->m_DefaultValue.m_U32 = value;
    prop->m_Type = PROFILE_PROPERTY_TYPE_U32;
    if (IsProfileInitialized())
        CreateProperty(prop);
    return idx;
}

ProfileIdx ProfileRegisterPropertyF32(const char* name, const char* desc, float value, uint32_t flags, ProfileIdx* (*parentfn)())
{
    ALLOC_PROP_AND_CHECK(parentfn);
    RegisterProperty(prop, idx, name, desc, flags, parentidx);
    prop->m_DefaultValue.m_F32 = value;
    prop->m_Type = PROFILE_PROPERTY_TYPE_F32;
    if (IsProfileInitialized())
        CreateProperty(prop);
    return idx;
}

ProfileIdx ProfileRegisterPropertyS64(const char* name, const char* desc, int64_t value, uint32_t flags, ProfileIdx* (*parentfn)())
{
    ALLOC_PROP_AND_CHECK(parentfn);
    RegisterProperty(prop, idx, name, desc, flags, parentidx);
    prop->m_DefaultValue.m_S64 = value;
    prop->m_Type = PROFILE_PROPERTY_TYPE_S64;
    if (IsProfileInitialized())
        CreateProperty(prop);
    return idx;
}

ProfileIdx ProfileRegisterPropertyU64(const char* name, const char* desc, uint64_t value, uint32_t flags, ProfileIdx* (*parentfn)())
{
    ALLOC_PROP_AND_CHECK(parentfn);
    RegisterProperty(prop, idx, name, desc, flags, parentidx);
    prop->m_DefaultValue.m_U64 = value;
    prop->m_Type = PROFILE_PROPERTY_TYPE_U64;
    if (IsProfileInitialized())
        CreateProperty(prop);
    return idx;
}

ProfileIdx ProfileRegisterPropertyF64(const char* name, const char* desc, double value, uint32_t flags, ProfileIdx* (*parentfn)())
{
    ALLOC_PROP_AND_CHECK(parentfn);
    RegisterProperty(prop, idx, name, desc, flags, parentidx);
    prop->m_DefaultValue.m_F64 = value;
    prop->m_Type = PROFILE_PROPERTY_TYPE_F64;
    if (IsProfileInitialized())
        CreateProperty(prop);
    return idx;
}

#define GET_PROP_AND_CHECK(IDX) \
    if (!IsProfileInitialized()) \
        return; \
    DM_MUTEX_SCOPED_LOCK(g_ProfileLock); \
    ProfileProperty* prop = &g_ProfileProperties[(IDX)]; \
    assert(prop->m_Idx == (IDX));

void ProfilePropertySetBool(ProfileIdx idx, int v)
{
    GET_PROP_AND_CHECK(idx);
    DO_LOOP(PropertySetBool, idx, v);
}

void ProfilePropertySetS32(ProfileIdx idx, int32_t v)
{
    GET_PROP_AND_CHECK(idx);
    DO_LOOP(PropertySetS32, idx, v);
}

void ProfilePropertySetU32(ProfileIdx idx, uint32_t v)
{
    GET_PROP_AND_CHECK(idx);
    DO_LOOP(PropertySetU32, idx, v);
}

void ProfilePropertySetU32Batch(const ProfilePropertyU32* properties, uint32_t count)
{
    if (!count || !IsProfileInitialized())
    {
        return;
    }

    DM_MUTEX_SCOPED_LOCK(g_ProfileLock);
    if (!IsProfileInitialized())
    {
        return;
    }

    ListenerRegistration* next;
    for (ListenerRegistration* registration = g_ListenerRegistrations; registration; registration = next)
    {
        ProfileListener* listener = registration->m_Listener;
        if (registration->m_Unregistered || listener->m_Disabled)
        {
            next = registration->m_Next;
            continue;
        }

        ++registration->m_PropertyDispatchDepth;
        if (registration->m_PropertySetU32Batch)
        {
            registration->m_PropertySetU32Batch(listener->m_Ctx, properties, count);
        }
        else if (listener->m_PropertySetU32)
        {
            for (uint32_t i = 0; i < count && !registration->m_Unregistered; ++i)
            {
                listener->m_PropertySetU32(listener->m_Ctx, properties[i].m_Idx, properties[i].m_Value);
            }
        }

        next = registration->m_Next;
        EndPropertyDispatch(registration);
    }
}

void ProfilePropertySetF32(ProfileIdx idx, float v)
{
    GET_PROP_AND_CHECK(idx);
    DO_LOOP(PropertySetF32, idx, v);
}

void ProfilePropertySetS64(ProfileIdx idx, int64_t v)
{
    GET_PROP_AND_CHECK(idx);
    DO_LOOP(PropertySetS64, idx, v);
}

void ProfilePropertySetU64(ProfileIdx idx, uint64_t v)
{
    GET_PROP_AND_CHECK(idx);
    DO_LOOP(PropertySetU64, idx, v);
}

void ProfilePropertySetF64(ProfileIdx idx, double v)
{
    GET_PROP_AND_CHECK(idx);
    DO_LOOP(PropertySetF64, idx, v);
}

void ProfilePropertyAddS32(ProfileIdx idx, int32_t v)
{
    GET_PROP_AND_CHECK(idx);
    DO_LOOP(PropertyAddS32, idx, v);
}

void ProfilePropertyAddU32(ProfileIdx idx, uint32_t v)
{
    GET_PROP_AND_CHECK(idx);
    DO_LOOP(PropertyAddU32, idx, v);
}

void ProfilePropertyAddF32(ProfileIdx idx, float v)
{
    GET_PROP_AND_CHECK(idx);
    DO_LOOP(PropertyAddF32, idx, v);
}

void ProfilePropertyAddS64(ProfileIdx idx, int64_t v)
{
    GET_PROP_AND_CHECK(idx);
    DO_LOOP(PropertyAddS64, idx, v);
}

void ProfilePropertyAddU64(ProfileIdx idx, uint64_t v)
{
    GET_PROP_AND_CHECK(idx);
    DO_LOOP(PropertyAddU64, idx, v);
}

void ProfilePropertyAddF64(ProfileIdx idx, double v)
{
    GET_PROP_AND_CHECK(idx);
    DO_LOOP(PropertyAddF64, idx, v);
}

void ProfilePropertyReset(ProfileIdx idx)
{
    GET_PROP_AND_CHECK(idx);
    DO_LOOP(PropertyReset, idx);
}
