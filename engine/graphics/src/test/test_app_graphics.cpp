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

// Creating a small app test for initializing an running a small graphics app

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <testmain/testmain.h>

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

#include <dlib/log.h>
#include <dlib/socket.h>
#include <dlib/time.h>

#include "test_app_graphics.h"

#if defined(__EMSCRIPTEN__) && defined(DM_TEST_APP_GRAPHICS_HAS_OPENGL)
#define GL_GLEXT_PROTOTYPES
#include <GL/gl.h>
#endif

#if defined(DM_GRAPHICS_DAWN)
#include "../webgpu/graphics_webgpu_private.h"
#endif

#if defined(DM_TEST_APP_GRAPHICS_HAS_VULKAN)
#include "vulkan_depth_test.h"
#endif
#include <dmsdk/graphics/graphics_vulkan.h>
#include <platform/window.hpp>

#include "test_app_graphics_assets.h"

#if __has_include("test_app_graphics_assets_vendor.h")
    #define DM_TEST_APP_GRAPHICS_HAS_VENDOR_ASSETS 1
    #include "test_app_graphics_assets_vendor.h"
#endif

#include "graphics_test_sanitizers.h"

// From engine_private.h

enum UpdateResult
{
    RESULT_OK       =  0,
    RESULT_REBOOT   =  1,
    RESULT_EXIT     = -1,
};

typedef void* (*EngineCreateFn)(int argc, char** argv);
typedef void (*EngineDestroyFn)(void* engine);
typedef UpdateResult (*EngineUpdateFn)(void* engine);
typedef void (*EngineGetResultFn)(void* engine, int* run_action, int* exit_code, int* argc, char*** argv);

static const int TEST_APP_GRAPHICS_MAX_FRAME_COUNT = 200;
static int      g_AppArgc = 0;
static char**   g_AppArgv = 0;

static bool ShouldAutoExit()
{
    const char* value = getenv("DEFOLD_TEST_AUTO_EXIT");
    return value && value[0] != 0 && strcmp(value, "0") != 0 && !TestMainIsDebuggerAttached();
}

static bool HasArgument(const char* argument)
{
    for (int i = 0; i < g_AppArgc; ++i)
    {
        if (strcmp(g_AppArgv[i], argument) == 0)
        {
            return true;
        }
    }
    return false;
}

struct RunLoopParams
{
    int     m_Argc;
    char**  m_Argv;

    void*   m_AppCtx;
    void    (*m_AppCreate)(void* ctx);
    void    (*m_AppDestroy)(void* ctx);

    EngineCreateFn      m_EngineCreate;
    EngineDestroyFn     m_EngineDestroy;
    EngineUpdateFn      m_EngineUpdate;
    EngineGetResultFn   m_EngineGetResult;
};

static dmGraphics::HUniformLocation GetUniformLocation(dmGraphics::HProgram program, const char* name)
{
    dmhash_t hash = dmHashString64(name);
    for (int i = 0; i < dmGraphics::GetUniformCount(program); ++i)
    {
        dmGraphics::Uniform uniform;
        dmGraphics::GetUniform(program, i, &uniform);

        if (uniform.m_NameHash == hash)
        {
            return uniform.m_Location;
        }
    }
    return dmGraphics::INVALID_UNIFORM_LOCATION;
}

// From engine_loop.cpp

static int RunLoop(const RunLoopParams* params)
{
#if defined(DM_PLATFORM_IOS)
    dmGraphics::AppBootstrap(params->m_Argc, params->m_Argv, params->m_AppCtx, (dmGraphics::EngineInit)params->m_AppCreate,
                                                                              (dmGraphics::EngineExit)params->m_AppDestroy,
                                                                              (dmGraphics::EngineCreate)params->m_EngineCreate,
                                                                              (dmGraphics::EngineDestroy)params->m_EngineDestroy,
                                                                              (dmGraphics::EngineUpdate)params->m_EngineUpdate,
                                                                              (dmGraphics::EngineGetResult)params->m_EngineGetResult);
    return 0;
#else
    if (params->m_AppCreate)
        params->m_AppCreate(params->m_AppCtx);

    int argc = params->m_Argc;
    char** argv = params->m_Argv;
    int exit_code = 0;
    void* engine = 0;
    UpdateResult result = RESULT_OK;
    while (RESULT_OK == result)
    {
        if (engine == 0)
        {
            engine = params->m_EngineCreate(argc, argv);
            if (!engine)
            {
                exit_code = 1;
                break;
            }
        }

        result = params->m_EngineUpdate(engine);

        if (RESULT_OK != result)
        {
            int run_action = 0;
            params->m_EngineGetResult(engine, &run_action, &exit_code, &argc, &argv);

            params->m_EngineDestroy(engine);
            engine = 0;

            if (RESULT_REBOOT == result)
            {
                // allows us to reboot
                result = RESULT_OK;
            }
        }
    }

    if (params->m_AppDestroy)
        params->m_AppDestroy(params->m_AppCtx);

    return exit_code;
#endif
}


struct AppCtx
{
    int m_Created;
    int m_Destroyed;
};

static void AppCreate(void* _ctx)
{
    AppCtx* ctx = (AppCtx*)_ctx;
    ctx->m_Created++;
}

static void AppDestroy(void* _ctx)
{
    AppCtx* ctx = (AppCtx*)_ctx;
    ctx->m_Destroyed++;
}

struct EngineCtx;

struct ITest
{
    virtual void Initialize(EngineCtx*) {};
    virtual void BeforeFrame(EngineCtx*) {};
    virtual void Execute(EngineCtx*) {};
    virtual void AfterFlip(EngineCtx*) {};
    virtual void OnGraphicsClosing(EngineCtx*) {};
    virtual void OnGraphicsClosed(EngineCtx*) {};
    virtual void OnGraphicsDeleted(EngineCtx*) {};
};

struct EngineCtx
{
    int m_WasCreated;
    int m_WasRun;
    int m_WasDestroyed;
    int m_WasResultCalled;
    int m_Running;

    uint64_t m_TimeStart;

    HWindow               m_Window;
    dmGraphics::HContext  m_GraphicsContext;
    HJobContext           m_JobContext;

    ITest* m_Test;
    bool   m_CloseRequested;
    bool   m_Failed;

} g_EngineCtx;

struct ClearBackbufferTest : ITest
{
    void Initialize(EngineCtx* engine) override
    {
    }

    void Execute(EngineCtx* engine) override
    {
        static uint8_t color_r = 0;
        static uint8_t color_g = 80;
        static uint8_t color_b = 140;
        static uint8_t color_a = 255;

        color_r += 1;
        color_g += 2;
        color_b += 3;

        dmGraphics::Clear(engine->m_GraphicsContext, dmGraphics::BUFFER_TYPE_COLOR0_BIT,
                                    (float)color_r,
                                    (float)color_g,
                                    (float)color_b,
                                    (float)color_a,
                                    1.0f, 0);
    }
};

#if defined(DM_GRAPHICS_DAWN)
#if defined(DM_PLATFORM_MACOS)
bool WebGPUIsDisplaySyncEnabled();
void WebGPUSetTestDrawableSize(HWindow window, uint32_t width, uint32_t height);
#endif

static void WebGPUTestErrorCallback(WGPUPopErrorScopeStatus status, WGPUErrorType type, WGPUStringView message, void* userdata, void*)
{
    EngineCtx* engine = (EngineCtx*)userdata;
    if (status != WGPUPopErrorScopeStatus_Success || type != WGPUErrorType_NoError)
    {
        dmLogError("WebGPU rendering test failed (%d, %d): %.*s", (int)status, (int)type, (int)message.length, message.data);
        engine->m_Failed = true;
    }
}

// Verifies viewport size, Y origin and clipped mapping with interpolated colors and GPU pixel readback.
struct WebGPUViewportTest : ITest
{
    dmGraphics::HProgram      m_Programs[2];
    dmGraphics::HRenderTarget m_Target;

    void Initialize(EngineCtx* engine) override
    {
        m_Programs[0] = m_Programs[1] = 0;
        m_Target = 0;
        dmGraphics::WebGPUContext* context = (dmGraphics::WebGPUContext*)engine->m_GraphicsContext;
        wgpuDevicePushErrorScope(context->m_Device, WGPUErrorFilter_Validation);
        const char* vertex_source =
            "struct VertexOutput { @builtin(position) position: vec4f, @location(0) uv: vec2f };\n"
            "fn position(index: u32) -> VertexOutput {\n"
            "    var p = array<vec2f, 3>(vec2f(-1.0, -1.0), vec2f(3.0, -1.0), vec2f(-1.0, 3.0));\n"
            "    var out: VertexOutput;\n"
            "    out.position = vec4f(p[index], 0.5, 1.0);\n"
            "    out.uv = (p[index] + vec2f(1.0)) * 0.5;\n"
            "    return out;\n"
            "}\n"
            "@vertex fn main(@builtin(vertex_index) index: u32) -> VertexOutput { return position(index); }\n"
            "// defold-webgpu-flipped-entry-point: main_flipped\n"
            "@vertex fn main_flipped(@builtin(vertex_index) index: u32) -> VertexOutput {\n"
            "    var p = position(index); p.position.y = -p.position.y; return p;\n"
            "}\n";
        const char* fragments[] = {
            "@fragment fn main(@location(0) uv: vec2f) -> @location(0) vec4f { return vec4f(uv, 0.0, 1.0); }\n",
            "@fragment fn main(@location(0) uv: vec2f) -> @location(0) vec4f { return vec4f(uv, 1.0, 1.0); }\n"
        };
        for (uint32_t i = 0; i < 2; ++i)
        {
            dmGraphics::ShaderDesc desc = {};
            AddShaderWithType(&desc, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_WGSL,
                              (uint8_t*)vertex_source, strlen(vertex_source));
            AddShaderWithType(&desc, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_WGSL,
                              (uint8_t*)fragments[i], strlen(fragments[i]));
            char error[512] = {};
            m_Programs[i] = dmGraphics::NewProgram(engine->m_GraphicsContext, &desc, error, sizeof(error));
            DeleteShaderDesc(&desc);
            if (!m_Programs[i])
            {
                dmLogError("Viewport test program creation failed: %s", error);
                engine->m_Failed = true;
                return;
            }
        }
        dmGraphics::RenderTargetCreationParams params = {};
        params.m_ColorBufferParams[0].m_Format = dmGraphics::TEXTURE_FORMAT_RGBA;
        params.m_ColorBufferParams[0].m_Width = 80;
        params.m_ColorBufferParams[0].m_Height = 64;
        params.m_ColorBufferCreationParams[0].m_Width = 80;
        params.m_ColorBufferCreationParams[0].m_Height = 64;
        params.m_ColorBufferLoadOps[0] = dmGraphics::ATTACHMENT_OP_LOAD;
        params.m_ColorBufferStoreOps[0] = dmGraphics::ATTACHMENT_OP_STORE;
        m_Target = dmGraphics::NewRenderTarget(engine->m_GraphicsContext, dmGraphics::BUFFER_TYPE_COLOR0_BIT, params);
        ASSERT_NE((dmGraphics::HRenderTarget)0, m_Target);
    }

    void CheckTarget(EngineCtx* engine, dmGraphics::HRenderTarget target, uint32_t width, uint32_t height)
    {
        const int32_t rects[][4] = {
            { 7, 5, 19, 11 }, { 44, 27, 12, 9 }, { -5, 19, 14, 6 }, { 33, 3, 0, 4 },
            { 18, -4, 12, 10 }, { (int32_t)width - 7, 45, 12, 8 }, { 58, (int32_t)height - 5, 10, 12 }
        };
        dmGraphics::HContext context = engine->m_GraphicsContext;
        dmGraphics::SetRenderTarget(context, target, dmGraphics::RenderTargetBindingParams());
        dmGraphics::SetViewport(context, 0, 0, width, height);
        dmGraphics::Clear(context, dmGraphics::BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1.0f, 0);
        for (uint32_t i = 0; i < sizeof(rects) / sizeof(rects[0]); ++i)
        {
            const int32_t* rect = rects[i];
            dmGraphics::SetViewport(context, rect[0], rect[1], rect[2], rect[3]);
            dmGraphics::EnableProgram(context, m_Programs[i % 2]);
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
            int32_t x, y;
            uint32_t w, h;
            dmGraphics::GetViewport(context, &x, &y, &w, &h);
            ASSERT_EQ(rect[0], x);
            ASSERT_EQ(rect[1], y);
            ASSERT_EQ((uint32_t)rect[2], w);
            ASSERT_EQ((uint32_t)rect[3], h);
        }
        dmGraphics::DisableProgram(context);
        dmArray<uint8_t> pixels;
        pixels.SetCapacity(width * height * 4);
        pixels.SetSize(pixels.Capacity());
        memset(pixels.Begin(), 0, pixels.Size());
        dmGraphics::ReadPixels(context, 0, 0, width, height, pixels.Begin(), pixels.Size());
        uint32_t mismatches = 0;
        for (uint32_t y = 0; y < height; ++y)
        {
            for (uint32_t x = 0; x < width; ++x)
            {
                // Full-target readback preserves native top-down rows. Offscreen shaders flip Y.
                uint8_t expected[] = { 255, 0, 0, 255 };
                for (uint32_t i = 0; i < sizeof(rects) / sizeof(rects[0]); ++i)
                {
                    const int32_t* rect = rects[i];
                    const int32_t top = target ? rect[1] : (int32_t)height - rect[1] - rect[3];
                    if ((int32_t)x >= rect[0] && (int32_t)x < rect[0] + rect[2] &&
                        (int32_t)y >= top && (int32_t)y < top + rect[3])
                    {
                        // UVs are interpolated over the requested viewport, including clipped pixels.
                        const float u = ((float)x + 0.5f - (float)rect[0]) / (float)rect[2];
                        float v = ((float)y + 0.5f - (float)top) / (float)rect[3];
                        if (!target)
                        {
                            v = 1.0f - v;
                        }
                        expected[0] = i % 2 ? 255 : 0;
                        expected[1] = (uint8_t)(v * 255.0f + 0.5f);
                        expected[2] = (uint8_t)(u * 255.0f + 0.5f);
                    }
                }
                const uint8_t* pixel = pixels.Begin() + (y * width + x) * 4;
                // Allow one UNORM rounding step for the interpolated gradient.
                for (uint32_t channel = 0; channel < sizeof(expected); ++channel)
                {
                    if (abs((int)pixel[channel] - expected[channel]) > 1)
                    {
                        ++mismatches;
                        break;
                    }
                }
            }
        }
        dmLogInfo("Viewport test %s %ux%u: %u mismatched pixels", target ? "render target" : "window", width, height, mismatches);
        ASSERT_EQ(0u, mismatches);
    }

    // Only the offscreen target can recover discarded color through an alpha-only draw on an opaque canvas.
    void CheckAlphaOnlyDraw(dmGraphics::HContext context, dmGraphics::HRenderTarget target)
    {
        using namespace dmGraphics;
        RenderTargetBindingParams transient = {};
        transient.m_TransientBufferTypes = BUFFER_TYPE_COLOR0_BIT;
        SetViewport(context, 0, 0, 80, 64);
        SetRenderTarget(context, target, transient);
        Clear(context, BUFFER_TYPE_COLOR0_BIT, 255, 0, 0, 0, 1, 0);
        SetRenderTarget(context, target ? 0 : m_Target, RenderTargetBindingParams());
        SetRenderTarget(context, target, RenderTargetBindingParams());

        ReadbackParams sample = { 0, 0, 1, 1 };
        uint8_t pixel[4] = {};
        ASSERT_EQ(READBACK_RESULT_UNSUPPORTED, GetRenderTargetPixels(context, target, sample, pixel, sizeof(pixel)));
        SetColorMask(context, false, false, false, true);
        EnableProgram(context, m_Programs[0]);
        Draw(context, PRIMITIVE_TRIANGLES, 0, 3, 1);
        DisableProgram(context);
        SetColorMask(context, true, true, true, true);

        if (!target)
        {
            ASSERT_EQ(READBACK_RESULT_UNSUPPORTED, GetRenderTargetPixels(context, target, sample, pixel, sizeof(pixel)));
            Clear(context, BUFFER_TYPE_COLOR0_BIT, 0, 255, 0, 255, 1, 0);
        }

        ASSERT_EQ(READBACK_RESULT_OK, GetRenderTargetPixels(context, target, sample, pixel, sizeof(pixel)));
        ASSERT_EQ(255, pixel[3]);
    }

    void Execute(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        dmGraphics::DisableState(context, dmGraphics::STATE_DEPTH_TEST);
        dmGraphics::DisableState(context, dmGraphics::STATE_CULL_FACE);
        dmGraphics::DisableState(context, dmGraphics::STATE_BLEND);
        dmGraphics::DisableState(context, dmGraphics::STATE_STENCIL_TEST);
        dmGraphics::DisableState(context, dmGraphics::STATE_SCISSOR_TEST);
        dmGraphics::WebGPUContext* webgpu = (dmGraphics::WebGPUContext*)context;
        CheckTarget(engine, 0, webgpu->m_MainRenderTarget->m_Width, webgpu->m_MainRenderTarget->m_Height);
        CheckTarget(engine, m_Target, 80, 64);

        // Exercise the HTML5 opaque surface policy on Dawn.
        const bool opaque = webgpu->m_OpaqueSurface;
        webgpu->m_OpaqueSurface = 1;
        CheckAlphaOnlyDraw(context, 0);
        CheckAlphaOnlyDraw(context, m_Target);
        webgpu->m_OpaqueSurface = opaque;
        dmGraphics::SetRenderTarget(context, 0, dmGraphics::RenderTargetBindingParams());
        engine->m_Running = 0;
    }

    void OnGraphicsClosing(EngineCtx* engine) override
    {
        if (m_Target)
        {
            dmGraphics::DeleteRenderTarget(engine->m_GraphicsContext, m_Target);
        }
        for (uint32_t i = 0; i < 2; ++i)
        {
            if (m_Programs[i])
            {
                dmGraphics::DeleteProgram(engine->m_GraphicsContext, m_Programs[i]);
            }
        }
        dmGraphics::WebGPUContext* context = (dmGraphics::WebGPUContext*)engine->m_GraphicsContext;
        WGPUPopErrorScopeCallbackInfo callback = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
        callback.mode = WGPUCallbackMode_WaitAnyOnly;
        callback.callback = WebGPUTestErrorCallback;
        callback.userdata1 = engine;
        WGPUFutureWaitInfo wait = { wgpuDevicePopErrorScope(context->m_Device, callback), 0 };
        ASSERT_EQ(WGPUWaitStatus_Success, wgpuInstanceWaitAny(context->m_Instance, 1, &wait, UINT64_MAX));
        ASSERT_TRUE(wait.completed);
        engine->m_Failed |= context->m_HasValidationError != 0;
    }
};

// Verifies cache growth and lookups, rendering, and bind-group cleanup during shutdown.
struct WebGPURenderingTest : ClearBackbufferTest
{
    dmGraphics::HProgram         m_Program;
#if defined(DM_PLATFORM_MACOS)
    // Client dimensions are used to restore the native window after zero-size requests.
    uint32_t m_ZeroSizeWindowWidth;
    uint32_t m_ZeroSizeWindowHeight;
    uint32_t m_ZeroSizeLastSubmittedPass;
    dmGraphics::HRenderTarget m_DiscardedTarget;
    dmGraphics::HRenderTarget m_CubeTarget;

    // Cancelling an encoder must restore each face's submitted color, including a discard without a write.
    void CheckCancelledDraws(dmGraphics::HContext context, uint32_t frame)
    {
        using namespace dmGraphics;
        if (frame == 3)
        {
            RenderTargetCreationParams params;
            params.m_TextureType = TEXTURE_TYPE_CUBE_MAP;
            params.m_ColorBufferCreationParams[0].m_Width = params.m_ColorBufferParams[0].m_Width = 16;
            params.m_ColorBufferCreationParams[0].m_Height = params.m_ColorBufferParams[0].m_Height = 16;
            params.m_ColorBufferParams[0].m_Format = TEXTURE_FORMAT_RGBA;
            params.m_ColorBufferLoadOps[0] = ATTACHMENT_OP_DONT_CARE;
            params.m_ColorBufferStoreOps[0] = ATTACHMENT_OP_STORE;
            m_CubeTarget = NewRenderTarget(context, BUFFER_TYPE_COLOR0_BIT, params);
            ASSERT_NE((HRenderTarget) 0, m_CubeTarget);

            RenderTargetBindingParams binding = {};
            SetRenderTarget(context, m_CubeTarget, binding);
            Clear(context, BUFFER_TYPE_COLOR0_BIT, 255, 0, 0, 255, 1, 0);
            binding.m_CubeMapFace = CUBEMAP_FACE_NEGATIVE_X;
            SetRenderTarget(context, m_CubeTarget, binding);
            Clear(context, BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1, 0);
            binding.m_CubeMapFace = CUBEMAP_FACE_NEGATIVE_Y;
            SetRenderTarget(context, m_CubeTarget, binding);
            Clear(context, BUFFER_TYPE_COLOR0_BIT, 255, 255, 0, 255, 1, 0);
            binding.m_CubeMapFace = CUBEMAP_FACE_POSITIVE_Y;
            binding.m_TransientBufferTypes = BUFFER_TYPE_COLOR0_BIT;
            SetRenderTarget(context, m_CubeTarget, binding);
            SetRenderTarget(context, 0, RenderTargetBindingParams());
        }
        else if (frame == 4)
        {
            SetViewport(context, 0, 0, 16, 16);
            EnableProgram(context, m_Program);
            RenderTargetBindingParams binding = {};
            SetRenderTarget(context, m_CubeTarget, binding);
            Draw(context, PRIMITIVE_TRIANGLES, 0, 3, 1);
            binding.m_CubeMapFace = CUBEMAP_FACE_NEGATIVE_X;
            SetRenderTarget(context, m_CubeTarget, binding);
            SetColorMask(context, false, false, false, false);
            Draw(context, PRIMITIVE_TRIANGLES, 0, 3, 1);
            SetColorMask(context, true, true, true, true);
            binding.m_CubeMapFace = CUBEMAP_FACE_POSITIVE_Y;
            SetRenderTarget(context, m_CubeTarget, binding);
            Draw(context, PRIMITIVE_TRIANGLES, 0, 3, 1);

            // A later transient binding discards this face even if the earlier draw is cancelled.
            binding.m_CubeMapFace = CUBEMAP_FACE_NEGATIVE_Y;
            SetRenderTarget(context, m_CubeTarget, binding);
            Draw(context, PRIMITIVE_TRIANGLES, 0, 3, 1);
            binding.m_TransientBufferTypes = BUFFER_TYPE_COLOR0_BIT;
            SetRenderTarget(context, m_CubeTarget, binding);
            DisableProgram(context);
            SetRenderTarget(context, 0, RenderTargetBindingParams());
        }
        else if (frame == 5)
        {
            ReadbackParams sample = { 8, 8, 1, 1 };
            uint32_t pixel = 0;
            RenderTargetBindingParams binding = {};
            SetRenderTarget(context, m_CubeTarget, binding);
            EXPECT_EQ(READBACK_RESULT_OK, GetRenderTargetPixels(context, m_CubeTarget, sample, &pixel, sizeof(pixel)));
            EXPECT_EQ(0xffff0000u, pixel);
            binding.m_CubeMapFace = CUBEMAP_FACE_NEGATIVE_X;
            SetRenderTarget(context, m_CubeTarget, binding);
            EXPECT_EQ(READBACK_RESULT_OK, GetRenderTargetPixels(context, m_CubeTarget, sample, &pixel, sizeof(pixel)));
            EXPECT_EQ(0xff0000ffu, pixel);
            binding.m_CubeMapFace = CUBEMAP_FACE_POSITIVE_Y;
            SetRenderTarget(context, m_CubeTarget, binding);
            EXPECT_EQ(READBACK_RESULT_UNSUPPORTED, GetRenderTargetPixels(context, m_CubeTarget, sample, &pixel, sizeof(pixel)));
            binding.m_CubeMapFace = CUBEMAP_FACE_NEGATIVE_Y;
            SetRenderTarget(context, m_CubeTarget, binding);
            pixel = 0x12345678;
            EXPECT_EQ(READBACK_RESULT_UNSUPPORTED, GetRenderTargetPixels(context, m_CubeTarget, sample, &pixel, sizeof(pixel)));
            EXPECT_EQ(0x12345678u, pixel);
            SetRenderTarget(context, 0, RenderTargetBindingParams());
            DeleteRenderTarget(context, m_CubeTarget);
        }
    }

