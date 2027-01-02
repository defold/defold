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

#include <algorithm>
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
#include "read_pixels_tests.h"

#if defined(DM_GRAPHICS_DAWN)
#include "../webgpu/graphics_webgpu_private.h"
#endif

#if defined(DM_TEST_APP_GRAPHICS_HAS_OPENGL)
#include "../opengl/graphics_opengl_defines.h"
#include "../opengl/graphics_opengl_private.h"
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

            // No draw, clear, or readback may use the expired surface while this frame is stale.
            ClearBackbufferTest::Execute(engine);
            dmGraphics::EnableProgram(context, m_Program);
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
            dmGraphics::DisableProgram(context);
            uint32_t pixel = 0x12345678;
            dmGraphics::ReadPixels(context, 0, 0, 1, 1, &pixel, sizeof(pixel));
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

// Verify uniform buffers keep their content through a simulated context loss and restore, guarding
// against draws binding an invalidated buffer: one buffer is never written again (as material
// buffers), the other gets only a partial write after the restore (as the light buffer).
struct UniformBufferRestoreTest : ITest
{
    dmGraphics::ShaderDesc         m_ShaderDesc;
    dmGraphics::HProgram           m_Program;
    dmGraphics::HVertexDeclaration m_VertexDeclaration;
    dmGraphics::HVertexBuffer      m_VertexBuffer;
    dmGraphics::HUniformBuffer     m_Buffers[2];
    uint32_t                       m_FrameIndex;
    bool                           m_Restored;

    UniformBufferRestoreTest()
    : m_ShaderDesc(), m_Program(0), m_VertexDeclaration(0), m_VertexBuffer(0), m_FrameIndex(0), m_Restored(false)
    {
        m_Buffers[0] = m_Buffers[1] = 0;
    }

    void Initialize(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        if (dmGraphics::GetInstalledAdapterFamily() != dmGraphics::ADAPTER_FAMILY_OPENGL)
        {
            dmLogError("Uniform buffer restore test requires the OpenGL adapter");
            engine->m_Failed = true;
            return;
        }

        const char* vertex_source =
            "#version 330\n"
            "in vec2 pos;\n"
            "void main() { gl_Position = vec4(pos, 0.0, 1.0); }\n";
        const char* fragment_source =
            "#version 330\n"
            "layout(std140) uniform RestoreColors { vec4 color; vec4 tint; };\n"
            "out vec4 out_color;\n"
            "void main() { out_color = color + tint; }\n";
        AddShaderWithType(&m_ShaderDesc, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330,
                          (uint8_t*) vertex_source, strlen(vertex_source));
        AddShaderWithType(&m_ShaderDesc, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330,
                          (uint8_t*) fragment_source, strlen(fragment_source));
        dmGraphics::ShaderDesc::ResourceTypeInfo* colors = AddShaderType(&m_ShaderDesc, "RestoreColors");
        AddShaderTypeMember(&m_ShaderDesc, colors, "color", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4, 0, 1);
        AddShaderTypeMember(&m_ShaderDesc, colors, "tint", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4, sizeof(dmVMath::Vector4), 1);
        AddShaderResource(&m_ShaderDesc, "pos", dmGraphics::ShaderDesc::SHADER_TYPE_VEC2, 0, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);
        AddShaderResourceUniformBuffer(&m_ShaderDesc, "RestoreColors", 0, 0, 0, 2 * sizeof(dmVMath::Vector4));

        char error_buffer[1024] = {};
        m_Program = dmGraphics::NewProgram(context, &m_ShaderDesc, error_buffer, sizeof(error_buffer));
        if (!m_Program)
        {
            dmLogError("Uniform buffer restore test program creation failed: %s", error_buffer);
            engine->m_Failed = true;
            return;
        }

        dmGraphics::ShaderResourceMember members[2] = {};
        members[0].m_Name               = (char*) "color";
        members[0].m_NameHash           = dmHashString64("color");
        members[0].m_Type.m_ShaderType  = dmGraphics::ShaderDesc::SHADER_TYPE_VEC4;
        members[0].m_ElementCount       = 1;
        members[0].m_Offset             = 0;
        members[1]                      = members[0];
        members[1].m_Name               = (char*) "tint";
        members[1].m_NameHash           = dmHashString64("tint");
        members[1].m_Offset             = sizeof(dmVMath::Vector4);
        dmGraphics::ShaderResourceTypeInfo type = { (char*) "RestoreColors", dmHashString64("RestoreColors"), members, DM_ARRAY_SIZE(members) };
        dmGraphics::UniformBufferLayout layout = dmGraphics::GetUniformBufferLayout(0, &type, 1);

        const dmVMath::Vector4 contents[2][2] = {
            { dmVMath::Vector4(1, 0, 0, 1), dmVMath::Vector4(0, 0, 0, 0) },
            { dmVMath::Vector4(0, 1, 0, 1), dmVMath::Vector4(0, 0, 0, 0) },
        };
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(m_Buffers); ++i)
        {
            m_Buffers[i] = dmGraphics::NewUniformBuffer(context, layout, sizeof(contents[i]));
            dmGraphics::SetUniformBuffer(context, m_Buffers[i], 0, sizeof(contents[i]), contents[i]);
        }

        // The triangle covers the viewport
        const float vertices[] = { -1, -1, 3, -1, -1, 3 };
        m_VertexBuffer = dmGraphics::NewVertexBuffer(context, sizeof(vertices), vertices, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
        dmGraphics::HVertexStreamDeclaration streams = dmGraphics::NewVertexStreamDeclaration(context);
        dmGraphics::AddVertexStream(streams, "pos", 2, dmGraphics::TYPE_FLOAT, false);
        m_VertexDeclaration = dmGraphics::NewVertexDeclaration(context, streams);
        dmGraphics::DeleteVertexStreamDeclaration(streams);
    }

    void Execute(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        const uint32_t cell_width = dmGraphics::GetWindowWidth(context) / 2;
        dmGraphics::Clear(context, dmGraphics::BUFFER_TYPE_COLOR0_BIT, 0, 0, 0, 255, 1.0f, 0);
        dmGraphics::DisableState(context, dmGraphics::STATE_DEPTH_TEST);
        dmGraphics::DisableState(context, dmGraphics::STATE_CULL_FACE);
        dmGraphics::EnableProgram(context, m_Program);
        dmGraphics::EnableVertexBuffer(context, m_VertexBuffer, 0);
        dmGraphics::EnableVertexDeclaration(context, m_VertexDeclaration, 0, 0, m_Program);
        for (uint32_t cell = 0; cell < DM_ARRAY_SIZE(m_Buffers); ++cell)
        {
            dmGraphics::SetViewport(context, cell * cell_width, 0, cell_width, dmGraphics::GetWindowHeight(context));
            dmGraphics::EnableUniformBuffer(context, m_Buffers[cell], 0, 0);
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
        }
        dmGraphics::DisableVertexDeclaration(context, m_VertexDeclaration);
        dmGraphics::DisableVertexBuffer(context, m_VertexBuffer);
        dmGraphics::DisableProgram(context);

        // BGRA, as returned by ReadPixels()
        const uint8_t expected[2][4] = { { 0, 0, 255, 255 }, { (uint8_t) (m_Restored ? 255 : 0), 255, 0, 255 } };
        for (uint32_t cell = 0; cell < DM_ARRAY_SIZE(m_Buffers); ++cell)
        {
            uint8_t pixel[4] = {};
            dmGraphics::ReadPixels(context, cell * cell_width + cell_width / 2, dmGraphics::GetWindowHeight(context) / 2, 1, 1, pixel, sizeof(pixel));
            if (memcmp(pixel, expected[cell], sizeof(pixel)) != 0)
            {
                dmLogError("Uniform buffer restore frame %u, cell %u%s: expected %u,%u,%u,%u, got %u,%u,%u,%u",
                           m_FrameIndex, cell, m_Restored ? " after restore" : "",
                           expected[cell][0], expected[cell][1], expected[cell][2], expected[cell][3], pixel[0], pixel[1], pixel[2], pixel[3]);
                engine->m_Failed = true;
            }
        }
    }

    void AfterFlip(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        ++m_FrameIndex;
        if (m_FrameIndex == 2)
        {
            // The live desktop context keeps the old GL objects; only the handles are dropped, as on a WebGL loss
            dmGraphics::InvalidateGraphicsHandles(context);
            dmGraphics::RecreateGraphicsHandles(context);
            char error_buffer[1024] = {};
            if (!dmGraphics::ReloadProgram(context, m_Program, &m_ShaderDesc, error_buffer, sizeof(error_buffer)))
            {
                dmLogError("Uniform buffer restore test program reload failed: %s", error_buffer);
                engine->m_Failed = true;
            }
            const float vertices[] = { -1, -1, 3, -1, -1, 3 };
            dmGraphics::SetVertexBufferData(m_VertexBuffer, sizeof(vertices), vertices, dmGraphics::BUFFER_USAGE_STATIC_DRAW);

            const dmVMath::Vector4 tint(0, 0, 1, 0);
            dmGraphics::SetUniformBuffer(context, m_Buffers[1], sizeof(dmVMath::Vector4), sizeof(tint), &tint);
            m_Restored = true;
        }

        if (engine->m_Failed || m_FrameIndex == 4)
        {
            if (!engine->m_Failed)
            {
                dmLogInfo("Uniform buffer restore: content preserved across a simulated context loss");
            }
            engine->m_Running = 0;
        }
    }

    void OnGraphicsClosing(EngineCtx* engine) override
    {
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(m_Buffers); ++i)
        {
            if (m_Buffers[i])
            {
                dmGraphics::DeleteUniformBuffer(engine->m_GraphicsContext, m_Buffers[i]);
            }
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
            dmGraphics::DeleteProgram(engine->m_GraphicsContext, m_Program);
        }
        DeleteShaderDesc(&m_ShaderDesc);
    }
};

#if defined(DM_TEST_APP_GRAPHICS_HAS_OPENGL)
// The simulated loss leaves GL errors behind
static void DrainGLErrors()
{
    while (glGetError() != GL_NO_ERROR)
    {
    }
}

#ifndef APIENTRY
#define APIENTRY
#endif

// The platform GL headers don't declare functions newer than GL 1.1 everywhere
template <typename T>
static void LoadGLFunction(dmGraphics::HContext context, const char* name, T* function)
{
    *function = (T) dmPlatform::GetProcAddress(dmGraphics::GetWindow(context), name);
    if (!*function)
    {
        dmLogFatal("Could not find GL function '%s'", name);
        abort();
    }
}

// Reads the first texel of a texture level. The layer is for GL_TEXTURE_2D_ARRAY and GL_TEXTURE_3D.
static void ReadTextureLevel(dmGraphics::HContext context, dmGraphics::HTexture texture, GLenum target, GLint level, GLint layer, uint8_t pixel[4])
{
    void (APIENTRY* gen_framebuffers)(GLsizei, GLuint*);
    void (APIENTRY* bind_framebuffer)(GLenum, GLuint);
    void (APIENTRY* delete_framebuffers)(GLsizei, const GLuint*);
    GLenum (APIENTRY* check_framebuffer_status)(GLenum);
    LoadGLFunction(context, "glCheckFramebufferStatus", &check_framebuffer_status);
    LoadGLFunction(context, "glGenFramebuffers", &gen_framebuffers);
    LoadGLFunction(context, "glBindFramebuffer", &bind_framebuffer);
    LoadGLFunction(context, "glDeleteFramebuffers", &delete_framebuffers);

    void* handle = 0;
    dmGraphics::GetTextureHandle(texture, &handle);
    GLuint gl_texture = *(GLuint*) handle;

    // Without all its mips, a texture can only be attached with its base level (Mesa checks it)
    const bool is_cube = target >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && target <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z;
    const GLenum bind_target = is_cube ? GL_TEXTURE_CUBE_MAP : target;
    GLint previous_texture = 0;
    GLint previous_base_level = 0;
    glGetIntegerv(is_cube ? GL_TEXTURE_BINDING_CUBE_MAP : target == GL_TEXTURE_2D_ARRAY ? GL_TEXTURE_BINDING_2D_ARRAY : target == GL_TEXTURE_3D ? GL_TEXTURE_BINDING_3D : GL_TEXTURE_BINDING_2D, &previous_texture);
    glBindTexture(bind_target, gl_texture);
    glGetTexParameteriv(bind_target, GL_TEXTURE_BASE_LEVEL, &previous_base_level);
    glTexParameteri(bind_target, GL_TEXTURE_BASE_LEVEL, level);

    GLuint fbo = 0;
    GLint previous_fbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous_fbo);
    gen_framebuffers(1, &fbo);
    bind_framebuffer(GL_FRAMEBUFFER, fbo);
    if (target == GL_TEXTURE_2D_ARRAY || target == GL_TEXTURE_3D)
    {
        void (APIENTRY* framebuffer_texture_layer)(GLenum, GLenum, GLuint, GLint, GLint);
        LoadGLFunction(context, "glFramebufferTextureLayer", &framebuffer_texture_layer);
        framebuffer_texture_layer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, gl_texture, level, layer);
    }
    else
    {
        void (APIENTRY* framebuffer_texture_2d)(GLenum, GLenum, GLenum, GLuint, GLint);
        LoadGLFunction(context, "glFramebufferTexture2D", &framebuffer_texture_2d);
        framebuffer_texture_2d(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, target, gl_texture, level);
    }
    memset(pixel, 0, 4);
    GLenum status = check_framebuffer_status(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE)
    {
        dmLogError("Can't read texture level %d: framebuffer status 0x%x", level, status);
    }
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    bind_framebuffer(GL_FRAMEBUFFER, previous_fbo);
    delete_framebuffers(1, &fbo);
    glTexParameteri(bind_target, GL_TEXTURE_BASE_LEVEL, previous_base_level);
    glBindTexture(bind_target, previous_texture);
    DrainGLErrors();
}

// Run with "opengl pipeline-state-restore". A restored context starts with the GL default state, so blending
// enabled before the loss must be enabled again before the first draw after the restore, and the viewport and the
// polygon offset must be set again even if the game set them only once. Guards against the applied state cache
// skipping glEnable(GL_BLEND), which drew transparent objects opaque after a WebGL restore, and against state that
// is set past that cache and stayed at the GL defaults.
struct PipelineStateRestoreTest : ITest
{
    dmGraphics::ShaderDesc         m_ShaderDesc;
    dmGraphics::HProgram           m_Program;
    dmGraphics::HVertexDeclaration m_VertexDeclaration;
    dmGraphics::HVertexBuffer      m_VertexBuffer;
    uint32_t                       m_FrameIndex;
    bool                           m_Restored;

    PipelineStateRestoreTest()
    : m_ShaderDesc(), m_Program(0), m_VertexDeclaration(0), m_VertexBuffer(0), m_FrameIndex(0), m_Restored(false)
    {
    }

    void Initialize(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        if (dmGraphics::GetInstalledAdapterFamily() != dmGraphics::ADAPTER_FAMILY_OPENGL)
        {
            dmLogError("Pipeline state restore test requires the OpenGL adapter");
            engine->m_Failed = true;
            return;
        }

        const char* vertex_source =
            "#version 330\n"
            "in vec2 pos;\n"
            "void main() { gl_Position = vec4(pos, 0.0, 1.0); }\n";
        const char* fragment_source =
            "#version 330\n"
            "out vec4 out_color;\n"
            "void main() { out_color = vec4(1.0, 1.0, 1.0, 0.5); }\n";
        AddShaderWithType(&m_ShaderDesc, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330,
                          (uint8_t*) vertex_source, strlen(vertex_source));
        AddShaderWithType(&m_ShaderDesc, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330,
                          (uint8_t*) fragment_source, strlen(fragment_source));
        AddShaderResource(&m_ShaderDesc, "pos", dmGraphics::ShaderDesc::SHADER_TYPE_VEC2, 0, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);

        char error_buffer[1024] = {};
        m_Program = dmGraphics::NewProgram(context, &m_ShaderDesc, error_buffer, sizeof(error_buffer));
        if (!m_Program)
        {
            dmLogError("Pipeline state restore test program creation failed: %s", error_buffer);
            engine->m_Failed = true;
            return;
        }

        // The triangle covers the viewport
        const float vertices[] = { -1, -1, 3, -1, -1, 3 };
        m_VertexBuffer = dmGraphics::NewVertexBuffer(context, sizeof(vertices), vertices, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
        dmGraphics::HVertexStreamDeclaration streams = dmGraphics::NewVertexStreamDeclaration(context);
        dmGraphics::AddVertexStream(streams, "pos", 2, dmGraphics::TYPE_FLOAT, false);
        m_VertexDeclaration = dmGraphics::NewVertexDeclaration(context, streams);
        dmGraphics::DeleteVertexStreamDeclaration(streams);

        // Set only once
        dmGraphics::SetViewport(context, 1, 2, dmGraphics::GetWindowWidth(context) - 1, dmGraphics::GetWindowHeight(context) - 2);
        dmGraphics::SetPolygonOffset(context, 1.0f, 2.0f);
    }

    static void CheckStateSetOnce(EngineCtx* engine)
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        GLint viewport[4] = {};
        float factor = 0.0f;
        float units = 0.0f;
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetFloatv(GL_POLYGON_OFFSET_FACTOR, &factor);
        glGetFloatv(GL_POLYGON_OFFSET_UNITS, &units);
        if (viewport[0] != 1 || viewport[1] != 2 || viewport[2] != (GLint) dmGraphics::GetWindowWidth(context) - 1 ||
            viewport[3] != (GLint) dmGraphics::GetWindowHeight(context) - 2 || factor != 1.0f || units != 2.0f)
        {
            dmLogError("Pipeline state restore: got viewport %d,%d,%d,%d and polygon offset %f,%f", viewport[0], viewport[1], viewport[2], viewport[3], factor, units);
            engine->m_Failed = true;
        }
    }

