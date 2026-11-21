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

#ifndef DM_IBLC_H
#define DM_IBLC_H

#include <stdint.h>

namespace dmIblc
{
    typedef struct Context* HContext;

    enum Backend
    {
        BACKEND_AUTO,
        BACKEND_OPENGL,
        BACKEND_OPENGLES,
        BACKEND_VULKAN,
        BACKEND_METAL,
        BACKEND_DIRECTX,
        BACKEND_WEBGPU,
    };

    enum Result
    {
        RESULT_OK                  = 0,
        RESULT_INVALID_ARGUMENT    = -1,
        RESULT_CONTEXT_IN_USE      = -2,
        RESULT_WRONG_THREAD        = -3,
        RESULT_ADAPTER_UNAVAILABLE = -4,
        RESULT_ADAPTER_UNSUPPORTED = -5,
        RESULT_WINDOW_ERROR        = -6,
        RESULT_GRAPHICS_ERROR      = -7,
        RESULT_JOB_SYSTEM_ERROR    = -8,
        RESULT_IMAGE_ERROR         = -9,
        RESULT_OUT_OF_MEMORY       = -10,
        RESULT_IO_ERROR            = -11,
    };

    struct ContextParams
    {
        ContextParams();

        Backend  m_Backend;
        uint32_t m_WindowWidth;
        uint32_t m_WindowHeight;
        bool     m_VerifyGraphicsCalls;
        bool     m_UseValidationLayers;
    };

    // Owns one hidden platform window, job system and dmGraphics context.
    // Only one IBL context may exist at a time; do not share the graphics/platform
    // globals with another host. Call on the main thread (required by GLFW).
    // On failure, *context is zero and any acquired resources are released.
    Result NewContext(const ContextParams& params, HContext* context);

    // Must run on the creating thread. A wrong-thread call leaves the context alive.
    Result DeleteContext(HContext context);

    Backend     GetBackend(HContext context);
    const char* GetBackendLiteral(Backend backend);
    const char* GetResultLiteral(Result result);

    enum PixelFormat
    {
        PIXEL_FORMAT_RGBA32F,
    };

    enum CubeFace
    {
        CUBE_FACE_POSITIVE_X,
        CUBE_FACE_NEGATIVE_X,
        CUBE_FACE_POSITIVE_Y,
        CUBE_FACE_NEGATIVE_Y,
        CUBE_FACE_POSITIVE_Z,
        CUBE_FACE_NEGATIVE_Z,
        CUBE_FACE_COUNT,
    };

    enum OutputType
    {
        OUTPUT_ENVIRONMENT,
    };

    // Tightly packed, top-to-bottom rows of linear RGBA32F, in native byte order.
    // Produced images have alpha one. RGB values are finite, nonnegative radiance,
    // with no exposure adjustment, tone mapping or color-primary conversion.
    struct Image
    {
        Image();
        uint32_t    m_Width;
        uint32_t    m_Height;
        uint32_t    m_DataSize;
        PixelFormat m_Format;
        float*      m_Data;
    };

    struct BakeSettings
    {
        BakeSettings();
        uint32_t m_CubeSize;
    };

    struct BakeImage
    {
        Image      m_Image;
        OutputType m_Type;
        CubeFace   m_Face;
        uint32_t   m_MipLevel;
    };

    struct BakeResult
    {
        BakeImage* m_Images;
        uint32_t   m_ImageCount;
        uint32_t   m_SourceWidth;
        uint32_t   m_SourceHeight;
        Backend    m_Backend;
    };

    // Decode Radiance HDR bytes to linear RGBA32F. Requires an empty output Image.
    // The source must be a 2:1 equirectangular panorama, north pole in the first row.
    // Input bytes must fit in a signed 32-bit count. Decode failure leaves the
    // empty output unchanged; a nonempty output is rejected. Call FreeImage when finished.
    Result LoadHDR(const void* data, uint32_t data_size, Image* image);
    void   FreeImage(Image* image);

    // Synchronous GPU conversion on the context's creating thread. The input is
    // borrowed for the call. On failure *result is zero. Successful CPU-owned
    // results remain valid after the context is deleted; release with DeleteBakeResult.
    // Produces six environment faces at mip zero. See README.md for orientation.
    Result      BakeEnvironment(HContext context, const Image& source, const BakeSettings& settings, BakeResult** result);
    void        DeleteBakeResult(BakeResult* result);
    const char* GetCubeFaceLiteral(CubeFace face);

    // Write RGBE .hdr faces and manifest.json to a new directory. The parent must
    // exist; an existing destination is rejected. Partial output is removed on
    // failure. RGBE has lower precision than the native float results; values
    // above its maximum (~1.69e38) are rejected and alpha is omitted.
    // No GPU context is needed.
    Result WriteEnvironment(const BakeResult& result, const char* directory);

    // Returns the Defold build version. The string is owned by the library.
    const char* GetVersion();
}

#endif // DM_IBLC_H
