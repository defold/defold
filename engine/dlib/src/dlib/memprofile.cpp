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
#include <stdlib.h>
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <dlib/profile/profile.h>
#include <dlib/dstrings.h>

#include "memprofile.h"
#include "dlib.h"
#include "shared_library.h"

#if defined(__EMSCRIPTEN__) && defined(DM_LIBMEMPROFILE)
    #include <emscripten/heap.h>
#endif

#if defined(DM_MEMORY_SCOPES)
    #include "align.h"
    #include "static_assert.h"
    #include "mutex.h"
    #if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
        #define DM_MEMPROFILE_SINGLE_THREADED
    #endif
    #if defined(DM_LIBMEMPROFILE)
        #include "hashtable.h"
    #endif
#endif

#if defined(DM_MEMPROFILE_INTERPOSE)

#include <dlfcn.h>
#include <execinfo.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <pthread.h>

#ifdef __MACH__
#include <malloc/malloc.h>


#ifdef DM_LIBMEMPROFILE

#include <mach/mach.h>
#include <mach-o/dyld_images.h>

#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>

static void GetBaseAddress(uint64_t* out_base, uint64_t* out_size)
{
    *out_base = 0;
    *out_size = 0;

    struct dyld_all_image_infos* infos = 0;
    {
        task_dyld_info_data_t dyld_info;
        mach_msg_type_number_t count = TASK_DYLD_INFO_COUNT;

        if (task_info(mach_task_self(), TASK_DYLD_INFO, (task_info_t)&dyld_info, &count) == KERN_SUCCESS)
        {
            infos = (struct dyld_all_image_infos *)dyld_info.all_image_info_addr;
        }
    }

    if (!infos)
    {
        return;
    }

    const dyld_image_info* last_info = &infos->infoArray[infos->infoArrayCount-1];
    // for (int i = 0; i < infos->infoArrayCount; ++i)
    // {
    //     const dyld_image_info* info = &infos->infoArray[i];
    //     printf("  module: %s  addr: %p\n", info->imageFilePath, (void*)info->imageLoadAddress);
    // }

    if (last_info)
    {
        *out_base = (uint64_t)last_info->imageLoadAddress;

        struct stat st;
        stat(last_info->imageFilePath, &st);
        *out_size = (uint64_t)st.st_size;
    }
}
#endif // DM_LIBMEMPROFILE

#else
#include <malloc.h>

#ifdef DM_LIBMEMPROFILE

static void GetBaseAddress(uint64_t* base, uint64_t* size)
{
}

#endif // DM_LIBMEMPROFILE

#endif

#endif

// Common
namespace dmMemProfile
{
#if defined(DM_MEMORY_SCOPES)
    // Keep adjacent categories on separate cache lines, including on Apple silicon.
    struct DM_ALIGNED(128) ScopeCounters
    {
        ScopeStats m_Stats;
    };

    typedef HScope (*GetScopeFn)();
    typedef void   (*SetScopesFn)(GetScopeFn, ScopeCounters*);

    // Different address shards and private heaps can update the same category.
    static inline uint64_t AddCounter(uint64_t* counter, uint64_t delta)
    {
#if defined(DM_MEMPROFILE_SINGLE_THREADED)
        return *counter += delta;
#elif defined(_MSC_VER)
        return InterlockedExchangeAdd64((volatile LONG64*)counter, delta) + delta;
#else
        return __atomic_add_fetch(counter, delta, __ATOMIC_RELAXED);
#endif
    }

    static inline uint64_t LoadCounter(const uint64_t* counter)
    {
#if defined(DM_MEMPROFILE_SINGLE_THREADED)
        return *counter;
#elif defined(_MSC_VER)
        return InterlockedCompareExchange64((volatile LONG64*)counter, 0, 0);
#else
        return __atomic_load_n(counter, __ATOMIC_RELAXED);
#endif
    }