    void Execute(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        CheckStateSetOnce(engine);
        dmGraphics::Clear(context, dmGraphics::BUFFER_TYPE_COLOR0_BIT, 0, 0, 0, 255, 1.0f, 0);
        dmGraphics::DisableState(context, dmGraphics::STATE_DEPTH_TEST);
        dmGraphics::DisableState(context, dmGraphics::STATE_CULL_FACE);
        dmGraphics::EnableState(context, dmGraphics::STATE_BLEND);
        dmGraphics::SetBlendFunc(context, dmGraphics::BLEND_FACTOR_SRC_ALPHA, dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA);
        dmGraphics::EnableProgram(context, m_Program);
        dmGraphics::EnableVertexBuffer(context, m_VertexBuffer, 0);
        dmGraphics::EnableVertexDeclaration(context, m_VertexDeclaration, 0, 0, m_Program);
        dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
        dmGraphics::DisableVertexDeclaration(context, m_VertexDeclaration);
        dmGraphics::DisableVertexBuffer(context, m_VertexBuffer);
        dmGraphics::DisableProgram(context);

        // Half of white blended over black
        uint8_t pixel[4] = {};
        dmGraphics::ReadPixels(context, dmGraphics::GetWindowWidth(context) / 2, dmGraphics::GetWindowHeight(context) / 2, 1, 1, pixel, sizeof(pixel));
        for (uint32_t i = 0; i < 3; ++i)
        {
            if (pixel[i] < 120 || pixel[i] > 136)
            {
                dmLogError("Pipeline state restore frame %u%s: expected a blended 128, got %u,%u,%u,%u",
                           m_FrameIndex, m_Restored ? " after restore" : "", pixel[0], pixel[1], pixel[2], pixel[3]);
                engine->m_Failed = true;
                break;
            }
        }
    }

    void AfterFlip(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        ++m_FrameIndex;
        if (m_FrameIndex == 2)
        {
            dmGraphics::InvalidateGraphicsHandles(context);

            // The live desktop context keeps its state, so reset it to the GL defaults as a restored context has it
            glDisable(GL_BLEND);
            glBlendFunc(GL_ONE, GL_ZERO);
            glViewport(0, 0, dmGraphics::GetWindowWidth(context), dmGraphics::GetWindowHeight(context));
            glPolygonOffset(0.0f, 0.0f);

            dmGraphics::RecreateGraphicsHandles(context);
            char error_buffer[1024] = {};
            if (!dmGraphics::ReloadProgram(context, m_Program, &m_ShaderDesc, error_buffer, sizeof(error_buffer)))
            {
                dmLogError("Pipeline state restore test program reload failed: %s", error_buffer);
                engine->m_Failed = true;
            }
            const float vertices[] = { -1, -1, 3, -1, -1, 3 };
            dmGraphics::SetVertexBufferData(m_VertexBuffer, sizeof(vertices), vertices, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
            m_Restored = true;
        }

        if (engine->m_Failed || m_FrameIndex == 4)
        {
            if (!engine->m_Failed)
            {
                dmLogInfo("Pipeline state restore: state applied again after a simulated context loss");
            }
            engine->m_Running = 0;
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
        if (m_Program)
        {
            dmGraphics::DeleteProgram(engine->m_GraphicsContext, m_Program);
        }
        DeleteShaderDesc(&m_ShaderDesc);
    }
};

// Run with "opengl texture-subupdate-restore". A texture whose GL object was lost with the context has no storage, so
// a sub-update has nothing to write into until the mip level is uploaded again. Verifies that such a sub-update is
// rejected and skipped, also for a mip level that the upload after the restore didn't allocate, and that it works again
// after a full upload of the level. Guards against glTexSubImage2D failing with GL_INVALID_OPERATION on a fresh
// texture after a WebGL restore.
// A whole page of a texture array is accepted then, as games can't upload all pages at once: verifies that it
// allocates its level with every page again, also for mip 1, compressed pages and a second loss, and that other
// sizes, formats and levels without an earlier upload are still rejected. Guards against runtime texture arrays
// that stay black after a restore.
// An RGB array with mips is stored as RGBA: verifies that a level restored page by page gets the storage format
// of the other levels, also when the other level was restored with a whole upload. Guards against an incomplete
// mip chain that samples black after a restore.
// An RGBA array restored with RGB pages only, starting with the last page: verifies that the first page is accepted
// like any RGB page and allocates the level as RGBA. Guards against arrays that a game can only restore if it
// uploads a page in the format of the array first.
struct TextureSubUpdateRestoreTest : ITest
{
    dmGraphics::HTexture m_Texture;

    TextureSubUpdateRestoreTest() : m_Texture(0)
    {
    }

    static dmGraphics::TextureParams MakeParams(const uint8_t* data, uint32_t size, bool sub_update, uint8_t mip)
    {
        uint32_t level_size = 4 >> mip;
        dmGraphics::TextureParams params;
        params.m_Format    = dmGraphics::TEXTURE_FORMAT_RGBA;
        params.m_Data      = data;
        params.m_DataSize  = size;
        params.m_MipMap    = mip;
        params.m_Width     = sub_update ? level_size / 2 : level_size;
        params.m_Height    = sub_update ? level_size / 2 : level_size;
        params.m_X         = sub_update ? 1 : 0;
        params.m_Y         = sub_update ? 1 : 0;
        params.m_SubUpdate = sub_update;
        params.m_MinFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
        params.m_MagFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
        return params;
    }

    void Check(EngineCtx* engine, bool condition, const char* message)
    {
        if (!condition)
        {
            dmLogError("Texture sub-update restore: %s", message);
            engine->m_Failed = true;
        }
    }

    void Initialize(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        if (dmGraphics::GetInstalledAdapterFamily() != dmGraphics::ADAPTER_FAMILY_OPENGL)
        {
            dmLogError("Texture sub-update restore test requires the OpenGL adapter");
            engine->m_Failed = true;
            return;
        }

        dmGraphics::TextureCreationParams creation_params;
        creation_params.m_Width          = 4;
        creation_params.m_Height         = 4;
        creation_params.m_OriginalWidth  = 4;
        creation_params.m_OriginalHeight = 4;
        creation_params.m_MipMapCount    = 2;
        m_Texture = dmGraphics::NewTexture(context, creation_params);

        uint8_t full[4 * 4 * 4] = {};
        uint8_t part[2 * 2 * 4] = {};
        dmGraphics::TextureParams full_params = MakeParams(full, sizeof(full), false, 0);
        dmGraphics::TextureParams part_params = MakeParams(part, sizeof(part), true, 0);
        dmGraphics::TextureParams mip1_full_params = MakeParams(full, 2 * 2 * 4, false, 1);
        dmGraphics::TextureParams mip1_part_params = MakeParams(part, 1 * 1 * 4, true, 1);
        dmGraphics::SetTexture(context, m_Texture, full_params);
        dmGraphics::SetTexture(context, m_Texture, mip1_full_params);
        Check(engine, dmGraphics::IsTextureUploadValid(context, m_Texture, part_params), "sub-update rejected before the loss");
        Check(engine, dmGraphics::IsTextureUploadValid(context, m_Texture, mip1_part_params), "mip 1 sub-update rejected before the loss");

        dmGraphics::InvalidateGraphicsHandles(context);
        dmGraphics::RecreateGraphicsHandles(context);
        DrainGLErrors();

        Check(engine, !dmGraphics::IsTextureUploadValid(context, m_Texture, part_params), "sub-update accepted without storage");
        dmGraphics::SetTexture(context, m_Texture, part_params);
        Check(engine, glGetError() == GL_NO_ERROR, "sub-update without storage raised a GL error");

        dmGraphics::SetTexture(context, m_Texture, full_params);
        Check(engine, dmGraphics::IsTextureUploadValid(context, m_Texture, part_params), "sub-update rejected after a full upload");
        dmGraphics::SetTexture(context, m_Texture, part_params);
        Check(engine, glGetError() == GL_NO_ERROR, "sub-update after a full upload raised a GL error");

        // The upload of mip 0 recreated the GL object, but mip 1 has no storage until it is uploaded too
        Check(engine, !dmGraphics::IsTextureUploadValid(context, m_Texture, mip1_part_params), "mip 1 sub-update accepted before mip 1 was uploaded");
        dmGraphics::SetTexture(context, m_Texture, mip1_part_params);
        Check(engine, glGetError() == GL_NO_ERROR, "mip 1 sub-update before mip 1 was uploaded raised a GL error");

        dmGraphics::SetTexture(context, m_Texture, mip1_full_params);
        dmGraphics::SetTexture(context, m_Texture, mip1_part_params);
        Check(engine, glGetError() == GL_NO_ERROR, "mip 1 sub-update after a full upload of mip 1 raised a GL error");

        CheckArray(engine, dmGraphics::TEXTURE_FORMAT_RGBA);
        if (dmGraphics::IsTextureFormatSupported(context, dmGraphics::TEXTURE_FORMAT_RGBA_BC3))
        {
            CheckArray(engine, dmGraphics::TEXTURE_FORMAT_RGBA_BC3);
        }
        CheckRgbArray(engine);
        CheckRgbPagesOfRgbaArray(engine);
    }

    void CheckRgbPagesOfRgbaArray(EngineCtx* engine)
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        dmGraphics::TextureCreationParams creation_params;
        creation_params.m_Type           = dmGraphics::TEXTURE_TYPE_2D_ARRAY;
        creation_params.m_Width          = ARRAY_SIZE;
        creation_params.m_Height         = ARRAY_SIZE;
        creation_params.m_OriginalWidth  = ARRAY_SIZE;
        creation_params.m_OriginalHeight = ARRAY_SIZE;
        creation_params.m_LayerCount     = ARRAY_PAGES;
        creation_params.m_MipMapCount    = 1;
        dmGraphics::HTexture texture = dmGraphics::NewTexture(context, creation_params);

        uint8_t data[ARRAY_SIZE * ARRAY_SIZE * 4 * ARRAY_PAGES];
        memset(data, 0x11, sizeof(data));
        dmGraphics::TextureParams params = MakePageParams(dmGraphics::TEXTURE_FORMAT_RGBA, data, 0, 0);
        params.m_DataSize   = ARRAY_SIZE * ARRAY_SIZE * 4;
        params.m_LayerCount = ARRAY_PAGES;
        params.m_SubUpdate  = false;
        dmGraphics::SetTexture(context, texture, params);
        const GLint format = GetArrayLevelFormat(context, texture, 0);

        dmGraphics::InvalidateGraphicsHandles(context);
        dmGraphics::RecreateGraphicsHandles(context);
        DrainGLErrors();

        for (int32_t page = ARRAY_PAGES - 1; page >= 0; --page)
        {
            memset(data, 0x31 + 8 * page, sizeof(data));
            dmGraphics::TextureParams page_params = MakePageParams(dmGraphics::TEXTURE_FORMAT_RGB, data, 0, (uint8_t) page);
            page_params.m_DataSize = ARRAY_SIZE * ARRAY_SIZE * 3;
            dmGraphics::SetTexture(context, texture, page_params);
        }
        Check(engine, glGetError() == GL_NO_ERROR, "RGB pages of an RGBA array after a loss raised a GL error");
        Check(engine, GetArrayLevelFormat(context, texture, 0) == format, "an RGBA array restored with RGB pages has another storage format");
        for (uint8_t page = 0; page < ARRAY_PAGES; ++page)
        {
            uint8_t pixel[4];
            ReadTextureLevel(context, texture, GL_TEXTURE_2D_ARRAY, 0, page, pixel);
            Check(engine, pixel[0] == 0x31 + 8 * page && pixel[3] == 255, "wrong content of an RGBA array page restored from RGB");
        }
        dmGraphics::DeleteTexture(context, texture);
    }

    static GLint GetArrayLevelFormat(dmGraphics::HContext context, dmGraphics::HTexture texture, GLint level)
    {
        void (APIENTRY* get_tex_level_parameteriv)(GLenum, GLint, GLenum, GLint*);
        LoadGLFunction(context, "glGetTexLevelParameteriv", &get_tex_level_parameteriv);
        void* handle = 0;
        dmGraphics::GetTextureHandle(texture, &handle);
        glBindTexture(GL_TEXTURE_2D_ARRAY, *(GLuint*) handle);
        GLint format = 0;
        get_tex_level_parameteriv(GL_TEXTURE_2D_ARRAY, level, GL_TEXTURE_INTERNAL_FORMAT, &format);
        glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
        return format;
    }

    void CheckRgbArray(EngineCtx* engine)
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        dmGraphics::TextureCreationParams creation_params;
        creation_params.m_Type           = dmGraphics::TEXTURE_TYPE_2D_ARRAY;
        creation_params.m_Width          = ARRAY_SIZE;
        creation_params.m_Height         = ARRAY_SIZE;
        creation_params.m_OriginalWidth  = ARRAY_SIZE;
        creation_params.m_OriginalHeight = ARRAY_SIZE;
        creation_params.m_LayerCount     = ARRAY_PAGES;
        creation_params.m_MipMapCount    = 2;
        dmGraphics::HTexture texture = dmGraphics::NewTexture(context, creation_params);

        uint8_t data[ARRAY_SIZE * ARRAY_SIZE * 3 * ARRAY_PAGES];
        memset(data, 0x11, sizeof(data));
        for (uint8_t mip = 0; mip < 2; ++mip)
        {
            dmGraphics::TextureParams params = MakePageParams(dmGraphics::TEXTURE_FORMAT_RGB, data, mip, 0);
            params.m_DataSize   = (ARRAY_SIZE >> mip) * (ARRAY_SIZE >> mip) * 3;
            params.m_LayerCount = ARRAY_PAGES;
            params.m_SubUpdate  = false;
            dmGraphics::SetTexture(context, texture, params);
        }
        const GLint formats[2] = { GetArrayLevelFormat(context, texture, 0), GetArrayLevelFormat(context, texture, 1) };

        for (uint8_t loss = 0; loss < 2; ++loss)
        {
            dmGraphics::InvalidateGraphicsHandles(context);
            dmGraphics::RecreateGraphicsHandles(context);
            DrainGLErrors();

            // The first loss restores mip 0 with a whole upload, the second one page by page
            for (uint8_t mip = 0; mip < 2; ++mip)
            {
                const uint8_t value = (uint8_t) (0x21 + 16 * loss + 4 * mip);
                memset(data, value, sizeof(data));
                if (loss == 0 && mip == 0)
                {
                    dmGraphics::TextureParams params = MakePageParams(dmGraphics::TEXTURE_FORMAT_RGB, data, 0, 0);
                    params.m_DataSize   = ARRAY_SIZE * ARRAY_SIZE * 3;
                    params.m_LayerCount = ARRAY_PAGES;
                    params.m_SubUpdate  = false;
                    dmGraphics::SetTexture(context, texture, params);
                }
                else
                {
                    for (uint8_t page = 0; page < ARRAY_PAGES; ++page)
                    {
                        dmGraphics::TextureParams params = MakePageParams(dmGraphics::TEXTURE_FORMAT_RGB, data, mip, page);
                        params.m_DataSize = (ARRAY_SIZE >> mip) * (ARRAY_SIZE >> mip) * 3;
                        dmGraphics::SetTexture(context, texture, params);
                    }
                }
                Check(engine, glGetError() == GL_NO_ERROR, "RGB array upload after a loss raised a GL error");
                Check(engine, GetArrayLevelFormat(context, texture, mip) == formats[mip], "a restored RGB array level has another storage format");
                for (uint8_t page = 0; page < ARRAY_PAGES; ++page)
                {
                    uint8_t pixel[4];
                    ReadTextureLevel(context, texture, GL_TEXTURE_2D_ARRAY, mip, page, pixel);
                    Check(engine, pixel[0] == value && pixel[3] == 255, "wrong content of a restored RGB array page");
                }
            }
        }
        dmGraphics::DeleteTexture(context, texture);
    }

