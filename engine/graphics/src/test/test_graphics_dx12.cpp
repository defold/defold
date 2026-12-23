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
#include <dlib/array.h>
#include <dlib/dstrings.h>
#include <dlib/time.h>
#include <wrl/client.h>
#include "graphics_adapter.h"
#include "shaderc_dxc.h"
#include "test_app_graphics.h"
#include "read_pixels_tests.h"
#include "dx12/graphics_dx12_private.h"

using Microsoft::WRL::ComPtr;
using namespace dmGraphics;
namespace dmGraphics
{
    extern DX12Context* g_DX12Context;
}
extern "C" void GraphicsAdapterDX12();

static void ReleasePipeline(void*, const uint64_t*, DX12Pipeline* pipeline)
{
    (*pipeline)->Release();
}

static bool IsTestAdapterSupported()
{
    return true;
}

static void RequireHR(HRESULT hr)
{
    ASSERT_EQ(S_OK, hr);
}

static HRESULT CompileShaderSM6(const char* source, const char* profile, IDxcBlob** shader, ID3D12ShaderReflection** reflection = 0)
{
    ComPtr<IDxcBlobUtf8> errors;
    HRESULT hr = dmShaderc::CompileDXC(source, strlen(source), "main", profile, shader, &errors, reflection);
    if (FAILED(hr) && errors)
    {
        printf("%s\n", errors->GetStringPointer());
    }
    return hr;
}

// Build real DXIL and serialized signatures, then load via the public program API.
struct TestProgram
{
    ShaderDesc         m_Desc;
    // Own the compiled blobs referenced by the descriptor until the test finishes.
    dmArray<IUnknown*> m_Blobs;
    dmArray<ID3D12ShaderReflection*> m_Reflections;

    TestProgram()
    {
        memset(&m_Desc, 0, sizeof(m_Desc));
        m_Blobs.SetCapacity(4);
    }

    ~TestProgram()
    {
        for (uint32_t i = 0; i < m_Desc.m_Shaders.m_Count; ++i)
        {
            m_Reflections[i]->Release();
            free(m_Desc.m_Shaders[i].m_HlslResourceMapping.m_Data);
            free(m_Desc.m_Shaders[i].m_HlslShaderOutputs.m_Data);
        }
        DeleteShaderDesc(&m_Desc);
        for (uint32_t i = 0; i < m_Blobs.Size(); ++i)
        {
            m_Blobs[i]->Release();
        }
    }

    void AddShaderStage(const char* source, ShaderDesc::ShaderType stage)
    {
        ComPtr<IDxcBlob> code;
        const char* profile = "ps_6_0";
        if (stage == ShaderDesc::SHADER_TYPE_COMPUTE)
        {
            profile = "cs_6_0";
        }
        else if (stage == ShaderDesc::SHADER_TYPE_VERTEX)
        {
            profile = "vs_6_0";
        }
        ComPtr<ID3D12ShaderReflection> reflection;
        HRESULT hr = CompileShaderSM6(source, profile, &code, &reflection);
        RequireHR(hr);
        AddShader(&m_Desc, ShaderDesc::LANGUAGE_HLSL_60, stage, (uint8_t*)code->GetBufferPointer(), (uint32_t)code->GetBufferSize());
        if (stage == ShaderDesc::SHADER_TYPE_FRAGMENT)
        {
            dmArray<dmShaderc::HLSLShaderOutput> outputs;
            RequireHR(dmShaderc::GetHLSLShaderOutputs(reflection.Get(), outputs));
            ShaderDesc::Shader& shader = m_Desc.m_Shaders[m_Desc.m_Shaders.m_Count - 1];
            shader.m_HlslShaderOutputs.m_Count = outputs.Size();
            shader.m_HlslShaderOutputs.m_Data = (ShaderDesc::HLSLShaderOutput*)calloc(outputs.Size(), sizeof(ShaderDesc::HLSLShaderOutput));
            for (uint32_t i = 0; i < outputs.Size(); ++i)
            {
                ShaderDesc::HLSLShaderOutput& output = shader.m_HlslShaderOutputs[i];
                output.m_Location = outputs[i].m_Location;
                output.m_ComponentCount = outputs[i].m_ComponentCount;
                switch (outputs[i].m_Type)
                {
                    case dmShaderc::BASE_TYPE_UINT32:
                        output.m_ComponentType = ShaderDesc::HLSLShaderOutput::COMPONENT_TYPE_UINT32;
                        break;
                    case dmShaderc::BASE_TYPE_INT32:
                        output.m_ComponentType = ShaderDesc::HLSLShaderOutput::COMPONENT_TYPE_SINT32;
                        break;
                    default:
                        output.m_ComponentType = ShaderDesc::HLSLShaderOutput::COMPONENT_TYPE_FLOAT32;
                        break;
                }
            }
        }
        if (m_Blobs.Full())
        {
            m_Blobs.OffsetCapacity(4);
        }
        m_Blobs.Push(code.Detach());
        m_Reflections.EnsureSize(m_Desc.m_Shaders.m_Count);
        m_Reflections[m_Desc.m_Shaders.m_Count - 1] = reflection.Detach();
    }

    void SetRootSignature(const char* text)
    {
        ComPtr<ID3DBlob> root, errors;
        const char* prefix = "#define main \"";
        const char* suffix = "\"\n";
        dmArray<char> source;
        source.SetCapacity((uint32_t)(strlen(prefix) + strlen(text) + strlen(suffix) + 1));
        source.SetSize(source.Capacity());
        dmSnPrintf(source.Begin(), source.Size(), "%s%s%s", prefix, text, suffix);
        RequireHR(D3DCompile(source.Begin(), source.Size() - 1, 0, 0, 0, "main", "rootsig_1_0", 0, 0, &root, &errors));
        m_Desc.m_HlslRootSignature.m_Data = (uint8_t*)root->GetBufferPointer();
        m_Desc.m_HlslRootSignature.m_Count = (uint32_t)root->GetBufferSize();
        if (m_Blobs.Full())
        {
            m_Blobs.OffsetCapacity(4);
        }
        m_Blobs.Push(root.Detach());
    }

    void AddBinding(const char* name, uint32_t binding, uint32_t root_index, ShaderDesc::ShaderDataType type, BindingType family, uint32_t shader_index = 0)
    {
        AddShaderResource(&m_Desc, name, type, binding, 0, family);
        AddResourceMapping(name, binding, root_index, shader_index);
    }

    void AddResourceMapping(const char* name, uint32_t binding, uint32_t root_index, uint32_t shader_index)
    {
        ShaderDesc::Shader& shader = m_Desc.m_Shaders[shader_index];
        shader.m_HlslResourceMapping.m_Data = (ShaderDesc::HLSLResourceMapping*)realloc(shader.m_HlslResourceMapping.m_Data,
            sizeof(ShaderDesc::HLSLResourceMapping) * (shader.m_HlslResourceMapping.m_Count + 1));
        ShaderDesc::HLSLResourceMapping& map = shader.m_HlslResourceMapping.m_Data[shader.m_HlslResourceMapping.m_Count++];
        memset(&map, 0, sizeof(map));
        map.m_NameHash = dmHashString64(name);
        map.m_Binding = binding;
        map.m_RootParameterIndex = root_index;
        D3D12_SHADER_INPUT_BIND_DESC desc = {};
        if (SUCCEEDED(m_Reflections[shader_index]->GetResourceBindingDescByName(name, &desc)) && desc.Type == D3D_SIT_TEXTURE)
        {
            map.m_SrvDimension  = desc.Dimension;
            map.m_SrvReturnType = desc.ReturnType;
        }
    }

    HProgram CreateProgram(HContext context)
    {
        char error[1024] = {};
        HProgram program = NewProgram(context, &m_Desc, error, sizeof(error));
        if (!program)
        {
            printf("Program load: %s\n", error);
        }
        return program;
    }
};

static const char* FULLSCREEN_VS =
    "float4 main(uint id:SV_VertexID):SV_Position {float2 p[3]={float2(-1,-1),float2(-1,3),float2(3,-1)};"
    "return float4(p[id],0.5,1);"
    "}";

struct DX12Test : public jc_test_base_class
{
    DX12Context* m_Context;
    ComPtr<ID3D12InfoQueue> m_Info;
    ComPtr<ID3D12CommandAllocator> m_Allocator;
    ComPtr<ID3D12Fence> m_Fence;
    dmArray<HTexture> m_Textures;

    HContext GetContext()
    {
        return (HContext)m_Context;
    }

    DX12FrameResource& GetFrame()
    {
        return m_Context->m_FrameResources[0];
    }

    void SetUp() override
    {
        ComPtr<ID3D12Debug> debug;
        RequireHR(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
        debug->EnableDebugLayer();
        ComPtr<IDXGIFactory4> factory;
        RequireHR(CreateDXGIFactory1(IID_PPV_ARGS(&factory)));
        ComPtr<IDXGIAdapter> warp;
        RequireHR(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)));
        m_Context = new DX12Context();
        g_DX12Context = m_Context;
        RequireHR(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_Context->m_Device)));
        RequireHR(m_Context->m_Device->QueryInterface(IID_PPV_ARGS(&m_Info)));
        D3D12_MESSAGE_ID clear_warnings[] = {
            D3D12_MESSAGE_ID_CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE,
            D3D12_MESSAGE_ID_CLEARDEPTHSTENCILVIEW_MISMATCHINGCLEARVALUE,
        };
        D3D12_INFO_QUEUE_FILTER filter = {};
        filter.DenyList.NumIDs = DM_ARRAY_SIZE(clear_warnings);
        filter.DenyList.pIDList = clear_warnings;
        RequireHR(m_Info->PushStorageFilter(&filter));
        D3D12_COMMAND_QUEUE_DESC queue = {};
        RequireHR(m_Context->m_Device->CreateCommandQueue(&queue, IID_PPV_ARGS(&m_Context->m_CommandQueue)));
        RequireHR(m_Context->m_Device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_Allocator)));
        RequireHR(m_Context->m_Device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_Allocator.Get(), 0, IID_PPV_ARGS(&m_Context->m_CommandList)));
        RequireHR(m_Context->m_Device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_Fence)));
        // The fixture skips BeginFrame, so reserve the first frame fence value here.
        GetFrame().m_Fence = m_Fence.Get();
        GetFrame().m_FenceValue = 1;
        GetFrame().m_CommandAllocator = m_Allocator.Get();
        SetContextFeatureSupported(&m_Context->m_BaseContext, CONTEXT_FEATURE_STORAGE_BUFFER);
        SetupIndirectDraw(m_Context);
        m_Context->m_BaseContext.m_Limits.m_MaxStorageBufferRange = 128ull * 1024 * 1024;
        m_Context->m_BaseContext.m_DefaultTextureMinFilter = TEXTURE_FILTER_NEAREST;
        m_Context->m_BaseContext.m_DefaultTextureMagFilter = TEXTURE_FILTER_NEAREST;
        // Match the capability advertised by the production DX12 context.
        SetContextFeatureSupported(&m_Context->m_BaseContext, CONTEXT_FEATURE_UNIFORM_BUFFER);
        m_Context->m_PipelineState = GetDefaultPipelineState();
        GetFrame().m_ScratchBuffer.Initialize(m_Context, 0);
        // Deliberately small to exercise the uniform fallback as well as ring allocations.
        GetFrame().m_UploadRing.Initialize(m_Context, 256 * 300);
        CreateTextureSampler(m_Context, TEXTURE_FILTER_NEAREST, TEXTURE_FILTER_NEAREST, TEXTURE_WRAP_CLAMP_TO_EDGE, TEXTURE_WRAP_CLAMP_TO_EDGE, TEXTURE_WRAP_CLAMP_TO_EDGE, 1, 1);
        m_Context->m_FrameBegun = 1;
    }

    void SubmitAndWait()
    {
        RequireHR(m_Context->m_CommandList->Close());
        ID3D12CommandList* lists[] = { m_Context->m_CommandList };
        m_Context->m_CommandQueue->ExecuteCommandLists(1, lists);
        // A synchronous texture read can already have submitted work on this frame.
        // Signal the value reserved for the pending buffer copies and advance it once.
        DX12FrameResource& frame = GetFrame();
        const uint64_t value = frame.m_FenceValue++;
        RequireHR(m_Context->m_CommandQueue->Signal(frame.m_Fence, value));
        HANDLE event = CreateEvent(0, FALSE, FALSE, 0);
        RequireHR(frame.m_Fence->SetEventOnCompletion(value, event));
        ASSERT_EQ(WAIT_OBJECT_0, WaitForSingleObject(event, 10000));
        CloseHandle(event);
        RequireHR(m_Allocator->Reset());
        RequireHR(m_Context->m_CommandList->Reset(m_Allocator.Get(), 0));
        memset(&m_Context->m_DrawState, 0, sizeof(m_Context->m_DrawState));
        GetFrame().m_ScratchBuffer.m_BoundPool = ~0u;
        RenderTarget* target = GetAssetFromContainer<RenderTarget>(m_Context->m_BaseContext.m_AssetHandleContainer, m_Context->m_CurrentRenderTarget);
        if (target)
            target->m_IsBound = 0;
        m_Context->m_ViewportChanged = 1;
    }

    void TearDown() override
    {
        SubmitAndWait();
        for (uint32_t i = 0; i < m_Textures.Size(); ++i)
        {
            DeleteTexture(GetContext(), m_Textures[i]);
        }

        FlushResourcesToDestroy(GetFrame());
        GetFrame().m_ScratchBuffer.Destroy();
        GetFrame().m_UploadRing.Destroy();
        m_Context->m_PipelineCache.Iterate<void>(ReleasePipeline, 0);
        m_Context->m_CommandList->Close();
        m_Context->m_CommandList->Release();
        if (m_Context->m_DrawIndexedSignature)
        {
            m_Context->m_DrawIndexedSignature->Release();
        }
        m_Context->m_CommandQueue->Release();
        m_Allocator.Reset();
        m_Fence.Reset();
        for (UINT64 i = 0; i < m_Info->GetNumStoredMessages(); ++i)
        {
            SIZE_T size = 0;
            m_Info->GetMessage(i, 0, &size);
            dmArray<uint8_t> buffer;
            buffer.SetCapacity((uint32_t)size);
            buffer.SetSize(buffer.Capacity());
            memset(buffer.Begin(), 0, buffer.Size());
            D3D12_MESSAGE* message = (D3D12_MESSAGE*)buffer.Begin();
            m_Info->GetMessage(i, message, &size);
            if (message->Severity <= D3D12_MESSAGE_SEVERITY_WARNING)
            {
                printf("DX12 validation: %s\n", message->pDescription);
                ASSERT_GT((int)message->Severity, (int)D3D12_MESSAGE_SEVERITY_WARNING);
            }
        }
        m_Info.Reset();
        m_Context->m_Device->Release();
        delete m_Context;
        g_DX12Context = 0;
    }

    HTexture CreateTestTexture(TextureType type, uint16_t width, uint16_t height, uint16_t layers, uint8_t mips)
    {
        const bool is_volume = type == TEXTURE_TYPE_3D || type == TEXTURE_TYPE_IMAGE_3D;
        TextureCreationParams params;
        params.m_Type = type;
        params.m_Width = width;
        params.m_Height = height;
        // Large arrays use the depth field because the layer-count field is only 8 bits.
        params.m_LayerCount = is_volume || layers > 255 ? 1 : layers;
        params.m_Depth = is_volume || layers > 255 ? layers : 1;
        params.m_MipMapCount = mips;
        HTexture texture = NewTexture(GetContext(), params);
        if (m_Textures.Full())
            m_Textures.OffsetCapacity(8);
        m_Textures.Push(texture);
        return texture;
    }

    DX12Texture* GetTextureData(HTexture texture)
    {
        return GetAssetFromContainer<DX12Texture>(m_Context->m_BaseContext.m_AssetHandleContainer, texture);
    }

    HRenderTarget CreateTestRenderTarget(uint32_t width, uint32_t height, uint32_t flags = BUFFER_TYPE_COLOR0_BIT, uint32_t samples = 1)
    {
        RenderTargetCreationParams params;
        params.m_SampleCount = samples;
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            params.m_ColorBufferCreationParams[i].m_Width = params.m_ColorBufferParams[i].m_Width = width;
            params.m_ColorBufferCreationParams[i].m_Height = params.m_ColorBufferParams[i].m_Height = height;
            params.m_ColorBufferParams[i].m_Format = TEXTURE_FORMAT_RGBA;
        }
        params.m_DepthBufferCreationParams.m_Width = params.m_DepthBufferParams.m_Width = width;
        params.m_DepthBufferCreationParams.m_Height = params.m_DepthBufferParams.m_Height = height;
        params.m_DepthBufferParams.m_Format = TEXTURE_FORMAT_DEPTH;
        params.m_StencilBufferCreationParams = params.m_DepthBufferCreationParams;
        params.m_StencilBufferParams = params.m_DepthBufferParams;
        params.m_StencilBufferParams.m_Format = TEXTURE_FORMAT_STENCIL;
        return NewRenderTarget(GetContext(), flags, params);
    }

    HRenderTarget BindTestBackbuffer(uint32_t width, uint32_t height)
    {
        HRenderTarget window = CreateTestRenderTarget(width, height, BUFFER_TYPE_COLOR0_BIT, 1);
        DX12RenderTarget* rt = GetAssetFromContainer<DX12RenderTarget>(m_Context->m_BaseContext.m_AssetHandleContainer, window);
        // Use the target's descriptors for frame zero without a swap chain.
        rt->m_Base.m_Id = DM_RENDERTARGET_BACKBUFFER_ID;
        m_Context->m_MainRenderTarget = window;
        const D3D12_RESOURCE_DESC& desc = GetTextureData(rt->m_Base.m_TextureColor[0])->m_ResourceDesc;
        m_Context->m_BaseContext.m_Width = (uint32_t)desc.Width;
        m_Context->m_BaseContext.m_Height = desc.Height;
        SetContextFeatureSupported(&m_Context->m_BaseContext, CONTEXT_FEATURE_BACKBUFFER_READBACK);
        m_Context->m_RtvDescriptorHeap = rt->m_ColorAttachmentDescriptorHeap;
        SetRenderTarget(GetContext(), 0, RenderTargetBindingParams());
        return window;
    }

    void DrawWithEmptyScissor()
    {
        // The debug layer warns when an intentionally empty scissor clips a nonempty viewport.
        D3D12_MESSAGE_ID expected = D3D12_MESSAGE_ID_DRAW_EMPTY_SCISSOR_RECTANGLE;
        D3D12_INFO_QUEUE_FILTER filter = {};
        filter.DenyList.NumIDs = 1;
        filter.DenyList.pIDList = &expected;
        RequireHR(m_Info->PushStorageFilter(&filter));
        Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
        m_Info->PopStorageFilter();
    }

    void ReadTexture(HTexture texture, uint32_t mip, uint32_t layer, dmArray<uint8_t>& bytes)
    {
        DX12Texture* tex = GetTextureData(texture);
        const uint32_t subresource = D3D12CalcSubresource(mip, layer, 0, tex->m_ResourceDesc.MipLevels, tex->m_ResourceDesc.DepthOrArraySize);
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint;
        UINT rows;
        UINT64 row_bytes, size;
        m_Context->m_Device->GetCopyableFootprints(&tex->m_ResourceDesc, subresource, 1, 0, &footprint, &rows, &row_bytes, &size);
        ComPtr<ID3D12Resource> readback;
        RequireHR(m_Context->m_Device->CreateCommittedResource(
            &CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK),
            D3D12_HEAP_FLAG_NONE,
            &CD3DX12_RESOURCE_DESC::Buffer(size),
            D3D12_RESOURCE_STATE_COPY_DEST,
            0,
            IID_PPV_ARGS(&readback)));
        TransitionTexture(m_Context->m_CommandList, tex, D3D12_RESOURCE_STATE_COPY_SOURCE, subresource, 1);
        CD3DX12_TEXTURE_COPY_LOCATION src(tex->m_Resource, subresource), dst(readback.Get(), footprint);
        m_Context->m_CommandList->CopyTextureRegion(&dst, 0, 0, 0, &src, 0);
        SubmitAndWait();
        uint8_t* mapped;
        RequireHR(readback->Map(0, 0, (void**)&mapped));
        // Strip DX12 row padding from the copied subresource.
        const uint32_t byte_count = (uint32_t)(row_bytes * rows * footprint.Footprint.Depth);
        bytes.SetSize(0);
        bytes.SetCapacity(byte_count);
        bytes.SetSize(byte_count);
        for (UINT row = 0; row < rows * footprint.Footprint.Depth; ++row)
        {
            memcpy(bytes.Begin() + row * row_bytes, mapped + footprint.Offset + row * footprint.Footprint.RowPitch, (size_t)row_bytes);
        }
        readback->Unmap(0, 0);
    }
};

