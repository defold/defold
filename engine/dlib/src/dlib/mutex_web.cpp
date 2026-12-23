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

// A pthread module needs real mutexes even when tests disable engine workers.
#if defined(__EMSCRIPTEN_PTHREADS__) || !defined(DM_DISABLE_THREADS)

#include "mutex_posix.cpp"

#else

#include "mutex.h"

// Empty implementation for Mutex. Applied to web targets without thread support.
namespace dmMutex
{
    struct Mutex
    {
    };

    HMutex New()
    {
        Mutex* mutex = new Mutex();
        return mutex;
    }

    void Delete(HMutex mutex)
    {
        delete mutex;
    }

    void Lock(HMutex mutex)
    {
    }

    bool TryLock(HMutex mutex)
    {
        return true;
    }

    void Unlock(HMutex mutex)
    {
    }

    void* GetNativeHandle(HMutex mutex)
    {
        (void)mutex;
        return 0;
    }
} // namespace dmMutex

#endif
