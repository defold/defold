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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ddf/ddf.h>
#include <dlib/array.h>
#include <dlib/dstrings.h>
#include <dlib/log.h>
#include <dlib/math.h>
#include <dlib/sys.h>
#include <dlib/time.h>
#include <platform/window.hpp>
#include "test_app_graphics.h"
#include "read_pixels_tests.h"
#include "graphics_capture_shaders.h"
#if defined(DM_TEST_APP_GRAPHICS_HAS_VULKAN)
#include "vulkan_depth_test.h"
#endif

#define STB_IMAGE_WRITE_STATIC
#define STBIWDEF static inline
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

using namespace dmGraphics;

enum CaptureRectangle
{
    RECT_BASIC_MASK,
    RECT_BASIC_FILL,
    RECT_ORANGE,
    RECT_GREEN,
    RECT_BLUE,
    RECT_YELLOW,
    RECT_NESTED_OUTER,
    RECT_NESTED_CHILD,
    RECT_NESTED_INNER,
    RECT_BITS_LEFT,
    RECT_BITS_RIGHT,
    RECT_BITS_LOW_READ,
    RECT_BITS_HIGH_READ,
    RECT_DEPTH_OCCLUDER,
    RECT_DEPTH_NEAR,
    RECT_DEPTH_FAR,
    RECT_DEPTH_STENCIL_FAIL,
    RECT_FACE_FRONT,
    RECT_FACE_BACK,
    RECT_FACE_COMPARE_FRONT,
    RECT_FACE_COMPARE_BACK,
    RECT_FULLSCREEN_WHITE,
    RECT_OP_FIRST,
};

struct CaptureVertex
{
    float m_Position[3];
    float m_Color[3];
};

struct CaptureRectangleData
{
    uint32_t m_Left;
    uint32_t m_Top;
    uint32_t m_Right;
    uint32_t m_Bottom;
    float    m_Depth;
    uint8_t  m_Red;
    uint8_t  m_Green;
    uint8_t  m_Blue;
    bool     m_Clockwise;
};

struct CaptureBackend
{
    const char*        m_Name;
    AdapterFamily      m_Family;
    WindowsGraphicsApi m_Api;
};

struct CaptureResources
{
    HRenderTarget      m_Target;
    HProgram           m_Program;
    HVertexBuffer      m_Vertices;
    HVertexDeclaration m_Declaration;
    HTexture           m_Texture;
    HUniformLocation   m_TextureLocation;
};

struct CaptureContext
{
    HWindow     m_Window;
    HContext    m_Context;
    HJobContext m_JobContext;
    bool        m_WindowOpened;
    bool        m_WindowClosed;
};

struct CaptureStencilOperation
{
    StencilOp m_Operation;
    uint8_t   m_Initial;
    uint8_t   m_Expected;
};

static const uint32_t CAPTURE_SIZE = 256;
static const uint32_t CAPTURE_MIP_COUNT = 9; // 256x256 through 1x1.
static const uint32_t CAPTURE_BYTES = CAPTURE_SIZE * CAPTURE_SIZE * 4;
static const uint32_t CAPTURE_BUFFERS = BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT;

// Each case renders to an offscreen target. run_graphics_images.py compares its
// PNG with a reviewed reference; the comments below describe the expected image.
static const char* CAPTURE_CASES[] = {
    "clear",
    "triangle",
    "stencil",
    "stencil_nested",
    "stencil_masks",
    "stencil_ops",
    "stencil_depth",
    "stencil_faces",
    "cubemap",
#define TEXTURE_FORMAT_CASE(suffix, format, width, height, bytes) "texture_" #suffix,
#include "texture_formats/formats.inc"
#undef TEXTURE_FORMAT_CASE
};

struct CaptureTextureFormat
{
    const char*   m_Case;
    const char*   m_Suffix;
    TextureFormat m_Format;
};

static const CaptureTextureFormat CAPTURE_TEXTURE_FORMATS[] = {
#define TEXTURE_FORMAT_CASE(suffix, format, width, height, bytes) \
    { "texture_" #suffix, #suffix, TEXTURE_FORMAT_##format },
#include "texture_formats/formats.inc"
#undef TEXTURE_FORMAT_CASE
};

static const CaptureTextureFormat* FindCaptureTextureFormat(const char* name)
{
    for (uint32_t i = 0; name && i < DM_ARRAY_SIZE(CAPTURE_TEXTURE_FORMATS); ++i)
    {
        if (strcmp(name, CAPTURE_TEXTURE_FORMATS[i].m_Case) == 0)
        {
            return &CAPTURE_TEXTURE_FORMATS[i];
        }
    }
    return 0;
}

static void CaptureTextureUploadComplete(HTexture, void* user_data)
{
    *(bool*)user_data = true;
}

static void UploadCaptureTextureAsync(HContext context, HJobContext jobs, HTexture texture, const TextureParams& upload)
{
    bool complete = false;
    SetTextureAsync(context, texture, upload, CaptureTextureUploadComplete, &complete);
    while (!complete)
    {
        JobSystemUpdate(jobs, 0);
    }
}

static HTexture CreateCaptureTexture(HContext context, const CaptureTextureFormat& format, HJobContext jobs)
{
    char path[1024];
    dmSnPrintf(path, sizeof(path), "%s/testimage.%s", DM_TEST_TEXTURE_FORMATS_DIR, format.m_Suffix);
    FILE* file = fopen(path, "rb");
    if (!file)
    {
        dmLogError("Cannot open texture fixture: %s", path);
        return 0;
    }

    uint32_t data_size = 0;
    for (uint32_t mip = 0; mip < CAPTURE_MIP_COUNT; ++mip)
    {
        uint32_t size = CAPTURE_SIZE >> mip;
        data_size += GetTextureFormatDataSize(format.m_Format, size, size);
    }

    uint8_t* data = (uint8_t*)malloc(data_size);
    bool     loaded = fread(data, 1, data_size, file) == data_size && fgetc(file) == EOF;
    fclose(file);
    HTexture texture = 0;
    if (loaded)
    {
        TextureCreationParams creation;
        creation.m_Width = CAPTURE_SIZE;
        creation.m_Height = CAPTURE_SIZE;
        creation.m_MipMapCount = CAPTURE_MIP_COUNT;
        texture = NewTexture(context, creation);
        uint32_t offset = 0;
        for (uint32_t mip = 0; texture && mip < CAPTURE_MIP_COUNT; ++mip)
        {
            TextureParams params;
            params.m_MipMap = mip;
            params.m_Width = params.m_Height = CAPTURE_SIZE >> mip;
            params.m_Format = format.m_Format;
            params.m_Data = data + offset;
            params.m_DataSize = GetTextureFormatDataSize(format.m_Format, params.m_Width, params.m_Height);
            offset += params.m_DataSize;
            // Keep the native fixture bytes alive until the upload completes.
            if (jobs)
            {
                UploadCaptureTextureAsync(context, jobs, texture, params);
            }
            else
            {
                SetTexture(context, texture, params);
            }
        }

        if (texture)
        {
            // Bind the same mip sampler for synchronous and worker uploads, as a material does.
            SetTextureParams(context, texture, TEXTURE_FILTER_NEAREST_MIPMAP_NEAREST, TEXTURE_FILTER_NEAREST,
                             TEXTURE_WRAP_CLAMP_TO_EDGE, TEXTURE_WRAP_CLAMP_TO_EDGE, 1.0f);
        }
    }
    else
    {
        dmLogError("Texture fixture has an unexpected size: %s (expected %u bytes)", path, data_size);
    }
    free(data);
    return texture;
}

static const CaptureBackend CAPTURE_BACKENDS[] = {
    { "dx12", ADAPTER_FAMILY_DIRECTX, WINDOW_GRAPHICS_API_DIRECTX },
    { "metal", ADAPTER_FAMILY_METAL, WINDOW_GRAPHICS_API_METAL },
    { "opengl", ADAPTER_FAMILY_OPENGL, WINDOW_GRAPHICS_API_OPENGL },
    { "vulkan", ADAPTER_FAMILY_VULKAN, WINDOW_GRAPHICS_API_VULKAN },
    { "webgpu", ADAPTER_FAMILY_WEBGPU, WINDOW_GRAPHICS_API_WEBGPU },
};

// Pixel coordinates are top-down. Depth is normalized to [0, 1] by every shader.
static const CaptureRectangleData CAPTURE_RECTANGLES[] = {
    { 64, 48, 160, 160, 0, 255, 255, 255, false },
    { 32, 32, 224, 208, 0, 223, 96, 32, false },
    { 16, 16, 240, 240, 0, 223, 96, 32, false },
    { 16, 16, 240, 240, 0, 32, 191, 96, false },
    { 16, 16, 240, 240, 0, 32, 96, 223, false },
    { 16, 16, 240, 240, 0, 223, 191, 32, false },
    { 32, 32, 192, 208, 0, 255, 255, 255, false },
    { 96, 64, 224, 176, 0, 255, 255, 255, false },
    { 128, 96, 208, 144, 0, 255, 255, 255, false },
    { 32, 32, 144, 224, 0, 255, 255, 255, false },
    { 96, 64, 224, 192, 0, 255, 255, 255, false },
    { 16, 112, 240, 128, 0, 223, 32, 191, false },
    { 16, 144, 240, 160, 0, 32, 191, 223, false },
    { 96, 32, 160, 224, 0.25f, 255, 255, 255, false },
    { 32, 64, 224, 112, 0.125f, 255, 255, 255, false },
    { 32, 144, 224, 192, 0.75f, 255, 255, 255, false },
    { 32, 208, 224, 224, 0.75f, 255, 255, 255, false },
    { 32, 32, 112, 112, 0, 223, 96, 32, false },
    { 144, 32, 224, 112, 0, 32, 191, 223, true },
    { 32, 144, 112, 224, 0, 223, 32, 191, false },
    { 144, 144, 224, 224, 0, 32, 191, 96, true },
    { 0, 0, CAPTURE_SIZE, CAPTURE_SIZE, 0, 255, 255, 255, false },
    { 24, 24, 72, 72, 0, 32, 191, 96, false },
    { 96, 24, 144, 72, 0, 32, 191, 96, false },
    { 168, 24, 216, 72, 0, 32, 191, 96, false },
    { 24, 96, 72, 144, 0, 32, 191, 96, false },
    { 96, 96, 144, 144, 0, 32, 191, 96, false },
    { 168, 96, 216, 144, 0, 32, 191, 96, false },
    { 24, 168, 72, 216, 0, 32, 191, 96, false },
    { 96, 168, 144, 216, 0, 32, 191, 96, false },
    { 168, 168, 216, 216, 0, 32, 191, 96, false },
};

static void MakeRectangleVertices(const CaptureRectangleData& rectangle, CaptureVertex* vertices)
{
    const uint32_t x[] = { rectangle.m_Left, rectangle.m_Right, rectangle.m_Left, rectangle.m_Right, rectangle.m_Right, rectangle.m_Left };
    const uint32_t y[] = { rectangle.m_Bottom, rectangle.m_Bottom, rectangle.m_Top, rectangle.m_Bottom, rectangle.m_Top, rectangle.m_Top };
    for (uint32_t i = 0; i < 6; ++i)
    {
        uint32_t corner = rectangle.m_Clockwise ? (i / 3) * 3 + (2 - i % 3) : i;
        vertices[i].m_Position[0] = x[corner] * (2.0f / CAPTURE_SIZE) - 1.0f;
        vertices[i].m_Position[1] = 1.0f - y[corner] * (2.0f / CAPTURE_SIZE);
        vertices[i].m_Position[2] = rectangle.m_Depth;
        vertices[i].m_Color[0] = rectangle.m_Red / 255.0f;
        vertices[i].m_Color[1] = rectangle.m_Green / 255.0f;
        vertices[i].m_Color[2] = rectangle.m_Blue / 255.0f;
    }
}

static void DrawRectangle(HContext context, uint32_t rectangle)
{
    Draw(context, PRIMITIVE_TRIANGLES, 3 + 6 * rectangle, 6, 1);
}

static HTexture CreateCaptureCubemap(HContext context)
{
    const uint32_t size = 16;
    // Upload order: +X, -X, +Y, -Y, +Z, -Z. Labels and unequal corner
    // markers make face swaps, rotation and mirroring visible in the cross.
    const uint8_t colors[6][3] = {
        { 208, 64, 64 },
        { 64, 176, 96 },
        { 72, 104, 208 },
        { 208, 176, 48 },
        { 48, 176, 192 },
        { 176, 64, 192 },
    };
    const uint8_t signs[2][5] = { { 2, 2, 7, 2, 2 }, { 0, 0, 7, 0, 0 } };
    const uint8_t axes[3][5] = { { 5, 5, 2, 5, 5 }, { 5, 5, 2, 2, 2 }, { 7, 1, 2, 4, 7 } };
    uint8_t       pixels[6 * size * size * 4];
    for (uint32_t face = 0; face < 6; ++face)
    {
        for (uint32_t y = 0; y < size; ++y)
        {
            for (uint32_t x = 0; x < size; ++x)
            {
                bool border = x == 0 || y == 0 || x == size - 1 || y == size - 1;
                bool dark = border || (x >= 11 && x <= 13 && y >= 12 && y <= 13);
                bool white = (y == 2 && x >= 2 && x <= 5) || (x == 2 && y >= 2 && y <= 4);
                if (y >= 6 && y < 11)
                {
                    if (x >= 4 && x < 7)
                    {
                        white = (signs[face % 2][y - 6] & (1 << (6 - x))) != 0;
                    }
                    if (x >= 8 && x < 11)
                    {
                        white = (axes[face / 2][y - 6] & (1 << (10 - x))) != 0;
                    }
                }
                uint8_t* pixel = pixels + ((face * size + y) * size + x) * 4;
                for (uint32_t channel = 0; channel < 3; ++channel)
                {
                    if (white)
                    {
                        pixel[channel] = 255;
                    }
                    else if (dark)
                    {
                        pixel[channel] = 24;
                    }
                    else
                    {
                        pixel[channel] = colors[face][channel];
                    }
                }
                pixel[3] = 255;
            }
        }
    }
    TextureCreationParams creation;
    creation.m_Type = TEXTURE_TYPE_CUBE_MAP;
    creation.m_Width = size;
    creation.m_Height = size;
    creation.m_LayerCount = 6;

    HTexture texture = NewTexture(context, creation);
    if (!texture)
    {
        return 0;
    }

    TextureParams params;
    params.m_Width = size;
    params.m_Height = size;
    params.m_Depth = 1;
    params.m_LayerCount = 6;
    params.m_Format = TEXTURE_FORMAT_RGBA;
    params.m_Data = pixels;
    params.m_DataSize = size * size * 4; // Per face; the upload contains all six faces.
    params.m_MinFilter = TEXTURE_FILTER_NEAREST;
    params.m_MagFilter = TEXTURE_FILTER_NEAREST;
    SetTexture(context, texture, params);
    return texture;
}

static HVertexBuffer CreateCubemapVertices(HContext context)
{
    // +Y above +Z, -Y below; middle row -X, +Z, +X, -Z.
    const uint32_t columns[] = { 2, 0, 1, 1, 1, 3 };
    const uint32_t rows[] = { 1, 1, 0, 2, 1, 1 };
    CaptureVertex  vertices[6 * 6];
    for (uint32_t face = 0; face < 6; ++face)
    {
        uint32_t             left = 32 + 48 * columns[face];
        uint32_t             top = 56 + 48 * rows[face];
        CaptureRectangleData rectangle = { left, top, left + 48, top + 48, 0, 0, 0, 0, false };
        MakeRectangleVertices(rectangle, vertices + face * 6);
        for (uint32_t corner = 0; corner < 6; ++corner)
        {
            CaptureVertex& vertex = vertices[face * 6 + corner];
            float          s = ((vertex.m_Position[0] + 1) * (CAPTURE_SIZE / 2) - left) / 24 - 1;
            float          t = ((1 - vertex.m_Position[1]) * (CAPTURE_SIZE / 2) - top) / 24 - 1;
            const float    directions[6][3] = {
                { 1, -t, -s },
                { -1, -t, s },
                { s, 1, t },
                { s, -1, -t },
                { s, -t, 1 },
                { -s, -t, -1 },
            };
            // The second stream carries sampling direction for this program.
            memcpy(vertex.m_Color, directions[face], sizeof(vertex.m_Color));
        }
    }
    return NewVertexBuffer(context, sizeof(vertices), vertices, BUFFER_USAGE_STATIC_DRAW);
}

static bool MakeCaptureParent(const char* filename)
{
    char path[1024];
    if (dmStrlCpy(path, filename, sizeof(path)) >= sizeof(path))
    {
        return false;
    }
    for (char* cursor = path + 1; *cursor; ++cursor)
    {
        if (*cursor != '/' && *cursor != '\\')
        {
            continue;
        }
        char separator = *cursor;
        *cursor = 0;
        dmSys::Result result = dmSys::Mkdir(path, 0755);
        *cursor = separator;
        if (result != dmSys::RESULT_OK && result != dmSys::RESULT_EXIST)
        {
            return false;
        }
    }
    return true;
}

static const char* GetCaptureTextureName(AdapterFamily family, bool cubemap)
{
    if (family == ADAPTER_FAMILY_OPENGL)
    {
        // shaderc combines the separate texture and sampler for GLSL 330.
        return cubemap ? "SPIRV_Cross_Combinedcubemapcube_sampler" : "SPIRV_Cross_Combinedtest_texturetest_sampler";
    }
    return cubemap ? "cubemap" : "test_texture";
}

enum CaptureProgram
{
    CAPTURE_PROGRAM_COLOR,
    CAPTURE_PROGRAM_CUBEMAP,
    CAPTURE_PROGRAM_TEXTURE_2D,
    CAPTURE_PROGRAM_MRT,
    CAPTURE_PROGRAM_COUNT,
};

struct CaptureShaderSource
{
    uint8_t* m_Data;
    uint32_t m_Size;
};

struct CaptureShaderSet
{
    ShaderDesc::Language m_Language;
    CaptureShaderSource  m_Vertex;
    CaptureShaderSource  m_Fragments[CAPTURE_PROGRAM_COUNT];
};

#define CAPTURE_SOURCE(name) { name, name##_SIZE }
static const CaptureShaderSet CAPTURE_SHADER_SETS[] = {
    { ShaderDesc::LANGUAGE_GLSL_SM330, CAPTURE_SOURCE(capture_vp),
      { CAPTURE_SOURCE(capture_fp), CAPTURE_SOURCE(capture_cube_fp), CAPTURE_SOURCE(capture_texture_fp), CAPTURE_SOURCE(capture_mrt_fp) } },
    { ShaderDesc::LANGUAGE_MSL_22, CAPTURE_SOURCE(capture_vp_msl),
      { CAPTURE_SOURCE(capture_fp_msl), CAPTURE_SOURCE(capture_cube_fp_msl), CAPTURE_SOURCE(capture_texture_fp_msl), CAPTURE_SOURCE(capture_mrt_fp_msl) } },
    { ShaderDesc::LANGUAGE_WGSL, CAPTURE_SOURCE(capture_vp_wgsl),
      { CAPTURE_SOURCE(capture_fp_wgsl), CAPTURE_SOURCE(capture_cube_fp_wgsl), CAPTURE_SOURCE(capture_texture_fp_wgsl), CAPTURE_SOURCE(capture_mrt_fp_wgsl) } },
#if defined(DM_TEST_APP_GRAPHICS_HAS_VULKAN)
    {
        ShaderDesc::LANGUAGE_SPIRV, CAPTURE_SOURCE(capture_vert_spv),
        { CAPTURE_SOURCE(capture_frag_spv), CAPTURE_SOURCE(capture_cube_frag_spv), CAPTURE_SOURCE(capture_texture_frag_spv), CAPTURE_SOURCE(capture_mrt_frag_spv) }
    },
#endif
};
#if defined(DM_TEST_APP_GRAPHICS_HAS_DX12)
static const CaptureShaderSource CAPTURE_DX12_PROGRAMS[CAPTURE_PROGRAM_COUNT] = {
    CAPTURE_SOURCE(capture_color_spc), CAPTURE_SOURCE(capture_cube_spc),
    CAPTURE_SOURCE(capture_texture_spc), CAPTURE_SOURCE(capture_mrt_spc)
};
#endif
#undef CAPTURE_SOURCE

static HProgram NewCaptureProgramFromDesc(HContext context, ShaderDesc* desc)
{
    char error[1024] = {};
    HProgram program = NewProgram(context, desc, error, sizeof(error));
    if (!program)
    {
        dmLogError("Capture program creation failed: %s", error);
    }

    return program;
}

static HProgram NewCaptureProgram(HContext context, AdapterFamily family, CaptureProgram type)
{
#if defined(DM_TEST_APP_GRAPHICS_HAS_DX12)
    if (family == ADAPTER_FAMILY_DIRECTX)
    {
        const CaptureShaderSource& source = CAPTURE_DX12_PROGRAMS[type];
        ShaderDesc* desc = 0;
        dmDDF::Result result = dmDDF::LoadMessage(source.m_Data, source.m_Size, &desc);
        if (result != dmDDF::RESULT_OK)
        {
            dmLogError("Failed to decode DX12 capture program %d (DDF result %d).", type, result);
            return 0;
        }

        HProgram program = NewCaptureProgramFromDesc(context, desc);
        dmDDF::FreeMessage(desc);
        return program;
    }

#endif

    ShaderDesc desc = {};
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(CAPTURE_SHADER_SETS); ++i)
    {
        const CaptureShaderSet& shaders = CAPTURE_SHADER_SETS[i];
        const CaptureShaderSource& fragment = shaders.m_Fragments[type];
        AddShader(&desc, shaders.m_Language, ShaderDesc::SHADER_TYPE_VERTEX, shaders.m_Vertex.m_Data, shaders.m_Vertex.m_Size);
        AddShader(&desc, shaders.m_Language, ShaderDesc::SHADER_TYPE_FRAGMENT, fragment.m_Data, fragment.m_Size);
    }

    const bool cubemap = type == CAPTURE_PROGRAM_CUBEMAP;
    const bool texture_2d = type == CAPTURE_PROGRAM_TEXTURE_2D;
    // NewProgram copies these borrowed mappings before this function returns.
    ShaderDesc::MSLResourceMapping metal_bindings[2] = {};
    if (cubemap || texture_2d)
    {
        const char*                texture_name = GetCaptureTextureName(family, cubemap);
        const char*                sampler_name = cubemap ? "cube_sampler" : "test_sampler";
        ShaderDesc::ShaderDataType texture_type = cubemap ? ShaderDesc::SHADER_TYPE_TEXTURE_CUBE : ShaderDesc::SHADER_TYPE_TEXTURE2D;
        if (family == ADAPTER_FAMILY_OPENGL)
        {
            texture_type = cubemap ? ShaderDesc::SHADER_TYPE_SAMPLER_CUBE : ShaderDesc::SHADER_TYPE_SAMPLER2D;
        }
        AddShaderResource(&desc, texture_name, texture_type, 0, 0, BINDING_TYPE_TEXTURE, SHADER_STAGE_FLAG_FRAGMENT);
        if (family != ADAPTER_FAMILY_OPENGL)
        {
            AddShaderResource(&desc, sampler_name, ShaderDesc::SHADER_TYPE_SAMPLER, 1, 0, BINDING_TYPE_TEXTURE, SHADER_STAGE_FLAG_FRAGMENT);
            desc.m_Reflection.m_Textures[1].m_Bindinginfo.m_SamplerTextureIndex = 0;
        }

        for (uint32_t i = 0; i < 2; ++i)
        {
            metal_bindings[i].m_NameHash = dmHashString64(i == 0 ? texture_name : sampler_name);
            metal_bindings[i].m_Binding = i;
            metal_bindings[i].m_MslIndex = i;
        }
        for (uint32_t i = 0; i < desc.m_Shaders.m_Count; ++i)
        {
            ShaderDesc::Shader& shader = desc.m_Shaders[i];
            if (shader.m_Language == ShaderDesc::LANGUAGE_MSL_22 && shader.m_ShaderType == ShaderDesc::SHADER_TYPE_FRAGMENT)
            {
                shader.m_MslResourceMapping.m_Data = metal_bindings;
                shader.m_MslResourceMapping.m_Count = 2;
            }
        }
    }

    AddShaderResource(&desc, "position", ShaderDesc::SHADER_TYPE_VEC3, 0, 0, BINDING_TYPE_INPUT, SHADER_STAGE_FLAG_VERTEX);
    AddShaderResource(&desc, "color", ShaderDesc::SHADER_TYPE_VEC3, 1, 0, BINDING_TYPE_INPUT, SHADER_STAGE_FLAG_VERTEX);
    HProgram program = NewCaptureProgramFromDesc(context, &desc);
    DeleteShaderDesc(&desc);

    return program;
}

