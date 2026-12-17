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
    // globals with another host. Call on the main thread.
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
        OUTPUT_IRRADIANCE,
        OUTPUT_SPECULAR,
        OUTPUT_BRDF_LUT,
    };

    // Tightly packed, top-to-bottom rows of linear RGBA32F, in native byte order.
    // Produced images have alpha one. RGB values are finite and nonnegative,
    // with no exposure adjustment, tone mapping or color-primary conversion.
    // Radiance outputs use RGB; the BRDF LUT stores dimensionless A/B coefficients in RG.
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
        uint32_t m_IrradianceSize;
        uint32_t m_BrdfSize;
        uint32_t m_SampleCount;
        uint32_t m_MinSpecularSize; // Power of two, default 16. Capped at half the cube size.
        bool     m_IncludeBrdfLut;  // Default true. Disable when using a shared LUT.
    };

    struct BakeImage
    {
        Image      m_Image;
        OutputType m_Type;
        CubeFace   m_Face;
        uint32_t   m_MipLevel;
        float      m_Roughness; // Specular perceptual roughness; zero for other output types.
    };

    struct BakeResult
    {
        BakeImage*   m_Images;
        uint32_t     m_ImageCount;
        uint32_t     m_SourceWidth;
        uint32_t     m_SourceHeight;
        Backend      m_Backend;
        BakeSettings m_Settings;
        uint32_t     m_SpecularMipCount; // Sample LOD = (count - 1) * roughness * (2 - roughness).
        // E/pi for a unit normal. Dot these RGB triples with
        // [1, y, z, x, xy, yz, 3zz-1, xz, xx-yy], then clamp to nonnegative.
        float        m_DiffuseSH[9 * 3];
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
    // Full split-sum bake: environment, E/pi irradiance, GGX specular mip chain,
    // diffuse SH9 and optional RG BRDF coefficients (NdotV across, roughness down).
    // Diffuse/GGX use filtered importance sampling from an internal source cube mip chain.
    // Cube size must be a power of two >= 2; sample count is in [1,4096].
    // BRDF images use CUBE_FACE_COUNT as their non-cubemap face sentinel.
    Result      BakeIBL(HContext context, const Image& source, const BakeSettings& settings, BakeResult** result);
    // Independent GPU integration. Only m_BrdfSize and m_SampleCount are used.
    // Returns a single OUTPUT_BRDF_LUT, owned by the result as for BakeIBL.
    Result      BakeBrdfLut(HContext context, const BakeSettings& settings, BakeResult** result);
    const char* GetOutputTypeLiteral(OutputType type);
    void        DeleteBakeResult(BakeResult* result);
    const char* GetCubeFaceLiteral(CubeFace face);

    // Write RGBE .hdr faces and manifest.json to a new directory. The parent must
    // exist; an existing destination is rejected. Partial output is removed on
    // failure. RGBE has lower precision than the native float results; values
    // above its maximum (~1.69e38) are rejected and alpha is omitted.
    // No GPU context is needed.
    Result WriteEnvironment(const BakeResult& result, const char* directory);
    // Export BakeIBL or BakeBrdfLut output and metadata as manifest v3.
    Result WriteBakeResult(const BakeResult& result, const char* directory);

    // Returns the Defold build version. The string is owned by the library.
    const char* GetVersion();
}

#endif // DM_IBLC_H