    enum { ARRAY_SIZE = 8, ARRAY_PAGES = 3 };

    static dmGraphics::TextureParams MakePageParams(dmGraphics::TextureFormat format, const uint8_t* data, uint8_t mip, uint8_t page)
    {
        uint32_t level_size = ARRAY_SIZE >> mip;
        dmGraphics::TextureParams params = MakeParams(data, 0, false, 0);
        params.m_Format     = format;
        params.m_DataSize   = level_size * level_size * (format == dmGraphics::TEXTURE_FORMAT_RGBA ? 4 : 1);
        params.m_MipMap     = mip;
        params.m_Width      = level_size;
        params.m_Height     = level_size;
        params.m_Slice      = page;
        params.m_LayerCount = 1;
        params.m_SubUpdate  = true;
        return params;
    }

    void CheckPages(EngineCtx* engine, dmGraphics::HTexture texture, dmGraphics::TextureFormat format, uint8_t mip, const uint8_t* expected)
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        if (format == dmGraphics::TEXTURE_FORMAT_RGBA)
        {
            // The content of an uncompressed page without an upload is undefined outside WebGL
            for (uint8_t page = 1; page < ARRAY_PAGES; ++page)
            {
                uint8_t pixel[4];
                ReadTextureLevel(context, texture, GL_TEXTURE_2D_ARRAY, mip, page, pixel);
                Check(engine, pixel[0] == expected[page] && pixel[3] == expected[page], "wrong content of a restored array page");
            }
            return;
        }

        void (APIENTRY* get_compressed_tex_image)(GLenum, GLint, void*);
        LoadGLFunction(context, "glGetCompressedTexImage", &get_compressed_tex_image);
        const uint32_t page_size = MakePageParams(format, 0, mip, 0).m_DataSize;
        uint8_t pages[ARRAY_SIZE * ARRAY_SIZE * ARRAY_PAGES];
        memset(pages, 0xff, sizeof(pages));
        void* handle = 0;
        dmGraphics::GetTextureHandle(texture, &handle);
        glBindTexture(GL_TEXTURE_2D_ARRAY, *(GLuint*) handle);
        get_compressed_tex_image(GL_TEXTURE_2D_ARRAY, mip, pages);
        glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
        for (uint8_t page = 0; page < ARRAY_PAGES; ++page)
        {
            const uint8_t* data = pages + page * page_size;
            Check(engine, data[0] == expected[page] && data[page_size - 1] == expected[page], "wrong content of a restored compressed array page");
        }
        Check(engine, glGetError() == GL_NO_ERROR, "reading a restored compressed array raised a GL error");
    }

    void CheckArray(EngineCtx* engine, dmGraphics::TextureFormat format)
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        dmGraphics::TextureCreationParams creation_params;
        creation_params.m_Type           = dmGraphics::TEXTURE_TYPE_2D_ARRAY;
        creation_params.m_Width          = ARRAY_SIZE;
        creation_params.m_Height         = ARRAY_SIZE;
        creation_params.m_OriginalWidth  = ARRAY_SIZE;
        creation_params.m_OriginalHeight = ARRAY_SIZE;
        creation_params.m_LayerCount     = ARRAY_PAGES;
        creation_params.m_MipMapCount    = 3;
        dmGraphics::HTexture texture = dmGraphics::NewTexture(context, creation_params);

        uint8_t data[ARRAY_SIZE * ARRAY_SIZE * 4 * ARRAY_PAGES];
        memset(data, 0x11, sizeof(data));
        for (uint8_t mip = 0; mip < 2; ++mip)
        {
            dmGraphics::TextureParams params = MakePageParams(format, data, mip, 0);
            params.m_LayerCount = ARRAY_PAGES;
            params.m_SubUpdate  = false;
            dmGraphics::SetTexture(context, texture, params);
        }

        for (uint8_t loss = 0; loss < 2; ++loss)
        {
            dmGraphics::InvalidateGraphicsHandles(context);
            dmGraphics::RecreateGraphicsHandles(context);
            DrainGLErrors();

            dmGraphics::TextureParams part = MakePageParams(format, data, 0, 1);
            part.m_Width /= 2;
            part.m_DataSize /= 2;
            dmGraphics::TextureParams moved = part;
            moved.m_X = part.m_Width;
            dmGraphics::TextureParams other_format = MakePageParams(format, data, 0, 1);
            // An integer format, which no backend converts into this storage
            other_format.m_Format = dmGraphics::TEXTURE_FORMAT_RGBA32UI;
            dmGraphics::SetTexture(context, texture, part);
            dmGraphics::SetTexture(context, texture, moved);
            dmGraphics::SetTexture(context, texture, other_format);
            dmGraphics::SetTexture(context, texture, MakePageParams(format, data, 0, ARRAY_PAGES));
            dmGraphics::SetTexture(context, texture, MakePageParams(format, data, 2, 0));
            void* handle = 0;
            dmGraphics::GetTextureHandle(texture, &handle);
            Check(engine, *(GLuint*) handle == 0, "an upload that isn't a page of a lost level created the array again");

            for (uint8_t mip = 0; mip < 2; ++mip)
            {
                const uint8_t expected[ARRAY_PAGES] = { 0, (uint8_t) (0x21 + loss + 16 * mip), (uint8_t) (0x51 + loss + 16 * mip) };
                for (uint8_t page = 1; page < ARRAY_PAGES; ++page)
                {
                    memset(data, expected[page], sizeof(data));
                    dmGraphics::SetTexture(context, texture, MakePageParams(format, data, mip, page));
                }
                Check(engine, glGetError() == GL_NO_ERROR, "array page upload after a loss raised a GL error");
                CheckPages(engine, texture, format, mip, expected);
            }
            dmGraphics::SetTexture(context, texture, part);
            dmGraphics::SetTexture(context, texture, MakePageParams(format, data, 2, 0));
            Check(engine, glGetError() == GL_NO_ERROR, "sub-update of a restored array raised a GL error");
        }
        dmGraphics::DeleteTexture(context, texture);
    }

    void AfterFlip(EngineCtx* engine) override
    {
        if (!engine->m_Failed)
        {
            dmLogInfo("Texture sub-update restore: sub-updates wait for a full upload after a simulated context loss");
        }
        engine->m_Running = 0;
    }

    void OnGraphicsClosing(EngineCtx* engine) override
    {
        if (m_Texture)
        {
            dmGraphics::DeleteTexture(engine->m_GraphicsContext, m_Texture);
        }
    }
};

// Run with "opengl program-created-while-lost". A program can't be compiled while the context is lost, but a
// collection loaded then still creates its shaders and the materials built from them. Verifies that the program
// is then described from the shader reflection with every uniform and attribute the linked program reports, under
// the same names (also for a named uniform block, and for blocks declared as plain uniforms without uniform buffer
// support, as on WebGL1), with the element count of a sampler array, and with a sampler per page for a texture
// array in the shader variant for contexts without texture arrays (also with the longest names), that it ignores constants and draws until its reload, as does a
// program the restore didn't reload, that the reload after the restore links it, and that a vertex declaration bound
// to it before the reload gets the linked attribute locations. Guards against proxy loads failing during a WebGL
// context loss, against materials created then missing constants or samplers or keeping constants the linked program
// names differently, against draws with unrestored programs asserting on GL errors, and against vertex attributes
// left unbound after the reload.
struct ProgramCreatedWhileLostTest : ITest
{
    static void BuildShaderDesc(dmGraphics::ShaderDesc* desc, const char* fragment_source)
    {
        const char* vertex_source =
            "#version 330\n"
            "in vec2 pos;\n"
            "in vec2 uv;\n"
            "in vec4 unused_input;\n"
            "out vec2 var_uv;\n"
            "void main() { var_uv = uv; gl_Position = vec4(pos, 0.0, 1.0); }\n";
        AddShaderWithType(desc, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330,
                          (uint8_t*) vertex_source, strlen(vertex_source));
        AddShaderWithType(desc, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330,
                          (uint8_t*) fragment_source, strlen(fragment_source));

        dmGraphics::ShaderDesc::ResourceTypeInfo* light = AddShaderType(desc, "Light");
        AddShaderTypeMember(desc, light, "color", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4, 0, 1);
        AddShaderTypeMember(desc, light, "params", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4, 16, 1);
        dmGraphics::ShaderDesc::ResourceTypeInfo* block = AddShaderType(desc, "LostUniforms");
        AddShaderTypeMember(desc, block, "tint", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4, 0, 1);
        AddShaderTypeMember(desc, block, "view", dmGraphics::ShaderDesc::SHADER_TYPE_MAT4, 16, 1);
        AddShaderTypeMember(desc, block, "lights", 0, 80, 2);
        dmGraphics::ShaderDesc::ResourceTypeInfo* named_block = AddShaderType(desc, "LostMaterial");
        AddShaderTypeMember(desc, named_block, "shade", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4, 0, 1);

        uint8_t vertex = dmGraphics::SHADER_STAGE_FLAG_VERTEX;
        uint8_t fragment = dmGraphics::SHADER_STAGE_FLAG_FRAGMENT;
        AddShaderResource(desc, "pos", dmGraphics::ShaderDesc::SHADER_TYPE_VEC2, 0, 0, BINDING_TYPE_INPUT, vertex);
        AddShaderResource(desc, "uv", dmGraphics::ShaderDesc::SHADER_TYPE_VEC2, 1, 0, BINDING_TYPE_INPUT, vertex);
        // The reflection keeps what the shader declares, the driver drops what it doesn't use
        AddShaderResource(desc, "unused_input", dmGraphics::ShaderDesc::SHADER_TYPE_VEC4, 2, 0, BINDING_TYPE_INPUT, vertex);
        AddShaderResource(desc, "unused_tex", dmGraphics::ShaderDesc::SHADER_TYPE_TEXTURE2D, -1, 3, 0, BINDING_TYPE_TEXTURE, 0, fragment);
        AddShaderResource(desc, "unused_tex_separated", dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER, -1, 4, 0, BINDING_TYPE_TEXTURE, 0, fragment);
        AddShaderResource(desc, "LostUniforms", (dmGraphics::ShaderDesc::ShaderDataType) -1, 1, 0, 0, BINDING_TYPE_UNIFORM_BUFFER, 144, fragment);
        AddShaderResource(desc, "LostMaterial", (dmGraphics::ShaderDesc::ShaderDataType) -1, 2, 5, 0, BINDING_TYPE_UNIFORM_BUFFER, 16, fragment);
        dmGraphics::ShaderDesc::ResourceBinding& named_binding = desc->m_Reflection.m_UniformBuffers[desc->m_Reflection.m_UniformBuffers.m_Count - 1];
        named_binding.m_InstanceName     = "material";
        named_binding.m_InstanceNameHash = dmHashString64("material");
        // The texture and the sampler apart, as the shader builder describes them for the backends that need it
        AddShaderResource(desc, "tex", dmGraphics::ShaderDesc::SHADER_TYPE_TEXTURE2D, -1, 1, 0, BINDING_TYPE_TEXTURE, 0, fragment);
        AddShaderResource(desc, "tex_separated", dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER, -1, 2, 0, BINDING_TYPE_TEXTURE, 0, fragment);
    }

    static void Describe(dmGraphics::HProgram program, dmArray<uint64_t>& out)
    {
        uint32_t uniform_count = dmGraphics::GetUniformCount(program);
        uint32_t attribute_count = dmGraphics::GetAttributeCount(program);
        out.SetCapacity(uniform_count + attribute_count);
        for (uint32_t i = 0; i < uniform_count; ++i)
        {
            dmGraphics::Uniform uniform;
            dmGraphics::GetUniform(program, i, &uniform);
            if (uniform.m_Location != dmGraphics::INVALID_UNIFORM_LOCATION)
            {
                out.Push(uniform.m_NameHash ^ ((uint64_t) uniform.m_Type << 56) ^ ((uint64_t) uniform.m_Count << 48));
            }
        }
        for (uint32_t i = 0; i < attribute_count; ++i)
        {
            dmhash_t name_hash;
            dmGraphics::Type type;
            uint32_t element_count, num_values;
            int32_t location;
            dmGraphics::GetAttribute(program, i, &name_hash, &type, &element_count, &num_values, &location);
            out.Push(name_hash ^ ((uint64_t) type << 56) ^ ((uint64_t) element_count << 48) ^ 1);
        }
        std::sort(out.Begin(), out.End());
    }

    // Fails on the GL error of a uniform set or draw made without a linked program
    static void DrawUnlinked(dmGraphics::HContext context, dmGraphics::HProgram program)
    {
        const dmVMath::Vector4 tint(1.0f);
        dmGraphics::EnableProgram(context, program);
        DrainGLErrors();
        for (uint32_t i = 0; i < dmGraphics::GetUniformCount(program); ++i)
        {
            dmGraphics::Uniform uniform;
            dmGraphics::GetUniform(program, i, &uniform);
            if (uniform.m_Type == dmGraphics::TYPE_FLOAT_VEC4)
            {
                dmGraphics::SetConstantV4(context, &tint, 1, uniform.m_Location);
            }
        }
        dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
        dmGraphics::DisableProgram(context);
    }

    static int32_t GetAttributeLocation(dmGraphics::HProgram program, dmhash_t name)
    {
        for (uint32_t i = 0; i < dmGraphics::GetAttributeCount(program); ++i)
        {
            dmhash_t name_hash;
            dmGraphics::Type type;
            uint32_t element_count, num_values;
            int32_t location;
            dmGraphics::GetAttribute(program, i, &name_hash, &type, &element_count, &num_values, &location);
            if (name_hash == name)
            {
                return location;
            }
        }
        return -1;
    }

    static bool Equal(dmArray<uint64_t>& a, dmArray<uint64_t>& b)
    {
        return a.Size() == b.Size() && memcmp(a.Begin(), b.Begin(), a.Size() * sizeof(uint64_t)) == 0;
    }

    static bool Includes(dmArray<uint64_t>& a, dmArray<uint64_t>& b)
    {
        return std::includes(a.Begin(), a.End(), b.Begin(), b.End());
    }

    // Compares the placeholder with the linked program, also the uniforms the driver dropped are left over
    static bool CheckDescription(dmGraphics::HProgram linked, dmGraphics::HProgram placeholder, const char* label)
    {
        dmArray<uint64_t> linked_description, placeholder_description;
        Describe(linked, linked_description);
        Describe(placeholder, placeholder_description);
        if (!Includes(placeholder_description, linked_description) || placeholder_description.Size() != linked_description.Size() + 2)
        {
            dmLogError("Program created while lost (%s): %u uniforms and attributes described, the linked program has %u and 2 unused",
                       label, placeholder_description.Size(), linked_description.Size());
            return false;
        }
        return true;
    }

    // Without uniform buffers (WebGL1), the shader builder declares the uniform blocks as plain struct uniforms
    static bool CheckPlainUniformNames(dmGraphics::HContext context)
    {
        const char* fragment_source =
            "#version 330\n"
            "struct Light { vec4 color; vec4 params; };\n"
            "struct LostUniforms { vec4 tint; mat4 view; Light lights[2]; };\n"
            "struct LostMaterial { vec4 shade; };\n"
            "uniform LostUniforms _25;\n"
            "uniform LostMaterial material;\n"
            "uniform sampler2D tex;\n"
            "uniform sampler2D unused_tex;\n"
            "in vec2 var_uv;\n"
            "out vec4 out_color;\n"
            "void main() { out_color = _25.view * _25.tint * texture(tex, var_uv) + _25.lights[0].color + _25.lights[1].params + material.shade; }\n";
        dmGraphics::OpenGLContext* gl_context = (dmGraphics::OpenGLContext*) context;
        uint32_t is_gles3 = gl_context->m_IsGles3Version;
        gl_context->m_IsGles3Version = 0;

        dmGraphics::ShaderDesc desc = {};
        BuildShaderDesc(&desc, fragment_source);
        dmGraphics::ShaderDesc lost_desc = {};
        BuildShaderDesc(&lost_desc, "not compiled while the context is lost");
        char error_buffer[1024] = {};
        dmGraphics::HProgram linked = dmGraphics::NewProgram(context, &desc, error_buffer, sizeof(error_buffer));
        dmGraphics::SetContextLost(context, true);
        dmGraphics::HProgram placeholder = dmGraphics::NewProgram(context, &lost_desc, error_buffer, sizeof(error_buffer));
        dmGraphics::SetContextLost(context, false);

        bool ok = linked && placeholder;
        if (!ok)
        {
            dmLogError("Program created while lost (plain uniforms): linked %d, placeholder %d: %s", linked != 0, placeholder != 0, error_buffer);
        }
        else
        {
            ok = CheckDescription(linked, placeholder, "plain uniforms");
        }

        if (linked)
        {
            dmGraphics::DeleteProgram(context, linked);
        }
        if (placeholder)
        {
            dmGraphics::DeleteProgram(context, placeholder);
        }
        gl_context->m_IsGles3Version = is_gles3;
        DrainGLErrors();
        DeleteShaderDesc(&desc);
        DeleteShaderDesc(&lost_desc);
        return ok;
    }