    // Cancelled and skipped clears preserve the discard until a subsequent frame writes the color.
    void CheckDiscardedColor(dmGraphics::HContext context, uint32_t frame)
    {
        using namespace dmGraphics;
        if (frame == 3)
        {
            RenderTargetCreationParams params;
            params.m_ColorBufferCreationParams[0].m_Width = params.m_ColorBufferParams[0].m_Width = 16;
            params.m_ColorBufferCreationParams[0].m_Height = params.m_ColorBufferParams[0].m_Height = 16;
            params.m_ColorBufferParams[0].m_Format = TEXTURE_FORMAT_RGBA;
            params.m_ColorBufferLoadOps[0] = ATTACHMENT_OP_LOAD;
            params.m_ColorBufferStoreOps[0] = ATTACHMENT_OP_STORE;
            m_DiscardedTarget = NewRenderTarget(context, BUFFER_TYPE_COLOR0_BIT, params);
            ASSERT_NE((HRenderTarget) 0, m_DiscardedTarget);
            RenderTargetBindingParams transient = {};
            transient.m_TransientBufferTypes = BUFFER_TYPE_COLOR0_BIT;
            SetRenderTarget(context, m_DiscardedTarget, transient);
            Clear(context, BUFFER_TYPE_COLOR0_BIT, 255, 0, 0, 255, 1, 0);
            SetRenderTarget(context, 0, RenderTargetBindingParams());
        }
        else if (frame == 4)
        {
            // Record the clear before invalidating the frame.
            ClearDiscardedTarget(context);
        }
        else if (frame == 5 || frame == 7)
        {
            ReadbackParams sample = { 0, 0, 1, 1 };
            uint32_t pixel = 0x12345678;
            ASSERT_EQ(READBACK_RESULT_UNSUPPORTED, GetRenderTargetPixels(context, m_DiscardedTarget, sample, &pixel, sizeof(pixel)));
            ASSERT_EQ(0x12345678u, pixel);
            if (frame == 7)
            {
                ClearDiscardedTarget(context);
                ASSERT_EQ(READBACK_RESULT_OK, GetRenderTargetPixels(context, m_DiscardedTarget, sample, &pixel, sizeof(pixel)));
                ASSERT_EQ(0xff00ff00u, pixel);
                EXPECT_EQ(0u, context->m_DiscardedColor0Count);
            }
        }
        else if (frame == 8)
        {
            // Cancel a window clear with an ordinary offscreen target bound at Flip.
            RenderTargetBindingParams transient = {};
            transient.m_TransientBufferTypes = BUFFER_TYPE_COLOR0_BIT;
            SetRenderTarget(context, 0, transient);
            SetRenderTarget(context, 0, RenderTargetBindingParams());
            Clear(context, BUFFER_TYPE_COLOR0_BIT, 255, 0, 0, 255, 1, 0);
            SetRenderTarget(context, m_DiscardedTarget, RenderTargetBindingParams());
        }
        else if (frame == 9)
        {
            // BeginFrame implicitly restored the window before this frame's clear.
            ReadbackParams sample = { 0, 0, 1, 1 };
            uint32_t pixel = 0;
            EXPECT_EQ(READBACK_RESULT_OK, GetRenderTargetPixels(context, 0, sample, &pixel, sizeof(pixel)));
            EXPECT_EQ(0u, context->m_DiscardedColor0Count);
            DeleteRenderTarget(context, m_DiscardedTarget);
        }
    }

    void ClearDiscardedTarget(dmGraphics::HContext context)
    {
        dmGraphics::SetRenderTarget(context, m_DiscardedTarget, dmGraphics::RenderTargetBindingParams());
        dmGraphics::Clear(context, dmGraphics::BUFFER_TYPE_COLOR0_BIT, 0, 255, 0, 255, 1, 0);
        dmGraphics::SetRenderTarget(context, 0, dmGraphics::RenderTargetBindingParams());
    }

#endif

    dmGraphics::HUniformLocation m_Color;
    uint64_t                     m_BenchmarkTime;
    uint32_t                     m_BenchmarkFrames;

    static void MakeShaderDesc(dmGraphics::ShaderDesc* shader_desc)
    {
        const char* vertex_source =
            "@vertex fn main(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {\n"
            "    var positions = array<vec2f, 3>(vec2f(-0.5, -0.5), vec2f(0.5, -0.5), vec2f(0.0, 0.5));\n"
            "    return vec4f(positions[index], 0.5, 1.0);\n"
            "}\n";
        const char* fragment_source =
            "struct Constants { color: vec4f, };\n"
            "@group(0) @binding(0) var<uniform> constants: Constants;\n"
            "@fragment fn main() -> @location(0) vec4f { return constants.color; }\n";
        AddShaderWithType(shader_desc, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_WGSL,
                          (uint8_t*)vertex_source, strlen(vertex_source));
        AddShaderWithType(shader_desc, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_WGSL,
                          (uint8_t*)fragment_source, strlen(fragment_source));
        dmGraphics::ShaderDesc::ResourceTypeInfo* constants = AddShaderType(shader_desc, "Constants");
        AddShaderTypeMember(shader_desc, constants, "color", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4);
        AddShaderResourceUniformBuffer(shader_desc, "Constants", 0, 0, 0, sizeof(dmVMath::Vector4));
    }

    void Initialize(EngineCtx* engine) override
    {
        m_BenchmarkTime = 0;
        m_BenchmarkFrames = 0;
        dmGraphics::WebGPUContext* context = (dmGraphics::WebGPUContext*)engine->m_GraphicsContext;
#if defined(DM_PLATFORM_MACOS)
        // "webgpu zero-size-startup" defers surface configuration until the first valid frame (#9196).
        if (HasArgument("zero-size-startup"))
        {
            ASSERT_EQ((dmGraphics::WebGPURenderTarget*)0, context->m_MainRenderTarget);
            ASSERT_EQ(0u, dmGraphics::GetWindowWidth(engine->m_GraphicsContext));
            ASSERT_EQ(0u, dmGraphics::GetWindowHeight(engine->m_GraphicsContext));
            ASSERT_EQ((dmGraphics::HTexture)0, dmGraphics::WebGPUGetActiveSwapChainTexture(engine->m_GraphicsContext));
            uint32_t width, height;
            ASSERT_TRUE(dmPlatform::GetWindowClientSize(engine->m_Window, &width, &height));
            dmPlatform::SetWindowSize(engine->m_Window, width, height);
        }

#endif
        wgpuDevicePushErrorScope(context->m_Device, WGPUErrorFilter_Validation);

        dmGraphics::ShaderDesc shader_desc = {};
        MakeShaderDesc(&shader_desc);
        char error_buffer[512] = {};
        m_Program = dmGraphics::NewProgram(engine->m_GraphicsContext, &shader_desc, error_buffer, sizeof(error_buffer));
        DeleteShaderDesc(&shader_desc);
        if (!m_Program)
        {
            dmLogError("WebGPU rendering test could not create program: %s", error_buffer);
            engine->m_Failed = true;
            return;
        }
        m_Color = GetUniformLocation(m_Program, "color");
    }

    // Run with "webgpu zero-size-window" to verify invalid resizes preserve Dawn resources and rendering recovers (#9196).
    void BeforeFrame(EngineCtx* engine) override
    {
        if (!HasArgument("zero-size-window") || engine->m_WasRun != 4)
        {
            return;
        }

        dmGraphics::HContext graphics_context = engine->m_GraphicsContext;
        dmGraphics::WebGPUContext* context = (dmGraphics::WebGPUContext*) graphics_context;
        uint32_t width = dmGraphics::GetWidth(graphics_context);
        uint32_t height = dmGraphics::GetHeight(graphics_context);
        uint32_t surface_width = context->m_MainRenderTarget->m_Width;
        uint32_t surface_height = context->m_MainRenderTarget->m_Height;

#if defined(DM_PLATFORM_MACOS)
        // Simulate a minimized window between Flip and BeginFrame. macOS
        // clamps real zero-size requests, so inject the reported drawable size.
        const uint32_t drawable_width = dmGraphics::GetWindowWidth(graphics_context);
        const uint32_t drawable_height = dmGraphics::GetWindowHeight(graphics_context);
        WebGPUSetTestDrawableSize(engine->m_Window, 0, 0);
        dmGraphics::BeginFrame(graphics_context);
        ASSERT_FALSE(context->m_FrameBegun);
        dmGraphics::ReadbackParams sample = { 0, 0, 1, 1 };
        uint32_t pixel = 0x12345678;
        const dmGraphics::ReadbackResult result = dmGraphics::GetRenderTargetPixels(graphics_context, 0, sample, &pixel, sizeof(pixel));
        dmGraphics::Flip(graphics_context);
        WebGPUSetTestDrawableSize(engine->m_Window, drawable_width, drawable_height);
        ASSERT_EQ(dmGraphics::READBACK_RESULT_ERROR, result);
        ASSERT_EQ(0x12345678u, pixel);

#endif
        const uint32_t sizes[][2] = { { 0, 0 }, { width, 0 }, { 0, height } };
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(sizes); ++i)
        {
            // Zero-size requests must bypass Dawn surface configuration.
            dmGraphics::ResizeWindow(graphics_context, sizes[i][0], sizes[i][1]);
            ASSERT_EQ(surface_width, context->m_MainRenderTarget->m_Width);
            ASSERT_EQ(surface_height, context->m_MainRenderTarget->m_Height);
            dmGraphics::SetWindowSize(graphics_context, sizes[i][0], sizes[i][1]);
            ASSERT_EQ(width, dmGraphics::GetWidth(graphics_context));
            ASSERT_EQ(height, dmGraphics::GetHeight(graphics_context));
        }

        dmGraphics::ResizeWindow(graphics_context, width, height);
    }

    void Execute(EngineCtx* engine) override
    {
        const uint64_t start = dmTime::GetMonotonicTime();
        ClearBackbufferTest::Execute(engine);
        dmGraphics::HContext context = engine->m_GraphicsContext;
#if defined(DM_PLATFORM_MACOS)
        // "webgpu unchanged-window-size" must submit the frame acquired before the request.
        if (HasArgument("unchanged-window-size"))
        {
            m_ZeroSizeLastSubmittedPass = ((dmGraphics::WebGPUContext*) context)->m_LastSubmittedRenderPass;
            uint32_t width, height;
            ASSERT_TRUE(dmPlatform::GetWindowClientSize(engine->m_Window, &width, &height));
            dmPlatform::SetWindowSize(engine->m_Window, width, height);
        }

#endif
        if (HasArgument("zero-size-startup") && engine->m_WasRun == 1)
        {
            dmGraphics::HTexture texture = dmGraphics::WebGPUGetActiveSwapChainTexture(context);
            ASSERT_NE((dmGraphics::HTexture)0, texture);
            ASSERT_NE((WGPUTexture)0, dmGraphics::WebGPUGetTexture(context, texture));
        }

        dmGraphics::SetViewport(context, 0, 0, dmGraphics::GetWindowWidth(context), dmGraphics::GetWindowHeight(context));
        dmGraphics::EnableProgram(context, m_Program);
        // Both paths must create a valid depth-stencil pipeline. In WebGPU v2,
        // disabled depth writes must be False rather than Undefined.
        if (engine->m_WasRun % 2)
        {
            dmGraphics::DisableState(context, dmGraphics::STATE_DEPTH_TEST);
        }
        else
        {
            dmGraphics::EnableState(context, dmGraphics::STATE_DEPTH_TEST);
        }
        dmGraphics::SetDepthMask(context, engine->m_WasRun % 2 == 0);
        dmGraphics::WebGPUContext* webgpu_context = (dmGraphics::WebGPUContext*)context;
        uint32_t capacity = webgpu_context->m_BindGroupCache.Capacity();
        uint32_t pool_capacity = webgpu_context->m_BindGroupPool->Capacity();
        uint32_t first_group_index = dmGraphics::INVALID_BIND_GROUP_INDEX;
        WGPUBindGroup first_group = NULL;
        const uint32_t draw_count = engine->m_WasRun == 1 || HasArgument("bind-group-benchmark") ? 512 : 1;
        dmVMath::Vector4 color(1.0f, 0.5f, 0.0f, 1.0f);
        for (uint32_t i = 0; i < draw_count; ++i)
        {
            color.setX(1.0f - i / 1024.0f);
            dmGraphics::SetConstantV4(context, &color, 1, m_Color);
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
            if (engine->m_WasRun == 1 && i == 0)
            {
                first_group_index = ((dmGraphics::WebGPUProgram*)m_Program)->m_BindGroupIndices[0];
                ASSERT_EQ(0u, first_group_index);
                first_group = webgpu_context->m_BindGroupPool->Get(first_group_index).m_BindGroup;
            }
            if (webgpu_context->m_BindGroupPool->Capacity() != pool_capacity)
            {
                ASSERT_EQ(pool_capacity * 2, webgpu_context->m_BindGroupPool->Capacity());
                pool_capacity = webgpu_context->m_BindGroupPool->Capacity();
            }
            if (webgpu_context->m_BindGroupCache.Capacity() != capacity)
            {
                ASSERT_EQ(capacity * 2, webgpu_context->m_BindGroupCache.Capacity());
                capacity = webgpu_context->m_BindGroupCache.Capacity();
            }
        }
        if (engine->m_WasRun == 1)
        {
            ASSERT_EQ(draw_count, webgpu_context->m_BindGroupCache.Size());
            ASSERT_EQ(draw_count, webgpu_context->m_BindGroupPool->Size());
            ASSERT_EQ(first_group, webgpu_context->m_BindGroupPool->Get(first_group_index).m_BindGroup);
            dmHashTable64<uint32_t>::Iterator iterator = webgpu_context->m_BindGroupCache.GetIterator();
            while (iterator.Next())
            {
                uint32_t* cached = webgpu_context->m_BindGroupCache.Get(iterator.GetKey());
                ASSERT_NE((uint32_t*)0, cached);
                ASSERT_EQ(iterator.GetValue(), *cached);
                ASSERT_NE((dmGraphics::WebGPUBindGroup*)0, webgpu_context->m_BindGroupPool->GetPtr(*cached));
            }
        }
        dmGraphics::DisableProgram(context);
#if defined(DM_PLATFORM_MACOS)
        // EngineUpdate changes the interval during frames 1 and 2. Check the
        // actual Metal layer after BeginFrame applies each pending change.
        if (engine->m_WasRun <= 3)
        {
            ASSERT_EQ(engine->m_WasRun != 2, WebGPUIsDisplaySyncEnabled());
        }

        bool test_invalid_frame = HasArgument("zero-size-frame") || HasArgument("zero-size-pulse") || HasArgument("zero-size-flush");
        if (test_invalid_frame)
        {
            CheckCancelledDraws(context, engine->m_WasRun);
            CheckDiscardedColor(context, engine->m_WasRun);
        }

        if (test_invalid_frame && engine->m_WasRun >= 4 && engine->m_WasRun <= 8 && engine->m_WasRun % 2 == 0)
        {
            dmGraphics::WebGPUContext* webgpu = (dmGraphics::WebGPUContext*) context;
            ASSERT_NE((WGPUCommandEncoder) 0, webgpu->m_CommandEncoder);
            ASSERT_TRUE(dmPlatform::GetWindowClientSize(engine->m_Window, &m_ZeroSizeWindowWidth, &m_ZeroSizeWindowHeight));
            m_ZeroSizeLastSubmittedPass = webgpu->m_LastSubmittedRenderPass;
            dmGraphics::HTexture surface_texture = webgpu->m_MainRenderTarget->m_Multisample == 1 ? webgpu->m_MainRenderTarget->m_Base.m_TextureColor[0] : webgpu->m_MainRenderTarget->m_TextureResolve[0];
            dmGraphics::WebGPUTexture* texture = dmGraphics::GetAssetFromContainer<dmGraphics::WebGPUTexture>(webgpu->m_BaseContext.m_AssetHandleContainer, surface_texture);
            // Browser canvas resizing destroys the acquired texture before the frame can finish.
            wgpuTextureDestroy(texture->m_Texture);
            dmPlatform::SetWindowSize(engine->m_Window, engine->m_WasRun == 6 ? m_ZeroSizeWindowWidth : 0, engine->m_WasRun == 8 ? m_ZeroSizeWindowHeight : 0);
            // macOS clamps zero-size requests; inject the reported size after drawing to exercise frame discard.
            WebGPUSetTestDrawableSize(engine->m_Window, engine->m_WasRun == 6 ? webgpu->m_MainRenderTarget->m_Width : 0,
                                      engine->m_WasRun == 8 ? webgpu->m_MainRenderTarget->m_Height : 0);
            if (HasArgument("zero-size-pulse"))
            {
                dmPlatform::SetWindowSize(engine->m_Window, m_ZeroSizeWindowWidth, m_ZeroSizeWindowHeight);
            }

            if (HasArgument("zero-size-flush"))
            {
                uint32_t value = 1;
                dmGraphics::HStorageBuffer buffer = dmGraphics::NewStorageBuffer(context, sizeof(value), &value, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
                dmGraphics::SetStorageBufferSubData(context, buffer, 0, sizeof(value), &value);
                dmGraphics::DeleteStorageBuffer(context, buffer);
            }

            if (engine->m_WasRun == 6)
            {
                // Attempt the same clear after invalidating the frame.
                ClearDiscardedTarget(context);
            }

            // No draw, clear, or readback may use the expired surface while this frame is stale.
            ClearBackbufferTest::Execute(engine);
            dmGraphics::EnableProgram(context, m_Program);
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
            dmGraphics::DisableProgram(context);
            uint32_t pixel = 0x12345678;
            dmGraphics::ReadPixels(context, 0, 0, 1, 1, &pixel, sizeof(pixel));
            ASSERT_EQ(0x12345678u, pixel);
            dmGraphics::ReadbackParams sample = { 0, 0, 1, 1 };
            // An intermediate flush already cancelled frame 8's clear and restored the window discard.
            const bool discarded = engine->m_WasRun == 8 && HasArgument("zero-size-flush");
            ASSERT_EQ(discarded ? dmGraphics::READBACK_RESULT_UNSUPPORTED : dmGraphics::READBACK_RESULT_ERROR,
                      dmGraphics::GetRenderTargetPixels(context, 0, sample, &pixel, sizeof(pixel)));
            ASSERT_EQ(0x12345678u, pixel);
        }

#endif
        if (HasArgument("bind-group-benchmark") && engine->m_WasRun > 32)
        {
            m_BenchmarkTime += dmTime::GetMonotonicTime() - start;
            ++m_BenchmarkFrames;
        }
    }

    // On macOS, zero-size-frame/pulse/flush verify discard, same-frame restoration, and intermediate submissions.
    void AfterFlip(EngineCtx* engine) override
    {
#if defined(DM_PLATFORM_MACOS)
        if (HasArgument("unchanged-window-size"))
        {
            dmGraphics::WebGPUContext* context = (dmGraphics::WebGPUContext*) engine->m_GraphicsContext;
            ASSERT_GT(context->m_LastSubmittedRenderPass, m_ZeroSizeLastSubmittedPass);
            return;
        }

        if (!HasArgument("zero-size-frame") && !HasArgument("zero-size-pulse") && !HasArgument("zero-size-flush"))
        {
            return;
        }

        dmGraphics::WebGPUContext* context = (dmGraphics::WebGPUContext*) engine->m_GraphicsContext;
        if (engine->m_WasRun >= 4 && engine->m_WasRun <= 8 && engine->m_WasRun % 2 == 0)
        {
            dmPlatform::SetWindowSize(engine->m_Window, m_ZeroSizeWindowWidth, m_ZeroSizeWindowHeight);
            ASSERT_FALSE(context->m_FrameBegun);
            ASSERT_EQ((WGPUCommandEncoder) 0, context->m_CommandEncoder);
            ASSERT_EQ((WGPURenderPassEncoder) 0, context->m_CurrentRenderPass.m_Encoder);
            ASSERT_EQ((dmGraphics::WebGPURenderTarget*) 0, context->m_CurrentRenderTarget);
            ASSERT_EQ(m_ZeroSizeLastSubmittedPass, context->m_LastSubmittedRenderPass);
            ASSERT_TRUE(context->m_SurfaceNeedsConfigure);
            if (engine->m_WasRun == 8)
            {
                ASSERT_TRUE(context->m_BaseContext.m_BackbufferColor0Discarded);
            }

            dmGraphics::HTexture surface_texture = context->m_MainRenderTarget->m_Multisample == 1 ? context->m_MainRenderTarget->m_Base.m_TextureColor[0] : context->m_MainRenderTarget->m_TextureResolve[0];
            dmGraphics::WebGPUTexture* texture = dmGraphics::GetAssetFromContainer<dmGraphics::WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, surface_texture);
            ASSERT_EQ((WGPUTexture) 0, texture->m_Texture);
            ASSERT_EQ((WGPUTextureView) 0, texture->m_TextureView);
        }
        else if (engine->m_WasRun >= 5 && engine->m_WasRun <= 9 && engine->m_WasRun % 2 != 0)
        {
            ASSERT_FALSE(context->m_SurfaceNeedsConfigure);
        }

#endif
    }

    void OnGraphicsClosing(EngineCtx* engine) override
    {
        if (m_BenchmarkFrames)
        {
            dmLogInfo("Bind-group benchmark: %u frames, 512 draws/frame, %.3f ms/frame CPU",
                      m_BenchmarkFrames, m_BenchmarkTime / (1000.0 * m_BenchmarkFrames));
        }
        dmGraphics::WebGPUContext* context = (dmGraphics::WebGPUContext*)engine->m_GraphicsContext;
        ASSERT_NE(0u, context->m_BindGroupCache.Size());
        WGPUPopErrorScopeCallbackInfo callback_info = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
        callback_info.mode = WGPUCallbackMode_WaitAnyOnly;
        callback_info.callback = WebGPUTestErrorCallback;
        callback_info.userdata1 = engine;
        WGPUFutureWaitInfo wait_info = { wgpuDevicePopErrorScope(context->m_Device, callback_info), 0 };
        WGPUWaitStatus status = wgpuInstanceWaitAny(context->m_Instance, 1, &wait_info, UINT64_MAX);
        engine->m_Failed |= context->m_HasValidationError != 0;
        ASSERT_EQ(WGPUWaitStatus_Success, status);
        ASSERT_TRUE(wait_info.completed);
    }

    void OnGraphicsClosed(EngineCtx* engine) override
    {
        dmGraphics::WebGPUContext* context = (dmGraphics::WebGPUContext*)engine->m_GraphicsContext;
        ASSERT_EQ(0u, context->m_BindGroupCache.Size());
        ASSERT_EQ(0u, context->m_BindGroupPool->Size());
        if (m_Program)
        {
            dmGraphics::DeleteProgram(engine->m_GraphicsContext, m_Program);
        }
    }
};

