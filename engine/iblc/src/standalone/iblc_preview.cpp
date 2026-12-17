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

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <dlib/array.h>
#include <dlib/log.h>
#include <dlib/time.h>
#include "iblc_private.h"
#include "iblc_program.h"
#include "iblc_preview.h"
#if defined(IBLC_HAS_SHADERS)
#include "preview.vert.spv.h"
#include "preview.frag.spv.h"
#endif
#if defined(IBLC_HAS_METAL_SHADERS)
#include "preview.vert.msl.h"
#include "preview.frag.msl.h"
#include "preview.vert.bindings.h"
#include "preview.frag.bindings.h"
#endif

namespace dmIblc
{
    static dmGraphics::HProgram NewPreviewProgram(dmGraphics::HContext graphics, Backend backend)
    {
#if defined(IBLC_HAS_SHADERS)
        ProgramSource vertex = { iblc_preview_vert_spv, iblc_preview_vert_spv_SIZE, 0, 0 };
        ProgramSource fragment = { iblc_preview_frag_spv, iblc_preview_frag_spv_SIZE, 0, 0 };
#if defined(IBLC_HAS_METAL_SHADERS)
        vertex.m_Msl = iblc_preview_vert_msl;
        vertex.m_MslSize = iblc_preview_vert_msl_SIZE;
        vertex.m_Mappings = iblc_preview_vert_bindings;
        fragment.m_Msl = iblc_preview_frag_msl;
        fragment.m_MslSize = iblc_preview_frag_msl_SIZE;
        fragment.m_Mappings = iblc_preview_frag_bindings;
#endif
        const ProgramAttribute attributes[] = { { "position", dmGraphics::ShaderDesc::SHADER_TYPE_VEC3 } };
        const ProgramConstant constants[] = { { "display", 1 }, { "material_params", 1 }, { "diffuse_sh", 9 } };
        const ProgramTexture textures[] = {
            { "environment", "environment_sampler", dmGraphics::ShaderDesc::SHADER_TYPE_TEXTURE_CUBE },
            { "irradiance", "irradiance_sampler", dmGraphics::ShaderDesc::SHADER_TYPE_TEXTURE_CUBE },
            { "brdf_lut", "brdf_sampler", dmGraphics::ShaderDesc::SHADER_TYPE_TEXTURE2D },
        };
        return NewRasterProgram(graphics, backend, vertex, fragment, attributes, 1, constants, 3, 3, textures, 3);
#else
        return 0;
#endif
    }

    struct PreviewResources
    {
        dmGraphics::HContext           m_Graphics;
        dmGraphics::HProgram           m_Program;
        dmGraphics::HTexture           m_Environment;
        dmGraphics::HTexture           m_Irradiance;
        dmGraphics::HTexture           m_Brdf;
        uint32_t                       m_MipCount;
        dmVMath::Vector4               m_DiffuseSH[9];
        dmGraphics::HVertexBuffer      m_Vertices;
        dmGraphics::HIndexBuffer       m_Indices;
        dmGraphics::HVertexDeclaration m_Declaration;
        dmGraphics::HRenderTarget      m_Capture;
        uint32_t                       m_IndexCount;
        PreviewResources(dmGraphics::HContext graphics)
        : m_Graphics(graphics), m_Program(0), m_Environment(0), m_Irradiance(0), m_Brdf(0), m_MipCount(1), m_Vertices(0), m_Indices(0), m_Declaration(0), m_Capture(0), m_IndexCount(0)
        {
        }

        ~PreviewResources()
        {
            if (m_Capture)
            {
                dmGraphics::DeleteRenderTarget(m_Graphics, m_Capture);
            }

            if (m_Declaration)
            {
                dmGraphics::DeleteVertexDeclaration(m_Declaration);
            }

            if (m_Indices)
            {
                dmGraphics::DeleteIndexBuffer(m_Indices);
            }

            if (m_Vertices)
            {
                dmGraphics::DeleteVertexBuffer(m_Vertices);
            }

            if (m_Irradiance && m_Irradiance != m_Environment)
            {
                dmGraphics::DeleteTexture(m_Graphics, m_Irradiance);
            }

            if (m_Brdf)
            {
                dmGraphics::DeleteTexture(m_Graphics, m_Brdf);
            }

            if (m_Environment)
            {
                dmGraphics::DeleteTexture(m_Graphics, m_Environment);
            }

            if (m_Program)
            {
                dmGraphics::DeleteProgram(m_Graphics, m_Program);
            }
        }

    };