    // The placeholder describes the sampler uniforms like the linked program, and a material built from it finds its
    // samplers again in the program the reload links
    static bool CheckSamplers(dmGraphics::HContext context, const char* label, const char* linked_fragment, const char* variant_fragment,
                                 const char** names, const dmGraphics::ShaderDesc::ShaderDataType* types, const uint32_t* element_counts, uint32_t count,
                                 bool has_unused_page)
    {
        const char* vertex_source =
            "#version 330\n"
            "in vec2 pos;\n"
            "out vec2 var_uv;\n"
            "void main() { var_uv = pos; gl_Position = vec4(pos, 0.0, 1.0); }\n";
        dmGraphics::ShaderDesc desc = {};
        AddShaderWithType(&desc, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, (uint8_t*) vertex_source, strlen(vertex_source));
        AddShaderWithType(&desc, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, (uint8_t*) linked_fragment, strlen(linked_fragment));
        if (variant_fragment)
        {
            AddShaderWithType(&desc, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330, (uint8_t*) variant_fragment, strlen(variant_fragment));
            desc.m_Shaders.m_Data[desc.m_Shaders.m_Count - 1].m_VariantTextureArray = true;
        }
        AddShaderResource(&desc, "pos", dmGraphics::ShaderDesc::SHADER_TYPE_VEC2, 0, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);
        for (uint32_t i = 0; i < count; ++i)
        {
            AddShaderResource(&desc, names[i], types[i], -1, i, 0, BINDING_TYPE_TEXTURE, 0, dmGraphics::SHADER_STAGE_FLAG_FRAGMENT);
            desc.m_Reflection.m_Textures.m_Data[desc.m_Reflection.m_Textures.m_Count - 1].m_ElementCount = element_counts[i];
        }

        dmGraphics::OpenGLContext* gl_context = (dmGraphics::OpenGLContext*) context;
        uint32_t features = gl_context->m_BaseContext.m_ContextFeatureSupport;
        if (variant_fragment)
        {
            // As on WebGL1: without texture arrays the texture-array fallback variant is selected
            gl_context->m_BaseContext.m_ContextFeatureSupport &= ~(1 << dmGraphics::CONTEXT_FEATURE_TEXTURE_ARRAY);
        }

        char error_buffer[1024] = {};
        dmGraphics::HProgram linked = dmGraphics::NewProgram(context, &desc, error_buffer, sizeof(error_buffer));
        dmGraphics::SetContextLost(context, true);
        dmGraphics::HProgram placeholder = dmGraphics::NewProgram(context, &desc, error_buffer, sizeof(error_buffer));
        dmGraphics::SetContextLost(context, false);

        bool ok = linked && placeholder;
        if (!ok)
        {
            dmLogError("Program created while lost (%s): linked %d placeholder %d: %s", label, linked != 0, placeholder != 0, error_buffer);
        }
        else
        {
            dmArray<uint64_t> linked_description, placeholder_description;
            Describe(linked, linked_description);
            Describe(placeholder, placeholder_description);
            // Some drivers drop the sampler of an unused page, which the placeholder can't know
            if (!(has_unused_page ? Includes(placeholder_description, linked_description) : Equal(linked_description, placeholder_description)))
            {
                dmLogError("Program created while lost (%s): the placeholder describes the uniforms differently from the linked program", label);
                ok = false;
            }

            // The samplers a material creates from the placeholder, looked up again after the reload links it
            dmArray<dmhash_t> sampler_names;
            sampler_names.SetCapacity(dmGraphics::GetUniformCount(placeholder));
            for (uint32_t i = 0; i < dmGraphics::GetUniformCount(placeholder); ++i)
            {
                dmGraphics::Uniform uniform;
                dmGraphics::GetUniform(placeholder, i, &uniform);
                if (dmGraphics::IsTypeTextureType(uniform.m_Type))
                {
                    sampler_names.Push(uniform.m_NameHash);
                }
            }
            if (!dmGraphics::ReloadProgram(context, placeholder, &desc, error_buffer, sizeof(error_buffer)))
            {
                dmLogError("Program created while lost (%s): reload failed: %s", label, error_buffer);
                ok = false;
            }
            for (uint32_t s = 0; s < sampler_names.Size(); ++s)
            {
                bool found = false;
                for (uint32_t i = 0; i < dmGraphics::GetUniformCount(placeholder); ++i)
                {
                    dmGraphics::Uniform uniform;
                    dmGraphics::GetUniform(placeholder, i, &uniform);
                    found |= uniform.m_NameHash == sampler_names[s] && uniform.m_Location != dmGraphics::INVALID_UNIFORM_LOCATION;
                }
                if (!found && !has_unused_page)
                {
                    dmLogError("Program created while lost (%s): sampler '%s' of the placeholder doesn't exist in the program its reload linked", label, dmHashReverseSafe64(sampler_names[s]));
                    ok = false;
                }
            }
        }
        if (linked)
        {
            dmGraphics::DeleteProgram(context, linked);
        }
        if (placeholder)
        {
            dmGraphics::DeleteProgram(context, placeholder);
        }
        gl_context->m_BaseContext.m_ContextFeatureSupport = features;
        DrainGLErrors();
        DeleteShaderDesc(&desc);
        return ok;
    }

    static bool CheckSamplerUniforms(dmGraphics::HContext context)
    {
        typedef dmGraphics::ShaderDesc SD;
        const char* array_fs =
            "#version 330\n"
            "uniform sampler2D arr[2];\n"
            "in vec2 var_uv;\n"
            "out vec4 out_color;\n"
            "void main() { out_color = texture(arr[0], var_uv) + texture(arr[1], var_uv); }\n";
        const char* array_names[] = { "arr", "arr_separated" };
        SD::ShaderDataType array_types[] = { SD::SHADER_TYPE_TEXTURE2D, SD::SHADER_TYPE_SAMPLER };
        uint32_t array_counts[] = { 2, 2 };
        bool ok = CheckSamplers(context, "sampler array", array_fs, 0, array_names, array_types, array_counts, 2, false);

        // The page comes from a varying: drivers can drop the samplers of the other pages when it's constant
        const char* base_fs =
            "#version 330\n"
            "uniform sampler2DArray tex;\n"
            "in vec2 var_uv;\n"
            "out vec4 out_color;\n"
            "void main() { out_color = texture(tex, var_uv.xyx); }\n";
        // What ShaderUtil.VariantTextureArrayFallback.transform makes of it with max_page_count 2 (with "texture", as for GLSL 330)
        const char* variant_fs =
            "#version 330\n"
            "uniform sampler2D tex_0;\n"
            "uniform sampler2D tex_1;\n"
            "in vec2 var_uv;\n"
            "out vec4 out_color;\n"
            "vec4 texture2DArray_tex(vec3 dm_texture_array_args) {\n"
            "    int page_index = int(dm_texture_array_args.z + 0.5);\n"
            "     if (page_index == 0) return texture(tex_0, dm_texture_array_args.st);\n"
            "    else if (page_index == 1) return texture(tex_1, dm_texture_array_args.st);\n"
            "   return vec4(0.0);\n"
            "}\n"
            "void main() { out_color = texture2DArray_tex(var_uv.xyx); }\n";
        const char* names[] = { "tex", "tex_separated" };
        SD::ShaderDataType types[] = { SD::SHADER_TYPE_TEXTURE2D_ARRAY, SD::SHADER_TYPE_SAMPLER };
        uint32_t counts[] = { 1, 1 };
        ok = CheckSamplers(context, "texture array fallback (WebGL1)", base_fs, variant_fs, names, types, counts, 2, false) && ok;

        const char* constant_page_variant_fs =
            "#version 330\n"
            "uniform sampler2D tex_0;\n"
            "uniform sampler2D tex_1;\n"
            "in vec2 var_uv;\n"
            "out vec4 out_color;\n"
            "vec4 texture2DArray_tex(vec3 dm_texture_array_args) {\n"
            "    int page_index = int(dm_texture_array_args.z + 0.5);\n"
            "     if (page_index == 0) return texture(tex_0, dm_texture_array_args.st);\n"
            "    else if (page_index == 1) return texture(tex_1, dm_texture_array_args.st);\n"
            "   return vec4(0.0);\n"
            "}\n"
            "void main() { out_color = texture2DArray_tex(vec3(var_uv, 0.0)); }\n";
        ok = CheckSamplers(context, "texture array fallback with a constant page", base_fs, constant_page_variant_fs, names, types, counts, 2, true) && ok;

        // A sampler of the user named like a page of a texture array isn't a page
        const char* page_like_fs =
            "#version 330\n"
            "uniform sampler2DArray a;\n"
            "uniform sampler2D a_1;\n"
            "in vec2 var_uv;\n"
            "out vec4 out_color;\n"
            "void main() { out_color = texture(a, vec3(var_uv, 0.0)) + texture(a_1, var_uv); }\n";
        const char* page_like_variant_fs =
            "#version 330\n"
            "uniform  sampler2D a_0;\n"
            "vec4 texture2DArray_a(vec3 dm_texture_array_args) {\n"
            "    int page_index = int(dm_texture_array_args.z + 0.5);\n"
            "     if (page_index == 0) return texture(a_0, dm_texture_array_args.st);\n"
            "   return vec4(0.0);\n"
            "}\n"
            "uniform sampler2D a_1;\n"
            "in vec2 var_uv;\n"
            "out vec4 out_color;\n"
            "void main() { out_color = texture2DArray_a(vec3(var_uv, 0.0)) + texture(a_1, var_uv); }\n";
        const char* page_like_names[] = { "a", "a_1" };
        SD::ShaderDataType page_like_types[] = { SD::SHADER_TYPE_TEXTURE2D_ARRAY, SD::SHADER_TYPE_TEXTURE2D };
        uint32_t page_like_counts[] = { 1, 1 };
        ok = CheckSamplers(context, "sampler named like a page", page_like_fs, page_like_variant_fs, page_like_names, page_like_types, page_like_counts, 2, false) && ok;

        // A texture array named close to the longest identifier WebGL1 allows (256 characters with the page suffix)
        char long_name[254];
        memset(long_name, 'n', 253);
        long_name[253] = 0;
        char long_fs[1024];
        snprintf(long_fs, sizeof(long_fs),
            "#version 330\n"
            "uniform sampler2DArray %s;\n"
            "in vec2 var_uv;\n"
            "out vec4 out_color;\n"
            "void main() { out_color = texture(%s, var_uv.xyx); }\n", long_name, long_name);
        char long_variant_fs[2048];
        snprintf(long_variant_fs, sizeof(long_variant_fs),
            "#version 330\n"
            "uniform sampler2D %s_0;\n"
            "uniform sampler2D %s_1;\n"
            "in vec2 var_uv;\n"
            "out vec4 out_color;\n"
            "vec4 texture2DArray_x(vec3 dm_texture_array_args) {\n"
            "    int page_index = int(dm_texture_array_args.z + 0.5);\n"
            "     if (page_index == 0) return texture(%s_0, dm_texture_array_args.st);\n"
            "    else if (page_index == 1) return texture(%s_1, dm_texture_array_args.st);\n"
            "   return vec4(0.0);\n"
            "}\n"
            "void main() { out_color = texture2DArray_x(var_uv.xyx); }\n", long_name, long_name, long_name, long_name);
        const char* long_names[] = { long_name };
        SD::ShaderDataType long_types[] = { SD::SHADER_TYPE_TEXTURE2D_ARRAY };
        uint32_t long_counts[] = { 1 };
        return CheckSamplers(context, "long texture array name", long_fs, long_variant_fs, long_names, long_types, long_counts, 1, false) && ok;
    }

    // Without uniform buffers (WebGL1) bob declares a uniform block as a struct uniform in each stage
    // that uses it. spirv-cross names an anonymous block's uniform after its id ("_12" in the vertex stage, "_15" in
    // the fragment stage), so the linked program reports the member once per stage, and once per element of a block
    // array. The sources are bob's GLES_SM100 output for
    //   uniform shared_uniforms { vec4 tint; };   (declared in both stages)
    //   uniform Blk { vec4 a; } inst[2];          (fragment stage)
    // with only the version line and attribute/varying/gl_FragData spelled for desktop GL 3.3; the uniform
    // declarations are verbatim. A material maps its n-th constant with a name to the n-th uniform with it
    // (program_utils.cpp FindConstantUniformLocation), so each linked uniform needs a placeholder uniform.
    static uint32_t CheckPlainBlockConstants(dmGraphics::HContext context, const char* label, dmGraphics::ShaderDesc* desc)
    {
        dmGraphics::OpenGLContext* gl_context = (dmGraphics::OpenGLContext*) context;
        uint32_t is_gles3 = gl_context->m_IsGles3Version;
        gl_context->m_IsGles3Version = 0;

        char error_buffer[1024] = {};
        dmGraphics::HProgram linked = dmGraphics::NewProgram(context, desc, error_buffer, sizeof(error_buffer));
        dmGraphics::SetContextLost(context, true);
        dmGraphics::HProgram placeholder = dmGraphics::NewProgram(context, desc, error_buffer, sizeof(error_buffer));
        dmGraphics::SetContextLost(context, false);
        uint32_t failures = 0;
        if (!linked || !placeholder)
        {
            dmLogError("Program created while lost (%s): linked %d placeholder %d: %s", label, linked != 0, placeholder != 0, error_buffer);
            failures = 1;
        }
        else
        {
            // The constants a material creates from the placeholder (one per vec4/mat4 uniform)
            dmArray<dmhash_t> constants;
            constants.SetCapacity(dmGraphics::GetUniformCount(placeholder));
            for (uint32_t i = 0; i < dmGraphics::GetUniformCount(placeholder); ++i)
            {
                dmGraphics::Uniform u;
                dmGraphics::GetUniform(placeholder, i, &u);
                if (u.m_Location != dmGraphics::INVALID_UNIFORM_LOCATION && (u.m_Type == dmGraphics::TYPE_FLOAT_VEC4 || u.m_Type == dmGraphics::TYPE_FLOAT_MAT4))
                {
                    constants.Push(u.m_NameHash);
                }
            }
            if (!dmGraphics::ReloadProgram(context, placeholder, desc, error_buffer, sizeof(error_buffer)))
            {
                dmLogError("Program created while lost (%s): reload failed: %s", label, error_buffer);
                failures++;
            }
            // Each uniform of the relinked program must be set by one of those constants
            for (uint32_t i = 0; i < dmGraphics::GetUniformCount(placeholder); ++i)
            {
                dmGraphics::Uniform u;
                dmGraphics::GetUniform(placeholder, i, &u);
                if (u.m_Location == dmGraphics::INVALID_UNIFORM_LOCATION || (u.m_Type != dmGraphics::TYPE_FLOAT_VEC4 && u.m_Type != dmGraphics::TYPE_FLOAT_MAT4))
                {
                    continue;
                }
                uint32_t occurrence = 0;
                for (uint32_t j = 0; j < i; ++j)
                {
                    dmGraphics::Uniform prev;
                    dmGraphics::GetUniform(placeholder, j, &prev);
                    if (prev.m_NameHash == u.m_NameHash && prev.m_Location != dmGraphics::INVALID_UNIFORM_LOCATION &&
                        (prev.m_Type == dmGraphics::TYPE_FLOAT_VEC4 || prev.m_Type == dmGraphics::TYPE_FLOAT_MAT4))
                    {
                        occurrence++;
                    }
                }
                uint32_t named = 0;
                for (uint32_t c = 0; c < constants.Size(); ++c)
                {
                    named += constants[c] == u.m_NameHash;
                }
                if (occurrence >= named)
                {
                    dmLogError("Program created while lost (%s): uniform '%s' (location %lld, occurrence %u) of the relinked program is set by no constant of a material created from the placeholder (it has %u constant(s) named so)",
                               label, u.m_Name, (long long) u.m_Location, occurrence, named);
                    failures++;
                }
            }
        }
        if (linked)
        {
            dmGraphics::DeleteProgram(context, linked);
        }
        if (placeholder)
        {
            dmGraphics::DeleteProgram(context, placeholder);
        }
        gl_context->m_IsGles3Version = is_gles3;
        DrainGLErrors();
        return failures;
    }

