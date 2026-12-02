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

#ifndef DM_GAMESYS_CONTEXT_PRIVATE_H
#define DM_GAMESYS_CONTEXT_PRIVATE_H

#include "gamesys.h"
#include "component_render_state_private.h"
#include <dlib/mutex.h>

namespace dmGameSystem
{
    // Owns built-in type contexts and their rendering bridge, while borrowing engine
    // services. Type addresses remain stable through factory destruction; Finalize
    // closes renderer lifetimes earlier, while those services are still available.
    struct Context
    {
        ContextParams              m_Params;
        SpriteContext              m_SpriteContext;
        ModelContext               m_ModelContext;
        FactoryContext             m_FactoryContext;
        CollectionFactoryContext   m_CollectionFactoryContext;
        LabelContext               m_LabelContext;
        CollectionProxyContext     m_CollectionProxyContext;
        HComponentRenderContext    m_ComponentRenderContext;
        dmRender::HGraphicsService m_GraphicsService;
        // Protect admission only. Factory callbacks and frame retirement can reenter.
        dmMutex::HMutex            m_MutationMutex;
        uint32_t                   m_WorkerMutations;
        uint32_t                   m_RenderMutations;
        // An asynchronous change stays exclusive until its completion publishes the result.
        uint8_t                    m_AsyncResourceMutationPending : 1;
        uint8_t                    m_GraphicsFramePending : 1;
    };

    // Create an internal context with an explicit execution context, frame budget
    // and preparation choice. The engine uses legacy preparation until its components
    // support captured inputs. Keep execution and render contexts alive through Finalize.
    HContext NewContext(const ContextParams& params, dmRender::HRenderExecution execution, const dmRender::RenderFrameLimits& limits, dmRender::RenderFramePreparation preparation);

    // Queued changes hold frame admission closed until completion. They cannot start
    // while inline rendering has graphics commands waiting for Flip.
    dmResource::Result BeginRenderResourceMutation(HContext context);
    void               EndRenderResourceMutation(HContext context);
}

#endif // DM_GAMESYS_CONTEXT_PRIVATE_H
