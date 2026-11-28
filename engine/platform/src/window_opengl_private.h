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
        bool (*m_IsCurrent)();
        bool (*m_SetCurrent)(bool bind);
    };

    inline const OpenGLContextAPI*& ThreadOpenGLContextAPI()
    {
        static thread_local const OpenGLContextAPI* api = 0;
        return api;
    }

    inline const OpenGLContextAPI* CurrentOpenGLContextAPI()
    {
        const OpenGLContextAPI* api = ThreadOpenGLContextAPI();
        return api && api->m_IsCurrent() ? api : 0;
    }

    // A native API can replace its own binding. A different API must release the calling thread first.
    // Keep native handles by value so switching contexts never needs to dereference the previous window.
    template <typename Binding>
    bool BindOpenGLContext(const Binding& next)
    {
        static thread_local Binding last;
        static const OpenGLContextAPI api = {
            []() {
                return last.IsCurrent();
            },
            [](bool bind) {
                return last.SetCurrent(bind);
            }
        };
        const OpenGLContextAPI* previous = CurrentOpenGLContextAPI();
        if (previous && previous != &api && !previous->m_SetCurrent(false))
        {
            return false;
        }

        if (!next.SetCurrent(true))
        {
            if (previous && !previous->m_IsCurrent())
            {
                previous->m_SetCurrent(true);
            }

            return false;
        }

        last = next;
        ThreadOpenGLContextAPI() = &api;
        return true;
    }

}

#endif // DM_WINDOW_OPENGL_PRIVATE_H
