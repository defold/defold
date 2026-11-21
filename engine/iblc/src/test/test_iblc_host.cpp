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

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include <dmsdk/dlib/thread.h>
#include <platform/window.hpp>
#include <graphics/graphics.h>
#include "iblc_private.h"

using namespace dmIblc;

// Invalid arguments must not reserve graphics ownership or return a partial context.
TEST(IblcHost, InvalidArguments)
{
    ContextParams params;
    HContext context = (HContext)1;
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, NewContext(params, 0));
    params.m_Backend = (Backend) - 1;
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, NewContext(params, &context));
    ASSERT_EQ((HContext)0, context);
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, DeleteContext(0));
}

// Repeated creation must release the graphics globals and native window each time.
TEST(IblcHost, RecreateContext)
{
    for (int i = 0; i < 3; ++i)
    {
        ContextParams params;
        HContext context = 0;
        ASSERT_EQ(RESULT_OK, NewContext(params, &context));
        ASSERT_NE((HContext)0, context);
        ASSERT_NE(BACKEND_AUTO, GetBackend(context));
        dmGraphics::HContext graphics = GetGraphicsContext(context);
        ASSERT_EQ(graphics, dmGraphics::GetInstalledContext());
        ASSERT_EQ(64u, dmGraphics::GetWidth(graphics));
        ASSERT_EQ(64u, dmGraphics::GetHeight(graphics));
        ASSERT_TRUE(dmPlatform::GetWindowStateParam(dmGraphics::GetWindow(graphics), WINDOW_STATE_OPENED));
        ASSERT_EQ(RESULT_OK, DeleteContext(context));
        ASSERT_EQ(dmGraphics::ADAPTER_FAMILY_NONE, dmGraphics::GetInstalledAdapterFamily());
    }
}

// A second request must leave the existing context and its global adapter intact.
TEST(IblcHost, RejectConcurrentContext)
{
    ContextParams params;
    HContext first = 0;
    ASSERT_EQ(RESULT_OK, NewContext(params, &first));
    HContext second = (HContext)1;
    ASSERT_EQ(RESULT_CONTEXT_IN_USE, NewContext(params, &second));
    ASSERT_EQ((HContext)0, second);
    ASSERT_EQ(GetGraphicsContext(first), dmGraphics::GetInstalledContext());
    ASSERT_EQ(RESULT_OK, DeleteContext(first));
}

// An unavailable adapter must fail without silently choosing another one or retaining ownership.
TEST(IblcHost, UnavailableBackendThenRetry)
{
    ContextParams params;
#if defined(__MACH__)
    params.m_Backend = BACKEND_DIRECTX;
#else
    params.m_Backend = BACKEND_METAL;
#endif
    HContext context = (HContext)1;
    ASSERT_EQ(RESULT_ADAPTER_UNAVAILABLE, NewContext(params, &context));
    ASSERT_EQ((HContext)0, context);
    ASSERT_EQ(dmGraphics::ADAPTER_FAMILY_NONE, dmGraphics::GetInstalledAdapterFamily());
    params.m_Backend = BACKEND_AUTO;
    ASSERT_EQ(RESULT_OK, NewContext(params, &context));
    ASSERT_EQ(RESULT_OK, DeleteContext(context));
}

struct ThreadRequest
{
    HContext m_Context;
    Result   m_Result;
};

static void DeleteOnWorker(void* data)
{
    ThreadRequest* request = (ThreadRequest*)data;
    request->m_Result = DeleteContext(request->m_Context);
}

// Reject destruction on another thread so the owner can still release the context safely.
TEST(IblcHost, RejectWrongThreadDestruction)
{
    ContextParams params;
    ThreadRequest request;
    ASSERT_EQ(RESULT_OK, NewContext(params, &request.m_Context));
    dmThread::Thread worker = dmThread::New(DeleteOnWorker, 0x80000, &request, "iblc_test");
    dmThread::Join(worker);
    ASSERT_EQ(RESULT_WRONG_THREAD, request.m_Result);
    ASSERT_EQ(GetGraphicsContext(request.m_Context), dmGraphics::GetInstalledContext());
    ASSERT_EQ(RESULT_OK, DeleteContext(request.m_Context));
}

#if defined(__MACH__)
static void CreateOnWorker(void* data)
{
    ThreadRequest* request = (ThreadRequest*)data;
    ContextParams params;
    request->m_Result = NewContext(params, &request->m_Context);
}

// Cocoa window creation must be rejected before GLFW can abort on a worker thread.
TEST(IblcHost, RejectWrongThreadCreation)
{
    ThreadRequest request;
    request.m_Context = (HContext)1;
    dmThread::Thread worker = dmThread::New(CreateOnWorker, 0x80000, &request, "iblc_test");
    dmThread::Join(worker);
    ASSERT_EQ(RESULT_WRONG_THREAD, request.m_Result);
    ASSERT_EQ((HContext)0, request.m_Context);
}
#endif

int main(int argc, char** argv)
{
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
