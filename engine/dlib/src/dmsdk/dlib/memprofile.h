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

#ifndef DMSDK_MEMPROFILE_H
#define DMSDK_MEMPROFILE_H

#include <stdbool.h>
#include <stdint.h>

#if defined(__cplusplus)
extern "C" {
#endif

/*# Memory scopes
 * Tag native allocations on the current thread. Enable Detailed Memory in
 * the profiler settings of game.project to collect allocations in a debug build.
 *
 * @document
 * @name Memory scopes
 * @language C
 */

/*# handle to a registered memory scope
 * Handles remain valid for the lifetime of the process. Zero denotes Unscoped.
 * @typedef
 * @name HMemoryScope
 */
typedef uint16_t HMemoryScope;

/*# check if the engine is tracking memory scopes
 * @name MemoryScopeIsEnabled
 * @return enabled [type:bool] True while collecting allocations.
 */
bool MemoryScopeIsEnabled(void);

/*# register a reusable memory scope
 * The registry copies the name and returns the same handle for repeated
 * registrations of a path. Use a bounded set of names. The path separator
 * '/' is reserved and cannot appear in a local name.
 * @name MemoryScopeRegister
 * @param parent [type:HMemoryScope] Parent handle or zero for a root.
 * @param name [type:const char*] Local name of the scope.
 * @return handle [type:HMemoryScope] Registered handle or zero if unavailable.
 */
HMemoryScope MemoryScopeRegister(HMemoryScope parent, const char* name);

/*# get the active memory scope
 * @name MemoryScopeGetCurrent
 * @return handle [type:HMemoryScope] Current thread's scope or zero if disabled.
 */
HMemoryScope MemoryScopeGetCurrent(void);

/*# begin a child scope
 * Pair each call with MemoryScopeEnd on the same thread, including on early return.
 * @name MemoryScopeBegin
 * @param name [type:const char*] Local name under the current scope.
 * @return previous [type:HMemoryScope] Previous scope to pass to MemoryScopeEnd.
 * @examples
 *
 * ```c
 * HMemoryScope previous = MemoryScopeBegin("Decoder");
 * DecodeImage(data);
 * MemoryScopeEnd(previous);
 * ```
 */
HMemoryScope MemoryScopeBegin(const char* name);

/*# begin a previously registered scope
 * Select an absolute path independent of the current thread's active scope.
 * @name MemoryScopeBeginHandle
 * @param scope [type:HMemoryScope] Handle returned by MemoryScopeRegister or MemoryScopeGetCurrent.
 * @return previous [type:HMemoryScope] Previous scope to pass to MemoryScopeEnd.
 */
HMemoryScope MemoryScopeBeginHandle(HMemoryScope scope);

/*# restore the previous memory scope
 * End nested scopes in reverse order.
 * @name MemoryScopeEnd
 * @param previous [type:HMemoryScope] Handle returned by MemoryScopeBegin or MemoryScopeBeginHandle.
 */
void MemoryScopeEnd(HMemoryScope previous);

#if defined(__cplusplus)
}
#endif

#endif // DMSDK_MEMPROFILE_H