    static bool CheckPlainBlockCopies(dmGraphics::HContext context)
    {
        typedef dmGraphics::ShaderDesc SD;
        const char* vs =
            "#version 330\n"
            "\n"
            "struct shared_uniforms\n"
            "{\n"
            "    vec4 tint;\n"
            "};\n"
            "\n"
            "uniform shared_uniforms _12;\n"
            "\n"
            "out vec4 var_c;\n"
            "in vec4 position;\n"
            "\n"
            "void main()\n"
            "{\n"
            "    var_c = _12.tint;\n"
            "    gl_Position = position;\n"
            "}\n";
        const char* fs =
            "#version 330\n"
            "precision mediump float;\n"
            "out vec4 dm_FragData[1];\n"
            "\n"
            "struct shared_uniforms\n"
            "{\n"
            "    highp vec4 tint;\n"
            "};\n"
            "\n"
            "uniform shared_uniforms _15;\n"
            "\n"
            "in highp vec4 var_c;\n"
            "\n"
            "void main()\n"
            "{\n"
            "    dm_FragData[0] = var_c * _15.tint;\n"
            "}\n";
        SD desc = {};
        AddShaderWithType(&desc, SD::SHADER_TYPE_VERTEX, SD::LANGUAGE_GLSL_SM330, (uint8_t*) vs, strlen(vs));
        AddShaderWithType(&desc, SD::SHADER_TYPE_FRAGMENT, SD::LANGUAGE_GLSL_SM330, (uint8_t*) fs, strlen(fs));
        // bob's reflection: one binding for both stages
        SD::ResourceTypeInfo* t0 = AddShaderType(&desc, "shared_uniforms");
        AddShaderTypeMember(&desc, t0, "tint", SD::SHADER_TYPE_VEC4, 0, 1);
        SD::ResourceTypeInfo* t1 = AddShaderType(&desc, "shared_uniforms");
        AddShaderTypeMember(&desc, t1, "tint", SD::SHADER_TYPE_VEC4, 0, 1);
        AddShaderResource(&desc, "position", SD::SHADER_TYPE_VEC4, 0, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);
        AddShaderResource(&desc, "shared_uniforms", (SD::ShaderDataType) -1, 0, 0, 0, BINDING_TYPE_UNIFORM_BUFFER, 16,
                          dmGraphics::SHADER_STAGE_FLAG_VERTEX | dmGraphics::SHADER_STAGE_FLAG_FRAGMENT);
        uint32_t failures = CheckPlainBlockConstants(context, "uniform block in both stages", &desc);
        DeleteShaderDesc(&desc);

        const char* arr_vs =
            "#version 330\n"
            "\n"
            "in vec4 position;\n"
            "\n"
            "void main()\n"
            "{\n"
            "    gl_Position = position;\n"
            "}\n";
        const char* arr_fs =
            "#version 330\n"
            "precision mediump float;\n"
            "out vec4 dm_FragData[1];\n"
            "\n"
            "struct Blk\n"
            "{\n"
            "    highp vec4 a;\n"
            "};\n"
            "\n"
            "uniform Blk inst[2];\n"
            "\n"
            "void main()\n"
            "{\n"
            "    dm_FragData[0] = inst[0].a + inst[1].a;\n"
            "}\n";
        SD arr_desc = {};
        AddShaderWithType(&arr_desc, SD::SHADER_TYPE_VERTEX, SD::LANGUAGE_GLSL_SM330, (uint8_t*) arr_vs, strlen(arr_vs));
        AddShaderWithType(&arr_desc, SD::SHADER_TYPE_FRAGMENT, SD::LANGUAGE_GLSL_SM330, (uint8_t*) arr_fs, strlen(arr_fs));
        SD::ResourceTypeInfo* blk = AddShaderType(&arr_desc, "Blk");
        AddShaderTypeMember(&arr_desc, blk, "a", SD::SHADER_TYPE_VEC4, 0, 1);
        AddShaderResource(&arr_desc, "position", SD::SHADER_TYPE_VEC4, 0, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);
        AddShaderResource(&arr_desc, "Blk", (SD::ShaderDataType) -1, 0, 0, 1, BINDING_TYPE_UNIFORM_BUFFER, 16, dmGraphics::SHADER_STAGE_FLAG_FRAGMENT);
        SD::ResourceBinding& blk_binding = arr_desc.m_Reflection.m_UniformBuffers[arr_desc.m_Reflection.m_UniformBuffers.m_Count - 1];
        blk_binding.m_InstanceName     = "inst";
        blk_binding.m_InstanceNameHash = dmHashString64("inst");
        blk_binding.m_ElementCount     = 2;
        failures += CheckPlainBlockConstants(context, "uniform block array", &arr_desc);
        DeleteShaderDesc(&arr_desc);

        // bob's GLES_SM100 output for "uniform my__ubo { vec4 tint; };" and "uniform sample { vec4 tint; };" in both
        // stages: the cross compiler renames the struct type (my_ubo, _sample), the reflection keeps the block name
        const char* renamed[][2] = { { "my__ubo", "my_ubo" }, { "sample", "_sample" } };
        for (uint32_t r = 0; r < DM_ARRAY_SIZE(renamed); ++r)
        {
            char rvs[512];
            snprintf(rvs, sizeof(rvs),
                "#version 330\n\nstruct %s\n{\n    vec4 tint;\n};\n\nuniform %s _12;\n\nout vec4 var_c;\nin vec4 position;\n\n"
                "void main()\n{\n    var_c = _12.tint;\n    gl_Position = position;\n}\n", renamed[r][1], renamed[r][1]);
            char rfs[512];
            snprintf(rfs, sizeof(rfs),
                "#version 330\nprecision mediump float;\nout vec4 dm_FragData[1];\n\nstruct %s\n{\n    highp vec4 tint;\n};\n\n"
                "uniform %s _15;\n\nin highp vec4 var_c;\n\nvoid main()\n{\n    dm_FragData[0] = var_c * _15.tint;\n}\n", renamed[r][1], renamed[r][1]);
            SD rdesc = {};
            AddShaderWithType(&rdesc, SD::SHADER_TYPE_VERTEX, SD::LANGUAGE_GLSL_SM330, (uint8_t*) rvs, strlen(rvs));
            AddShaderWithType(&rdesc, SD::SHADER_TYPE_FRAGMENT, SD::LANGUAGE_GLSL_SM330, (uint8_t*) rfs, strlen(rfs));
            SD::ResourceTypeInfo* r0 = AddShaderType(&rdesc, renamed[r][0]);
            AddShaderTypeMember(&rdesc, r0, "tint", SD::SHADER_TYPE_VEC4, 0, 1);
            SD::ResourceTypeInfo* r1 = AddShaderType(&rdesc, renamed[r][0]);
            AddShaderTypeMember(&rdesc, r1, "tint", SD::SHADER_TYPE_VEC4, 0, 1);
            AddShaderResource(&rdesc, "position", SD::SHADER_TYPE_VEC4, 0, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);
            AddShaderResource(&rdesc, renamed[r][0], (SD::ShaderDataType) -1, 0, 0, 0, BINDING_TYPE_UNIFORM_BUFFER, 16,
                              dmGraphics::SHADER_STAGE_FLAG_VERTEX | dmGraphics::SHADER_STAGE_FLAG_FRAGMENT);
            char rlabel[64];
            snprintf(rlabel, sizeof(rlabel), "block type renamed to %s", renamed[r][1]);
            failures += CheckPlainBlockConstants(context, rlabel, &rdesc);
            DeleteShaderDesc(&rdesc);
        }
        return failures == 0;
    }

    // bob reflects an ivecN vertex input as SHADER_TYPE_INT (ShaderProgramBuilder.DataTypeToShaderDataType
    // ignores the vector size of int types), and its GLES_SM100 output declares it as a float vecN attribute.
    // The source is bob's GLES_SM100 output for
    //   in ivec4 ids4; in ivec2 ids2; in int id1;
    // with only the version line and attribute/varying/gl_FragData spelled for desktop GL 3.3. A material takes the
    // element count of each attribute from the program when it is created (material.cpp CreateAttributes) and
    // keeps it after the relink, so it must match the linked program.
    static bool CheckPlainIntegerAttributes(dmGraphics::HContext context)
    {
        typedef dmGraphics::ShaderDesc SD;
        const char* vs =
            "#version 330\n"
            "\n"
            "out vec4 var_c;\n"
            "in vec4 ids4;\n"
            "in vec2 ids2;\n"
            "in float id1;\n"
            "in vec4 position;\n"
            "\n"
            "void main()\n"
            "{\n"
            "    var_c = vec4(ivec4(ids4)) + vec4(vec2(ivec2(ids2)), float(int(id1)), 0.0);\n"
            "    gl_Position = position;\n"
            "}\n";
        const char* fs =
            "#version 330\n"
            "precision mediump float;\n"
            "out vec4 dm_FragData[1];\n"
            "\n"
            "in highp vec4 var_c;\n"
            "\n"
            "void main()\n"
            "{\n"
            "    dm_FragData[0] = var_c;\n"
            "}\n";
        SD desc = {};
        AddShaderWithType(&desc, SD::SHADER_TYPE_VERTEX, SD::LANGUAGE_GLSL_SM330, (uint8_t*) vs, strlen(vs));
        AddShaderWithType(&desc, SD::SHADER_TYPE_FRAGMENT, SD::LANGUAGE_GLSL_SM330, (uint8_t*) fs, strlen(fs));
        AddShaderResource(&desc, "position", SD::SHADER_TYPE_VEC4, 0, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);
        AddShaderResource(&desc, "ids4", SD::SHADER_TYPE_INT, 1, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);
        AddShaderResource(&desc, "ids2", SD::SHADER_TYPE_INT, 2, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);
        AddShaderResource(&desc, "id1", SD::SHADER_TYPE_INT, 3, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);

        dmGraphics::OpenGLContext* gl_context = (dmGraphics::OpenGLContext*) context;
        uint32_t is_gles3 = gl_context->m_IsGles3Version;
        gl_context->m_IsGles3Version = 0;
        char error_buffer[1024] = {};
        dmGraphics::HProgram linked = dmGraphics::NewProgram(context, &desc, error_buffer, sizeof(error_buffer));
        dmGraphics::SetContextLost(context, true);
        dmGraphics::HProgram placeholder = dmGraphics::NewProgram(context, &desc, error_buffer, sizeof(error_buffer));
        dmGraphics::SetContextLost(context, false);
        bool ok = linked && placeholder;
        if (!ok)
        {
            dmLogError("Program created while lost (integer vector attributes): linked %d placeholder %d: %s", linked != 0, placeholder != 0, error_buffer);
        }
        for (uint32_t i = 0; linked && placeholder && i < dmGraphics::GetAttributeCount(linked); ++i)
        {
            dmhash_t name; dmGraphics::Type type; uint32_t elements, values; int32_t location;
            dmGraphics::GetAttribute(linked, i, &name, &type, &elements, &values, &location);
            bool found = false;
            for (uint32_t j = 0; j < dmGraphics::GetAttributeCount(placeholder); ++j)
            {
                dmhash_t p_name; dmGraphics::Type p_type; uint32_t p_elements, p_values; int32_t p_location;
                dmGraphics::GetAttribute(placeholder, j, &p_name, &p_type, &p_elements, &p_values, &p_location);
                if (p_name != name)
                {
                    continue;
                }
                found = true;
                if (p_elements != elements || p_type != type)
                {
                    dmLogError("Program created while lost (integer vector attributes): attribute '%s': the placeholder describes %u element(s) of type %d, the linked program %u of type %d",
                               dmHashReverseSafe64(name), p_elements, (int) p_type, elements, (int) type);
                    ok = false;
                }
            }
            if (!found)
            {
                dmLogError("Program created while lost (integer vector attributes): attribute '%s' is missing in the placeholder", dmHashReverseSafe64(name));
                ok = false;
            }
        }
        if (linked)
        {
            dmGraphics::DeleteProgram(context, linked);
        }
        if (placeholder)
        {
            dmGraphics::DeleteProgram(context, placeholder);
        }
        gl_context->m_IsGles3Version = is_gles3;
        DrainGLErrors();
        DeleteShaderDesc(&desc);
        return ok;
    }

