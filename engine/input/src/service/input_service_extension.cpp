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

#include "input_service.h"
#include <dlib/time.h>
#include <engine.h>
#include <dmsdk/engine/engine_event.hpp>
#include <dmsdk/extension/extension.hpp>

namespace dmInputService
{
    static void OnEvent(dmExtension::Params* params, dmhash_t id, const void* data, uint32_t size)
    {
        if (id != dmEngine::EVENT_STATE || !data || size != sizeof(dmEngine::StateEvent))
        {
            return;
        }

        HContextRegistry registry = dmExtension::ParamsGetContextRegistry(params);
        if (!registry)
        {
            return;
        }

        const dmEngine::StateEvent* event = (const dmEngine::StateEvent*)data;
        if (event->m_State == dmEngine::STATE_INITIALIZED)
        {
            dmEngine::HEngine engine = (dmEngine::HEngine)ContextRegistryGet(registry, ENGINE_CONTEXT_NAME);
            if (engine && event->m_Data.m_Initialized.m_ProjectReady)
            {
                Register(registry, dmTime::GetMonotonicTime);
            }
        }
        else if (event->m_State == dmEngine::STATE_DELETE_BEGIN)
        {
            Unregister(registry);
        }
    }

    static dmExtension::Result AppFinalize(dmExtension::AppParams* params)
    {
        HContextRegistry registry = dmExtension::AppParamsGetContextRegistry(params);
        if (registry)
        {
            Unregister(registry);
        }

        return dmExtension::RESULT_OK;
    }

}

static dmExtension::Result RegisterExtension(dmExtension::HExtension extension)
{
    dmExtension::SetEventFn(extension, dmInputService::OnEvent);
    dmExtension::SetAppFinalizeFn(extension, dmInputService::AppFinalize);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(InputService, RegisterExtension, 0)
