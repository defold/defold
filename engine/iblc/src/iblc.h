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

#ifndef DM_IBLC_H
#define DM_IBLC_H

namespace dmIblc
{
    typedef struct Context* HContext;

    enum Backend
    {
        BACKEND_AUTO,
        BACKEND_OPENGL,
        BACKEND_OPENGLES,
        BACKEND_VULKAN,
        BACKEND_METAL,
        BACKEND_DIRECTX,
        BACKEND_WEBGPU,
    };

    enum Result
    {
        RESULT_OK                  = 0,
        RESULT_INVALID_ARGUMENT    = -1,
        RESULT_CONTEXT_IN_USE      = -2,
        RESULT_WRONG_THREAD        = -3,
        RESULT_ADAPTER_UNAVAILABLE = -4,
        RESULT_ADAPTER_UNSUPPORTED = -5,
        RESULT_WINDOW_ERROR        = -6,
        RESULT_GRAPHICS_ERROR      = -7,
        RESULT_JOB_SYSTEM_ERROR    = -8,
    };

    struct ContextParams
    {
        ContextParams();

        Backend m_Backend;
        bool    m_VerifyGraphicsCalls;
        bool    m_UseValidationLayers;
    };

    // Owns one hidden platform window, job system and dmGraphics context.
    // Only one IBL context may exist at a time; do not share the graphics/platform
    // globals with another host. Call on the main thread (required by GLFW).
    // On failure, *context is zero and any acquired resources are released.
    Result NewContext(const ContextParams& params, HContext* context);

    // Must run on the creating thread. A wrong-thread call leaves the context alive.
    Result DeleteContext(HContext context);

    Backend     GetBackend(HContext context);
    const char* GetBackendLiteral(Backend backend);
    const char* GetResultLiteral(Result result);

    // Returns the Defold build version. The string is owned by the library.
    const char* GetVersion();
}

#endif // DM_IBLC_H