// Verifies unchanged constants reserve fresh scratch storage after Flip, preventing later draws from overwriting them.
struct WebGPUUniformFrameReuseTest : WebGPURenderingTest
{
    void Execute(EngineCtx* engine) override
    {
        ClearBackbufferTest::Execute(engine);
        dmGraphics::HContext context = engine->m_GraphicsContext;
        dmGraphics::WebGPUContext* webgpu_context = (dmGraphics::WebGPUContext*)context;
        dmGraphics::WebGPUProgram* program = (dmGraphics::WebGPUProgram*)m_Program;
        const uint32_t width = dmGraphics::GetWindowWidth(context);
        const uint32_t height = dmGraphics::GetWindowHeight(context);
        if (engine->m_WasRun == 1)
        {
            dmGraphics::EnableProgram(context, m_Program);
        }

        ASSERT_EQ(program, webgpu_context->m_CurrentProgram);

        dmGraphics::SetViewport(context, 0, 0, width / 2, height);
        dmVMath::Vector4 red(1.0f, 0.0f, 0.0f, 1.0f);
        dmGraphics::SetConstantV4(context, &red, 1, m_Color);
        dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
        if (engine->m_WasRun % 2)
        {
            // End with red at offset zero; the next frame starts with the same program and value.
            return;
        }

        dmGraphics::WebGPUScratchUniformBuffer& scratch = webgpu_context->m_CurrentScratchUniforms;
        ASSERT_EQ((size_t)0, scratch.m_Alloc);
        const size_t first_used = scratch.m_Allocs[0]->m_Used;
        const uint32_t first_group = program->m_BindGroupIndices[0];
        dmGraphics::SetConstantV4(context, &red, 1, m_Color);
        dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
        ASSERT_EQ(first_used, scratch.m_Allocs[0]->m_Used);
        ASSERT_EQ(first_group, program->m_BindGroupIndices[0]);

        dmGraphics::SetViewport(context, width / 2, 0, width / 2, height);
        dmVMath::Vector4 green(0.0f, 1.0f, 0.0f, 1.0f);
        dmGraphics::SetConstantV4(context, &green, 1, m_Color);
        dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);

        // Submit both colors together: a reused offset would turn the earlier red draw green.
        uint8_t left[4] = {};
        uint8_t right[4] = {};
        dmGraphics::ReadPixels(context, width / 4, height / 2, 1, 1, left, sizeof(left));
        dmGraphics::ReadPixels(context, 3 * width / 4, height / 2, 1, 1, right, sizeof(right));
        // ReadPixels returns BGRA; the window surface may mask alpha writes.
        ASSERT_EQ(0u, left[0]);
        ASSERT_EQ(0u, left[1]);
        ASSERT_EQ(255u, left[2]);
        ASSERT_EQ(0u, right[0]);
        ASSERT_EQ(255u, right[1]);
        ASSERT_EQ(0u, right[2]);
#if defined(DM_GRAPHICS_WEBGPU2)
        const size_t alignment = webgpu_context->m_DeviceLimits.minUniformBufferOffsetAlignment;
#else
        const size_t alignment = webgpu_context->m_DeviceLimits.limits.minUniformBufferOffsetAlignment;
#endif
        const size_t uniform_size = DM_ALIGN(sizeof(dmVMath::Vector4), alignment);
        ASSERT_EQ(uniform_size, first_used);
        ASSERT_EQ((size_t)0, scratch.m_Alloc);
        ASSERT_EQ(2 * uniform_size, scratch.m_Allocs[0]->m_Used);
        ASSERT_NE(first_group, program->m_BindGroupIndices[0]);
    }

};

// Verifies pool compaction/reuse, colliding-key expiry, frame-counter wrap, and invalidation.
struct WebGPUBindGroupLifetimeTest : WebGPURenderingTest
{
    uint32_t                   m_HotGroupIndex;
    WGPUBindGroup              m_HotGroup;
    uint32_t                   m_PoolCapacity;
    dmGraphics::HProgram       m_InactiveProgram;
    dmGraphics::HUniformBuffer m_HotUniformBuffer;

    void Initialize(EngineCtx* engine) override
    {
        WebGPURenderingTest::Initialize(engine);
        dmGraphics::WebGPUContext* context = (dmGraphics::WebGPUContext*)engine->m_GraphicsContext;
        context->m_BindGroupCacheFrame = UINT32_MAX - 4;
        m_HotGroupIndex = dmGraphics::INVALID_BIND_GROUP_INDEX;
        m_HotGroup = NULL;
        m_PoolCapacity = 0;
        m_InactiveProgram = 0;
        m_HotUniformBuffer = 0;
    }

    void Execute(EngineCtx* engine) override
    {
        if (engine->m_WasRun == 1)
        {
            WebGPURenderingTest::Execute(engine);
            // Force collisions to verify that pruning removes every expired entry.
            dmGraphics::WebGPUContext* context = (dmGraphics::WebGPUContext*)engine->m_GraphicsContext;
            context->m_BindGroupCache.SetCapacity(1, context->m_BindGroupCache.Capacity() * 2);
            return;
        }

        ClearBackbufferTest::Execute(engine);
        dmGraphics::HContext context = engine->m_GraphicsContext;
        dmGraphics::WebGPUContext* webgpu_context = (dmGraphics::WebGPUContext*)context;
        dmGraphics::WebGPUProgram* program = (dmGraphics::WebGPUProgram*)m_Program;
        if (engine->m_WasRun == 2)
        {
            dmGraphics::EnableProgram(context, m_Program);
            dmVMath::Vector4 color(1.0f, 0.5f, 0.0f, 1.0f);
            dmGraphics::SetConstantV4(context, &color, 1, m_Color);
        }

        if (engine->m_WasRun >= 13 && engine->m_WasRun <= 21)
        {
            if (engine->m_WasRun == 21)
            {
                ASSERT_EQ(0u, webgpu_context->m_BindGroupCache.Size());
                ASSERT_EQ(dmGraphics::INVALID_BIND_GROUP_INDEX, program->m_BindGroupIndices[0]);
                dmGraphics::DeleteUniformBuffer(context, m_HotUniformBuffer);
                m_HotUniformBuffer = 0;
            }

            return;
        }

        if (engine->m_WasRun == 2)
        {
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
            // A persistent buffer keeps the hot group's descriptor stable across scratch resets.
            // Its new group starts beyond slot zero, so cold-entry expiry must compact it.
            dmGraphics::UniformBufferLayout layout = *(dmGraphics::UniformBufferLayout*)program->m_BaseProgram.m_ResourceBindings[0][0].m_BindingUserData;
            m_HotUniformBuffer = dmGraphics::NewUniformBuffer(context, layout, sizeof(dmVMath::Vector4));
            dmVMath::Vector4 color(0.75f, 0.5f, 0.0f, 1.0f);
            dmGraphics::SetUniformBuffer(context, m_HotUniformBuffer, 0, sizeof(color), &color);
            dmGraphics::EnableUniformBuffer(context, m_HotUniformBuffer, 0, 0);
        }

        dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
        if (engine->m_WasRun == 2)
        {
            m_HotGroupIndex = program->m_BindGroupIndices[0];
            m_HotGroup = webgpu_context->m_BindGroupPool->Get(m_HotGroupIndex).m_BindGroup;
            m_PoolCapacity = webgpu_context->m_BindGroupPool->Capacity();
            ASSERT_NE(webgpu_context->m_BindGroupPool->GetRawObjects().Begin(), webgpu_context->m_BindGroupPool->GetPtr(m_HotGroupIndex));
        }
        else if (engine->m_WasRun <= 12)
        {
            // The first draw selects the cached group again after Flip invalidates the selection.
            ASSERT_EQ(m_HotGroupIndex, program->m_BindGroupIndices[0]);
            ASSERT_EQ(m_HotGroup, webgpu_context->m_BindGroupPool->Get(m_HotGroupIndex).m_BindGroup);
            ASSERT_EQ(webgpu_context->m_BindGroupCacheFrame, webgpu_context->m_BindGroupPool->Get(m_HotGroupIndex).m_LastUsedFrame);
            // Age the selected group to verify that a second draw refreshes it through the fast path.
            webgpu_context->m_BindGroupPool->Get(m_HotGroupIndex).m_LastUsedFrame = webgpu_context->m_BindGroupCacheFrame - 1;
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
            ASSERT_EQ(m_HotGroupIndex, program->m_BindGroupIndices[0]);
            ASSERT_EQ(webgpu_context->m_BindGroupCacheFrame, webgpu_context->m_BindGroupPool->Get(m_HotGroupIndex).m_LastUsedFrame);
            if (engine->m_WasRun == 9)
            {
                ASSERT_NE(1u, webgpu_context->m_BindGroupCache.Size());
            }
            else if (engine->m_WasRun == 10)
            {
                // Both groups touched in frame two still have age eight.
                ASSERT_EQ(2u, webgpu_context->m_BindGroupCache.Size());
                ASSERT_EQ(2u, webgpu_context->m_BindGroupPool->Size());
            }
            else if (engine->m_WasRun >= 11)
            {
                ASSERT_EQ(1u, webgpu_context->m_BindGroupCache.Size());
                ASSERT_EQ(1u, webgpu_context->m_BindGroupPool->Size());
                ASSERT_EQ(webgpu_context->m_BindGroupPool->GetRawObjects().Begin(), webgpu_context->m_BindGroupPool->GetPtr(m_HotGroupIndex));
            }
        }
        ASSERT_EQ(m_PoolCapacity, webgpu_context->m_BindGroupPool->Capacity());

        if (engine->m_WasRun == 30)
        {
            dmGraphics::UniformBufferLayout layout = *(dmGraphics::UniformBufferLayout*)program->m_BaseProgram.m_ResourceBindings[0][0].m_BindingUserData;
            dmGraphics::HUniformBuffer buffer = dmGraphics::NewUniformBuffer(context, layout, sizeof(dmVMath::Vector4));
            dmVMath::Vector4 color(1.0f, 0.5f, 0.0f, 1.0f);
            dmGraphics::SetUniformBuffer(context, buffer, 0, sizeof(color), &color);
            dmGraphics::EnableUniformBuffer(context, buffer, 0, 0);
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
            dmGraphics::DeleteUniformBuffer(context, buffer);
            ASSERT_EQ(0u, webgpu_context->m_BindGroupCache.Size());
            ASSERT_EQ(dmGraphics::INVALID_BIND_GROUP_INDEX, program->m_BindGroupIndices[0]);
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
        }
        else if (engine->m_WasRun == 40)
        {
            dmGraphics::ShaderDesc shader_desc = {};
            MakeShaderDesc(&shader_desc);
            char error_buffer[512] = {};
            bool reloaded = dmGraphics::ReloadProgram(context, m_Program, &shader_desc, error_buffer, sizeof(error_buffer));
            DeleteShaderDesc(&shader_desc);
            ASSERT_TRUE(reloaded);
            ASSERT_EQ(0u, webgpu_context->m_BindGroupCache.Size());
            ASSERT_EQ(program, webgpu_context->m_CurrentProgram);
            m_Color = GetUniformLocation(m_Program, "color");
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
        }
        else if (engine->m_WasRun == 50)
        {
            dmGraphics::ShaderDesc shader_desc = {};
            MakeShaderDesc(&shader_desc);
            char error_buffer[512] = {};
            m_InactiveProgram = dmGraphics::NewProgram(context, &shader_desc, error_buffer, sizeof(error_buffer));
            DeleteShaderDesc(&shader_desc);
            ASSERT_NE((dmGraphics::HProgram)0, m_InactiveProgram);
            dmGraphics::EnableProgram(context, m_InactiveProgram);
            dmVMath::Vector4 color(1.0f, 0.5f, 0.0f, 1.0f);
            dmGraphics::SetConstantV4(context, &color, 1, GetUniformLocation(m_InactiveProgram, "color"));
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
            dmGraphics::EnableProgram(context, m_Program);
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
        }
        else if (engine->m_WasRun == 60)
        {
            // Enabling an inactive program must discard its expired borrowed entry.
            ASSERT_EQ(1u, webgpu_context->m_BindGroupCache.Size());
            dmGraphics::EnableProgram(context, m_InactiveProgram);
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
            dmGraphics::DeleteProgram(context, m_InactiveProgram);
            m_InactiveProgram = 0;
            ASSERT_EQ(0u, webgpu_context->m_BindGroupCache.Size());
            ASSERT_EQ((dmGraphics::WebGPUProgram*)0, webgpu_context->m_CurrentProgram);
            dmGraphics::EnableProgram(context, m_Program);
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
        }
    }

    void OnGraphicsClosing(EngineCtx* engine) override
    {
        WebGPURenderingTest::OnGraphicsClosing(engine);
        if (m_HotUniformBuffer)
        {
            dmGraphics::DeleteUniformBuffer(engine->m_GraphicsContext, m_HotUniformBuffer);
        }
    }

};

// Verifies blend factors survive pipeline creation using pixel readback, guarding descriptor lifetimes.
struct WebGPUBlendTest : ITest
{
    dmGraphics::HProgram m_Program;

    void Initialize(EngineCtx* engine) override
    {
        dmGraphics::WebGPUContext* context = (dmGraphics::WebGPUContext*)engine->m_GraphicsContext;
        wgpuDevicePushErrorScope(context->m_Device, WGPUErrorFilter_Validation);
        const char* vertex_source =
            "@vertex fn main(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {\n"
            "    var p = array<vec2f, 3>(vec2f(-1.0, -1.0), vec2f(3.0, -1.0), vec2f(-1.0, 3.0));\n"
            "    return vec4f(p[index], 0.5, 1.0);\n"
            "}\n";
        const char* fragment_source =
            "@fragment fn main() -> @location(0) vec4f { return vec4f(0.25, 0.5, 0.0, 0.5); }\n";
        dmGraphics::ShaderDesc desc = {};
        AddShaderWithType(&desc, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_WGSL,
                          (uint8_t*)vertex_source, strlen(vertex_source));
        AddShaderWithType(&desc, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_WGSL,
                          (uint8_t*)fragment_source, strlen(fragment_source));
        char error[512] = {};
        m_Program = dmGraphics::NewProgram(engine->m_GraphicsContext, &desc, error, sizeof(error));
        DeleteShaderDesc(&desc);
        ASSERT_NE((dmGraphics::HProgram)0, m_Program);
    }

    void CheckTarget(EngineCtx* engine, dmGraphics::HRenderTarget target, uint32_t width, uint32_t height)
    {
        const struct
        {
            dmGraphics::BlendFactor m_Source;
            dmGraphics::BlendFactor m_Destination;
            uint8_t                 m_Expected[4]; // BGRA, as returned by ReadPixels().
        } cases[] = {
            { dmGraphics::BLEND_FACTOR_ONE,       dmGraphics::BLEND_FACTOR_ZERO,                {   0, 128, 64, 128 } },
            { dmGraphics::BLEND_FACTOR_SRC_ALPHA, dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, {  64,  96, 48,  96 } },
            { dmGraphics::BLEND_FACTOR_ONE,       dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, {  64, 160, 80, 160 } },
            { dmGraphics::BLEND_FACTOR_ONE,       dmGraphics::BLEND_FACTOR_ONE,                 { 128, 192, 96, 192 } },
            { dmGraphics::BLEND_FACTOR_DST_COLOR, dmGraphics::BLEND_FACTOR_ZERO,                {   0,  32,  8,  32 } },
        };
        dmGraphics::HContext context = engine->m_GraphicsContext;
        dmGraphics::SetRenderTarget(context, target, dmGraphics::RenderTargetBindingParams());
        dmGraphics::SetViewport(context, 0, 0, width, height);
        dmGraphics::EnableProgram(context, m_Program);
        for (uint32_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
        {
            dmGraphics::Clear(context, dmGraphics::BUFFER_TYPE_COLOR0_BIT, 32, 64, 128, 64, 1.0f, 0);
            if (i == 0)
            {
                dmGraphics::DisableState(context, dmGraphics::STATE_BLEND);
            }
            else
            {
                dmGraphics::EnableState(context, dmGraphics::STATE_BLEND);
            }
            dmGraphics::SetBlendFunc(context, cases[i].m_Source, cases[i].m_Destination);
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
            uint8_t pixel[4] = {};
            dmGraphics::ReadPixels(context, width / 2, height / 2, 1, 1, pixel, sizeof(pixel));
            // The opaque window surface may mask alpha writes; offscreen targets retain alpha.
            const uint32_t channels = target ? 4 : 3;
            for (uint32_t channel = 0; channel < channels; ++channel)
            {
                ASSERT_LE(abs((int)pixel[channel] - cases[i].m_Expected[channel]), 1);
            }
        }
        dmGraphics::DisableProgram(context);
    }

    void Execute(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        dmGraphics::DisableState(context, dmGraphics::STATE_DEPTH_TEST);
        dmGraphics::DisableState(context, dmGraphics::STATE_CULL_FACE);
        dmGraphics::DisableState(context, dmGraphics::STATE_STENCIL_TEST);
        dmGraphics::DisableState(context, dmGraphics::STATE_SCISSOR_TEST);
        CheckTarget(engine, 0, dmGraphics::GetWindowWidth(context), dmGraphics::GetWindowHeight(context));
        dmGraphics::RenderTargetCreationParams params = {};
        params.m_ColorBufferParams[0].m_Format = dmGraphics::TEXTURE_FORMAT_RGBA;
        params.m_ColorBufferParams[0].m_Width = 8;
        params.m_ColorBufferParams[0].m_Height = 8;
        params.m_ColorBufferCreationParams[0].m_Width = 8;
        params.m_ColorBufferCreationParams[0].m_Height = 8;
        dmGraphics::HRenderTarget target = dmGraphics::NewRenderTarget(context, dmGraphics::BUFFER_TYPE_COLOR0_BIT, params);
        ASSERT_NE((dmGraphics::HRenderTarget)0, target);
        CheckTarget(engine, target, 8, 8);
        dmGraphics::SetRenderTarget(context, 0, dmGraphics::RenderTargetBindingParams());
        dmGraphics::DeleteRenderTarget(context, target);
        engine->m_Running = 0;
    }

    void OnGraphicsClosing(EngineCtx* engine) override
    {
        if (m_Program)
        {
            dmGraphics::DeleteProgram(engine->m_GraphicsContext, m_Program);
        }
        dmGraphics::WebGPUContext* context = (dmGraphics::WebGPUContext*)engine->m_GraphicsContext;
        WGPUPopErrorScopeCallbackInfo callback = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
        callback.mode = WGPUCallbackMode_WaitAnyOnly;
        callback.callback = WebGPUTestErrorCallback;
        callback.userdata1 = engine;
        WGPUFutureWaitInfo wait = { wgpuDevicePopErrorScope(context->m_Device, callback), 0 };
        ASSERT_EQ(WGPUWaitStatus_Success, wgpuInstanceWaitAny(context->m_Instance, 1, &wait, UINT64_MAX));
        ASSERT_TRUE(wait.completed);
        engine->m_Failed |= context->m_HasValidationError != 0;
    }
};
#endif

// Run with "opengl packed-depth-stencil-texture" to verify depth sampling with
// unsampled stencil and packed depth/stencil allocation/resize without misleading warnings.
struct PackedDepthStencilTextureTest : ClearBackbufferTest
{
    void Execute(EngineCtx* engine) override
    {
        ClearBackbufferTest::Execute(engine);
        if (engine->m_WasRun != 1)
            return;

        dmGraphics::HContext context = engine->m_GraphicsContext;
        for (uint32_t attachments = 2; attachments < 4; ++attachments)
        {
            const bool color = (attachments & 1) != 0;
            const bool stencil = (attachments & 2) != 0;
            dmGraphics::RenderTargetCreationParams params = {};
            params.m_DepthTexture                         = 1;
            params.m_StencilTexture                       = false;
            params.m_DepthBufferParams.m_Format           = dmGraphics::TEXTURE_FORMAT_DEPTH;
            params.m_DepthBufferParams.m_Width            = 64;
            params.m_DepthBufferParams.m_Height           = 32;
            params.m_DepthBufferCreationParams.m_Width    = 64;
            params.m_DepthBufferCreationParams.m_Height   = 32;
            params.m_StencilBufferParams.m_Format         = dmGraphics::TEXTURE_FORMAT_STENCIL;
            params.m_StencilBufferParams.m_Width          = 64;
            params.m_StencilBufferParams.m_Height         = 32;
            params.m_StencilBufferCreationParams.m_Width  = 64;
            params.m_StencilBufferCreationParams.m_Height = 32;
            params.m_ColorBufferParams[0].m_Format        = dmGraphics::TEXTURE_FORMAT_RGBA;
            params.m_ColorBufferParams[0].m_Width         = 64;
            params.m_ColorBufferParams[0].m_Height        = 32;
            params.m_ColorBufferCreationParams[0].m_Width  = 64;
            params.m_ColorBufferCreationParams[0].m_Height = 32;

            uint32_t flags = dmGraphics::BUFFER_TYPE_DEPTH_BIT;
            if (color)
            {
                flags |= dmGraphics::BUFFER_TYPE_COLOR0_BIT;
            }
            if (stencil)
            {
                flags |= dmGraphics::BUFFER_TYPE_STENCIL_BIT;
            }

            dmGraphics::HRenderTarget target = dmGraphics::NewRenderTarget(context, flags, params);
            ASSERT_NE((dmGraphics::HRenderTarget) 0, target);
            for (uint32_t size = 64; size <= 128; size *= 2)
            {
                const uint32_t height = size - 32;
                if (size != 64)
                {
                    dmGraphics::SetRenderTargetSize(context, target, size, height);
                }

                dmGraphics::SetRenderTarget(context, target, dmGraphics::RenderTargetBindingParams());
                dmGraphics::Clear(context, flags, 0, 0, 0, 255, 0.5f, 0);
                dmGraphics::HTexture depth = dmGraphics::GetRenderTargetTexture(context, target, dmGraphics::BUFFER_TYPE_DEPTH_BIT);
                if (!dmGraphics::IsAssetHandleValid(context, depth) ||
                    dmGraphics::GetTextureWidth(context, depth) != size ||
                    dmGraphics::GetTextureHeight(context, depth) != height)
                {
                    dmLogError("Depth texture allocation/resize failed (attachments=%u, size=%ux%u)", attachments, size, height);
                    engine->m_Failed = true;
                }
                dmGraphics::SetRenderTarget(context, 0, dmGraphics::RenderTargetBindingParams());
            }
            dmGraphics::DeleteRenderTarget(context, target);
        }
    }

