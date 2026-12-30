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

#include "../webgpu/graphics_webgpu_private.h"

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>

#include "../webgpu/graphics_webgpu.cpp"

static const char* VERTEX_SOURCE =
    "@vertex fn main(@builtin(vertex_index) index: u32) -> @builtin(position) vec4<f32> {\n"
    "  let positions = array<vec2<f32>, 3>(vec2<f32>(-1, -1), vec2<f32>(3, -1), vec2<f32>(-1, 3));\n"
    "  return vec4<f32>(positions[index], 0.5, 1.0);\n"
    "}\n";

static const char* FRAGMENT_SOURCE =
    "@group(0) @binding(0) var color: texture_2d<f32>;\n"
    "@fragment fn main() -> @location(0) vec4<f32> {\n"
    "  return textureLoad(color, vec2<i32>(0, 0), 0);\n"
    "}\n";

static const char* ARRAY_FRAGMENT_SOURCE =
    "@group(0) @binding(0) var color: texture_2d_array<f32>;\n"
    "@fragment fn main() -> @location(0) vec4<f32> {\n"
    "  return textureLoad(color, vec2<i32>(0, 0), 0, 0);\n"
    "}\n";

static const char* STORAGE_TEXTURE_FRAGMENT_SOURCE =
    "@group(0) @binding(0) var color: texture_storage_2d<rgba32float, write>;\n"
    "@fragment fn main() -> @location(0) vec4<f32> {\n"
    "  textureStore(color, vec2<i32>(0, 0), vec4<f32>(1.0, 0.0, 0.0, 1.0));\n"
    "  return vec4<f32>(1.0, 0.0, 0.0, 1.0);\n"
    "}\n";

static const char* COMPUTE_SAMPLER_SOURCE =
    "@group(0) @binding(0) var color: texture_2d<f32>;\n"
    "@group(0) @binding(1) var color_separated: sampler;\n"
    "@compute @workgroup_size(1) fn main() {\n"
    "  _ = textureSampleLevel(color, color_separated, vec2<f32>(0.5, 0.5), 0.0);\n"
    "}\n";

static const char* UNIFORM_FRAGMENT_SOURCE =
    "struct Colors { color: vec4<f32>, tint: vec4<f32>, };\n"
    "@group(0) @binding(0) var<uniform> colors: Colors;\n"
    "@fragment fn main() -> @location(0) vec4<f32> {\n"
    "  return colors.color + colors.tint;\n"
    "}\n";

static const char* STORAGE_FRAGMENT_SOURCE =
    "struct Colors { color: vec4<f32>, tint: vec4<f32>, };\n"
    "@group(0) @binding(0) var<storage, read> colors: Colors;\n"
    "@fragment fn main() -> @location(0) vec4<f32> {\n"
    "  return colors.color + colors.tint;\n"
    "}\n";

static const char* STORAGE_WRITE_FRAGMENT_SOURCE =
    "struct Colors { color: vec4<f32>, tint: vec4<f32>, };\n"
    "@group(0) @binding(0) var<storage, read_write> colors: Colors;\n"
    "@fragment fn main() -> @location(0) vec4<f32> {\n"
    "  colors.color = vec4<f32>(0.0, 1.0, 0.0, 1.0);\n"
    "  return vec4<f32>(0.0, 0.0, 1.0, 1.0);\n"
    "}\n";

// Reflection of a fragment shader returning the sum of the two vec4 members of a buffer at set 0, binding 0
struct ColorsShaderDesc
{
    dmGraphics::ShaderDesc::ResourceMember   m_Members[2];
    dmGraphics::ShaderDesc::ResourceTypeInfo m_Type;
    dmGraphics::ShaderDesc::ResourceBinding  m_Colors;
    dmGraphics::ShaderDesc::Shader           m_Shaders[2];
    dmGraphics::ShaderDesc                   m_Desc;

    ColorsShaderDesc(const dmGraphics::ShaderDesc::Shader& vertex, bool storage)
    {
        memset(m_Members, 0, sizeof(m_Members));
        const char* member_names[] = { "color", "tint" };
        for (uint32_t i = 0; i < 2; ++i)
        {
            m_Members[i].m_Name                     = member_names[i];
            m_Members[i].m_NameHash                 = dmHashString64(member_names[i]);
            m_Members[i].m_Type.m_Type.m_ShaderType = dmGraphics::ShaderDesc::SHADER_TYPE_VEC4;
            m_Members[i].m_ElementCount             = 1;
            m_Members[i].m_Offset                   = i * sizeof(dmVMath::Vector4);
        }

        memset(&m_Type, 0, sizeof(m_Type));
        m_Type.m_Name            = "Colors";
        m_Type.m_NameHash        = dmHashString64("Colors");
        m_Type.m_Members.m_Data  = m_Members;
        m_Type.m_Members.m_Count = 2;
        memset(&m_Colors, 0, sizeof(m_Colors));
        m_Colors.m_Name                    = "colors";
        m_Colors.m_NameHash                = dmHashString64("colors");
        m_Colors.m_Type.m_Type.m_TypeIndex = 0;
        m_Colors.m_Type.m_UseTypeIndex     = 1;
        m_Colors.m_StageFlags              = dmGraphics::SHADER_STAGE_FLAG_FRAGMENT;
        m_Colors.m_Bindinginfo.m_BlockSize = 2 * sizeof(dmVMath::Vector4);
        const char* fragment_source = storage ? STORAGE_FRAGMENT_SOURCE : UNIFORM_FRAGMENT_SOURCE;
        m_Shaders[0] = vertex;
        memset(&m_Shaders[1], 0, sizeof(m_Shaders[1]));
        m_Shaders[1].m_ShaderType     = dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT;
        m_Shaders[1].m_Language       = dmGraphics::ShaderDesc::LANGUAGE_WGSL;
        m_Shaders[1].m_Source.m_Data  = (uint8_t*) fragment_source;
        m_Shaders[1].m_Source.m_Count = strlen(fragment_source);
        memset(&m_Desc, 0, sizeof(m_Desc));
        m_Desc.m_Shaders.m_Data             = m_Shaders;
        m_Desc.m_Shaders.m_Count            = 2;
        m_Desc.m_Reflection.m_Types.m_Data  = &m_Type;
        m_Desc.m_Reflection.m_Types.m_Count = 1;
        if (storage)
        {
            m_Colors.m_ResourceAccessFlags               = dmGraphics::SHADER_RESOURCE_ACCESS_READ;
            m_Desc.m_Reflection.m_StorageBuffers.m_Data  = &m_Colors;
            m_Desc.m_Reflection.m_StorageBuffers.m_Count = 1;
        }
        else
        {
            m_Desc.m_Reflection.m_UniformBuffers.m_Data  = &m_Colors;
            m_Desc.m_Reflection.m_UniformBuffers.m_Count = 1;
        }
    }
};