    void Initialize(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        if (dmGraphics::GetInstalledAdapterFamily() != dmGraphics::ADAPTER_FAMILY_OPENGL)
        {
            dmLogError("Program created while lost test requires the OpenGL adapter");
            engine->m_Failed = true;
            return;
        }

        const char* fragment_source =
            "#version 330\n"
            "struct Light { vec4 color; vec4 params; };\n"
            "layout(std140) uniform LostUniforms { vec4 tint; mat4 view; Light lights[2]; };\n"
            "layout(std140) uniform LostMaterial { vec4 shade; } material;\n"
            "uniform sampler2D tex;\n"
            "uniform sampler2D unused_tex;\n"
            "in vec2 var_uv;\n"
            "out vec4 out_color;\n"
            "void main() { out_color = view * tint * texture(tex, var_uv) + lights[0].color + lights[1].params + material.shade; }\n";
        dmGraphics::ShaderDesc desc = {};
        BuildShaderDesc(&desc, fragment_source);
        // Nothing can be compiled while the context is lost, so the source must not be needed then
        dmGraphics::ShaderDesc lost_desc = {};
        BuildShaderDesc(&lost_desc, "not compiled while the context is lost");

        char error_buffer[1024] = {};
        dmGraphics::HProgram linked = dmGraphics::NewProgram(context, &desc, error_buffer, sizeof(error_buffer));
        dmGraphics::SetContextLost(context, true);
        dmGraphics::HProgram placeholder = dmGraphics::NewProgram(context, &lost_desc, error_buffer, sizeof(error_buffer));
        dmGraphics::SetContextLost(context, false);
        if (!linked || !placeholder)
        {
            dmLogError("Program created while lost: linked %d, placeholder %d: %s", linked != 0, placeholder != 0, error_buffer);
            engine->m_Failed = true;
        }
        else
        {
            dmArray<uint64_t> linked_description;
            Describe(linked, linked_description);
            if (!CheckDescription(linked, placeholder, "uniform buffers"))
            {
                engine->m_Failed = true;
            }

            // Rendering resumed without the reload draws with it
            DrawUnlinked(context, placeholder);

            dmGraphics::InvalidateGraphicsHandles(context);
            dmGraphics::RecreateGraphicsHandles(context);
            // A program the reload skipped, as it isn't in any mount, or failed to reload is drawn with too
            DrawUnlinked(context, linked);

            // A custom render script that resumed before the reload binds vertex declarations to it
            const float vertices[] = { 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f };
            dmGraphics::HVertexBuffer vertex_buffer = dmGraphics::NewVertexBuffer(context, sizeof(vertices), vertices, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
            dmGraphics::HVertexStreamDeclaration streams = dmGraphics::NewVertexStreamDeclaration(context);
            dmGraphics::AddVertexStream(streams, "pos", 2, dmGraphics::TYPE_FLOAT, false);
            dmGraphics::HVertexDeclaration vertex_declaration = dmGraphics::NewVertexDeclaration(context, streams);
            dmGraphics::DeleteVertexStreamDeclaration(streams);
            dmGraphics::EnableVertexBuffer(context, vertex_buffer, 0);
            dmGraphics::EnableVertexDeclaration(context, vertex_declaration, 0, 0, placeholder);
            dmGraphics::DisableVertexDeclaration(context, vertex_declaration);

            if (!dmGraphics::ReloadProgram(context, placeholder, &desc, error_buffer, sizeof(error_buffer)))
            {
                dmLogError("Program created while lost: reload failed: %s", error_buffer);
                engine->m_Failed = true;
            }

            int32_t pos_location = GetAttributeLocation(placeholder, dmHashString64("pos"));
            GLint pos_enabled = 0;
            if (pos_location >= 0)
            {
                void (APIENTRY* disable_vertex_attrib_array)(GLuint);
                void (APIENTRY* get_vertex_attrib_iv)(GLuint, GLenum, GLint*);
                LoadGLFunction(context, "glDisableVertexAttribArray", &disable_vertex_attrib_array);
                LoadGLFunction(context, "glGetVertexAttribiv", &get_vertex_attrib_iv);
                disable_vertex_attrib_array(pos_location);
                dmGraphics::EnableVertexBuffer(context, vertex_buffer, 0);
                dmGraphics::EnableVertexDeclaration(context, vertex_declaration, 0, 0, placeholder);
                get_vertex_attrib_iv(pos_location, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &pos_enabled);
                dmGraphics::DisableVertexDeclaration(context, vertex_declaration);
            }
            dmGraphics::DisableVertexBuffer(context, vertex_buffer);
            if (!pos_enabled)
            {
                dmLogError("Program created while lost: the vertex declaration bound before the reload didn't bind 'pos' (location %d) after it", pos_location);
                engine->m_Failed = true;
            }
            dmGraphics::DeleteVertexDeclaration(vertex_declaration);
            dmGraphics::DeleteVertexBuffer(vertex_buffer);

            dmArray<uint64_t> reloaded_description;
            Describe(placeholder, reloaded_description);
            if (!Equal(linked_description, reloaded_description))
            {
                dmLogError("Program created while lost: the reloaded program differs from the linked one");
                engine->m_Failed = true;
            }
        }

        if (linked)
        {
            dmGraphics::DeleteProgram(context, linked);
        }
        if (placeholder)
        {
            dmGraphics::DeleteProgram(context, placeholder);
        }

        // A collection unloaded before the restore deletes its programs without a reload
        dmGraphics::SetContextLost(context, true);
        dmGraphics::HProgram unloaded = dmGraphics::NewProgram(context, &lost_desc, error_buffer, sizeof(error_buffer));
        dmGraphics::SetContextLost(context, false);
        if (unloaded)
        {
            dmGraphics::DeleteProgram(context, unloaded);
        }
        DrainGLErrors();
        DeleteShaderDesc(&desc);
        DeleteShaderDesc(&lost_desc);

        if (!CheckPlainUniformNames(context))
        {
            engine->m_Failed = true;
        }
        if (!CheckSamplerUniforms(context))
        {
            engine->m_Failed = true;
        }
        if (!CheckPlainBlockCopies(context))
        {
            engine->m_Failed = true;
        }
        {
            // bob passes a legacy vertex shader through to GLSL ES 1.00 with its preprocessor blocks: an inactive
            // branch may declare an attribute with another type first (on WebGL1 e.g. "#ifndef GL_ES")
            typedef dmGraphics::ShaderDesc SD;
            const char* vs =
                "#version 330\n"
                "#ifdef SOME_UNDEFINED_FLAG\n"
                "in highp vec2 position;\n"
                "#else\n"
                "in highp vec4 position;\n"
                "#endif\n"
                "out vec4 var_c;\n"
                "void main() { var_c = vec4(1.0); gl_Position = vec4(position.xy, 0.0, 1.0); }\n";
            const char* fs =
                "#version 330\n"
                "in vec4 var_c;\n"
                "out vec4 out_color;\n"
                "void main() { out_color = var_c; }\n";
            SD desc = {};
            AddShaderWithType(&desc, SD::SHADER_TYPE_VERTEX, SD::LANGUAGE_GLSL_SM330, (uint8_t*) vs, strlen(vs));
            AddShaderWithType(&desc, SD::SHADER_TYPE_FRAGMENT, SD::LANGUAGE_GLSL_SM330, (uint8_t*) fs, strlen(fs));
            AddShaderResource(&desc, "position", SD::SHADER_TYPE_VEC4, 0, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);
            dmGraphics::OpenGLContext* gl_context = (dmGraphics::OpenGLContext*) context;
            uint32_t is_gles3 = gl_context->m_IsGles3Version;
            gl_context->m_IsGles3Version = 0;
            char error_buffer[1024] = {};
            dmGraphics::HProgram linked = dmGraphics::NewProgram(context, &desc, error_buffer, sizeof(error_buffer));
            dmGraphics::SetContextLost(context, true);
            dmGraphics::HProgram placeholder = dmGraphics::NewProgram(context, &desc, error_buffer, sizeof(error_buffer));
            dmGraphics::SetContextLost(context, false);
            if (!linked || !placeholder)
            {
                dmLogError("Program created while lost (attribute in a preprocessor block): linked %d placeholder %d: %s", linked != 0, placeholder != 0, error_buffer);
                engine->m_Failed = true;
            }
            else
            {
                dmhash_t name; dmGraphics::Type type; uint32_t elements, values; int32_t location;
                dmGraphics::GetAttribute(linked, 0, &name, &type, &elements, &values, &location);
                dmhash_t p_name; dmGraphics::Type p_type; uint32_t p_elements, p_values; int32_t p_location;
                dmGraphics::GetAttribute(placeholder, 0, &p_name, &p_type, &p_elements, &p_values, &p_location);
                if (p_name != name || p_elements != elements || p_type != type)
                {
                    dmLogError("Program created while lost (attribute in a preprocessor block): the placeholder describes 'position' with %u element(s), the linked program with %u", p_elements, elements);
                    engine->m_Failed = true;
                }
            }
            if (linked)
            {
                dmGraphics::DeleteProgram(context, linked);
            }
            if (placeholder)
            {
                dmGraphics::DeleteProgram(context, placeholder);
            }
            gl_context->m_IsGles3Version = is_gles3;
            DrainGLErrors();
            DeleteShaderDesc(&desc);
        }
        if (!CheckPlainIntegerAttributes(context))
        {
            engine->m_Failed = true;
        }
    }

    void AfterFlip(EngineCtx* engine) override
    {
        if (!engine->m_Failed)
        {
            dmLogInfo("Program created while lost: described from the reflection, and linked by the reload");
        }
        engine->m_Running = 0;
    }
};

// Run with "opengl texture-array-layer-change". Each mip level keeps the storage of its own last full upload, whatever
// is uploaded to mip 0 later (more layers, more depth, a larger size, another layer count of a cube map, another
// format) and in whatever order the levels are uploaded. Verifies that a sub-update outside a level's storage is
// skipped without a GL error and that one inside it is applied. Guards against writes into storage GL doesn't have,
// and against skipping valid sub-updates.
struct TextureArrayLayerChangeTest : ITest
{
    void Initialize(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        dmGraphics::TextureCreationParams creation_params;
        creation_params.m_Type           = dmGraphics::TEXTURE_TYPE_2D_ARRAY;
        creation_params.m_Width          = 4;
        creation_params.m_Height         = 4;
        creation_params.m_OriginalWidth  = 4;
        creation_params.m_OriginalHeight = 4;
        creation_params.m_LayerCount     = 2;
        creation_params.m_MipMapCount    = 2;
        dmGraphics::HTexture texture = dmGraphics::NewTexture(context, creation_params);

        uint8_t data[4 * 4 * 4 * 2] = {};
        dmGraphics::TextureParams params;
        params.m_Format     = dmGraphics::TEXTURE_FORMAT_RGBA;
        params.m_Data       = data;
        params.m_MinFilter  = dmGraphics::TEXTURE_FILTER_NEAREST;
        params.m_MagFilter  = dmGraphics::TEXTURE_FILTER_NEAREST;
        params.m_LayerCount = 1;
        params.m_Width = params.m_Height = 4; params.m_DataSize = 4 * 4 * 4; params.m_MipMap = 0;
        dmGraphics::SetTexture(context, texture, params);
        params.m_Width = params.m_Height = 2; params.m_DataSize = 2 * 2 * 4; params.m_MipMap = 1;
        dmGraphics::SetTexture(context, texture, params);

        // Same size, one more layer
        params.m_LayerCount = 2;
        params.m_Width = params.m_Height = 4; params.m_DataSize = 4 * 4 * 4; params.m_MipMap = 0;
        dmGraphics::SetTexture(context, texture, params);
        DrainGLErrors();

        params.m_SubUpdate  = true;
        params.m_Slice      = 1;
        params.m_LayerCount = 1;
        params.m_Width = params.m_Height = 2; params.m_DataSize = 2 * 2 * 4; params.m_MipMap = 1;
                dmGraphics::SetTexture(context, texture, params);
        GLenum error = glGetError();
        if (error != GL_NO_ERROR)
        {
            dmLogError("Texture array layer change: the sub-update of a new layer of mip 1 raised GL error 0x%x", error);
            engine->m_Failed = true;
        }
        dmGraphics::DeleteTexture(context, texture);

        // A cube map is created with 6 layers (res_texture), but resource.set_texture uploads mip 0 with a layer count
        // of 1 at the same size: mip 1 keeps its storage, and its sub-update must not be skipped
        for (uint32_t variant = 0; variant < 2; ++variant)
        {
            uint8_t reset_layers = variant == 0 ? 1 : 6;
            dmGraphics::TextureCreationParams cube_creation;
            cube_creation.m_Type           = dmGraphics::TEXTURE_TYPE_CUBE_MAP;
            cube_creation.m_Width          = 4;
            cube_creation.m_Height         = 4;
            cube_creation.m_OriginalWidth  = 4;
            cube_creation.m_OriginalHeight = 4;
            cube_creation.m_LayerCount     = 6;
            cube_creation.m_MipMapCount    = 2;
            dmGraphics::HTexture cube = dmGraphics::NewTexture(context, cube_creation);

            uint8_t zeros[4 * 4 * 4 * 6] = {};
            dmGraphics::TextureParams cp;
            cp.m_Format     = dmGraphics::TEXTURE_FORMAT_RGBA;
            cp.m_Data       = zeros;
            cp.m_MinFilter  = dmGraphics::TEXTURE_FILTER_NEAREST;
            cp.m_MagFilter  = dmGraphics::TEXTURE_FILTER_NEAREST;
            cp.m_LayerCount = 6;
            cp.m_Width = cp.m_Height = 4; cp.m_DataSize = 4 * 4 * 4; cp.m_MipMap = 0;
            dmGraphics::SetTexture(context, cube, cp);
            cp.m_Width = cp.m_Height = 2; cp.m_DataSize = 2 * 2 * 4; cp.m_MipMap = 1;
            dmGraphics::SetTexture(context, cube, cp);

            cp.m_LayerCount = reset_layers;
            cp.m_Width = cp.m_Height = 4; cp.m_DataSize = 4 * 4 * 4; cp.m_MipMap = 0;
            dmGraphics::SetTexture(context, cube, cp);

            uint8_t red[2 * 2 * 4 * 6];
            for (uint32_t p = 0; p < sizeof(red); p += 4)
            {
                red[p] = 255; red[p + 1] = 0; red[p + 2] = 0; red[p + 3] = 255;
            }
            cp.m_Data       = red;
            cp.m_SubUpdate  = true;
            cp.m_LayerCount = 1;
            cp.m_X = cp.m_Y = 0;
            cp.m_Width = cp.m_Height = 2; cp.m_DataSize = 2 * 2 * 4; cp.m_MipMap = 1;
            dmGraphics::SetTexture(context, cube, cp);
            DrainGLErrors();

            uint8_t pixel[4];
            ReadTextureLevel(context, cube, GL_TEXTURE_CUBE_MAP_POSITIVE_X, 1, 0, pixel);
            if (pixel[0] != 255)
            {
                dmLogError("Texture array layer change: the sub-update of mip 1 of a cube map was skipped after a same-size full upload of mip 0 with layer count %u", reset_layers);
                engine->m_Failed = true;
            }
            dmGraphics::DeleteTexture(context, cube);
        }

        // A full upload of mip 0 of a 3D texture with more depth at the same width and height leaves mip 1 with the
        // previous depth: a sub-update of a new slice of mip 1 must be skipped
        {
            dmGraphics::TextureCreationParams vol_creation;
            vol_creation.m_Type           = dmGraphics::TEXTURE_TYPE_3D;
            vol_creation.m_Width          = 4;
            vol_creation.m_Height         = 4;
            vol_creation.m_Depth          = 2;
            vol_creation.m_OriginalWidth  = 4;
            vol_creation.m_OriginalHeight = 4;
            vol_creation.m_OriginalDepth  = 2;
            vol_creation.m_MipMapCount    = 2;
            dmGraphics::HTexture vol = dmGraphics::NewTexture(context, vol_creation);
            uint8_t vdata[4 * 4 * 4 * 4] = {};
            dmGraphics::TextureParams vp;
            vp.m_Format    = dmGraphics::TEXTURE_FORMAT_RGBA;
            vp.m_Data      = vdata;
            vp.m_MinFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
            vp.m_MagFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
            vp.m_Width = vp.m_Height = 4; vp.m_Depth = 2; vp.m_DataSize = 4 * 4 * 4; vp.m_MipMap = 0;
            dmGraphics::SetTexture(context, vol, vp);
            vp.m_Width = vp.m_Height = 2; vp.m_Depth = 1; vp.m_DataSize = 2 * 2 * 4; vp.m_MipMap = 1;
            dmGraphics::SetTexture(context, vol, vp);
            vp.m_Width = vp.m_Height = 4; vp.m_Depth = 4; vp.m_DataSize = 4 * 4 * 4; vp.m_MipMap = 0;
            dmGraphics::SetTexture(context, vol, vp);
            DrainGLErrors();
            vp.m_SubUpdate = true;
            vp.m_X = vp.m_Y = 0; vp.m_Z = 1;
            vp.m_Width = vp.m_Height = 2; vp.m_Depth = 1; vp.m_DataSize = 2 * 2 * 4; vp.m_MipMap = 1;
            dmGraphics::SetTexture(context, vol, vp);
            GLenum verror = glGetError();
            if (verror != GL_NO_ERROR)
            {
                dmLogError("Texture array layer change: the sub-update of a new slice of mip 1 of a 3D texture raised GL error 0x%x", verror);
                engine->m_Failed = true;
            }
            dmGraphics::DeleteTexture(context, vol);
        }

        // Each level keeps the storage of its own last full upload: a sub-update in another format and a new full
        // upload of mip 0 don't take mip 1's storage away, and a larger mip 0 doesn't make mip 1 larger
        {
            dmGraphics::TextureCreationParams fc;
            fc.m_Width = fc.m_Height = fc.m_OriginalWidth = fc.m_OriginalHeight = 4;
            fc.m_MipMapCount = 2;
            dmGraphics::HTexture ft = dmGraphics::NewTexture(context, fc);
            uint8_t zeros[4 * 4 * 4] = {};
            dmGraphics::TextureParams fp;
            fp.m_Format    = dmGraphics::TEXTURE_FORMAT_RGBA;
            fp.m_Data      = zeros;
            fp.m_MinFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
            fp.m_MagFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
            fp.m_Width = fp.m_Height = 4; fp.m_DataSize = 4 * 4 * 4; fp.m_MipMap = 0;
            dmGraphics::SetTexture(context, ft, fp);
            fp.m_Width = fp.m_Height = 2; fp.m_DataSize = 2 * 2 * 4; fp.m_MipMap = 1;
            dmGraphics::SetTexture(context, ft, fp);
            // Sub-update of mip 0 with RGB data (desktop GL converts it into the RGBA8 level)
            uint8_t rgb[2 * 2 * 3] = {};
            dmGraphics::TextureParams sp = fp;
            sp.m_Format = dmGraphics::TEXTURE_FORMAT_RGB;
            sp.m_Data = rgb; sp.m_DataSize = sizeof(rgb);
            sp.m_SubUpdate = true; sp.m_X = sp.m_Y = 0;
            sp.m_Width = sp.m_Height = 2; sp.m_MipMap = 0;
            dmGraphics::SetTexture(context, ft, sp);
            GLenum sub_error = glGetError();

            // Same size, same format as the allocation
            fp.m_Width = fp.m_Height = 4; fp.m_DataSize = 4 * 4 * 4; fp.m_MipMap = 0;
            dmGraphics::SetTexture(context, ft, fp);
            DrainGLErrors();

            uint8_t red[2 * 2 * 4];
            for (uint32_t p = 0; p < sizeof(red); p += 4)
            {
                red[p] = 255; red[p + 1] = 0; red[p + 2] = 0; red[p + 3] = 255;
            }
            dmGraphics::TextureParams mp = fp;
            mp.m_Data = red; mp.m_DataSize = sizeof(red);
            mp.m_SubUpdate = true; mp.m_X = mp.m_Y = 0;
            mp.m_Width = mp.m_Height = 2; mp.m_MipMap = 1;
            bool valid = dmGraphics::IsTextureUploadValid(context, ft, mp);
            dmGraphics::SetTexture(context, ft, mp);
            DrainGLErrors();

            uint8_t pixel[4];
            ReadTextureLevel(context, ft, GL_TEXTURE_2D, 1, 0, pixel);
            if (sub_error == GL_NO_ERROR && (!valid || pixel[0] != 255))
            {
                dmLogError("Texture array layer change: the sub-update of mip 1 was skipped after a sub-update in another format and a full upload of mip 0 (valid %d, pixel %u)", valid, pixel[0]);
                engine->m_Failed = true;
            }

            fp.m_Width = fp.m_Height = 8; fp.m_DataSize = 8 * 8 * 4; fp.m_MipMap = 0;
            uint8_t large[8 * 8 * 4] = {};
            fp.m_Data = large;
            dmGraphics::SetTexture(context, ft, fp);
            DrainGLErrors();
            uint8_t level1_data[4 * 4 * 4] = {};
            mp.m_Data = level1_data; mp.m_DataSize = sizeof(level1_data);
            mp.m_Width = mp.m_Height = 4;
            if (dmGraphics::IsTextureUploadValid(context, ft, mp))
            {
                dmLogError("Texture array layer change: a 4x4 sub-update of mip 1 was accepted, but mip 1 was allocated at 2x2");
                engine->m_Failed = true;
            }
            dmGraphics::SetTexture(context, ft, mp);
            GLenum large_error = glGetError();
            if (large_error != GL_NO_ERROR)
            {
                dmLogError("Texture array layer change: a sub-update of mip 1 beyond its 2x2 storage raised GL error 0x%x", large_error);
                engine->m_Failed = true;
            }
            dmGraphics::DeleteTexture(context, ft);
        }

        // Mips uploaded in any order, after a restore, and emulated arrays: mip 1 has storage of the right size, so its
        // sub-update must be applied without a GL error
        {
            dmGraphics::OpenGLContext* gl_context = (dmGraphics::OpenGLContext*) context;
            struct Case { const char* m_Label; dmGraphics::TextureType m_Type; dmGraphics::TextureFormat m_Format; uint32_t m_Layers; bool m_Emulated; bool m_Restore; bool m_Mip1First; };
            const Case cases[] = {
                { "2D array, mip 1 uploaded before mip 0",        dmGraphics::TEXTURE_TYPE_2D_ARRAY, dmGraphics::TEXTURE_FORMAT_RGBA, 2, false, false, true },
                { "3D, mip 1 uploaded before mip 0",              dmGraphics::TEXTURE_TYPE_3D,       dmGraphics::TEXTURE_FORMAT_RGBA, 2, false, false, true },
                { "2D RGB, mip 1 uploaded before mip 0",          dmGraphics::TEXTURE_TYPE_2D,       dmGraphics::TEXTURE_FORMAT_RGB,  1, false, false, true },
                { "2D RGBA, mip 1 uploaded before mip 0",         dmGraphics::TEXTURE_TYPE_2D,       dmGraphics::TEXTURE_FORMAT_RGBA, 1, false, false, true },
                { "2D array, restore, mip 1 re-uploaded first",   dmGraphics::TEXTURE_TYPE_2D_ARRAY, dmGraphics::TEXTURE_FORMAT_RGBA, 2, false, true,  true },
                { "2D array, restore, mips in order",             dmGraphics::TEXTURE_TYPE_2D_ARRAY, dmGraphics::TEXTURE_FORMAT_RGBA, 2, false, true,  false },
                { "emulated 2D array (no texture arrays)",        dmGraphics::TEXTURE_TYPE_2D_ARRAY, dmGraphics::TEXTURE_FORMAT_RGBA, 2, true,  false, false },
                { "emulated 2D array, restore",                   dmGraphics::TEXTURE_TYPE_2D_ARRAY, dmGraphics::TEXTURE_FORMAT_RGBA, 2, true,  true,  false },
            };
            for (uint32_t ci = 0; ci < DM_ARRAY_SIZE(cases); ++ci)
            {
                const Case& c = cases[ci];
                uint32_t array_support = gl_context->m_TextureArraySupport;
                if (c.m_Emulated)
                {
                    gl_context->m_TextureArraySupport = 0;
                }
                bool is_3d = c.m_Type == dmGraphics::TEXTURE_TYPE_3D;
                bool is_array = c.m_Type == dmGraphics::TEXTURE_TYPE_2D_ARRAY;
                dmGraphics::TextureCreationParams tc;
                tc.m_Type = c.m_Type;
                tc.m_Width = tc.m_Height = tc.m_OriginalWidth = tc.m_OriginalHeight = 4;
                tc.m_Depth = c.m_Layers; tc.m_OriginalDepth = c.m_Layers;
                tc.m_LayerCount = c.m_Layers;
                tc.m_MipMapCount = 2;
                dmGraphics::HTexture t = dmGraphics::NewTexture(context, tc);
                gl_context->m_TextureArraySupport = array_support;
                uint32_t bpp = c.m_Format == dmGraphics::TEXTURE_FORMAT_RGB ? 3 : 4;
                uint8_t zeros[4 * 4 * 4 * 2] = {};
                dmGraphics::TextureParams tp;
                tp.m_Format = c.m_Format; tp.m_Data = zeros;
                tp.m_MinFilter = tp.m_MagFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
                tp.m_LayerCount = c.m_Layers;
                tp.m_Depth = is_3d ? c.m_Layers : 1;
                dmGraphics::TextureParams mip0 = tp; mip0.m_Width = mip0.m_Height = 4; mip0.m_DataSize = 4 * 4 * bpp; mip0.m_MipMap = 0;
                dmGraphics::TextureParams mip1 = tp; mip1.m_Width = mip1.m_Height = 2; mip1.m_DataSize = 2 * 2 * bpp; mip1.m_MipMap = 1;
                mip1.m_Depth = 1;
                if (c.m_Restore)
                {
                    dmGraphics::SetTexture(context, t, mip0);
                    dmGraphics::SetTexture(context, t, mip1);
                    dmGraphics::InvalidateGraphicsHandles(context);
                    dmGraphics::RecreateGraphicsHandles(context);
                }
                if (c.m_Mip1First)
                {
                    dmGraphics::SetTexture(context, t, mip1);
                    dmGraphics::SetTexture(context, t, mip0);
                }
                else
                {
                    dmGraphics::SetTexture(context, t, mip0);
                    dmGraphics::SetTexture(context, t, mip1);
                }
                DrainGLErrors();

                uint8_t sub[2 * 2 * 4];
                for (uint32_t p = 0; p < sizeof(sub); p += bpp)
                {
                    sub[p] = 255; sub[p + 1] = 0; sub[p + 2] = 0;
                    if (bpp == 4)
                    {
                        sub[p + 3] = 255;
                    }
                }
                dmGraphics::TextureParams sp = mip1;
                sp.m_Data = sub; sp.m_DataSize = 2 * 2 * bpp;
                sp.m_SubUpdate = true; sp.m_X = sp.m_Y = 0; sp.m_Z = 0; sp.m_Slice = 0;
                sp.m_LayerCount = 1; sp.m_Depth = 1;
                dmGraphics::SetTexture(context, t, sp);
                GLenum error = glGetError();
                DrainGLErrors();

                GLenum target = is_3d ? GL_TEXTURE_3D : ((is_array && !c.m_Emulated) ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D);
                uint8_t pixel[4];
                ReadTextureLevel(context, t, target, 1, 0, pixel);
                if (pixel[0] != 255 || error != GL_NO_ERROR)
                {
                    dmLogError("Texture array layer change (%s): mip 1 has 2x2 storage but its sub-update was skipped (pixel %u) or raised GL error 0x%x", c.m_Label, pixel[0], error);
                    engine->m_Failed = true;
                }
                dmGraphics::DeleteTexture(context, t);
            }
        }

        // An offset near 2^32 must not wrap around in the check: the sub-update is far outside the level
        {
            dmGraphics::OpenGLContext* gl_context = (dmGraphics::OpenGLContext*) context;
            struct Case { const char* m_Label; dmGraphics::TextureType m_Type; uint32_t m_X; uint32_t m_Slice; uint32_t m_Z; };
            const Case cases[] = {
                { "2D, x = 0xffffffff",           dmGraphics::TEXTURE_TYPE_2D,       0xffffffffu, 0, 0 },
                { "2D array, slice = 0xffffffff", dmGraphics::TEXTURE_TYPE_2D_ARRAY, 0, 0xffffffffu, 0 },
                { "3D, z = 0xffffffff",           dmGraphics::TEXTURE_TYPE_3D,       0, 0, 0xffffffffu },
            };
            for (uint32_t ci = 0; ci < DM_ARRAY_SIZE(cases); ++ci)
            {
                const Case& c = cases[ci];
                dmGraphics::TextureCreationParams tc;
                tc.m_Type = c.m_Type;
                tc.m_Width = tc.m_Height = tc.m_OriginalWidth = tc.m_OriginalHeight = 4;
                tc.m_Depth = tc.m_OriginalDepth = 2;
                tc.m_LayerCount = 2;
                dmGraphics::HTexture t = dmGraphics::NewTexture(context, tc);
                uint8_t zeros[4 * 4 * 4 * 2] = {};
                dmGraphics::TextureParams tp;
                tp.m_Format = dmGraphics::TEXTURE_FORMAT_RGBA; tp.m_Data = zeros;
                tp.m_MinFilter = tp.m_MagFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
                tp.m_Width = tp.m_Height = 4; tp.m_Depth = 2; tp.m_LayerCount = 2; tp.m_DataSize = 4 * 4 * 4;
                dmGraphics::SetTexture(context, t, tp);
                DrainGLErrors();

                uint8_t sub[2 * 2 * 4] = {};
                dmGraphics::TextureParams sp = tp;
                sp.m_Data = sub; sp.m_DataSize = sizeof(sub);
                sp.m_SubUpdate = true;
                sp.m_X = c.m_X; sp.m_Y = 0; sp.m_Slice = c.m_Slice; sp.m_Z = c.m_Z;
                sp.m_Width = sp.m_Height = 2; sp.m_Depth = 1; sp.m_LayerCount = 1;
                uint8_t verify = gl_context->m_BaseContext.m_VerifyGraphicsCalls;
                gl_context->m_BaseContext.m_VerifyGraphicsCalls = 0;
                dmGraphics::SetTexture(context, t, sp);
                GLenum error = glGetError();
                gl_context->m_BaseContext.m_VerifyGraphicsCalls = verify;
                DrainGLErrors();
                if (error != GL_NO_ERROR)
                {
                    dmLogError("Texture array layer change (%s): a sub-update outside the level wasn't skipped and raised GL error 0x%x", c.m_Label, error);
                    engine->m_Failed = true;
                }
                dmGraphics::DeleteTexture(context, t);
            }
        }
    }

