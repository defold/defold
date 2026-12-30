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

#ifndef DM_FONT_RES_FONT_H
#define DM_FONT_RES_FONT_H

#include <dmsdk/gamesys/resources/res_ttf.h>
#include <dmsdk/dlib/array.h>
#include <dmsdk/resource/resource.h>

namespace dmGameSystem
{
    // A resource keeps its identity across reloads. A job or a captured frame
    // can still be using the previous face after a fallback has been removed.
    struct TTFFace
    {
        TTFResource* m_Resource;
        HFont        m_Font;
        uint32_t     m_RefCount;
    };

    typedef void (*FTTFReload)(void* context, HFont previous, HFont replacement);

    struct TTFListener
    {
        FTTFReload m_Reload;
        void*      m_Context;
    };

    struct TTFResource
    {
        dmArray<TTFListener> m_Listeners;
        TTFFace*             m_Face;
    };

    // Only the game owner takes and releases references. Workers borrow the
    // font until the job finishes or is cancelled.
    static inline void ReleaseTTFFace(TTFFace* face)
    {
        if (--face->m_RefCount == 0)
        {
            FontDestroy(face->m_Font);
            delete face;
        }
    }

    static inline TTFFace* AcquireTTFReference(dmResource::HFactory factory, TTFResource* resource)
    {
        dmResource::IncRef(factory, resource);
        ++resource->m_Face->m_RefCount;
        return resource->m_Face;
    }

    static inline void ReleaseTTFReference(dmResource::HFactory factory, TTFFace* face)
    {
        TTFResource* resource = face->m_Resource;
        ReleaseTTFFace(face);
        dmResource::Release(factory, resource);
    }

}

#endif // DM_FONT_RES_FONT_H
