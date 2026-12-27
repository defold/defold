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

#include <stdlib.h>
#include <dmsdk/extension/extension.hpp>
#include <dmsdk/dlib/memprofile.h>
#include "test_extension.h"

extern "C"
{
#include "lua/lua.h"
#include "lua/lauxlib.h"
}

// Extension created in a separate lib in order to
// test potential problems with dead stripping of symbols

int g_TestAppInitCount = 0;
int g_TestInitCount = 0;
int g_TestUpdateCount = 0;
HMemoryScope g_TestUpdateScope;
float g_TestUpdateDT = 0.0f;
int g_TestAppEventCount = 0;
int g_TestEventCount = 0;
int g_TestLastEvent = -1;
int g_TestNewEventCount = 0;
int g_TestContextCount = 0;
int g_TestRegisterCount = 0;
int g_TestUnregisterCount = 0;

static int g_LibContext = 0;
static int g_InitContext = 0;

static dmExtension::Result AppInitializeTest(dmExtension::AppParams* params)
{
    HContextRegistry context_registry = ExtensionAppParamsGetContextRegistry(params);
    int* engine = (int*)ContextRegistryGet(context_registry, "engine");
    assert(engine != 0);
    assert(*engine == 1337);

    ContextRegistrySet(context_registry, "lib", &g_LibContext);
    int* libctx = (int*)ContextRegistryGet(context_registry, "lib");
    assert(libctx == &g_LibContext);
    *libctx = 1976;

    g_TestAppInitCount++;
    return dmExtension::RESULT_OK;
}

static dmExtension::Result AppFinalizeTest(dmExtension::AppParams* params)
{
    HContextRegistry context_registry = ExtensionAppParamsGetContextRegistry(params);
    int* libctx = (int*)ContextRegistryGet(context_registry, "lib");
    assert(libctx == &g_LibContext);
    *libctx = 1976;

    ContextRegistrySet(context_registry, "lib", 0);

    g_TestAppInitCount--;
    return dmExtension::RESULT_OK;
}

static dmExtension::Result InitializeTest(dmExtension::Params* params)
{
    HContextRegistry context_registry = ExtensionParamsGetContextRegistry(params);
    int* libctx = (int*)ContextRegistryGet(context_registry, "lib");
    assert(libctx == &g_LibContext);
    assert(*libctx == 1976);

    ContextRegistrySet(context_registry, "init", &g_InitContext);
    int* initctx = (int*)ContextRegistryGet(context_registry, "init");
    assert(initctx == &g_InitContext);
    *initctx = 2026;

    g_TestContextCount++;
    g_TestInitCount++;
    return dmExtension::RESULT_OK;
}

static dmExtension::Result UpdateTest(dmExtension::Params* params)
{
    if (!dmExtension::ParamsGetFloat(params, dmExtension::PARAM_DT, &g_TestUpdateDT))
        return dmExtension::RESULT_INIT_ERROR;

    HMemoryScope previous = MemoryScopeBegin("Update");
    g_TestUpdateScope = MemoryScopeGetCurrent();
    g_TestUpdateCount++;
    MemoryScopeEnd(previous);
    return dmExtension::RESULT_OK;
}

static void OnEventTest(dmExtension::Params* params, const dmExtension::Event* event)
{
    ++g_TestEventCount;
    g_TestLastEvent = event->m_Event;
    if( event->m_Event == EXTENSION_EVENT_ID_ACTIVATEAPP )
        ++g_TestAppEventCount;
    else if(event->m_Event == EXTENSION_EVENT_ID_DEACTIVATEAPP)
        --g_TestAppEventCount;
}

static void OnEventTestNew(dmExtension::Params*, dmhash_t, const void*, uint32_t)
{
    ++g_TestNewEventCount;
}

static dmExtension::Result FinalizeTest(dmExtension::Params* params)
{
    HContextRegistry context_registry = ExtensionParamsGetContextRegistry(params);
    int* libctx = (int*)ContextRegistryGet(context_registry, "lib");
    assert(libctx == &g_LibContext);
    assert(*libctx == 1976);

    int* initctx = (int*)ContextRegistryGet(context_registry, "init");
    assert(initctx == &g_InitContext);
    assert(*initctx == 2026);

    ContextRegistrySet(context_registry, "init", 0);

    g_TestContextCount--;
    g_TestInitCount--;
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(TestExt, "test", AppInitializeTest, AppFinalizeTest, InitializeTest, UpdateTest, OnEventTest, FinalizeTest);

static dmExtension::Result RegisterTest(dmExtension::HExtension extension)
{
    ++g_TestRegisterCount;
    dmExtension::SetEventFn(extension, OnEventTestNew);
    return dmExtension::RESULT_OK;
}

static dmExtension::Result UnregisterTest(dmExtension::HExtension)
{
    ++g_TestUnregisterCount;
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(TestExtNew, RegisterTest, UnregisterTest);