static bool CreateCaptureResources(HContext context, AdapterFamily family, bool cubemap, const CaptureTextureFormat* texture, CaptureResources* resources)
{
    RenderTargetCreationParams params = {};
    params.m_SampleCount = 1;

    params.m_ColorBufferCreationParams[0].m_Width = CAPTURE_SIZE;
    params.m_ColorBufferCreationParams[0].m_Height = CAPTURE_SIZE;
    params.m_ColorBufferParams[0].m_Width = CAPTURE_SIZE;
    params.m_ColorBufferParams[0].m_Height = CAPTURE_SIZE;
    params.m_ColorBufferParams[0].m_Format = TEXTURE_FORMAT_RGBA;
    params.m_ColorBufferLoadOps[0] = ATTACHMENT_OP_LOAD;
    params.m_ColorBufferStoreOps[0] = ATTACHMENT_OP_STORE;

    params.m_DepthBufferCreationParams.m_Width = CAPTURE_SIZE;
    params.m_DepthBufferCreationParams.m_Height = CAPTURE_SIZE;
    params.m_DepthBufferParams.m_Width = CAPTURE_SIZE;
    params.m_DepthBufferParams.m_Height = CAPTURE_SIZE;
    params.m_DepthBufferParams.m_Format = TEXTURE_FORMAT_DEPTH;

    params.m_StencilBufferCreationParams.m_Width = CAPTURE_SIZE;
    params.m_StencilBufferCreationParams.m_Height = CAPTURE_SIZE;
    params.m_StencilBufferParams.m_Width = CAPTURE_SIZE;
    params.m_StencilBufferParams.m_Height = CAPTURE_SIZE;
    params.m_StencilBufferParams.m_Format = TEXTURE_FORMAT_STENCIL;

    resources->m_Target = NewRenderTarget(context, CAPTURE_BUFFERS, params);
    CaptureProgram program_type = cubemap ? CAPTURE_PROGRAM_CUBEMAP : CAPTURE_PROGRAM_COLOR;
    if (texture)
    {
        program_type = CAPTURE_PROGRAM_TEXTURE_2D;
    }

    resources->m_Program = NewCaptureProgram(context, family, program_type);
    if (!resources->m_Target || !resources->m_Program)
    {
        return false;
    }

    const uint32_t rectangle_count = DM_ARRAY_SIZE(CAPTURE_RECTANGLES);
    CaptureVertex  vertices[3 + 6 * rectangle_count] = {
        { { -0.75f, -0.625f, 0 }, { 1.0f, 0.125f, 0.25f } },
        { { 0.625f, -0.375f, 0 }, { 0.125f, 1.0f, 0.375f } },
        { { -0.25f, 0.75f, 0 }, { 0.25f, 0.375f, 1.0f } },
    };
    for (uint32_t i = 0; i < rectangle_count; ++i)
    {
        MakeRectangleVertices(CAPTURE_RECTANGLES[i], vertices + 3 + 6 * i);
    }
    if (texture)
    {
        // The first quad displays mip 0. A second draw samples each smaller mip
        // in its own column, with the explicit LOD in the third color component.
        const CaptureVertex quad[] = {
            { { -1, -1, 0 }, { 0, 1, 0 } },
            { { 1, -1, 0 }, { 1, 1, 0 } },
            { { -1, 1, 0 }, { 0, 0, 0 } },
            { { 1, -1, 0 }, { 1, 1, 0 } },
            { { 1, 1, 0 }, { 1, 0, 0 } },
            { { -1, 1, 0 }, { 0, 0, 0 } },
        };
        CaptureVertex mip_quads[CAPTURE_MIP_COUNT][6];
        memcpy(mip_quads[0], quad, sizeof(quad));
        for (uint32_t mip = 1; mip < CAPTURE_MIP_COUNT; ++mip)
        {
            for (uint32_t i = 0; i < DM_ARRAY_SIZE(quad); ++i)
            {
                CaptureVertex& vertex = mip_quads[mip][i];
                vertex = quad[i];
                vertex.m_Position[0] = -1.0f + 2.0f * (mip - 1 + vertex.m_Color[0]) / (CAPTURE_MIP_COUNT - 1);
                vertex.m_Color[2] = (float)mip;
            }
        }

        resources->m_Vertices = NewVertexBuffer(context, sizeof(mip_quads), mip_quads, BUFFER_USAGE_STATIC_DRAW);
    }
    else
    {
        resources->m_Vertices = cubemap ? CreateCubemapVertices(context) : NewVertexBuffer(context, sizeof(vertices), vertices, BUFFER_USAGE_STATIC_DRAW);
    }
    if (cubemap || texture)
    {
        resources->m_Texture = cubemap ? CreateCaptureCubemap(context) : CreateCaptureTexture(context, *texture, 0);
        resources->m_TextureLocation = INVALID_UNIFORM_LOCATION;
        for (uint32_t i = 0; i < GetUniformCount(resources->m_Program); ++i)
        {
            Uniform uniform;
            GetUniform(resources->m_Program, i, &uniform);
            if (uniform.m_NameHash == dmHashString64(GetCaptureTextureName(family, cubemap)))
            {
                resources->m_TextureLocation = uniform.m_Location;
            }
        }
        if (!resources->m_Texture || resources->m_TextureLocation == INVALID_UNIFORM_LOCATION)
        {
            dmLogError("Cannot create capture texture or find its shader binding");
            return false;
        }
    }

    HVertexStreamDeclaration streams = NewVertexStreamDeclaration(context);
    AddVertexStream(streams, "position", 3, TYPE_FLOAT, false);
    AddVertexStream(streams, "color", 3, TYPE_FLOAT, false);
    resources->m_Declaration = NewVertexDeclaration(context, streams);
    DeleteVertexStreamDeclaration(streams);
    return resources->m_Target && resources->m_Program && resources->m_Vertices && resources->m_Declaration;
}