    static bool CreateSphere(PreviewResources& resources)
    {
        using namespace dmGraphics;
        const uint32_t rings = 48, segments = 96;
        dmArray<float> vertices;
        vertices.SetCapacity((rings + 1) * (segments + 1) * 3);
        for (uint32_t y = 0; y <= rings; ++y)
        {
            float theta = y * 3.14159265359f / rings;
            for (uint32_t x = 0; x <= segments; ++x)
            {
                float phi = x * 6.28318530718f / segments;
                vertices.Push(sinf(theta) * cosf(phi));
                vertices.Push(cosf(theta));
                vertices.Push(sinf(theta) * sinf(phi));
            }
        }

        dmArray<uint16_t> indices;
        indices.SetCapacity(rings * segments * 6);
        for (uint32_t y = 0; y < rings; ++y)
        {
            for (uint32_t x = 0; x < segments; ++x)
            {
                uint16_t a = y * (segments + 1) + x;
                uint16_t b = a + segments + 1;
                indices.Push(a);
                indices.Push(b);
                indices.Push(a + 1);
                indices.Push(a + 1);
                indices.Push(b);
                indices.Push(b + 1);
            }
        }

        resources.m_IndexCount = indices.Size();
        resources.m_Vertices = NewVertexBuffer(resources.m_Graphics, vertices.Size() * sizeof(float), vertices.Begin(), BUFFER_USAGE_STATIC_DRAW);
        resources.m_Indices = NewIndexBuffer(resources.m_Graphics, indices.Size() * sizeof(uint16_t), indices.Begin(), BUFFER_USAGE_STATIC_DRAW);
        HVertexStreamDeclaration streams = NewVertexStreamDeclaration(resources.m_Graphics);
        AddVertexStream(streams, "position", 3, TYPE_FLOAT, false);
        resources.m_Declaration = NewVertexDeclaration(resources.m_Graphics, streams);
        DeleteVertexStreamDeclaration(streams);
        return resources.m_Vertices && resources.m_Indices && resources.m_Declaration;
    }

    static const Image* FindImage(const BakeResult& baked, OutputType type, uint32_t mip, CubeFace face)
    {
        for (uint32_t i = 0; i < baked.m_ImageCount; ++i)
        {
            const BakeImage& output = baked.m_Images[i];
            if (output.m_Type == type && output.m_MipLevel == mip && output.m_Face == face)
            {
                return &output.m_Image;
            }
        }

        return 0;
    }

    static dmGraphics::HTexture UploadCube(dmGraphics::HContext graphics, const BakeResult& baked, OutputType type, uint32_t* mip_count)
    {
        using namespace dmGraphics;
        const Image* first = FindImage(baked, type, 0, CUBE_FACE_POSITIVE_X);
        if (!first)
        {
            return 0;
        }

        *mip_count = 1;
        while (FindImage(baked, type, *mip_count, CUBE_FACE_POSITIVE_X))
        {
            ++*mip_count;
        }

        TextureCreationParams creation;
        creation.m_Type = TEXTURE_TYPE_CUBE_MAP;
        creation.m_Width = creation.m_Height = first->m_Width;
        creation.m_MipMapCount = *mip_count;
        HTexture texture = NewTexture(graphics, creation);
        if (!texture)
        {
            return 0;
        }

        dmArray<float> pixels;
        pixels.SetCapacity(first->m_DataSize / sizeof(float) * 6);
        for (uint32_t mip = 0; mip < *mip_count; ++mip)
        {
            const Image* image = FindImage(baked, type, mip, CUBE_FACE_POSITIVE_X);
            pixels.SetSize(image->m_DataSize / sizeof(float) * 6);
            for (uint32_t face = 0; face < 6; ++face)
            {
                const Image* source = FindImage(baked, type, mip, (CubeFace)face);
                if (!source || source->m_DataSize != image->m_DataSize)
                {
                    DeleteTexture(graphics, texture);
                    return 0;
                }

                memcpy(pixels.Begin() + face * image->m_DataSize / sizeof(float), source->m_Data, image->m_DataSize);
            }

            TextureParams upload;
            upload.m_Width = upload.m_Height = image->m_Width;
            upload.m_MipMap = mip;
            upload.m_Format = TEXTURE_FORMAT_RGBA32F;
            upload.m_LayerCount = 6;
            upload.m_DataSize = image->m_DataSize;
            upload.m_Data = pixels.Begin();
            upload.m_MinFilter = *mip_count > 1 ? TEXTURE_FILTER_NEAREST_MIPMAP_NEAREST : TEXTURE_FILTER_NEAREST;
            upload.m_MagFilter = TEXTURE_FILTER_NEAREST;
            upload.m_UWrap = upload.m_VWrap = upload.m_WWrap = TEXTURE_WRAP_CLAMP_TO_EDGE;
            SetTexture(graphics, texture, upload);
        }

        return texture;
    }