    void AfterFlip(EngineCtx* engine) override
    {
        // Finish after the work has been submitted and presented.
        if (ShouldAutoExit())
            engine->m_Running = 0;
    }
};

// Run with "opengles depth-texture" to exercise a real depth attachment, not
// the null adapter used by test_graphics. Graphics-call verification is enabled.
struct DepthTextureTest : ClearBackbufferTest
{
    void Initialize(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        for (uint32_t color = 0; color < 2; ++color)
        {
            dmGraphics::RenderTargetCreationParams params = {};
            params.m_DepthTexture                         = 1;
            params.m_DepthBufferParams.m_Format           = dmGraphics::TEXTURE_FORMAT_DEPTH;
            params.m_DepthBufferParams.m_Width            = 64;
            params.m_DepthBufferParams.m_Height           = 64;
            params.m_DepthBufferCreationParams.m_Width    = 64;
            params.m_DepthBufferCreationParams.m_Height   = 64;
            params.m_ColorBufferParams[0].m_Format        = dmGraphics::TEXTURE_FORMAT_RGBA;
            params.m_ColorBufferParams[0].m_Width         = 64;
            params.m_ColorBufferParams[0].m_Height        = 64;
            params.m_ColorBufferCreationParams[0].m_Width  = 64;
            params.m_ColorBufferCreationParams[0].m_Height = 64;

            uint32_t flags = dmGraphics::BUFFER_TYPE_DEPTH_BIT;
            if (color)
            {
                flags |= dmGraphics::BUFFER_TYPE_COLOR0_BIT;
            }

            dmGraphics::HRenderTarget target = dmGraphics::NewRenderTarget(context, flags, params);
            for (uint32_t size = 64; size <= 128; size *= 2)
            {
                if (size != 64)
                {
                    dmGraphics::SetRenderTargetSize(context, target, size, size);
                }

                dmGraphics::SetRenderTarget(context, target, dmGraphics::RenderTargetBindingParams());
                dmGraphics::Clear(context, flags, 0, 0, 0, 255, 0.5f, 0);
                dmGraphics::HTexture depth = dmGraphics::GetRenderTargetTexture(context, target, dmGraphics::BUFFER_TYPE_DEPTH_BIT);
                if (!dmGraphics::IsAssetHandleValid(context, depth) ||
                    dmGraphics::GetTextureWidth(context, depth) != size ||
                    dmGraphics::GetTextureHeight(context, depth) != size)
                {
                    dmLogError("Depth texture allocation/resize failed (color=%u, size=%u)", color, size);
                    engine->m_Failed = true;
                }
                dmGraphics::SetRenderTarget(context, 0, dmGraphics::RenderTargetBindingParams());
            }
            dmGraphics::DeleteRenderTarget(context, target);
        }
    }
};

// Run with "vulkan depth-only-render-target". Guards against the Vulkan crash
// when creating depth-only or depth/stencil render targets without color attachments.
// Verifies creation, clear, framebuffer extent and resize for non-square targets,
// both with and without a color attachment.
struct DepthOnlyRenderTargetTest : ClearBackbufferTest
{
    void Execute(EngineCtx* engine) override
    {
        ClearBackbufferTest::Execute(engine);
        if (engine->m_WasRun != 1)
            return;

        dmGraphics::HContext context = engine->m_GraphicsContext;
        uint32_t case_count = 4;
#if defined(DM_TEST_APP_GRAPHICS_HAS_VULKAN)
        if (dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_VULKAN && !SupportsSampledPackedDepthStencil(context, 128))
        {
            case_count = 2; // The last two cases sample packed depth/stencil.
        }
#endif
        for (uint32_t attachments = 0; attachments < case_count; ++attachments)
        {
            const bool color = (attachments & 1) != 0;
            const bool stencil = (attachments & 2) != 0;
            dmGraphics::RenderTargetCreationParams params = {};
            params.m_DepthTexture                         = 1;
            params.m_DepthBufferParams.m_Format           = dmGraphics::TEXTURE_FORMAT_DEPTH;
            params.m_DepthBufferParams.m_Width            = 64;
            params.m_DepthBufferParams.m_Height           = 32;
            params.m_DepthBufferCreationParams.m_Width    = 64;
            params.m_DepthBufferCreationParams.m_Height   = 32;
            params.m_StencilBufferParams.m_Format         = dmGraphics::TEXTURE_FORMAT_STENCIL;
            params.m_StencilBufferParams.m_Width          = 64;
            params.m_StencilBufferParams.m_Height         = 32;
            params.m_StencilBufferCreationParams.m_Width  = 64;
            params.m_StencilBufferCreationParams.m_Height = 32;
            params.m_ColorBufferParams[0].m_Format        = dmGraphics::TEXTURE_FORMAT_RGBA;
            params.m_ColorBufferParams[0].m_Width         = 64;
            params.m_ColorBufferParams[0].m_Height        = 32;
            params.m_ColorBufferCreationParams[0].m_Width  = 64;
            params.m_ColorBufferCreationParams[0].m_Height = 32;

            uint32_t flags = dmGraphics::BUFFER_TYPE_DEPTH_BIT;
            if (color)
            {
                flags |= dmGraphics::BUFFER_TYPE_COLOR0_BIT;
            }
            if (stencil)
            {
                flags |= dmGraphics::BUFFER_TYPE_STENCIL_BIT;
            }

            dmGraphics::HRenderTarget target = dmGraphics::NewRenderTarget(context, flags, params);
            ASSERT_NE((dmGraphics::HRenderTarget) 0, target);
            for (uint32_t size = 64; size <= 128; size *= 2)
            {
                const uint32_t height = size - 32;
                if (size != 64)
                {
                    dmGraphics::SetRenderTargetSize(context, target, size, height);
                }

#if defined(DM_TEST_APP_GRAPHICS_HAS_VULKAN)
                if (dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_VULKAN)
                {
                    dmGraphics::VulkanContext* vk_context = (dmGraphics::VulkanContext*) context;
                    dmGraphics::VulkanRenderTarget* vk_target = dmGraphics::GetAssetFromContainer<dmGraphics::VulkanRenderTarget>(vk_context->m_BaseContext.m_AssetHandleContainer, target);
                    ASSERT_EQ(size, vk_target->m_Extent.width);
                    ASSERT_EQ(height, vk_target->m_Extent.height);
                }
#endif
                dmGraphics::SetRenderTarget(context, target, dmGraphics::RenderTargetBindingParams());
                dmGraphics::Clear(context, flags, 0, 0, 0, 255, 0.5f, 0);
                dmGraphics::HTexture depth = dmGraphics::GetRenderTargetTexture(context, target, dmGraphics::BUFFER_TYPE_DEPTH_BIT);
                if (!dmGraphics::IsAssetHandleValid(context, depth) ||
                    dmGraphics::GetTextureWidth(context, depth) != size ||
                    dmGraphics::GetTextureHeight(context, depth) != height)
                {
                    dmLogError("Depth texture allocation/resize failed (attachments=%u, size=%ux%u)", attachments, size, height);
                    engine->m_Failed = true;
                }
                dmGraphics::SetRenderTarget(context, 0, dmGraphics::RenderTargetBindingParams());
            }
            dmGraphics::DeleteRenderTarget(context, target);
        }
    }

    void AfterFlip(EngineCtx* engine) override
    {
        // Finish after the work has been submitted and presented.
        if (ShouldAutoExit())
            engine->m_Running = 0;
    }
};

// Run with "opengl cubemap-face-order". Each face has a distinct color so GPU
// readback detects face swaps in both full uploads and subupdates (issue #11566).
struct CubemapFaceOrderTest : ITest
{
    dmGraphics::HProgram           m_Program;
    dmGraphics::HVertexBuffer      m_VertexBuffer;
    dmGraphics::HVertexDeclaration m_VertexDeclaration;
    dmGraphics::HRenderTarget      m_RenderTarget;
    dmGraphics::HUniformLocation   m_SampleParams;

    void Initialize(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        if (dmGraphics::GetInstalledAdapterFamily() != dmGraphics::ADAPTER_FAMILY_OPENGL ||
            !dmGraphics::IsTextureFormatSupported(context, dmGraphics::TEXTURE_FORMAT_RGB_BC1))
        {
            dmLogError("Cubemap face order test requires OpenGL with BC1 texture support");
            engine->m_Failed = true;
            return;
        }

        const char* vertex_source =
            "#version 330\n"
            "in vec2 position;\n"
            "void main() { gl_Position = vec4(position, 0.0, 1.0); }\n";
        const char* fragment_source =
            "#version 330\n"
            "uniform samplerCube cubemap;\n"
            "uniform vec4 sample_params;\n"
            "out vec4 color;\n"
            "void main() { color = textureLod(cubemap, sample_params.xyz, sample_params.w); }\n";
        dmGraphics::ShaderDesc shader_desc = {};
        AddShaderWithType(&shader_desc, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330,
            (uint8_t*) vertex_source, strlen(vertex_source));
        AddShaderWithType(&shader_desc, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330,
            (uint8_t*) fragment_source, strlen(fragment_source));
        AddShaderResource(&shader_desc, "position", dmGraphics::ShaderDesc::SHADER_TYPE_VEC2, 0, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);
        AddShaderResource(&shader_desc, "cubemap", dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER_CUBE, 0, 0, BINDING_TYPE_TEXTURE, dmGraphics::SHADER_STAGE_FLAG_FRAGMENT);
        char error_buffer[1024] = {};
        m_Program = dmGraphics::NewProgram(context, &shader_desc, error_buffer, sizeof(error_buffer));
        DeleteShaderDesc(&shader_desc);
        if (!m_Program)
        {
            dmLogError("Failed to create cubemap test program: %s", error_buffer);
            engine->m_Failed = true;
            return;
        }
        m_SampleParams = GetUniformLocation(m_Program, "sample_params");

        const float vertices[] = { -1.0f, -1.0f, 3.0f, -1.0f, -1.0f, 3.0f };
        m_VertexBuffer = dmGraphics::NewVertexBuffer(context, sizeof(vertices), vertices, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
        dmGraphics::HVertexStreamDeclaration streams = dmGraphics::NewVertexStreamDeclaration(context);
        dmGraphics::AddVertexStream(streams, "position", 2, dmGraphics::TYPE_FLOAT, false);
        m_VertexDeclaration = dmGraphics::NewVertexDeclaration(context, streams);
        dmGraphics::DeleteVertexStreamDeclaration(streams);

        dmGraphics::RenderTargetCreationParams target_params = {};
        target_params.m_ColorBufferCreationParams[0].m_Width = 1;
        target_params.m_ColorBufferCreationParams[0].m_Height = 1;
        target_params.m_ColorBufferParams[0].m_Width = 1;
        target_params.m_ColorBufferParams[0].m_Height = 1;
        target_params.m_ColorBufferParams[0].m_Format = dmGraphics::TEXTURE_FORMAT_RGBA;
        m_RenderTarget = dmGraphics::NewRenderTarget(context, dmGraphics::BUFFER_TYPE_COLOR0_BIT, target_params);
    }

    void Execute(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        // +X, -X, +Y, -Y, +Z, -Z. BC1 endpoint colors are exact in RGB565.
        const uint8_t colors[6][4] = {
            {255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255},
            {255, 255, 0, 255}, {255, 0, 255, 255}, {0, 255, 255, 255}
        };
        const float directions[6][3] = {
            {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}
        };

        dmGraphics::SetRenderTarget(context, m_RenderTarget, dmGraphics::RenderTargetBindingParams());
        dmGraphics::SetViewport(context, 0, 0, 1, 1);
        dmGraphics::EnableProgram(context, m_Program);
        dmGraphics::SetSampler(context, GetUniformLocation(m_Program, "cubemap"), 0);
        dmGraphics::EnableVertexBuffer(context, m_VertexBuffer, 0);
        dmGraphics::EnableVertexDeclaration(context, m_VertexDeclaration, 0, 0, m_Program);

        for (uint32_t compressed = 0; compressed < 2; ++compressed)
        {
            dmGraphics::TextureCreationParams creation_params;
            creation_params.m_Type = dmGraphics::TEXTURE_TYPE_CUBE_MAP;
            creation_params.m_Width = 4;
            creation_params.m_Height = 4;
            creation_params.m_MipMapCount = 3;
            dmGraphics::HTexture texture = dmGraphics::NewTexture(context, creation_params);

            for (uint32_t subupdate = 0; subupdate < 2; ++subupdate)
            {
                for (uint32_t mip = 0; mip < 3; ++mip)
                {
                    dmGraphics::TextureParams params;
                    params.m_Width = 4 >> mip;
                    params.m_Height = 4 >> mip;
                    params.m_MipMap = mip;
                    params.m_LayerCount = 6;
                    params.m_Format = compressed ? dmGraphics::TEXTURE_FORMAT_RGB_BC1 : dmGraphics::TEXTURE_FORMAT_RGBA;
                    params.m_DataSize = compressed ? 8 : params.m_Width * params.m_Height * 4;
                    params.m_MinFilter = dmGraphics::TEXTURE_FILTER_NEAREST_MIPMAP_NEAREST;
                    params.m_MagFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
                    params.m_SubUpdate = subupdate;
                    uint8_t data[6 * 4 * 4 * 4] = {};
                    for (uint32_t face = 0; face < 6; ++face)
                    {
                        const uint8_t* color = colors[(face + mip + subupdate) % 6];
                        uint8_t* face_data = data + face * params.m_DataSize;
                        if (compressed)
                        {
                            // One BC1 block: RGB565 endpoint 0, all pixel indices 0.
                            uint16_t rgb565 = ((color[0] >> 3) << 11) | ((color[1] >> 2) << 5) | (color[2] >> 3);
                            face_data[0] = rgb565 & 0xff;
                            face_data[1] = rgb565 >> 8;
                        }
                        else
                        {
                            for (uint32_t pixel = 0; pixel < params.m_Width * params.m_Height; ++pixel)
                            {
                                memcpy(face_data + pixel * 4, color, 4);
                            }
                        }
                    }
                    params.m_Data = data;
                    dmGraphics::SetTexture(context, texture, params);
                }

                dmGraphics::EnableTexture(context, 0, 0, texture);
                for (uint32_t mip = 0; mip < 3; ++mip)
                {
                    for (uint32_t face = 0; face < 6; ++face)
                    {
                        dmVMath::Vector4 sample_params(directions[face][0], directions[face][1], directions[face][2], (float) mip);
                        dmGraphics::SetConstantV4(context, &sample_params, 1, m_SampleParams);
                        dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
                        uint8_t pixel[4] = {};
                        dmGraphics::ReadPixels(context, 0, 0, 1, 1, pixel, sizeof(pixel));
                        const uint8_t* expected = colors[(face + mip + subupdate) % 6];
                        // OpenGL ReadPixels returns BGRA.
                        if (pixel[0] != expected[2] || pixel[1] != expected[1] || pixel[2] != expected[0] || pixel[3] != expected[3])
                        {
                            dmLogError("Cubemap face %u, mip %u, compressed %u, subupdate %u: expected RGBA %u,%u,%u,%u, got %u,%u,%u,%u",
                                face, mip, compressed, subupdate, expected[0], expected[1], expected[2], expected[3], pixel[2], pixel[1], pixel[0], pixel[3]);
                            engine->m_Failed = true;
                        }
                    }
                }
                dmGraphics::DisableTexture(context, 0, texture);
            }
            dmGraphics::DeleteTexture(context, texture);
        }
        dmGraphics::DisableVertexDeclaration(context, m_VertexDeclaration);
        dmGraphics::DisableVertexBuffer(context, m_VertexBuffer);
        dmGraphics::DisableProgram(context);
        dmGraphics::SetRenderTarget(context, 0, dmGraphics::RenderTargetBindingParams());
        engine->m_Running = 0;
    }

    void OnGraphicsClosing(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        if (m_RenderTarget)
        {
            dmGraphics::DeleteRenderTarget(context, m_RenderTarget);
        }
        if (m_VertexDeclaration)
        {
            dmGraphics::DeleteVertexDeclaration(m_VertexDeclaration);
        }
        if (m_VertexBuffer)
        {
            dmGraphics::DeleteVertexBuffer(m_VertexBuffer);
        }
        if (m_Program)
        {
            dmGraphics::DeleteProgram(context, m_Program);
        }
    }
};

struct MslArgumentBuffersTest : ITest
{
    dmGraphics::HProgram           m_Program;
    dmGraphics::HUniformLocation   m_UniformLoc;
    dmGraphics::HVertexDeclaration m_VertexDeclaration;
    dmGraphics::HVertexBuffer      m_VertexBuffer;

    void Initialize(EngineCtx* engine) override
    {
        dmGraphics::ShaderDesc shader_desc = {};

        assert(dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_METAL);

        char* vs_buffer = (char*) malloc(sizeof(graphics_assets::msl_vertex_program));
        char* fs_buffer = (char*) malloc(sizeof(graphics_assets::msl_fragment_program));

        memcpy(vs_buffer, graphics_assets::msl_vertex_program, sizeof(graphics_assets::msl_vertex_program));
        memcpy(fs_buffer, graphics_assets::msl_fragment_program, sizeof(graphics_assets::msl_fragment_program));

        vs_buffer[sizeof(graphics_assets::msl_vertex_program) - 1] = '\0';
        fs_buffer[sizeof(graphics_assets::msl_fragment_program) - 1] = '\0';

        AddShaderWithType(&shader_desc, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_MSL_22, (uint8_t*) vs_buffer, sizeof(graphics_assets::msl_vertex_program));
        AddShaderWithType(&shader_desc, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_MSL_22, (uint8_t*) fs_buffer, sizeof(graphics_assets::msl_fragment_program));

        dmGraphics::ShaderDesc::ResourceTypeInfo* type_info = AddShaderType(&shader_desc, "sprite_140_vs");
        AddShaderTypeMember(&shader_desc, type_info, "view_proj", dmGraphics::ShaderDesc::ShaderDataType::SHADER_TYPE_MAT4, 0, 1);
        AddShaderResourceUniformBuffer(&shader_desc, "sprite_140_vs", 0, 0, 0, sizeof(dmVMath::Matrix4));
        AddShaderResource(&shader_desc, "position", dmGraphics::ShaderDesc::ShaderDataType::SHADER_TYPE_VEC2, 0, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);

        char error_buffer[1024] = {};

        m_Program = dmGraphics::NewProgram(engine->m_GraphicsContext, &shader_desc, error_buffer, sizeof(error_buffer));

        DeleteShaderDesc(&shader_desc);

        m_UniformLoc = GetUniformLocation(m_Program, "view_proj");

        const float vertex_data_no_index[] = {
            -0.5f, -0.5f, 0.0f, 1.0f,
             0.5f, -0.5f, 0.0f, 1.0f,
            -0.5f,  0.5f, 0.0f, 1.0f,
             0.5f, -0.5f, 0.0f, 1.0f,
             0.5f,  0.5f, 0.0f, 1.0f,
            -0.5f,  0.5f, 0.0f, 1.0f,
        };

        m_VertexBuffer = dmGraphics::NewVertexBuffer(engine->m_GraphicsContext, sizeof(vertex_data_no_index), (void*) vertex_data_no_index, dmGraphics::BUFFER_USAGE_STATIC_DRAW);

        dmGraphics::HVertexStreamDeclaration stream_declaration = dmGraphics::NewVertexStreamDeclaration(engine->m_GraphicsContext);
        dmGraphics::AddVertexStream(stream_declaration, "position", 4, dmGraphics::TYPE_FLOAT, false);
        m_VertexDeclaration = dmGraphics::NewVertexDeclaration(engine->m_GraphicsContext, stream_declaration);
    }

    void Execute(EngineCtx* engine) override
    {
        dmGraphics::EnableProgram(engine->m_GraphicsContext, m_Program);
        dmGraphics::EnableVertexBuffer(engine->m_GraphicsContext, m_VertexBuffer, 0);
        dmGraphics::EnableVertexDeclaration(engine->m_GraphicsContext, m_VertexDeclaration, 0, 0, m_Program);

        dmVMath::Matrix4 identity = dmVMath::Matrix4::identity();
        dmGraphics::SetConstantM4(engine->m_GraphicsContext, (dmVMath::Vector4*) &identity, 1, m_UniformLoc);

        dmGraphics::Draw(engine->m_GraphicsContext, dmGraphics::PRIMITIVE_TRIANGLES, 0, 6, 1);
    }
};

struct DrawTriangleTest : ITest
{
    dmGraphics::HProgram           m_Program;
    dmGraphics::HVertexDeclaration m_VertexDeclaration;
    dmGraphics::HVertexBuffer      m_VertexBuffer;

