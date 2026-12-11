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

#include "screenshot.h"
#include <engine.h>
#include <dmsdk/dlib/context_registry.h>
#include <dmsdk/engine/engine_event.hpp>
#include <dmsdk/extension/extension.hpp>

namespace dmScreenshot
{
    static dmEngine::HEngine g_Engine;

    uint32_t GetCompletedFrameCount()
    {
        return g_Engine ? dmEngine::GetFrameCount(g_Engine) : 0;
    }

    static dmExtension::Result OnPostRender(dmExtension::Params*)
    {
        PostRender();
        return dmExtension::RESULT_OK;
    }

    static dmExtension::Result AppInitialize(dmExtension::AppParams* params)
    {
        HContextRegistry registry = dmExtension::AppParamsGetContextRegistry(params);
        g_Engine = registry ? (dmEngine::HEngine)ContextRegistryGet(registry, ENGINE_CONTEXT_NAME) : 0;
        dmExtension::RegisterCallback(dmExtension::CALLBACK_POST_RENDER, OnPostRender);
        return dmExtension::RESULT_OK;
    }

    static dmExtension::Result OnUpdate(dmExtension::Params*)
    {
        Update();
        return dmExtension::RESULT_OK;
    }

    static void OnEvent(dmExtension::Params*, dmhash_t id, const void* data, uint32_t size)
    {
        if (id == dmEngine::EVENT_STATE && data && size == sizeof(dmEngine::StateEvent) &&
            ((const dmEngine::StateEvent*)data)->m_State == dmEngine::STATE_DELETE_BEGIN)
        {
            Finalize();
        }
    }

    static dmExtension::Result AppFinalize(dmExtension::AppParams*)
    {
        Finalize();
        g_Engine = 0;
        return dmExtension::RESULT_OK;
    }

}

static dmExtension::Result RegisterExtension(dmExtension::HExtension extension)
{
    dmExtension::SetAppInitializeFn(extension, dmScreenshot::AppInitialize);
    dmExtension::SetAppFinalizeFn(extension, dmScreenshot::AppFinalize);
    dmExtension::SetUpdateFn(extension, dmScreenshot::OnUpdate);
    dmExtension::SetEventFn(extension, dmScreenshot::OnEvent);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(ScreenshotCapture, RegisterExtension, 0)