static void DeleteCaptureResources(HContext context, CaptureResources* resources)
{
    if (resources->m_Declaration)
    {
        DeleteVertexDeclaration(resources->m_Declaration);
    }
    if (resources->m_Vertices)
    {
        DeleteVertexBuffer(resources->m_Vertices);
    }
    if (resources->m_Program)
    {
        DeleteProgram(context, resources->m_Program);
    }
    if (resources->m_Texture)
    {
        DeleteTexture(context, resources->m_Texture);
    }
    if (resources->m_Target)
    {
        DeleteRenderTarget(context, resources->m_Target);
    }
}

// Reveal a stored stencil value with a colored rectangle without changing it.
// The stencil cases use this to turn otherwise invisible mask errors into pixels.
static void DrawStencilValue(HContext context, uint32_t reference, uint32_t mask, uint32_t rectangle)
{
    SetColorMask(context, true, true, true, true);
    SetStencilMask(context, 0);
    SetStencilFunc(context, COMPARE_FUNC_EQUAL, reference, mask);
    SetStencilOp(context, STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_KEEP);
    DrawRectangle(context, rectangle);
}

// Verifies nested masks clip their children, including child geometry outside the parent.
// Write outer level 1, then increment accepted child pixels to levels 2 and 3.
// Expect nested orange, green and blue regions; color outside a parent exposes
// an incorrect comparison or an increment applied to rejected pixels.
static void RenderNestedStencil(HContext context)
{
    SetStencilFunc(context, COMPARE_FUNC_ALWAYS, 1, 0xff);
    SetStencilOp(context, STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_REPLACE);
    DrawRectangle(context, RECT_NESTED_OUTER);

    // Children extend outside their parents: equality must reject those pixels.
    SetStencilFunc(context, COMPARE_FUNC_EQUAL, 1, 0xff);
    SetStencilOp(context, STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_INCR);
    DrawRectangle(context, RECT_NESTED_CHILD);
    SetStencilFunc(context, COMPARE_FUNC_EQUAL, 2, 0xff);
    DrawRectangle(context, RECT_NESTED_INNER);

    DrawStencilValue(context, 1, 0xff, RECT_ORANGE);
    DrawStencilValue(context, 2, 0xff, RECT_GREEN);
    DrawStencilValue(context, 3, 0xff, RECT_BLUE);
}

// Verifies masked writes preserve other bits and comparisons mask both stored and reference values.
// Start at 0xa0, write low bits on the left and high bits on the right. Expect
// 0xa5 on the left, 0x30 on the right and 0x35 in their overlap, revealed as
// orange, green and blue on yellow. Magenta/cyan strips then check masked reads.
static void RenderStencilMasks(HContext context)
{
    SetStencilFunc(context, COMPARE_FUNC_ALWAYS, 0xa0, 0xff);
    SetStencilOp(context, STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_REPLACE);
    DrawRectangle(context, RECT_YELLOW);

    // Only the low nibble may change: the reference's high bits must be ignored.
    SetStencilMask(context, 0x0f);
    SetStencilFunc(context, COMPARE_FUNC_ALWAYS, 0xf5, 0xff);
    DrawRectangle(context, RECT_BITS_LEFT);

    // Preserve those low bits in the overlap while replacing the high nibble.
    SetStencilMask(context, 0xf0);
    SetStencilFunc(context, COMPARE_FUNC_ALWAYS, 0x30, 0xff);
    DrawRectangle(context, RECT_BITS_RIGHT);

    // A zero write mask must prevent REPLACE from erasing the result.
    SetStencilMask(context, 0);
    SetStencilFunc(context, COMPARE_FUNC_ALWAYS, 0, 0xff);
    DrawRectangle(context, RECT_ORANGE);

    DrawStencilValue(context, 0xa0, 0xff, RECT_YELLOW);
    DrawStencilValue(context, 0xa5, 0xff, RECT_ORANGE);
    DrawStencilValue(context, 0x30, 0xff, RECT_GREEN);
    DrawStencilValue(context, 0x35, 0xff, RECT_BLUE);

    // Both stored value and reference must be masked during comparison.
    DrawStencilValue(context, 0xf5, 0x0f, RECT_BITS_LOW_READ);
    DrawStencilValue(context, 0x3f, 0xf0, RECT_BITS_HIGH_READ);
}

// Verifies each stencil operation, including saturation and wrap at the byte limits.
// Seed each tile with its initial value, apply the operation, then draw green
// only where the result equals the expected value. All nine tiles must appear;
// a missing tile identifies the failing operation or clamp/wrap boundary.
static void RenderStencilOperations(HContext context)
{
    // Row-major tiles: zero, replace, increment, increment-clamp, decrement,
    // decrement-clamp, invert, increment-wrap, decrement-wrap.
    const CaptureStencilOperation operations[] = {
        { STENCIL_OP_ZERO,      0x55, 0    },
        { STENCIL_OP_REPLACE,   0x55, 0xa6 },
        { STENCIL_OP_INCR,      0x7e, 0x7f },
        { STENCIL_OP_INCR,      0xff, 0xff },
        { STENCIL_OP_DECR,      2,    1    },
        { STENCIL_OP_DECR,      0,    0    },
        { STENCIL_OP_INVERT,    0x55, 0xaa },
        { STENCIL_OP_INCR_WRAP, 0xff, 0    },
        { STENCIL_OP_DECR_WRAP, 0,    0xff },
    };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(operations); ++i)
    {
        SetColorMask(context, false, false, false, false);
        SetStencilMask(context, 0xff);
        SetStencilFunc(context, COMPARE_FUNC_ALWAYS, operations[i].m_Initial, 0xff);
        SetStencilOp(context, STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_REPLACE);
        DrawRectangle(context, RECT_OP_FIRST + i);

        SetStencilFunc(context, COMPARE_FUNC_ALWAYS, 0xa6, 0xff);
        SetStencilOp(context, STENCIL_OP_KEEP, STENCIL_OP_KEEP, operations[i].m_Operation);
        DrawRectangle(context, RECT_OP_FIRST + i);

        DrawStencilValue(context, operations[i].m_Expected, 0xff, RECT_OP_FIRST + i);
    }
}

// Verifies depth-fail and stencil-fail operations with back-face culling enabled on an offscreen target.
// An invisible depth occluder crosses three horizontal bands. Expect an orange
// near band, a green far band with an orange center, and a blue stencil-fail band.
// This distinguishes pass, depth-fail and stencil-fail operations while also
// checking that the production offscreen winding survives back-face culling.
static void RenderDepthStencil(HContext context)
{
    EnableState(context, STATE_CULL_FACE);
    SetCullFace(context, FACE_TYPE_BACK);
    DisableState(context, STATE_STENCIL_TEST);
    EnableState(context, STATE_DEPTH_TEST);
    SetDepthFunc(context, COMPARE_FUNC_ALWAYS);
    DrawRectangle(context, RECT_DEPTH_OCCLUDER);

    // The near band passes everywhere and stores 1. The far band stores 2
    // outside the occluder; behind it, depth failure increments zero to 1.
    SetDepthMask(context, false);
    SetDepthFunc(context, COMPARE_FUNC_LESS);
    EnableState(context, STATE_STENCIL_TEST);
    SetStencilFunc(context, COMPARE_FUNC_ALWAYS, 1, 0xff);
    SetStencilOp(context, STENCIL_OP_KEEP, STENCIL_OP_INCR, STENCIL_OP_REPLACE);
    DrawRectangle(context, RECT_DEPTH_NEAR);
    SetStencilFunc(context, COMPARE_FUNC_ALWAYS, 2, 0xff);
    DrawRectangle(context, RECT_DEPTH_FAR);

    // Stencil failure must take precedence even where depth would also fail.
    // INVERT produces 0xff across the entire bottom band. Choosing the depth-fail
    // ZERO operation instead would leave a gap in its blue readout.
    SetStencilFunc(context, COMPARE_FUNC_NEVER, 3, 0xff);
    SetStencilOp(context, STENCIL_OP_INVERT, STENCIL_OP_ZERO, STENCIL_OP_REPLACE);
    DrawRectangle(context, RECT_DEPTH_STENCIL_FAIL);

    DisableState(context, STATE_DEPTH_TEST);
    DrawStencilValue(context, 1, 0xff, RECT_ORANGE);
    DrawStencilValue(context, 2, 0xff, RECT_GREEN);
    DrawStencilValue(context, 0xff, 0xff, RECT_BLUE);
}

// Verifies separate front/back state using production shader orientation; guards against swapped face assignments.
// Opposite windings must select different operations (top pair) and comparisons
// (bottom pair). Expect orange/cyan above magenta/green; swapped face state or
// accidentally reusing the front-face settings makes one or more tiles disappear.
static void RenderStencilFaces(HContext context)
{
    SetStencilFunc(context, COMPARE_FUNC_ALWAYS, 1, 0xff);
    SetStencilOpSeparate(context, FACE_TYPE_FRONT, STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_REPLACE);
    SetStencilOpSeparate(context, FACE_TYPE_BACK, STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_INVERT);
    DrawRectangle(context, RECT_FACE_FRONT);
    DrawRectangle(context, RECT_FACE_BACK);

    // Read with identical face state so a swapped front/back implementation
    // cannot cancel its own mistake between writing and reading.
    DrawStencilValue(context, 1, 0xff, RECT_FACE_FRONT);
    DrawStencilValue(context, 0xff, 0xff, RECT_FACE_BACK);

    SetColorMask(context, false, false, false, false);
    SetStencilMask(context, 0xff);
    SetStencilFunc(context, COMPARE_FUNC_ALWAYS, 1, 0xff);
    SetStencilOp(context, STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_REPLACE);
    DrawRectangle(context, RECT_FACE_COMPARE_FRONT);
    DrawRectangle(context, RECT_FACE_COMPARE_BACK);

    // The graphics API shares reference/read mask between faces; vary only
    // their comparison functions. Wrong face state leaves a rectangle missing.
    // Both tiles contain 1: front EQUAL passes and inverts it to 0xfe, while
    // back NOTEQUAL fails and replaces it with 1. Read both with common state.
    SetStencilFuncSeparate(context, FACE_TYPE_FRONT, COMPARE_FUNC_EQUAL, 1, 0xff);
    SetStencilFuncSeparate(context, FACE_TYPE_BACK, COMPARE_FUNC_NOTEQUAL, 1, 0xff);
    SetStencilOp(context, STENCIL_OP_REPLACE, STENCIL_OP_KEEP, STENCIL_OP_INVERT);
    DrawRectangle(context, RECT_FACE_COMPARE_FRONT);
    DrawRectangle(context, RECT_FACE_COMPARE_BACK);

    DrawStencilValue(context, 0xfe, 0xff, RECT_FACE_COMPARE_FRONT);
    DrawStencilValue(context, 1, 0xff, RECT_FACE_COMPARE_BACK);
}

// Verifies mid-pass stencil clears, including combined clears, preserve unrequested buffers.
// Guards against the Apple5-only stencil shader output and stale pipeline state after clearing.
static void RenderStencilClear(HContext context, uint32_t stencil_clear, uint32_t clear_flags)
{
    // Poison the fill area and start the render pass before issuing the clear.
    SetStencilFunc(context, COMPARE_FUNC_ALWAYS, 0xff, 0xff);
    SetStencilOp(context, STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_REPLACE);
    DrawRectangle(context, RECT_BASIC_FILL);
    SetColorMask(context, true, true, true, true);
    bool clear_color = (clear_flags & BUFFER_TYPE_COLOR0_BIT) != 0;
    Clear(context, clear_flags, clear_color ? 37 : 0, clear_color ? 73 : 0, clear_color ? 109 : 0, 255,
          (clear_flags & BUFFER_TYPE_DEPTH_BIT) ? 1.0f : 0.0f, stencil_clear);
    SetColorMask(context, false, false, false, false);

    // A stencil-only clear must preserve the initial depth of 1, despite receiving 0.
    EnableState(context, STATE_DEPTH_TEST);
    SetDepthFunc(context, COMPARE_FUNC_LESS);
    SetDepthMask(context, false);

    // Only pixels cleared to the requested value can become part of the mask.
    SetStencilFunc(context, COMPARE_FUNC_EQUAL, stencil_clear, 0xff);
    SetStencilOp(context, STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_INCR);
    DrawRectangle(context, RECT_BASIC_MASK);
    DrawStencilValue(context, stencil_clear + 1, 0xff, RECT_BASIC_FILL);
    DisableState(context, STATE_DEPTH_TEST);
}

// Reset the target and draw one case. Stencil cases first build masks with color
// writes disabled, then reveal their values through DrawStencilValue.
static void DrawCaptureTexture(HContext context, const CaptureResources& resources, uint32_t first, uint32_t count)
{
    SetSampler(context, resources.m_TextureLocation, 0);
    EnableTexture(context, 0, 0, resources.m_Texture);
    Draw(context, PRIMITIVE_TRIANGLES, first, count, 1);
    DisableTexture(context, 0, resources.m_Texture);
}