    void Initialize(EngineCtx* engine) override
    {
        const float vertex_data_no_index[] = {
            // Position            // UV Coordinates
            -0.5f, -0.5f,          0.0f, 0.0f,    // Bottom-left
            0.5f, -0.5f,          1.0f, 0.0f,    // Bottom-right
            -0.5f,  0.5f,          0.0f, 1.0f,    // Top-left

             0.5f, -0.5f,          1.0f, 0.0f,    // Bottom-right
             0.5f,  0.5f,          1.0f, 1.0f,    // Top-right
            -0.5f,  0.5f,          0.0f, 1.0f,    // Top-left
        };

        m_VertexBuffer = dmGraphics::NewVertexBuffer(engine->m_GraphicsContext, sizeof(vertex_data_no_index), (void*) vertex_data_no_index, dmGraphics::BUFFER_USAGE_STATIC_DRAW);

        dmGraphics::HVertexStreamDeclaration stream_declaration = dmGraphics::NewVertexStreamDeclaration(engine->m_GraphicsContext);
        dmGraphics::AddVertexStream(stream_declaration, "pos", 2, dmGraphics::TYPE_FLOAT, false);
        dmGraphics::AddVertexStream(stream_declaration, "texcoord", 2, dmGraphics::TYPE_FLOAT, false);
        m_VertexDeclaration = dmGraphics::NewVertexDeclaration(engine->m_GraphicsContext, stream_declaration);

        dmGraphics::ShaderDesc shader_desc = {};

    #if defined(DM_TEST_APP_GRAPHICS_HAS_VENDOR_ASSETS)
        AddShader(&shader_desc, dmGraphics::ShaderDesc::LANGUAGE_HLSL_60, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, (uint8_t*) graphics_assets::vendor_vertex_program, sizeof(graphics_assets::vendor_vertex_program));
        AddShader(&shader_desc, dmGraphics::ShaderDesc::LANGUAGE_HLSL_60, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, (uint8_t*) graphics_assets::vendor_fragment_program, sizeof(graphics_assets::vendor_fragment_program));
    #else
        assert(0); // TODO
    #endif

        AddShaderResource(&shader_desc, "pos", dmGraphics::ShaderDesc::ShaderDataType::SHADER_TYPE_VEC2, 0, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);
        AddShaderResource(&shader_desc, "texcoord", dmGraphics::ShaderDesc::ShaderDataType::SHADER_TYPE_VEC2, 1, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);
        // TODO: Test resources
        // AddShaderResource(&shader_desc, "Test", dmGraphics::ShaderDesc::SHADER_TYPE_UNIFORM_BUFFER, 0, 1, BINDING_TYPE_UNIFORM_BUFFER, 0);

        m_Program = dmGraphics::NewProgram(engine->m_GraphicsContext, &shader_desc, 0, 0);
        if (!m_Program)
        {
            dmLogError("Failed to create draw triangle test program");
            engine->m_Failed = true;
        }

        DeleteShaderDesc(&shader_desc);
    }

    void Execute(EngineCtx* engine) override
    {
        static uint8_t color_r = 0;
        static uint8_t color_g = 80;
        static uint8_t color_b = 140;
        static uint8_t color_a = 255;

        dmGraphics::Clear(engine->m_GraphicsContext, dmGraphics::BUFFER_TYPE_COLOR0_BIT,
                                    (float) color_r,
                                    (float) color_g,
                                    (float) color_b,
                                    (float) color_a,
                                    1.0f, 0);

        uint32_t w = dmGraphics::GetWindowWidth(engine->m_GraphicsContext);
        uint32_t h = dmGraphics::GetWindowHeight(engine->m_GraphicsContext);

        dmGraphics::SetViewport(engine->m_GraphicsContext, 0, 0, w, h);

        dmGraphics::EnableProgram(engine->m_GraphicsContext, m_Program);
        dmGraphics::EnableVertexBuffer(engine->m_GraphicsContext, m_VertexBuffer, 0);
        dmGraphics::EnableVertexDeclaration(engine->m_GraphicsContext, m_VertexDeclaration, 0, 0, m_Program);

        // TODO: Bind resources here

        dmGraphics::Draw(engine->m_GraphicsContext, dmGraphics::PRIMITIVE_TRIANGLES, 0, 6, 1);
    }
};

// Verify equal-sized vertex/index replacements preserve earlier recorded draws,
// guarding against shared Metal buffer overwrites when text buffers are reused (#13474).
// Pre-frame updates exercise retirement while earlier frames may still be in flight.
struct BufferReplacementTest : ITest
{
    dmGraphics::HProgram           m_Program;
    dmGraphics::HVertexDeclaration m_VertexDeclaration;
    dmGraphics::HVertexBuffer      m_VertexBuffer;
    dmGraphics::HVertexBuffer      m_IndexedVertexBuffer;
    dmGraphics::HIndexBuffer       m_IndexBuffer;
    uint32_t                       m_FrameIndex;

    BufferReplacementTest()
    : m_Program(0), m_VertexDeclaration(0), m_VertexBuffer(0), m_IndexedVertexBuffer(0), m_IndexBuffer(0), m_FrameIndex(0)
    {
    }

    void Initialize(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        dmGraphics::AdapterFamily family = dmGraphics::GetInstalledAdapterFamily();

        if (family != dmGraphics::ADAPTER_FAMILY_METAL && family != dmGraphics::ADAPTER_FAMILY_OPENGL)
        {
            dmLogError("Buffer replacement test requires the Metal or OpenGL adapter");
            engine->m_Failed = true;
            return;
        }

        dmGraphics::ShaderDesc desc = {};
        if (family == dmGraphics::ADAPTER_FAMILY_METAL)
        {
            AddShaderWithType(&desc, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_MSL_22,
                (uint8_t*) graphics_assets::msl_vertex_program_buffer_replacement, sizeof(graphics_assets::msl_vertex_program_buffer_replacement));
            AddShaderWithType(&desc, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_MSL_22,
                (uint8_t*) graphics_assets::msl_fragment_program_buffer_replacement, sizeof(graphics_assets::msl_fragment_program_buffer_replacement));
        }
        else
        {
            AddShaderWithType(&desc, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330,
                (uint8_t*) graphics_assets::glsl_vertex_program_buffer_replacement, sizeof(graphics_assets::glsl_vertex_program_buffer_replacement));
            AddShaderWithType(&desc, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330,
                (uint8_t*) graphics_assets::glsl_fragment_program_buffer_replacement, sizeof(graphics_assets::glsl_fragment_program_buffer_replacement));
        }
        AddShaderResource(&desc, "pos", dmGraphics::ShaderDesc::SHADER_TYPE_VEC2, 0, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);
        char error_buffer[1024] = {};
        m_Program = dmGraphics::NewProgram(context, &desc, error_buffer, sizeof(error_buffer));
        DeleteShaderDesc(&desc);
        if (!m_Program)
        {
            dmLogError("Buffer replacement test program creation failed: %s", error_buffer);
            engine->m_Failed = true;
            return;
        }

        // The first triangle covers the viewport; the second lies outside it.
        const float vertices[] = { -1, -1, 3, -1, -1, 3, 7, -1, 11, -1, 7, 3 };
        const uint16_t indices[] = { 0, 1, 2 };
        m_VertexBuffer = dmGraphics::NewVertexBuffer(context, sizeof(vertices) / 2, vertices, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
        m_IndexedVertexBuffer = dmGraphics::NewVertexBuffer(context, sizeof(vertices), vertices, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
        m_IndexBuffer = dmGraphics::NewIndexBuffer(context, sizeof(indices), indices, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
        dmGraphics::HVertexStreamDeclaration streams = dmGraphics::NewVertexStreamDeclaration(context);
        dmGraphics::AddVertexStream(streams, "pos", 2, dmGraphics::TYPE_FLOAT, false);
        m_VertexDeclaration = dmGraphics::NewVertexDeclaration(context, streams);
        dmGraphics::DeleteVertexStreamDeclaration(streams);
    }

    void BeforeFrame(EngineCtx* engine) override
    {
        // Match mesh updates in dmGameObject::Update, before BeginFrame waits.
        // Multiple replacements also exercise growth of the retirement queue.
        const float vertices[] = { -1, -1, 3, -1, -1, 3 };
        const uint16_t indices[] = { 0, 1, 2 };
        for (uint32_t i = 0; i < 16; ++i)
        {
            dmGraphics::SetVertexBufferData(m_VertexBuffer, sizeof(vertices), vertices, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
            dmGraphics::SetIndexBufferData(m_IndexBuffer, sizeof(indices), indices, dmGraphics::BUFFER_USAGE_STREAM_DRAW);
        }
    }

    void Execute(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        const float vertices[][6] = { { -1, -1, 3, -1, -1, 3 }, { 7, -1, 11, -1, 7, 3 } };
        const uint16_t indices[][3] = { { 0, 1, 2 }, { 3, 4, 5 } };
        const uint32_t cell_width = dmGraphics::GetWindowWidth(context) / 4;
        dmGraphics::Clear(context, dmGraphics::BUFFER_TYPE_COLOR0_BIT, 0, 0, 0, 255, 1.0f, 0);
        dmGraphics::DisableState(context, dmGraphics::STATE_DEPTH_TEST);
        dmGraphics::DisableState(context, dmGraphics::STATE_CULL_FACE);
        dmGraphics::EnableProgram(context, m_Program);

        for (uint32_t cell = 0; cell < 4; ++cell)
        {
            const uint32_t data_index = (cell + m_FrameIndex) % 2;
            dmGraphics::HVertexBuffer vertex_buffer = cell < 2 ? m_VertexBuffer : m_IndexedVertexBuffer;
            if (cell < 2)
            {
                dmGraphics::SetVertexBufferData(m_VertexBuffer, sizeof(vertices[0]), vertices[data_index], dmGraphics::BUFFER_USAGE_STREAM_DRAW);
            }
            else
            {
                dmGraphics::SetIndexBufferData(m_IndexBuffer, sizeof(indices[0]), indices[data_index], dmGraphics::BUFFER_USAGE_STREAM_DRAW);
            }

            dmGraphics::SetViewport(context, cell * cell_width, 0, cell_width, dmGraphics::GetWindowHeight(context));
            dmGraphics::EnableVertexBuffer(context, vertex_buffer, 0);
            dmGraphics::EnableVertexDeclaration(context, m_VertexDeclaration, 0, 0, m_Program);
            if (cell < 2)
            {
                dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
            }
            else
            {
                dmGraphics::DrawElements(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, dmGraphics::TYPE_UNSIGNED_SHORT, m_IndexBuffer, 1);
            }
        }
        dmGraphics::DisableVertexDeclaration(context, m_VertexDeclaration);
        dmGraphics::DisableVertexBuffer(context, m_IndexedVertexBuffer);
        dmGraphics::DisableProgram(context);
        // Keep the first four submissions free of synchronous readback.
        if (m_FrameIndex >= 4)
        {
            CheckPixels(engine);
        }
    }

    void AfterFlip(EngineCtx* engine) override
    {
        ++m_FrameIndex;
        if (engine->m_Failed || m_FrameIndex == 7)
        {
            if (!engine->m_Failed)
            {
                dmLogInfo("Buffer replacements: vertex and index draws preserved across %u frames", m_FrameIndex);
            }
            engine->m_Running = 0;
        }
    }

    void CheckPixels(EngineCtx* engine)
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        const uint32_t cell_width = dmGraphics::GetWindowWidth(context) / 4;
        for (uint32_t cell = 0; cell < 4; ++cell)
        {
            uint8_t pixel[4] = {};
            dmGraphics::ReadPixels(context, cell * cell_width + cell_width / 2, dmGraphics::GetWindowHeight(context) / 2, 1, 1, pixel, sizeof(pixel));
            const uint8_t expected = (cell + m_FrameIndex) % 2 ? 0 : 255;
            if (pixel[0] != expected || pixel[1] != expected || pixel[2] != expected || pixel[3] != 255)
            {
                dmLogError("Buffer replacement frame %u, %s cell %u: expected %u,%u,%u,255, got %u,%u,%u,%u",
                    m_FrameIndex, cell < 2 ? "vertex" : "index", cell, expected, expected, expected, pixel[0], pixel[1], pixel[2], pixel[3]);
                engine->m_Failed = true;
            }
        }
    }

    void OnGraphicsClosing(EngineCtx* engine) override
    {
        if (m_VertexDeclaration)
        {
            dmGraphics::DeleteVertexDeclaration(m_VertexDeclaration);
        }
        if (m_VertexBuffer)
        {
            dmGraphics::DeleteVertexBuffer(m_VertexBuffer);
        }
        if (m_IndexedVertexBuffer)
        {
            dmGraphics::DeleteVertexBuffer(m_IndexedVertexBuffer);
        }
        if (m_IndexBuffer)
        {
            dmGraphics::DeleteIndexBuffer(m_IndexBuffer);
        }
        if (m_Program)
        {
            dmGraphics::DeleteProgram(engine->m_GraphicsContext, m_Program);
        }
    }
};

#if defined(__EMSCRIPTEN__) && defined(DM_TEST_APP_GRAPHICS_HAS_OPENGL)
// WebGL 2 must read COLOR0 and preserve the caller's read buffer and separate framebuffer bindings.
struct WebGLReadBufferTest : ITest
{
    void Execute(EngineCtx* engine) override
    {
        using namespace dmGraphics;
        engine->m_Running = 0;
        HContext context = engine->m_GraphicsContext;
        uint16_t major, minor;
        GetAdapterVersion(context, major, minor);
        ASSERT_GE(major, 3);

        RenderTargetCreationParams params;
        for (uint32_t i = 0; i < 2; ++i)
        {
            params.m_ColorBufferCreationParams[i].m_Width = params.m_ColorBufferParams[i].m_Width = 8;
            params.m_ColorBufferCreationParams[i].m_Height = params.m_ColorBufferParams[i].m_Height = 8;
            params.m_ColorBufferParams[i].m_Format = TEXTURE_FORMAT_RGBA;
            params.m_ColorBufferStoreOps[i] = ATTACHMENT_OP_STORE;
        }

        HRenderTarget target = NewRenderTarget(context, BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_COLOR1_BIT, params);
        ASSERT_NE((HRenderTarget) 0, target);
        SetRenderTarget(context, target, RenderTargetBindingParams());
        Clear(context, BUFFER_TYPE_COLOR0_BIT, 255, 0, 0, 255, 1.0f, 0);
        const GLfloat green[] = { 0, 1, 0, 1 };
        glClearBufferfv(GL_COLOR, 1, green);
        glReadBuffer(GL_COLOR_ATTACHMENT1);
        GLint framebuffer;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &framebuffer);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        // Both CPU reads must temporarily unbind a native pixel pack buffer.
        GLuint pack_buffer;
        glGenBuffers(1, &pack_buffer);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pack_buffer);
        ASSERT_EQ((GLenum) GL_NO_ERROR, glGetError());

        ReadbackParams sample = { 0, 0, 1, 1 };
        uint8_t pixel[4] = {};
        const ReadbackResult result = GetRenderTargetPixels(context, target, sample, pixel, sizeof(pixel));
        uint8_t legacy[4] = {};
        ReadPixels(context, 0, 0, 1, 1, legacy, sizeof(legacy));
        GLint read, draw, attachment, restored_pack_buffer;
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &restored_pack_buffer);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glDeleteBuffers(1, &pack_buffer);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
        glGetIntegerv(GL_READ_BUFFER, &attachment);

        // Also read the window with the offscreen framebuffer still selected for reading.
        SetRenderTarget(context, 0, RenderTargetBindingParams());
        Clear(context, BUFFER_TYPE_COLOR0_BIT, 29, 66, 131, 255, 1, 0);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
        uint8_t window[4] = {};
        ReadPixels(context, 0, 0, 1, 1, window, sizeof(window));
        GLint window_read, window_draw;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &window_read);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &window_draw);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        DeleteRenderTarget(context, target);

        ASSERT_EQ(READBACK_RESULT_OK, result);
        ASSERT_EQ(255, pixel[2]);
        ASSERT_EQ(0, pixel[1]);
        ASSERT_EQ(0, read);
        ASSERT_EQ(framebuffer, draw);
        ASSERT_EQ(GL_COLOR_ATTACHMENT1, attachment);
        ASSERT_EQ(pack_buffer, (GLuint) restored_pack_buffer);
        ASSERT_EQ(0, memcmp(pixel, legacy, sizeof(pixel)));
        ASSERT_EQ(131, window[0]);
        ASSERT_EQ(66, window[1]);
        ASSERT_EQ(29, window[2]);
        ASSERT_EQ(framebuffer, window_read);
        ASSERT_EQ(0, window_draw);
    }

};
#endif

struct ReadPixelsTest : ITest
{
    uint8_t m_Buffer[512 * 512 * 4];
    bool m_DidRead;

    void Initialize(EngineCtx* engine) override
    {
        m_DidRead = false;
        memset(m_Buffer, 0, sizeof(m_Buffer));
    }

    void Execute(EngineCtx* engine) override
    {
        static uint8_t color_r = 0;
        static uint8_t color_g = 80;
        static uint8_t color_b = 140;
        static uint8_t color_a = 255;

        dmGraphics::Clear(engine->m_GraphicsContext, dmGraphics::BUFFER_TYPE_COLOR0_BIT,
                                    (float) color_r,
                                    (float) color_g,
                                    (float) color_b,
                                    (float) color_a,
                                    1.0f, 0);

        int32_t x = 0, y = 0;
        uint32_t w = 0, h = 0;
        dmGraphics::GetViewport(engine->m_GraphicsContext, &x, &y, &w, &h);
        dmGraphics::ReadPixels(engine->m_GraphicsContext, x, y, w, h, m_Buffer, 512 * 512 * 4);
        dmLogInfo("%d, %d, %d, %d", m_Buffer[0], m_Buffer[1], m_Buffer[2], m_Buffer[3]);
    }
};

struct AsyncTextureUploadTest : ITest
{
    struct Texture
    {
        dmGraphics::HTexture m_Texture;
        dmGraphics::TextureParams m_Params;
    };

    dmArray<Texture> m_Textures;

    Texture NewTexture(dmGraphics::HContext context)
    {
        dmGraphics::TextureCreationParams creation_params;
        dmGraphics::TextureParams params;

        const uint32_t WIDTH = 128;
        const uint32_t HEIGHT = 128;

        creation_params.m_Width = WIDTH;
        creation_params.m_Height = HEIGHT;
        creation_params.m_OriginalWidth = WIDTH;
        creation_params.m_OriginalHeight = HEIGHT;

        params.m_DataSize = WIDTH * HEIGHT;
        params.m_Data = new char[params.m_DataSize];
        params.m_Width = WIDTH;
        params.m_Height = HEIGHT;
        params.m_Format = dmGraphics::TEXTURE_FORMAT_LUMINANCE;

        Texture texture = {};
        texture.m_Texture = dmGraphics::NewTexture(context, creation_params);
        texture.m_Params = params;

        return texture;
    }

    void CheckTexture(dmGraphics::HContext context, dmGraphics::HTexture texture)
    {
        dmGraphics::SetTextureParams(context, texture, dmGraphics::TEXTURE_FILTER_NEAREST, dmGraphics::TEXTURE_FILTER_NEAREST, dmGraphics::TEXTURE_WRAP_REPEAT, dmGraphics::TEXTURE_WRAP_REPEAT, 0.0f);
        dmGraphics::GetTextureResourceSize(context, texture);
        dmGraphics::GetTextureWidth(context, texture);
        dmGraphics::GetTextureHeight(context, texture);
        dmGraphics::GetTextureDepth(context, texture);
        dmGraphics::GetOriginalTextureWidth(context, texture);
        dmGraphics::GetOriginalTextureHeight(context, texture);
        dmGraphics::GetTextureMipmapCount(context, texture);
        dmGraphics::GetTextureType(context, texture);
        dmGraphics::GetNumTextureHandles(context, texture);
        dmGraphics::GetTextureUsageHintFlags(context, texture);

        dmGraphics::EnableTexture(context, 0, 0, texture);
        dmGraphics::DisableTexture(context, 0, texture);
    }

    void CreateTextures(EngineCtx* engine)
    {
        const uint32_t TEXTURE_COUNT = 512;
        m_Textures.SetCapacity(TEXTURE_COUNT);

        for (int i = 0; i < TEXTURE_COUNT; ++i)
        {
            if (!m_Textures.Full())
            {
                Texture t = NewTexture(engine->m_GraphicsContext);
                m_Textures.Push(t);

                Texture& back = m_Textures.Back();

                dmGraphics::SetTextureAsync(engine->m_GraphicsContext, back.m_Texture, t.m_Params, 0, 0);

                CheckTexture(engine->m_GraphicsContext, back.m_Texture);

                // Immediately delete, so we simulate putting them on a post-delete-queue
                dmGraphics::DeleteTexture(engine->m_GraphicsContext, back.m_Texture);
            }
        }
    }

    void Initialize(EngineCtx* engine) override
    {
        CreateTextures(engine);
    }

    void Execute(EngineCtx* engine) override
    {
        for (int i = 0; i < m_Textures.Size(); ++i)
        {
            if (!dmGraphics::IsAssetHandleValid(engine->m_GraphicsContext, m_Textures[i].m_Texture))
            {
                // Texture deleted
                free((void*)m_Textures[i].m_Params.m_Data);
                m_Textures.EraseSwap(i);
            }
            else
            {
                CheckTexture(engine->m_GraphicsContext, m_Textures[i].m_Texture);
            }
        }

        CreateTextures(engine);
    }
};

// Regression test for https://github.com/defold/defold/issues/12878.
//
// Verifies that the backend waits for in-flight async texture uploads before
// destroying its device resources. The worker is deliberately delayed until
// graphics shutdown begins; without the shutdown barrier, the queued upload
// resumes after device destruction. The original Vulkan report reaches
// vkWaitForFences, while this deterministic test may fail at an earlier backend
// call due to the same context/device lifetime race.
struct AsyncTextureUploadShutdownTest : ITest
{
    int32_atomic_t             m_BlockWorker;
    int32_atomic_t             m_WorkerStarted;
    int32_atomic_t             m_WorkerReleased;
    int32_atomic_t             m_WorkerDrained;
    int32_atomic_t             m_UploadCallbackCalled;
    dmGraphics::HTexture       m_Texture;
    dmGraphics::TextureParams  m_TextureParams;
    bool                       m_TestMetalCompletionLifetime;

    AsyncTextureUploadShutdownTest()
    : m_Texture(0)
    {
        dmAtomicStore32(&m_BlockWorker, 1);
        dmAtomicStore32(&m_WorkerStarted, 0);
        dmAtomicStore32(&m_WorkerReleased, 0);
        dmAtomicStore32(&m_WorkerDrained, 0);
        dmAtomicStore32(&m_UploadCallbackCalled, 0);
        m_TestMetalCompletionLifetime = false;
    }

    static int BlockWorker(HJobContext, HJob, void*, void* data)
    {
        AsyncTextureUploadShutdownTest* test = (AsyncTextureUploadShutdownTest*) data;
        dmAtomicStore32(&test->m_WorkerStarted, 1);
        while (dmAtomicGet32(&test->m_BlockWorker))
        {
            dmTime::Sleep(100);
        }
        dmAtomicStore32(&test->m_WorkerReleased, 1);

        // Give the main thread enough time to destroy the Vulkan device. A
        // correct CloseWindow implementation will wait for this job and the
        // queued upload instead.
        dmTime::Sleep(1000 * 1000);
        return 0;
    }

