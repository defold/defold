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

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <dlib/dstrings.h>

#include "memprofile.h"
#include "dlib.h"

#if defined(DM_MEMORY_SCOPES)
    #include "align.h"
    #include "static_assert.h"
    #include "mutex.h"
    #if defined(__ANDROID__)
        #include "thread.h"
    #endif
    #if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
        // A single thread can use one allocation table and plain counters without locks.
        #define DM_MEMPROFILE_SINGLE_THREADED
    #endif
#endif

// Only the real profiler and its tests link allocator hooks.
// Select one hook implementation here so callers use the same scope API on every target.
#if defined(DM_LIBMEMPROFILE)
    #include "hashtable.h"
    #if defined(DM_PLATFORM_MACOS) || defined(DM_PLATFORM_LINUX)
        // Override libc allocator symbols and use RTLD_NEXT to reach the original functions.
        // The system allocator reports the usable size of each block.
        #define DM_MEMPROFILE_INTERPOSE
        #if defined(DM_PLATFORM_MACOS)
            #include <malloc/malloc.h>
        #else
            #include <malloc.h>
        #endif
    #elif defined(__EMSCRIPTEN__) || defined(__ANDROID__)
        // Redirect selected calls with --wrap (see DEFOLD_MEMORY_LINK_FLAGS).
        // Web keeps malloc and free exported for JavaScript and calls Emscripten's builtins.
        #define DM_MEMPROFILE_WRAP
        #if defined(__EMSCRIPTEN__)
            #include <emscripten/heap.h>
        #endif
    #else
        // Track C++ new/delete and explicit SDK allocations. Direct libc calls bypass these hooks.
        #define DM_MEMPROFILE_PORTABLE
    #endif
    #if defined(DM_MEMPROFILE_INTERPOSE) || defined(__APPLE__)
        #include "shared_library.h"
        #include <dlfcn.h>
        #include <unistd.h>
    #elif defined(DM_MEMPROFILE_PORTABLE)
        #include <exception>
        #include <new>
    #endif
#endif

namespace dmMemProfile
{
#if defined(DM_MEMORY_SCOPES)
    // Keep adjacent categories on separate cache lines, including on Apple silicon.
    struct DM_ALIGNED(128) ScopeCounters
    {
        ScopeStats m_Stats;
    };

    DM_STATIC_ASSERT(sizeof(ScopeCounters) == 128, Invalid_Scope_Counter_Stride);
    extern ScopeCounters g_Scopes[MAX_SCOPES];
#if !defined(DM_MEMPROFILE_SINGLE_THREADED)
    dmMutex::HMutex GetNameMutex();
#endif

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
}

// dlib owns the registry and counters, including when the null profiler is linked.
#if !defined(DM_LIBMEMPROFILE)

namespace dmMemProfile
{
#if defined(DM_MEMORY_SCOPES)
#if defined(__ANDROID__)
    // Android's emulated TLS calls malloc on first access from each thread.
    // The allocator hooks must be able to read both values without allocating.
    // The keys survive project reboots and store the values directly.
    static dmThread::TlsKey GetScopeKey()
    {
        static const dmThread::TlsKey key = dmThread::AllocTls();
        return key;
    }

    static dmThread::TlsKey GetRecordingKey()
    {
        static const dmThread::TlsKey key = dmThread::AllocTls();
        return key;
    }

    HScope GetCurrentScope()
    {
        return (HScope)(uintptr_t)dmThread::GetTlsValue(GetScopeKey());
    }

    void SetCurrentScope(HScope scope)
    {
        dmThread::SetTlsValue(GetScopeKey(), (void*)(uintptr_t)scope);
    }

    bool IsRecording()
    {
        return dmThread::GetTlsValue(GetRecordingKey()) != 0;
    }

    void SetRecording(bool recording)
    {
        dmThread::SetTlsValue(GetRecordingKey(), (void*)(uintptr_t)recording);
    }

#else
    DM_MEMORY_THREAD_LOCAL volatile HScope g_CurrentScope;
#if defined(DM_PLATFORM_LINUX)
    // Looking up dynamic TLS from inside malloc can itself allocate.
    __thread bool g_Recording __attribute__((tls_model("initial-exec")));
#else
    DM_MEMORY_THREAD_LOCAL bool g_Recording;
#endif
#endif
    const AllocationHooks* g_AllocationHooks;
    int32_atomic_t         g_ScopesEnabled;
    ScopeCounters          g_Scopes[MAX_SCOPES];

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
    dmMutex::HMutex GetNameMutex()
    {
        // The registry and cached handles survive project restarts.
        static dmMutex::HMutex mutex = dmMutex::New();
        return mutex;
    }

#endif

    // A caller-supplied handle must be valid before it indexes the counters.
    static HScope ValidateHandle(HScope scope)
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

