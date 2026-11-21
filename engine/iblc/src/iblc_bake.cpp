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
#include <string.h>
#include <dlib/hash.h>
#include <dlib/log.h>
#include <graphics/graphics.h>
#include "iblc_private.h"
#if defined(IBLC_HAS_SHADERS)
#include "environment.vert.spv.h"
#include "environment.frag.spv.h"
#endif
#if defined(IBLC_HAS_METAL_SHADERS)
#include "environment.vert.msl.h"
#include "environment.frag.msl.h"
#endif

namespace dmIblc
{
#if defined(IBLC_HAS_SHADERS)
    static dmGraphics::ShaderDesc::ResourceBinding MakeBinding(const char* name, dmGraphics::ShaderDesc::ShaderDataType type, uint32_t binding, dmGraphics::ShaderDesc::ShaderType stage)
    {
        dmGraphics::ShaderDesc::ResourceBinding resource = {};
        resource.m_Name = name;
        resource.m_NameHash = dmHashString64(name);
        resource.m_Type.m_Type.m_ShaderType = type;
        resource.m_Binding = binding;
        resource.m_StageFlags = 1u << stage;
        return resource;
    }

#endif

    static dmGraphics::HProgram NewEnvironmentProgram(dmGraphics::HContext context, Backend backend)
    {
#if defined(IBLC_HAS_SHADERS)
        using namespace dmGraphics;
        ShaderDesc::Shader shaders[2] = {};
        shaders[0].m_ShaderType = ShaderDesc::SHADER_TYPE_VERTEX;
        shaders[1].m_ShaderType = ShaderDesc::SHADER_TYPE_FRAGMENT;
        shaders[0].m_Language = ShaderDesc::LANGUAGE_SPIRV;
        shaders[1].m_Language = ShaderDesc::LANGUAGE_SPIRV;
        shaders[0].m_Source.m_Data = iblc_environment_vert_spv;
        shaders[0].m_Source.m_Count = iblc_environment_vert_spv_SIZE;
        shaders[1].m_Source.m_Data = iblc_environment_frag_spv;
        shaders[1].m_Source.m_Count = iblc_environment_frag_spv_SIZE;
#if defined(IBLC_HAS_METAL_SHADERS)
        ShaderDesc::MSLResourceMapping mappings[2] = {};
        if (backend == BACKEND_METAL)
        {
            shaders[0].m_Language = ShaderDesc::LANGUAGE_MSL_22;
            shaders[1].m_Language = ShaderDesc::LANGUAGE_MSL_22;
            shaders[0].m_Source.m_Data = iblc_environment_vert_msl;
            shaders[0].m_Source.m_Count = iblc_environment_vert_msl_SIZE;
            shaders[1].m_Source.m_Data = iblc_environment_frag_msl;
            shaders[1].m_Source.m_Count = iblc_environment_frag_msl_SIZE;
            for (uint32_t i = 0; i < 2; ++i)
            {
                mappings[i].m_NameHash = dmHashString64(i ? "environment_sampler" : "environment");
                mappings[i].m_Binding = i;
                mappings[i].m_MslIndex = i;
            }

            shaders[1].m_MslResourceMapping.m_Data = mappings;
            shaders[1].m_MslResourceMapping.m_Count = 2;
        }

#endif
        // Fixed interface for the embedded shader pair. NewProgram copies these
        // borrowed descriptors. Binding indices also match shaderc's MSL argument buffer.
        ShaderDesc::ResourceBinding inputs[2] = {
            MakeBinding("position", ShaderDesc::SHADER_TYPE_VEC2, 0, ShaderDesc::SHADER_TYPE_VERTEX),
            MakeBinding("direction", ShaderDesc::SHADER_TYPE_VEC3, 1, ShaderDesc::SHADER_TYPE_VERTEX),
        };
        ShaderDesc::ResourceBinding textures[2] = {
            MakeBinding("environment", ShaderDesc::SHADER_TYPE_TEXTURE2D, 0, ShaderDesc::SHADER_TYPE_FRAGMENT),
            MakeBinding("environment_sampler", ShaderDesc::SHADER_TYPE_SAMPLER, 1, ShaderDesc::SHADER_TYPE_FRAGMENT),
        };
        textures[1].m_Bindinginfo.m_SamplerTextureIndex = 0;
        ShaderDesc desc = {};
        desc.m_Shaders.m_Data = shaders;
        desc.m_Shaders.m_Count = 2;
        desc.m_Reflection.m_Inputs.m_Data = inputs;
        desc.m_Reflection.m_Inputs.m_Count = 2;
        desc.m_Reflection.m_Textures.m_Data = textures;
        desc.m_Reflection.m_Textures.m_Count = 2;
        char error[1024] = {};
        HProgram program = NewProgram(context, &desc, error, sizeof(error));
        if (!program)
        {
            dmLogError("Failed to create IBL environment shader: %s", error);
        }

        return program;
#else
        return 0;
#endif
    }

