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
#endif

namespace dmMemProfile
{
    typedef HMemoryScope HScope;

#if defined(DM_MEMORY_SCOPES)
    extern int32_atomic_t g_ScopesEnabled;
    extern __thread HScope g_CurrentScope;

    DM_FORCE_INLINE bool AreScopesEnabled()
    {
        return dmAtomicLoadAcquire32(&g_ScopesEnabled) != 0;
    }

    // Internal guard used by the scope macros. The disabled path skips TLS entirely.
    struct ScopedTag
    {
        // A compiler builtin such as malloc appears to have no observers of
        // the tag. Keep the writes visible to the interposed implementation.
        volatile HScope* m_Current;
        HScope           m_Previous;

        // A caller-supplied handle must be valid before it indexes the counters.
        static HScope ValidateHandle(HScope scope);

        DM_FORCE_INLINE ScopedTag(HScope scope)
        : m_Current(0)
        {
            if (AreScopesEnabled())
            {
                m_Current = &g_CurrentScope;
                m_Previous = *m_Current;
                *m_Current = ValidateHandle(scope);
            }
        }

        DM_FORCE_INLINE ScopedTag(const char* name)
        : m_Current(0)
        {
            if (AreScopesEnabled())
            {
                m_Current = &g_CurrentScope;
                m_Previous = *m_Current;
                *m_Current = MemoryScopeRegister(m_Previous, name);
            }
        }

        DM_FORCE_INLINE ScopedTag(const char* name, int32_atomic_t* cache)
        : m_Current(0)
        {
            if (!AreScopesEnabled())
            {
                return;
            }

            m_Current = &g_CurrentScope;
            m_Previous = *m_Current;

            // Publish both handles together. Bias the parent so an empty cache
            // differs from a root that fell back to Unscoped (both handles zero).
            uint32_t parent = (uint32_t)m_Previous + 1;
            uint32_t pair = dmAtomicLoadAcquire32(cache);
            if ((pair >> 16) == parent)
            {
                *m_Current = (HScope)pair;
                return;
            }

            HScope scope = MemoryScopeRegister(m_Previous, name);
            dmAtomicStoreRelease32(cache, (parent << 16) | scope);
            *m_Current = scope;
        }

        DM_FORCE_INLINE ~ScopedTag()
        {
            if (m_Current)
            {
                *m_Current = m_Previous;
            }
        }

    };

    #define DM_MEMORY_SCOPE_IMPL(name, line) \
        static int32_atomic_t memory_scope_cache_##line = 0; \
        dmMemProfile::ScopedTag memory_scope_##line("" name, &memory_scope_cache_##line)
    #define DM_MEMORY_SCOPE_LINE(name, line) DM_MEMORY_SCOPE_IMPL(name, line)

    /*# scope allocations under a literal name
     * With no active scope this starts a root. Otherwise it creates a child
     * of the active scope. The call site caches the last parent and child.
     * @name DM_MEMORY_SCOPE
     * @macro
     * @param name [type: const char*] Local name of the scope. Must be a string literal.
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