    void AfterFlip(EngineCtx* engine) override
    {
        engine->m_Running = 0;
    }
};

#endif

// Run with "opengl render-target-restore". Render targets of each attachment kind are drawn to and
// shown on screen, before and after a simulated context loss, and a restore without a loss keeps
// their content. A size set between the loss and the restore, as from a context event listener,
// applies to the restored render targets. Guards the render target restore, which runs the code that
// creates them, and against that resize attaching textures to the default framebuffer.
struct RenderTargetRestoreTest : ITest
{
    enum { TARGET_COUNT = 5, TARGET_SIZE = 64, DEPTH_ONLY_TARGET = 4 };

    dmGraphics::ShaderDesc         m_ShaderDesc;
    dmGraphics::HProgram           m_Program;
    dmGraphics::HVertexDeclaration m_VertexDeclaration;
    dmGraphics::HVertexBuffer      m_VertexBuffer;
    dmGraphics::HTexture           m_White;
    dmGraphics::HRenderTarget      m_Targets[TARGET_COUNT];
    uint32_t                       m_TargetSize;
    uint32_t                       m_FrameIndex;

    RenderTargetRestoreTest()
    : m_ShaderDesc(), m_Program(0), m_VertexDeclaration(0), m_VertexBuffer(0), m_White(0), m_TargetSize(TARGET_SIZE), m_FrameIndex(0)
    {
        memset(m_Targets, 0, sizeof(m_Targets));
    }

    void UploadWhite(dmGraphics::HContext context)
    {
        const uint8_t white[4] = { 255, 255, 255, 255 };
        dmGraphics::TextureParams params;
        params.m_Width     = 1;
        params.m_Height    = 1;
        params.m_Format    = dmGraphics::TEXTURE_FORMAT_RGBA;
        params.m_Data      = white;
        params.m_DataSize  = sizeof(white);
        params.m_MinFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
        params.m_MagFilter = dmGraphics::TEXTURE_FILTER_NEAREST;
        dmGraphics::SetTexture(context, m_White, params);
    }

