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
#include <testmain/testmain.h>
#include <dlib/mutex.h>
#include <platform/window.hpp>
#include <platform/window_desktop.h>
#include "graphics.h"
#include "opengl/graphics_opengl_defines.h"
#include "opengl/graphics_opengl_private.h"

using namespace dmGraphics;
extern "C" void GraphicsAdapterOpenGL();

static int WaitForUpload(HJobContext, HJob, void*, void* data)
{
    DM_MUTEX_SCOPED_LOCK((dmMutex::HMutex)data);
    return 0;
}

struct CloseRequest
{
    dmMutex::HMutex m_UploadGate;
    bool            m_Accept;
};

static int OnCloseRequest(void* data)
{
    CloseRequest* request = (CloseRequest*)data;
    if (request->m_Accept)
    {
        // Keep the uploads queued until the application accepts the close.
        dmMutex::Unlock(request->m_UploadGate);
    }

    return request->m_Accept;
}

struct UploadCompletion
{
    HTexture                m_Texture;
    SetTextureAsyncCallback m_Callback;
    int                     m_Calls;
};

static void RecordUpload(HTexture texture, void* data, SetTextureAsyncCallback callback)
{
    UploadCompletion* completion = (UploadCompletion*)data;
    completion->m_Texture = texture;
    completion->m_Callback = callback;
    ++completion->m_Calls;
}

static void CountUpload(HTexture texture, void* data)
{
    RecordUpload(texture, data, CountUpload);
}

static void CountSecondUpload(HTexture texture, void* data)
{
    RecordUpload(texture, data, CountSecondUpload);
}

static void CountJobCompletion(HJobContext, HJob, JobSystemStatus, void* context, void*, int32_t)
{
    ++*(int*)context;
}

static void CloseWithPendingTextures(bool update_jobs)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_TRUE(window != 0);
    CloseRequest request = {};
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
    params.m_Hidden = 1;
    params.m_FocusOnShow = 0;
    params.m_CloseCallback = OnCloseRequest;
    params.m_CloseCallbackUserData = &request;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));

    JobSystemCreateParams jobs = {};
    jobs.m_ThreadCount = 1;
    HJobContext worker = JobSystemCreate(&jobs);
    ContextParams graphics_params = {};
    graphics_params.m_Window = window;
    graphics_params.m_Width = params.m_Width;
    graphics_params.m_Height = params.m_Height;
    graphics_params.m_JobContext = worker;
    HContext context = NewContext(graphics_params);
    ASSERT_TRUE(context != 0);
    ASSERT_GT(GetNumSupportedExtensions(context), 0u);
    OpenGLContext* gl = (OpenGLContext*)context;
    const bool async_uploads = gl->m_AsyncProcessingSupport;

    TextureCreationParams creation;
    creation.m_Width = creation.m_Height = 1;
    HTexture first_texture = NewTexture(context, creation);
    HTexture second_texture = NewTexture(context, creation);
    ASSERT_NE(first_texture, second_texture);
    const uint32_t pixel = 0xff00ff00;
    TextureParams upload;
    upload.m_Width = upload.m_Height = 1;
    upload.m_Format = TEXTURE_FORMAT_RGBA;
    upload.m_Data = &pixel;
    upload.m_DataSize = sizeof(pixel);
    UploadCompletion first = {};
    UploadCompletion second = {};
    int unrelated_completions = 0;
    request.m_UploadGate = dmMutex::New();
    dmMutex::Lock(request.m_UploadGate);
    Job wait = {};
    wait.m_Process = WaitForUpload;
    wait.m_Data = request.m_UploadGate;
    ASSERT_EQ(JOBSYSTEM_RESULT_OK, JobSystemPushJob(worker, JobSystemCreateJob(worker, &wait)));
    SetTextureAsync(context, first_texture, upload, CountUpload, &first);
    if (async_uploads)
    {
        Job unrelated = wait;
        unrelated.m_Callback = CountJobCompletion;
        unrelated.m_Context = &unrelated_completions;
        ASSERT_EQ(JOBSYSTEM_RESULT_OK, JobSystemPushJob(worker, JobSystemCreateJob(worker, &unrelated)));
    }

    SetTextureAsync(context, second_texture, upload, CountSecondUpload, &second);
    DeleteTexture(context, first_texture);
    DeleteTexture(context, second_texture);
    dmPlatform::RequestClose(window);
    EXPECT_TRUE(dmPlatform::GetWindowStateParam(window, WINDOW_STATE_OPENED));
    EXPECT_GT(GetNumSupportedExtensions(context), 0u);
    if (async_uploads)
    {
        EXPECT_TRUE(gl->m_AuxContext != 0);
        EXPECT_TRUE(IsAssetHandleValid(context, first_texture));
        EXPECT_TRUE(IsAssetHandleValid(context, second_texture));
    }

    request.m_Accept = true;
    dmPlatform::RequestClose(window);
    EXPECT_FALSE(dmPlatform::GetWindowStateParam(window, WINDOW_STATE_OPENED));
    EXPECT_TRUE(gl->m_AuxContext == 0);
    EXPECT_EQ(0u, GetNumSupportedExtensions(context));
    EXPECT_FALSE(IsAssetHandleValid(context, first_texture));
    EXPECT_FALSE(IsAssetHandleValid(context, second_texture));
    dmGraphics::CloseWindow(context);
    // The worker has released its GL context. Only the graphics owner's reference may remain.
    EXPECT_EQ(1, dmAtomicLoadAcquire32(&gl->m_References));
    DeleteContext(context);
    const int calls_before_update = async_uploads ? 0 : 1;
    EXPECT_EQ(calls_before_update, first.m_Calls);
    EXPECT_EQ(calls_before_update, second.m_Calls);
    EXPECT_EQ(0, unrelated_completions);
    if (update_jobs)
    {
        JobSystemUpdate(worker, 0);
    }

    JobSystemDestroy(worker);
    const int expected_calls = update_jobs ? 1 : calls_before_update;
    EXPECT_EQ(expected_calls, first.m_Calls);
    EXPECT_EQ(expected_calls, second.m_Calls);
    EXPECT_EQ(update_jobs && async_uploads ? 1 : 0, unrelated_completions);
    if (expected_calls)
    {
        EXPECT_EQ(first_texture, first.m_Texture);
        EXPECT_EQ(second_texture, second.m_Texture);
        EXPECT_TRUE(first.m_Callback == CountUpload);
        EXPECT_TRUE(second.m_Callback == CountSecondUpload);
    }

    dmMutex::Delete(request.m_UploadGate);
    dmPlatform::DeleteWindow(window);
}

// Closing retires both textures before the drawable and leaves their distinct callbacks for the owner's next update.
TEST(OpenGLClose, NativeWindowWithPendingTexture)
{
    CloseWithPendingTextures(true);
}

// Destroying the job queue without another update must discard notifications after all upload references are released.
TEST(OpenGLClose, DestroyJobsWithoutUpdate)
{
    CloseWithPendingTextures(false);
}

int main(int argc, char** argv)
{
    TestMainPlatformInit();
    GraphicsAdapterOpenGL();
    if (InstallAdapter(ADAPTER_FAMILY_OPENGL) != RESULT_OK)
    {
        return 1;
    }

    jc_test_init(&argc, argv);
    int result = jc_test_run_all();
    Finalize();
    return result;
}