static void RenderCapture(HContext context, const CaptureResources& resources, const char* name, uint32_t stencil_clear = 0, uint32_t clear_flags = BUFFER_TYPE_STENCIL_BIT)
{
    SetRenderTarget(context, resources.m_Target, RenderTargetBindingParams());
    SetViewport(context, 0, 0, CAPTURE_SIZE, CAPTURE_SIZE);
    DisableState(context, STATE_BLEND);
    DisableState(context, STATE_DEPTH_TEST);
    DisableState(context, STATE_CULL_FACE);
    DisableState(context, STATE_SCISSOR_TEST);
    DisableState(context, STATE_STENCIL_TEST);
    SetColorMask(context, true, true, true, true);
    SetDepthMask(context, true);
    SetFaceWinding(context, FACE_WINDING_CCW);
    SetStencilMask(context, 0xff);
    // The "clear" case issues no draw: expect opaque RGB (37, 73, 109) everywhere.
    // Unequal channels expose RGBA/BGRA swaps, and readback must flush a deferred
    // clear even when no draw has started a render pass.
    Clear(context, CAPTURE_BUFFERS, 37, 73, 109, 255, 1.0f, 0);

    EnableProgram(context, resources.m_Program);
    EnableVertexBuffer(context, resources.m_Vertices, 0);
    EnableVertexDeclaration(context, resources.m_Declaration, 0, 0, resources.m_Program);

    if (strcmp(name, "triangle") == 0)
    {
        // Asymmetric positions and interpolated colors expose flipped coordinates,
        // vertex-layout errors and channel swaps: blue above, red left, green right.
        Draw(context, PRIMITIVE_TRIANGLES, 0, 3, 1);
    }
    else if (resources.m_Texture)
    {
        // Sampling the uploaded cubemap by direction checks face order, binding and
        // orientation. Expect +Y above; -X, +Z, +X, -Z across; and -Y below. Labels
        // and unequal corner markers expose swapped, rotated or mirrored faces.
        DrawCaptureTexture(context, resources, 0, strcmp(name, "cubemap") == 0 ? 36 : 6);
    }
    else if (strncmp(name, "stencil", 7) == 0)
    {
        EnableState(context, STATE_STENCIL_TEST);
        SetColorMask(context, false, false, false, false);
        if (strcmp(name, "stencil_nested") == 0)
        {
            RenderNestedStencil(context);
        }
        else if (strcmp(name, "stencil_masks") == 0)
        {
            RenderStencilMasks(context);
        }
        else if (strcmp(name, "stencil_ops") == 0)
        {
            RenderStencilOperations(context);
        }
        else if (strcmp(name, "stencil_depth") == 0)
        {
            RenderDepthStencil(context);
        }
        else if (strcmp(name, "stencil_faces") == 0)
        {
            RenderStencilFaces(context);
        }
        else
        {
            // Basic stencil: increment an invisible mask, then draw a larger
            // orange rectangle through EQUAL. Only their intersection may appear;
            // the surrounding pixels must retain the clear color.
            RenderStencilClear(context, stencil_clear, clear_flags);
        }
    }
}

static void ConvertCaptureToRGBA(const uint8_t* pixels, dmArray<uint8_t>& rgba)
{
    rgba.SetCapacity(CAPTURE_BYTES);
    rgba.SetSize(CAPTURE_BYTES);

    // Metal, Vulkan, WebGPU and DX12 follow the production offscreen orientation.
    // Normalize rows only when exporting the image, preserving rasterizer winding.
    const AdapterFamily family = GetInstalledAdapterFamily();
    const bool flip_y = family != ADAPTER_FAMILY_OPENGL && family != ADAPTER_FAMILY_OPENGLES;
    for (uint32_t y = 0; y < CAPTURE_SIZE; ++y)
    {
        const uint8_t* source = pixels + (flip_y ? CAPTURE_SIZE - 1 - y : y) * CAPTURE_SIZE * 4;
        uint8_t*       destination = rgba.Begin() + y * CAPTURE_SIZE * 4;
        for (uint32_t x = 0; x < CAPTURE_SIZE * 4; x += 4)
        {
            // ReadPixels promises BGRA; PNG stores RGBA.
            destination[x] = source[x + 2];
            destination[x + 1] = source[x + 1];
            destination[x + 2] = source[x];
            destination[x + 3] = source[x + 3];
        }
    }
}

static bool WriteCaptureImage(const char* filename, const uint8_t* pixels)
{
    dmArray<uint8_t> rgba;
    ConvertCaptureToRGBA(pixels, rgba);
    bool written = stbi_write_png(filename, CAPTURE_SIZE, CAPTURE_SIZE, 4, rgba.Begin(), CAPTURE_SIZE * 4) != 0;
    if (!written)
    {
        dmLogError("Cannot write capture image: %s", filename);
    }
    return written;
}

static bool WriteCaptureDiagnostic(const char* filename, const char* suffix, const uint8_t* pixels)
{
    char path[1200];
    dmSnPrintf(path, sizeof(path), "%s.%s.png", filename, suffix);
    return WriteCaptureImage(path, pixels);
}

static bool CapturePixelsEqual(const char* check, const uint8_t* expected, const uint8_t* actual)
{
    for (uint32_t i = 0; i < CAPTURE_BYTES; i += 4)
    {
        if (memcmp(expected + i, actual + i, 4) != 0)
        {
            dmLogError("%s changed at (%u, %u): RGBA (%u, %u, %u, %u) -> (%u, %u, %u, %u)",
                       check,
                       (i / 4) % CAPTURE_SIZE,
                       (i / 4) / CAPTURE_SIZE,
                       expected[i + 2],
                       expected[i + 1],
                       expected[i],
                       expected[i + 3],
                       actual[i + 2],
                       actual[i + 1],
                       actual[i],
                       actual[i + 3]);
            return false;
        }
    }
    return true;
}

static void ReadCapturePixels(HContext context, dmArray<uint8_t>& pixels)
{
    pixels.SetCapacity(CAPTURE_BYTES);
    pixels.SetSize(CAPTURE_BYTES);
    memset(pixels.Begin(), 0, pixels.Size());
    ReadPixels(context, 0, 0, CAPTURE_SIZE, CAPTURE_SIZE, pixels.Begin(), pixels.Size());
}

// A depth buffer used only for MSAA depth testing must remain usable for rendering without exposing it for shader sampling.
static bool CheckMultisampledDepthAttachment(HContext context, HRenderTarget restore_target)
{
    RenderTargetCreationParams params;
    params.m_SampleCount = 4;
    params.m_DepthBufferCreationParams.m_Width = params.m_DepthBufferParams.m_Width = 32;
    params.m_DepthBufferCreationParams.m_Height = params.m_DepthBufferParams.m_Height = 32;
    params.m_DepthBufferParams.m_Format = TEXTURE_FORMAT_DEPTH;
    HRenderTarget target = NewRenderTarget(context, BUFFER_TYPE_DEPTH_BIT, params);
    if (!target)
    {
        dmLogError("Failed to create a render target with an attachment-only depth buffer.");
        return false;
    }

    SetRenderTarget(context, target, RenderTargetBindingParams());
    Clear(context, BUFFER_TYPE_DEPTH_BIT, 0, 0, 0, 0, 0.25f, 0);
    SetRenderTarget(context, restore_target, RenderTargetBindingParams());
    bool valid = GetRenderTargetSampleCount(context, target) == 1 || GetRenderTargetTexture(context, target, BUFFER_TYPE_DEPTH_BIT) == 0;
    if (!valid)
    {
        dmLogError("A multisampled depth buffer was exposed as a shader texture.");
    }
    DeleteRenderTarget(context, target);
    return valid;
}

#if defined(DM_TEST_APP_GRAPHICS_HAS_VULKAN)
// Sample the cleared and then written depth of a resized attachment. On packed formats, stencil gates the first draw.
static bool CheckCaptureDepthSampling(HContext context, const CaptureResources& resources, bool stencil)
{
    const uint32_t size = 64;
    RenderTargetCreationParams params = {};
    params.m_DepthTexture = true;
    params.m_DepthBufferCreationParams.m_Width = params.m_DepthBufferParams.m_Width = size;
    params.m_DepthBufferCreationParams.m_Height = params.m_DepthBufferParams.m_Height = size;
    params.m_DepthBufferParams.m_Format = TEXTURE_FORMAT_DEPTH;
    params.m_StencilBufferCreationParams.m_Width = params.m_StencilBufferParams.m_Width = size;
    params.m_StencilBufferCreationParams.m_Height = params.m_StencilBufferParams.m_Height = size;
    params.m_StencilBufferParams.m_Format = TEXTURE_FORMAT_STENCIL;
    const uint32_t flags = BUFFER_TYPE_DEPTH_BIT | (stencil ? BUFFER_TYPE_STENCIL_BIT : 0);
    HRenderTarget depth_target = NewRenderTarget(context, flags, params);
    HProgram program = NewCaptureProgram(context, ADAPTER_FAMILY_VULKAN, CAPTURE_PROGRAM_TEXTURE_2D);
    const CaptureVertex triangle[] = {
        { { -1.0f, -1.0f, 0.75f }, { 0.5f, 0.5f, 0.0f } },
        { {  3.0f, -1.0f, 0.75f }, { 0.5f, 0.5f, 0.0f } },
        { { -1.0f,  3.0f, 0.75f }, { 0.5f, 0.5f, 0.0f } },
    };
    HVertexBuffer vertices = NewVertexBuffer(context, sizeof(triangle), triangle, BUFFER_USAGE_STATIC_DRAW);
    HTexture depth = depth_target ? GetRenderTargetTexture(context, depth_target, BUFFER_TYPE_DEPTH_BIT) : 0;
    bool valid = depth && program && vertices;
    if (valid)
    {
        const uint32_t resized = size * 2;
        SetRenderTargetSize(context, depth_target, resized, resized);
        SetRenderTarget(context, resources.m_Target, RenderTargetBindingParams());
        Clear(context, BUFFER_TYPE_COLOR0_BIT, 0, 0, 0, 255, 1.0f, 0);
        SetDepthMask(context, true);
        SetStencilMask(context, 0xff);
        SetStencilOp(context, STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_KEEP);
        DisableState(context, STATE_BLEND);
        DisableState(context, STATE_CULL_FACE);
        EnableVertexBuffer(context, vertices, 0);

        // Sample both passes in one submission. Each draw covers half of the
        // output, so the readback observes each depth value without a mid-frame flush.
        const uint32_t half = CAPTURE_SIZE / 2;
        for (uint32_t i = 0; i < 2; ++i)
        {
            SetRenderTarget(context, depth_target, RenderTargetBindingParams());
            SetViewport(context, 0, 0, resized, resized);
            Clear(context, flags, 0, 0, 0, 0, 0.25f, 1);
            // Reject the first draw via depth or stencil, then allow the second to write 0.75.
            EnableState(context, STATE_DEPTH_TEST);
            SetDepthFunc(context, !stencil && i == 0 ? COMPARE_FUNC_NEVER : COMPARE_FUNC_ALWAYS);
            if (stencil)
            {
                EnableState(context, STATE_STENCIL_TEST);
                SetStencilFunc(context, COMPARE_FUNC_EQUAL, i, 0xff);
            }
            EnableProgram(context, resources.m_Program);
            EnableVertexDeclaration(context, resources.m_Declaration, 0, 0, resources.m_Program);
            Draw(context, PRIMITIVE_TRIANGLES, 0, 3, 1);

            DisableState(context, STATE_DEPTH_TEST);
            DisableState(context, STATE_STENCIL_TEST);
            EnableProgram(context, program);
            EnableVertexDeclaration(context, resources.m_Declaration, 0, 0, program);
            SetRenderTarget(context, resources.m_Target, RenderTargetBindingParams());
            SetViewport(context, i * half, 0, half, CAPTURE_SIZE);
            EnableTexture(context, 0, 0, depth);
            Draw(context, PRIMITIVE_TRIANGLES, 0, 3, 1);
            DisableTexture(context, 0, depth);
        }

        DisableVertexDeclaration(context, resources.m_Declaration);
        DisableVertexBuffer(context, vertices);
        DisableProgram(context);

        uint8_t row[CAPTURE_SIZE * 4] = {};
        ReadPixels(context, 0, half, CAPTURE_SIZE, 1, row, sizeof(row));
        const uint8_t left = row[half / 2 * 4 + 2];
        const uint8_t right = row[(half + half / 2) * 4 + 2];
        valid = left == 64 && right == 191;
        if (!valid)
        {
            dmLogError("Depth sampling (stencil %u) expected 64 and 191 but got %u and %u.", (uint32_t) stencil, left, right);
        }
    }

    if (vertices)
    {
        DeleteVertexBuffer(vertices);
    }

    if (program)
    {
        DeleteProgram(context, program);
    }

    if (depth_target)
    {
        DeleteRenderTarget(context, depth_target);
    }

    return valid;
}
#endif

// Verifies readback preserves the active viewport and depth/stencil contents for subsequent draws.
// Compare exact pixels with an uninterrupted draw sequence. The viewport probe
// catches a changed triangle position/scale; the depth/stencil probe catches a
// lost mask or occluder when ReadPixels ends and resumes the render pass.
static bool CheckReadbackContinuation(HContext context, const CaptureResources& resources, const char* filename)
{
    dmArray<uint8_t> expected;
    dmArray<uint8_t> actual;
    bool             valid = true;
    const char*      checks[] = { "viewport", "depth-stencil" };
    for (uint32_t check = 0; check < DM_ARRAY_SIZE(checks); ++check)
    {
        // Compare an uninterrupted draw sequence against the same sequence
        // split by ReadPixels. No state setters or clears follow that split.
        for (uint32_t split = 0; split < 2; ++split)
        {
            RenderCapture(context, resources, "clear");
            if (check == 0)
            {
                SetViewport(context, 0, 0, 128, 192);
                // Consume the viewport's dirty flag before splitting the pass.
                // A pending SetViewport would otherwise hide failed restoration.
                SetColorMask(context, false, false, false, false);
                Draw(context, PRIMITIVE_TRIANGLES, 0, 3, 1);
                SetColorMask(context, true, true, true, true);
            }
            else
            {
                // Prepare an invisible mask and nearer occluder. After readback,
                // the far rectangle must still be rejected outside the mask and
                // behind the occluder, without rebinding or restoring any state.
                EnableState(context, STATE_DEPTH_TEST);
                EnableState(context, STATE_STENCIL_TEST);
                SetColorMask(context, false, false, false, false);
                SetDepthMask(context, false);
                SetDepthFunc(context, COMPARE_FUNC_ALWAYS);
                SetStencilFunc(context, COMPARE_FUNC_ALWAYS, 1, 0xff);
                SetStencilOp(context, STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_REPLACE);
                DrawRectangle(context, RECT_BASIC_MASK);

                SetStencilMask(context, 0);
                SetStencilOp(context, STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_KEEP);
                SetDepthMask(context, true);
                DrawRectangle(context, RECT_DEPTH_OCCLUDER);

                SetDepthMask(context, false);
                SetDepthFunc(context, COMPARE_FUNC_LESS);
                SetStencilFunc(context, COMPARE_FUNC_EQUAL, 1, 0xff);
                SetColorMask(context, true, true, true, true);
            }
            if (split)
            {
                ReadCapturePixels(context, actual);
            }
            if (check == 0)
            {
                Draw(context, PRIMITIVE_TRIANGLES, 0, 3, 1);
            }
            else
            {
                DrawRectangle(context, RECT_DEPTH_FAR);
            }
            ReadCapturePixels(context, split ? actual : expected);
        }
        if (!CapturePixelsEqual(checks[check], expected.Begin(), actual.Begin()))
        {
            char suffix[64];
            dmSnPrintf(suffix, sizeof(suffix), "%s-expected", checks[check]);
            WriteCaptureDiagnostic(filename, suffix, expected.Begin());
            dmSnPrintf(suffix, sizeof(suffix), "%s-actual", checks[check]);
            WriteCaptureDiagnostic(filename, suffix, actual.Begin());
            valid = false;
        }
    }
    return valid;
}