    void Initialize(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        if (dmGraphics::GetInstalledAdapterFamily() != dmGraphics::ADAPTER_FAMILY_OPENGL)
        {
            dmLogError("Render target restore test requires the OpenGL adapter");
            engine->m_Failed = true;
            return;
        }

        const char* vertex_source =
            "#version 330\n"
            "in vec2 pos;\n"
            "out vec2 uv;\n"
            "void main() { uv = pos * 0.5 + 0.5; gl_Position = vec4(pos, 0.0, 1.0); }\n";
        const char* fragment_source =
            "#version 330\n"
            "uniform sampler2D tex;\n"
            "in vec2 uv;\n"
            "out vec4 out_color;\n"
            "void main() { out_color = texture(tex, uv); }\n";
        AddShaderWithType(&m_ShaderDesc, dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330,
                          (uint8_t*) vertex_source, strlen(vertex_source));
        AddShaderWithType(&m_ShaderDesc, dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT, dmGraphics::ShaderDesc::LANGUAGE_GLSL_SM330,
                          (uint8_t*) fragment_source, strlen(fragment_source));
        AddShaderResource(&m_ShaderDesc, "pos", dmGraphics::ShaderDesc::SHADER_TYPE_VEC2, 0, 0, BINDING_TYPE_INPUT, dmGraphics::SHADER_STAGE_FLAG_VERTEX);
        AddShaderResource(&m_ShaderDesc, "tex", dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER2D, 0, 0, BINDING_TYPE_TEXTURE, dmGraphics::SHADER_STAGE_FLAG_FRAGMENT);

        char error_buffer[1024] = {};
        m_Program = dmGraphics::NewProgram(context, &m_ShaderDesc, error_buffer, sizeof(error_buffer));
        if (!m_Program)
        {
            dmLogError("Render target restore test program creation failed: %s", error_buffer);
            engine->m_Failed = true;
            return;
        }

        // The triangle covers the viewport
        const float vertices[] = { -1, -1, 3, -1, -1, 3 };
        m_VertexBuffer = dmGraphics::NewVertexBuffer(context, sizeof(vertices), vertices, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
        dmGraphics::HVertexStreamDeclaration streams = dmGraphics::NewVertexStreamDeclaration(context);
        dmGraphics::AddVertexStream(streams, "pos", 2, dmGraphics::TYPE_FLOAT, false);
        m_VertexDeclaration = dmGraphics::NewVertexDeclaration(context, streams);
        dmGraphics::DeleteVertexStreamDeclaration(streams);

        dmGraphics::TextureCreationParams white_params;
        white_params.m_Width  = 1;
        white_params.m_Height = 1;
        m_White = dmGraphics::NewTexture(context, white_params);
        UploadWhite(context);

        // Color only, packed depth and stencil buffer, depth texture, multisampled, depth texture only
        for (uint32_t i = 0; i < TARGET_COUNT; ++i)
        {
            dmGraphics::RenderTargetCreationParams params = {};
            params.m_ColorBufferParams[0].m_Format         = dmGraphics::TEXTURE_FORMAT_RGBA;
            params.m_ColorBufferParams[0].m_Width          = TARGET_SIZE;
            params.m_ColorBufferParams[0].m_Height         = TARGET_SIZE;
            params.m_ColorBufferCreationParams[0].m_Width  = TARGET_SIZE;
            params.m_ColorBufferCreationParams[0].m_Height = TARGET_SIZE;
            params.m_DepthBufferParams.m_Format            = dmGraphics::TEXTURE_FORMAT_DEPTH;
            params.m_DepthBufferParams.m_Width             = TARGET_SIZE;
            params.m_DepthBufferParams.m_Height            = TARGET_SIZE;
            params.m_DepthBufferCreationParams.m_Width     = TARGET_SIZE;
            params.m_DepthBufferCreationParams.m_Height    = TARGET_SIZE;
            params.m_StencilBufferParams.m_Format          = dmGraphics::TEXTURE_FORMAT_STENCIL;
            params.m_StencilBufferParams.m_Width           = TARGET_SIZE;
            params.m_StencilBufferParams.m_Height          = TARGET_SIZE;
            params.m_StencilBufferCreationParams.m_Width   = TARGET_SIZE;
            params.m_StencilBufferCreationParams.m_Height  = TARGET_SIZE;
            params.m_DepthTexture                          = i == 2 || i == DEPTH_ONLY_TARGET;
            params.m_SampleCount                           = i == 3 ? 4 : 1;
            m_Targets[i] = dmGraphics::NewRenderTarget(context, GetFlags(i), params);
        }
    }

    static uint32_t GetFlags(uint32_t target)
    {
        const uint32_t flags[TARGET_COUNT] = {
            dmGraphics::BUFFER_TYPE_COLOR0_BIT,
            dmGraphics::BUFFER_TYPE_COLOR0_BIT | dmGraphics::BUFFER_TYPE_DEPTH_BIT | dmGraphics::BUFFER_TYPE_STENCIL_BIT,
            dmGraphics::BUFFER_TYPE_COLOR0_BIT | dmGraphics::BUFFER_TYPE_DEPTH_BIT,
            dmGraphics::BUFFER_TYPE_COLOR0_BIT | dmGraphics::BUFFER_TYPE_DEPTH_BIT,
            dmGraphics::BUFFER_TYPE_DEPTH_BIT,
        };
        return flags[target];
    }

    void Execute(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        // RGBA. The white draw at depth 0.5 is hidden by a depth attachment cleared to 0.25.
        const uint8_t clear_colors[TARGET_COUNT][4] = { { 255, 0, 0, 255 }, { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 }, { 0, 0, 0, 255 } };
        dmGraphics::EnableProgram(context, m_Program);
        dmGraphics::SetSampler(context, GetUniformLocation(m_Program, "tex"), 0);
        dmGraphics::EnableVertexBuffer(context, m_VertexBuffer, 0);
        dmGraphics::EnableVertexDeclaration(context, m_VertexDeclaration, 0, 0, m_Program);
        dmGraphics::DisableState(context, dmGraphics::STATE_CULL_FACE);
        dmGraphics::DisableState(context, dmGraphics::STATE_BLEND);
        dmGraphics::EnableState(context, dmGraphics::STATE_DEPTH_TEST);
        dmGraphics::SetDepthFunc(context, dmGraphics::COMPARE_FUNC_LESS);
        for (uint32_t i = 0; i < TARGET_COUNT; ++i)
        {
            dmGraphics::SetRenderTarget(context, m_Targets[i], dmGraphics::RenderTargetBindingParams());
            dmGraphics::SetViewport(context, 0, 0, m_TargetSize, m_TargetSize);
            const uint8_t* color = clear_colors[i];
            dmGraphics::Clear(context, GetFlags(i), color[0], color[1], color[2], color[3], 0.25f, 0);
            dmGraphics::EnableTexture(context, 0, 0, m_White);
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
            dmGraphics::DisableTexture(context, 0, m_White);
        }

        dmGraphics::SetRenderTarget(context, 0, dmGraphics::RenderTargetBindingParams());
        dmGraphics::DisableState(context, dmGraphics::STATE_DEPTH_TEST);
        if (m_FrameIndex == 3)
        {
            // A restore without a loss keeps the live render targets and what was drawn to them
            dmGraphics::RecreateGraphicsHandles(context);
        }

        const uint32_t cell_width = dmGraphics::GetWindowWidth(context) / TARGET_COUNT;
        const uint32_t height = dmGraphics::GetWindowHeight(context);
        dmGraphics::Clear(context, dmGraphics::BUFFER_TYPE_COLOR0_BIT, 0, 0, 0, 255, 1.0f, 0);
        for (uint32_t i = 0; i < TARGET_COUNT; ++i)
        {
            dmGraphics::BufferType buffer = i == DEPTH_ONLY_TARGET ? dmGraphics::BUFFER_TYPE_DEPTH_BIT : dmGraphics::BUFFER_TYPE_COLOR0_BIT;
            dmGraphics::HTexture texture = dmGraphics::GetRenderTargetTexture(context, m_Targets[i], buffer);
            dmGraphics::SetViewport(context, i * cell_width, 0, cell_width, height);
            dmGraphics::EnableTexture(context, 0, 0, texture);
            dmGraphics::Draw(context, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
            dmGraphics::DisableTexture(context, 0, texture);
        }

        dmGraphics::DisableVertexDeclaration(context, m_VertexDeclaration);
        dmGraphics::DisableVertexBuffer(context, m_VertexBuffer);
        dmGraphics::DisableProgram(context);

        // RGBA. The depth texture is sampled as its red channel, 0.25; green and blue repeat it in a compatibility
        // profile and aren't checked.
        const uint8_t expected[TARGET_COUNT][4] = { { 255, 255, 255, 255 }, { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 }, { 64, 0, 0, 255 } };
        for (uint32_t i = 0; i < TARGET_COUNT; ++i)
        {
            uint8_t bgra[4] = {};
            dmGraphics::ReadPixels(context, i * cell_width + cell_width / 2, height / 2, 1, 1, bgra, sizeof(bgra));
            const uint8_t rgba[4] = { bgra[2], bgra[1], bgra[0], bgra[3] };
            bool match = true;
            for (uint32_t c = 0; c < 4; ++c)
            {
                const bool undefined = i == DEPTH_ONLY_TARGET && (c == 1 || c == 2);
                match = match && (undefined || abs((int) rgba[c] - (int) expected[i][c]) <= 2);
            }

            if (!match)
            {
                dmLogError("Render target restore frame %u, target %u: expected RGBA %u,%u,%u,%u, got %u,%u,%u,%u", m_FrameIndex, i,
                           expected[i][0], expected[i][1], expected[i][2], expected[i][3], rgba[0], rgba[1], rgba[2], rgba[3]);
                engine->m_Failed = true;
            }
        }
    }

    void AfterFlip(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        ++m_FrameIndex;
        if (m_FrameIndex == 2)
        {
            // The live desktop context keeps the old GL objects; only the handles are dropped, as on a WebGL loss
            dmGraphics::InvalidateGraphicsHandles(context);
            m_TargetSize = TARGET_SIZE / 2;
            for (uint32_t i = 0; i < TARGET_COUNT; ++i)
            {
                dmGraphics::SetRenderTargetSize(context, m_Targets[i], m_TargetSize, m_TargetSize);
            }

            dmGraphics::RecreateGraphicsHandles(context);
            char error_buffer[1024] = {};
            if (!dmGraphics::ReloadProgram(context, m_Program, &m_ShaderDesc, error_buffer, sizeof(error_buffer)))
            {
                dmLogError("Render target restore test program reload failed: %s", error_buffer);
                engine->m_Failed = true;
            }

            const float vertices[] = { -1, -1, 3, -1, -1, 3 };
            dmGraphics::SetVertexBufferData(m_VertexBuffer, sizeof(vertices), vertices, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
            UploadWhite(context);
        }

        if (engine->m_Failed || m_FrameIndex == 5)
        {
            if (!engine->m_Failed)
            {
                dmLogInfo("Render target restore: render targets restored after a simulated context loss");
            }

            engine->m_Running = 0;
        }
    }

    void OnGraphicsClosing(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        for (uint32_t i = 0; i < TARGET_COUNT; ++i)
        {
            if (m_Targets[i])
            {
                dmGraphics::DeleteRenderTarget(context, m_Targets[i]);
            }
        }

        if (m_White)
        {
            dmGraphics::DeleteTexture(context, m_White);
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

        DeleteShaderDesc(&m_ShaderDesc);
    }
};

// A scissored GL clear marks the bottom row so both the crop and row order are observable.
static bool CheckGLBackbufferOrigins(dmGraphics::HContext context)
{
    using namespace dmGraphics;
    const AdapterFamily family = GetInstalledAdapterFamily();
    if (family != ADAPTER_FAMILY_OPENGL && family != ADAPTER_FAMILY_OPENGLES)
    {
        return true;
    }

    TextureInfo info;
    if (GetTextureInfo(context, DM_TEXTURE_BACKBUFFER, &info) != dmGraphics::RESULT_OK || info.m_Height < 2)
    {
        return false;
    }

    EnableState(context, STATE_SCISSOR_TEST);
    SetScissor(context, 0, 0, 1, 1);
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 255, 0, 0, 255, 1.0f, 0);
    DisableState(context, STATE_SCISSOR_TEST);

    ReadbackParams region;
    region.m_Width = 1;
    region.m_Height = 2;
    uint8_t pixels[8] = {};
    const uint8_t bottom_up[] = { 0, 0, 255, 255, 56, 34, 21, 255 };
    if (ReadTexture(context, DM_TEXTURE_BACKBUFFER, region, pixels, sizeof(pixels)) != dmGraphics::RESULT_OK ||
        memcmp(pixels, bottom_up, sizeof(pixels)))
    {
        return false;
    }

    region.m_Origin = READBACK_ORIGIN_TOP_LEFT;
    region.m_Y = info.m_Height - region.m_Height;
    const uint8_t top_down[] = { 56, 34, 21, 255, 0, 0, 255, 255 };
    return ReadTexture(context, DM_TEXTURE_BACKBUFFER, region, pixels, sizeof(pixels)) == dmGraphics::RESULT_OK &&
           memcmp(pixels, top_down, sizeof(pixels)) == 0;
}

// Run the readback checks without capture shaders, including on WebGL builds.
struct ReadPixelsTest : ITest
{
    void Execute(EngineCtx* engine) override
    {
        dmGraphics::HContext context = engine->m_GraphicsContext;
        dmGraphics::Clear(context, dmGraphics::BUFFER_TYPE_COLOR0_BIT, 21, 34, 56, 255, 1.0f, 0);
        const uint8_t expected[] = { 56, 34, 21, 255 };
        uint8_t pixel[4] = {};
        dmGraphics::ReadPixels(context, 0, 0, 1, 1, pixel, sizeof(pixel));
        if (memcmp(pixel, expected, sizeof(pixel)) || !CheckReadPixelsRegions(context, 4, 4, 0) ||
            !CheckGLBackbufferOrigins(context) || !CheckReadPixelsTargets(context, dmGraphics::DM_RENDER_TARGET_BACKBUFFER, 0, 0))
        {
            dmLogError("Graphics readback checks failed.");
            engine->m_Failed = true;
        }

        engine->m_Running = 0;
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
    uint32_t                   m_UnrelatedCallbacks;

    AsyncTextureUploadShutdownTest()
    : m_Texture(0)
    {
        dmAtomicStore32(&m_BlockWorker, 1);
        dmAtomicStore32(&m_WorkerStarted, 0);
        dmAtomicStore32(&m_WorkerReleased, 0);
        dmAtomicStore32(&m_WorkerDrained, 0);
        dmAtomicStore32(&m_UploadCallbackCalled, 0);
        m_UnrelatedCallbacks = 0;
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

        return 0;
    }

    static int MarkWorkerDrained(HJobContext, HJob, void*, void* data)
    {
        AsyncTextureUploadShutdownTest* test = (AsyncTextureUploadShutdownTest*) data;
        dmAtomicStore32(&test->m_WorkerDrained, 1);
        return 0;
    }

    static void UnrelatedComplete(HJobContext, HJob, JobSystemStatus, void*, void* data, int)
    {
        ++((AsyncTextureUploadShutdownTest*)data)->m_UnrelatedCallbacks;
    }

    static void PushJob(HJobContext job_context, FJobProcess process, void* data, FJobCallback callback = 0)
    {
        Job job = {};
        job.m_Process = process;
        job.m_Callback = callback;
        job.m_Data = data;
        HJob hjob = JobSystemCreateJob(job_context, &job);
        JobSystemPushJob(job_context, hjob);
    }

    static void UploadComplete(dmGraphics::HTexture texture, void* user_data)
    {
        AsyncTextureUploadShutdownTest* test = (AsyncTextureUploadShutdownTest*) user_data;
        if (dmGraphics::GetInstalledAdapterFamily() != dmGraphics::ADAPTER_FAMILY_METAL &&
            (!dmGraphics::IsAssetHandleValid(g_EngineCtx.m_GraphicsContext, texture) ||
             (dmGraphics::GetTextureStatusFlags(g_EngineCtx.m_GraphicsContext, texture) & dmGraphics::TEXTURE_STATUS_DATA_PENDING)))
        {
            dmLogError("Upload completion requires a live texture with a finished upload.");
            g_EngineCtx.m_Failed = true;
        }

        if (dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_VULKAN)
        {
            // Deleting from the callback must leave the handle alive until the callback returns.
            dmGraphics::DeleteTexture(g_EngineCtx.m_GraphicsContext, texture);
            if (!dmGraphics::IsAssetHandleValid(g_EngineCtx.m_GraphicsContext, texture))
            {
                dmLogError("Vulkan released the texture before its callback returned.");
                g_EngineCtx.m_Failed = true;
            }
        }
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
        dmGraphics::AdapterFamily family = dmGraphics::GetInstalledAdapterFamily();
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
        dmGraphics::SetTextureAsync(engine->m_GraphicsContext, m_Texture, m_TextureParams, UploadComplete, this);

        if (family == dmGraphics::ADAPTER_FAMILY_OPENGL)
        {
            // Script cancellation deletes this handle while its upload is queued.
            if (!(dmGraphics::GetTextureStatusFlags(engine->m_GraphicsContext, m_Texture) & dmGraphics::TEXTURE_STATUS_DATA_PENDING))
            {
                dmLogError("OpenGL shutdown test requires a queued asynchronous upload.");
                engine->m_Failed = true;
            }
            dmGraphics::DeleteTexture(engine->m_GraphicsContext, m_Texture);
        }

        if (family != dmGraphics::ADAPTER_FAMILY_METAL)
        {
            // The upload must finish without dispatching callbacks from unrelated jobs.
            PushJob(engine->m_JobContext, MarkWorkerDrained, this, UnrelatedComplete);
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
        bool drained = dmAtomicGet32(&m_UploadCallbackCalled) == 1;
        if (dmGraphics::GetInstalledAdapterFamily() != dmGraphics::ADAPTER_FAMILY_METAL &&
            dmGraphics::IsAssetHandleValid(engine->m_GraphicsContext, m_Texture))
        {
            dmLogError("A texture scheduled for deletion is still live after window closure.");
            engine->m_Failed = true;
        }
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
        bool selective = dmGraphics::GetInstalledAdapterFamily() != dmGraphics::ADAPTER_FAMILY_METAL;
        if (selective && (!dmAtomicGet32(&m_WorkerDrained) || m_UnrelatedCallbacks))
        {
            dmLogError("Graphics shutdown must leave unrelated job completions queued.");
            engine->m_Failed = true;
        }

        // No upload completion may retain a pointer to the deleted graphics context.
        JobSystemUpdate(engine->m_JobContext, 0);
        if (selective && m_UnrelatedCallbacks != 1)
        {
            dmLogError("Expected one unrelated callback after the normal job update.");
            engine->m_Failed = true;
        }

        if (dmAtomicGet32(&m_UploadCallbackCalled) != 1)
        {
            dmLogError("Issue #12878 reproducer: upload callback ran after graphics deletion");
            engine->m_Failed = true;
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
        if (HasArgument("readback"))
        {
            window_params.m_GraphicsApiVersionHint = HasArgument("webgl1") ? 1 : 2;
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
    if (HasArgument("readback"))
    {
        engine->m_Test = new ReadPixelsTest();
    }
    else if (HasArgument("texture-upload-validation"))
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
    else if (HasArgument("uniform-buffer-restore"))
    {
        dmLogInfo("test_app_graphics: running UniformBufferRestoreTest");
        engine->m_Test = new UniformBufferRestoreTest();
    }
#if defined(DM_TEST_APP_GRAPHICS_HAS_OPENGL)
    else if (HasArgument("program-created-while-lost"))
    {
        dmLogInfo("test_app_graphics: running ProgramCreatedWhileLostTest");
        engine->m_Test = new ProgramCreatedWhileLostTest();
    }
    else if (HasArgument("texture-array-layer-change"))
    {
        engine->m_Test = new TextureArrayLayerChangeTest();
    }
    else if (HasArgument("texture-subupdate-restore"))
    {
        dmLogInfo("test_app_graphics: running TextureSubUpdateRestoreTest");
        engine->m_Test = new TextureSubUpdateRestoreTest();
    }
    else if (HasArgument("pipeline-state-restore"))
    {
        dmLogInfo("test_app_graphics: running PipelineStateRestoreTest");
        engine->m_Test = new PipelineStateRestoreTest();
    }
#endif
    else if (HasArgument("render-target-restore"))
    {
        dmLogInfo("test_app_graphics: running RenderTargetRestoreTest");
        engine->m_Test = new RenderTargetRestoreTest();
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
        if (family != dmGraphics::ADAPTER_FAMILY_VULKAN && family != dmGraphics::ADAPTER_FAMILY_METAL && family != dmGraphics::ADAPTER_FAMILY_OPENGL)
        {
            dmLogError("Issue #12878 reproducer requires the Vulkan, Metal or OpenGL adapter");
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
    if (HasArgument("buffer-replacement") || HasArgument("uniform-buffer-restore") || HasArgument("render-target-restore") || HasArgument("pipeline-state-restore") || HasArgument("texture-subupdate-restore") || HasArgument("texture-array-layer-change") || HasArgument("program-created-while-lost"))
    {
        printf("GRAPHICS_BUFFER_REPLACEMENT_RESULT=%d\n", result);
        fflush(stdout);
    }
    return result;
}
