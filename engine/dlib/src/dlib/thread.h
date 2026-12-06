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

#ifndef DM_THREAD_H
#define DM_THREAD_H

#include <dmsdk/dlib/thread.h>

// Web jobs run inline because starting a worker can require the browser event loop to run first.
#if defined(DM_HAS_THREADS) && !defined(__EMSCRIPTEN__)
#define DM_USE_JOB_THREADS
#endif

namespace dmThread
{
    /*# check for engine worker thread support
     *
     * @name dmThread::PlatformHasThreadSupport
     * @return true if the engine uses background workers on this platform
     */
    static inline bool PlatformHasThreadSupport()
    {
    #if defined(DM_USE_JOB_THREADS)
        return true;
    #else
        return false;
    #endif
    }
}

#endif // DM_THREAD_H