    static int MarkWorkerDrained(HJobContext, HJob, void*, void* data)
    {
        AsyncTextureUploadShutdownTest* test = (AsyncTextureUploadShutdownTest*) data;
        dmAtomicStore32(&test->m_WorkerDrained, 1);
        return 0;
    }

    static void PushJob(HJobContext job_context, FJobProcess process, void* data)
    {
        Job job = {};
        job.m_Process = process;
        job.m_Data = data;
        HJob hjob = JobSystemCreateJob(job_context, &job);
        JobSystemPushJob(job_context, hjob);
    }

    static void UploadComplete(dmGraphics::HTexture, void* user_data)
    {
        AsyncTextureUploadShutdownTest* test = (AsyncTextureUploadShutdownTest*) user_data;
        dmAtomicIncrement32(&test->m_UploadCallbackCalled);
    }

    static bool WaitForAtomic(int32_atomic_t* value, int32_t expected, uint64_t timeout_us)
    {
        uint64_t timeout = dmTime::GetMonotonicTime() + timeout_us;
        while (dmAtomicGet32(value) != expected && dmTime::GetMonotonicTime() < timeout)
        {
            dmTime::Sleep(100);
        }
        return dmAtomicGet32(value) == expected;
    }

    void Initialize(EngineCtx* engine) override
    {
        m_TestMetalCompletionLifetime = dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_METAL;
        PushJob(engine->m_JobContext, BlockWorker, this);
        if (!WaitForAtomic(&m_WorkerStarted, 1, 5 * 1000 * 1000))
        {
            dmLogError("Issue #12878 reproducer: worker did not start");
            engine->m_Failed = true;
            engine->m_Running = 0;
            return;
        }

        const uint32_t width = 128;
        const uint32_t height = 128;

        dmGraphics::TextureCreationParams creation_params;
        creation_params.m_Width = width;
        creation_params.m_Height = height;
        creation_params.m_OriginalWidth = width;
        creation_params.m_OriginalHeight = height;

        m_TextureParams.m_DataSize = width * height * 4;
        m_TextureParams.m_Data = new uint8_t[m_TextureParams.m_DataSize];
        m_TextureParams.m_Width = width;
        m_TextureParams.m_Height = height;
        m_TextureParams.m_Format = dmGraphics::TEXTURE_FORMAT_RGBA;

        m_Texture = dmGraphics::NewTexture(engine->m_GraphicsContext, creation_params);
        dmGraphics::SetTextureAsync(engine->m_GraphicsContext, m_Texture, m_TextureParams,
            m_TestMetalCompletionLifetime ? UploadComplete : 0,
            m_TestMetalCompletionLifetime ? this : 0);

        if (!m_TestMetalCompletionLifetime)
        {
            // This sentinel can only run after the async texture job has returned.
            PushJob(engine->m_JobContext, MarkWorkerDrained, this);
        }
    }

    void OnGraphicsClosing(EngineCtx* engine) override
    {
        dmLogInfo("Issue #12878 reproducer: releasing worker before graphics teardown");
        dmAtomicStore32(&m_BlockWorker, 0);

        if (!WaitForAtomic(&m_WorkerReleased, 1, 5 * 1000 * 1000))
        {
            dmLogError("Issue #12878 reproducer: worker was not released");
            engine->m_Failed = true;
        }
    }

    void OnGraphicsClosed(EngineCtx* engine) override
    {
        dmLogInfo("Issue #12878 reproducer: graphics device destroyed; verifying async texture work drained");
        bool drained = m_TestMetalCompletionLifetime
            ? dmAtomicGet32(&m_UploadCallbackCalled) == 1
            : dmAtomicGet32(&m_WorkerDrained) != 0;
        if (drained)
        {
            delete[] (const uint8_t*) m_TextureParams.m_Data;
            m_TextureParams.m_Data = 0;
        }
        else
        {
            dmLogError("Issue #12878 reproducer: worker did not drain");
            engine->m_Failed = true;
        }
    }

    void OnGraphicsDeleted(EngineCtx* engine) override
    {
        if (m_TestMetalCompletionLifetime)
        {
            // No Metal completion callback may remain queued with a pointer to
            // the deleted graphics context.
            JobSystemUpdate(engine->m_JobContext, 0);
            if (dmAtomicGet32(&m_UploadCallbackCalled) != 1)
            {
                dmLogError("Issue #12878 reproducer: upload callback ran after graphics deletion");
                engine->m_Failed = true;
            }
        }
    }
};

// Regression/stress test for:
// https://github.com/defold/defold/issues/12898
// https://github.com/defold/defold/issues/12902
//
// Keeps the Vulkan upload worker busy while the main thread continuously
// submits and presents frames. Both paths currently use the same VkQueue, so
// this test exercises the missing external queue synchronization reported as
// either a driver crash in AsyncProcessCallback or a GPU fence that never
// signals. Run with the Vulkan validation layers enabled to also catch Vulkan
// thread-safety violations on platforms where the driver tolerates the race.
struct AsyncTextureUploadQueueTest : ITest
{
    struct UploadSlot
    {
        AsyncTextureUploadQueueTest* m_Test;
        dmGraphics::HTexture         m_Texture;
        bool                         m_Pending;
    };

    static const uint32_t TEXTURE_WIDTH            = 128;
    static const uint32_t TEXTURE_HEIGHT           = 128;
    static const uint32_t MAX_UPLOADS_IN_FLIGHT    = 128;
    static const uint32_t TARGET_UPLOAD_COUNT      = 512*5;
    static const uint32_t TEST_TIMEOUT_S           = 60*2;
    static const uint64_t TEST_TIMEOUT_US          = (uint64_t) TEST_TIMEOUT_S * 1000ULL * 1000ULL;
    static const uint64_t PROGRESS_LOG_INTERVAL_US = 1000ULL * 1000ULL;

    EngineCtx*                 m_Engine;
    dmArray<UploadSlot>        m_Uploads;
    dmGraphics::TextureParams  m_TextureParams;
    uint8_t*                   m_TextureData;
    uint32_t                   m_SubmittedCount;
    uint32_t                   m_CompletedCount;
    uint64_t                   m_StartTime;
    uint64_t                   m_LastProgressTime;
    bool                       m_CallbackFailed;

    AsyncTextureUploadQueueTest()
    : m_Engine(0)
    , m_TextureData(0)
    , m_SubmittedCount(0)
    , m_CompletedCount(0)
    , m_StartTime(0)
    , m_LastProgressTime(0)
    , m_CallbackFailed(false)
    {
    }

    static void UploadComplete(dmGraphics::HTexture texture, void* user_data)
    {
        UploadSlot* slot = (UploadSlot*) user_data;
        AsyncTextureUploadQueueTest* test = slot->m_Test;

        if (!slot->m_Pending || slot->m_Texture != texture)
        {
            dmLogError("Async texture queue test: unexpected upload callback");
            test->m_CallbackFailed = true;
            return;
        }

        slot->m_Pending = false;
        test->m_CompletedCount++;

        uint32_t status = dmGraphics::GetTextureStatusFlags(test->m_Engine->m_GraphicsContext, texture);
        if (status & dmGraphics::TEXTURE_STATUS_DATA_PENDING)
        {
            dmLogError("Async texture queue test: texture is still pending in its completion callback");
            test->m_CallbackFailed = true;
        }
    }

    void SubmitUploads()
    {
        for (uint32_t i = 0; i < m_Uploads.Size() && m_SubmittedCount < TARGET_UPLOAD_COUNT; ++i)
        {
            UploadSlot& slot = m_Uploads[i];
            if (slot.m_Pending)
            {
                continue;
            }

            slot.m_Pending = true;
            dmGraphics::SetTextureAsync(m_Engine->m_GraphicsContext, slot.m_Texture, m_TextureParams, UploadComplete, &slot);
            m_SubmittedCount++;
        }
    }

    void Initialize(EngineCtx* engine) override
    {
        m_Engine = engine;
        m_StartTime = dmTime::GetMonotonicTime();
        m_LastProgressTime = m_StartTime;

        dmLogInfo("Async texture queue test: %ux%u RGBA, %u in flight, %u total uploads, %u s timeout",
            TEXTURE_WIDTH, TEXTURE_HEIGHT, MAX_UPLOADS_IN_FLIGHT, TARGET_UPLOAD_COUNT, TEST_TIMEOUT_S);

        const uint32_t texture_data_size = TEXTURE_WIDTH * TEXTURE_HEIGHT * 4;
        m_TextureData = new uint8_t[texture_data_size];
        for (uint32_t i = 0; i < texture_data_size; ++i)
        {
            m_TextureData[i] = (uint8_t) i;
        }

        m_TextureParams.m_DataSize = texture_data_size;
        m_TextureParams.m_Data     = m_TextureData;
        m_TextureParams.m_Width    = (uint16_t) TEXTURE_WIDTH;
        m_TextureParams.m_Height   = (uint16_t) TEXTURE_HEIGHT;
        m_TextureParams.m_Format   = dmGraphics::TEXTURE_FORMAT_RGBA;

        m_Uploads.SetCapacity(MAX_UPLOADS_IN_FLIGHT);
        m_Uploads.SetSize(MAX_UPLOADS_IN_FLIGHT);

        dmGraphics::TextureCreationParams creation_params;
        creation_params.m_Width          = (uint16_t) TEXTURE_WIDTH;
        creation_params.m_Height         = (uint16_t) TEXTURE_HEIGHT;
        creation_params.m_OriginalWidth  = (uint16_t) TEXTURE_WIDTH;
        creation_params.m_OriginalHeight = (uint16_t) TEXTURE_HEIGHT;
        creation_params.m_MipMapCount    = 1;

        for (uint32_t i = 0; i < m_Uploads.Size(); ++i)
        {
            UploadSlot& slot = m_Uploads[i];
            slot.m_Test    = this;
            slot.m_Texture = dmGraphics::NewTexture(engine->m_GraphicsContext, creation_params);
            slot.m_Pending = false;
        }

        SubmitUploads();
        dmLogInfo("Async texture queue test: submitted %u initial uploads", m_SubmittedCount);
    }

    void Execute(EngineCtx* engine) override
    {
        dmGraphics::Clear(engine->m_GraphicsContext, dmGraphics::BUFFER_TYPE_COLOR0_BIT,
            26, 51, 77, 255, 1.0f, 0);

        if (m_CallbackFailed)
        {
            engine->m_Failed = true;
            engine->m_Running = 0;
            return;
        }

        SubmitUploads();

        uint64_t now = dmTime::GetMonotonicTime();
        if (now - m_LastProgressTime >= PROGRESS_LOG_INTERVAL_US)
        {
            uint32_t in_flight = m_SubmittedCount - m_CompletedCount;
            dmLogInfo("Async texture queue test: progress %u/%u completed, %u submitted, %u in flight, %u s elapsed",
                m_CompletedCount, TARGET_UPLOAD_COUNT, m_SubmittedCount, in_flight,
                (uint32_t) ((now - m_StartTime) / (1000ULL * 1000ULL)));
            m_LastProgressTime = now;
        }

        if (m_SubmittedCount == TARGET_UPLOAD_COUNT && m_CompletedCount == TARGET_UPLOAD_COUNT)
        {
            dmLogInfo("Async texture queue test: completed all %u uploads", m_CompletedCount);
            engine->m_Running = 0;
            return;
        }

        if (now - m_StartTime > TEST_TIMEOUT_US)
        {
            dmLogError("Async texture queue test timed out: submitted=%u completed=%u",
                m_SubmittedCount, m_CompletedCount);
            engine->m_Failed = true;
            engine->m_Running = 0;
        }
    }

    void OnGraphicsClosing(EngineCtx* engine) override
    {
        if (m_SubmittedCount == m_CompletedCount)
        {
            for (uint32_t i = 0; i < m_Uploads.Size(); ++i)
            {
                dmGraphics::DeleteTexture(engine->m_GraphicsContext, m_Uploads[i].m_Texture);
                m_Uploads[i].m_Texture = 0;
            }
        }
    }

    void OnGraphicsClosed(EngineCtx*) override
    {
        delete[] m_TextureData;
        m_TextureData = 0;
    }
};

struct ComputeTest : ITest
{
    dmGraphics::HProgram         m_Program;
    dmGraphics::HUniformLocation m_UniformLoc;

    struct buf
    {
        float color[4];
    };

    void Initialize(EngineCtx* engine) override
    {
        dmGraphics::ShaderDesc compute_desc = {};

        if (dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_OPENGL)
        {
            AddShaderWithType(&compute_desc, dmGraphics::ShaderDesc::SHADER_TYPE_COMPUTE, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM430, (uint8_t*) graphics_assets::glsl_compute_program, sizeof(graphics_assets::glsl_compute_program));
        }
        else
        {
            AddShaderWithType(&compute_desc, dmGraphics::ShaderDesc::SHADER_TYPE_COMPUTE, dmGraphics::ShaderDesc::LANGUAGE_SPIRV, (uint8_t*) graphics_assets::spirv_compute_program, sizeof(graphics_assets::spirv_compute_program));
        }

        dmGraphics::ShaderDesc::ResourceTypeInfo* type_info = AddShaderType(&compute_desc, "buf");
        AddShaderTypeMember(&compute_desc, type_info, "color", dmGraphics::ShaderDesc::ShaderDataType::SHADER_TYPE_VEC4, 0, 1);
        AddShaderResource(&compute_desc, "buf", 0, 0, 0, BINDING_TYPE_UNIFORM_BUFFER, dmGraphics::SHADER_STAGE_FLAG_COMPUTE);

        m_Program = dmGraphics::NewProgram(engine->m_GraphicsContext, &compute_desc, 0, 0);

        DeleteShaderDesc(&compute_desc);

        m_UniformLoc = GetUniformLocation(m_Program, "buf");
    }

    void Execute(EngineCtx* engine) override
    {
        dmVMath::Vector4 color(1.0f, 0.0f, 0.0f, 1.0f);

        dmGraphics::EnableProgram(engine->m_GraphicsContext, m_Program);
        dmGraphics::SetConstantV4(engine->m_GraphicsContext, &color, 1, m_UniformLoc);

        dmGraphics::DispatchCompute(engine->m_GraphicsContext, 1, 1, 1);
        dmGraphics::DisableProgram(engine->m_GraphicsContext);
    }
};

struct UniformBufferTest : ITest
{
    dmGraphics::HProgram           m_Program;
    dmGraphics::HVertexDeclaration m_VertexDeclaration;
    dmGraphics::HVertexBuffer      m_VertexBuffer;
    dmGraphics::HUniformBuffer     m_UBO;

    void Initialize(EngineCtx* engine) override
    {
        /*
        // GLSL code:
        struct LightColor
        {
            vec3  color;
            float intensity;
        };
        struct Light
        {
            vec3       position;
            LightColor light_color;
        };
        uniform LightData
        {
            Light lights[4];
            float light_count;
        };
        */
        dmGraphics::ShaderResourceMember light_color_members[2];

        // m_Color
        light_color_members[0].m_Name        = (char*)"color";
        light_color_members[0].m_NameHash    = dmHashString64("color");
        light_color_members[0].m_Type.m_ShaderType   = dmGraphics::ShaderDesc::SHADER_TYPE_VEC3;
        light_color_members[0].m_Type.m_UseTypeIndex = 0;
        light_color_members[0].m_ElementCount = 1;
        light_color_members[0].m_Offset       = 0;

        // m_Intensity
        light_color_members[1].m_Name        = (char*)"intensity";
        light_color_members[1].m_NameHash    = dmHashString64("intensity");
        light_color_members[1].m_Type.m_ShaderType   = dmGraphics::ShaderDesc::SHADER_TYPE_FLOAT;
        light_color_members[1].m_Type.m_UseTypeIndex = 0;
        light_color_members[1].m_ElementCount = 1;
        light_color_members[1].m_Offset       = 0;

        dmGraphics::ShaderResourceMember light_members[2];

        // m_Position
        light_members[0].m_Name        = (char*)"position";
        light_members[0].m_NameHash    = dmHashString64("position");
        light_members[0].m_Type.m_ShaderType   = dmGraphics::ShaderDesc::SHADER_TYPE_VEC3;
        light_members[0].m_Type.m_UseTypeIndex = 0;
        light_members[0].m_ElementCount = 1;
        light_members[0].m_Offset       = 0;

        // m_Color (type index)
        light_members[1].m_Name        = (char*)"light_color";
        light_members[1].m_NameHash    = dmHashString64("light_color");
        light_members[1].m_Type.m_TypeIndex    = 2;
        light_members[1].m_Type.m_UseTypeIndex = 1;
        light_members[1].m_ElementCount = 1;
        light_members[1].m_Offset       = 0;

        dmGraphics::ShaderResourceMember light_data_members[2];

        // m_Lights
        light_data_members[0].m_Name        = (char*)"lights";
        light_data_members[0].m_NameHash    = dmHashString64("lights");
        light_data_members[0].m_Type.m_TypeIndex    = 1;
        light_data_members[0].m_Type.m_UseTypeIndex = 1;
        light_data_members[0].m_ElementCount = 4;
        light_data_members[0].m_Offset       = 0;

        // m_LightCount
        light_data_members[1].m_Name        = (char*)"light_count";
        light_data_members[1].m_NameHash    = dmHashString64("light_count");
        light_data_members[1].m_Type.m_ShaderType   = dmGraphics::ShaderDesc::SHADER_TYPE_FLOAT;
        light_data_members[1].m_Type.m_UseTypeIndex = 0;
        light_data_members[1].m_ElementCount = 1;
        light_data_members[1].m_Offset       = 0;

        dmGraphics::ShaderResourceTypeInfo light_data  = { (char*) "LightData", dmHashString64("LightData"), light_data_members, DM_ARRAY_SIZE(light_data_members) };
        dmGraphics::ShaderResourceTypeInfo light       = { (char*) "Light", dmHashString64("Light"), light_members, DM_ARRAY_SIZE(light_members) };
        dmGraphics::ShaderResourceTypeInfo light_color = { (char*) "LightColor", dmHashString64("LightColor"), light_color_members, DM_ARRAY_SIZE(light_color_members) };
        dmGraphics::ShaderResourceTypeInfo types[]     = { light_data, light, light_color };

        dmGraphics::UpdateShaderTypesOffsets(types, DM_ARRAY_SIZE(types));

        dmGraphics::UniformBufferLayout ubo_layout = dmGraphics::GetUniformBufferLayout(0, types, DM_ARRAY_SIZE(types));
        uint32_t ubo_size = dmGraphics::GetUniformBufferTypeSize(0, types, DM_ARRAY_SIZE(types));

        uint8_t* ubo_data = new uint8_t[ubo_size];
        memset(ubo_data, 0, ubo_size);

        // Write test data
        uint32_t lights_offset = light_data_members[0].m_Offset;
        uint32_t light_stride  = 32;

        // Light 0
        {
            uint32_t light0_offset   = lights_offset + 0 * light_stride;
            uint32_t light0_position = light0_offset + light_members[0].m_Offset;
            float pos[] = { 1.0f, 2.0f, 3.0f };
            WriteFloats(ubo_data, light0_position, pos, 3);

            uint32_t light0_color = light0_offset + light_members[1].m_Offset + light_color_members[0].m_Offset;
            float color[] = { 0.0f, 1.0f, 0.0f };
            WriteFloats(ubo_data, light0_color, color, 3);

            uint32_t light0_intensity = light0_offset + light_members[1].m_Offset + light_color_members[1].m_Offset;
            float intensity = 0.5f;
            WriteFloats(ubo_data, light0_intensity, &intensity, 1);
        }

        // Light 1
        {
            uint32_t light1_offset   = lights_offset + 1 * light_stride;
            uint32_t light1_position = light1_offset + light_members[0].m_Offset;

            float tmp_v3[] = { 4.0f, 5.0f, 6.0f };
            WriteFloats(ubo_data, light1_position, tmp_v3, 3);

            uint32_t light1_color = light1_offset + light_members[1].m_Offset + light_color_members[0].m_Offset;
            float color[] = { 0.0f, 0.0f, 1.0f };
            WriteFloats(ubo_data, light1_color, color, 3);

            uint32_t light1_intensity = light1_offset + light_members[1].m_Offset + light_color_members[1].m_Offset;
            float intensity = 0.25f;
            WriteFloats(ubo_data, light1_intensity, &intensity, 1);
        }

        // Light 2
        {
            uint32_t light2_offset   = lights_offset + 2 * light_stride;
            uint32_t light2_position = light2_offset + light_members[0].m_Offset;

            float tmp_v3[] = { 7.0f, 8.0f, 9.0f };
            WriteFloats(ubo_data, light2_position, tmp_v3, 3);

            uint32_t light2_color = light2_offset + light_members[1].m_Offset + light_color_members[0].m_Offset;
            float color[] = { 1.0f, 0.0f, 0.0f };
            WriteFloats(ubo_data, light2_color, color, 3);

            uint32_t light2_intensity = light2_offset + light_members[1].m_Offset + light_color_members[1].m_Offset;
            float intensity = 0.15f;
            WriteFloats(ubo_data, light2_intensity, &intensity, 1);
        }

        // Light 3
        {
            uint32_t light3_offset   = lights_offset + 3 * light_stride;
            uint32_t light3_position = light3_offset + light_members[0].m_Offset;

            float tmp_v3[] = { 10.0f, 11.0f, 12.0f };
            WriteFloats(ubo_data, light3_position, tmp_v3, 3);

            uint32_t light3_color = light3_offset + light_members[1].m_Offset + light_color_members[0].m_Offset;
            float color[] = { 1.0f, 1.0f, 1.0f };
            WriteFloats(ubo_data, light3_color, color, 3);

            uint32_t light3_intensity = light3_offset + light_members[1].m_Offset + light_color_members[1].m_Offset;
            float intensity = 0.05f;
            WriteFloats(ubo_data, light3_intensity, &intensity, 1);
        }

        m_UBO = dmGraphics::NewUniformBuffer(engine->m_GraphicsContext, ubo_layout, ubo_size);
        dmGraphics::SetUniformBuffer(engine->m_GraphicsContext, m_UBO, 0, ubo_size, (const void*) ubo_data);

        // Bound once, should be bound to all shaders that use set=1, binding=0
        dmGraphics::EnableUniformBuffer(engine->m_GraphicsContext, m_UBO, 1, 0);

        // Create render resources
        const float vertex_data_no_index[] = {
            -0.5f, -0.5f,
             0.5f, -0.5f,
            -0.5f,  0.5f,
             0.5f, -0.5f,
             0.5f,  0.5f,
            -0.5f,  0.5f,
        };

        m_VertexBuffer = dmGraphics::NewVertexBuffer(engine->m_GraphicsContext, sizeof(vertex_data_no_index), (void*) vertex_data_no_index, dmGraphics::BUFFER_USAGE_STATIC_DRAW);

        dmGraphics::ShaderDesc shader_desc = {};

        if (dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_OPENGL)
        {
            AddShaderWithType(&shader_desc, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, (uint8_t*) graphics_assets::glsl_vertex_program, sizeof(graphics_assets::glsl_vertex_program));
            AddShaderWithType(&shader_desc, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, (uint8_t*) graphics_assets::glsl_fragment_program_ubo, sizeof(graphics_assets::glsl_fragment_program_ubo));
        }
        else
        {
            AddShaderWithType(&shader_desc, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_SPIRV, (uint8_t*) graphics_assets::spirv_vertex_program, sizeof(graphics_assets::spirv_vertex_program));
            AddShaderWithType(&shader_desc, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_SPIRV, (uint8_t*) graphics_assets::spirv_fragment_program_ubo, sizeof(graphics_assets::spirv_fragment_program_ubo));
        }

        dmGraphics::ShaderDesc::ResourceTypeInfo* type_light_data = AddShaderType(&shader_desc, "LightData");
        AddShaderTypeMember(&shader_desc, type_light_data, "lights", 1, light_data_members[0].m_Offset, 4);
        AddShaderTypeMember(&shader_desc, type_light_data, "light_count", dmGraphics::ShaderDesc::ShaderDataType::SHADER_TYPE_FLOAT, light_data_members[1].m_Offset, 1);

        dmGraphics::ShaderDesc::ResourceTypeInfo* type_light = AddShaderType(&shader_desc, "Light");
        AddShaderTypeMember(&shader_desc, type_light, "position", dmGraphics::ShaderDesc::ShaderDataType::SHADER_TYPE_VEC3, light_members[0].m_Offset, 1);
        AddShaderTypeMember(&shader_desc, type_light, "light_color", 2, light_members[1].m_Offset, 1);

        dmGraphics::ShaderDesc::ResourceTypeInfo* type_light_color = AddShaderType(&shader_desc, "LightColor");
        AddShaderTypeMember(&shader_desc, type_light_color, "color", dmGraphics::ShaderDesc::ShaderDataType::SHADER_TYPE_VEC3, light_color_members[0].m_Offset, 1);
        AddShaderTypeMember(&shader_desc, type_light_color, "intensity", dmGraphics::ShaderDesc::ShaderDataType::SHADER_TYPE_FLOAT, light_color_members[1].m_Offset, 1);

        AddShaderResource(&shader_desc, "pos", dmGraphics::ShaderDesc::ShaderDataType::SHADER_TYPE_VEC2, 0, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);
        AddShaderResource(&shader_desc, "LightData", 0, 0, 1, BINDING_TYPE_UNIFORM_BUFFER, dmGraphics::SHADER_STAGE_FLAG_FRAGMENT);

        m_Program = dmGraphics::NewProgram(engine->m_GraphicsContext, &shader_desc, 0, 0);
        if (!m_Program)
        {
            dmLogError("Failed to create uniform buffer test program");
            engine->m_Failed = true;
        }

        DeleteShaderDesc(&shader_desc);

        dmGraphics::HVertexStreamDeclaration stream_declaration = dmGraphics::NewVertexStreamDeclaration(engine->m_GraphicsContext);
        dmGraphics::AddVertexStream(stream_declaration, "pos", 2, dmGraphics::TYPE_FLOAT, false);
        m_VertexDeclaration = dmGraphics::NewVertexDeclaration(engine->m_GraphicsContext, stream_declaration);
    }