    static dmGraphics::HTexture UploadBrdf(dmGraphics::HContext graphics, const BakeResult& baked, bool reflection)
    {
        using namespace dmGraphics;
        float dummy[] = { 1, 0, 0, 1 };
        Image fallback;
        fallback.m_Width = fallback.m_Height = 1;
        fallback.m_DataSize = sizeof(dummy);
        fallback.m_Data = dummy;
        const Image* image = reflection ? &fallback : FindImage(baked, OUTPUT_BRDF_LUT, 0, CUBE_FACE_COUNT);
        if (!image)
        {
            return 0;
        }

        TextureCreationParams creation;
        creation.m_Width = image->m_Width;
        creation.m_Height = image->m_Height;
        creation.m_MipMapCount = 1;
        HTexture texture = NewTexture(graphics, creation);
        if (!texture)
        {
            return 0;
        }

        TextureParams upload;
        upload.m_Width = image->m_Width;
        upload.m_Height = image->m_Height;
        upload.m_Data = image->m_Data;
        upload.m_DataSize = image->m_DataSize;
        upload.m_LayerCount = 1;
        upload.m_Format = TEXTURE_FORMAT_RGBA32F;
        upload.m_MinFilter = upload.m_MagFilter = TEXTURE_FILTER_NEAREST;
        upload.m_UWrap = upload.m_VWrap = TEXTURE_WRAP_CLAMP_TO_EDGE;
        SetTexture(graphics, texture, upload);
        return texture;
    }

    static void DrawSphere(PreviewResources& resources, uint32_t width, uint32_t height, float y_sign, const PreviewSettings& settings)
    {
        using namespace dmGraphics;
        dmGraphics::HContext graphics = resources.m_Graphics;
        SetViewport(graphics, 0, 0, width, height);
        SetColorMask(graphics, true, true, true, true);
        SetDepthMask(graphics, true);
        EnableState(graphics, STATE_DEPTH_TEST);
        SetDepthFunc(graphics, COMPARE_FUNC_LEQUAL);
        DisableState(graphics, STATE_BLEND);
        DisableState(graphics, STATE_CULL_FACE);
        DisableState(graphics, STATE_STENCIL_TEST);
        DisableState(graphics, STATE_SCISSOR_TEST);
        Clear(graphics, BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT, 40, 40, 40, 255, 1.0f, 0);
        EnableProgram(graphics, resources.m_Program);
        dmVMath::Vector4 display((float)width / height, y_sign, settings.m_Exposure, settings.m_UseSH ? 1.0f : 0.0f);
        SetConstantV4(graphics, &display, 1, FindUniformLocation(resources.m_Program, "display"));
        dmVMath::Vector4 material(settings.m_Metallic, settings.m_Roughness, (float)resources.m_MipCount - 1, settings.m_Reflection ? 1.0f : 0.0f);
        SetConstantV4(graphics, &material, 1, FindUniformLocation(resources.m_Program, "material_params"));
        SetConstantV4(graphics, resources.m_DiffuseSH, 9, FindUniformLocation(resources.m_Program, "diffuse_sh"));
        EnableTexture(graphics, 1, 0, resources.m_Irradiance);
        SetSampler(graphics, FindUniformLocation(resources.m_Program, "irradiance"), 1);
        EnableTexture(graphics, 2, 0, resources.m_Brdf);
        SetSampler(graphics, FindUniformLocation(resources.m_Program, "brdf_lut"), 2);
        EnableTexture(graphics, 0, 0, resources.m_Environment);
        SetSampler(graphics, FindUniformLocation(resources.m_Program, "environment"), 0);
        EnableVertexBuffer(graphics, resources.m_Vertices, 0);
        EnableVertexDeclaration(graphics, resources.m_Declaration, 0, 0, resources.m_Program);
        DrawElements(graphics, PRIMITIVE_TRIANGLES, 0, resources.m_IndexCount, TYPE_UNSIGNED_SHORT, resources.m_Indices, 1);
        DisableVertexDeclaration(graphics, resources.m_Declaration);
        DisableVertexBuffer(graphics, resources.m_Vertices);
        DisableTexture(graphics, 0, resources.m_Environment);
        DisableTexture(graphics, 1, resources.m_Irradiance);
        DisableTexture(graphics, 2, resources.m_Brdf);
        DisableProgram(graphics);
    }