// Repeated and aliased UBO bindings must all be cleared on deletion while their
// GPU allocation remains queued for retirement behind the frame fence.
TEST_F(DX12Test, UniformBufferBindingsAndDeferredDeletion)
{
    ASSERT_TRUE(IsContextFeatureSupported(GetContext(), CONTEXT_FEATURE_UNIFORM_BUFFER));
    HUniformBuffer buffer = NewUniformBuffer(GetContext(), 0, 64);
    HUniformBuffer replacement = NewUniformBuffer(GetContext(), 0, 64);
    DX12UniformBuffer* data = (DX12UniformBuffer*) buffer;
    DX12UniformBuffer* replacement_data = (DX12UniformBuffer*) replacement;
    ASSERT_NE((HUniformBuffer) 0, buffer);
    ASSERT_NE((HUniformBuffer) 0, replacement);

    EnableUniformBuffer(GetContext(), buffer, 0, 2);
    EnableUniformBuffer(GetContext(), buffer, 0, 2);
    DisableUniformBuffer(GetContext(), buffer);
    ASSERT_EQ((DX12UniformBuffer*) 0, m_Context->m_CurrentUniformBuffers[0][2]);

    EnableUniformBuffer(GetContext(), buffer, 0, 2);
    EnableUniformBuffer(GetContext(), buffer, 1, 3);
    EnableUniformBuffer(GetContext(), replacement, 1, 3);
    ASSERT_EQ(data, m_Context->m_CurrentUniformBuffers[0][2]);
    ASSERT_EQ(replacement_data, m_Context->m_CurrentUniformBuffers[1][3]);

    DX12FrameResource& frame = m_Context->m_FrameResources[m_Context->m_CurrentFrameIndex];
    uint32_t deferred_count = frame.m_ResourcesToDestroy.Size();
    ID3D12Resource* resource = data->m_DeviceBuffer.m_Resource;
    DeleteUniformBuffer(GetContext(), buffer);
    ASSERT_EQ((DX12UniformBuffer*) 0, m_Context->m_CurrentUniformBuffers[0][2]);
    ASSERT_EQ(replacement_data, m_Context->m_CurrentUniformBuffers[1][3]);
    ASSERT_EQ(deferred_count + 1, frame.m_ResourcesToDestroy.Size());
    ASSERT_EQ(resource, frame.m_ResourcesToDestroy.Back());

    DeleteUniformBuffer(GetContext(), replacement);
    ASSERT_EQ((DX12UniformBuffer*) 0, m_Context->m_CurrentUniformBuffers[1][3]);
}

// Verifies array-layer uploads and partial RGB conversion preserve untouched pixels.
TEST_F(DX12Test, ArrayUploadsAndPartialRGBUpdates)
{
    HTexture texture = CreateTestTexture(TEXTURE_TYPE_2D_ARRAY, 8, 8, 20, 3);
    for (uint32_t mip = 0; mip < 3; ++mip)
    {
        const uint32_t width = 8 >> mip;
        dmArray<uint8_t> pixels;
        pixels.SetCapacity(width * width * 3 * 20);
        pixels.SetSize(pixels.Capacity());
        memset(pixels.Begin(), 0, pixels.Size());
        for (uint32_t layer = 0; layer < 20; ++layer)
            memset(pixels.Begin() + layer * width * width * 3, 10 + layer + mip * 30, (size_t)width * width * 3);
        TextureParams params;
        params.m_Format = TEXTURE_FORMAT_RGB;
        params.m_Data = pixels.Begin();
        params.m_DataSize = width * width * 3;
        params.m_Width = params.m_Height = width;
        params.m_LayerCount = 20;
        params.m_MipMap = mip;
        SetTexture(GetContext(), texture, params);
    }
    ASSERT_EQ(60u, GetTextureData(texture)->m_ResourceStates.Size());
    // A source containing only two 2x2 slices must not be expanded as a full 20-layer texture.
    uint8_t patch[2 * 2 * 3 * 2];
    memset(patch, 201, sizeof(patch));
    TextureParams params;
    params.m_Format = TEXTURE_FORMAT_RGB;
    params.m_SubUpdate = 1;
    params.m_MipMap = 1;
    params.m_Slice = 17;
    params.m_LayerCount = 2;
    params.m_X = params.m_Y = 1;
    params.m_Width = params.m_Height = 2;
    params.m_Data = patch;
    params.m_DataSize = sizeof(patch) / 2;
    SetTexture(GetContext(), texture, params);
    for (uint32_t mip = 0; mip < 3; ++mip)
        for (uint32_t layer = 0; layer < 20; ++layer)
        {
            const uint32_t width = 8 >> mip;
            dmArray<uint8_t> bytes;
            ReadTexture(texture, mip, layer, bytes);
            for (uint32_t y = 0; y < width; ++y)
                for (uint32_t x = 0; x < width; ++x)
                {
                    const bool is_patch = mip == 1 && layer >= 17 && layer <= 18 &&
                                          x >= 1 && x < 3 && y >= 1 && y < 3;
                    const uint8_t expected = is_patch ? 201 : 10 + layer + mip * 30;
                    ASSERT_EQ(expected, bytes[(y * width + x) * 4]);
                    ASSERT_EQ(255, bytes[(y * width + x) * 4 + 3]);
                }
        }
    TransitionTexture(m_Context->m_CommandList, GetTextureData(texture), (D3D12_RESOURCE_STATES)(D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE));
}

// Verifies maximum array layers and cubemap mip uploads use the correct subresources.
TEST_F(DX12Test, MaximumArrayLayersAndCubemapMips)
{
    HTexture array = CreateTestTexture(TEXTURE_TYPE_2D_ARRAY, 1, 1, 2048, 1);
    dmArray<uint8_t> pixels;
    pixels.SetCapacity(2048 * 4);
    pixels.SetSize(pixels.Capacity());
    memset(pixels.Begin(), 77, pixels.Size());
    pixels[2047 * 4] = 123;
    TextureParams params;
    params.m_Format = TEXTURE_FORMAT_RGBA;
    params.m_Data = pixels.Begin();
    params.m_DataSize = 4;
    params.m_Width = params.m_Height = 1;
    SetTexture(GetContext(), array, params);
    ASSERT_EQ(2048u, GetTextureData(array)->m_ResourceStates.Size());
    ASSERT_EQ(2048u, GetTextureInfo(GetContext(), array).m_PageCount);
    ReadbackParams region;
    region.m_Slice = 2047;
    uint8_t pixel[4] = {};
    ASSERT_EQ(RESULT_OK, dmGraphics::ReadTexture(GetContext(), array, region, pixel, sizeof(pixel)));
    ASSERT_EQ(123, pixel[0]);
    region.m_Slice = 2048;
    ASSERT_EQ(RESULT_INVALID_ARGUMENT, dmGraphics::ReadTexture(GetContext(), array, region, pixel, sizeof(pixel)));

    dmArray<uint8_t> bytes;
    HTexture cube = CreateTestTexture(TEXTURE_TYPE_CUBE_MAP, 8, 8, 1, 4);
    for (uint32_t mip = 0; mip < 4; ++mip)
    {
        const uint32_t width = 8 >> mip;
        pixels.SetSize(0);
        pixels.SetCapacity(width * width * 4 * 6);
        pixels.SetSize(pixels.Capacity());
        memset(pixels.Begin(), 30 + mip, pixels.Size());
        params.m_Data = pixels.Begin();
        params.m_DataSize = width * width * 4;
        params.m_Width = params.m_Height = width;
        params.m_MipMap = mip;
        SetTexture(GetContext(), cube, params);
    }
    ASSERT_EQ(24u, GetTextureData(cube)->m_ResourceStates.Size());
    ReadTexture(cube, 3, 5, bytes);
    ASSERT_EQ(33, bytes[0]);
}

// Verifies startup uploads preserve each BC1 block, including mips smaller than 4x4.
TEST_F(DX12Test, CompressedMipUploads)
{
    const uint8_t blocks[][8] = {
        { 1, 2, 3, 4, 5, 6, 7, 8 },
        { 9, 10, 11, 12, 13, 14, 15, 16 },
        { 17, 18, 19, 20, 21, 22, 23, 24 },
    };
    HTexture texture = CreateTestTexture(TEXTURE_TYPE_2D, 4, 4, 1, DM_ARRAY_SIZE(blocks));
    TextureParams params;
    params.m_Format = TEXTURE_FORMAT_RGB_BC1;
    params.m_DataSize = sizeof(blocks[0]);
    m_Context->m_FrameBegun = 0;
    for (uint32_t mip = 0; mip < DM_ARRAY_SIZE(blocks); ++mip)
    {
        params.m_MipMap = mip;
        params.m_Width = params.m_Height = 4 >> mip;
        params.m_Data = blocks[mip];
        SetTexture(GetContext(), texture, params);
    }

    m_Context->m_FrameBegun = 1;

    dmArray<uint8_t> bytes;
    for (uint32_t mip = 0; mip < DM_ARRAY_SIZE(blocks); ++mip)
    {
        ReadTexture(texture, mip, 0, bytes);
        ASSERT_EQ(sizeof(blocks[mip]), bytes.Size());
        ASSERT_EQ(0, memcmp(blocks[mip], bytes.Begin(), bytes.Size()));
    }
}

// Verifies a partial BC1 update at the padded edge of a 6x2 mip preserves its other block.
TEST_F(DX12Test, CompressedMipEdgeSubUpdate)
{
    const uint8_t blocks[][8] = { { 1 }, { 2 }, { 3 } };
    HTexture texture = CreateTestTexture(TEXTURE_TYPE_2D, 12, 4, 1, 2);
    TextureParams params;
    params.m_Format = TEXTURE_FORMAT_RGB_BC1;
    params.m_MinFilter = params.m_MagFilter = TEXTURE_FILTER_NEAREST;
    params.m_Width = 12;
    params.m_Height = 4;
    params.m_Data = blocks;
    params.m_DataSize = sizeof(blocks);
    SetTexture(GetContext(), texture, params);

    params.m_MipMap = 1;
    params.m_Width = 6;
    params.m_Height = 2;
    params.m_DataSize = 2 * sizeof(blocks[0]);
    SetTexture(GetContext(), texture, params);

    params.m_SubUpdate = 1;
    params.m_X = 4;
    params.m_Width = 2;
    params.m_Data = blocks[2];
    params.m_DataSize = sizeof(blocks[2]);
    SetTexture(GetContext(), texture, params);

    // The same 2x2 update inside the first block must preserve the block and its sampler.
    DX12Texture* tex = GetTextureData(texture);
    const uint16_t sampler = tex->m_TextureSamplerIndex;
    params.m_X = 0;
    params.m_MinFilter = params.m_MagFilter = TEXTURE_FILTER_LINEAR;
    SetTexture(GetContext(), texture, params);
    ASSERT_EQ(sampler, tex->m_TextureSamplerIndex);

    // An uncompressed texel also cannot replace part of a compressed block.
    const uint8_t rgba[] = { 4, 5, 6, 7 };
    params.m_Width = params.m_Height = 1;
    params.m_Format = TEXTURE_FORMAT_RGBA;
    params.m_Data = rgba;
    params.m_DataSize = sizeof(rgba);
    SetTexture(GetContext(), texture, params);
    ASSERT_EQ(TEXTURE_FORMAT_RGB_BC1, tex->m_Base.m_Format);
    ASSERT_EQ(sampler, tex->m_TextureSamplerIndex);

    dmArray<uint8_t> bytes;
    ReadTexture(texture, 1, 0, bytes);
    ASSERT_EQ(2 * sizeof(blocks[0]), bytes.Size());
    ASSERT_EQ(0, memcmp(blocks[0], bytes.Begin(), sizeof(blocks[0])));
    ASSERT_EQ(0, memcmp(blocks[2], bytes.Begin() + sizeof(blocks[0]), sizeof(blocks[2])));
}

// Verifies reused mips accept RGB repacked to RGBA and reject BC1 before staging a copy.
TEST_F(DX12Test, TextureUpdateFormatMustMatchStorage)
{
    uint8_t base[6 * 2 * 4];
    memset(base, 0x5a, sizeof(base));
    HTexture texture = CreateTestTexture(TEXTURE_TYPE_2D, 6, 2, 1, 2);
    TextureParams params;
    params.m_Width = 6;
    params.m_Height = 2;
    params.m_Data = base;
    params.m_DataSize = sizeof(base);
    SetTexture(GetContext(), texture, params);

    const uint8_t rgb[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9 };
    params.m_SubUpdate = 1;
    params.m_MipMap = 1;
    params.m_Width = 3;
    params.m_Height = 1;
    params.m_Format = TEXTURE_FORMAT_RGB;
    params.m_Data = rgb;
    params.m_DataSize = sizeof(rgb);
    ASSERT_TRUE(IsTextureUploadValid(GetContext(), texture, params));
    SetTexture(GetContext(), texture, params);

    const uint32_t staged = GetFrame().m_ResourcesToDestroy.Size();
    const uint32_t resource_size = GetTextureResourceSize(GetContext(), texture);
    const uint8_t block[8] = { 10 };
    params.m_Format = TEXTURE_FORMAT_RGB_BC1;
    params.m_Data = block;
    params.m_DataSize = sizeof(block);
    params.m_SubUpdate = 0;
    ASSERT_FALSE(IsTextureUploadValid(GetContext(), texture, params));
    SetTexture(GetContext(), texture, params);

    params.m_SubUpdate = 1;
    params.m_MipMap = 0;
    params.m_X = 4;
    params.m_Width = params.m_Height = 2;
    ASSERT_FALSE(IsTextureUploadValid(GetContext(), texture, params));
    SetTexture(GetContext(), texture, params);
    ASSERT_EQ(staged, GetFrame().m_ResourcesToDestroy.Size());
    ASSERT_EQ(TEXTURE_FORMAT_RGBA, GetTextureData(texture)->m_Base.m_Format);
    ASSERT_EQ(resource_size, GetTextureResourceSize(GetContext(), texture));

    dmArray<uint8_t> bytes;
    ReadTexture(texture, 0, 0, bytes);
    ASSERT_EQ(sizeof(base), bytes.Size());
    ASSERT_EQ(0, memcmp(base, bytes.Begin(), bytes.Size()));
    const uint8_t rgba[] = { 1, 2, 3, 255, 4, 5, 6, 255, 7, 8, 9, 255 };
    ReadTexture(texture, 1, 0, bytes);
    ASSERT_EQ(sizeof(rgba), bytes.Size());
    ASSERT_EQ(0, memcmp(rgba, bytes.Begin(), bytes.Size()));
}

// Legacy ReadPixels uses native RGBA8 storage, while ReadTexture keeps the declared channels.
TEST_F(DX12Test, ReadPixelsFromPromotedColorAttachments)
{
    const TextureFormat formats[] = { TEXTURE_FORMAT_LUMINANCE, TEXTURE_FORMAT_LUMINANCE_ALPHA, TEXTURE_FORMAT_R32UI };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(formats); ++i)
    {
        RenderTargetCreationParams params;
        params.m_ColorBufferCreationParams[0].m_Width = params.m_ColorBufferParams[0].m_Width = 1;
        params.m_ColorBufferCreationParams[0].m_Height = params.m_ColorBufferParams[0].m_Height = 1;
        params.m_ColorBufferParams[0].m_Format = formats[i];
        HRenderTarget target = NewRenderTarget(GetContext(), BUFFER_TYPE_COLOR0_BIT, params);
        SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
        Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 17, 53, 101, 211, 1.0f, 0);

        const uint8_t sentinel[] = { 0xa5, 0xa5, 0xa5, 0xa5 };
        uint8_t pixel[4];
        memcpy(pixel, sentinel, sizeof(pixel));
        ReadPixels(GetContext(), 0, 0, 1, 1, pixel, sizeof(pixel));
        if (formats[i] == TEXTURE_FORMAT_R32UI)
        {
            // Four bytes per pixel alone do not make a resource BGRA8-compatible.
            ASSERT_EQ(0, memcmp(sentinel, pixel, sizeof(pixel)));
        }
        else
        {
            const uint8_t bgra[] = { 101, 53, 17, 211 };
            ASSERT_EQ(0, memcmp(bgra, pixel, sizeof(pixel)));
            HTexture color = GetRenderTargetTexture(GetContext(), target, BUFFER_TYPE_COLOR0_BIT);
            const TextureInfo info = GetTextureInfo(GetContext(), color);
            const uint32_t size = formats[i] == TEXTURE_FORMAT_LUMINANCE ? 1 : 2;
            ASSERT_EQ(formats[i], info.m_Format);
            ASSERT_EQ(size, GetTextureReadbackSize(info, ReadbackParams()));
            ASSERT_EQ(RESULT_OK, dmGraphics::ReadTexture(GetContext(), color, ReadbackParams(), pixel, size));
            const uint8_t channels[] = { 17, 53 };
            ASSERT_EQ(0, memcmp(channels, pixel, size));
        }

        SubmitAndWait();
        DeleteRenderTarget(GetContext(), target);
    }
}

// Verifies writes in a color attachment's declared format preserve texel spacing and the render target resource.
TEST_F(DX12Test, PromotedRenderTargetTextureUploads)
{
    const uint16_t r16f[] = { 0x3800, 0x4000 }; // 0.5, 2.0
    const uint16_t rgba16f[] = { 0x3800, 0, 0, 0x3c00, 0x4000, 0, 0, 0x3c00 };
    const uint8_t rg8[] = { 11, 22, 33, 44 };
    const uint8_t rgba8[] = { 11, 22, 0, 255, 33, 44, 0, 255 };
    const float rgb32f[] = { 0.25f, 0.5f, 0.75f, 2.0f, 3.0f, 4.0f };
    const float rgba32f[] = { 0.25f, 0.5f, 0.75f, 1.0f, 2.0f, 3.0f, 4.0f, 1.0f };
    const struct
    {
        TextureFormat m_Format;
        TextureFormat m_IncompatibleFormat;
        const void*   m_Pixels;
        uint32_t      m_Size;
        const void*   m_Expected;
        uint32_t      m_ExpectedSize;
    } cases[] = {
        { TEXTURE_FORMAT_R16F, TEXTURE_FORMAT_RG16F, r16f, sizeof(r16f), rgba16f, sizeof(rgba16f) },
        { TEXTURE_FORMAT_LUMINANCE_ALPHA, TEXTURE_FORMAT_LUMINANCE, rg8, sizeof(rg8), rgba8, sizeof(rgba8) },
        { TEXTURE_FORMAT_RGB32F, TEXTURE_FORMAT_R32F, rgb32f, sizeof(rgb32f), rgba32f, sizeof(rgba32f) },
    };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(cases); ++i)
    {
        RenderTargetCreationParams creation;
        creation.m_ColorBufferCreationParams[0].m_Width = creation.m_ColorBufferParams[0].m_Width = 2;
        creation.m_ColorBufferCreationParams[0].m_Height = creation.m_ColorBufferParams[0].m_Height = 1;
        creation.m_ColorBufferParams[0].m_Format = cases[i].m_Format;
        HRenderTarget target = NewRenderTarget(GetContext(), BUFFER_TYPE_COLOR0_BIT, creation);
        HTexture color = GetRenderTargetTexture(GetContext(), target, BUFFER_TYPE_COLOR0_BIT);
        ID3D12Resource* attachment = GetTextureData(color)->m_Resource;

        TextureParams params;
        params.m_Format = cases[i].m_Format;
        params.m_Width = 2;
        params.m_Height = 1;
        params.m_Data = cases[i].m_Pixels;
        params.m_DataSize = cases[i].m_Size;
        params.m_SubUpdate = 1;
        ASSERT_TRUE(IsTextureUploadValid(GetContext(), color, params));
        SetTexture(GetContext(), color, params);
        dmArray<uint8_t> bytes;
        ReadTexture(color, 0, 0, bytes);
        ASSERT_EQ(cases[i].m_ExpectedSize, bytes.Size());
        ASSERT_EQ(0, memcmp(cases[i].m_Expected, bytes.Begin(), bytes.Size()));

        // Overwrite only the second texel with the first texel's value.
        params.m_X = 1;
        params.m_Width = 1;
        params.m_DataSize = cases[i].m_Size / 2;
        SetTexture(GetContext(), color, params);
        ReadTexture(color, 0, 0, bytes);
        const uint32_t stride = cases[i].m_ExpectedSize / 2;
        ASSERT_EQ(0, memcmp(cases[i].m_Expected, bytes.Begin(), stride));
        ASSERT_EQ(0, memcmp(cases[i].m_Expected, bytes.Begin() + stride, stride));

        params.m_SubUpdate = 0;
        params.m_X = 0;
        params.m_Width = 2;
        params.m_DataSize = cases[i].m_Size;
        SetTexture(GetContext(), color, params);

        // Reject another narrow format that would promote to the same render-target storage.
        const uint32_t zeros[2] = {};
        params.m_Format = cases[i].m_IncompatibleFormat;
        params.m_Data = zeros;
        params.m_DataSize = GetTextureFormatDataSize(params.m_Format, params.m_Width, params.m_Height);
        params.m_SubUpdate = 1;
        ASSERT_FALSE(IsTextureUploadValid(GetContext(), color, params));
        SetTexture(GetContext(), color, params);
        params.m_SubUpdate = 0;
        ASSERT_FALSE(IsTextureUploadValid(GetContext(), color, params));
        SetTexture(GetContext(), color, params);
        ASSERT_EQ(attachment, GetTextureData(color)->m_Resource);
        ASSERT_EQ(cases[i].m_Format, GetTextureData(color)->m_Base.m_Format);
        ReadTexture(color, 0, 0, bytes);
        ASSERT_EQ(cases[i].m_ExpectedSize, bytes.Size());
        ASSERT_EQ(0, memcmp(cases[i].m_Expected, bytes.Begin(), bytes.Size()));
        DeleteRenderTarget(GetContext(), target);
    }
}