    static inline void RaisePeak(uint64_t* counter, uint64_t live)
    {
        uint64_t peak = LoadCounter(counter);
#if defined(DM_MEMPROFILE_SINGLE_THREADED)
        if (live > peak)
        {
            *counter = live;
        }

#else
        while (live > peak)
        {
#if defined(_MSC_VER)
            uint64_t previous = InterlockedCompareExchange64((volatile LONG64*)counter, live, peak);
            if (previous == peak)
            {
                break;
            }

            peak = previous;
#else
            if (__atomic_compare_exchange_n(counter, &peak, live, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            {
                break;
            }

#endif
        }

#endif
    }

    static inline void AddAllocation(ScopeStats& counters, uint64_t size, uint64_t old_size, bool new_block)
    {
        AddCounter(&counters.m_TotalBytes, size);
        AddCounter(&counters.m_TotalCount, 1);
        if (new_block)
        {
            AddCounter(&counters.m_LiveCount, 1);
        }

        // Apply a resize as one unsigned delta, including when a block shrinks.
        uint64_t live = AddCounter(&counters.m_LiveBytes, size - old_size);
        if (size > old_size)
        {
            RaisePeak(&counters.m_PeakBytes, live);
        }
    }

    static inline void RemoveAllocations(ScopeStats& counters, uint64_t bytes, uint64_t count)
    {
        AddCounter(&counters.m_LiveBytes, -bytes);
        AddCounter(&counters.m_LiveCount, -count);
    }

#endif

    typedef ProfileIdx (*PropertyRegisterGroupFn)(const char* name, const char* desc, ProfileIdx* (*parentfn)());
    typedef ProfileIdx (*PropertyRegisterGroupU32Fn)(const char* name, const char* desc, uint32_t value, uint32_t flags, ProfileIdx* (*parentfn)());
    typedef void       (*PropertyAddU32Fn)(ProfileIdx idx, uint32_t value);

    struct InternalData
    {
        Stats* m_Stats;
        bool*  m_IsEnabled;
        PropertyRegisterGroupFn     m_PropertyRegisterGroup;
        PropertyRegisterGroupU32Fn  m_PropertyRegisterU32;
        PropertyAddU32Fn            m_PropertyAddU32;
    };

    struct Library
    {
        void (*m_Initialize)(InternalData*);
#if defined(DM_MEMORY_SCOPES)
        SetScopesFn m_SetScopes;
#endif
    };

    void Initialize(const Library& library);
}


#ifndef DM_LIBMEMPROFILE

namespace dmMemProfile
{
    // Common code and data
    Stats g_Stats = {0};
    bool g_IsEnabled = false;

#if defined(DM_MEMORY_SCOPES)
    DM_MEMORY_THREAD_LOCAL HScope g_CurrentScope;
#if defined(DM_MEMPROFILE_WRAP)
    DM_MEMORY_THREAD_LOCAL bool g_Recording;
#elif defined(DM_MEMPROFILE_PORTABLE)
    const AllocationHooks* g_AllocationHooks;
#endif
    int32_atomic_t g_ScopesEnabled;
    static SetScopesFn   g_SetScopes;
    static ScopeCounters g_Scopes[MAX_SCOPES];

    // Registration can run inside an allocator client. Keep paths in stable
    // storage and avoid allocating or calling the profiler while publishing.
    struct ScopeName
    {
        HScope   m_Parent;
        HScope   m_Next;
        uint16_t m_PathLength;
        char     m_Path[128];
    };

    static ScopeName       g_Names[MAX_SCOPES];
    static int32_atomic_t  g_NameBuckets[MAX_SCOPES];
    static int32_atomic_t  g_NameCount = 1; // Slot zero is Unscoped.

#if !defined(DM_MEMPROFILE_SINGLE_THREADED)
    static dmMutex::HMutex GetNameMutex()
    {
        // The registry and cached handles survive project restarts.
        static dmMutex::HMutex mutex = dmMutex::New();
        return mutex;
    }

#endif

    HScope ScopedTag::ValidateHandle(HScope scope)
    {
        return scope < dmAtomicLoadAcquire32(&g_NameCount) ? scope : 0;
    }

    HScope GetScopeParent(HScope scope)
    {
        return g_Names[scope].m_Parent;
    }

    const char* GetScopeLabel(HScope scope)
    {
        HScope parent = GetScopeParent(scope);
        return parent ? g_Names[scope].m_Path + g_Names[parent].m_PathLength + 1 : GetScopeName(scope);
    }

    static uint32_t GetScopeBucket(HScope parent, const char* name)
    {
        // Local FNV-1a keeps the registry independent of reverse hashing and its profiler dependencies.
        uint32_t hash = 2166136261U;
        for (const char* p = name; *p; ++p)
        {
            hash = (hash ^ (uint8_t)*p) * 16777619U;
        }

        return (hash ^ parent) % MAX_SCOPES;
    }

    static HScope FindScope(HScope head, HScope parent, const char* name, uint32_t offset)
    {
        // Entries and their links never change after publishing the bucket head.
        for (HScope i = head; i; i = g_Names[i].m_Next)
        {
            if (g_Names[i].m_Parent == parent && strcmp(g_Names[i].m_Path + offset, name) == 0)
            {
                return i;
            }
        }

        return 0;
    }

    HScope RegisterScope(HScope parent, const char* name)
    {
        if (!name || !name[0] || (!parent && strcmp(name, "Unscoped") == 0))
        {
            return 0;
        }

        if (parent >= dmAtomicLoadAcquire32(&g_NameCount))
        {
            return 0;
        }

        const uint32_t offset = parent ? g_Names[parent].m_PathLength + 1 : 0;
        const uint32_t bucket = GetScopeBucket(parent, name);
        const HScope head = dmAtomicLoadAcquire32(&g_NameBuckets[bucket]);
        HScope scope = FindScope(head, parent, name, offset);
        if (scope)
        {
            return scope;
        }

        const size_t length = strlen(name);
        if (length >= sizeof(g_Names[0].m_Path) - offset || strchr(name, '/'))
        {
            return 0;
        }

        DM_MUTEX_SCOPED_LOCK(GetNameMutex());
        // Another thread may have registered the same name since our lookup.
        const HScope current = dmAtomicLoadAcquire32(&g_NameBuckets[bucket]);
        if (current != head)
        {
            scope = FindScope(current, parent, name, offset);
        }

        const uint32_t count = dmAtomicLoadAcquire32(&g_NameCount);
        if (!scope && count < MAX_SCOPES)
        {
            scope = count;
            ScopeName& entry = g_Names[scope];
            entry.m_Parent = parent;
            entry.m_Next = current;
            entry.m_PathLength = offset + length;
            if (parent)
            {
                memcpy(entry.m_Path, g_Names[parent].m_Path, offset - 1);
                entry.m_Path[offset - 1] = '/';
            }

            memcpy(entry.m_Path + offset, name, length + 1);
            // A lookup returning this handle must be able to use it as a parent immediately.
            dmAtomicStoreRelease32(&g_NameCount, count + 1);
            dmAtomicStoreRelease32(&g_NameBuckets[bucket], scope);
        }

        return scope;
    }

    HScope RegisterScopePath(const char* path)
    {
        char buffer[sizeof(g_Names[0].m_Path)];
        size_t length = dmStrlCpy(buffer, path, sizeof(buffer));
        if (!length || length >= sizeof(buffer) || buffer[0] == '/' || buffer[length - 1] == '/' || strstr(buffer, "//"))
        {
            return 0;
        }

        HScope parent = 0;
        char* name = buffer;
        while (char* slash = strchr(name, '/'))
        {
            *slash = 0;
            parent = RegisterScope(parent, name);
            if (!parent)
            {
                return 0;
            }

            name = slash + 1;
        }

        return RegisterScope(parent, name);
    }

    HScope ScopedTag::CacheLiteral(HScope parent, const char* name, int32_atomic_t* cache, bool first)
    {
        // After the first lookup only a relative name can miss its cached parent.
        bool fixed = first && strchr(name, '/');
        uint32_t key = fixed ? FIXED_PATH : (uint32_t)parent + 1;
        HScope scope = fixed ? RegisterScopePath(name) : RegisterScope(parent, name);
        dmAtomicStoreRelease32(cache, (key << 16) | scope);
        return scope;
    }

    void RecordHeapResize(Heap* heap, uint64_t old_size, uint64_t new_size)
    {
        assert(heap->m_LiveBytes >= old_size);
        heap->m_LiveBytes = heap->m_LiveBytes - old_size + new_size;
        if (new_size)
        {
            if (!old_size)
            {
                ++heap->m_LiveCount;
            }

            AddAllocation(g_Scopes[heap->m_Scope].m_Stats, new_size, old_size, !old_size);
        }
        else if (old_size)
        {
            // Lua's initial heap is counted as a single block.
            uint64_t count = heap->m_LiveCount ? 1 : 0;
            heap->m_LiveCount -= count;
            RemoveAllocations(g_Scopes[heap->m_Scope].m_Stats, old_size, count);
        }
    }

    void ReleaseHeap(Heap* heap)
    {
        RemoveAllocations(g_Scopes[heap->m_Scope].m_Stats, heap->m_LiveBytes, heap->m_LiveCount);
        memset(heap, 0, sizeof(*heap));
    }

    static HScope GetCurrentScope()
    {
        return g_CurrentScope;
    }

    uint32_t GetScopeLiveBytes(uint64_t* bytes)
    {
        uint32_t count = dmAtomicLoadAcquire32(&g_NameCount);
        for (uint32_t i = 0; i < count; ++i)
        {
            bytes[i] = LoadCounter(&g_Scopes[i].m_Stats.m_LiveBytes);
        }

        return count;
    }

#endif

    const char* GetScopeName(HScope scope)
    {
#if defined(DM_MEMORY_SCOPES)
        if (scope)
        {
            return g_Names[scope].m_Path;
        }

#endif
        return "Unscoped";
    }

    uint32_t GetScopeStats(ScopeStats* stats)
    {
#if defined(DM_MEMORY_SCOPES)
        if (AreScopesEnabled())
        {
            uint32_t count = dmAtomicLoadAcquire32(&g_NameCount);
            for (uint32_t i = 0; i < count; ++i)
            {
                const ScopeStats& counters = g_Scopes[i].m_Stats;
                stats[i].m_LiveBytes = LoadCounter(&counters.m_LiveBytes);
                uint64_t peak = LoadCounter(&counters.m_PeakBytes);
                // A writer may still be raising the peak for the live bytes we saw.
                stats[i].m_PeakBytes = peak < stats[i].m_LiveBytes ? stats[i].m_LiveBytes : peak;
                stats[i].m_TotalBytes = LoadCounter(&counters.m_TotalBytes);
                stats[i].m_LiveCount = LoadCounter(&counters.m_LiveCount);
                stats[i].m_TotalCount = LoadCounter(&counters.m_TotalCount);
            }

            return count;
        }

#endif
        memset(stats, 0, sizeof(ScopeStats));
        return 1;
    }

    void Initialize(const Library& library)
    {
        if (g_IsEnabled || !dLib::IsDebugMode() || !library.m_Initialize)
        {
            return;
        }

        InternalData data;
        data.m_Stats = &g_Stats;
#if defined(DM_MEMORY_SCOPES)
        // The scope counters already contain the totals. Avoid writing the same
        // global cache line on every allocation across all threads.
        if (library.m_SetScopes)
        {
#if !defined(DM_MEMPROFILE_SINGLE_THREADED)
            GetNameMutex(); // Allocate before installing any hooks.
#endif
            data.m_Stats = 0;
        }

#endif
        data.m_IsEnabled = &g_IsEnabled;
        data.m_PropertyRegisterGroup = ProfileRegisterPropertyGroup;
        data.m_PropertyRegisterU32 = ProfileRegisterPropertyU32;
        data.m_PropertyAddU32 = ProfilePropertyAddU32;
        library.m_Initialize(&data);
#if defined(DM_MEMORY_SCOPES)
        DM_STATIC_ASSERT(sizeof(ScopeCounters) == 128, Invalid_Scope_Counter_Stride);
        g_SetScopes = library.m_SetScopes;
        if (g_SetScopes)
        {
            g_SetScopes(GetCurrentScope, g_Scopes);
            dmAtomicStoreRelease32(&g_ScopesEnabled, 1);
        }

#endif
    }

#if defined(DM_MEMPROFILE_INTERPOSE) || !defined(DM_MEMORY_SCOPES)
    void Initialize()
    {
#if defined(DM_MEMPROFILE_INTERPOSE)
        Library library;
        library.m_Initialize = (void (*)(InternalData*))dlsym(RTLD_DEFAULT, "dmMemProfileInitializeLibrary");
#if defined(DM_MEMORY_SCOPES)
        library.m_SetScopes = (SetScopesFn)dlsym(RTLD_DEFAULT, "dmMemProfileSetScopeCounters");
#endif
        Initialize(library);
#endif
    }

#endif

    void Finalize()
    {
#if defined(DM_MEMORY_SCOPES)
        if (g_SetScopes)
        {
            dmAtomicStoreRelease32(&g_ScopesEnabled, 0);
            g_SetScopes(0, 0);
            g_SetScopes = 0;
            g_IsEnabled = false;
        }

#endif
    }

    bool IsEnabled()
    {
        return g_IsEnabled;
    }

    void GetStats(Stats* stats)
    {
#if defined(DM_MEMORY_SCOPES)
        if (AreScopesEnabled())
        {
            uint64_t allocated = 0;
            uint64_t active = 0;
            uint64_t allocations = 0;
            uint32_t count = dmAtomicLoadAcquire32(&g_NameCount);
            for (uint32_t i = 0; i < count; ++i)
            {
                const ScopeStats& scope = g_Scopes[i].m_Stats;
                allocated += LoadCounter(&scope.m_TotalBytes);
                active += LoadCounter(&scope.m_LiveBytes);
                allocations += LoadCounter(&scope.m_TotalCount);
            }

            stats->m_TotalAllocated = (uint32_t)allocated;
            stats->m_TotalActive = (uint32_t)active;
            stats->m_AllocationCount = (uint32_t)allocations;
            return;
        }

#endif
        *stats = g_Stats;
    }

}

bool MemoryScopeIsEnabled(void)
{
    return dmMemProfile::AreScopesEnabled();
}

HMemoryScope MemoryScopeRegister(HMemoryScope parent, const char* name)
{
#if defined(DM_MEMORY_SCOPES)
    return dmMemProfile::RegisterScope(parent, name);
#else
    (void)parent;
    (void)name;
    return 0;
#endif
}

HMemoryScope MemoryScopeGetCurrent(void)
{
#if defined(DM_MEMORY_SCOPES)
    if (dmMemProfile::AreScopesEnabled())
    {
        return dmMemProfile::g_CurrentScope;
    }

#endif
    return 0;
}

HMemoryScope MemoryScopeBegin(const char* name)
{
#if defined(DM_MEMORY_SCOPES)
    if (dmMemProfile::AreScopesEnabled())
    {
        HMemoryScope previous = dmMemProfile::g_CurrentScope;
        dmMemProfile::g_CurrentScope = dmMemProfile::RegisterScope(previous, name);
        return previous;
    }

#else
    (void)name;
#endif
    return 0;
}

HMemoryScope MemoryScopeBeginHandle(HMemoryScope scope)
{
#if defined(DM_MEMORY_SCOPES)
    if (dmMemProfile::AreScopesEnabled())
    {
        HMemoryScope previous = dmMemProfile::g_CurrentScope;
        dmMemProfile::g_CurrentScope = dmMemProfile::ScopedTag::ValidateHandle(scope);
        return previous;
    }

#else
    (void)scope;
#endif
    return 0;
}

void MemoryScopeEnd(HMemoryScope previous)
{
#if defined(DM_MEMORY_SCOPES)
    // Tracking can stop between begin and end on a thread that survives a reboot.
    dmMemProfile::g_CurrentScope = dmMemProfile::ScopedTag::ValidateHandle(previous);
#else
    (void)previous;
#endif
}

#endif

#ifdef DM_LIBMEMPROFILE

// Code belonging to libdlib_profile. Not part of libdlib.

#if defined(DM_MEMPROFILE_INTERPOSE)

#ifdef __linux__
static void *null_calloc(size_t /*count*/, size_t /*size*/)
{
    return 0;
}
#endif

static void *(*mallocp)(size_t size) = 0;
static void *(*callocp)(size_t count, size_t size) = 0;
static void *(*reallocp)(void*, size_t size) = 0;
static void *(*aligned_allocp)(size_t alignment, size_t size) = 0;
static int (*posix_memalignp)(void **memptr, size_t alignment, size_t size) = 0;
static void (*freep)(void *) = 0;
#ifndef __MACH__
static void *(*memalignp)(size_t, size_t) = 0;
#endif

static void Log(int file, const char* str)
{
    ssize_t ret = write(file, str, strlen(str));
    (void)ret;
}

static void* LoadFunction(const char* name)
{
    void* fn = dlsym (RTLD_NEXT, name);
    char* error = 0;
    if ((error = dlerror()) != NULL)
    {
        Log(STDERR_FILENO, error);
        exit(1);
    }
    return fn;
}

static void CreateHooks(void)
{
#ifdef __linux__
    // dlsym uses calloc. "Known" hack to return NULL for the first allocation
    // http://code.google.com/p/chromium/issues/detail?id=28244
    // http://src.chromium.org/viewvc/chrome/trunk/src/base/process_util_linux.cc?r1=32953&r2=32952
    callocp = null_calloc;
#endif
    callocp = (void *(*) (size_t, size_t)) LoadFunction("calloc");
    mallocp = (void *(*) (size_t)) LoadFunction("malloc");
    reallocp = (void *(*) (void*, size_t)) LoadFunction("realloc");
    aligned_allocp = (void *(*)(size_t, size_t)) LoadFunction("aligned_alloc");
    posix_memalignp = (int (*)(void **, size_t, size_t)) LoadFunction("posix_memalign");
    freep = (void (*) (void*)) LoadFunction("free");

#ifndef __MACH__
    memalignp = (void *(*)(size_t, size_t)) LoadFunction("memalign");
#endif
}

namespace dmMemProfile
{
    void InitializeLibrary(dmMemProfile::InternalData*);
}

extern "C"
DM_DLLEXPORT void dmMemProfileInitializeLibrary(dmMemProfile::InternalData* internal_data)
{
    dmMemProfile::InitializeLibrary(internal_data);
}

#endif

namespace dmMemProfile
{
#if defined(DM_MEMPROFILE_INTERPOSE)
    void __attribute__ ((destructor)) FinalizeLibrary();

    pthread_mutex_t* g_Mutex = 0;
    Stats* g_ExtStats = 0;
    static uint64_t g_BaseAddress = 0;
    static uint64_t g_AppSize = 0;

    PropertyRegisterGroupFn     m_PropertyRegisterGroup;
    PropertyRegisterGroupU32Fn  m_PropertyRegisterU32;
    PropertyAddU32Fn            m_PropertyAddU32;

    ProfileIdx g_ProfileGroup = 0;
    ProfileIdx g_ProfileAllocations = 0;
    ProfileIdx g_ProfileAmount = 0;

    int g_TraceFile = -1;
    static bool g_TraceEnabled = false;
#else
    static void InitializeLibrary(InternalData* data);

    void Initialize()
    {
        InitializeEmbedded();
    }

#endif

    static int32_atomic_t g_Active = 0;

#if defined(DM_MEMORY_SCOPES)
    struct Allocation
    {
        size_t m_Size;
        HScope m_Scope;
    };

    typedef dmHashTable64<Allocation> AllocationTable;

    struct DM_ALIGNED(128) AllocationShard
    {
        AllocationTable* m_Live;
#if defined(DM_MEMPROFILE_INTERPOSE)
        // The standalone preloadable library cannot depend on dlib.
        pthread_mutex_t m_Mutex;
#elif !defined(DM_MEMPROFILE_SINGLE_THREADED)
        dmMutex::HMutex m_Mutex;
#endif

        void Lock()
        {
#if defined(DM_MEMPROFILE_INTERPOSE)
            pthread_mutex_lock(&m_Mutex);
#elif !defined(DM_MEMPROFILE_SINGLE_THREADED)
            dmMutex::Lock(m_Mutex);
#endif
        }

        void Unlock()
        {
#if defined(DM_MEMPROFILE_INTERPOSE)
            pthread_mutex_unlock(&m_Mutex);
#elif !defined(DM_MEMPROFILE_SINGLE_THREADED)
            dmMutex::Unlock(m_Mutex);
#endif
        }

    };

#if defined(DM_MEMPROFILE_SINGLE_THREADED)
    static const uint32_t SHARD_COUNT = 1;
#else
    static const uint32_t SHARD_BITS = 6;
    static const uint32_t SHARD_COUNT = 1U << SHARD_BITS;
#endif
    static AllocationShard g_Shards[SHARD_COUNT];
    static uint32_t        g_Generation;
    static GetScopeFn      g_GetScope;
    static ScopeCounters*  g_Scopes;
#if defined(DM_PLATFORM_LINUX)
    // The dynamic TLS resolver may allocate. The profiler is linked or preloaded at startup.
    static __thread bool g_Recording __attribute__((tls_model("initial-exec")));
#elif !defined(DM_MEMPROFILE_WRAP)
    static DM_MEMORY_THREAD_LOCAL bool g_Recording;
#endif

    static inline AllocationShard* GetShard(uintptr_t address)
    {
#if defined(DM_MEMPROFILE_SINGLE_THREADED)
        return g_Shards;
#else
        // Mix the aligned address into the high bits so fixed-size blocks and
        // page-aligned allocations spread across locks.
        uint64_t hash = (address >> 4) * 0x9e3779b97f4a7c15ULL;
        return &g_Shards[hash >> (64 - SHARD_BITS)];
#endif
    }

    // Table growth can call the allocator again. Bypass the hooks for that
    // thread until the table is consistent and the shard lock is released.
    struct TrackingLock
    {
        AllocationShard* m_Shard;

        TrackingLock(uintptr_t address)
        : m_Shard(GetShard(address))
        {
            g_Recording = true;
            m_Shard->Lock();
        }

        ~TrackingLock()
        {
            m_Shard->Unlock();
            g_Recording = false;
        }

        bool MoveTo(uintptr_t address)
        {
            AllocationShard* destination = GetShard(address);
            if (destination == m_Shard)
            {
                return true;
            }

            // The caller cannot publish realloc's result until we return.
            // Drop the old lock first so opposite moves never wait on each other.
            uint32_t generation = g_Generation;
            m_Shard->Unlock();
            m_Shard = destination;
            m_Shard->Lock();
            return generation == g_Generation;
        }

    };

    extern "C" DM_DLLEXPORT void dmMemProfileSetScopeCounters(GetScopeFn get_scope, ScopeCounters* counters)
    {
        dmAtomicStoreRelease32(&g_Active, 0);
        // Only a project change takes all the locks. A realloc between shards
        // must not carry ownership or balances into the next project.
        for (uint32_t i = 0; i < SHARD_COUNT; ++i)
        {
            g_Shards[i].Lock();
        }

        ++g_Generation;
        g_GetScope = get_scope;
        g_Scopes = counters;
        if (counters)
        {
            memset(counters, 0, sizeof(ScopeCounters) * MAX_SCOPES);
        }

        const uint32_t capacity = 4096 / SHARD_COUNT;
        for (uint32_t i = 0; i < SHARD_COUNT; ++i)
        {
            AllocationShard& shard = g_Shards[i];
            delete shard.m_Live;
            shard.m_Live = 0;
            if (counters)
            {
                shard.m_Live = new AllocationTable();
                shard.m_Live->SetCapacity(capacity - 1, capacity);
            }

            shard.Unlock();
        }

        dmAtomicStoreRelease32(&g_Active, counters ? 1 : 0);
    }

#if defined(DM_EMBEDDED_MEMPROFILE)
    void InitializeEmbedded()
    {
        Library library = { InitializeLibrary, dmMemProfileSetScopeCounters };
        Initialize(library);
    }

#endif

    static void ForgetAllocation(AllocationTable* table, uintptr_t address)
    {
        Allocation* allocation = table->Get(address);
        if (!allocation) // Allocated before tracking started or outside the intercepted heap.
        {
            return;
        }

        RemoveAllocations(g_Scopes[allocation->m_Scope].m_Stats, allocation->m_Size, 1);
        table->Erase(address);
    }

    static void RecordAllocation(TrackingLock& lock, uintptr_t address, size_t size, uintptr_t old_address)
    {
        AllocationTable* table = lock.m_Shard->m_Live;
        if (!table)
        {
            return;
        }

        // A reader can sample the counters during realloc. Apply the size
        // change once and keep the live block count stable even when it moves.
        Allocation* old = old_address ? table->Get(old_address) : 0;
        bool new_block = old == 0;
        HScope scope = old ? old->m_Scope : g_GetScope();
        size_t old_size = old ? old->m_Size : 0;
        if (old)
        {
            table->Erase(old_address);
        }

        if (old_address && old_address != address)
        {
            if (!lock.MoveTo(address))
            {
                return;
            }

            table = lock.m_Shard->m_Live;
        }

        // A library may free through an entry point we do not intercept.
        // If that address is reused, retire the stale entry first.
        ForgetAllocation(table, address);
        if (table->Full())
        {
            uint32_t capacity = table->Capacity() * 2;
            table->SetCapacity(capacity - 1, capacity);
        }

        Allocation allocation = { size, scope };
        table->Put(address, allocation);
        AddAllocation(g_Scopes[scope].m_Stats, size, old_size, new_block);
    }

#endif

#if defined(DM_MEMPROFILE_INTERPOSE)
    static ProfileIdx* GetProfileGroup()
    {
        return &g_ProfileGroup;
    }

    void InitializeLibrary(dmMemProfile::InternalData* internal_data)
    {
        *internal_data->m_IsEnabled = true;
        if (g_Mutex)
        {
            // The process may load another game.project after a reboot.
            return;
        }

        Log(STDERR_FILENO, "dmMemProfile loaded\n");

        pthread_mutexattr_t attr;
        int ret = pthread_mutexattr_init(&attr);
        assert(ret == 0);
        ret = pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
        assert(ret == 0);

        g_Mutex = new pthread_mutex_t;
        ret = pthread_mutex_init(g_Mutex, &attr);
        assert(ret == 0);
        ret = pthread_mutexattr_destroy(&attr);
        assert(ret == 0);

#if defined(DM_MEMORY_SCOPES)
        // Keep the locks alive across reboots so an in-flight hook can finish.
        for (uint32_t i = 0; i < SHARD_COUNT; ++i)
        {
            ret = pthread_mutex_init(&g_Shards[i].m_Mutex, 0);
            assert(ret == 0);
        }

#endif

        g_ExtStats = internal_data->m_Stats;

        if (m_PropertyRegisterGroup)
        {
            g_ProfileGroup = m_PropertyRegisterGroup("Memory", "", 0);
            g_ProfileAllocations = m_PropertyRegisterU32("Allocations", "Num allocations", 0, 0, GetProfileGroup);
            g_ProfileAmount = m_PropertyRegisterU32("Amount", "Total amount (bytes)", 0, 0, GetProfileGroup);
        }

        char* trace = getenv("DMMEMPROFILE_TRACE");
        if (trace && strlen(trace) > 0 && trace[0] != '0')
        {
            GetBaseAddress(&g_BaseAddress, &g_AppSize);
            g_TraceFile = open("memprofile.trace", O_WRONLY|O_CREAT|O_TRUNC, S_IRUSR|S_IWUSR|S_IRGRP|S_IROTH);
            g_TraceEnabled = g_TraceFile != -1;
            if (g_TraceFile == -1)
            {
                Log(STDERR_FILENO, "WARNING: Unable to open memprofile.trace\n");
            }
        }
        dmAtomicStoreRelease32(&g_Active, 1);
    }

    void FinalizeLibrary()
    {
        if (!g_Mutex)
        {
            return;
        }

        int ret;
        ret = pthread_mutex_lock(dmMemProfile::g_Mutex);
        assert(ret == 0);

        if (g_TraceFile != -1)
            close(g_TraceFile);
        g_TraceFile = -1;

        ret = pthread_mutex_unlock(dmMemProfile::g_Mutex);
        assert(ret == 0);
        // NOTE: We don't destory the mutex here. DumpBacktrace can run *after* FinalizeLibrary
        // We leak a mutex delibrity here
    }

    void DumpBacktracePlatform(int file)
    {
        char buf[256];
        const int maxbt = 32;
        void* backt[maxbt];

        uintptr_t app_start = dmMemProfile::g_BaseAddress;
        uintptr_t app_end = app_start + dmMemProfile::g_AppSize;

        int n_bt = backtrace(backt, maxbt);

        for (int i = 0; i < n_bt; ++i)
        {
            uintptr_t addr = (uintptr_t)backt[i];
            if (addr >= app_start && addr < app_end)
            {
                addr -= app_start;
            }
            snprintf(buf, sizeof(buf), "%p ", (void*)addr);
            Log(file, buf);
        }
    }

    void DumpBacktrace(char type, void* ptr, uint32_t size)
    {
        static int32_atomic_t call_depth = 0;

        if (!g_TraceEnabled)
        {
            return;
        }

        int ret = pthread_mutex_lock(dmMemProfile::g_Mutex);
        assert(ret == 0);

        if (g_TraceFile == -1)
        {
            ret = pthread_mutex_unlock(dmMemProfile::g_Mutex);
            assert(ret == 0);
            return;
        }

        // Avoid recursive calls to DumpBacktrace. backtrace can allocate memory...
        if (dmAtomicIncrement32(&call_depth) > 0)
        {
            dmAtomicDecrement32(&call_depth);
            pthread_mutex_unlock(dmMemProfile::g_Mutex);
            return;
        }

        char buf[256];
        snprintf(buf, sizeof(buf), "%c %p 0x%x ", type, ptr, (int32_t) size);
        Log(g_TraceFile, buf);

        DumpBacktracePlatform(g_TraceFile);

        Log(g_TraceFile, "\n");

        dmAtomicDecrement32(&call_depth);
        ret = pthread_mutex_unlock(dmMemProfile::g_Mutex);
        assert(ret == 0);
    }
#endif
}

#if defined(DM_MEMPROFILE_INTERPOSE)
static size_t GetUsableSize(void* ptr)
{
#if defined(__linux__)
    return malloc_usable_size(ptr);
#elif defined(__MACH__)
    return malloc_size(ptr);
#else
    #error "Unsupported platform"
#endif
}

static void OnAllocation(void* ptr, size_t size)
{
    dmMemProfile::DumpBacktrace('M', ptr, size);
    if (!ptr || !dmMemProfile::g_ExtStats)
    {
        return;
    }

    dmAtomicAdd32(&dmMemProfile::g_ExtStats->m_TotalAllocated, (uint32_t)size);
    dmAtomicAdd32(&dmMemProfile::g_ExtStats->m_TotalActive, (uint32_t)size);
    dmAtomicAdd32(&dmMemProfile::g_ExtStats->m_AllocationCount, 1U);

    if (dmMemProfile::m_PropertyAddU32)
    {
        dmMemProfile::m_PropertyAddU32(dmMemProfile::g_ProfileAllocations, 1U);
        dmMemProfile::m_PropertyAddU32(dmMemProfile::g_ProfileAmount, size);
    }
}

#endif

static inline bool ShouldTrack()
{
    if (!dmAtomicLoadAcquire32(&dmMemProfile::g_Active))
    {
        return false;
    }

#if defined(DM_MEMORY_SCOPES)
    return !dmMemProfile::g_Recording;
#else
    return true;
#endif
}

#if defined(DM_MEMORY_SCOPES)
static void ForgetPointer(void* ptr)
{
    dmMemProfile::TrackingLock lock((uintptr_t)ptr);
    if (lock.m_Shard->m_Live)
    {
        dmMemProfile::ForgetAllocation(lock.m_Shard->m_Live, (uintptr_t)ptr);
    }
}

#endif

static void* TrackAllocation(void* ptr, size_t size)
{
    if (!ShouldTrack())
    {
        return ptr;
    }

#if defined(DM_MEMPROFILE_INTERPOSE)
    size = ptr ? GetUsableSize(ptr) : 0;
#endif
#if defined(DM_MEMORY_SCOPES)
    if (ptr)
    {
        dmMemProfile::TrackingLock lock((uintptr_t)ptr);
        dmMemProfile::RecordAllocation(lock, (uintptr_t)ptr, size, 0);
    }

#endif
#if defined(DM_MEMPROFILE_INTERPOSE)
    OnAllocation(ptr, size);
#endif
    return ptr;
}

#if defined(DM_MEMPROFILE_INTERPOSE)
extern "C"
DM_DLLEXPORT void* malloc(size_t size)
{
    if (!mallocp)
    {
        CreateHooks();
    }

    return TrackAllocation(mallocp(size), size);
}

#ifndef __MACH__
extern "C"
DM_DLLEXPORT void* memalign(size_t alignment, size_t size)
{
    if (!memalignp)
    {
        CreateHooks();
    }

    return TrackAllocation(memalignp(alignment, size), size);
}

#endif

extern "C"
DM_DLLEXPORT void* aligned_alloc(size_t alignment, size_t size)
{
    if (!aligned_allocp)
    {
        CreateHooks();
    }

    return TrackAllocation(aligned_allocp(alignment, size), size);
}

extern "C"
DM_DLLEXPORT int posix_memalign(void** memptr, size_t alignment, size_t size)
{
    if (!posix_memalignp)
    {
        CreateHooks();
    }

    int ret = posix_memalignp(memptr, alignment, size);
    TrackAllocation(ret == 0 ? *memptr : 0, size);
    return ret;
}

extern "C"
DM_DLLEXPORT void* calloc(size_t count, size_t size)
{
    if (!callocp)
    {
        CreateHooks();
    }

    return TrackAllocation(callocp(count, size), count * size);
}

extern "C"
DM_DLLEXPORT void* realloc(void* ptr, size_t size)
{
    if (!ptr)
    {
        return malloc(size);
    }

    if (!reallocp)
    {
        CreateHooks();
    }

    if (!ShouldTrack())
    {
        return reallocp(ptr, size);
    }

    size_t old_size = dmMemProfile::g_ExtStats || dmMemProfile::g_TraceEnabled ? GetUsableSize(ptr) : 0;
    void* result;
    size_t new_size;
    {
#if defined(DM_MEMORY_SCOPES)
        // Keep the old address reserved until we know the outcome. Another
        // thread can acquire a moved block's old address immediately.
        uintptr_t address = (uintptr_t)ptr;
        dmMemProfile::TrackingLock lock(address);
#endif
        result = reallocp(ptr, size);
        if (!result)
        {
#if defined(__linux__)
            // glibc releases the allocation on realloc(ptr, 0).
            if (size != 0)
            {
                return 0;
            }

#else
            return 0;
#endif
        }

        new_size = result ? GetUsableSize(result) : 0;
#if defined(DM_MEMORY_SCOPES)
        if (result)
        {
            dmMemProfile::RecordAllocation(lock, (uintptr_t)result, new_size, address);
        }
        else if (lock.m_Shard->m_Live)
        {
            dmMemProfile::ForgetAllocation(lock.m_Shard->m_Live, address);
        }

#endif
    }

    dmMemProfile::DumpBacktrace('F', ptr, old_size);
    if (dmMemProfile::g_ExtStats)
    {
        dmAtomicSub32(&dmMemProfile::g_ExtStats->m_TotalActive, (uint32_t)old_size);
    }

    if (result)
    {
        OnAllocation(result, new_size);
    }

    return result;
}

#ifdef __MACH__
extern "C"
DM_DLLEXPORT void* reallocf(void* ptr, size_t size)
{
    void* result = realloc(ptr, size);
    if (!result)
    {
        free(ptr);
    }

    return result;
}

#endif

DM_DLLEXPORT void free(void* ptr)
{
    if (!ptr)
    {
        return;
    }

    if (!freep)
    {
        CreateHooks();
    }

    if (!ShouldTrack())
    {
        freep(ptr);
        return;
    }

    size_t size = dmMemProfile::g_ExtStats || dmMemProfile::g_TraceEnabled ? GetUsableSize(ptr) : 0;
#if defined(DM_MEMORY_SCOPES)
    ForgetPointer(ptr);
#endif
    if (dmMemProfile::g_ExtStats)
    {
        dmAtomicSub32(&dmMemProfile::g_ExtStats->m_TotalActive, (uint32_t)size);
    }

    dmMemProfile::DumpBacktrace('F', ptr, size);
    freep(ptr);
}

DM_DLLEXPORT void* operator new(size_t size)
{
    return malloc(size);
}

DM_DLLEXPORT void operator delete(void* ptr)
{
    free(ptr);
}

DM_DLLEXPORT void* operator new[](size_t size)
{
    return malloc(size);
}

DM_DLLEXPORT void operator delete[](void* ptr)
{
    free(ptr);
}

#else // Linked allocator hooks

static void TrackFree(void* ptr)
{
    if (ptr && ShouldTrack())
    {
        ForgetPointer(ptr);
    }
}

#if defined(DM_MEMPROFILE_WRAP)
// --wrap redirects calls at link time. Use the requested size because the
// allocator's private bookkeeping is not available on every target.
extern "C"
{
#if defined(__EMSCRIPTEN__)
    // Keep the _malloc and _free exports for JavaScript callers.
    void* malloc(size_t size)
    {
        return TrackAllocation(emscripten_builtin_malloc(size), size);
    }

    void free(void* ptr)
    {
        TrackFree(ptr);
        emscripten_builtin_free(ptr);
    }

#else
    void* __real_malloc(size_t size);
    void  __real_free(void* ptr);

    void* __wrap_malloc(size_t size)
    {
        return TrackAllocation(__real_malloc(size), size);
    }

    void __wrap_free(void* ptr)
    {
        TrackFree(ptr);
        __real_free(ptr);
    }

#endif

    void* __real_calloc(size_t count, size_t size);
    void* __real_realloc(void* ptr, size_t size);
    void* __real_memalign(size_t alignment, size_t size);
    int   __real_posix_memalign(void** ptr, size_t alignment, size_t size);

    void* __wrap_calloc(size_t count, size_t size)
    {
        return TrackAllocation(__real_calloc(count, size), count * size);
    }

    void* __wrap_memalign(size_t alignment, size_t size)
    {
        return TrackAllocation(__real_memalign(alignment, size), size);
    }

    int __wrap_posix_memalign(void** ptr, size_t alignment, size_t size)
    {
        int result = __real_posix_memalign(ptr, alignment, size);
        if (result == 0)
        {
            TrackAllocation(*ptr, size);
        }

        return result;
    }

}
#endif

static void* NativeRealloc(void*, void* ptr, size_t size)
{
#if defined(DM_MEMPROFILE_WRAP)
    return __real_realloc(ptr, size);
#else
    return realloc(ptr, size);
#endif
}

static void* TrackRealloc(dmMemProfile::ReallocFn fn, void* context, void* ptr, size_t size)
{
    if (!fn)
    {
        fn = NativeRealloc;
    }

    if (!ShouldTrack())
    {
        return fn(context, ptr, size);
    }

    if (!ptr)
    {
        return TrackAllocation(fn(context, 0, size), size);
    }

    uintptr_t address = (uintptr_t)ptr;
    dmMemProfile::TrackingLock lock(address);
    void* result = fn(context, ptr, size);
    if (result)
    {
        dmMemProfile::RecordAllocation(lock, (uintptr_t)result, size, address);
    }
    else if (!size && lock.m_Shard->m_Live)
    {
        dmMemProfile::ForgetAllocation(lock.m_Shard->m_Live, address);
    }

    return result;
}

#if defined(DM_MEMPROFILE_WRAP)
extern "C" void* __wrap_realloc(void* ptr, size_t size)
{
    return TrackRealloc(NativeRealloc, 0, ptr, size);
}

#endif

namespace dmMemProfile
{
    static void InitializeLibrary(InternalData* data)
    {
        *data->m_IsEnabled = true;
#if !defined(DM_MEMPROFILE_SINGLE_THREADED)
        // Like the registry, these mutexes live across project restarts.
        if (g_Shards[0].m_Mutex)
        {
            return;
        }

        for (uint32_t i = 0; i < SHARD_COUNT; ++i)
        {
            g_Shards[i].m_Mutex = dmMutex::New();
        }

#endif
#if defined(DM_MEMPROFILE_PORTABLE)
        static const AllocationHooks hooks = { TrackAllocation, TrackRealloc, TrackFree };
        g_AllocationHooks = &hooks;
#endif
    }

}

#if defined(DM_MEMPROFILE_PORTABLE)
// The remaining targets have no linker support for wrapping libc.
void* operator new(size_t size)
{
    return TrackAllocation(malloc(size ? size : 1), size);
}

void* operator new[](size_t size)
{
    return ::operator new(size);
}

void operator delete(void* ptr) throw()
{
    TrackFree(ptr);
    free(ptr);
}

void operator delete[](void* ptr) throw()
{
    ::operator delete(ptr);
}

#if defined(__cpp_sized_deallocation)
void operator delete(void* ptr, size_t) throw()
{
    ::operator delete(ptr);
}

void operator delete[](void* ptr, size_t) throw()
{
    ::operator delete(ptr);
}

#endif
#endif
#endif // DM_MEMPROFILE_INTERPOSE

#endif