    struct Vertex
    {
        float m_Position[2];
        float m_Direction[3];
    };

    struct BakeResources
    {
        dmGraphics::HContext           m_Context;
        dmGraphics::HTexture           m_Source;
        dmGraphics::HRenderTarget      m_Target;
        dmGraphics::HProgram           m_Program;
        dmGraphics::HVertexBuffer      m_Vertices;
        dmGraphics::HVertexDeclaration m_Declaration;

        BakeResources(dmGraphics::HContext context)
        : m_Context(context), m_Source(0), m_Target(0), m_Program(0), m_Vertices(0), m_Declaration(0)
        {
        }

        ~BakeResources()
        {
            if (m_Declaration)
            {
                dmGraphics::DeleteVertexDeclaration(m_Declaration);
            }

            if (m_Vertices)
            {
                dmGraphics::DeleteVertexBuffer(m_Vertices);
            }

            if (m_Program)
            {
                dmGraphics::DeleteProgram(m_Context, m_Program);
            }

            if (m_Target)
            {
                dmGraphics::DeleteRenderTarget(m_Context, m_Target);
            }

            if (m_Source)
            {
                dmGraphics::DeleteTexture(m_Context, m_Source);
            }
        }

    };

    static bool CreateResources(dmGraphics::HContext graphics, Backend backend, const Image& source, uint32_t size, BakeResources& resources)
    {
        using namespace dmGraphics;
        resources.m_Program = NewEnvironmentProgram(graphics, backend);
        if (!resources.m_Program)
        {
            return false;
        }

        TextureCreationParams creation;
        creation.m_Width = source.m_Width;
        creation.m_Height = source.m_Height;
        creation.m_MipMapCount = 1;
        resources.m_Source = NewTexture(graphics, creation);
        if (!resources.m_Source)
        {
            return false;
        }

        TextureParams upload;
        upload.m_Width = source.m_Width;
        upload.m_Height = source.m_Height;
        upload.m_Format = TEXTURE_FORMAT_RGBA32F;
        upload.m_Data = source.m_Data;
        upload.m_DataSize = source.m_DataSize;
        upload.m_LayerCount = 1;
        upload.m_MinFilter = TEXTURE_FILTER_NEAREST;
        upload.m_MagFilter = TEXTURE_FILTER_NEAREST;
        upload.m_UWrap = TEXTURE_WRAP_REPEAT;
        upload.m_VWrap = TEXTURE_WRAP_CLAMP_TO_EDGE;
        SetTexture(graphics, resources.m_Source, upload);

        RenderTargetCreationParams target;
        target.m_SampleCount = 1;
        target.m_ColorBufferCreationParams[0].m_Width = size;
        target.m_ColorBufferCreationParams[0].m_Height = size;
        target.m_ColorBufferParams[0].m_Width = size;
        target.m_ColorBufferParams[0].m_Height = size;
        target.m_ColorBufferParams[0].m_Format = TEXTURE_FORMAT_RGBA32F;
        target.m_ColorBufferLoadOps[0] = ATTACHMENT_OP_DONT_CARE;
        target.m_ColorBufferStoreOps[0] = ATTACHMENT_OP_STORE;
        resources.m_Target = NewRenderTarget(graphics, BUFFER_TYPE_COLOR0_BIT, target);
        if (!resources.m_Target)
        {
            return false;
        }

        Vertex vertices[3 * CUBE_FACE_COUNT];
        const float positions[3][2] = { { -1, -1 }, { 3, -1 }, { -1, 3 } };
        for (uint32_t face = 0; face < CUBE_FACE_COUNT; ++face)
        {
            for (uint32_t i = 0; i < 3; ++i)
            {
                Vertex& vertex = vertices[face * 3 + i];
                memcpy(vertex.m_Position, positions[i], sizeof(vertex.m_Position));
                for (uint32_t axis = 0; axis < 3; ++axis)
                {
                    // Metal and Vulkan offscreen viewports map NDC y=-1 to the top row.
                    vertex.m_Direction[axis] = CUBE_FACES[face].m_Forward[axis] + positions[i][0] * CUBE_FACES[face].m_Right[axis] + positions[i][1] * CUBE_FACES[face].m_Down[axis];
                }
            }
        }

        resources.m_Vertices = NewVertexBuffer(graphics, sizeof(vertices), vertices, BUFFER_USAGE_STATIC_DRAW);
        HVertexStreamDeclaration streams = NewVertexStreamDeclaration(graphics);
        AddVertexStream(streams, "position", 2, TYPE_FLOAT, false);
        AddVertexStream(streams, "direction", 3, TYPE_FLOAT, false);
        resources.m_Declaration = NewVertexDeclaration(graphics, streams);
        DeleteVertexStreamDeclaration(streams);
        return resources.m_Vertices && resources.m_Declaration;
    }

