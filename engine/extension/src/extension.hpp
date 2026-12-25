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

#ifndef DM_EXTENSION_HPP
#define DM_EXTENSION_HPP

#include <dmsdk/extension/extension.hpp>
#include <dmsdk/dlib/memprofile.h>

struct ExtensionDesc;

namespace dmExtension
{
    typedef const ExtensionDesc* HExtensionDesc;

#if defined(DM_MEMORY_SCOPES)
    // Built-in extensions can share an allocation owner without sharing callbacks or names.
    typedef HMemoryScope (*FScopeGetter)();
    void SetMemoryScopeFn(HExtension extension, FScopeGetter fn);

    #define DM_DECLARE_SCOPED_EXTENSION(name, register_fn, unregister_fn, scope_fn) \
        DM_EXTENSION_EXTERN_C void name(void) \
        { \
            static uint8_t DM_ALIGNED(16) desc[DM_EXTENSION_DESC_BUFFER_SIZE]; \
            ExtensionRegisterDesc(desc, sizeof(desc), #name, register_fn, unregister_fn); \
            dmExtension::SetMemoryScopeFn((HExtension)desc, scope_fn); \
        }
#else
    #define DM_DECLARE_SCOPED_EXTENSION(name, register_fn, unregister_fn, scope_fn) DM_DECLARE_EXTENSION(name, register_fn, unregister_fn)
#endif

    /**
     * Extension initialization desc
     */

    /**
     * Get first extension
     * @return extension [type:HExtensionDesc] The first extension, or 0.
     */
    HExtensionDesc GetFirstExtension();

    /**
     * Get next extension
     * @return extension [type:HExtensionDesc] The next extension, or 0.
     */
    HExtensionDesc GetNextExtension(HExtensionDesc extension);

    /**
     * Initialize all extends at application level
     * @param params parameters
     * @return RESULT_OK on success
     */
    Result AppInitialize(AppParams* params);

    /**
     * Initialize all extends level
     * Called after AppInitialize has been called for all extensions
     * @param params parameters
     * @return RESULT_OK on success
     */
    Result Initialize(Params* params);

    /**
     * Finalize all extensions
     * Called before any AppFinalize has been called for any extensions
     * @param params parameters
     * @return RESULT_OK on success
     */
    Result Finalize(Params* params);

    /**
     * Update all extensions
     * Each extension must have been initialized ok
     * @param params parameters
     * @param time accumulated engine simulation time in seconds, including this update
     * @param dt engine update delta in seconds
     * @return RESULT_OK on success
     */
    Result Update(Params* params, float time, float dt);

    /**
     * Call pre render functions for extensions
     * @param params parameters
     */
    void PreRender(Params* params);

    /**
     * Call post render functions for extensions
     * @param params parameters
     */
    void PostRender(Params* params);

    /**
     * Initialize all extends at application level
     * @param params parameters
     * @return RESULT_OK on success
     */
    Result AppFinalize(AppParams* params);

}

#endif // #ifndef DM_EXTENSION_H
