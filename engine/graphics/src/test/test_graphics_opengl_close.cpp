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
#include "test_graphics_util.h"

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
        EXPECT_EQ(0, first.m_Calls);
        EXPECT_EQ(0, second.m_Calls);
        EXPECT_TRUE(gl->m_AuxContext != 0);
        EXPECT_TRUE(IsAssetHandleValid(context, first_texture));
        EXPECT_TRUE(IsAssetHandleValid(context, second_texture));
    }

    request.m_Accept = true;
    dmPlatform::RequestClose(window);
    EXPECT_FALSE(dmPlatform::GetWindowStateParam(window, WINDOW_STATE_OPENED));
    EXPECT_EQ(1, first.m_Calls);
    EXPECT_EQ(1, second.m_Calls);
    EXPECT_EQ(0, unrelated_completions);
    EXPECT_TRUE(gl->m_AuxContext == 0);
    EXPECT_EQ(0u, GetNumSupportedExtensions(context));
    EXPECT_FALSE(IsAssetHandleValid(context, first_texture));
    EXPECT_FALSE(IsAssetHandleValid(context, second_texture));
    dmGraphics::CloseWindow(context);
    // The worker has released its GL context. Only the graphics owner's reference may remain.
    EXPECT_EQ(1, dmAtomicLoadAcquire32(&gl->m_References));
    DeleteContext(context);
    EXPECT_EQ(1, first.m_Calls);
    EXPECT_EQ(1, second.m_Calls);
    EXPECT_EQ(0, unrelated_completions);
    if (update_jobs)
    {
        JobSystemUpdate(worker, 0);
    }

    JobSystemDestroy(worker);
    EXPECT_EQ(1, first.m_Calls);
    EXPECT_EQ(1, second.m_Calls);
    EXPECT_EQ(update_jobs && async_uploads ? 1 : 0, unrelated_completions);
    EXPECT_EQ(first_texture, first.m_Texture);
    EXPECT_EQ(second_texture, second.m_Texture);
    EXPECT_TRUE(first.m_Callback == CountUpload);
    EXPECT_TRUE(second.m_Callback == CountSecondUpload);

    dmMutex::Delete(request.m_UploadGate);
    dmPlatform::DeleteWindow(window);
}

static void AddVec4Block(ShaderDescBuilder& builder, const char* name, int binding, int type_index)
{
    ShaderDesc::ResourceMember member = {};
    member.m_Name = "value";
    member.m_NameHash = dmHashString64(member.m_Name);
    member.m_ElementCount = 1;
    member.m_Type.m_Type.m_ShaderType = ShaderDesc::SHADER_TYPE_VEC4;
    builder.AddTypeMemberWithMembers(name, &member, 1);
    builder.AddUniformBuffer(name, binding, type_index, 4 * sizeof(float));
}

// A buffer larger than the block, such as the light buffer, must be bound with the block's size only (#14076).
// A block missing from the linked program must not be bound.
TEST(OpenGLUniformBuffer, BindsOnlyDeclaredBlock)
{
    HWindow window = dmPlatform::NewWindow();
    WindowCreateParams params;
    WindowCreateParamsInitialize(&params);
    params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
    params.m_Hidden = 1;
    params.m_FocusOnShow = 0;
    ASSERT_EQ(WINDOW_RESULT_OK, dmPlatform::OpenWindow(window, params));

    ContextParams graphics_params = {};
    graphics_params.m_Window = window;
    graphics_params.m_Width = params.m_Width;
    graphics_params.m_Height = params.m_Height;
    HContext context = NewContext(graphics_params);
    ASSERT_TRUE(context != 0);

    const char vertex_source[] = "#version 330\nvoid main() { gl_Position = vec4(0.0); }\n";
    const char fragment_source[] = "#version 330\nlayout(std140) uniform Used { vec4 value; };\nout vec4 color;\nvoid main() { color = value; }\n";
    ShaderDescBuilder builder;
    builder.AddShader(ShaderDesc::SHADER_TYPE_VERTEX, ShaderDesc::LANGUAGE_GLSL_SM330, vertex_source, sizeof(vertex_source));
    builder.AddShader(ShaderDesc::SHADER_TYPE_FRAGMENT, ShaderDesc::LANGUAGE_GLSL_SM330, fragment_source, sizeof(fragment_source));
    AddVec4Block(builder, "Missing", 0, 0);
    AddVec4Block(builder, "Used", 1, 1);
    HProgram program = NewProgram(context, builder.Get(), 0, 0);
    ASSERT_TRUE(program != 0);

    const uint32_t block_size = 4 * sizeof(float);
    const dmArray<UniformBufferLayout>& layouts = ((OpenGLProgram*)program)->m_BaseProgram.m_UniformBufferLayouts;
    HUniformBuffer missing = NewUniformBuffer(context, layouts[0], block_size);
    HUniformBuffer used = NewUniformBuffer(context, layouts[1], 4 * block_size);
    EnableUniformBuffer(context, missing, 0, 0);
    EnableUniformBuffer(context, used, 0, 1);
    const float vertices[6] = {};
    HVertexBuffer vertex_buffer = NewVertexBuffer(context, sizeof(vertices), vertices, BUFFER_USAGE_STATIC_DRAW);
    HVertexStreamDeclaration streams = NewVertexStreamDeclaration(context);
    AddVertexStream(streams, "position", 2, TYPE_FLOAT, false);
    HVertexDeclaration vertex_declaration = NewVertexDeclaration(context, streams);
    DeleteVertexStreamDeclaration(streams);

    EnableProgram(context, program);
    EnableVertexBuffer(context, vertex_buffer, 0);
    EnableVertexDeclaration(context, vertex_declaration, 0, 0, program);
    Draw(context, PRIMITIVE_TRIANGLES, 0, 3, 1);
    EXPECT_EQ((GLenum)GL_NO_ERROR, glGetError());

    typedef void (*GetIntegerIndexed)(GLenum, GLuint, GLint*);
    GetIntegerIndexed get_integer = (GetIntegerIndexed)dmPlatform::GetProcAddress(window, "glGetIntegeri_v");
    ASSERT_TRUE(get_integer != 0);
    GLint bound_size = 0;
    get_integer(GL_UNIFORM_BUFFER_SIZE, 0, &bound_size);
    EXPECT_EQ((GLint)block_size, bound_size);

    DisableVertexDeclaration(context, vertex_declaration);
    DisableVertexBuffer(context, vertex_buffer);
    DisableProgram(context);
    DeleteVertexDeclaration(vertex_declaration);
    DeleteVertexBuffer(vertex_buffer);
    DeleteUniformBuffer(context, used);
    DeleteUniformBuffer(context, missing);
    DeleteProgram(context, program);
    CloseWindow(context);
    DeleteContext(context);
    dmPlatform::DeleteWindow(window);
}

// Closing delivers both upload callbacks once and leaves unrelated callbacks for the owner's next update.
TEST(OpenGLClose, NativeWindowWithPendingTexture)
{
    CloseWithPendingTextures(true);
}

// Upload cleanup must also run when the job queue is destroyed without another update.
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
