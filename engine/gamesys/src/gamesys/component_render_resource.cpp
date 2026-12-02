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

#include "component_render_resource.h"

namespace dmGameSystem
{
    static void ReleaseComponentRenderResourceCallback(void* context, void* resource)
    {
        dmResource::Release((dmResource::HFactory)context, resource);
    }

    dmRender::RenderFrameResult RetainComponentRenderResource(dmResource::HFactory factory, dmRender::HRenderFrameStorage frame, void* resource)
    {
        dmResource::IncRef(factory, resource);
        dmRender::RenderFrameResult result = dmRender::AddRenderFrameReference(frame, resource, ReleaseComponentRenderResourceCallback, factory);
        if (result != dmRender::RENDER_FRAME_OK)
        {
            dmResource::Release(factory, resource);
        }

        return result;
    }
}
