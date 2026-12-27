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

#ifndef DM_MEMPROFILE_H
#define DM_MEMPROFILE_H

#include "atomic.h"
#include <dmsdk/dlib/memprofile.h>
#include <stddef.h>

#if defined(DM_MEMORY_SCOPES)
    #include "inline.h"
    #if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
        #define DM_MEMORY_THREAD_LOCAL
    #elif defined(_MSC_VER)
        #define DM_MEMORY_THREAD_LOCAL __declspec(thread)
    #else
        #define DM_MEMORY_THREAD_LOCAL __thread
    #endif
#endif

namespace dmMemProfile
{
    typedef HMemoryScope HScope;
    typedef void* (*ReallocFn)(void* context, void* ptr, size_t size);

    // Explicit reporting is needed only when the allocator cannot be intercepted.
    struct AllocationHooks
    {
        void* (*m_Allocate)(void* ptr, size_t size);
        void* (*m_Reallocate)(ReallocFn fn, void* context, void* ptr, size_t size);
        void  (*m_Free)(void* ptr);
    };

#if defined(DM_MEMORY_SCOPES)
    const uint32_t MAX_SCOPES = 512;
    extern const AllocationHooks* g_AllocationHooks;
    extern int32_atomic_t g_ScopesEnabled;
#if defined(__ANDROID__)
    HScope GetCurrentScope();
    void   SetCurrentScope(HScope scope);
#else
    // Keep scope writes visible even when the compiler treats malloc as a builtin.
    extern DM_MEMORY_THREAD_LOCAL volatile HScope g_CurrentScope;

    DM_FORCE_INLINE HScope GetCurrentScope()
    {
        return g_CurrentScope;
    }

    DM_FORCE_INLINE void SetCurrentScope(HScope scope)
    {
        g_CurrentScope = scope;
    }

#endif

    DM_FORCE_INLINE bool AreScopesEnabled()
    {
        return dmAtomicLoadAcquire32(&g_ScopesEnabled) != 0;
    }

    // Internal guard used by the scope macros. The disabled path skips TLS entirely.
    struct ScopedTag
    {
        HScope m_Previous;
        bool   m_Active;

        // A caller-supplied handle must be valid before it indexes the counters.
        static HScope ValidateHandle(HScope scope);

        // The high half of a cache entry is the parent plus one, or FIXED_PATH for any caller.
        static const uint32_t FIXED_PATH = UINT16_MAX;
        static HScope CacheLiteral(HScope parent, const char* name, int32_atomic_t* cache, bool first);

        DM_FORCE_INLINE ScopedTag(HScope scope)
        : m_Active(AreScopesEnabled())
        {
            if (m_Active)
            {
                m_Previous = GetCurrentScope();
                SetCurrentScope(ValidateHandle(scope));
            }
        }

        DM_FORCE_INLINE ScopedTag(const char* name)
        : m_Active(AreScopesEnabled())
        {
            if (m_Active)
            {
                m_Previous = GetCurrentScope();
                SetCurrentScope(MemoryScopeRegister(m_Previous, name));
            }
        }

        DM_FORCE_INLINE ScopedTag(const char* name, int32_atomic_t* cache)
        : m_Active(AreScopesEnabled())
        {
            if (!m_Active)
            {
                return;
            }

            m_Previous = GetCurrentScope();

            uint32_t pair = dmAtomicLoadAcquire32(cache);
            uint32_t parent = pair >> 16;
            if (parent == (uint32_t)m_Previous + 1 || parent == FIXED_PATH)
            {
                SetCurrentScope((HScope)pair);
                return;
            }

            SetCurrentScope(CacheLiteral(m_Previous, name, cache, pair == 0));
        }

        DM_FORCE_INLINE ~ScopedTag()
        {
            if (m_Active)
            {
                SetCurrentScope(m_Previous);
            }
        }

    };

    #define DM_MEMORY_SCOPE_IMPL(name, line) \
        static int32_atomic_t memory_scope_cache_##line = 0; \
        dmMemProfile::ScopedTag memory_scope_##line("" name, &memory_scope_cache_##line)
    #define DM_MEMORY_SCOPE_LINE(name, line) DM_MEMORY_SCOPE_IMPL(name, line)