// Verifies a rejected mip-zero redefinition preserves the original resource until a valid upload replaces it.
TEST_F(DX12Test, TextureRedefinitionCommitsAfterUpload)
{
    HTexture texture = CreateTestTexture(TEXTURE_TYPE_2D, 1, 1, 1, 1);
    const uint8_t pixel[] = { 1, 2, 3, 4 };
    TextureParams params;
    params.m_Width = params.m_Height = 1;
    params.m_Data = pixel;
    params.m_DataSize = sizeof(pixel);
    SetTexture(GetContext(), texture, params);

    const uint8_t block[8] = { 5 };
    params.m_X = 1;
    params.m_Width = params.m_Height = 4;
    params.m_Format = TEXTURE_FORMAT_RGB_BC1;
    params.m_Data = block;
    params.m_DataSize = sizeof(block);
    SetTexture(GetContext(), texture, params);
    ASSERT_EQ(1u, GetTextureWidth(GetContext(), texture));
    ASSERT_EQ(TEXTURE_FORMAT_RGBA, GetTextureData(texture)->m_Base.m_Format);
    dmArray<uint8_t> bytes;
    ReadTexture(texture, 0, 0, bytes);
    ASSERT_EQ(sizeof(pixel), bytes.Size());
    ASSERT_EQ(0, memcmp(pixel, bytes.Begin(), bytes.Size()));

    params.m_X = 0;
    SetTexture(GetContext(), texture, params);
    ASSERT_EQ(4u, GetTextureWidth(GetContext(), texture));
    ASSERT_EQ(TEXTURE_FORMAT_RGB_BC1, GetTextureData(texture)->m_Base.m_Format);
    ReadTexture(texture, 0, 0, bytes);
    ASSERT_EQ(sizeof(block), bytes.Size());
    ASSERT_EQ(0, memcmp(block, bytes.Begin(), bytes.Size()));
}

// Verifies a failed pre-frame Close() restores each layer's state and a subsequent upload succeeds.
TEST_F(DX12Test, FailedStartupUploadRestoresLayerStates)
{
    HTexture texture = CreateTestTexture(TEXTURE_TYPE_2D_ARRAY, 1, 1, 2, 1);
    TextureParams params;
    params.m_Width = params.m_Height = 1;
    params.m_LayerCount = 2;
    params.m_MinFilter = params.m_MagFilter = TEXTURE_FILTER_NEAREST;
    SetTexture(GetContext(), texture, params);
    DX12Texture* tex = GetTextureData(texture);
    const uint16_t sampler = tex->m_TextureSamplerIndex;
    TransitionTexture(m_Context->m_CommandList, tex, D3D12_RESOURCE_STATE_COPY_SOURCE, 1, 1);
    SubmitAndWait();

    // Overstate the cached width for one upload. WARP rejects both copies when the list closes.
    D3D12_MESSAGE_ID expected = D3D12_MESSAGE_ID_COPYTEXTUREREGION_DSTREGIONOUTOFBOUNDS;
    D3D12_INFO_QUEUE_FILTER filter = {};
    filter.DenyList.NumIDs = 1;
    filter.DenyList.pIDList = &expected;
    RequireHR(m_Info->PushStorageFilter(&filter));
    const UINT64 denied = m_Info->GetNumMessagesDeniedByStorageFilter();
    const uint8_t pixels[][4] = { { 1 }, { 2 }, { 3 }, { 4 } };
    params.m_SubUpdate = 1;
    params.m_Width = 2;
    params.m_Data = pixels;
    params.m_DataSize = 2 * sizeof(pixels[0]);
    params.m_MinFilter = params.m_MagFilter = TEXTURE_FILTER_LINEAR;
    m_Context->m_FrameBegun = 0;
    tex->m_ResourceDesc.Width = 2;
    SetTexture(GetContext(), texture, params);
    tex->m_ResourceDesc.Width = 1;
    m_Info->PopStorageFilter();
    ASSERT_GT(m_Info->GetNumMessagesDeniedByStorageFilter(), denied);
    ASSERT_EQ(D3D12_RESOURCE_STATE_COPY_DEST, tex->m_ResourceStates[0]);
    ASSERT_EQ(D3D12_RESOURCE_STATE_COPY_SOURCE, tex->m_ResourceStates[1]);
    ASSERT_EQ(sampler, tex->m_TextureSamplerIndex);
    RequireHR(m_Context->m_Device->GetDeviceRemovedReason());

    params.m_Width = 1;
    params.m_DataSize = sizeof(pixels[0]);
    SetTexture(GetContext(), texture, params);
    m_Context->m_FrameBegun = 1;
    dmArray<uint8_t> bytes;
    for (uint32_t layer = 0; layer < 2; ++layer)
    {
        ReadTexture(texture, 0, layer, bytes);
        ASSERT_EQ(sizeof(pixels[layer]), bytes.Size());
        ASSERT_EQ(0, memcmp(pixels[layer], bytes.Begin(), bytes.Size()));
    }
}

// Verifies compressed array updates preserve blocks outside the updated region.
TEST_F(DX12Test, CompressedArraySubUpdatePreservesOtherBlocks)
{
    HTexture texture = CreateTestTexture(TEXTURE_TYPE_2D_ARRAY, 16, 16, 19, 2);
    for (uint32_t mip = 0; mip < 2; ++mip)
    {
        const uint32_t width = 16 >> mip;
        const uint32_t slice_size = (width / 4) * (width / 4) * 8;
        dmArray<uint8_t> pixels;
        pixels.SetCapacity(slice_size * 19);
        pixels.SetSize(pixels.Capacity());
        memset(pixels.Begin(), 0, pixels.Size());
        for (uint32_t layer = 0; layer < 19; ++layer)
            memset(pixels.Begin() + layer * slice_size, layer + mip * 30, slice_size);
        TextureParams params;
        params.m_Format = TEXTURE_FORMAT_RGB_BC1;
        params.m_Data = pixels.Begin();
        params.m_DataSize = slice_size;
        params.m_Width = params.m_Height = width;
        params.m_LayerCount = 19;
        params.m_MipMap = mip;
        SetTexture(GetContext(), texture, params);
    }
    uint8_t block[8];
    memset(block, 201, sizeof(block));
    TextureParams params;
    params.m_Format = TEXTURE_FORMAT_RGB_BC1;
    params.m_SubUpdate = 1;
    params.m_MipMap = 1;
    params.m_Slice = 18;
    params.m_LayerCount = 1;
    params.m_X = params.m_Y = 4;
    params.m_Width = params.m_Height = 4;
    params.m_Data = block;
    params.m_DataSize = sizeof(block);
    SetTexture(GetContext(), texture, params);
    dmArray<uint8_t> bytes;
    ReadTexture(texture, 1, 18, bytes);
    ASSERT_EQ(32u, bytes.Size());
    for (uint32_t i = 0; i < bytes.Size(); ++i)
        ASSERT_EQ(i >= 24 ? 201 : 48, bytes[i]);
    ReadTexture(texture, 1, 17, bytes);
    ASSERT_EQ(47, bytes[0]);
    ReadTexture(texture, 0, 18, bytes);
    ASSERT_EQ(18, bytes[0]);
}

// Verifies stencil operations and separate face settings produce the expected pipeline state.
TEST_F(DX12Test, StencilStateAndSeparateFaces)
{
    SetStencilMask(GetContext(), 0x53);
    SetStencilFuncSeparate(GetContext(), FACE_TYPE_FRONT, COMPARE_FUNC_EQUAL, 0x37, 0x71);
    SetStencilFuncSeparate(GetContext(), FACE_TYPE_BACK, COMPARE_FUNC_NOTEQUAL, 0x37, 0x71);
    SetStencilOpSeparate(GetContext(), FACE_TYPE_FRONT, STENCIL_OP_INCR, STENCIL_OP_DECR_WRAP, STENCIL_OP_REPLACE);
    SetStencilOpSeparate(GetContext(), FACE_TYPE_BACK, STENCIL_OP_INCR_WRAP, STENCIL_OP_DECR, STENCIL_OP_INVERT);
    EnableState(GetContext(), STATE_STENCIL_TEST);
    D3D12_DEPTH_STENCIL_DESC desc = GetDepthStencilState(m_Context->m_PipelineState);
    ASSERT_TRUE(desc.StencilEnable);
    ASSERT_EQ(0x53, desc.StencilWriteMask);
    ASSERT_EQ(0x71, desc.StencilReadMask);
    ASSERT_EQ(D3D12_COMPARISON_FUNC_EQUAL, desc.FrontFace.StencilFunc);
    ASSERT_EQ(D3D12_COMPARISON_FUNC_NOT_EQUAL, desc.BackFace.StencilFunc);
    ASSERT_EQ(D3D12_STENCIL_OP_INCR_SAT, desc.FrontFace.StencilFailOp);
    ASSERT_EQ(D3D12_STENCIL_OP_DECR, desc.FrontFace.StencilDepthFailOp);
    ASSERT_EQ(D3D12_STENCIL_OP_REPLACE, desc.FrontFace.StencilPassOp);
    ASSERT_EQ(D3D12_STENCIL_OP_INCR, desc.BackFace.StencilFailOp);
    ASSERT_EQ(D3D12_STENCIL_OP_DECR_SAT, desc.BackFace.StencilDepthFailOp);
    ASSERT_EQ(D3D12_STENCIL_OP_INVERT, desc.BackFace.StencilPassOp);
    SetStencilFuncSeparate(GetContext(), FACE_TYPE_FRONT_AND_BACK, COMPARE_FUNC_ALWAYS, 0, 0xff);
    SetStencilOpSeparate(GetContext(), FACE_TYPE_FRONT_AND_BACK, STENCIL_OP_KEEP, STENCIL_OP_ZERO, STENCIL_OP_INVERT);
    desc = GetDepthStencilState(m_Context->m_PipelineState);
    ASSERT_EQ(0, memcmp(&desc.FrontFace, &desc.BackFace, sizeof(desc.FrontFace)));
}

// Verifies descriptor page rollover and uniform upload overflow preserve earlier draw data.
TEST_F(DX12Test, DescriptorPagesAndUniformOverflowPreserveDrawData)
{
    const uint32_t count = 600;
    HTexture texture = CreateTestTexture(TEXTURE_TYPE_2D, 1, 1, 1, 1);
    uint8_t red[] = { 255, 0, 0, 255 };
    TextureParams tex_params;
    tex_params.m_Format = TEXTURE_FORMAT_RGBA;
    tex_params.m_Data = red;
    tex_params.m_DataSize = sizeof(red);
    tex_params.m_Width = tex_params.m_Height = 1;
    SetTexture(GetContext(), texture, tex_params);
    TransitionTexture(m_Context->m_CommandList, GetTextureData(texture), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

    const char* source =
        "Texture2D<float4> tex:register(t0); SamplerState smp:register(s0);"
        "cbuffer Values:register(b0){uint index;float value;} RWStructuredBuffer<float4> output:register(u0);"
        "[numthreads(1,1,1)] void main(){output[index]=tex.SampleLevel(smp,float2(0.5,0.5),0)+value;}";
    ComPtr<IDxcBlob> shader;
    ComPtr<ID3DBlob> errors, signature;
    RequireHR(CompileShaderSM6(source, "cs_6_0", &shader));
    D3D12_DESCRIPTOR_RANGE ranges[2] = {};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors = 1;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
    ranges[1].NumDescriptors = 1;
    D3D12_ROOT_PARAMETER roots[4] = {};
    for (uint32_t i = 0; i < 2; ++i)
    {
        roots[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        roots[i].DescriptorTable.NumDescriptorRanges = 1;
        roots[i].DescriptorTable.pDescriptorRanges = &ranges[i];
    }
    roots[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    roots[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    D3D12_ROOT_SIGNATURE_DESC desc = {};
    desc.NumParameters = 4;
    desc.pParameters = roots;
    RequireHR(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &errors));
    ComPtr<ID3D12RootSignature> root;
    RequireHR(m_Context->m_Device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(), IID_PPV_ARGS(&root)));
    D3D12_COMPUTE_PIPELINE_STATE_DESC pso_desc = {};
    pso_desc.pRootSignature = root.Get();
    pso_desc.CS = { shader->GetBufferPointer(), shader->GetBufferSize() };
    ComPtr<ID3D12PipelineState> pso;
    RequireHR(m_Context->m_Device->CreateComputePipelineState(&pso_desc, IID_PPV_ARGS(&pso)));
    ComPtr<ID3D12Resource> output, readback;
    RequireHR(m_Context->m_Device->CreateCommittedResource(
        &CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT),
        D3D12_HEAP_FLAG_NONE,
        &CD3DX12_RESOURCE_DESC::Buffer(count * 16, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS),
        D3D12_RESOURCE_STATE_COMMON,
        0,
        IID_PPV_ARGS(&output)));
    RequireHR(m_Context->m_Device->CreateCommittedResource(
        &CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK),
        D3D12_HEAP_FLAG_NONE,
        &CD3DX12_RESOURCE_DESC::Buffer(count * 16),
        D3D12_RESOURCE_STATE_COPY_DEST,
        0,
        IID_PPV_ARGS(&readback)));

    D3D12_RESOURCE_BARRIER initial_barrier = CD3DX12_RESOURCE_BARRIER::Transition(output.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    m_Context->m_CommandList->ResourceBarrier(1, &initial_barrier);
    for (uint32_t frame = 0; frame < 2; ++frame)
    {
        m_Context->m_CommandList->SetComputeRootSignature(root.Get());
        m_Context->m_CommandList->SetPipelineState(pso.Get());
        m_Context->m_CommandList->SetComputeRootUnorderedAccessView(3, output->GetGPUVirtualAddress());
        for (uint32_t i = 0; i < count; ++i)
        {
            ASSERT_TRUE(GetFrame().m_ScratchBuffer.Prepare(m_Context, 1, 1));
            GetFrame().m_ScratchBuffer.AllocateTexture2D(m_Context, PIPELINE_TYPE_COMPUTE, GetTextureData(texture), 0);
            // More distinct sampler descriptions than the cache holds still force page rollover.
            DX12TextureSampler sampler = m_Context->m_TextureSamplers[0];
            sampler.m_Desc.MipLODBias = (float)(i % 17) / 16;
            GetFrame().m_ScratchBuffer.AllocateSampler(m_Context, PIPELINE_TYPE_COMPUTE, sampler, 1);
            struct Constants
            {
                uint32_t index;
                float value;
            } constants = { i, (float)(i + frame) };
            void* data = GetFrame().m_ScratchBuffer.AllocateConstantBuffer(m_Context, PIPELINE_TYPE_COMPUTE, 2, sizeof(constants));
            ASSERT_NE((void*)0, data);
            memcpy(data, &constants, sizeof(constants));
            m_Context->m_CommandList->Dispatch(1, 1, 1);
        }
        ASSERT_EQ(3u, GetFrame().m_ScratchBuffer.m_DescriptorPools.Size());
        ASSERT_GT(GetFrame().m_ResourcesToDestroy.Size(), 0u);
        D3D12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::Transition(output.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        m_Context->m_CommandList->ResourceBarrier(1, &barrier);
        m_Context->m_CommandList->CopyResource(readback.Get(), output.Get());
        SubmitAndWait();
        float* values;
        RequireHR(readback->Map(0, 0, (void**)&values));
        for (uint32_t i = 0; i < count; ++i)
        {
            ASSERT_EQ((float)(i + frame + 1), values[i * 4]);
            ASSERT_EQ((float)(i + frame), values[i * 4 + 1]);
        }
        readback->Unmap(0, 0);
        // Reuse only after SubmitAndWait has waited for the fence. No page allocations on the second frame.
        FlushResourcesToDestroy(GetFrame());
        GetFrame().m_ScratchBuffer.Reset(m_Context);
        GetFrame().m_UploadRing.Reset();
        if (frame == 0)
        {
            barrier = CD3DX12_RESOURCE_BARRIER::Transition(output.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            m_Context->m_CommandList->ResourceBarrier(1, &barrier);
        }
    }
    // CPU sampler caching must not write beyond a fixed heap or truncate indices at 1024.
    for (uint32_t i = 1; i <= 1100; ++i)
        CreateTextureSampler(m_Context, TEXTURE_FILTER_NEAREST, TEXTURE_FILTER_NEAREST, TEXTURE_WRAP_CLAMP_TO_EDGE, TEXTURE_WRAP_CLAMP_TO_EDGE, TEXTURE_WRAP_CLAMP_TO_EDGE, 1, 1.0f + i / 128.0f);
    SetTextureParams(GetContext(), texture, TEXTURE_FILTER_NEAREST, TEXTURE_FILTER_NEAREST, TEXTURE_WRAP_CLAMP_TO_EDGE, TEXTURE_WRAP_CLAMP_TO_EDGE, TEXTURE_WRAP_CLAMP_TO_EDGE, 1.0f + 1100 / 128.0f);
    ASSERT_GT(GetTextureData(texture)->m_TextureSamplerIndex, 1024u);
    ASSERT_EQ(m_Context->m_TextureSamplers.Size() - 1, GetTextureData(texture)->m_TextureSamplerIndex);
}

// Verifies masked stencil references clip rendered pixels correctly.
TEST_F(DX12Test, StencilClipsPixelsWithMaskedReference)
{
    RenderTargetCreationParams params;
    params.m_ColorBufferCreationParams[0].m_Width = params.m_ColorBufferCreationParams[0].m_Height = 4;
    params.m_DepthBufferCreationParams.m_Width = params.m_DepthBufferCreationParams.m_Height = 4;
    params.m_StencilBufferCreationParams = params.m_DepthBufferCreationParams;
    params.m_ColorBufferParams[0].m_Format = TEXTURE_FORMAT_RGBA;
    params.m_ColorBufferParams[0].m_Width = params.m_ColorBufferParams[0].m_Height = 4;
    params.m_DepthBufferParams.m_Format = TEXTURE_FORMAT_DEPTH;
    params.m_DepthBufferParams.m_Width = params.m_DepthBufferParams.m_Height = 4;
    params.m_StencilBufferParams = params.m_DepthBufferParams;
    params.m_StencilBufferParams.m_Format = TEXTURE_FORMAT_STENCIL;
    HRenderTarget target = NewRenderTarget(GetContext(), BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT, params);
    m_Context->m_CurrentRenderTarget = target;
    m_Context->m_MainRenderTarget = target;
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    HTexture color = GetRenderTargetTexture(GetContext(), target, BUFFER_TYPE_COLOR0_BIT);
    DX12RenderTarget* rt = GetAssetFromContainer<DX12RenderTarget>(m_Context->m_BaseContext.m_AssetHandleContainer, target);
    ASSERT_EQ(2u, GetTextureData(rt->m_Base.m_TextureDepthStencil)->m_ResourceStates.Size());
    Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT, 0, 0, 0, 0, 1, 0);
    const char* vs = FULLSCREEN_VS;
    const char* ps = "float4 main():SV_Target {return float4(1,0,0,1);}";
    ComPtr<IDxcBlob> vertex, fragment;
    ComPtr<ID3DBlob> errors, signature;
    RequireHR(CompileShaderSM6(vs, "vs_6_0", &vertex));
    RequireHR(CompileShaderSM6(ps, "ps_6_0", &fragment));
    D3D12_ROOT_SIGNATURE_DESC desc = {};
    desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    RequireHR(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &errors));
    ComPtr<ID3D12RootSignature> root;
    RequireHR(m_Context->m_Device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(), IID_PPV_ARGS(&root)));
    DX12ShaderModule vertex_module = {}, fragment_module = {};
    vertex_module.m_Data = vertex->GetBufferPointer();
    vertex_module.m_DataSize = (uint32_t)vertex->GetBufferSize();
    fragment_module.m_Data = fragment->GetBufferPointer();
    fragment_module.m_DataSize = (uint32_t)fragment->GetBufferSize();
    DX12ShaderProgram program = {};
    program.m_VertexModule = &vertex_module;
    program.m_FragmentModule = &fragment_module;
    program.m_RootSignature = root.Get();
    m_Context->m_CurrentProgram = &program;
    // Isolate stencil from the backend's offscreen viewport transform.
    D3D12_VIEWPORT viewport = { 0, 0, 4, 4, 0, 1 };
    m_Context->m_CommandList->RSSetViewports(1, &viewport);
    m_Context->m_ViewportChanged = 0;
    DisableState(GetContext(), STATE_DEPTH_TEST);
    DisableState(GetContext(), STATE_CULL_FACE);
    EnableState(GetContext(), STATE_STENCIL_TEST);
    SetColorMask(GetContext(), false, false, false, false);
    SetStencilMask(GetContext(), 0x0f);
    SetStencilFunc(GetContext(), COMPARE_FUNC_ALWAYS, 0x35, 0xff);
    SetStencilOp(GetContext(), STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_REPLACE);
    D3D12_RECT scissor = { 0, 0, 2, 4 };
    m_Context->m_CommandList->RSSetScissorRects(1, &scissor);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    SetColorMask(GetContext(), true, true, true, true);
    SetStencilMask(GetContext(), 0);
    SetStencilFunc(GetContext(), COMPARE_FUNC_EQUAL, 0xa5, 0x0f);
    SetStencilOp(GetContext(), STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_KEEP);
    scissor.right = 4;
    m_Context->m_CommandList->RSSetScissorRects(1, &scissor);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    dmArray<uint8_t> pixels;
    ReadTexture(color, 0, 0, pixels);
    for (uint32_t y = 0; y < 4; ++y)
        for (uint32_t x = 0; x < 4; ++x)
            ASSERT_EQ(x < 2 ? 255 : 0, pixels[(y * 4 + x) * 4]);
    m_Context->m_CurrentProgram = 0;
    DeleteRenderTarget(GetContext(), target);
}