// Checks that offscreen depth and stencil survive a target switch and that
// partial or consecutive clears preserve unselected aspects.
static bool CheckDepthStencilClears(HContext context, const CaptureResources& resources)
{
    const struct
    {
        uint32_t m_ClearFlags;
        bool     m_Rebind;
    } checks[] = {
        { 0, true },
        { BUFFER_TYPE_COLOR0_BIT, true },
        { BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_DEPTH_BIT, true },
        { BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_STENCIL_BIT, true },
        { BUFFER_TYPE_COLOR0_BIT, false },
    };
    const CaptureRectangleData& rect = CAPTURE_RECTANGLES[RECT_DEPTH_NEAR];
    const uint32_t rectangle_pixels = (rect.m_Right - rect.m_Left) * (rect.m_Bottom - rect.m_Top);
    dmArray<uint8_t> pixels;
    bool valid = true;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(checks); ++i)
    {
        RenderCapture(context, resources, "clear");
        Clear(context, CAPTURE_BUFFERS, 37, 73, 109, 255, 0.5f, 7);
        if (checks[i].m_Rebind)
        {
            SetRenderTarget(context, 0, RenderTargetBindingParams());
            SetRenderTarget(context, resources.m_Target, RenderTargetBindingParams());
        }

        const uint32_t flags = checks[i].m_ClearFlags;
        if (flags)
        {
            Clear(context, flags, 37, 73, 109, 255, 1.0f, 9);
        }

        EnableState(context, STATE_DEPTH_TEST);
        SetDepthFunc(context, COMPARE_FUNC_LESS);
        SetDepthMask(context, false);
        EnableState(context, STATE_STENCIL_TEST);
        SetStencilFunc(context, COMPARE_FUNC_EQUAL, (flags & BUFFER_TYPE_STENCIL_BIT) ? 9 : 7, 0xff);
        SetStencilOp(context, STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_KEEP);
        DrawRectangle(context, RECT_DEPTH_NEAR);
        DrawRectangle(context, RECT_DEPTH_FAR);
        ReadCapturePixels(context, pixels);

        // Both rectangles contain the same number of pixels. The near one
        // always passes, while the far one passes only after an explicit depth clear.
        uint32_t white_pixels = 0;
        for (uint32_t p = 0; p < pixels.Size(); p += 4)
        {
            white_pixels += pixels[p] == 255 && pixels[p + 1] == 255 && pixels[p + 2] == 255 && pixels[p + 3] == 255;
        }

        const uint32_t expected = (flags & BUFFER_TYPE_DEPTH_BIT) ? rectangle_pixels * 2 : rectangle_pixels;
        if (white_pixels != expected)
        {
            dmLogError("Depth/stencil clear flags %u (rebind %u) expected %u white pixels but got %u",
                       flags, (uint32_t) checks[i].m_Rebind, expected, white_pixels);
            valid = false;
        }
    }

    DisableState(context, STATE_DEPTH_TEST);
    SetDepthMask(context, true);
    DisableState(context, STATE_STENCIL_TEST);
    return valid;
}

// Populate distinct MRT attachments on all adapters, including OpenGL where
// Clear(COLOR0_BIT) clears every enabled draw buffer and COLOR1_BIT is ignored.
static void DrawReadPixelsMRT(HContext context, uint32_t size, void* user_data)
{
    CaptureResources* resources = (CaptureResources*) user_data;
    SetViewport(context, 0, 0, size, size);
    DisableState(context, STATE_BLEND);
    DisableState(context, STATE_DEPTH_TEST);
    DisableState(context, STATE_STENCIL_TEST);
    DisableState(context, STATE_CULL_FACE);
    EnableProgram(context, resources->m_Program);
    EnableVertexBuffer(context, resources->m_Vertices, 0);
    EnableVertexDeclaration(context, resources->m_Declaration, 0, 0, resources->m_Program);
    Draw(context, PRIMITIVE_TRIANGLES, 0, 3, 1);
    DisableVertexDeclaration(context, resources->m_Declaration);
    DisableVertexBuffer(context, resources->m_Vertices);
    DisableProgram(context);
}

// Both upload paths must leave the resident single-channel mip intact on a format mismatch.
static bool CheckIncompatibleMipUpload(HContext context, HJobContext jobs)
{
    TextureCreationParams creation;
    creation.m_Width = creation.m_Height = 4;
    creation.m_MipMapCount = 2;
    HTexture texture = NewTexture(context, creation);
    const uint8_t bytes[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    TextureParams upload;
    upload.m_Width = upload.m_Height = 4;
    upload.m_Format = TEXTURE_FORMAT_LUMINANCE;
    upload.m_Data = bytes;
    upload.m_DataSize = sizeof(bytes);
    SetTexture(context, texture, upload);
    upload.m_MipMap = 1;
    upload.m_Width = upload.m_Height = 2;
    upload.m_Data = bytes + 12;
    upload.m_DataSize = 4;
    SetTexture(context, texture, upload);

    ReadbackParams region;
    region.m_MipMap = 1;
    uint8_t pixels[4] = {};
    upload.m_Format = TEXTURE_FORMAT_RGBA;
    upload.m_Data = bytes;
    upload.m_DataSize = sizeof(bytes);
    bool valid = !IsTextureUploadValid(context, texture, upload);
    const LogSeverity log_level = dmLogGetLevel();
    dmLogSetLevel(LOG_SEVERITY_FATAL);
    SetTexture(context, texture, upload);
    dmLogSetLevel(log_level);
    valid &= ReadTexture(context, texture, region, pixels, sizeof(pixels)) == RESULT_OK && !memcmp(pixels, bytes + 12, 4);
    upload.m_SubUpdate = true;
    upload.m_Width = upload.m_Height = 1;
    upload.m_DataSize = 4;
    valid &= !IsTextureUploadValid(context, texture, upload);
    dmLogSetLevel(LOG_SEVERITY_FATAL);
    UploadCaptureTextureAsync(context, jobs, texture, upload);
    dmLogSetLevel(log_level);
    valid &= ReadTexture(context, texture, region, pixels, sizeof(pixels)) == RESULT_OK && !memcmp(pixels, bytes + 12, 4);
    valid &= GetTextureInfo(context, texture).m_Format == TEXTURE_FORMAT_LUMINANCE;
    DeleteTexture(context, texture);
    if (!valid)
    {
        dmLogError("An incompatible upload was accepted or changed a single-channel mip.");
    }
    return valid;
}

// A compatible base redefinition must preserve the other levels, even on the upload worker.
static bool CheckBaseUploadPreservesMip(HContext context, HJobContext jobs, TextureFormat rgb, TextureFormat rgba)
{
    TextureCreationParams creation;
    creation.m_Width = creation.m_Height = 2;
    creation.m_MipMapCount = 2;
    HTexture texture = NewTexture(context, creation);
    uint8_t base[64] = {};
    uint8_t mip[16];
    memset(mip, 63, sizeof(mip));

    TextureParams upload;
    upload.m_Width = upload.m_Height = 2;
    upload.m_Format = rgba;
    upload.m_Data = base;
    upload.m_DataSize = GetTextureFormatDataSize(rgba, 2, 2);
    SetTexture(context, texture, upload);
    upload.m_MipMap = 1;
    upload.m_Width = upload.m_Height = 1;
    upload.m_Data = mip;
    upload.m_DataSize = GetTextureFormatDataSize(rgba, 1, 1);
    SetTexture(context, texture, upload);

    bool valid = true;
    upload.m_MipMap = 0;
    upload.m_Width = upload.m_Height = 2;
    upload.m_Data = base;
    const TextureFormat formats[] = { rgb, rgb, rgba };
    for (uint32_t i = 0; i < 2 * DM_ARRAY_SIZE(formats); ++i)
    {
        upload.m_Format = formats[i % DM_ARRAY_SIZE(formats)];
        upload.m_DataSize = GetTextureFormatDataSize(upload.m_Format, 2, 2);
        memset(base, 10 + i, sizeof(base));
        if (i < DM_ARRAY_SIZE(formats))
        {
            SetTexture(context, texture, upload);
        }
        else
        {
            UploadCaptureTextureAsync(context, jobs, texture, upload);
        }

        const TextureInfo info = GetTextureInfo(context, texture);
        ReadbackParams region;
        uint8_t pixels[sizeof(base)] = {};
        valid &= info.m_Format == upload.m_Format && info.m_MipMapCount == 2;
        valid &= ReadTexture(context, texture, region, pixels, upload.m_DataSize) == RESULT_OK;
        valid &= !memcmp(pixels, base, upload.m_DataSize);
        region.m_MipMap = 1;
        valid &= ReadTexture(context, texture, region, pixels, sizeof(pixels)) == RESULT_OK;
        valid &= !memcmp(pixels, mip, GetTextureFormatDataSize(upload.m_Format, 1, 1));
        if (!valid)
        {
            dmLogError("Base upload %u (%s) changed the mip chain.", i, GetTextureFormatLiteral(upload.m_Format));
            break;
        }
    }

    DeleteTexture(context, texture);
    return valid;
}

// An RGB sub-upload must preserve the RGBA layout. Only full base uploads can change it.
static bool CheckRGBSubUpdateFormat(HContext context, HJobContext jobs)
{
    TextureCreationParams creation;
    creation.m_Width = creation.m_Height = 2;
    HTexture texture = NewTexture(context, creation);
    const uint8_t rgba[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
    TextureParams upload;
    upload.m_Width = upload.m_Height = 2;
    upload.m_Format = TEXTURE_FORMAT_RGBA;
    upload.m_Data = rgba;
    upload.m_DataSize = sizeof(rgba);
    SetTexture(context, texture, upload);

    const uint8_t rgb[] = { 21, 22, 23 };
    upload.m_SubUpdate = true;
    upload.m_Width = upload.m_Height = 1;
    upload.m_Format = TEXTURE_FORMAT_RGB;
    upload.m_Data = rgb;
    upload.m_DataSize = sizeof(rgb);
    SetTexture(context, texture, upload);
    const TextureInfo info = GetTextureInfo(context, texture);
    const ReadbackParams region;
    uint8_t pixels[sizeof(rgba)] = {};
    bool valid = info.m_Format == TEXTURE_FORMAT_RGBA && GetTextureReadbackSize(info, region) == sizeof(pixels);
    valid &= ReadTexture(context, texture, region, pixels, sizeof(pixels)) == RESULT_OK;
    valid &= !memcmp(pixels, rgb, sizeof(rgb)) && pixels[3] == 255;
    valid &= !memcmp(pixels + 4, rgba + 4, sizeof(rgba) - 4);

    // Redefining the base level does change the format.
    upload.m_SubUpdate = false;
    SetTexture(context, texture, upload);
    valid &= GetTextureInfo(context, texture).m_Format == TEXTURE_FORMAT_RGB;
    if (!valid)
    {
        dmLogError("Incorrect readback format or alpha values after an RGB upload.");
    }

    // A compatible full upload must update the format even if the native image is reused.
    upload.m_Format = TEXTURE_FORMAT_RGBA;
    upload.m_Data = rgba;
    upload.m_DataSize = 4;
    UploadCaptureTextureAsync(context, jobs, texture, upload);
    const TextureInfo updated = GetTextureInfo(context, texture);
    if (updated.m_Format != TEXTURE_FORMAT_RGBA || ReadTexture(context, texture, region, pixels, 4) != RESULT_OK || memcmp(pixels, rgba, 4))
    {
        dmLogError("Incorrect RGBA readback after asynchronous base upload. Reported format was %s.", GetTextureFormatLiteral(updated.m_Format));
        valid = false;
    }

    DeleteTexture(context, texture);
    return valid;
}

// Desktop GL converts packed and floating-point sub-updates without redefining RGBA8 storage.
static bool CheckGLSubUpdateConversions(HContext context)
{
    RenderTargetCreationParams params;
    params.m_ColorBufferCreationParams[0].m_Width = params.m_ColorBufferParams[0].m_Width = 2;
    params.m_ColorBufferCreationParams[0].m_Height = params.m_ColorBufferParams[0].m_Height = 2;
    HRenderTarget target = NewRenderTarget(context, BUFFER_TYPE_COLOR0_BIT, params);
    if (!target)
    {
        return false;
    }

    SetRenderTarget(context, target, RenderTargetBindingParams());
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1.0f, 0);
    SetRenderTarget(context, DM_RENDER_TARGET_BACKBUFFER, RenderTargetBindingParams());
    HTexture texture = GetRenderTargetTexture(context, target, BUFFER_TYPE_COLOR0_BIT);
    const uint16_t red = 0xf00f;
    TextureParams upload;
    upload.m_SubUpdate = true;
    upload.m_Width = upload.m_Height = 1;
    upload.m_Format = TEXTURE_FORMAT_RGBA_16BPP;
    upload.m_Data = &red;
    upload.m_DataSize = sizeof(red);
    bool valid = IsTextureUploadValid(context, texture, upload);
    SetTexture(context, texture, upload);

    const float green[] = { 0.0f, 1.0f, 0.0f, 1.0f };
    upload.m_X = 1;
    upload.m_Format = TEXTURE_FORMAT_RGBA32F;
    upload.m_Data = green;
    upload.m_DataSize = sizeof(green);
    valid &= IsTextureUploadValid(context, texture, upload);
    SetTexture(context, texture, upload);

    const uint8_t expected[] = { 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 0, 0, 255, 255 };
    uint8_t pixels[sizeof(expected)] = {};
    valid &= GetTextureInfo(context, texture).m_Format == TEXTURE_FORMAT_RGBA;
    valid &= ReadTexture(context, texture, ReadbackParams(), pixels, sizeof(pixels)) == RESULT_OK;
    valid &= !memcmp(pixels, expected, sizeof(expected));

    upload.m_Format = TEXTURE_FORMAT_R32UI;
    valid &= !IsTextureUploadValid(context, texture, upload);
    upload.m_Format = TEXTURE_FORMAT_DEPTH;
    valid &= !IsTextureUploadValid(context, texture, upload);
    upload.m_Format = TEXTURE_FORMAT_RGB_BC1;
    valid &= !IsTextureUploadValid(context, texture, upload);
    DeleteRenderTarget(context, target);
    if (!valid)
    {
        dmLogError("OpenGL sub-update conversion failed for RGBA8 storage.");
    }
    return valid;
}

// Legacy GL reads always return four BGRA bytes per pixel, even for packed
// and floating-point attachments. Check both row order and the size guard.
static bool CheckGLReadPixelsConversion(HContext context)
{
    const TextureFormat formats[] = { TEXTURE_FORMAT_RGB, TEXTURE_FORMAT_RGBA16F, TEXTURE_FORMAT_RGB_16BPP, TEXTURE_FORMAT_RGBA_16BPP };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(formats); ++i)
    {
        if (!IsTextureFormatSupported(context, formats[i]))
        {
            continue;
        }

        RenderTargetCreationParams params;
        params.m_ColorBufferCreationParams[0].m_Width = params.m_ColorBufferParams[0].m_Width = 8;
        params.m_ColorBufferCreationParams[0].m_Height = params.m_ColorBufferParams[0].m_Height = 8;
        params.m_ColorBufferParams[0].m_Format = formats[i];
        HRenderTarget target = NewRenderTarget(context, BUFFER_TYPE_COLOR0_BIT, params);
        if (!target)
        {
            return false;
        }

        SetRenderTarget(context, target, RenderTargetBindingParams());
        Clear(context, BUFFER_TYPE_COLOR0_BIT, 255, 0, 0, 255, 1.0f, 0);
        EnableState(context, STATE_SCISSOR_TEST);
        SetScissor(context, 0, 0, 1, 1);
        Clear(context, BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1.0f, 0);
        DisableState(context, STATE_SCISSOR_TEST);
        const uint8_t expected[] = { 0, 0, 255, 255, 255, 0, 0, 255 };
        uint8_t pixels[sizeof(expected) + 1];
        memset(pixels, 0xa5, sizeof(pixels));
        ReadPixels(context, 0, 0, 1, 2, pixels, sizeof(expected) - 1);
        bool valid = pixels[0] == 0xa5;
        ReadPixels(context, 0, 0, 1, 2, pixels, sizeof(expected));
        valid &= !memcmp(pixels, expected, sizeof(expected)) && pixels[sizeof(expected)] == 0xa5;
        SetRenderTarget(context, 0, RenderTargetBindingParams());
        DeleteRenderTarget(context, target);
        if (!valid)
        {
            dmLogError("Legacy ReadPixels conversion failed for %s.", GetTextureFormatLiteral(formats[i]));
            return false;
        }
    }

    return true;
}