    // A literal name is relative to the caller. A slash-separated path always starts at the root.
    #define DM_MEMORY_SCOPE(name) DM_MEMORY_SCOPE_LINE(name, __LINE__)

    #define DM_MEMORY_SCOPE_DYN_IMPL(scope, line) dmMemProfile::ScopedTag memory_scope_##line(scope)
    #define DM_MEMORY_SCOPE_DYN_LINE(scope, line) DM_MEMORY_SCOPE_DYN_IMPL(scope, line)

    // A runtime name selects a child of the current scope. A handle selects its registered path.
    #define DM_MEMORY_SCOPE_DYN(scope) DM_MEMORY_SCOPE_DYN_LINE(scope, __LINE__)
#else
    const uint32_t MAX_SCOPES = 1;

    inline bool AreScopesEnabled()
    {
        return false;
    }

    #define DM_MEMORY_SCOPE(name)
    #define DM_MEMORY_SCOPE_DYN(scope)
#endif

    inline const AllocationHooks* GetAllocationHooks()
    {
#if defined(DM_MEMORY_SCOPES)
        return AreScopesEnabled() ? g_AllocationHooks : 0;
#else
        return 0;
#endif
    }

    struct ScopeStats
    {
        uint64_t m_LiveBytes;
        uint64_t m_PeakBytes;
        uint64_t m_TotalBytes;
        uint64_t m_LiveCount;
        uint64_t m_TotalCount;
    };

    // Returns a process-lifetime path for an index from the snapshot.
    const char* GetScopeName(HScope scope);

    // Copy exclusive counters into a MAX_SCOPES array and return the number
    // of rows written. With tracking off only the empty Unscoped row is returned.
    uint32_t GetScopeStats(ScopeStats* stats);

#if defined(DM_MEMORY_SCOPES)
    HScope RegisterScope(HScope parent, const char* name);

    // Resolve a fixed slash-separated path independently of the current thread's scope.
    HScope RegisterScopePath(const char* path);

    // Sample only live bytes for the per-frame properties while tracking is active.
    // The caller supplies MAX_SCOPES entries.
    uint32_t GetScopeLiveBytes(uint64_t* bytes);

    // The parent index precedes its children in a snapshot. Roots have parent zero.
    HScope GetScopeParent(HScope scope);

    // The local name without the parent path, for hierarchical displays.
    const char* GetScopeLabel(HScope scope);

    // Each private heap has one owner which serializes its resizes and release.
    // Separate heaps can update the same scope concurrently.
    struct Heap
    {
        uint64_t m_LiveBytes;
        uint64_t m_LiveCount;
        HScope   m_Scope;
    };

    void RecordHeapResize(Heap* heap, uint64_t old_size, uint64_t new_size);
    void ReleaseHeap(Heap* heap);

    // A private heap backed by libc already reports each resize itself.
#if defined(__ANDROID__)
    bool IsRecording();
    void SetRecording(bool recording);
#else
    extern DM_MEMORY_THREAD_LOCAL bool g_Recording;

    inline bool IsRecording()
    {
        return g_Recording;
    }

    inline void SetRecording(bool recording)
    {
        g_Recording = recording;
    }

#endif
    struct IgnoreAllocations
    {
        bool m_Previous;
        IgnoreAllocations() : m_Previous(IsRecording())
        {
            SetRecording(true);
        }

        ~IgnoreAllocations()
        {
            SetRecording(m_Previous);
        }

    };
#endif

    /**
     * Memory statistics
     */
    struct Stats
    {
        /// Total memory allocated
        int32_atomic_t m_TotalAllocated;

        /// Total active memory
        int32_atomic_t m_TotalActive;

        /// Total number of allocations
        int32_atomic_t m_AllocationCount;
    };

    /**
     * Initialize memory profiler
     */
    void Initialize();

    /**
     * Finalize memory profiler
     */
    void Finalize();

    /**
     * Check if memory profiling enabled
     * @return True if enabled
     */
    bool IsEnabled();

    /**
     * Get memory allocation statistics
     * @param stats Pointer to memory stats struct
     */
    void GetStats(Stats* stats);
}

#endif // DM_MEMPROFILE_H