struct ValidationResult
{
    WGPUPopErrorScopeStatus m_Status;
    WGPUErrorType           m_Type;
};

static void CaptureValidation(WGPUPopErrorScopeStatus status, WGPUErrorType type, WGPUStringView message, void* userdata, void*)
{
    ValidationResult* result = (ValidationResult*)userdata;
    result->m_Status = status;
    result->m_Type = type;
    if (type != WGPUErrorType_NoError)
    {
        fprintf(stderr, "WebGPU validation: %.*s\n", message.data ? (int)message.length : 0, message.data);
    }
}

struct WebGPUDeviceLossTest : jc_test_base_class
{
    dmGraphics::WebGPUContext*              m_Context;
    dmGraphics::HContext                    m_GraphicsContext;
    dmGraphics::ShaderDesc::Shader          m_Shaders[2];
    dmGraphics::ShaderDesc::ResourceBinding m_Texture;
    dmGraphics::ShaderDesc                  m_ShaderDesc;
    dmGraphics::HRenderTarget               m_PixelTarget;
    bool                                    m_HasDevice;

    void SetUp() override
    {
        m_Context = new dmGraphics::WebGPUContext();
        g_WebGPUContext = m_Context;
        m_GraphicsContext = (dmGraphics::HContext) m_Context;
        m_PixelTarget = 0;
        m_Context->m_BindGroupPool = new dmObjectPool<dmGraphics::WebGPUBindGroup>();
        m_Context->m_BindGroupPool->SetCapacity(16);
        m_Context->m_BindGroupCache.SetCapacity(16);
        m_Context->m_SamplerCache.SetCapacity(8, 16);
        m_Context->m_RenderPipelineCache.SetCapacity(8, 16);
        m_Context->m_ComputePipelineCache.SetCapacity(8, 16);
        m_Context->m_CurrentPipelineState = dmGraphics::GetDefaultPipelineState();
        m_Context->m_CurrentPipelineState.m_PrimtiveType = dmGraphics::PRIMITIVE_TRIANGLES;

        WGPUInstanceDescriptor instance_desc = WGPU_INSTANCE_DESCRIPTOR_INIT;
        WGPUInstanceFeatureName instance_feature = WGPUInstanceFeatureName_TimedWaitAny;
        instance_desc.requiredFeatures = &instance_feature;
        instance_desc.requiredFeatureCount = 1;
        m_Context->m_Instance = wgpuCreateInstance(&instance_desc);

        // The device request and adoption of InitializeWebGPUContext, without a window surface
        WebGPURequestDevice(m_Context);
        dmGraphics::WebGPUDeviceRequest* request = m_Context->m_DeviceRequest;
        m_Context->m_DeviceRequest = NULL;
        m_HasDevice = request->m_Device != NULL;
        if (m_HasDevice)
        {
            WebGPUSetDevice(m_Context, request);
            WebGPUCreateDefaultTextures(m_Context);
        }

        WebGPUReleaseDeviceRequest(request);

        memset(m_Shaders, 0, sizeof(m_Shaders));
        const char* sources[] = { VERTEX_SOURCE, FRAGMENT_SOURCE };
        for (uint32_t i = 0; i < 2; ++i)
        {
            m_Shaders[i].m_ShaderType     = i == 0 ? dmGraphics::ShaderDesc::SHADER_TYPE_VERTEX : dmGraphics::ShaderDesc::SHADER_TYPE_FRAGMENT;
            m_Shaders[i].m_Language       = dmGraphics::ShaderDesc::LANGUAGE_WGSL;
            m_Shaders[i].m_Source.m_Data  = (uint8_t*) sources[i];
            m_Shaders[i].m_Source.m_Count = strlen(sources[i]);
        }

        memset(&m_Texture, 0, sizeof(m_Texture));
        m_Texture.m_Name                     = "color";
        m_Texture.m_NameHash                 = dmHashString64("color");
        m_Texture.m_Type.m_Type.m_ShaderType = dmGraphics::ShaderDesc::SHADER_TYPE_TEXTURE2D;
        m_Texture.m_StageFlags               = dmGraphics::SHADER_STAGE_FLAG_FRAGMENT;
        memset(&m_ShaderDesc, 0, sizeof(m_ShaderDesc));
        m_ShaderDesc.m_Shaders.m_Data             = m_Shaders;
        m_ShaderDesc.m_Shaders.m_Count            = 2;
        m_ShaderDesc.m_Reflection.m_Textures.m_Data  = &m_Texture;
        m_ShaderDesc.m_Reflection.m_Textures.m_Count = 1;
    }

    void TearDown() override
    {
        if (m_HasDevice)
        {
            WebGPUSubmitCommandEncoder(m_Context);
        }

        m_Context->m_RenderPipelineCache.Iterate(WebGPUCleanupRenderPipelineCache, m_Context);
        m_Context->m_ComputePipelineCache.Iterate(WebGPUCleanupComputePipelineCache, m_Context);
        m_Context->m_SamplerCache.Iterate(WebGPUCleanupSamplerCache, m_Context);
        WebGPUDestroyContext(m_Context);
        delete m_Context;
        g_WebGPUContext = NULL;
    }

    void LoseAndRestoreDevice()
    {
        wgpuDeviceDestroy(m_Context->m_Device);
        ASSERT_EQ(dmGraphics::CONTEXT_EVENT_LOST, WebGPUPollContextEvent(m_GraphicsContext));
        ASSERT_EQ(dmGraphics::CONTEXT_EVENT_RESTORED, WebGPUPollContextEvent(m_GraphicsContext));
    }

    void PushValidationScope()
    {
        wgpuDevicePushErrorScope(m_Context->m_Device, WGPUErrorFilter_Validation);
    }

    void AssertNoValidationErrors()
    {
        ValidationResult result = {};
        WGPUPopErrorScopeCallbackInfo callback = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
        callback.mode = WGPUCallbackMode_WaitAnyOnly;
        callback.callback = CaptureValidation;
        callback.userdata1 = &result;
        WGPUFutureWaitInfo wait = {};
        wait.future = wgpuDevicePopErrorScope(m_Context->m_Device, callback);
        ASSERT_EQ(WGPUWaitStatus_Success, wgpuInstanceWaitAny(m_Context->m_Instance, 1, &wait, UINT64_MAX));
        ASSERT_EQ(WGPUPopErrorScopeStatus_Success, result.m_Status);
        ASSERT_EQ(WGPUErrorType_NoError, result.m_Type);
    }

