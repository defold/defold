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

#ifndef DMSDK_MEMPROFILE_HPP
#define DMSDK_MEMPROFILE_HPP

#include <dmsdk/dlib/memprofile.h>

/*# Memory scope macros
 * Tag allocations on the current thread until the surrounding block exits.
 * The previous scope is restored automatically, including on early return.
 *
 * @document
 * @name Memory scope macros
 * @language C++
 */

#if defined(DM_MEMORY_SCOPES)
    #include <dmsdk/dlib/atomic.h>
    #include <dmsdk/dlib/inline.h>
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

#if defined(DM_MEMORY_SCOPES)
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

    /*# scope allocations under a literal name or path
     * A single name is relative to the current scope, or starts a root when
     * none is active. A slash-separated path always starts at the root.
     * The call site caches the resolved handle and restores the caller on exit.
     * @name DM_MEMORY_SCOPE
     * @macro
     * @param name [type: const char*] A string literal such as "Decoder" or "Sound/Decoder".
     * @examples
     * ```cpp
     * DM_MEMORY_SCOPE("Decoder");
     * DecodeImage(data);
     * ```
     */
    #define DM_MEMORY_SCOPE(name) DM_MEMORY_SCOPE_LINE(name, __LINE__)

    #define DM_MEMORY_SCOPE_DYN_IMPL(scope, line) dmMemProfile::ScopedTag memory_scope_##line(scope)
    #define DM_MEMORY_SCOPE_DYN_LINE(scope, line) DM_MEMORY_SCOPE_DYN_IMPL(scope, line)

    /*# scope allocations using a runtime name or a registered handle
     * A name creates a child of the current scope. A handle selects its
     * registered path directly, independent of the current scope.
     * @name DM_MEMORY_SCOPE_DYN
     * @macro
     * @param scope [type: const char*|HMemoryScope] A name from a bounded set or a registered handle.
     */
    #define DM_MEMORY_SCOPE_DYN(scope) DM_MEMORY_SCOPE_DYN_LINE(scope, __LINE__)
#else
    inline bool AreScopesEnabled()
    {
        return false;
    }

    #define DM_MEMORY_SCOPE(name)
    #define DM_MEMORY_SCOPE_DYN(scope)
#endif
}

#endif // DMSDK_MEMPROFILE_HPP