// GL allocates packed depth/stencil outside SetTexture. Its depth handle must
// expose a real mip and reject reads as unsupported before and after a resize.
static bool CheckGLDepthStencilInfo(HContext context)
{
    RenderTargetCreationParams params;
    params.m_DepthTexture = true;
    params.m_DepthBufferCreationParams.m_Width = params.m_DepthBufferParams.m_Width = 8;
    params.m_DepthBufferCreationParams.m_Height = params.m_DepthBufferParams.m_Height = 8;
    params.m_DepthBufferParams.m_Format = TEXTURE_FORMAT_DEPTH;
    params.m_StencilBufferCreationParams.m_Width = params.m_StencilBufferParams.m_Width = 8;
    params.m_StencilBufferCreationParams.m_Height = params.m_StencilBufferParams.m_Height = 8;
    params.m_StencilBufferParams.m_Format = TEXTURE_FORMAT_STENCIL;
    HRenderTarget target = NewRenderTarget(context, BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT, params);
    if (!target)
    {
        return false;
    }

    bool valid = true;
    for (uint32_t size = 8; size <= 16; size *= 2)
    {
        if (size != 8)
        {
            SetRenderTargetSize(context, target, size, size);
        }

        const HTexture depth = GetRenderTargetTexture(context, target, BUFFER_TYPE_DEPTH_BIT);
        const TextureInfo info = GetTextureInfo(context, depth);
        uint32_t pixel;
        valid &= info.m_Format == TEXTURE_FORMAT_DEPTH && info.m_MipMapCount == 1 && info.m_Width == size && info.m_Height == size;
        valid &= ReadTexture(context, depth, ReadbackParams(), &pixel, sizeof(pixel)) == RESULT_NOT_SUPPORTED;
    }

    DeleteRenderTarget(context, target);
    if (!valid)
    {
        dmLogError("Incorrect depth/stencil texture metadata.");
    }

    return valid;
}

// Growing an array needs new storage even when RGB and RGBA share a native format.
// Updating a single layer must leave the other layers and the page count intact.
static bool CheckArrayUploadReadback(HContext context, HJobContext jobs)
{
    TextureCreationParams creation;
    creation.m_Type = TEXTURE_TYPE_2D_ARRAY;
    creation.m_Width = creation.m_Height = 1;
    HTexture texture = NewTexture(context, creation);
    const uint8_t rgb[] = { 11, 12, 13 };
    TextureParams upload;
    upload.m_Width = upload.m_Height = 1;
    upload.m_Format = TEXTURE_FORMAT_RGB;
    upload.m_Data = rgb;
    upload.m_DataSize = sizeof(rgb);
    upload.m_LayerCount = 1;
    SetTexture(context, texture, upload);

    const uint32_t data[] = { 0x11223344, 0x55667788, 0x99aabbcc, 0xddeeff00 };
    upload.m_Format = TEXTURE_FORMAT_RGBA;
    upload.m_Data = data;
    upload.m_DataSize = sizeof(data[0]);
    ReadbackParams region;
    bool valid = true;
    for (uint32_t layers = 3; layers <= 4; ++layers)
    {
        upload.m_LayerCount = layers;
        if (layers == 3)
        {
            SetTexture(context, texture, upload);
        }
        else
        {
            UploadCaptureTextureAsync(context, jobs, texture, upload);
        }
        const TextureInfo info = GetTextureInfo(context, texture);
        region.m_LayerCount = layers;
        uint32_t pixels[4] = {};
        valid &= info.m_Format == TEXTURE_FORMAT_RGBA && info.m_PageCount == layers;
        valid &= ReadTexture(context, texture, region, pixels, sizeof(pixels)) == RESULT_OK;
        valid &= !memcmp(pixels, data, layers * sizeof(data[0]));
    }

    if (valid)
    {
        upload.m_SubUpdate = 1;
        upload.m_Slice = 2;
        upload.m_LayerCount = 1;
        SetTexture(context, texture, upload);
        region.m_LayerCount = 1;
        region.m_Slice = 2;
        uint32_t pixel = 0;
        valid &= GetTextureInfo(context, texture).m_PageCount == 4;
        valid &= ReadTexture(context, texture, region, &pixel, sizeof(pixel)) == RESULT_OK && pixel == data[0];
        region.m_Slice = 3;
        valid &= ReadTexture(context, texture, region, &pixel, sizeof(pixel)) == RESULT_OK && pixel == data[3];
    }

    DeleteTexture(context, texture);
    if (!valid)
    {
        dmLogError("Array upload readback failed.");
    }

    return valid;
}

// Verifies attachment-zero selection with distinct MRT colors, plus the shared
// target, cube-face and continuation checks.
static bool CheckCaptureReadPixelsTargets(HContext context, const CaptureResources& resources)
{
    CaptureResources mrt = resources;
    mrt.m_Program = NewCaptureProgram(context, GetInstalledAdapterFamily(), CAPTURE_PROGRAM_MRT);
    if (!mrt.m_Program)
        return false;
    const CaptureVertex vertices[] = {
        { { -1, -1, 0 }, { 31 / 255.0f, 73 / 255.0f, 149 / 255.0f } },
        { {  3, -1, 0 }, { 31 / 255.0f, 73 / 255.0f, 149 / 255.0f } },
        { { -1,  3, 0 }, { 31 / 255.0f, 73 / 255.0f, 149 / 255.0f } },
    };
    mrt.m_Vertices = NewVertexBuffer(context, sizeof(vertices), vertices, BUFFER_USAGE_STATIC_DRAW);
    bool valid = CheckReadPixelsTargets(context, resources.m_Target, DrawReadPixelsMRT, &mrt);
    DeleteVertexBuffer(mrt.m_Vertices);
    DeleteProgram(context, mrt.m_Program);
    return valid;
}

// Enabling scissoring before the first SetScissor() must leave the entire DX12 backbuffer drawable.
static bool CheckDX12DefaultBackbufferScissor(HContext context, const CaptureResources& backbuffer)
{
    // Windows display scaling can make the backbuffer larger than the offscreen capture.
    const uint32_t width = GetWindowWidth(context);
    const uint32_t height = GetWindowHeight(context);
    RenderCapture(context, backbuffer, "clear");
    SetViewport(context, 0, 0, width, height);
    EnableState(context, STATE_SCISSOR_TEST);
    DrawRectangle(context, RECT_FULLSCREEN_WHITE);
    DisableState(context, STATE_SCISSOR_TEST);

    dmArray<uint8_t> pixels;
    pixels.SetCapacity(width * height * 4);
    pixels.SetSize(pixels.Capacity());
    memset(pixels.Begin(), 0, pixels.Size());
    ReadPixels(context, 0, 0, width, height, pixels.Begin(), pixels.Size());
    for (uint32_t i = 0; i < pixels.Size(); i += 4)
    {
        const uint8_t* pixel = pixels.Begin() + i;
        if (pixel[0] != 255 || pixel[1] != 255 || pixel[2] != 255 || pixel[3] != 255)
        {
            dmLogError("Expected white at (%u, %u) with the default DX12 backbuffer scissor, got RGBA (%u, %u, %u, %u).",
                       (i / 4) % width, (i / 4) / width, pixel[2], pixel[1], pixel[0], pixel[3]);
            return false;
        }
    }

    return true;
}

// A resize must not change the acquired triangle image, including the origin
// used to locate a crop that fits both the old and new window dimensions.
static bool CheckAcquiredBackbufferSize(HContext context, const TextureInfo& acquired)
{
    HWindow window = GetWindow(context);
    ReadbackParams region;
    region.m_X = 100;
    region.m_Width = 1;
    region.m_Height = 128;
    uint8_t before[128 * 4], after[128 * 4];
    if (ReadTexture(context, DM_TEXTURE_BACKBUFFER, region, before, sizeof(before)) != RESULT_OK)
    {
        return false;
    }

    dmPlatform::SetWindowSize(window, CAPTURE_SIZE / 2, CAPTURE_SIZE / 2);
    const TextureInfo smaller = GetTextureInfo(context, DM_TEXTURE_BACKBUFFER);
    bool valid = smaller.m_Width == acquired.m_Width && smaller.m_Height == acquired.m_Height;
    valid &= ReadTexture(context, DM_TEXTURE_BACKBUFFER, region, after, sizeof(after)) == RESULT_OK && !memcmp(before, after, sizeof(before));

    dmPlatform::SetWindowSize(window, CAPTURE_SIZE * 2, CAPTURE_SIZE * 2);
    const TextureInfo larger = GetTextureInfo(context, DM_TEXTURE_BACKBUFFER);
    region.m_X = acquired.m_Width;
    valid &= larger.m_Width == acquired.m_Width && larger.m_Height == acquired.m_Height;
    valid &= GetTextureReadbackSize(larger, region) == 0;
    dmPlatform::SetWindowSize(window, CAPTURE_SIZE, CAPTURE_SIZE);
    if (!valid)
    {
        dmLogError("A mid-frame resize changed backbuffer readback.");
    }

    return valid;
}

// Verifies optional backbuffer readback, including unchanged output when the
// surface lacks copy-source support.
static bool CheckCaptureBackbuffer(HContext context, const CaptureResources& resources)
{
    CaptureResources backbuffer = resources;
    backbuffer.m_Target = 0;
    if (GetInstalledAdapterFamily() == ADAPTER_FAMILY_DIRECTX && !CheckDX12DefaultBackbufferScissor(context, backbuffer))
    {
        return false;
    }

    RenderCapture(context, backbuffer, "triangle");
    if (IsContextFeatureSupported(context, CONTEXT_FEATURE_BACKBUFFER_READBACK))
    {
        // The backbuffer is top-down BGRA. Check the same bottom-aligned region
        // through both APIs, including on windows with a larger drawable.
        const TextureInfo info = GetTextureInfo(context, DM_TEXTURE_BACKBUFFER);
        if (info.m_Width < CAPTURE_SIZE || info.m_Height < CAPTURE_SIZE || info.m_Format != TEXTURE_FORMAT_BGRA8U)
        {
            return false;
        }
        ReadbackParams region;
        region.m_Origin = READBACK_ORIGIN_TOP_LEFT;
        region.m_Y = info.m_Height - CAPTURE_SIZE;
        region.m_Width = region.m_Height = CAPTURE_SIZE;
        dmArray<uint8_t> pixels;
        pixels.SetCapacity(CAPTURE_BYTES);
        pixels.SetSize(CAPTURE_BYTES);
        if (ReadTexture(context, DM_TEXTURE_BACKBUFFER, region, pixels.Begin(), pixels.Size()) != RESULT_OK ||
            !CheckReadPixelsRegions(context, CAPTURE_SIZE, CAPTURE_SIZE, pixels.Begin()))
        {
            return false;
        }

        // Texture order starts at the bottom of the same image, including on top-down surfaces.
        region.m_Origin = READBACK_ORIGIN_TEXTURE;
        region.m_X = CAPTURE_SIZE / 2;
        region.m_Y = CAPTURE_SIZE / 4;
        region.m_Width = 1;
        region.m_Height = 3;
        uint8_t crop[12];
        if (ReadTexture(context, DM_TEXTURE_BACKBUFFER, region, crop, sizeof(crop)) != RESULT_OK)
        {
            return false;
        }

        for (uint32_t y = 0; y < region.m_Height; ++y)
        {
            const uint32_t row = CAPTURE_SIZE - 1 - region.m_Y - y;
            if (memcmp(crop + y * 4, pixels.Begin() + (row * CAPTURE_SIZE + region.m_X) * 4, 4))
            {
                return false;
            }
        }

        if (GetInstalledAdapterFamily() == ADAPTER_FAMILY_VULKAN || GetInstalledAdapterFamily() == ADAPTER_FAMILY_METAL)
        {
            return CheckAcquiredBackbufferSize(context, info);
        }
        return true;
    }

    uint8_t pixel[4] = { 0xa5, 0xa5, 0xa5, 0xa5 };
    const LogSeverity log_level = dmLogGetLevel();
    dmLogSetLevel(LOG_SEVERITY_FATAL);
    ReadPixels(context, 0, 0, 1, 1, pixel, sizeof(pixel));
    dmLogSetLevel(log_level);
    return pixel[0] == 0xa5 && pixel[1] == 0xa5 && pixel[2] == 0xa5 && pixel[3] == 0xa5;
}