// Verifies volume mip uploads and Z-slice updates preserve untouched voxels.
TEST_F(DX12Test, VolumeMipUploadsAndZSubUpdates)
{
    HTexture texture = CreateTestTexture(TEXTURE_TYPE_3D, 8, 8, 4, 3);
    TextureParams params;
    params.m_Format = TEXTURE_FORMAT_RGB;
    for (uint32_t mip = 0; mip < 3; ++mip)
    {
        params.m_MipMap = mip;
        params.m_Width = params.m_Height = 8 >> mip;
        params.m_Depth = dmMath::Max(1u, 4u >> mip);
        dmArray<uint8_t> data;
        data.SetCapacity(params.m_Width * params.m_Height * params.m_Depth * 3);
        data.SetSize(data.Capacity());
        memset(data.Begin(), 20 + mip, data.Size());
        params.m_Data = data.Begin();
        SetTexture(GetContext(), texture, params);
    }
    params.m_MipMap = 1;
    params.m_Width = params.m_Height = 2;
    params.m_Depth = 1;
    params.m_Z = 1;
    params.m_X = params.m_Y = 1;
    params.m_SubUpdate = 1;
    uint8_t patch[12];
    memset(patch, 99, sizeof(patch));
    params.m_Data = patch;
    SetTexture(GetContext(), texture, params);
    ASSERT_EQ(D3D12_RESOURCE_DIMENSION_TEXTURE3D, GetTextureData(texture)->m_ResourceDesc.Dimension);
    ASSERT_EQ(3u, GetTextureData(texture)->m_ResourceStates.Size());
    for (uint32_t mip = 0; mip < 3; ++mip)
    {
        dmArray<uint8_t> pixels;
        ReadTexture(texture, mip, 0, pixels);
        const uint32_t width = 8 >> mip;
        const uint32_t depth = dmMath::Max(1u, 4u >> mip);
        for (uint32_t z = 0; z < depth; ++z)
            for (uint32_t y = 0; y < width; ++y)
                for (uint32_t x = 0; x < width; ++x)
                {
                    const bool is_patch = mip == 1 && z == 1 && x >= 1 && x < 3 && y >= 1 && y < 3;
                    const uint8_t expected = is_patch ? 99 : 20 + mip;
                    ASSERT_EQ(expected, pixels[((z * width + y) * width + x) * 4]);
                }
    }
    GetFrame().m_ScratchBuffer.Prepare(m_Context, 1, 0);
    // View creation is also exercised by the compute sampling test below.
}

// Verifies resizing a bound target restores its pass before a clear, guarding against stale RTV/DSV handles.
TEST_F(DX12Test, BoundTargetResizeRestoresClearAttachments)
{
    HRenderTarget other = CreateTestRenderTarget(1, 1);
    for (uint32_t samples = 1; samples <= 4; samples *= 4)
    {
        HRenderTarget target = CreateTestRenderTarget(4, 4, BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT, samples);
        SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
        DX12RenderTarget* rt = GetAssetFromContainer<DX12RenderTarget>(m_Context->m_BaseContext.m_AssetHandleContainer, target);
        for (uint32_t size = 2; size < 7; ++size)
        {
            SetRenderTargetSize(GetContext(), target, size, size);
            ASSERT_TRUE(rt->m_Base.m_IsBound);
            ASSERT_EQ(target, m_Context->m_CurrentRenderTarget);
            ASSERT_EQ(D3D12_RESOURCE_STATE_DEPTH_WRITE, GetTextureData(rt->m_Base.m_TextureDepthStencil)->m_ResourceStates[0]);
            Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT, 0, 0, 255, 255, 0.25f, 0);
            uint8_t pixel[4] = {};
            ReadPixels(GetContext(), 1, 1, 1, 1, pixel, sizeof(pixel));
            ASSERT_EQ(255, pixel[0]);
            ASSERT_EQ(0, pixel[2]);
        }
        SetRenderTarget(GetContext(), other, RenderTargetBindingParams());
        SubmitAndWait();
        DeleteRenderTarget(GetContext(), target);
    }
    DeleteRenderTarget(GetContext(), other);
}

// Verifies sparse, typed MRT outputs use compiler metadata with no DX12 validation warnings.
TEST_F(DX12Test, MRTShaderWithSingleBoundAttachment)
{
    HRenderTarget target = CreateTestRenderTarget(4, 4);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    SetViewport(GetContext(), 0, 0, 4, 4);
    DisableState(GetContext(), STATE_CULL_FACE);
    DisableState(GetContext(), STATE_DEPTH_TEST);
    TestProgram shader;
    shader.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    shader.AddShaderStage(
        "struct Out {float4 color:SV_Target0;"
        "uint2 extra:SV_Target3;"
        "};"
        " Out main(){Out o;"
        "o.color=float4(1,0,0,1);"
        "o.extra=uint2(1,2);"
        "return o;"
        "}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    shader.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    HProgram program = shader.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, program);
    DX12ShaderProgram* dx12_program = (DX12ShaderProgram*)program;
    ASSERT_EQ(4u, dx12_program->m_PixelShaderOutputCount);
    ASSERT_EQ(DXGI_FORMAT_R32G32B32A32_FLOAT, dx12_program->m_PixelShaderOutputFormats[0]);
    ASSERT_EQ(DXGI_FORMAT_UNKNOWN, dx12_program->m_PixelShaderOutputFormats[1]);
    ASSERT_EQ(DXGI_FORMAT_R32G32_UINT, dx12_program->m_PixelShaderOutputFormats[3]);
    EnableProgram(GetContext(), program);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    uint8_t pixel[4] = {};
    ReadPixels(GetContext(), 1, 1, 1, 1, pixel, sizeof(pixel));
    ASSERT_EQ(255, pixel[2]);
    ASSERT_EQ(0, pixel[1]);
    SubmitAndWait();
    DisableProgram(GetContext());
    DeleteProgram(GetContext(), program);
    DeleteRenderTarget(GetContext(), target);
}

// An unbound secondary sampler must sample zero without dropping the draw, and
// binding then unbinding a texture must not leave a stale descriptor behind (#13931).
TEST_F(DX12Test, MissingSamplerPreservesDrawAndBoundTextures)
{
    HRenderTarget target = CreateTestRenderTarget(3, 1);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    DisableState(GetContext(), STATE_CULL_FACE);
    DisableState(GetContext(), STATE_DEPTH_TEST);

    TestProgram shader;
    shader.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    shader.AddShaderStage(
        "Texture2D<float4> albedo:register(t0); SamplerState albedo_sampler:register(s0);"
        "Texture2D<float4> normal:register(t1); SamplerState normal_sampler:register(s1);"
        "float4 main():SV_Target {return albedo.Sample(albedo_sampler,float2(0.5,0.5))"
        "+normal.Sample(normal_sampler,float2(0.5,0.5));}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    shader.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT), "
                            "DescriptorTable(SRV(t0)), DescriptorTable(Sampler(s0)), "
                            "DescriptorTable(SRV(t1)), DescriptorTable(Sampler(s1))");
    shader.AddBinding("albedo", 0, 0, ShaderDesc::SHADER_TYPE_SAMPLER2D, BINDING_TYPE_TEXTURE, 1);
    shader.AddResourceMapping("albedo", 0, 1, 1);
    shader.AddBinding("normal", 1, 2, ShaderDesc::SHADER_TYPE_SAMPLER2D, BINDING_TYPE_TEXTURE, 1);
    shader.AddResourceMapping("normal", 1, 3, 1);
    HProgram program = shader.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, program);
    EnableProgram(GetContext(), program);
    SetSampler(GetContext(), FindUniformLocation(program, "albedo"), 0);
    SetSampler(GetContext(), FindUniformLocation(program, "normal"), 3);

    HTexture albedo = CreateTestTexture(TEXTURE_TYPE_2D, 1, 1, 1, 1);
    HTexture normal = CreateTestTexture(TEXTURE_TYPE_2D, 1, 1, 1, 1);
    const uint8_t red[] = { 255, 0, 0, 255 };
    const uint8_t green[] = { 0, 255, 0, 0 };
    TextureParams params;
    params.m_Width = params.m_Height = 1;
    params.m_Format = TEXTURE_FORMAT_RGBA;
    params.m_Data = red;
    SetTexture(GetContext(), albedo, params);
    params.m_Data = green;
    SetTexture(GetContext(), normal, params);
    EnableTexture(GetContext(), 0, 0, albedo);

    Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1, 0);
    for (uint32_t i = 0; i < 3; ++i)
    {
        if (i == 1)
        {
            EnableTexture(GetContext(), 3, 0, normal);
        }
        else
        {
            DisableTexture(GetContext(), 3, normal);
        }

        SetViewport(GetContext(), i, 0, 1, 1);
        Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    }

    // Read back once so all three draws share the same command list and descriptor cache.
    uint8_t pixels[3][4] = {};
    ReadPixels(GetContext(), 0, 0, 3, 1, pixels, sizeof(pixels));
    for (uint32_t i = 0; i < 3; ++i)
    {
        ASSERT_EQ(0, pixels[i][0]);
        ASSERT_EQ(i == 1 ? 255 : 0, pixels[i][1]);
        ASSERT_EQ(255, pixels[i][2]);
        ASSERT_EQ(255, pixels[i][3]);
    }

    DisableTexture(GetContext(), 0, albedo);
    DisableProgram(GetContext());
    SubmitAndWait();
    DeleteProgram(GetContext(), program);
    DeleteRenderTarget(GetContext(), target);
}

// An unbound sampler array must leave the target untouched when the fallback can fill only one slot.
TEST_F(DX12Test, MissingSamplerArraySkipsDraw)
{
    HRenderTarget target = CreateTestRenderTarget(1, 1);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    SetViewport(GetContext(), 0, 0, 1, 1);
    DisableState(GetContext(), STATE_CULL_FACE);
    DisableState(GetContext(), STATE_DEPTH_TEST);

    TestProgram shader;
    shader.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    shader.AddShaderStage(
        "Texture2D<float4> maps[2]:register(t0); SamplerState samplers[2]:register(s0);"
        "float4 main(float4 pos:SV_Position):SV_Target {uint i=uint(pos.x)%2;"
        "return float4(maps[i].Sample(samplers[i],float2(0.5,0.5)).r,1,0,1);}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    shader.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT), "
                            "DescriptorTable(SRV(t0,numDescriptors=2)), DescriptorTable(Sampler(s0,numDescriptors=2))");
    shader.AddBinding("maps", 0, 0, ShaderDesc::SHADER_TYPE_SAMPLER2D, BINDING_TYPE_TEXTURE, 1);
    shader.AddResourceMapping("samplers", 0, 1, 1);
    HProgram program = shader.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, program);
    EnableProgram(GetContext(), program);
    Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1, 0);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);

    uint8_t pixel[4] = {};
    ReadPixels(GetContext(), 0, 0, 1, 1, pixel, sizeof(pixel));
    const uint8_t clear_bgra[] = { 255, 0, 0, 255 };
    ASSERT_EQ(0, memcmp(clear_bgra, pixel, sizeof(pixel)));
    DisableProgram(GetContext());
    SubmitAndWait();
    DeleteProgram(GetContext(), program);
    DeleteRenderTarget(GetContext(), target);
}

// Missing sampled resources need matching dimensions and integer formats, including
// separate sampler bindings; otherwise DX12 can reject the descriptors or read garbage.
TEST_F(DX12Test, MissingTexturesUseTypedZeroDefaults)
{
    const struct
    {
        ShaderDesc::ShaderDataType m_Type;
        const char*                m_Declaration;
        const char*                m_Sample;
        bool                       m_CombinedSampler;
    } cases[] = {
        { ShaderDesc::SHADER_TYPE_SAMPLER2D, "Texture2D<float4>", "tex.SampleLevel(smp,float2(0.5,0.5),0)", true },
        { ShaderDesc::SHADER_TYPE_TEXTURE2D, "Texture2D<float4>", "tex.SampleLevel(smp,float2(0.5,0.5),0)", false },
        { ShaderDesc::SHADER_TYPE_RENDER_PASS_INPUT, "Texture2D<float4>", "tex.Load(int3(0,0,0))", false },
        { ShaderDesc::SHADER_TYPE_SAMPLER2D_ARRAY, "Texture2DArray<float4>", "tex.SampleLevel(smp,float3(0.5,0.5,0),0)", true },
        { ShaderDesc::SHADER_TYPE_TEXTURE2D_ARRAY, "Texture2DArray<float4>", "tex.SampleLevel(smp,float3(0.5,0.5,0),0)", false },
        { ShaderDesc::SHADER_TYPE_SAMPLER_CUBE, "TextureCube<float4>",
          "tex.SampleLevel(smp,float3(1,0,0),0)+tex.SampleLevel(smp,float3(-1,0,0),0)"
          "+tex.SampleLevel(smp,float3(0,1,0),0)+tex.SampleLevel(smp,float3(0,-1,0),0)"
          "+tex.SampleLevel(smp,float3(0,0,1),0)+tex.SampleLevel(smp,float3(0,0,-1),0)", true },
        { ShaderDesc::SHADER_TYPE_TEXTURE_CUBE, "TextureCube<float4>", "tex.SampleLevel(smp,float3(1,0,0),0)", false },
        { ShaderDesc::SHADER_TYPE_SAMPLER3D, "Texture3D<float4>", "tex.SampleLevel(smp,float3(0.5,0.5,0.5),0)", true },
        { ShaderDesc::SHADER_TYPE_TEXTURE3D, "Texture3D<float4>", "tex.SampleLevel(smp,float3(0.5,0.5,0.5),0)", false },
        { ShaderDesc::SHADER_TYPE_UTEXTURE2D, "Texture2D<uint4>", "tex.Load(int3(0,0,0))", false },
        { ShaderDesc::SHADER_TYPE_UTEXTURE3D, "Texture3D<uint4>", "tex.Load(int4(0,0,0,0))", false },
        { ShaderDesc::SHADER_TYPE_SAMPLER2D, "Texture2D<uint4>", "tex.Load(int3(0,0,0))", true },
        { ShaderDesc::SHADER_TYPE_SAMPLER2D, "Texture2D<int4>", "tex.Load(int3(0,0,0))", true },
        { ShaderDesc::SHADER_TYPE_TEXTURE2D, "Texture2DMS<float4,4>", "tex.Load(int2(0,0),0)", false },
    };

    HRenderTarget target = CreateTestRenderTarget(4, 4);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    SetViewport(GetContext(), 0, 0, 4, 4);
    DisableState(GetContext(), STATE_CULL_FACE);
    DisableState(GetContext(), STATE_DEPTH_TEST);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(cases); ++i)
    {
        TestProgram shader;
        shader.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
        char source[1024];
        dmSnPrintf(source, sizeof(source),
                   "%s tex:register(t0); SamplerState smp:register(s0);"
                   "float4 main():SV_Target {float4 value=%s; return all(value==0)?float4(0,1,0,1):float4(1,0,0,1);}",
                   cases[i].m_Declaration, cases[i].m_Sample);
        shader.AddShaderStage(source, ShaderDesc::SHADER_TYPE_FRAGMENT);
        shader.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT), DescriptorTable(SRV(t0)), DescriptorTable(Sampler(s0))");
        shader.AddBinding("tex", 0, 0, cases[i].m_Type, BINDING_TYPE_TEXTURE, 1);
        if (cases[i].m_CombinedSampler)
        {
            shader.AddResourceMapping("tex", 0, 1, 1);
        }
        else
        {
            shader.AddBinding("smp", 1, 1, ShaderDesc::SHADER_TYPE_SAMPLER, BINDING_TYPE_TEXTURE, 1);
        }

        HProgram program = shader.CreateProgram(GetContext());
        ASSERT_NE((HProgram)0, program);
        EnableProgram(GetContext(), program);
        Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1, 0);
        Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
        // Even a mismatched null descriptor may return zero. Inspect the view before readback resets the cache.
        const DX12DescriptorPool& pool = GetFrame().m_ScratchBuffer.m_DescriptorPools[0];
        ASSERT_EQ(1u, pool.m_TextureCount);
        const D3D12_SHADER_RESOURCE_VIEW_DESC& view = pool.m_Textures[0].m_Desc;
        const ShaderDesc::HLSLResourceMapping& mapping = shader.m_Desc.m_Shaders[1].m_HlslResourceMapping[0];
        ASSERT_EQ(mapping.m_SrvDimension, (uint32_t) view.ViewDimension);
        DXGI_FORMAT expected_format = DXGI_FORMAT_R8G8B8A8_UNORM;
        if (mapping.m_SrvReturnType == D3D_RETURN_TYPE_UINT)
        {
            expected_format = DXGI_FORMAT_R8G8B8A8_UINT;
        }
        else if (mapping.m_SrvReturnType == D3D_RETURN_TYPE_SINT)
        {
            expected_format = DXGI_FORMAT_R8G8B8A8_SINT;
        }
        ASSERT_EQ(expected_format, view.Format);
        uint8_t pixel[4] = {};
        ReadPixels(GetContext(), 1, 1, 1, 1, pixel, sizeof(pixel));
        ASSERT_EQ(0, pixel[0]);
        ASSERT_EQ(255, pixel[1]);
        ASSERT_EQ(0, pixel[2]);
        ASSERT_EQ(255, pixel[3]);
        DisableProgram(GetContext());
        SubmitAndWait();
        DeleteProgram(GetContext(), program);
    }
    DeleteRenderTarget(GetContext(), target);
}

// Shaders compiled before SRV metadata was recorded must still draw with a bound
// texture. Both direct and indirect draws must skip a missing required texture.
TEST_F(DX12Test, LegacyShaderRequiresTextureBinding)
{
    ASSERT_TRUE(IsContextFeatureSupported(GetContext(), CONTEXT_FEATURE_INDIRECT_DRAW));
    HRenderTarget target = CreateTestRenderTarget(3, 1);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    DisableState(GetContext(), STATE_CULL_FACE);
    DisableState(GetContext(), STATE_DEPTH_TEST);

    TestProgram shader;
    shader.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    shader.AddShaderStage("Texture2D<float4> tex:register(t0); float4 main():SV_Target{return tex.Load(int3(0,0,0));}",
                          ShaderDesc::SHADER_TYPE_FRAGMENT);
    shader.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT), DescriptorTable(SRV(t0))");
    shader.AddBinding("tex", 0, 0, ShaderDesc::SHADER_TYPE_TEXTURE2D, BINDING_TYPE_TEXTURE, 1);
    ShaderDesc::HLSLResourceMapping& mapping = shader.m_Desc.m_Shaders[1].m_HlslResourceMapping[0];
    mapping.m_SrvDimension = 0;
    mapping.m_SrvReturnType = 0;
    HProgram program = shader.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, program);
    EnableProgram(GetContext(), program);
    Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1, 0);
    SetViewport(GetContext(), 0, 0, 1, 1);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    const uint16_t indices[] = { 0, 1, 2 };
    const uint32_t arguments[] = { 3, 1, 0, 0, 0 };
    HIndexBuffer index_buffer = NewIndexBuffer(GetContext(), sizeof(indices), indices, BUFFER_USAGE_STATIC_DRAW);
    HStorageBuffer argument_buffer = NewStorageBuffer(GetContext(), sizeof(arguments), arguments, BUFFER_USAGE_STATIC_DRAW);
    ASSERT_NE((HIndexBuffer)0, index_buffer);
    ASSERT_NE((HStorageBuffer)0, argument_buffer);
    DrawElementsIndirect(GetContext(), PRIMITIVE_TRIANGLES, TYPE_UNSIGNED_SHORT, index_buffer, argument_buffer, 0);

    HTexture texture = CreateTestTexture(TEXTURE_TYPE_2D, 1, 1, 1, 1);
    const uint8_t red[] = { 255, 0, 0, 255 };
    TextureParams params;
    params.m_Width = params.m_Height = 1;
    params.m_Format = TEXTURE_FORMAT_RGBA;
    params.m_Data = red;
    params.m_DataSize = sizeof(red);
    SetTexture(GetContext(), texture, params);
    EnableTexture(GetContext(), 0, 0, texture);
    SetViewport(GetContext(), 1, 0, 1, 1);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    SetViewport(GetContext(), 2, 0, 1, 1);
    DrawElementsIndirect(GetContext(), PRIMITIVE_TRIANGLES, TYPE_UNSIGNED_SHORT, index_buffer, argument_buffer, 0);

    uint8_t pixels[12] = {};
    ReadPixels(GetContext(), 0, 0, 3, 1, pixels, sizeof(pixels));
    const uint8_t expected_bgra[] = { 255, 0, 0, 255, 0, 0, 255, 255, 0, 0, 255, 255 };
    ASSERT_EQ(0, memcmp(expected_bgra, pixels, sizeof(pixels)));
    DisableTexture(GetContext(), 0, texture);
    DisableProgram(GetContext());
    SubmitAndWait();
    DeleteStorageBuffer(GetContext(), argument_buffer);
    DeleteIndexBuffer(index_buffer);
    DeleteProgram(GetContext(), program);
    DeleteRenderTarget(GetContext(), target);
}

