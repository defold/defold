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
#include "iblc_program.h"
#if defined(IBLC_HAS_SHADERS)
#include "environment.vert.spv.h"
#include "environment.frag.spv.h"
#include "filter.vert.spv.h"
#include "filter.frag.spv.h"
#include "brdf.vert.spv.h"
#include "brdf.frag.spv.h"
#include "source_cube.vert.spv.h"
#include "source_cube.frag.spv.h"
#include "source_mip.vert.spv.h"
#include "source_mip.frag.spv.h"
#endif
#if defined(IBLC_HAS_METAL_SHADERS)
#include "environment.vert.msl.h"
#include "environment.frag.msl.h"
#include "environment.vert.bindings.h"
#include "environment.frag.bindings.h"
#include "filter.vert.msl.h"
#include "filter.frag.msl.h"
#include "filter.vert.bindings.h"
#include "filter.frag.bindings.h"
#include "brdf.vert.msl.h"
#include "brdf.frag.msl.h"
#include "brdf.vert.bindings.h"
#include "brdf.frag.bindings.h"
#include "source_cube.vert.msl.h"
#include "source_cube.frag.msl.h"
#include "source_cube.vert.bindings.h"
#include "source_cube.frag.bindings.h"
#include "source_mip.vert.msl.h"
#include "source_mip.frag.msl.h"
#include "source_mip.vert.bindings.h"
#include "source_mip.frag.bindings.h"
#endif

namespace dmIblc
{
    enum BakeProgram
    {
        PROGRAM_ENVIRONMENT,
        PROGRAM_FILTER,
        PROGRAM_BRDF,
        PROGRAM_SOURCE_CUBE,
        PROGRAM_SOURCE_MIP,
    };

