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

#ifndef DM_PROFILE_H
#define DM_PROFILE_H

#include <dmsdk/dlib/profile.h>

// One assignment to a registered U32 property.
struct ProfilePropertyU32
{
    ProfileIdx m_Idx;
    uint32_t   m_Value;
};

// Publish in order. The caller owns the array and only needs to keep it alive during the call.
void ProfilePropertySetU32Batch(const ProfilePropertyU32* properties, uint32_t count);

// Send an explicit reset to the registered property listeners.
void ProfilePropertyReset(ProfileIdx idx);

// Built-in listeners can consume a whole batch under one lock. Other listeners
// receive the same assignments through their existing m_PropertySetU32 callback.
typedef void (*ProfilePropertySetU32BatchFn)(void* ctx, const ProfilePropertyU32* properties, uint32_t count);
void ProfileRegisterProfiler(const char* name, ProfileListener* profiler, ProfilePropertySetU32BatchFn set_u32_batch);

#endif