// An implicit switch to the color-only backbuffer must warn on the first stencil clear.
static bool CheckOpenGLBackbufferAfterFlip(HContext context, HRenderTarget offscreen)
{
    SetRenderTarget(context, offscreen, RenderTargetBindingParams());
    Clear(context, BUFFER_TYPE_STENCIL_BIT, 0, 0, 0, 0, 1.0f, 0);
    if (context->m_DepthStencilWarningIssued)
    {
        dmLogError("Unexpected backbuffer depth/stencil warning while rendering offscreen.");
        return false;
    }

    Flip(context);
    BeginFrame(context);
    Clear(context, BUFFER_TYPE_STENCIL_BIT, 0, 0, 0, 0, 1.0f, 0);
    if (!context->m_DepthStencilWarningIssued)
    {
        dmLogError("Expected a stencil warning on the backbuffer after ending the previous frame offscreen.");
        return false;
    }

    return true;
}

// The color-only backbuffer must draw, and the offscreen target must restore each requested test.
static bool CheckColorOnlyBackbuffer(HContext context, const CaptureResources& resources)
{
    CaptureResources main = resources;
    main.m_Target = 0;
    RenderTargetBindingParams binding = {};
    binding.m_TransientBufferTypes = BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT;
    const State tests[] = { STATE_DEPTH_TEST, STATE_STENCIL_TEST };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(tests); ++i)
    {
        RenderCapture(context, main, "clear");
        SetRenderTarget(context, 0, binding);
        EnableState(context, tests[i]);
        const bool test_depth = tests[i] == STATE_DEPTH_TEST;
        const char* test_name = test_depth ? "depth" : "stencil";
        SetDepthFunc(context, test_depth ? COMPARE_FUNC_NEVER : COMPARE_FUNC_ALWAYS);
        SetStencilFunc(context, test_depth ? COMPARE_FUNC_ALWAYS : COMPARE_FUNC_NEVER, 0, 0xff);
        Clear(context, BUFFER_TYPE_STENCIL_BIT, 0, 0, 0, 0, 1.0f, 0);
        // White has the same readback bytes on linear and sRGB swapchains.
        DrawRectangle(context, RECT_BASIC_MASK);
        uint8_t pixel[4] = {};
        if (IsContextFeatureSupported(context, CONTEXT_FEATURE_BACKBUFFER_READBACK))
        {
            ReadPixels(context, CAPTURE_SIZE / 2, CAPTURE_SIZE / 2, 1, 1, pixel, sizeof(pixel));
            if (pixel[0] != 255 || pixel[1] != 255 || pixel[2] != 255 || pixel[3] != 255)
            {
                dmLogError("Expected a white pixel on the color-only backbuffer with the %s test enabled, got RGBA (%u, %u, %u, %u).",
                           test_name, pixel[2], pixel[1], pixel[0], pixel[3]);
                return false;
            }
        }

        // Rebind without enabling the test again.
        SetRenderTarget(context, resources.m_Target, RenderTargetBindingParams());
        Clear(context, BUFFER_TYPE_COLOR0_BIT, 37, 73, 109, 255, 1.0f, 0);
        DrawRectangle(context, RECT_ORANGE);
        ReadPixels(context, CAPTURE_SIZE / 2, CAPTURE_SIZE / 2, 1, 1, pixel, sizeof(pixel));
        if (pixel[0] != 109 || pixel[1] != 73 || pixel[2] != 37)
        {
            dmLogError("Expected the offscreen %s test to reject the draw, got RGB (%u, %u, %u).", test_name, pixel[2], pixel[1], pixel[0]);
            return false;
        }
    }

    return true;
}

// Verifies OpenGL uses the actual resized framebuffer bounds, including requests
// that are valid only after enlargement and invalid only after shrinking.
static bool CheckReadPixelsWindowResize(HContext context)
{
    if (GetInstalledAdapterFamily() != ADAPTER_FAMILY_OPENGL)
        return true;
    HWindow window = GetWindow(context);
    const uint32_t sizes[] = { CAPTURE_SIZE * 2, CAPTURE_SIZE / 2 };
    bool valid = true;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(sizes); ++i)
    {
        // Resize through the platform, as a user resize would; SetWindowSize on
        // the graphics context would also update the stale cached dimensions.
        dmPlatform::SetWindowSize(window, sizes[i], sizes[i]);
        const uint32_t width = GetWindowWidth(context);
        const uint32_t height = GetWindowHeight(context);
        BeginFrame(context);
        SetRenderTarget(context, 0, RenderTargetBindingParams());
        DisableState(context, STATE_SCISSOR_TEST);
        SetColorMask(context, true, true, true, true);
        Clear(context, BUFFER_TYPE_COLOR0_BIT, 31, 73, 149, 255, 1.0f, 0);
        uint8_t pixel[4] = {};
        ReadPixels(context, width - 1, height - 1, 1, 1, pixel, sizeof(pixel));
        valid &= pixel[0] == 149 && pixel[1] == 73 && pixel[2] == 31;
        memset(pixel, 0xa5, sizeof(pixel));
        const LogSeverity log_level = dmLogGetLevel();
        dmLogSetLevel(LOG_SEVERITY_FATAL);
        ReadPixels(context, width, height - 1, 1, 1, pixel, sizeof(pixel));
        dmLogSetLevel(log_level);
        for (uint32_t j = 0; j < sizeof(pixel); ++j)
            valid &= pixel[j] == 0xa5;
        Flip(context);
    }
    dmPlatform::SetWindowSize(window, CAPTURE_SIZE, CAPTURE_SIZE);
    if (!valid)
        dmLogError("ReadPixels resized backbuffer checks failed");
    return valid;
}

// Count consecutive verified levels below mip 0, including levels smaller than a compressed block (#13844).
static uint32_t CountVerifiedLowerMips(HContext context, const CaptureResources& resources, const CaptureTextureFormat& format)
{
    DrawCaptureTexture(context, resources, 6, 6 * (CAPTURE_MIP_COUNT - 1));
    uint8_t row[CAPTURE_SIZE * 4] = {};
    ReadPixels(context, 0, CAPTURE_SIZE / 2, CAPTURE_SIZE, 1, row, sizeof(row));
    // A single texel from the mip-0 grid can match a lower mip. Each lower mip must be solid across its column.
    for (uint32_t x = 0; x < CAPTURE_SIZE; ++x)
    {
        const uint32_t mip = 1 + x * (CAPTURE_MIP_COUNT - 1) / CAPTURE_SIZE;
        const int red = row[x * 4 + 2]; // ReadPixels returns BGRA. All formats carry red.
        const int expected = (int)mip * 28;
        if (abs(red - expected) > 8)
        {
            dmLogError("Texture %s mip %u (%ux%u): expected red %d, got %d at x=%u.", format.m_Suffix, mip, CAPTURE_SIZE >> mip, CAPTURE_SIZE >> mip, expected, red, x);
            return mip - 1;
        }
    }

    return CAPTURE_MIP_COUNT - 1;
}

// Verifies deterministic repeated rendering and subregion readback; guards against stale clear pipeline state.
// Every case must match a second render in the same frame, and a narrow readback
// must exactly match its slice of the full image. These checks can fail even when
// the first PNG matches its reference, so they also contribute to the exit status.
static bool CaptureImage(HContext context, HJobContext jobs, const CaptureResources& resources, const char* name, const char* filename)
{
    const char* diagnostics[] = { "repeated", "async-upload", "viewport-expected", "viewport-actual", "depth-stencil-expected", "depth-stencil-actual" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(diagnostics); ++i)
    {
        char path[1200];
        dmSnPrintf(path, sizeof(path), "%s.%s.png", filename, diagnostics[i]);
        remove(path);
    }
    dmArray<uint8_t> pixels;
    dmArray<uint8_t> repeated;
    BeginFrame(context);
    RenderCapture(context, resources, name);
    ReadCapturePixels(context, pixels);

    bool valid = CheckReadPixelsRegions(context, CAPTURE_SIZE, CAPTURE_SIZE, pixels.Begin());

    // Compare an asymmetric top-left crop with the rows the existing PNG exporter writes.
    if (strcmp(name, "triangle") == 0)
    {
        dmArray<uint8_t> expected;
        ConvertCaptureToRGBA(pixels.Begin(), expected);
        ReadbackParams region;
        region.m_X = 3;
        region.m_Y = CAPTURE_SIZE / 4;
        region.m_Width = CAPTURE_SIZE - 7;
        region.m_Height = CAPTURE_SIZE / 3;
        const uint32_t row_size = region.m_Width * 4;
        repeated.SetCapacity(CAPTURE_BYTES);
        repeated.SetSize(CAPTURE_BYTES);
        const HTexture color = GetRenderTargetTexture(context, resources.m_Target, BUFFER_TYPE_COLOR0_BIT);
        region.m_Origin = READBACK_ORIGIN_TOP_LEFT;
        if (ReadTexture(context, color, region, repeated.Begin(), row_size * region.m_Height) != RESULT_OK)
        {
            dmLogError("Failed to read the triangle crop.");
            valid = false;
        }
        else
        {
            for (uint32_t y = 0; y < region.m_Height; ++y)
            {
                const uint8_t* row = expected.Begin() + ((region.m_Y + y) * CAPTURE_SIZE + region.m_X) * 4;
                if (memcmp(row, repeated.Begin() + y * row_size, row_size))
                {
                    dmLogError("Triangle readback mismatch at row %u.", y);
                    valid = false;
                    break;
                }
            }
        }
    }

    // A complete second render also checks that clears remove stale masks.
    if (strncmp(name, "stencil", 7) == 0)
    {
        // Poison pixels outside the mask so the next stencil clear must work.
        // The following draw must also restore its pipeline after the clear's
        // internal draw; a stale Metal pipeline cache previously lost these masks.
        SetColorMask(context, false, false, false, false);
        SetStencilMask(context, 0xff);
        SetStencilFunc(context, COMPARE_FUNC_ALWAYS, 1, 0xff);
        SetStencilOp(context, STENCIL_OP_KEEP, STENCIL_OP_KEEP, STENCIL_OP_REPLACE);
        DrawRectangle(context, RECT_ORANGE);
    }
    const uint32_t clear_flags[] = {
        BUFFER_TYPE_STENCIL_BIT,
        BUFFER_TYPE_STENCIL_BIT | BUFFER_TYPE_COLOR0_BIT,
        BUFFER_TYPE_STENCIL_BIT | BUFFER_TYPE_DEPTH_BIT,
        CAPTURE_BUFFERS,
    };
    // The basic stencil case repeats with a nonzero value for all shader output permutations.
    uint32_t repeat_count = strcmp(name, "stencil") == 0 ? DM_ARRAY_SIZE(clear_flags) : 1;
    for (uint32_t i = 0; i < repeat_count; ++i)
    {
        RenderCapture(context, resources, name, 7, clear_flags[i]);
        ReadCapturePixels(context, repeated);
        if (!CapturePixelsEqual("Repeated render", pixels.Begin(), repeated.Begin()))
        {
            WriteCaptureDiagnostic(filename, "repeated", repeated.Begin());
            valid = false;
            break;
        }
    }

    const CaptureTextureFormat* format = FindCaptureTextureFormat(name);
    if (format)
    {
        uint32_t verified_lower_mips = CountVerifiedLowerMips(context, resources, *format);
        // Reading each level separately can succeed even when a mixed-format chain samples black.
        if (format->m_Format == TEXTURE_FORMAT_RGBA)
        {
            TextureParams upload;
            upload.m_Format = TEXTURE_FORMAT_RGB;
            upload.m_MipMap = CAPTURE_MIP_COUNT - 1;
            upload.m_Width = upload.m_Height = 1;
            const uint8_t rgb[] = { (CAPTURE_MIP_COUNT - 1) * 28, 0, 0 };
            upload.m_Data = rgb;
            upload.m_DataSize = sizeof(rgb);
            SetTexture(context, resources.m_Texture, upload);
            verified_lower_mips = dmMath::Min(verified_lower_mips, CountVerifiedLowerMips(context, resources, *format));
        }
        if (format->m_Format == TEXTURE_FORMAT_RGB_PVRTC_4BPPV1 || format->m_Format == TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1)
        {
            // For PVRTC a level must pass both the synchronous and worker uploads.
            CaptureResources async_resources = resources;
            async_resources.m_Texture = CreateCaptureTexture(context, *format, jobs);
            if (async_resources.m_Texture)
            {
                RenderCapture(context, async_resources, name);
                ReadPixels(context, 0, 0, CAPTURE_SIZE, CAPTURE_SIZE, repeated.Begin(), CAPTURE_BYTES);
                if (!CapturePixelsEqual("PVRTC asynchronous upload", pixels.Begin(), repeated.Begin()))
                {
                    WriteCaptureDiagnostic(filename, "async-upload", repeated.Begin());
                    valid = false;
                }

                verified_lower_mips = dmMath::Min(verified_lower_mips, CountVerifiedLowerMips(context, async_resources, *format));
                DeleteTexture(context, async_resources.m_Texture);
            }
            else
            {
                verified_lower_mips = 0;
            }
        }
        printf("GRAPHICS_CAPTURE_VERIFIED_LOWER_MIPS=%u\n", verified_lower_mips);
        valid &= verified_lower_mips == CAPTURE_MIP_COUNT - 1;
    }
    // The triangle uses the untextured program shared by these continuation probes.
    if (strcmp(name, "triangle") == 0 && !CheckReadbackContinuation(context, resources, filename))
    {
        valid = false;
    }

    if (strcmp(name, "triangle") == 0)
    {
        valid &= CheckDepthStencilClears(context, resources);
        valid &= CheckCaptureReadPixelsTargets(context, resources);
        const AdapterFamily family = GetInstalledAdapterFamily();
        if (family == ADAPTER_FAMILY_METAL)
        {
            valid &= CheckBaseUploadPreservesMip(context, jobs, TEXTURE_FORMAT_RGB16F, TEXTURE_FORMAT_RGBA16F);
            valid &= CheckBaseUploadPreservesMip(context, jobs, TEXTURE_FORMAT_RGB32F, TEXTURE_FORMAT_RGBA32F);
        }

        if (family == ADAPTER_FAMILY_WEBGPU || family == ADAPTER_FAMILY_VULKAN || family == ADAPTER_FAMILY_METAL)
        {
            valid &= CheckIncompatibleMipUpload(context, jobs);
        }

        if (family == ADAPTER_FAMILY_OPENGL || family == ADAPTER_FAMILY_VULKAN || family == ADAPTER_FAMILY_WEBGPU || family == ADAPTER_FAMILY_METAL)
        {
            valid &= CheckBaseUploadPreservesMip(context, jobs, TEXTURE_FORMAT_RGB, TEXTURE_FORMAT_RGBA);
            valid &= CheckRGBSubUpdateFormat(context, jobs);
        }

        if (family == ADAPTER_FAMILY_OPENGL)
        {
            valid &= CheckGLSubUpdateConversions(context);
            valid &= CheckGLReadPixelsConversion(context);
            valid &= CheckGLDepthStencilInfo(context);
        }

        if ((family == ADAPTER_FAMILY_OPENGL || family == ADAPTER_FAMILY_VULKAN || family == ADAPTER_FAMILY_METAL) &&
            IsContextFeatureSupported(context, CONTEXT_FEATURE_TEXTURE_ARRAY))
        {
            valid &= CheckArrayUploadReadback(context, jobs);
        }

        valid &= CheckCaptureBackbuffer(context, resources);
        if (family == ADAPTER_FAMILY_VULKAN || family == ADAPTER_FAMILY_METAL || family == ADAPTER_FAMILY_WEBGPU)
        {
            valid &= CheckMultisampledDepthAttachment(context, resources.m_Target);
        }
#if defined(DM_TEST_APP_GRAPHICS_HAS_VULKAN)
        if (family == ADAPTER_FAMILY_VULKAN)
        {
            valid &= CheckCaptureDepthSampling(context, resources, false);
            if (SupportsSampledPackedDepthStencil(context, 128))
            {
                valid &= CheckCaptureDepthSampling(context, resources, true);
            }
        }
#endif
    }
    else if (strcmp(name, "clear") == 0)
    {
        if (GetInstalledAdapterFamily() == ADAPTER_FAMILY_OPENGL)
        {
            valid &= CheckOpenGLBackbufferAfterFlip(context, resources.m_Target);
        }

        valid &= CheckColorOnlyBackbuffer(context, resources);
    }

    SetRenderTarget(context, 0, RenderTargetBindingParams());
    SetColorMask(context, true, true, true, true);
    DisableState(context, STATE_STENCIL_TEST);
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 37, 73, 109, 255, 1.0f, 0);
    Flip(context);

    // Opaque alpha also rejects a readback that leaves its zeroed buffer untouched.
    for (uint32_t i = 0; i < CAPTURE_BYTES; i += 4)
    {
        valid = valid && pixels[i + 3] == 255;
    }
    if (!valid)
    {
        dmLogError("Invalid capture or readback restoration failure");
    }
    bool written = WriteCaptureImage(filename, pixels.Begin());
    return valid && written;
}

