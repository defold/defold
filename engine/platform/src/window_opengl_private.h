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

#ifndef DM_WINDOW_OPENGL_PRIVATE_H
#define DM_WINDOW_OPENGL_PRIVATE_H

namespace dmPlatform
{
    struct OpenGLContextAPI
    {
        const void* m_LastBinding;
        bool        (*m_IsCurrent)(const void* binding);
        bool        (*m_SetCurrent)(const void* binding, bool bind);

        bool IsCurrent() const
        {
            return m_IsCurrent(m_LastBinding);
        }

        bool SetCurrent(bool bind) const
        {
            return m_SetCurrent(m_LastBinding, bind);
        }

    };

    inline const OpenGLContextAPI*& ThreadOpenGLContextAPI()
    {
        static thread_local const OpenGLContextAPI* api = 0;
        return api;
    }

    inline const OpenGLContextAPI* CurrentOpenGLContextAPI()
    {
        const OpenGLContextAPI* api = ThreadOpenGLContextAPI();
        return api && api->IsCurrent() ? api : 0;
    }

    // A different API must release the calling thread first. The caller saves its native handles only on success.
    inline bool BindOpenGLContext(const OpenGLContextAPI& api, const void* next)
    {
        const OpenGLContextAPI* previous = CurrentOpenGLContextAPI();
        if (previous && previous != &api && !previous->SetCurrent(false))
        {
            return false;
        }

        if (!api.m_SetCurrent(next, true))
        {
            if (previous && !previous->IsCurrent())
            {
                previous->SetCurrent(true);
            }

            return false;
        }

        ThreadOpenGLContextAPI() = &api;
        return true;
    }

}

#endif // DM_WINDOW_OPENGL_PRIVATE_H