    void Execute(EngineCtx* engine) override
    {
        if (!m_Program)
        {
            engine->m_Failed = true;
            engine->m_Running = 0;
            return;
        }
        dmGraphics::EnableProgram(engine->m_GraphicsContext, m_Program);
        dmGraphics::EnableVertexBuffer(engine->m_GraphicsContext, m_VertexBuffer, 0);
        dmGraphics::EnableVertexDeclaration(engine->m_GraphicsContext, m_VertexDeclaration, 0, 0, m_Program);

        dmGraphics::Draw(engine->m_GraphicsContext, dmGraphics::PRIMITIVE_TRIANGLES, 0, 6, 1);
    }

    void WriteFloats(uint8_t* buffer, uint32_t offset, float* data, uint32_t num_floats)
    {
        float* ptr = (float*) (buffer + offset);
        memcpy(ptr, data, sizeof(float) * num_floats);
    }
};

// "ssbo" covers API/compute, "ssbo-updates" checks uploads between draws, and
// "ssbo-hazards" checks GPU dependencies and attachment preservation.
struct StorageBufferTest : ITest
{
    enum { BUFFER_COUNT = 6, STORAGE_SET = 1, STORAGE_BINDING = 0 };
    struct Data { float m_Member1[4]; };

    dmGraphics::HProgram           m_Program = 0;
    dmGraphics::HProgram           m_ComputeProgram = 0;
    dmGraphics::HProgram           m_WriteProgram = 0;
    dmGraphics::HProgram           m_VertexReadProgram = 0;
    dmGraphics::HStorageBuffer     m_Buffers[BUFFER_COUNT] = {};
    dmGraphics::HVertexDeclaration m_VertexDeclaration = 0;
    dmGraphics::HVertexBuffer      m_VertexBuffer = 0;
    uint8_t                       m_Expected[BUFFER_COUNT][3] = {};
    uint32_t                      m_CellCount = 0;
    uint32_t                      m_CompletedFrames = 0;
    bool                          m_TestUpdates = false;
    bool                          m_TestHazards = false;