static int CloseCaptureWindow(void* user_data)
{
    *(bool*)user_data = true;
    return 0; // Keep the context alive until its resources have been deleted.
}

static bool InitializeCapture(const CaptureBackend& backend, bool disable_depth_stencil, CaptureContext* capture)
{
    capture->m_Window = dmPlatform::NewWindow();

    WindowCreateParams window_params;
    WindowCreateParamsInitialize(&window_params);
    window_params.m_Width = CAPTURE_SIZE;
    window_params.m_Height = CAPTURE_SIZE;
    window_params.m_Samples = disable_depth_stencil ? 4 : 1;
    window_params.m_DisableDepthStencil = disable_depth_stencil;
    window_params.m_Title = "Graphics capture";
    window_params.m_CloseCallback = CloseCaptureWindow;
    window_params.m_CloseCallbackUserData = &capture->m_WindowClosed;
    window_params.m_Hidden = 1;
    window_params.m_FocusOnShow = 0;
    window_params.m_GraphicsApi = backend.m_Api;
    window_params.m_OpenGLUseCoreProfileHint = 1;
    window_params.m_GraphicsApiVersionHint = 33;
    if (dmPlatform::OpenWindow(capture->m_Window, window_params) != WINDOW_RESULT_OK)
    {
        dmLogError("Cannot open capture window");
        return false;
    }

    capture->m_WindowOpened = true;

    ContextParams context_params = {};
    context_params.m_Window = capture->m_Window;
    context_params.m_DisableDepthStencil = disable_depth_stencil;
    context_params.m_Width = CAPTURE_SIZE;
    context_params.m_Height = CAPTURE_SIZE;
    context_params.m_VerifyGraphicsCalls = 1;
    context_params.m_PrintDeviceInfo = 1;

    JobSystemCreateParams job_params = {};
    job_params.m_ThreadCount = 1;
    capture->m_JobContext = JobSystemCreate(&job_params);
    context_params.m_JobContext = capture->m_JobContext;
#if defined(DM_VULKAN_VALIDATION)
    context_params.m_UseValidationLayers = 1;
#endif
    capture->m_Context = NewContext(context_params);
    if (!capture->m_Context)
    {
        dmLogError("Cannot create capture context");
        return false;
    }

    return true;
}

static void FinalizeCapture(CaptureContext* capture)
{
    if (capture->m_Context)
    {
        CloseWindow(capture->m_Context);
        DeleteContext(capture->m_Context);
        // WebGPU closes the platform window in CloseWindow(context).
        if (GetInstalledAdapterFamily() == ADAPTER_FAMILY_WEBGPU)
        {
            capture->m_WindowOpened = false;
        }
    }
    Finalize();
    if (capture->m_JobContext)
    {
        JobSystemDestroy(capture->m_JobContext);
    }
    if (capture->m_WindowOpened)
    {
        dmPlatform::CloseWindow(capture->m_Window);
    }
    dmPlatform::DeleteWindow(capture->m_Window);
}

static const char* GetRequiredTextureFormatError(HContext context, AdapterFamily family, TextureFormat format)
{
    if (family == ADAPTER_FAMILY_DIRECTX && format == TEXTURE_FORMAT_RGB_BC1)
    {
        return "DX12 must support BC1 textures";
    }

    if (family == ADAPTER_FAMILY_OPENGL && (format == TEXTURE_FORMAT_R_BC4 || format == TEXTURE_FORMAT_RG_BC5))
    {
        uint16_t major = 0, minor = 0;
        GetAdapterVersion(context, major, minor);
        if (major >= 3)
        {
            return "Desktop OpenGL 3.0+ must support BC4 and BC5 textures";
        }
    }

    // The arm64 iOS simulator exposes Apple2, which supports the tested 2D ASTC formats.
    if (family == ADAPTER_FAMILY_METAL && strcmp(DM_TEST_GRAPHICS_PLATFORM, "arm64_sim-ios") == 0 && IsTextureFormatASTC(format))
    {
        return "The arm64 iOS simulator Metal backend must support 2D ASTC textures";
    }

    return 0;
}

static void ReportTextureCaseSupport(HContext context, AdapterFamily family)
{
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(CAPTURE_TEXTURE_FORMATS); ++i)
    {
        const CaptureTextureFormat& texture = CAPTURE_TEXTURE_FORMATS[i];
        // A missing required format must still run its own case and fail there.
        const bool run = IsTextureFormatSupported(context, texture.m_Format) || GetRequiredTextureFormatError(context, family, texture.m_Format);
        printf("GRAPHICS_CAPTURE_TEXTURE_CASE=%s %s\n", texture.m_Case, run ? "run" : "skip");
    }
}

static int CaptureMain(int argc, char** argv)
{
    bool selected = false;
    for (int i = 1; i < argc; ++i)
    {
        if (strncmp(argv[i], "--case", 6) == 0 ||
            strcmp(argv[i], "--list-cases") == 0 ||
            strcmp(argv[i], "--backend") == 0 ||
            strcmp(argv[i], "--output") == 0 ||
            strcmp(argv[i], "--output-file") == 0 ||
            strcmp(argv[i], "--show") == 0)
        {
            selected = true;
            break;
        }
    }
    if (!selected)
    {
        return -1;
    }

    const char* name = 0;
    const char* backend_name = 0;
    const char* directory = 0;
    const char* output_file = 0;
    bool        list = false;
    bool        show = false;
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--list-cases") == 0)
        {
            list = true;
            continue;
        }
        if (strcmp(argv[i], "--show") == 0 && !show)
        {
            show = true;
            continue;
        }
        const char** value = 0;
        if (strcmp(argv[i], "--case") == 0)
        {
            value = &name;
        }
        else if (strcmp(argv[i], "--backend") == 0)
        {
            value = &backend_name;
        }
        else if (strcmp(argv[i], "--output") == 0)
        {
            value = &directory;
        }
        else if (strcmp(argv[i], "--output-file") == 0)
        {
            value = &output_file;
        }
        if (!value || *value || i + 1 == argc || strncmp(argv[i + 1], "--", 2) == 0)
        {
            dmLogError("Unknown, repeated, or incomplete capture option: %s", argv[i]);
            return 1;
        }
        *value = argv[++i];
    }
    if (list && !name && !backend_name && !directory && !output_file && !show)
    {
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(CAPTURE_CASES); ++i)
        {
            printf("%s\n", CAPTURE_CASES[i]);
        }
        return 0;
    }
    bool known_case = false;
    for (uint32_t i = 0; name && i < DM_ARRAY_SIZE(CAPTURE_CASES); ++i)
    {
        if (strcmp(name, CAPTURE_CASES[i]) == 0)
        {
            known_case = true;
            break;
        }
    }
    if (list || !known_case || !backend_name || (directory && output_file))
    {
        dmLogError("Usage: --case <name from --list-cases> --backend dx12|metal|opengl|vulkan|webgpu [--output directory | --output-file file.png] [--show]");
        return 1;
    }
    const CaptureBackend* backend = 0;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(CAPTURE_BACKENDS); ++i)
    {
        if (strcmp(backend_name, CAPTURE_BACKENDS[i].m_Name) == 0)
        {
            backend = &CAPTURE_BACKENDS[i];
            break;
        }
    }

    if (!backend || InstallAdapter(backend->m_Family) != RESULT_OK || GetInstalledAdapterFamily() != backend->m_Family)
    {
        dmLogError("Requested graphics backend unavailable: %s", backend_name);
        return 1;
    }
    dmLogInfo("GRAPHICS_CAPTURE_BACKEND=%s", backend->m_Name);
    printf("GRAPHICS_CAPTURE_PLATFORM=%s\n", DM_TEST_GRAPHICS_PLATFORM);
    fflush(stdout);

    char filename[1024];
    int length;
    if (output_file)
    {
        length = dmSnPrintf(filename, sizeof(filename), "%s", output_file);
    }
    else
    {
        const char* output_directory = directory ? directory : "graphics-test-images";
        length = dmSnPrintf(filename, sizeof(filename), "%s/%s/%s.png", output_directory, backend_name, name);
    }
    if (length < 0 || length >= (int)sizeof(filename) || !MakeCaptureParent(filename))
    {
        dmLogError("Cannot create capture output path");
        return 1;
    }
    remove(filename);

    CaptureContext capture = {};
    // Use a color-only window for the clear case. The stencil preview clips directly on the backbuffer.
    const bool clear_case = strcmp(name, "clear") == 0;
    if (!InitializeCapture(*backend, clear_case, &capture))
    {
        FinalizeCapture(&capture);
        return 1;
    }

    if (clear_case)
    {
        ReportTextureCaseSupport(capture.m_Context, backend->m_Family);
    }

    const CaptureTextureFormat* texture = FindCaptureTextureFormat(name);
    if (texture && !IsTextureFormatSupported(capture.m_Context, texture->m_Format))
    {
        const char* error = GetRequiredTextureFormatError(capture.m_Context, backend->m_Family, texture->m_Format);
        if (error)
        {
            dmLogError("%s", error);
        }
        else
        {
            printf("GRAPHICS_CAPTURE_SKIP=Texture format %s is not supported by %s\n", texture->m_Suffix, backend_name);
        }

        FinalizeCapture(&capture);
        return error ? 1 : 77;
    }

    CaptureResources resources = {};
    bool success = CreateCaptureResources(capture.m_Context, backend->m_Family, strcmp(name, "cubemap") == 0, texture, &resources);
    if (success)
    {
        success = CaptureImage(capture.m_Context, capture.m_JobContext, resources, name, filename);
        if (strcmp(name, "triangle") == 0)
            success &= CheckReadPixelsWindowResize(capture.m_Context);
    }
    if (success && show)
    {
        CaptureResources display = resources;
        display.m_Target = 0;
        SetSwapInterval(capture.m_Context, 1);
        dmPlatform::ShowWindow(capture.m_Window);
        while (!capture.m_WindowClosed)
        {
            dmPlatform::PollEvents(capture.m_Window);
            if (capture.m_WindowClosed)
            {
                break;
            }
            BeginFrame(capture.m_Context);
            RenderCapture(capture.m_Context, display, name);
            Flip(capture.m_Context);
        }
    }
    DeleteCaptureResources(capture.m_Context, &resources);
    FinalizeCapture(&capture);
    return success ? 0 : 1;
}

#if defined(DM_PLATFORM_IOS)
struct IOSCaptureState
{
    int    m_Argc;
    char** m_Argv;
    int    m_Result;
};

static void* CreateIOSCapture(int argc, char** argv)
{
    static IOSCaptureState state;
    state.m_Argc = argc;
    state.m_Argv = argv;
    return &state;
}

static int UpdateIOSCapture(void* context)
{
    IOSCaptureState* state = (IOSCaptureState*)context;
    state->m_Result = CaptureMain(state->m_Argc, state->m_Argv);
    return -1;
}

static void DestroyIOSCapture(void*) {}

static void GetIOSCaptureResult(void* context, int* run_action, int* exit_code, int*, char***)
{
    *run_action = -1;
    *exit_code = ((IOSCaptureState*)context)->m_Result;
    // simctl's exit status alone does not establish that the app completed.
    printf("GRAPHICS_CAPTURE_RESULT=%d\n", *exit_code);
    fflush(stdout);
}
#endif

// Returns -1 when the original interactive test app should handle the arguments.
int RunGraphicsCapture(int argc, char** argv)
{
#if defined(DM_PLATFORM_IOS)
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--case") == 0)
        {
            // Wait for the UIKit window scene before creating GPU surfaces.
            AppBootstrap(argc, argv, 0, 0, 0, CreateIOSCapture, DestroyIOSCapture, UpdateIOSCapture, GetIOSCaptureResult);
            return 1;
        }
    }
#endif
    return CaptureMain(argc, argv);
}