    static dmGraphics::HProgram NewBakeProgram(dmGraphics::HContext context, Backend backend, BakeProgram kind)
    {
#if defined(IBLC_HAS_SHADERS)
        ProgramSource vertices[] = {
            { iblc_environment_vert_spv, iblc_environment_vert_spv_SIZE, 0, 0, 0 },
            { iblc_filter_vert_spv, iblc_filter_vert_spv_SIZE, 0, 0, 0 },
            { iblc_brdf_vert_spv, iblc_brdf_vert_spv_SIZE, 0, 0, 0 },
            { iblc_source_cube_vert_spv, iblc_source_cube_vert_spv_SIZE, 0, 0, 0 },
            { iblc_source_mip_vert_spv, iblc_source_mip_vert_spv_SIZE, 0, 0, 0 },
        };
        ProgramSource fragments[] = {
            { iblc_environment_frag_spv, iblc_environment_frag_spv_SIZE, 0, 0, 0 },
            { iblc_filter_frag_spv, iblc_filter_frag_spv_SIZE, 0, 0, 0 },
            { iblc_brdf_frag_spv, iblc_brdf_frag_spv_SIZE, 0, 0, 0 },
            { iblc_source_cube_frag_spv, iblc_source_cube_frag_spv_SIZE, 0, 0, 0 },
            { iblc_source_mip_frag_spv, iblc_source_mip_frag_spv_SIZE, 0, 0, 0 },
        };
#if defined(IBLC_HAS_METAL_SHADERS)
#define SET_MSL(index, name) \
        vertices[index].m_Msl = iblc_##name##_vert_msl; \
        vertices[index].m_MslSize = iblc_##name##_vert_msl_SIZE; \
        vertices[index].m_Mappings = iblc_##name##_vert_bindings; \
        fragments[index].m_Msl = iblc_##name##_frag_msl; \
        fragments[index].m_MslSize = iblc_##name##_frag_msl_SIZE; \
        fragments[index].m_Mappings = iblc_##name##_frag_bindings;
        SET_MSL(PROGRAM_ENVIRONMENT, environment)
        SET_MSL(PROGRAM_FILTER, filter)
        SET_MSL(PROGRAM_BRDF, brdf)
        SET_MSL(PROGRAM_SOURCE_CUBE, source_cube)
        SET_MSL(PROGRAM_SOURCE_MIP, source_mip)
#undef SET_MSL
#endif
        const ProgramAttribute attributes[] = {
            { "position", dmGraphics::ShaderDesc::SHADER_TYPE_VEC2 },
            { "direction", dmGraphics::ShaderDesc::SHADER_TYPE_VEC3 },
        };
        bool cube = kind == PROGRAM_FILTER || kind == PROGRAM_SOURCE_MIP;
        const ProgramTexture textures[] = { { "environment", "environment_sampler", cube ? dmGraphics::ShaderDesc::SHADER_TYPE_TEXTURE_CUBE : dmGraphics::ShaderDesc::SHADER_TYPE_TEXTURE2D } };
        const ProgramConstant constants[] = { { "bake_params", 1 } };
        bool parameters = kind != PROGRAM_ENVIRONMENT && kind != PROGRAM_SOURCE_CUBE;
        return NewRasterProgram(context, backend, vertices[kind], fragments[kind], attributes, kind == PROGRAM_BRDF ? 1 : 2,
                                constants, parameters ? 1 : 0, 2, textures, kind == PROGRAM_BRDF ? 0 : 1);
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
        uint32_t                       m_SourceMipCount;
        dmGraphics::HRenderTarget      m_Target;
        dmGraphics::HProgram           m_Program;
        dmGraphics::HVertexBuffer      m_Vertices;
        dmGraphics::HVertexDeclaration m_Declaration;

        BakeResources(dmGraphics::HContext context)
        : m_Context(context), m_Source(0), m_SourceMipCount(1), m_Target(0), m_Program(0), m_Vertices(0), m_Declaration(0)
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

    static dmGraphics::HRenderTarget NewBakeTarget(dmGraphics::HContext graphics, uint32_t size)
    {
        using namespace dmGraphics;
        RenderTargetCreationParams target;
        target.m_SampleCount = 1;
        target.m_ColorBufferCreationParams[0].m_Width = size;
        target.m_ColorBufferCreationParams[0].m_Height = size;
        target.m_ColorBufferParams[0].m_Width = size;
        target.m_ColorBufferParams[0].m_Height = size;
        target.m_ColorBufferParams[0].m_Format = TEXTURE_FORMAT_RGBA32F;
        target.m_ColorBufferLoadOps[0] = ATTACHMENT_OP_DONT_CARE;
        target.m_ColorBufferStoreOps[0] = ATTACHMENT_OP_STORE;
        return NewRenderTarget(graphics, BUFFER_TYPE_COLOR0_BIT, target);
    }

    static bool CreateGeometry(BakeResources& resources, BakeProgram kind)
    {
        using namespace dmGraphics;
        dmGraphics::HContext graphics = resources.m_Context;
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
        if (kind != PROGRAM_BRDF)
        {
            AddVertexStream(streams, "direction", 3, TYPE_FLOAT, false);
        }

        resources.m_Declaration = NewVertexDeclaration(graphics, streams, sizeof(Vertex));
        DeleteVertexStreamDeclaration(streams);
        return resources.m_Vertices && resources.m_Declaration;
    }

    static bool CreateResources(dmGraphics::HContext graphics, Backend backend, const Image& source, uint32_t size, BakeResources& resources, BakeProgram kind = PROGRAM_ENVIRONMENT)
    {
        using namespace dmGraphics;
        resources.m_Program = NewBakeProgram(graphics, backend, kind);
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

        if (kind == PROGRAM_ENVIRONMENT)
        {
            resources.m_Target = NewBakeTarget(graphics, size);
            if (!resources.m_Target)
            {
                return false;
            }
        }

        return CreateGeometry(resources, kind);
    }

    static Result CreateSourceCube(dmGraphics::HContext graphics, Backend backend, const Image& panorama, BakeResources& resources)
    {
        using namespace dmGraphics;
        // Keep source resolution independent of the requested output. Four cube
        // face widths cover the panorama's equator; round up for a complete mip chain.
        uint32_t size = 1;
        while (size * 4 < panorama.m_Width)
        {
            size *= 2;
        }

        uint32_t mip_count = 1;
        for (uint32_t width = size; width > 1; width >>= 1)
        {
            ++mip_count;
        }

        BakeResources pass(graphics);
        TextureCreationParams creation;
        creation.m_Type = TEXTURE_TYPE_CUBE_MAP;
        creation.m_Width = creation.m_Height = size;
        creation.m_MipMapCount = mip_count;
        pass.m_Source = NewTexture(graphics, creation);
        pass.m_Program = NewBakeProgram(graphics, backend, PROGRAM_SOURCE_CUBE);
        if (!pass.m_Source || !pass.m_Program)
        {
            return RESULT_GRAPHICS_ERROR;
        }

        float* pixels = (float*)malloc(size * size * 16 * 6);
        if (!pixels)
        {
            return RESULT_OUT_OF_MEMORY;
        }

        Result result = RESULT_OK;
        for (uint32_t mip = 0; mip < mip_count && result == RESULT_OK; ++mip)
        {
            if (mip == 1)
            {
                DeleteProgram(graphics, pass.m_Program);
                pass.m_Program = NewBakeProgram(graphics, backend, PROGRAM_SOURCE_MIP);
                if (!pass.m_Program)
                {
                    result = RESULT_GRAPHICS_ERROR;
                    break;
                }
            }

            uint32_t width = size >> mip;
            if (pass.m_Target)
            {
                DeleteRenderTarget(graphics, pass.m_Target);
            }

            pass.m_Target = NewBakeTarget(graphics, width);
            if (!pass.m_Target)
            {
                result = RESULT_GRAPHICS_ERROR;
                break;
            }

            HTexture source = mip ? pass.m_Source : resources.m_Source;
            BeginFrame(graphics);
            SetRenderTarget(graphics, pass.m_Target, RenderTargetBindingParams());
            SetViewport(graphics, 0, 0, width, width);
            DisableState(graphics, STATE_BLEND);
            DisableState(graphics, STATE_DEPTH_TEST);
            DisableState(graphics, STATE_CULL_FACE);
            DisableState(graphics, STATE_SCISSOR_TEST);
            DisableState(graphics, STATE_STENCIL_TEST);
            SetColorMask(graphics, true, true, true, true);
            EnableProgram(graphics, pass.m_Program);
            if (mip)
            {
                dmVMath::Vector4 params((float)mip - 1, 0, 0, 0);
                SetConstantV4(graphics, &params, 1, FindUniformLocation(pass.m_Program, "bake_params"));
            }

            EnableTexture(graphics, 0, 0, source);
            SetSampler(graphics, FindUniformLocation(pass.m_Program, "environment"), 0);
            EnableVertexBuffer(graphics, resources.m_Vertices, 0);
            EnableVertexDeclaration(graphics, resources.m_Declaration, 0, 0, pass.m_Program);
            for (uint32_t face = 0; face < 6; ++face)
            {
                Draw(graphics, PRIMITIVE_TRIANGLES, face * 3, 3, 1);
                Image image;
                image.m_Width = image.m_Height = width;
                image.m_DataSize = width * width * 16;
                image.m_Data = pixels + face * width * width * 4;
                ReadPixelsResult read = ReadPixels(graphics, 0, 0, width, width, TEXTURE_FORMAT_RGBA32F, image.m_Data, image.m_DataSize);
                if (read != READ_PIXELS_OK)
                {
                    dmLogError("Failed to read IBL source mip '%u', face '%s': %s", mip, GetCubeFaceLiteral((CubeFace)face), GetReadPixelsResultLiteral(read));
                    result = RESULT_GRAPHICS_ERROR;
                    break;
                }

                if (!IsValidImage(image))
                {
                    dmLogError("Failed to generate IBL source mip '%u', face '%s'; GPU output contains invalid radiance.", mip, GetCubeFaceLiteral((CubeFace)face));
                    result = RESULT_GRAPHICS_ERROR;
                    break;
                }
            }

            DisableVertexDeclaration(graphics, resources.m_Declaration);
            DisableVertexBuffer(graphics, resources.m_Vertices);
            DisableTexture(graphics, 0, source);
            DisableProgram(graphics);
            SetRenderTarget(graphics, 0, RenderTargetBindingParams());
            Flip(graphics);
            if (result == RESULT_OK)
            {
                // dmGraphics has no texture-copy or render-to-mip API. Filtering
                // stays on the GPU; the existing float transfer path assembles the cube.
                TextureParams upload;
                upload.m_Width = upload.m_Height = width;
                upload.m_MipMap = mip;
                upload.m_Format = TEXTURE_FORMAT_RGBA32F;
                upload.m_Data = pixels;
                upload.m_DataSize = width * width * 16;
                upload.m_LayerCount = 6;
                upload.m_MinFilter = TEXTURE_FILTER_NEAREST_MIPMAP_NEAREST;
                upload.m_MagFilter = TEXTURE_FILTER_NEAREST;
                upload.m_UWrap = upload.m_VWrap = upload.m_WWrap = TEXTURE_WRAP_CLAMP_TO_EDGE;
                SetTexture(graphics, pass.m_Source, upload);
            }
        }

        free(pixels);
        if (result == RESULT_OK)
        {
            DeleteTexture(graphics, resources.m_Source);
            resources.m_Source = pass.m_Source;
            resources.m_SourceMipCount = mip_count;
            pass.m_Source = 0;
        }

        return result;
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

        BakeResult* baked = new BakeResult();
        baked->m_Images = new BakeImage[CUBE_FACE_COUNT];
        baked->m_ImageCount = CUBE_FACE_COUNT;
        baked->m_SourceWidth = source.m_Width;
        baked->m_SourceHeight = source.m_Height;
        baked->m_Backend = backend;
        baked->m_Settings = settings;
        for (uint32_t face = 0; face < CUBE_FACE_COUNT; ++face)
        {
            BakeImage& output = baked->m_Images[face];
            output.m_Type = OUTPUT_ENVIRONMENT;
            output.m_Face = (CubeFace)face;
            output.m_MipLevel = 0;
            output.m_Roughness = 0;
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

    static bool AllocateOutput(BakeImage& output, OutputType type, CubeFace face, uint32_t mip, uint32_t size, float roughness)
    {
        output.m_Type = type;
        output.m_Face = face;
        output.m_MipLevel = mip;
        output.m_Roughness = roughness;
        output.m_Image.m_Width = output.m_Image.m_Height = size;
        output.m_Image.m_DataSize = size * size * 16;
        output.m_Image.m_Data = (float*)malloc(output.m_Image.m_DataSize);
        return output.m_Image.m_Data != 0;
    }

    static Result RenderFiltered(BakeResources& resources, BakeImage* outputs, uint32_t face_count, uint32_t samples)
    {
        using namespace dmGraphics;
        dmGraphics::HContext graphics = resources.m_Context;
        uint32_t size = outputs[0].m_Image.m_Width;
        if (resources.m_Target)
        {
            DeleteRenderTarget(graphics, resources.m_Target);
        }

        resources.m_Target = NewBakeTarget(graphics, size);
        if (!resources.m_Target)
        {
            return RESULT_GRAPHICS_ERROR;
        }

        bool lut = outputs[0].m_Type == OUTPUT_BRDF_LUT;
        BeginFrame(graphics);
        SetRenderTarget(graphics, resources.m_Target, RenderTargetBindingParams());
        SetViewport(graphics, 0, 0, size, size);
        DisableState(graphics, STATE_BLEND);
        DisableState(graphics, STATE_DEPTH_TEST);
        DisableState(graphics, STATE_CULL_FACE);
        DisableState(graphics, STATE_SCISSOR_TEST);
        DisableState(graphics, STATE_STENCIL_TEST);
        SetColorMask(graphics, true, true, true, true);
        EnableProgram(graphics, resources.m_Program);
        dmVMath::Vector4 filter(outputs[0].m_Roughness, (float)samples, outputs[0].m_Type == OUTPUT_SPECULAR ? 1.0f : 0.0f, (float)resources.m_SourceMipCount - 1);
        SetConstantV4(graphics, &filter, 1, FindUniformLocation(resources.m_Program, "bake_params"));
        EnableVertexBuffer(graphics, resources.m_Vertices, 0);
        EnableVertexDeclaration(graphics, resources.m_Declaration, 0, 0, resources.m_Program);
        if (!lut)
        {
            EnableTexture(graphics, 0, 0, resources.m_Source);
            SetSampler(graphics, FindUniformLocation(resources.m_Program, "environment"), 0);
        }

        Result result = RESULT_OK;
        for (uint32_t face = 0; face < face_count; ++face)
        {
            Draw(graphics, PRIMITIVE_TRIANGLES, face * 3, 3, 1);
            Image& image = outputs[face].m_Image;
            ReadPixelsResult read = ReadPixels(graphics, 0, 0, size, size, TEXTURE_FORMAT_RGBA32F, image.m_Data, image.m_DataSize);
            if (read != READ_PIXELS_OK)
            {
                dmLogError("Failed to read filtered IBL output '%s': %s", GetOutputTypeLiteral(outputs[face].m_Type), GetReadPixelsResultLiteral(read));
                result = RESULT_GRAPHICS_ERROR;
                break;
            }

            if (!IsValidImage(image))
            {
                dmLogError("Failed to bake IBL output '%s'; GPU output contains invalid values.", GetOutputTypeLiteral(outputs[face].m_Type));
                result = RESULT_GRAPHICS_ERROR;
                break;
            }
        }

        if (!lut)
        {
            DisableTexture(graphics, 0, resources.m_Source);
        }

        DisableVertexDeclaration(graphics, resources.m_Declaration);
        DisableVertexBuffer(graphics, resources.m_Vertices);
        DisableProgram(graphics);
        SetRenderTarget(graphics, 0, RenderTargetBindingParams());
        Flip(graphics);
        return result;
    }

    static bool ValidBrdfSettings(const BakeSettings& settings, uint32_t max_size)
    {
        return settings.m_BrdfSize && settings.m_BrdfSize <= max_size &&
               uint64_t(settings.m_BrdfSize) * settings.m_BrdfSize * 16 < 0x80000000u &&
               settings.m_SampleCount && settings.m_SampleCount <= 4096;
    }

    static Result IntegrateBrdf(HContext context, const BakeSettings& settings, BakeImage& output)
    {
        if (!AllocateOutput(output, OUTPUT_BRDF_LUT, CUBE_FACE_COUNT, 0, settings.m_BrdfSize, 0))
        {
            return RESULT_OUT_OF_MEMORY;
        }

        dmGraphics::HContext graphics = GetGraphicsContext(context);
        BakeResources resources(graphics);
        resources.m_Program = NewBakeProgram(graphics, GetBackend(context), PROGRAM_BRDF);
        if (!resources.m_Program || !CreateGeometry(resources, PROGRAM_BRDF))
        {
            return RESULT_GRAPHICS_ERROR;
        }

        return RenderFiltered(resources, &output, 1, settings.m_SampleCount);
    }

    Result BakeBrdfLut(HContext context, const BakeSettings& settings, BakeResult** out_result)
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

        dmGraphics::HContext graphics = GetGraphicsContext(context);
        if (!ValidBrdfSettings(settings, dmGraphics::GetMaxTextureSize(graphics)))
        {
            return RESULT_INVALID_ARGUMENT;
        }

        Backend backend = GetBackend(context);
        if ((backend != BACKEND_METAL && backend != BACKEND_VULKAN) ||
            !dmGraphics::IsTextureFormatSupported(graphics, dmGraphics::TEXTURE_FORMAT_RGBA32F))
        {
            return RESULT_ADAPTER_UNSUPPORTED;
        }

        BakeResult* baked = new BakeResult();
        baked->m_Backend = backend;
        baked->m_Settings = settings;
        baked->m_Settings.m_IncludeBrdfLut = true;
        baked->m_ImageCount = 1;
        baked->m_Images = new BakeImage[1];
        result = IntegrateBrdf(context, settings, baked->m_Images[0]);
        if (result != RESULT_OK)
        {
            DeleteBakeResult(baked);
            return result;
        }

        *out_result = baked;
        return RESULT_OK;
    }

    Result BakeIBL(HContext context, const Image& source, const BakeSettings& settings, BakeResult** out_result)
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

        dmGraphics::HContext graphics = GetGraphicsContext(context);
        uint32_t max_size = dmGraphics::GetMaxTextureSize(graphics);
        uint32_t mip_count = SpecularMipCount(settings);
        if (!mip_count || !settings.m_IrradianceSize || settings.m_IrradianceSize > max_size ||
            (settings.m_IncludeBrdfLut && !ValidBrdfSettings(settings, max_size)) ||
            uint64_t(settings.m_IrradianceSize) * settings.m_IrradianceSize * 16 >= 0x80000000u ||
            !settings.m_SampleCount || settings.m_SampleCount > 4096)
        {
            return RESULT_INVALID_ARGUMENT;
        }

        BakeResult* baked = 0;
        result = BakeEnvironment(context, source, settings, &baked);
        if (result != RESULT_OK)
        {
            return result;
        }

        result = ProjectDiffuseSH(source, baked->m_DiffuseSH);
        if (result != RESULT_OK)
        {
            DeleteBakeResult(baked);
            return result;
        }

        baked->m_SpecularMipCount = mip_count;
        uint32_t face_count = 12 + 6 * mip_count;
        uint32_t count = face_count + (settings.m_IncludeBrdfLut ? 1 : 0);
        BakeImage* images = new BakeImage[count];
        for (uint32_t face = 0; face < 6; ++face)
        {
            images[face] = baked->m_Images[face];
        }

        delete[] baked->m_Images;
        baked->m_Images = images;
        baked->m_ImageCount = count;
        for (uint32_t i = 6; i < face_count; ++i)
        {
            OutputType type;
            CubeFace face;
            uint32_t mip, size;
            float roughness = 0;
            if (i < 12)
            {
                type = OUTPUT_IRRADIANCE;
                face = (CubeFace)(i - 6);
                mip = 0;
                size = settings.m_IrradianceSize;
            }
            else
            {
                type = OUTPUT_SPECULAR;
                face = (CubeFace)((i - 12) % 6);
                mip = (i - 12) / 6;
                size = settings.m_CubeSize >> mip;
                roughness = SpecularRoughness(mip, mip_count);
            }

            if (!AllocateOutput(images[i], type, face, mip, size, roughness))
            {
                DeleteBakeResult(baked);
                return RESULT_OUT_OF_MEMORY;
            }
        }

        // The zero-roughness specular level is exactly the environment conversion.
        for (uint32_t face = 0; face < 6; ++face)
        {
            memcpy(images[12 + face].m_Image.m_Data, images[face].m_Image.m_Data, images[face].m_Image.m_DataSize);
        }

        BakeResources resources(graphics);
        if (!CreateResources(graphics, GetBackend(context), source, settings.m_IrradianceSize, resources, PROGRAM_FILTER))
        {
            DeleteBakeResult(baked);
            return RESULT_GRAPHICS_ERROR;
        }

        result = CreateSourceCube(graphics, GetBackend(context), source, resources);
        if (result == RESULT_OK)
        {
            result = RenderFiltered(resources, images + 6, 6, settings.m_SampleCount);
        }

        for (uint32_t mip = 1; result == RESULT_OK && mip < mip_count; ++mip)
        {
            result = RenderFiltered(resources, images + 12 + mip * 6, 6, settings.m_SampleCount);
        }

        if (result == RESULT_OK && settings.m_IncludeBrdfLut)
        {
            result = IntegrateBrdf(context, settings, images[face_count]);
        }

        if (result != RESULT_OK)
        {
            DeleteBakeResult(baked);
            return result;
        }

        *out_result = baked;
        return RESULT_OK;
    }

}