    dmGraphics::HRenderTarget NewRenderTarget()
    {
        dmGraphics::RenderTargetCreationParams params;
        params.m_ColorBufferCreationParams[0].m_Width  = 1;
        params.m_ColorBufferCreationParams[0].m_Height = 1;
        params.m_ColorBufferParams[0].m_Width          = 1;
        params.m_ColorBufferParams[0].m_Height         = 1;
        params.m_ColorBufferLoadOps[0]                 = dmGraphics::ATTACHMENT_OP_CLEAR;
        params.m_ColorBufferStoreOps[0]                = dmGraphics::ATTACHMENT_OP_STORE;
        params.m_ColorBufferClearValue[0][2]           = 1.0f;
        params.m_ColorBufferClearValue[0][3]           = 1.0f;
        dmGraphics::HRenderTarget rt = WebGPUNewRenderTarget(m_GraphicsContext, dmGraphics::BUFFER_TYPE_COLOR0_BIT, params);
        // Registered by dmGraphics::NewRenderTarget in the engine
        m_Context->m_BaseContext.m_RenderTargets.OffsetCapacity(1);
        m_Context->m_BaseContext.m_RenderTargets.Push(rt);
        return rt;
    }

    void DeleteRenderTarget(dmGraphics::HRenderTarget rt)
    {
        m_Context->m_BaseContext.m_RenderTargets.SetSize(0);
        WebGPUDeleteRenderTarget(m_GraphicsContext, rt);
    }

    dmGraphics::HTexture NewTexture(const uint8_t rgba[4])
    {
        dmGraphics::TextureCreationParams creation_params;
        creation_params.m_Width  = 1;
        creation_params.m_Height = 1;
        dmGraphics::HTexture texture = WebGPUNewTexture(m_GraphicsContext, creation_params);
        UploadTexture(texture, rgba);
        return texture;
    }

    void UploadTexture(dmGraphics::HTexture texture, const uint8_t rgba[4])
    {
        dmGraphics::TextureParams params;
        params.m_Data   = rgba;
        params.m_Width  = 1;
        params.m_Height = 1;
        params.m_Format = dmGraphics::TEXTURE_FORMAT_RGBA;
        WebGPUSetTexture(m_GraphicsContext, texture, params);
    }

    void BeginPixel(dmGraphics::HRenderTarget rt, dmGraphics::HProgram program)
    {
        dmGraphics::RenderTargetBindingParams binding = {};
        WebGPUSetRenderTarget(m_GraphicsContext, rt, binding);
        m_PixelTarget = rt;
        WebGPUSetViewport(m_GraphicsContext, 0, 0, 1, 1);
        WebGPUEnableProgram(m_GraphicsContext, program);
    }