    Result Preview(HContext context, const BakeResult& baked, const PreviewSettings& settings)
    {
        using namespace dmGraphics;
        Result valid = ValidateContext(context);
        if (valid != RESULT_OK)
        {
            return valid;
        }

        if (baked.m_ImageCount < 6)
        {
            return RESULT_INVALID_ARGUMENT;
        }

        dmGraphics::HContext graphics = GetGraphicsContext(context);
        PreviewResources resources(graphics);
        resources.m_Program = NewPreviewProgram(graphics, GetBackend(context));
        resources.m_Environment = UploadCube(graphics, baked, settings.m_Reflection ? OUTPUT_ENVIRONMENT : OUTPUT_SPECULAR, &resources.m_MipCount);
        for (uint32_t i = 0; i < 9; ++i)
        {
            const float* rgb = baked.m_DiffuseSH + i * 3;
            resources.m_DiffuseSH[i] = dmVMath::Vector4(rgb[0], rgb[1], rgb[2], 0);
        }

        uint32_t diffuse_mips;
        resources.m_Irradiance = (settings.m_Reflection || settings.m_UseSH) ? resources.m_Environment : UploadCube(graphics, baked, OUTPUT_IRRADIANCE, &diffuse_mips);
        resources.m_Brdf = UploadBrdf(graphics, baked, settings.m_Reflection);
        if (!resources.m_Program || !resources.m_Environment || !resources.m_Irradiance || !resources.m_Brdf || !CreateSphere(resources))
        {
            return RESULT_GRAPHICS_ERROR;
        }

        const uint32_t capture_width = 800, capture_height = 600;
        if (settings.m_Capture)
        {
            RenderTargetCreationParams target;
            target.m_ColorBufferCreationParams[0].m_Width = target.m_ColorBufferParams[0].m_Width = capture_width;
            target.m_ColorBufferCreationParams[0].m_Height = target.m_ColorBufferParams[0].m_Height = capture_height;
            target.m_ColorBufferParams[0].m_Format = TEXTURE_FORMAT_RGBA32F;
            target.m_ColorBufferLoadOps[0] = ATTACHMENT_OP_CLEAR;
            target.m_ColorBufferStoreOps[0] = ATTACHMENT_OP_STORE;
            target.m_DepthBufferCreationParams.m_Width = target.m_DepthBufferParams.m_Width = capture_width;
            target.m_DepthBufferCreationParams.m_Height = target.m_DepthBufferParams.m_Height = capture_height;
            target.m_DepthBufferParams.m_Format = TEXTURE_FORMAT_DEPTH;
            target.m_SampleCount = 1;
            resources.m_Capture = NewRenderTarget(graphics, BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT, target);
            if (!resources.m_Capture)
            {
                return RESULT_GRAPHICS_ERROR;
            }
        }

        HWindow window = GetPlatformWindow(context);
        dmPlatform::SetWindowTitle(window, settings.m_Reflection ? "Defold IBL - environment reflection" : "Defold IBL - PBR sphere");
        dmPlatform::ShowWindow(window);
        SetSwapInterval(graphics, 1);
        uint32_t frame = 0;
        Result result = RESULT_OK;
        while ((!settings.m_FrameCount || frame < settings.m_FrameCount) && UpdateContext(context))
        {
            if (dmPlatform::GetWindowStateParam(window, WINDOW_STATE_ICONIFIED))
            {
                dmTime::Sleep(10000);
                continue;
            }

            uint32_t width = dmPlatform::GetWindowWidth(window), height = dmPlatform::GetWindowHeight(window);
            if (!width || !height)
            {
                continue;
            }

            BeginFrame(graphics);
            if (settings.m_Capture && frame == 0)
            {
                SetRenderTarget(graphics, resources.m_Capture, RenderTargetBindingParams());
                DrawSphere(resources, capture_width, capture_height, -1, settings);
                Image image;
                image.m_Width = capture_width;
                image.m_Height = capture_height;
                image.m_DataSize = capture_width * capture_height * 16;
                image.m_Data = (float*)malloc(image.m_DataSize);
                if (!image.m_Data)
                {
                    result = RESULT_OUT_OF_MEMORY;
                }
                else if (ReadPixels(graphics, 0, 0, capture_width, capture_height, TEXTURE_FORMAT_RGBA32F, image.m_Data, image.m_DataSize) != READ_PIXELS_OK)
                {
                    result = RESULT_GRAPHICS_ERROR;
                }
                else
                {
                    result = WritePNG(settings.m_Capture, image);
                }

                FreeImage(&image);
            }

            SetRenderTarget(graphics, 0, RenderTargetBindingParams());
            DrawSphere(resources, width, height, 1, settings);
            Flip(graphics);
            ++frame;
            if (result != RESULT_OK)
            {
                break;
            }
        }

        return result;
    }

}