// Verifies that a clear with all color bits replaces stale pixels in every MRT attachment.
TEST_F(DX12Test, ClearAllMRTColorAttachments)
{
    const uint32_t colors = BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_COLOR1_BIT | BUFFER_TYPE_COLOR2_BIT | BUFFER_TYPE_COLOR3_BIT;
    HRenderTarget target = CreateTestRenderTarget(1, 1, colors | BUFFER_TYPE_DEPTH_BIT);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    Clear(GetContext(), colors, 255, 255, 255, 255, 1, 0);
    Clear(GetContext(), colors | BUFFER_TYPE_DEPTH_BIT, 17, 53, 97, 211, 1, 0);

    dmArray<uint8_t> pixel;
    const uint8_t expected[] = { 17, 53, 97, 211 };
    for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
    {
        ReadTexture(GetRenderTargetTexture(GetContext(), target, GetBufferTypeFromIndex(i)), 0, 0, pixel);
        ASSERT_EQ(0, memcmp(expected, pixel.Begin(), sizeof(expected)));
    }

    DeleteRenderTarget(GetContext(), target);
}

// Uploading to a bound color attachment must leave it ready for a clear without rebinding the target.
TEST_F(DX12Test, ClearAfterBoundColorAttachmentUpload)
{
    const uint32_t colors = BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_COLOR1_BIT;
    HRenderTarget target = CreateTestRenderTarget(1, 1, colors);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    HTexture color1 = GetRenderTargetTexture(GetContext(), target, BUFFER_TYPE_COLOR1_BIT);

    const uint8_t green[] = { 0, 255, 0, 255 };
    TextureParams params;
    params.m_Format = TEXTURE_FORMAT_RGBA;
    params.m_Width = params.m_Height = 1;
    params.m_Data = green;
    params.m_DataSize = sizeof(green);
    SetTexture(GetContext(), color1, params);
    ASSERT_EQ(D3D12_RESOURCE_STATE_RENDER_TARGET, GetTextureData(color1)->m_ResourceStates[0]);

    Clear(GetContext(), colors, 255, 0, 0, 255, 1, 0);
    dmArray<uint8_t> pixel;
    ReadTexture(color1, 0, 0, pixel);
    const uint8_t red[] = { 255, 0, 0, 255 };
    ASSERT_EQ(0, memcmp(red, pixel.Begin(), sizeof(red)));
    DeleteRenderTarget(GetContext(), target);
}

// Verifies multisample MRT clears, resize and public readback preserve attachment colors.
TEST_F(DX12Test, MultisampleMRTClearResizeAndPublicReadback)
{
    HRenderTarget target = CreateTestRenderTarget(4, 4, BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_COLOR1_BIT | BUFFER_TYPE_DEPTH_BIT, 4);
    HRenderTarget other = CreateTestRenderTarget(1, 1);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    DX12RenderTarget* rt = GetAssetFromContainer<DX12RenderTarget>(m_Context->m_BaseContext.m_AssetHandleContainer, target);
    ASSERT_EQ(4u, rt->m_SampleDesc.Count);
    ASSERT_EQ(4u, GetTextureData(rt->m_Base.m_TextureDepthStencil)->m_ResourceDesc.SampleDesc.Count);
    // Clear COLOR0 last so an unintended clear of COLOR1 cannot be hidden.
    Clear(GetContext(), BUFFER_TYPE_COLOR1_BIT | BUFFER_TYPE_DEPTH_BIT, 0, 255, 0, 255, 1, 0);
    Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 255, 0, 0, 255, 1, 0);
    uint8_t pixels[4 * 4 * 4] = {};
    ReadPixels(GetContext(), 0, 0, 4, 4, pixels, sizeof(pixels));
    for (uint32_t i = 0; i < 16; ++i)
    {
        ASSERT_EQ(255, pixels[i * 4 + 2]);
        ASSERT_EQ(0, pixels[i * 4 + 1]);
    }
    SetRenderTarget(GetContext(), other, RenderTargetBindingParams());
    dmArray<uint8_t> green;
    ReadTexture(rt->m_Base.m_TextureColor[1], 0, 0, green);
    for (uint32_t i = 0; i < 16; ++i)
        ASSERT_EQ(255, green[i * 4 + 1]);
    for (uint32_t size = 2; size < 7; ++size)
    {
        SetRenderTargetSize(GetContext(), target, size, size);
        SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
        Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1, 0);
        ReadPixels(GetContext(), 1, 1, 1, 1, pixels, sizeof(pixels));
        ASSERT_EQ(255, pixels[0]);
        ASSERT_EQ(0, pixels[2]);
        SetRenderTarget(GetContext(), other, RenderTargetBindingParams());
    }
    SubmitAndWait();
    DeleteRenderTarget(GetContext(), target);
    DeleteRenderTarget(GetContext(), other);
}

// An empty window scissor must suppress draws before and after a read restarts the pass.
TEST_F(DX12Test, EmptyWindowScissorAcrossPassBreak)
{
    HContext context = GetContext();
    HRenderTarget window = BindTestBackbuffer(8, 8);
    TestProgram red;
    red.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    red.AddShaderStage("float4 main():SV_Target{return float4(1,0,0,1);}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    red.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    HProgram program = red.CreateProgram(context);
    ASSERT_NE((HProgram)0, program);
    EnableProgram(context, program);
    DisableState(context, STATE_CULL_FACE);
    DisableState(context, STATE_DEPTH_TEST);
    SetViewport(context, 0, 0, 8, 8);
    // Prime the native scissor with a full-window draw. Some drivers keep
    // rasterizing through the previous rectangle when sent all zeroes.
    Draw(context, PRIMITIVE_TRIANGLES, 0, 3, 1);
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1.0f, 0);
    EnableState(context, STATE_SCISSOR_TEST);
    SetScissor(context, 0, 0, 0, 0);
    for (uint32_t i = 0; i < 2; ++i)
    {
        DrawWithEmptyScissor();
        uint32_t pixel = 0;
        ReadPixels(context, 4, 4, 1, 1, &pixel, sizeof(pixel));
        EXPECT_EQ(0xff0000ffu, pixel);
    }

    DisableState(context, STATE_SCISSOR_TEST);
    Draw(context, PRIMITIVE_TRIANGLES, 0, 3, 1);
    uint32_t pixel = 0;
    ReadPixels(context, 4, 4, 1, 1, &pixel, sizeof(pixel));
    EXPECT_EQ(0xffff0000u, pixel);

    SubmitAndWait();
    m_Context->m_RtvDescriptorHeap = 0;
    DeleteProgram(context, program);
    DeleteRenderTarget(context, window);
}

// Deleting the bound target must restore the window's empty scissor before the next draw.
TEST_F(DX12Test, DeleteBoundTargetRestoresWindowScissor)
{
    HContext context = GetContext();
    HRenderTarget window = BindTestBackbuffer(8, 8);
    HRenderTarget offscreen = CreateTestRenderTarget(8, 8, BUFFER_TYPE_COLOR0_BIT, 1);
    TestProgram red;
    red.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    red.AddShaderStage("float4 main():SV_Target{return float4(1,0,0,1);}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    red.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    HProgram program = red.CreateProgram(context);
    ASSERT_NE((HProgram)0, program);
    EnableProgram(context, program);
    DisableState(context, STATE_CULL_FACE);
    DisableState(context, STATE_DEPTH_TEST);
    SetViewport(context, 0, 0, 8, 8);
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1.0f, 0);
    EnableState(context, STATE_SCISSOR_TEST);
    SetScissor(context, 0, 0, 0, 0);

    SetRenderTarget(context, offscreen, RenderTargetBindingParams());
    SetScissor(context, 2, 2, 4, 4);
    Draw(context, PRIMITIVE_TRIANGLES, 0, 3, 1);
    DeleteRenderTarget(context, offscreen);

    // A readback or viewport change here would mask stale state from the offscreen draw.
    DrawWithEmptyScissor();
    uint32_t pixels[8 * 8] = {};
    ReadPixels(context, 0, 0, 8, 8, pixels, sizeof(pixels));
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(pixels); ++i)
    {
        EXPECT_EQ(0xff0000ffu, pixels[i]);
    }

    SubmitAndWait();
    m_Context->m_RtvDescriptorHeap = 0;
    DeleteProgram(context, program);
    DeleteRenderTarget(context, window);
}

// Verifies shader reload, line rendering, depth bias and scissor survive pipeline changes.
TEST_F(DX12Test, ShaderReloadLinesBiasAndScissor)
{
    HRenderTarget target = CreateTestRenderTarget(4, 4, BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    SetViewport(GetContext(), 0, 0, 4, 4);
    DisableState(GetContext(), STATE_CULL_FACE);
    DisableState(GetContext(), STATE_DEPTH_TEST);
    TestProgram red, green;
    red.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    red.AddShaderStage("float4 main():SV_Target{return float4(1,0,0,1);}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    red.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    green.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    green.AddShaderStage("float4 main():SV_Target{return float4(0,1,0,1);}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    green.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    HProgram program = red.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, program);
    EnableProgram(GetContext(), program);
    Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 0, 0, 0, 0, 1, 0);
    SetScissor(GetContext(), 0, 0, 2, 4);
    EnableState(GetContext(), STATE_SCISSOR_TEST);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    uint8_t pixels[64] = {};
    ReadPixels(GetContext(), 0, 0, 4, 4, pixels, sizeof(pixels));
    for (uint32_t i = 0; i < 16; ++i)
        ASSERT_EQ(i % 4 < 2 ? 255 : 0, pixels[i * 4 + 2]);
    char error[512] = {};
    ASSERT_TRUE(ReloadProgram(GetContext(), program, &green.m_Desc, error, sizeof(error)));
    // Readback breaks and restores the render pass, retaining the scissor rectangle.
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    ReadPixels(GetContext(), 0, 0, 4, 4, pixels, sizeof(pixels));
    for (uint32_t i = 0; i < 16; ++i)
        ASSERT_EQ(i % 4 < 2 ? 255 : 0, pixels[i * 4 + 1]);
    DisableState(GetContext(), STATE_SCISSOR_TEST);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    ReadPixels(GetContext(), 0, 0, 4, 4, pixels, sizeof(pixels));
    for (uint32_t i = 0; i < 16; ++i)
        ASSERT_EQ(255, pixels[i * 4 + 1]);
    ShaderDesc invalid = {};
    ASSERT_FALSE(ReloadProgram(GetContext(), program, &invalid, error, sizeof(error)));
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    Draw(GetContext(), PRIMITIVE_LINES, 0, 2, 1);
    EnableState(GetContext(), STATE_POLYGON_OFFSET_FILL);
    SetPolygonOffset(GetContext(), 2.0f, 3.0f);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    ASSERT_GE(m_Context->m_PipelineCache.Size(), 4u);
    SubmitAndWait();
    DeleteProgram(GetContext(), program);
    DeleteRenderTarget(GetContext(), target);
}

static void VerifyReloadedUniformBinding(uint16_t set, uint16_t binding, const ShaderResourceTypeInfo* types,
    uint32_t num_types, uint32_t root_type_index, UniformBufferLayout* layout, void* user_data)
{
    ASSERT_EQ(0u, set);
    ASSERT_EQ(1u, binding);
    ASSERT_LT(root_type_index, num_types);
    ASSERT_STREQ("ReloadUniforms", types[root_type_index].m_Name);
    ASSERT_EQ(1u, types[root_type_index].m_MemberCount);
    ASSERT_STREQ("color", types[root_type_index].m_Members[0].m_Name);
    ASSERT_NE((UniformBufferLayout*)0, layout);
    ++*(uint32_t*)user_data;
}

// Verifies repeated uniform-block reloads retain valid reflection pointers instead of the deleted replacement's array object.
TEST_F(DX12Test, ShaderReloadPreservesUniformReflection)
{
    TestProgram shader;
    shader.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    shader.AddShaderStage("cbuffer ReloadUniforms:register(b1){float4 color;} float4 main():SV_Target{return color;}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    shader.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT), CBV(b1)");
    ShaderDesc::ResourceTypeInfo* type = AddShaderType(&shader.m_Desc, "ReloadUniforms");
    AddShaderTypeMember(&shader.m_Desc, type, "color", ShaderDesc::SHADER_TYPE_VEC4);
    AddShaderResourceUniformBuffer(&shader.m_Desc, "ReloadUniforms", 0, 1, 0, 16);
    HProgram program = shader.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, program);
    char error[512] = {};
    for (uint32_t reload = 0; reload < 2; ++reload)
    {
        ASSERT_TRUE(ReloadProgram(GetContext(), program, &shader.m_Desc, error, sizeof(error)));
        Program& base = ((DX12ShaderProgram*)program)->m_BaseProgram;
        ASSERT_EQ(&base.m_ShaderMeta.m_TypeInfos, base.m_ResourceBindings[0][1].m_TypeInfos);
        uint32_t count = 0;
        IterateProgramResourceBindings(program, BINDING_FAMILY_UNIFORM_BUFFER, VerifyReloadedUniformBinding, &count);
        ASSERT_EQ(1u, count);
    }
    DeleteProgram(GetContext(), program);
}

// Verifies front/back culling matches the engine convention across render targets.
TEST_F(DX12Test, FrontAndBackCulling)
{
    HRenderTarget target = CreateTestRenderTarget(8, 8);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    SetViewport(GetContext(), 0, 0, 8, 8);
    DisableState(GetContext(), STATE_DEPTH_TEST);
    TestProgram shader;
    shader.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    shader.AddShaderStage("float4 main():SV_Target{return float4(1,0,0,1);}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    shader.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    HProgram program = shader.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, program);
    EnableProgram(GetContext(), program);
    const uint16_t indices[] = { 0, 1, 2 };
    HIndexBuffer index_buffer = NewIndexBuffer(GetContext(), sizeof(indices), indices, BUFFER_USAGE_STATIC_DRAW);
    const PrimitiveType triangles[] = { PRIMITIVE_TRIANGLES, PRIMITIVE_TRIANGLE_STRIP };
    const FaceWinding windings[] = { FACE_WINDING_CW, FACE_WINDING_CCW };
    uint8_t pixels[8 * 8 * 4] = {};
    SetCullFace(GetContext(), FACE_TYPE_FRONT_AND_BACK);
    EnableState(GetContext(), STATE_CULL_FACE);
    for (uint32_t primitive_index = 0; primitive_index < DM_ARRAY_SIZE(triangles); ++primitive_index)
    {
        for (uint32_t winding_index = 0; winding_index < DM_ARRAY_SIZE(windings); ++winding_index)
        {
            SetFaceWinding(GetContext(), windings[winding_index]);
            for (uint32_t indexed = 0; indexed < 2; ++indexed)
            {
                Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1, 0);
                if (indexed)
                    DrawElements(GetContext(), triangles[primitive_index], 0, 3, TYPE_UNSIGNED_SHORT, index_buffer, 2);
                else
                    Draw(GetContext(), triangles[primitive_index], 0, 3, 2);
                ReadPixels(GetContext(), 0, 0, 8, 8, pixels, sizeof(pixels));
                for (uint32_t i = 0; i < 64; ++i)
                {
                    ASSERT_EQ(255, pixels[i * 4]);
                    ASSERT_EQ(0, pixels[i * 4 + 2]);
                }
            }
        }
    }

    // Disabling culling must restore a user's scissor without a pass break or viewport change.
    SetScissor(GetContext(), 0, 0, 4, 8);
    EnableState(GetContext(), STATE_SCISSOR_TEST);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    DisableState(GetContext(), STATE_CULL_FACE);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    ReadPixels(GetContext(), 0, 0, 8, 8, pixels, sizeof(pixels));
    for (uint32_t i = 0; i < 64; ++i)
        ASSERT_EQ(i % 8 < 4 ? 255 : 0, pixels[i * 4 + 2]);

    // Switching from both faces to a single face must also restore rasterization.
    Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1, 0);
    EnableState(GetContext(), STATE_CULL_FACE);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    SetCullFace(GetContext(), FACE_TYPE_FRONT);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    SetCullFace(GetContext(), FACE_TYPE_BACK);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    ReadPixels(GetContext(), 0, 0, 8, 8, pixels, sizeof(pixels));
    for (uint32_t i = 0; i < 64; ++i)
        ASSERT_EQ(i % 8 < 4 ? 255 : 0, pixels[i * 4 + 2]);

    // Lines have no faces. Compare against unculled lines, immediately after a culled triangle.
    DisableState(GetContext(), STATE_SCISSOR_TEST);
    DisableState(GetContext(), STATE_CULL_FACE);
    Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1, 0);
    TestProgram line_shader;
    line_shader.AddShaderStage(
        "float4 main(uint id:SV_VertexID):SV_Position {float2 p[2]={float2(-0.75,-0.5),float2(0.75,0.5)};"
        "return float4(p[id],0.5,1);"
        "}", ShaderDesc::SHADER_TYPE_VERTEX);
    line_shader.AddShaderStage("float4 main():SV_Target{return float4(1,0,0,1);}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    line_shader.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    HProgram line_program = line_shader.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, line_program);
    EnableProgram(GetContext(), line_program);
    Draw(GetContext(), PRIMITIVE_LINES, 0, 2, 1);
    uint8_t line_pixels[sizeof(pixels)] = {};
    ReadPixels(GetContext(), 0, 0, 8, 8, line_pixels, sizeof(line_pixels));
    uint32_t red_pixels = 0;
    for (uint32_t i = 0; i < 64; ++i)
        red_pixels += line_pixels[i * 4 + 2] == 255;
    ASSERT_GT(red_pixels, 0u);
    ASSERT_TRUE(CheckReadPixelsRegions(GetContext(), 8, 8, 0));
    SetCullFace(GetContext(), FACE_TYPE_FRONT_AND_BACK);
    EnableState(GetContext(), STATE_CULL_FACE);
    for (uint32_t indexed = 0; indexed < 2; ++indexed)
    {
        Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1, 0);
        EnableProgram(GetContext(), program);
        Draw(GetContext(), PRIMITIVE_TRIANGLE_STRIP, 0, 3, 1);
        EnableProgram(GetContext(), line_program);
        if (indexed)
            DrawElements(GetContext(), PRIMITIVE_LINES, 0, 2, TYPE_UNSIGNED_SHORT, index_buffer, 1);
        else
            Draw(GetContext(), PRIMITIVE_LINES, 0, 2, 1);
        ReadPixels(GetContext(), 0, 0, 8, 8, pixels, sizeof(pixels));
        ASSERT_EQ(0, memcmp(line_pixels, pixels, sizeof(pixels)));
    }
    SubmitAndWait();
    DeleteIndexBuffer(index_buffer);
    DeleteProgram(GetContext(), line_program);
    DeleteProgram(GetContext(), program);
    DeleteRenderTarget(GetContext(), target);
}

// Verifies offscreen culling agrees with SV_IsFrontFace for both windings after target switches.
TEST_F(DX12Test, OffscreenCullingMatchesFrontFace)
{
    HRenderTarget targets[] = { CreateTestRenderTarget(4, 4), CreateTestRenderTarget(4, 4) };
    SetViewport(GetContext(), 0, 0, 4, 4);
    DisableState(GetContext(), STATE_DEPTH_TEST);
    TestProgram shader;
    shader.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    shader.AddShaderStage("float4 main(bool front:SV_IsFrontFace):SV_Target{return front ? float4(1,0,0,1) : float4(0,1,0,1);}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    shader.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    HProgram program = shader.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, program);
    EnableProgram(GetContext(), program);
    const FaceWinding windings[] = { FACE_WINDING_CW, FACE_WINDING_CCW };
    const FaceType faces[] = { FACE_TYPE_FRONT, FACE_TYPE_BACK, FACE_TYPE_FRONT_AND_BACK };
    uint8_t winding_colors[2] = {};
    for (uint32_t winding = 0; winding < DM_ARRAY_SIZE(windings); ++winding)
    {
        SetFaceWinding(GetContext(), windings[winding]);
        for (uint32_t pass = 0; pass < 3; ++pass)
        {
            SetRenderTarget(GetContext(), targets[pass % 2], RenderTargetBindingParams());
            DisableState(GetContext(), STATE_CULL_FACE);
            Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1, 0);
            Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
            uint8_t reference[4] = {};
            ReadPixels(GetContext(), 1, 1, 1, 1, reference, sizeof(reference));
            ASSERT_EQ(0, reference[0]);
            ASSERT_EQ(255, reference[1] + reference[2]);
            if (pass == 0)
                winding_colors[winding] = reference[2];
            ASSERT_EQ(winding_colors[winding], reference[2]);
            const bool front = reference[2] == 255;
            for (uint32_t face = 0; face < DM_ARRAY_SIZE(faces); ++face)
            {
                EnableState(GetContext(), STATE_CULL_FACE);
                SetCullFace(GetContext(), faces[face]);
                Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1, 0);
                Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
                uint8_t pixel[4] = {};
                ReadPixels(GetContext(), 1, 1, 1, 1, pixel, sizeof(pixel));
                const bool culled = faces[face] == FACE_TYPE_FRONT_AND_BACK ||
                    (front ? faces[face] == FACE_TYPE_FRONT : faces[face] == FACE_TYPE_BACK);
                ASSERT_EQ(culled ? 255 : 0, pixel[0]);
                ASSERT_EQ(culled ? 0 : reference[1], pixel[1]);
                ASSERT_EQ(culled ? 0 : reference[2], pixel[2]);
            }
        }
    }
    ASSERT_NE(winding_colors[0], winding_colors[1]);
    SubmitAndWait();
    DeleteProgram(GetContext(), program);
    DeleteRenderTarget(GetContext(), targets[0]);
    DeleteRenderTarget(GetContext(), targets[1]);
}

