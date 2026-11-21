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

#include <Cocoa/Cocoa.h>
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <glfw/glfw3.h>

namespace dmIblc
{
    struct MainThreadCall
    {
        void  (*m_Callback)(void*);
        void* m_Data;
    };

    static void RunWithApplicationState(void* data)
    {
        MainThreadCall* call = (MainThreadCall*)data;
        @autoreleasepool
        {
            // GLFW replaces the application delegate and clears it on termination.
            // Preserve the JVM host's delegate, menus and activation policy.
            NSApplication* app = [NSApplication sharedApplication];
            id delegate = [[app delegate] retain];
            NSMenu* menu = [[app mainMenu] retain];
            NSApplicationActivationPolicy policy = [app activationPolicy];
            // GLFW registers ApplePressAndHoldEnabled=NO process-wide.
            NSUserDefaults* defaults = [NSUserDefaults standardUserDefaults];
            NSDictionary* registration = [[defaults volatileDomainForName : NSRegistrationDomain] copy];
            glfwInitHint(GLFW_COCOA_MENUBAR, GLFW_FALSE);
            call->m_Callback(call->m_Data);
            [app setDelegate: delegate];
            [app setMainMenu: menu];
            [app setActivationPolicy: policy];
            if (registration)
            {
                [defaults setVolatileDomain: registration forName: NSRegistrationDomain];
            }
            else
            {
                [defaults removeVolatileDomainForName: NSRegistrationDomain];
            }

            [registration release];
            [menu release];
            [delegate release];
            glfwInitHint(GLFW_COCOA_MENUBAR, GLFW_TRUE);
        }
    }

    void RunOnMainThread(void (*callback)(void*), void* data)
    {
        MainThreadCall call = { callback, data };
        if (pthread_main_np())
        {
            RunWithApplicationState(&call);
        }
        else
        {
            dispatch_sync_f(dispatch_get_main_queue(), &call, RunWithApplicationState);
        }
    }

}
