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

#include <dmsdk/extension/extension.h>
#include <dmsdk/engine/engine_event.h>
#include <stdlib.h>

int g_TypeCRegisterCount;
int g_TypeCUnregisterCount;
int g_TypeCUpdateCount;
float g_TypeCUpdateDT;
int g_TypeCEventCount;
int g_TypeCWindowCount;
int g_TypeCDeleteCount;
uint32_t g_TypeCWindowWidth;
uint32_t g_TypeCWindowHeight;
int g_TypeCUserDataValid = 1;
EngineState g_TypeCEventState;
EngineWindowEventType g_TypeCWindowType;
HWindow g_TypeCEventWindow;
static int* g_UserData;

void TestTypeCBroadcastBuiltinEvent(HContextRegistry context_registry, uint32_t index, HWindow window)
{
    const EngineWindowEventType types[] = {
        ENGINE_WINDOW_EVENT_FOCUS_GAINED,
        ENGINE_WINDOW_EVENT_FOCUS_LOST,
        ENGINE_WINDOW_EVENT_MINIMIZED,
        ENGINE_WINDOW_EVENT_RESTORED,
    };
    if (index < 4 || index == 6)
    {
        EngineWindowEvent data = {
            window,
            index == 6 ? ENGINE_WINDOW_EVENT_RESIZED : types[index],
            {
                {
                    640, 360
                }
            }
        };
        ExtensionBroadcastEvent(context_registry, ENGINE_WINDOW_EVENT, &data, sizeof(data));
    }
    else
    {
        EngineStateEvent data = {
            index == 4 ? ENGINE_STATE_INITIALIZED : ENGINE_STATE_DELETE_BEGIN
        };
        ExtensionBroadcastEvent(context_registry, ENGINE_STATE_EVENT, &data, sizeof(data));
    }
}

static void CheckUserData(void* data)
{
    g_TypeCUserDataValid &= data == g_UserData;
    if (data == g_UserData && data)
    {
        g_TypeCUserDataValid &= *(int*)data == 42;
    }
}

static void OnEvent(ExtensionParams* params, dmhash_t event_id, const void* data, uint32_t data_size)
{
    CheckUserData(ExtensionParamsGetUserData(params));
    ++g_TypeCEventCount;
    if (event_id == ENGINE_STATE_EVENT && data && data_size >= sizeof(EngineStateEvent))
    {
        const EngineStateEvent* event = (const EngineStateEvent*)data;
        g_TypeCEventState = event->m_State;
        g_TypeCEventWindow = 0;
        if (event->m_State == ENGINE_STATE_DELETE_BEGIN)
        {
            ++g_TypeCDeleteCount;
        }
    }
    if (event_id == ENGINE_WINDOW_EVENT && data && data_size == sizeof(EngineWindowEvent))
    {
        const EngineWindowEvent* event = (const EngineWindowEvent*)data;
        g_TypeCEventWindow = event->m_Window;
        g_TypeCWindowType = event->m_Type;
        if (event->m_Type == ENGINE_WINDOW_EVENT_RESIZED)
        {
            ++g_TypeCWindowCount;
            g_TypeCWindowWidth = event->m_Data.m_Resized.m_Width;
            g_TypeCWindowHeight = event->m_Data.m_Resized.m_Height;
        }
    }
}

static ExtensionResult Update(ExtensionParams* params)
{
    CheckUserData(ExtensionParamsGetUserData(params));
    ++g_TypeCUpdateCount;
    return ExtensionParamsGetFloat(params, EXTENSION_PARAM_DT, &g_TypeCUpdateDT) ? EXTENSION_RESULT_OK : EXTENSION_RESULT_INIT_ERROR;
}

static ExtensionResult AppFinalize(ExtensionAppParams* params)
{
    CheckUserData(ExtensionAppParamsGetUserData(params));
    return ExtensionAppParamsGetAppExitCode(params) == EXTENSION_APP_EXIT_CODE_REBOOT ? EXTENSION_RESULT_KEEP_REGISTERED : EXTENSION_RESULT_OK;
}

static ExtensionResult Register(HExtension extension)
{
    ++g_TypeCRegisterCount;
    g_TypeCUserDataValid &= ExtensionGetUserData(extension) == 0;
    g_UserData = (int*)malloc(sizeof(int));
    if (!g_UserData)
    {
        return EXTENSION_RESULT_INIT_ERROR;
    }
    *g_UserData = 42;
    ExtensionSetUserData(extension, g_UserData);
    ExtensionSetUserData(extension, 0);
    g_TypeCUserDataValid &= ExtensionGetUserData(extension) == 0;
    ExtensionSetUserData(extension, g_UserData);
    CheckUserData(ExtensionGetUserData(extension));
    ExtensionSetAppFinalizeFn(extension, AppFinalize);
    ExtensionSetUpdateFn(extension, Update);
    ExtensionSetEventFn(extension, OnEvent);
    return EXTENSION_RESULT_OK;
}

static ExtensionResult Unregister(HExtension extension)
{
    CheckUserData(ExtensionGetUserData(extension));
    free(ExtensionGetUserData(extension));
    g_UserData = 0;
    ++g_TypeCUnregisterCount;
    return EXTENSION_RESULT_OK;
}

DM_DECLARE_EXTENSION(TestTypeC, Register, Unregister);