// Verifies culling both faces preserves vertex shader storage writes.
TEST_F(DX12Test, FrontAndBackCullingPreservesVertexWrites)
{
    HTexture written = CreateTestTexture(TEXTURE_TYPE_IMAGE_2D, 3, 1, 1, 1);
    uint32_t zero[3] = {};
    TextureParams params;
    params.m_Format = TEXTURE_FORMAT_R32UI;
    params.m_Width = 3;
    params.m_Height = 1;
    params.m_Data = zero;
    SetTexture(GetContext(), written, params);
    HRenderTarget target = CreateTestRenderTarget(4, 4);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    SetViewport(GetContext(), 0, 0, 4, 4);
    DisableState(GetContext(), STATE_DEPTH_TEST);
    TestProgram shader;
    shader.AddShaderStage(
        "RWTexture2D<uint> written:register(u0);"
        " float4 main(uint id:SV_VertexID):SV_Position {written[uint2(id,0)]=id+1;"
        "float2 p[3]={float2(-1,-1),float2(-1,3),float2(3,-1)};"
        "return float4(p[id],0.5,1);"
        "}", ShaderDesc::SHADER_TYPE_VERTEX);
    shader.AddShaderStage("float4 main():SV_Target{return float4(1,0,0,1);}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    shader.SetRootSignature("DescriptorTable(UAV(u0), visibility=SHADER_VISIBILITY_VERTEX), RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    shader.AddBinding("written", 0, 0, ShaderDesc::SHADER_TYPE_UIMAGE2D, BINDING_TYPE_TEXTURE);
    HProgram program = shader.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, program);
    EnableTexture(GetContext(), 0, 0, written);
    EnableProgram(GetContext(), program);
    SetCullFace(GetContext(), FACE_TYPE_FRONT_AND_BACK);
    EnableState(GetContext(), STATE_CULL_FACE);
    Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 0, 0, 0, 255, 1, 0);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    uint8_t pixels[4 * 4 * 4] = {};
    ReadPixels(GetContext(), 0, 0, 4, 4, pixels, sizeof(pixels));
    for (uint32_t i = 0; i < 16; ++i)
        ASSERT_EQ(0, pixels[i * 4 + 2]);
    dmArray<uint8_t> values;
    ReadTexture(written, 0, 0, values);
    for (uint32_t i = 0; i < 3; ++i)
        ASSERT_EQ(i + 1, ((uint32_t*)values.Begin())[i]);
    DeleteProgram(GetContext(), program);
    DeleteRenderTarget(GetContext(), target);
}

// Verifies that a clear immediately after compute restores the backbuffer and both depth/stencil planes (#14036).
TEST_F(DX12Test, ClearBackbufferAfterCompute)
{
    const uint32_t flags = BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT;
    HRenderTarget target = CreateTestRenderTarget(1, 1, flags);
    DX12RenderTarget* rt = GetAssetFromContainer<DX12RenderTarget>(m_Context->m_BaseContext.m_AssetHandleContainer, target);

    // Use the target's descriptors for frame zero to exercise backbuffer transitions without a swap chain.
    rt->m_Base.m_Id = DM_RENDERTARGET_BACKBUFFER_ID;
    m_Context->m_MainRenderTarget = target;
    m_Context->m_RtvDescriptorHeap = rt->m_ColorAttachmentDescriptorHeap;
    m_Context->m_DsvDescriptorHeap = rt->m_DepthStencilDescriptorHeap;
    SetRenderTarget(GetContext(), 0, RenderTargetBindingParams());

    TestProgram compute;
    compute.AddShaderStage("[numthreads(1,1,1)] void main() {}", ShaderDesc::SHADER_TYPE_COMPUTE);
    compute.SetRootSignature("");
    HProgram program = compute.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, program);
    EnableProgram(GetContext(), program);
    DispatchCompute(GetContext(), 1, 1, 1);
    DisableProgram(GetContext());
    Clear(GetContext(), flags, 0, 0, 0, 0, 1, 0);
    SubmitAndWait();

    DX12Texture* depth_stencil = GetTextureData(rt->m_Base.m_TextureDepthStencil);
    ASSERT_EQ(D3D12_RESOURCE_STATE_RENDER_TARGET, GetTextureData(rt->m_Base.m_TextureColor[0])->m_ResourceStates[0]);
    ASSERT_EQ(2u, depth_stencil->m_ResourceStates.Size());
    ASSERT_EQ(D3D12_RESOURCE_STATE_DEPTH_WRITE, depth_stencil->m_ResourceStates[0]);
    ASSERT_EQ(D3D12_RESOURCE_STATE_DEPTH_WRITE, depth_stencil->m_ResourceStates[1]);

    m_Context->m_RtvDescriptorHeap = 0;
    m_Context->m_DsvDescriptorHeap = 0;
    DeleteProgram(GetContext(), program);
    DeleteRenderTarget(GetContext(), target);
}

// Verifies dependent image dispatches and compute-to-draw transitions synchronize writes.
TEST_F(DX12Test, DependentImageDispatchesAndComputeToDraw)
{
    HTexture texture = CreateTestTexture(TEXTURE_TYPE_IMAGE_2D, 4, 4, 1, 1);
    uint32_t zero[16] = {};
    TextureParams params;
    params.m_Format = TEXTURE_FORMAT_R32UI;
    params.m_Width = params.m_Height = 4;
    params.m_Data = zero;
    SetTexture(GetContext(), texture, params);
    TestProgram compute;
    compute.AddShaderStage(
        "RWTexture2D<uint> image:register(u0);"
        " [numthreads(4,4,1)] void main(uint3 p:SV_DispatchThreadID){image[p.xy]=image[p.xy]+1;"
        "}", ShaderDesc::SHADER_TYPE_COMPUTE);
    compute.SetRootSignature("DescriptorTable(UAV(u0))");
    compute.AddBinding("image", 0, 0, ShaderDesc::SHADER_TYPE_UIMAGE2D, BINDING_TYPE_TEXTURE);
    HProgram compute_program = compute.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, compute_program);
    EnableProgram(GetContext(), compute_program);
    EnableTexture(GetContext(), 0, 0, texture);
    for (uint32_t i = 0; i < 3; ++i)
        DispatchCompute(GetContext(), 1, 1, 1);
    uint32_t changed = 8;
    params.m_Data = &changed;
    params.m_Width = params.m_Height = 1;
    params.m_SubUpdate = 1;
    SetTexture(GetContext(), texture, params);
    DispatchCompute(GetContext(), 1, 1, 1);
    TestProgram draw;
    draw.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    draw.AddShaderStage(
        "Texture2D<uint> image:register(t0);"
        " float4 main(float4 p:SV_Position):SV_Target {uint v=image.Load(int3(p.xy,0));"
        "return float4(v/10.0,0.9,0,1);"
        "}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    draw.SetRootSignature("DescriptorTable(SRV(t0)), RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    draw.AddBinding("image", 0, 0, ShaderDesc::SHADER_TYPE_UTEXTURE2D, BINDING_TYPE_TEXTURE, 1);
    HProgram draw_program = draw.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, draw_program);
    HRenderTarget target = CreateTestRenderTarget(4, 4);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    SetViewport(GetContext(), 0, 0, 4, 4);
    DisableState(GetContext(), STATE_CULL_FACE);
    DisableState(GetContext(), STATE_DEPTH_TEST);
    EnableProgram(GetContext(), draw_program);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    // Return to an already-used compute program without resetting the command list.
    // Graphics and compute root bindings persist independently, but share the current PSO.
    EnableProgram(GetContext(), compute_program);
    DispatchCompute(GetContext(), 1, 1, 1);
    EnableProgram(GetContext(), draw_program);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    uint8_t pixels[64] = {};
    ReadPixels(GetContext(), 0, 0, 4, 4, pixels, sizeof(pixels));
    for (uint32_t i = 0; i < 16; ++i)
    {
        ASSERT_NEAR(i == 0 ? 255 : 128, pixels[i * 4 + 2], 1);
        ASSERT_NEAR(230, pixels[i * 4 + 1], 1);
    }
    SubmitAndWait();
    DeleteProgram(GetContext(), compute_program);
    DeleteProgram(GetContext(), draw_program);
    DeleteRenderTarget(GetContext(), target);
}

// Verifies volume sampling views and writable volume images address the correct voxels.
TEST_F(DX12Test, VolumeViewsAndWritableVolume)
{
    HTexture input = CreateTestTexture(TEXTURE_TYPE_3D, 4, 4, 4, 2);
    HTexture output = CreateTestTexture(TEXTURE_TYPE_IMAGE_3D, 2, 2, 2, 1);
    TextureParams params;
    params.m_Format = TEXTURE_FORMAT_R32UI;
    params.m_Width = params.m_Height = params.m_Depth = 4;
    uint32_t base[64] = {};
    params.m_Data = base;
    SetTexture(GetContext(), input, params);
    uint32_t mip[] = { 3, 3, 3, 3, 7, 7, 7, 7 };
    params.m_Data = mip;
    params.m_MipMap = 1;
    params.m_Width = params.m_Height = params.m_Depth = 2;
    SetTexture(GetContext(), input, params);
    params.m_MipMap = 0;
    params.m_Data = base;
    SetTexture(GetContext(), output, params);
    TestProgram compute;
    compute.AddShaderStage(
        "Texture3D<uint> source:register(t0);"
        " RWTexture3D<uint> target:register(u1);"
        " [numthreads(2,2,2)] void main(uint3 p:SV_DispatchThreadID){target[p]=source.Load(int4(p,1))*2;"
        "}", ShaderDesc::SHADER_TYPE_COMPUTE);
    compute.SetRootSignature("DescriptorTable(SRV(t0)), DescriptorTable(UAV(u1))");
    compute.AddBinding("source", 0, 0, ShaderDesc::SHADER_TYPE_UTEXTURE3D, BINDING_TYPE_TEXTURE);
    compute.AddBinding("target", 1, 1, ShaderDesc::SHADER_TYPE_UIMAGE3D, BINDING_TYPE_TEXTURE);
    HProgram program = compute.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, program);
    EnableTexture(GetContext(), 0, 0, input);
    EnableTexture(GetContext(), 1, 0, output);
    EnableProgram(GetContext(), program);
    for (uint32_t frame = 0; frame < 2; ++frame)
    {
        DispatchCompute(GetContext(), 1, 1, 1);
        dmArray<uint8_t> pixels;
        ReadTexture(output, 0, 0, pixels);
        for (uint32_t i = 0; i < 8; ++i)
            ASSERT_EQ(i < 4 ? 6 : 14, ((uint32_t*)pixels.Begin())[i]);
    }
    DeleteProgram(GetContext(), program);
}

// Verifies depth sampling and resized cubemap targets preserve per-face data.
TEST_F(DX12Test, DepthSamplingAndCubemapTargetResize)
{
    HRenderTarget depth = CreateTestRenderTarget(4, 4, BUFFER_TYPE_DEPTH_BIT);
    HRenderTarget color = CreateTestRenderTarget(4, 4, BUFFER_TYPE_COLOR0_BIT, 4);
    DX12RenderTarget* color_rt = GetAssetFromContainer<DX12RenderTarget>(m_Context->m_BaseContext.m_AssetHandleContainer, color);
    ASSERT_EQ(4u, color_rt->m_SampleDesc.Count);
    SetRenderTarget(GetContext(), depth, RenderTargetBindingParams());
    Clear(GetContext(), BUFFER_TYPE_DEPTH_BIT, 0, 0, 0, 0, 0.25f, 0);
    SetRenderTarget(GetContext(), color, RenderTargetBindingParams());
    TestProgram draw;
    draw.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    draw.AddShaderStage(
        "Texture2D<float> depth:register(t0);"
        " float4 main(float4 p:SV_Position):SV_Target {return float4(depth.Load(int3(p.xy,0)),0,0,1);"
        "}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    draw.SetRootSignature("DescriptorTable(SRV(t0)), RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    draw.AddBinding("depth", 0, 0, ShaderDesc::SHADER_TYPE_TEXTURE2D, BINDING_TYPE_TEXTURE, 1);
    HProgram program = draw.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, program);
    EnableTexture(GetContext(), 0, 0, GetRenderTargetTexture(GetContext(), depth, BUFFER_TYPE_DEPTH_BIT));
    EnableProgram(GetContext(), program);
    SetViewport(GetContext(), 0, 0, 4, 4);
    DisableState(GetContext(), STATE_CULL_FACE);
    DisableState(GetContext(), STATE_DEPTH_TEST);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    uint8_t pixels[64];
    ReadPixels(GetContext(), 0, 0, 4, 4, pixels, sizeof(pixels));
    for (uint32_t i = 0; i < 16; ++i)
        ASSERT_NEAR(64, pixels[i * 4 + 2], 1);
    RenderTargetCreationParams params;
    params.m_TextureType = TEXTURE_TYPE_CUBE_MAP;
    params.m_ColorBufferCreationParams[0].m_Type = TEXTURE_TYPE_CUBE_MAP;
    params.m_ColorBufferCreationParams[0].m_Width = params.m_ColorBufferCreationParams[0].m_Height = 4;
    params.m_ColorBufferParams[0].m_Width = params.m_ColorBufferParams[0].m_Height = 4;
    params.m_ColorBufferParams[0].m_Format = TEXTURE_FORMAT_RGBA;
    HRenderTarget cube = NewRenderTarget(GetContext(), BUFFER_TYPE_COLOR0_BIT, params);
    for (uint32_t size = 4; size <= 8; size += 4)
    {
        if (size == 8)
            SetRenderTargetSize(GetContext(), cube, size, size);
        for (uint32_t face = 0; face < 6; ++face)
        {
            RenderTargetBindingParams binding;
            binding.m_CubeMapFace = (CubeMapFace)face;
            SetRenderTarget(GetContext(), cube, binding);
            Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 20 + face, 0, 0, 255, 1, 0);
        }
        SetRenderTarget(GetContext(), color, RenderTargetBindingParams());
        for (uint32_t face = 0; face < 6; ++face)
        {
            dmArray<uint8_t> bytes;
            ReadTexture(GetRenderTargetTexture(GetContext(), cube, BUFFER_TYPE_COLOR0_BIT), 0, face, bytes);
            for (uint32_t i = 0; i < size * size; ++i)
                ASSERT_EQ(20 + face, bytes[i * 4]);
        }
    }
    DeleteProgram(GetContext(), program);
    DeleteRenderTarget(GetContext(), cube);
    DeleteRenderTarget(GetContext(), color);
    DeleteRenderTarget(GetContext(), depth);
}

// Verifies upload and pipeline reuse workloads complete without validation errors.
TEST_F(DX12Test, UploadAndPipelineBenchmark)
{
    // Opt in after correctness tests. Report CPU submission cost; this is not a GPU throughput measurement.
    if (!getenv("DEFOLD_DX12_BENCHMARK"))
        return;
    HRenderTarget target = CreateTestRenderTarget(4, 4);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    TestProgram shader;
    shader.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    shader.AddShaderStage("float4 main():SV_Target{return float4(1,0,0,1);}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    shader.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    HProgram program = shader.CreateProgram(GetContext());
    EnableProgram(GetContext(), program);
    SetViewport(GetContext(), 0, 0, 4, 4);
    DisableState(GetContext(), STATE_DEPTH_TEST);
    DisableState(GetContext(), STATE_CULL_FACE);
    uint64_t start = dmTime::GetMonotonicTime();
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    uint64_t cold = dmTime::GetMonotonicTime() - start;
    float vertices[16] = {};
    HVertexBuffer buffer = NewVertexBuffer(GetContext(), sizeof(vertices), vertices, BUFFER_USAGE_DYNAMIC_DRAW);
    const uint32_t count = 1000;
    start = dmTime::GetMonotonicTime();
    for (uint32_t i = 0; i < count; ++i)
        SetVertexBufferData(buffer, sizeof(vertices), vertices, BUFFER_USAGE_DYNAMIC_DRAW);
    uint64_t uploads = dmTime::GetMonotonicTime() - start;
    start = dmTime::GetMonotonicTime();
    for (uint32_t i = 0; i < count; ++i)
        Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    uint64_t draws = dmTime::GetMonotonicTime() - start;
    printf("DX12 WARP CPU benchmark: cold draw=%llu us, %u uploads=%llu us, %u cached draws=%llu us\n", (unsigned long long)cold, count, (unsigned long long)uploads, count, (unsigned long long)draws);
    SubmitAndWait();
    DeleteVertexBuffer(buffer);
    DeleteProgram(GetContext(), program);
    DeleteRenderTarget(GetContext(), target);
}

// Verifies repeated draws, dynamic stencil references, program switches and command-list resets preserve pixels and PSO reuse.
TEST_F(DX12Test, CachedDrawStateSurvivesProgramSwitchAndReset)
{
    HRenderTarget target = CreateTestRenderTarget(4, 4);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    SetViewport(GetContext(), 0, 0, 4, 4);
    DisableState(GetContext(), STATE_DEPTH_TEST);
    DisableState(GetContext(), STATE_CULL_FACE);
    TestProgram red, green;
    red.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    green.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    red.AddShaderStage("float4 main():SV_Target{return float4(1,0,0,1);}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    green.AddShaderStage("float4 main():SV_Target{return float4(0,1,0,1);}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    red.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    green.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    HProgram programs[] = { red.CreateProgram(GetContext()), green.CreateProgram(GetContext()) };
    for (uint32_t frame = 0; frame < 2; ++frame)
    {
        for (uint32_t phase = 0; phase < 3; ++phase)
        {
            uint32_t color = phase == 1 ? 1 : 0;
            EnableProgram(GetContext(), programs[color]);
            Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
            uint32_t pipelines = m_Context->m_PipelineCache.Size();
            for (uint32_t reference = 0; reference < 16; ++reference)
            {
                SetStencilFunc(GetContext(), COMPARE_FUNC_ALWAYS, reference, 0xff);
                Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
            }
            ASSERT_EQ(pipelines, m_Context->m_PipelineCache.Size());
            uint8_t pixel[4] = {};
            // ReadPixels flushes and resets the native command list; the next draw must rebind.
            ReadPixels(GetContext(), 1, 1, 1, 1, pixel, sizeof(pixel));
            ASSERT_EQ(color ? 255 : 0, pixel[1]);
            ASSERT_EQ(color ? 0 : 255, pixel[2]);
        }
    }
    SubmitAndWait();
    DisableProgram(GetContext());
    DeleteProgram(GetContext(), programs[0]);
    DeleteProgram(GetContext(), programs[1]);
    DeleteRenderTarget(GetContext(), target);
}

// Verifies pre-frame vertex updates retain their data, order, and destination after deletion.
TEST_F(DX12Test, PendingVertexUploadsOwnDataAndDestination)
{
    m_Context->m_FrameBegun = 0;
    uint32_t data[] = { 1, 2, 3, 4 };
    HVertexBuffer buffer = NewVertexBuffer(GetContext(), sizeof(data), data, BUFFER_USAGE_STREAM_DRAW);
    ID3D12Resource* resource = ((DX12VertexBuffer*)buffer)->m_DeviceBuffer.m_Resource;
    uint32_t replacement = 9;
    SetVertexBufferSubData(buffer, sizeof(uint32_t), sizeof(replacement), &replacement);
    memset(data, 0, sizeof(data));
    replacement = 0;
    ASSERT_EQ(2u, m_Context->m_PendingBufferUploads.Size());
    DeleteVertexBuffer(buffer);
    FlushResourcesToDestroy(GetFrame());
    m_Context->m_FrameBegun = 1;
    FlushPendingBufferUploads(m_Context);
    ASSERT_EQ(0u, m_Context->m_PendingBufferUploads.Size());
    ASSERT_EQ(0u, m_Context->m_PendingBufferData.Size());
    ComPtr<ID3D12Resource> readback;
    RequireHR(m_Context->m_Device->CreateCommittedResource(&CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK),
        D3D12_HEAP_FLAG_NONE, &CD3DX12_RESOURCE_DESC::Buffer(sizeof(data)), D3D12_RESOURCE_STATE_COPY_DEST, 0, IID_PPV_ARGS(&readback)));
    D3D12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::Transition(resource,
        D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER | D3D12_RESOURCE_STATE_INDEX_BUFFER, D3D12_RESOURCE_STATE_COPY_SOURCE);
    m_Context->m_CommandList->ResourceBarrier(1, &barrier);
    m_Context->m_CommandList->CopyResource(readback.Get(), resource);
    SubmitAndWait();
    uint32_t* actual;
    RequireHR(readback->Map(0, 0, (void**)&actual));
    ASSERT_EQ(1u, actual[0]);
    ASSERT_EQ(9u, actual[1]);
    ASSERT_EQ(3u, actual[2]);
    ASSERT_EQ(4u, actual[3]);
    readback->Unmap(0, 0);
}

// Verifies descriptor hits, sampler changes, and frame resets never reuse stale bindings.
TEST_F(DX12Test, DescriptorReuseAndFrameReset)
{
    D3D12_DESCRIPTOR_RANGE ranges[2] = {};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
    D3D12_ROOT_PARAMETER parameters[2] = {};
    for (uint32_t i = 0; i < 2; ++i)
    {
        ranges[i].NumDescriptors = 1;
        parameters[i].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[i].DescriptorTable.NumDescriptorRanges = 1;
        parameters[i].DescriptorTable.pDescriptorRanges = &ranges[i];
    }
    D3D12_ROOT_SIGNATURE_DESC desc = {};
    desc.NumParameters = 2;
    desc.pParameters = parameters;
    ComPtr<ID3DBlob> signature, errors;
    RequireHR(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &errors));
    ComPtr<ID3D12RootSignature> root;
    RequireHR(m_Context->m_Device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(), IID_PPV_ARGS(&root)));
    HTexture texture = CreateTestTexture(TEXTURE_TYPE_2D, 1, 1, 1, 1);
    uint32_t pixel = ~0u;
    TextureParams params;
    params.m_Width = params.m_Height = 1;
    params.m_Format = TEXTURE_FORMAT_RGBA;
    params.m_Data = &pixel;
    params.m_DataSize = sizeof(pixel);
    SetTexture(GetContext(), texture, params);
    DX12ScratchBuffer& scratch = GetFrame().m_ScratchBuffer;
    for (uint32_t frame = 0; frame < 2; ++frame)
    {
        m_Context->m_CommandList->SetComputeRootSignature(root.Get());
        for (uint32_t draw = 0; draw < 20; ++draw)
        {
            ASSERT_TRUE(scratch.Prepare(m_Context, 1, 1));
            scratch.AllocateTexture2D(m_Context, PIPELINE_TYPE_COMPUTE, GetTextureData(texture), 0);
            scratch.AllocateSampler(m_Context, PIPELINE_TYPE_COMPUTE, m_Context->m_TextureSamplers[0], 1);
        }
        ASSERT_EQ(1u, scratch.m_DescriptorPools[0].m_ResourceCursor);
        ASSERT_EQ(1u, scratch.m_DescriptorPools[0].m_SamplerCursor);
        DX12TextureSampler changed = m_Context->m_TextureSamplers[0];
        changed.m_Desc.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        scratch.AllocateSampler(m_Context, PIPELINE_TYPE_COMPUTE, changed, 1);
        ASSERT_EQ(2u, scratch.m_DescriptorPools[0].m_SamplerCursor);
        SubmitAndWait();
        scratch.Reset(m_Context);
    }
}

