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
#include "graphics.h"

using namespace dmGraphics;
extern "C" void GraphicsAdapterOpenGL();

static int WaitForUpload(HJobContext, HJob, void*, void* data)
{
    DM_MUTEX_SCOPED_LOCK((dmMutex::HMutex)data);
    return 0;
}

static void CountUpload(HTexture, void* data)
{
    ++*(int*)data;
}

static void CountJobCompletion(HJobContext, HJob, JobSystemStatus, void* context, void*, int32_t)
{
    ++*(int*)context;
}

// Closing retires the pending texture before the drawable and leaves job callbacks for the owner.
TEST(OpenGLClose, NativeWindowWithPendingTexture)
{
    HWindow window = dmPlatform::NewWindow();
    ASSERT_TRUE(window != 0);
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
    params.m_Hidden = 1;
    params.m_FocusOnShow = 0;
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

    TextureCreationParams creation;
    creation.m_Width = creation.m_Height = 1;
    HTexture texture = NewTexture(context, creation);
    const uint32_t pixel = 0xff00ff00;
    TextureParams upload;
    upload.m_Width = upload.m_Height = 1;
    upload.m_Format = TEXTURE_FORMAT_RGBA;
    upload.m_Data = &pixel;
    upload.m_DataSize = sizeof(pixel);
    int completed = 0;
    int unrelated_completions = 0;
    dmMutex::HMutex gate = dmMutex::New();
    {
        DM_MUTEX_SCOPED_LOCK(gate);
        Job wait = {};
        wait.m_Process = WaitForUpload;
        wait.m_Data = gate;
        ASSERT_EQ(JOBSYSTEM_RESULT_OK, JobSystemPushJob(worker, JobSystemCreateJob(worker, &wait)));
        SetTextureAsync(context, texture, upload, CountUpload, &completed);
        DeleteTexture(context, texture);
        if (!completed)
        {
            EXPECT_TRUE(IsAssetHandleValid(context, texture));
            // The worker finishes this job before releasing the auxiliary GL context.
            Job unrelated = wait;
            unrelated.m_Callback = CountJobCompletion;
            unrelated.m_Context = &unrelated_completions;
            ASSERT_EQ(JOBSYSTEM_RESULT_OK, JobSystemPushJob(worker, JobSystemCreateJob(worker, &unrelated)));
        }
    }

    const int completed_at_submit = completed;
    dmPlatform::CloseWindow(window);
    EXPECT_EQ(0u, GetNumSupportedExtensions(context));
    EXPECT_FALSE(IsAssetHandleValid(context, texture));
    dmGraphics::CloseWindow(context);
    DeleteContext(context);
    EXPECT_EQ(completed_at_submit, completed);
    EXPECT_EQ(0, unrelated_completions);
    JobSystemUpdate(worker, 0);
    EXPECT_EQ(1, completed);
    EXPECT_EQ(completed_at_submit ? 0 : 1, unrelated_completions);
    JobSystemDestroy(worker);
    dmMutex::Delete(gate);
    dmPlatform::DeleteWindow(window);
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