    Result BakeEnvironment(HContext context, const Image& source, const BakeSettings& settings, BakeResult** out_result)
    {
        if (!out_result)
        {
            return RESULT_INVALID_ARGUMENT;
        }

        *out_result = 0;
        Result result = ValidateContext(context);
        if (result != RESULT_OK)
        {
            return result;
        }

        const uint32_t size = settings.m_CubeSize;
        if (!size || size > 65535 || uint64_t(size) * size * 16 >= 0x80000000u ||
            uint64_t(source.m_Height) * 2 != source.m_Width || !IsValidImage(source))
        {
            return RESULT_INVALID_ARGUMENT;
        }

        Backend backend = GetBackend(context);
        if (backend != BACKEND_METAL && backend != BACKEND_VULKAN)
        {
            return RESULT_ADAPTER_UNSUPPORTED;
        }

        dmGraphics::HContext graphics = GetGraphicsContext(context);
        const uint32_t max_size = dmGraphics::GetMaxTextureSize(graphics);
        if (size > max_size || source.m_Width > max_size || source.m_Height > max_size)
        {
            return RESULT_INVALID_ARGUMENT;
        }

        if (!dmGraphics::IsTextureFormatSupported(graphics, dmGraphics::TEXTURE_FORMAT_RGBA32F))
        {
            return RESULT_ADAPTER_UNSUPPORTED;
        }

        BakeResult* baked = new BakeResult;
        baked->m_Images = new BakeImage[CUBE_FACE_COUNT];
        baked->m_ImageCount = CUBE_FACE_COUNT;
        baked->m_SourceWidth = source.m_Width;
        baked->m_SourceHeight = source.m_Height;
        baked->m_Backend = backend;
        for (uint32_t face = 0; face < CUBE_FACE_COUNT; ++face)
        {
            BakeImage& output = baked->m_Images[face];
            output.m_Type = OUTPUT_ENVIRONMENT;
            output.m_Face = (CubeFace)face;
            output.m_MipLevel = 0;
            output.m_Image.m_Width = size;
            output.m_Image.m_Height = size;
            output.m_Image.m_DataSize = size * size * 16;
            output.m_Image.m_Data = (float*)malloc(output.m_Image.m_DataSize);
            if (!output.m_Image.m_Data)
            {
                DeleteBakeResult(baked);
                return RESULT_OUT_OF_MEMORY;
            }
        }

        BakeResources resources(graphics);
        if (!CreateResources(graphics, backend, source, size, resources))
        {
            DeleteBakeResult(baked);
            return RESULT_GRAPHICS_ERROR;
        }

        dmGraphics::HUniformLocation sampler = dmGraphics::FindUniformLocation(resources.m_Program, "environment");
        if (sampler == dmGraphics::INVALID_UNIFORM_LOCATION)
        {
            DeleteBakeResult(baked);
            return RESULT_GRAPHICS_ERROR;
        }

        dmGraphics::BeginFrame(graphics);
        dmGraphics::SetRenderTarget(graphics, resources.m_Target, dmGraphics::RenderTargetBindingParams());
        dmGraphics::SetViewport(graphics, 0, 0, size, size);
        dmGraphics::DisableState(graphics, dmGraphics::STATE_BLEND);
        dmGraphics::DisableState(graphics, dmGraphics::STATE_DEPTH_TEST);
        dmGraphics::DisableState(graphics, dmGraphics::STATE_CULL_FACE);
        dmGraphics::DisableState(graphics, dmGraphics::STATE_SCISSOR_TEST);
        dmGraphics::DisableState(graphics, dmGraphics::STATE_STENCIL_TEST);
        dmGraphics::SetColorMask(graphics, true, true, true, true);
        dmGraphics::EnableProgram(graphics, resources.m_Program);
        dmGraphics::EnableVertexBuffer(graphics, resources.m_Vertices, 0);
        dmGraphics::EnableVertexDeclaration(graphics, resources.m_Declaration, 0, 0, resources.m_Program);
        dmGraphics::EnableTexture(graphics, 0, 0, resources.m_Source);
        dmGraphics::SetSampler(graphics, sampler, 0);
        for (uint32_t face = 0; face < CUBE_FACE_COUNT; ++face)
        {
            dmGraphics::Draw(graphics, dmGraphics::PRIMITIVE_TRIANGLES, face * 3, 3, 1);
            Image& output = baked->m_Images[face].m_Image;
            dmGraphics::ReadPixelsResult readback = dmGraphics::ReadPixels(graphics, 0, 0, size, size, dmGraphics::TEXTURE_FORMAT_RGBA32F, output.m_Data, output.m_DataSize);
            if (readback != dmGraphics::READ_PIXELS_OK)
            {
                dmLogError("Failed to read IBL face '%s': %s", GetCubeFaceLiteral((CubeFace)face), dmGraphics::GetReadPixelsResultLiteral(readback));
                result = RESULT_GRAPHICS_ERROR;
                break;
            }

            if (!IsValidImage(output))
            {
                dmLogError("Failed to bake IBL face '%s'; GPU output contains invalid radiance.", GetCubeFaceLiteral((CubeFace)face));
                result = RESULT_GRAPHICS_ERROR;
                break;
            }
        }

        dmGraphics::DisableTexture(graphics, 0, resources.m_Source);
        dmGraphics::DisableVertexDeclaration(graphics, resources.m_Declaration);
        dmGraphics::DisableVertexBuffer(graphics, resources.m_Vertices);
        dmGraphics::DisableProgram(graphics);
        dmGraphics::SetRenderTarget(graphics, 0, dmGraphics::RenderTargetBindingParams());
        dmGraphics::Flip(graphics);
        if (result != RESULT_OK)
        {
            DeleteBakeResult(baked);
            return result;
        }

        *out_result = baked;
        return RESULT_OK;
    }

}