// Verifies DX12 uploads and reports both Slug texture formats so vector fonts pass the format check.
TEST_F(DX12Test, SlugFontTextureFormats)
{
    SetupSupportedTextureFormats(m_Context);

    const uint16_t curve[] = { 0x3800, 0x3c00, 0xbc00, 0x4000 };
    const uint32_t band = 0x81234567u;
    const struct
    {
        TextureFormat m_Format;
        DXGI_FORMAT   m_DXGIFormat;
        const void*   m_Data;
        uint32_t      m_Size;
    } cases[] = {
        { TEXTURE_FORMAT_RGBA16F, DXGI_FORMAT_R16G16B16A16_FLOAT, curve, sizeof(curve) },
        { TEXTURE_FORMAT_R32UI, DXGI_FORMAT_R32_UINT, &band, sizeof(band) },
    };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(cases); ++i)
    {
        HTexture texture = CreateTestTexture(TEXTURE_TYPE_2D, 1, 1, 1, 1);
        TextureParams params;
        params.m_Width = params.m_Height = params.m_Depth = 1;
        params.m_MinFilter = params.m_MagFilter = TEXTURE_FILTER_NEAREST;
        params.m_Format = cases[i].m_Format;
        params.m_Data = cases[i].m_Data;
        params.m_DataSize = cases[i].m_Size;
        SetTexture(GetContext(), texture, params);

        ID3D12Resource* resource = GetTextureData(texture)->m_Resource;
        ASSERT_NE((ID3D12Resource*) 0, resource);
        ASSERT_EQ(cases[i].m_DXGIFormat, resource->GetDesc().Format);
        dmArray<uint8_t> bytes;
        ReadTexture(texture, 0, 0, bytes);
        ASSERT_EQ(cases[i].m_Size, bytes.Size());
        ASSERT_EQ(0, memcmp(cases[i].m_Data, bytes.Begin(), bytes.Size()));
    }

    ASSERT_TRUE(IsTextureFormatSupported(GetContext(), TEXTURE_FORMAT_RGBA16F));
    ASSERT_TRUE(IsTextureFormatSupported(GetContext(), TEXTURE_FORMAT_R32UI));
}

// Verifies sampler modes and supported format capabilities match DX12 settings.
TEST_F(DX12Test, SamplerModesAndFormatCapabilities)
{
    SetupSupportedTextureFormats(m_Context);
    ASSERT_TRUE(IsTextureFormatSupported(GetContext(), TEXTURE_FORMAT_RGBA32UI));
    ASSERT_TRUE(IsTextureFormatSupported(GetContext(), TEXTURE_FORMAT_RGB_BC1));
    ASSERT_FALSE(IsTextureFormatSupported(GetContext(), TEXTURE_FORMAT_RGBA_ASTC_4X4));
    ASSERT_FALSE(IsExtensionSupported(GetContext(), "invented-extension"));
    int32_t point = CreateTextureSampler(m_Context, TEXTURE_FILTER_NEAREST_MIPMAP_LINEAR, TEXTURE_FILTER_NEAREST, TEXTURE_WRAP_REPEAT, TEXTURE_WRAP_REPEAT, TEXTURE_WRAP_REPEAT, 4, 1);
    ASSERT_EQ(D3D12_FILTER_MIN_MAG_POINT_MIP_LINEAR, m_Context->m_TextureSamplers[point].m_Desc.Filter);
    int32_t linear = CreateTextureSampler(m_Context, TEXTURE_FILTER_NEAREST_MIPMAP_LINEAR, TEXTURE_FILTER_LINEAR, TEXTURE_WRAP_REPEAT, TEXTURE_WRAP_REPEAT, TEXTURE_WRAP_REPEAT, 4, 1);
    ASSERT_EQ(D3D12_FILTER_MIN_POINT_MAG_MIP_LINEAR, m_Context->m_TextureSamplers[linear].m_Desc.Filter);
    int32_t aniso = CreateTextureSampler(m_Context, TEXTURE_FILTER_LINEAR_MIPMAP_LINEAR, TEXTURE_FILTER_LINEAR, TEXTURE_WRAP_REPEAT, TEXTURE_WRAP_REPEAT, TEXTURE_WRAP_REPEAT, 4, 8);
    ASSERT_EQ(D3D12_FILTER_ANISOTROPIC, m_Context->m_TextureSamplers[aniso].m_Desc.Filter);
}

// Each synchronous read must wait for its own clear and leave a new value reserved for Flip.
TEST_F(DX12Test, ReadbackAdvancesFrameFence)
{
    HRenderTarget target = CreateTestRenderTarget(1, 1);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    for (uint32_t i = 1; i <= 2; ++i)
    {
        Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, (uint8_t)i, 0, 0, 255, 1.0f, 0);
        uint8_t pixel[4] = {};
        const HTexture texture = GetRenderTargetTexture(GetContext(), target, BUFFER_TYPE_COLOR0_BIT);
        ASSERT_EQ(RESULT_OK, dmGraphics::ReadTexture(GetContext(), texture, ReadbackParams(), pixel, sizeof(pixel)));
        ASSERT_EQ(i, pixel[0]);
        ASSERT_EQ((uint64_t)i, GetFrame().m_Fence->GetCompletedValue());
        ASSERT_EQ((uint64_t)i + 1, GetFrame().m_FenceValue);
    }

    DeleteRenderTarget(GetContext(), target);
}

// Verifies the public readback contract on 2D, multisample and cube targets.
TEST_F(DX12Test, ReadPixelsTargetContract)
{
    // Match the production capabilities used to select the shared readback cases.
    SetupSupportedTextureFormats(m_Context);
    SetContextFeatureSupported(GetContext(), CONTEXT_FEATURE_TEXTURE_ARRAY);
    SetContextFeatureSupported(GetContext(), CONTEXT_FEATURE_3D_TEXTURES);
    SetContextFeatureSupported(GetContext(), CONTEXT_FEATURE_MULTI_TARGET_RENDERING);
    GetContext()->m_Limits.m_MaxColorAttachments = MAX_BUFFER_COLOR_ATTACHMENTS;
    HRenderTarget window = BindTestBackbuffer(16, 8);
    const TextureInfo info = GetTextureInfo(GetContext(), DM_TEXTURE_BACKBUFFER);
    ASSERT_EQ(16u, info.m_Width);
    ASSERT_EQ(8u, info.m_Height);
    ASSERT_TRUE(CheckReadPixelsTargets(GetContext(), DM_RENDER_TARGET_BACKBUFFER, 0, 0));
    ASSERT_EQ(window, m_Context->m_CurrentRenderTarget);
    SubmitAndWait();
    m_Context->m_RtvDescriptorHeap = 0;
    DeleteRenderTarget(GetContext(), window);
}

// Verifies packed mat2/mat3/mat4 columns reach the shader intact, guarding against 16-byte mat3 column spacing.
TEST_F(DX12Test, PackedMatrixVertexInputs)
{
    HRenderTarget target = CreateTestRenderTarget(4, 4);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    SetViewport(GetContext(), 0, 0, 4, 4);
    DisableState(GetContext(), STATE_CULL_FACE);
    DisableState(GetContext(), STATE_DEPTH_TEST);

    const ShaderDesc::ShaderDataType types[] = {
        ShaderDesc::SHADER_TYPE_MAT2,
        ShaderDesc::SHADER_TYPE_MAT3,
        ShaderDesc::SHADER_TYPE_MAT4,
    };

    const char* fragment_source =
        "float4 main(float4 position : SV_Position, float valid : TEXCOORD0) : SV_Target\n"
        "{\n"
        "    return float4(0, valid, 0, 1);\n"
        "}\n";

    for (uint32_t n = 2; n <= 4; ++n)
    {
        char source[4096] =
            "struct Input\n"
            "{\n"
            "    float4 position : TEXCOORD0;\n"
            "    float2 uv : TEXCOORD1;\n";

        char part[256];
        for (uint32_t column = 0; column < n; ++column)
        {
            dmSnPrintf(part, sizeof(part), "    float%u column%u : TEXCOORD2_%u;\n", n, column, column);
            dmStrlCat(source, part, sizeof(source));
        }

        dmStrlCat(source,
            "};\n"
            "\n"
            "struct Output\n"
            "{\n"
            "    float4 position : SV_Position;\n"
            "    float valid : TEXCOORD0;\n"
            "};\n"
            "\n"
            "Output main(Input input)\n"
            "{\n"
            "    Output output;\n"
            "    output.position = input.position;\n"
            "    output.valid = all(input.uv == float2(0.25, 0.75));\n",
            sizeof(source));

        for (uint32_t column = 0; column < n; ++column)
        {
            for (uint32_t row = 0; row < n; ++row)
            {
                dmSnPrintf(part, sizeof(part), "    output.valid *= (input.column%u[%u] == %u.0);\n", column, row, column * n + row + 1);
                dmStrlCat(source, part, sizeof(source));
            }
        }

        dmStrlCat(source,
            "\n"
            "    return output;\n"
            "}\n",
            sizeof(source));

        TestProgram shader;
        shader.AddShaderStage(source, ShaderDesc::SHADER_TYPE_VERTEX);
        shader.AddShaderStage(fragment_source, ShaderDesc::SHADER_TYPE_FRAGMENT);
        shader.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");

        AddShaderResource(&shader.m_Desc, "position", ShaderDesc::SHADER_TYPE_VEC4, 0, 0, BINDING_TYPE_INPUT, SHADER_STAGE_FLAG_VERTEX);
        AddShaderResource(&shader.m_Desc, "texcoord0", ShaderDesc::SHADER_TYPE_VEC2, 1, 0, BINDING_TYPE_INPUT, SHADER_STAGE_FLAG_VERTEX);
        AddShaderResource(&shader.m_Desc, "texture_transform_2d", types[n - 2], 2, 0, BINDING_TYPE_INPUT, SHADER_STAGE_FLAG_VERTEX);

        HProgram program = shader.CreateProgram(GetContext());
        ASSERT_NE((HProgram)0, program);

        const uint32_t components = 6 + n * n;
        float vertices[3 * (6 + 16)] = {};
        const float positions[3][4] = {
            {-1, -1, 0.5f, 1},
            {-1,  3, 0.5f, 1},
            { 3, -1, 0.5f, 1},
        };

        for (uint32_t vertex = 0; vertex < 3; ++vertex)
        {
            float* data = vertices + vertex * components;
            memcpy(data, positions[vertex], sizeof(positions[vertex]));
            data[4] = 0.25f;
            data[5] = 0.75f;

            for (uint32_t component = 0; component < n * n; ++component)
            {
                data[6 + component] = (float)(component + 1);
            }
        }

        HVertexBuffer buffer = NewVertexBuffer(GetContext(), 3 * components * sizeof(float), vertices, BUFFER_USAGE_STATIC_DRAW);

        HVertexStreamDeclaration streams = NewVertexStreamDeclaration(GetContext());
        AddVertexStream(streams, "position", 4, TYPE_FLOAT, false);
        AddVertexStream(streams, "texcoord0", 2, TYPE_FLOAT, false);
        AddVertexStream(streams, "texture_transform_2d", n * n, TYPE_FLOAT, false);
        HVertexDeclaration declaration = NewVertexDeclaration(GetContext(), streams);

        EnableProgram(GetContext(), program);
        EnableVertexBuffer(GetContext(), buffer, 0);
        EnableVertexDeclaration(GetContext(), declaration, 0, 0, program);
        Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 0, 0, 0, 0, 1, 0);
        Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);

        uint8_t pixels[4 * 4 * 4] = {};
        ReadPixels(GetContext(), 0, 0, 4, 4, pixels, sizeof(pixels));

        for (uint32_t pixel = 0; pixel < 16; ++pixel)
        {
            ASSERT_EQ(255, pixels[pixel * 4 + 1]);
        }

        SubmitAndWait();
        DisableVertexDeclaration(GetContext(), declaration);
        DisableVertexBuffer(GetContext(), buffer);
        DeleteVertexDeclaration(declaration);
        DeleteVertexStreamDeclaration(streams);
        DeleteVertexBuffer(buffer);
        DeleteProgram(GetContext(), program);
    }

    DeleteRenderTarget(GetContext(), target);
}

// Verifies asynchronous snapshots preserve copied bytes and can be deleted before submission.
TEST_F(DX12Test, StorageBufferReadbackSnapshots)
{
    uint32_t       values[] = { 1, 2, 3, 4 };
    HStorageBuffer source = NewStorageBuffer(GetContext(), sizeof(values), values, BUFFER_USAGE_DYNAMIC_DRAW);
    ASSERT_NE((HStorageBuffer)0, source);
    HAsyncBufferReadback first = RequestStorageBufferReadback(GetContext(), source, 4, 8);
    HAsyncBufferReadback cancelled = RequestStorageBufferReadback(GetContext(), source, 0, 4);
    ASSERT_NE((HAsyncBufferReadback)0, first);
    ASSERT_NE((HAsyncBufferReadback)0, cancelled);
    uint32_t result[2] = {};
    ASSERT_EQ(BUFFER_READBACK_PENDING, PollStorageBufferReadback(first, result));
    DeleteStorageBufferReadback(cancelled);
    uint32_t updated[] = { 9, 10 };
    SetStorageBufferSubData(GetContext(), source, 4, sizeof(updated), updated);
    SubmitAndWait();
    ASSERT_EQ(BUFFER_READBACK_READY, PollStorageBufferReadback(first, result));
    ASSERT_EQ(2u, result[0]);
    ASSERT_EQ(3u, result[1]);
    DeleteStorageBufferReadback(first);
    HAsyncBufferReadback second = RequestStorageBufferReadback(GetContext(), source, 4, 8);
    ASSERT_NE((HAsyncBufferReadback)0, second);
    ASSERT_EQ(BUFFER_READBACK_PENDING, PollStorageBufferReadback(second, result));
    SubmitAndWait();
    ASSERT_EQ(BUFFER_READBACK_READY, PollStorageBufferReadback(second, result));
    ASSERT_EQ(9u, result[0]);
    ASSERT_EQ(10u, result[1]);
    DeleteStorageBufferReadback(second);
    DeleteStorageBuffer(GetContext(), source);
}

// A texture read submits earlier buffer copies. Later copies must wait for the next submission.
TEST_F(DX12Test, TextureReadbackBetweenBufferCopies)
{
    HRenderTarget target = CreateTestRenderTarget(1, 1);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 31, 0, 0, 255, 1.0f, 0);
    uint32_t values[] = { 7, 11 };
    HStorageBuffer source = NewStorageBuffer(GetContext(), sizeof(values), values, BUFFER_USAGE_DYNAMIC_DRAW);
    ASSERT_NE((HStorageBuffer)0, source);
    HAsyncBufferReadback first = RequestStorageBufferReadback(GetContext(), source, 0, sizeof(uint32_t));
    ASSERT_NE((HAsyncBufferReadback)0, first);
    uint32_t result = 0;
    ASSERT_EQ(BUFFER_READBACK_PENDING, PollStorageBufferReadback(first, &result));

    uint8_t pixel[4] = {};
    HTexture color = GetRenderTargetTexture(GetContext(), target, BUFFER_TYPE_COLOR0_BIT);
    ASSERT_EQ(RESULT_OK, dmGraphics::ReadTexture(GetContext(), color, ReadbackParams(), pixel, sizeof(pixel)));
    ASSERT_EQ(31, pixel[0]);
    ASSERT_EQ(BUFFER_READBACK_READY, PollStorageBufferReadback(first, &result));
    ASSERT_EQ(7u, result);
    DeleteStorageBufferReadback(first);

    HAsyncBufferReadback second = RequestStorageBufferReadback(GetContext(), source, sizeof(uint32_t), sizeof(uint32_t));
    ASSERT_NE((HAsyncBufferReadback)0, second);
    ASSERT_EQ(BUFFER_READBACK_PENDING, PollStorageBufferReadback(second, &result));
    SubmitAndWait();
    ASSERT_EQ(BUFFER_READBACK_READY, PollStorageBufferReadback(second, &result));
    ASSERT_EQ(11u, result);
    DeleteStorageBufferReadback(second);
    DeleteStorageBuffer(GetContext(), source);
    DeleteRenderTarget(GetContext(), target);
}