    HScope ScopedTag::BeginLiteral(const char* name, int32_atomic_t* cache)
    {
        // The high half of a cache entry is the parent plus one, or FIXED_PATH for any caller.
        const uint32_t FIXED_PATH = UINT16_MAX;
        HScope previous = GetCurrentScope();
        uint32_t pair = dmAtomicLoadAcquire32(cache);
        uint32_t parent = pair >> 16;
        if (parent != (uint32_t)previous + 1 && parent != FIXED_PATH)
        {
            // After the first lookup only a relative name can miss its cached parent.
            bool fixed = pair == 0 && strchr(name, '/');
            uint32_t key = fixed ? FIXED_PATH : (uint32_t)previous + 1;
            HScope scope = fixed ? RegisterScopePath(name) : RegisterScope(previous, name);
            pair = (key << 16) | scope;
            dmAtomicStoreRelease32(cache, pair);
        }

        SetCurrentScope((HScope)pair);
        return previous;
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

#if !defined(DM_MEMORY_SCOPES)
    void Initialize()
    {
    }

    void Finalize()
    {
    }

#endif

    bool IsEnabled()
    {
        return AreScopesEnabled();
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
        memset(stats, 0, sizeof(*stats));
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
        return dmMemProfile::GetCurrentScope();
    }

#endif
    return 0;
}

HMemoryScope MemoryScopeBegin(const char* name)
{
#if defined(DM_MEMORY_SCOPES)
    if (dmMemProfile::AreScopesEnabled())
    {
        HMemoryScope previous = dmMemProfile::GetCurrentScope();
        dmMemProfile::SetCurrentScope(dmMemProfile::RegisterScope(previous, name));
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
        HMemoryScope previous = dmMemProfile::GetCurrentScope();
        dmMemProfile::SetCurrentScope(dmMemProfile::ValidateHandle(scope));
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
    dmMemProfile::SetCurrentScope(dmMemProfile::ValidateHandle(previous));
#else
    (void)previous;
#endif
}

#else // DM_LIBMEMPROFILE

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

#endif

#if defined(DM_MEMPROFILE_INTERPOSE) || defined(__APPLE__)
static void Log(int file, const char* str)
{
    ssize_t ret = write(file, str, strlen(str));
    (void)ret;
}

static void* LoadFunction(const char* name)
{
    void* fn = dlsym(RTLD_NEXT, name);
    if (!fn)
    {
        const char* error = dlerror();
        Log(STDERR_FILENO, error ? error : name);
        exit(1);
    }
    return fn;
}

#endif

#if defined(DM_MEMPROFILE_INTERPOSE)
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

#endif

namespace dmMemProfile
{
    struct Allocation
    {
        size_t m_Size;
        HScope m_Scope;
    };

    typedef dmHashTable64<Allocation> AllocationTable;

    struct DM_ALIGNED(128) AllocationShard
    {
        AllocationTable* m_Live;
#if !defined(DM_MEMPROFILE_SINGLE_THREADED)
        dmMutex::HMutex m_Mutex;
#endif

        void Lock()
        {
#if !defined(DM_MEMPROFILE_SINGLE_THREADED)
            dmMutex::Lock(m_Mutex);
#endif
        }

        void Unlock()
        {
#if !defined(DM_MEMPROFILE_SINGLE_THREADED)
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
            SetRecording(true);
            m_Shard->Lock();
        }

        ~TrackingLock()
        {
            m_Shard->Unlock();
            SetRecording(false);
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

    static void ResetAllocations(bool enabled)
    {
        dmAtomicStoreRelease32(&g_ScopesEnabled, 0);
        // Only a project change takes all the locks. A realloc between shards
        // must not carry ownership or balances into the next project.
        for (uint32_t i = 0; i < SHARD_COUNT; ++i)
        {
            g_Shards[i].Lock();
        }

        ++g_Generation;
        if (enabled)
        {
            memset(g_Scopes, 0, sizeof(g_Scopes));
        }

        const uint32_t capacity = 4096 / SHARD_COUNT;
        for (uint32_t i = 0; i < SHARD_COUNT; ++i)
        {
            AllocationShard& shard = g_Shards[i];
            delete shard.m_Live;
            shard.m_Live = 0;
            if (enabled)
            {
                shard.m_Live = new AllocationTable();
                shard.m_Live->SetCapacity(capacity - 1, capacity);
            }

            shard.Unlock();
        }

        dmAtomicStoreRelease32(&g_ScopesEnabled, enabled ? 1 : 0);
    }

    void Finalize()
    {
        if (AreScopesEnabled())
        {
            ResetAllocations(false);
        }
    }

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
        HScope scope = old ? old->m_Scope : GetCurrentScope();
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

}

static inline bool ShouldTrack()
{
    return dmMemProfile::AreScopesEnabled() && !dmMemProfile::IsRecording();
}

static inline size_t AllocationSize(void* ptr, size_t requested)
{
#if defined(DM_PLATFORM_LINUX)
    return malloc_usable_size(ptr);
#elif defined(DM_PLATFORM_MACOS)
    return malloc_size(ptr);
#else
    return requested;
#endif
}

static void* TrackAllocation(void* ptr, size_t size)
{
    if (ptr && ShouldTrack())
    {
        dmMemProfile::TrackingLock lock((uintptr_t)ptr);
        dmMemProfile::RecordAllocation(lock, (uintptr_t)ptr, AllocationSize(ptr, size), 0);
    }

    return ptr;
}

static void TrackFree(void* ptr)
{
    if (ptr && ShouldTrack())
    {
        dmMemProfile::TrackingLock lock((uintptr_t)ptr);
        if (lock.m_Shard->m_Live)
        {
            dmMemProfile::ForgetAllocation(lock.m_Shard->m_Live, (uintptr_t)ptr);
        }
    }
}

static void* TrackRealloc(dmMemProfile::ReallocFn fn, void* context, void* ptr, size_t size)
{
    if (!ShouldTrack())
    {
        return fn(context, ptr, size);
    }

    if (!ptr)
    {
        return TrackAllocation(fn(context, 0, size), size);
    }

    // Keep the old address reserved until we know the outcome. Another
    // thread can acquire a moved block's old address immediately.
    uintptr_t address = (uintptr_t)ptr;
    dmMemProfile::TrackingLock lock(address);
    void* result = fn(context, ptr, size);
    if (result)
    {
        dmMemProfile::RecordAllocation(lock, (uintptr_t)result, AllocationSize(result, size), address);
    }

#if !defined(DM_PLATFORM_MACOS)
    // On macOS realloc(ptr, 0) allocates a minimal block and can fail.
    else if (!size && lock.m_Shard->m_Live)
    {
        dmMemProfile::ForgetAllocation(lock.m_Shard->m_Live, address);
    }
#endif

    return result;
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

static void* NativeRealloc(void*, void* ptr, size_t size)
{
    return reallocp(ptr, size);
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

    return TrackRealloc(NativeRealloc, 0, ptr, size);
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

    TrackFree(ptr);
    freep(ptr);
}

#elif defined(DM_MEMPROFILE_WRAP)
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

static void* NativeRealloc(void*, void* ptr, size_t size)
{
    return __real_realloc(ptr, size);
}

extern "C" void* __wrap_realloc(void* ptr, size_t size)
{
    return TrackRealloc(NativeRealloc, 0, ptr, size);
}

#endif

#if defined(__APPLE__)
// Darwin's libc++ bypasses the executable's malloc. Forward to its original
// scalar operators so it retains the handler, array and nothrow semantics.
// Weak definitions let a native extension replace the pair. The symbol names
// are the 64-bit Itanium ABI for operator new(size_t) and operator delete(void*).
DM_DLLEXPORT __attribute__((weak)) void* operator new(size_t size)
{
    typedef void* (*NewFn)(size_t);
    static NewFn allocate = (NewFn)LoadFunction("_Znwm");
    return TrackAllocation(allocate(size), size);
}

DM_DLLEXPORT __attribute__((weak)) void operator delete(void* ptr) throw()
{
    typedef void (*DeleteFn)(void*);
    static DeleteFn release = (DeleteFn)LoadFunction("_ZdlPv");
    TrackFree(ptr);
    release(ptr);
}

#elif defined(DM_MEMPROFILE_PORTABLE)
// Only consult the process-wide handler on failure. It can free storage and
// return, or replace itself, so retry and fetch the current handler each time.
static void* AllocateForNew(size_t size)
{
    for (;;)
    {
        void* ptr = malloc(size ? size : 1);
        if (ptr)
        {
            return TrackAllocation(ptr, size);
        }

        std::new_handler handler = std::get_new_handler();
        if (!handler)
        {
            return 0;
        }

        handler();
    }
}

void* operator new(size_t size)
{
    void* ptr = AllocateForNew(size);
    if (!ptr)
    {
        // Defold builds without exceptions. Ordinary new must never return null.
        std::terminate();
    }

    return ptr;
}

void* operator new[](size_t size)
{
    return ::operator new(size);
}

void* operator new(size_t size, const std::nothrow_t&) throw()
{
    return AllocateForNew(size);
}

void* operator new[](size_t size, const std::nothrow_t&) throw()
{
    return AllocateForNew(size);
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
    ::operator delete[](ptr);
}

#endif
#endif

namespace dmMemProfile
{
    void Initialize()
    {
        if (AreScopesEnabled() || !dLib::IsDebugMode())
        {
            return;
        }

#if !defined(DM_MEMPROFILE_SINGLE_THREADED)
        // Allocate before enabling hooks. These locks survive project restarts.
        if (!g_Shards[0].m_Mutex)
        {
            GetNameMutex();
            for (uint32_t i = 0; i < SHARD_COUNT; ++i)
            {
                g_Shards[i].m_Mutex = dmMutex::New();
            }
        }

#endif
#if defined(DM_MEMPROFILE_PORTABLE)
        static const AllocationHooks hooks = { TrackAllocation, TrackRealloc, TrackFree };
        if (!g_AllocationHooks)
        {
            g_AllocationHooks = &hooks;
        }

#endif
        ResetAllocations(true);
    }

}
#endif // DM_LIBMEMPROFILE