    void EndPixel(uint8_t bgra[4])
    {
        WebGPUDraw(m_GraphicsContext, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
        const dmGraphics::WebGPURenderTarget* rt = dmGraphics::GetAssetFromContainer<dmGraphics::WebGPURenderTarget>(m_Context->m_BaseContext.m_AssetHandleContainer, m_PixelTarget);
        dmGraphics::PixelReadback read = {};
        read.m_Params.m_Width  = 1;
        read.m_Params.m_Height = 1;
        read.m_Texture         = rt->m_Base.m_TextureColor[0];
        read.m_Format          = dmGraphics::TEXTURE_FORMAT_BGRA8U;
        read.m_RowSize         = 4;
        read.m_SliceCount      = 1;
        memset(bgra, 0, 4);
        WebGPUReadbackPixels(m_GraphicsContext, read, bgra);
    }

    void DrawPixel(dmGraphics::HRenderTarget rt, dmGraphics::HProgram program, dmGraphics::HTexture texture, uint8_t bgra[4])
    {
        BeginPixel(rt, program);
        WebGPUEnableTexture(m_GraphicsContext, 0, 0, texture);
        EndPixel(bgra);
    }

    void Dispatch(dmGraphics::HProgram program, dmGraphics::HTexture texture)
    {
        WebGPUEnableProgram(m_GraphicsContext, program);
        WebGPUEnableTexture(m_GraphicsContext, 0, 0, texture);
        WebGPUDispatchCompute(m_GraphicsContext, 1, 1, 1);
        WebGPUDisableTexture(m_GraphicsContext, 0, texture);
        WebGPUDisableProgram(m_GraphicsContext);
        WebGPUSubmitCommandEncoder(m_Context);
    }

    void DrawUniformPixel(dmGraphics::HRenderTarget rt, dmGraphics::HProgram program, dmGraphics::HUniformBuffer buffer, uint8_t bgra[4])
    {
        BeginPixel(rt, program);
        WebGPUEnableUniformBuffer(m_GraphicsContext, buffer, 0, 0);
        EndPixel(bgra);
    }

    void DrawStoragePixel(dmGraphics::HRenderTarget rt, dmGraphics::HProgram program, dmGraphics::HStorageBuffer buffer, uint8_t bgra[4])
    {
        BeginPixel(rt, program);
        WebGPUEnableStorageBuffer(m_GraphicsContext, buffer, 0, 0);
        EndPixel(bgra);
    }
};

static dmGraphics::WebGPUTexture* GetTexture(dmGraphics::WebGPUContext* context, dmGraphics::HTexture texture)
{
    return dmGraphics::GetAssetFromContainer<dmGraphics::WebGPUTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
}

// A destroyed device is reported once as lost, kept until a new device replaces it on the next
// poll, and then reported as restored. Guards against rendering staying on a lost device.
TEST_F(WebGPUDeviceLossTest, LostDeviceIsReplaced)
{
    if (!m_HasDevice)
    {
        SKIP();
    }

    ASSERT_EQ(dmGraphics::CONTEXT_EVENT_NONE, WebGPUPollContextEvent(m_GraphicsContext));
    WGPUDevice lost_device = m_Context->m_Device;
    const uint32_t lost_generation = m_Context->m_DeviceGeneration;
    wgpuDeviceDestroy(lost_device);

    ASSERT_EQ(dmGraphics::CONTEXT_EVENT_LOST, WebGPUPollContextEvent(m_GraphicsContext));
    ASSERT_EQ(lost_device, m_Context->m_Device);

    ASSERT_EQ(dmGraphics::CONTEXT_EVENT_RESTORED, WebGPUPollContextEvent(m_GraphicsContext));
    ASSERT_NE(lost_device, m_Context->m_Device);
    ASSERT_NE(lost_generation, m_Context->m_DeviceGeneration);
    ASSERT_NE((WGPUQueue)0, m_Context->m_Queue);
    ASSERT_TRUE(WebGPUIsTextureBindable(m_Context->m_DefaultTexture2D));
    ASSERT_EQ(dmGraphics::CONTEXT_EVENT_NONE, WebGPUPollContextEvent(m_GraphicsContext));

    // A second loss of the replacement device is recovered the same way
    LoseAndRestoreDevice();
    ASSERT_EQ(dmGraphics::CONTEXT_EVENT_NONE, WebGPUPollContextEvent(m_GraphicsContext));
}

// A validation error of the lost device isn't reported for its replacement. Guards against every
// frame after a restore logging a validation failure when graphics calls are verified.
TEST_F(WebGPUDeviceLossTest, ValidationErrorEndsWithTheDevice)
{
    if (!m_HasDevice)
    {
        SKIP();
    }

    m_Context->m_HasValidationError = 1;
    LoseAndRestoreDevice();
    ASSERT_EQ(0u, (uint32_t)m_Context->m_HasValidationError);
}

// Render targets are recreated with the graphics handles, the stale program and texture are
// skipped or replaced by a default texture until the resource reload recreates them, and the
// result draws without validation errors on the new device. Guards against binding objects of
// the lost device to the new one.
TEST_F(WebGPUDeviceLossTest, ResourcesDrawOnTheRestoredDevice)
{
    if (!m_HasDevice)
    {
        SKIP();
    }

    const uint8_t red[4] = { 255, 0, 0, 255 };
    dmGraphics::HRenderTarget rt = NewRenderTarget();
    ASSERT_NE((dmGraphics::HRenderTarget)0, rt);
    dmGraphics::HProgram program = WebGPUNewProgram(m_GraphicsContext, &m_ShaderDesc, 0, 0);
    ASSERT_NE((dmGraphics::HProgram)0, program);
    dmGraphics::HTexture texture = NewTexture(red);

    uint8_t bgra[4] = {};
    DrawPixel(rt, program, texture, bgra);
    ASSERT_EQ(0u, bgra[0]);
    ASSERT_EQ(0u, bgra[1]);
    ASSERT_EQ(255u, bgra[2]);
    ASSERT_EQ(255u, bgra[3]);

    LoseAndRestoreDevice();
    PushValidationScope();

    dmGraphics::WebGPURenderTarget* target = dmGraphics::GetAssetFromContainer<dmGraphics::WebGPURenderTarget>(m_Context->m_BaseContext.m_AssetHandleContainer, rt);
    ASSERT_TRUE(WebGPUIsTextureStale(GetTexture(m_Context, target->m_TextureColor[0])));
    WebGPURecreateGraphicsHandles(m_GraphicsContext);
    ASSERT_FALSE(WebGPUIsTextureStale(GetTexture(m_Context, target->m_TextureColor[0])));

    // A program that the resource reload has not recreated yet does not draw
    dmGraphics::RenderTargetBindingParams binding = {};
    WebGPUSetRenderTarget(m_GraphicsContext, rt, binding);
    WebGPUEnableProgram(m_GraphicsContext, program);
    WebGPUDraw(m_GraphicsContext, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
    ASSERT_EQ((WGPURenderPassEncoder)0, m_Context->m_CurrentRenderPass.m_Encoder);

    ASSERT_TRUE(dmGraphics::ReloadProgram(m_GraphicsContext, program, &m_ShaderDesc, 0, 0));
    ASSERT_FALSE(WebGPUIsTextureBindable(GetTexture(m_Context, texture)));
    DrawPixel(rt, program, texture, bgra);
    ASSERT_EQ(0u, bgra[0]);
    ASSERT_EQ(0u, bgra[1]);
    ASSERT_EQ(0u, bgra[2]);
    ASSERT_EQ(0u, bgra[3]);

    UploadTexture(texture, red);
    ASSERT_TRUE(WebGPUIsTextureBindable(GetTexture(m_Context, texture)));
    DrawPixel(rt, program, texture, bgra);
    ASSERT_EQ(0u, bgra[0]);
    ASSERT_EQ(0u, bgra[1]);
    ASSERT_EQ(255u, bgra[2]);
    ASSERT_EQ(255u, bgra[3]);
    AssertNoValidationErrors();

    WebGPUDeleteTexture(m_GraphicsContext, texture);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
    DeleteRenderTarget(rt);
}

// A texture array of the lost device is replaced by the default texture array until it is uploaded again.
// Guards against the default texture array having no view, which asserted or bound nothing on the restored device.
TEST_F(WebGPUDeviceLossTest, StaleTextureArrayDrawsDefault)
{
    if (!m_HasDevice)
    {
        SKIP();
    }

    dmGraphics::ShaderDesc::Shader shaders[2] = { m_Shaders[0], m_Shaders[1] };
    shaders[1].m_Source.m_Data  = (uint8_t*) ARRAY_FRAGMENT_SOURCE;
    shaders[1].m_Source.m_Count = strlen(ARRAY_FRAGMENT_SOURCE);
    dmGraphics::ShaderDesc::ResourceBinding array_texture = m_Texture;
    array_texture.m_Type.m_Type.m_ShaderType = dmGraphics::ShaderDesc::SHADER_TYPE_TEXTURE2D_ARRAY;
    dmGraphics::ShaderDesc desc = m_ShaderDesc;
    desc.m_Shaders.m_Data             = shaders;
    desc.m_Reflection.m_Textures.m_Data = &array_texture;

    const uint8_t red[4] = { 255, 0, 0, 255 };
    dmGraphics::HRenderTarget rt = NewRenderTarget();
    dmGraphics::HProgram program = WebGPUNewProgram(m_GraphicsContext, &desc, 0, 0);
    ASSERT_NE((dmGraphics::HProgram)0, program);

    dmGraphics::TextureCreationParams creation_params;
    creation_params.m_Type   = dmGraphics::TEXTURE_TYPE_2D_ARRAY;
    creation_params.m_Width  = 1;
    creation_params.m_Height = 1;
    dmGraphics::HTexture texture = WebGPUNewTexture(m_GraphicsContext, creation_params);
    dmGraphics::TextureParams params;
    params.m_Data       = red;
    params.m_Width      = 1;
    params.m_Height     = 1;
    params.m_LayerCount = 1;
    params.m_Format     = dmGraphics::TEXTURE_FORMAT_RGBA;
    WebGPUSetTexture(m_GraphicsContext, texture, params);

    uint8_t bgra[4] = {};
    DrawPixel(rt, program, texture, bgra);
    ASSERT_EQ(255u, bgra[2]);

    LoseAndRestoreDevice();
    PushValidationScope();
    WebGPURecreateGraphicsHandles(m_GraphicsContext);
    ASSERT_TRUE(dmGraphics::ReloadProgram(m_GraphicsContext, program, &desc, 0, 0));
    ASSERT_FALSE(WebGPUIsTextureBindable(GetTexture(m_Context, texture)));
    ASSERT_TRUE(WebGPUIsTextureBindable(m_Context->m_DefaultTexture2DArray));
    DrawPixel(rt, program, texture, bgra);
    ASSERT_EQ(0u, bgra[0]);
    ASSERT_EQ(0u, bgra[1]);
    ASSERT_EQ(0u, bgra[2]);
    ASSERT_EQ(0u, bgra[3]);

    WebGPUSetTexture(m_GraphicsContext, texture, params);
    DrawPixel(rt, program, texture, bgra);
    ASSERT_EQ(0u, bgra[0]);
    ASSERT_EQ(0u, bgra[1]);
    ASSERT_EQ(255u, bgra[2]);
    ASSERT_EQ(255u, bgra[3]);
    AssertNoValidationErrors();

    WebGPUDeleteTexture(m_GraphicsContext, texture);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
    DeleteRenderTarget(rt);
}

// The first page uploaded after a device loss allocates the texture array again. Verifies that the array keeps the
// format it was created with when the page has another format with the same storage (RGB and RGBA), in both
// directions. Guards against a readback that needs another buffer size after the restore.
TEST_F(WebGPUDeviceLossTest, TextureArrayKeepsFormatAfterPageUpload)
{
    if (!m_HasDevice)
    {
        SKIP();
    }

    const dmGraphics::TextureFormat formats[2] = { dmGraphics::TEXTURE_FORMAT_RGB, dmGraphics::TEXTURE_FORMAT_RGBA };
    for (uint32_t i = 0; i < 2; ++i)
    {
        const dmGraphics::TextureFormat format      = formats[i];
        const dmGraphics::TextureFormat page_format = formats[1 - i];
        const uint8_t pixels[8] = { 10, 20, 30, 40, 50, 60, 70, 80 };

        dmGraphics::TextureCreationParams creation_params;
        creation_params.m_Type       = dmGraphics::TEXTURE_TYPE_2D_ARRAY;
        creation_params.m_Width      = 1;
        creation_params.m_Height     = 1;
        creation_params.m_LayerCount = 2;
        dmGraphics::HTexture texture = WebGPUNewTexture(m_GraphicsContext, creation_params);

        dmGraphics::TextureParams params;
        params.m_Data       = pixels;
        params.m_Width      = 1;
        params.m_Height     = 1;
        params.m_LayerCount = 2;
        params.m_Format     = format;
        WebGPUSetTexture(m_GraphicsContext, texture, params);

        dmGraphics::TextureParams page = params;
        page.m_LayerCount = 1;
        page.m_Slice      = 1;
        page.m_SubUpdate  = true;
        page.m_Format     = page_format;

        dmGraphics::ReadbackParams read;
        read.m_Slice = 1;
        const uint32_t size = dmGraphics::GetTextureReadbackSize(dmGraphics::GetTextureInfo(m_GraphicsContext, texture), read);
        ASSERT_EQ(format == dmGraphics::TEXTURE_FORMAT_RGB ? 3u : 4u, size);
        WebGPUSetTexture(m_GraphicsContext, texture, page);
        ASSERT_EQ(size, dmGraphics::GetTextureReadbackSize(dmGraphics::GetTextureInfo(m_GraphicsContext, texture), read));

        LoseAndRestoreDevice();
        PushValidationScope();
        WebGPURecreateGraphicsHandles(m_GraphicsContext);
        WebGPUSetTexture(m_GraphicsContext, texture, page);
        ASSERT_TRUE(WebGPUIsTextureBindable(GetTexture(m_Context, texture)));
        ASSERT_EQ(format, GetTexture(m_Context, texture)->m_Base.m_Format);
        ASSERT_EQ(size, dmGraphics::GetTextureReadbackSize(dmGraphics::GetTextureInfo(m_GraphicsContext, texture), read));
        AssertNoValidationErrors();

        WebGPUDeleteTexture(m_GraphicsContext, texture);
    }
}

// A runtime storage texture of the lost device is replaced by the default storage texture until it is uploaded
// again. Verifies that the default matches the storage texture format of the binding layout. Guards against the
// restored device rejecting the bind group with a format mismatch.
TEST_F(WebGPUDeviceLossTest, StaleStorageTextureBindsDefault)
{
    if (!m_HasDevice)
    {
        SKIP();
    }

    dmGraphics::ShaderDesc::Shader shaders[2] = { m_Shaders[0], m_Shaders[1] };
    shaders[1].m_Source.m_Data  = (uint8_t*) STORAGE_TEXTURE_FRAGMENT_SOURCE;
    shaders[1].m_Source.m_Count = strlen(STORAGE_TEXTURE_FRAGMENT_SOURCE);
    dmGraphics::ShaderDesc::ResourceBinding storage_texture = m_Texture;
    storage_texture.m_Type.m_Type.m_ShaderType = dmGraphics::ShaderDesc::SHADER_TYPE_IMAGE2D;
    dmGraphics::ShaderDesc desc = m_ShaderDesc;
    desc.m_Shaders.m_Data               = shaders;
    desc.m_Reflection.m_Textures.m_Data = &storage_texture;

    dmGraphics::HRenderTarget rt = NewRenderTarget();
    dmGraphics::HProgram program = WebGPUNewProgram(m_GraphicsContext, &desc, 0, 0);
    ASSERT_NE((dmGraphics::HProgram)0, program);

    dmGraphics::TextureCreationParams creation_params;
    creation_params.m_Type          = dmGraphics::TEXTURE_TYPE_IMAGE_2D;
    creation_params.m_Width         = 1;
    creation_params.m_Height        = 1;
    creation_params.m_UsageHintBits = dmGraphics::TEXTURE_USAGE_FLAG_STORAGE | dmGraphics::TEXTURE_USAGE_FLAG_SAMPLE;
    dmGraphics::HTexture texture = WebGPUNewTexture(m_GraphicsContext, creation_params);
    const float black[4] = {};
    dmGraphics::TextureParams params;
    params.m_Data   = black;
    params.m_Width  = 1;
    params.m_Height = 1;
    params.m_Format = dmGraphics::TEXTURE_FORMAT_RGBA32F;
    WebGPUSetTexture(m_GraphicsContext, texture, params);

    uint8_t bgra[4] = {};
    PushValidationScope();
    DrawPixel(rt, program, texture, bgra);
    ASSERT_EQ(255u, bgra[2]);
    AssertNoValidationErrors();

    LoseAndRestoreDevice();
    PushValidationScope();
    WebGPURecreateGraphicsHandles(m_GraphicsContext);
    ASSERT_TRUE(dmGraphics::ReloadProgram(m_GraphicsContext, program, &desc, 0, 0));
    ASSERT_FALSE(WebGPUIsTextureBindable(GetTexture(m_Context, texture)));
    DrawPixel(rt, program, texture, bgra);
    ASSERT_EQ(255u, bgra[2]);
    AssertNoValidationErrors();

    WebGPUDeleteTexture(m_GraphicsContext, texture);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
    DeleteRenderTarget(rt);
}

// A runtime texture of the lost device that a compute program samples is replaced by a default texture until it
// is uploaded again. Verifies that the sampler of the default matches the non-filtering sampler binding of compute
// programs. Guards against the restored device rejecting the bind group with a filtering sampler.
TEST_F(WebGPUDeviceLossTest, StaleTextureInComputeBindsNonFilteringSampler)
{
    if (!m_HasDevice)
    {
        SKIP();
    }

    dmGraphics::ShaderDesc::Shader shader = m_Shaders[1];
    shader.m_ShaderType    = dmGraphics::ShaderDesc::SHADER_TYPE_COMPUTE;
    shader.m_Source.m_Data  = (uint8_t*) COMPUTE_SAMPLER_SOURCE;
    shader.m_Source.m_Count = strlen(COMPUTE_SAMPLER_SOURCE);
    dmGraphics::ShaderDesc::ResourceBinding bindings[2] = { m_Texture, m_Texture };
    bindings[0].m_StageFlags                        = dmGraphics::SHADER_STAGE_FLAG_COMPUTE;
    bindings[1].m_StageFlags                        = dmGraphics::SHADER_STAGE_FLAG_COMPUTE;
    bindings[1].m_Name                              = "color_separated";
    bindings[1].m_NameHash                          = dmHashString64("color_separated");
    bindings[1].m_Type.m_Type.m_ShaderType          = dmGraphics::ShaderDesc::SHADER_TYPE_SAMPLER;
    bindings[1].m_Binding                           = 1;
    bindings[1].m_Bindinginfo.m_SamplerTextureIndex = 0;
    dmGraphics::ShaderDesc desc = m_ShaderDesc;
    desc.m_Shaders.m_Data                = &shader;
    desc.m_Shaders.m_Count               = 1;
    desc.m_Reflection.m_Textures.m_Data  = bindings;
    desc.m_Reflection.m_Textures.m_Count = 2;

    dmGraphics::HProgram program = WebGPUNewProgram(m_GraphicsContext, &desc, 0, 0);
    ASSERT_NE((dmGraphics::HProgram)0, program);

    const uint8_t red[4] = { 255, 0, 0, 255 };
    dmGraphics::HTexture texture = NewTexture(red);
    WebGPUSetTextureParams(m_GraphicsContext, texture, dmGraphics::TEXTURE_FILTER_NEAREST, dmGraphics::TEXTURE_FILTER_NEAREST, dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE, dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE, dmGraphics::TEXTURE_WRAP_CLAMP_TO_EDGE, 1.0f);

    PushValidationScope();
    Dispatch(program, texture);
    AssertNoValidationErrors();

    LoseAndRestoreDevice();
    PushValidationScope();
    WebGPURecreateGraphicsHandles(m_GraphicsContext);
    ASSERT_TRUE(dmGraphics::ReloadProgram(m_GraphicsContext, program, &desc, 0, 0));
    ASSERT_FALSE(WebGPUIsTextureBindable(GetTexture(m_Context, texture)));
    Dispatch(program, texture);
    AssertNoValidationErrors();

    WebGPUDeleteTexture(m_GraphicsContext, texture);
    dmGraphics::DeleteProgram(m_GraphicsContext, program);
}

// Buffers keep their capacity and are recreated on the new device by their next write, also by a
// partial one. Guards against writes into, and bindings of, buffers of the lost device.
TEST_F(WebGPUDeviceLossTest, BuffersAreRecreatedOnWrite)
{
    if (!m_HasDevice)
    {
        SKIP();
    }

    const uint32_t data[4] = { 1, 2, 3, 4 };
    dmGraphics::HVertexBuffer vertex_buffer = WebGPUNewVertexBuffer(m_GraphicsContext, sizeof(data), data, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
    dmGraphics::HUniformBuffer uniform_buffer = WebGPUNewUniformBuffer(m_GraphicsContext, 0, sizeof(data));
    dmGraphics::HStorageBuffer storage_buffer = WebGPUNewStorageBuffer(m_GraphicsContext, sizeof(data), data, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
    dmGraphics::WebGPUBuffer* vertex = (dmGraphics::WebGPUBuffer*) vertex_buffer;
    dmGraphics::WebGPUUniformBuffer* uniform = (dmGraphics::WebGPUUniformBuffer*) uniform_buffer;
    dmGraphics::WebGPUStorageBuffer* storage = (dmGraphics::WebGPUStorageBuffer*) storage_buffer;

    LoseAndRestoreDevice();
    PushValidationScope();
    ASSERT_TRUE(WebGPUIsStale(vertex->m_DeviceGeneration));
    ASSERT_TRUE(WebGPUIsStale(uniform->m_DeviceGeneration));
    ASSERT_TRUE(WebGPUIsStale(storage->m_DeviceGeneration));

    WebGPUSetVertexBufferSubData(vertex_buffer, 4, 4, &data[1]);
    ASSERT_FALSE(WebGPUIsStale(vertex->m_DeviceGeneration));
    ASSERT_EQ(sizeof(data), vertex->m_Base.m_Size);
    ASSERT_EQ(sizeof(data), vertex->m_Used);
    WebGPUSetUniformBuffer(m_GraphicsContext, uniform_buffer, 0, sizeof(data), data);
    ASSERT_FALSE(WebGPUIsStale(uniform->m_DeviceGeneration));
    WebGPUSetStorageBufferSubData(m_GraphicsContext, storage_buffer, 0, sizeof(data), data);
    ASSERT_FALSE(WebGPUIsStale(storage->m_DeviceGeneration));
    AssertNoValidationErrors();

    WebGPUDeleteStorageBuffer(m_GraphicsContext, storage_buffer);
    WebGPUDeleteUniformBuffer(m_GraphicsContext, uniform_buffer);
    WebGPUDeleteVertexBuffer(vertex_buffer);
}

// Uniform buffers recreated on the new device keep the content written before the loss: one is
// never written again (as material buffers), the other gets only a partial write (as the light
// buffer). Guards against restored draws reading zeros from uniform buffers.
// Buffers and textures of a lost device are released when they are recreated on the new one. Verifies that the
// tracked graphics memory is the same after the recreation as before the loss, and that deleting the objects, also
// stale ones that were never recreated, returns it to the starting value. Guards against memory counters that
// grow with every device loss.
TEST_F(WebGPUDeviceLossTest, GraphicsMemoryIsKeptAcrossLoss)
{
    if (!m_HasDevice)
    {
        SKIP();
    }

    dmGraphics::MemoryTracker& memory = m_Context->m_BaseContext.m_Memory;
    memory.m_Enabled = true;
    // The default textures are created again on the restored device, now with tracking
    LoseAndRestoreDevice();
    WebGPURecreateGraphicsHandles(m_GraphicsContext);
    PushValidationScope();
    dmGraphics::MemoryStats start;
    memory.Snapshot(&start, 0, 0);

    const uint8_t rgba[4] = { 255, 0, 0, 255 };
    const uint32_t data[3] = { 1, 2, 3 };
    dmGraphics::HVertexBuffer vertex_buffer = WebGPUNewVertexBuffer(m_GraphicsContext, 10, data, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
    dmGraphics::HIndexBuffer index_buffer = WebGPUNewIndexBuffer(m_GraphicsContext, 6, data, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
    dmGraphics::HUniformBuffer uniform_buffer = WebGPUNewUniformBuffer(m_GraphicsContext, 0, 16);
    dmGraphics::HStorageBuffer storage_buffer = WebGPUNewStorageBuffer(m_GraphicsContext, sizeof(data), data, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
    dmGraphics::HStorageBuffer unused_storage_buffer = WebGPUNewStorageBuffer(m_GraphicsContext, sizeof(data), data, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
    dmGraphics::TextureCreationParams creation_params;
    dmGraphics::HTexture texture = WebGPUNewTexture(m_GraphicsContext, creation_params);
    UploadTexture(texture, rgba);
    dmGraphics::HTexture unused_texture = WebGPUNewTexture(m_GraphicsContext, creation_params);
    UploadTexture(unused_texture, rgba);
    dmGraphics::HRenderTarget rt = NewRenderTarget();
    dmGraphics::MemoryStats created;
    memory.Snapshot(&created, 0, 0);
    ASSERT_GT(created.GetTotalBytes(), start.GetTotalBytes());
    AssertNoValidationErrors();

    for (uint32_t loss = 0; loss < 2; ++loss)
    {
        LoseAndRestoreDevice();
        PushValidationScope();
        WebGPURecreateGraphicsHandles(m_GraphicsContext);
        WebGPUSetVertexBufferData(vertex_buffer, 10, data, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
        WebGPUSetIndexBufferData(index_buffer, 6, data, dmGraphics::BUFFER_USAGE_STATIC_DRAW);
        WebGPUSetUniformBuffer(m_GraphicsContext, uniform_buffer, 0, sizeof(rgba), rgba);
        WebGPUSetStorageBufferSubData(m_GraphicsContext, storage_buffer, 0, sizeof(data), data);
        UploadTexture(texture, rgba);
        dmGraphics::MemoryStats restored;
        memory.Snapshot(&restored, 0, 0);
        for (uint32_t i = 0; i < dmGraphics::MEMORY_TYPE_COUNT; ++i)
        {
            ASSERT_EQ(created.m_Bytes[i], restored.m_Bytes[i]);
        }
        AssertNoValidationErrors();
    }

    DeleteRenderTarget(rt);
    WebGPUDeleteTexture(m_GraphicsContext, unused_texture);
    WebGPUDeleteTexture(m_GraphicsContext, texture);
    WebGPUDeleteStorageBuffer(m_GraphicsContext, unused_storage_buffer);
    WebGPUDeleteStorageBuffer(m_GraphicsContext, storage_buffer);
    WebGPUDeleteUniformBuffer(m_GraphicsContext, uniform_buffer);
    WebGPUDeleteIndexBuffer(index_buffer);
    WebGPUDeleteVertexBuffer(vertex_buffer);
    dmGraphics::MemoryStats deleted;
    memory.Snapshot(&deleted, 0, 0);
    for (uint32_t i = 0; i < dmGraphics::MEMORY_TYPE_COUNT; ++i)
    {
        ASSERT_EQ(start.m_Bytes[i], deleted.m_Bytes[i]);
    }
}

TEST_F(WebGPUDeviceLossTest, UniformBuffersKeepContent)
{
    if (!m_HasDevice)
    {
        SKIP();
    }

    ColorsShaderDesc colors(m_Shaders[0], false);
    dmGraphics::ShaderDesc& desc = colors.m_Desc;
    dmGraphics::HRenderTarget rt = NewRenderTarget();
    dmGraphics::HProgram program = WebGPUNewProgram(m_GraphicsContext, &desc, 0, 0);
    ASSERT_NE((dmGraphics::HProgram)0, program);
    dmGraphics::WebGPUProgram* webgpu_program = (dmGraphics::WebGPUProgram*) program;
    const dmGraphics::UniformBufferLayout layout = *(dmGraphics::UniformBufferLayout*) webgpu_program->m_BaseProgram.m_ResourceBindings[0][0].m_BindingUserData;
    const dmVMath::Vector4 contents[2][2] = {
        { dmVMath::Vector4(1, 0, 0, 1), dmVMath::Vector4(0, 0, 0, 0) },
        { dmVMath::Vector4(0, 1, 0, 1), dmVMath::Vector4(0, 0, 0, 0) },
    };
    dmGraphics::HUniformBuffer buffers[2];
    for (uint32_t i = 0; i < 2; ++i)
    {
        buffers[i] = WebGPUNewUniformBuffer(m_GraphicsContext, layout, sizeof(contents[i]));
        WebGPUSetUniformBuffer(m_GraphicsContext, buffers[i], 0, sizeof(contents[i]), contents[i]);
    }

    // BGRA, as returned by ReadPixels()
    const uint8_t before[2][4] = { { 0, 0, 255, 255 }, { 0, 255, 0, 255 } };
    for (uint32_t i = 0; i < 2; ++i)
    {
        uint8_t bgra[4] = {};
        DrawUniformPixel(rt, program, buffers[i], bgra);
        ASSERT_EQ(0, memcmp(before[i], bgra, sizeof(bgra)));
    }

    LoseAndRestoreDevice();
    PushValidationScope();
    WebGPURecreateGraphicsHandles(m_GraphicsContext);
    ASSERT_TRUE(dmGraphics::ReloadProgram(m_GraphicsContext, program, &desc, 0, 0));
    const dmVMath::Vector4 tint(0, 0, 1, 0);
    WebGPUSetUniformBuffer(m_GraphicsContext, buffers[1], sizeof(dmVMath::Vector4), sizeof(tint), &tint);

    const uint8_t after[2][4] = { { 0, 0, 255, 255 }, { 255, 255, 0, 255 } };
    for (uint32_t i = 0; i < 2; ++i)
    {
        uint8_t bgra[4] = {};
        DrawUniformPixel(rt, program, buffers[i], bgra);
        ASSERT_EQ(0, memcmp(after[i], bgra, sizeof(bgra)));
    }

    AssertNoValidationErrors();

    for (uint32_t i = 0; i < 2; ++i)
    {
        WebGPUDeleteUniformBuffer(m_GraphicsContext, buffers[i]);
    }

    dmGraphics::DeleteProgram(m_GraphicsContext, program);
    DeleteRenderTarget(rt);
}

// Storage buffers recreated on the new device keep the content uploaded before the loss: written
// once at creation, resized by a full write, kept by a write without data, and partially written
// after the loss. Guards against restored draws reading zeros from storage buffers.
TEST_F(WebGPUDeviceLossTest, StorageBuffersKeepContent)
{
    if (!m_HasDevice)
    {
        SKIP();
    }

    ColorsShaderDesc colors(m_Shaders[0], true);
    dmGraphics::ShaderDesc& desc = colors.m_Desc;
    dmGraphics::HRenderTarget rt = NewRenderTarget();
    dmGraphics::HProgram program = WebGPUNewProgram(m_GraphicsContext, &desc, 0, 0);
    ASSERT_NE((dmGraphics::HProgram)0, program);

    const dmVMath::Vector4 contents[4][2] = {
        { dmVMath::Vector4(1, 0, 0, 1), dmVMath::Vector4(0, 0, 0, 0) },
        { dmVMath::Vector4(0, 1, 0, 1), dmVMath::Vector4(0, 0, 0, 0) },
        { dmVMath::Vector4(0, 0, 1, 1), dmVMath::Vector4(0, 0, 0, 0) },
        { dmVMath::Vector4(1, 1, 0, 1), dmVMath::Vector4(0, 0, 0, 0) },
    };
    dmGraphics::HStorageBuffer buffers[4];
    for (uint32_t i = 0; i < 4; ++i)
    {
        const uint32_t size = i == 2 ? sizeof(dmVMath::Vector4) : sizeof(contents[i]);
        buffers[i] = WebGPUNewStorageBuffer(m_GraphicsContext, size, contents[i], dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
    }

    WebGPUSetStorageBufferData(m_GraphicsContext, buffers[2], sizeof(contents[2]), contents[2], dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
    WebGPUSetStorageBufferData(m_GraphicsContext, buffers[3], sizeof(contents[3]), 0, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);

    // BGRA, as returned by ReadPixels()
    const uint8_t before[4][4] = { { 0, 0, 255, 255 }, { 0, 255, 0, 255 }, { 255, 0, 0, 255 }, { 0, 255, 255, 255 } };
    for (uint32_t i = 0; i < 4; ++i)
    {
        uint8_t bgra[4] = {};
        DrawStoragePixel(rt, program, buffers[i], bgra);
        ASSERT_EQ(0, memcmp(before[i], bgra, sizeof(bgra)));
    }

    LoseAndRestoreDevice();
    PushValidationScope();
    WebGPURecreateGraphicsHandles(m_GraphicsContext);
    ASSERT_TRUE(dmGraphics::ReloadProgram(m_GraphicsContext, program, &desc, 0, 0));
    const dmVMath::Vector4 tint(0, 0, 1, 0);
    WebGPUSetStorageBufferSubData(m_GraphicsContext, buffers[1], sizeof(dmVMath::Vector4), sizeof(tint), &tint);

    const uint8_t after[4][4] = { { 0, 0, 255, 255 }, { 255, 255, 0, 255 }, { 255, 0, 0, 255 }, { 0, 255, 255, 255 } };
    for (uint32_t i = 0; i < 4; ++i)
    {
        uint8_t bgra[4] = {};
        DrawStoragePixel(rt, program, buffers[i], bgra);
        ASSERT_EQ(0, memcmp(after[i], bgra, sizeof(bgra)));
    }

    AssertNoValidationErrors();

    for (uint32_t i = 0; i < 4; ++i)
    {
        WebGPUDeleteStorageBuffer(m_GraphicsContext, buffers[i]);
    }

    dmGraphics::DeleteProgram(m_GraphicsContext, program);
    DeleteRenderTarget(rt);
}

// A storage buffer recreated by the first draw on the new device is read by that draw, written by the second and
// read by the third, all into the same render target. Verifies that the write still gets a render pass of its own.
// Guards against the recreated buffer losing its use in the current pass, which failed validation as a read and
// a write in one usage scope.
TEST_F(WebGPUDeviceLossTest, StorageBufferIsReadThenWrittenAfterRestore)
{
    if (!m_HasDevice)
    {
        SKIP();
    }

    ColorsShaderDesc read_desc(m_Shaders[0], true);
    ColorsShaderDesc write_desc(m_Shaders[0], true);
    write_desc.m_Shaders[1].m_Source.m_Data   = (uint8_t*) STORAGE_WRITE_FRAGMENT_SOURCE;
    write_desc.m_Shaders[1].m_Source.m_Count  = strlen(STORAGE_WRITE_FRAGMENT_SOURCE);
    write_desc.m_Colors.m_ResourceAccessFlags = dmGraphics::SHADER_RESOURCE_ACCESS_READ | dmGraphics::SHADER_RESOURCE_ACCESS_WRITE;

    dmGraphics::HRenderTarget rt = NewRenderTarget();
    dmGraphics::HProgram reader = WebGPUNewProgram(m_GraphicsContext, &read_desc.m_Desc, 0, 0);
    dmGraphics::HProgram writer = WebGPUNewProgram(m_GraphicsContext, &write_desc.m_Desc, 0, 0);
    ASSERT_NE((dmGraphics::HProgram)0, reader);
    ASSERT_NE((dmGraphics::HProgram)0, writer);
    const dmVMath::Vector4 red[2] = { dmVMath::Vector4(1, 0, 0, 1), dmVMath::Vector4(0, 0, 0, 0) };
    dmGraphics::HStorageBuffer buffer = WebGPUNewStorageBuffer(m_GraphicsContext, sizeof(red), red, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);

    LoseAndRestoreDevice();
    PushValidationScope();
    WebGPURecreateGraphicsHandles(m_GraphicsContext);
    ASSERT_TRUE(dmGraphics::ReloadProgram(m_GraphicsContext, reader, &read_desc.m_Desc, 0, 0));
    ASSERT_TRUE(dmGraphics::ReloadProgram(m_GraphicsContext, writer, &write_desc.m_Desc, 0, 0));

    BeginPixel(rt, reader);
    WebGPUEnableStorageBuffer(m_GraphicsContext, buffer, 0, 0);
    WebGPUDraw(m_GraphicsContext, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
    WebGPUEnableProgram(m_GraphicsContext, writer);
    WebGPUEnableStorageBuffer(m_GraphicsContext, buffer, 0, 0);
    WebGPUDraw(m_GraphicsContext, dmGraphics::PRIMITIVE_TRIANGLES, 0, 3, 1);
    WebGPUEnableProgram(m_GraphicsContext, reader);
    WebGPUEnableStorageBuffer(m_GraphicsContext, buffer, 0, 0);
    uint8_t bgra[4] = {};
    EndPixel(bgra);
    AssertNoValidationErrors();
    const uint8_t green[4] = { 0, 255, 0, 255 };
    ASSERT_EQ(0, memcmp(green, bgra, sizeof(bgra)));

    WebGPUDeleteStorageBuffer(m_GraphicsContext, buffer);
    dmGraphics::DeleteProgram(m_GraphicsContext, reader);
    dmGraphics::DeleteProgram(m_GraphicsContext, writer);
    DeleteRenderTarget(rt);
}

int main(int argc, char** argv)
{
    // Program creation selects shaders through the installed function table
    GraphicsAdapterWebGPU();
    dmGraphics::InstallAdapter(dmGraphics::ADAPTER_FAMILY_WEBGPU);
    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