// Verifies compute-generated draws, zero instances, indexed offsets and rebinding the direct index buffer.
TEST_F(DX12Test, ComputeToIndirectInstancedDraw)
{
    ASSERT_TRUE(IsContextFeatureSupported(GetContext(), CONTEXT_FEATURE_INDIRECT_DRAW));
    ASSERT_NE((ID3D12CommandSignature*)0, m_Context->m_DrawIndexedSignature);
    TestProgram compute;
    compute.AddShaderStage(
        "RWByteAddressBuffer arguments:register(u0);"
        "RWByteAddressBuffer instances:register(u1);"
        "[numthreads(1,1,1)] void main(){"
        "arguments.Store4(16,uint4(3,arguments.Load(0),3,0xfffffffd));"
        "arguments.Store(32,1);"
        "instances.Store4(0,asuint(float4(100,0,0,0)));"
        "instances.Store4(16,asuint(float4(-0.5,0.25,0,0)));"
        "instances.Store4(32,asuint(float4(0.5,0.75,0,0)));"
        "}",
        ShaderDesc::SHADER_TYPE_COMPUTE);
    compute.SetRootSignature("DescriptorTable(UAV(u0)), DescriptorTable(UAV(u1))");
    compute.AddBinding("arguments", 0, 0, ShaderDesc::SHADER_TYPE_UINT, BINDING_TYPE_STORAGE_BUFFER);
    compute.AddBinding("instances", 1, 1, ShaderDesc::SHADER_TYPE_UINT, BINDING_TYPE_STORAGE_BUFFER);
    for (uint32_t i = 0; i < 2; ++i)
    {
        compute.m_Desc.m_Reflection.m_StorageBuffers.m_Data[i].m_ResourceAccessFlags = SHADER_RESOURCE_ACCESS_READ | SHADER_RESOURCE_ACCESS_WRITE;
    }

    HProgram compute_program = compute.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, compute_program);

    TestProgram draw;
    draw.AddShaderStage(
        "struct Output { float4 position : SV_Position; float green : TEXCOORD0; };\n"
        "Output main(float2 position : TEXCOORD0, float4 instance : TEXCOORD1) {\n"
        "    Output output;\n"
        "    output.position = float4(position + float2(instance.x, 0), 0.5, 1);\n"
        "    output.green = instance.y;\n"
        "    return output;\n"
        "}",
        ShaderDesc::SHADER_TYPE_VERTEX);
    draw.AddShaderStage(
        "float4 main(float4 p:SV_Position,float green:TEXCOORD0):SV_Target{return float4(0,green,0,1);}",
        ShaderDesc::SHADER_TYPE_FRAGMENT);
    draw.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    AddShaderResource(&draw.m_Desc, "position", ShaderDesc::SHADER_TYPE_VEC2, 0, 0, BINDING_TYPE_INPUT, SHADER_STAGE_FLAG_VERTEX);
    AddShaderResource(&draw.m_Desc, "instance", ShaderDesc::SHADER_TYPE_VEC4, 1, 0, BINDING_TYPE_INPUT, SHADER_STAGE_FLAG_VERTEX);
    HProgram draw_program = draw.CreateProgram(GetContext());
    ASSERT_NE((HProgram)0, draw_program);

    HRenderTarget target = CreateTestRenderTarget(8, 4);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    SetViewport(GetContext(), 0, 0, 8, 4);
    DisableState(GetContext(), STATE_CULL_FACE);
    DisableState(GetContext(), STATE_DEPTH_TEST);
    HStorageBuffer arguments = NewStorageBuffer(GetContext(), 36, 0, BUFFER_USAGE_DYNAMIC_DRAW);
    HStorageBuffer instances = NewStorageBuffer(GetContext(), 48, 0, BUFFER_USAGE_DYNAMIC_DRAW);
    ASSERT_NE((HStorageBuffer)0, arguments);
    ASSERT_NE((HStorageBuffer)0, instances);

    // BaseVertexLocation offsets vertex fetches, while SV_VertexID would still be 3, 4, 5.
    const float positions[] = { -0.4f, -0.8f, -0.4f, 0.8f, 0.4f, 0.0f };
    HVertexBuffer position_buffer = NewVertexBuffer(GetContext(), sizeof(positions), positions, BUFFER_USAGE_STATIC_DRAW);
    HVertexStreamDeclaration position_streams = NewVertexStreamDeclaration(GetContext());
    AddVertexStream(position_streams, "position", 2, TYPE_FLOAT, false);
    HVertexDeclaration position_decl = NewVertexDeclaration(GetContext(), position_streams);
    DeleteVertexStreamDeclaration(position_streams);

    HVertexBuffer instance_buffer = GetStorageBufferVertexView(GetContext(), instances);
    ASSERT_NE((HVertexBuffer)0, instance_buffer);
    HVertexStreamDeclaration instance_streams = NewVertexStreamDeclaration(GetContext(), VERTEX_STEP_FUNCTION_INSTANCE);
    AddVertexStream(instance_streams, "instance", 4, TYPE_FLOAT, false);
    HVertexDeclaration instance_decl = NewVertexDeclaration(GetContext(), instance_streams);
    DeleteVertexStreamDeclaration(instance_streams);

    uint16_t direct_indices[] = { 0, 1, 2 };
    HIndexBuffer direct = NewIndexBuffer(GetContext(), sizeof(direct_indices), direct_indices, BUFFER_USAGE_STATIC_DRAW);
    const uint32_t     counts[] = { 2, 0, 1, 0 };
    const Type         types[] = { TYPE_UNSIGNED_SHORT, TYPE_UNSIGNED_INT };
    for (uint32_t t = 0; t < DM_ARRAY_SIZE(types); ++t)
    {
        uint16_t     indices16[] = { 0, 0, 0, 3, 4, 5 };
        uint32_t     indices32[] = { 0, 0, 0, 3, 4, 5 };
        HIndexBuffer indices = NewIndexBuffer(GetContext(), t == 0 ? sizeof(indices16) : sizeof(indices32), t == 0 ? (const void*)indices16 : (const void*)indices32, BUFFER_USAGE_STATIC_DRAW);
        for (uint32_t c = 0; c < DM_ARRAY_SIZE(counts); ++c)
        {
            SetStorageBufferSubData(GetContext(), arguments, 0, sizeof(uint32_t), &counts[c]);
            EnableProgram(GetContext(), compute_program);
            EnableStorageBuffer(GetContext(), arguments, 0, 0);
            EnableStorageBuffer(GetContext(), instances, 0, 1);
            DispatchCompute(GetContext(), 1, 1, 1);
            DisableStorageBuffer(GetContext(), arguments);
            DisableStorageBuffer(GetContext(), instances);

            EnableProgram(GetContext(), draw_program);
            EnableVertexBuffer(GetContext(), position_buffer, 0);
            EnableVertexBuffer(GetContext(), instance_buffer, 1);
            EnableVertexDeclaration(GetContext(), position_decl, 0, 0, draw_program);
            EnableVertexDeclaration(GetContext(), instance_decl, 1, 0, draw_program);
            // Bind A, draw indirectly with B, then rebind A. B starts with a degenerate triangle.
            DrawElements(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, TYPE_UNSIGNED_SHORT, direct, 2);
            Clear(GetContext(), BUFFER_TYPE_COLOR0_BIT, 0, 0, 0, 0, 1, 0);
            DrawElementsIndirect(GetContext(), PRIMITIVE_TRIANGLES, types[t], indices, arguments, 16);
            bool rebind = c == DM_ARRAY_SIZE(counts) - 1;
            if (rebind)
            {
                DrawElements(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, TYPE_UNSIGNED_SHORT, direct, 2);
            }

            uint8_t pixels[8 * 4 * 4] = {};
            ReadPixels(GetContext(), 0, 0, 8, 4, pixels, sizeof(pixels));
            ASSERT_NEAR((counts[c] || rebind) ? 64 : 0, pixels[(1 * 8 + 1) * 4 + 1], 1);
            ASSERT_NEAR(counts[c] > 1 ? 191 : 0, pixels[(1 * 8 + 5) * 4 + 1], 1);
            SubmitAndWait();
        }

        DeleteIndexBuffer(indices);
    }

    DeleteIndexBuffer(direct);
    DisableVertexDeclaration(GetContext(), position_decl);
    DisableVertexDeclaration(GetContext(), instance_decl);
    DisableVertexBuffer(GetContext(), position_buffer);
    DisableVertexBuffer(GetContext(), instance_buffer);
    DeleteVertexDeclaration(position_decl);
    DeleteVertexDeclaration(instance_decl);
    DeleteVertexBuffer(position_buffer);
    DeleteStorageBuffer(GetContext(), instances);
    DeleteStorageBuffer(GetContext(), arguments);
    DeleteProgram(GetContext(), draw_program);
    DeleteProgram(GetContext(), compute_program);
    DeleteRenderTarget(GetContext(), target);
}

// Verifies original handles unbind every matching copy without clearing a replacement binding.
TEST_F(DX12Test, DisableCopiedVertexDeclarations)
{
    TestProgram shader;
    shader.AddShaderStage(FULLSCREEN_VS, ShaderDesc::SHADER_TYPE_VERTEX);
    shader.AddShaderStage("float4 main():SV_Target {return float4(0,1,0,1);}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    shader.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    HProgram program = shader.CreateProgram(GetContext());
    HVertexStreamDeclaration streams = NewVertexStreamDeclaration(GetContext());
    AddVertexStream(streams, "bar_value", 4, TYPE_FLOAT, false);
    HVertexDeclaration a = NewVertexDeclaration(GetContext(), streams);
    HVertexDeclaration b = NewVertexDeclaration(GetContext(), streams);

    EnableVertexDeclaration(GetContext(), a, 0, 16, program);
    EnableVertexDeclaration(GetContext(), a, 1, 32, program);
    EnableVertexDeclaration(GetContext(), b, 0, 48, program);
    DisableVertexDeclaration(GetContext(), a);
    ASSERT_EQ((VertexDeclaration*)0, m_Context->m_CurrentVertexDeclaration[1]);
    ASSERT_EQ(0u, m_Context->m_CurrentVertexBufferOffset[1]);
    ASSERT_NE((VertexDeclaration*)0, m_Context->m_CurrentVertexDeclaration[0]);
    ASSERT_EQ(48u, m_Context->m_CurrentVertexBufferOffset[0]);

    EnableVertexDeclaration(GetContext(), b, 1, 32, program);
    DisableVertexDeclaration(GetContext(), b);
    for (uint32_t i = 0; i < 2; ++i)
    {
        ASSERT_EQ((VertexDeclaration*)0, m_Context->m_CurrentVertexDeclaration[i]);
        ASSERT_EQ((HVertexDeclaration)0, m_Context->m_EnabledVertexDeclarations[i]);
        ASSERT_EQ(0u, m_Context->m_CurrentVertexBufferOffset[i]);
    }
    DeleteVertexDeclaration(a);
    DeleteVertexDeclaration(b);
    DeleteVertexStreamDeclaration(streams);
    DeleteProgram(GetContext(), program);
}

// Drawing float and normalized-byte colors with the same shader and stride must select the matching input layout.
TEST_F(DX12Test, SwitchVertexColorFormat)
{
    HContext context = GetContext();
    HRenderTarget target = CreateTestRenderTarget(12, 4);
    SetRenderTarget(context, target, RenderTargetBindingParams());
    DisableState(context, STATE_CULL_FACE);
    DisableState(context, STATE_DEPTH_TEST);

    TestProgram shader;
    shader.AddShaderStage(
        "struct Output { float4 position : SV_Position; float4 color : TEXCOORD0; };\n"
        "Output main(uint id : SV_VertexID, float4 color : TEXCOORD0) {\n"
        "    float2 positions[3] = { float2(-1,-1), float2(-1,3), float2(3,-1) };\n"
        "    Output output;\n"
        "    output.position = float4(positions[id], 0.5, 1);\n"
        "    output.color = color;\n"
        "    return output;\n"
        "}", ShaderDesc::SHADER_TYPE_VERTEX);
    shader.AddShaderStage("float4 main(float4 position : SV_Position, float4 color : TEXCOORD0) : SV_Target { return color; }", ShaderDesc::SHADER_TYPE_FRAGMENT);
    shader.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    AddShaderResource(&shader.m_Desc, "color", ShaderDesc::SHADER_TYPE_VEC4, 0, 0, BINDING_TYPE_INPUT, SHADER_STAGE_FLAG_VERTEX);
    HProgram program = shader.CreateProgram(context);
    EnableProgram(context, program);

    const float green[] = { 0, 1, 0, 1 };
    uint8_t vertices[6][sizeof(green)] = {};
    for (uint32_t i = 0; i < 3; ++i)
    {
        memcpy(vertices[i], green, sizeof(green));
        vertices[i + 3][1] = 255;
        vertices[i + 3][3] = 255;
    }

    HVertexBuffer buffer = NewVertexBuffer(context, sizeof(vertices), vertices, BUFFER_USAGE_STATIC_DRAW);
    EnableVertexBuffer(context, buffer, 0);
    HVertexDeclaration declarations[2];
    for (uint32_t i = 0; i < 2; ++i)
    {
        HVertexStreamDeclaration streams = NewVertexStreamDeclaration(context);
        AddVertexStream(streams, "color", 4, i == 0 ? TYPE_FLOAT : TYPE_UNSIGNED_BYTE, i == 1);
        declarations[i] = NewVertexDeclaration(context, streams, sizeof(green));
        DeleteVertexStreamDeclaration(streams);
    }

    for (uint32_t i = 0; i < 3; ++i)
    {
        uint32_t layout = i % 2;
        EnableVertexDeclaration(context, declarations[layout], 0, layout * 3 * sizeof(green), program);
        SetViewport(context, i * 4, 0, 4, 4);
        Draw(context, PRIMITIVE_TRIANGLES, 0, 3, 1);
        DisableVertexDeclaration(context, declarations[layout]);
    }

    uint8_t pixels[12 * 4] = {};
    ReadPixels(context, 0, 1, 12, 1, pixels, sizeof(pixels));
    for (uint32_t i = 0; i < 3; ++i)
    {
        const uint8_t* pixel = &pixels[(i * 4 + 1) * 4];
        ASSERT_EQ(0, pixel[0]);
        ASSERT_EQ(255, pixel[1]);
        ASSERT_EQ(0, pixel[2]);
    }

    SubmitAndWait();
    DisableVertexBuffer(context, buffer);
    DeleteVertexBuffer(buffer);
    DeleteVertexDeclaration(declarations[0]);
    DeleteVertexDeclaration(declarations[1]);
    DeleteProgram(context, program);
    DeleteRenderTarget(context, target);
}

// Verifies a fresh per-vertex pipeline after an instanced draw does not inherit duplicate bar_value inputs (#13609).
TEST_F(DX12Test, InstancedThenPerVertexDeclaration)
{
    HRenderTarget target = CreateTestRenderTarget(4, 4);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    SetViewport(GetContext(), 0, 0, 4, 4);
    DisableState(GetContext(), STATE_CULL_FACE);
    DisableState(GetContext(), STATE_DEPTH_TEST);
    TestProgram shader;
    shader.AddShaderStage(
        "struct Output {float4 position:SV_Position; float4 value:TEXCOORD0;};"
        "Output main(float4 position:TEXCOORD1, float4 value:TEXCOORD0) {"

        "Output o; o.position=position; o.value=value; return o;}", ShaderDesc::SHADER_TYPE_VERTEX);
    shader.AddShaderStage("float4 main(float4 position:SV_Position, float4 value:TEXCOORD0):SV_Target {return value;}", ShaderDesc::SHADER_TYPE_FRAGMENT);
    shader.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");
    AddShaderResource(&shader.m_Desc, "bar_value", ShaderDesc::SHADER_TYPE_VEC4, 0, 0, BINDING_TYPE_INPUT, SHADER_STAGE_FLAG_VERTEX);
    AddShaderResource(&shader.m_Desc, "position", ShaderDesc::SHADER_TYPE_VEC4, 1, 0, BINDING_TYPE_INPUT, SHADER_STAGE_FLAG_VERTEX);
    HProgram program = shader.CreateProgram(GetContext());
    EnableProgram(GetContext(), program);
    float data[] = {0,1,0,1, -1,-1,0.5f,1, 0,1,0,1, -1,3,0.5f,1, 0,1,0,1, 3,-1,0.5f,1};
    HVertexBuffer buffer = NewVertexBuffer(GetContext(), sizeof(data), data, BUFFER_USAGE_STATIC_DRAW);
    HVertexStreamDeclaration instance_streams = NewVertexStreamDeclaration(GetContext(), VERTEX_STEP_FUNCTION_INSTANCE);
    AddVertexStream(instance_streams, "bar_value", 4, TYPE_FLOAT, false);
    HVertexDeclaration instance = NewVertexDeclaration(GetContext(), instance_streams);
    DeleteVertexStreamDeclaration(instance_streams);
    HVertexStreamDeclaration streams = NewVertexStreamDeclaration(GetContext());
    AddVertexStream(streams, "bar_value", 4, TYPE_FLOAT, false);
    AddVertexStream(streams, "position", 4, TYPE_FLOAT, false);
    HVertexDeclaration vertex = NewVertexDeclaration(GetContext(), streams);
    HVertexStreamDeclaration position_streams = NewVertexStreamDeclaration(GetContext());
    AddVertexStream(position_streams, "position", 4, TYPE_FLOAT, false);
    HVertexDeclaration position = NewVertexDeclaration(GetContext(), position_streams, 32);
    EnableVertexBuffer(GetContext(), buffer, 0);
    EnableVertexBuffer(GetContext(), buffer, 1);
    EnableVertexDeclaration(GetContext(), position, 0, 16, program);
    EnableVertexDeclaration(GetContext(), instance, 1, 0, program);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    DisableVertexBuffer(GetContext(), buffer);
    DisableVertexDeclaration(GetContext(), position);
    DisableVertexDeclaration(GetContext(), instance);
    EnableVertexBuffer(GetContext(), buffer, 0);
    EnableVertexDeclaration(GetContext(), vertex, 0, 0, program);
    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);
    uint8_t pixel[4] = {};
    ReadPixels(GetContext(), 1, 1, 1, 1, pixel, sizeof(pixel));
    ASSERT_EQ(255, pixel[1]);
    SubmitAndWait();
    DisableVertexBuffer(GetContext(), buffer);
    DisableVertexDeclaration(GetContext(), vertex);
    DeleteVertexBuffer(buffer);
    DeleteVertexDeclaration(position);
    DeleteVertexDeclaration(instance);
    DeleteVertexDeclaration(vertex);
    DeleteVertexStreamDeclaration(position_streams);
    DeleteVertexStreamDeclaration(streams);
    DeleteProgram(GetContext(), program);
    DeleteRenderTarget(GetContext(), target);
}

// Verifies instance color overrides mesh color without duplicate DX12 input semantics.
TEST_F(DX12Test, InstanceAttributeOverridesMeshAttribute)
{
    HRenderTarget target = CreateTestRenderTarget(4, 4);
    SetRenderTarget(GetContext(), target, RenderTargetBindingParams());
    SetViewport(GetContext(), 0, 0, 4, 4);
    DisableState(GetContext(), STATE_CULL_FACE);
    DisableState(GetContext(), STATE_DEPTH_TEST);

    const char* vertex_shader =
        "struct Output\n"
        "{\n"
        "    float4 position : SV_Position;\n"
        "    float4 value : TEXCOORD0;\n"
        "};\n"
        "\n"
        "Output main(float4 position : TEXCOORD1, float4 value : TEXCOORD0)\n"
        "{\n"
        "    Output output;\n"
        "    output.position = position;\n"
        "    output.value = value;\n"
        "    return output;\n"
        "}\n";

    const char* fragment_shader =
        "float4 main(float4 position : SV_Position, float4 value : TEXCOORD0) : SV_Target\n"
        "{\n"
        "    return value;\n"
        "}\n";

    TestProgram shader;
    shader.AddShaderStage(vertex_shader, ShaderDesc::SHADER_TYPE_VERTEX);
    shader.AddShaderStage(fragment_shader, ShaderDesc::SHADER_TYPE_FRAGMENT);
    shader.SetRootSignature("RootFlags(ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT)");

    AddShaderResource(
        &shader.m_Desc, "bar_value", ShaderDesc::SHADER_TYPE_VEC4,
        0, 0, BINDING_TYPE_INPUT, SHADER_STAGE_FLAG_VERTEX);
    AddShaderResource(
        &shader.m_Desc, "position", ShaderDesc::SHADER_TYPE_VEC4,
        1, 0, BINDING_TYPE_INPUT, SHADER_STAGE_FLAG_VERTEX);

    HProgram program = shader.CreateProgram(GetContext());
    EnableProgram(GetContext(), program);

    // Each mesh vertex has a red color followed by its position.
    float data[] = {
        1, 0, 0, 1,    -1, -1, 0.5f, 1,
        1, 0, 0, 1,    -1,  3, 0.5f, 1,
        1, 0, 0, 1,     3, -1, 0.5f, 1,
    };
    float instance_data[] = {0, 1, 0, 1};

    HVertexBuffer instance_buffer = NewVertexBuffer(
        GetContext(), sizeof(instance_data), instance_data, BUFFER_USAGE_STATIC_DRAW);
    HVertexBuffer buffer = NewVertexBuffer(
        GetContext(), sizeof(data), data, BUFFER_USAGE_STATIC_DRAW);

    HVertexStreamDeclaration instance_streams = NewVertexStreamDeclaration(GetContext(), VERTEX_STEP_FUNCTION_INSTANCE);
    AddVertexStream(instance_streams, "bar_value", 4, TYPE_FLOAT, false);
    HVertexDeclaration instance = NewVertexDeclaration(GetContext(), instance_streams);
    DeleteVertexStreamDeclaration(instance_streams);

    HVertexStreamDeclaration streams = NewVertexStreamDeclaration(GetContext());
    AddVertexStream(streams, "bar_value", 4, TYPE_FLOAT, false);
    AddVertexStream(streams, "position", 4, TYPE_FLOAT, false);
    HVertexDeclaration vertex = NewVertexDeclaration(GetContext(), streams);

    EnableVertexBuffer(GetContext(), buffer, 0);
    EnableVertexBuffer(GetContext(), instance_buffer, 1);
    EnableVertexDeclaration(GetContext(), vertex, 0, 0, program);
    EnableVertexDeclaration(GetContext(), instance, 1, 0, program);

    Draw(GetContext(), PRIMITIVE_TRIANGLES, 0, 3, 1);

    // The green instance color must override the red mesh color.
    uint8_t instance_pixel[4] = {};
    ReadPixels(GetContext(), 1, 1, 1, 1, instance_pixel, sizeof(instance_pixel));
    ASSERT_EQ(0, instance_pixel[0]);
    ASSERT_EQ(255, instance_pixel[1]);

    DisableVertexBuffer(GetContext(), instance_buffer);
    DisableVertexBuffer(GetContext(), buffer);
    DisableVertexDeclaration(GetContext(), vertex);
    DisableVertexDeclaration(GetContext(), instance);
    SubmitAndWait();

    DeleteVertexBuffer(instance_buffer);
    DeleteVertexBuffer(buffer);
    DeleteVertexDeclaration(instance);
    DeleteVertexDeclaration(vertex);
    DeleteVertexStreamDeclaration(streams);
    DeleteProgram(GetContext(), program);
    DeleteRenderTarget(GetContext(), target);
}

int main(int argc, char** argv)
{
    GraphicsAdapterDX12();
    // The fixture supplies WARP; do not require a hardware adapter or a window.
    GetRegisteredAdapter(0)->m_IsSupportedCb = IsTestAdapterSupported;
    if (InstallAdapter(ADAPTER_FAMILY_DIRECTX) != RESULT_OK)
    {
        return 1;
    }

    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