    dmGraphics::HProgram NewProgram(EngineCtx* engine, bool compute, bool writes = false, bool vertex_reads = false)
    {
        dmGraphics::ShaderDesc desc = {};
        dmGraphics::AdapterFamily family = dmGraphics::GetInstalledAdapterFamily();
        const bool shared_stages = !compute && HasArgument("ssbo-shared-stages");
        dmGraphics::ShaderDesc::Language language = family == dmGraphics::ADAPTER_FAMILY_METAL
            ? dmGraphics::ShaderDesc::LANGUAGE_MSL_22 : family == dmGraphics::ADAPTER_FAMILY_VULKAN
            ? dmGraphics::ShaderDesc::LANGUAGE_SPIRV : dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM430;

#define ADD_SSBO_SHADER(stage, name) \
        if (family == dmGraphics::ADAPTER_FAMILY_METAL) \
            AddShaderWithType(&desc, stage, language, (uint8_t*) graphics_assets::msl_##name##_program_ssbo, sizeof(graphics_assets::msl_##name##_program_ssbo)); \
        else if (family == dmGraphics::ADAPTER_FAMILY_VULKAN) \
            AddShaderWithType(&desc, stage, language, (uint8_t*) graphics_assets::spirv_##name##_program_ssbo, sizeof(graphics_assets::spirv_##name##_program_ssbo)); \
        else \
            AddShaderWithType(&desc, stage, language, (uint8_t*) graphics_assets::glsl_##name##_program_ssbo, sizeof(graphics_assets::glsl_##name##_program_ssbo));
        if (compute)
        {
            ADD_SSBO_SHADER(dmGraphics::ShaderDesc::SHADER_TYPE_COMPUTE, compute);
        }
        else
        {
            if (shared_stages)
            {
                // A shared logical binding can occupy a different argument id in
                // each independently compiled Metal stage. This used to overwrite
                // one mapping and encode both stages using the vertex layout.
                static const char vertex[] =
                    "#include <metal_stdlib>\nusing namespace metal;\n"
                    "struct Data {float4 member1;};\n"
                    "struct Args {const device Data* data [[id(0)]];};\n"
                    "struct In {float2 pos [[attribute(0)]];};\n"
                    "struct Out {float4 position [[position]];float4 color [[user(locn0)]];};\n"
                    "vertex Out main0(In in [[stage_in]],constant Args& args [[buffer(1)]])"
                    "{Out out;out.position=float4(in.pos,0,1);out.color=args.data[1].member1;return out;}\n";
                static const char fragment[] =
                    "#include <metal_stdlib>\nusing namespace metal;\n"
                    "struct Data {float4 member1;};\n"
                    "struct Args {const device Data* data [[id(2)]];};\n"
                    "struct In {float4 color [[user(locn0)]];};\n"
                    "fragment float4 main0(In in [[stage_in]],constant Args& args [[buffer(1)]])"
                    "{return float4((in.color.rgb+args.data[1].member1.rgb)*0.5,1);}\n";
                AddShaderWithType(&desc, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, language, (uint8_t*) vertex, sizeof(vertex));
                AddShaderWithType(&desc, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, language, (uint8_t*) fragment, sizeof(fragment));
            }
            else if (vertex_reads)
            {
                ADD_SSBO_SHADER(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, vertex_read);
                ADD_SSBO_SHADER(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, fragment_varying);
            }
            else
            {
                ADD_SSBO_SHADER(dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, vertex);
                if (writes)
                {
                    ADD_SSBO_SHADER(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, fragment_write);
                }
                else
                {
                    ADD_SSBO_SHADER(dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, fragment);
                }
            }
            AddShaderResource(&desc, "pos", dmGraphics::ShaderDesc::SHADER_TYPE_VEC2, 0, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);
        }
#undef ADD_SSBO_SHADER

        dmGraphics::ShaderDesc::ResourceTypeInfo* block = AddShaderType(&desc, "Test");
        AddShaderTypeMember(&desc, block, "my_data", 1, 0, 0);
        dmGraphics::ShaderDesc::ResourceTypeInfo* data = AddShaderType(&desc, "Data");
        AddShaderTypeMember(&desc, data, "member1", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4, 0, 1);
        AddShaderResource(&desc, "Test", 0, STORAGE_BINDING, STORAGE_SET, BINDING_TYPE_STORAGE_BUFFER,
            compute ? dmGraphics::SHADER_STAGE_FLAG_COMPUTE : shared_stages ?
                dmGraphics::SHADER_STAGE_FLAG_VERTEX | dmGraphics::SHADER_STAGE_FLAG_FRAGMENT :
                vertex_reads ? dmGraphics::SHADER_STAGE_FLAG_VERTEX : dmGraphics::SHADER_STAGE_FLAG_FRAGMENT);
        desc.m_Reflection.m_StorageBuffers.m_Data[0].m_ResourceAccessFlags = compute || writes
            ? dmGraphics::SHADER_RESOURCE_ACCESS_WRITE : dmGraphics::SHADER_RESOURCE_ACCESS_READ;

        // The handwritten MSL variants use argument buffer 1, resource id 0.
        dmGraphics::ShaderDesc::MSLResourceMapping mapping = {};
        mapping.m_NameHash = dmHashString64("Test");
        mapping.m_Set = STORAGE_SET;
        mapping.m_Binding = STORAGE_BINDING;
        dmGraphics::ShaderDesc::Shader& storage_shader = desc.m_Shaders.m_Data[vertex_reads ? 0 : desc.m_Shaders.m_Count - 1];
        storage_shader.m_MslResourceMapping.m_Data = &mapping;
        storage_shader.m_MslResourceMapping.m_Count = 1;
        storage_shader.m_WorkGroupSize.m_X = 1;
        storage_shader.m_WorkGroupSize.m_Y = 1;
        storage_shader.m_WorkGroupSize.m_Z = 1;
        dmGraphics::ShaderDesc::MSLResourceMapping vertex_mapping = mapping;
        if (shared_stages)
        {
            desc.m_Shaders.m_Data[0].m_MslResourceMapping.m_Data = &vertex_mapping;
            desc.m_Shaders.m_Data[0].m_MslResourceMapping.m_Count = 1;
            mapping.m_MslIndex = 2;
        }

        char error_buffer[1024] = {};
        dmGraphics::HProgram program = dmGraphics::NewProgram(engine->m_GraphicsContext, &desc, error_buffer, sizeof(error_buffer));
        DeleteShaderDesc(&desc);
        if (!program)
        {
            dmLogError("SSBO %s program creation failed: %s", compute ? "compute" : "graphics", error_buffer);
            engine->m_Failed = true;
        }
        return program;
    }

    void Initialize(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        dmGraphics::AdapterFamily family = dmGraphics::GetInstalledAdapterFamily();
        m_TestUpdates = HasArgument("ssbo-updates");
        m_TestHazards = HasArgument("ssbo-hazards");
        if (HasArgument("ssbo-shared-stages") && family != dmGraphics::ADAPTER_FAMILY_METAL)
        {
            dmLogError("The shared Metal argument layout regression requires the Metal adapter");
            engine->m_Failed = true;
            return;
        }
        if ((family != dmGraphics::ADAPTER_FAMILY_OPENGL && family != dmGraphics::ADAPTER_FAMILY_VULKAN && family != dmGraphics::ADAPTER_FAMILY_METAL) ||
            !dmGraphics::IsContextFeatureSupported(context, dmGraphics::CONTEXT_FEATURE_STORAGE_BUFFER) ||
            (!m_TestUpdates && !dmGraphics::IsContextFeatureSupported(context, dmGraphics::CONTEXT_FEATURE_COMPUTE_SHADER)))
        {
            dmLogError("SSBO test requires storage buffers%s on OpenGL 4.3+, Vulkan, or Metal", m_TestUpdates ? "" : " and compute shaders");
            engine->m_Failed = true;
            return;
        }

        m_Program = NewProgram(engine, false);
        if (!m_TestUpdates)
            m_ComputeProgram = NewProgram(engine, true);
        if (m_TestHazards)
        {
            m_WriteProgram = NewProgram(engine, false, true);
            m_VertexReadProgram = NewProgram(engine, false, false, true);
        }
        if (engine->m_Failed)
            return;

        const float vertices[] = { -1.0f, -1.0f, 3.0f, -1.0f, -1.0f, 3.0f };
        m_VertexBuffer = dmGraphics::NewVertexBuffer(context, sizeof(vertices), vertices, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
        dmGraphics::HVertexStreamDeclaration streams = dmGraphics::NewVertexStreamDeclaration(context);
        dmGraphics::AddVertexStream(streams, "pos", 2, dmGraphics::TYPE_FLOAT, false);
        m_VertexDeclaration = dmGraphics::NewVertexDeclaration(context, streams);
        dmGraphics::DeleteVertexStreamDeclaration(streams);

        Data initial[] = { {{1, 0, 0, 1}}, {{1, 1, 1, 1}} };
        for (uint32_t i = 0; i < BUFFER_COUNT; ++i)
        {
            m_Buffers[i] = dmGraphics::NewStorageBuffer(context, sizeof(initial), initial, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
            if (!m_Buffers[i])
            {
                dmLogError("Failed to create SSBO %u", i);
                engine->m_Failed = true;
                return;
            }
        }
        m_CellCount = m_TestUpdates ? 4 : BUFFER_COUNT;
        const uint8_t expected[][3] = { {255,255,255}, {255,0,255}, {0,255,0}, {0,0,0}, {0,0,0}, {0,255,0} };
        memcpy(m_Expected, expected, sizeof(m_Expected));
        if (m_TestUpdates)
        {
            const uint8_t updates[][3] = { {255,255,255}, {0,0,0}, {255,255,255}, {255,0,255} };
            memcpy(m_Expected, updates, sizeof(updates));
            return;
        }
        if (m_TestHazards)
        {
            m_CellCount = 6;
            const uint8_t hazards[][3] = { {255,255,255}, {0,255,0}, {255,255,255}, {0,255,0}, {0,0,0}, {0,255,0} };
            memcpy(m_Expected, hazards, sizeof(hazards));
            return;
        }

        const float zero = 0;
        dmGraphics::SetStorageBufferSubData(context, m_Buffers[1], sizeof(Data) + sizeof(float), sizeof(zero), &zero);
        Data grown[] = { initial[0], {{0,1,0,1}}, initial[0], initial[0] };
        dmGraphics::SetStorageBufferData(context, m_Buffers[2], sizeof(grown), grown, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
        dmGraphics::SetStorageBufferData(context, m_Buffers[3], sizeof(grown), grown, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
        Data black[] = { initial[0], {{0,0,0,1}} };
        dmGraphics::SetStorageBufferData(context, m_Buffers[3], sizeof(black), black, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
        dmGraphics::SetStorageBufferData(context, m_Buffers[4], sizeof(black), black, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
        for (uint32_t i = 0; i < BUFFER_COUNT; ++i)
        {
            uint32_t expected_size = i == 2 ? sizeof(grown) : sizeof(initial);
            if (dmGraphics::GetStorageBufferSize(context, m_Buffers[i]) != expected_size)
            {
                dmLogError("SSBO %u reports an incorrect size after updating", i);
                engine->m_Failed = true;
            }
        }
    }

    void DrawCell(EngineCtx* engine, uint32_t cell, uint32_t buffer_index, bool vertex_reads = false)
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        const uint32_t width = dmGraphics::GetWindowWidth(context) / m_CellCount;
        dmGraphics::HProgram program = vertex_reads ? m_VertexReadProgram : m_Program;
        dmGraphics::EnableProgram(context, program);
        dmGraphics::EnableVertexDeclaration(context, m_VertexDeclaration, 0, 0, program);
        dmGraphics::SetViewport(context, cell * width, 0, width, dmGraphics::GetWindowHeight(context));
        dmGraphics::EnableStorageBuffer(context, m_Buffers[buffer_index], STORAGE_SET, STORAGE_BINDING);
        dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
    }

    void DispatchWrite(EngineCtx* engine, uint32_t buffer_index)
    {
        dmGraphics::EnableProgram(engine->m_GraphicsContext, m_ComputeProgram);
        dmGraphics::EnableStorageBuffer(engine->m_GraphicsContext, m_Buffers[buffer_index], STORAGE_SET, STORAGE_BINDING);
        dmGraphics::DispatchCompute(engine->m_GraphicsContext, 1, 1, 1);
    }

    void ExecuteHazards(EngineCtx* engine)
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        Data initial[] = { {{1,0,0,1}}, {{1,1,1,1}} };
        for (uint32_t i = 0; i < BUFFER_COUNT; ++i)
            dmGraphics::SetStorageBufferData(context, m_Buffers[i], sizeof(initial), initial, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);

        DrawCell(engine, 0, 0);
        DispatchWrite(engine, 0); // The earlier draw must still read white.
        DrawCell(engine, 1, 0);

        DrawCell(engine, 2, 1); // This read must finish before the fragment writer below.
        dmGraphics::EnableProgram(context, m_WriteProgram);
        dmGraphics::EnableVertexDeclaration(context, m_VertexDeclaration, 0, 0, m_WriteProgram);
        dmGraphics::EnableStorageBuffer(context, m_Buffers[1], STORAGE_SET, STORAGE_BINDING);
        // Exactly one fragment writes the buffer, avoiding an intra-draw race.
        // Its later consumers are at different pixels, requiring a global dependency.
        dmGraphics::SetViewport(context, 0, 0, 1, 1);
        dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
        DrawCell(engine, 3, 1, true);
        // Write again so the fragment consumer has its own write-to-read dependency.
        dmGraphics::EnableProgram(context, m_WriteProgram);
        dmGraphics::EnableVertexDeclaration(context, m_VertexDeclaration, 0, 0, m_WriteProgram);
        dmGraphics::SetViewport(context, 0, 0, 1, 1);
        dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
        DrawCell(engine, 5, 1);

        DispatchWrite(engine, 4);
        const float zero = 0;
        dmGraphics::SetStorageBufferSubData(context, m_Buffers[4], sizeof(Data) + sizeof(float), sizeof(zero), &zero);
        // R/B must retain the GPU-written zeros; a CPU shadow copy would produce magenta.
        DrawCell(engine, 4, 4);

        // Every cell has depth 0 (0.5 on GL) and stencil 1. Neither poison draw
        // may pass: internal synchronization must retain depth and stencil too.
        Data poison[] = { {{1,0,0,1}}, {{1,0,0,1}} };
        dmGraphics::SetStorageBufferData(context, m_Buffers[3], sizeof(poison), poison, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
        dmGraphics::EnableStorageBuffer(context, m_Buffers[3], STORAGE_SET, STORAGE_BINDING);
        dmGraphics::SetViewport(context, 0, 0, dmGraphics::GetWindowWidth(context), dmGraphics::GetWindowHeight(context));
        dmGraphics::DisableState(context, dmGraphics::STATE_STENCIL_TEST);
        dmGraphics::SetDepthMask(context, false);
        dmGraphics::SetDepthFunc(context, dmGraphics::COMPARE_FUNC_LESS);
        dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
        dmGraphics::DisableState(context, dmGraphics::STATE_DEPTH_TEST);
        dmGraphics::EnableState(context, dmGraphics::STATE_STENCIL_TEST);
        dmGraphics::SetStencilMask(context, 0);
        dmGraphics::SetStencilFunc(context, dmGraphics::COMPARE_FUNC_NOTEQUAL, 1, 0xff);
        dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
        dmGraphics::DisableState(context, dmGraphics::STATE_STENCIL_TEST);
    }

    void Execute(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        if (!m_TestUpdates && !m_TestHazards)
        {
            dmGraphics::EnableProgram(context, m_ComputeProgram);
            dmGraphics::EnableStorageBuffer(context, m_Buffers[5], STORAGE_SET, STORAGE_BINDING);
            dmGraphics::DispatchCompute(context, 1, 1, 1);
            dmGraphics::DisableStorageBuffer(context, m_Buffers[5]);
        }
        dmGraphics::SetDepthMask(context, true);
        dmGraphics::SetStencilMask(context, 0xff);
        dmGraphics::Clear(context, dmGraphics::BUFFER_TYPE_COLOR0_BIT | dmGraphics::BUFFER_TYPE_DEPTH_BIT | dmGraphics::BUFFER_TYPE_STENCIL_BIT, 255, 0, 0, 255, 1.0f, 0);
        if (m_TestHazards)
        {
            dmGraphics::EnableState(context, dmGraphics::STATE_DEPTH_TEST);
            dmGraphics::SetDepthFunc(context, dmGraphics::COMPARE_FUNC_LEQUAL);
            dmGraphics::EnableState(context, dmGraphics::STATE_STENCIL_TEST);
            dmGraphics::SetStencilFunc(context, dmGraphics::COMPARE_FUNC_ALWAYS, 1, 0xff);
            dmGraphics::SetStencilOp(context, dmGraphics::STENCIL_OP_KEEP, dmGraphics::STENCIL_OP_KEEP, dmGraphics::STENCIL_OP_REPLACE);
        }
        else
            dmGraphics::DisableState(context, dmGraphics::STATE_DEPTH_TEST);
        dmGraphics::DisableState(context, dmGraphics::STATE_BLEND);
        dmGraphics::DisableState(context, dmGraphics::STATE_CULL_FACE);
        dmGraphics::EnableProgram(context, m_Program);
        dmGraphics::EnableVertexBuffer(context, m_VertexBuffer, 0);
        dmGraphics::EnableVertexDeclaration(context, m_VertexDeclaration, 0, 0, m_Program);
        const uint32_t cell_width = dmGraphics::GetWindowWidth(context) / m_CellCount;
        if (m_TestHazards)
            ExecuteHazards(engine);
        for (uint32_t cell = 0; !m_TestHazards && cell < m_CellCount; ++cell)
        {
            dmGraphics::HStorageBuffer buffer = m_Buffers[m_TestUpdates ? cell / 2 : cell];
            if (m_TestUpdates && cell == 1)
            {
                Data black[] = { {{1,0,0,1}}, {{0,0,0,1}} };
                dmGraphics::SetStorageBufferData(context, buffer, sizeof(black), black, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
            }
            else if (m_TestUpdates && cell == 3)
            {
                const float zero = 0;
                dmGraphics::SetStorageBufferSubData(context, buffer, sizeof(Data) + sizeof(float), sizeof(zero), &zero);
            }
            dmGraphics::SetViewport(context, cell * cell_width, 0, cell_width, dmGraphics::GetWindowHeight(context));
            dmGraphics::EnableStorageBuffer(context, buffer, STORAGE_SET, STORAGE_BINDING);
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
            dmGraphics::DisableStorageBuffer(context, buffer);
        }
        dmGraphics::DisableVertexDeclaration(context, m_VertexDeclaration);
        dmGraphics::DisableVertexBuffer(context, m_VertexBuffer);
        dmGraphics::DisableProgram(context);
        // Read GL/Vulkan before presentation. Metal reads after submission to
        // also drain the presented frame before closing the window.
        if (dmGraphics::GetInstalledAdapterFamily() != dmGraphics::ADAPTER_FAMILY_METAL)
            CheckPixels(engine);
    }

    void AfterFlip(EngineCtx* engine) override
    {
        if (dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_METAL)
            CheckPixels(engine);
    }

    void CheckPixels(EngineCtx* engine)
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        const uint32_t cell_width = dmGraphics::GetWindowWidth(context) / m_CellCount;
        for (uint32_t cell = 0; cell < m_CellCount; ++cell)
        {
            uint8_t pixel[4] = {};
            dmGraphics::ReadPixels(context, cell * cell_width + cell_width / 2, dmGraphics::GetWindowHeight(context) / 2, 1, 1, pixel, sizeof(pixel));
            // These colors have R == B, so RGBA and BGRA readback agree.
            if (memcmp(pixel, m_Expected[cell], 3) != 0 || pixel[3] != 255)
            {
                dmLogError("SSBO %s cell %u: expected %u,%u,%u,255, got %u,%u,%u,%u",
                    m_TestHazards ? "GPU hazards" : m_TestUpdates ? "update ordering" : "API/compute", cell,
                    m_Expected[cell][0], m_Expected[cell][1], m_Expected[cell][2], pixel[0], pixel[1], pixel[2], pixel[3]);
                engine->m_Failed = true;
            }
        }
        ++m_CompletedFrames;
        if (engine->m_Failed || m_TestUpdates || m_CompletedFrames == 3)
        {
            if (!engine->m_Failed)
                dmLogInfo("SSBO %s: all %u rendered colors passed across %u frame(s)",
                    m_TestHazards ? "GPU hazards" : m_TestUpdates ? "update ordering" : "API/compute", m_CellCount, m_CompletedFrames);
            engine->m_Running = 0;
        }
    }

    void OnGraphicsClosing(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        for (uint32_t i = 0; i < BUFFER_COUNT; ++i)
            if (m_Buffers[i]) dmGraphics::DeleteStorageBuffer(context, m_Buffers[i]);
        if (m_VertexDeclaration) dmGraphics::DeleteVertexDeclaration(m_VertexDeclaration);
        if (m_VertexBuffer) dmGraphics::DeleteVertexBuffer(m_VertexBuffer);
        if (m_Program) dmGraphics::DeleteProgram(context, m_Program);
        if (m_ComputeProgram) dmGraphics::DeleteProgram(context, m_ComputeProgram);
        if (m_WriteProgram) dmGraphics::DeleteProgram(context, m_WriteProgram);
        if (m_VertexReadProgram) dmGraphics::DeleteProgram(context, m_VertexReadProgram);
    }
};

#if defined(DM_TEST_APP_GRAPHICS_HAS_VULKAN)
#include "test_vulkan_storage_buffer_upload.h"
#include "test_texture_upload_pool.h"
#include "test_vulkan_texture_resource_size.h"
#endif
#include "test_texture_upload_validation.h"

static int OnWindowClose(void* user_data)
{
    EngineCtx* engine = (EngineCtx*) user_data;
    engine->m_CloseRequested = true;
    // Keep the native window open until the graphics adapter has released its surface.
    return 0;
}

static void* EngineCreate(int argc, char** argv)
{
    EngineCtx* engine = &g_EngineCtx;
    engine->m_Window = dmPlatform::NewWindow();

    WindowCreateParams window_params;
    WindowCreateParamsInitialize(&window_params);
    window_params.m_Width                  = 512;
    window_params.m_Height                 = 512;
    window_params.m_Title                  = "Graphics Test App";
    window_params.m_GraphicsApi            = WINDOW_GRAPHICS_API_VULKAN;
    window_params.m_CloseCallback          = OnWindowClose;
    window_params.m_CloseCallbackUserData  = (void*) engine;

    if (dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_OPENGL)
    {
        window_params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGL;
#if defined(__EMSCRIPTEN__)
        if (HasArgument("webgl-read-buffer"))
        {
            window_params.m_GraphicsApiVersionHint = 2;
        }

#endif
        if (HasArgument("ssbo") || HasArgument("ssbo-updates") || HasArgument("ssbo-hazards"))
            window_params.m_GraphicsApiVersionHint = 43;
    }
    else if (dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_OPENGLES)
    {
        window_params.m_GraphicsApi = WINDOW_GRAPHICS_API_OPENGLES;
    }
    else if (dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_METAL)
    {
        window_params.m_GraphicsApi = WINDOW_GRAPHICS_API_METAL;
    }
    else if (dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_WEBGPU)
    {
        window_params.m_GraphicsApi = WINDOW_GRAPHICS_API_WEBGPU;
    }

    WindowResult wr = dmPlatform::OpenWindow(engine->m_Window, window_params);
    if (WINDOW_RESULT_OK != wr)
    {
        dmLogError("Failed to open window: %d", wr);
        engine->m_Failed = true;
        return 0;
    }

    dmPlatform::ShowWindow(engine->m_Window);

    JobSystemCreateParams job_thread_create_param = {0};
    job_thread_create_param.m_ThreadCount = HasArgument("issue-12878") &&
        dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_METAL ? 2 : 1;
    engine->m_JobContext = JobSystemCreate(&job_thread_create_param);

    dmGraphics::ContextParams graphics_context_params = {};
    graphics_context_params.m_DefaultTextureMinFilter = dmGraphics::TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST;
    graphics_context_params.m_DefaultTextureMagFilter = dmGraphics::TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST;
    graphics_context_params.m_VerifyGraphicsCalls     = 1;
#if defined(DM_VULKAN_VALIDATION)
    graphics_context_params.m_UseValidationLayers     = 1;
#endif
    graphics_context_params.m_Window                  = engine->m_Window;
    graphics_context_params.m_Width                   = 512;
    graphics_context_params.m_Height                  = 512;
    graphics_context_params.m_JobContext              = engine->m_JobContext;

#if defined(DM_GRAPHICS_DAWN) && defined(DM_PLATFORM_MACOS)
    if (HasArgument("zero-size-startup") && dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_WEBGPU)
    {
        WebGPUSetTestDrawableSize(engine->m_Window, 0, 0);
    }

#endif
    engine->m_GraphicsContext = dmGraphics::NewContext(graphics_context_params);
    if (!engine->m_GraphicsContext)
    {
        dmLogError("Failed to create graphics context");
        engine->m_Failed = true;
        return 0;
    }

    if (dmGraphics::GetWidth(engine->m_GraphicsContext) != graphics_context_params.m_Width ||
        dmGraphics::GetHeight(engine->m_GraphicsContext) != graphics_context_params.m_Height)
    {
        dmLogError("Graphics context changed the configured logical size from %ux%u to %ux%u",
            graphics_context_params.m_Width,
            graphics_context_params.m_Height,
            dmGraphics::GetWidth(engine->m_GraphicsContext),
            dmGraphics::GetHeight(engine->m_GraphicsContext));
        engine->m_Failed = true;
    }

#if defined(DM_TEST_APP_GRAPHICS_HAS_VULKAN)
    if (HasArgument("ssbo-subdata"))
    {
        dmLogInfo("test_app_graphics: running VulkanStorageBufferSubDataTest");
        engine->m_Test = new VulkanStorageBufferSubDataTest();
    }
    else if (HasArgument("texture-upload-pool"))
    {
        engine->m_Test = new VulkanTextureUploadPoolTest();
    }
    else if (HasArgument("texture-resource-size"))
    {
        engine->m_Test = new VulkanTextureResourceSizeTest();
    }
    else
#endif
    if (HasArgument("texture-upload-validation"))
    {
        engine->m_Test = new TextureUploadValidationTest();
    }
    else if (HasArgument("ssbo") || HasArgument("ssbo-updates") || HasArgument("ssbo-hazards") || HasArgument("ssbo-shared-stages"))
    {
        dmLogInfo("test_app_graphics: running StorageBufferTest%s", HasArgument("ssbo-hazards") ? " (GPU hazards)" : HasArgument("ssbo-updates") ? " (update ordering)" : "");
        engine->m_Test = new StorageBufferTest();
    }
    else if (HasArgument("buffer-replacement"))
    {
        dmLogInfo("test_app_graphics: running BufferReplacementTest");
        engine->m_Test = new BufferReplacementTest();
    }
    else if (HasArgument("depth-only-render-target"))
    {
        dmLogInfo("test_app_graphics: running DepthOnlyRenderTargetTest");
        engine->m_Test = new DepthOnlyRenderTargetTest();
    }
    else if (HasArgument("depth-texture"))
    {
        dmLogInfo("test_app_graphics: running DepthTextureTest");
        engine->m_Test = new DepthTextureTest();
    }
    else if (HasArgument("cubemap-face-order"))
    {
        dmLogInfo("test_app_graphics: running CubemapFaceOrderTest");
        engine->m_Test = new CubemapFaceOrderTest();
    }
    else if (HasArgument("packed-depth-stencil-texture"))
    {
        dmLogInfo("test_app_graphics: running PackedDepthStencilTextureTest");
        engine->m_Test = new PackedDepthStencilTextureTest();
    }
    else if (HasArgument("issue-12878"))
    {
        dmGraphics::AdapterFamily family = dmGraphics::GetInstalledAdapterFamily();
        if (family != dmGraphics::ADAPTER_FAMILY_VULKAN && family != dmGraphics::ADAPTER_FAMILY_METAL)
        {
            dmLogError("Issue #12878 reproducer requires the Vulkan or Metal adapter");
            engine->m_Failed = true;
            engine->m_Test = new ClearBackbufferTest();
        }
        else
        {
            dmLogInfo("test_app_graphics: running AsyncTextureUploadShutdownTest");
            engine->m_Test = new AsyncTextureUploadShutdownTest();
        }
    }
    else if (HasArgument("issue-12898-12902"))
    {
        if (dmGraphics::GetInstalledAdapterFamily() != dmGraphics::ADAPTER_FAMILY_VULKAN)
        {
            dmLogError("Issues #12898/#12902 reproducer requires the Vulkan adapter");
            engine->m_Failed = true;
            engine->m_Test = new ClearBackbufferTest();
        }
        else
        {
            dmLogInfo("test_app_graphics: running AsyncTextureUploadQueueTest");
            engine->m_Test = new AsyncTextureUploadQueueTest();
        }
    }

#if defined(__EMSCRIPTEN__) && defined(DM_TEST_APP_GRAPHICS_HAS_OPENGL)
    else if (HasArgument("webgl-read-buffer"))
    {
        engine->m_Test = new WebGLReadBufferTest();
    }
#endif
#if defined(DM_GRAPHICS_DAWN)
    else if (dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_WEBGPU && HasArgument("webgpu-viewport"))
    {
        dmLogInfo("test_app_graphics: running WebGPUViewportTest");
        engine->m_Test = new WebGPUViewportTest();
    }
    else if (dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_WEBGPU)
    {
        if (HasArgument("bind-group-cache-lifetime"))
        {
            dmLogInfo("test_app_graphics: running WebGPUBindGroupLifetimeTest");
            engine->m_Test = new WebGPUBindGroupLifetimeTest();
        }
        else if (HasArgument("uniform-frame-reuse"))
        {
            dmLogInfo("test_app_graphics: running WebGPUUniformFrameReuseTest");
            engine->m_Test = new WebGPUUniformFrameReuseTest();
        }
        else if (HasArgument("webgpu-blending"))
        {
            dmLogInfo("test_app_graphics: running WebGPUBlendTest");
            engine->m_Test = new WebGPUBlendTest();
        }
        else
        {
            dmLogInfo("test_app_graphics: running WebGPURenderingTest");
            engine->m_Test = new WebGPURenderingTest();
        }
    }
#endif
    else
    {
        //engine->m_Test = new ComputeTest();
        //engine->m_Test = new ReadPixelsTest();
        //engine->m_Test = new AsyncTextureUploadTest();
        //engine->m_Test = new ClearBackbufferTest();
        dmLogInfo("test_app_graphics: running ClearBackbufferTest");
        engine->m_Test = new ClearBackbufferTest();
    }
    engine->m_Test->Initialize(engine);

    engine->m_WasCreated++;
    engine->m_Running = engine->m_Failed ? 0 : 1;
    if (HasArgument("issue-12878"))
    {
        engine->m_Running = 0;
    }
    engine->m_TimeStart = dmTime::GetMonotonicTime();

    return &g_EngineCtx;
}

static void EngineDestroy(void* _engine)
{
    EngineCtx* engine = (EngineCtx*)_engine;
    engine->m_Test->OnGraphicsClosing(engine);
    dmGraphics::CloseWindow(engine->m_GraphicsContext);
    engine->m_Test->OnGraphicsClosed(engine);
    dmGraphics::DeleteContext(engine->m_GraphicsContext);
    engine->m_Test->OnGraphicsDeleted(engine);
    dmGraphics::Finalize();

    if (engine->m_JobContext)
        JobSystemDestroy(engine->m_JobContext);

    dmPlatform::CloseWindow(engine->m_Window);
    dmPlatform::DeleteWindow(engine->m_Window);
    engine->m_Window = 0;

    engine->m_WasDestroyed++;
}

static UpdateResult EngineUpdate(void* _engine)
{
    EngineCtx* engine = (EngineCtx*)_engine;
    engine->m_WasRun++;
    /*
    uint64_t t = dmTime::GetMonotonicTime();
    float elapsed = (t - engine->m_TimeStart) / 1000000.0f;
    if (elapsed > 3.0f)
        return RESULT_EXIT;
    */

    if (!engine->m_Running)
    {
        return RESULT_EXIT;
    }

    dmPlatform::PollEvents(engine->m_Window);

    if (engine->m_CloseRequested)
    {
        return RESULT_EXIT;
    }

    JobSystemUpdate(engine->m_JobContext, 0);

    engine->m_Test->BeforeFrame(engine);
    dmGraphics::BeginFrame(engine->m_GraphicsContext);

    engine->m_Test->Execute(engine);

    // Exercise runtime presentation-mode changes while a frame is active. The
    // Vulkan and native WebGPU backends defer reconfiguration until the next
    // BeginFrame, while other backends may apply the change immediately.
    if (engine->m_WasRun == 1)
    {
        dmGraphics::SetSwapInterval(engine->m_GraphicsContext, 0);
    }
    else if (engine->m_WasRun == 2)
    {
        dmGraphics::SetSwapInterval(engine->m_GraphicsContext, 1);
    }

    dmGraphics::Flip(engine->m_GraphicsContext);
    engine->m_Test->AfterFlip(engine);

    if (ShouldAutoExit() && !HasArgument("issue-12898-12902") && engine->m_WasRun >= TEST_APP_GRAPHICS_MAX_FRAME_COUNT)
    {
        return RESULT_EXIT;
    }

    return RESULT_OK;
}

static void EngineGetResult(void* _engine, int* run_action, int* exit_code, int* argc, char*** argv)
{
    EngineCtx* ctx = (EngineCtx*)_engine;
    ctx->m_WasResultCalled++;
    if (run_action)
    {
        *run_action = RESULT_EXIT;
    }
    if (exit_code)
    {
        *exit_code = ctx->m_Failed ? 1 : 0;
    }
}

static dmGraphics::AdapterFamily GetDefaultAdapterFamily()
{
#if defined(DM_TEST_APP_GRAPHICS_DEFAULT_VULKAN)
    return dmGraphics::ADAPTER_FAMILY_VULKAN;
#elif defined(DM_TEST_APP_GRAPHICS_DEFAULT_METAL)
    return dmGraphics::ADAPTER_FAMILY_METAL;
#elif defined(DM_TEST_APP_GRAPHICS_DEFAULT_OPENGLES)
    return dmGraphics::ADAPTER_FAMILY_OPENGLES;
#else
    return dmGraphics::ADAPTER_FAMILY_OPENGL;
#endif
}

static const char* GetAdapterName(dmGraphics::AdapterFamily family)
{
    switch (family)
    {
        case dmGraphics::ADAPTER_FAMILY_OPENGL:   return "opengl";
        case dmGraphics::ADAPTER_FAMILY_OPENGLES: return "opengles";
        case dmGraphics::ADAPTER_FAMILY_VULKAN:   return "vulkan";
        case dmGraphics::ADAPTER_FAMILY_METAL:    return "metal";
        case dmGraphics::ADAPTER_FAMILY_WEBGPU:   return "webgpu";
        default: break;
    }
    return "unknown";
}

static bool InstallAdapter(int argc, char **argv)
{
    dmGraphics::AdapterFamily family = GetDefaultAdapterFamily();

    for (int i = 0; i < argc; ++i)
    {
        if (strcmp(argv[i], "opengl") == 0)
        {
            family = dmGraphics::ADAPTER_FAMILY_OPENGL;
        }
        else if (strcmp(argv[i], "opengles") == 0)
        {
            family = dmGraphics::ADAPTER_FAMILY_OPENGLES;
        }
        else if (strcmp(argv[i], "vulkan") == 0)
        {
            family = dmGraphics::ADAPTER_FAMILY_VULKAN;
        }
        else if (strcmp(argv[i], "metal") == 0)
        {
            family = dmGraphics::ADAPTER_FAMILY_METAL;
        }
        else if (strcmp(argv[i], "webgpu") == 0)
        {
            family = dmGraphics::ADAPTER_FAMILY_WEBGPU;
        }
    }

    if (dmGraphics::InstallAdapter(family) != dmGraphics::RESULT_OK)
    {
        dmLogError("Unable to install %s graphics adapter.", GetAdapterName(family));
        return false;
    }
    if (dmGraphics::GetInstalledAdapterFamily() != family)
    {
        dmLogError("Requested %s graphics adapter, but installed %s; refusing to test a fallback adapter.",
            GetAdapterName(family), GetAdapterName(dmGraphics::GetInstalledAdapterFamily()));
        return false;
    }
    return true;
}

// A close request must stop the test loop while keeping the native window available for graphics teardown.
TEST(App, DeferWindowClose)
{
    EngineCtx engine = {};
    ASSERT_EQ(0, OnWindowClose(&engine));
    ASSERT_TRUE(engine.m_CloseRequested);
}

TEST(App, Run)
{
    AppCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    memset(&g_EngineCtx, 0, sizeof(g_EngineCtx));

    RunLoopParams params;
    memset(&params, 0, sizeof(params));
    params.m_Argc = g_AppArgc;
    params.m_Argv = g_AppArgv;
    params.m_AppCtx = &ctx;
    params.m_AppCreate = AppCreate;
    params.m_AppDestroy = AppDestroy;
    params.m_EngineCreate = EngineCreate;
    params.m_EngineDestroy = EngineDestroy;
    params.m_EngineUpdate = EngineUpdate;
    params.m_EngineGetResult = EngineGetResult;

    int ret = RunLoop(&params);
    ASSERT_EQ(0, ret);
    ASSERT_FALSE(g_EngineCtx.m_Failed);


    uint64_t t = dmTime::GetMonotonicTime();
    float elapsed = (t - g_EngineCtx.m_TimeStart) / 1000000.0f;
    (void)elapsed;

    ASSERT_EQ(1, ctx.m_Created);
    ASSERT_EQ(1, ctx.m_Destroyed);
    ASSERT_EQ(1, g_EngineCtx.m_WasCreated);
    //ASSERT_EQ(200, g_EngineCtx.m_WasRun);
    ASSERT_EQ(1, g_EngineCtx.m_WasDestroyed);
    ASSERT_EQ((HWindow)0, g_EngineCtx.m_Window);
    ASSERT_EQ(1, g_EngineCtx.m_WasResultCalled);
}

extern "C" void dmExportedSymbols();
#if defined(DM_TEST_GRAPHICS_CAPTURE)
int RunGraphicsCapture(int argc, char** argv);
#endif

static void FinalizeLogAndSockets()
{
    dmLog::LogFinalize();
    dmSocket::Finalize();
}

int main(int argc, char **argv)
{
    TestMainPlatformInit();
    g_AppArgc = argc;
    g_AppArgv = argv;
    dmHashEnableReverseHash(true);

    dmExportedSymbols();
    // The debug logger opens a TCP socket.
    dmSocket::Result socket_result = dmSocket::Initialize();
    if (socket_result != dmSocket::RESULT_OK)
    {
        fprintf(stderr, "Failed to initialize sockets for the test logger: %s\n", dmSocket::ResultToString(socket_result));
        return 1;
    }

    dmLog::LogParams params;
    dmLog::LogInitialize(&params);
    atexit(FinalizeLogAndSockets);

#if defined(DM_TEST_GRAPHICS_CAPTURE)
    int capture_result = RunGraphicsCapture(argc, argv);
    if (capture_result >= 0)
    {
        return capture_result;
    }
#endif
    if (!InstallAdapter(argc, argv))
        return 1;
    jc_test_init(&argc, argv);
    int result = jc_test_run_all();
    if (HasArgument("buffer-replacement"))
    {
        printf("GRAPHICS_BUFFER_REPLACEMENT_RESULT=%d\n", result);
        fflush(stdout);
    }
    return result;
}
