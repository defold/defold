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

#ifndef DMRENDER_RENDER_SCRIPT_H
#define DMRENDER_RENDER_SCRIPT_H

#include <dlib/array.h>
#include <dlib/hashtable.h>
#include <dlib/message.h>

#include <graphics/graphics.h>
#include <script/script.h>
#include <script/script_instance.h>

#include "render.h"
#include "render_command.h"
#include "render_frame.h"
#include "render_private.h"

namespace dmRender
{
    enum RenderScriptFunction
    {
        RENDER_SCRIPT_FUNCTION_INIT,
        RENDER_SCRIPT_FUNCTION_UPDATE,
        RENDER_SCRIPT_FUNCTION_ONMESSAGE,
        RENDER_SCRIPT_FUNCTION_ONRELOAD,
        MAX_RENDER_SCRIPT_FUNCTION_COUNT
    };

    struct RenderScript
    {
        int             m_FunctionReferences[MAX_RENDER_SCRIPT_FUNCTION_COUNT];
        RenderContext*  m_RenderContext;
        const char*     m_SourceFileName;
        int             m_InstanceReference;
    };

    struct RenderResource
    {
        // Some types need an asset handle of 64-bit, and some needs a pointer
        // so this struct needs to handle both for 32-bit systems
        uint64_t                         m_Resource;
        const dmGraphics::HRenderTarget* m_RenderTarget;
        RenderResourceType               m_Type;

        uint64_t GetHandle() const
        {
            return m_RenderTarget ? *m_RenderTarget : m_Resource;
        }
    };

    static const uint32_t MAX_PREDICATE_COUNT = 64;
    struct RenderScriptInstance
    {
        dmScript::ScriptInstance      m_ScriptInstance;
        // Borrowed view into the active frame; never owns command or operand memory.
        dmArray<Command>              m_CommandBuffer;
        dmHashTable64<RenderResource> m_RenderResources;
        Predicate*                    m_Predicates[MAX_PREDICATE_COUNT];
        RenderContext*                m_RenderContext;
        HRenderScript                 m_RenderScript;
        dmScript::ScriptWorld*        m_ScriptWorld;
        // Lifecycle commands use lazy scratch storage and are discarded before update.
        // Synchronous updates record and replay through the same frame-owned path.
        HRenderFrameStorage           m_ScratchFrame;
        HRenderFrameStorage           m_RecordingFrame;
        FRenderScriptResourceCapture  m_CaptureResources;
        void*                         m_ResourceCaptureContext;
        void*                         m_ResourceOwner;
        uint32_t                      m_CommandCapacity;
        uint32_t                      m_CommandTable;
        HRenderCamera                 m_SelectedRenderCamera;
        RenderFrameResult             m_RecordingResult;
        uint32_t                      m_PredicateCount;
        uint32_t                      m_UniqueScriptId;
        int                           m_InstanceReference;
        int                           m_RenderScriptDataReference;
        int                           m_ContextTableReference;
        uint8_t                       m_SelectedCameraUseFrustum : 1;
    };

    void InitializeRenderScriptContext(RenderScriptContext& context, dmGraphics::HContext graphics_context, dmScript::HContext script_context, uint32_t command_buffer_size);
    void FinalizeRenderScriptContext(RenderScriptContext& context, dmScript::HContext script_context);

    void InitializeRenderScriptCameraContext(HRenderContext render_context, dmScript::HContext script_context);
    void FinalizeRenderScriptCameraContext(HRenderContext render_context);

    // Advance timers after message dispatch on a skipped frame. Drawing commands and
    // camera selection changes are discarded even if a callback restores the window.
    void UpdateRenderScriptTimers(HRenderScriptInstance instance, float dt);
}

#endif // DMRENDER_RENDER_SCRIPT_H
